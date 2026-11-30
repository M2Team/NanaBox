#include "pch.h"
#include "RuntimeControl.h"
#include "RuntimeControlProtocol.h"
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
    using namespace NanaBox::RuntimeControlDetail;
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
            if(Command=="GuestProcess")
            {
                if(Restarting)throw winrt::hresult_error(E_PENDING,L"Finish the pending restart before process work.");
                auto result=Runtime.ExecuteGuestProcessRequest(Request.at("Request"));result["Instance"]=Identity;return result;
            }
            if (Command == "NativeCheckpoint")
            {
                // This is the same serialized owner thread as power/device
                // control. HCS callbacks publish notifications only.
                if (Restarting)throw winrt::hresult_error(E_PENDING,L"A requested restart must finish before checkpoint work.");
                auto result=Runtime.ExecuteNativeCheckpointRequest(Request.at("Request"),
                    [Notification](UINT_PTR generation)
                    {Notification->Generation.store(generation);::SetEvent(Notification->Event.get());});
                result["Instance"]={{"RuntimeId",Runtime.RuntimeId()},{"ProcessId",::GetCurrentProcessId()},
                    {"ProcessCreationTime",CreationTime(::GetCurrentProcess())},{"Generation",Runtime.Generation()}};
                return result;
            }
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
            return Json{{"State", !Runtime.IsRunning() ? "Stopped" : Runtime.IsPowerTransitionPending() ? "Stopping" : Runtime.IsPaused() ? "Paused" : "Running"},
                {"Name", Runtime.Configuration().Name}, {"HcsIdentity",Runtime.Configuration().HcsIdentity.Describe()}, {"KernelId",Runtime.Configuration().HcsIdentity.KernelName(Runtime.Configuration().Name)}, {"RuntimeId", Runtime.RuntimeId()}, {"ProcessId", ::GetCurrentProcessId()},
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
