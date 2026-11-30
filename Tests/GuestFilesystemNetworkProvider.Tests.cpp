// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <npapi.h>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    unsigned Checks=0,Failures=0;
    struct Module
    {
        HMODULE Value=nullptr;
        ~Module(){if(Value)::FreeLibrary(Value);}
    };
    void Check(bool value,char const* label)
    {
        ++Checks;
        if(!value){++Failures;std::cerr<<"FAIL: "<<label<<'\n';}
    }
    template<class T>T Proc(HMODULE module,char const* name)
    {
        auto value=::GetProcAddress(module,name);
        if(!value)throw std::runtime_error(std::string("Missing export: ")+name);
        return reinterpret_cast<T>(value);
    }
    bool InRange(void const* pointer,BYTE const* begin,size_t size,size_t bytes)
    {
        auto p=reinterpret_cast<std::uintptr_t>(pointer),b=reinterpret_cast<std::uintptr_t>(begin);
        return p>=b&&p-b<=size&&bytes<=size-(p-b);
    }
    void Run(wchar_t const* path)
    {
        Module loaded{::LoadLibraryW(path)};HMODULE module=loaded.Value;
        if(!module)throw std::runtime_error("Provider DLL failed to load");
        using GetCaps=DWORD(APIENTRY*)(DWORD);
        using Open=DWORD(APIENTRY*)(DWORD,DWORD,DWORD,LPNETRESOURCEW,LPHANDLE);
        using Enum=DWORD(APIENTRY*)(HANDLE,LPDWORD,LPVOID,LPDWORD);
        using Close=DWORD(APIENTRY*)(HANDLE);
        using Info=DWORD(APIENTRY*)(LPNETRESOURCEW,LPVOID,LPDWORD,LPWSTR*);
        using Parent=DWORD(APIENTRY*)(LPNETRESOURCEW,LPVOID,LPDWORD);
        using Add3=DWORD(APIENTRY*)(HWND,LPNETRESOURCEW,LPWSTR,LPWSTR,DWORD);
        using Add=DWORD(APIENTRY*)(LPNETRESOURCEW,LPWSTR,LPWSTR);
        using Cancel=DWORD(APIENTRY*)(LPWSTR,BOOL);
        auto caps=Proc<GetCaps>(module,"NPGetCaps");
        auto open=Proc<Open>(module,"NPOpenEnum");
        auto enumerate=Proc<Enum>(module,"NPEnumResource");
        auto close=Proc<Close>(module,"NPCloseEnum");
        auto info=Proc<Info>(module,"NPGetResourceInformation");
        auto parent=Proc<Parent>(module,"NPGetResourceParent");
        auto add3=Proc<Add3>(module,"NPAddConnection3");
        auto add=Proc<Add>(module,"NPAddConnection");
        auto cancel=Proc<Cancel>(module,"NPCancelConnection");

        Check(caps(WNNC_SPEC_VERSION)==WNNC_SPEC_VERSION51,"NPGetCaps reports version 5.1");
        Check((caps(WNNC_NET_TYPE)&0xffffu)==0&&(caps(WNNC_NET_TYPE)&0xffff0000u)!=0,
            "NPGetCaps returns the explicitly compiled development type");
        Check((caps(WNNC_ENUMERATION)&(WNNC_ENUM_GLOBAL|WNNC_ENUM_CONTEXT))==
            (WNNC_ENUM_GLOBAL|WNNC_ENUM_CONTEXT),"enumeration capabilities are exposed");
        Check(caps(0xffffffffu)==0,"unknown capability index returns zero");

        Check(open(RESOURCE_GLOBALNET,RESOURCETYPE_DISK,RESOURCEUSAGE_CONTAINER,nullptr,nullptr)==WN_BAD_POINTER,
            "open rejects a null handle output");
        HANDLE invalid=reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(0x5a5a));
        Check(open(0xffffffffu,RESOURCETYPE_DISK,RESOURCEUSAGE_CONTAINER,nullptr,&invalid)==WN_NOT_SUPPORTED&&invalid==nullptr,
            "open clears handle and rejects an unsupported scope");
        Check(open(RESOURCE_GLOBALNET,0xffffffffu,RESOURCEUSAGE_CONTAINER,nullptr,&invalid)==WN_BAD_VALUE&&invalid==nullptr,
            "open rejects unsupported resource type");

        NETRESOURCEW unknown{};unknown.dwType=RESOURCETYPE_DISK;unknown.lpRemoteName=const_cast<LPWSTR>(L"\\\\unknown-server\\share");
        Check(open(RESOURCE_GLOBALNET,RESOURCETYPE_DISK,RESOURCEUSAGE_CONTAINER,&unknown,&invalid)==WN_BAD_NETNAME&&invalid==nullptr,
            "unknown server is rejected before runtime inventory lookup");
        DWORD bytes=0;LPWSTR system=nullptr;
        Check(info(&unknown,nullptr,&bytes,&system)==WN_BAD_NETNAME&&system==nullptr,
            "resource information rejects unknown server before inventory lookup");
        Check(parent(&unknown,nullptr,&bytes)==WN_BAD_NETNAME,
            "resource parent rejects unknown server before inventory lookup");
        Check(add3(nullptr,&unknown,nullptr,nullptr,0)==WN_BAD_NETNAME,
            "connection rejects unknown server before inventory lookup");
        Check(add(&unknown,nullptr,nullptr)==WN_BAD_NETNAME,
            "legacy connection entry rejects unknown server before inventory lookup");
        Check(cancel(unknown.lpRemoteName,FALSE)==WN_BAD_NETNAME,
            "cancel rejects unknown server before inventory lookup");

        NETRESOURCEW owned{};owned.dwType=RESOURCETYPE_DISK;owned.lpRemoteName=const_cast<LPWSTR>(L"\\\\vm$\\Synthetic");
        Check(add3(nullptr,&owned,const_cast<LPWSTR>(L"secret"),nullptr,0)==WN_NOT_SUPPORTED,
            "alternate credentials are rejected before inventory lookup");
        Check(add3(nullptr,&owned,nullptr,nullptr,CONNECT_DEFERRED)==WN_NOT_SUPPORTED,
            "deferred connection is rejected before inventory lookup");
        owned.lpLocalName=const_cast<LPWSTR>(L"Z:");
        Check(add3(nullptr,&owned,nullptr,nullptr,0)==WN_NOT_SUPPORTED,
            "explicit local drive redirection is rejected before inventory lookup");
        owned.lpLocalName=nullptr;owned.dwType=RESOURCETYPE_PRINT;
        Check(add3(nullptr,&owned,nullptr,nullptr,0)==WN_BAD_DEV_TYPE,
            "unsupported connection resource type is rejected before inventory lookup");

        HANDLE handle=nullptr;
        auto status=open(RESOURCE_GLOBALNET,RESOURCETYPE_DISK,RESOURCEUSAGE_CONTAINER,nullptr,&handle);
        Check(status==WN_SUCCESS&&handle!=nullptr,"root open creates a synthetic enumeration handle without service lookup");
        if(status!=WN_SUCCESS||!handle)return;
        DWORD count=1,small=1;
        Check(enumerate(handle,&count,nullptr,&small)==WN_MORE_DATA&&count==0&&small>=sizeof(NETRESOURCEW),
            "enumeration reports required buffer size without consuming its entry");
        std::vector<BYTE> buffer(small);
        count=1;auto available=static_cast<DWORD>(buffer.size());
        status=enumerate(handle,&count,buffer.data(),&available);
        Check(status==WN_SUCCESS&&count==1,"enumeration writes one server container");
        if(status==WN_SUCCESS&&count==1)
        {
            auto resource=reinterpret_cast<NETRESOURCEW*>(buffer.data());
            Check(resource->dwScope==RESOURCE_GLOBALNET&&resource->dwType==RESOURCETYPE_DISK&&
                resource->dwDisplayType==RESOURCEDISPLAYTYPE_SERVER&&
                (resource->dwUsage&RESOURCEUSAGE_CONTAINER),"server resource metadata is consistent");
            Check(InRange(resource->lpRemoteName,buffer.data(),buffer.size(),sizeof(wchar_t))&&
                std::wstring(resource->lpRemoteName)==L"\\\\vm$","remote name is in-bounds and NUL-terminated");
            Check(InRange(resource->lpProvider,buffer.data(),buffer.size(),sizeof(wchar_t))&&
                std::wstring(resource->lpProvider)==L"NanaBox Guest Files","provider name is in-bounds and NUL-terminated");
            Check(available<=buffer.size(),"returned byte count stays inside caller buffer");
        }
        count=1;available=static_cast<DWORD>(buffer.size());
        Check(enumerate(handle,&count,buffer.data(),&available)==WN_NO_MORE_ENTRIES&&count==0,
            "enumeration returns end-of-list after the server container");
        Check(close(handle)==WN_SUCCESS,"close releases a live enumeration handle");
        count=1;available=static_cast<DWORD>(buffer.size());
        Check(enumerate(handle,&count,buffer.data(),&available)==WN_BAD_HANDLE,
            "enumeration rejects a closed handle");
        Check(close(handle)==WN_BAD_HANDLE,"double close rejects a stale handle");
        count=1;available=static_cast<DWORD>(buffer.size());
        Check(enumerate(reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(0x5a5a)),&count,buffer.data(),&available)==WN_BAD_HANDLE,
            "enumeration rejects an unknown handle");

        HANDLE processToken=nullptr,threadToken=nullptr;
        if(::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY|TOKEN_DUPLICATE,&processToken)&&
            ::DuplicateTokenEx(processToken,TOKEN_QUERY|TOKEN_IMPERSONATE,nullptr,SecurityImpersonation,
                TokenImpersonation,&threadToken)&&::SetThreadToken(nullptr,threadToken))
        {
            HANDLE deniedHandle=nullptr;
            auto denied=open(RESOURCE_GLOBALNET,RESOURCETYPE_DISK,RESOURCEUSAGE_CONTAINER,nullptr,&deniedHandle);
            Check(denied==WN_ACCESS_DENIED&&deniedHandle==nullptr,
                "root enumeration refuses a thread impersonation token");
            ::RevertToSelf();
        }
        else Check(false,"test process can create an owned impersonation token for the fail-closed check");
        if(threadToken)::CloseHandle(threadToken);
        if(processToken)::CloseHandle(processToken);
    }
}

int wmain(int argc,wchar_t** argv)
{
    try
    {
        if(argc!=2){std::cerr<<"usage: GuestFilesystemNetworkProvider.Tests <provider.dll>\n";return ERROR_INVALID_PARAMETER;}
        Run(argv[1]);
    }
    catch(std::exception const& error){std::cerr<<"ERROR: "<<error.what()<<'\n';return 2;}
    std::cout<<"GuestFilesystemNetworkProvider checks="<<Checks<<" failures="<<Failures<<'\n';
    return Failures?1:0;
}
