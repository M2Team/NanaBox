// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemRpcClient.h"
#include "GuestFilesystemWinFspCapability.h"
#include <rpcasync.h>
#include <vector>
#include <cstddef>
#pragma comment(lib, "advapi32.lib")

namespace NanaBox::GuestFilesystemRpc
{
    class Caller
    {
        struct Handle
        {
            HANDLE Value = nullptr;
            ~Handle() { if (Value) ::CloseHandle(Value); }
        } Process, Token;
        std::vector<BYTE> User;
        DWORD Pid = 0;
        static std::vector<BYTE> Information(HANDLE Token, TOKEN_INFORMATION_CLASS Kind)
        {
            DWORD Bytes = 0;
            ::GetTokenInformation(Token, Kind, nullptr, 0, &Bytes);
            if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || Bytes < sizeof(DWORD) || Bytes > 65536)
                throw Error("Cannot query RPC caller token", ERROR_ACCESS_DENIED);
            std::vector<BYTE> Result(Bytes);
            if (!::GetTokenInformation(Token, Kind, Result.data(), Bytes, &Bytes))
                throw Error("Cannot query RPC caller token", ERROR_ACCESS_DENIED);
            return Result;
        }
        static std::vector<BYTE> UserSid(HANDLE Token)
        {
            auto Data = Information(Token, TokenUser);
            if (Data.size() < sizeof(TOKEN_USER)) throw Error("Invalid RPC caller token", ERROR_ACCESS_DENIED);
            auto Sid = reinterpret_cast<TOKEN_USER*>(Data.data())->User.Sid;
            if (!::IsValidSid(Sid)) throw Error("Invalid RPC caller identity", ERROR_ACCESS_DENIED);
            auto Bytes = ::GetLengthSid(Sid); std::vector<BYTE> Result(Bytes);
            if (!::CopySid(Bytes, Result.data(), Sid)) throw Error("Cannot copy RPC caller identity", ERROR_ACCESS_DENIED);
            return Result;
        }
    public:
        // The PID is supplied by local RPC, never by a message field. Match
        // the RPC subject with the actual primary token before granting a socket.
        explicit Caller(RPC_BINDING_HANDLE Call = nullptr)
        {
            RPC_CALL_ATTRIBUTES_V2_W Attributes{};
            Attributes.Version = 2;
            Attributes.Flags = RPC_QUERY_CLIENT_PID | RPC_QUERY_IS_CLIENT_LOCAL;
            auto Status = ::RpcServerInqCallAttributesW(Call, &Attributes);
            auto Id = reinterpret_cast<ULONG_PTR>(Attributes.ClientPID);
            if (Status != RPC_S_OK || Attributes.IsClientLocal != rcclLocal ||
                Attributes.ProtocolSequence != RPC_PROTSEQ_LRPC || Attributes.NullSession ||
                Attributes.AuthenticationService != RPC_C_AUTHN_WINNT ||
                Attributes.AuthenticationLevel < RPC_C_AUTHN_LEVEL_PKT_INTEGRITY || !Id || Id > MAXDWORD)
                throw Error("Authenticated local RPC is required", ERROR_ACCESS_DENIED);
            Pid = static_cast<DWORD>(Id);
            Status = ::RpcImpersonateClient(Call);
            if (Status != RPC_S_OK) throw Error("Cannot authenticate RPC caller", Status);
            std::vector<BYTE> Subject;
            try
            {
                Handle Effective;
                if (!::OpenThreadToken(::GetCurrentThread(), TOKEN_QUERY, TRUE, &Effective.Value))
                    throw Error("Cannot query RPC subject", ERROR_ACCESS_DENIED);
                Subject = UserSid(Effective.Value);
            }
            catch (...) { ::RpcRevertToSelfEx(Call); throw; }
            Status = ::RpcRevertToSelfEx(Call);
            if (Status != RPC_S_OK) throw Error("Cannot restore RPC server context", Status);
            Process.Value = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, Pid);
            if (!Process.Value || ::WaitForSingleObject(Process.Value, 0) != WAIT_TIMEOUT ||
                !::OpenProcessToken(Process.Value, TOKEN_QUERY, &Token.Value))
                throw Error("Cannot pin RPC caller process", ERROR_ACCESS_DENIED);
            User = UserSid(Token.Value);
            if (!::EqualSid(User.data(), Subject.data()))
                throw Error("RPC subject and caller process differ", ERROR_ACCESS_DENIED);
        }
        Caller(Caller const&) = delete;
        Caller& operator=(Caller const&) = delete;
        DWORD ProcessId() const noexcept { return Pid; }
        HANDLE ProcessHandle() const noexcept { return Process.Value; }
        PSID UserIdentity() const noexcept { return const_cast<BYTE*>(User.data()); }
        bool IsUser(PSID Expected) const noexcept { return Expected && ::IsValidSid(Expected) && !!::EqualSid(UserIdentity(), Expected); }

        void RequireRestrictedDecoder(PSID AdditionalRestriction = nullptr) const
        {
            ValidateDecoderToken(Token.Value, AdditionalRestriction);
        }

        // Client-side startup only. The broker must use its retained capability
        // for the specific child, rather than trusting a capability discovered
        // in an arbitrary caller's token.
        static void ValidateDecoderClientToken(HANDLE DecoderToken)
        {
            auto Data = Information(DecoderToken, TokenRestrictedSids);
            auto Groups = reinterpret_cast<TOKEN_GROUPS const*>(Data.data());
            PSID Capability = nullptr;
            if (Data.size() >= sizeof(TOKEN_GROUPS) && Groups->GroupCount == 4 &&
                offsetof(TOKEN_GROUPS, Groups) + 4 * sizeof(SID_AND_ATTRIBUTES) <= Data.size())
            {
                for (DWORD Index = 0; Index < Groups->GroupCount; ++Index)
                {
                    auto Sid = Groups->Groups[Index].Sid;
                    if (!::IsWellKnownSid(Sid, WinBuiltinUsersSid) && !::IsWellKnownSid(Sid, WinWorldSid) &&
                        !IsWinFspStartupRestriction(Sid))
                    {
                        if (Capability) throw Error("Invalid decoder capability set", ERROR_ACCESS_DENIED);
                        Capability = Sid;
                    }
                }
            }
            if(!Capability)throw Error("A decoder-specific capability is required",ERROR_ACCESS_DENIED);
            ValidateDecoderToken(DecoderToken, Capability);
        }

        static void ValidateDecoderToken(HANDLE DecoderToken, PSID AdditionalRestriction = nullptr)
        {
            auto Identity = UserSid(DecoderToken);
            TOKEN_ELEVATION Elevation{}; DWORD Bytes = 0;
            if (!::GetTokenInformation(DecoderToken, TokenElevation, &Elevation, sizeof(Elevation), &Bytes) || Elevation.TokenIsElevated ||
                ::IsWellKnownSid(Identity.data(), WinLocalSystemSid) || ::IsWellKnownSid(Identity.data(), WinLocalServiceSid) ||
                ::IsWellKnownSid(Identity.data(), WinNetworkServiceSid))
                throw Error("An unelevated user decoder is required", ERROR_ACCESS_DENIED);
            if (AdditionalRestriction)
            {
                SID_IDENTIFIER_AUTHORITY CapabilityAuthority = SECURITY_NT_AUTHORITY;
                if (!::IsValidSid(AdditionalRestriction) || IsWinFspStartupRestriction(AdditionalRestriction) ||
                    std::memcmp(::GetSidIdentifierAuthority(AdditionalRestriction), &CapabilityAuthority, sizeof(CapabilityAuthority)) ||
                    *::GetSidSubAuthorityCount(AdditionalRestriction) != 9 ||
                    *::GetSidSubAuthority(AdditionalRestriction, 0) != SECURITY_BUILTIN_DOMAIN_RID)
                    throw Error("A decoder-specific derived capability group restriction is required", ERROR_ACCESS_DENIED);
            }
            auto Restricted = Information(DecoderToken, TokenRestrictedSids);
            auto Groups = reinterpret_cast<TOKEN_GROUPS const*>(Restricted.data());
            bool Users = false, World = false, Startup = false, Additional = false;
            if (Restricted.size() < sizeof(TOKEN_GROUPS) || Groups->GroupCount != (AdditionalRestriction ? 4UL : 3UL) ||
                offsetof(TOKEN_GROUPS, Groups) + Groups->GroupCount * sizeof(SID_AND_ATTRIBUTES) > Restricted.size())
                throw Error("The decoder token has the wrong restriction set", ERROR_ACCESS_DENIED);
            for (DWORD Index = 0; Index < Groups->GroupCount; ++Index)
            {
                auto Sid = Groups->Groups[Index].Sid;
                if (::IsWellKnownSid(Sid, WinBuiltinUsersSid) && !Users) Users = true;
                else if (::IsWellKnownSid(Sid, WinWorldSid) && !World) World = true;
                else if (IsWinFspStartupRestriction(Sid) && !Startup) Startup = true;
                else if (AdditionalRestriction && ::EqualSid(Sid, AdditionalRestriction) && !Additional) Additional = true;
                else throw Error("The decoder token contains an unexpected restriction", ERROR_ACCESS_DENIED);
            }
            if (!Users || !World || !Startup || (AdditionalRestriction && !Additional))
                throw Error("The decoder token is not confined", ERROR_ACCESS_DENIED);
            auto Membership = Information(DecoderToken, TokenGroups);
            auto Enabled = reinterpret_cast<TOKEN_GROUPS const*>(Membership.data());
            if (Membership.size() < sizeof(TOKEN_GROUPS) ||
                Enabled->GroupCount > (Membership.size() - offsetof(TOKEN_GROUPS, Groups)) / sizeof(SID_AND_ATTRIBUTES))
                throw Error("Invalid decoder groups", ERROR_ACCESS_DENIED);
            for (DWORD Index = 0; Index < Enabled->GroupCount; ++Index)
            {
                auto const& Group = Enabled->Groups[Index];
                if ((::IsWellKnownSid(Group.Sid, WinBuiltinAdministratorsSid) || ::IsWellKnownSid(Group.Sid, WinBuiltinHyperVAdminsSid)) &&
                    ((Group.Attributes & SE_GROUP_ENABLED) || !(Group.Attributes & SE_GROUP_USE_FOR_DENY_ONLY)))
                    throw Error("VM management groups must be deny-only in the decoder", ERROR_ACCESS_DENIED);
            }
            auto PrivilegeData = Information(DecoderToken, TokenPrivileges);
            auto Privileges = reinterpret_cast<TOKEN_PRIVILEGES const*>(PrivilegeData.data());
            LUID Traverse{};
            if (PrivilegeData.size() < offsetof(TOKEN_PRIVILEGES, Privileges) ||
                Privileges->PrivilegeCount > (PrivilegeData.size() - offsetof(TOKEN_PRIVILEGES, Privileges)) / sizeof(LUID_AND_ATTRIBUTES) ||
                !::LookupPrivilegeValueW(nullptr, L"SeChangeNotifyPrivilege", &Traverse))
                throw Error("Cannot validate decoder privileges", ERROR_ACCESS_DENIED);
            for (DWORD Index = 0; Index < Privileges->PrivilegeCount; ++Index)
            {
                auto const& Privilege = Privileges->Privileges[Index];
                if (Privilege.Luid.LowPart != Traverse.LowPart || Privilege.Luid.HighPart != Traverse.HighPart)
                    throw Error("Unnecessary decoder privileges must be removed", ERROR_ACCESS_DENIED);
            }
        }
    };
}
