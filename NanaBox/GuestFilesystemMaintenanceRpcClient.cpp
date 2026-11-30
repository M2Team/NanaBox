// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "pch.h"
#include "GuestFilesystemMaintenanceRpcShared.h"
#include <ShlObj.h>

namespace
{
    namespace Api=NanaBox::GuestFilesystemMaintenanceRpc;
    namespace Hosted=NanaBox::GuestFilesystemHosted;
    struct Service{SC_HANDLE Value=nullptr;~Service(){if(Value)::CloseServiceHandle(Value);}};
    struct Binding{RPC_BINDING_HANDLE Value=nullptr;~Binding(){if(Value)::RpcBindingFree(&Value);}};
    SERVICE_STATUS_PROCESS Status(SC_HANDLE service)
    {
        SERVICE_STATUS_PROCESS result{};DWORD size=0;winrt::check_bool(::QueryServiceStatusEx(service,SC_STATUS_PROCESS_INFO,reinterpret_cast<BYTE*>(&result),sizeof(result),&size));
        if(result.dwCurrentState!=SERVICE_RUNNING||!result.dwProcessId)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_SERVICE_NOT_ACTIVE),L"Install and start the runtime service explicitly before maintaining host support.");
        return result;
    }
    __declspec(noinline) RPC_STATUS Start(PRPC_ASYNC_STATE async,RPC_BINDING_HANDLE binding,ULONG action,NBGFM_REPLY* reply)noexcept
    {
        RPC_STATUS code;
        RpcTryExcept{code=NbgfmClient_Maintain(async,binding,action,reply);}
        RpcExcept(RpcExceptionFilter(RpcExceptionCode())){code=RpcExceptionCode();}RpcEndExcept
        return code;
    }
    struct Call
    {
        RPC_ASYNC_STATE State{};winrt::handle Event;
        Call()
        {
            Api::Check(::RpcAsyncInitializeHandle(&State,sizeof(State)));Event.attach(::CreateEventW(nullptr,TRUE,FALSE,nullptr));winrt::check_bool(bool(Event));
            State.NotificationType=RpcNotificationTypeEvent;State.u.hEvent=Event.get();
        }
        RPC_STATUS Complete(RPC_STATUS started)
        {
            if(started!=RPC_S_OK)return started;
            bool expired=::WaitForSingleObject(Event.get(),60000)!=WAIT_OBJECT_0;
            if(expired)
            {
                // The transaction may already have changed protected state.
                // Cancellation is not rollback. Retain NDR storage until local
                // RPC completion, and never silently retry the mutation.
                (void)::RpcAsyncCancelCall(&State,TRUE);(void)::WaitForSingleObject(Event.get(),INFINITE);
            }
            RPC_STATUS reply=RPC_S_OK;auto code=::RpcAsyncCompleteCall(&State,&reply);
            return expired?RPC_S_CALL_CANCELLED:code==RPC_S_OK?reply:code;
        }
    };
}

nlohmann::json NanaBox::GuestFilesystemMaintenanceRpc::Request(GuestFilesystemHostMaintenanceAction action)
{
    if(!::IsUserAnAdmin()||(action!=GuestFilesystemHostMaintenanceAction::Repair&&action!=GuestFilesystemHostMaintenanceAction::Uninstall))throw winrt::hresult_access_denied();
    auto installed=InstalledHost();auto pin=WinFsp::GuestProfiles(nullptr,installed).PinExecutable();
    if(!GuestFilesystemSession::Equal(Hosted::Image(::GetCurrentProcess()),pin.Path()))
        throw winrt::hresult_access_denied(L"Invoke maintenance through the protected installed host component.");
    Service manager{::OpenSCManagerW(nullptr,nullptr,SC_MANAGER_CONNECT)};winrt::check_bool(manager.Value!=nullptr);
    Service service{::OpenServiceW(manager.Value,L"NanaBox.Runtime",SERVICE_QUERY_STATUS)};winrt::check_bool(service.Value!=nullptr);
    auto before=Status(service.Value);
    winrt::handle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,before.dwProcessId));winrt::check_bool(bool(process));
    auto servicePin=WinFsp::GuestProfiles(nullptr,Hosted::Image(process.get())).PinExecutable();auto created=Creation(process.get());
    winrt::handle token;winrt::check_bool(::OpenProcessToken(process.get(),TOKEN_QUERY,token.put()));
    alignas(TOKEN_USER) BYTE user[sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE]{};DWORD size=0,session=0;
    winrt::check_bool(::GetTokenInformation(token.get(),TokenUser,user,sizeof(user),&size));winrt::check_bool(::ProcessIdToSessionId(before.dwProcessId,&session));
    if(session||!::IsWellKnownSid(reinterpret_cast<TOKEN_USER*>(user)->User.Sid,WinLocalSystemSid))throw winrt::hresult_access_denied();
    Binding binding;RPC_WSTR text=nullptr;
    Check(::RpcStringBindingComposeW(nullptr,reinterpret_cast<RPC_WSTR>(const_cast<wchar_t*>(L"ncalrpc")),nullptr,
        reinterpret_cast<RPC_WSTR>(const_cast<wchar_t*>(Endpoint)),nullptr,&text));
    auto code=::RpcBindingFromStringBindingW(text,&binding.Value);::RpcStringFreeW(&text);Check(code);
    BYTE system[SECURITY_MAX_SID_SIZE]{};DWORD sidSize=sizeof(system);winrt::check_bool(::CreateWellKnownSid(WinLocalSystemSid,nullptr,system,&sidSize));
    RPC_SECURITY_QOS_V3_W security{};security.Version=RPC_C_SECURITY_QOS_VERSION_3;
    security.Capabilities=RPC_C_QOS_CAPABILITIES_MUTUAL_AUTH|RPC_C_QOS_CAPABILITIES_LOCAL_MA_HINT;
    security.IdentityTracking=RPC_C_QOS_IDENTITY_STATIC;security.ImpersonationType=RPC_C_IMP_LEVEL_IDENTIFY;security.Sid=system;
    Check(::RpcBindingSetAuthInfoExW(binding.Value,nullptr,RPC_C_AUTHN_LEVEL_PKT_PRIVACY,RPC_C_AUTHN_WINNT,nullptr,RPC_C_AUTHZ_NONE,reinterpret_cast<RPC_SECURITY_QOS*>(&security)));
    NBGFM_REPLY reply{};Call call;auto callCode=call.Complete(Start(&call.State,binding.Value,static_cast<ULONG>(action),&reply));
    if(callCode==RPC_S_UNKNOWN_IF||callCode==RPC_S_SERVER_UNAVAILABLE)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(callCode),L"The running runtime service does not offer host maintenance. Explicitly update or start it through runtime service management.");
    Check(callCode);
    auto after=Status(service.Value);
    if(reply.Version!=1||reply.Action!=static_cast<ULONG>(action)||reply.Success>1||reply.InstalledFilesRetained>1||reply.SignOutMayBeRequired>1||
        reply.ServiceProcessId!=before.dwProcessId||reply.ServiceCreationTime!=created||after.dwProcessId!=before.dwProcessId||
        ::WaitForSingleObject(process.get(),0)!=WAIT_TIMEOUT||reply.Message[512])throw winrt::hresult_access_denied();
    return {{"Version",1},{"Success",reply.Success!=0},{"Action",action==GuestFilesystemHostMaintenanceAction::Repair?"Repair":"Uninstall"},
        {"PendingProfiles",reply.PendingProfiles},{"RemovedPolicyEntries",reply.RemovedPolicyEntries},{"UnexpectedPolicyEntries",reply.UnexpectedPolicyEntries},
        {"InstalledFilesRetained",reply.InstalledFilesRetained!=0},{"SignOutMayBeRequired",reply.SignOutMayBeRequired!=0},
        {"Message",winrt::to_string(std::wstring_view(reply.Message,::wcsnlen_s(reply.Message,513)))},{"RuntimeServiceRemoved",false},{"GuestApprovalsChanged",false}};
}
