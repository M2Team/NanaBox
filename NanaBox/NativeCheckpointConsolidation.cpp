#include "pch.h"
#include "NativeCheckpointConsolidation.h"
#include "ConfigurationManager.h"
#include "CheckpointDiskConsolidation.h"
#include "CheckpointStorageLocation.h"
#include "CheckpointTree.h"
#include "NativeCheckpointRequest.h"
#include "RuntimeControl.h"
#include "ScsiTopology.h"
#include "HostCompute.h"
#include "CheckpointArtifactNative.h"
#include <computecore.h>

namespace
{
    using Json=nlohmann::json;
    struct Owner
    {
        winrt::handle Mutex;
        explicit Owner(std::string const& name)
        {
            Mutex.attach(::CreateMutexW(nullptr,FALSE,NanaBox::RuntimeVmMutexName(name).c_str()));winrt::check_pointer(Mutex.get());
            auto wait=::WaitForSingleObject(Mutex.get(),0);
            if(wait==WAIT_TIMEOUT)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"The VM is owned by another runtime.");
            if(wait!=WAIT_OBJECT_0&&wait!=WAIT_ABANDONED)winrt::throw_last_error();
            NanaBox::HcsSystem system;auto status=::HcsOpenComputeSystem(winrt::to_hstring(name).c_str(),GENERIC_ALL,system.put());
            if(SUCCEEDED(status))
            {::ReleaseMutex(Mutex.get());Mutex.close();throw winrt::hresult_illegal_method_call(L"Release the HCS runtime before consolidating checkpoints.");}
            if(status!=HCS_E_SYSTEM_NOT_FOUND){::ReleaseMutex(Mutex.get());Mutex.close();winrt::check_hresult(status);}
        }
        ~Owner(){if(Mutex)::ReleaseMutex(Mutex.get());}
    };
    std::string NewId()
    {GUID value{};winrt::check_hresult(::CoCreateGuid(&value));return winrt::to_string(::FromGuid(value));}
    Json Describe(NanaBox::CheckpointDiskInformation const& value)
    {return {{"Identifier",winrt::to_string(::FromGuid(value.Identifier))},{"BackingIdentity",value.BackingIdentity},
        {"VirtualSize",value.VirtualSize},{"PhysicalSize",value.PhysicalSize},{"StorageType",value.StorageType},{"SectorSize",value.SectorSize}};}
    NanaBox::CheckpointDiskInformation Parse(Json const& value)
    {return {winrt::guid(value.at("Identifier").get<std::string>()),value.at("BackingIdentity").get<std::string>(),
        value.at("VirtualSize").get<std::uint64_t>(),value.at("PhysicalSize").get<std::uint64_t>(),
        value.at("StorageType").get<std::uint32_t>(),value.at("SectorSize").get<std::uint32_t>()};}
    std::wstring Absolute(std::string const& path){return ::GetAbsolutePath(winrt::to_hstring(path).c_str());}
    void Verify(std::string const& path,Json const& expected)
    {
        if(!NanaBox::CheckpointConsolidation::Same(NanaBox::QueryCheckpointDisk(Absolute(path)),Parse(expected)))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"A consolidation disk identity changed.");
    }
    void RequireRevision(NanaBox::CheckpointCatalogSnapshot const& catalog,std::optional<std::uint64_t> revision)
    {
        if(revision&&catalog.Value.at("Revision").get<std::uint64_t>()!=*revision)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The checkpoint catalog changed; refresh before continuing.");
    }
    void ValidateConfiguration(NanaBox::VirtualMachineConfiguration& configuration)
    {
        NanaBox::NormalizeScsiTopology(configuration);
        if(!configuration.SaveStateFile.empty())throw winrt::hresult_not_implemented(
            L"Resume and shut down this saved VM before consolidating its active disks; saved execution state was retained.");
        if(!configuration.AdditionalHcsSettings.empty()||configuration.Gpu.AssignmentMode!=NanaBox::GpuAssignmentMode::Disabled)
            throw winrt::hresult_not_implemented(L"Expert HCS or assigned GPU devices require a consolidation capability audit.");
        for(auto const& disk:configuration.ScsiDevices)if(disk.Type==NanaBox::ScsiDeviceType::PhysicalDevice)
            throw winrt::hresult_not_implemented(L"Physical passthrough disks cannot be consolidated.");
    }
    struct OutputDirectory
    {
        std::wstring Path;winrt::file_handle Guard;
        explicit OutputDirectory(std::wstring path):Path(std::move(path))
        {
            NanaBox::CheckpointArtifacts::CreationSecurity security;
            if(!::CreateDirectoryW(Path.c_str(),&security.Attributes)&&::GetLastError()!=ERROR_ALREADY_EXISTS)winrt::throw_last_error();
            Guard.attach(::CreateFileW(Path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
                nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            if(!Guard)winrt::throw_last_error();FILE_ATTRIBUTE_TAG_INFO value{};
            winrt::check_bool(::GetFileInformationByHandleEx(Guard.get(),FileAttributeTagInfo,&value,sizeof(value)));
            if(!(value.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)||(value.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))throw winrt::hresult_access_denied();
        }
    };
    Json Leaf(Json const& catalog,std::string const& id)
    {
        auto layout=NanaBox::BuildCheckpointTree(NanaBox::ParseCheckpointTreeEntries(catalog.at("Checkpoints")),catalog.value("CurrentParentId",std::string()));
        auto children=layout.Children.find(id);
        if(layout.CurrentParentId!=id||!layout.Entries.count(id)||(children!=layout.Children.end()&&!children->second.empty()))
            throw winrt::hresult_illegal_method_call(L"Select the current leaf checkpoint before consolidating.");
        for(auto const& item:catalog.at("Checkpoints"))if(NanaBox::NormalizeCheckpointTreeId(item.at("Id").get<std::string>())==id)return item;
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
    }
    NanaBox::NativeCheckpointResult Continue(std::wstring const& path,NanaBox::CheckpointCatalogStore const& store,
        NanaBox::CheckpointCatalogSnapshot const& catalog,NanaBox::CheckpointCatalogSnapshot operation,
        std::string const& content)
    {
        auto payload=operation.Value.at("Payload");auto id=payload.at("CheckpointId").get<std::string>();
        if(operation.Value.at("Kind")!="Consolidate")throw winrt::hresult_access_denied();
        auto original=NanaBox::DeserializeConfiguration(payload.at("ExpectedConfigurationContent").get<std::string>());
        if(catalog.Value.value("LastOperationId",std::string())==operation.Value.at("Id").get<std::string>())
        {NanaBox::CheckpointArtifactStore::Guard publication;store.CompleteOperation(operation);NanaBox::CompleteCheckpointArtifactPublication(path,operation);return {id,catalog.Value,NanaBox::DeserializeConfiguration(content)};}
        if(operation.Value.at("BaseRevision")!=catalog.Value.at("Revision"))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        auto leaf=Leaf(catalog.Value,id);ValidateConfiguration(original);
        auto next=original;
        NanaBox::CheckpointStorageLocation storage(path,original.HasCheckpointSettings?original.CheckpointSettings.Location:std::string(),store.Directory());
        auto directoryPath=storage.Path+L"\\Consolidate-"+winrt::to_hstring(operation.Value.at("Id").get<std::string>()).c_str();
        OutputDirectory directory(directoryPath);
        if(!payload.contains("NextConfiguration"))
        {
            if(content!=payload.at("ExpectedConfigurationContent").get<std::string>())
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The active configuration changed before consolidation completed.");
            for(auto& intent:payload.at("Outputs"))
            {
                Verify(intent.at("Source").get<std::string>(),intent.at("SourceInfo"));
                if(intent.contains("TargetInfo")){Verify(intent.at("Target").get<std::string>(),intent.at("TargetInfo"));continue;}
                if(intent.contains("Target"))payload["RetainedPartialOutputs"].push_back(intent.at("Target"));
                auto information=Parse(intent.at("SourceInfo"));
                auto target=directory.Path+L"\\Disk-"+winrt::to_hstring(NewId()).c_str()+
                    (information.StorageType==VIRTUAL_STORAGE_TYPE_DEVICE_VHD?L".vhd":L".vhdx");
                intent["Target"]=winrt::to_string(target);operation=store.AdvanceOperation(operation,"CopyingDisks",payload);
                try
                {
                    auto source=Absolute(intent.at("Source").get<std::string>());
                    NanaBox::RequireCheckpointDiskCopySpace(source,target);NanaBox::CheckpointArtifactRegistry artifacts;
                    auto creation=artifacts.BeginCreation(path,operation.Value.at("Id").get<std::string>(),storage.Path,target,NanaBox::CheckpointArtifactKind::VirtualDisk,{{source,NanaBox::CheckpointArtifactKind::VirtualDisk}});
                    auto created=NanaBox::CheckpointConsolidation::CreateStandalone(source,target,information);
                    (void)NanaBox::AcknowledgeNativeCheckpointFile(artifacts,creation,target,created.BackingIdentity);
                    intent["TargetInfo"]=Describe(created);operation=store.AdvanceOperation(operation,"DiskCopied",payload);
                }
                catch(winrt::hresult_error const& error)
                {
                    if(error.code()==HRESULT_FROM_WIN32(ERROR_DISK_FULL)||error.code()==HRESULT_FROM_WIN32(ERROR_HANDLE_DISK_FULL))
                        (void)store.AdvanceOperation(operation,"WaitingForSpace",payload);
                    throw;
                }
            }
            Json active=Json::array();
            for(auto const& output:payload.at("Outputs"))
            {
                auto index=output.at("Index").get<std::size_t>();auto& disk=next.ScsiDevices.at(index);
                if(disk.Type!=NanaBox::ScsiDeviceType::VirtualDisk||disk.Path!=output.at("OriginalPath").get<std::string>())throw winrt::hresult_access_denied();
                disk.Path=output.at("Target").get<std::string>();active.push_back({{"ControllerId",disk.ControllerId},{"Location",disk.Location},
                    {"Standalone",disk.Path},{"StandaloneInfo",output.at("TargetInfo")}});
            }
            auto updated=catalog.Value;auto& checkpoints=updated.at("Checkpoints");
            for(auto item=checkpoints.begin();item!=checkpoints.end();++item)
                if(NanaBox::NormalizeCheckpointTreeId(item->at("Id").get<std::string>())==id){checkpoints.erase(item);break;}
            updated["CurrentParentId"]=NanaBox::NormalizeCheckpointParentId(leaf.at("ParentId").get<std::string>());
            updated["ActiveDisks"]=std::move(active);
            if(!updated.contains("RetiredCheckpointFiles"))updated["RetiredCheckpointFiles"]=Json::array();
            updated["RetiredCheckpointFiles"].push_back({{"Checkpoint",leaf},{"SourceDisks",payload.at("Outputs")},
                {"PartialOutputs",payload.at("RetainedPartialOutputs")},{"FilesDeleted",false}});
            payload["NextConfiguration"]=Json::parse(NanaBox::SerializeConfiguration(next));payload["NextCatalog"]=std::move(updated);
            operation=store.AdvanceOperation(operation,"PreparedConfigurationSwitch",payload);
        }
        else next=NanaBox::DeserializeConfiguration(payload.at("NextConfiguration").dump());
        for(auto const& output:payload.at("Outputs"))Verify(output.at("Target").get<std::string>(),output.at("TargetInfo"));
        auto nextContent=std::string("\xEF\xBB\xBF")+NanaBox::SerializeConfiguration(next);
        if(content!=payload.at("ExpectedConfigurationContent").get<std::string>()&&content!=nextContent)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The configuration changed outside the consolidation journal.");
        NanaBox::CheckpointArtifactStore::Guard publication;
        if(content!=nextContent)::WriteAllTextToUtf8TextFile(path,NanaBox::SerializeConfiguration(next),&content);
        operation=store.AdvanceOperation(operation,"ConfigurationPublished",payload);
        auto published=NanaBox::PublishCheckpointArtifactOperation(path,store,catalog,operation,payload.at("NextCatalog"));
        return {id,published.Value,std::move(next)};
    }
}

NanaBox::NativeCheckpointResult NanaBox::ConsolidateCurrentNativeCheckpointStopped(std::wstring const& configurationPath,
    std::string const& requested,std::optional<std::uint64_t> revision)
{
    auto path=::GetAbsolutePath(configurationPath);auto content=::ReadAllTextFromUtf8TextFile(path);
    auto configuration=DeserializeConfiguration(content);Owner owner(configuration.Name);ValidateConfiguration(configuration);
    CheckpointArtifactRegistry().EnrollConfiguration(path,CheckpointArtifactWorkingDirectory());
    CheckpointCatalogStore store(path);auto catalog=store.Read();RequireRevision(catalog,revision);
    if(store.ReadOperation().Exists)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"Recover the pending checkpoint operation first.");
    auto id=CanonicalNativeCheckpointId(requested);(void)Leaf(catalog.Value,id);Json outputs=Json::array();
    for(std::size_t index=0;index<configuration.ScsiDevices.size();++index)
    {
        auto const& disk=configuration.ScsiDevices[index];if(disk.Type!=ScsiDeviceType::VirtualDisk)continue;
        auto source=Absolute(disk.Path);outputs.push_back({{"Index",index},{"OriginalPath",disk.Path},{"Source",winrt::to_string(source)},
            {"SourceInfo",Describe(QueryCheckpointDisk(source))}});
    }
    if(outputs.empty())throw winrt::hresult_invalid_argument(L"There are no virtual disks to consolidate.");
    auto operation=store.BeginOperation(catalog,"Consolidate",{{"CheckpointId",id},{"ExpectedConfigurationContent",content},
        {"Outputs",std::move(outputs)},{"RetainedPartialOutputs",Json::array()},{"ArtifactReferenceProtocol",1}});
    return Continue(path,store,catalog,std::move(operation),content);
}

NanaBox::NativeCheckpointResult NanaBox::RecoverNativeCheckpointConsolidationStopped(std::wstring const& configurationPath,
    std::optional<std::uint64_t> revision)
{
    auto path=::GetAbsolutePath(configurationPath);auto content=::ReadAllTextFromUtf8TextFile(path);auto current=DeserializeConfiguration(content);
    Owner owner(current.Name);CheckpointArtifactRegistry().EnrollConfiguration(path,CheckpointArtifactWorkingDirectory());CheckpointCatalogStore store(path);auto catalog=store.Read();RequireRevision(catalog,revision);auto operation=store.ReadOperation();
    if(!operation.Exists)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND),L"No consolidation journal is pending.");
    if(operation.Value.at("Kind")!="Consolidate")throw winrt::hresult_access_denied(L"A legacy operation cannot become a consolidation operation.");
    auto before=DeserializeConfiguration(operation.Value.at("Payload").at("ExpectedConfigurationContent").get<std::string>());
    if(before.Name!=current.Name)throw winrt::hresult_access_denied(L"The consolidation VM identity changed.");
    return Continue(path,store,catalog,std::move(operation),content);
}
