// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "GuestFilesystemRpcServer.h"
#include <sddl.h>
#include <mutex>
#include <algorithm>
#pragma comment(lib, "rpcrt4.lib")

namespace
{
    using namespace NanaBox::GuestFilesystemRpc;
    std::mutex ActiveMutex;
    std::shared_ptr<Manager> Active;

    std::shared_ptr<Manager> Current()
    {
        std::lock_guard Lock(ActiveMutex);
        if (!Active) throw Error("Filesystem RPC server is unavailable", RPC_S_SERVER_UNAVAILABLE);
        return Active;
    }
    RPC_STATUS Failure() noexcept
    {
        try { throw; }
        catch (Error const& Value) { return Value.Code ? Value.Code : RPC_S_CALL_FAILED; }
        catch (std::bad_alloc const&) { return RPC_S_OUT_OF_MEMORY; }
        catch (...) { return RPC_S_CALL_FAILED; }
    }
    RPC_STATUS RPC_ENTRY Authenticate(RPC_IF_HANDLE, void* Context)
    {
        RPC_CALL_ATTRIBUTES_V2_W Attributes{};
        Attributes.Version = 2; Attributes.Flags = RPC_QUERY_IS_CLIENT_LOCAL;
        auto Result = ::RpcServerInqCallAttributesW(Context, &Attributes);
        if (Result != RPC_S_OK || Attributes.IsClientLocal != rcclLocal || Attributes.ProtocolSequence != RPC_PROTSEQ_LRPC ||
            Attributes.NullSession || Attributes.AuthenticationService != RPC_C_AUTHN_WINNT ||
            Attributes.AuthenticationLevel < RPC_C_AUTHN_LEVEL_PKT_INTEGRITY)
            return RPC_S_ACCESS_DENIED;
        return RPC_S_OK;
    }
    void Check(RPC_STATUS Status, char const* Operation)
    { if (Status != RPC_S_OK) throw Error(Operation, Status); }
    std::wstring SidText(PSID Sid)
    {
        LPWSTR Text = nullptr;
        if (!::ConvertSidToStringSidW(Sid, &Text)) throw Error("Cannot encode RPC endpoint identity", ::GetLastError());
        struct Local { void* Value; ~Local() { ::LocalFree(Value); } } Owner{Text};
        return Text;
    }
    std::vector<BYTE> TokenInformation(HANDLE Token, TOKEN_INFORMATION_CLASS Kind)
    {
        DWORD Size = 0;
        ::GetTokenInformation(Token, Kind, nullptr, 0, &Size);
        if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || Size < sizeof(DWORD) || Size > 65536)
            throw Error("Cannot inspect RPC endpoint creator", ERROR_ACCESS_DENIED);
        std::vector<BYTE> Data(Size);
        if (!::GetTokenInformation(Token, Kind, Data.data(), Size, &Size))
            throw Error("Cannot inspect RPC endpoint creator", ::GetLastError());
        return Data;
    }
}

namespace NanaBox::GuestFilesystemRpc
{
    struct Server::State
    {
        std::shared_ptr<Manager> Handler;
        SECURITY_DESCRIPTOR Security{};
        std::vector<BYTE> Dacl, Owner, Group;
        bool Reserved = false, Registered = false;

        State(std::wstring const& Endpoint, DecoderToken const& Decoder, std::shared_ptr<Manager> Target) : Handler(std::move(Target))
        {
            if (!Handler || Endpoint.empty() || Endpoint.size() > 64 ||
                !std::all_of(Endpoint.begin(), Endpoint.end(), [](wchar_t Character)
                { return (Character >= L'A' && Character <= L'Z') || (Character >= L'a' && Character <= L'z') ||
                    (Character >= L'0' && Character <= L'9') || Character == L'.' || Character == L'_' || Character == L'-'; }))
                throw Error("Invalid dedicated filesystem RPC endpoint", RPC_S_INVALID_ARG);
            HANDLE Effective = nullptr;
            if (::OpenThreadToken(::GetCurrentThread(), TOKEN_QUERY, TRUE, &Effective))
            { ::CloseHandle(Effective); throw Error("RPC server setup must not impersonate a caller", ERROR_ACCESS_DENIED); }
            if (::GetLastError() != ERROR_NO_TOKEN) throw Error("Cannot inspect RPC server setup context", ERROR_ACCESS_DENIED);
            HANDLE Token = nullptr;
            if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &Token))
                throw Error("Cannot identify RPC endpoint creator", ::GetLastError());
            struct Handle { HANDLE Value; ~Handle() { ::CloseHandle(Value); } } TokenOwner{Token};
            auto User = TokenInformation(Token, TokenUser), PrimaryGroup = TokenInformation(Token, TokenPrimaryGroup);
            if (User.size() < sizeof(TOKEN_USER) || PrimaryGroup.size() < sizeof(TOKEN_PRIMARY_GROUP))
                throw Error("Invalid RPC endpoint creator", ERROR_ACCESS_DENIED);
            auto Sddl = std::wstring(L"O:") + SidText(reinterpret_cast<TOKEN_USER*>(User.data())->User.Sid) +
                L"G:" + SidText(reinterpret_cast<TOKEN_PRIMARY_GROUP*>(PrimaryGroup.data())->PrimaryGroup) +
                L"D:P(A;;GA;;;SY)(A;;GA;;;" + SidText(Decoder.UserIdentity()) + L")(A;;GA;;;" + SidText(Decoder.Capability()) + L")";
            PSECURITY_DESCRIPTOR Relative = nullptr;
            if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl.c_str(), SDDL_REVISION_1, &Relative, nullptr))
                throw Error("Cannot create restricted RPC endpoint security", ::GetLastError());
            struct Local { void* Value; ~Local() { ::LocalFree(Value); } } RelativeOwner{Relative};
            DWORD SecuritySize = sizeof(Security), DaclSize = 0, SaclSize = 0, OwnerSize = 0, GroupSize = 0;
            ::MakeAbsoluteSD(Relative, &Security, &SecuritySize, nullptr, &DaclSize, nullptr, &SaclSize, nullptr, &OwnerSize, nullptr, &GroupSize);
            if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || SecuritySize != sizeof(Security) || SaclSize || !DaclSize || !OwnerSize || !GroupSize)
                throw Error("Cannot size RPC endpoint security", ERROR_INVALID_SECURITY_DESCR);
            Dacl.resize(DaclSize); Owner.resize(OwnerSize); Group.resize(GroupSize);
            if (!::MakeAbsoluteSD(Relative, &Security, &SecuritySize, reinterpret_cast<PACL>(Dacl.data()), &DaclSize,
                nullptr, &SaclSize, Owner.data(), &OwnerSize, Group.data(), &GroupSize) || !::IsValidSecurityDescriptor(&Security))
                throw Error("Cannot materialize RPC endpoint security", ::GetLastError());
            {
                std::lock_guard Lock(ActiveMutex);
                if (Active) throw Error("This helper already hosts a filesystem RPC manager", ERROR_ALREADY_EXISTS);
                Active = Handler; Reserved = true;
            }
            try
            {
                wchar_t Protocol[] = L"ncalrpc";
                Check(::RpcServerUseProtseqEpW(reinterpret_cast<RPC_WSTR>(Protocol), RPC_C_PROTSEQ_MAX_REQS_DEFAULT,
                    reinterpret_cast<RPC_WSTR>(const_cast<wchar_t*>(Endpoint.c_str())), &Security), "Cannot create local filesystem RPC endpoint");
                Check(::RpcServerRegisterAuthInfoW(nullptr, RPC_C_AUTHN_WINNT, nullptr, nullptr), "Cannot register filesystem RPC authentication");
                Check(::RpcServerRegisterIf3(NbgfsServer_NanaBoxGuestFilesystemRpc_v1_0_s_ifspec, nullptr, nullptr,
                    RPC_IF_AUTOLISTEN | RPC_IF_ALLOW_LOCAL_ONLY | RPC_IF_ALLOW_SECURE_ONLY | RPC_IF_SEC_NO_CACHE,
                    16, 65536, Authenticate, &Security), "Cannot register authenticated filesystem RPC manager");
                Registered = true;
            }
            catch (...) { std::lock_guard Lock(ActiveMutex); Active.reset(); Reserved = false; throw; }
        }
        ~State()
        {
            // Unregister this interface only, never stop the process's other RPC
            // interfaces. Keep security/handler memory until dispatch has drained.
            if (Registered) (void)::RpcServerUnregisterIf(NbgfsServer_NanaBoxGuestFilesystemRpc_v1_0_s_ifspec, nullptr, TRUE);
            if (Reserved) { std::lock_guard Lock(ActiveMutex); Active.reset(); }
        }
    };
    Server::Server(std::wstring const& Endpoint, DecoderToken const& Decoder, std::shared_ptr<Manager> Handler) :
        Value(std::make_unique<State>(Endpoint, Decoder, std::move(Handler))) {}
    Server::~Server() = default;
}

extern "C" error_status_t NbgfsServer_Query(PRPC_ASYNC_STATE Async, handle_t Binding, NBGFS_STATUS* Status)
{
    RPC_STATUS Result = RPC_S_OK;
    if (Status) *Status = {};
    try
    {
        if (!Status) throw NanaBox::GuestFilesystemRpc::Error("Missing status output", RPC_S_INVALID_ARG);
        auto Handler = Current(); NanaBox::GuestFilesystemRpc::Caller Identity(Binding);
        *Status = Handler->Query(Identity);
        if (Status->Ready > 1 || Status->ReadOnly > 1 || Status->Alias[200] != 0)
            throw NanaBox::GuestFilesystemRpc::Error("Invalid manager status", RPC_S_CALL_FAILED);
    }
    catch (...) { Result = Failure(); if (Status) *Status = {}; }
    (void)::RpcAsyncCompleteCall(Async, &Result); return RPC_S_OK;
}
extern "C" error_status_t NbgfsServer_Acquire(PRPC_ASYNC_STATE Async, handle_t Binding,
    NBGFS_EXPECTED_INSTANCE const* Expected, NBGFS_SOCKET_TICKET* Ticket)
{
    RPC_STATUS Result = RPC_S_OK; std::shared_ptr<NanaBox::GuestFilesystemRpc::Manager> Handler;
    if (Ticket) *Ticket = {};
    GUID Lease{};
    try
    {
        if (!Expected || !Ticket || !Expected->Generation || !Expected->OwnerProcessId || !Expected->OwnerCreationTime ||
            ::IsEqualGUID(Expected->RuntimeId, GUID{})) throw NanaBox::GuestFilesystemRpc::Error("Incomplete runtime instance", RPC_S_INVALID_ARG);
        Handler = Current(); NanaBox::GuestFilesystemRpc::Caller Identity(Binding);
        *Ticket = Handler->Acquire(Identity, *Expected); Lease = Ticket->LeaseId;
        if (Ticket->Size != NanaBox::SocketTransfer::TicketSize || ::IsEqualGUID(Lease, GUID{}))
            throw NanaBox::GuestFilesystemRpc::Error("Invalid manager socket ticket", RPC_S_CALL_FAILED);
    }
    catch (...) { Result = Failure(); if (Ticket) *Ticket = {}; }
    auto Completed = ::RpcAsyncCompleteCall(Async, &Result);
    if (Handler && !::IsEqualGUID(Lease, GUID{}) && (Result != RPC_S_OK || Completed != RPC_S_OK)) Handler->Abandon(Lease);
    return RPC_S_OK;
}
extern "C" error_status_t NbgfsServer_Release(PRPC_ASYNC_STATE Async, handle_t Binding, GUID const* LeaseId)
{
    RPC_STATUS Result = RPC_S_OK;
    try
    {
        if (!LeaseId || ::IsEqualGUID(*LeaseId, GUID{})) throw NanaBox::GuestFilesystemRpc::Error("Missing lease identity", RPC_S_INVALID_ARG);
        auto Handler = Current(); NanaBox::GuestFilesystemRpc::Caller Identity(Binding); Handler->Release(Identity, *LeaseId);
    }
    catch (...) { Result = Failure(); }
    (void)::RpcAsyncCompleteCall(Async, &Result); return RPC_S_OK;
}
