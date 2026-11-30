#include "GuestFilesystemDecoderProcess.h"
#include <sddl.h>
#include <aclapi.h>
#include <array>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace
{
    int Checks = 0;
    int Failures = 0;
    void Check(bool Value, char const* Name)
    {
        ++Checks;
        if (Value) return;
        ++Failures;
        std::cerr << "FAIL: " << Name << "\n";
    }

    PSID ParseSid(wchar_t const* Text)
    {
        PSID Sid = nullptr;
        if (!::ConvertStringSidToSidW(Text, &Sid)) throw std::runtime_error("Cannot construct SID fixture");
        return Sid;
    }

    struct SidGuard
    {
        PSID Value;
        ~SidGuard() { if (Value) ::LocalFree(Value); }
    };

    struct TokenGuard
    {
        HANDLE Value;
        ~TokenGuard() { if (Value) ::CloseHandle(Value); }
    };

    template<class Action>
    bool Rejects(Action&& Operation, DWORD Expected = ERROR_ACCESS_DENIED)
    {
        try { Operation(); }
        catch (NanaBox::GuestFilesystemRpc::Error const& Error) { return Error.Code == Expected; }
        catch (...) { return false; }
        return false;
    }

    std::vector<BYTE> TokenInformation(HANDLE Token, TOKEN_INFORMATION_CLASS Kind)
    {
        DWORD Size = 0;
        ::GetTokenInformation(Token, Kind, nullptr, 0, &Size);
        if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || !Size || Size > 65536)
            throw std::runtime_error("Cannot size token information fixture");
        std::vector<BYTE> Data(Size);
        if (!::GetTokenInformation(Token, Kind, Data.data(), Size, &Size))
            throw std::runtime_error("Cannot read token information fixture");
        return Data;
    }

    bool HasRestrictedSet(HANDLE Token, PSID Capability)
    {
        auto Data = TokenInformation(Token, TokenRestrictedSids);
        auto Groups = reinterpret_cast<TOKEN_GROUPS const*>(Data.data());
        if (Groups->GroupCount != 3 || offsetof(TOKEN_GROUPS, Groups) + 3 * sizeof(SID_AND_ATTRIBUTES) > Data.size())
            return false;
        bool Users = false, World = false, Cap = false;
        for (DWORD Index = 0; Index < Groups->GroupCount; ++Index)
        {
            auto Sid = Groups->Groups[Index].Sid;
            if (::IsWellKnownSid(Sid, WinBuiltinUsersSid)) Users = true;
            else if (::IsWellKnownSid(Sid, WinWorldSid)) World = true;
            else if (::EqualSid(Sid, Capability)) Cap = true;
            else return false;
        }
        return Users && World && Cap;
    }

    void CheckAdminGroups(HANDLE Token)
    {
        auto Data = TokenInformation(Token, TokenGroups);
        auto Groups = reinterpret_cast<TOKEN_GROUPS const*>(Data.data());
        if (Data.size() < sizeof(TOKEN_GROUPS) ||
            Groups->GroupCount > (Data.size() - offsetof(TOKEN_GROUPS, Groups)) / sizeof(SID_AND_ATTRIBUTES))
            throw std::runtime_error("Invalid token group information");
        bool SawAdmins = false, SawHyperV = false;
        for (DWORD Index = 0; Index < Groups->GroupCount; ++Index)
        {
            auto const& Group = Groups->Groups[Index];
            bool IsAdmins = ::IsWellKnownSid(Group.Sid, WinBuiltinAdministratorsSid) != FALSE;
            bool IsHyperV = ::IsWellKnownSid(Group.Sid, WinBuiltinHyperVAdminsSid) != FALSE;
            if (!IsAdmins && !IsHyperV) continue;
            if (IsAdmins) SawAdmins = true;
            if (IsHyperV) SawHyperV = true;
            Check(!(Group.Attributes & SE_GROUP_ENABLED) && (Group.Attributes & SE_GROUP_USE_FOR_DENY_ONLY),
                IsAdmins ? "Administrators is deny-only" : "Hyper-V Administrators is deny-only");
        }
        if (!SawAdmins) std::cout << "INFO: Administrators group absent from source token.\n";
        if (!SawHyperV) std::cout << "INFO: Hyper-V Administrators group absent from source token.\n";
    }

    bool AccessAllowed(PSECURITY_DESCRIPTOR Descriptor, HANDLE ImpersonationToken, DWORD Desired,
        GENERIC_MAPPING Mapping)
    {
        ::MapGenericMask(&Desired, &Mapping);
        std::vector<BYTE> Privileges(1024);
        DWORD PrivilegeBytes = static_cast<DWORD>(Privileges.size()), Granted = 0;
        BOOL Allowed = FALSE;
        if (!::AccessCheck(Descriptor, ImpersonationToken, Desired, &Mapping,
                reinterpret_cast<PPRIVILEGE_SET>(Privileges.data()), &PrivilegeBytes, &Granted, &Allowed))
            throw std::runtime_error("AccessCheck failed for a synthetic security descriptor (Win32 " +
                std::to_string(::GetLastError()) + ")");
        return Allowed != FALSE && (Granted & Desired) == Desired;
    }

    PSECURITY_DESCRIPTOR FileSecurityDescriptor(PSID User)
    {
        LPWSTR UserText = nullptr;
        if (!::ConvertSidToStringSidW(User, &UserText)) throw std::runtime_error("Cannot format source user SID");
        std::wstring Sddl = L"D:P(A;;FA;;;" + std::wstring(UserText) + L")";
        ::LocalFree(UserText);
        PSECURITY_DESCRIPTOR Descriptor = nullptr;
        if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl.c_str(), SDDL_REVISION_1, &Descriptor, nullptr))
            throw std::runtime_error("Cannot create synthetic user-only file descriptor");
        return Descriptor;
    }

    void TestAccessChecks(NanaBox::GuestFilesystemRpc::DecoderToken const& Decoder)
    {
        HANDLE Impersonation = nullptr;
        if (!::DuplicateTokenEx(Decoder.Get(), TOKEN_QUERY, nullptr, SecurityImpersonation, TokenImpersonation, &Impersonation))
            throw std::runtime_error("Cannot duplicate restricted decoder token for AccessCheck");
        TokenGuard ImpersonationGuard{ Impersonation };

        PSECURITY_DESCRIPTOR UserOnly = FileSecurityDescriptor(Decoder.UserIdentity());
        struct DescriptorGuard { PSECURITY_DESCRIPTOR Value; ~DescriptorGuard() { if (Value) ::LocalFree(Value); } } FileDescriptor{ UserOnly };
        PACL FileDacl = nullptr; BOOL FileDaclPresent = FALSE, FileDaclDefaulted = FALSE;
        if (!::GetSecurityDescriptorDacl(UserOnly, &FileDaclPresent, &FileDacl, &FileDaclDefaulted) || !FileDaclPresent)
            throw std::runtime_error("Cannot read synthetic private-file DACL");
        SECURITY_DESCRIPTOR AbsoluteFile{};
        if (!::InitializeSecurityDescriptor(&AbsoluteFile, SECURITY_DESCRIPTOR_REVISION) ||
            !::SetSecurityDescriptorOwner(&AbsoluteFile, Decoder.UserIdentity(), FALSE) ||
            !::SetSecurityDescriptorGroup(&AbsoluteFile, Decoder.UserIdentity(), FALSE) ||
            !::SetSecurityDescriptorDacl(&AbsoluteFile, TRUE, FileDacl, FALSE) ||
            !::IsValidSecurityDescriptor(&AbsoluteFile) || !::IsValidAcl(FileDacl))
            throw std::runtime_error("Cannot initialize absolute synthetic private-file descriptor");
        GENERIC_MAPPING FileMapping{ FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS };
        Check(!AccessAllowed(&AbsoluteFile, Impersonation, FILE_READ_DATA, FileMapping),
            "restricted token cannot read a user-only private file");
        Check(!AccessAllowed(&AbsoluteFile, Impersonation, FILE_WRITE_DATA, FileMapping),
            "restricted token cannot write a user-only private file");
        Check(!AccessAllowed(&AbsoluteFile, Impersonation, WRITE_DAC, FileMapping),
            "restricted token cannot change DACL on a user-owned private file");
        Check(!AccessAllowed(&AbsoluteFile, Impersonation, WRITE_OWNER, FileMapping),
            "restricted token cannot take ownership of a user-owned private file");
        Check(!AccessAllowed(&AbsoluteFile, Impersonation, READ_CONTROL, FileMapping),
            "restricted token cannot read control data from a user-owned private file");

        PACL Dacl = nullptr; PSECURITY_DESCRIPTOR TokenDescriptor = nullptr;
        auto Result = ::GetSecurityInfo(Decoder.Get(), SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION,
            nullptr, nullptr, &Dacl, nullptr, &TokenDescriptor);
        if (Result != ERROR_SUCCESS) throw std::runtime_error("Cannot inspect decoder token DACL");
        DescriptorGuard TokenDescriptorGuard{ TokenDescriptor };
        SECURITY_DESCRIPTOR AbsoluteToken{};
        if (!::InitializeSecurityDescriptor(&AbsoluteToken, SECURITY_DESCRIPTOR_REVISION) ||
            !::SetSecurityDescriptorOwner(&AbsoluteToken, Decoder.UserIdentity(), FALSE) ||
            !::SetSecurityDescriptorGroup(&AbsoluteToken, Decoder.UserIdentity(), FALSE) ||
            !::SetSecurityDescriptorDacl(&AbsoluteToken, TRUE, Dacl, FALSE) ||
            !::IsValidSecurityDescriptor(&AbsoluteToken) || !::IsValidAcl(Dacl))
            throw std::runtime_error("Cannot initialize absolute token DACL descriptor");
        GENERIC_MAPPING TokenMapping{ TOKEN_QUERY, TOKEN_ADJUST_PRIVILEGES, TOKEN_IMPERSONATE,
            TOKEN_ALL_ACCESS };
        Check(AccessAllowed(&AbsoluteToken, Impersonation, TOKEN_QUERY, TokenMapping),
            "named capability can query its decoder token");
        Check(!AccessAllowed(&AbsoluteToken, Impersonation, TOKEN_ADJUST_PRIVILEGES, TokenMapping),
            "named capability cannot adjust decoder token privileges");
    }

    void TestElevationSourceIfAvailable(HANDLE Source)
    {
        TOKEN_LINKED_TOKEN Linked{}; DWORD Bytes = 0;
        if (!::GetTokenInformation(Source, TokenLinkedToken, &Linked, sizeof(Linked), &Bytes) || !Linked.LinkedToken)
        {
            std::cout << "SKIP: no elevated linked token is available in this standard-user session.\n";
            return;
        }
        TokenGuard LinkedGuard{ Linked.LinkedToken };
        TOKEN_ELEVATION Elevation{};
        if (!::GetTokenInformation(Linked.LinkedToken, TokenElevation, &Elevation, sizeof(Elevation), &Bytes) || !Elevation.TokenIsElevated)
        {
            std::cout << "SKIP: linked token is not elevated.\n";
            return;
        }
        Check(Rejects([&] { NanaBox::GuestFilesystemRpc::DecoderToken Rejected(Linked.LinkedToken); }),
            "elevated linked source token is rejected");
    }

    bool HasNoRestrictedSids(HANDLE Token)
    {
        auto Data = TokenInformation(Token, TokenRestrictedSids);
        return reinterpret_cast<TOKEN_GROUPS const*>(Data.data())->GroupCount == 0;
    }

    HANDLE MakeNonElevatedSourceIfNeeded(HANDLE Current, bool Elevated)
    {
        if (!Elevated) return Current;

        auto Administrators = ParseSid(L"S-1-5-32-544");
        SidGuard AdministratorsGuard{ Administrators };
        SID_AND_ATTRIBUTES DisableAdministrators{ Administrators, 0 };
        HANDLE Candidate = nullptr;
        if (!::CreateRestrictedToken(Current, LUA_TOKEN, 1, &DisableAdministrators,
                0, nullptr, 0, nullptr, &Candidate))
        {
            std::cerr << "SKIP: Windows could not create a non-elevated primary source token (Win32 "
                << ::GetLastError() << ").\n";
            return nullptr;
        }

        TOKEN_ELEVATION Elevation{}; DWORD Bytes = 0;
        TOKEN_TYPE Type{};
        if (!::GetTokenInformation(Candidate, TokenElevation, &Elevation, sizeof(Elevation), &Bytes) ||
            Elevation.TokenIsElevated ||
            !::GetTokenInformation(Candidate, TokenType, &Type, sizeof(Type), &Bytes) ||
            Type != TokenPrimary || !HasNoRestrictedSids(Candidate))
        {
            std::cerr << "SKIP: Windows did not produce a verified non-elevated, unrestricted primary source token.\n";
            ::CloseHandle(Candidate);
            return nullptr;
        }
        return Candidate;
    }

    struct ObjectRights
    {
        NanaBox::GuestFilesystemRpc::DecoderObject Kind;
        DWORD User;
        DWORD Restricted;
        char const* Name;
    };

    void TestObjectSecurity(NanaBox::GuestFilesystemRpc::DecoderToken const& Decoder, HANDLE Source)
    {
        using NanaBox::GuestFilesystemRpc::DecoderObject;
        ObjectRights const Cases[]{
            { DecoderObject::WindowStation, WINSTA_ALL_ACCESS | READ_CONTROL, WINSTA_ALL_ACCESS | READ_CONTROL, "windowstation" },
            { DecoderObject::Desktop, 0x01ff | READ_CONTROL, 0x01ff | READ_CONTROL, "desktop" },
            { DecoderObject::Process, PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, "process" },
            { DecoderObject::Thread, THREAD_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, THREAD_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, "thread" },
            { DecoderObject::StopEvent, SYNCHRONIZE, SYNCHRONIZE, "stop event" },
            { DecoderObject::BusyEvent, SYNCHRONIZE | EVENT_MODIFY_STATE, EVENT_MODIFY_STATE, "busy event" },
            { DecoderObject::Job, JOB_OBJECT_QUERY | SYNCHRONIZE, JOB_OBJECT_QUERY | SYNCHRONIZE, "job" },
        };
        HANDLE Impersonation = nullptr;
        if (!::DuplicateTokenEx(Decoder.Get(), TOKEN_QUERY, nullptr, SecurityImpersonation, TokenImpersonation, &Impersonation))
            throw std::runtime_error("Cannot duplicate token for decoder-object AccessCheck");
        TokenGuard ImpersonationGuard{ Impersonation };
        HANDLE UserImpersonation = nullptr;
        if (!::DuplicateTokenEx(Source, TOKEN_QUERY, nullptr, SecurityImpersonation, TokenImpersonation, &UserImpersonation))
            throw std::runtime_error("Cannot duplicate token for launcher-user object AccessCheck");
        TokenGuard UserImpersonationGuard{ UserImpersonation };
        auto System = ParseSid(L"S-1-5-18"); SidGuard SystemGuard{ System };
        for (auto const& Test : Cases)
        {
            NanaBox::GuestFilesystemRpc::DecoderObjectSecurity Security(Decoder, Test.Kind);
            auto Descriptor = Security.Get();
            Check(Descriptor && ::IsValidSecurityDescriptor(Descriptor), "decoder object descriptor is valid");
            SECURITY_DESCRIPTOR_CONTROL Control{}; DWORD Revision = 0;
            Check(::GetSecurityDescriptorControl(Descriptor, &Control, &Revision) && (Control & SE_DACL_PROTECTED),
                "decoder object DACL is protected");
            PSID Owner = nullptr, Group = nullptr; BOOL Defaulted = FALSE, Present = FALSE;
            Check(::GetSecurityDescriptorOwner(Descriptor, &Owner, &Defaulted) && Owner && ::EqualSid(Owner, System),
                "decoder object owner is SYSTEM");
            Check(::GetSecurityDescriptorGroup(Descriptor, &Group, &Defaulted) && Group && ::EqualSid(Group, System),
                "decoder object group is SYSTEM");
            PACL Dacl = nullptr; BOOL DaclDefaulted = FALSE;
            Check(::GetSecurityDescriptorDacl(Descriptor, &Present, &Dacl, &DaclDefaulted) && Present && Dacl,
                "decoder object has an explicit DACL");
            if (!Present || !Dacl) continue;
            ACL_SIZE_INFORMATION AclInfo{};
            if (!::GetAclInformation(Dacl, &AclInfo, sizeof(AclInfo), AclSizeInformation))
                throw std::runtime_error("Cannot inspect decoder object DACL");
            Check(AclInfo.AceCount == 3, "decoder object DACL contains only SYSTEM, user, and capability ACEs");
            DWORD UserMask = 0, CapabilityMask = 0; bool HasSystem = false, HasUser = false, HasCapability = false;
            bool HasBroadSid = false;
            for (DWORD Index = 0; Index < AclInfo.AceCount; ++Index)
            {
                void* RawAce = nullptr;
                if (!::GetAce(Dacl, Index, &RawAce)) throw std::runtime_error("Cannot read decoder object ACE");
                auto Ace = static_cast<ACCESS_ALLOWED_ACE*>(RawAce);
                auto AceSid = reinterpret_cast<PSID>(&Ace->SidStart);
                Check(Ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE, "decoder object DACL uses allow ACEs only");
                if (::EqualSid(AceSid, System)) HasSystem = true;
                else if (::EqualSid(AceSid, Decoder.UserIdentity())) { HasUser = true; UserMask = Ace->Mask; }
                else if (::EqualSid(AceSid, Decoder.Capability())) { HasCapability = true; CapabilityMask = Ace->Mask; }
                else if (::IsWellKnownSid(AceSid, WinBuiltinUsersSid) || ::IsWellKnownSid(AceSid, WinWorldSid)) HasBroadSid = true;
                else Check(false, "decoder object DACL has no unexpected trustee");
            }
            Check(HasSystem && HasUser && HasCapability && !HasBroadSid, "DACL is limited to SYSTEM, source user, and this capability");
            Check(UserMask == Test.User && CapabilityMask == Test.Restricted,
                "user and capability ACE masks match object-specific rights");

            SECURITY_DESCRIPTOR Absolute{};
            if (!::InitializeSecurityDescriptor(&Absolute, SECURITY_DESCRIPTOR_REVISION) ||
                !::SetSecurityDescriptorOwner(&Absolute, Owner, FALSE) ||
                !::SetSecurityDescriptorGroup(&Absolute, Group, FALSE) ||
                !::SetSecurityDescriptorDacl(&Absolute, TRUE, Dacl, FALSE))
                throw std::runtime_error("Cannot create absolute decoder-object descriptor");
            GENERIC_MAPPING Mapping{ 0, 0, 0, MAXIMUM_ALLOWED };
            Check(AccessAllowed(&Absolute, Impersonation, Test.Restricted, Mapping),
                "decoder capability receives only its allowed object operation");
            Check(AccessAllowed(&Absolute, UserImpersonation, Test.User, Mapping),
                "launcher user receives its object-specific access mask");
            if (Test.Kind == DecoderObject::BusyEvent)
            {
                Check(!AccessAllowed(&Absolute, Impersonation, SYNCHRONIZE, Mapping),
                    "decoder capability cannot wait on the host-owned busy event");
                Check(AccessAllowed(&Absolute, UserImpersonation, SYNCHRONIZE | EVENT_MODIFY_STATE, Mapping),
                    "launcher user can wait and signal the busy event");
            }
        }

        Check(Rejects([&] { NanaBox::GuestFilesystemRpc::DecoderDesktop MustReject(Decoder); }),
            "ordinary user cannot create the SYSTEM-only decoder desktop");
    }
}

int wmain()
{
    try
    {
        HANDLE CurrentSource = nullptr;
        if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &CurrentSource))
            throw std::runtime_error("Cannot open standard-user source token");
        TokenGuard CurrentSourceGuard{ CurrentSource };
        TOKEN_ELEVATION SourceElevation{}; DWORD Bytes = 0;
        if (!::GetTokenInformation(CurrentSource, TokenElevation, &SourceElevation, sizeof(SourceElevation), &Bytes))
            throw std::runtime_error("Cannot query source token elevation");
        HANDLE Source = MakeNonElevatedSourceIfNeeded(CurrentSource, SourceElevation.TokenIsElevated != FALSE);
        if (!Source) return 77;
        TokenGuard FixtureSourceGuard{ Source == CurrentSource ? nullptr : Source };

        auto UserData = TokenInformation(Source, TokenUser);
        auto User = reinterpret_cast<TOKEN_USER*>(UserData.data())->User.Sid;
        Check(Rejects([] { NanaBox::GuestFilesystemRpc::DecoderToken Invalid(nullptr); }),
            "invalid null source token is rejected");
        Check(Rejects([] { NanaBox::GuestFilesystemRpc::DecoderToken Invalid(reinterpret_cast<HANDLE>(static_cast<uintptr_t>(1))); }),
            "invalid source handle is rejected");

        HANDLE Impersonation = nullptr;
        if (!::DuplicateTokenEx(Source, TOKEN_QUERY | TOKEN_DUPLICATE, nullptr, SecurityImpersonation,
                TokenImpersonation, &Impersonation)) throw std::runtime_error("Cannot make impersonation-token fixture");
        TokenGuard ImpersonationGuard{ Impersonation };
        Check(Rejects([&] { NanaBox::GuestFilesystemRpc::DecoderToken Invalid(Impersonation); }),
            "impersonation source token is rejected");

        PSID Users = ParseSid(L"S-1-5-32-545"); SidGuard UsersGuard{ Users };
        SID_AND_ATTRIBUTES ExistingRestriction{ Users, 0 };
        HANDLE AlreadyRestricted = nullptr;
        if (!::CreateRestrictedToken(Source, DISABLE_MAX_PRIVILEGE, 0, nullptr, 0, nullptr,
                1, &ExistingRestriction, &AlreadyRestricted))
            throw std::runtime_error("Cannot make already-restricted source fixture");
        TokenGuard RestrictedSourceGuard{ AlreadyRestricted };
        Check(Rejects([&] { NanaBox::GuestFilesystemRpc::DecoderToken Invalid(AlreadyRestricted); }),
            "source already containing a restricting SID is rejected");

        PSID Admins = ParseSid(L"S-1-5-32-544"); SidGuard AdminsGuard{ Admins };
        CheckAdminGroups(Source);
        NanaBox::GuestFilesystemRpc::DecoderToken Decoder(Source);
        NanaBox::GuestFilesystemRpc::DecoderToken OtherDecoder(Source);

        Check(Decoder.Get() != nullptr, "factory returns a decoder token handle");
        Check(::IsValidSid(Decoder.UserIdentity()) && ::EqualSid(Decoder.UserIdentity(), User),
            "factory retains the source user's actual SID");
        Check(HasRestrictedSet(Decoder.Get(), Decoder.Capability()), "factory token has exactly Users, Everyone, and its capability restrictions");
        Check(!::EqualSid(Decoder.Capability(), OtherDecoder.Capability()), "independent factory tokens use unique capabilities");
        Check(!Rejects([&] { NanaBox::GuestFilesystemRpc::Caller::ValidateDecoderToken(Decoder.Get(), Decoder.Capability()); }),
            "strict broker validator accepts the factory token with its expected capability");
        Check(!Rejects([&] { NanaBox::GuestFilesystemRpc::Caller::ValidateDecoderClientToken(Decoder.Get()); }),
            "client self-validator accepts the factory token");
        Check(Rejects([&] { NanaBox::GuestFilesystemRpc::Caller::ValidateDecoderToken(Decoder.Get(), OtherDecoder.Capability()); }),
            "strict broker validator rejects a different expected capability");
        Check(Rejects([&] { NanaBox::GuestFilesystemRpc::Caller::ValidateDecoderToken(Decoder.Get(), Admins); }),
            "strict broker validator rejects a non-capability expected SID");
        Check(Rejects([&] { NanaBox::GuestFilesystemRpc::Caller::ValidateDecoderClientToken(Source); }),
            "client self-validator rejects the unrestricted source token");

        auto Privileges = TokenInformation(Decoder.Get(), TokenPrivileges);
        auto TokenPrivilegesInfo = reinterpret_cast<TOKEN_PRIVILEGES const*>(Privileges.data());
        LUID Traverse{};
        if (!::LookupPrivilegeValueW(nullptr, L"SeChangeNotifyPrivilege", &Traverse))
            throw std::runtime_error("Cannot resolve traversal privilege LUID");
        bool OnlyTraverse = TokenPrivilegesInfo->PrivilegeCount == 1 &&
            TokenPrivilegesInfo->Privileges[0].Luid.LowPart == Traverse.LowPart &&
            TokenPrivilegesInfo->Privileges[0].Luid.HighPart == Traverse.HighPart;
        Check(OnlyTraverse, "factory token retains only SeChangeNotifyPrivilege");

        TestAccessChecks(Decoder);
        TestObjectSecurity(Decoder, Source);
        TestElevationSourceIfAvailable(Source);

        if (Failures)
        {
            std::cerr << Failures << " of " << Checks << " checks failed.\n";
            return 1;
        }
        std::cout << Checks << " checks passed. No child process, VM, UAC, or real filesystem ACL was used.\n";
        return 0;
    }
    catch (std::exception const& Error)
    {
        std::cerr << "Harness error: " << Error.what() << "\n";
        return 2;
    }
}
