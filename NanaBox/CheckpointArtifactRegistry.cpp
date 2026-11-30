// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "pch.h"
#include "CheckpointArtifactRegistry.h"
#include "CheckpointArtifactFile.h"
#include "CheckpointArtifactIdentity.h"
#include "CheckpointArtifactCensus.h"
#include "CheckpointArtifactConfiguration.h"
#include "ConfigurationManager.h"
#include "CheckpointDiskConsolidation.h"
#include "HostCompute.h"
#include "Utils.h"
#include "HcsNamespaceApi.h"
#include "HcsNamespaceReference.h"
#include <computecore.h>
#include <algorithm>

namespace
{
    using Json=nlohmann::json;namespace Files=NanaBox::CheckpointArtifacts;
    std::string Id(){GUID value{};winrt::check_hresult(::CoCreateGuid(&value));return winrt::to_string(::FromGuid(value));}
    std::wstring Full(std::wstring const& value)
    {if(value.empty()||value.size()>32767||value.find(L'\0')!=value.npos)throw winrt::hresult_invalid_argument();return ::GetAbsolutePath(value);}
    bool Same(std::string const& left,std::wstring const& right)
    {return !::_wcsicmp(Full(winrt::to_hstring(left).c_str()).c_str(),Full(right).c_str());}
    std::uint64_t ProcessCreation()
    {FILETIME created{},exited{},kernel{},user{};winrt::check_bool(::GetProcessTimes(::GetCurrentProcess(),&created,&exited,&kernel,&user));return(static_cast<std::uint64_t>(created.dwHighDateTime)<<32)|created.dwLowDateTime;}
    std::string Kind(NanaBox::CheckpointArtifactKind kind)
    {NanaBox::CheckpointArtifact value;value.Kind=kind;return NanaBox::CheckpointArtifactStore::Describe(value).at("Kind").get<std::string>();}
    NanaBox::CheckpointArtifactKind ParseKind(std::string const& value)
    {
        using K=NanaBox::CheckpointArtifactKind;
        if(value=="VirtualDisk")return K::VirtualDisk;if(value=="GuestState")return K::GuestState;if(value=="RuntimeState")return K::RuntimeState;if(value=="MemoryState")return K::MemoryState;
        throw winrt::hresult_invalid_argument();
    }
    std::string Identity(std::wstring const& path)
    {
        winrt::handle file(::CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();FILE_ATTRIBUTE_TAG_INFO attributes{};FILE_ID_INFO identity{};
        winrt::check_bool(::GetFileInformationByHandleEx(file.get(),FileAttributeTagInfo,&attributes,sizeof(attributes)));
        if(attributes.FileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))throw winrt::hresult_access_denied();
        winrt::check_bool(::GetFileInformationByHandleEx(file.get(),FileIdInfo,&identity,sizeof(identity)));std::string result=std::to_string(identity.VolumeSerialNumber)+":";
        constexpr char hex[]="0123456789abcdef";for(auto byte:identity.FileId.Identifier){result+=hex[byte>>4];result+=hex[byte&15];}return result;
    }
    std::set<std::string> References(std::vector<NanaBox::CheckpointArtifactReference> const& files)
    {
        std::set<std::string> result;
        for(auto const& file:files)
        {
            if(file.Path.empty())continue;auto path=Full(file.Path);winrt::guid expected{};std::set<std::string> chain;
            for(;;)
            {
                auto identity=Identity(path);if(!chain.emplace(identity).second||chain.size()>256)throw winrt::hresult_invalid_argument(L"Invalid artifact reference chain.");
                result.emplace(identity);if(result.size()>131072)throw winrt::hresult_invalid_argument();
                if(file.Kind!=NanaBox::CheckpointArtifactKind::VirtualDisk)break;
                auto info=NanaBox::QueryCheckpointDisk(path);if(info.BackingIdentity!=identity||(expected!=winrt::guid{}&&expected!=info.Identifier))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                auto disk=NanaBox::CheckpointConsolidation::Open(path);auto subtype=NanaBox::CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_PROVIDER_SUBTYPE).ProviderSubtype;
                if(subtype==2||subtype==3)break;if(subtype!=4)throw winrt::hresult_not_implemented();
                expected=winrt::guid(NanaBox::CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_PARENT_IDENTIFIER).ParentIdentifier);
                if(expected==winrt::guid{})throw winrt::hresult_invalid_argument();path=NanaBox::CheckpointConsolidation::Parent(disk.get());
            }
        }
        return result;
    }
    void AllowReferences(Json const& ledger,std::set<std::string> const& identities)
    {
        for(auto const& entry:ledger.at("Artifacts"))if(identities.count(entry.at("BackingIdentity").get<std::string>())&&entry.at("State")=="PendingDelete")
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"Recover the reserved artifact deletion before creating a new reference.");
    }
    void Enroll(Json& ledger,std::wstring const& path)
    {
        auto configuration=NanaBox::DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(Full(path)));
        if(configuration.HcsIdentity.Scoped())ledger["ArtifactLedgerSchema"]=2;
        for(auto const& entry:ledger.at("Configurations"))if(Same(entry.at("Path").get<std::string>(),path))return;
        if(ledger.at("Configurations").size()>=4096)throw winrt::hresult_invalid_argument();
        ledger["Configurations"].push_back({{"Path",winrt::to_string(Full(path))},{"ReferenceProtocol",1}});
    }
}

void NanaBox::CheckpointArtifactRegistry::EnrollConfiguration(std::wstring const& configuration,std::wstring const& workingDirectory)
{
    CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);auto next=snapshot.Value;Enroll(next,configuration);
    if(!workingDirectory.empty())for(auto& entry:next.at("Configurations"))if(Same(entry.at("Path").get<std::string>(),configuration))
        entry["WorkingDirectory"]=winrt::to_string(Full(workingDirectory));
    if(next!=snapshot.Value)(void)Store.Commit(guard,snapshot,std::move(next));
}
std::string NanaBox::CheckpointArtifactRegistry::BeginCreation(std::wstring const& configuration,std::string const& operation,
    std::wstring const& storageRoot,std::wstring const& target,CheckpointArtifactKind kind,std::vector<CheckpointArtifactReference> const& sourceFiles)
{
    auto op=CanonicalNativeCheckpointId(operation);auto root=Files::Canonical(winrt::to_string(storageRoot)),path=Files::Canonical(winrt::to_string(target));
    if(!Files::Below(path,root))throw winrt::hresult_access_denied();auto ancestors=Files::PinAncestors(root);
    auto rootPin=RuntimeStorage::RequireProtectedStorage(root);auto parentPin=RuntimeStorage::RequireProtectedStorage(std::filesystem::path(path).parent_path());
    CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);auto references=References(sourceFiles);AllowReferences(snapshot.Value,references);
    auto attributes=::GetFileAttributesW(path.c_str());auto error=::GetLastError();
    if(attributes!=INVALID_FILE_ATTRIBUTES)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS),L"An existing file cannot become a checkpoint creation proof.");
    if(error!=ERROR_FILE_NOT_FOUND)winrt::throw_hresult(HRESULT_FROM_WIN32(error));
    auto next=snapshot.Value;Enroll(next,configuration);if(next.at("CreationIntents").size()>=65536)throw winrt::hresult_invalid_argument();
    auto rootVolume=Files::VolumePath(rootPin.get()),parentVolume=Files::VolumePath(parentPin.get());
    auto id=Id();next["CreationIntents"].push_back({{"Id",id},{"Operation",op},{"Configuration",winrt::to_string(Full(configuration))},
        {"StorageRoot",winrt::to_string(root)},{"Target",winrt::to_string(path)},{"Kind",Kind(kind)},{"SourceReferences",references},
        {"ObservedAbsent",true},{"ProcessId",::GetCurrentProcessId()},{"ProcessCreationTime",ProcessCreation()},{"State","Creating"}});
    next["CreationIntents"].back()["StorageRootVolumePath"]=winrt::to_string(rootVolume);next["CreationIntents"].back()["ParentVolumePath"]=winrt::to_string(parentVolume);
    (void)Store.Commit(guard,snapshot,std::move(next));return id;
}
std::string NanaBox::CheckpointArtifactRegistry::AcknowledgeCreation(std::string const& requested,std::string const& expectedBackingIdentity)
{
    auto id=CanonicalNativeCheckpointId(requested);ValidateCheckpointArtifactIdentity(expectedBackingIdentity);
    CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);auto next=snapshot.Value;Json* intent=nullptr;
    for(auto& entry:next.at("CreationIntents"))if(entry.at("Id").get<std::string>()==id){intent=&entry;break;}
    if(!intent||!intent->at("ObservedAbsent").is_boolean()||!intent->at("ObservedAbsent").get<bool>()||intent->at("State")!="Creating")throw winrt::hresult_access_denied();
    if(intent->at("ProcessId").get<DWORD>()!=::GetCurrentProcessId()||intent->at("ProcessCreationTime").get<std::uint64_t>()!=ProcessCreation())
        throw winrt::hresult_access_denied(L"A creation acknowledgement requires its actual native creator process.");
    auto path=Files::Canonical(intent->at("Target").get<std::string>()),root=Files::Canonical(intent->at("StorageRoot").get<std::string>());
    if(!Files::Below(path,root))throw winrt::hresult_access_denied();auto ancestors=Files::PinAncestors(root);
    auto rootPin=RuntimeStorage::RequireProtectedStorage(root);auto parentPin=RuntimeStorage::RequireProtectedStorage(std::filesystem::path(path).parent_path());
    winrt::handle file(::CreateFileW(path.c_str(),GENERIC_READ|GENERIC_WRITE|READ_CONTROL|WRITE_DAC|WRITE_OWNER,FILE_SHARE_READ,
        nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
    auto before=Files::Inspect(file.get());if(before.Identity!=expectedBackingIdentity)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    auto volumePath=Files::VolumePath(file.get()),rootVolumePath=Files::VolumePath(rootPin.get());
    if(rootVolumePath!=Files::ValidateVolumePath(intent->at("StorageRootVolumePath").get<std::string>())||
        Files::VolumePath(parentPin.get())!=Files::ValidateVolumePath(intent->at("ParentVolumePath").get<std::string>())||!Files::Below(volumePath,rootVolumePath))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The creation volume or private directory identity changed.");
    for(auto const& entry:next.at("Artifacts"))if(entry.at("BackingIdentity").get<std::string>()==before.Identity&&entry.at("State")!="Deleted")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
    Files::CreationSecurity security;PSID owner=nullptr;BOOL defaulted=FALSE,present=FALSE;PACL acl=nullptr;
    winrt::check_bool(::GetSecurityDescriptorOwner(security.Descriptor,&owner,&defaulted));winrt::check_bool(::GetSecurityDescriptorDacl(security.Descriptor,&present,&acl,&defaulted));
    if(!present||!acl)throw winrt::hresult_access_denied();
    winrt::check_win32(::SetSecurityInfo(file.get(),SE_FILE_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION|PROTECTED_DACL_SECURITY_INFORMATION,owner,nullptr,acl,nullptr));
    winrt::check_bool(::FlushFileBuffers(file.get()));Files::PrivateAcl(file.get());auto observed=Files::Inspect(file.get());
    if(observed.Identity!=before.Identity||observed.Creation!=before.Creation)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    CheckpointArtifact artifact;artifact.Id=id;artifact.Path=winrt::to_string(path);artifact.StorageRoot=winrt::to_string(root);artifact.BackingIdentity=observed.Identity;
    artifact.OwnerConfiguration=intent->at("Configuration").get<std::string>();artifact.CreationOperation=intent->at("Operation").get<std::string>();
    artifact.Kind=ParseKind(intent->at("Kind").get<std::string>());artifact.Origin=CheckpointArtifactOrigin::AcknowledgedCreation;
    artifact.Exposure=CheckpointArtifactExposure::ClosedManaged;artifact.CreationTime=observed.Creation;artifact.AllocatedBytes=observed.Allocated;artifact.CreationFlushed=true;
    for(auto const& exposure:next.value("DirectoryExposures",Json::array()))
    {
        auto scope=Files::Canonical(exposure.at("Path").get<std::string>());
        auto actual=Files::ValidateVolumePath(exposure.at("VolumePath").get<std::string>());
        if(Files::Below(path,scope)||!::_wcsicmp(path.c_str(),scope.c_str())||Files::Below(volumePath,actual)||!::_wcsicmp(volumePath.c_str(),actual.c_str()))
            artifact.Exposure=CheckpointArtifactExposure::Unknown;
    }
    auto record=CheckpointArtifactStore::Describe(artifact);record["VolumePath"]=winrt::to_string(volumePath);record["StorageRootVolumePath"]=winrt::to_string(rootVolumePath);
    next["Artifacts"].push_back(std::move(record));(*intent)["State"]="Acknowledged";(*intent)["ArtifactId"]=id;
    (void)Store.Commit(guard,snapshot,std::move(next));return id;
}
void NanaBox::CheckpointArtifactRegistry::CompleteCreationOperation(std::string const& operation)
{
    auto id=CanonicalNativeCheckpointId(operation);CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);auto next=snapshot.Value;
    for(auto& entry:next.at("CreationIntents"))if(entry.at("Operation").get<std::string>()==id)
    {if(entry.at("State")=="Creating")entry["State"]="UnknownPartialRetained";else if(entry.at("State")=="Acknowledged")entry["State"]="Closed";}
    if(next!=snapshot.Value)(void)Store.Commit(guard,snapshot,std::move(next));
}
void NanaBox::CheckpointArtifactRegistry::RetirePublished(std::wstring const& configuration,std::string const& operation,std::vector<std::wstring> const& paths)
{
    auto id=CanonicalNativeCheckpointId(operation);CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);
    auto configurationPath=Full(configuration);auto content=::ReadAllTextFromUtf8TextFile(configurationPath);
    auto current=DeserializeConfiguration(content);
    auto requireStopped=[&]()
    {
        HcsSystem system;auto status=OpenScopedHcsSystem(current.HcsIdentity,current.Name,system.put());
        if(status!=HCS_E_SYSTEM_NOT_FOUND)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        if(::ReadAllTextFromUtf8TextFile(configurationPath)!=content)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    };
    requireStopped();auto catalog=CheckpointCatalogStore(configurationPath).Read();
    if(!catalog.Exists||catalog.Value.value("LastOperationId",std::string())!=id)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    // The global policy guard excludes new managed references while witnesses
    // pin published metadata. Retirement never removes access based on a path
    // list or one configuration's tree alone.
    auto proof=BuildCheckpointArtifactCensus(snapshot.Value);
    if(!proof.Census.Complete||!proof.Census.IncompleteReasons.empty())
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"A complete current reference census is required before retiring VM access.");
    auto references=CheckpointReferencedClosure(proof.Census);auto next=snapshot.Value;
    for(auto const& path:paths)for(auto& entry:next.at("Artifacts"))if(Same(entry.at("Path").get<std::string>(),path)&&entry.at("State")!="Deleted")
    {
        if(entry.at("State")=="PendingDelete")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
        if(!Same(entry.at("OwnerConfiguration").get<std::string>(),configurationPath)||
            entry.at("Origin")!="AcknowledgedCreation"||!entry.at("CreationFlushed").get<bool>()||entry.at("Exposure")!="ClosedManaged")continue;
        if(references.count(entry.at("BackingIdentity").get<std::string>()))continue;
        auto canonical=Files::Canonical(entry.at("Path").get<std::string>());auto parents=Files::PinAncestors(canonical);
        winrt::handle file(::CreateFileW(canonical.c_str(),FILE_READ_ATTRIBUTES|READ_CONTROL,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();auto before=Files::Inspect(file.get());
        if(before.Identity!=entry.at("BackingIdentity").get<std::string>()||before.Creation!=entry.at("CreationTime").get<std::uint64_t>())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        proof.Verify();requireStopped();
        try {Files::PrivateAcl(file.get());}
        catch(winrt::hresult_error const& error)
        {
            if(error.code()!=E_ACCESSDENIED)throw;
            // Creation established a protected SYSTEM/administrators owner.
            // Do not change an exposed or replaced object's access policy.
            PSID owner=nullptr;PACL acl=nullptr;PSECURITY_DESCRIPTOR descriptor=nullptr;
            winrt::check_win32(::GetSecurityInfo(file.get(),SE_FILE_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,&owner,nullptr,&acl,nullptr,&descriptor));
            struct Local {PSECURITY_DESCRIPTOR Value;~Local(){::LocalFree(Value);}} storage{descriptor};
            SECURITY_DESCRIPTOR_CONTROL control{};DWORD revision=0;
            winrt::check_bool(::GetSecurityDescriptorControl(descriptor,&control,&revision));
            if(!Files::Trusted(owner)||!acl||!::IsValidAcl(acl)||!(control&SE_DACL_PROTECTED))throw;
            // The official API removes only the account derived from this
            // stopped compute-system ID. Never reset the DACL or revoke a
            // whole VM group; unrelated VM/user ACEs must remain observable.
            winrt::check_hresult(::HcsRevokeVmAccess(winrt::to_hstring(current.HcsIdentity.KernelName(current.Name)).c_str(),canonical.c_str()));
            Files::PrivateAcl(file.get());
        }
        auto observed=Files::Inspect(file.get());
        if(observed.Identity!=before.Identity||observed.Creation!=before.Creation||observed.Write!=before.Write||observed.Length!=before.Length)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        entry["State"]="Retired";entry["RetirementOperation"]=id;entry["RetiredWriteTime"]=observed.Write;entry["RetiredChangeTime"]=observed.Change;
        entry["RetiredLength"]=observed.Length;entry["AllocatedBytes"]=observed.Allocated;
    }
    proof.Verify();requireStopped();
    if(next!=snapshot.Value)(void)Store.Commit(guard,snapshot,std::move(next));
}
void NanaBox::CheckpointArtifactRegistry::ReconcilePublishedRetirement(std::wstring const& configuration,std::string const& operation,std::wstring const& workingDirectory)
{
    auto id=CanonicalNativeCheckpointId(operation);CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);
    auto path=Full(configuration);auto text=::ReadAllTextFromUtf8TextFile(path);auto current=DeserializeConfiguration(text);
    HcsSystem system;auto status=OpenScopedHcsSystem(current.HcsIdentity,current.Name,system.put());
    if(status!=HCS_E_SYSTEM_NOT_FOUND)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
    auto catalog=CheckpointCatalogStore(path).Read();
    if(!catalog.Exists||catalog.Value.value("LastOperationId",std::string())!=id)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    auto references=References(CheckpointConfigurationReferences(current,workingDirectory));
    for(auto const& checkpoint:catalog.Value.at("Checkpoints"))
    {
        auto frozen=DeserializeConfiguration(checkpoint.at("Configuration").dump());
        auto additional=References(CheckpointConfigurationReferences(frozen,workingDirectory));references.insert(additional.begin(),additional.end());
    }
    std::vector<std::wstring> retired;
    for(auto const& artifact:CheckpointArtifactStore::Artifacts(snapshot.Value))
        if(artifact.State==CheckpointArtifactState::Live&&Same(artifact.OwnerConfiguration,path)&&!references.count(artifact.BackingIdentity))
            retired.push_back(std::wstring(winrt::to_hstring(artifact.Path).c_str()));
    if(::ReadAllTextFromUtf8TextFile(path)!=text)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    // The named policy mutex is recursive on this thread. Keep its outer
    // acquisition held through the final protected catalog/readback check.
    RetirePublished(path,id,retired);
}
std::string NanaBox::CheckpointArtifactRegistry::AcquireReferences(std::wstring const& configuration,std::vector<CheckpointArtifactReference> const& files,
    std::string const& role,std::string const& kernelId,std::optional<std::string> runtimeId,std::string const& namespaceId)
{
    if(role!="Runtime"&&role!="Creation"&&role!="Export")throw winrt::hresult_invalid_argument();
    if(runtimeId)(void)CanonicalNativeCheckpointId(*runtimeId);if(role=="Runtime"&&(kernelId.empty()||kernelId.size()>4096||kernelId.find('\0')!=kernelId.npos))throw winrt::hresult_invalid_argument();
    CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);auto references=References(files);AllowReferences(snapshot.Value,references);
    auto next=snapshot.Value;Enroll(next,configuration);auto id=Id();
    auto persisted=DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(Full(configuration)));
    auto actualKernel=persisted.HcsIdentity.KernelName(persisted.Name);
    if(role=="Runtime"&&(kernelId!=actualKernel||namespaceId!=persisted.HcsIdentity.NamespaceId))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    Json lease={{"Id",id},{"Configuration",winrt::to_string(Full(configuration))},{"Role",role},{"KernelId",kernelId},
        {"RuntimeId",runtimeId?Json(*runtimeId):Json(nullptr)},{"References",references},{"ProcessId",::GetCurrentProcessId()},{"ProcessCreationTime",ProcessCreation()},{"ReferenceProtocol",1}};
    HcsNamespaceReferenceTarget{persisted.HcsIdentity.Scoped()?persisted.HcsIdentity.NamespaceId:namespaceId,
        persisted.HcsIdentity.Scoped()?actualKernel:kernelId}.Publish(next,lease);
    next["ReferenceLeases"].push_back(std::move(lease));
    (void)Store.Commit(guard,snapshot,std::move(next));return id;
}
void NanaBox::CheckpointArtifactRegistry::ReleaseStoppedReferences(std::string const& requested)
{
    auto id=CanonicalNativeCheckpointId(requested);CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);auto next=snapshot.Value;
    auto& leases=next.at("ReferenceLeases");
    for(auto entry=leases.begin();entry!=leases.end();++entry)if(entry->at("Id").get<std::string>()==id)
    {
        if(entry->at("Role")=="Runtime")
        {
            auto target=HcsNamespaceReferenceTarget::Parse(*entry); HcsSystem system;auto status=HcsNamespaceApi::Instance().Open(target.NamespaceId,target.KernelId,system.put());
            if(status!=HCS_E_SYSTEM_NOT_FOUND)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"The stopped HCS identity has not been proved absent.");
        }
        else if(entry->at("ProcessId").get<DWORD>()!=::GetCurrentProcessId()||entry->at("ProcessCreationTime").get<std::uint64_t>()!=ProcessCreation())throw winrt::hresult_access_denied();
        leases.erase(entry);(void)Store.Commit(guard,snapshot,std::move(next));return;
    }
}
void NanaBox::CheckpointArtifactRegistry::ExtendReferences(std::string const& requested,std::vector<CheckpointArtifactReference> const& files)
{
    auto id=CanonicalNativeCheckpointId(requested);CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);
    auto references=References(files);AllowReferences(snapshot.Value,references);auto next=snapshot.Value;
    for(auto& lease:next.at("ReferenceLeases"))if(lease.at("Id").get<std::string>()==id)
    {
        if(lease.at("ProcessId").get<DWORD>()!=::GetCurrentProcessId()||lease.at("ProcessCreationTime").get<std::uint64_t>()!=ProcessCreation())throw winrt::hresult_access_denied();
        for(auto const& reference:lease.at("References"))references.emplace(reference.get<std::string>());
        lease["References"]=references;if(next!=snapshot.Value)(void)Store.Commit(guard,snapshot,std::move(next));return;
    }
    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
}
void NanaBox::CheckpointArtifactRegistry::ActivateRuntimeReferences(std::string const& requested,std::string const& runtime)
{
    auto id=CanonicalNativeCheckpointId(requested),epoch=CanonicalNativeCheckpointId(runtime);
    CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);auto next=snapshot.Value;
    for(auto& lease:next.at("ReferenceLeases"))if(lease.at("Id").get<std::string>()==id)
    {
        if(lease.at("Role")!="Runtime"||lease.at("ProcessId").get<DWORD>()!=::GetCurrentProcessId()||
            lease.at("ProcessCreationTime").get<std::uint64_t>()!=ProcessCreation())throw winrt::hresult_access_denied();
        auto target=HcsNamespaceReferenceTarget::Parse(lease); HcsSystem system;winrt::check_hresult(HcsNamespaceApi::Instance().Open(target.NamespaceId,target.KernelId,system.put()));
        HcsOperation operation(::HcsCreateOperation(nullptr,nullptr));winrt::check_pointer(operation.get());
        winrt::check_hresult(::HcsGetComputeSystemProperties(system.get(),operation.get(),nullptr));struct OperationDocument {PWSTR Value=nullptr;~OperationDocument(){::LocalFree(Value);}} document;
        winrt::check_hresult(::HcsWaitForOperationResult(operation.get(),5000,&document.Value));if(!document.Value)throw winrt::hresult_access_denied();
        auto actual=Json::parse(winrt::to_string(document.Value));
        if(CanonicalNativeCheckpointId(actual.at("RuntimeId").get<std::string>())!=epoch)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        lease["RuntimeId"]=epoch;(void)Store.Commit(guard,snapshot,std::move(next));return;
    }
    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
}
void NanaBox::CheckpointArtifactRegistry::RegisterExternalDisk(std::wstring const& disk)
{
    auto path=Full(disk);CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);
    auto references=References({CheckpointArtifactReference{path,CheckpointArtifactKind::VirtualDisk}});AllowReferences(snapshot.Value,references);
    auto next=snapshot.Value;
    for(auto& entry:next.at("Artifacts"))if(references.count(entry.at("BackingIdentity").get<std::string>())&&entry.at("Exposure")=="ClosedManaged")entry["Exposure"]="KnownExternal";
    for(auto const& entry:next.at("ExternalConsumers"))if(Same(entry.at("Path").get<std::string>(),path))
    {if(next!=snapshot.Value)(void)Store.Commit(guard,snapshot,std::move(next));return;}
    next["ExternalConsumers"].push_back({{"Id",Id()},{"Path",winrt::to_string(path)},{"Kind","VirtualDisk"},
        {"BackingIdentity",Identity(path)},{"References",references},{"State","Tracked"}});
    (void)Store.Commit(guard,snapshot,std::move(next));
}
void NanaBox::CheckpointArtifactRegistry::RegisterDirectoryExposure(std::wstring const& directory)
{
    auto path=Files::Canonical(winrt::to_string(Full(directory)));CheckpointArtifactStore::Guard guard;auto snapshot=Store.Read(guard);
    // Resolve the actual directory as well as retaining the lexical scope. A
    // drive alias or a directory junction must not conceal an exported owner.
    winrt::handle handle(::CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr));
    if(handle.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();FILE_ATTRIBUTE_TAG_INFO attributes{};
    winrt::check_bool(::GetFileInformationByHandleEx(handle.get(),FileAttributeTagInfo,&attributes,sizeof(attributes)));
    if(!(attributes.FileAttributes&FILE_ATTRIBUTE_DIRECTORY))throw winrt::hresult_invalid_argument();auto actual=Files::VolumePath(handle.get());
    auto next=snapshot.Value;
    for(auto& entry:next.at("Artifacts"))if(entry.at("State")!="Deleted")
    {
        auto lexical=Files::Canonical(entry.at("Path").get<std::string>());bool exposed=Files::Below(lexical,path)||!::_wcsicmp(lexical.c_str(),path.c_str());
        if(entry.contains("VolumePath"))
        {auto physical=Files::ValidateVolumePath(entry.at("VolumePath").get<std::string>());exposed=exposed||Files::Below(physical,actual)||!::_wcsicmp(physical.c_str(),actual.c_str());}
        if(exposed)
        {
            if(entry.at("State")=="PendingDelete")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
            entry["Exposure"]="Unknown";
        }
    }
    if(!next.contains("DirectoryExposures"))next["DirectoryExposures"]=Json::array();
    bool found=false;for(auto const& exposure:next.at("DirectoryExposures"))if(Same(exposure.at("Path").get<std::string>(),path)&&
        !::_wcsicmp(winrt::to_hstring(exposure.at("VolumePath").get<std::string>()).c_str(),actual.c_str()))found=true;
    if(!found)
    {
        if(next.at("DirectoryExposures").size()>=4096)throw winrt::hresult_invalid_argument();
        next["DirectoryExposures"].push_back({{"Path",winrt::to_string(path)},{"VolumePath",winrt::to_string(actual)}});
    }
    if(next!=snapshot.Value)(void)Store.Commit(guard,snapshot,std::move(next));
}
