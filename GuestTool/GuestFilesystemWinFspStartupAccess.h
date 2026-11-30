// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemWinFspCapability.h"
#include "GuestFilesystemWinFspStartupLock.h"
#include <aclapi.h>
#include <winsvc.h>
#include <string>

namespace NanaBox::GuestFilesystemRpc
{
    // Called only by protected, elevated host setup with the pinned registered
    // WinFsp module. No caller-selected service name, SID, mask or executable.
    // Idempotent policy: no per-launch ACE accumulation or crash-time rollback.
    inline void EnsureWinFspStartupAccess(HMODULE pinnedWinFsp)
    {
        WinFspStartupPolicyLock policyLock;
        if(!pinnedWinFsp)throw Error("A pinned WinFsp module is required",ERROR_INVALID_HANDLE);
        using Identity=PWSTR(*)();
        auto identity=reinterpret_cast<Identity>(::GetProcAddress(pinnedWinFsp,"FspSxsIdent"));
        if(!identity)throw Error("WinFsp side-by-side identity is unavailable",ERROR_PROC_NOT_FOUND);
        auto suffix=identity();if(!suffix)throw Error("Invalid WinFsp driver identity",ERROR_INVALID_DATA);
        std::wstring service=L"WinFsp";
        if(*suffix)
        {
            service+=L'+';
            std::size_t length=0;
            for(;length<32&&suffix[length];++length)
            {
                auto c=suffix[length];
                if(!((c>=L'0'&&c<=L'9')||(c>=L'A'&&c<=L'Z')||(c>=L'a'&&c<=L'z')||c==L'_'||c==L'-'))
                    throw Error("Invalid WinFsp driver identity",ERROR_INVALID_DATA);
                service+=c;
            }
            if(length==32)throw Error("WinFsp driver identity exceeds its bound",ERROR_INVALID_DATA);
        }
        struct Service
        {
            SC_HANDLE Value=nullptr;
            ~Service(){if(Value)::CloseServiceHandle(Value);}
        } manager,driver;
        manager.Value=::OpenSCManagerW(nullptr,nullptr,SC_MANAGER_CONNECT|READ_CONTROL|WRITE_DAC);
        if(!manager.Value)throw Error("Cannot prepare restricted WinFsp SCM access",::GetLastError());
        driver.Value=::OpenServiceW(manager.Value,service.c_str(),SERVICE_QUERY_CONFIG|SERVICE_QUERY_STATUS|SERVICE_START|READ_CONTROL|WRITE_DAC);
        if(!driver.Value)throw Error("Cannot prepare restricted WinFsp driver access",::GetLastError());
        DWORD needed=0;
        ::QueryServiceConfigW(driver.Value,nullptr,0,&needed);
        if(::GetLastError()!=ERROR_INSUFFICIENT_BUFFER||needed<sizeof(QUERY_SERVICE_CONFIGW)||needed>65536)
            throw Error("Cannot validate WinFsp driver service",ERROR_INVALID_DATA);
        std::vector<BYTE> config(needed);
        if(!::QueryServiceConfigW(driver.Value,reinterpret_cast<QUERY_SERVICE_CONFIGW*>(config.data()),needed,&needed))
            throw Error("Cannot validate WinFsp driver service",::GetLastError());
        if(reinterpret_cast<QUERY_SERVICE_CONFIGW*>(config.data())->dwServiceType!=SERVICE_FILE_SYSTEM_DRIVER)
            throw Error("The WinFsp service is not a filesystem driver",ERROR_ACCESS_DENIED);
        auto grant=[](SC_HANDLE object,DWORD mask)
        {
            struct Local {void* Value=nullptr;~Local(){if(Value)::LocalFree(Value);}} descriptor,updated;
            PACL previous=nullptr;
            auto status=::GetSecurityInfo(object,SE_SERVICE,DACL_SECURITY_INFORMATION,nullptr,nullptr,&previous,nullptr,
                reinterpret_cast<PSECURITY_DESCRIPTOR*>(&descriptor.Value));
            if(status)throw Error("Cannot read WinFsp startup access policy",status);
            if(!previous||!::IsValidAcl(previous))throw Error("An explicit startup access policy is required",ERROR_ACCESS_DENIED);
            auto sid=const_cast<BYTE*>(WinFspStartupRestriction().data());DWORD existing=0;
            for(DWORD index=0;index<previous->AceCount;++index)
            {
                void* ace=nullptr;if(!::GetAce(previous,index,&ace))throw Error("Cannot inspect startup access policy",::GetLastError());
                auto header=static_cast<ACE_HEADER*>(ace);
                if(header->AceType!=ACCESS_ALLOWED_ACE_TYPE)continue;
                auto allowed=static_cast<ACCESS_ALLOWED_ACE*>(ace);
                if(::EqualSid(sid,&allowed->SidStart))
                {
                    if(allowed->Header.AceFlags||allowed->Mask&~mask)
                        throw Error("Unexpected rights on the WinFsp startup capability",ERROR_ACCESS_DENIED);
                    existing|=allowed->Mask;
                }
            }
            if((existing&mask)==mask)return;
            EXPLICIT_ACCESSW entry{};entry.grfAccessPermissions=mask;entry.grfAccessMode=GRANT_ACCESS;
            entry.grfInheritance=NO_INHERITANCE;entry.Trustee.TrusteeForm=TRUSTEE_IS_SID;
            entry.Trustee.TrusteeType=TRUSTEE_IS_UNKNOWN;entry.Trustee.ptstrName=reinterpret_cast<LPWSTR>(sid);
            status=::SetEntriesInAclW(1,&entry,previous,reinterpret_cast<PACL*>(&updated.Value));
            if(status)throw Error("Cannot prepare WinFsp startup capability ACL",status);
            status=::SetSecurityInfo(object,SE_SERVICE,DACL_SECURITY_INFORMATION,nullptr,nullptr,static_cast<PACL>(updated.Value),nullptr);
            if(status)throw Error("Cannot publish WinFsp startup capability ACL",status);
        };
        // No service enumeration, creation, configuration, stop or ACL rights
        // are delegated. The normal account access check still applies too.
        grant(manager.Value,SC_MANAGER_CONNECT);
        grant(driver.Value,SERVICE_QUERY_CONFIG|SERVICE_QUERY_STATUS|SERVICE_START);
    }
}
