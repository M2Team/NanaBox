// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "NativeCheckpointRequest.h"
#include <Windows.h>
#include <ShlObj.h>
#include <aclapi.h>
#include <sddl.h>
#include <winrt/base.h>
#include <Mile.Json.h>
#include <optional>
#include <vector>

namespace NanaBox::HostCpuGroups
{
    enum class Property : std::uint32_t { Capacity=0x00010000,SchedulingPriority=0x00020000,IdleLogicalProcessorReserve=0x00030000 };
    inline nlohmann::json CreateSettings(std::string const& requested,std::vector<std::uint32_t> const& processors)
    {
        auto id=CanonicalNativeCheckpointId(requested);if(processors.empty()||processors.size()>65536)throw winrt::hresult_invalid_argument();
        std::set<std::uint32_t> unique;for(auto index:processors)if(index>65535||!unique.emplace(index).second)throw winrt::hresult_invalid_argument();
        return {{"PropertyType","CpuGroup"},{"Settings",{{"Operation","CreateGroup"},{"OperationDetails",{{"GroupId",id},
            {"LogicalProcessorCount",processors.size()},{"LogicalProcessors",processors}}}}}};
    }
    inline nlohmann::json DeleteSettings(std::string const& requested)
    {return {{"PropertyType","CpuGroup"},{"Settings",{{"Operation","DeleteGroup"},{"OperationDetails",{{"GroupId",CanonicalNativeCheckpointId(requested)}}}}}};}
    inline nlohmann::json PropertySettings(std::string const& requested,Property property,std::uint32_t value)
    {
        if(property!=Property::Capacity&&property!=Property::SchedulingPriority&&property!=Property::IdleLogicalProcessorReserve)throw winrt::hresult_invalid_argument();
        if(property==Property::Capacity&&value>65536)throw winrt::hresult_invalid_argument();
        return {{"PropertyType","CpuGroup"},{"Settings",{{"Operation","SetProperty"},{"OperationDetails",{{"GroupId",CanonicalNativeCheckpointId(requested)},
            {"PropertyCode",static_cast<std::uint32_t>(property)},{"PropertyValue",value}}}}}};
    }
    inline void RequireAdministrator()
    {
        if(!::IsUserAnAdmin())throw winrt::hresult_access_denied();winrt::handle token;
        if(!::OpenThreadToken(::GetCurrentThread(),TOKEN_QUERY,TRUE,token.put()))
        {if(::GetLastError()!=ERROR_NO_TOKEN||!::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY,token.put()))winrt::throw_last_error();}
        DWORD container=0,size=0;winrt::check_bool(::GetTokenInformation(token.get(),TokenIsAppContainer,&container,sizeof(container),&size));
        if(container||::IsTokenRestricted(token.get()))throw winrt::hresult_access_denied();
    }
    class PolicyLock
    {
        winrt::handle Mutex;bool Held=false;
        static bool Trusted(PSID sid){return sid&&(::IsWellKnownSid(sid,WinLocalSystemSid)||::IsWellKnownSid(sid,WinBuiltinAdministratorsSid));}
    public:
        PolicyLock()
        {
            RequireAdministrator();PSECURITY_DESCRIPTOR descriptor=nullptr;
            winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:BAG:BAD:P(A;;GA;;;SY)(A;;GA;;;BA)",SDDL_REVISION_1,&descriptor,nullptr));
            struct Local{PSECURITY_DESCRIPTOR Value;~Local(){::LocalFree(Value);}} owner{descriptor};SECURITY_ATTRIBUTES attributes{sizeof(attributes),descriptor,FALSE};
            Mutex.attach(::CreateMutexW(&attributes,FALSE,L"Global\\NanaBox.HostCompute.CpuGroups.Policy.v1"));winrt::check_bool(bool(Mutex));
            PSID sid=nullptr;PACL acl=nullptr;PSECURITY_DESCRIPTOR actual=nullptr;
            winrt::check_win32(::GetSecurityInfo(Mutex.get(),SE_KERNEL_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,&sid,nullptr,&acl,nullptr,&actual));
            Local actualOwner{actual};if(!Trusted(sid)||!acl||!::IsValidAcl(acl)||acl->AceCount!=2)throw winrt::hresult_access_denied();bool system=false,admin=false;
            for(DWORD index=0;index<acl->AceCount;++index)
            {
                void* raw=nullptr;winrt::check_bool(::GetAce(acl,index,&raw));auto header=static_cast<ACE_HEADER*>(raw);
                if(header->AceFlags||header->AceType!=ACCESS_ALLOWED_ACE_TYPE)throw winrt::hresult_access_denied();auto allowed=static_cast<ACCESS_ALLOWED_ACE*>(raw);
                if(!Trusted(&allowed->SidStart)||(allowed->Mask!=GENERIC_ALL&&allowed->Mask!=MUTEX_ALL_ACCESS))throw winrt::hresult_access_denied();
                system=system||::IsWellKnownSid(&allowed->SidStart,WinLocalSystemSid);admin=admin||::IsWellKnownSid(&allowed->SidStart,WinBuiltinAdministratorsSid);
            }
            if(!system||!admin)throw winrt::hresult_access_denied();auto wait=::WaitForSingleObject(Mutex.get(),5000);
            if(wait==WAIT_TIMEOUT)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
            if(wait!=WAIT_OBJECT_0&&wait!=WAIT_ABANDONED)winrt::throw_last_error();Held=true;
        }
        ~PolicyLock(){if(Held)::ReleaseMutex(Mutex.get());}PolicyLock(PolicyLock const&)=delete;PolicyLock& operator=(PolicyLock const&)=delete;
    };
    class Api
    {
        using Query=HRESULT(WINAPI*)(PCWSTR,PWSTR*);using Modify=HRESULT(WINAPI*)(PCWSTR,PWSTR*);
        HMODULE Module=nullptr;Query Get=nullptr;Modify Change=nullptr;
        struct Document
        {
            PWSTR Value=nullptr;~Document(){::LocalFree(Value);}PWSTR* put(){return &Value;}PWSTR get()const{return Value;}
            explicit operator bool()const{return Value!=nullptr;}Document()=default;Document(Document const&)=delete;
        };
        static nlohmann::json Parse(Document const& text)
        {
            if(!text)throw winrt::hresult_error(E_UNEXPECTED);auto length=::wcsnlen_s(text.get(),4*1024*1024+1);
            if(length>4*1024*1024)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW));
            return nlohmann::json::parse(winrt::to_string(std::wstring_view(text.get(),length)));
        }
        nlohmann::json QueryGroups()const
        {
            if(!Get)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND),L"This Windows build does not export HCS service property queries.");
            Document text;winrt::check_hresult(Get(L"{\"PropertyTypes\":[\"CpuGroup\"]}",text.put()));auto result=Parse(text);
            auto const& properties=result.at("Properties");if(!properties.is_array()||properties.size()!=1)throw winrt::hresult_error(E_UNEXPECTED);
            auto rows=properties.at(0).value("CpuGroups",nlohmann::json::array());if(!rows.is_array()||rows.size()>4096)throw winrt::hresult_error(E_UNEXPECTED);
            std::set<std::string> ids;
            for(auto& group:rows)
            {
                auto id=CanonicalNativeCheckpointId(group.at("GroupId").get<std::string>());if(!ids.emplace(id).second)throw winrt::hresult_error(E_UNEXPECTED);group["GroupId"]=id;
                auto const& affinity=group.at("Affinity");auto const& processors=affinity.at("LogicalProcessors");
                if(!processors.is_array()||processors.size()>65536||affinity.at("LogicalProcessorCount").get<std::uint64_t>()!=processors.size())throw winrt::hresult_error(E_UNEXPECTED);
                std::set<std::uint32_t> seen;for(auto const& item:processors)
                {auto index=item.get<std::uint64_t>();if(!item.is_number_integer()||(!item.is_number_unsigned()&&item.get<std::int64_t>()<0)||index>65535||!seen.emplace(static_cast<std::uint32_t>(index)).second)throw winrt::hresult_error(E_UNEXPECTED);}
                auto const& values=group.at("GroupProperties");if(!values.is_array()||values.size()>256)throw winrt::hresult_error(E_UNEXPECTED);
            }
            return rows;
        }
        static std::optional<nlohmann::json> Find(nlohmann::json const& rows,std::string const& id)
        {for(auto const& row:rows)if(row.at("GroupId").get<std::string>()==id)return row;return {};}
        nlohmann::json Apply(nlohmann::json const& settings,std::optional<nlohmann::json> const& expected)
        {
            PolicyLock guard;if(!Change)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND),L"This Windows build does not export HCS service modification.");
            auto id=settings.at("Settings").at("OperationDetails").at("GroupId").get<std::string>();auto current=Find(QueryGroups(),id);
            if(current!=expected)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The host CPU group changed. Refresh before applying the operation.");
            auto encoded=winrt::to_hstring(settings.dump());Document error;auto status=Change(encoded.c_str(),error.put());
            if(FAILED(status))throw winrt::hresult_error(status,L"HCS rejected the CPU group modification. Refresh host state before retrying.");
            nlohmann::json result={{"MutationAccepted",true},{"ReadbackVerified",false},{"GroupId",id}};
            // This synchronous OS API has no cancellable operation handle. An
            // accepted modification is never retried because readback failed.
            try
            {
                auto observed=Find(QueryGroups(),id);result["Group"]=observed?*observed:nlohmann::json(nullptr);
                auto operation=settings.at("Settings").at("Operation").get<std::string>();auto const& details=settings.at("Settings").at("OperationDetails");
                bool verified=operation=="DeleteGroup"&&!observed;
                if(operation=="CreateGroup"&&observed)
                {
                    std::set<std::uint32_t> requested,actual;
                    for(auto const& value:details.at("LogicalProcessors"))requested.emplace(value.get<std::uint32_t>());
                    for(auto const& value:observed->at("Affinity").at("LogicalProcessors"))actual.emplace(value.get<std::uint32_t>());
                    verified=requested==actual;
                }
                if(operation=="SetProperty"&&observed)for(auto const& property:observed->at("GroupProperties"))
                    if(property.at("PropertyCode")==details.at("PropertyCode")&&property.at("PropertyValue")==details.at("PropertyValue"))verified=true;
                result["ReadbackVerified"]=verified;
            }
            catch(...){result["ReadbackCode"]=static_cast<std::int32_t>(winrt::to_hresult());}return result;
        }
    public:
        Api()
        {
            Module=::LoadLibraryExW(L"computecore.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);winrt::check_pointer(Module);
            Get=reinterpret_cast<Query>(::GetProcAddress(Module,"HcsGetServiceProperties"));Change=reinterpret_cast<Modify>(::GetProcAddress(Module,"HcsModifyServiceSettings"));
        }
        ~Api(){if(Module)::FreeLibrary(Module);}Api(Api const&)=delete;Api& operator=(Api const&)=delete;
        nlohmann::json Capabilities()const{return {{"QueryExport",Get!=nullptr},{"ModifyExport",Change!=nullptr},{"HostSupportRequiresQuery",true},{"CancellableNativeOperation",false}};}
        nlohmann::json List()const{RequireAdministrator();return QueryGroups();}
        nlohmann::json Topology()const
        {
            RequireAdministrator();if(!Get)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND));
            Document text;winrt::check_hresult(Get(L"{\"PropertyTypes\":[\"ProcessorTopology\"]}",text.put()));auto result=Parse(text);
            auto const& properties=result.at("Properties");if(!properties.is_array()||properties.size()!=1)throw winrt::hresult_error(E_UNEXPECTED);
            auto topology=properties.at(0);auto const& processors=topology.at("LogicalProcessors");
            if(!processors.is_array()||processors.size()>65536||topology.at("LogicalProcessorCount").get<std::uint64_t>()!=processors.size())throw winrt::hresult_error(E_UNEXPECTED);
            std::set<std::uint32_t> unique;for(auto const& processor:processors)
            {
                auto const& index=processor.at("LpIndex");
                if(!index.is_number_integer()||(!index.is_number_unsigned()&&index.get<std::int64_t>()<0)||index.get<std::uint64_t>()>65535||!unique.emplace(index.get<std::uint32_t>()).second)
                    throw winrt::hresult_error(E_UNEXPECTED);
            }
            return topology;
        }
        nlohmann::json Create(std::string const& id,std::vector<std::uint32_t> const& processors)
        {
            auto settings=CreateSettings(id,processors);std::set<std::uint32_t> present;
            auto topology=Topology();for(auto const& processor:topology.at("LogicalProcessors"))present.emplace(processor.at("LpIndex").get<std::uint32_t>());
            for(auto index:processors)if(!present.count(index))throw winrt::hresult_invalid_argument(L"Select logical processors present in the current host topology.");
            return Apply(settings,{});
        }
        nlohmann::json Delete(std::string const& id,nlohmann::json const& expected){return Apply(DeleteSettings(id),expected);}
        nlohmann::json SetProperty(std::string const& id,Property property,std::uint32_t value,nlohmann::json const& expected)
        {return Apply(PropertySettings(id,property,value),expected);}
    };
}
