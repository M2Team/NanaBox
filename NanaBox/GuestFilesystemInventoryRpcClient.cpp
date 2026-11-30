// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "GuestFilesystemInventoryRpcShared.h"
#include "GuestFilesystemAccessSettings.h"
#include "GuestFilesystemInventoryCollection.h"
#include <chrono>
#include <cwchar>
#pragma comment(lib,"ole32.lib")

namespace
{
    using namespace NanaBox::GuestFilesystemInventoryRpc;
    struct ServiceHandle
    {
        SC_HANDLE Value=nullptr;
        ~ServiceHandle(){if(Value)::CloseServiceHandle(Value);}
    };
    struct BindingHandle
    {
        RPC_BINDING_HANDLE Value=nullptr;
        ~BindingHandle(){if(Value)::RpcBindingFree(&Value);}
    };
    __declspec(noinline) RPC_STATUS StartCall(PRPC_ASYNC_STATE Async,RPC_BINDING_HANDLE Binding,
        ULONG Offset,NBGFI_PAGE* Page)noexcept
    {
        RPC_STATUS Code;
        RpcTryExcept{Code=NbgfiClient_EnumerateGuests(Async,Binding,Offset,Page);}
        RpcExcept(RpcExceptionFilter(RpcExceptionCode())){Code=RpcExceptionCode();}
        RpcEndExcept
        return Code;
    }
    class PendingCall
    {
        winrt::handle Event;
    public:
        RPC_ASYNC_STATE State{};
        PendingCall()
        {
            CheckRpc(::RpcAsyncInitializeHandle(&State,sizeof(State)));
            Event.attach(::CreateEventW(nullptr,TRUE,FALSE,nullptr));winrt::check_bool(static_cast<bool>(Event));
            State.NotificationType=RpcNotificationTypeEvent;State.u.hEvent=Event.get();
        }
        RPC_STATUS Complete(RPC_STATUS Started)
        {
            if(Started!=RPC_S_OK)return Started;
            bool Expired=::WaitForSingleObject(Event.get(),10000)!=WAIT_OBJECT_0;
            if(Expired)
            {
                // ncalrpc ignores CALL_TIMEOUT. Cancel abortively and retain
                // the NDR buffers until RPC signals its local completion.
                (void)::RpcAsyncCancelCall(&State,TRUE);(void)::WaitForSingleObject(Event.get(),INFINITE);
            }
            RPC_STATUS Reply=RPC_S_OK;auto Code=::RpcAsyncCompleteCall(&State,&Reply);
            return Expired?RPC_S_CALL_CANCELLED:Code==RPC_S_OK?Reply:Code;
        }
    };
    SERVICE_STATUS_PROCESS Status(SC_HANDLE Service)
    {
        SERVICE_STATUS_PROCESS Result{};DWORD Bytes=0;
        winrt::check_bool(::QueryServiceStatusEx(Service,SC_STATUS_PROCESS_INFO,reinterpret_cast<BYTE*>(&Result),sizeof(Result),&Bytes));
        if(Result.dwCurrentState!=SERVICE_RUNNING||!Result.dwProcessId)winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_SERVICE_NOT_ACTIVE));
        return Result;
    }
    std::string GuidText(GUID const& Id)
    {
        wchar_t Text[39]{};
        if(!::StringFromGUID2(Id,Text,ARRAYSIZE(Text)))throw winrt::hresult_invalid_argument();
        return winrt::to_string(Text);
    }
}

nlohmann::json NanaBox::GuestFilesystemInventoryRpc::RequestAll(std::wstring const& ServiceName)
{
    auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
    return CollectGuestFilesystemInventory([&](std::uint32_t offset){return RequestPage(ServiceName,offset);},[&]()
    {
        if(std::chrono::steady_clock::now()>=deadline)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT),L"Guest file discovery exceeded its browse budget");
    });
}

nlohmann::json NanaBox::GuestFilesystemInventoryRpc::RequestPage(std::wstring const& ServiceName,std::uint32_t Offset)
{
    wchar_t const* Stage=L"Validate guest file discovery service";
    try
    {
    auto Address=Endpoint(ServiceName);
    Stage=L"Open guest file discovery service";
    ServiceHandle Manager{::OpenSCManagerW(nullptr,nullptr,SC_MANAGER_CONNECT)};winrt::check_bool(Manager.Value!=nullptr);
    ServiceHandle Service{::OpenServiceW(Manager.Value,ServiceName.c_str(),SERVICE_QUERY_STATUS)};winrt::check_bool(Service.Value!=nullptr);
    auto Before=Status(Service.Value);
    // Ordinary accounts need not have handles to a LocalSystem process.
    // Authenticate SYSTEM through RPC, then correlate its kernel-produced
    // reply identity with SCM before and after the call. Do not broaden the
    // service process DACL merely to make discovery possible.
    BindingHandle Binding;RPC_WSTR Text=nullptr;
    Stage=L"Create local guest file discovery binding";
    CheckRpc(::RpcStringBindingComposeW(nullptr,reinterpret_cast<RPC_WSTR>(const_cast<wchar_t*>(L"ncalrpc")),nullptr,
        reinterpret_cast<RPC_WSTR>(Address.data()),nullptr,&Text));
    auto Code=::RpcBindingFromStringBindingW(Text,&Binding.Value);::RpcStringFreeW(&Text);CheckRpc(Code);
    BYTE SystemSid[SECURITY_MAX_SID_SIZE]{};DWORD SidSize=sizeof(SystemSid);
    winrt::check_bool(::CreateWellKnownSid(WinLocalSystemSid,nullptr,SystemSid,&SidSize));
    RPC_SECURITY_QOS_V3_W Security{};Security.Version=RPC_C_SECURITY_QOS_VERSION_3;
    Security.Capabilities=RPC_C_QOS_CAPABILITIES_MUTUAL_AUTH|RPC_C_QOS_CAPABILITIES_LOCAL_MA_HINT;
    Security.IdentityTracking=RPC_C_QOS_IDENTITY_STATIC;Security.ImpersonationType=RPC_C_IMP_LEVEL_IDENTIFY;Security.Sid=SystemSid;
    Stage=L"Authenticate guest file discovery service";
    CheckRpc(::RpcBindingSetAuthInfoExW(Binding.Value,nullptr,RPC_C_AUTHN_LEVEL_PKT_PRIVACY,RPC_C_AUTHN_WINNT,nullptr,
        RPC_C_AUTHZ_NONE,reinterpret_cast<RPC_SECURITY_QOS*>(&Security)));
    Stage=L"Enumerate authorized running guests";
    NBGFI_PAGE Page{};PendingCall Call;CheckRpc(Call.Complete(StartCall(&Call.State,Binding.Value,Offset,&Page)));
    Stage=L"Validate guest file discovery reply";
    if(Page.Version!=1||Page.Count>8||Page.Complete>1||Page.ServiceProcessId!=Before.dwProcessId||
        !Page.ServiceCreationTime||Page.Count>UINT32_MAX-Offset||Page.NextOffset!=Offset+Page.Count||
        (!Page.Complete&&Page.Count!=8))throw winrt::hresult_access_denied();
    nlohmann::json Items=nlohmann::json::array();
    constexpr GUID Parent{0xa42e7cda,0xd03f,0x480c,{0x9c,0xc2,0xa4,0xde,0x20,0xab,0xb8,0x78}};
    constexpr GUID Any{0xffffffff,0xffff,0xffff,{0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff}};
    for(ULONG i=0;i<Page.Count;++i)
    {
        auto const& Entry=Page.Entries[i];
        if(::IsEqualGUID(Entry.ManagedId,GUID{})||::IsEqualGUID(Entry.RuntimeId,GUID{})||
            ::IsEqualGUID(Entry.RuntimeId,Parent)||::IsEqualGUID(Entry.RuntimeId,Any)||!Entry.Generation||
            !Entry.OwnerProcessId||!Entry.OwnerCreationTime||!Entry.ApprovalRevision||Entry.ReadOnly>1||Entry.Alias[200])
            throw winrt::hresult_access_denied();
        auto Alias=winrt::to_string(std::wstring_view(Entry.Alias,std::wcslen(Entry.Alias)));
        NanaBox::GuestFilesystemAccessConfiguration Access;Access.Alias=Alias;NanaBox::ValidateGuestFilesystemAccess(Access);
        if(Alias.empty())throw winrt::hresult_access_denied();
        Items.push_back({{"Id",GuidText(Entry.ManagedId)},{"Alias",Alias},{"ReadOnly",Entry.ReadOnly!=0},
            {"ApprovalRevision",Entry.ApprovalRevision},{"Instance",{{"RuntimeId",GuidText(Entry.RuntimeId)},
                {"Generation",Entry.Generation},{"ProcessId",Entry.OwnerProcessId},{"ProcessCreationTime",Entry.OwnerCreationTime}}}});
    }
    Stage=L"Confirm guest file discovery service instance";
    auto After=Status(Service.Value);
    if(After.dwProcessId!=Before.dwProcessId)
        winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_RETRY));
    return {{"Version",1},{"Success",true},{"Items",std::move(Items)},{"NextOffset",Page.NextOffset},{"Complete",Page.Complete!=0},
        {"ServiceInstance",{{"ProcessId",Page.ServiceProcessId},{"ProcessCreationTime",Page.ServiceCreationTime}}}};
    }
    catch(winrt::hresult_error const& Error){throw winrt::hresult_error(Error.code(),Stage);}
}
