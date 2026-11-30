// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemRpcBroker.h"

namespace NanaBox::GuestFilesystemRpc
{
    // The dedicated SYSTEM helper invokes this before creating any other
    // threads. Its caller obtains policy and actual Launcher handles through
    // the native service's authenticated control path, never a guest message.
    class BrokerSession
    {
        struct Handle
        {
            HANDLE Value = nullptr;
            ~Handle() { if (Value) ::CloseHandle(Value); }
        } Bootstrap, StopEvent, BusyEvent, ReadyEvent;
        std::shared_ptr<DecoderToken const> Token;
        std::shared_ptr<DecoderDesktop const> Desktop;
        std::shared_ptr<DecoderProcess> Child;
        std::shared_ptr<Broker> Handler;
        std::unique_ptr<Server> Listener;
        std::atomic<bool> Ready{false}, Busy{false}, RunStarted{false};

        static std::wstring Id()
        {
            GUID Value{}; wchar_t Text[39]{};
            if (FAILED(::CoCreateGuid(&Value)) || !::StringFromGUID2(Value, Text, ARRAYSIZE(Text)))
                throw Error("Cannot allocate broker session identity", ERROR_GEN_FAILURE);
            std::wstring Result;
            for (auto Character : std::wstring_view(Text)) if (Character != L'{' && Character != L'}' && Character != L'-') Result.push_back(Character);
            return Result;
        }
        static std::wstring GuidText(GUID const& Value)
        {
            wchar_t Text[39]{};
            if (!::StringFromGUID2(Value, Text, ARRAYSIZE(Text))) throw Error("Cannot encode approved runtime", ERROR_INVALID_PARAMETER);
            return Text;
        }
        static HANDLE Event(DecoderToken const& Token, DecoderObject Role, std::wstring const& Name)
        {
            DecoderObjectSecurity Security(Token, Role); auto Attributes = Security.Attributes();
            auto Result = ::CreateEventW(&Attributes, FALSE, FALSE, Name.c_str()); auto Code = ::GetLastError();
            if (!Result) throw Error("Cannot create private broker control event", Code);
            if (Code == ERROR_ALREADY_EXISTS) { ::CloseHandle(Result); throw Error("Broker control event already exists", Code); }
            return Result;
        }
        static void ValidateMount(std::wstring const& Mount)
        {
            if (Mount == L"*") return;
            if (Mount.size() != 2 || Mount[0] < L'A' || Mount[0] > L'Z' || Mount[1] != L':')
                throw Error("Choose automatic mounting or an unused drive letter", ERROR_INVALID_PARAMETER);
            auto Drives = ::GetLogicalDrives();
            if (!Drives) throw Error("Cannot query mount drive letters", ::GetLastError());
            if (Drives & (1UL << (Mount[0] - L'A'))) throw Error("The requested drive letter is already in use", ERROR_ALREADY_ASSIGNED);
        }
    public:
        BrokerSession(HANDLE PinnedBootstrap, HANDLE AuthenticatedPrimaryToken,
            WinFsp::GuestProfiles::PinnedExecutable Image, NBGFS_STATUS const& Approved,
            std::function<NBGFS_STATUS()> AuthoritativeReader, std::wstring const& Mount = L"*")
        {
            Broker::ValidateApproved(Approved); ValidateMount(Mount);
            if (!AuthoritativeReader) throw Error("An authoritative runtime reader is required", ERROR_INVALID_PARAMETER);
            if (!::DuplicateHandle(::GetCurrentProcess(), PinnedBootstrap, ::GetCurrentProcess(), &Bootstrap.Value,
                PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, 0))
                throw Error("Cannot retain authenticated Launcher bootstrap", ::GetLastError());
            Token = std::make_shared<DecoderToken>(AuthenticatedPrimaryToken);
            // Must precede Process's preallocated exit wait and RPC listeners.
            Desktop = std::make_shared<DecoderDesktop>(*Token);
            auto Suffix = Id(), Endpoint = L"Nbgfs." + Suffix;
            auto StopName = L"Local\\Nbgfs.Stop." + Suffix, BusyName = L"Local\\Nbgfs.Busy." + Suffix;
            auto ReadyName = L"Local\\Nbgfs.Ready." + Suffix;
            StopEvent.Value = Event(*Token, DecoderObject::StopEvent, StopName);
            BusyEvent.Value = Event(*Token, DecoderObject::BusyEvent, BusyName);
            ReadyEvent.Value = Event(*Token, DecoderObject::BusyEvent, ReadyName);
            std::vector<std::wstring> Arguments{L"--guest", GuidText(Approved.Instance.RuntimeId),
                Approved.ReadOnly ? L"27458" : L"27459", L"root", Mount, L"--volume-prefix", Approved.Alias,
                L"--broker-endpoint", Endpoint, L"--stop-event", StopName, L"--busy-event", BusyName, L"--ready-event", ReadyName};
            if (!Approved.ReadOnly) Arguments.push_back(L"--read-write");
            Child = std::make_shared<DecoderProcess>(Bootstrap.Value, Token, Desktop, std::move(Image), Arguments);
            Handler = std::make_shared<Broker>(Child, Approved, std::move(AuthoritativeReader));
            Listener = std::make_unique<Server>(Endpoint, *Token, Handler);
            // Keep the child suspended until Run is ready to observe its owner,
            // policy and startup deadline. Construction alone grants no socket.
        }
        ~BrokerSession() { if (Handler) Handler->Revoke(); }
        BrokerSession(BrokerSession const&) = delete;
        BrokerSession& operator=(BrokerSession const&) = delete;
        // FUSE initialization notification, not an atomic guarantee that the
        // Windows UNC/drive namespace is already visible to another process.
        bool IsInitialized() const noexcept { return Ready.load() && Child->IsLive(); }
        bool IsBusy() const noexcept { return Busy.load() && Child->IsLive(); }
        void RequestStop()
        {
            Busy.store(false);
            if (!::ResetEvent(BusyEvent.Value) || !::SetEvent(StopEvent.Value))
                throw Error("Cannot request filesystem unmount", ::GetLastError());
        }
        void Revoke() noexcept { Handler->Revoke(); }
        // PolicyChanged is an auto-reset notification event owned by the
        // authoritative policy reader, not an unacknowledged directory watch.
        DWORD Run(HANDLE PolicyChanged = nullptr, DWORD StartupTimeoutMilliseconds = 30000)
        {
            if (!StartupTimeoutMilliseconds || StartupTimeoutMilliseconds == INFINITE)
                throw Error("A bounded filesystem startup timeout is required", ERROR_INVALID_PARAMETER);
            bool Expected = false;
            if (!RunStarted.compare_exchange_strong(Expected, true))
                throw Error("A filesystem broker session may only run once", ERROR_INVALID_STATE);
            auto StartupDeadline = ::GetTickCount64() + StartupTimeoutMilliseconds;
            bool Revoking = false;
            try { Child->Resume(); }
            catch (...) { Handler->Revoke(); throw; }
            for (;;)
            {
                HANDLE Events[]{Child->ProcessHandle(), Bootstrap.Value, ReadyEvent.Value, BusyEvent.Value, PolicyChanged};
                // Once the bootstrap exits, remove its permanently signaled
                // handle while waiting for the owned child to finish stopping.
                if (Revoking) Events[1] = StopEvent.Value;
                auto Count = PolicyChanged && !Revoking ? 5UL : 4UL;
                auto Wait = ::WaitForMultipleObjects(Count, Events, FALSE, 1000);
                if (Wait == WAIT_OBJECT_0)
                {
                    DWORD Code = ERROR_PROCESS_ABORTED;
                    if (!::GetExitCodeProcess(Child->ProcessHandle(), &Code)) throw Error("Cannot read decoder exit status", ::GetLastError());
                    Handler->Revoke(); return Code;
                }
                if (Wait == WAIT_FAILED) { Handler->Revoke(); throw Error("Cannot observe filesystem session", ::GetLastError()); }
                if (!Revoking && Wait == WAIT_OBJECT_0 + 1) { Revoking = true; Handler->Revoke(); }
                else if (Wait == WAIT_OBJECT_0 + 2) Ready.store(true);
                else if (Wait == WAIT_OBJECT_0 + 3) Busy.store(true);
                if (!Ready.load() && ::GetTickCount64() >= StartupDeadline) { Revoking = true; Handler->Revoke(); }
                Handler->Tick();
                if (Handler->IsRetiring()) Revoking = true;
            }
        }
    };
}
