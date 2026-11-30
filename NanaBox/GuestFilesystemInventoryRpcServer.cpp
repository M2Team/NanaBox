// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "GuestFilesystemInventoryRpcShared.h"
#include "RuntimeService.h"
#include <sddl.h>
#include <mutex>
#include <vector>

namespace
{
    using namespace NanaBox::GuestFilesystemInventoryRpc;
    struct Target {std::wstring Root,Name;};
    std::mutex Gate;std::shared_ptr<Target> Active;
    RPC_STATUS RPC_ENTRY Authenticate(RPC_IF_HANDLE,void* Binding)
    {
        RPC_CALL_ATTRIBUTES_V2_W Attributes{};Attributes.Version=2;Attributes.Flags=RPC_QUERY_IS_CLIENT_LOCAL;
        auto Code=::RpcServerInqCallAttributesW(Binding,&Attributes);
        return Code==RPC_S_OK&&Attributes.IsClientLocal==rcclLocal&&Attributes.ProtocolSequence==RPC_PROTSEQ_LRPC&&
            !Attributes.NullSession&&Attributes.AuthenticationService==RPC_C_AUTHN_WINNT&&
            Attributes.AuthenticationLevel>=RPC_C_AUTHN_LEVEL_PKT_PRIVACY?RPC_S_OK:RPC_S_ACCESS_DENIED;
    }
    winrt::handle CallerToken(handle_t Binding)
    {
        RPC_CALL_ATTRIBUTES_V2_W Attributes{};Attributes.Version=2;
        Attributes.Flags=RPC_QUERY_IS_CLIENT_LOCAL|RPC_QUERY_CLIENT_PID;
        CheckRpc(::RpcServerInqCallAttributesW(Binding,&Attributes));
        auto Pid=reinterpret_cast<ULONG_PTR>(Attributes.ClientPID);
        if(Attributes.IsClientLocal!=rcclLocal||Attributes.ProtocolSequence!=RPC_PROTSEQ_LRPC||!Pid||Pid>MAXDWORD)
            throw winrt::hresult_access_denied();
        winrt::handle Process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,static_cast<DWORD>(Pid)));
        winrt::check_bool(static_cast<bool>(Process));
        winrt::handle Primary;winrt::check_bool(::OpenProcessToken(Process.get(),TOKEN_QUERY,Primary.put()));
        CheckRpc(::RpcImpersonateClient(Binding));
        struct Revert
        {
            ~Revert(){if(::RpcRevertToSelf()!=RPC_S_OK)::TerminateProcess(::GetCurrentProcess(),ERROR_CANNOT_IMPERSONATE);}
        } RevertOwner;
        winrt::handle Token;winrt::check_bool(::OpenThreadToken(::GetCurrentThread(),TOKEN_QUERY,TRUE,Token.put()));
        SECURITY_IMPERSONATION_LEVEL Level{};DWORD Bytes=0;
        winrt::check_bool(::GetTokenInformation(Token.get(),TokenImpersonationLevel,&Level,sizeof(Level),&Bytes));
        if(Level<SecurityIdentification)throw winrt::hresult_access_denied();
        auto User=[](HANDLE Value)
        {
            DWORD Size=0;::GetTokenInformation(Value,TokenUser,nullptr,0,&Size);
            if(::GetLastError()!=ERROR_INSUFFICIENT_BUFFER||Size<sizeof(TOKEN_USER)||Size>65536)
                throw winrt::hresult_access_denied();
            std::vector<BYTE> Bytes(Size);winrt::check_bool(::GetTokenInformation(Value,TokenUser,Bytes.data(),Size,&Size));return Bytes;
        };
        auto Subject=User(Token.get()),Owner=User(Primary.get());
        if(!::EqualSid(reinterpret_cast<TOKEN_USER*>(Subject.data())->User.Sid,reinterpret_cast<TOKEN_USER*>(Owner.data())->User.Sid)||
            ::WaitForSingleObject(Process.get(),0)!=WAIT_TIMEOUT)throw winrt::hresult_access_denied();
        // Use the actual process token so RPC authentication cannot erase
        // restrictions or disguise the client's interactive session.
        return Primary;
    }
}

namespace NanaBox::GuestFilesystemInventoryRpc
{
    struct Server::State
    {
        std::shared_ptr<Target> Handler;
        SECURITY_DESCRIPTOR Security{};std::vector<BYTE> Dacl,Owner,Group;
        bool Reserved=false,Registered=false;
        State(std::wstring const& Root,std::wstring const& Name):Handler(std::make_shared<Target>(Target{Root,Name}))
        {
            auto Address=Endpoint(Name);
            winrt::handle Token;winrt::check_bool(::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY,Token.put()));
            alignas(TOKEN_USER) BYTE Storage[sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE]{};DWORD Size=0,Session=0;
            winrt::check_bool(::GetTokenInformation(Token.get(),TokenUser,Storage,sizeof(Storage),&Size));
            winrt::check_bool(::ProcessIdToSessionId(::GetCurrentProcessId(),&Session));
            if(Session||!::IsWellKnownSid(reinterpret_cast<TOKEN_USER*>(Storage)->User.Sid,WinLocalSystemSid))
                throw winrt::hresult_access_denied();
            HANDLE Thread=nullptr;
            if(::OpenThreadToken(::GetCurrentThread(),TOKEN_QUERY,TRUE,&Thread))
            {::CloseHandle(Thread);throw winrt::hresult_access_denied();}
            if(::GetLastError()!=ERROR_NO_TOKEN)winrt::throw_last_error();
            PSECURITY_DESCRIPTOR Relative=nullptr;
            winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"O:SYG:SYD:P(A;;GA;;;SY)(A;;GRGW;;;AU)",SDDL_REVISION_1,&Relative,nullptr));
            struct Local {void* Value;~Local(){::LocalFree(Value);}} RelativeOwner{Relative};
            DWORD SecuritySize=sizeof(Security),DaclSize=0,SaclSize=0,OwnerSize=0,GroupSize=0;
            ::MakeAbsoluteSD(Relative,&Security,&SecuritySize,nullptr,&DaclSize,nullptr,&SaclSize,nullptr,&OwnerSize,nullptr,&GroupSize);
            if(::GetLastError()!=ERROR_INSUFFICIENT_BUFFER||SecuritySize!=sizeof(Security)||SaclSize||!DaclSize||!OwnerSize||!GroupSize)
                winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_INVALID_SECURITY_DESCR));
            Dacl.resize(DaclSize);Owner.resize(OwnerSize);Group.resize(GroupSize);
            winrt::check_bool(::MakeAbsoluteSD(Relative,&Security,&SecuritySize,reinterpret_cast<PACL>(Dacl.data()),&DaclSize,
                nullptr,&SaclSize,Owner.data(),&OwnerSize,Group.data(),&GroupSize));
            {std::lock_guard Lock(Gate);if(Active)winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));Active=Handler;Reserved=true;}
            try
            {
                CheckRpc(::RpcServerUseProtseqEpW(reinterpret_cast<RPC_WSTR>(const_cast<wchar_t*>(L"ncalrpc")),
                    RPC_C_PROTSEQ_MAX_REQS_DEFAULT,reinterpret_cast<RPC_WSTR>(Address.data()),&Security));
                CheckRpc(::RpcServerRegisterAuthInfoW(nullptr,RPC_C_AUTHN_WINNT,nullptr,nullptr));
                CheckRpc(::RpcServerRegisterIf3(NbgfiServer_NanaBoxGuestInventoryRpc_v1_0_s_ifspec,nullptr,nullptr,
                    RPC_IF_AUTOLISTEN|RPC_IF_ALLOW_LOCAL_ONLY|RPC_IF_ALLOW_SECURE_ONLY|RPC_IF_SEC_NO_CACHE,4,16384,Authenticate,&Security));
                Registered=true;
            }
            catch(...){std::lock_guard Lock(Gate);Active.reset();Reserved=false;throw;}
        }
        ~State()
        {
            if(Registered)(void)::RpcServerUnregisterIf(NbgfiServer_NanaBoxGuestInventoryRpc_v1_0_s_ifspec,nullptr,TRUE);
            if(Reserved){std::lock_guard Lock(Gate);Active.reset();}
        }
    };
    Server::Server(std::wstring const& Root,std::wstring const& Name):Value(std::make_unique<State>(Root,Name)){}
    Server::~Server()=default;
}

extern "C" error_status_t NbgfiServer_EnumerateGuests(PRPC_ASYNC_STATE Async,handle_t Binding,unsigned long Offset,NBGFI_PAGE* Page)
{
    using namespace NanaBox::GuestFilesystemInventoryRpc;
    RPC_STATUS Code=RPC_S_OK;if(Page)*Page={};
    try
    {
        if(!Page)throw winrt::hresult_invalid_argument();
        std::shared_ptr<Target> Handler;{std::lock_guard Lock(Gate);Handler=Active;}
        if(!Handler)winrt::throw_hresult(HRESULT_FROM_WIN32(RPC_S_SERVER_UNAVAILABLE));
        auto Token=CallerToken(Binding);
        auto Result=NanaBox::ReadRuntimeGuestFilesystemInventory(Handler->Root,Handler->Name,Token.get(),Offset,[Async]()
        {
            auto Cancel=::RpcServerTestCancel(RpcAsyncGetCallHandle(Async));
            if(Cancel==RPC_S_OK)winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_CANCELLED));
            if(Cancel!=RPC_S_CALL_IN_PROGRESS)CheckRpc(Cancel);
        });
        auto const& Items=Result.at("Items");if(Items.size()>8)throw winrt::hresult_invalid_argument();
        Page->Version=1;Page->ServiceProcessId=::GetCurrentProcessId();Page->ServiceCreationTime=CreationTime(::GetCurrentProcess());
        Page->Count=static_cast<ULONG>(Items.size());Page->NextOffset=Result.at("NextOffset").get<ULONG>();Page->Complete=Result.at("Complete").get<bool>();
        for(ULONG i=0;i<Page->Count;++i)
        {
            auto const& Item=Items.at(i);auto const& Instance=Item.at("Instance");auto& Output=Page->Entries[i];
            Output.ManagedId=winrt::guid(Item.at("Id").get<std::string>());Output.RuntimeId=winrt::guid(Instance.at("RuntimeId").get<std::string>());
            Output.Generation=Instance.at("Generation").get<std::uint64_t>();Output.OwnerProcessId=Instance.at("ProcessId").get<ULONG>();
            Output.OwnerCreationTime=Instance.at("ProcessCreationTime").get<std::uint64_t>();
            Output.ApprovalRevision=Item.at("ApprovalRevision").get<std::uint64_t>();Output.ReadOnly=Item.at("ReadOnly").get<bool>();
            auto Alias=winrt::to_hstring(Item.at("Alias").get<std::string>());
            if(Alias.empty()||Alias.size()>200)throw winrt::hresult_invalid_argument();
            std::copy(Alias.begin(),Alias.end(),Output.Alias);
        }
    }
    catch(winrt::hresult_error const& Error)
    {auto Value=static_cast<HRESULT>(Error.code());Code=HRESULT_FACILITY(Value)==FACILITY_WIN32?HRESULT_CODE(Value):RPC_S_CALL_FAILED;}
    catch(std::bad_alloc const&){Code=RPC_S_OUT_OF_MEMORY;}
    catch(...){Code=RPC_S_CALL_FAILED;}
    if(Code!=RPC_S_OK&&Page)*Page={};
    (void)::RpcAsyncCompleteCall(Async,&Code);return RPC_S_OK;
}
