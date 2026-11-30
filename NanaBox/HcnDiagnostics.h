// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Windows.h>
#include <computenetwork.h>
#include <ShlObj.h>
#include <objbase.h>
#include <winrt/base.h>
#include <Mile.Json.h>
#include <optional>

namespace NanaBox::HcnDiagnostics
{
    struct ObservationStringTraits
    {
        using type=PWSTR;
        static void close(type value)noexcept{::CoTaskMemFree(value);}
        static constexpr type invalid()noexcept{return nullptr;}
    };
    using ObservationString=winrt::handle_type<ObservationStringTraits>;
    // Optional native exports are resolved from the OS directory. Loading this
    // module or querying capabilities does not create/change HCN resources.
    class Api
    {
        using Query=HRESULT(WINAPI*)(HCN_ENDPOINT,PCWSTR,PWSTR*,PWSTR*);
        using Open=HRESULT(WINAPI*)(REFGUID,HCN_ENDPOINT*,PWSTR*);
        using Close=HRESULT(WINAPI*)(HCN_ENDPOINT);
        using Enumerate=HRESULT(WINAPI*)(ULONG*,HCN_PORT_RANGE_ENTRY**);
        using FreeEntries=void(WINAPI*)(HCN_PORT_RANGE_ENTRY*);
        HMODULE Module=nullptr;
        Query Addresses=nullptr,Statistics=nullptr;
        Open OpenEndpoint=nullptr;Close CloseEndpoint=nullptr;
        Enumerate EnumeratePorts=nullptr;FreeEntries FreePorts=nullptr;
        template<typename T>T Import(char const* name)const{return reinterpret_cast<T>(::GetProcAddress(Module,name));}
        static void RequireAdministrator(){if(!::IsUserAnAdmin())throw winrt::hresult_access_denied();}
        static void Check(HRESULT status,ObservationString const& error)
        {
            if(FAILED(status))throw winrt::hresult_error(status,error?winrt::hstring(error.get()):winrt::hstring(L"The native HCN observation failed."));
        }
        static nlohmann::json Parse(ObservationString const& value)
        {
            if(!value)throw winrt::hresult_error(E_UNEXPECTED,L"HCN returned no observation document.");
            auto count=::wcsnlen_s(value.get(),4*1024*1024+1);
            if(count>4*1024*1024)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW));
            return nlohmann::json::parse(winrt::to_string(std::wstring_view(value.get(),count)));
        }
    public:
        Api()
        {
            Module=::LoadLibraryExW(L"computenetwork.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);winrt::check_pointer(Module);
            Addresses=Import<Query>("HcnQueryEndpointAddresses");Statistics=Import<Query>("HcnQueryEndpointStats");
            OpenEndpoint=Import<Open>("HcnOpenEndpoint");CloseEndpoint=Import<Close>("HcnCloseEndpoint");
            EnumeratePorts=Import<Enumerate>("HcnEnumerateGuestNetworkPortReservations");FreePorts=Import<FreeEntries>("HcnFreeGuestNetworkPortReservations");
        }
        ~Api(){if(Module)::FreeLibrary(Module);}
        Api(Api const&)=delete;Api& operator=(Api const&)=delete;
        nlohmann::json Capabilities()const
        {
            return {{"EndpointAddresses",Addresses&&OpenEndpoint&&CloseEndpoint},{"EndpointStatistics",Statistics&&OpenEndpoint&&CloseEndpoint},
                {"GuestPortReservationInventory",EnumeratePorts&&FreePorts},
                {"GuestNetworkNotificationExports",::GetProcAddress(Module,"HcnRegisterGuestNetworkServiceCallback")&&
                    ::GetProcAddress(Module,"HcnUnregisterGuestNetworkServiceCallback")}};
        }
        nlohmann::json Endpoint(winrt::guid const& id,bool statistics,nlohmann::json const& query=nlohmann::json::object())const
        {
            RequireAdministrator();if(id==winrt::guid{}||!query.is_object()||query.dump().size()>65536)throw winrt::hresult_invalid_argument();
            auto invoke=statistics?Statistics:Addresses;
            if(!invoke||!OpenEndpoint||!CloseEndpoint)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND),
                L"This Windows build does not export the selected HCN endpoint observation API.");
            HCN_ENDPOINT endpoint=nullptr;ObservationString error;
            Check(OpenEndpoint(id,&endpoint,error.put()),error);
            struct EndpointGuard{HCN_ENDPOINT Value;Close Release;~EndpointGuard(){if(Value)Release(Value);}} guard{endpoint,CloseEndpoint};
            if(!endpoint)throw winrt::hresult_error(E_UNEXPECTED);
            ObservationString result,observationError;auto encoded=winrt::to_hstring(query.dump());
            Check(invoke(endpoint,encoded.c_str(),result.put(),observationError.put()),observationError);return Parse(result);
        }
        nlohmann::json PortReservations(std::optional<winrt::guid> target={})const
        {
            RequireAdministrator();if(target&&*target==winrt::guid{})throw winrt::hresult_invalid_argument();
            if(!EnumeratePorts||!FreePorts)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND),
                L"This Windows build does not export guest port-reservation enumeration and its matching free API.");
            ULONG count=0;HCN_PORT_RANGE_ENTRY* entries=nullptr;auto status=EnumeratePorts(&count,&entries);
            struct EntriesGuard{HCN_PORT_RANGE_ENTRY* Value;FreeEntries Release;~EntriesGuard(){if(Value)Release(Value);}} guard{entries,FreePorts};
            winrt::check_hresult(status);if(count>65536||(count&&!entries))throw winrt::hresult_error(E_UNEXPECTED);
            auto result=nlohmann::json::array();
            for(ULONG i=0;i<count;++i)
            {
                auto const& item=entries[i];if(target&&winrt::guid(item.TargetPartitionId)!=*target)continue;
                result.push_back({{"OwningPartitionId",winrt::to_string(winrt::to_hstring(winrt::guid(item.OwningPartitionId)))},
                    {"TargetPartitionId",winrt::to_string(winrt::to_hstring(winrt::guid(item.TargetPartitionId)))},
                    {"Protocol",item.Protocol==HCN_PORT_PROTOCOL_TCP?"TCP":item.Protocol==HCN_PORT_PROTOCOL_UDP?"UDP":item.Protocol==HCN_PORT_PROTOCOL_BOTH?"TCP+UDP":"Unknown"},
                    {"NativeProtocol",static_cast<std::uint32_t>(item.Protocol)},{"Priority",item.Priority},
                    {"ReservationType",item.ReservationType},{"SharingFlags",item.SharingFlags},{"DeliveryMode",item.DeliveryMode},
                    {"StartingPort",item.StartingPort},{"EndingPort",item.EndingPort}});
            }
            // This free function releases enumeration memory, not reservations.
            // No HcnReleaseGuestNetworkServicePortReservationHandle is invoked.
            return {{"Items",std::move(result)},{"ReadOnly",true},{"ObservedCount",count},{"Filtered",target.has_value()}};
        }
    };
}
