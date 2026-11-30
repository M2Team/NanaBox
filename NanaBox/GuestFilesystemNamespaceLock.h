// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "../GuestTool/GuestFilesystemSessionSupport.h"
#include <ShlObj.h>

namespace NanaBox
{
    namespace NamespaceLockSession=GuestFilesystemSession;
    struct GuestFilesystemNamespaceLock
    {
    private:
        GuestFilesystemHosted::Handle Value;bool Held=false;
    public:
        GuestFilesystemNamespaceLock()
        {
            if(!::IsUserAnAdmin())throw winrt::hresult_access_denied();
            GuestFilesystemHosted::Local descriptor;winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"O:BAG:BAD:P(A;;GA;;;SY)(A;;GA;;;BA)",SDDL_REVISION_1,reinterpret_cast<PSECURITY_DESCRIPTOR*>(&descriptor.Value),nullptr));
            SECURITY_ATTRIBUTES attributes{sizeof(attributes),descriptor.Value,FALSE};
            Value.Value=::CreateMutexW(&attributes,FALSE,L"Global\\NanaBox.GuestFilesystem.Namespace.Registry");winrt::check_pointer(Value.Value);
            GuestFilesystemHosted::Local data;PSID owner=nullptr;PACL acl=nullptr;
            auto code=::GetSecurityInfo(Value.Value,SE_KERNEL_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,&owner,nullptr,&acl,nullptr,
                reinterpret_cast<PSECURITY_DESCRIPTOR*>(&data.Value));
            if(code||!owner||!NamespaceLockSession::TrustedSid(owner)||!acl)throw winrt::hresult_access_denied();
            for(DWORD i=0;i<acl->AceCount;++i)
            {
                void* raw=nullptr;winrt::check_bool(::GetAce(acl,i,&raw));auto header=static_cast<ACE_HEADER*>(raw);
                if(header->AceType==ACCESS_DENIED_ACE_TYPE)continue;
                if(header->AceType!=ACCESS_ALLOWED_ACE_TYPE||!NamespaceLockSession::TrustedSid(&static_cast<ACCESS_ALLOWED_ACE*>(raw)->SidStart))throw winrt::hresult_access_denied();
            }
            auto wait=::WaitForSingleObject(Value.Value,30000);if(wait==WAIT_TIMEOUT)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
            if(wait!=WAIT_OBJECT_0&&wait!=WAIT_ABANDONED)winrt::throw_last_error();Held=true;
        }
        ~GuestFilesystemNamespaceLock(){if(Held)::ReleaseMutex(Value.Value);}
    };
}
