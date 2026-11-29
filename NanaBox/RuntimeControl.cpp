#include "pch.h"
#include "RuntimeControl.h"
#include "VirtualMachineRuntime.h"
#include "Utils.h"
#include "NetworkPortSettings.h"
#include <Mile.Helpers.h>
#include <ShlObj.h>
#include <sddl.h>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <thread>
#pragma comment(lib, "advapi32.lib")

namespace
{
    using Json = nlohmann::json;
    constexpr DWORD MaximumMessage = 64 * 1024;

    winrt::handle MakeEvent()
    {
        winrt::handle Result(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
        winrt::check_pointer(Result.get());
        return Result;
    }

    void Transfer(HANDLE Pipe, void* Buffer, DWORD Size, bool Write, ULONGLONG Deadline)
    {
        auto Position = static_cast<unsigned char*>(Buffer);
        while (Size)
        {
            auto Event = MakeEvent();
            OVERLAPPED Operation{};
            Operation.hEvent = Event.get();
            DWORD Transferred = 0;
            BOOL Done = Write ? ::WriteFile(Pipe, Position, Size, &Transferred, &Operation)
                : ::ReadFile(Pipe, Position, Size, &Transferred, &Operation);
            if (!Done)
            {
                auto Error = ::GetLastError();
                if (Error != ERROR_IO_PENDING) winrt::throw_hresult(HRESULT_FROM_WIN32(Error));
                auto Now = ::GetTickCount64();
                auto Wait = ::WaitForSingleObject(Event.get(), Now >= Deadline ? 0 :
                    static_cast<DWORD>((std::min)(Deadline - Now, static_cast<ULONGLONG>(MAXDWORD - 1))));
                if (Wait != WAIT_OBJECT_0)
                {
                    ::CancelIoEx(Pipe, &Operation);
                    // OVERLAPPED and its event must outlive cancellation.
                    BOOL Completed = ::GetOverlappedResult(Pipe, &Operation, &Transferred, TRUE);
                    if (Wait == WAIT_TIMEOUT && Completed && Transferred)
                    {
                        Position += Transferred;
                        Size -= Transferred;
                        continue;
                    }
                    winrt::throw_hresult(HRESULT_FROM_WIN32(Wait == WAIT_TIMEOUT ? ERROR_TIMEOUT : ERROR_OPERATION_ABORTED));
                }
                winrt::check_bool(::GetOverlappedResult(Pipe, &Operation, &Transferred, FALSE));
            }
            if (!Transferred) winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_BROKEN_PIPE));
            Position += Transferred;
            Size -= Transferred;
        }
    }

    Json ReadMessage(HANDLE Pipe, ULONGLONG Deadline)
    {
        DWORD Size = 0;
        Transfer(Pipe, &Size, sizeof(Size), false, Deadline);
        if (!Size || Size > MaximumMessage) throw winrt::hresult_invalid_argument(L"Invalid runtime message size.");
        std::string Text(Size, '\0');
        Transfer(Pipe, Text.data(), Size, false, Deadline);
        return Json::parse(Text, [](int Depth, Json::parse_event_t, Json&)
        {
            if (Depth > 16) throw winrt::hresult_invalid_argument(L"Runtime message nesting is too deep.");
            return true;
        });
    }

    void WriteMessage(HANDLE Pipe, Json const& Message, ULONGLONG Deadline)
    {
        auto Text = Message.dump();
        if (Text.empty() || Text.size() > MaximumMessage) throw winrt::hresult_invalid_argument(L"Runtime message is too large.");
        DWORD Size = static_cast<DWORD>(Text.size());
        Transfer(Pipe, &Size, sizeof(Size), true, Deadline);
        Transfer(Pipe, Text.data(), Size, true, Deadline);
    }

    bool HasProtocolVersion(Json const& Message)
    {
        return Message.is_object() && Message.contains("Version") && Message.at("Version").is_number_integer() &&
            Message.at("Version").get<std::uint64_t>() == 1;
    }

    std::string ValidateInstance(Json const& Instance)
    {
        if (!Instance.is_object() || Instance.size() != 4 || !Instance.contains("RuntimeId") ||
            !Instance.at("RuntimeId").is_string())
            throw winrt::hresult_invalid_argument(L"Invalid runtime instance identity.");
        auto Id = Instance.at("RuntimeId").get<std::string>();
        if (Id.size() == 38 && Id.front() == '{' && Id.back() == '}') Id = Id.substr(1, 36);
        if (Id.size() != 36) throw winrt::hresult_invalid_argument(L"Invalid runtime instance identity.");
        for (size_t Index = 0; Index < Id.size(); ++Index)
        {
            char Ch = Id[Index];
            bool Separator = Index == 8 || Index == 13 || Index == 18 || Index == 23;
            if (Separator ? Ch != '-' : !((Ch >= '0' && Ch <= '9') || (Ch >= 'a' && Ch <= 'f') || (Ch >= 'A' && Ch <= 'F')))
                throw winrt::hresult_invalid_argument(L"Invalid runtime instance identity.");
        }
        GUID Parsed{};
        auto Text = winrt::to_hstring("{" + Id + "}");
        if (FAILED(::CLSIDFromString(Text.c_str(), &Parsed)) || ::IsEqualGUID(Parsed, GUID{}))
            throw winrt::hresult_invalid_argument(L"Invalid runtime instance identity.");
        for (auto Key : {"ProcessId", "ProcessCreationTime", "Generation"})
        {
            if (!Instance.contains(Key) || !Instance.at(Key).is_number_integer() ||
                (!Instance.at(Key).is_number_unsigned() && Instance.at(Key).get<std::int64_t>() <= 0) ||
                Instance.at(Key).get<std::uint64_t>() == 0)
                throw winrt::hresult_invalid_argument(L"Invalid runtime instance identity.");
        }
        if (Instance.at("ProcessId").get<std::uint64_t>() > MAXDWORD)
            throw winrt::hresult_invalid_argument(L"Invalid runtime owner process.");
        return Id;
    }

    std::uint64_t CreationTime(HANDLE Process)
    {
        FILETIME Created{}, Exited{}, Kernel{}, User{};
        winrt::check_bool(::GetProcessTimes(Process, &Created, &Exited, &Kernel, &User));
        return (static_cast<std::uint64_t>(Created.dwHighDateTime) << 32) | Created.dwLowDateTime;
    }

    void RequireInstance(Json const& Expected, Json const& Current)
    {
        auto ExpectedId = ValidateInstance(Expected), CurrentId = ValidateInstance(Current);
        if (::_stricmp(ExpectedId.c_str(), CurrentId.c_str()) != 0 ||
            Expected.at("ProcessId") != Current.at("ProcessId") ||
            Expected.at("ProcessCreationTime") != Current.at("ProcessCreationTime") ||
            Expected.at("Generation") != Current.at("Generation"))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH), L"The virtual machine runtime instance has changed.");
    }

    std::string ValidateRequest(Json const& Request)
    {
        if (!HasProtocolVersion(Request) || !Request.contains("Command") ||
            !Request.at("Command").is_string()) throw winrt::hresult_invalid_argument(L"Unsupported runtime control request.");
        auto Command = Request.at("Command").get<std::string>();
        bool Network = Command == "SetNetworkConnection";
        if (!Network && Command != "Status" && Command != "Pause" && Command != "Resume" &&
            Command != "Shutdown" && Command != "Restart" && Command != "ForcePowerOff" &&
            Command != "ForceRestart" && Command != "Save" && Command != "Reload")
            throw winrt::hresult_invalid_argument(L"Unknown runtime operation.");
        for (auto It = Request.begin(); It != Request.end(); ++It)
            if (It.key() != "Version" && It.key() != "Command" && It.key() != "ExpectedInstance" &&
                !(Network && (It.key() == "Index" || It.key() == "Connected")))
                throw winrt::hresult_invalid_argument(L"Unexpected runtime control argument.");
        if (Request.contains("ExpectedInstance")) ValidateInstance(Request.at("ExpectedInstance"));
        if (Network && (!Request.contains("Index") || !Request.at("Index").is_number_integer() ||
            Request.at("Index").get<std::int64_t>() < 0 || Request.at("Index").get<std::uint64_t>() > 1023 ||
            !Request.contains("Connected") || !Request.at("Connected").is_boolean()))
            throw winrt::hresult_invalid_argument(L"Invalid network connection request.");
        return Command;
    }

    Json ErrorResponse()
    {
        auto Error = Mile::WinRT::ToHResultError();
        return {{"Version", 1}, {"Success", false}, {"HResult", static_cast<std::uint32_t>(Error.code())},
            {"Message", winrt::to_string(Error.message())}};
    }

    struct ExitNotification
    {
        winrt::handle Event = MakeEvent();
        std::atomic<UINT_PTR> Generation{0};
    };

    // The owner serializes every runtime operation and exit cleanup on one
    // thread. HCS callbacks only publish notifications; they never touch state.
    void Serve(std::wstring const& PipeName, HANDLE Exited, std::function<bool()> const& ObserveExit,
        std::function<Json(Json const&)> const& Dispatch, std::wstring const& Security,
        std::function<void()> const& Ready = {})
    {
        PSECURITY_DESCRIPTOR Descriptor = nullptr;
        winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
            Security.c_str(), SDDL_REVISION_1, &Descriptor, nullptr));
        auto FreeDescriptor = Mile::ScopeExitTaskHandler([&]() { ::LocalFree(Descriptor); });
        SECURITY_ATTRIBUTES Attributes{sizeof(Attributes), Descriptor, FALSE};
        winrt::handle Pipe(::CreateNamedPipeW(PipeName.c_str(),
            PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
            1, MaximumMessage, MaximumMessage, 0, &Attributes));
        if (Pipe.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        auto ConnectedEvent = MakeEvent();
        if (Ready) Ready();
        for (;;)
        {
            if (::WaitForSingleObject(Exited, 0) == WAIT_OBJECT_0 && ObserveExit()) return;
            ::ResetEvent(ConnectedEvent.get());
            OVERLAPPED Connect{};
            Connect.hEvent = ConnectedEvent.get();
            BOOL Connected = ::ConnectNamedPipe(Pipe.get(), &Connect);
            auto Error = Connected ? ERROR_SUCCESS : ::GetLastError();
            if (Error == ERROR_IO_PENDING)
            {
                HANDLE Events[]{Exited, ConnectedEvent.get()};
                auto Wait = ::WaitForMultipleObjects(2, Events, FALSE, INFINITE);
                if (Wait != WAIT_OBJECT_0 + 1)
                {
                    auto WaitError = ::GetLastError();
                    ::CancelIoEx(Pipe.get(), &Connect);
                    DWORD Ignored = 0;
                    ::GetOverlappedResult(Pipe.get(), &Connect, &Ignored, TRUE);
                    ::DisconnectNamedPipe(Pipe.get());
                    if (Wait != WAIT_OBJECT_0) winrt::throw_hresult(HRESULT_FROM_WIN32(WaitError));
                    if (ObserveExit()) return;
                    continue;
                }
                DWORD Ignored = 0;
                if (!::GetOverlappedResult(Pipe.get(), &Connect, &Ignored, FALSE))
                {
                    Error = ::GetLastError();
                    ::DisconnectNamedPipe(Pipe.get());
                    if (Error == ERROR_NO_DATA || Error == ERROR_BROKEN_PIPE || Error == ERROR_PIPE_NOT_CONNECTED) continue;
                    winrt::throw_hresult(HRESULT_FROM_WIN32(Error));
                }
            }
            else if (Error != ERROR_SUCCESS && Error != ERROR_PIPE_CONNECTED)
            {
                ::DisconnectNamedPipe(Pipe.get());
                if (Error == ERROR_NO_DATA || Error == ERROR_BROKEN_PIPE || Error == ERROR_PIPE_NOT_CONNECTED) continue;
                winrt::throw_hresult(HRESULT_FROM_WIN32(Error));
            }
            try
            {
                Json Response;
                try
                {
                    auto Request = ReadMessage(Pipe.get(), ::GetTickCount64() + 5000);
                    ValidateRequest(Request);
                    Response = Dispatch(Request);
                    Response["Version"] = 1;
                    Response["Success"] = true;
                }
                catch (...) { Response = ErrorResponse(); }
                WriteMessage(Pipe.get(), Response, ::GetTickCount64() + 5000);
            }
            catch (...) { /* A disconnected or stalled client cannot stop its VM. */ }
            // DisconnectNamedPipe discards unread buffers. Ensure the client
            // consumed the framed response without an unbounded flush wait:
            // it acknowledges receipt with one byte within five seconds.
            try
            {
                unsigned char Acknowledged = 0;
                Transfer(Pipe.get(), &Acknowledged, 1, false, ::GetTickCount64() + 5000);
            }
            catch (...) {}
            ::DisconnectNamedPipe(Pipe.get());
        }
    }

    bool IsTrustedServer(HANDLE Pipe)
    {
        ULONG ProcessId = 0;
        winrt::check_bool(::GetNamedPipeServerProcessId(Pipe, &ProcessId));
        winrt::handle Process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, ProcessId));
        winrt::check_pointer(Process.get());
        HANDLE RawToken = nullptr;
        winrt::check_bool(::OpenProcessToken(Process.get(), TOKEN_QUERY, &RawToken));
        winrt::handle Token(RawToken);
        TOKEN_ELEVATION Elevation{};
        DWORD Size = 0;
        winrt::check_bool(::GetTokenInformation(Token.get(), TokenElevation, &Elevation, sizeof(Elevation), &Size));
        return Elevation.TokenIsElevated != 0;
    }

    winrt::handle OpenPipe(std::wstring const& PipeName, ULONGLONG Deadline)
    {
        winrt::handle Pipe;
        for (;;)
        {
            Pipe.attach(::CreateFileW(PipeName.c_str(), FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE,
                0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
            if (Pipe.get() != INVALID_HANDLE_VALUE) break;
            auto Error = ::GetLastError();
            if (Error != ERROR_PIPE_BUSY && Error != ERROR_FILE_NOT_FOUND) winrt::throw_hresult(HRESULT_FROM_WIN32(Error));
            auto Now = ::GetTickCount64();
            if (Now >= Deadline) winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
            if (!::WaitNamedPipeW(PipeName.c_str(), static_cast<DWORD>((std::min)(Deadline - Now, 100ULL))))
            {
                Error = ::GetLastError();
                if (Error != ERROR_SEM_TIMEOUT && Error != ERROR_FILE_NOT_FOUND) winrt::throw_hresult(HRESULT_FROM_WIN32(Error));
                ::Sleep(10);
            }
        }
        return Pipe;
    }

    Json Call(std::wstring const& PipeName, Json const& Request, DWORD Timeout, bool VerifyServer,
        NanaBox::RuntimeControlOwner const* ExpectedOwner = nullptr)
    {
        auto Deadline = ::GetTickCount64() + Timeout;
        auto Pipe = OpenPipe(PipeName, Deadline);
        if (VerifyServer && !IsTrustedServer(Pipe.get())) throw winrt::hresult_access_denied();
        winrt::handle Owner;
        if (Request.contains("ExpectedInstance") || ExpectedOwner)
        {
            NanaBox::RuntimeControlOwner Expected;
            if (ExpectedOwner) Expected = *ExpectedOwner;
            if (Request.contains("ExpectedInstance"))
            {
                auto const& Instance = Request.at("ExpectedInstance"); ValidateInstance(Instance);
                NanaBox::RuntimeControlOwner Bound{Instance.at("ProcessId").get<DWORD>(), Instance.at("ProcessCreationTime").get<std::uint64_t>()};
                if (ExpectedOwner && (Expected.ProcessId != Bound.ProcessId || Expected.ProcessCreationTime != Bound.ProcessCreationTime))
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH), L"Conflicting runtime owner identities.");
                Expected = Bound;
            }
            if (!Expected.ProcessId || !Expected.ProcessCreationTime) throw winrt::hresult_invalid_argument(L"Invalid runtime owner identity.");
            ULONG Pid = 0; winrt::check_bool(::GetNamedPipeServerProcessId(Pipe.get(), &Pid));
            if (Pid != Expected.ProcessId)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH), L"The runtime pipe owner has changed.");
            Owner.attach(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, Pid));
            winrt::check_pointer(Owner.get());
            if (::WaitForSingleObject(Owner.get(), 0) != WAIT_TIMEOUT || CreationTime(Owner.get()) != Expected.ProcessCreationTime)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH), L"The runtime owner process has changed.");
        }
        WriteMessage(Pipe.get(), Request, Deadline);
        auto Response = ReadMessage(Pipe.get(), Deadline);
        unsigned char Acknowledged = 1;
        // A complete response establishes the result. A failed cleanup ACK
        // must not turn a known successful operation into an apparent failure.
        try { Transfer(Pipe.get(), &Acknowledged, 1, true, Deadline); } catch (...) {}
        if (!HasProtocolVersion(Response) || !Response.contains("Success") ||
            !Response.at("Success").is_boolean()) throw winrt::hresult_invalid_argument(L"Invalid runtime response.");
        return Response;
    }
}

std::wstring NanaBox::RuntimeVmMutexName(std::string const& Value)
{
    std::wstring Name(winrt::to_hstring(Value));
    ::CharUpperBuffW(Name.data(), static_cast<DWORD>(Name.size()));
    std::uint64_t Hash = 14695981039346656037ull;
    for (auto Character : Name) { Hash ^= Character; Hash *= 1099511628211ull; }
    return L"Global\\NanaBox.VM." + std::to_wstring(Hash);
}

std::wstring NanaBox::RuntimeControlPipe(std::wstring const& ConfigurationPath)
{
    auto Path = ::GetAbsolutePath(ConfigurationPath);
    ::CharUpperBuffW(Path.data(), static_cast<DWORD>(Path.size()));
    std::uint64_t Hash = 14695981039346656037ull;
    for (wchar_t Character : Path) { Hash ^= static_cast<std::uint16_t>(Character); Hash *= 1099511628211ull; }
    return L"\\\\.\\pipe\\NanaBox.Runtime." + std::to_wstring(Hash);
}

unsigned long NanaBox::QueryRuntimeControlProcessId(std::wstring const& ConfigurationPath, unsigned long TimeoutMilliseconds)
{
    auto Pipe = OpenPipe(RuntimeControlPipe(ConfigurationPath), ::GetTickCount64() + TimeoutMilliseconds);
    if (!IsTrustedServer(Pipe.get())) throw winrt::hresult_access_denied();
    ULONG ProcessId = 0;
    winrt::check_bool(::GetNamedPipeServerProcessId(Pipe.get(), &ProcessId));
    return ProcessId;
}

nlohmann::json NanaBox::RuntimeInstanceFromStatus(Json const& Status)
{
    auto Identity = Json{{"RuntimeId", Status.at("RuntimeId")}, {"ProcessId", Status.at("ProcessId")},
        {"ProcessCreationTime", Status.at("ProcessCreationTime")}, {"Generation", Status.at("Generation")}};
    ValidateInstance(Identity);
    return Identity;
}

nlohmann::json NanaBox::RequestRuntimeControl(std::wstring const& ConfigurationPath, Json const& Request, DWORD TimeoutMilliseconds)
{
    ValidateRequest(Request);
    return Call(RuntimeControlPipe(ConfigurationPath), Request, TimeoutMilliseconds, true);
}

nlohmann::json NanaBox::RequestRuntimeControlFromOwner(std::wstring const& ConfigurationPath, Json const& Request,
    RuntimeControlOwner const& Owner, DWORD TimeoutMilliseconds)
{
    ValidateRequest(Request);
    if (!Owner.ProcessId || !Owner.ProcessCreationTime) throw winrt::hresult_invalid_argument(L"Invalid runtime owner identity.");
    return Call(RuntimeControlPipe(ConfigurationPath), Request, TimeoutMilliseconds, true, &Owner);
}

int NanaBox::RunRuntimeWorker(std::wstring const& ConfigurationPath, std::wstring const& WorkingDirectory, std::wstring const& ReadyEvent) noexcept
{
    try
    {
        if (!::IsUserAnAdmin()) throw winrt::hresult_access_denied();
        auto AbsolutePath = ::GetAbsolutePath(ConfigurationPath);
        auto PipeName = RuntimeControlPipe(AbsolutePath);
        auto Directory = WorkingDirectory.empty() ? std::filesystem::path(AbsolutePath).parent_path().wstring() : ::GetAbsolutePath(WorkingDirectory);
        winrt::handle Ready;
        if (!ReadyEvent.empty())
        {
            if (ReadyEvent.rfind(L"Global\\NanaBox.Runtime.Ready.", 0) != 0) throw winrt::hresult_invalid_argument(L"Invalid runtime readiness event.");
            Ready.attach(::OpenEventW(EVENT_MODIFY_STATE, FALSE, ReadyEvent.c_str()));
            winrt::check_pointer(Ready.get());
        }
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        auto Uninitialize = Mile::ScopeExitTaskHandler([]() { winrt::uninit_apartment(); });
        winrt::check_bool(::SetCurrentDirectoryW(Directory.c_str()));
        auto Notification = std::make_shared<ExitNotification>();
        VirtualMachineRuntime Runtime(AbsolutePath);
        auto Start = [&]()
        {
            Runtime.Start([Notification](UINT_PTR Generation)
            { Notification->Generation.store(Generation); ::SetEvent(Notification->Event.get()); },
            [](char const* Stage) { std::fprintf(stderr, "Runtime startup: %s\n", Stage); std::fflush(stderr); });
            if (Ready) winrt::check_bool(::SetEvent(Ready.get()));
        };
        bool Restarting = false;
        auto ObserveExit = [&]()
        {
            ::ResetEvent(Notification->Event.get());
            if (!Runtime.AcceptExit(Notification->Generation.exchange(0))) return false;
            if (!Restarting) return true;
            Restarting = false;
            Start();
            return false;
        };
        auto Dispatch = [&](Json const& Request)
        {
            auto Command = ValidateRequest(Request);
            auto Identity = Json{{"RuntimeId", Runtime.RuntimeId()}, {"ProcessId", ::GetCurrentProcessId()},
                {"ProcessCreationTime", CreationTime(::GetCurrentProcess())}, {"Generation", Runtime.Generation()}};
            if (Request.contains("ExpectedInstance")) RequireInstance(Request.at("ExpectedInstance"), Identity);
            if (Runtime.IsPowerTransitionPending() && (Command == "Pause" || Command == "Resume" || Command == "Save"))
                throw winrt::hresult_error(E_PENDING, L"The virtual machine is changing power state.");
            if (Command == "Pause") Runtime.SetPaused(true);
            else if (Command == "Resume") Runtime.SetPaused(false);
            else if (Command == "Save") { Runtime.SaveAndStop(); Restarting = false; }
            else if (Command == "Reload") Runtime.ReloadConfiguration();
            else if (Command == "Shutdown" || Command == "Restart")
            {
                if (!(Command == "Shutdown" && Runtime.IsPowerTransitionPending())) Runtime.RequestShutdown();
                Restarting = Command == "Restart";
            }
            else if (Command == "ForcePowerOff" || Command == "ForceRestart")
            { Runtime.ForcePowerOff(); Restarting = Command == "ForceRestart"; }
            else if (Command == "SetNetworkConnection")
                Runtime.SetNetworkAdapterConnected(Request.at("Index").get<std::size_t>(), Request.at("Connected").get<bool>());
            auto Controllers = Json::array();
            for (auto const& Controller : Runtime.Configuration().ScsiControllers)
                Controllers.push_back({{"Id", Controller.Id}, {"Name", Controller.Name}});
            auto Adapters = Json::array();
            for (auto const& Adapter : Runtime.Configuration().NetworkAdapters)
                Adapters.push_back({{"Index", Adapters.size()}, {"EndpointId", Adapter.EndpointId},
                    {"Name", Adapter.Name}, {"NetworkId", Adapter.NetworkId}, {"Connected", Adapter.Connected},
                    {"MacAddress", Adapter.MacAddress},
                    {"MacAddressMode", NanaBox::UsesDynamicMacAddress(Adapter) ? "Dynamic" : "Static"},
                    {"ExplicitMacAddressMode", !Adapter.MacAddressMode.empty()}});
            return Json{{"State", Runtime.IsPowerTransitionPending() ? "Stopping" : Runtime.IsPaused() ? "Paused" : "Running"},
                {"Name", Runtime.Configuration().Name}, {"RuntimeId", Runtime.RuntimeId()}, {"ProcessId", ::GetCurrentProcessId()},
                {"ProcessCreationTime", CreationTime(::GetCurrentProcess())}, {"Generation", Runtime.Generation()},
                {"ScsiControllers", Controllers}, {"NetworkAdapters", Adapters}, {"RestartPending", Restarting}};
        };
        unsigned Retries = 0;
        for (;;)
        {
            try
            {
                // Reserve the listener before starting the VM; a conflicting
                // pipe or invalid security descriptor cannot strand a new VM.
                Serve(PipeName, Notification->Event.get(), ObserveExit, Dispatch,
                    L"D:P(A;;GA;;;SY)(A;;GA;;;BA)", [&]() { if (!Runtime.IsRunning()) Start(); });
                return 0;
            }
            catch (...)
            {
                if (!Runtime.IsRunning()) throw;
                // Retain HCS handles and owned endpoints when the listener is
                // unavailable. Reopening control must not power off its guest.
                if (++Retries <= 3 || Retries % 60 == 0)
                {
                    auto Error = Mile::WinRT::ToHResultError();
                    std::fprintf(stderr, "Runtime listener retry: 0x%08X %s\n", static_cast<unsigned>(Error.code()), winrt::to_string(Error.message()).c_str());
                }
                ::Sleep(1000);
            }
        }
    }
    catch (...)
    {
        auto Error = Mile::WinRT::ToHResultError();
        std::fprintf(stderr, "Runtime worker failed: 0x%08X %s\n", static_cast<unsigned>(Error.code()), winrt::to_string(Error.message()).c_str());
        return static_cast<int>(Error.code());
    }
}

bool NanaBox::RuntimeControlSelfTest()
{
    try
    {
        if (RuntimeControlPipe(L"C:\\VmTests\\Guest.7b") != RuntimeControlPipe(L"c:\\vmtests\\guest.7b") ||
            RuntimeControlPipe(L"C:\\VmTests\\Guest.7b") == RuntimeControlPipe(L"C:\\VmTests\\Other.7b")) return false;
        for (auto Request : {Json{{"Version", 2}, {"Command", "Status"}},
            Json{{"Version", 1.0}, {"Command", "Status"}}, Json{{"Version", 4294967297ULL}, {"Command", "Status"}},
            Json{{"Version", 1}, {"Command", "Execute"}},
            Json{{"Version", 1}, {"Command", "Status"}, {"Path", "other"}},
            Json{{"Version", 1}, {"Command", "SetNetworkConnection"}, {"Index", -1}, {"Connected", true}},
            Json{{"Version", 1}, {"Command", "SetNetworkConnection"}, {"Index", 0}, {"Connected", "true"}}})
        {
            bool Rejected = false;
            try { ValidateRequest(Request); } catch (...) { Rejected = true; }
            if (!Rejected) return false;
        }
        if (ValidateRequest({{"Version", 1}, {"Command", "SetNetworkConnection"}, {"Index", 0}, {"Connected", false}})
            != "SetNetworkConnection") return false;

        auto ValidIdentity = Json{{"RuntimeId", "11111111-1111-4111-8111-111111111111"},
            {"ProcessId", 1234}, {"ProcessCreationTime", 5678}, {"Generation", 9}};
        auto RequestWithIdentity = [](Json const& Identity)
        { return Json{{"Version", 1}, {"Command", "Status"}, {"ExpectedInstance", Identity}}; };
        auto RejectsRequest = [&](Json const& Request)
        {
            try { ValidateRequest(Request); return false; }
            catch (...) { return true; }
        };
        auto MissingIdentityField = ValidIdentity; MissingIdentityField.erase("Generation");
        auto ExtraIdentityField = ValidIdentity; ExtraIdentityField["Unexpected"] = 1;
        if (!RejectsRequest(RequestWithIdentity(MissingIdentityField)) || !RejectsRequest(RequestWithIdentity(ExtraIdentityField))) return false;
        for (auto const& InvalidGuid : {"", "00000000-0000-0000-0000-000000000000", "11111111111141118111111111111111",
            "11111111-1111-4111-8111-11111111111Z"})
        {
            auto Invalid = ValidIdentity; Invalid["RuntimeId"] = InvalidGuid;
            if (!RejectsRequest(RequestWithIdentity(Invalid))) return false;
        }
        auto BracedIdentity = ValidIdentity; BracedIdentity["RuntimeId"] = "{11111111-1111-4111-8111-111111111111}";
        if (RejectsRequest(RequestWithIdentity(BracedIdentity))) return false;
        for (auto const& Field : {"ProcessId", "ProcessCreationTime", "Generation"})
        {
            auto Zero = ValidIdentity; Zero[Field] = 0;
            auto Negative = ValidIdentity; Negative[Field] = -1;
            auto Float = ValidIdentity; Float[Field] = 1.5;
            auto Boolean = ValidIdentity; Boolean[Field] = true;
            if (!RejectsRequest(RequestWithIdentity(Zero)) || !RejectsRequest(RequestWithIdentity(Negative)) ||
                !RejectsRequest(RequestWithIdentity(Float)) || !RejectsRequest(RequestWithIdentity(Boolean))) return false;
        }
        auto OversizedPid = ValidIdentity; OversizedPid["ProcessId"] = static_cast<std::uint64_t>(MAXDWORD) + 1;
        if (!RejectsRequest(RequestWithIdentity(OversizedPid))) return false;
        auto MatchMismatch = [](Json const& Expected, Json const& Current)
        {
            try { RequireInstance(Expected, Current); return false; }
            catch (winrt::hresult_error const& Error)
            { return Error.code() == HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH); }
            catch (...) { return false; }
        };
        RequireInstance(ValidIdentity, ValidIdentity);
        auto DifferentRuntimeId = ValidIdentity; DifferentRuntimeId["RuntimeId"] = "22222222-2222-4222-8222-222222222222";
        auto DifferentPid = ValidIdentity; DifferentPid["ProcessId"] = 1235;
        auto DifferentCreation = ValidIdentity; DifferentCreation["ProcessCreationTime"] = 5679;
        auto DifferentGeneration = ValidIdentity; DifferentGeneration["Generation"] = 10;
        for (auto const& Different : {DifferentRuntimeId, DifferentPid, DifferentCreation, DifferentGeneration})
            if (!MatchMismatch(Different, ValidIdentity)) return false;

        auto Exited = MakeEvent();
        GUID Id{};
        winrt::check_hresult(::CoCreateGuid(&Id));
        auto PipeName = L"\\\\.\\pipe\\NanaBox.Test.Runtime." + std::wstring(::FromGuid(Id).c_str());

        // A stale pipe owner must be rejected by the client before it writes
        // any bytes to the server. A passive private pipe records whether a
        // request frame reached it while Call performs its PID/time checks.
        GUID CurrentGuid{}; winrt::check_hresult(::CoCreateGuid(&CurrentGuid));
        Json CurrentIdentity{{"RuntimeId", winrt::to_string(::FromGuid(CurrentGuid))},
            {"ProcessId", ::GetCurrentProcessId()}, {"ProcessCreationTime", CreationTime(::GetCurrentProcess())}, {"Generation", 1}};
        auto ClientRejectsOwnerMismatch = [&](RuntimeControlOwner const& ExpectedOwner, Json const* ExpectedInstance,
            std::wstring const& Name)
        {
            auto Ready = MakeEvent();
            std::atomic<bool> ReceivedBytes{false};
            std::exception_ptr PassiveError;
            std::thread Passive([&]()
            {
                try
                {
                    winrt::handle ServerPipe(::CreateNamedPipeW(Name.c_str(), PIPE_ACCESS_DUPLEX,
                        PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                        1, MaximumMessage, MaximumMessage, 0, nullptr));
                    if (ServerPipe.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
                    ::SetEvent(Ready.get());
                    BOOL Connected = ::ConnectNamedPipe(ServerPipe.get(), nullptr);
                    if (!Connected && ::GetLastError() != ERROR_PIPE_CONNECTED) winrt::throw_last_error();
                    unsigned char Byte = 0; DWORD Read = 0;
                    if (::ReadFile(ServerPipe.get(), &Byte, sizeof(Byte), &Read, nullptr) && Read) ReceivedBytes.store(true);
                }
                catch (...) { PassiveError = std::current_exception(); }
            });
            auto Wait = ::WaitForSingleObject(Ready.get(), 5000);
            bool CorrectRevisionError = false;
            if (Wait == WAIT_OBJECT_0)
            {
                Json Request{{"Version", 1}, {"Command", "Status"}};
                if (ExpectedInstance) Request["ExpectedInstance"] = *ExpectedInstance;
                try { (void)Call(Name, Request, 5000, false, &ExpectedOwner); }
                catch (winrt::hresult_error const& Error)
                { CorrectRevisionError = Error.code() == HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH); }
                catch (...) {}
            }
            Passive.join();
            if (PassiveError) std::rethrow_exception(PassiveError);
            return Wait == WAIT_OBJECT_0 && CorrectRevisionError && !ReceivedBytes.load();
        };
        auto CurrentOwner = RuntimeControlOwner{::GetCurrentProcessId(), CurrentIdentity.at("ProcessCreationTime").get<std::uint64_t>()};
        auto WrongPipePid = CurrentOwner; ++WrongPipePid.ProcessId;
        if (!ClientRejectsOwnerMismatch(WrongPipePid, nullptr, PipeName + L".Pid")) return false;
        auto WrongPipeCreation = CurrentOwner; ++WrongPipeCreation.ProcessCreationTime;
        if (!ClientRejectsOwnerMismatch(WrongPipeCreation, nullptr, PipeName + L".Creation")) return false;
        if (!ClientRejectsOwnerMismatch(WrongPipePid, &CurrentIdentity, PipeName + L".Conflict")) return false;

        std::exception_ptr ServerError;
        unsigned Calls = 0;
        std::thread Server([&]()
        {
            try
            {
                winrt::init_apartment(winrt::apartment_type::multi_threaded);
                auto Uninitialize = Mile::ScopeExitTaskHandler([]() { winrt::uninit_apartment(); });
                Serve(PipeName, Exited.get(), []() { return true; }, [&](Json const& Request)
                {
                    if (Request.contains("ExpectedInstance")) RequireInstance(Request.at("ExpectedInstance"), CurrentIdentity);
                    ++Calls;
                    if (Request.at("Command") == "Shutdown") ::SetEvent(Exited.get());
                    return Json{{"Echo", Request.at("Command")}};
                },
                    L"D:P(A;;GA;;;SY)(A;;GA;;;BA)(A;;GA;;;OW)");
            }
            catch (...) { ServerError = std::current_exception(); }
        });
        auto Join = Mile::ScopeExitTaskHandler([&]() { ::SetEvent(Exited.get()); if (Server.joinable()) Server.join(); });
        auto RawCall = [&](Json const& Request)
        {
            auto Pipe = OpenPipe(PipeName, ::GetTickCount64() + 10000);
            auto Deadline = ::GetTickCount64() + 10000;
            WriteMessage(Pipe.get(), Request, Deadline);
            auto Response = ReadMessage(Pipe.get(), Deadline);
            unsigned char Acknowledged = 1;
            Transfer(Pipe.get(), &Acknowledged, 1, true, Deadline);
            return Response;
        };
        auto RuntimeIdMismatch = CurrentIdentity; RuntimeIdMismatch["RuntimeId"] = "33333333-3333-4333-8333-333333333333";
        auto RuntimeIdRejected = RawCall({{"Version", 1}, {"Command", "Status"}, {"ExpectedInstance", RuntimeIdMismatch}});
        auto RuntimePidMismatch = CurrentIdentity; RuntimePidMismatch["ProcessId"] = ::GetCurrentProcessId() + 1;
        auto RuntimePidRejected = RawCall({{"Version", 1}, {"Command", "Status"}, {"ExpectedInstance", RuntimePidMismatch}});
        auto RuntimeCreationMismatch = CurrentIdentity;
        RuntimeCreationMismatch["ProcessCreationTime"] = CurrentIdentity.at("ProcessCreationTime").get<std::uint64_t>() + 1;
        auto RuntimeCreationRejected = RawCall({{"Version", 1}, {"Command", "Status"}, {"ExpectedInstance", RuntimeCreationMismatch}});
        auto GenerationMismatch = CurrentIdentity; GenerationMismatch["Generation"] = 2;
        auto GenerationRejected = RawCall({{"Version", 1}, {"Command", "Status"}, {"ExpectedInstance", GenerationMismatch}});
        auto PinnedStatus = Call(PipeName, {{"Version", 1}, {"Command", "Status"}, {"ExpectedInstance", CurrentIdentity}}, 10000, false);
        auto Status = Call(PipeName, {{"Version", 1}, {"Command", "Status"}}, 10000, false);
        // Invalid wire requests must be rejected by the server itself and must
        // leave it usable. These calls intentionally bypass client validation.
        auto Invalid = Call(PipeName, {{"Version", 1}, {"Command", "Execute"}}, 10000, false);
        Json Nested = Json::object();
        for (unsigned Index = 0; Index < 24; ++Index) Nested = {{"Child", std::move(Nested)}};
        auto TooDeep = Call(PipeName, {{"Version", 1}, {"Command", "Status"}, {"Nested", Nested}}, 10000, false);
        auto StillAlive = Call(PipeName, {{"Version", 1}, {"Command", "Status"}}, 10000, false);
        auto Shutdown = Call(PipeName, {{"Version", 1}, {"Command", "Shutdown"}}, 10000, false);
        ::SetEvent(Exited.get());
        Server.join();
        // Scope-exit uses joinable since the successful path joins for ordering.
        if (ServerError) std::rethrow_exception(ServerError);
        return Status.at("Success") == true && Status.at("Echo") == "Status" &&
            RuntimeIdRejected.at("Success") == false && RuntimeIdRejected.at("HResult") == static_cast<std::uint32_t>(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH)) &&
            RuntimePidRejected.at("Success") == false && RuntimePidRejected.at("HResult") == static_cast<std::uint32_t>(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH)) &&
            RuntimeCreationRejected.at("Success") == false && RuntimeCreationRejected.at("HResult") == static_cast<std::uint32_t>(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH)) &&
            GenerationRejected.at("Success") == false && GenerationRejected.at("HResult") == static_cast<std::uint32_t>(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH)) &&
            PinnedStatus.at("Success") == true && PinnedStatus.at("Echo") == "Status" &&
            Invalid.at("Success") == false && TooDeep.at("Success") == false &&
            StillAlive.at("Echo") == "Status" && Shutdown.at("Echo") == "Shutdown" && Calls == 4;
    }
    catch (...) { return false; }
}
