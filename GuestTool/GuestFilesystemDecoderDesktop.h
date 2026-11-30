// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemDecoderToken.h"
#include <sddl.h>
#include <tlhelp32.h>
#pragma comment(lib, "user32.lib")

namespace NanaBox::GuestFilesystemRpc
{
    enum class DecoderObject { WindowStation, Desktop, Process, Thread, StopEvent, BusyEvent, Job };

    // Only SYSTEM and this exact user/restriction pair receive access. Broad
    // Users/Everyone ACEs here would let unrelated decoders share the object.
    class DecoderObjectSecurity
    {
        PSECURITY_DESCRIPTOR Value = nullptr;
        static std::wstring Text(PSID Sid)
        {
            LPWSTR String = nullptr;
            if (!::ConvertSidToStringSidW(Sid, &String)) throw Error("Cannot encode decoder identity", ::GetLastError());
            struct Local { LPWSTR Value; ~Local() { ::LocalFree(Value); } } Owner{String};
            return String;
        }
        static std::wstring Mask(DWORD Access)
        {
            wchar_t String[11]{};
            if (::swprintf_s(String, ARRAYSIZE(String), L"0x%08lX", Access) < 0)
                throw Error("Cannot encode decoder object access", ERROR_INVALID_PARAMETER);
            return String;
        }
    public:
        DecoderObjectSecurity(DecoderToken const& Token, DecoderObject Kind)
        {
            DWORD User = 0, Restricted = 0;
            switch (Kind)
            {
            case DecoderObject::WindowStation: User = Restricted = WINSTA_ALL_ACCESS | READ_CONTROL; break;
            case DecoderObject::Desktop: User = Restricted = 0x01ff | READ_CONTROL; break;
            case DecoderObject::Process: User = Restricted = PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE; break;
            case DecoderObject::Thread: User = Restricted = THREAD_QUERY_LIMITED_INFORMATION | SYNCHRONIZE; break;
            case DecoderObject::StopEvent: User = Restricted = SYNCHRONIZE; break;
            case DecoderObject::BusyEvent: User = SYNCHRONIZE; Restricted = EVENT_MODIFY_STATE; break;
            case DecoderObject::Job: User = Restricted = JOB_OBJECT_QUERY | SYNCHRONIZE; break;
            default: throw Error("Invalid decoder object kind", ERROR_INVALID_PARAMETER);
            }
            // Both normal and restricting access checks must succeed. The user
            // ACE therefore also needs the restricted side's operation rights.
            User |= Restricted;
            auto Descriptor = std::wstring(L"O:SYG:SYD:P(A;;GA;;;SY)(A;;") + Mask(User) + L";;;" +
                Text(Token.UserIdentity()) + L")(A;;" + Mask(Restricted) + L";;;" + Text(Token.Capability()) + L")";
            if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(Descriptor.c_str(), SDDL_REVISION_1, &Value, nullptr))
                throw Error("Cannot create decoder object security", ::GetLastError());
        }
        ~DecoderObjectSecurity() { ::LocalFree(Value); }
        DecoderObjectSecurity(DecoderObjectSecurity const&) = delete;
        DecoderObjectSecurity& operator=(DecoderObjectSecurity const&) = delete;
        PSECURITY_DESCRIPTOR Get() const noexcept { return Value; }
        SECURITY_ATTRIBUTES Attributes() const noexcept { return {sizeof(SECURITY_ATTRIBUTES), Value, FALSE}; }
    };

    class DecoderDesktop
    {
        struct Station
        {
            HWINSTA Value = nullptr;
            ~Station() { if (Value) ::CloseWindowStation(Value); }
        } WindowStation;
        struct DesktopHandle
        {
            HDESK Value = nullptr;
            ~DesktopHandle() { if (Value) ::CloseDesktop(Value); }
        } Desktop;
        std::wstring QualifiedName;

        static void RequireSetupProcess()
        {
            // SetProcessWindowStation changes process-wide state. This helper
            // belongs in a dedicated, single-threaded headless setup process,
            // before starting RPC/listener/GUI threads; never in the UI process.
            HANDLE Token = nullptr;
            if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &Token))
                throw Error("Cannot identify decoder setup process", ::GetLastError());
            struct Handle { HANDLE Value; ~Handle() { if (Value && Value != INVALID_HANDLE_VALUE) ::CloseHandle(Value); } } Owner{Token};
            alignas(TOKEN_USER) BYTE User[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{}; DWORD Size = 0, Session = MAXDWORD;
            if (!::GetTokenInformation(Token, TokenUser, User, sizeof(User), &Size) ||
                !::IsWellKnownSid(reinterpret_cast<TOKEN_USER*>(User)->User.Sid, WinLocalSystemSid) ||
                !::ProcessIdToSessionId(::GetCurrentProcessId(), &Session) || Session != 0)
                throw Error("Decoder desktop setup requires a SYSTEM session-zero helper", ERROR_ACCESS_DENIED);
            HANDLE Effective = nullptr;
            if (::OpenThreadToken(::GetCurrentThread(), TOKEN_QUERY, TRUE, &Effective))
            { ::CloseHandle(Effective); throw Error("Decoder setup must not impersonate a client", ERROR_ACCESS_DENIED); }
            if (::GetLastError() != ERROR_NO_TOKEN)
                throw Error("Cannot inspect decoder setup context", ERROR_ACCESS_DENIED);
            Handle Snapshot{::CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0)};
            if (Snapshot.Value == INVALID_HANDLE_VALUE) throw Error("Cannot inspect decoder setup threads", ::GetLastError());
            THREADENTRY32 Entry{}; Entry.dwSize = sizeof(Entry); DWORD Threads = 0;
            if (!::Thread32First(Snapshot.Value, &Entry)) throw Error("Cannot inspect decoder setup threads", ::GetLastError());
            do { if (Entry.th32OwnerProcessID == ::GetCurrentProcessId()) ++Threads; }
            while (::Thread32Next(Snapshot.Value, &Entry));
            if (::GetLastError() != ERROR_NO_MORE_FILES || Threads != 1)
                throw Error("Decoder desktop setup requires a dedicated single-threaded helper", ERROR_BUSY);
        }
    public:
        // Keep this object alive until every child on its desktop has exited.
        // It creates new objects only; existing window-station ACLs are untouched.
        explicit DecoderDesktop(DecoderToken const& Token)
        {
            RequireSetupProcess();
            GUID Id{}; wchar_t Text[39]{};
            if (FAILED(::CoCreateGuid(&Id)) || !::StringFromGUID2(Id, Text, ARRAYSIZE(Text)))
                throw Error("Cannot allocate decoder desktop name", ERROR_GEN_FAILURE);
            auto Name = std::wstring(L"NanaBox.GuestFiles.") + Text;
            DecoderObjectSecurity StationSecurity(Token, DecoderObject::WindowStation);
            DecoderObjectSecurity DesktopSecurity(Token, DecoderObject::Desktop);
            auto StationAttributes = StationSecurity.Attributes(), DesktopAttributes = DesktopSecurity.Attributes();
            auto Previous = ::GetProcessWindowStation();
            if (!Previous) throw Error("Cannot retain decoder setup window station", ::GetLastError());
            WindowStation.Value = ::CreateWindowStationW(Name.c_str(), CWF_CREATE_ONLY, WINSTA_ALL_ACCESS | READ_CONTROL, &StationAttributes);
            if (!WindowStation.Value) throw Error("Cannot create private decoder window station", ::GetLastError());
            if (!::SetProcessWindowStation(WindowStation.Value))
                throw Error("Cannot select private decoder window station", ::GetLastError());
            Desktop.Value = ::CreateDesktopW(L"Default", nullptr, nullptr, 0, 0x01ff | READ_CONTROL, &DesktopAttributes);
            auto DesktopError = ::GetLastError();
            // Restore before throwing or allowing any listener/child code to run.
            if (!::SetProcessWindowStation(Previous))
                throw Error("Cannot restore headless setup window station; exit the setup helper", ::GetLastError());
            if (!Desktop.Value) throw Error("Cannot create private decoder desktop", DesktopError);
            QualifiedName = Name + L"\\Default";
        }
        DecoderDesktop(DecoderDesktop const&) = delete;
        DecoderDesktop& operator=(DecoderDesktop const&) = delete;
        std::wstring const& Name() const noexcept { return QualifiedName; }
    };
}
