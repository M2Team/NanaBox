// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "pch.h"
#include "NativeCheckpointGraph.h"
#include "CheckpointDiskConsolidation.h"
#include "CheckpointStorageLocation.h"
#include "ConfigurationManager.h"
#include "NativeCheckpointRequest.h"
#include "RuntimeControl.h"
#include "ScsiTopology.h"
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
            if(wait==WAIT_TIMEOUT)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
            if(wait!=WAIT_OBJECT_0&&wait!=WAIT_ABANDONED)winrt::throw_last_error();
            NanaBox::HcsSystem system;auto status=::HcsOpenComputeSystem(winrt::to_hstring(name).c_str(),GENERIC_ALL,system.put());
            if(status==HCS_E_SYSTEM_NOT_FOUND)return;
            ::ReleaseMutex(Mutex.get());Mutex.close();
            if(SUCCEEDED(status))throw winrt::hresult_illegal_method_call(L"Stop and release the VM before changing its checkpoint tree.");
            winrt::check_hresult(status);
        }
        ~Owner(){if(Mutex)::ReleaseMutex(Mutex.get());}
    };
    std::wstring Absolute(std::string const& path){return ::GetAbsolutePath(winrt::to_hstring(path).c_str());}
    std::string Id(){GUID value{};winrt::check_hresult(::CoCreateGuid(&value));return winrt::to_string(::FromGuid(value));}
    Json Describe(NanaBox::CheckpointDiskInformation const& value)
    {return {{"Identifier",winrt::to_string(::FromGuid(value.Identifier))},{"BackingIdentity",value.BackingIdentity},
        {"VirtualSize",value.VirtualSize},{"PhysicalSize",value.PhysicalSize},{"StorageType",value.StorageType},{"SectorSize",value.SectorSize}};}
    NanaBox::CheckpointDiskInformation Parse(Json const& value)
    {return {winrt::guid(value.at("Identifier").get<std::string>()),value.at("BackingIdentity").get<std::string>(),
        value.at("VirtualSize").get<std::uint64_t>(),value.at("PhysicalSize").get<std::uint64_t>(),
        value.at("StorageType").get<std::uint32_t>(),value.at("SectorSize").get<std::uint32_t>()};}
    void Verify(std::string const& path,Json const& expected)
    {
        if(!NanaBox::CheckpointConsolidation::Same(NanaBox::QueryCheckpointDisk(Absolute(path)),Parse(expected)))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"A checkpoint graph disk identity changed.");
    }
    void Current(std::wstring const& path,std::string const& expected)
    {if(::ReadAllTextFromUtf8TextFile(path)!=expected)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The configuration changed outside the checkpoint graph operation.");}
    void Revision(NanaBox::CheckpointCatalogSnapshot const& catalog,std::uint64_t expected)
    {if(catalog.Value.at("Revision").get<std::uint64_t>()!=expected)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));}
    void Validate(NanaBox::VirtualMachineConfiguration& configuration,std::string const& name)
    {
        if(configuration.Name!=name)throw winrt::hresult_access_denied(L"A checkpoint belongs to another VM.");
        NanaBox::NormalizeScsiTopology(configuration);
        // No execution-state path, GPU binding or expert creation document is
        // rewritten here. Physical disks have no file-copy consolidation model.
        for(auto const& disk:configuration.ScsiDevices)if(disk.Type==NanaBox::ScsiDeviceType::PhysicalDevice)
            throw winrt::hresult_not_implemented(L"Physical passthrough disks need an independent checkpoint dependency model.");
    }
    Json Stamp(HANDLE file)
    {
        FILE_BASIC_INFO basic{};FILE_STANDARD_INFO standard{};
        winrt::check_bool(::GetFileInformationByHandleEx(file,FileBasicInfo,&basic,sizeof(basic)));
        winrt::check_bool(::GetFileInformationByHandleEx(file,FileStandardInfo,&standard,sizeof(standard)));
        return {{"LastWriteTime",basic.LastWriteTime.QuadPart},{"ChangeTime",basic.ChangeTime.QuadPart},{"Length",standard.EndOfFile.QuadPart}};
    }
    struct Pins
    {
        std::vector<NanaBox::CheckpointConsolidation::Source> Files;
        std::set<std::string> Known;
        Json Add(std::string const& source)
        {
            Json result=Json::array();std::set<std::string> chain;winrt::guid parentId{};
            for(auto path=Absolute(source);;)
            {
                NanaBox::CheckpointConsolidation::Source file(path);
                if(parentId!=winrt::guid{}&&file.Identity.Identifier!=parentId)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                if(!chain.emplace(file.Identity.BackingIdentity).second||chain.size()>256)throw winrt::hresult_invalid_argument(L"Invalid checkpoint disk dependency chain.");
                result.push_back({{"Path",winrt::to_string(path)},{"Info",Describe(file.Identity)},{"Stamp",Stamp(file.Guard.get())}});
                auto disk=NanaBox::CheckpointConsolidation::Open(path);
                auto subtype=NanaBox::CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_PROVIDER_SUBTYPE).ProviderSubtype;
                if(Known.emplace(file.Identity.BackingIdentity).second)Files.emplace_back(std::move(file));
                if(Files.size()>65536)throw winrt::hresult_invalid_argument(L"Checkpoint dependency graph exceeds its bound.");
                if(subtype==2||subtype==3)break;
                if(subtype!=4)throw winrt::hresult_not_implemented();
                parentId=winrt::guid(NanaBox::CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_PARENT_IDENTIFIER).ParentIdentifier);
                if(parentId==winrt::guid{})throw winrt::hresult_invalid_argument();
                path=NanaBox::CheckpointConsolidation::Parent(disk.get());
            }
            return result;
        }
    };
    Json Prepare(std::string const& content,Json const& catalog,std::string const& id,bool subtree)
    {
        auto configuration=NanaBox::DeserializeConfiguration(content);Validate(configuration,configuration.Name);
        auto removal=NanaBox::PlanNativeCheckpointGraphRemoval(catalog,id,subtree);
        Json payload={{"CheckpointId",id},{"IncludeDescendants",subtree},{"ExpectedConfigurationContent",content},
            {"RemovedIds",removal.Removed},{"Outputs",Json::array()},{"RetainedExecutionState",Json::array()},
            {"RetainedPartialOutputs",Json::array()},{"NextCatalog",std::move(removal.Catalog)},{"ArtifactReferenceProtocol",1}};
        std::map<std::string,std::size_t> outputs;Pins preparation;
        auto bind=[&](std::string const& source,Json binding)
        {
            auto chain=preparation.Add(source);auto information=Parse(chain.front().at("Info"));
            // Active storage becomes writable when the VM starts. A frozen
            // snapshot must never share that newly published writable file.
            auto key=information.BackingIdentity+(binding.at("CheckpointId").get<std::string>().empty()?":active":":snapshot");
            auto found=outputs.find(key);
            if(found==outputs.end())
            {
                auto index=payload.at("Outputs").size();outputs.emplace(key,index);
                payload["Outputs"].push_back({{"Source",winrt::to_string(Absolute(source))},{"SourceInfo",Describe(information)},
                    {"SourceChain",std::move(chain)},{"Bindings",Json::array()}});
                found=outputs.find(key);
            }
            payload["Outputs"].at(found->second)["Bindings"].push_back(std::move(binding));
        };
        for(auto const& record:payload.at("NextCatalog").at("Checkpoints"))
        {
            auto frozen=NanaBox::DeserializeConfiguration(record.at("Configuration").dump());Validate(frozen,configuration.Name);
            auto recordId=NanaBox::CanonicalNativeCheckpointId(record.at("Id").get<std::string>());
            if(!frozen.SaveStateFile.empty())
            {
                payload["RetainedExecutionState"].push_back({{"CheckpointId",recordId},{"Configuration",record.at("Configuration")},
                    {"Disks",record.at("Disks")},{"Reason","Saved execution state retains its original disk and state bindings"}});
                continue;
            }
            for(std::size_t index=0;index<record.at("Disks").size();++index)
            {
                auto const& disk=record.at("Disks").at(index);auto source=disk.at("Parent").get<std::string>();Verify(source,disk.at("ParentInfo"));
                bool matched=false;
                for(auto const& device:frozen.ScsiDevices)if(device.ControllerId==disk.at("ControllerId").get<std::string>()&&device.Location==disk.at("Location").get<std::uint32_t>())
                {if(device.Type!=NanaBox::ScsiDeviceType::VirtualDisk||::_wcsicmp(Absolute(device.Path).c_str(),Absolute(source).c_str()))throw winrt::hresult_access_denied();matched=true;break;}
                if(!matched)throw winrt::hresult_access_denied(L"A checkpoint disk binding is missing from its saved configuration.");
                bind(source,{{"CheckpointId",recordId},{"DiskIndex",index}});
            }
        }
        if(configuration.SaveStateFile.empty())
        {
            for(std::size_t index=0;index<configuration.ScsiDevices.size();++index)
                if(configuration.ScsiDevices[index].Type==NanaBox::ScsiDeviceType::VirtualDisk)
                    bind(configuration.ScsiDevices[index].Path,{{"CheckpointId",""},{"DeviceIndex",index}});
        }
        else payload["RetainedExecutionState"].push_back({{"CheckpointId",""},{"Configuration",Json::parse(NanaBox::SerializeConfiguration(configuration))},
            {"Disks",catalog.value("ActiveDisks",Json::array())},{"Reason","Active saved execution state retains its exact disk and state bindings"}});
        for(auto& retained:payload.at("RetainedExecutionState"))
        {
            auto frozen=NanaBox::DeserializeConfiguration(retained.at("Configuration").dump());retained["DiskChains"]=Json::array();
            for(auto const& disk:frozen.ScsiDevices)if(disk.Type==NanaBox::ScsiDeviceType::VirtualDisk)
                retained["DiskChains"].push_back({{"Path",disk.Path},{"Chain",preparation.Add(disk.Path)}});
        }
        payload["OriginalCheckpoints"]=catalog.at("Checkpoints");
        if(payload.dump().size()>4*1024*1024)throw winrt::hresult_invalid_argument(L"Checkpoint graph transaction exceeds the protected journal budget.");
        return payload;
    }
    NanaBox::NativeCheckpointResult Continue(std::wstring const& path,NanaBox::CheckpointCatalogStore const& store,
        NanaBox::CheckpointCatalogSnapshot const& catalog,NanaBox::CheckpointCatalogSnapshot operation,std::string const& content)
    {
        if(operation.Value.at("Kind")!="RemoveGraph")throw winrt::hresult_access_denied();
        auto payload=operation.Value.at("Payload");auto id=payload.at("CheckpointId").get<std::string>();
        if(catalog.Value.value("LastOperationId",std::string())==operation.Value.at("Id").get<std::string>())
        {NanaBox::CheckpointArtifactStore::Guard publication;store.CompleteOperation(operation);NanaBox::CompleteCheckpointArtifactPublication(path,operation);return {id,catalog.Value,NanaBox::DeserializeConfiguration(content)};}
        if(operation.Value.at("BaseRevision")!=catalog.Value.at("Revision"))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        auto original=NanaBox::DeserializeConfiguration(payload.at("ExpectedConfigurationContent").get<std::string>());
        auto next=original;Pins pins;
        for(auto const& output:payload.at("Outputs"))
        {
            if(pins.Add(output.at("Source").get<std::string>())!=output.at("SourceChain"))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"A source chain changed since checkpoint graph preparation; partial copies were retained.");
            Verify(output.at("Source").get<std::string>(),output.at("SourceInfo"));
        }
        // A RAM checkpoint's paths and disks are never rebound. Holding all of
        // those chains also prevents accidental writes during this transaction.
        for(auto const& retained:payload.at("RetainedExecutionState"))
        {
            for(auto const& chain:retained.at("DiskChains"))if(pins.Add(chain.at("Path").get<std::string>())!=chain.at("Chain"))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"A saved execution state's disk dependency changed.");
        }
        if(!payload.contains("NextConfiguration"))
        {
            if(content!=payload.at("ExpectedConfigurationContent").get<std::string>())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            NanaBox::CheckpointStorageLocation storage(path,original.HasCheckpointSettings?original.CheckpointSettings.Location:std::string(),store.Directory());
            auto directory=storage.Path+L"\\RemoveGraph-"+winrt::to_hstring(operation.Value.at("Id").get<std::string>()).c_str();
            NanaBox::CheckpointArtifacts::CreationSecurity security;
            if(!::CreateDirectoryW(directory.c_str(),&security.Attributes)&&::GetLastError()!=ERROR_ALREADY_EXISTS)winrt::throw_last_error();
            // Pin the output directory against replacement while the virtual
            // disk API consumes child filenames.
            winrt::file_handle outputDirectory(::CreateFileW(directory.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
                nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            if(!outputDirectory)winrt::throw_last_error();FILE_ATTRIBUTE_TAG_INFO tag{};
            winrt::check_bool(::GetFileInformationByHandleEx(outputDirectory.get(),FileAttributeTagInfo,&tag,sizeof(tag)));
            if(!(tag.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)||(tag.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))throw winrt::hresult_access_denied();
            for(auto& output:payload.at("Outputs"))
            {
                Current(path,content);
                if(output.contains("TargetInfo"))
                {if(pins.Add(output.at("Target").get<std::string>())!=output.at("TargetChain"))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));Verify(output.at("Target").get<std::string>(),output.at("TargetInfo"));continue;}
                if(output.contains("Target"))payload["RetainedPartialOutputs"].push_back(output.at("Target"));
                auto info=Parse(output.at("SourceInfo"));auto target=directory+L"\\Disk-"+winrt::to_hstring(Id()).c_str()+
                    (info.StorageType==VIRTUAL_STORAGE_TYPE_DEVICE_VHD?L".vhd":L".vhdx");
                output["Target"]=winrt::to_string(target);operation=store.AdvanceOperation(operation,"CopyingGraphDisks",payload);
                try
                {
                    auto source=Absolute(output.at("Source").get<std::string>());NanaBox::RequireCheckpointDiskCopySpace(source,target);NanaBox::CheckpointArtifactRegistry artifacts;
                    auto creation=artifacts.BeginCreation(path,operation.Value.at("Id").get<std::string>(),storage.Path,target,NanaBox::CheckpointArtifactKind::VirtualDisk,{{source,NanaBox::CheckpointArtifactKind::VirtualDisk}});
                    auto created=NanaBox::CheckpointConsolidation::CreateStandalone(source,target,info);
                    (void)NanaBox::AcknowledgeNativeCheckpointFile(artifacts,creation,target,created.BackingIdentity);output["TargetInfo"]=Describe(created);
                    output["TargetChain"]=pins.Add(output.at("Target").get<std::string>());
                    operation=store.AdvanceOperation(operation,"GraphDiskCopied",payload);
                }
                catch(winrt::hresult_error const& error)
                {
                    if(error.code()==HRESULT_FROM_WIN32(ERROR_DISK_FULL)||error.code()==HRESULT_FROM_WIN32(ERROR_HANDLE_DISK_FULL))
                        (void)store.AdvanceOperation(operation,"WaitingForSpace",payload);
                    throw;
                }
            }
            Json active=Json::array();
            for(auto const& output:payload.at("Outputs"))for(auto const& binding:output.at("Bindings"))
            {
                auto target=output.at("Target").get<std::string>();auto checkpoint=binding.at("CheckpointId").get<std::string>();
                if(checkpoint.empty())
                {
                    auto& disk=next.ScsiDevices.at(binding.at("DeviceIndex").get<std::size_t>());disk.Path=target;
                    active.push_back({{"ControllerId",disk.ControllerId},{"Location",disk.Location},{"Standalone",target},{"StandaloneInfo",output.at("TargetInfo")}});
                    continue;
                }
                bool found=false;
                for(auto& record:payload.at("NextCatalog").at("Checkpoints"))if(NanaBox::CanonicalNativeCheckpointId(record.at("Id").get<std::string>())==checkpoint)
                {
                    auto& disk=record.at("Disks").at(binding.at("DiskIndex").get<std::size_t>());
                    auto frozen=NanaBox::DeserializeConfiguration(record.at("Configuration").dump());
                    for(auto& device:frozen.ScsiDevices)if(device.ControllerId==disk.at("ControllerId").get<std::string>()&&device.Location==disk.at("Location").get<std::uint32_t>())device.Path=target;
                    disk["Parent"]=target;disk["ParentInfo"]=output.at("TargetInfo");disk.erase("Child");disk.erase("ChildInfo");
                    record["Configuration"]=Json::parse(NanaBox::SerializeConfiguration(frozen));found=true;break;
                }
                if(!found)throw winrt::hresult_access_denied();
            }
            if(original.SaveStateFile.empty())payload["NextCatalog"]["ActiveDisks"]=std::move(active);
            if(!payload.at("NextCatalog").contains("RetiredCheckpointFiles"))payload["NextCatalog"]["RetiredCheckpointFiles"]=Json::array();
            payload["NextCatalog"]["RetiredCheckpointFiles"].push_back({{"OperationId",operation.Value.at("Id")},{"RemovedIds",payload.at("RemovedIds")},
                {"OriginalCheckpoints",payload.at("OriginalCheckpoints")},{"OriginalConfiguration",Json::parse(NanaBox::SerializeConfiguration(original))},
                {"SourceDisks",payload.at("Outputs")},{"ExecutionStateDependencies",payload.at("RetainedExecutionState")},
                {"PartialOutputs",payload.at("RetainedPartialOutputs")},{"FilesDeleted",false}});
            payload["NextConfiguration"]=Json::parse(NanaBox::SerializeConfiguration(next));
            operation=store.AdvanceOperation(operation,"PreparedGraphSwitch",payload);
        }
        else next=NanaBox::DeserializeConfiguration(payload.at("NextConfiguration").dump());
        for(auto const& output:payload.at("Outputs"))
        {if(pins.Add(output.at("Target").get<std::string>())!=output.at("TargetChain"))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));Verify(output.at("Target").get<std::string>(),output.at("TargetInfo"));}
        auto nextContent=std::string("\xEF\xBB\xBF")+NanaBox::SerializeConfiguration(next);
        if(content!=payload.at("ExpectedConfigurationContent").get<std::string>()&&content!=nextContent)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        Current(path,content);
        NanaBox::CheckpointArtifactStore::Guard publication;
        if(content!=nextContent)::WriteAllTextToUtf8TextFile(path,NanaBox::SerializeConfiguration(next),&content);
        Current(path,nextContent);operation=store.AdvanceOperation(operation,"GraphConfigurationPublished",payload);
        auto published=NanaBox::PublishCheckpointArtifactOperation(path,store,catalog,operation,payload.at("NextCatalog"));
        return {id,published.Value,std::move(next)};
    }
}

NanaBox::NativeCheckpointResult NanaBox::RemoveNativeCheckpointGraphStopped(std::wstring const& configurationPath,
    std::string const& requested,bool subtree,std::uint64_t revision)
{
    auto path=::GetAbsolutePath(configurationPath);auto content=::ReadAllTextFromUtf8TextFile(path);auto configuration=DeserializeConfiguration(content);
    Owner owner(configuration.Name);CheckpointArtifactRegistry().EnrollConfiguration(path,CheckpointArtifactWorkingDirectory());Current(path,content);CheckpointCatalogStore store(path);auto catalog=store.Read();Revision(catalog,revision);
    if(store.ReadOperation().Exists)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"Recover the pending checkpoint operation first.");
    auto id=CanonicalNativeCheckpointId(requested);auto payload=Prepare(content,catalog.Value,id,subtree);Current(path,content);
    auto operation=store.BeginOperation(catalog,"RemoveGraph",std::move(payload));return Continue(path,store,catalog,std::move(operation),content);
}
NanaBox::NativeCheckpointResult NanaBox::RecoverNativeCheckpointGraphStopped(std::wstring const& configurationPath,std::uint64_t revision)
{
    auto path=::GetAbsolutePath(configurationPath);auto content=::ReadAllTextFromUtf8TextFile(path);auto current=DeserializeConfiguration(content);
    Owner owner(current.Name);CheckpointArtifactRegistry().EnrollConfiguration(path,CheckpointArtifactWorkingDirectory());Current(path,content);CheckpointCatalogStore store(path);auto catalog=store.Read();Revision(catalog,revision);auto operation=store.ReadOperation();
    if(!operation.Exists||operation.Value.at("Kind")!="RemoveGraph")throw winrt::hresult_illegal_method_call(L"No checkpoint graph removal is pending.");
    if(DeserializeConfiguration(operation.Value.at("Payload").at("ExpectedConfigurationContent").get<std::string>()).Name!=current.Name)throw winrt::hresult_access_denied();
    return Continue(path,store,catalog,std::move(operation),content);
}
