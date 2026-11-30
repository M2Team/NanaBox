#include "pch.h"
#include "RuntimeService.h"
#include "HcsNamespaceConfiguration.h"
#include "HcsStoppedOwnership.h"
#include "NativeCheckpointRequest.h"
#include "CheckpointArtifactNative.h"
#include "VirtualMachineRuntime.h"
#include "RuntimeControl.h"
#include "RuntimeControlProtocol.h"
#include "RuntimeStorageTrust.h"
#include "ConfigurationManager.h"
#include "Utils.h"
#include "GuestFilesystemApproval.h"
#include "GuestFilesystemRuntimeBinding.h"
#include "GuestFilesystemInventoryModel.h"
#include "GuestFilesystemInventoryRpc.h"
#include "GuestFilesystemMaintenanceRpc.h"
#include "GuestFilesystemHostRegistration.h"
#include "GuestFilesystemUsers.h"
#include <Mile.Helpers.h>
#include <ShlObj.h>
#include <aclapi.h>
#include <sddl.h>
#include <shellapi.h>
#include <atomic>
#include <filesystem>
#include <future>
#include <map>
#include <mutex>
#include <chrono>
#include <algorithm>
#include <vector>
#include <string_view>
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "shell32.lib")

namespace
{
    using Json = nlohmann::json;
    namespace Fs = std::filesystem;
    using NanaBox::RuntimeStorage::CheckNoReparse;
    using NanaBox::RuntimeStorage::RequireProtectedStorage;
    struct ServiceHandleTraits
    {
        using type = SC_HANDLE;
        static void close(type Value) noexcept { ::CloseServiceHandle(Value); }
        static constexpr type invalid() noexcept { return nullptr; }
    };
    using ServiceHandle = winrt::handle_type<ServiceHandleTraits>;
    constexpr wchar_t ServiceSecurity[] = L"O:BAG:BAD:P(A;OICI;GA;;;SY)(A;OICI;GA;;;BA)";
    constexpr DWORD WakeControl = 128;

    struct Descriptor
    {
        PSECURITY_DESCRIPTOR Value = nullptr;
        Descriptor() { winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(ServiceSecurity, SDDL_REVISION_1, &Value, nullptr)); }
        ~Descriptor() { ::LocalFree(Value); }
        SECURITY_ATTRIBUTES Attributes() const { return {sizeof(SECURITY_ATTRIBUTES), Value, FALSE}; }
    };
    void Protect(Fs::path const& Path)
    {
        Descriptor Security;
        PSID Owner = nullptr; PACL Acl = nullptr; BOOL Present = FALSE, Defaulted = FALSE;
        winrt::check_bool(::GetSecurityDescriptorOwner(Security.Value, &Owner, &Defaulted));
        winrt::check_bool(::GetSecurityDescriptorDacl(Security.Value, &Present, &Acl, &Defaulted));
        winrt::check_hresult(HRESULT_FROM_WIN32(::SetNamedSecurityInfoW(const_cast<LPWSTR>(Path.c_str()), SE_FILE_OBJECT,
            OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
            Owner, nullptr, Acl, nullptr)));
    }
    void CreateProtectedDirectory(Fs::path const& Path)
    {
        CheckNoReparse(Path);
        Descriptor Security;
        auto Attributes = Security.Attributes();
        if (!::CreateDirectoryW(Path.c_str(), &Attributes) && ::GetLastError() != ERROR_ALREADY_EXISTS) winrt::throw_last_error();
        auto Guard = RequireProtectedStorage(Path);
        FILE_ATTRIBUTE_TAG_INFO Information{};
        winrt::check_bool(::GetFileInformationByHandleEx(Guard.get(), FileAttributeTagInfo, &Information, sizeof(Information)));
        if (!(Information.FileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            throw winrt::hresult_access_denied(L"A runtime service directory is required.");
    }
    std::wstring DefaultRoot()
    {
        PWSTR Data = nullptr;
        winrt::check_hresult(::SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &Data));
        auto Free = Mile::ScopeExitTaskHandler([&]() { ::CoTaskMemFree(Data); });
        return (Fs::path(Data) / L"NanaBox" / L"Runtime").wstring();
    }
    void ValidateName(std::wstring const& Name)
    {
        if (Name != L"NanaBox.Runtime" && Name.rfind(L"NanaBox.Runtime.Test-", 0) != 0)
            throw winrt::hresult_invalid_argument(L"Invalid runtime service name.");
        if (Name.size() > 128 || std::any_of(Name.begin(), Name.end(), [](wchar_t C)
            { return !((C >= L'a' && C <= L'z') || (C >= L'A' && C <= L'Z') || (C >= L'0' && C <= L'9') || C == L'.' || C == L'-'); }))
            throw winrt::hresult_invalid_argument(L"Invalid runtime service name.");
    }
    void ValidatePolicy(Json const& Policy)
    {
        auto Start = Policy.value("StartAction", std::string("Nothing"));
        auto Stop = Policy.value("StopAction", std::string("Shutdown"));
        if ((Start != "Nothing" && Start != "Start" && Start != "StartIfRunning") ||
            (Stop != "Shutdown" && Stop != "Save" && Stop != "TurnOff"))
            throw winrt::hresult_invalid_argument(L"Invalid virtual machine lifecycle action.");
        for (auto [Key, Maximum] : {std::pair{"StartDelaySeconds", 86400ULL}, {"StopTimeoutSeconds", 600ULL}})
            if (Policy.contains(Key) && (!Policy.at(Key).is_number_integer() ||
                Policy.at(Key).get<std::int64_t>() < 0 || Policy.at(Key).get<std::uint64_t>() > Maximum ||
                (std::string_view(Key) == "StopTimeoutSeconds" && Policy.at(Key).get<std::uint64_t>() < 1)))
                throw winrt::hresult_invalid_argument(L"Invalid lifecycle timeout or delay.");
        if (Policy.contains("ForceOnTimeout") && !Policy.at("ForceOnTimeout").is_boolean())
            throw winrt::hresult_invalid_argument(L"ForceOnTimeout must be Boolean.");
    }
    Json NormalizePolicy(Json const& Policy)
    {
        ValidatePolicy(Policy);
        return {{"StartAction", Policy.value("StartAction", "Nothing")}, {"StopAction", Policy.value("StopAction", "Shutdown")},
            {"StartDelaySeconds", Policy.value("StartDelaySeconds", 0u)}, {"StopTimeoutSeconds", Policy.value("StopTimeoutSeconds", 120u)},
            {"ForceOnTimeout", Policy.value("ForceOnTimeout", false)}};
    }
    struct Catalog
    {
        Fs::path Root;
        std::wstring Name;
        Catalog(std::wstring const& Directory, std::wstring const& ServiceName) : Root(::GetAbsolutePath(Directory)), Name(ServiceName)
        {
            ValidateName(Name);
            if (Root == Root.root_path()) throw winrt::hresult_invalid_argument(L"A service data directory is required.");
            if (Name == L"NanaBox.Runtime" && ::_wcsicmp(Root.c_str(), DefaultRoot().c_str()) != 0)
                throw winrt::hresult_invalid_argument(L"The production service uses its protected machine data directory.");
            CheckNoReparse(Root);
        }
        void Initialize() const
        {
            if (::_wcsicmp(Root.c_str(), DefaultRoot().c_str()) == 0 && !Fs::exists(Root.parent_path())) CreateProtectedDirectory(Root.parent_path());
            if (!Fs::exists(Root.parent_path())) throw winrt::hresult_invalid_argument(L"The service directory parent does not exist.");
            winrt::handle ParentGuard;
            if (::_wcsicmp(Root.c_str(), DefaultRoot().c_str()) == 0) ParentGuard = RequireProtectedStorage(Root.parent_path());
            winrt::handle RootGuard;
            if (Fs::exists(Root)) RootGuard = RequireProtectedStorage(Root);
            if (Fs::exists(Root) && !Fs::is_empty(Root) && !Fs::exists(Root / L"service.json"))
                throw winrt::hresult_invalid_argument(L"The directory contains unrelated files.");
            auto Marker = Root / L"service.json";
            if (Fs::exists(Marker)) Check();
            CreateProtectedDirectory(Root);
            if (!RootGuard) RootGuard = RequireProtectedStorage(Root);
            if (!Fs::exists(Marker)) { ::WriteAllTextToUtf8TextFile(Marker.wstring(), Json{{"Version", 1}, {"ServiceName", winrt::to_string(Name)}}.dump(2)); Protect(Marker); }
            Edit([](Json&) {});
        }
        winrt::handle Check() const
        {
            winrt::handle ParentGuard;
            if (::_wcsicmp(Root.c_str(), DefaultRoot().c_str()) == 0) ParentGuard = RequireProtectedStorage(Root.parent_path());
            auto Guard = RequireProtectedStorage(Root);
            auto MarkerGuard = RequireProtectedStorage(Root / L"service.json");
            auto Marker = Json::parse(NanaBox::RuntimeStorage::ReadProtectedText(Root / L"service.json", 65536));
            if (Marker.value("Version", 0) != 1 || Marker.value("ServiceName", "") != winrt::to_string(Name))
                throw winrt::hresult_access_denied(L"Runtime service data belongs to another instance.");
            return Guard;
        }
        Json Edit(std::function<void(Json&)> const& Change, bool CreateIfMissing = true, DWORD Timeout = 30000) const
        {
            auto DirectoryGuard = Check();
            Descriptor Security; auto Attributes = Security.Attributes();
            auto Pipe = NanaBox::RuntimeControlPipe(Root.wstring());
            auto LockName = L"Global\\NanaBox.Runtime.Catalog." + Pipe.substr(Pipe.find_last_of(L'.') + 1);
            winrt::handle Lock(::CreateMutexW(&Attributes, FALSE, LockName.c_str()));
            winrt::check_pointer(Lock.get());
            auto Wait = ::WaitForSingleObject(Lock.get(), Timeout);
            if (Wait != WAIT_OBJECT_0 && Wait != WAIT_ABANDONED) winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
            auto Unlock = Mile::ScopeExitTaskHandler([&]() { ::ReleaseMutex(Lock.get()); });
            auto File = Root / L"catalog.json";
            std::string Expected;
            Json Data = {{"Version", 1}, {"Machines", Json::array()}};
            bool Exists = Fs::exists(File);
            if (!Exists && !CreateIfMissing) throw winrt::hresult_access_denied(L"The runtime catalog is missing.");
            if (Exists) { auto FileGuard = RequireProtectedStorage(File); Expected = NanaBox::RuntimeStorage::ReadProtectedText(File, 16 * 1024 * 1024); Data = Json::parse(Expected); }
            if (Data.value("Version", 0) != 1 || !Data.at("Machines").is_array()) throw winrt::hresult_invalid_argument(L"Invalid runtime catalog.");
            auto Before = Data.dump(); Change(Data);
            if (!Exists || Data.dump() != Before)
            {
                auto Serialized = Data.dump(2);
                // The reader's limit includes the UTF-8 BOM emitted by the
                // writer. Never publish a catalog that the next edit cannot read.
                if (Serialized.size() > 16 * 1024 * 1024 - 3)
                    throw winrt::hresult_invalid_argument(L"The runtime catalog exceeds its storage limit.");
                ::WriteAllTextToUtf8TextFile(File.wstring(), Serialized, Exists ? &Expected : nullptr);
                Protect(File);
            }
            return Data;
        }
        void Patch(std::string const& Id, std::function<void(Json&)> const& Change) const
        {
            Edit([&](Json& Data) { for (auto& Vm : Data["Machines"]) if (Vm.at("Id") == Id) { Change(Vm); break; } });
        }
    };
    ServiceHandle OpenManager(DWORD Access)
    {
        ServiceHandle Result(::OpenSCManagerW(nullptr, nullptr, Access)); winrt::check_pointer(Result.get()); return Result;
    }
    void ValidateServiceRegistration(Catalog const& Store, SC_HANDLE Service);
    ServiceHandle OpenService(Catalog const& Store, DWORD Access)
    {
        auto Manager = OpenManager(SC_MANAGER_CONNECT);
        ServiceHandle Result(::OpenServiceW(Manager.get(), Store.Name.c_str(), Access | SERVICE_QUERY_CONFIG));
        winrt::check_pointer(Result.get());
        ValidateServiceRegistration(Store, Result.get());
        return Result;
    }
    void Wake(Catalog const& Store)
    {
        auto Service = OpenService(Store, SERVICE_START | SERVICE_USER_DEFINED_CONTROL | SERVICE_QUERY_STATUS);
        SERVICE_STATUS Status{};
        if (!::ControlService(Service.get(), WakeControl, &Status))
        {
            auto Error = ::GetLastError();
            if (Error == ERROR_SERVICE_CANNOT_ACCEPT_CTRL) return;
            if (Error != ERROR_SERVICE_NOT_ACTIVE) winrt::throw_hresult(HRESULT_FROM_WIN32(Error));
            if (!::StartServiceW(Service.get(), 0, nullptr) && ::GetLastError() != ERROR_SERVICE_ALREADY_RUNNING) winrt::throw_last_error();
        }
    }
    void ValidateServiceRegistration(Catalog const& Store, SC_HANDLE Service)
    {
        DWORD Bytes = 0;
        if (::QueryServiceConfigW(Service, nullptr, 0, &Bytes) || ::GetLastError() != ERROR_INSUFFICIENT_BUFFER ||
            Bytes < sizeof(QUERY_SERVICE_CONFIGW) || Bytes > 65536)
            throw winrt::hresult_access_denied(L"Cannot verify the existing runtime service registration.");
        std::vector<BYTE> Buffer(Bytes);
        auto Configuration = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(Buffer.data());
        winrt::check_bool(::QueryServiceConfigW(Service, Configuration, Bytes, &Bytes));
        if (!Configuration->lpBinaryPathName || !*Configuration->lpBinaryPathName)
            throw winrt::hresult_access_denied(L"The runtime service executable is missing.");
        if (Configuration->dwServiceType != SERVICE_WIN32_OWN_PROCESS || !Configuration->lpServiceStartName ||
            (::_wcsicmp(Configuration->lpServiceStartName, L"LocalSystem") &&
             ::_wcsicmp(Configuration->lpServiceStartName, L"NT AUTHORITY\\SYSTEM")))
            throw winrt::hresult_access_denied(L"The runtime service name belongs to a different service registration.");
        int Count = 0;
        auto Arguments = ::CommandLineToArgvW(Configuration->lpBinaryPathName, &Count);
        winrt::check_pointer(Arguments);
        auto Free = Mile::ScopeExitTaskHandler([&]() { ::LocalFree(Arguments); });
        if (Count != 4 || ::wcscmp(Arguments[1], L"--runtime-service") ||
            !Fs::path(Arguments[0]).is_absolute() || !Fs::path(Arguments[2]).is_absolute() ||
            ::_wcsicmp(::GetAbsolutePath(Arguments[2]).c_str(), Store.Root.c_str()) ||
            ::_wcsicmp(Arguments[3], Store.Name.c_str()))
            throw winrt::hresult_access_denied(L"The existing runtime service does not belong to this installation.");
        Fs::path Image(::GetAbsolutePath(Arguments[0]));
        auto HostName = Image.parent_path().filename().wstring();
        if (::_wcsicmp(Image.filename().c_str(), L"NanaBox.exe") ||
            ::_wcsicmp(Image.parent_path().parent_path().c_str(), Store.Root.c_str()) ||
            HostName.rfind(L"Host-", 0) != 0)
            throw winrt::hresult_access_denied(L"The existing runtime service executable is outside this installation.");
        try { if (winrt::guid(std::wstring_view(HostName).substr(5)) == winrt::guid{}) throw winrt::hresult_invalid_argument(); }
        catch (...) { throw winrt::hresult_access_denied(L"The existing runtime service host identity is invalid."); }
        auto DirectoryGuard = Store.Check();
        auto HostGuard = RequireProtectedStorage(Image.parent_path());
        auto ImageGuard = RequireProtectedStorage(Image);
    }
    void Install(Catalog const& Store)
    {
        // Inspect an existing registration before creating machine data or
        // copying executable files. Never reconfigure a foreign same-name service.
        {
            auto Manager = OpenManager(SC_MANAGER_CONNECT);
            ServiceHandle Existing(::OpenServiceW(Manager.get(), Store.Name.c_str(), SERVICE_QUERY_CONFIG));
            if (Existing) ValidateServiceRegistration(Store, Existing.get());
            else if (::GetLastError() != ERROR_SERVICE_DOES_NOT_EXIST) winrt::throw_last_error();
        }
        Store.Initialize();
        GUID Id{}; winrt::check_hresult(::CoCreateGuid(&Id));
        auto Host = Store.Root / (L"Host-" + std::wstring(::FromGuid(Id).c_str()));
        CreateProtectedDirectory(Host);
        Fs::path Source(::GetCurrentProcessModulePath());
        for (auto Filename : {L"NanaBox.exe", L"NanaBox.DesktopHost.exe", L"resources.pri", L"Mile.Xaml.Styles.SunValley.xbf"})
        {
            auto Input = Source.parent_path() / Filename;
            if (Fs::exists(Input)) { auto Output = Host / Filename; winrt::check_bool(::CopyFileW(Input.c_str(), Output.c_str(), TRUE)); Protect(Output); }
            else if (std::wstring_view(Filename) == L"NanaBox.exe" || std::wstring_view(Filename) == L"NanaBox.DesktopHost.exe")
                throw winrt::hresult_invalid_argument(L"NanaBox.exe and NanaBox.DesktopHost.exe are required to install the service.");
        }
        auto Command = ::QuoteCommandLineArgument((Host / L"NanaBox.exe").wstring()) + L" --runtime-service " +
            ::QuoteCommandLineArgument(Store.Root.wstring()) + L" " + ::QuoteCommandLineArgument(Store.Name);
        auto Manager = OpenManager(SC_MANAGER_CREATE_SERVICE | SC_MANAGER_CONNECT);
        auto DisplayName = L"NanaBox Virtual Machine Runtime (" + Store.Name + L")";
        ServiceHandle Service(::CreateServiceW(Manager.get(), Store.Name.c_str(), DisplayName.c_str(),
            SERVICE_CHANGE_CONFIG | SERVICE_START, SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL,
            Command.c_str(), nullptr, nullptr, L"vmcompute\0", nullptr, nullptr));
        if (!Service)
        {
            auto Error = ::GetLastError();
            if (Error != ERROR_SERVICE_EXISTS) winrt::throw_hresult(HRESULT_FROM_WIN32(Error));
            Service.attach(::OpenServiceW(Manager.get(), Store.Name.c_str(), SERVICE_QUERY_CONFIG | SERVICE_CHANGE_CONFIG | SERVICE_START));
            winrt::check_pointer(Service.get());
            ValidateServiceRegistration(Store, Service.get());
            winrt::check_bool(::ChangeServiceConfigW(Service.get(), SERVICE_NO_CHANGE, SERVICE_AUTO_START, SERVICE_NO_CHANGE,
                Command.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr, nullptr));
        }
        SC_ACTION RecoveryActions[]{{SC_ACTION_RESTART, 5000}, {SC_ACTION_RESTART, 10000}, {SC_ACTION_RESTART, 30000}};
        SERVICE_FAILURE_ACTIONSW Recovery{};
        Recovery.dwResetPeriod = 86400; Recovery.cActions = ARRAYSIZE(RecoveryActions); Recovery.lpsaActions = RecoveryActions;
        winrt::check_bool(::ChangeServiceConfig2W(Service.get(), SERVICE_CONFIG_FAILURE_ACTIONS, &Recovery));
        SERVICE_FAILURE_ACTIONS_FLAG FailureFlag{TRUE};
        winrt::check_bool(::ChangeServiceConfig2W(Service.get(), SERVICE_CONFIG_FAILURE_ACTIONS_FLAG, &FailureFlag));
        SERVICE_PRESHUTDOWN_INFO Shutdown{660000};
        winrt::check_bool(::ChangeServiceConfig2W(Service.get(), SERVICE_CONFIG_PRESHUTDOWN_INFO, &Shutdown));
        if (!::StartServiceW(Service.get(), 0, nullptr) && ::GetLastError() != ERROR_SERVICE_ALREADY_RUNNING) winrt::throw_last_error();
    }

    struct Context
    {
        Catalog Store;
        SERVICE_STATUS_HANDLE Handle = nullptr;
        SERVICE_STATUS Status{};
        std::mutex StatusMutex;
        winrt::handle Changed{::CreateEventW(nullptr, FALSE, FALSE, nullptr)};
        winrt::handle Stopping{::CreateEventW(nullptr, TRUE, FALSE, nullptr)};
        std::atomic<DWORD> StopReason{0};
        explicit Context(std::wstring const& Root, std::wstring const& Name) : Store(Root, Name)
        { if (!Changed || !Stopping) winrt::throw_last_error(); }
        void Report(DWORD State, DWORD Error = 0)
        {
            std::lock_guard Lock(StatusMutex);
            Status.dwServiceType = SERVICE_WIN32_OWN_PROCESS; Status.dwCurrentState = State;
            Status.dwControlsAccepted = State == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN | SERVICE_ACCEPT_PRESHUTDOWN : 0;
            Status.dwWin32ExitCode = Error;
            Status.dwWaitHint = State == SERVICE_START_PENDING || State == SERVICE_STOP_PENDING ? 30000 : 0;
            Status.dwCheckPoint = Status.dwWaitHint ? Status.dwCheckPoint + 1 : 0;
            ::SetServiceStatus(Handle, &Status);
        }
    };
    Context* Active = nullptr;
    struct Worker
    {
        Json Profile;
        winrt::handle Process, Ready;
        bool ReadyReported = false;
    };
    bool Alive(Worker const& Vm) { return Vm.Process && ::WaitForSingleObject(Vm.Process.get(), 0) == WAIT_TIMEOUT; }
    Json Control(Worker const& Vm, std::string const& Command, DWORD Timeout)
    {
        if (!Alive(Vm)) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_PROCESS_ABORTED));
        auto Deadline = ::GetTickCount64() + Timeout;
        FILETIME Created{}, Exited{}, Kernel{}, User{};
        winrt::check_bool(::GetProcessTimes(Vm.Process.get(), &Created, &Exited, &Kernel, &User));
        auto Time = (static_cast<std::uint64_t>(Created.dwHighDateTime) << 32) | Created.dwLowDateTime;
        NanaBox::RuntimeControlOwner Owner{::GetProcessId(Vm.Process.get()), Time};
        auto Remaining = [&]() -> DWORD
        {
            auto Now = ::GetTickCount64();
            if (Now >= Deadline) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
            return static_cast<DWORD>(Deadline - Now);
        };
        auto Path = winrt::to_hstring(Vm.Profile.at("SnapshotPath").get<std::string>());
        auto Call = [&](Json const& Request, DWORD Budget)
        {
            auto Reply = NanaBox::RequestRuntimeControlFromOwner(Path.c_str(), Request, Owner, Budget);
            if (!Reply.at("Success").get<bool>()) throw winrt::hresult_error(
                winrt::hresult(Reply.value("HResult", static_cast<std::uint32_t>(E_FAIL))), winrt::to_hstring(Reply.value("Message", "Runtime operation failed")));
            return Reply;
        };
        // Discover the current generation without authorizing a mutation. Pin
        // it to the worker process we launched or adopted before sending work.
        Json Status;
        try { Status = Call({{"Version", 1}, {"Command", "Status"}}, Remaining()); }
        catch (...)
        {
            auto Error = Mile::WinRT::ToHResultError();
            throw winrt::hresult_error(Error.code(), winrt::hstring(
                std::wstring(L"Runtime owner identity query failed before sending the power command: ") + Error.message().c_str()));
        }
        auto Identity = NanaBox::RuntimeInstanceFromStatus(Status);
        if (Identity.at("ProcessId").get<DWORD>() != ::GetProcessId(Vm.Process.get()) ||
            Identity.at("ProcessCreationTime").get<std::uint64_t>() != Time)
            throw winrt::hresult_access_denied();
        if (Command == "Status") return Status;
        try { return Call({{"Version", 1}, {"Command", Command}, {"ExpectedInstance", Identity}}, Remaining()); }
        catch (...)
        {
            auto Error = Mile::WinRT::ToHResultError();
            throw winrt::hresult_error(Error.code(), winrt::hstring(
                std::wstring(L"Runtime command acknowledgement failed; its outcome may be unconfirmed: ") + Error.message().c_str()));
        }
    }
    Worker Launch(Catalog const& Store, Json const& Profile)
    {
        Worker Vm; Vm.Profile = Profile;
        GUID Id{}; winrt::check_hresult(::CoCreateGuid(&Id));
        auto ReadyName = L"Global\\NanaBox.Runtime.Ready." + std::wstring(::FromGuid(Id).c_str());
        Descriptor Security; auto Attributes = Security.Attributes();
        Vm.Ready.attach(::CreateEventW(&Attributes, TRUE, FALSE, ReadyName.c_str())); winrt::check_pointer(Vm.Ready.get());
        auto Image = ::GetCurrentProcessModulePath();
        auto Directory = winrt::to_hstring(Profile.at("WorkingDirectory").get<std::string>());
        auto Command = ::QuoteCommandLineArgument(Image) + L" --runtime-worker " +
            ::QuoteCommandLineArgument(winrt::to_hstring(Profile.at("SnapshotPath").get<std::string>()).c_str()) + L" " +
            ::QuoteCommandLineArgument(Directory.c_str()) + L" " + ::QuoteCommandLineArgument(ReadyName);
        // Persist the unique readiness identity before spawning. A supervisor
        // crash between CreateProcess and PID publication is still recoverable.
        Store.Patch(Profile.at("Id").get<std::string>(), [&](Json& Entry)
        { Entry["ReadyEvent"] = winrt::to_string(ReadyName); Entry["Phase"] = "Starting"; Entry["ProcessId"] = 0; });
        SECURITY_ATTRIBUTES Inheritable{sizeof(Inheritable), nullptr, TRUE};
        auto LogPath = Store.Root / (L"worker-" + std::wstring(winrt::to_hstring(Profile.at("Id").get<std::string>())) + L".log");
        CheckNoReparse(LogPath);
        winrt::handle ExistingLogGuard;
        if (Fs::exists(LogPath)) ExistingLogGuard = RequireProtectedStorage(LogPath);
        winrt::handle Log(::CreateFileW(LogPath.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
            &Inheritable, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        winrt::handle Input(::CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
            &Inheritable, OPEN_EXISTING, 0, nullptr));
        if (Log.get() == INVALID_HANDLE_VALUE || Input.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        SIZE_T Bytes = 0; ::InitializeProcThreadAttributeList(nullptr, 1, 0, &Bytes);
        std::vector<unsigned char> Storage(Bytes);
        auto AttributesList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(Storage.data());
        winrt::check_bool(::InitializeProcThreadAttributeList(AttributesList, 1, 0, &Bytes));
        auto DeleteAttributes = Mile::ScopeExitTaskHandler([&]() { ::DeleteProcThreadAttributeList(AttributesList); });
        HANDLE Handles[]{Log.get(), Input.get()};
        winrt::check_bool(::UpdateProcThreadAttribute(AttributesList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, Handles, sizeof(Handles), nullptr, nullptr));
        STARTUPINFOEXW Startup{}; Startup.StartupInfo.cb = sizeof(Startup);
        Startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        Startup.StartupInfo.hStdInput = Input.get(); Startup.StartupInfo.hStdOutput = Log.get(); Startup.StartupInfo.hStdError = Log.get();
        Startup.lpAttributeList = AttributesList;
        PROCESS_INFORMATION Child{};
        winrt::check_bool(::CreateProcessW(Image.c_str(), Command.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, Fs::path(Image).parent_path().c_str(), &Startup.StartupInfo, &Child));
        Vm.Process.attach(Child.hProcess); ::CloseHandle(Child.hThread);
        FILETIME Created{}, Exited{}, Kernel{}, User{};
        winrt::check_bool(::GetProcessTimes(Vm.Process.get(), &Created, &Exited, &Kernel, &User));
        Vm.Profile["CreationTime"] = (static_cast<std::uint64_t>(Created.dwHighDateTime) << 32) | Created.dwLowDateTime;
        Vm.Profile["ProcessId"] = Child.dwProcessId; Vm.Profile["ReadyEvent"] = winrt::to_string(ReadyName);
        Vm.Profile["ImagePath"] = winrt::to_string(Image);
        return Vm;
    }
    bool Adopt(Catalog const& Store, Json const& Profile, Worker& Vm,
        DWORD ProcessAccess = PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE)
    {
        try
        {
            auto Snapshot = winrt::to_hstring(Profile.at("SnapshotPath").get<std::string>());
            auto Pid = NanaBox::QueryRuntimeControlProcessId(Snapshot.c_str(), 250);
            winrt::handle Process(::OpenProcess(ProcessAccess, FALSE, Pid));
            if (!Process) return false;
            std::wstring Image(32768, L'\0'); DWORD Length = static_cast<DWORD>(Image.size());
            winrt::check_bool(::QueryFullProcessImageNameW(Process.get(), 0, Image.data(), &Length)); Image.resize(Length);
            auto Parent = Fs::path(Image).parent_path();
            if (::_wcsicmp(Parent.parent_path().c_str(), Store.Root.c_str()) != 0 || Parent.filename().wstring().rfind(L"Host-", 0) != 0 ||
                ::_wcsicmp(Fs::path(Image).filename().c_str(), L"NanaBox.exe") != 0) throw winrt::hresult_access_denied();
            CheckNoReparse(Image);
            Vm.Profile = Profile; Vm.Profile["ProcessId"] = Pid; Vm.Profile["ImagePath"] = winrt::to_string(Image);
            Vm.Process = std::move(Process);
            auto Event = winrt::to_hstring(Profile.value("ReadyEvent", ""));
            if (!Event.empty()) Vm.Ready.attach(::OpenEventW(SYNCHRONIZE, FALSE, Event.c_str()));
            if (!Vm.Ready)
            {
                Vm.Ready.attach(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
                winrt::check_pointer(Vm.Ready.get());
                auto Status = Control(Vm, "Status", 1000);
                if (Status.at("ProcessId").get<DWORD>() != Pid) throw winrt::hresult_access_denied();
                winrt::check_bool(::SetEvent(Vm.Ready.get()));
            }
            return true;
        }
        catch (...) { return false; }
    }

    bool PossibleOwnedWorker(Json const& Profile)
    {
        auto Pid = Profile.value("ProcessId", 0UL);
        auto Created = Profile.value("CreationTime", 0ULL);
        if (Pid && Created)
        {
            winrt::handle Process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, Pid));
            if (Process && ::WaitForSingleObject(Process.get(), 0) == WAIT_TIMEOUT)
            {
                FILETIME Start{}, End{}, Kernel{}, User{};
                if (::GetProcessTimes(Process.get(), &Start, &End, &Kernel, &User) &&
                    ((static_cast<std::uint64_t>(Start.dwHighDateTime) << 32) | Start.dwLowDateTime) == Created) return true;
            }
        }
        auto EventName = winrt::to_hstring(Profile.value("ReadyEvent", ""));
        if (!EventName.empty())
        {
            winrt::handle Event(::OpenEventW(SYNCHRONIZE, FALSE, EventName.c_str()));
            if (Event) return true;
        }
        return false;
    }
    bool OwnedByAnotherFrontend(Json const& Profile)
    {
        auto Config = NanaBox::DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(
            winrt::to_hstring(Profile.at("SnapshotPath").get<std::string>()).c_str()));
        auto Name = NanaBox::RuntimeVmMutexName(Config.HcsIdentity.KernelName(Config.Name));
        winrt::handle Mutex(::CreateMutexW(nullptr, FALSE, Name.c_str()));
        if (!Mutex) winrt::throw_last_error();
        auto Wait = ::WaitForSingleObject(Mutex.get(), 0);
        if (Wait == WAIT_TIMEOUT) return true;
        if (Wait != WAIT_OBJECT_0 && Wait != WAIT_ABANDONED) winrt::throw_last_error();
        ::ReleaseMutex(Mutex.get()); return false;
    }

    bool Stop(Worker const& Vm, ULONGLONG ServiceDeadline = 0, std::string* ControlFailure = nullptr)
    {
        if (!Alive(Vm)) return true;
        auto const& Policy = Vm.Profile.at("Policy");
        auto Deadline = ::GetTickCount64() + Policy.at("StopTimeoutSeconds").get<ULONGLONG>() * 1000;
        if (ServiceDeadline) Deadline = (std::min)(Deadline, ServiceDeadline);
        auto Action = Policy.at("StopAction").get<std::string>();
        auto Command = Action == "TurnOff" ? "ForcePowerOff" : Action == "Save" ? "Save" : "Shutdown";
        auto Before = ::GetTickCount64();
        DWORD Remaining = Before >= Deadline ? 0 : static_cast<DWORD>(Deadline - Before);
        try { if (Remaining) Control(Vm, Command, Remaining); }
        catch (...)
        {
            auto Error = Mile::WinRT::ToHResultError();
            if (ControlFailure) *ControlFailure = "The stop request failed (HRESULT " +
                std::to_string(static_cast<std::uint32_t>(Error.code())) + "): " + winrt::to_string(Error.message());
        }
        if (!Alive(Vm)) return true;
        auto Now = ::GetTickCount64();
        if (::WaitForSingleObject(Vm.Process.get(), Now >= Deadline ? 0 : static_cast<DWORD>(Deadline - Now)) == WAIT_OBJECT_0) return true;
        if (Action == "TurnOff" || Policy.at("ForceOnTimeout").get<bool>())
        {
            // The guest stop budget has elapsed. A separate bounded confirmation
            // grace keeps the process handle pinned until forced exit is observed.
            winrt::check_bool(::TerminateProcess(Vm.Process.get(), ERROR_TIMEOUT));
            return ::WaitForSingleObject(Vm.Process.get(), 30000) == WAIT_OBJECT_0;
        }
        return false;
    }
#include "RuntimeServiceRefresh.inl"

    DWORD WINAPI Handler(DWORD ControlCode, DWORD, void*, void* Data)
    {
        auto& State = *static_cast<Context*>(Data);
        if (ControlCode == SERVICE_CONTROL_STOP || ControlCode == SERVICE_CONTROL_SHUTDOWN || ControlCode == SERVICE_CONTROL_PRESHUTDOWN)
        { State.StopReason.store(ControlCode); State.Report(SERVICE_STOP_PENDING); ::SetEvent(State.Stopping.get()); }
        else if (ControlCode == WakeControl) ::SetEvent(State.Changed.get());
        else if (ControlCode != SERVICE_CONTROL_INTERROGATE) return ERROR_CALL_NOT_IMPLEMENTED;
        return NO_ERROR;
    }
    void Supervise(Context& State)
    {
        std::map<std::string, Worker> Workers;
        std::map<std::string, ULONGLONG> Delayed;
        std::map<std::string, Json> Reconnecting;
        auto Initial = State.Store.Edit([](Json&) {});
        for (auto const& Vm : Initial["Machines"])
        {
            auto Id = Vm.at("Id").get<std::string>();
            Worker Existing;
            if (Adopt(State.Store, Vm, Existing))
            {
                auto Pid = Existing.Profile.at("ProcessId");
                Workers.emplace(Id, std::move(Existing));
                State.Store.Patch(Id, [&](Json& Entry) { Entry["ProcessId"] = Pid; Entry["Phase"] = "Reconnecting"; });
                continue;
            }
            if (PossibleOwnedWorker(Vm))
            {
                Reconnecting[Id] = Vm;
                State.Store.Patch(Id, [](Json& Entry) { Entry["Phase"] = "Reconnecting"; });
                continue;
            }
            auto Start = Vm.at("Policy").value("StartAction", "Nothing");
            if (Start == "Start" || (Start == "StartIfRunning" && Vm.value("WasRunning", false)))
                Delayed[Vm.at("Id").get<std::string>()] = ::GetTickCount64() + Vm.at("Policy").value("StartDelaySeconds", 0u) * 1000ULL;
        }
        auto RecoverOwners = [&](bool ApplyStartupPolicy)
        {
            for (auto Pending = Reconnecting.begin(); Pending != Reconnecting.end();)
            {
                auto const& Id = Pending->first;
                auto const& Profile = Pending->second;
                Worker Existing;
                if (Adopt(State.Store, Profile, Existing))
                {
                    Workers.emplace(Id, std::move(Existing));
                    Pending = Reconnecting.erase(Pending);
                }
                else if (!PossibleOwnedWorker(Profile))
                {
                    auto Start = Profile.at("Policy").value("StartAction", "Nothing");
                    if (ApplyStartupPolicy && (Start == "Start" || (Start == "StartIfRunning" && Profile.value("WasRunning", false))))
                        Delayed[Id] = ::GetTickCount64() + Profile.at("Policy").value("StartDelaySeconds", 0u) * 1000ULL;
                    Pending = Reconnecting.erase(Pending);
                }
                else ++Pending;
            }
        };
        State.Report(SERVICE_RUNNING);
        for (;;)
        {
            if (::WaitForSingleObject(State.Stopping.get(), 0) == WAIT_OBJECT_0)
            {
                State.Report(SERVICE_STOP_PENDING);
                auto Latest = State.Store.Edit([](Json&) {});
                for (auto& [Id, Vm] : Workers)
                    for (auto const& Entry : Latest["Machines"]) if (Entry.at("Id") == Id) Vm.Profile["Policy"] = Entry.at("Policy");
                for (auto& [Id, Profile] : Reconnecting)
                    for (auto const& Entry : Latest["Machines"]) if (Entry.at("Id") == Id) Profile = Entry;
                ULONGLONG Budget = 1000;
                for (auto const& Entry : Latest["Machines"])
                    Budget = (std::max)(Budget, Entry.at("Policy").at("StopTimeoutSeconds").get<ULONGLONG>() * 1000);
                auto Deadline = ::GetTickCount64() + Budget;
                std::map<std::string, std::future<bool>> Stops;
                auto ScheduleStops = [&]()
                {
                    RecoverOwners(false);
                    for (auto const& [Id, Vm] : Workers) if (Stops.find(Id) == Stops.end())
                    {
                        State.Store.Patch(Id, [&](Json& Data) { Data["WasRunning"] = Alive(Vm); });
                        Stops.emplace(Id, std::async(std::launch::async, [&Vm, Deadline]() { return Stop(Vm, Deadline); }));
                    }
                };
                for (;;)
                {
                    ScheduleStops();
                    bool Done = std::all_of(Stops.begin(), Stops.end(), [](auto& Entry)
                    { return Entry.second.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });
                    if (Done && (Reconnecting.empty() || ::GetTickCount64() >= Deadline)) break;
                    State.Report(SERVICE_STOP_PENDING); ::Sleep(1000);
                }
                bool Stopped = Reconnecting.empty();
                for (auto& [Id, Result] : Stops) try { Stopped = Result.get() && Stopped; } catch (...) { Stopped = false; }
                for (auto const& [Id, Vm] : Workers) if (!Alive(Vm)) State.Store.Patch(Id, [](Json& Entry)
                { Entry["ProcessId"] = 0; Entry["Phase"] = "Stopped"; });
                if (Stopped) return;
                // A failed ordinary stop must not drop the HCS owners. The OS
                // owns the final preshutdown deadline; keep reporting pending.
                for (auto const& [Id, Vm] : Workers) if (Alive(Vm)) State.Store.Patch(Id, [](Json& Entry)
                { Entry["LastError"] = "The configured stop action did not complete; the runtime was retained."; });
                if (State.StopReason.load() != SERVICE_CONTROL_STOP)
                {
                    for (;;)
                    {
                        // A pipe may become available after the initial stop budget.
                        // Continue adopting it so late recovery still receives the stop.
                        if (::GetTickCount64() >= Deadline) Deadline = ::GetTickCount64() + Budget;
                        ScheduleStops();
                        bool Any = !Reconnecting.empty() || std::any_of(Workers.begin(), Workers.end(), [](auto const& Entry) { return Alive(Entry.second); });
                        if (!Any) return;
                        State.Report(SERVICE_STOP_PENDING); ::Sleep(1000);
                    }
                }
                for (auto const& [Id, Profile] : Reconnecting) State.Store.Patch(Id, [](Json& Entry)
                { Entry["PendingAction"] = "Stop"; Entry["RequestSequence"] = Entry.value("RequestSequence", 0ULL) + 1; });
                ::ResetEvent(State.Stopping.get()); State.Report(SERVICE_RUNNING);
            }
            auto Data = State.Store.Edit([](Json&) {});
            for (auto const& Profile : Data["Machines"])
            {
                auto Id = Profile.at("Id").get<std::string>();
                auto Found = Workers.find(Id);
                if (auto Pending = Reconnecting.find(Id); Pending != Reconnecting.end())
                {
                    Pending->second = Profile;
                    RecoverOwners(true);
                    Found = Workers.find(Id);
                    if (Reconnecting.find(Id) != Reconnecting.end()) continue;
                }
                if (Found != Workers.end() && !Alive(Found->second))
                {
                    DWORD Exit = 0; ::GetExitCodeProcess(Found->second.Process.get(), &Exit);
                    State.Store.Patch(Id, [&](Json& Vm) { Vm["ProcessId"] = 0; Vm["Phase"] = "Stopped"; Vm["ExitCode"] = Exit; Vm["WasRunning"] = false; });
                    Workers.erase(Found); Found = Workers.end();
                }
                if (Found != Workers.end()) Found->second.Profile["Policy"] = Profile.at("Policy");
                if (Found != Workers.end() && !Found->second.ReadyReported && ::WaitForSingleObject(Found->second.Ready.get(), 0) == WAIT_OBJECT_0)
                {
                    // Readiness alone does not identify the HCS instance. Publish the
                    // runtime identity only after a reply from the pinned worker.
                    try
                    {
                        auto Status = Control(Found->second, "Status", 1000);
                        if (Status.at("ProcessId") != Found->second.Profile.at("ProcessId"))
                            throw winrt::hresult_access_denied();
                        auto RuntimeId = Status.at("RuntimeId");
                        State.Store.Patch(Id, [&](Json& Vm)
                        { Vm["Phase"] = "Running"; Vm["WasRunning"] = true; Vm["RuntimeId"] = RuntimeId; });
                        Found->second.ReadyReported = true;
                    }
                    catch (...) {} // A busy owner must be retried, never replaced.
                }
                auto Action = Profile.value("PendingAction", "");
                auto Sequence = Profile.value("RequestSequence", 0ULL);
                bool Current = true;
                State.Store.Edit([&](Json& Latest) { for (auto const& Entry : Latest["Machines"]) if (Entry.at("Id") == Id)
                    Current = Entry.value("RequestSequence", 0ULL) == Sequence; });
                if (!Current) continue;
                if (Action == "Start") Delayed[Id] = ::GetTickCount64();
                if (Action == "Stop")
                {
                    Delayed.erase(Id);
                    State.Store.Patch(Id, [](Json& Vm) { Vm["WasRunning"] = false; });
                    std::string ControlFailure;
                    if (Found != Workers.end() && !Stop(Found->second, 0, &ControlFailure))
                        State.Store.Patch(Id, [&](Json& Vm)
                        {
                            Vm["LastError"] = ControlFailure.empty()
                                ? "The virtual machine did not stop within its configured timeout."
                                : ControlFailure + " The runtime was retained after the stop timeout.";
                        });
                }
                auto Scheduled = Delayed.find(Id);
                if (Scheduled != Delayed.end() && Scheduled->second <= ::GetTickCount64())
                {
                    try
                    {
                        if (Found == Workers.end())
                        {
                            if (OwnedByAnotherFrontend(Profile)) throw winrt::hresult_error(HCS_E_SYSTEM_ALREADY_EXISTS);
                            auto Vm = Launch(State.Store, Profile);
                            auto Pid = Vm.Profile.at("ProcessId"); auto Ready = Vm.Profile.at("ReadyEvent"); auto Image = Vm.Profile.at("ImagePath");
                            auto Created = Vm.Profile.at("CreationTime");
                            Workers.emplace(Id, std::move(Vm));
                            State.Store.Patch(Id, [&](Json& Entry) { Entry["ProcessId"] = Pid; Entry["CreationTime"] = Created; Entry["ReadyEvent"] = Ready; Entry["ImagePath"] = Image; Entry["Phase"] = "Starting"; Entry["LastError"] = ""; });
                        }
                    }
                    catch (...) { auto Error = winrt::to_string(Mile::WinRT::ToHResultError().message()); State.Store.Patch(Id, [&](Json& Entry) { Entry["LastError"] = Error; Entry["Phase"] = "Stopped"; }); }
                    Delayed.erase(Scheduled);
                }
                if (!Action.empty()) State.Store.Patch(Id, [&](Json& Vm)
                { if (Vm.value("RequestSequence", 0ULL) == Sequence) Vm["PendingAction"] = ""; });
            }
            HANDLE Events[]{State.Stopping.get(), State.Changed.get()};
            ::WaitForMultipleObjects(2, Events, FALSE, 1000);
        }
    }
    void WINAPI ServiceMain(DWORD, LPWSTR*)
    {
        auto& State = *Active;
        State.Handle = ::RegisterServiceCtrlHandlerExW(State.Store.Name.c_str(), Handler, &State);
        if (!State.Handle) return;
        State.Report(SERVICE_START_PENDING);
        try
        {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            auto Uninitialize = Mile::ScopeExitTaskHandler([]() { winrt::uninit_apartment(); });
            State.Store.Check();
            std::unique_ptr<NanaBox::GuestFilesystemInventoryRpc::Server> Inventory;
            HRESULT InventoryError=S_OK;
            try{Inventory=std::make_unique<NanaBox::GuestFilesystemInventoryRpc::Server>(State.Store.Root.wstring(),State.Store.Name);}
            catch(...){InventoryError=Mile::WinRT::ToHResultError().code();}
            std::unique_ptr<NanaBox::GuestFilesystemMaintenanceRpc::Server> Maintenance;
            HRESULT MaintenanceError=E_NOTIMPL;
            if(State.Store.Name==L"NanaBox.Runtime"&&!::_wcsicmp(State.Store.Root.wstring().c_str(),DefaultRoot().c_str()))
            {
                try
                {Maintenance=std::make_unique<NanaBox::GuestFilesystemMaintenanceRpc::Server>([](){NanaBox::EnsureGuestFilesystemHostRegistration(true);});MaintenanceError=S_OK;}
                catch(...){MaintenanceError=Mile::WinRT::ToHResultError().code();}
            }
            // Discovery failure must not prevent VM startup/shutdown management.
            // A squatted endpoint is not permission to replace another listener.
            State.Store.Edit([&](Json& Data)
            {Data["GuestFilesystemDiscovery"]={{"Available",bool(Inventory)}, {"HResult",static_cast<std::uint32_t>(InventoryError)}};
                Data["GuestFilesystemMaintenance"]={{"Available",bool(Maintenance)},{"HResult",static_cast<std::uint32_t>(MaintenanceError)}};});
            Supervise(State);Maintenance.reset();Inventory.reset();State.Report(SERVICE_STOPPED);
        }
        catch (...) { State.Report(SERVICE_STOPPED, static_cast<DWORD>(Mile::WinRT::ToHResultError().code())); }
    }
}

int NanaBox::RunRuntimeService(std::wstring const& Root, std::wstring const& Name) noexcept
{
    try
    {
        Context State(Root, Name); Active = &State;
        auto Reset = Mile::ScopeExitTaskHandler([]() { Active = nullptr; });
        SERVICE_TABLE_ENTRYW Table[]{{const_cast<LPWSTR>(Name.c_str()), ServiceMain}, {nullptr, nullptr}};
        winrt::check_bool(::StartServiceCtrlDispatcherW(Table)); return 0;
    }
    catch (...) { return static_cast<int>(Mile::WinRT::ToHResultError().code()); }
}

nlohmann::json NanaBox::ReadRuntimeGuestFilesystemState(std::wstring const& Root,
    std::wstring const& Name, std::string const& ManagedId, HANDLE CallerToken,
    std::function<void(char const*)> const& Trace)
{
    auto Stage=[&](char const* Value){if(Trace)Trace(Value);};
    Stage("runtime authorization caller");
    if (!::IsUserAnAdmin()) throw winrt::hresult_access_denied();
    if ((ManagedId.size() != 36 && ManagedId.size() != 38) || winrt::guid(ManagedId) == winrt::guid{})
        throw winrt::hresult_invalid_argument(L"Invalid managed virtual machine identifier.");
    TOKEN_TYPE Type{}; TOKEN_ELEVATION Elevation{}; DWORD Bytes = 0;
    winrt::check_bool(::GetTokenInformation(CallerToken, TokenType, &Type, sizeof(Type), &Bytes));
    winrt::check_bool(::GetTokenInformation(CallerToken, TokenElevation, &Elevation, sizeof(Elevation), &Bytes));
    if (Type != TokenPrimary || Elevation.TokenIsElevated) throw winrt::hresult_access_denied();
    ::GetTokenInformation(CallerToken, TokenUser, nullptr, 0, &Bytes);
    if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || Bytes < sizeof(TOKEN_USER) || Bytes > 65536)
        throw winrt::hresult_access_denied();
    std::vector<BYTE> User(Bytes);
    winrt::check_bool(::GetTokenInformation(CallerToken, TokenUser, User.data(), Bytes, &Bytes));
    LPWSTR SidText = nullptr;
    winrt::check_bool(::ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(User.data())->User.Sid, &SidText));
    auto FreeSid = Mile::ScopeExitTaskHandler([&]() { ::LocalFree(SidText); });
    auto Sid = winrt::to_string(SidText);
    if (!IsGuestFilesystemAccountSid(Sid)) throw winrt::hresult_access_denied();

    Stage("runtime service ownership");
    Catalog Store(Root, Name);
    auto Service = OpenService(Store, SERVICE_QUERY_CONFIG | SERVICE_QUERY_STATUS);
    auto RequireService = [&]()
    {
        SERVICE_STATUS Status{}; winrt::check_bool(::QueryServiceStatus(Service.get(), &Status));
        if (Status.dwCurrentState != SERVICE_RUNNING) throw winrt::hresult_access_denied(L"The runtime service is not running.");
    };
    RequireService();
    auto DirectoryGuard = Store.Check();
    auto ReadEntry = [&]()
    {
        Json Selected; unsigned Count = 0;
        Store.Edit([&](Json& Data)
        {
            for (auto const& Entry : Data.at("Machines"))
                if (winrt::guid(Entry.at("Id").get<std::string>()) == winrt::guid(ManagedId)) { Selected = Entry; ++Count; }
            if(Count==1)
            {
                auto Access=RequireApprovedGuestFilesystemAccess(Selected.at("GuestFilesystemApproval"),Sid);
                ValidateGuestFilesystemAliasReservation(Data.at("Machines"),Selected.at("Id").get<std::string>(),Access);
            }
        }, false, 1000);
        if (Count != 1) throw winrt::hresult_access_denied(L"The managed virtual machine identity is ambiguous or missing.");
        return Selected;
    };
    Stage("runtime approved policy");
    auto Entry = ReadEntry();
    auto Approval = Entry.at("GuestFilesystemApproval");
    (void)RequireApprovedGuestFilesystemAccess(Approval, Sid);
    Stage("runtime approved snapshot");
    auto Snapshot = Store.Root / (winrt::to_hstring(Entry.at("Id").get<std::string>()).c_str() + std::wstring(L".7b"));
    if (Entry.at("SnapshotPath").get<std::string>() != winrt::to_string(Snapshot.wstring()))
        throw winrt::hresult_access_denied(L"The approved configuration is outside this service.");
    auto SnapshotGuard = RequireProtectedStorage(Snapshot);
    auto Configuration = DeserializeConfiguration(RuntimeStorage::ReadProtectedText(Snapshot, 16 * 1024 * 1024));
    if (Entry.at("Name") != Configuration.Name) throw winrt::hresult_access_denied(L"The approved configuration identity changed.");
    Stage("runtime owner adoption");
    Worker Vm;
    if (!Adopt(Store, Entry, Vm, PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE) || !Alive(Vm)) throw winrt::hresult_access_denied(L"The managed runtime is unavailable.");
    Stage("runtime owner image");
    auto Image = Fs::path(winrt::to_hstring(Vm.Profile.at("ImagePath").get<std::string>()).c_str());
    auto HostId = Image.parent_path().filename().wstring();
    if (HostId.size() <= 5 || winrt::guid(std::wstring_view(HostId).substr(5)) == winrt::guid{})
        throw winrt::hresult_access_denied(L"The runtime host identity is invalid.");
    auto HostGuard = RequireProtectedStorage(Image.parent_path());
    auto ImageGuard = RequireProtectedStorage(Image);
    FILETIME Created{}, Exited{}, Kernel{}, UserTime{};
    winrt::check_bool(::GetProcessTimes(Vm.Process.get(), &Created, &Exited, &Kernel, &UserTime));
    RuntimeControlOwner Owner{::GetProcessId(Vm.Process.get()),
        (static_cast<std::uint64_t>(Created.dwHighDateTime) << 32) | Created.dwLowDateTime};
    Stage("runtime live status");
    auto Status = Control(Vm, "Status", 1000);
    RequireRuntimeHcsIdentity(Configuration,Status);
    Stage("runtime instance binding");
    auto Bound = BindGuestFilesystemRuntime(Approval, Status, Owner, Sid);
    auto Result = ConfirmGuestFilesystemRuntime(Entry, Bound, Owner, Sid, [&]()
    {
        Stage("runtime final epoch");
        return RequestRuntimeControlFromOwner(Snapshot.wstring(),
            {{"Version", 1}, {"Command", "Status"}, {"ExpectedInstance", Bound.at("Instance")}}, Owner, 1000);
    }, [&](){Stage("runtime final approval");return ReadEntry();});
    Stage("runtime final owner lifetime");
    if (!Alive(Vm)) throw winrt::hresult_access_denied(L"The approved runtime exited.");
    Stage("runtime final service status");
    RequireService();
    return Result;
}

nlohmann::json NanaBox::ReadRuntimeGuestFilesystemInventory(std::wstring const& Root,
    std::wstring const& Name,HANDLE CallerToken,std::uint32_t Offset,
    std::function<void()> const& CheckCancellation)
{
    if(!::IsUserAnAdmin())throw winrt::hresult_access_denied();
    TOKEN_TYPE Type{};TOKEN_ELEVATION Elevation{};DWORD Bytes=0,Session=0,AppContainer=0;
    winrt::check_bool(::GetTokenInformation(CallerToken,TokenType,&Type,sizeof(Type),&Bytes));
    winrt::check_bool(::GetTokenInformation(CallerToken,TokenElevation,&Elevation,sizeof(Elevation),&Bytes));
    winrt::check_bool(::GetTokenInformation(CallerToken,TokenSessionId,&Session,sizeof(Session),&Bytes));
    winrt::check_bool(::GetTokenInformation(CallerToken,TokenIsAppContainer,&AppContainer,sizeof(AppContainer),&Bytes));
    if(Type!=TokenPrimary||Elevation.TokenIsElevated||!Session||AppContainer||::IsTokenRestricted(CallerToken))
        throw winrt::hresult_access_denied();
    ::GetTokenInformation(CallerToken,TokenUser,nullptr,0,&Bytes);
    if(::GetLastError()!=ERROR_INSUFFICIENT_BUFFER||Bytes<sizeof(TOKEN_USER)||Bytes>65536)
        throw winrt::hresult_access_denied();
    std::vector<BYTE> User(Bytes);
    winrt::check_bool(::GetTokenInformation(CallerToken,TokenUser,User.data(),Bytes,&Bytes));
    LPWSTR SidText=nullptr;
    winrt::check_bool(::ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(User.data())->User.Sid,&SidText));
    auto FreeSid=Mile::ScopeExitTaskHandler([&](){::LocalFree(SidText);});
    auto Sid=winrt::to_string(SidText);
    if(!IsGuestFilesystemAccountSid(Sid))throw winrt::hresult_access_denied();

    auto Deadline=::GetTickCount64()+5000;
    auto Check=[&]()
    {
        if(CheckCancellation)CheckCancellation();
        if(::GetTickCount64()>=Deadline)winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
    };
    Catalog Store(Root,Name);
    auto Service=OpenService(Store,SERVICE_QUERY_CONFIG|SERVICE_QUERY_STATUS);
    auto RequireRunning=[&]()
    {
        SERVICE_STATUS Status{};winrt::check_bool(::QueryServiceStatus(Service.get(),&Status));
        if(Status.dwCurrentState!=SERVICE_RUNNING)throw winrt::hresult_access_denied();
    };
    RequireRunning();auto DirectoryGuard=Store.Check();
    Json Machines;
    Store.Edit([&](Json& Data){Machines=Data.at("Machines");},false,1000);
    Check();
    auto Page=BuildGuestFilesystemInventoryPage(Machines,Sid,Offset,[&](std::string const& Id)
    {
        // Reuse the existing protected snapshot, SCM, actual owner PID/FILETIME,
        // final epoch and final approval checks. Catalog Phase is not proof.
        return ReadRuntimeGuestFilesystemState(Root,Name,Id,CallerToken);
    },Check);
    Store.Edit([&](Json& Data){ConfirmGuestFilesystemInventoryPolicy(Data.at("Machines"),Sid,Page);},false,1000);
    RequireRunning();Check();
    return Page;
}

nlohmann::json NanaBox::DiscoverRuntimeServiceMachines()
{
    if (!::IsUserAnAdmin()) throw winrt::hresult_access_denied();
    ServiceHandle manager(::OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ENUMERATE_SERVICE | SC_MANAGER_CONNECT));
    winrt::check_bool(bool(manager));
    Json rows = Json::array(), failures = Json::array();
    DWORD resume = 0;
    auto deadline = ::GetTickCount64() + 3000;
    for (;;)
    {
        std::vector<BYTE> buffer(256 * 1024);
        DWORD needed = 0, count = 0;
        auto success = ::EnumServicesStatusExW(manager.get(), SC_ENUM_PROCESS_INFO, SERVICE_WIN32,
            SERVICE_STATE_ALL, buffer.data(), static_cast<DWORD>(buffer.size()), &needed, &count, &resume, nullptr);
        auto error = success ? ERROR_SUCCESS : ::GetLastError();
        if (!success && error != ERROR_MORE_DATA) winrt::throw_hresult(HRESULT_FROM_WIN32(error));
        auto services = reinterpret_cast<ENUM_SERVICE_STATUS_PROCESSW*>(buffer.data());
        for (DWORD index = 0; index < count; ++index)
        {
            auto name = std::wstring(services[index].lpServiceName);
            if (name != L"NanaBox.Runtime" && name.rfind(L"NanaBox.Runtime.Test-", 0) != 0) continue;
            try
            {
                ServiceHandle service(::OpenServiceW(manager.get(), name.c_str(), SERVICE_QUERY_CONFIG));
                winrt::check_bool(bool(service));
                DWORD bytes = 0;
                ::QueryServiceConfigW(service.get(), nullptr, 0, &bytes);
                if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes > 65536 || bytes < sizeof(QUERY_SERVICE_CONFIGW))
                    throw winrt::hresult_access_denied();
                std::vector<BYTE> configBuffer(bytes);
                auto config = reinterpret_cast<QUERY_SERVICE_CONFIGW*>(configBuffer.data());
                winrt::check_bool(::QueryServiceConfigW(service.get(), config, bytes, &bytes));
                int argc = 0;
                auto argv = ::CommandLineToArgvW(config->lpBinaryPathName, &argc);
                winrt::check_pointer(argv);
                auto free = Mile::ScopeExitTaskHandler([&]() { ::LocalFree(argv); });
                if (argc != 4 || ::wcscmp(argv[1], L"--runtime-service") || ::_wcsicmp(argv[3], name.c_str()))
                    throw winrt::hresult_access_denied();
                Catalog store(argv[2], name);
                ValidateServiceRegistration(store, service.get());
                auto data = store.Edit([](Json&) {}, false, 250);
                if (data.at("Machines").size() > 4096) throw winrt::hresult_invalid_argument();
                for (auto const& profile : data.at("Machines"))
                {
                    auto id = CanonicalNativeCheckpointId(profile.at("Id").get<std::string>());
                    auto snapshot = store.Root / (std::wstring(winrt::to_hstring(id)) + L".7b");
                    if (::_wcsicmp(snapshot.c_str(), winrt::to_hstring(profile.at("SnapshotPath").get<std::string>()).c_str()))
                        throw winrt::hresult_access_denied();
                    Json row{{"Id", id}, {"ServiceName", winrt::to_string(name)}, {"Root", winrt::to_string(store.Root.wstring())},
                        {"Name", profile.at("Name")}, {"SourcePath", profile.at("SourcePath")},
                        {"SnapshotPath", winrt::to_string(snapshot.wstring())}, {"Policy", profile.at("Policy")},
                        {"State", "Unknown"}, {"StateVerified", false}, {"LastError", profile.value("LastError", std::string())}};
                    auto pid = profile.value("ProcessId", 0UL);
                    if (!pid && profile.value("Phase", std::string()) == "Stopped") row["State"] = "Stopped";
                    if (::GetTickCount64() < deadline && pid)
                    {
                        try
                        {
                            Worker worker; worker.Profile = profile;
                            worker.Process.attach(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid));
                            if (worker.Process && Alive(worker))
                            {
                                FILETIME created{}, exited{}, kernel{}, user{};
                                winrt::check_bool(::GetProcessTimes(worker.Process.get(), &created, &exited, &kernel, &user));
                                auto epoch = (static_cast<std::uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime;
                                if (epoch != profile.at("CreationTime").get<std::uint64_t>()) throw winrt::hresult_access_denied();
                                auto status = Control(worker, "Status", 200);
                                row["State"] = status.at("State"); row["StateVerified"] = true;
                            }
                        }
                        catch (...) {} // Unknown never becomes a false stopped observation.
                    }
                    if (profile.value("PendingAction", std::string()) == "Start" || profile.value("Phase", std::string()) == "Starting")
                    { row["State"] = "Starting"; row["StateVerified"] = false; }
                    else if (profile.value("PendingAction", std::string()) == "Stop")
                    { row["State"] = "Stopping"; row["StateVerified"] = false; }
                    rows.push_back(std::move(row));
                }
            }
            catch (...) { failures.push_back(winrt::to_string(name)); }
        }
        if (success) break;
    }
    return {{"Version", 1}, {"Success", true}, {"Machines", std::move(rows)}, {"UnavailableServices", std::move(failures)}};
}

nlohmann::json NanaBox::ExecuteRuntimeServiceAction(Json const& Request)
{
    if (!::IsUserAnAdmin()) throw winrt::hresult_access_denied();
    if(Request.at("Action")=="GuestFilesystemMaintenance")
    {
        for(auto const& [key,value]:Request.items())if(key!="Action"&&key!="Operation")throw winrt::hresult_invalid_argument();
        auto operation=Request.at("Operation").get<std::string>();
        if(operation!="Repair"&&operation!="Uninstall")throw winrt::hresult_invalid_argument();
        return GuestFilesystemMaintenanceRpc::Request(operation=="Repair"?GuestFilesystemHostMaintenanceAction::Repair:GuestFilesystemHostMaintenanceAction::Uninstall);
    }
    auto Name = winrt::to_hstring(Request.value("ServiceName", "NanaBox.Runtime"));
    auto Root = Request.contains("Root") ? winrt::to_hstring(Request.at("Root").get<std::string>()) : winrt::hstring(DefaultRoot());
    Catalog Store(Root.c_str(), Name.c_str());
    auto Action = Request.at("Action").get<std::string>();
    if (Action == "Install") { Install(Store); return {{"Success", true}}; }
    if (Action == "RemoveService")
    {
        auto Service = OpenService(Store, SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE);
        SERVICE_STATUS Status{}; ::ControlService(Service.get(), SERVICE_CONTROL_STOP, &Status);
        auto Deadline = ::GetTickCount64() + 670000;
        do { winrt::check_bool(::QueryServiceStatus(Service.get(), &Status)); if (Status.dwCurrentState == SERVICE_STOPPED) break; ::Sleep(500); } while (::GetTickCount64() < Deadline);
        if (Status.dwCurrentState != SERVICE_STOPPED) winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
        winrt::check_bool(::DeleteService(Service.get())); return {{"Success", true}};
    }
    Store.Check();
    if (Action == "RefreshConfiguration") return RefreshRuntimeServiceConfiguration(Store, Request);
    if (Action == "List") { auto Data = Store.Edit([](Json&) {}); Data["Success"] = true; return Data; }
    if(Action=="GuestProcess"||Action=="GuestProcessStatus"||Action=="GuestRuntimeStatus")
    {
        for(auto const& [key,value]:Request.items())if(key!="Action"&&key!="Id"&&key!="Request"&&
            key!="ExpectedInstance"&&key!="Root"&&key!="ServiceName")throw winrt::hresult_invalid_argument(L"Unexpected process management argument.");
        bool statusOnly=Action!="GuestProcess";
        if(!statusOnly)(void)HcsWorkflows::ParseProcessRequest(Request.at("Request"));
        else if(Request.contains("Request")||Request.contains("ExpectedInstance"))throw winrt::hresult_invalid_argument();
        auto deadline=::GetTickCount64()+30000;
        auto remaining=[&]()->DWORD
        {auto now=::GetTickCount64();if(now>=deadline)winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));return static_cast<DWORD>(deadline-now);};
        auto id=CanonicalNativeCheckpointId(Request.at("Id").get<std::string>());
        auto service=OpenService(Store,SERVICE_QUERY_CONFIG|SERVICE_QUERY_STATUS);Json profile;unsigned count=0;
        Store.Edit([&](Json& data)
        {for(auto const& item:data.at("Machines"))if(CanonicalNativeCheckpointId(item.at("Id").get<std::string>())==id){profile=item;++count;}},false,1000);
        if(count!=1)throw winrt::hresult_access_denied(L"The managed VM identity is missing or ambiguous.");
        auto snapshot=Store.Root/(winrt::to_hstring(profile.at("Id").get<std::string>()).c_str()+std::wstring(L".7b"));
        if(profile.at("SnapshotPath").get<std::string>()!=winrt::to_string(snapshot.wstring()))throw winrt::hresult_access_denied();
        auto snapshotGuard=RequireProtectedStorage(snapshot);
        auto configuration=DeserializeConfiguration(RuntimeStorage::ReadProtectedText(snapshot,16*1024*1024));
        if(profile.at("Name")!=configuration.Name)throw winrt::hresult_access_denied();
        if(!profile.value("PendingAction",std::string()).empty())
            throw winrt::hresult_error(E_PENDING,L"Finish the queued runtime action before process work.");
        Worker worker;
        if(Adopt(Store,profile,worker,PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE)&&Alive(worker))
        {
            auto status=Control(worker,"Status",(std::min)(1000UL,remaining()));auto instance=RuntimeInstanceFromStatus(status);
            RequireRuntimeHcsIdentity(configuration,status);
            if(statusOnly){status["Success"]=true;status["Instance"]=instance;return status;}
            if(!Request.contains("ExpectedInstance"))
                throw winrt::hresult_invalid_argument(L"Refresh the exact live runtime instance before process work.");
            if(Request.contains("ExpectedInstance"))RuntimeControlDetail::RequireInstance(Request.at("ExpectedInstance"),instance);
            FILETIME created{},exited{},kernel{},user{};winrt::check_bool(::GetProcessTimes(worker.Process.get(),&created,&exited,&kernel,&user));
            RuntimeControlOwner owner{::GetProcessId(worker.Process.get()),(static_cast<std::uint64_t>(created.dwHighDateTime)<<32)|created.dwLowDateTime};
            return RequestRuntimeControlFromOwner(snapshot.wstring(),{{"Version",1},{"Command","GuestProcess"},
                {"ExpectedInstance",instance},{"Request",Request.at("Request")}},owner,remaining());
        }
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY),L"The managed runtime is not available; process work never starts or replaces it.");
    }
    if(Action=="NativeCheckpoint")
    {
        for(auto const& [key,value]:Request.items())if(key!="Action"&&key!="Id"&&key!="Request"&&
            key!="ExpectedInstance"&&key!="Root"&&key!="ServiceName")throw winrt::hresult_invalid_argument(L"Unexpected checkpoint management argument.");
        auto command=ParseNativeCheckpointRequest(Request.at("Request"));
        auto deadline=::GetTickCount64()+(command.Action==NativeCheckpointAction::List?command.PageTimeoutMilliseconds:300000);
        auto remaining=[&]()->DWORD
        {auto now=::GetTickCount64();if(now>=deadline)winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));return static_cast<DWORD>(deadline-now);};
        auto id=CanonicalNativeCheckpointId(Request.at("Id").get<std::string>());
        auto service=OpenService(Store,SERVICE_QUERY_CONFIG|SERVICE_QUERY_STATUS);Json profile;unsigned count=0;
        Store.Edit([&](Json& data)
        {for(auto const& item:data.at("Machines"))if(CanonicalNativeCheckpointId(item.at("Id").get<std::string>())==id){profile=item;++count;}},false,1000);
        if(count!=1)throw winrt::hresult_access_denied(L"The managed VM identity is missing or ambiguous.");
        auto snapshot=Store.Root/(winrt::to_hstring(profile.at("Id").get<std::string>()).c_str()+std::wstring(L".7b"));
        if(profile.at("SnapshotPath").get<std::string>()!=winrt::to_string(snapshot.wstring()))throw winrt::hresult_access_denied();
        auto snapshotGuard=RequireProtectedStorage(snapshot);
        auto configuration=DeserializeConfiguration(RuntimeStorage::ReadProtectedText(snapshot,16*1024*1024));
        if(profile.at("Name")!=configuration.Name)throw winrt::hresult_access_denied();
        if(command.Action!=NativeCheckpointAction::List&&!profile.value("PendingAction",std::string()).empty())
            throw winrt::hresult_error(E_PENDING,L"Finish the queued runtime action before checkpoint work.");
        Worker worker;
        if(Adopt(Store,profile,worker,PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE)&&Alive(worker))
        {
            auto status=Control(worker,"Status",(std::min)(1000UL,remaining()));auto instance=RuntimeInstanceFromStatus(status);
            RequireRuntimeHcsIdentity(configuration,status);
            if(command.Action!=NativeCheckpointAction::List&&!Request.contains("ExpectedInstance"))
                throw winrt::hresult_invalid_argument(L"Refresh the exact live runtime instance before checkpoint work.");
            if(Request.contains("ExpectedInstance"))RuntimeControlDetail::RequireInstance(Request.at("ExpectedInstance"),instance);
            FILETIME created{},exited{},kernel{},user{};winrt::check_bool(::GetProcessTimes(worker.Process.get(),&created,&exited,&kernel,&user));
            RuntimeControlOwner owner{::GetProcessId(worker.Process.get()),(static_cast<std::uint64_t>(created.dwHighDateTime)<<32)|created.dwLowDateTime};
            return RequestRuntimeControlFromOwner(snapshot.wstring(),{{"Version",1},{"Command","NativeCheckpoint"},
                {"ExpectedInstance",instance},{"Request",Request.at("Request")}},owner,remaining());
        }
        if(Request.contains("ExpectedInstance"))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The selected runtime exited; refresh before continuing.");
        if(PossibleOwnedWorker(profile)||OwnedByAnotherFrontend(profile))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"The runtime owner is unavailable; it was not replaced for checkpoint work.");
        // Metadata reads and stopped storage transactions never launch a VM.
        // Mutations independently reacquire VM ownership and reject live HCS.
        VirtualMachineRuntime stopped(snapshot.wstring());
        (void)remaining();
        auto result=stopped.ExecuteNativeCheckpointRequest(Request.at("Request"),{});result["Instance"]=nullptr;return result;
    }
    if (Action == "Register")
    {
        // Publish source/snapshot references under the same global lifetime
        // used by reclamation. Never acquire VM ownership under this lock.
        CheckpointArtifactStore::Guard artifactPublication;
        auto Source = ::GetAbsolutePath(winrt::to_hstring(Request.at("ConfigurationPath").get<std::string>()).c_str());
        auto Policy = NormalizePolicy(Request.value("Policy", Json::object()));
        auto Content = ::ReadAllTextFromUtf8TextFile(Source);
        auto Configuration = NanaBox::DeserializeConfiguration(Content);
        CheckpointArtifactRegistry artifactRegistry;auto workingDirectory=Fs::path(Source).parent_path().wstring();
        artifactRegistry.EnrollConfiguration(Source,workingDirectory);
        RegisterCheckpointConfigurationImports(artifactRegistry,Source,Configuration,workingDirectory);
        RegisterCheckpointConfigurationExposures(artifactRegistry,Configuration,workingDirectory);
        auto sourceLease=artifactRegistry.AcquireReferences(Source,ExistingCheckpointConfigurationReferences(Configuration,workingDirectory),"Creation");
        auto releaseReferences=Mile::ScopeExitTaskHandler([&](){try{artifactRegistry.ReleaseStoppedReferences(sourceLease);}catch(...){}});
        std::string Id;
        Store.Edit([&](Json& Data)
        {
            for (auto& Entry : Data["Machines"])
                if (::_wcsicmp(winrt::to_hstring(Entry.at("SourcePath").get<std::string>()).c_str(), Source.c_str()) == 0)
                {
                    auto registered=NanaBox::DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(
                        winrt::to_hstring(Entry.at("SnapshotPath").get<std::string>()).c_str()));
                    if(registered.HcsIdentity.KernelName(registered.Name)!=Configuration.HcsIdentity.KernelName(Configuration.Name)||
                        !NanaBox::SameHcsNamespaceIdentity(registered.HcsIdentity,Configuration.HcsIdentity))
                        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"Unregister the old worker identity before registering a different HCS identity at this path.");
                    Id = Entry.at("Id"); Entry["Policy"] = Policy; return;
                }
            for (auto const& Entry : Data["Machines"])
            {
                auto registered=NanaBox::DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(
                    winrt::to_hstring(Entry.at("SnapshotPath").get<std::string>()).c_str()));
                if (NanaBox::RuntimeVmMutexName(registered.HcsIdentity.KernelName(registered.Name)) ==
                    NanaBox::RuntimeVmMutexName(Configuration.HcsIdentity.KernelName(Configuration.Name)))
                    throw winrt::hresult_invalid_argument(L"This persistent HCS kernel identity is already registered.");
            }
            GUID Guid{}; winrt::check_hresult(::CoCreateGuid(&Guid)); Id = winrt::to_string(::FromGuid(Guid));
            auto Snapshot = Store.Root / (winrt::to_hstring(Id).c_str() + std::wstring(L".7b"));
            ::WriteAllTextToUtf8TextFile(Snapshot.wstring(), Content.substr(3)); Protect(Snapshot);
            Data["Machines"].push_back({{"Id", Id}, {"Name", Configuration.Name}, {"SourcePath", winrt::to_string(Source)}, {"SnapshotPath", winrt::to_string(Snapshot.wstring())},
                {"WorkingDirectory", winrt::to_string(Fs::path(Source).parent_path().wstring())}, {"Policy", Policy},
                {"PendingAction", ""}, {"RequestSequence", 0}, {"WasRunning", false}, {"Phase", "Stopped"}, {"ProcessId", 0}});
        });
        artifactRegistry.EnrollConfiguration((Store.Root/(winrt::to_hstring(Id).c_str()+std::wstring(L".7b"))).wstring(),workingDirectory);
        return {{"Success", true}, {"Id", Id}};
    }
    if (Action == "ApproveGuestFilesystemAccess" || Action == "RevokeGuestFilesystemAccess")
    {
        for (auto Item = Request.begin(); Item != Request.end(); ++Item)
            if (Item.key() != "Action" && Item.key() != "ServiceName" && Item.key() != "Root" && Item.key() != "Id" &&
                Item.key() != "ExpectedRevision" && !(Action == "ApproveGuestFilesystemAccess" && Item.key() == "Access"))
                throw winrt::hresult_invalid_argument(L"Unexpected guest filesystem approval argument.");
        auto RegistrationGuard = OpenService(Store, SERVICE_QUERY_CONFIG);
        // Never promote preferences in a user-writable .7b file implicitly.
        // This explicit administrative operation updates protected metadata.
        auto Id = Request.at("Id").get<std::string>();
        if ((Id.size() != 36 && Id.size() != 38) || winrt::guid(Id) == winrt::guid{})
            throw winrt::hresult_invalid_argument(L"Invalid managed virtual machine identifier.");
        GuestFilesystemAccessConfiguration Access;
        if (Action == "ApproveGuestFilesystemAccess")
        {
            Access = ToGuestFilesystemAccess(Request.at("Access"));
            if (!Access.Enabled) throw winrt::hresult_invalid_argument(L"Use the revoke operation to disable guest file access.");
            for (auto const& Sid : Access.AuthorizedUserSids) (void)ResolveGuestFilesystemUserSid(Sid);
        }
        auto Expected = Request.at("ExpectedRevision");
        (void)GuestFilesystemApprovalRevision(Expected);
        bool Found = false; Json Approval;
        Store.Edit([&](Json& Data)
        {
            for (auto& Entry : Data["Machines"]) if (Entry.at("Id") == Id)
            {
                if (Access.Enabled)
                {
                    auto Snapshot = Fs::path(winrt::to_hstring(Entry.at("SnapshotPath").get<std::string>()).c_str());
                    auto ExpectedPath = Store.Root / (winrt::to_hstring(Id).c_str() + std::wstring(L".7b"));
                    if (::_wcsicmp(Snapshot.c_str(), ExpectedPath.c_str()))
                        throw winrt::hresult_access_denied(L"The approved configuration does not belong to this runtime service.");
                    auto SnapshotGuard = RequireProtectedStorage(Snapshot);
                    // Validate the approved snapshot without substituting other
                    // VM settings. Revocation never depends on this file's health.
                    (void)DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(Snapshot.wstring()));
                }
                try { Approval = UpdateGuestFilesystemApproval(Entry.value("GuestFilesystemApproval", Json()), Expected, Access); }
                catch (GuestFilesystemApprovalConflict const&)
                { throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH), L"Guest file access approval changed; reload it before applying changes."); }
                try {ValidateGuestFilesystemAliasReservation(Data.at("Machines"),Entry.at("Id").get<std::string>(),Access);}
                catch(GuestFilesystemAliasConflict const&)
                {throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_DUP_NAME),L"Another virtual machine already uses this guest file access name.");}
                Entry["GuestFilesystemApproval"] = Approval; Found = true; break;
            }
        });
        if (!Found) throw winrt::hresult_invalid_argument(L"Managed virtual machine was not found.");
        return {{"Success", true}, {"Id", Id}, {"GuestFilesystemApproval", Approval}, {"Applied", false}};
    }
    if (Action == "Start" || Action == "Stop" || Action == "Policy")
    {
        // Verify SCM ownership before recording an operation that a later
        // supervisor could execute, not only when waking the service afterward.
        auto RegistrationGuard = OpenService(Store, SERVICE_QUERY_CONFIG);
        auto Id = Request.at("Id").get<std::string>(); bool Found = false;
        Store.Edit([&](Json& Data) { for (auto& Entry : Data["Machines"]) if (Entry.at("Id") == Id)
        {
            Found = true;
            if (Action == "Policy") Entry["Policy"] = NormalizePolicy(Request.at("Policy"));
            else { Entry["PendingAction"] = Action; Entry["RequestSequence"] = Entry.value("RequestSequence", 0ULL) + 1; }
            break;
        }});
        if (!Found) throw winrt::hresult_invalid_argument(L"Managed virtual machine was not found.");
        Wake(Store); return {{"Success", true}};
    }
    throw winrt::hresult_invalid_argument(L"Unknown runtime service operation.");
}

bool NanaBox::RuntimeServiceSelfTest()
{
    try
    {
        for (auto Policy : {Json{{"StartAction", "invalid"}}, Json{{"StopAction", "invalid"}}, Json{{"StartDelaySeconds", -1}},
            Json{{"StopTimeoutSeconds", 0}}, Json{{"StopTimeoutSeconds", 601}}, Json{{"ForceOnTimeout", "true"}}})
        { bool Rejected = false; try { ValidatePolicy(Policy); } catch (...) { Rejected = true; } if (!Rejected) return false; }
        if (NanaBox::RuntimeVmMutexName("CaseSensitiveDisplay") != NanaBox::RuntimeVmMutexName("casesensitivedisplay")) return false;
        auto Policy = NormalizePolicy(Json::object());
        return Policy.at("StartAction") == "Nothing" && Policy.at("StopAction") == "Shutdown" && Policy.at("ForceOnTimeout") == false;
    }
    catch (...) { return false; }
}
