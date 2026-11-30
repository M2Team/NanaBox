// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "pch.h"
#include "CheckpointArtifactCensus.h"
#include "CheckpointArtifactIdentity.h"
#include "CheckpointDiskConsolidation.h"
#include "ConfigurationManager.h"
#include "HostCompute.h"
#include "HcsNamespaceApi.h"
#include "HcsNamespaceReference.h"
#include <ShlObj.h>
#include <computecore.h>

namespace
{
    using Json=nlohmann::json;namespace Files=NanaBox::CheckpointArtifacts;
    struct PathLess
    {bool operator()(std::wstring const& left,std::wstring const& right)const{return ::CompareStringOrdinal(left.data(),static_cast<int>(left.size()),right.data(),static_cast<int>(right.size()),TRUE)==CSTR_LESS_THAN;}};
    Json RuntimeReferences(std::filesystem::path const& root)
    {
        auto attributes=::GetFileAttributesW((root/L"catalog.json").c_str());
        if(attributes==INVALID_FILE_ATTRIBUTES)
        {auto error=::GetLastError();if(error==ERROR_FILE_NOT_FOUND||error==ERROR_PATH_NOT_FOUND)return Json::array();winrt::throw_hresult(HRESULT_FROM_WIN32(error));}
        auto marker=Json::parse(NanaBox::RuntimeStorage::ReadProtectedText(root/L"service.json",65536));
        if(marker.value("Version",0)!=1||marker.value("ServiceName",std::string())!="NanaBox.Runtime")throw winrt::hresult_access_denied();
        auto data=Json::parse(NanaBox::RuntimeStorage::ReadProtectedText(root/L"catalog.json",64*1024*1024));
        if(data.value("Version",0)!=1||!data.at("Machines").is_array()||data.at("Machines").size()>4096)throw winrt::hresult_access_denied();
        std::map<std::string,Json> references;
        for(auto const& machine:data.at("Machines"))
        {
            auto id=NanaBox::CanonicalNativeCheckpointId(machine.at("Id").get<std::string>());
            auto source=::GetAbsolutePath(winrt::to_hstring(machine.at("SourcePath").get<std::string>()).c_str());
            auto snapshot=(root/(winrt::to_hstring(id).c_str()+std::wstring(L".7b"))).wstring();
            auto recorded=::GetAbsolutePath(winrt::to_hstring(machine.at("SnapshotPath").get<std::string>()).c_str());
            if(::_wcsicmp(snapshot.c_str(),recorded.c_str())||!references.emplace(id,Json{{"Source",winrt::to_string(source)},
                {"Snapshot",winrt::to_string(snapshot)},{"WorkingDirectory",machine.at("WorkingDirectory")}}).second)throw winrt::hresult_access_denied();
        }
        Json result=Json::array();for(auto const& [id,value]:references)result.push_back(value);return result;
    }
    struct Builder
    {
        NanaBox::CheckpointArtifactCensusLease Result;
        Json const& Ledger;
        std::vector<NanaBox::CheckpointArtifact> Artifacts;
        std::set<std::wstring,PathLess> Sources,VisitedSources;
        std::map<std::wstring,std::wstring,PathLess> WorkingDirectories;
        std::set<std::wstring,PathLess> OriginalServiceSources;
        ULONGLONG Deadline;
        explicit Builder(Json const& ledger,DWORD budget):Ledger(ledger),Artifacts(NanaBox::CheckpointArtifactStore::Artifacts(ledger)),Deadline(::GetTickCount64()+budget)
        {Result.Census.LedgerRevision=ledger.at("Revision").get<std::uint64_t>();Result.Census.Complete=true;}
        void Check()const
        {if(::GetTickCount64()>=Deadline)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT),L"Checkpoint reference census exceeded its budget.");}
        void Issue(char const* reason)
        {Result.Census.Complete=false;if(Result.Census.IncompleteReasons.size()<64)Result.Census.IncompleteReasons.emplace_back(reason);}
        std::wstring Resolve(std::string const& path,std::wstring const& configuration)const
        {
            if(path.empty()||path.size()>131072||path.find('\0')!=path.npos)throw winrt::hresult_invalid_argument();
            auto item=std::filesystem::path(winrt::to_hstring(path).c_str());if(!item.is_absolute())item=std::filesystem::path(configuration).parent_path()/item;
            return ::GetAbsolutePath(item.wstring());
        }
        std::string Read(std::wstring const& requested,bool protectedMetadata,DWORD maximum=16*1024*1024)
        {
            Check();auto path=::GetAbsolutePath(requested);
            for(auto directory=std::filesystem::path(path).parent_path();!directory.empty();)
            {
                winrt::handle guard(::CreateFileW(directory.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
                    FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));if(guard.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
                FILE_ATTRIBUTE_TAG_INFO attributes{};winrt::check_bool(::GetFileInformationByHandleEx(guard.get(),FileAttributeTagInfo,&attributes,sizeof(attributes)));
                if(!(attributes.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)||(attributes.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))throw winrt::hresult_access_denied();
                Result.Directories.push_back(std::move(guard));auto parent=directory.parent_path();if(parent==directory)break;directory=std::move(parent);
                if(Result.Directories.size()>131072)throw winrt::hresult_invalid_argument();
            }
            winrt::handle file(::CreateFileW(path.c_str(),GENERIC_READ|FILE_READ_ATTRIBUTES|READ_CONTROL,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
            auto stamp=Files::Inspect(file.get());if(stamp.Length>maximum)throw winrt::hresult_invalid_argument();if(protectedMetadata)Files::PrivateAcl(file.get());
            Result.Census.DirectReferences.emplace(stamp.Identity);
            std::string text;char buffer[4096];DWORD count=0;
            do{Check();winrt::check_bool(::ReadFile(file.get(),buffer,sizeof(buffer),&count,nullptr));if(text.size()>maximum-count)throw winrt::hresult_invalid_argument();text.append(buffer,count);}while(count);
            auto after=Files::Inspect(file.get());if(after.Identity!=stamp.Identity||after.Creation!=stamp.Creation||after.Write!=stamp.Write||after.Change!=stamp.Change||after.Length!=stamp.Length)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            Result.Witnesses.push_back({path,stamp,std::move(file)});return text;
        }
        std::string RawIdentity(std::wstring const& path)
        {
            winrt::handle file(::CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();return Files::Inspect(file.get()).Identity;
        }
        void File(std::wstring const& path,bool disk,bool direct,bool pinAgainstExternalWrites=false)
        {
            Check();std::set<std::string> visited;winrt::guid expected{};std::string previous;
            for(auto current=path;;)
            {
                Check();auto identity=RawIdentity(current);
                if(pinAgainstExternalWrites)
                {
                    winrt::handle pinned(::CreateFileW(current.c_str(),GENERIC_READ|FILE_READ_ATTRIBUTES,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
                    if(pinned.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();auto stamp=Files::Inspect(pinned.get());
                    if(stamp.Identity!=identity)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                    Result.Witnesses.push_back({current,stamp,std::move(pinned)});
                }
                if(!visited.emplace(identity).second||visited.size()>256)throw winrt::hresult_invalid_argument();
                if(previous.empty()){if(direct)Result.Census.DirectReferences.emplace(identity);}
                else Result.Census.Dependencies[previous].emplace(identity);
                Result.Census.Dependencies.emplace(identity,std::set<std::string>{});if(!disk)break;
                auto info=NanaBox::QueryCheckpointDisk(current);
                if(info.BackingIdentity!=identity||(expected!=winrt::guid{}&&expected!=info.Identifier))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                auto handle=NanaBox::CheckpointConsolidation::Open(current);
                auto subtype=NanaBox::CheckpointConsolidation::Information(handle.get(),GET_VIRTUAL_DISK_INFO_PROVIDER_SUBTYPE).ProviderSubtype;
                if(subtype==2||subtype==3)break;if(subtype!=4)throw winrt::hresult_not_implemented();
                expected=winrt::guid(NanaBox::CheckpointConsolidation::Information(handle.get(),GET_VIRTUAL_DISK_INFO_PARENT_IDENTIFIER).ParentIdentifier);
                if(expected==winrt::guid{})throw winrt::hresult_invalid_argument();previous=identity;current=NanaBox::CheckpointConsolidation::Parent(handle.get());
            }
        }
        void SharedDirectory(std::string const& value,std::wstring const& configuration)
        {
            auto directory=Resolve(value,configuration);
            for(auto const& artifact:Artifacts)
            {
                auto path=::GetAbsolutePath(winrt::to_hstring(artifact.Path).c_str());
                if(Files::Below(path,directory)||!::_wcsicmp(path.c_str(),directory.c_str()))Result.Census.DirectReferences.emplace(artifact.BackingIdentity);
            }
        }
        void Configuration(NanaBox::VirtualMachineConfiguration const& configuration,std::wstring const& source)
        {
            if(!configuration.AdditionalHcsSettings.empty())Issue("OpaqueHcsStorageReferences");
            for(auto const& disk:configuration.ScsiDevices)
                if(!disk.Path.empty()&&disk.Type!=NanaBox::ScsiDeviceType::PhysicalDevice)
                    File(Resolve(disk.Path,source),disk.Type==NanaBox::ScsiDeviceType::VirtualDisk,true);
            for(auto const& path:{configuration.GuestStateFile,configuration.RuntimeStateFile,configuration.SaveStateFile})if(!path.empty())File(Resolve(path,source),false,true);
            for(auto const& share:configuration.Plan9Shares)SharedDirectory(share.Path,source);
            for(auto const& share:configuration.VirtualSmbShares)SharedDirectory(share.Path,source);
        }
        void Runtime(NanaBox::VirtualMachineConfiguration const& configuration,std::wstring const& source)
        {
            NanaBox::HcsSystem system;auto status=NanaBox::OpenScopedHcsSystem(configuration.HcsIdentity,configuration.Name,system.put());
            if(status==HCS_E_SYSTEM_NOT_FOUND)return;winrt::check_hresult(status);Check();
            NanaBox::HcsOperation operation(::HcsCreateOperation(nullptr,nullptr));winrt::check_pointer(operation.get());
            winrt::check_hresult(::HcsGetComputeSystemProperties(system.get(),operation.get(),nullptr));
            struct OperationDocument {PWSTR Value=nullptr;~OperationDocument(){::LocalFree(Value);}} document;auto now=::GetTickCount64();if(now>=Deadline)throw winrt::hresult_error(HCS_E_OPERATION_TIMEOUT);
            winrt::check_hresult(::HcsWaitForOperationResult(operation.get(),static_cast<DWORD>((std::min)(Deadline-now,5000ull)),&document.Value));
            if(!document.Value)throw winrt::hresult_access_denied();auto properties=Json::parse(winrt::to_string(document.Value));
            auto runtime=NanaBox::CanonicalNativeCheckpointId(properties.at("RuntimeId").get<std::string>());bool verified=false;
            for(auto const& lease:Ledger.at("ReferenceLeases"))
            {
                if(lease.at("Role")!="Runtime"||lease.at("RuntimeId").is_null())continue;
                auto target=NanaBox::HcsNamespaceReferenceTarget::Parse(lease);
                auto owner=::GetAbsolutePath(winrt::to_hstring(lease.at("Configuration").get<std::string>()).c_str());
                if(!::_wcsicmp(owner.c_str(),source.c_str())&&target.NamespaceId==configuration.HcsIdentity.NamespaceId&&
                    target.KernelId==configuration.HcsIdentity.KernelName(configuration.Name)&&
                    NanaBox::CanonicalNativeCheckpointId(lease.at("RuntimeId").get<std::string>())==runtime)verified=true;
            }
            if(!verified)Issue("LiveOwnerLacksMatchingArtifactReferenceProtocol");
        }
        void Pending(Json const& operation,std::wstring const& source)
        {
            auto const& payload=operation.at("Payload");auto kind=operation.at("Kind").get<std::string>();
            if(payload.value("ArtifactReferenceProtocol",0)!=1||kind=="Delete")Issue("LegacyOrUnverifiedPendingCheckpointTransaction");
            if(payload.contains("ExpectedConfigurationContent"))Configuration(NanaBox::DeserializeConfiguration(payload.at("ExpectedConfigurationContent").get<std::string>()),source);
            if(payload.contains("NextConfiguration"))Configuration(NanaBox::DeserializeConfiguration(payload.at("NextConfiguration").dump()),source);
            if(payload.contains("Checkpoint"))Configuration(NanaBox::DeserializeConfiguration(payload.at("Checkpoint").at("Configuration").dump()),source);
            auto optionalFile=[&](Json const& entry,char const* field,bool acknowledged)
            {
                if(!entry.contains(field))return;auto path=Resolve(entry.at(field).get<std::string>(),source);
                auto attributes=::GetFileAttributesW(path.c_str());if(attributes!=INVALID_FILE_ATTRIBUTES){File(path,true,true);return;}
                auto error=::GetLastError();if(acknowledged||(error!=ERROR_FILE_NOT_FOUND&&error!=ERROR_PATH_NOT_FOUND))winrt::throw_hresult(HRESULT_FROM_WIN32(error));
            };
            for(auto const& disk:payload.value("CreatedDisks",Json::array()))
            {optionalFile(disk,"Parent",true);optionalFile(disk,"Child",disk.contains("ChildInfo"));}
            for(auto const& disk:payload.value("Outputs",Json::array()))
            {optionalFile(disk,"Source",true);optionalFile(disk,"Target",disk.contains("TargetInfo"));}
            for(auto const& retained:payload.value("RetainedExecutionState",Json::array()))
                Configuration(NanaBox::DeserializeConfiguration(retained.at("Configuration").dump()),source);
            if(kind!="Create"&&kind!="Restore"&&kind!="Consolidate"&&kind!="RemoveGraph"&&kind!="Delete")Issue("UnknownPendingCheckpointStorageSemantics");
        }
        void Source(std::wstring const& requested)
        {
            Check();auto path=::GetAbsolutePath(requested);std::wstring key=path;
            std::transform(key.begin(),key.end(),key.begin(),[](wchar_t value){return static_cast<wchar_t>(::towlower(value));});
            if(!VisitedSources.emplace(key).second)return;
            auto configuration=NanaBox::DeserializeConfiguration(Read(path,false));
            auto base=WorkingDirectories.find(path);auto resolveSource=base==WorkingDirectories.end()?path:(std::filesystem::path(base->second)/std::filesystem::path(path).filename()).wstring();
            Configuration(configuration,resolveSource);if(!OriginalServiceSources.count(path))Runtime(configuration,path);
            NanaBox::CheckpointCatalogStore store(path);auto catalog=store.Read();
            if(catalog.Exists)
            {
                auto raw=Read(store.Directory()+L"\\catalog.json",true,64*1024*1024);
                if(raw!=catalog.Content)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                for(auto const& record:catalog.Value.at("Checkpoints"))
                    Configuration(NanaBox::DeserializeConfiguration(record.at("Configuration").dump()),resolveSource);
            }
            auto pending=store.ReadOperation();
            if(pending.Exists)
            {
                auto raw=Read(store.Directory()+L"\\operation.json",true,64*1024*1024);
                if(raw!=pending.Content)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));Pending(pending.Value,resolveSource);
            }
        }
        void Discover()
        {
#ifndef NANABOX_CHECKPOINT_FIXTURE
            PWSTR common=nullptr;winrt::check_hresult(::SHGetKnownFolderPath(FOLDERID_ProgramData,0,nullptr,&common));
            struct Local{PWSTR Value;~Local(){::CoTaskMemFree(Value);}} memory{common};
            auto base=std::filesystem::path(common)/L"NanaBox"/L"Checkpoints";auto guard=NanaBox::RuntimeStorage::RequireProtectedStorage(base);Result.Directories.push_back(std::move(guard));
            auto runtime=std::filesystem::path(common)/L"NanaBox"/L"Runtime";auto references=RuntimeReferences(runtime);
            for(auto const& machine:references)
            {
                auto source=::GetAbsolutePath(winrt::to_hstring(machine.at("Source").get<std::string>()).c_str());
                auto snapshot=::GetAbsolutePath(winrt::to_hstring(machine.at("Snapshot").get<std::string>()).c_str());
                auto working=::GetAbsolutePath(winrt::to_hstring(machine.at("WorkingDirectory").get<std::string>()).c_str());
                Sources.emplace(source);Sources.emplace(snapshot);WorkingDirectories[snapshot]=working;OriginalServiceSources.emplace(source);
            }
            // Status/PID fields can change during a read-only census. Verify
            // only the storage-reference subset, under the same global policy
            // lock used by registration, rather than pinning status publication.
            Result.ReferenceChecks.push_back([runtime,references](){if(RuntimeReferences(runtime)!=references)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));});
            std::error_code error;std::filesystem::directory_iterator entries(base,error),end;if(error)throw winrt::hresult_access_denied();std::size_t count=0;
            for(;entries!=end;entries.increment(error))
            {
                Check();if(error||++count>8192)throw winrt::hresult_invalid_argument();
                auto attributes=::GetFileAttributesW(entries->path().c_str());
                if(attributes==INVALID_FILE_ATTRIBUTES||!(attributes&FILE_ATTRIBUTE_DIRECTORY)||(attributes&FILE_ATTRIBUTE_REPARSE_POINT))throw winrt::hresult_access_denied();
                auto catalogPath=entries->path()/L"catalog.json";auto file=::GetFileAttributesW(catalogPath.c_str());
                if(file==INVALID_FILE_ATTRIBUTES){if(::GetLastError()==ERROR_FILE_NOT_FOUND)continue;winrt::throw_last_error();}
                // The global ledger is already held under its policy mutex.
                // Do not retain a no-write witness to the file which this
                // very transaction must publish its deletion intent into.
                auto preliminary=NanaBox::RuntimeStorage::ReadProtectedText(catalogPath,64*1024*1024);
                auto value=Json::parse(preliminary);
                if(value.contains("ArtifactLedgerSchema")){NanaBox::CheckpointArtifactStore::Validate(value);continue;}
                if(Read(catalogPath.wstring(),true,64*1024*1024)!=preliminary)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                auto owner=::GetAbsolutePath(winrt::to_hstring(value.at("OwnerConfiguration").get<std::string>()).c_str());
                NanaBox::CheckpointCatalogStore expected(owner);
                if(::_wcsicmp(expected.Directory().c_str(),entries->path().c_str()))throw winrt::hresult_access_denied();Sources.emplace(std::move(owner));
            }
            if(error)throw winrt::hresult_access_denied();
#endif
        }
        void Build()
        {
            for(auto const& entry:Ledger.at("Configurations"))
            {
                auto path=::GetAbsolutePath(winrt::to_hstring(entry.at("Path").get<std::string>()).c_str());Sources.emplace(path);
                if(entry.contains("WorkingDirectory"))WorkingDirectories[path]=::GetAbsolutePath(winrt::to_hstring(entry.at("WorkingDirectory").get<std::string>()).c_str());
            }
            Discover();if(Sources.size()>4096)throw winrt::hresult_invalid_argument();
            for(auto const& source:Sources)try{Source(source);}catch(...){Issue("UnverifiedManagedConfigurationOrDiskChain");}
            for(auto const& lease:Ledger.at("ReferenceLeases"))for(auto const& id:lease.at("References"))
            {auto identity=id.get<std::string>();NanaBox::ValidateCheckpointArtifactIdentity(identity);Result.Census.DirectReferences.emplace(std::move(identity));}
            for(auto const& intent:Ledger.at("CreationIntents"))if(intent.at("State")!="Closed")for(auto const& id:intent.at("SourceReferences"))
            {auto identity=id.get<std::string>();NanaBox::ValidateCheckpointArtifactIdentity(identity);Result.Census.DirectReferences.emplace(std::move(identity));}
            for(auto const& external:Ledger.at("ExternalConsumers"))
            {
                try
                {
                    auto path=::GetAbsolutePath(winrt::to_hstring(external.at("Path").get<std::string>()).c_str());
                    if(RawIdentity(path)!=external.at("BackingIdentity").get<std::string>())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                    File(path,true,true,true);
                }
                catch(...){Issue("UnverifiedKnownExternalConsumer");}
            }
            std::map<std::string,std::wstring> volumePaths;
            for(auto const& record:Ledger.at("Artifacts"))if(record.contains("VolumePath"))
                volumePaths.emplace(record.at("Id").get<std::string>(),Files::ValidateVolumePath(record.at("VolumePath").get<std::string>()));
            for(auto const& artifact:Artifacts)if(artifact.State!=NanaBox::CheckpointArtifactState::Deleted)
            {
                try
                {
                    std::wstring path=::GetAbsolutePath(winrt::to_hstring(artifact.Path).c_str());
                    if(auto found=volumePaths.find(artifact.Id);found!=volumePaths.end())path=found->second;
                    File(path,artifact.Kind==NanaBox::CheckpointArtifactKind::VirtualDisk,false);
                }
                catch(...){Issue("UnverifiedOwnedArtifactOrParentChain");}
            }
            (void)NanaBox::CheckpointReferencedClosure(Result.Census);Result.Verify();
        }
    };
}

void NanaBox::CheckpointArtifactCensusLease::Verify()const
{
    for(auto const& witness:Witnesses)
    {
        auto current=CheckpointArtifacts::Inspect(witness.File.get());
        if(current.Identity!=witness.Stamp.Identity||current.Creation!=witness.Stamp.Creation||current.Write!=witness.Stamp.Write||
            current.Change!=witness.Stamp.Change||current.Length!=witness.Stamp.Length)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }
    for(auto const& directory:Directories)
    {FILE_ATTRIBUTE_TAG_INFO attributes{};winrt::check_bool(::GetFileInformationByHandleEx(directory.get(),FileAttributeTagInfo,&attributes,sizeof(attributes)));if(attributes.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)throw winrt::hresult_access_denied();}
    for(auto const& check:ReferenceChecks)check();
}
NanaBox::CheckpointArtifactCensusLease NanaBox::BuildCheckpointArtifactCensus(Json const& ledger,std::wstring const&,std::uint32_t budget)
{
    if(!budget||budget>30000)throw winrt::hresult_invalid_argument();Builder builder(ledger,budget);
    try{builder.Build();}catch(...){builder.Issue("IncompleteGlobalCheckpointReferenceCensus");}
    return std::move(builder.Result);
}
