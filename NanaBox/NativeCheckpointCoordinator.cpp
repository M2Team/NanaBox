#include "pch.h"
#include "NativeCheckpointCoordinator.h"
#include "NativeCheckpointConsolidation.h"
#include "NativeCheckpointGraph.h"
#include "CheckpointStorageLocation.h"
#include "CheckpointDisk.h"
#include "CheckpointTree.h"
#include "CheckpointArtifactNative.h"
#include "ConfigurationManager.h"
#include "RuntimeControl.h"
#include "ScsiTopology.h"
#include "Utils.h"
#include <filesystem>
#include <computecore.h>
#include <virtdisk.h>
#include <Mile.Helpers.h>

namespace
{
    using Json=nlohmann::json;
    std::wstring Absolute(std::string const& path){return ::GetAbsolutePath(winrt::to_hstring(path).c_str());}
    std::string Guid()
    {GUID value{};winrt::check_hresult(::CoCreateGuid(&value));return winrt::to_string(::FromGuid(value));}
    std::string Time()
    {
        SYSTEMTIME now{};::GetSystemTime(&now);char text[32]{};
        sprintf_s(text,"%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",now.wYear,now.wMonth,now.wDay,now.wHour,now.wMinute,now.wSecond,now.wMilliseconds);
        return text;
    }
    struct Ownership
    {
        winrt::handle Mutex;
        explicit Ownership(std::string const& name)
        {
            Mutex.attach(::CreateMutexW(nullptr,FALSE,NanaBox::RuntimeVmMutexName(name).c_str()));winrt::check_pointer(Mutex.get());
            auto wait=::WaitForSingleObject(Mutex.get(),0);
            if(wait==WAIT_TIMEOUT)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"The VM is owned by another runtime.");
            if(wait!=WAIT_OBJECT_0&&wait!=WAIT_ABANDONED)winrt::throw_last_error();
            NanaBox::HcsSystem system;
            auto status=::HcsOpenComputeSystem(winrt::to_hstring(name).c_str(),GENERIC_ALL,system.put());
            if(SUCCEEDED(status))
            {::ReleaseMutex(Mutex.get());Mutex.close();throw winrt::hresult_illegal_method_call(L"Release the stopped HCS system before changing checkpoint storage.");}
            if(status!=HCS_E_SYSTEM_NOT_FOUND)
            {::ReleaseMutex(Mutex.get());Mutex.close();winrt::check_hresult(status);}
        }
        ~Ownership(){if(Mutex)::ReleaseMutex(Mutex.get());}
    };
    struct Directory
    {
        std::wstring Path;
        winrt::handle Guard;
        explicit Directory(std::wstring path):Path(std::move(path))
        {
            NanaBox::CheckpointArtifacts::CreationSecurity security;
            winrt::check_bool(::CreateDirectoryW(Path.c_str(),&security.Attributes));
            Guard.attach(::CreateFileW(Path.c_str(),FILE_READ_ATTRIBUTES|READ_CONTROL,FILE_SHARE_READ|FILE_SHARE_WRITE,
                nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            winrt::check_bool(Guard.get()!=INVALID_HANDLE_VALUE);
            FILE_ATTRIBUTE_TAG_INFO info{};
            winrt::check_bool(::GetFileInformationByHandleEx(Guard.get(),FileAttributeTagInfo,&info,sizeof(info)));
            if(!(info.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)||(info.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))
                throw winrt::hresult_access_denied(L"Checkpoint storage cannot traverse a reparse point.");
        }
        std::wstring File(std::wstring const& name)const{return Path+L"\\"+name;}
    };
    Json DiskInfo(NanaBox::CheckpointDiskInformation const& value)
    {return {{"Identifier",winrt::to_string(::FromGuid(value.Identifier))},{"BackingIdentity",value.BackingIdentity},
        {"VirtualSize",value.VirtualSize},{"PhysicalSize",value.PhysicalSize},{"StorageType",value.StorageType},{"SectorSize",value.SectorSize}};}
    NanaBox::CheckpointDiskInformation ParseDisk(Json const& value)
    {return {winrt::guid(value.at("Identifier").get<std::string>()),value.at("BackingIdentity").get<std::string>(),
        value.at("VirtualSize").get<std::uint64_t>(),value.at("PhysicalSize").get<std::uint64_t>(),
        value.at("StorageType").get<std::uint32_t>(),value.at("SectorSize").get<std::uint32_t>()};}
    void VerifyDisk(std::string const& path,Json const& expected)
    {
        auto current=NanaBox::QueryCheckpointDisk(Absolute(path));auto saved=ParseDisk(expected);
        if(current.BackingIdentity!=saved.BackingIdentity||current.Identifier!=saved.Identifier||
            current.VirtualSize!=saved.VirtualSize||current.StorageType!=saved.StorageType||current.SectorSize!=saved.SectorSize)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"Checkpoint disk identity changed.");
    }
    std::string CopyState(std::string const& source,Directory const& target,wchar_t const* leaf,
        std::wstring const& configuration,std::string const& operation,std::wstring const& storageRoot,NanaBox::CheckpointArtifactKind kind)
    {
        if(source.empty())return {};
        auto original=Absolute(source),destination=target.File(leaf);
        winrt::handle file(::CreateFileW(original.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        winrt::check_bool(file.get()!=INVALID_HANDLE_VALUE);
        FILE_ATTRIBUTE_TAG_INFO attributes{};FILE_STANDARD_INFO standard{};
        winrt::check_bool(::GetFileInformationByHandleEx(file.get(),FileAttributeTagInfo,&attributes,sizeof(attributes)));
        winrt::check_bool(::GetFileInformationByHandleEx(file.get(),FileStandardInfo,&standard,sizeof(standard)));
        if((attributes.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)||standard.Directory||standard.NumberOfLinks!=1)
            throw winrt::hresult_access_denied(L"Checkpoint state must be a regular unlinked file.");
        NanaBox::RequireCheckpointStateCopySpace(original,destination);NanaBox::CheckpointArtifactRegistry registry;
        auto intent=registry.BeginCreation(configuration,operation,storageRoot,destination,kind,{{original,kind}});
        winrt::check_bool(::CopyFileW(original.c_str(),destination.c_str(),TRUE));
        (void)NanaBox::AcknowledgeNativeCheckpointFile(registry,intent,destination);
        return winrt::to_string(destination);
    }
    void ValidateStorage(NanaBox::VirtualMachineConfiguration& config)
    {
        NanaBox::NormalizeScsiTopology(config);
        if(!config.AdditionalHcsSettings.empty())
            throw winrt::hresult_not_implemented(L"Expert HCS devices require a checkpoint capability audit before capture.");
        if(config.Gpu.AssignmentMode!=NanaBox::GpuAssignmentMode::Disabled)
            throw winrt::hresult_not_implemented(L"Disable GPU assignment before native checkpoint capture.");
        bool disk=false;
        for(auto const& device:config.ScsiDevices)
        {
            if(device.Type==NanaBox::ScsiDeviceType::PhysicalDevice)
                throw winrt::hresult_not_implemented(L"Physical passthrough disks cannot be checkpointed.");
            if(device.Type==NanaBox::ScsiDeviceType::VirtualDisk)
            {if(device.Path.empty())throw winrt::hresult_invalid_argument();(void)NanaBox::QueryCheckpointDisk(Absolute(device.Path));disk=true;}
        }
        if(!disk)throw winrt::hresult_invalid_argument(L"A checkpoint needs at least one supported virtual disk.");
    }
    void EnsureNoPending(NanaBox::CheckpointCatalogStore const& store)
    {if(store.ReadOperation().Exists)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"Recover the pending checkpoint journal before starting the VM or another operation.");}
    Json& Find(Json& catalog,std::string const& id)
    {
        for(auto& entry:catalog.at("Checkpoints"))if(NanaBox::NormalizeCheckpointTreeId(entry.at("Id").get<std::string>())==id)return entry;
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND),L"The checkpoint no longer exists.");
    }
    void PublishConfiguration(std::wstring const& path,std::string const& expected,NanaBox::VirtualMachineConfiguration const& config)
    {::WriteAllTextToUtf8TextFile(path,NanaBox::SerializeConfiguration(config),&expected);}
}

NanaBox::NativeCheckpointCoordinator::NativeCheckpointCoordinator(std::wstring const& path)
    :ConfigurationPath(::GetAbsolutePath(path)),Store(ConfigurationPath){}

nlohmann::json NanaBox::NativeCheckpointCoordinator::List()const
{
    auto catalog=Store.Read().Value;auto pending=Store.ReadOperation();
    catalog["PendingOperation"]=pending.Exists?pending.Value:Json(nullptr);return catalog;
}

NanaBox::NativeCheckpointResult NanaBox::NativeCheckpointCoordinator::CaptureStopped(
    std::string const& name,CheckpointPolicy const& policy,NativeCheckpointConsistency consistency,std::optional<std::uint64_t> revision,
    std::optional<std::string> expectedConfigurationContent)
{
    (void)SerializeCheckpointPolicy(policy);
    if(!policy.Enabled||name.empty()||name.size()>4096||name.find('\0')!=std::string::npos)throw winrt::hresult_invalid_argument();
    auto expected=::ReadAllTextFromUtf8TextFile(ConfigurationPath);auto original=DeserializeConfiguration(expected);
    if(expectedConfigurationContent&&expected!=*expectedConfigurationContent)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The configuration changed before checkpoint capture. Reload it before retrying.");
    Ownership owner(original.Name);
    CheckpointArtifactRegistry().EnrollConfiguration(ConfigurationPath,CheckpointArtifactWorkingDirectory());
    if(::ReadAllTextFromUtf8TextFile(ConfigurationPath)!=expected)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The configuration changed while acquiring checkpoint ownership.");
    EnsureNoPending(Store);ValidateStorage(original);
    if(consistency==NativeCheckpointConsistency::SavedExecutionState&&
        (policy.Mode!=CheckpointMode::Standard||original.SaveStateFile.empty()))
        throw winrt::hresult_invalid_argument(L"Standard running capture requires a saved execution state.");
    if(consistency==NativeCheckpointConsistency::GuestQuiesced&&policy.Mode!=CheckpointMode::Production)
        throw winrt::hresult_invalid_argument(L"Guest-quiesced capture requires production mode.");
    auto catalog=Store.Read();
    if(revision&&catalog.Value.at("Revision").get<std::uint64_t>()!=*revision)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The checkpoint catalog changed; refresh before continuing.");
    auto id=Guid();
    Json payload={{"CheckpointId",id},{"OriginalConfiguration",Json::parse(expected)},{"ExpectedConfigurationContent",expected},
        {"Consistency",consistency==NativeCheckpointConsistency::Offline?"Offline":consistency==NativeCheckpointConsistency::SavedExecutionState?"SavedExecutionState":"GuestQuiesced"},
        {"CreatedDisks",Json::array()},{"ArtifactReferenceProtocol",1}};
    CheckpointStorageLocation storage(ConfigurationPath,policy.Location,Store.Directory());
    auto operation=Store.BeginOperation(catalog,"Create",payload);
    Directory directory(storage.Path+L"\\Capture-"+winrt::to_hstring(id).c_str());
    auto frozen=original,next=original;
    auto operationId=operation.Value.at("Id").get<std::string>();CheckpointArtifactRegistry artifacts;
    try
    {
    frozen.GuestStateFile=CopyState(original.GuestStateFile,directory,L"Guest.vmgs",ConfigurationPath,operationId,storage.Path,CheckpointArtifactKind::GuestState);
    frozen.RuntimeStateFile=CopyState(original.RuntimeStateFile,directory,L"Runtime.vmrs",ConfigurationPath,operationId,storage.Path,CheckpointArtifactKind::RuntimeState);
    // A production cut may use temporary RAM solely to continue the original
    // running guest. Its retained checkpoint configuration never contains RAM.
    // The active next configuration keeps the temporary source until Start()
    // consumes it; that is not a production restore payload.
    frozen.SaveStateFile=policy.Mode==CheckpointMode::Production?std::string():CopyState(original.SaveStateFile,directory,L"Memory.vmrs",ConfigurationPath,operationId,storage.Path,CheckpointArtifactKind::MemoryState);
    }
    catch(winrt::hresult_error const& error)
    {if(error.code()==HRESULT_FROM_WIN32(ERROR_DISK_FULL)||error.code()==HRESULT_FROM_WIN32(ERROR_HANDLE_DISK_FULL))(void)Store.AdvanceOperation(operation,"WaitingForSpace",payload);throw;}
    Json disks=Json::array();
    for(std::size_t i=0;i<original.ScsiDevices.size();++i)
    {
        auto const& device=original.ScsiDevices[i];if(device.Type!=ScsiDeviceType::VirtualDisk)continue;
        auto parent=Absolute(device.Path);auto information=QueryCheckpointDisk(parent);
        auto child=directory.File(L"Current-"+std::to_wstring(i)+(information.StorageType==VIRTUAL_STORAGE_TYPE_DEVICE_VHD?L".vhd":L".vhdx"));
        Json intent={{"ControllerId",device.ControllerId},{"Location",device.Location},{"Parent",winrt::to_string(parent)},
            {"ParentInfo",DiskInfo(information)},{"Child",winrt::to_string(child)}};
        payload["CreatedDisks"].push_back(intent);operation=Store.AdvanceOperation(operation,"CreatingDisks",payload);
        try
        {
            RequireCheckpointAvailableSpace(child,64ull*1024*1024);
            auto creation=artifacts.BeginCreation(ConfigurationPath,operationId,storage.Path,child,CheckpointArtifactKind::VirtualDisk,{{parent,CheckpointArtifactKind::VirtualDisk}});
            auto created=CreateCheckpointDiskChild(parent,child,true);(void)AcknowledgeNativeCheckpointFile(artifacts,creation,child,created.BackingIdentity);intent["ChildInfo"]=DiskInfo(created);
        }
        catch(winrt::hresult_error const& error)
        {if(error.code()==HRESULT_FROM_WIN32(ERROR_DISK_FULL)||error.code()==HRESULT_FROM_WIN32(ERROR_HANDLE_DISK_FULL))(void)Store.AdvanceOperation(operation,"WaitingForSpace",payload);throw;}
        payload["CreatedDisks"].back()=intent;operation=Store.AdvanceOperation(operation,"DisksCreated",payload);
        frozen.ScsiDevices[i].Path=winrt::to_string(parent);next.ScsiDevices[i].Path=winrt::to_string(child);disks.push_back(intent);
    }
    auto record=Json{{"Id",id},{"ParentId",catalog.Value.value("CurrentParentId",std::string())},{"Name",name},{"CreatedUtc",Time()},
        {"Mode",CheckpointModeName(policy.Mode)},{"Automatic",policy.Automatic},{"Consistency",payload.at("Consistency")},
        {"Configuration",Json::parse(SerializeConfiguration(frozen))},{"Disks",disks}};
    payload["NextConfiguration"]=Json::parse(SerializeConfiguration(next));payload["Checkpoint"]=record;
    operation=Store.AdvanceOperation(operation,"PublishingConfiguration",payload);
    CheckpointArtifactStore::Guard publication;
    PublishConfiguration(ConfigurationPath,expected,next);
    operation=Store.AdvanceOperation(operation,"ConfigurationPublished",payload);
    auto updated=catalog.Value;updated["Checkpoints"].push_back(record);updated["CurrentParentId"]=id;updated["ActiveDisks"]=disks;
    auto published=PublishCheckpointArtifactOperation(ConfigurationPath,Store,catalog,operation,std::move(updated));
    return {id,published.Value,std::move(next)};
}

NanaBox::NativeCheckpointResult NanaBox::NativeCheckpointCoordinator::RestoreStopped(std::string const& requested,std::optional<std::uint64_t> revision)
{
    auto id=NormalizeCheckpointTreeId(requested);auto expected=::ReadAllTextFromUtf8TextFile(ConfigurationPath);
    auto current=DeserializeConfiguration(expected);Ownership owner(current.Name);EnsureNoPending(Store);
    CheckpointArtifactRegistry().EnrollConfiguration(ConfigurationPath,CheckpointArtifactWorkingDirectory());
    auto catalog=Store.Read();
    if(revision&&catalog.Value.at("Revision").get<std::uint64_t>()!=*revision)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The checkpoint catalog changed; refresh before continuing.");
    auto record=Find(catalog.Value,id);auto frozen=DeserializeConfiguration(record.at("Configuration").dump());ValidateStorage(frozen);
    if(frozen.Name!=current.Name)throw winrt::hresult_access_denied(L"Checkpoint identity does not match this VM.");
    CheckpointStorageLocation storage(ConfigurationPath,current.HasCheckpointSettings?current.CheckpointSettings.Location:std::string(),Store.Directory());
    auto operation=Store.BeginOperation(catalog,"Restore",{{"CheckpointId",id},{"ExpectedConfigurationContent",expected},{"CreatedDisks",Json::array()},{"ArtifactReferenceProtocol",1}});
    auto payload=operation.Value.at("Payload");
    Directory directory(storage.Path+L"\\Restore-"+winrt::to_hstring(Guid()).c_str());
    auto next=frozen;next.HasCheckpointSettings=current.HasCheckpointSettings;next.CheckpointSettings=current.CheckpointSettings;Json active=Json::array();
    auto operationId=operation.Value.at("Id").get<std::string>();CheckpointArtifactRegistry artifacts;
    try
    {
    next.GuestStateFile=CopyState(frozen.GuestStateFile,directory,L"Guest.vmgs",ConfigurationPath,operationId,storage.Path,CheckpointArtifactKind::GuestState);
    next.RuntimeStateFile=CopyState(frozen.RuntimeStateFile,directory,L"Runtime.vmrs",ConfigurationPath,operationId,storage.Path,CheckpointArtifactKind::RuntimeState);
    next.SaveStateFile=CopyState(frozen.SaveStateFile,directory,L"Memory.vmrs",ConfigurationPath,operationId,storage.Path,CheckpointArtifactKind::MemoryState);
    }
    catch(winrt::hresult_error const& error)
    {if(error.code()==HRESULT_FROM_WIN32(ERROR_DISK_FULL)||error.code()==HRESULT_FROM_WIN32(ERROR_HANDLE_DISK_FULL))(void)Store.AdvanceOperation(operation,"WaitingForSpace",payload);throw;}
    for(auto const& disk:record.at("Disks"))
    {
        auto parent=disk.at("Parent").get<std::string>();VerifyDisk(parent,disk.at("ParentInfo"));bool found=false;
        for(std::size_t i=0;i<next.ScsiDevices.size();++i)
        {
            auto& device=next.ScsiDevices[i];
            if(device.ControllerId!=disk.at("ControllerId").get<std::string>()||
                device.Location!=disk.at("Location").get<std::uint32_t>())continue;
            auto info=ParseDisk(disk.at("ParentInfo"));auto child=directory.File(L"Current-"+std::to_wstring(i)+(info.StorageType==VIRTUAL_STORAGE_TYPE_DEVICE_VHD?L".vhd":L".vhdx"));
            payload["CreatedDisks"].push_back({{"Parent",parent},{"Child",winrt::to_string(child)}});
            operation=Store.AdvanceOperation(operation,"CreatingDisks",payload);
            try
            {
                RequireCheckpointAvailableSpace(child,64ull*1024*1024);
                auto creation=artifacts.BeginCreation(ConfigurationPath,operationId,storage.Path,child,CheckpointArtifactKind::VirtualDisk,{{Absolute(parent),CheckpointArtifactKind::VirtualDisk}});
                auto created=CreateCheckpointDiskChild(Absolute(parent),child,true);(void)AcknowledgeNativeCheckpointFile(artifacts,creation,child,created.BackingIdentity);device.Path=winrt::to_string(child);
                auto binding=disk;binding["Child"]=device.Path;binding["ChildInfo"]=DiskInfo(created);active.push_back(binding);found=true;break;
            }
            catch(winrt::hresult_error const& error)
            {if(error.code()==HRESULT_FROM_WIN32(ERROR_DISK_FULL)||error.code()==HRESULT_FROM_WIN32(ERROR_HANDLE_DISK_FULL))(void)Store.AdvanceOperation(operation,"WaitingForSpace",payload);throw;}
        }
        if(!found)throw winrt::hresult_access_denied(L"Checkpoint disk address is missing from its saved configuration.");
    }
    payload["NextConfiguration"]=Json::parse(SerializeConfiguration(next));payload["ActiveDisks"]=active;operation=Store.AdvanceOperation(operation,"PublishingConfiguration",payload);
    CheckpointArtifactStore::Guard publication;
    PublishConfiguration(ConfigurationPath,expected,next);operation=Store.AdvanceOperation(operation,"ConfigurationPublished",payload);
    auto updated=catalog.Value;updated["CurrentParentId"]=id;updated["ActiveDisks"]=active;auto published=PublishCheckpointArtifactOperation(ConfigurationPath,Store,catalog,operation,std::move(updated));
    return {id,published.Value,std::move(next)};
}

NanaBox::NativeCheckpointResult NanaBox::NativeCheckpointCoordinator::RemoveCurrentLeafStopped(std::string const& requested,std::optional<std::uint64_t> revision)
{
    return ConsolidateCurrentNativeCheckpointStopped(ConfigurationPath,requested,revision);
}
NanaBox::NativeCheckpointResult NanaBox::NativeCheckpointCoordinator::RecoverStopped(std::optional<std::uint64_t> revision,
    std::optional<std::string> expectedCaptureConfigurationContent)
{
    auto content=::ReadAllTextFromUtf8TextFile(ConfigurationPath);auto current=DeserializeConfiguration(content);
    if(expectedCaptureConfigurationContent&&DeserializeConfiguration(*expectedCaptureConfigurationContent).Name!=current.Name)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The saved runtime configuration belongs to another VM identity.");
    Ownership owner(current.Name);
    CheckpointArtifactRegistry().EnrollConfiguration(ConfigurationPath,CheckpointArtifactWorkingDirectory());
    if(::ReadAllTextFromUtf8TextFile(ConfigurationPath)!=content)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The configuration changed while acquiring checkpoint recovery ownership.");
    auto catalog=Store.Read();auto operation=Store.ReadOperation();
    if(expectedCaptureConfigurationContent)
    {
        // Automatic continuation may recover only the capture transaction
        // derived from its own saved runtime, never an unrelated disk edit.
        bool matches=operation.Exists?
            operation.Value.value("Kind",std::string())=="Create"&&
                operation.Value.at("Payload").value("ExpectedConfigurationContent",std::string())==*expectedCaptureConfigurationContent:
            content==*expectedCaptureConfigurationContent;
        if(!matches)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"The configuration or checkpoint transaction changed outside this saved runtime. Automatic continuation was refused.");
    }
    if(revision&&catalog.Value.at("Revision").get<std::uint64_t>()!=*revision)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The checkpoint catalog changed; refresh before continuing.");
    if(!operation.Exists)return {"",catalog.Value,std::move(current)};
    auto payload=operation.Value.at("Payload");auto id=payload.at("CheckpointId").get<std::string>();
    auto kind=operation.Value.at("Kind").get<std::string>();
    if(kind=="Consolidate")return RecoverNativeCheckpointConsolidationStopped(ConfigurationPath,revision);
    if(kind=="RemoveGraph")return RecoverNativeCheckpointGraphStopped(ConfigurationPath,
        revision.value_or(catalog.Value.at("Revision").get<std::uint64_t>()));
    auto before=payload.at("ExpectedConfigurationContent").get<std::string>();
    auto beforeConfig=DeserializeConfiguration(before);
    if(beforeConfig.Name!=current.Name)throw winrt::hresult_access_denied(L"Recovery VM identity changed.");
    auto next=payload.contains("NextConfiguration")?DeserializeConfiguration(payload.at("NextConfiguration").dump()):beforeConfig;
    auto nextContent=std::string("\xEF\xBB\xBF")+SerializeConfiguration(next);
    if(content!=before&&content!=nextContent)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The configuration changed outside the pending checkpoint transaction.");
    if(next.Name!=current.Name)throw winrt::hresult_access_denied(L"Recovered checkpoint configuration changed the VM identity.");
    if(catalog.Value.value("LastOperationId",std::string())==operation.Value.at("Id").get<std::string>())
    {CheckpointArtifactStore::Guard publication;Store.CompleteOperation(operation);CompleteCheckpointArtifactPublication(ConfigurationPath,operation);return {id,catalog.Value,std::move(current)};}
    auto updated=catalog.Value;
    if(kind=="Delete")
        throw winrt::hresult_not_implemented(
            L"The pending deletion needs ownership-aware consolidation recovery. Its files and journal were retained; an ambiguous merge was not retried.");
    if(payload.contains("NextConfiguration"))
    {
        if(kind=="Create")
        {
            auto const& record=payload.at("Checkpoint");
            for(auto const& disk:payload.at("CreatedDisks"))
            {VerifyDisk(disk.at("Parent").get<std::string>(),disk.at("ParentInfo"));VerifyDisk(disk.at("Child").get<std::string>(),disk.at("ChildInfo"));}
            updated["Checkpoints"].push_back(record);updated["CurrentParentId"]=id;updated["ActiveDisks"]=record.at("Disks");
        }
        else if(kind=="Restore")
        {updated["CurrentParentId"]=id;updated["ActiveDisks"]=payload.at("ActiveDisks");}
        else throw winrt::hresult_access_denied(L"Unknown checkpoint recovery operation.");
    }
    else
    {
        // Create/restore never mutate parent disks. Before a complete resulting
        // configuration exists, publish a no-op catalog revision and preserve
        // orphan outputs for a later explicit, provenance-checked cleanup.
        if(kind!="Create"&&kind!="Restore")throw winrt::hresult_access_denied();
        next=beforeConfig;
    }
    CheckpointArtifactStore::Guard publication;
    if(content!=std::string("\xEF\xBB\xBF")+SerializeConfiguration(next))PublishConfiguration(ConfigurationPath,content,next);
    operation=Store.AdvanceOperation(operation,"ConfigurationPublished",payload);
    auto published=PublishCheckpointArtifactOperation(ConfigurationPath,Store,catalog,operation,std::move(updated));
    return {id,published.Value,std::move(next)};
}
