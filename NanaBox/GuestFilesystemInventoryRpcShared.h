// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemInventoryRpc.h"
#include "NanaBox.GuestFilesystemInventory.h"
#include <winrt/base.h>
#include <bcrypt.h>
#include <rpcasync.h>
#include <algorithm>
#pragma comment(lib,"rpcrt4.lib")
#pragma comment(lib,"bcrypt.lib")
#pragma comment(lib,"advapi32.lib")

namespace NanaBox::GuestFilesystemInventoryRpc
{
    inline void CheckRpc(RPC_STATUS Status)
    {if(Status!=RPC_S_OK)winrt::throw_hresult(HRESULT_FROM_WIN32(Status));}
    inline std::wstring Endpoint(std::wstring const& Name)
    {
        if((Name!=L"NanaBox.Runtime"&&Name.rfind(L"NanaBox.Runtime.Test-",0)!=0)||Name.size()>128||
            !std::all_of(Name.begin(),Name.end(),[](wchar_t c){return(c>=L'A'&&c<=L'Z')||(c>=L'a'&&c<=L'z')||
                (c>=L'0'&&c<=L'9')||c==L'.'||c==L'-';}))throw winrt::hresult_invalid_argument();
        BYTE Hash[32]{};
        auto Status=::BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(Name.data())),
            static_cast<ULONG>(Name.size()*sizeof(wchar_t)),Hash,sizeof(Hash));
        if(Status<0)winrt::throw_hresult(HRESULT_FROM_NT(Status));
        constexpr wchar_t Hex[]=L"0123456789abcdef";std::wstring Result=L"NanaBox.GuestInventory.";
        for(unsigned i=0;i<16;++i){Result+=Hex[Hash[i]>>4];Result+=Hex[Hash[i]&15];}
        return Result;
    }
    inline std::uint64_t CreationTime(HANDLE Process)
    {
        FILETIME Created{},Exited{},Kernel{},User{};
        winrt::check_bool(::GetProcessTimes(Process,&Created,&Exited,&Kernel,&User));
        return(static_cast<std::uint64_t>(Created.dwHighDateTime)<<32)|Created.dwLowDateTime;
    }
}
