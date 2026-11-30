#pragma once
#include "VirtualMachineSettingsPage.h"
#include "CheckpointArtifactRequest.h"
#include "GpuDeploymentMock.h"
#include "../GuestTool/GuestLinuxInstallationOptions.h"
#include <Mile.Json.h>
#include <map>
#include <mutex>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <thread>
#include <chrono>

namespace NanaBox
{
    inline std::shared_ptr<SettingsHostOperations> MakeSettingsHostMock(std::wstring RuntimeConfigurationPath = {})
    {
        using Json = nlohmann::json;
        struct State
        {
            std::mutex Mutex;
            std::vector<HostNetworkInfo> Networks;
            Json Switches = Json::array();
            Json HostNics = Json::array();
            Json Creators = Json::array();
            Json Machines = Json::array();
            Json HcsNamespaceProfiles = Json::array();
            std::uint64_t HcsNamespaceRevision = 0;
            std::map<std::string, Json> HcnObjects;
            std::map<std::string, Json> Checkpoints;
            std::map<std::string, Json> Firewall;
            std::map<std::string, std::vector<char>> GuestFiles;
            std::int64_t GuestClock = 1800000000000ll;
            bool Plan9Mounted = true;
            bool VirtualSmbMounted = true;
            std::string Plan9MountPoint = "/media/Projects";
            std::string RuntimeConfigurationPath;
            std::string RuntimeMachineId = "00000000-0000-0000-0000-000000000001";
            std::string RuntimeMachineName = "Synthetic guest filesystem approval fixture";
            Json GuestFilesystemApproval = nullptr;
            std::uint64_t ArtifactRevision=1;
            bool ArtifactPresent=true;
            Json CpuGroups=Json::array({Json{{"GroupId","00000000-0000-0000-0000-000000000027"},
                {"Affinity",{{"LogicalProcessorCount",2},{"LogicalProcessors",Json::array({0,1})}}},
                {"GroupProperties",Json::array({Json{{"PropertyCode",0x10000},{"PropertyValue",65536}}})}}});
        };
        auto Data = std::make_shared<State>();
        if (!RuntimeConfigurationPath.empty())
            Data->RuntimeConfigurationPath = winrt::to_string(winrt::hstring(RuntimeConfigurationPath));
        auto Operations = std::make_shared<SettingsHostOperations>();
        auto GpuInstalled=std::make_shared<bool>(true);
        Operations->GuestGpuMaintenance=[Data,GpuInstalled](std::string const& input)
        {
            std::lock_guard lock(Data->Mutex);auto request=Json::parse(input);auto action=request.at("Action").get<std::string>();
            auto settings=request.at("Settings");std::string id="00000000000000000000000000000033",boot="00000000-0000-4000-8000-000000000033";
            std::string revision(64,*GpuInstalled?'4':'5'),manifest(64,'3');
            if(action=="Query")return Json{{"Version",1},{"Success",true},{"Synthetic",true},{"ReadOnly",true},{"Installed",true},{"BootId",boot},
                {"MutationEnabled",true},{"ActivePackageId",*GpuInstalled?id:""},{"ControlRevision",revision},{"TransactionPending",false},{"Offset",0},{"NextOffset",1},{"Complete",true},
                {"Packages",Json::array({Json{{"PackageId",id},{"ManifestRevision",manifest},{"Active",*GpuInstalled},{"Files",2},{"Bytes",4096},{"TargetOs","Linux"},{"Architecture","amd64"},{"FileHashesVerified",false}}})}}.dump();
            if(settings.at("ExpectedBootId")!=boot)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            if(action=="Verify")return Json{{"Success",true},{"Synthetic",true},{"ReadOnly",true},{"BootId",boot},{"PackageId",id},{"FileHashesVerified",true},{"FilesVerified",2},{"GpuWorkloadTested",false}}.dump();
            if(action!="Deactivate"&&action!="Recover")throw winrt::hresult_invalid_argument();
            if(settings.at("ExpectedControlRevision")!=revision)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            if(action=="Deactivate")*GpuInstalled=false;
            return Json{{"Success",true},{"Synthetic",true},{"BootId",boot},{"OperationNonce",settings.at("OperationNonce")},{"PackageFilesDeleted",false},{"FilesystemWritten",false}}.dump();
        };
        Operations->LinuxGuestProfileExport=[](std::string const& profile)
        {auto options=GuestLinux::InstallationOptions::Parse(Json::parse(profile));return Json{{"Success",true},{"Synthetic",true},{"Profile",options.Describe()}}.dump();};
        Operations->CheckpointArtifactAction=[Data](std::string const& input)
        {
            auto request=ParseCheckpointArtifactRequest(Json::parse(input));std::lock_guard lock(Data->Mutex);
            constexpr char id[]="00000000-0000-0000-0000-000000000026";
            if(request.Action==CheckpointArtifactAction::Analyze)
                return Json{{"Version",1},{"Success",true},{"Synthetic",true},{"LedgerRevision",Data->ArtifactRevision},{"CensusComplete",true},
                    {"IncompleteReasons",Json::array()},{"ReclaimableCount",Data->ArtifactPresent?1:0},{"EstimatedBytes",Data->ArtifactPresent?1048576:0},
                    {"Candidates",Data->ArtifactPresent?Json::array({Json{{"Id",id},{"Kind","VirtualDisk"},{"Bytes",1048576}}}):Json::array()},
                    {"Retained",Json::array()}}.dump();
            Json results=Json::array();
            if(request.Action==CheckpointArtifactAction::Reclaim)
            {
                if(request.ExpectedLedgerRevision!=Data->ArtifactRevision)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                if(request.Artifacts.size()!=1||request.Artifacts.front()!=id)throw winrt::hresult_invalid_argument();
                results.push_back({{"Id",id},{"Outcome",Data->ArtifactPresent?"Deleted":"AlreadyDeleted"}});Data->ArtifactPresent=false;++Data->ArtifactRevision;
            }
            return Json{{"Version",1},{"Success",true},{"Synthetic",true},{"LedgerRevision",Data->ArtifactRevision},{"Results",results},{"RefreshRequired",true}}.dump();
        };
        Operations->GuestFilesystemMaintenance=[](std::string const& action)
        {
            if(action!="Repair"&&action!="Uninstall")throw winrt::hresult_invalid_argument();
            return Json{{"Version",1},{"Success",true},{"Action",action},{"Synthetic",true},
                {"InstalledFilesRetained",true},{"RuntimeServiceRemoved",false},{"GuestApprovalsChanged",false}}.dump(2);
        };
        Operations->RuntimeServiceAction = [Data](std::string const& Input) -> std::string
        {
            // Only the explicit configuration-editor fixture gets an in-memory
            // registration. Other mocks report a missing test service and must
            // never fall through to the real machine catalog.
            if (Data->RuntimeConfigurationPath.empty())
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_SERVICE_DOES_NOT_EXIST));
            using Json = nlohmann::json;
            auto Request = Json::parse(Input);
            std::lock_guard Lock(Data->Mutex);
            auto Action = Request.at("Action").get<std::string>();
            auto Id = Data->RuntimeMachineId;
            if (Action == "List")
            {
                return Json{{"Success", true}, {"Version", 1}, {"Machines", Json::array({Json{
                    {"Id", Id}, {"Name", Data->RuntimeMachineName},
                    {"SourcePath", Data->RuntimeConfigurationPath},
                    {"GuestFilesystemApproval", Data->GuestFilesystemApproval}}})}}.dump();
            }
            if (Action != "ApproveGuestFilesystemAccess" && Action != "RevokeGuestFilesystemAccess")
                throw winrt::hresult_invalid_argument(L"Unsupported synthetic runtime-service action.");
            if (Request.at("Id").get<std::string>() != Id)
                throw winrt::hresult_invalid_argument(L"Unexpected synthetic runtime-service identity.");
            auto Expected = Request.at("ExpectedRevision");
            auto Current = Data->GuestFilesystemApproval.is_null() ? std::uint64_t{} :
                NanaBox::GuestFilesystemApprovalRevision(Data->GuestFilesystemApproval.at("Revision"));
            if (NanaBox::GuestFilesystemApprovalRevision(Expected) != Current)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            NanaBox::GuestFilesystemAccessConfiguration Access;
            if (Action == "ApproveGuestFilesystemAccess")
            {
                Access = NanaBox::ToGuestFilesystemAccess(Request.at("Access"));
                if (!Access.Enabled)
                    throw winrt::hresult_invalid_argument(L"Synthetic approval requires enabled guest filesystem access.");
            }
            Data->GuestFilesystemApproval = NanaBox::UpdateGuestFilesystemApproval(
                Data->GuestFilesystemApproval, Expected, Access);
            return Json{{"Success", true}, {"Id", Id},
                {"GuestFilesystemApproval", Data->GuestFilesystemApproval}, {"Applied", false}}.dump();
        };
        Operations->NetworkDiagnostics = [](bool Retry)
        {
            return winrt::to_hstring(Json{{"Success", true}, {"Mode", "VmNetwork"},
                {"RetryRequested", Retry}}.dump(2));
        };
        Operations->ExternalAction = [](winrt::hstring const& Action, std::wstring const& Path)
        {
            if (Action != L"OpenConfiguration" && Action != L"Reference")
                throw winrt::hresult_invalid_argument();
            if (Action == L"OpenConfiguration" && Path.empty())
                throw winrt::hresult_invalid_argument();
            return winrt::to_hstring(Json{{"Success", true}, {"Operation", winrt::to_string(Action)},
                {"Path", winrt::to_string(Path)}}.dump(2));
        };
        Operations->GuestAction = [Data](std::string const& Action, std::wstring const& Path,
            std::string const& Name, bool Overwrite, std::shared_ptr<std::atomic<bool>> const& Cancellation)
        {
            if (Name == "cancel-test.bin")
            {
                auto Deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                while (!Cancellation->load() && std::chrono::steady_clock::now() < Deadline)
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                if (Cancellation->load()) throw winrt::hresult_error(E_ABORT);
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
            }
            std::lock_guard Lock(Data->Mutex);
            Json Result = Json::object();
            if (Action == "VirtualSmbShares" || Action == "VirtualSmbMount" || Action == "VirtualSmbUnmount")
            {
                if (Action != "VirtualSmbShares")
                {
                    if (Name != "Projects") throw winrt::hresult_invalid_argument();
                    Data->VirtualSmbMounted = Action == "VirtualSmbMount";
                }
                Result = {{"Backend", "VirtualSmb"}, {"Mounted", true}, {"VirtualSmbEnabled", true},
                    {"VirtualSmbShares", Json::array({
                    Json{{"Name", "Projects"}, {"Target", "C:\\ProgramData\\NanaBox Guest Shares\\Projects"},
                        {"ReadOnly", true}, {"Available", true}, {"Mounted", Data->VirtualSmbMounted},
                         {"Suppressed", !Data->VirtualSmbMounted}}})}, {"Plan9Enabled", true},
                    {"Shares", Json::array({Json{{"Name", "Projects"}, {"MountPoint", "C:\\ProgramData\\NanaBox Guest 9P\\Projects"},
                        {"Mounted", Data->Plan9Mounted}}})}};
            }
            else if (Action == "Plan9Shares" || Action == "Plan9Mount" || Action == "Plan9Unmount")
            {
                if (Action != "Plan9Shares")
                {
                    if (Name != "Projects") throw winrt::hresult_invalid_argument();
                    Data->Plan9Mounted = Action == "Plan9Mount";
                    if (Data->Plan9Mounted) Data->Plan9MountPoint = Path.empty() ? "/media/Projects" : winrt::to_string(Path);
                }
                Result = {{"Shares", Json::array({Json{{"Name", "Projects"}, {"MountPoint", Data->Plan9MountPoint},
                    {"Mounted", Data->Plan9Mounted}}})}};
            }
            else if(Action=="GuestLifecycle")
                Result={{"ReadOnly",true},{"Supported",true},{"InitProcess","init"},{"SuggestedServiceBackend","manual"},
                    {"TransportConnectionTested",false},{"ShutdownConfirmed",false},{"ShutdownCommandExecuted",false}};
            else if (Action == "TimeQuery" || Action == "TimeSync")
            {
                if (Action == "TimeSync") Data->GuestClock = 1800000000123ll;
                Result = {{"UnixMilliseconds", Data->GuestClock}, {"ClockSetEnabled", true},
                    {"GuestOffsetMilliseconds", Action == "TimeQuery" ? 123 : 0}};
            }
            else if (Action == "FileUpload")
            {
                if (!Overwrite && Data->GuestFiles.count(Name)) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_FILE_EXISTS));
                std::ifstream Input(std::filesystem::path(Path), std::ios::binary);
                if (!Input) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
                std::vector<char> Bytes((std::istreambuf_iterator<char>(Input)), std::istreambuf_iterator<char>());
                if (Input.bad()) throw winrt::hresult_error(E_FAIL);
                Result = {{"Name", Name}, {"Size", Bytes.size()}};
                Data->GuestFiles[Name] = std::move(Bytes);
            }
            else if (Action == "FileDownload")
            {
                auto It = Data->GuestFiles.find(Name);
                if (It == Data->GuestFiles.end()) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
                if (!Overwrite && std::filesystem::exists(std::filesystem::path(Path)))
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_FILE_EXISTS));
                std::ofstream Output(std::filesystem::path(Path), std::ios::binary | std::ios::trunc);
                if (!Output) throw winrt::hresult_error(E_FAIL);
                Output.write(It->second.data(), static_cast<std::streamsize>(It->second.size()));
                Output.close();
                if (!Output) throw winrt::hresult_error(E_FAIL);
                Result = {{"Name", Name}, {"Size", It->second.size()}};
            }
            else throw winrt::hresult_invalid_argument();
            return Json{{"Success", true}, {"ResourceType", Action}, {"Data", Result}}.dump(2);
        };
        auto NewId = []()
        {
            GUID Id{};
            winrt::check_hresult(::CoCreateGuid(&Id));
            wchar_t Text[40]{};
            winrt::check_bool(::StringFromGUID2(Id, Text, ARRAYSIZE(Text)) != 0);
            return winrt::to_string(winrt::hstring(Text));
        };
        Operations->EnumerateNetworks = [Data]()
        {
            std::lock_guard Lock(Data->Mutex);
            return Data->Networks;
        };
        Operations->CreateNetwork = [Data, NewId](winrt::hstring const& Name, bool Firewall,
            winrt::hstring const& CustomSettings)
        {
            auto Properties = Json::parse(winrt::to_string(BuildManagedNetworkSettings(Name, Firewall, CustomSettings)));
            auto FullName = winrt::to_hstring(Properties["Name"].get<std::string>());
            auto Type = winrt::to_hstring(Properties["Type"].get<std::string>());
            unsigned Flags = Properties["Flags"].get<unsigned>();
            std::lock_guard Lock(Data->Mutex);
            for (auto const& Network : Data->Networks)
                if (_wcsicmp(Network.Name.c_str(), FullName.c_str()) == 0)
                    throw winrt::hresult_error(E_FAIL, L"Network name already exists.");
            auto Id = NewId();
            Properties["Id"] = Id;
            Data->Networks.push_back({winrt::guid(Id), FullName, Type, Flags, winrt::to_hstring(Properties.dump())});
        };
        Operations->QueryNetwork = [Data](winrt::guid const& Id)
        {
            std::lock_guard Lock(Data->Mutex);
            for (auto const& Network : Data->Networks) if (Network.Id == Id) return Network;
            throw winrt::hresult_error(E_FAIL, L"Network does not exist.");
        };
        Operations->DeleteNetwork = [Data](winrt::guid const& Id)
        {
            std::lock_guard Lock(Data->Mutex);
            for (auto It = Data->Networks.begin(); It != Data->Networks.end(); ++It)
                if (It->Id == Id) { Data->Networks.erase(It); return; }
            throw winrt::hresult_error(E_FAIL, L"Network does not exist.");
        };
        Operations->Manage = [Data, NewId](winrt::hstring const& Command, winrt::hstring const& Arguments)
        {
            std::lock_guard Lock(Data->Mutex);
            auto A = Json::parse(winrt::to_string(Arguments));
            auto Action = winrt::to_string(Command);
            if(Action.starts_with("HcsNamespace"))
            {
                auto capabilities=Json{{"ScopedWorkflowExportsPresent",true},{"HostOperationVerified",false},
                    {"NamespaceIsSecurityBoundary",false},{"GlobalFallbackForScopedRequests",false}};
                if(Action=="HcsNamespaceCapabilities")return winrt::to_hstring(Json{{"Version",1},{"Success",true},{"Synthetic",true},{"Capabilities",capabilities}}.dump());
                bool list=Action=="HcsNamespaceProfiles",inventory=Action=="HcsNamespaceInventory";
                if(!list)
                {
                    if(A.at("ExpectedRevision").get<std::uint64_t>()!=Data->HcsNamespaceRevision)
                        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                    if(Action=="HcsNamespaceCreateProfile")
                    {
                        auto name=A.at("Name").get<std::string>();if(name.empty()||name.size()>128)throw winrt::hresult_invalid_argument();
                        Data->HcsNamespaceProfiles.push_back({{"Id",CanonicalNativeCheckpointId(NewId())},{"Name",name}});
                    }
                    else
                    {
                        auto id=A.at("Id").get<std::string>();auto& entries=Data->HcsNamespaceProfiles;
                        auto found=std::find_if(entries.begin(),entries.end(),[&](auto const& item){return item.at("Id")==id;});
                        if((!inventory||!id.empty())&&found==entries.end())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
                        if(Action=="HcsNamespaceRenameProfile")(*found)["Name"]=A.at("Name");
                        else if(Action=="HcsNamespaceForgetProfile")entries.erase(found);
                        else if(!inventory)throw winrt::hresult_invalid_argument();
                    }
                    if(!inventory)++Data->HcsNamespaceRevision;
                }
                if(inventory)return winrt::to_hstring(Json{{"Version",1},{"Success",true},{"Synthetic",true},{"Items",Json::array()},
                    {"NamespaceId",A.at("Id")},{"ProfileRevision",Data->HcsNamespaceRevision},{"VirtualMachinesModified",false}}.dump());
                return winrt::to_hstring(Json{{"Version",1},{"Success",true},{"Synthetic",true},{"Revision",Data->HcsNamespaceRevision},
                    {"Profiles",Data->HcsNamespaceProfiles},{"HcsCapabilities",capabilities},{"HcsNamespaceObjectCreated",false},{"VirtualMachinesModified",false}}.dump());
            }
            if(Action=="GpuDriverPackageAdapters"||Action=="GpuDriverPackageInspect"||Action=="GpuDriverPackageExport")
            {A["Action"]=Action;return winrt::to_hstring(ExecuteGpuDeploymentMock(A).dump());}
            auto Text = [&](char const* Key) { return A.at(Key).get<std::string>(); };
            auto Find = [](Json& List, std::string const& Id)
            {
                for (auto It = List.begin(); It != List.end(); ++It)
                    if (It->at("Id") == Id) return It;
                throw winrt::hresult_error(E_FAIL, L"Mock resource does not exist.");
            };
            auto Name = [&]()
            {
                auto Value = Text("Name");
                if (Value.empty()) throw winrt::hresult_invalid_argument(L"Name is required.");
                return "NanaBox.Managed." + Value;
            };
            auto Result = Json{{"Success", true}};
            if(Action=="CpuGroupInventory")
                return winrt::to_hstring(Json{{"Version",1},{"Success",true},{"Synthetic",true},{"Groups",Data->CpuGroups},
                    {"Topology",{{"LogicalProcessorCount",4},{"LogicalProcessors",Json::array({Json{{"LpIndex",0},{"NodeNumber",0},{"CoreId",0}},
                        Json{{"LpIndex",1},{"NodeNumber",0},{"CoreId",1}},Json{{"LpIndex",2},{"NodeNumber",0},{"CoreId",2}},Json{{"LpIndex",3},{"NodeNumber",0},{"CoreId",3}}})}}}}.dump());
            if(Action.starts_with("CpuGroup"))
            {
                Json group;std::string id;
                if(Action=="CpuGroupCreate")
                {
                    auto const& processors=A.at("Processors");if(!processors.is_array()||processors.empty()||processors.size()>4)throw winrt::hresult_invalid_argument();std::set<std::uint32_t> unique;
                    for(auto const& value:processors)if(!value.is_number_integer()||value.get<std::uint64_t>()>3||!unique.emplace(value.get<std::uint32_t>()).second)throw winrt::hresult_invalid_argument();
                    id=CanonicalNativeCheckpointId(NewId());group={{"GroupId",id},{"Affinity",{{"LogicalProcessorCount",processors.size()},{"LogicalProcessors",processors}}},
                        {"GroupProperties",Json::array({Json{{"PropertyCode",0x10000},{"PropertyValue",65536}}})}};Data->CpuGroups.push_back(group);
                }
                else
                {
                    id=CanonicalNativeCheckpointId(A.at("GroupId").get<std::string>());auto found=Data->CpuGroups.end();
                    for(auto item=Data->CpuGroups.begin();item!=Data->CpuGroups.end();++item)if(item->at("GroupId")==id)found=item;
                    if(found==Data->CpuGroups.end()||*found!=A.at("ExpectedGroup"))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                    if(Action=="CpuGroupDelete")Data->CpuGroups.erase(found);
                    else
                    {
                        auto value=A.at("Value").get<std::uint32_t>();unsigned code=Action=="CpuGroupCapacity"?0x10000:Action=="CpuGroupPriority"?0x20000:Action=="CpuGroupIdleReserve"?0x30000:0;
                        if(!code||(code==0x10000&&value>65536))throw winrt::hresult_invalid_argument();bool replaced=false;
                        for(auto& property:found->at("GroupProperties"))if(property.at("PropertyCode")==code){property["PropertyValue"]=value;replaced=true;}
                        if(!replaced)(*found)["GroupProperties"].push_back({{"PropertyCode",code},{"PropertyValue",value}});group=*found;
                    }
                }
                return winrt::to_hstring(Json{{"Success",true},{"Synthetic",true},{"MutationAccepted",true},{"ReadbackVerified",true},{"GroupId",id},{"Group",group}}.dump());
            }
            if(Action=="HcnEndpointObservation")
            {
                auto id=CanonicalNativeCheckpointId(A.at("Id").get<std::string>());
                return winrt::to_hstring(Json{{"Version",1},{"Success",true},{"ReadOnly",true},{"Synthetic",true},{"Id",id},
                    {"Addresses",{{"Available",true},{"Success",true},{"Data",{{"IPAddresses",Json::array({Json{{"IPAddress","192.0.2.10"},{"PrefixLength",24}}})}}}}},
                    {"Statistics",{{"Available",true},{"Success",true},{"Data",{{"BytesReceived",1024},{"BytesSent",2048}}}}}}.dump());
            }
            if(Action=="HcnGuestPortReservationInventory")
                return winrt::to_hstring(Json{{"Version",1},{"Success",true},{"ReadOnly",true},{"Synthetic",true},{"ObservedCount",1},{"Filtered",false},
                    {"Items",Json::array({Json{{"Protocol","TCP"},{"StartingPort",42000},{"EndingPort",42010},{"Priority",0},{"ReservationType",0},{"SharingFlags",0},{"DeliveryMode",0},
                        {"TargetPartitionId","00000000-0000-0000-0000-000000000027"},{"OwningPartitionId","00000000-0000-0000-0000-000000000001"}}})}}.dump());
            if (Action.starts_with("Hcn"))
            {
                auto Kind = Text("Kind");
                auto& Objects = Data->HcnObjects[Kind];
                if (Objects.is_null())
                    Objects = Json::array({Json{{"Id", NewId()}, {"Kind", Kind}, {"Name", "System resource [read-only]"},
                        {"Managed", false}, {"Properties", Json::object()}}});
                if (Action == "HcnList")
                    Result = {{"Items", Objects}};
                else if (Action == "HcnCreate")
                {
                    auto Id = NewId();
                    auto ResourceName = Kind == "Network" ? Text("Name") : Kind;
                    Objects.push_back({{"Id", Id}, {"Kind", Kind}, {"Name", ResourceName + " [managed]"},
                        {"Managed", true}, {"Properties", A.at("Settings")}});
                    Result = {{"Id", Id}, {"Kind", Kind}};
                }
                else
                {
                    auto Object = Find(Objects, Text("Id"));
                    if (Action == "HcnInspect") Result = *Object;
                    else
                    {
                        if (!Object->value("Managed", false)) throw winrt::hresult_error(E_ACCESSDENIED, L"Resource is read-only.");
                        if (Action == "HcnDelete") Objects.erase(Object);
                        else if (Action == "HcnModify" && Kind != "Route") (*Object)["Properties"] = A.at("Settings");
                        else throw winrt::hresult_invalid_argument();
                        Result = {{"Id", Text("Id")}, {"Kind", Kind}};
                    }
                }
            }
            else if (Action == "HcsInventory")
                Result = Json{{"Items", Json::array({Json{{"Id", "mock-hcs"}, {"SystemType", "VirtualMachine"}, {"State", "Running"}}})}};
            else if (Action == "HcsServiceProperties" || Action == "HcsSystemProperties")
            {
                if (!A.at("Query").is_object()) throw winrt::hresult_invalid_argument();
                if (Action == "HcsSystemProperties" && Text("Id") != "mock-hcs") throw winrt::hresult_invalid_argument();
                Result["Properties"] = Json{{"Query", A.at("Query")},
                    {"Id", Action == "HcsSystemProperties" ? Text("Id") : "mock-service"}};
            }
            else if (Action.starts_with("Vmms"))
            {
                std::string Selected;
                if (Action == "VmmsCreate" || Action == "VmmsImportRegister" || Action == "VmmsImportCopy")
                {
                    auto MachineName = Action == "VmmsCreate" ? Text("Name") : "Imported VM";
                    if (MachineName.empty()) throw winrt::hresult_invalid_argument();
                    Selected = NewId();
                    Data->Machines.push_back(Json{{"Id", Selected}, {"Name", MachineName}, {"State", "Off"},
                        {"Generation", A.value("Generation", 2)}, {"ProcessorCount", 1}, {"MemoryMiB", A.value("MemoryMiB", 2048)},
                        {"Path", A.value("Path", std::string())},
                        {"Devices", Json::array({Json{{"Id", "Service:Heartbeat"}, {"Name", "Heartbeat"}, {"Kind", "Service"}, {"Enabled", true}}})}});
                    Data->Checkpoints[Selected] = Json::array();
                }
                else if (Action != "VmmsList")
                {
                    Selected = Text("Id");
                    auto It = Find(Data->Machines, Selected);
                    auto& Machine = *It;
                    auto& Snapshots = Data->Checkpoints.at(Selected);
                    if (Action == "VmmsStart" || Action == "VmmsResume" || Action == "VmmsRestart") Machine["State"] = "Running";
                    else if (Action == "VmmsShutdown" || Action == "VmmsPowerOff") Machine["State"] = "Off";
                    else if (Action == "VmmsPause") Machine["State"] = "Paused";
                    else if (Action == "VmmsSave") Machine["State"] = "Saved";
                    else if (Action == "VmmsRename") Machine["Name"] = Text("Name");
                    else if (Action == "VmmsSetProcessor") Machine["ProcessorCount"] = A.at("Count");
                    else if (Action == "VmmsSetMemory" || Action == "VmmsStaticMemory")
                    {
                        Machine["MemoryMiB"] = A.at("MemoryMiB");
                        if (Action == "VmmsStaticMemory") Machine["DynamicMemoryEnabled"] = false;
                    }
                    else if (Action == "VmmsDynamicMemory")
                    {
                        if (A.at("MinimumMiB") > A.at("MemoryMiB") || A.at("MemoryMiB") > A.at("MaximumMiB"))
                            throw winrt::hresult_invalid_argument();
                        Machine["DynamicMemoryEnabled"] = true;
                        for (auto Key : {"MinimumMiB", "MemoryMiB", "MaximumMiB", "Buffer", "Priority"}) Machine[Key] = A.at(Key);
                    }
                    else if (Action == "VmmsMigrate")
                    {
                        if (Text("Host").empty()) throw winrt::hresult_invalid_argument();
                        Result["MigratedTo"] = Text("Host");
                        Result["MigratedId"] = Selected;
                        Data->Machines.erase(It);
                        Data->Checkpoints.erase(Selected);
                        Selected.clear();
                    }
                    else if (Action == "VmmsReplicationEnable")
                    {
                        if (Machine.contains("Replication") || Text("Host").empty()) throw winrt::hresult_invalid_argument();
                        Machine["Replication"] = A;
                        Machine["Replication"]["State"] = "ReadyForInitialReplication";
                    }
                    else if (Action == "VmmsReplicationStart" || Action == "VmmsReplicationSuspend" ||
                        Action == "VmmsReplicationResume" || Action == "VmmsReplicationRemove")
                    {
                        auto& Replica = Machine.at("Replication");
                        auto State = Replica.at("State").get<std::string>();
                        if (Action == "VmmsReplicationRemove") Machine.erase("Replication");
                        else if (Action == "VmmsReplicationStart" && State == "ReadyForInitialReplication") Replica["State"] = "Replicating";
                        else if (Action == "VmmsReplicationSuspend" && State == "Replicating") Replica["State"] = "Suspended";
                        else if (Action == "VmmsReplicationResume" && State == "Suspended") Replica["State"] = "Replicating";
                        else throw winrt::hresult_invalid_argument(L"Invalid replication state.");
                    }
                    else if (Action == "VmmsCpuPolicy") Machine["CpuPolicy"] = A;
                    else if (Action == "VmmsSecureBoot") Machine["SecureBoot"] = A;
                    else if (Action == "VmmsAutomaticActions")
                    {
                        Machine["AutomaticStartAction"] = A.at("StartAction");
                        Machine["AutomaticStartDelay"] = A.at("Delay");
                        Machine["AutomaticStopAction"] = A.at("StopAction");
                    }
                    else if (Action == "VmmsCheckpointPolicy")
                    {
                        Machine["CheckpointType"] = A.at("Type");
                        Machine["AutomaticCheckpointsEnabled"] = A.at("Enabled");
                    }
                    else if (Action == "VmmsDeleteSavedState")
                    {
                        if (Machine.at("State") != "Saved") throw winrt::hresult_invalid_argument();
                        Machine["State"] = "Off";
                    }
                    else if (Action == "VmmsLocalKeyProtector" || Action == "VmmsTpmEnable" || Action == "VmmsTpmDisable")
                    {
                        if (Machine.at("Generation") != 2 || Machine.at("State") != "Off")
                            throw winrt::hresult_invalid_argument();
                        bool HasProtector = Machine.value("HasKeyProtector", false);
                        if (Action == "VmmsLocalKeyProtector")
                        {
                            if (HasProtector) throw winrt::hresult_invalid_argument();
                            Machine["HasKeyProtector"] = true;
                        }
                        else
                        {
                            if (Action == "VmmsTpmEnable" && !HasProtector) throw winrt::hresult_invalid_argument();
                            Machine["TpmEnabled"] = Action == "VmmsTpmEnable";
                        }
                    }
                    else if (Action == "VmmsGpuAdd" || Action == "VmmsGpuRemove" || Action == "VmmsGpuQuotas")
                    {
                        if (Machine.at("State") != "Off") throw winrt::hresult_invalid_argument();
                        auto& Devices = Machine.at("Devices");
                        if (Action == "VmmsGpuAdd")
                        {
                            auto Source = Text("GpuId");
                            if (Source != "auto" && Source != "mock-gpu-path") throw winrt::hresult_invalid_argument();
                            Devices.push_back(Json{{"Id", "Gpu:" + NewId()}, {"Name", "GPU partition adapter"},
                                {"Kind", "Gpu"}, {"InstancePath", Source == "auto" ? "mock-gpu-path" : Source},
                                {"Quotas", A.at("Quotas")}});
                        }
                        else
                        {
                            auto Device = Find(Devices, Text("DeviceId"));
                            if (Device->at("Kind") != "Gpu") throw winrt::hresult_invalid_argument();
                            if (Action == "VmmsGpuRemove") Devices.erase(Device);
                            else
                            {
                                if (A.at("Quotas").empty()) throw winrt::hresult_invalid_argument();
                                (*Device)["Quotas"].update(A.at("Quotas"));
                            }
                        }
                    }
                    else if (Action == "VmmsDiskAttach" || Action == "VmmsDvdAdd" || Action == "VmmsNicAdd")
                    {
                        auto& Devices = Machine.at("Devices");
                        std::string Kind = Action == "VmmsDiskAttach" ? "Disk" : Action == "VmmsDvdAdd" ? "Dvd" : "Nic";
                        auto Id = Kind + ":" + NewId();
                        if (Kind == "Nic")
                        {
                            Devices.push_back(Json{{"Id", Id}, {"Name", Text("Name")}, {"Kind", Kind}, {"SwitchName", ""}});
                        }
                        else
                        {
                            auto Number = A.at("ControllerNumber").get<unsigned>();
                            auto Location = A.at("ControllerLocation").get<unsigned>();
                            auto Type = Kind == "Dvd" ? "SCSI" : Text("ControllerType");
                            for (auto const& Device : Devices)
                                if (Device.value("ControllerType", std::string()) == Type &&
                                    Device.value("ControllerNumber", 999u) == Number &&
                                    Device.value("ControllerLocation", 999u) == Location)
                                    throw winrt::hresult_invalid_argument(L"Controller slot is occupied.");
                            Devices.push_back(Json{{"Id", Id}, {"Name", Kind == "Disk" ? Text("Path") : "DVD"},
                                {"Kind", Kind}, {"Path", Text("Path")}, {"ControllerType", Type},
                                {"ControllerNumber", Number}, {"ControllerLocation", Location}});
                        }
                    }
                    else if (Action == "VmmsDiskDetach" || Action == "VmmsDiskQoS" || Action == "VmmsDvdMount" ||
                        Action == "VmmsDvdRemove" || Action == "VmmsNicRemove" || Action == "VmmsNicConnect" ||
                        Action == "VmmsNicDisconnect" || Action == "VmmsNicMac" || Action == "VmmsNicVlan" ||
                        Action == "VmmsNicGuard" || Action == "VmmsNicRename" || Action == "VmmsIntegration")
                    {
                        auto& Devices = Machine.at("Devices");
                        auto Device = Find(Devices, Text("DeviceId"));
                        auto Kind = Device->at("Kind").get<std::string>();
                        if ((Action.starts_with("VmmsDisk") && Kind != "Disk") ||
                            (Action.starts_with("VmmsDvd") && Kind != "Dvd") ||
                            (Action.starts_with("VmmsNic") && Kind != "Nic") ||
                            (Action == "VmmsIntegration" && Kind != "Service")) throw winrt::hresult_invalid_argument();
                        if (Action == "VmmsDiskDetach" || Action == "VmmsDvdRemove" || Action == "VmmsNicRemove")
                            Devices.erase(Device);
                        else if (Action == "VmmsDiskQoS")
                        {
                            (*Device)["MinimumIOPS"] = A.at("MinimumIOPS");
                            (*Device)["MaximumIOPS"] = A.at("MaximumIOPS");
                        }
                        else if (Action == "VmmsDvdMount") (*Device)["Path"] = Text("Path");
                        else if (Action == "VmmsNicConnect")
                        {
                            if (Text("SwitchId") != "8ef4654f-3c3e-46a3-a05d-002c3e702d72") throw winrt::hresult_invalid_argument();
                            (*Device)["SwitchName"] = "Test switch";
                        }
                        else if (Action == "VmmsNicDisconnect") (*Device)["SwitchName"] = "";
                        else if (Action == "VmmsNicMac") (*Device)["MacAddress"] = Text("Mac");
                        else if (Action == "VmmsNicRename") (*Device)["Name"] = Text("Name");
                        else if (Action == "VmmsNicVlan") (*Device)["Vlan"] = A.at("Vlan");
                        else if (Action == "VmmsNicGuard")
                            for (auto Key : {"DhcpGuard", "RouterGuard", "Spoofing"}) (*Device)[Key] = A.at(Key);
                        else if (Action == "VmmsIntegration") (*Device)["Enabled"] = A.at("Enabled");
                    }
                    else if (Action == "VmmsCheckpointCreate")
                        Snapshots.push_back(Json{{"Id", NewId()}, {"Name", Text("Name")}, {"MemoryMiB", Machine["MemoryMiB"]}});
                    else if (Action == "VmmsCheckpointRename") (*Find(Snapshots, Text("CheckpointId")))["Name"] = Text("Name");
                    else if (Action == "VmmsCheckpointExport")
                    {
                        (void)Find(Snapshots, Text("CheckpointId"));
                        Result["ExportedTo"] = Text("Path");
                    }
                    else if (Action == "VmmsCheckpointRestore") Machine["MemoryMiB"] = Find(Snapshots, Text("CheckpointId"))->at("MemoryMiB");
                    else if (Action == "VmmsCheckpointRemove") Snapshots.erase(Find(Snapshots, Text("CheckpointId")));
                    else if (Action == "VmmsMoveStorage") Machine["Path"] = Text("Path");
                    else if (Action == "VmmsExport") Result["ExportedTo"] = Text("Path");
                    else if (Action == "VmmsRemove")
                    {
                        if (Machine["State"] != "Off") throw winrt::hresult_error(E_FAIL, L"VM must be stopped.");
                        Data->Machines.erase(It);
                        Data->Checkpoints.erase(Selected);
                        Selected.clear();
                    }
                    else if (Action != "VmmsInspect") throw winrt::hresult_invalid_argument();
                }
                Result["Items"] = Data->Machines;
                Result["SelectedId"] = Selected.empty() ? Json() : Json(Selected);
                Result["Details"] = Selected.empty() ? Json() : Json{{"VM", *Find(Data->Machines, Selected)},
                    {"Checkpoints", Data->Checkpoints.at(Selected)}, {"Devices", Find(Data->Machines, Selected)->at("Devices")},
                    {"Switches", Json::array({Json{{"Id", "8ef4654f-3c3e-46a3-a05d-002c3e702d72"}, {"Name", "Test switch"}}})},
                    {"PartitionableGpus", Json::array({Json{{"Id", "auto"}, {"Name", "Automatic GPU selection"}},
                        Json{{"Id", "mock-gpu-path"}, {"Name", "Mock partitionable GPU"}}})}};
            }
            else if (Action == "HostSwitchUplinks")
            {
                auto Switch = Find(Data->Switches, Text("Id"));
                if (!Switch->value("EmbeddedTeaming", false)) throw winrt::hresult_invalid_argument();
                (*Switch)["UplinkIds"] = A.at("Adapters");
                Result = {{"Items", Data->HostNics}, {"Switches", Data->Switches}};
            }
            else if (Action == "HostSwitchRename") Find(Data->Switches, Text("Id"))->at("Name") = Name();
            else if (Action.starts_with("HostNic"))
            {
                if (Action == "HostNicCreate")
                {
                    auto Switch = Find(Data->Switches, Text("SwitchId"));
                    Data->HostNics.push_back(Json{{"Id", NewId()}, {"Name", Text("Name")},
                        {"SwitchId", Text("SwitchId")}, {"Switch", Switch->at("Name")}, {"Status", "Up"}, {"AdminStatus", "Up"}, {"AccessVlanId", 0}});
                }
                else if (Action != "HostNicList")
                {
                    auto Nic = Find(Data->HostNics, Text("Id"));
                    if (Action == "HostNicDelete") Data->HostNics.erase(Nic);
                    else if (Action == "HostNicRename") Nic->at("Name") = Text("Name");
                    else if (Action == "HostNicEnable" || Action == "HostNicDisable") { (*Nic)["Status"] = Action == "HostNicEnable" ? "Up" : "Disabled"; (*Nic)["AdminStatus"] = Action == "HostNicEnable" ? "Up" : "Down"; }
                    else if (Action == "HostNicVlan") (*Nic)["AccessVlanId"] = A.at("Vlan");
                    else throw winrt::hresult_invalid_argument();
                }
                Result = {{"Items", Data->HostNics}, {"Switches", Data->Switches}};
            }
            else if (Action == "SwitchList") Result = Data->Switches;
            else if (Action == "AdapterList")
                Result = Json::array({Json{{"Id", "00000000-0000-0000-0000-000000001001"}, {"Name", "Mock Ethernet"}, {"Description", "Mock Ethernet Adapter"}, {"Status", "Up"}},
                    Json{{"Id", "00000000-0000-0000-0000-000000001002"}, {"Name", "Mock Ethernet 2"}, {"Description", "Mock Ethernet Adapter #2"}, {"Status", "Up"}}});
            else if (Action == "CreatorList") Result = Data->Creators;
            else if (Action == "SwitchCreate")
            {
                auto FullName = Name();
                for (auto const& Entry : Data->Switches)
                    if (Entry.at("Name") == FullName)
                        throw winrt::hresult_error(E_FAIL, L"Switch name already exists.");
                auto Type = Text("Type");
                if (Type != "Private" && Type != "Internal" && Type != "External") throw winrt::hresult_invalid_argument();
                if (Type == "External" && Text("Adapter") != "Mock Ethernet") throw winrt::hresult_invalid_argument();
                Data->Switches.push_back(Json{{"Id", NewId()}, {"Name", FullName}, {"Type", Type},
                    {"EmbeddedTeaming", Type == "External" && A.value("Adapters", Json::array()).size() > 1}, {"UplinkIds", A.value("Adapters", Json::array())}});
                Result["Name"] = FullName;
            }
            else if (Action == "SwitchDelete") Data->Switches.erase(Find(Data->Switches, Text("Id")));
            else if (Action == "CreatorRegister")
            {
                auto Id = NewId();
                Result = Json{{"Id", Id}, {"Name", Name()}};
                Data->Creators.push_back(Result);
                Data->Firewall.emplace(Id, Json{{"Settings", Json::array({Json{
                    {"Name", Id}, {"DefaultInboundAction", "Block"}, {"DefaultOutboundAction", "Allow"}}})},
                    {"Rules", Json::array()}});
            }
            else
            {
                auto Id = Text("Id");
                Find(Data->Creators, Id);
                auto& Firewall = Data->Firewall.at(Id);
                auto& Rules = Firewall.at("Rules");
                if (Action == "FirewallInspect") Result = Firewall;
                else if (Action == "FirewallConfigure")
                {
                    Firewall["Settings"][0]["DefaultInboundAction"] = Text("Inbound");
                    Firewall["Settings"][0]["DefaultOutboundAction"] = Text("Outbound");
                    Firewall["Settings"][0]["LoopbackEnabled"] = A.at("Loopback");
                    Firewall["Settings"][0]["AllowHostPolicyMerge"] = A.at("Merge");
                }
                else if (Action == "RuleCreate")
                {
                    auto Ports = Text("Ports");
                    if (Ports != "18080") throw winrt::hresult_invalid_argument(L"Expected port 18080.");
                    auto Direction = Text("Direction");
                    Json Rule{{"Id", "NanaBox.Managed." + NewId()}, {"Name", Text("Name")},
                        {"Direction", Direction}, {"Action", Text("RuleAction")}, {"Protocol", Text("Protocol")},
                        {"Enabled", "True"}, {"LocalPorts", Json::array()}, {"RemotePorts", Json::array()}};
                    Rule[Direction == "Inbound" ? "LocalPorts" : "RemotePorts"].push_back(Ports);
                    Rules.push_back(std::move(Rule));
                }
                else if (Action == "RuleEnable") (*Find(Rules, Text("Rule")))["Enabled"] = "True";
                else if (Action == "RuleDisable") (*Find(Rules, Text("Rule")))["Enabled"] = "False";
                else if (Action == "RuleDelete") Rules.erase(Find(Rules, Text("Rule")));
                else throw winrt::hresult_invalid_argument();
            }
            return winrt::to_hstring(Result.dump());
        };
        return Operations;
    }
}
