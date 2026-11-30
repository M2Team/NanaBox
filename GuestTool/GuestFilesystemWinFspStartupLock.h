// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemNativeError.h"
#include <windows.h>
#include <aclapi.h>
#include <sddl.h>

namespace NanaBox::GuestFilesystemRpc
{
    // Shared by protected startup grants and maintenance removal. An ordinary
    // process cannot substitute a pre-created mutex: owner and the complete
    // DACL are checked before waiting. There is no local/unnamed fallback.
    class WinFspStartupPolicyLock
    {
        HANDLE Value=nullptr;bool Held=false;
        static bool Trusted(PSID sid)
        {
            if(!sid||!::IsValidSid(sid))return false;
            BYTE system[SECURITY_MAX_SID_SIZE]{},administrators[SECURITY_MAX_SID_SIZE]{};
            DWORD systemSize=sizeof(system),administratorSize=sizeof(administrators);
            if(!::CreateWellKnownSid(WinLocalSystemSid,nullptr,system,&systemSize)||
                !::CreateWellKnownSid(WinBuiltinAdministratorsSid,nullptr,administrators,&administratorSize))
                throw Error("Cannot validate startup policy owner",::GetLastError());
            return !!::EqualSid(sid,system)||!!::EqualSid(sid,administrators);
        }
    public:
        WinFspStartupPolicyLock()
        {
            struct Handle{HANDLE Value=nullptr;~Handle(){if(Value)::CloseHandle(Value);}} token;
            if(!::OpenThreadToken(::GetCurrentThread(),TOKEN_QUERY,TRUE,&token.Value))
            {if(::GetLastError()!=ERROR_NO_TOKEN||!::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY,&token.Value))throw Error("Cannot inspect startup maintenance identity",::GetLastError());}
            BYTE administrators[SECURITY_MAX_SID_SIZE]{};DWORD size=sizeof(administrators);BOOL administrator=FALSE;
            if(!::CreateWellKnownSid(WinBuiltinAdministratorsSid,nullptr,administrators,&size)||
                !::CheckTokenMembership(nullptr,administrators,&administrator)||!administrator||::IsTokenRestricted(token.Value))
                throw Error("Startup maintenance requires an unrestricted elevated administrator or SYSTEM",ERROR_ACCESS_DENIED);
            DWORD appContainer=0,returned=0;
            if(!::GetTokenInformation(token.Value,TokenIsAppContainer,&appContainer,sizeof(appContainer),&returned)||appContainer)
                throw Error("App containers cannot maintain startup policy",ERROR_ACCESS_DENIED);
            struct Local{void* Value=nullptr;~Local(){if(Value)::LocalFree(Value);}} descriptor,data;
            if(!::ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:BAG:BAD:P(A;;GA;;;SY)(A;;GA;;;BA)",SDDL_REVISION_1,
                reinterpret_cast<PSECURITY_DESCRIPTOR*>(&descriptor.Value),nullptr))throw Error("Cannot prepare startup policy mutex security",::GetLastError());
            SECURITY_ATTRIBUTES attributes{sizeof(attributes),descriptor.Value,FALSE};
            Handle candidate;candidate.Value=::CreateMutexW(&attributes,FALSE,L"Global\\NanaBox.GuestFilesystem.WinFspStartup.Policy.v1");
            if(!candidate.Value)throw Error("Cannot open startup policy mutex",::GetLastError());
            PSID owner=nullptr;PACL acl=nullptr;
            auto code=::GetSecurityInfo(candidate.Value,SE_KERNEL_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,
                &owner,nullptr,&acl,nullptr,reinterpret_cast<PSECURITY_DESCRIPTOR*>(&data.Value));
            if(code)throw Error("Cannot inspect startup policy mutex",code);
            if(!Trusted(owner)||!acl||!::IsValidAcl(acl)||acl->AceCount!=2)throw Error("Untrusted startup policy mutex",ERROR_ACCESS_DENIED);
            bool system=false,administratorsAllowed=false;
            for(DWORD index=0;index<acl->AceCount;++index)
            {
                void* raw=nullptr;if(!::GetAce(acl,index,&raw))throw Error("Cannot inspect startup mutex ACE",::GetLastError());
                auto header=static_cast<ACE_HEADER*>(raw);
                if(header->AceType!=ACCESS_ALLOWED_ACE_TYPE||header->AceFlags||header->AceSize<FIELD_OFFSET(ACCESS_ALLOWED_ACE,SidStart)+8)
                    throw Error("Unexpected startup mutex ACE",ERROR_ACCESS_DENIED);
                auto allowed=static_cast<ACCESS_ALLOWED_ACE*>(raw);auto sid=reinterpret_cast<PSID>(&allowed->SidStart);
                if(FIELD_OFFSET(ACCESS_ALLOWED_ACE,SidStart)+::GetSidLengthRequired(*::GetSidSubAuthorityCount(sid))>header->AceSize||!Trusted(sid)||
                    (allowed->Mask!=GENERIC_ALL&&allowed->Mask!=MUTEX_ALL_ACCESS))throw Error("Unexpected startup mutex trustee or access",ERROR_ACCESS_DENIED);
                if(::IsWellKnownSid(sid,WinLocalSystemSid))system=true;
                if(::IsWellKnownSid(sid,WinBuiltinAdministratorsSid))administratorsAllowed=true;
            }
            if(!system||!administratorsAllowed)throw Error("Incomplete startup mutex policy",ERROR_ACCESS_DENIED);
            auto wait=::WaitForSingleObject(candidate.Value,5000);
            if(wait==WAIT_TIMEOUT)throw Error("Startup policy maintenance is busy",ERROR_TIMEOUT);
            if(wait!=WAIT_OBJECT_0&&wait!=WAIT_ABANDONED)throw Error("Cannot acquire startup policy mutex",::GetLastError());
            Value=candidate.Value;candidate.Value=nullptr;Held=true;
        }
        ~WinFspStartupPolicyLock(){if(Held)::ReleaseMutex(Value);if(Value)::CloseHandle(Value);}
        WinFspStartupPolicyLock(WinFspStartupPolicyLock const&)=delete;
        WinFspStartupPolicyLock& operator=(WinFspStartupPolicyLock const&)=delete;
    };
}
