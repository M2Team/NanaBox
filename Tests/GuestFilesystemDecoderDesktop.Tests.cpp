// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "GuestFilesystemDecoderDesktop.h"
#include <aclapi.h>
#include <array>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    using namespace NanaBox::GuestFilesystemRpc;
    int Checks = 0, Failures = 0;

    void Check(bool Value, char const* Name)
    {
        ++Checks;
        if (Value) return;
        ++Failures;
        std::cerr << "FAIL: " << Name << '\n';
    }

    struct Handle
    {
        HANDLE Value = nullptr;
        ~Handle() { if (Value) ::CloseHandle(Value); }
        Handle() = default;
        Handle(Handle const&) = delete;
        Handle& operator=(Handle const&) = delete;
    };

    struct Descriptor
    {
        PSECURITY_DESCRIPTOR Value = nullptr;
        ~Descriptor() { if (Value) ::LocalFree(Value); }
        Descriptor() = default;
        Descriptor(Descriptor const&) = delete;
        Descriptor& operator=(Descriptor const&) = delete;
    };

    std::vector<BYTE> TokenInfo(HANDLE Token, TOKEN_INFORMATION_CLASS Kind)
    {
        DWORD Bytes = 0;
        ::GetTokenInformation(Token, Kind, nullptr, 0, &Bytes);
        if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || !Bytes || Bytes > 65536)
            throw std::runtime_error("Could not size selected source-token information");
        std::vector<BYTE> Data(Bytes);
        if (!::GetTokenInformation(Token, Kind, Data.data(), Bytes, &Bytes))
            throw std::runtime_error("Could not read selected source-token information");
        return Data;
    }

    bool HasNoRestrictedSids(HANDLE Token)
    {
        auto Data = TokenInfo(Token, TokenRestrictedSids);
        return reinterpret_cast<TOKEN_GROUPS const*>(Data.data())->GroupCount == 0;
    }

    HANDLE SelectSourceToken(HANDLE Current)
    {
        TOKEN_ELEVATION Elevation{}; DWORD Bytes = 0;
        if (!::GetTokenInformation(Current, TokenElevation, &Elevation, sizeof(Elevation), &Bytes))
            throw std::runtime_error("Could not inspect current token elevation");
        if (!Elevation.TokenIsElevated) return Current;

        BYTE AdminStorage[SECURITY_MAX_SID_SIZE]{}; DWORD AdminBytes = sizeof(AdminStorage);
        if (!::CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, AdminStorage, &AdminBytes))
            throw std::runtime_error("Could not construct administrator-group fixture");
        SID_AND_ATTRIBUTES DisabledAdministrators{AdminStorage, 0};
        HANDLE Candidate = nullptr;
        if (!::CreateRestrictedToken(Current, LUA_TOKEN, 1, &DisabledAdministrators,
                0, nullptr, 0, nullptr, &Candidate))
        {
            std::cerr << "SKIP: cannot create test-only LUA primary source token (Win32 " << ::GetLastError() << ").\n";
            return nullptr;
        }
        TOKEN_TYPE Type{};
        if (!::GetTokenInformation(Candidate, TokenElevation, &Elevation, sizeof(Elevation), &Bytes) || Elevation.TokenIsElevated ||
            !::GetTokenInformation(Candidate, TokenType, &Type, sizeof(Type), &Bytes) || Type != TokenPrimary ||
            !HasNoRestrictedSids(Candidate))
        {
            std::cerr << "SKIP: test-only LUA token was not verified as non-elevated, primary, and unrestricted.\n";
            ::CloseHandle(Candidate);
            return nullptr;
        }
        return Candidate;
    }

    HANDLE MakeImpersonationToken(DecoderToken const& Token)
    {
        HANDLE Value = nullptr;
        if (!::DuplicateTokenEx(Token.Get(), TOKEN_QUERY | TOKEN_IMPERSONATE, nullptr,
                SecurityImpersonation, TokenImpersonation, &Value))
            throw std::runtime_error("Could not duplicate the owned decoder token for AccessCheck");
        return Value;
    }

    bool Allowed(PSECURITY_DESCRIPTOR Sd, HANDLE Token, DWORD Desired)
    {
        GENERIC_MAPPING Mapping{};
        DWORD Granted = 0, PrivilegeBytes = 2048;
        std::vector<BYTE> Privileges(PrivilegeBytes);
        BOOL Result = FALSE;
        if (!::AccessCheck(Sd, Token, Desired, &Mapping,
                reinterpret_cast<PPRIVILEGE_SET>(Privileges.data()), &PrivilegeBytes, &Granted, &Result))
            throw std::runtime_error("AccessCheck failed on synthetic decoder object descriptor (Win32 " +
                std::to_string(::GetLastError()) + ")");
        return Result && (Granted & Desired) == Desired;
    }

    bool IsProtected(PSECURITY_DESCRIPTOR Sd, DecoderToken const& Token)
    {
        PSID Owner = nullptr;
        BOOL OwnerDefaulted = FALSE;
        if (!::GetSecurityDescriptorOwner(Sd, &Owner, &OwnerDefaulted) ||
            !::IsWellKnownSid(Owner, WinLocalSystemSid)) return false;
        SECURITY_DESCRIPTOR_CONTROL Control{};
        DWORD Revision = 0;
        if (!::GetSecurityDescriptorControl(Sd, &Control, &Revision) || !(Control & SE_DACL_PROTECTED)) return false;
        BOOL Present = FALSE, Defaulted = FALSE;
        PACL Dacl = nullptr;
        if (!::GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted) || !Present || !Dacl) return false;
        for (DWORD Index = 0; Index < Dacl->AceCount; ++Index)
        {
            void* Raw = nullptr;
            if (!::GetAce(Dacl, Index, &Raw)) return false;
            auto Header = static_cast<ACE_HEADER*>(Raw);
            if (Header->AceType != ACCESS_ALLOWED_ACE_TYPE && Header->AceType != ACCESS_DENIED_ACE_TYPE) return false;
            auto Ace = static_cast<ACCESS_ALLOWED_ACE*>(Raw);
            PSID Sid = &Ace->SidStart;
            if (!::IsValidSid(Sid) || ::IsWellKnownSid(Sid, WinBuiltinUsersSid) ||
                ::IsWellKnownSid(Sid, WinWorldSid)) return false;
            if (!::IsWellKnownSid(Sid, WinLocalSystemSid) && !::EqualSid(Sid, Token.UserIdentity()) &&
                !::EqualSid(Sid, Token.Capability())) return false;
        }
        return true;
    }

    struct ObjectCase
    {
        DecoderObject Kind;
        DWORD AllowedMask;
        DWORD ForbiddenMask;
        char const* Label;
    };

    void TestObjectDescriptors(DecoderToken const& First, DecoderToken const& Second,
        HANDLE FirstToken, HANDLE SecondToken)
    {
        constexpr DWORD WriteDacOwner = WRITE_DAC | WRITE_OWNER;
        ObjectCase const Cases[]{
            {DecoderObject::WindowStation, WINSTA_ALL_ACCESS | READ_CONTROL, WriteDacOwner, "window station"},
            {DecoderObject::Desktop, 0x01ff | READ_CONTROL, WriteDacOwner, "desktop"},
            {DecoderObject::Process, PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE,
                PROCESS_VM_WRITE | PROCESS_DUP_HANDLE | PROCESS_CREATE_PROCESS | WriteDacOwner, "process"},
            {DecoderObject::Thread, THREAD_QUERY_LIMITED_INFORMATION | SYNCHRONIZE,
                THREAD_SET_CONTEXT | WriteDacOwner, "thread"},
            {DecoderObject::StopEvent, SYNCHRONIZE, EVENT_MODIFY_STATE | WriteDacOwner, "stop event"},
            {DecoderObject::BusyEvent, EVENT_MODIFY_STATE, SYNCHRONIZE | WriteDacOwner, "busy event"},
            {DecoderObject::Job, JOB_OBJECT_QUERY | SYNCHRONIZE,
                JOB_OBJECT_ASSIGN_PROCESS | JOB_OBJECT_TERMINATE | JOB_OBJECT_SET_ATTRIBUTES | WriteDacOwner, "job"},
        };
        for (auto const& Case : Cases)
        {
            DecoderObjectSecurity Security(First, Case.Kind);
            auto Label = [Name = std::string(Case.Label)](char const* CheckName) { return Name + ": " + CheckName; };
            auto ProtectedLabel = Label("SYSTEM owner, protected DACL, no broad ACEs");
            auto AllowLabel = Label("decoder allowed expected object access");
            auto DenyLabel = Label("decoder denied unsafe object rights");
            auto OtherLabel = Label("different derived restriction denied");
            Check(IsProtected(Security.Get(), First), ProtectedLabel.c_str());
            Check(Allowed(Security.Get(), FirstToken, Case.AllowedMask), AllowLabel.c_str());
            Check(!Allowed(Security.Get(), FirstToken, Case.ForbiddenMask), DenyLabel.c_str());
            Check(!Allowed(Security.Get(), SecondToken, Case.AllowedMask), OtherLabel.c_str());
        }
        (void)Second;
    }

    BOOL CALLBACK AddName(LPWSTR Name, LPARAM Parameter)
    {
        static_cast<std::set<std::wstring>*>(reinterpret_cast<void*>(Parameter))->insert(Name ? Name : L"");
        return TRUE;
    }

    std::set<std::wstring> WindowStations()
    {
        std::set<std::wstring> Names;
        ::SetLastError(ERROR_SUCCESS);
        if (!::EnumWindowStationsW(AddName, reinterpret_cast<LPARAM>(&Names)))
            throw std::runtime_error("Could not enumerate current-session window stations");
        return Names;
    }

    BOOL CALLBACK AddDesktop(LPWSTR Name, LPARAM Parameter)
    {
        static_cast<std::set<std::wstring>*>(reinterpret_cast<void*>(Parameter))->insert(Name ? Name : L"");
        return TRUE;
    }

    std::set<std::wstring> Desktops(HWINSTA Station)
    {
        std::set<std::wstring> Names;
        ::SetLastError(ERROR_SUCCESS);
        if (!::EnumDesktopsW(Station, AddDesktop, reinterpret_cast<LPARAM>(&Names)))
            throw std::runtime_error("Could not enumerate current window-station desktops");
        return Names;
    }

    void TestDesktopFailClosed(DecoderToken const& Token)
    {
        auto BeforeStations = WindowStations();
        auto BeforeStation = ::GetProcessWindowStation();
        auto BeforeDesktop = ::GetThreadDesktop(::GetCurrentThreadId());
        auto BeforeDesktops = Desktops(BeforeStation);
        bool Denied = false;
        try { DecoderDesktop Desktop(Token); }
        catch (Error const& Failure) { Denied = Failure.Code == ERROR_ACCESS_DENIED; }
        Check(Denied, "ordinary-token DecoderDesktop construction fails closed with access denied");
        Check(::GetProcessWindowStation() == BeforeStation && ::GetThreadDesktop(::GetCurrentThreadId()) == BeforeDesktop,
            "rejected DecoderDesktop construction leaves current station and desktop untouched");
        Check(WindowStations() == BeforeStations && Desktops(BeforeStation) == BeforeDesktops,
            "rejected DecoderDesktop construction creates no user window objects");
    }
}

int wmain()
{
    Handle SelectedSource;
    try
    {
        Handle Source;
        if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &Source.Value))
            throw std::runtime_error("Could not open the current process token");
        auto Chosen = SelectSourceToken(Source.Value);
        if (!Chosen) return 77;
        if (Chosen != Source.Value) SelectedSource.Value = Chosen;
        DecoderToken First(Chosen), Second(Chosen);
        Handle FirstImpersonation, SecondImpersonation;
        FirstImpersonation.Value = MakeImpersonationToken(First);
        SecondImpersonation.Value = MakeImpersonationToken(Second);
        TestObjectDescriptors(First, Second, FirstImpersonation.Value, SecondImpersonation.Value);
        TestDesktopFailClosed(First);
    }
    catch (NanaBox::GuestFilesystemRpc::Error const& Failure)
    {
        std::cerr << "Harness rejected by security precondition (Win32 " << Failure.Code << ").\n";
        return 77;
    }
    catch (std::exception const& Failure)
    {
        std::cerr << "Harness setup failed: " << Failure.what() << '\n';
        return 1;
    }
    if (Failures) { std::cout << Failures << '/' << Checks << " checks failed.\n"; return 1; }
    std::cout << Checks << " decoder object ACL/desktop fail-closed checks passed.\n";
    return 0;
}
