// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "pch.h"
#include "GuestFilesystemMaintenanceRpcShared.h"
#include <mutex>
#include <optional>

namespace
{
    namespace Api=NanaBox::GuestFilesystemMaintenanceRpc;
    namespace Session=NanaBox::GuestFilesystemSession;
    namespace Hosted=NanaBox::GuestFilesystemHosted;
    namespace WinFsp=NanaBox::WinFsp;
    struct Target {std::function<void()> Repair;};
    std::mutex Gate;std::shared_ptr<Target> Active;
    RPC_STATUS RPC_ENTRY Authenticate(RPC_IF_HANDLE,void* binding)
    {
        RPC_CALL_ATTRIBUTES_V2_W attributes{};attributes.Version=2;attributes.Flags=RPC_QUERY_IS_CLIENT_LOCAL;
        auto code=::RpcServerInqCallAttributesW(binding,&attributes);
        return code==RPC_S_OK&&attributes.IsClientLocal==rcclLocal&&attributes.ProtocolSequence==RPC_PROTSEQ_LRPC&&
            !attributes.NullSession&&attributes.AuthenticationService==RPC_C_AUTHN_WINNT&&
            attributes.AuthenticationLevel>=RPC_C_AUTHN_LEVEL_PKT_PRIVACY?RPC_S_OK:RPC_S_ACCESS_DENIED;
    }
    struct Subject
    {
        winrt::handle Process,Primary,Effective;
        std::optional<WinFsp::GuestProfiles::PinnedExecutable> Image;
    };
    std::vector<BYTE> User(HANDLE token)
    {
        DWORD size=0;::GetTokenInformation(token,TokenUser,nullptr,0,&size);
        if(::GetLastError()!=ERROR_INSUFFICIENT_BUFFER||size<sizeof(TOKEN_USER)||size>65536)throw winrt::hresult_access_denied();
        std::vector<BYTE> result(size);winrt::check_bool(::GetTokenInformation(token,TokenUser,result.data(),size,&size));return result;
    }
    void Administrator(HANDLE token)
    {
        TOKEN_ELEVATION elevation{};DWORD appContainer=0,size=0;BOOL member=FALSE;
        BYTE administrators[SECURITY_MAX_SID_SIZE]{};DWORD length=sizeof(administrators);
        winrt::check_bool(::GetTokenInformation(token,TokenElevation,&elevation,sizeof(elevation),&size));
        winrt::check_bool(::GetTokenInformation(token,TokenIsAppContainer,&appContainer,sizeof(appContainer),&size));
        winrt::check_bool(::CreateWellKnownSid(WinBuiltinAdministratorsSid,nullptr,administrators,&length));
        winrt::check_bool(::CheckTokenMembership(token,administrators,&member));
        if(!member||!elevation.TokenIsElevated||appContainer||::IsTokenRestricted(token))throw winrt::hresult_access_denied();
    }
    Subject Caller(handle_t binding)
    {
        RPC_CALL_ATTRIBUTES_V2_W attributes{};attributes.Version=2;attributes.Flags=RPC_QUERY_IS_CLIENT_LOCAL|RPC_QUERY_CLIENT_PID;
        Api::Check(::RpcServerInqCallAttributesW(binding,&attributes));auto pid=reinterpret_cast<ULONG_PTR>(attributes.ClientPID);
        if(attributes.IsClientLocal!=rcclLocal||attributes.ProtocolSequence!=RPC_PROTSEQ_LRPC||!pid||pid>MAXDWORD)throw winrt::hresult_access_denied();
        Subject subject;subject.Process.attach(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,static_cast<DWORD>(pid)));winrt::check_bool(bool(subject.Process));
        winrt::check_bool(::OpenProcessToken(subject.Process.get(),TOKEN_QUERY|TOKEN_DUPLICATE,subject.Primary.put()));
        Api::Check(::RpcImpersonateClient(binding));
        struct Revert{~Revert(){if(::RpcRevertToSelf()!=RPC_S_OK)::TerminateProcess(::GetCurrentProcess(),ERROR_CANNOT_IMPERSONATE);}} revert;
        winrt::handle effective;winrt::check_bool(::OpenThreadToken(::GetCurrentThread(),TOKEN_QUERY|TOKEN_DUPLICATE,TRUE,effective.put()));
        SECURITY_IMPERSONATION_LEVEL level{};DWORD size=0;
        winrt::check_bool(::GetTokenInformation(effective.get(),TokenImpersonationLevel,&level,sizeof(level),&size));
        if(level<SecurityIdentification)throw winrt::hresult_access_denied();
        Administrator(effective.get());winrt::handle primaryIdentity;
        winrt::check_bool(::DuplicateTokenEx(subject.Primary.get(),TOKEN_QUERY,nullptr,SecurityIdentification,TokenImpersonation,primaryIdentity.put()));
        Administrator(primaryIdentity.get());auto effectiveUser=User(effective.get()),primaryUser=User(subject.Primary.get());
        TOKEN_STATISTICS first{},second{};DWORD effectiveSession=0,primarySession=0;
        winrt::check_bool(::GetTokenInformation(effective.get(),TokenStatistics,&first,sizeof(first),&size));
        winrt::check_bool(::GetTokenInformation(subject.Primary.get(),TokenStatistics,&second,sizeof(second),&size));
        winrt::check_bool(::GetTokenInformation(effective.get(),TokenSessionId,&effectiveSession,sizeof(effectiveSession),&size));
        winrt::check_bool(::GetTokenInformation(subject.Primary.get(),TokenSessionId,&primarySession,sizeof(primarySession),&size));
        if(!::EqualSid(reinterpret_cast<TOKEN_USER*>(effectiveUser.data())->User.Sid,reinterpret_cast<TOKEN_USER*>(primaryUser.data())->User.Sid)||
            first.AuthenticationId.HighPart!=second.AuthenticationId.HighPart||first.AuthenticationId.LowPart!=second.AuthenticationId.LowPart||
            effectiveSession!=primarySession||::WaitForSingleObject(subject.Process.get(),0)!=WAIT_TIMEOUT)throw winrt::hresult_access_denied();
        winrt::check_bool(::DuplicateTokenEx(effective.get(),TOKEN_QUERY,nullptr,SecurityIdentification,TokenImpersonation,subject.Effective.put()));
        // Retain OS identity first. Registry/image access must use SYSTEM after
        // reverting, rather than temporarily adopting the client for setup.
        return subject;
    }
    void PinCaller(Subject& subject)
    {
        auto installed=Api::InstalledHost();auto actual=Hosted::Image(subject.Process.get());
        subject.Image.emplace(WinFsp::GuestProfiles(nullptr,installed).PinExecutable());
        if(!Session::Equal(actual,subject.Image->Path())||::WaitForSingleObject(subject.Process.get(),0)!=WAIT_TIMEOUT)throw winrt::hresult_access_denied();
    }
}

namespace NanaBox::GuestFilesystemMaintenanceRpc
{
    struct Server::State
    {
        std::shared_ptr<Target> Handler;SECURITY_DESCRIPTOR Security{};std::vector<BYTE> Dacl,Owner,Group;
        bool Reserved=false,Registered=false;
        explicit State(std::function<void()> repair):Handler(std::make_shared<Target>(Target{std::move(repair)}))
        {
            Hosted::RequireSystem();DWORD session=0;winrt::check_bool(::ProcessIdToSessionId(::GetCurrentProcessId(),&session));if(session)throw winrt::hresult_access_denied();
            HANDLE thread=nullptr;if(::OpenThreadToken(::GetCurrentThread(),TOKEN_QUERY,TRUE,&thread)){::CloseHandle(thread);throw winrt::hresult_access_denied();}
            if(::GetLastError()!=ERROR_NO_TOKEN)winrt::throw_last_error();
            Hosted::Local relative;winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"O:SYG:SYD:P(A;;GA;;;SY)(A;;GA;;;BA)",SDDL_REVISION_1,reinterpret_cast<PSECURITY_DESCRIPTOR*>(&relative.Value),nullptr));
            DWORD securitySize=sizeof(Security),daclSize=0,saclSize=0,ownerSize=0,groupSize=0;
            ::MakeAbsoluteSD(relative.Value,&Security,&securitySize,nullptr,&daclSize,nullptr,&saclSize,nullptr,&ownerSize,nullptr,&groupSize);
            if(::GetLastError()!=ERROR_INSUFFICIENT_BUFFER||securitySize!=sizeof(Security)||saclSize||!daclSize||!ownerSize||!groupSize)throw winrt::hresult_access_denied();
            Dacl.resize(daclSize);Owner.resize(ownerSize);Group.resize(groupSize);
            winrt::check_bool(::MakeAbsoluteSD(relative.Value,&Security,&securitySize,reinterpret_cast<PACL>(Dacl.data()),&daclSize,nullptr,&saclSize,Owner.data(),&ownerSize,Group.data(),&groupSize));
            {std::lock_guard lock(Gate);if(Active)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));Active=Handler;Reserved=true;}
            try
            {
                Check(::RpcServerUseProtseqEpW(reinterpret_cast<RPC_WSTR>(const_cast<wchar_t*>(L"ncalrpc")),RPC_C_PROTSEQ_MAX_REQS_DEFAULT,
                    reinterpret_cast<RPC_WSTR>(const_cast<wchar_t*>(Endpoint)),&Security));
                Check(::RpcServerRegisterAuthInfoW(nullptr,RPC_C_AUTHN_WINNT,nullptr,nullptr));
                Check(::RpcServerRegisterIf3(NbgfmServer_NanaBoxGuestMaintenanceRpc_v1_0_s_ifspec,nullptr,nullptr,
                    RPC_IF_AUTOLISTEN|RPC_IF_ALLOW_LOCAL_ONLY|RPC_IF_ALLOW_SECURE_ONLY|RPC_IF_SEC_NO_CACHE,1,16384,Authenticate,&Security));Registered=true;
            }
            catch(...){std::lock_guard lock(Gate);Active.reset();Reserved=false;throw;}
        }
        ~State(){if(Registered)(void)::RpcServerUnregisterIf(NbgfmServer_NanaBoxGuestMaintenanceRpc_v1_0_s_ifspec,nullptr,TRUE);if(Reserved){std::lock_guard lock(Gate);Active.reset();}}
    };
    Server::Server(std::function<void()> repair):Value(std::make_unique<State>(std::move(repair))){}
    Server::~Server()=default;
}

extern "C" error_status_t NbgfmServer_Maintain(PRPC_ASYNC_STATE async,handle_t binding,unsigned long action,NBGFM_REPLY* reply)
{
    RPC_STATUS code=RPC_S_OK;if(reply)*reply={};
    try
    {
        if(!reply||(action!=1&&action!=2))throw winrt::hresult_invalid_argument();
        std::shared_ptr<Target> handler;{std::lock_guard lock(Gate);handler=Active;}if(!handler)Api::Check(RPC_S_SERVER_UNAVAILABLE);
        auto caller=Caller(binding);PinCaller(caller);
        auto result=NanaBox::MaintainGuestFilesystemHostSupport(static_cast<NanaBox::GuestFilesystemHostMaintenanceAction>(action),handler->Repair);
        reply->Version=1;reply->ServiceProcessId=::GetCurrentProcessId();reply->ServiceCreationTime=Api::Creation(::GetCurrentProcess());
        reply->Action=action;reply->Success=result.value("Success",false);reply->PendingProfiles=static_cast<ULONG>(result.value("Pending",nlohmann::json::array()).size());
        reply->InstalledFilesRetained=result.value("InstalledFilesRetained",true);reply->SignOutMayBeRequired=result.value("SignOutMayBeRequired",false);
        for(auto const& policy:result.value("Policies",nlohmann::json::array()))
        {reply->RemovedPolicyEntries+=policy.at("Removed").get<ULONG>();reply->UnexpectedPolicyEntries+=policy.at("UnexpectedRetained").get<ULONG>();}
        std::wstring message=reply->Success?L"Host support maintenance completed. Installed files were retained.":
            reply->UnexpectedPolicyEntries?L"Unexpected startup capability policies were retained. Resolve their ownership before retrying maintenance.":
            L"Maintenance is pending. Close guest file handles and retry; the protected journal and unknown profiles were retained.";
        std::copy_n(message.begin(),(std::min)(message.size(),std::size_t(512)),reply->Message);
    }
    catch(winrt::hresult_error const& error){auto value=static_cast<HRESULT>(error.code());code=HRESULT_FACILITY(value)==FACILITY_WIN32?HRESULT_CODE(value):RPC_S_CALL_FAILED;}
    catch(std::bad_alloc const&){code=RPC_S_OUT_OF_MEMORY;}catch(...){code=RPC_S_CALL_FAILED;}
    if(code!=RPC_S_OK&&reply)*reply={};(void)::RpcAsyncCompleteCall(async,&code);return RPC_S_OK;
}
