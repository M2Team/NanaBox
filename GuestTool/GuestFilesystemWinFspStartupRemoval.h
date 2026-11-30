// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemWinFspCapability.h"
#include "GuestFilesystemWinFspStartupLock.h"
#include <aclapi.h>
#include <winsvc.h>
#include <cstring>
#include <string>
#include <vector>

namespace NanaBox::GuestFilesystemRpc::StartupRemoval
{
    struct Result {DWORD Removed=0,UnexpectedRetained=0;};
    inline bool OwnedServiceName(std::wstring const& name)
    {
        if(!::_wcsicmp(name.c_str(),L"WinFsp"))return true;
        if(name.size()<=7||name.size()>38||::_wcsnicmp(name.c_str(),L"WinFsp+",7))return false;
        for(auto ch:name.substr(7))if(!((ch>=L'0'&&ch<=L'9')||(ch>=L'A'&&ch<=L'Z')||
            (ch>=L'a'&&ch<=L'z')||ch==L'_'||ch==L'-'))return false;
        return true;
    }
    inline bool OurBasicAce(void* raw,ACCESS_ALLOWED_ACE*& allowed)
    {
        auto header=static_cast<ACE_HEADER*>(raw);allowed=nullptr;
        if(header->AceType!=ACCESS_ALLOWED_ACE_TYPE&&header->AceType!=ACCESS_DENIED_ACE_TYPE)return false;
        if(header->AceSize<FIELD_OFFSET(ACCESS_ALLOWED_ACE,SidStart)+8)
            throw Error("Invalid service startup ACE",ERROR_INVALID_ACL);
        allowed=static_cast<ACCESS_ALLOWED_ACE*>(raw);auto sid=reinterpret_cast<PSID>(&allowed->SidStart);
        auto count=*::GetSidSubAuthorityCount(sid);
        if(FIELD_OFFSET(ACCESS_ALLOWED_ACE,SidStart)+::GetSidLengthRequired(count)>header->AceSize||!::IsValidSid(sid))
            throw Error("Invalid service startup ACE SID",ERROR_INVALID_SID);
        return IsWinFspStartupRestriction(sid);
    }
    // Pure ACL delta, also usable by a metadata-only fixture. Preserve every
    // other ACE byte-for-byte, including unrelated changes made after install.
    inline std::vector<BYTE> Filter(PACL current,DWORD exactMask,Result& result)
    {
        if(!current||!::IsValidAcl(current))throw Error("An explicit valid service DACL is required",ERROR_INVALID_ACL);
        std::vector<BYTE> bytes(current->AclSize);auto next=reinterpret_cast<PACL>(bytes.data());
        if(!::InitializeAcl(next,static_cast<DWORD>(bytes.size()),current->AclRevision))throw Error("Cannot prepare startup ACL delta",::GetLastError());
        result={};
        for(DWORD index=0;index<current->AceCount;++index)
        {
            void* raw=nullptr;if(!::GetAce(current,index,&raw))throw Error("Cannot inspect startup ACL",::GetLastError());
            auto header=static_cast<ACE_HEADER*>(raw);ACCESS_ALLOWED_ACE* allowed=nullptr;
            if(OurBasicAce(raw,allowed))
            {
                if(header->AceType==ACCESS_ALLOWED_ACE_TYPE&&!header->AceFlags&&allowed->Mask==exactMask){++result.Removed;continue;}
                ++result.UnexpectedRetained;
            }
            if(!::AddAce(next,current->AclRevision,MAXDWORD,raw,header->AceSize))throw Error("Cannot retain startup ACL entry",::GetLastError());
        }
        return bytes;
    }
    struct Descriptor
    {
        PSECURITY_DESCRIPTOR Value=nullptr;PACL Acl=nullptr;
        explicit Descriptor(SC_HANDLE object)
        {
            auto code=::GetSecurityInfo(object,SE_SERVICE,DACL_SECURITY_INFORMATION,nullptr,nullptr,&Acl,nullptr,&Value);
            if(code)throw Error("Cannot inspect current startup policy",code);
            if(!Acl||!::IsValidAcl(Acl)){::LocalFree(Value);Value=nullptr;throw Error("Startup policy has no explicit valid ACL",ERROR_INVALID_ACL);}
        }
        ~Descriptor(){if(Value)::LocalFree(Value);}
        Descriptor(Descriptor const&)=delete;
    };
    inline bool Same(PACL left,PACL right)
    {
        if(left->AclRevision!=right->AclRevision||left->AceCount!=right->AceCount)return false;
        for(DWORD index=0;index<left->AceCount;++index)
        {
            void* a=nullptr;void* b=nullptr;
            if(!::GetAce(left,index,&a)||!::GetAce(right,index,&b))throw Error("Cannot compare startup ACL",::GetLastError());
            auto size=static_cast<ACE_HEADER*>(a)->AceSize;
            if(size!=static_cast<ACE_HEADER*>(b)->AceSize||std::memcmp(a,b,size))return false;
        }
        return true;
    }
    inline Result Remove(SC_HANDLE object,DWORD exactMask)
    {
        // This is a delta against a fresh policy, never restoration of a saved
        // installation-time DACL. Setup serializes its own grants/removals.
        for(unsigned attempt=0;attempt<3;++attempt)
        {
            Descriptor before(object);Result result;auto updated=Filter(before.Acl,exactMask,result);
            if(!result.Removed)return result;
            Descriptor current(object);if(!Same(before.Acl,current.Acl))continue;
            auto code=::SetSecurityInfo(object,SE_SERVICE,DACL_SECURITY_INFORMATION,nullptr,nullptr,reinterpret_cast<PACL>(updated.data()),nullptr);
            if(code)throw Error("Cannot remove owned startup capability ACE",code);
            Descriptor after(object);Result remaining;(void)Filter(after.Acl,exactMask,remaining);
            if(remaining.Removed)throw Error("The startup capability removal was not confirmed",ERROR_RETRY);
            return result;
        }
        throw Error("Startup policy changed during removal; retry protected setup",ERROR_RETRY);
    }
    struct Service
    {
        SC_HANDLE Value=nullptr;~Service(){if(Value)::CloseServiceHandle(Value);}
    };
    struct ServiceResult {std::wstring Name;DWORD Removed=0,UnexpectedRetained=0;};
    // Only protected elevated maintenance calls this after stopping all owned
    // mounts/session agents. It never stops, deletes or changes a driver. A
    // missing installed WinFsp DLL does not prevent stale ACE cleanup.
    inline std::vector<ServiceResult> RemoveInstalledAndHistorical()
    {
        WinFspStartupPolicyLock lock;
        Service manager;manager.Value=::OpenSCManagerW(nullptr,nullptr,SC_MANAGER_CONNECT|SC_MANAGER_ENUMERATE_SERVICE|READ_CONTROL|WRITE_DAC);
        if(!manager.Value)throw Error("Cannot open service manager for startup policy maintenance",::GetLastError());
        std::vector<std::wstring> names;DWORD resume=0;
        for(unsigned page=0;;++page)
        {
            if(page>=256)throw Error("Driver inventory exceeds its bound",ERROR_MORE_DATA);
            std::vector<BYTE> buffer(256*1024);DWORD needed=0,count=0;auto previous=resume;
            auto complete=::EnumServicesStatusExW(manager.Value,SC_ENUM_PROCESS_INFO,SERVICE_FILE_SYSTEM_DRIVER,SERVICE_STATE_ALL,
                buffer.data(),static_cast<DWORD>(buffer.size()),&needed,&count,&resume,nullptr);
            auto error=complete ? ERROR_SUCCESS : ::GetLastError();
            if(!complete&&error!=ERROR_MORE_DATA)throw Error("Cannot enumerate filesystem drivers",error);
            if(count>buffer.size()/sizeof(ENUM_SERVICE_STATUS_PROCESSW))throw Error("Invalid driver inventory",ERROR_INVALID_DATA);
            auto entries=reinterpret_cast<ENUM_SERVICE_STATUS_PROCESSW*>(buffer.data());
            for(DWORD index=0;index<count;++index)
            {
                if(entries[index].ServiceStatusProcess.dwServiceType!=SERVICE_FILE_SYSTEM_DRIVER)continue;
                auto name=std::wstring(entries[index].lpServiceName);if(OwnedServiceName(name))names.push_back(std::move(name));
                if(names.size()>1024)throw Error("WinFsp driver inventory exceeds its bound",ERROR_MORE_DATA);
            }
            if(complete)break;
            if(resume==previous)throw Error("Driver inventory did not progress",ERROR_MORE_DATA);
        }
        std::vector<ServiceResult> result;
        for(auto const& name:names)
        {
            Service driver;driver.Value=::OpenServiceW(manager.Value,name.c_str(),SERVICE_QUERY_CONFIG|READ_CONTROL|WRITE_DAC);
            if(!driver.Value)
            {auto code=::GetLastError();if(code==ERROR_SERVICE_DOES_NOT_EXIST)continue;throw Error("Cannot open historical WinFsp policy",code);}
            DWORD needed=0;::QueryServiceConfigW(driver.Value,nullptr,0,&needed);
            if(::GetLastError()!=ERROR_INSUFFICIENT_BUFFER||needed<sizeof(QUERY_SERVICE_CONFIGW)||needed>65536)throw Error("Invalid historical driver configuration",ERROR_INVALID_DATA);
            std::vector<BYTE> config(needed);
            if(!::QueryServiceConfigW(driver.Value,reinterpret_cast<QUERY_SERVICE_CONFIGW*>(config.data()),needed,&needed))throw Error("Cannot validate historical driver configuration",::GetLastError());
            if(reinterpret_cast<QUERY_SERVICE_CONFIGW*>(config.data())->dwServiceType!=SERVICE_FILE_SYSTEM_DRIVER)throw Error("Historical service is not a filesystem driver",ERROR_ACCESS_DENIED);
            auto changed=Remove(driver.Value,SERVICE_QUERY_CONFIG|SERVICE_QUERY_STATUS|SERVICE_START);
            result.push_back({name,changed.Removed,changed.UnexpectedRetained});
        }
        auto changed=Remove(manager.Value,SC_MANAGER_CONNECT);result.push_back({L"ServiceControlManager",changed.Removed,changed.UnexpectedRetained});
        return result;
    }
}
