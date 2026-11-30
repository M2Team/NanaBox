// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "NativeCheckpointRequest.h"
#include <map>
#include <set>
#include <vector>

namespace NanaBox
{
    enum class CheckpointArtifactKind { VirtualDisk,GuestState,RuntimeState,MemoryState };
    enum class CheckpointArtifactOrigin { AcknowledgedCreation,Imported,Unknown };
    enum class CheckpointArtifactExposure { ClosedManaged,KnownExternal,Unknown };
    enum class CheckpointArtifactState { Live,Retired,PendingDelete,Deleted };
    struct CheckpointArtifact
    {
        std::string Id,Path,StorageRoot,BackingIdentity,OwnerConfiguration,CreationOperation,RetirementOperation;
        CheckpointArtifactKind Kind=CheckpointArtifactKind::VirtualDisk;
        CheckpointArtifactOrigin Origin=CheckpointArtifactOrigin::Unknown;
        CheckpointArtifactExposure Exposure=CheckpointArtifactExposure::Unknown;
        CheckpointArtifactState State=CheckpointArtifactState::Live;
        std::uint64_t CreationTime=0,RetiredWriteTime=0,RetiredChangeTime=0,RetiredLength=0,AllocatedBytes=0;
        bool CreationFlushed=false;
    };
    // The backend builds this from pinned protected catalogs/configurations,
    // actual SDK disk chains, live owner leases, journals and enrolled external
    // consumers. A management request cannot supply a Complete claim or these
    // reference identities. Physical file identity, not VHD UniqueId, is the key.
    struct CheckpointArtifactCensus
    {
        std::uint64_t LedgerRevision=0;
        bool Complete=false;
        std::set<std::string> DirectReferences;
        std::map<std::string,std::set<std::string>> Dependencies;
        std::vector<std::string> IncompleteReasons;
    };
    struct CheckpointArtifactDecision
    {
        std::string Id,Reason;
        bool Reclaimable=false;
        std::uint64_t AllocatedBytes=0;
    };
    inline void ValidateCheckpointArtifactIdentity(std::string const& identity)
    {
        auto separator=identity.find(':');
        if(separator==identity.npos||!separator||separator>20||identity.size()!=separator+33)
            throw std::invalid_argument("Invalid checkpoint backing-file identity");
        for(std::size_t index=0;index<identity.size();++index)
        {
            if(index==separator)continue;auto ch=identity[index];
            if(index<separator?(ch<'0'||ch>'9'):!((ch>='0'&&ch<='9')||(ch>='a'&&ch<='f')))
                throw std::invalid_argument("Invalid checkpoint backing-file identity");
        }
    }
    inline std::set<std::string> CheckpointReferencedClosure(CheckpointArtifactCensus const& census)
    {
        if(census.Dependencies.size()>131072||census.DirectReferences.size()>131072)
            throw std::invalid_argument("Checkpoint dependency census exceeds its bound");
        std::map<std::string,std::size_t> indegree;std::size_t edges=0;
        for(auto const& [source,parents]:census.Dependencies)
        {
            ValidateCheckpointArtifactIdentity(source);indegree.emplace(source,0);
            for(auto const& parent:parents)
            {
                ValidateCheckpointArtifactIdentity(parent);++indegree[parent];
                if(++edges>524288)throw std::invalid_argument("Checkpoint dependency edges exceed their bound");
            }
        }
        for(auto const& source:census.DirectReferences){ValidateCheckpointArtifactIdentity(source);indegree.emplace(source,0);}
        std::vector<std::string> ready;
        for(auto const& [identity,count]:indegree)if(!count)ready.push_back(identity);
        for(std::size_t cursor=0;cursor<ready.size();++cursor)
        {
            auto found=census.Dependencies.find(ready[cursor]);if(found==census.Dependencies.end())continue;
            for(auto const& parent:found->second)if(!--indegree.at(parent))ready.push_back(parent);
        }
        if(ready.size()!=indegree.size())throw std::invalid_argument("The physical checkpoint dependency graph contains a cycle");
        std::set<std::string> referenced=census.DirectReferences;ready.assign(referenced.begin(),referenced.end());
        for(std::size_t cursor=0;cursor<ready.size();++cursor)
        {
            auto found=census.Dependencies.find(ready[cursor]);if(found==census.Dependencies.end())continue;
            for(auto const& parent:found->second)if(referenced.emplace(parent).second)ready.push_back(parent);
        }
        return referenced;
    }
    inline std::vector<CheckpointArtifactDecision> PlanCheckpointArtifactReclamation(
        std::vector<CheckpointArtifact> const& artifacts,std::uint64_t ledgerRevision,CheckpointArtifactCensus const& census)
    {
        if(artifacts.size()>65536)throw std::invalid_argument("Checkpoint artifact inventory exceeds its bound");
        auto protectedCensus=census;std::set<std::string> ids;
        std::map<std::string,std::size_t> identities;
        for(auto const& artifact:artifacts)
        {
            auto id=CanonicalNativeCheckpointId(artifact.Id);if(!ids.emplace(id).second)throw std::invalid_argument("Duplicate checkpoint artifact ID");
            ValidateCheckpointArtifactIdentity(artifact.BackingIdentity);
            if(artifact.Path.empty()||artifact.Path.size()>131072||artifact.Path.find('\0')!=std::string::npos||
                artifact.OwnerConfiguration.empty()||artifact.OwnerConfiguration.size()>131072||artifact.OwnerConfiguration.find('\0')!=std::string::npos)
                throw std::invalid_argument("Invalid checkpoint artifact provenance path");
            if(artifact.State!=CheckpointArtifactState::Deleted)++identities[artifact.BackingIdentity];
            if(artifact.State!=CheckpointArtifactState::Deleted&&
                (artifact.State!=CheckpointArtifactState::Retired||artifact.Origin!=CheckpointArtifactOrigin::AcknowledgedCreation||
                artifact.Exposure!=CheckpointArtifactExposure::ClosedManaged||!artifact.CreationFlushed||!artifact.CreationTime||
                artifact.CreationOperation.empty()||artifact.RetirementOperation.empty()))
                protectedCensus.DirectReferences.emplace(artifact.BackingIdentity);
        }
        for(auto const& artifact:artifacts)if(artifact.State!=CheckpointArtifactState::Deleted&&identities.at(artifact.BackingIdentity)!=1)
            protectedCensus.DirectReferences.emplace(artifact.BackingIdentity);
        // A retained/unknown child also retains its ancestors even when it is
        // not one of the current catalog's restore points.
        auto referenced=CheckpointReferencedClosure(protectedCensus);
        std::vector<CheckpointArtifactDecision> result;result.reserve(artifacts.size());
        for(auto const& artifact:artifacts)
        {
            CheckpointArtifactDecision decision{artifact.Id,"",false,artifact.AllocatedBytes};
            if(artifact.State==CheckpointArtifactState::Deleted)decision.Reason="AlreadyDeleted";
            else if(!census.Complete||census.LedgerRevision!=ledgerRevision||!census.IncompleteReasons.empty())decision.Reason="IncompleteOrStaleGlobalCensus";
            else if(artifact.State==CheckpointArtifactState::PendingDelete)decision.Reason="RecoverProtectedDeletionJournal";
            else if(artifact.State!=CheckpointArtifactState::Retired)decision.Reason="NoPublishedRetirement";
            else if(artifact.Origin!=CheckpointArtifactOrigin::AcknowledgedCreation||!artifact.CreationFlushed||!artifact.CreationTime||
                artifact.CreationOperation.empty()||artifact.RetirementOperation.empty())decision.Reason="UnknownCreationOrRetirementProvenance";
            else if(artifact.Exposure!=CheckpointArtifactExposure::ClosedManaged)decision.Reason="ExternalOrUnknownExposure";
            else if(identities.at(artifact.BackingIdentity)!=1)decision.Reason="AmbiguousBackingFileOwnership";
            else if(referenced.count(artifact.BackingIdentity))decision.Reason="ReferencedByActiveSnapshotRamJournalOrExternalChain";
            else
            {
                (void)CanonicalNativeCheckpointId(artifact.CreationOperation);(void)CanonicalNativeCheckpointId(artifact.RetirementOperation);
                decision.Reclaimable=true;decision.Reason="ProvenUnreferencedOwnedArtifact";
            }
            result.push_back(std::move(decision));
        }
        return result;
    }
}
