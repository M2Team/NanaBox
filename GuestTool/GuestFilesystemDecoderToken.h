// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemRpcPeer.h"
#include <aclapi.h>
#include <objbase.h>
#pragma comment(lib, "ole32.lib")

namespace NanaBox::GuestFilesystemRpc
{
    class DecoderToken
    {
        HANDLE Value = nullptr;
        std::vector<BYTE> Restriction, IdentitySid;

        static std::vector<BYTE> Information(HANDLE Token, TOKEN_INFORMATION_CLASS Kind)
        {
            DWORD Size = 0;
            ::GetTokenInformation(Token, Kind, nullptr, 0, &Size);
            if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || Size < sizeof(DWORD) || Size > 65536)
                throw Error("Cannot inspect decoder source token", ERROR_ACCESS_DENIED);
            std::vector<BYTE> Result(Size);
            if (!::GetTokenInformation(Token, Kind, Result.data(), Size, &Size))
                throw Error("Cannot inspect decoder source token", ::GetLastError());
            return Result;
        }
        static std::vector<BYTE> WellKnown(WELL_KNOWN_SID_TYPE Kind)
        {
            std::vector<BYTE> Result(SECURITY_MAX_SID_SIZE); DWORD Size = static_cast<DWORD>(Result.size());
            if (!::CreateWellKnownSid(Kind, nullptr, Result.data(), &Size))
                throw Error("Cannot construct decoder security identity", ::GetLastError());
            Result.resize(Size); return Result;
        }
        static std::vector<BYTE> NewRestriction()
        {
            // Use the documented Windows capability derivation API rather than
            // inventing a SID hash or sharing a capability between decoders.
            // Select its NT-authority group SID for ordinary restricted tokens;
            // the AppAuthority capability SID is not accepted by all hosts.
            GUID Id{}; wchar_t Text[39]{};
            if (FAILED(::CoCreateGuid(&Id)) || !::StringFromGUID2(Id, Text, ARRAYSIZE(Text)))
                throw Error("Cannot allocate decoder identity", ERROR_GEN_FAILURE);
            auto Name = std::wstring(L"NanaBox.GuestFilesystem.Decoder.") + Text;
            struct Module { HMODULE Value; ~Module() { if (Value) ::FreeLibrary(Value); } };
            Module Library{::LoadLibraryExW(L"kernelbase.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)};
            if (!Library.Value) throw Error("Windows capability derivation is unavailable", ::GetLastError());
            using Derive = BOOL(WINAPI*)(LPCWSTR, PSID**, DWORD*, PSID**, DWORD*);
            auto Function = reinterpret_cast<Derive>(::GetProcAddress(Library.Value, "DeriveCapabilitySidsFromName"));
            if (!Function) throw Error("Windows capability derivation is unavailable", ERROR_CALL_NOT_IMPLEMENTED);
            struct SidArray
            {
                PSID* Values = nullptr; DWORD Count = 0;
                ~SidArray()
                {
                    if (Values) { for (DWORD Index = 0; Index < Count; ++Index) ::LocalFree(Values[Index]); ::LocalFree(Values); }
                }
            } Groups, Capabilities;
            if (!Function(Name.c_str(), &Groups.Values, &Groups.Count, &Capabilities.Values, &Capabilities.Count))
                throw Error("Cannot derive decoder capability", ::GetLastError());
            if (Groups.Count != 1 || !Groups.Values || !::IsValidSid(Groups.Values[0]))
                throw Error("Invalid derived decoder capability group", ERROR_INVALID_SID);
            auto Size = ::GetLengthSid(Groups.Values[0]); std::vector<BYTE> Result(Size);
            if (!::CopySid(Size, Result.data(), Groups.Values[0]))
                throw Error("Cannot retain decoder capability", ::GetLastError());
            return Result;
        }
        static HANDLE CopyWithSelfQuery(HANDLE Token, PSID User, PSID Capability)
        {
            auto System = WellKnown(WinLocalSystemSid);
            EXPLICIT_ACCESSW Entries[3]{};
            PSID Sids[]{System.data(), User, Capability};
            for (size_t Index = 0; Index < ARRAYSIZE(Entries); ++Index)
            {
                Entries[Index].grfAccessPermissions = Index == 2 ? TOKEN_QUERY : TOKEN_ALL_ACCESS;
                Entries[Index].grfAccessMode = SET_ACCESS;
                Entries[Index].Trustee.TrusteeForm = TRUSTEE_IS_SID;
                Entries[Index].Trustee.TrusteeType = TRUSTEE_IS_UNKNOWN;
                Entries[Index].Trustee.ptstrName = static_cast<LPWSTR>(Sids[Index]);
            }
            struct Acl { PACL Value = nullptr; ~Acl() { ::LocalFree(Value); } } Security;
            auto Result = ::SetEntriesInAclW(ARRAYSIZE(Entries), Entries, nullptr, &Security.Value);
            if (Result != ERROR_SUCCESS) throw Error("Cannot protect decoder token", Result);
            SECURITY_DESCRIPTOR Descriptor{};
            if (!::InitializeSecurityDescriptor(&Descriptor, SECURITY_DESCRIPTOR_REVISION) ||
                !::SetSecurityDescriptorDacl(&Descriptor, TRUE, Security.Value, FALSE) ||
                !::SetSecurityDescriptorControl(&Descriptor, SE_DACL_PROTECTED, SE_DACL_PROTECTED))
                throw Error("Cannot protect decoder token", ::GetLastError());
            SECURITY_ATTRIBUTES Attributes{sizeof(SECURITY_ATTRIBUTES), &Descriptor, FALSE};
            HANDLE Copy = nullptr;
            // CreateRestrictedToken retains the source handle's access mask.
            // Supply the new object's ACL at duplication time instead of
            // requiring WRITE_DAC on the authenticated source token handle.
            if (!::DuplicateTokenEx(Token, TOKEN_ALL_ACCESS, &Attributes, SecurityImpersonation, TokenPrimary, &Copy))
                throw Error("Cannot create protected decoder token", ::GetLastError());
            try
            {
                // Objects created with default security must be usable by this
                // decoder too. Keep this separate from the token object's own
                // query-only capability ACE; do not grant broad BU/WD access.
                for (auto& Entry : Entries) Entry.grfAccessPermissions = GENERIC_ALL;
                Acl Defaults;
                Result = ::SetEntriesInAclW(ARRAYSIZE(Entries), Entries, nullptr, &Defaults.Value);
                if (Result != ERROR_SUCCESS) throw Error("Cannot create decoder default object ACL", Result);
                TOKEN_DEFAULT_DACL Default{Defaults.Value};
                if (!::SetTokenInformation(Copy, TokenDefaultDacl, &Default, sizeof(Default)))
                    throw Error("Cannot set decoder default object ACL", ::GetLastError());
            }
            catch (...) { ::CloseHandle(Copy); throw; }
            return Copy;
        }
    public:
        // Source must be the authenticated launcher's ordinary primary token,
        // not a claimed user SID or an impersonated administrator identity.
        explicit DecoderToken(HANDLE Source)
        {
            TOKEN_TYPE Type{}; TOKEN_ELEVATION Elevation{}; DWORD Size = 0;
            if (!::GetTokenInformation(Source, TokenType, &Type, sizeof(Type), &Size) || Type != TokenPrimary ||
                !::GetTokenInformation(Source, TokenElevation, &Elevation, sizeof(Elevation), &Size) || Elevation.TokenIsElevated)
                throw Error("An unelevated primary launcher token is required", ERROR_ACCESS_DENIED);
            auto User = Information(Source, TokenUser);
            if (User.size() < sizeof(TOKEN_USER)) throw Error("Invalid launcher token", ERROR_ACCESS_DENIED);
            auto Identity = reinterpret_cast<TOKEN_USER*>(User.data())->User.Sid;
            if (!::IsValidSid(Identity) || ::IsWellKnownSid(Identity, WinLocalSystemSid) ||
                ::IsWellKnownSid(Identity, WinLocalServiceSid) || ::IsWellKnownSid(Identity, WinNetworkServiceSid))
                throw Error("A user launcher token is required", ERROR_ACCESS_DENIED);
            IdentitySid.resize(::GetLengthSid(Identity));
            if (!::CopySid(static_cast<DWORD>(IdentitySid.size()), IdentitySid.data(), Identity))
                throw Error("Cannot retain decoder user identity", ::GetLastError());
            auto Existing = Information(Source, TokenRestrictedSids);
            if (Existing.size() < sizeof(DWORD) || reinterpret_cast<TOKEN_GROUPS*>(Existing.data())->GroupCount)
                throw Error("The launcher must not already have restricting SIDs", ERROR_ACCESS_DENIED);
            Restriction = NewRestriction();
            auto Admin = WellKnown(WinBuiltinAdministratorsSid), HyperV = WellKnown(WinBuiltinHyperVAdminsSid);
            auto Users = WellKnown(WinBuiltinUsersSid), World = WellKnown(WinWorldSid);
            SID_AND_ATTRIBUTES Disabled[]{{Admin.data(), SE_GROUP_USE_FOR_DENY_ONLY}, {HyperV.data(), SE_GROUP_USE_FOR_DENY_ONLY}};
            // Startup capability grants only the narrowly prepared SCM/driver
            // service rights. Private files, broker objects and volume ACLs
            // continue to require the unique per-decoder restriction.
            auto Startup=const_cast<BYTE*>(WinFspStartupRestriction().data());
            SID_AND_ATTRIBUTES Restricted[]{{Users.data(), 0}, {World.data(), 0}, {Restriction.data(), 0}, {Startup, 0}};
            if (!::CreateRestrictedToken(Source, DISABLE_MAX_PRIVILEGE, ARRAYSIZE(Disabled), Disabled,
                0, nullptr, ARRAYSIZE(Restricted), Restricted, &Value))
                throw Error("Cannot create confined decoder token", ::GetLastError());
            try
            {
                auto Protected = CopyWithSelfQuery(Value, Identity, Restriction.data());
                ::CloseHandle(Value); Value = Protected;
                Caller::ValidateDecoderToken(Value, Restriction.data());
            }
            catch (...) { ::CloseHandle(Value); Value = nullptr; throw; }
        }
        ~DecoderToken() { if (Value) ::CloseHandle(Value); }
        DecoderToken(DecoderToken const&) = delete;
        DecoderToken& operator=(DecoderToken const&) = delete;
        HANDLE Get() const noexcept { return Value; }
        PSID Capability() const noexcept { return const_cast<BYTE*>(Restriction.data()); }
        PSID UserIdentity() const noexcept { return const_cast<BYTE*>(IdentitySid.data()); }
    };
}
