// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemBootstrap.h"
#include <Mile.Json.h>
#include <winrt/base.h>
#include <optional>
#include <mutex>
#include <iterator>
#include <utility>

namespace NanaBox::GuestFilesystemSession
{
    namespace Hosted=GuestFilesystemHosted;
    inline constexpr GUID ClassId{0xaf7d10ea,0x3b64,0x48a5,{0xb6,0x0e,0xcb,0x0d,0x93,0xf6,0xb5,0x12}};
    inline constexpr wchar_t MappingRoot[]=L"SOFTWARE\\NanaBox\\GuestFilesystemNamespace";
    inline constexpr wchar_t InstallationRoot[]=L"SOFTWARE\\NanaBox\\GuestFilesystemHost";
    inline constexpr wchar_t MappingOwner[]=L"NanaBox.GuestFilesystem.Namespace.v1";
    inline constexpr wchar_t InstallationOwner[]=L"NanaBox.GuestFilesystem.Host.v1";
    struct Key
    {
        HKEY Value=nullptr;Key()=default;Key(Key const&)=delete;Key& operator=(Key const&)=delete;
        Key(Key&& other)noexcept:Value(std::exchange(other.Value,nullptr)){}
        Key& operator=(Key&& other)noexcept
        {
            if(this!=&other)
            {
                if(Value)::RegCloseKey(Value);
                Value=std::exchange(other.Value,nullptr);
            }
            return *this;
        }
        ~Key(){if(Value)::RegCloseKey(Value);}
    };
    inline bool Equal(std::wstring_view a,std::wstring_view b)
    {return a.size()==b.size()&&::CompareStringOrdinal(a.data(),static_cast<int>(a.size()),b.data(),static_cast<int>(b.size()),TRUE)==CSTR_EQUAL;}
    inline bool TrustedSid(PSID sid)
    {
        if(::IsWellKnownSid(sid,WinLocalSystemSid)||::IsWellKnownSid(sid,WinBuiltinAdministratorsSid))return true;
        Hosted::Local installer;
        return ::ConvertStringSidToSidW(L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464",&installer.Value)&&::EqualSid(sid,installer.Value);
    }
    inline void TrustedRegistry(HKEY key)
    {
        Hosted::Local storage;PSID owner=nullptr;PACL acl=nullptr;
        auto code=::GetSecurityInfo(key,SE_REGISTRY_KEY,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,&owner,nullptr,&acl,nullptr,
            reinterpret_cast<PSECURITY_DESCRIPTOR*>(&storage.Value));
        if(code||!owner||!TrustedSid(owner)||!acl)throw Hosted::Failure("Untrusted filesystem installation registry");
        GENERIC_MAPPING mapping{KEY_READ,KEY_WRITE,KEY_EXECUTE,KEY_ALL_ACCESS};
        for(DWORD i=0;i<acl->AceCount;++i)
        {
            void* raw=nullptr;if(!::GetAce(acl,i,&raw))throw Hosted::Failure("Invalid filesystem installation ACL");
            auto header=static_cast<ACE_HEADER*>(raw);if(header->AceFlags&INHERIT_ONLY_ACE)continue;
            if(header->AceType==ACCESS_DENIED_ACE_TYPE)continue;
            if(header->AceType!=ACCESS_ALLOWED_ACE_TYPE)throw Hosted::Failure("Unsupported filesystem installation ACL");
            auto ace=static_cast<ACCESS_ALLOWED_ACE*>(raw);auto mask=ace->Mask;::MapGenericMask(&mask,&mapping);
            if((mask&(KEY_SET_VALUE|KEY_CREATE_SUB_KEY|KEY_CREATE_LINK|DELETE|WRITE_DAC|WRITE_OWNER))&&!TrustedSid(&ace->SidStart))
                throw Hosted::Failure("Filesystem installation is writable by an untrusted identity");
        }
        DWORD type=0,size=0;code=::RegQueryValueExW(key,L"SymbolicLinkValue",nullptr,&type,nullptr,&size);
        if(code!=ERROR_FILE_NOT_FOUND)throw Hosted::Failure("Registry links cannot select a filesystem helper");
    }
    inline Key Open(std::wstring const& path,bool optional=false,REGSAM rights=KEY_READ|READ_CONTROL)
    {
        Key result;auto code=::RegOpenKeyExW(HKEY_LOCAL_MACHINE,path.c_str(),REG_OPTION_OPEN_LINK,rights|KEY_WOW64_64KEY,&result.Value);
        if(optional&&code==ERROR_FILE_NOT_FOUND)return result;
        if(code)throw Hosted::Failure("The protected filesystem installation is unavailable",code);TrustedRegistry(result.Value);return result;
    }
    inline std::wstring Read(Key const& key,wchar_t const* name)
    {
        DWORD size=0;auto code=::RegGetValueW(key.Value,nullptr,name,RRF_RT_REG_SZ,nullptr,nullptr,&size);
        if(code||size<sizeof(wchar_t)||size>65536||size%sizeof(wchar_t))throw Hosted::Failure("Invalid protected filesystem setting");
        std::vector<wchar_t> value(size/sizeof(wchar_t));auto capacity=size;
        if(::RegGetValueW(key.Value,nullptr,name,RRF_RT_REG_SZ,nullptr,value.data(),&size)||size>capacity||size<sizeof(wchar_t)||size%sizeof(wchar_t)||
            value[size/sizeof(wchar_t)-1]||wcsnlen_s(value.data(),value.size())!=size/sizeof(wchar_t)-1)
            throw Hosted::Failure("Invalid protected filesystem setting");return value.data();
    }
    inline std::wstring Account()
    {
        Hosted::Handle token;if(!::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY,&token.Value))throw Hosted::Failure("Cannot identify filesystem session");
        return Hosted::Sid(token.Value);
    }
    inline void OrdinaryDesktop()
    {
        WinFsp::Launcher::RequireDecoderContext();Hosted::Handle token,thread;
        if(::OpenThreadToken(::GetCurrentThread(),TOKEN_QUERY,TRUE,&thread.Value)||::GetLastError()!=ERROR_NO_TOKEN)
            throw Hosted::Failure("The filesystem session cannot impersonate callers");
        if(!::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY,&token.Value))throw Hosted::Failure("Cannot identify filesystem session");
        DWORD app=0,session=0,bytes=0;
        if(::IsTokenRestricted(token.Value)||!::GetTokenInformation(token.Value,TokenIsAppContainer,&app,sizeof(app),&bytes)||app||
            !::GetTokenInformation(token.Value,TokenSessionId,&session,sizeof(session),&bytes)||!session)
            throw Hosted::Failure("An ordinary interactive filesystem session is required");
    }
    inline HMODULE WinFspModule()
    {
        static std::once_flag once;static HMODULE module=nullptr;
        static std::optional<WinFsp::GuestProfiles::PinnedLibrary> pin;
        std::call_once(once,[&]()
        {
            auto root=Open(L"SOFTWARE\\WOW6432Node\\WinFsp");auto directory=Read(root,L"InstallDir");
#if defined(_M_ARM64)
            auto path=(std::filesystem::path(directory)/L"bin"/L"winfsp-a64.dll").lexically_normal().wstring();
#else
            auto path=(std::filesystem::path(directory)/L"bin"/L"winfsp-x64.dll").lexically_normal().wstring();
#endif
            auto guard=WinFsp::GuestProfiles(nullptr,path).PinLibrary();
            auto value=::LoadLibraryExW(path.c_str(),nullptr,LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR|LOAD_LIBRARY_SEARCH_SYSTEM32);
            if(!value)throw Hosted::Failure("The installed WinFsp runtime could not load",::GetLastError());
            wchar_t actual[32768]{};auto count=::GetModuleFileNameW(value,actual,ARRAYSIZE(actual));
            if(!count||count==ARRAYSIZE(actual)||!Equal(actual,path)){::FreeLibrary(value);throw Hosted::Failure("Unexpected WinFsp runtime image");}
            pin.emplace(std::move(guard));module=value;
        });return module;
    }
    struct Mapping {std::wstring Profile,Instance;};
    inline std::optional<Mapping> FindMapping(std::wstring const& user,std::wstring_view managed)
    {
        auto id=Hosted::Guid(managed);auto root=Open(MappingRoot,true);if(!root.Value)return {};
        if(Read(root,L"NanaBoxOwner")!=MappingOwner)throw Hosted::Failure("Foreign filesystem namespace mapping root");
        auto path=std::wstring(MappingRoot)+L"\\"+user;auto account=Open(path,true);if(!account.Value)return {};
        auto key=Open(path+L"\\"+id,true);if(!key.Value)return {};
        if(Read(key,L"NanaBoxOwner")!=MappingOwner)throw Hosted::Failure("Foreign filesystem namespace mapping");
        return Mapping{Hosted::Guid(Read(key,L"Profile")),Hosted::Guid(Read(key,L"Instance"))};
    }
    inline Mapping CurrentMapping(std::wstring_view managed)
    {auto result=FindMapping(Account(),managed);if(!result)throw Hosted::Failure("Approve and provision guest files through NanaBox settings first",ERROR_NOT_FOUND);return *result;}
    inline void Start(Mapping const& mapping)
    {
        OrdinaryDesktop();auto module=WinFspModule();
        auto executable=WinFsp::GuestProfiles::HostedExecutable(mapping.Profile,WinFsp::HostedProfileRole::Bootstrap);
        auto pin=WinFsp::GuestProfiles(module,executable).PinExecutable();
        auto name=WinFsp::GuestProfiles::HostedClassName(mapping.Profile,WinFsp::HostedProfileRole::Bootstrap),instance=mapping.Instance;
        using Function=LONG(*)(PWSTR,PWSTR,ULONG,PWSTR*,BOOLEAN,BOOLEAN,PULONG);
        auto call=reinterpret_cast<Function>(::GetProcAddress(module,"FspLaunchStartEx"));if(!call)throw Hosted::Failure("WinFsp Launch start is unavailable",ERROR_PROC_NOT_FOUND);
        std::wstring mount=L"*";PWSTR args[]{mount.data(),instance.data()};ULONG error=0;
        auto status=call(name.data(),instance.data(),2,args,FALSE,TRUE,&error);if(status<0||error)throw WinFsp::LauncherError(status,error);
    }
}
