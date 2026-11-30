// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "pch.h"
#include "CheckpointArtifactRegistry.h"
#include "CheckpointArtifactCensus.h"
#include "CheckpointArtifactIdentity.h"
#include "CheckpointArtifactSelection.h"
#include "Utils.h"
#include <algorithm>

namespace
{
    using Json=nlohmann::json;
    using Ledger=NanaBox::CheckpointArtifactStore;
    using Snapshot=NanaBox::CheckpointCatalogSnapshot;
    namespace Files=NanaBox::CheckpointArtifacts;
    std::uint64_t Revision(Snapshot const& snapshot){return snapshot.Value.at("Revision").get<std::uint64_t>();}
    std::string NewId(){GUID value{};winrt::check_hresult(::CoCreateGuid(&value));return NanaBox::CanonicalNativeCheckpointId(winrt::to_string(::FromGuid(value)));}
    std::size_t Index(Json const& ledger,std::string const& id)
    {
        auto const& rows=ledger.at("Artifacts");
        for(std::size_t index=0;index<rows.size();++index)if(rows[index].at("Id").get<std::string>()==id)return index;
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
    }
    std::uint32_t Budget(ULONGLONG deadline)
    {
        auto now=::GetTickCount64();if(now>=deadline)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
        return static_cast<std::uint32_t>((std::min)(deadline-now,ULONGLONG(30000)));
    }
    Json IdentityProof(Json const& row)
    {
        Json result=Json::object();
        for(auto key:{"Id","BackingIdentity","CreationTime","CreationOperation","RetirementOperation","RetiredWriteTime","RetiredChangeTime",
            "RetiredLength","VolumePath","StorageRootVolumePath","OwnerConfiguration","Origin","Exposure","CreationFlushed","Kind"})result[key]=row.at(key);
        return result;
    }
    void ValidateIntent(Json const& row)
    {
        auto const& intent=row.at("DeleteIntent");
        if(row.at("State")!="PendingDelete"||intent.value("Version",0)!=1||intent.at("IdentityProof")!=IdentityProof(row)||
            (intent.at("Phase")!="Reserved"&&intent.at("Phase")!="DispositionAttempted"))throw winrt::hresult_access_denied();
        (void)NanaBox::CanonicalNativeCheckpointId(intent.at("Operation").get<std::string>());
        if(!intent.at("InitialRevision").is_number_unsigned())throw winrt::hresult_access_denied();
    }
    std::vector<NanaBox::CheckpointArtifact> Normalized(Json const& ledger,std::string const& reserved={})
    {
        auto artifacts=Ledger::Artifacts(ledger);
        if(!reserved.empty())for(auto& artifact:artifacts)if(artifact.Id==reserved)
        {ValidateIntent(ledger.at("Artifacts").at(Index(ledger,reserved)));artifact.State=NanaBox::CheckpointArtifactState::Retired;}
        return artifacts;
    }
    bool Authorized(std::vector<NanaBox::CheckpointArtifact> const& artifacts,Snapshot const& snapshot,
        NanaBox::CheckpointArtifactCensus const& census,std::string const& id)
    {
        auto plan=NanaBox::PlanCheckpointArtifactReclamation(artifacts,Revision(snapshot),census);
        // Every nonselected physical child continues to retain its ancestors,
        // including another eligible child outside this bounded transaction.
        return !NanaBox::SelectCheckpointArtifactBatch(artifacts,plan,census,{id}).Order.empty();
    }
    void FinishMissing(Ledger& store,Ledger::Guard const& guard,Snapshot& snapshot,std::size_t index)
    {
        auto next=snapshot.Value;auto& row=next.at("Artifacts").at(index);ValidateIntent(row);
        row["State"]="Deleted";row["DeleteIntent"]["Phase"]="ConfirmedAbsent";
        // Keep the identity-bearing tombstone for durable recovery/audit. A
        // recycled pathname or file ID can never silently become new ownership.
        snapshot=store.Commit(guard,snapshot,std::move(next));
    }
    Json ReclaimOne(Ledger& store,Ledger::Guard const& guard,Snapshot& snapshot,std::string const& id,ULONGLONG deadline)
    {
        auto index=Index(snapshot.Value,id);auto row=snapshot.Value.at("Artifacts").at(index);
        auto artifacts=Ledger::Artifacts(snapshot.Value);auto artifact=artifacts.at(index);
        if(artifact.State==NanaBox::CheckpointArtifactState::Deleted)return {{"Id",id},{"Outcome","AlreadyDeleted"}};
        bool pending=artifact.State==NanaBox::CheckpointArtifactState::PendingDelete;
        if(pending)
        {
            ValidateIntent(row);
            auto presence=Files::ProbeOriginal(artifact,row);
            if(presence==Files::OriginalPresence::Missing)
            {FinishMissing(store,guard,snapshot,index);return {{"Id",id},{"Outcome","RecoveredAbsent"}};}
            if(presence!=Files::OriginalPresence::Present)return {{"Id",id},{"Outcome","PendingIdentityUnverified"}};
        }
        {
            auto proof=NanaBox::BuildCheckpointArtifactCensus(snapshot.Value,{},Budget(deadline));
            auto eligible=Normalized(snapshot.Value,pending?id:std::string());
            if(!Authorized(eligible,snapshot,proof.Census,id))return {{"Id",id},{"Outcome","RetainedByFreshCensus"}};
            proof.Verify();
            if(!pending)
            {
                auto next=snapshot.Value;auto& target=next.at("Artifacts").at(index);
                // IdentityProof requires the stable volume paths acknowledged
                // by native creation, not paths supplied by the management UI.
                auto identity=IdentityProof(target);
                target["State"]="PendingDelete";
                target["DeleteIntent"]={{"Version",1},{"Operation",NewId()},{"InitialRevision",Revision(snapshot)},
                    {"IdentityProof",std::move(identity)},{"Phase","Reserved"}};
                snapshot=store.Commit(guard,snapshot,std::move(next));pending=true;
            }
        }
        {
            auto next=snapshot.Value;next.at("Artifacts").at(index)["DeleteIntent"]["Phase"]="DispositionAttempted";
            snapshot=store.Commit(guard,snapshot,std::move(next));
        }
        // Rebuild after the durable reservation. Registration, external census
        // changes and new runtime leases use the same global policy lock; no
        // request may attach a PendingDelete identity while this lease is held.
        auto proof=NanaBox::BuildCheckpointArtifactCensus(snapshot.Value,{},Budget(deadline));
        auto eligible=Normalized(snapshot.Value,id);
        if(!Authorized(eligible,snapshot,proof.Census,id))return {{"Id",id},{"Outcome","PendingFreshCensusBlocked"}};
        row=snapshot.Value.at("Artifacts").at(index);artifact=eligible.at(index);
        {
            Files::DispositionLease file(artifact,row);
            proof.Verify();file.Verify();file.Delete();
        }
        // Success of SetFileInformationByHandle alone does not prove that the
        // original object has gone. Sharing/delete-pending ambiguity retains
        // the journal and can be resolved without ever deleting by pathname.
        if(Files::ProbeOriginal(artifact,row)!=Files::OriginalPresence::Missing)return {{"Id",id},{"Outcome","PendingAbsenceConfirmation"}};
        FinishMissing(store,guard,snapshot,index);return {{"Id",id},{"Outcome","Deleted"},{"ReclaimedBytes",artifact.AllocatedBytes}};
    }
    Json Failure(std::string const& id)
    {auto error=winrt::to_hresult();return {{"Id",id},{"Outcome","PendingOrRetained"},{"Code",static_cast<std::int32_t>(error)}};}
}

nlohmann::json NanaBox::CheckpointArtifactRegistry::Analyze()
{
    Ledger::Guard guard;auto snapshot=Store.Read(guard);auto proof=BuildCheckpointArtifactCensus(snapshot.Value);
    auto artifacts=Ledger::Artifacts(snapshot.Value);auto decisions=PlanCheckpointArtifactReclamation(artifacts,Revision(snapshot),proof.Census);
    auto candidates=SuggestCheckpointArtifactBatch(artifacts,decisions,proof.Census);Json rows=Json::array(),retained=Json::array();
    std::size_t reclaimable=0;std::uint64_t bytes=0;
    for(std::size_t index=0;index<decisions.size();++index)
    {
        auto const& decision=decisions[index];
        if(decision.Reclaimable)
        {
            ++reclaimable;if(UINT64_MAX-bytes<decision.AllocatedBytes)throw winrt::hresult_invalid_argument();bytes+=decision.AllocatedBytes;
            if(std::find(candidates.begin(),candidates.end(),decision.Id)!=candidates.end())
                rows.push_back({{"Id",decision.Id},{"Kind",snapshot.Value.at("Artifacts").at(index).at("Kind")},{"Bytes",decision.AllocatedBytes}});
        }
        else if(retained.size()<32&&artifacts[index].State!=CheckpointArtifactState::Deleted)
            retained.push_back({{"Id",decision.Id},{"Reason",decision.Reason}});
    }
    proof.Verify();return {{"Version",1},{"LedgerRevision",Revision(snapshot)},{"CensusComplete",proof.Census.Complete},
        {"IncompleteReasons",proof.Census.IncompleteReasons},{"ReclaimableCount",reclaimable},{"EstimatedBytes",bytes},
        {"Candidates",std::move(rows)},{"Retained",std::move(retained)}};
}
nlohmann::json NanaBox::CheckpointArtifactRegistry::Reclaim(std::vector<std::string> const& requested,std::uint64_t expected)
{
    if(requested.empty()||requested.size()>64)throw winrt::hresult_invalid_argument();
    Ledger::Guard guard;auto snapshot=Store.Read(guard);
    if(Revision(snapshot)!=expected)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    auto deadline=::GetTickCount64()+30000;CheckpointArtifactBatch selection;
    {
        auto proof=BuildCheckpointArtifactCensus(snapshot.Value,{},Budget(deadline));auto artifacts=Ledger::Artifacts(snapshot.Value);
        selection=SelectCheckpointArtifactBatch(artifacts,PlanCheckpointArtifactReclamation(artifacts,Revision(snapshot),proof.Census),proof.Census,requested);proof.Verify();
    }
    Json results=Json::array();for(auto const& retained:selection.Retained)results.push_back({{"Id",retained.Id},{"Outcome",retained.Reason}});
    for(auto const& id:selection.Order)
    {
        try{(void)Budget(deadline);results.push_back(ReclaimOne(Store,guard,snapshot,id,deadline));}
        catch(...){results.push_back(Failure(id));}
        if(::GetTickCount64()>=deadline)break;
    }
    return {{"Version",1},{"LedgerRevision",Revision(snapshot)},{"Results",std::move(results)},{"RefreshRequired",true}};
}
nlohmann::json NanaBox::CheckpointArtifactRegistry::Recover()
{
    Ledger::Guard guard;auto snapshot=Store.Read(guard);auto deadline=::GetTickCount64()+30000;Json results=Json::array();
    std::vector<std::string> pending;
    for(auto const& artifact:Ledger::Artifacts(snapshot.Value))if(artifact.State==CheckpointArtifactState::PendingDelete&&pending.size()<64)pending.push_back(artifact.Id);
    // Recovery authorizes one identity at a time against a fresh full census.
    // A retained child blocks its parent until a later successful recovery.
    for(auto const& id:pending)
    {
        try{(void)Budget(deadline);results.push_back(ReclaimOne(Store,guard,snapshot,id,deadline));}
        catch(...){results.push_back(Failure(id));}
        if(::GetTickCount64()>=deadline)break;
    }
    return {{"Version",1},{"LedgerRevision",Revision(snapshot)},{"Results",std::move(results)},{"RefreshRequired",true}};
}
