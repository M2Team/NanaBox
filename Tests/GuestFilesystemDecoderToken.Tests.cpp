#include "GuestFilesystemBrokerSession.h"
#include "GuestFilesystemVolumeSecurity.h"
#include <sddl.h>
#include <aclapi.h>
#include <array>
#include <iostream>
#include <stdexcept>
#include <utility>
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

    bool HasRestrictedSet(HANDLE Token, PSID Capability, PSID Startup)
    {
        auto Data = TokenInformation(Token, TokenRestrictedSids);
        auto Groups = reinterpret_cast<TOKEN_GROUPS const*>(Data.data());
        if (Groups->GroupCount != 4 || offsetof(TOKEN_GROUPS, Groups) + 4 * sizeof(SID_AND_ATTRIBUTES) > Data.size())
            return false;
        bool Users = false, World = false, Cap = false, StartupSeen = false;
        for (DWORD Index = 0; Index < Groups->GroupCount; ++Index)
        {
            auto Sid = Groups->Groups[Index].Sid;
            if (::IsWellKnownSid(Sid, WinBuiltinUsersSid) && !Users) Users = true;
            else if (::IsWellKnownSid(Sid, WinWorldSid) && !World) World = true;
            else if (::EqualSid(Sid, Capability) && !Cap) Cap = true;
            else if (::EqualSid(Sid, Startup) && !StartupSeen) StartupSeen = true;
            else return false;
        }
        return Users && World && Cap && StartupSeen;
    }

    HANDLE RestrictedFixture(HANDLE Source, std::vector<SID_AND_ATTRIBUTES> const& Restrictions)
    {
        HANDLE Result = nullptr;
        if (Restrictions.empty() || Restrictions.size() > 8 ||
            !::CreateRestrictedToken(Source, DISABLE_MAX_PRIVILEGE, 0, nullptr, 0, nullptr,
                static_cast<DWORD>(Restrictions.size()), const_cast<SID_AND_ATTRIBUTES*>(Restrictions.data()), &Result))
            throw std::runtime_error("Cannot create decoder restriction-set fixture");
        return Result;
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

    struct VolumeDescriptor
    {
        PSECURITY_DESCRIPTOR Value = nullptr;
        VolumeDescriptor() = default;
        VolumeDescriptor(VolumeDescriptor&& Other) noexcept : Value(std::exchange(Other.Value, nullptr)) {}
        VolumeDescriptor& operator=(VolumeDescriptor&& Other) noexcept
        {
            if (this != &Other) { if (Value) ::LocalFree(Value); Value = std::exchange(Other.Value, nullptr); }
            return *this;
        }
        VolumeDescriptor(VolumeDescriptor const&) = delete;
        VolumeDescriptor& operator=(VolumeDescriptor const&) = delete;
        ~VolumeDescriptor() { if (Value) ::LocalFree(Value); }
    };

    VolumeDescriptor ParseVolumeSecurity(std::string const& Sddl)
    {
        VolumeDescriptor Result;
        if (!::ConvertStringSecurityDescriptorToSecurityDescriptorA(Sddl.c_str(), SDDL_REVISION_1, &Result.Value, nullptr))
            throw std::runtime_error("Cannot parse generated synthetic volume security descriptor");
        BOOL Present = FALSE, Defaulted = FALSE; PACL Dacl = nullptr; PSID Owner = nullptr, Group = nullptr;
        if (!::IsValidSecurityDescriptor(Result.Value) ||
            !::GetSecurityDescriptorOwner(Result.Value, &Owner, &Defaulted) || !Owner ||
            !::GetSecurityDescriptorGroup(Result.Value, &Group, &Defaulted) || !Group ||
            !::GetSecurityDescriptorDacl(Result.Value, &Present, &Dacl, &Defaulted) || !Present || !Dacl)
            throw std::runtime_error("Generated volume descriptor must contain valid owner, group, and DACL");
        return Result;
    }

    HANDLE Impersonation(HANDLE Token)
    {
        HANDLE Result = nullptr;
        if (!::DuplicateTokenEx(Token, TOKEN_QUERY, nullptr, SecurityImpersonation, TokenImpersonation, &Result))
            throw std::runtime_error("Cannot duplicate token for synthetic volume AccessCheck");
        return Result;
    }

    void TestConfinedVolumeSecurity(NanaBox::GuestFilesystemRpc::DecoderToken const& Decoder,
        NanaBox::GuestFilesystemRpc::DecoderToken const& OtherDecoder, HANDLE Source)
    {
        using NanaBox::GuestFilesystemRpc::VolumeFileSecurity;
        GENERIC_MAPPING FileMapping{FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
        auto Allowed = [&](PSECURITY_DESCRIPTOR Descriptor, HANDLE Token, DWORD Desired, char const* Stage)
        {
            try { return AccessAllowed(Descriptor, Token, Desired, FileMapping); }
            catch (std::exception const& Error)
            { throw std::runtime_error(std::string(Stage) + ": " + Error.what()); }
        };
        TokenGuard OwnImpersonation{Impersonation(Decoder.Get())};
        TokenGuard OtherImpersonation{Impersonation(OtherDecoder.Get())};
        TokenGuard UserImpersonation{Impersonation(Source)};

        // Regression for the original bug: a D:P-only self-relative descriptor
        // has no owner/group, so AccessCheck rejects it even though the DACL is valid.
        VolumeDescriptor MissingTrustees;
        if (!::ConvertStringSecurityDescriptorToSecurityDescriptorA("D:P(A;;FA;;;SY)(A;;0x1200a9;;;SY)",
                SDDL_REVISION_1, &MissingTrustees.Value, nullptr))
            throw std::runtime_error("Cannot create owner/group regression baseline descriptor");
        bool MissingTrusteesRejected = false;
        try { (void)Allowed(MissingTrustees.Value, OwnImpersonation.Value, FILE_READ_DATA, "owner/group regression baseline"); }
        catch (std::runtime_error const& Error)
        { MissingTrusteesRejected = std::string(Error.what()).find("1338") != std::string::npos; }
        Check(MissingTrusteesRejected, "AccessCheck rejects otherwise valid volume DACL without owner/group");

        auto ReadOnlySddl = VolumeFileSecurity(Decoder.Get(), true, true);
        auto ReadOnly = ParseVolumeSecurity(ReadOnlySddl);
        PSID DescriptorOwner = nullptr, DescriptorGroup = nullptr; BOOL Defaulted = FALSE;
        auto SystemSid = ParseSid(L"S-1-5-18"); SidGuard SystemSidGuard{SystemSid};
        Check(::GetSecurityDescriptorOwner(ReadOnly.Value, &DescriptorOwner, &Defaulted) && DescriptorOwner &&
            ::EqualSid(DescriptorOwner, SystemSid), "confined volume owner is SYSTEM");
        Check(::GetSecurityDescriptorGroup(ReadOnly.Value, &DescriptorGroup, &Defaulted) && DescriptorGroup &&
            ::EqualSid(DescriptorGroup, SystemSid), "confined volume primary group is SYSTEM");
        Check(Allowed(ReadOnly.Value, OwnImpersonation.Value, FILE_READ_DATA, "confined read-only read"),
            "confined decoder can read its read-only volume");
        Check(!Allowed(ReadOnly.Value, OwnImpersonation.Value, FILE_WRITE_DATA, "confined read-only write"),
            "confined decoder cannot write its read-only volume");
        Check(!Allowed(ReadOnly.Value, OwnImpersonation.Value, WRITE_DAC, "confined read-only WRITE_DAC"),
            "confined decoder cannot change read-only volume DACL as owner");
        Check(!Allowed(ReadOnly.Value, OwnImpersonation.Value, WRITE_OWNER, "confined read-only WRITE_OWNER"),
            "confined decoder cannot change read-only volume owner");
        Check(!Allowed(ReadOnly.Value, OtherImpersonation.Value, FILE_READ_DATA, "other capability read"),
            "same user with a different capability cannot read the confined volume");
        Check(Allowed(ReadOnly.Value, UserImpersonation.Value, FILE_READ_DATA, "original user read"),
            "original user can read the confined volume");

        auto ReadWriteSddl = VolumeFileSecurity(Decoder.Get(), false, true);
        auto ReadWrite = ParseVolumeSecurity(ReadWriteSddl);
        Check(Allowed(ReadWrite.Value, OwnImpersonation.Value, FILE_READ_DATA, "confined read-write read"),
            "confined decoder can read its read-write volume");
        Check(Allowed(ReadWrite.Value, OwnImpersonation.Value, FILE_WRITE_DATA, "confined read-write write"),
            "confined decoder can write its read-write volume");

        auto LegacyReadOnly = VolumeFileSecurity(Decoder.Get(), true, false);
        auto UserSid = TokenInformation(Source, TokenUser);
        LPWSTR UserText = nullptr;
        if (!::ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(UserSid.data())->User.Sid, &UserText))
            throw std::runtime_error("Cannot encode expected legacy volume user SID");
        std::string Expected = "O:SYG:SYD:P(A;;FA;;;SY)(A;;0x1200a9;;;";
        for (auto Character : std::wstring_view(UserText)) Expected.push_back(static_cast<char>(Character));
        Expected += ")";
        ::LocalFree(UserText);
        Check(LegacyReadOnly == Expected, "unconfined read-only volume security preserves the legacy SYSTEM/user ACL");

        Check(Rejects([&] { (void)VolumeFileSecurity(Source, true, true); }),
            "ordinary unrestricted token cannot request a confined volume ACL");
    }

    void TestDefaultDaclNamedEvent(NanaBox::GuestFilesystemRpc::DecoderToken const& Decoder,
        NanaBox::GuestFilesystemRpc::DecoderToken const& OtherDecoder, HANDLE Source)
    {
        auto System = ParseSid(L"S-1-5-18"); SidGuard SystemGuard{System};
        auto CheckThreeTrustees = [&](PACL Dacl, char const* Description)
        {
            if (!Dacl || !::IsValidAcl(Dacl))
            {
                Check(false, Description);
                return;
            }
            ACL_SIZE_INFORMATION Info{};
            if (!::GetAclInformation(Dacl, &Info, sizeof(Info), AclSizeInformation))
                throw std::runtime_error("Cannot inspect default DACL entries");
            bool HasSystem = false, HasUser = false, HasCapability = false, Unexpected = Info.AceCount != 3;
            for (DWORD Index = 0; Index < Info.AceCount; ++Index)
            {
                void* RawAce = nullptr;
                if (!::GetAce(Dacl, Index, &RawAce)) throw std::runtime_error("Cannot read default DACL entry");
                auto Ace = static_cast<ACCESS_ALLOWED_ACE*>(RawAce);
                if (Ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE) { Unexpected = true; continue; }
                auto Sid = reinterpret_cast<PSID>(&Ace->SidStart);
                if (::EqualSid(Sid, System)) HasSystem = true;
                else if (::EqualSid(Sid, Decoder.UserIdentity())) HasUser = true;
                else if (::EqualSid(Sid, Decoder.Capability())) HasCapability = true;
                else Unexpected = true;
            }
            Check(HasSystem && HasUser && HasCapability && !Unexpected, Description);
        };

        auto DefaultTokenData = TokenInformation(Decoder.Get(), TokenDefaultDacl);
        auto DefaultTokenDacl = reinterpret_cast<TOKEN_DEFAULT_DACL const*>(DefaultTokenData.data())->DefaultDacl;
        CheckThreeTrustees(DefaultTokenDacl,
            "factory token's stored default DACL contains only SYSTEM, user, and its capability");

        GUID Id{}; wchar_t Guid[39]{};
        if (FAILED(::CoCreateGuid(&Id)) || !::StringFromGUID2(Id, Guid, ARRAYSIZE(Guid)))
            throw std::runtime_error("Cannot allocate unique named-event fixture name");
        std::wstring Name = L"Local\\NanaBox.DecoderTokenTest.";
        Name += Guid;

        if (!::ImpersonateLoggedOnUser(Decoder.Get()))
            throw std::runtime_error("Cannot impersonate factory token for named-object isolation test");
        ::SetLastError(ERROR_SUCCESS);
        HANDLE Created = ::CreateEventW(nullptr, FALSE, FALSE, Name.c_str());
        DWORD CreateError = ::GetLastError();
        BOOL Reverted = ::RevertToSelf();
        if (!Reverted)
        {
            if (Created) ::CloseHandle(Created);
            throw std::runtime_error("Cannot restore process context after named-event creation");
        }
        Check(Created == nullptr && CreateError == ERROR_ACCESS_DENIED,
            "restricted decoder cannot create a shared Local named event");
        if (Created) ::CloseHandle(Created);

        if (!::ImpersonateLoggedOnUser(Decoder.Get()))
            throw std::runtime_error("Cannot impersonate factory token for unnamed event probe");
        HANDLE Unnamed = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
        DWORD UnnamedError = ::GetLastError();
        Reverted = ::RevertToSelf();
        if (!Reverted)
        {
            if (Unnamed) ::CloseHandle(Unnamed);
            throw std::runtime_error("Cannot restore process context after unnamed event probe");
        }
        Check(Unnamed != nullptr, "factory token can create an unnamed event using its default DACL");
        if (!Unnamed)
        {
            std::cout << "INFO: unnamed event creation denied (Win32 " << UnnamedError << ").\n";
            return;
        }

        PACL DefaultDacl = nullptr; PSECURITY_DESCRIPTOR DefaultDescriptor = nullptr;
        auto SecurityResult = ::GetSecurityInfo(Unnamed, SE_KERNEL_OBJECT,
            OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, nullptr, nullptr, &DefaultDacl,
            nullptr, &DefaultDescriptor);
        if (SecurityResult != ERROR_SUCCESS)
        {
            ::CloseHandle(Unnamed);
            throw std::runtime_error("Cannot inspect unnamed event default DACL (Win32 " + std::to_string(SecurityResult) + ")");
        }
        struct DescriptorOwner { PSECURITY_DESCRIPTOR Value; ~DescriptorOwner() { if (Value) ::LocalFree(Value); } } DefaultDescriptorOwner{DefaultDescriptor};
        std::cout << (DefaultDacl ?
            "INFO: unnamed event reports a materialized DACL; isolation is asserted on the explicit named fixture.\n" :
            "INFO: unnamed event reports a null/unmaterialized DACL; isolation is asserted on the explicit named fixture.\n");
        ::CloseHandle(Unnamed);

        EXPLICIT_ACCESSW Entries[3]{};
        PSID Trustees[]{System, Decoder.UserIdentity(), Decoder.Capability()};
        for (size_t Index = 0; Index < ARRAYSIZE(Entries); ++Index)
        {
            Entries[Index].grfAccessPermissions = GENERIC_ALL;
            Entries[Index].grfAccessMode = SET_ACCESS;
            Entries[Index].Trustee.TrusteeForm = TRUSTEE_IS_SID;
            Entries[Index].Trustee.TrusteeType = TRUSTEE_IS_UNKNOWN;
            Entries[Index].Trustee.ptstrName = static_cast<LPWSTR>(Trustees[Index]);
        }
        PACL ExplicitDacl = nullptr;
        auto AclResult = ::SetEntriesInAclW(ARRAYSIZE(Entries), Entries, nullptr, &ExplicitDacl);
        if (AclResult != ERROR_SUCCESS) throw std::runtime_error("Cannot construct synthetic event DACL");
        struct AclOwner { PACL Value; ~AclOwner() { if (Value) ::LocalFree(Value); } } ExplicitDaclOwner{ExplicitDacl};
        SECURITY_DESCRIPTOR ExplicitDescriptor{};
        if (!::InitializeSecurityDescriptor(&ExplicitDescriptor, SECURITY_DESCRIPTOR_REVISION) ||
            !::SetSecurityDescriptorOwner(&ExplicitDescriptor, Decoder.UserIdentity(), FALSE) ||
            !::SetSecurityDescriptorGroup(&ExplicitDescriptor, Decoder.UserIdentity(), FALSE) ||
            !::SetSecurityDescriptorDacl(&ExplicitDescriptor, TRUE, ExplicitDacl, FALSE) ||
            !::SetSecurityDescriptorControl(&ExplicitDescriptor, SE_DACL_PROTECTED, SE_DACL_PROTECTED))
            throw std::runtime_error("Cannot initialize synthetic event security descriptor");
        SECURITY_ATTRIBUTES Attributes{sizeof(SECURITY_ATTRIBUTES), &ExplicitDescriptor, FALSE};
        if (!::ImpersonateLoggedOnUser(Source))
            throw std::runtime_error("Cannot impersonate source user to create synthetic control event");
        ::SetLastError(ERROR_SUCCESS);
        HANDLE CreatedByUser = ::CreateEventW(&Attributes, FALSE, FALSE, Name.c_str());
        DWORD ExplicitCreateError = ::GetLastError();
        Reverted = ::RevertToSelf();
        if (!Reverted)
        {
            if (CreatedByUser) ::CloseHandle(CreatedByUser);
            throw std::runtime_error("Cannot restore process context after explicit event creation");
        }
        Check(CreatedByUser != nullptr && ExplicitCreateError != ERROR_ALREADY_EXISTS,
            "source user creates a unique event with explicit SYSTEM/user/own-capability DACL");
        if (!CreatedByUser)
        {
            std::cout << "INFO: explicit event creation failed (Win32 " << ExplicitCreateError << ").\n";
            return;
        }

        if (!::ImpersonateLoggedOnUser(Decoder.Get()))
        {
            auto Code = ::GetLastError(); ::CloseHandle(CreatedByUser);
            std::cout << "INFO: factory-token impersonation for reopen unavailable (Win32 " << Code << ").\n";
            Check(false, "factory token impersonates to reopen its own named event");
            return;
        }
        HANDLE Reopened = ::OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZE, FALSE, Name.c_str());
        DWORD ReopenError = ::GetLastError();
        Reverted = ::RevertToSelf();
        if (!Reverted)
        {
            if (Reopened) ::CloseHandle(Reopened);
            ::CloseHandle(CreatedByUser);
            throw std::runtime_error("Cannot restore process context after event reopen");
        }
        Check(Reopened != nullptr,
            "factory token can open an explicitly delegated named event");
        if (!Reopened) std::cout << "INFO: own-event reopen denied (Win32 " << ReopenError << ").\n";
        if (Reopened) ::CloseHandle(Reopened);

        if (!::ImpersonateLoggedOnUser(OtherDecoder.Get()))
        {
            auto Code = ::GetLastError(); ::CloseHandle(CreatedByUser);
            std::cout << "INFO: second factory-token impersonation unavailable (Win32 " << Code << ").\n";
            Check(false, "second factory token impersonates to test event isolation");
            return;
        }
        HANDLE Foreign = ::OpenEventW(EVENT_MODIFY_STATE | SYNCHRONIZE, FALSE, Name.c_str());
        DWORD ForeignError = ::GetLastError();
        Reverted = ::RevertToSelf();
        if (!Reverted)
        {
            if (Foreign) ::CloseHandle(Foreign);
            ::CloseHandle(CreatedByUser);
            throw std::runtime_error("Cannot restore process context after cross-token event check");
        }
        Check(Foreign == nullptr && ForeignError == ERROR_ACCESS_DENIED,
            "different factory restriction cannot open the first token's event");
        if (Foreign) ::CloseHandle(Foreign);
        else if (ForeignError != ERROR_ACCESS_DENIED)
            std::cout << "INFO: cross-token event open rejected with Win32 " << ForeignError << ".\n";
        ::CloseHandle(CreatedByUser);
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
        using NanaBox::GuestFilesystemRpc::FilesystemSessionExitStatus;
        Check(FilesystemSessionExitStatus(ERROR_SUCCESS,false,false,ERROR_TIMEOUT)==ERROR_TIMEOUT,
            "startup timeout remains failure when revoked child exits cleanly");
        Check(FilesystemSessionExitStatus(ERROR_SUCCESS,false,false,0)==ERROR_PROCESS_ABORTED,
            "unexpected clean exit before Ready is not success");
        Check(FilesystemSessionExitStatus(ERROR_ACCESS_DENIED,false,false,0)==ERROR_ACCESS_DENIED,
            "decoder failure is preserved before Ready");
        Check(FilesystemSessionExitStatus(ERROR_SUCCESS,true,false,0)==ERROR_SUCCESS,
            "initialized session clean exit remains success");
        Check(FilesystemSessionExitStatus(ERROR_SUCCESS,false,true,0)==ERROR_SUCCESS,
            "explicit owner cancellation before Ready remains clean");
        Check(FilesystemSessionExitStatus(ERROR_ACCESS_DENIED,false,true,0)==ERROR_ACCESS_DENIED,
            "decoder failure is not hidden by explicit owner cancellation");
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
        auto const& StartupBytes = NanaBox::GuestFilesystemRpc::WinFspStartupRestriction();
        auto StartupSid = const_cast<BYTE*>(StartupBytes.data());
        Check(HasRestrictedSet(Decoder.Get(), Decoder.Capability(), StartupSid),
            "factory token has exactly Users, Everyone, unique capability, and WinFsp startup restrictions");
        Check(!::EqualSid(Decoder.Capability(), OtherDecoder.Capability()), "independent factory tokens use unique capabilities");
        Check(!Rejects([&] { NanaBox::GuestFilesystemRpc::Caller::ValidateDecoderToken(Decoder.Get(), Decoder.Capability()); }),
            "strict broker validator accepts the factory token with its expected capability");
        Check(!Rejects([&] { NanaBox::GuestFilesystemRpc::Caller::ValidateDecoderClientToken(Decoder.Get()); }),
            "client self-validator accepts the factory token");
        Check(Rejects([&] { NanaBox::GuestFilesystemRpc::Caller::ValidateDecoderToken(Decoder.Get(), OtherDecoder.Capability()); }),
            "strict broker validator rejects a different expected capability");
        Check(Rejects([&] { NanaBox::GuestFilesystemRpc::Caller::ValidateDecoderToken(Decoder.Get(), Admins); }),
            "strict broker validator rejects a non-capability expected SID");
        Check(Rejects([&] { NanaBox::GuestFilesystemRpc::Caller::ValidateDecoderToken(Decoder.Get(), StartupSid); }),
            "startup restriction cannot be substituted for the unique decoder capability");
        Check(Rejects([&] { NanaBox::GuestFilesystemRpc::Caller::ValidateDecoderClientToken(Source); }),
            "client self-validator rejects the unrestricted source token");

        PSID World = ParseSid(L"S-1-1-0"); SidGuard WorldGuard{World};
        auto StartupOnly = RestrictedFixture(Source, {{Users, 0}, {World, 0}, {StartupSid, 0}});
        TokenGuard StartupOnlyGuard{StartupOnly};
        Check(Rejects([&] { NanaBox::GuestFilesystemRpc::Caller::ValidateDecoderClientToken(StartupOnly); }),
            "startup restriction cannot serve as the unique decoder capability");
        Check(Rejects([&] { NanaBox::GuestFilesystemRpc::Caller::ValidateDecoderToken(StartupOnly, StartupSid); }),
            "broker rejects startup restriction used as the expected decoder capability");
        auto MissingStartup = RestrictedFixture(Source, {{Users, 0}, {World, 0}, {Decoder.Capability(), 0}});
        TokenGuard MissingStartupGuard{MissingStartup};
        Check(Rejects([&] { NanaBox::GuestFilesystemRpc::Caller::ValidateDecoderToken(MissingStartup, Decoder.Capability()); }),
            "broker rejects a token missing the startup restriction");
        Check(Rejects([&] { NanaBox::GuestFilesystemRpc::Caller::ValidateDecoderClientToken(MissingStartup); }),
            "client rejects a token missing the startup restriction");
        SID_AND_ATTRIBUTES DuplicateStartup[]{{Users, 0}, {World, 0}, {Decoder.Capability(), 0}, {StartupSid, 0}, {StartupSid, 0}};
        HANDLE Duplicate = nullptr;
        bool DuplicateRejected = !::CreateRestrictedToken(Source, DISABLE_MAX_PRIVILEGE, 0, nullptr, 0, nullptr,
            ARRAYSIZE(DuplicateStartup), DuplicateStartup, &Duplicate);
        if (Duplicate) {
            DuplicateRejected = Rejects([&] { NanaBox::GuestFilesystemRpc::Caller::ValidateDecoderToken(Duplicate, Decoder.Capability()); }) ||
                Rejects([&] { NanaBox::GuestFilesystemRpc::Caller::ValidateDecoderClientToken(Duplicate); });
            ::CloseHandle(Duplicate);
        }
        Check(DuplicateRejected, "duplicate startup restrictions fail closed");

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
        TestConfinedVolumeSecurity(Decoder, OtherDecoder, Source);
        TestDefaultDaclNamedEvent(Decoder, OtherDecoder, Source);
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
