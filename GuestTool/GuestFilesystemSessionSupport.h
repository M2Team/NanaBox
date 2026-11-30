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
    inline WinFsp::GuestProfiles::PinnedLibrary PinRegisteredWinFspLibrary(
        std::wstring const& directory,std::wstring const& binary)
    {
        namespace fs=std::filesystem;
        if(binary!=L"winfsp-x64.dll"&&binary!=L"winfsp-a64.dll")
            throw Hosted::Failure("Unexpected WinFsp runtime architecture",ERROR_INVALID_PARAMETER);
        auto finalName=[](HANDLE handle)
        {
            std::vector<wchar_t> value(32768);
            auto size=::GetFinalPathNameByHandleW(handle,value.data(),static_cast<DWORD>(value.size()),FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
            if(!size||size>=value.size())throw Hosted::Failure("Cannot resolve the registered WinFsp image",size ? ERROR_FILENAME_EXCED_RANGE : ::GetLastError());
            std::wstring result(value.data(),size);
            if(result.size()<7||result.compare(0,4,LR"(\\?\)")||result[5]!=L':'||result[6]!=L'\\')
                throw Hosted::Failure("The WinFsp installation must resolve to a local volume");
            result.erase(0,4);return result;
        };
        auto open=[](fs::path const& path,bool directory)
        {
            Hosted::Handle result(::CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,
                OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS,nullptr));
            if(result.Value==INVALID_HANDLE_VALUE)throw Hosted::Failure("Cannot open the registered WinFsp image",::GetLastError());
            FILE_ATTRIBUTE_TAG_INFO info{};
            if(!::GetFileInformationByHandleEx(result.Value,FileAttributeTagInfo,&info,sizeof(info)))
                throw Hosted::Failure("Cannot inspect the registered WinFsp image",::GetLastError());
            if((info.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)||directory!=!!(info.FileAttributes&FILE_ATTRIBUTE_DIRECTORY))
                throw Hosted::Failure("Unsafe registered WinFsp image");
            return result;
        };
        auto rootPath=fs::path(directory).lexically_normal();
        if(directory.size()<3||directory.size()>32700||directory.find(L'\0')!=std::wstring::npos||
            !((directory[0]>=L'A'&&directory[0]<=L'Z')||(directory[0]>=L'a'&&directory[0]<=L'z'))||
            directory[1]!=L':'||directory[2]!=L'\\'||!rootPath.is_absolute()||
            ::GetDriveTypeW(rootPath.root_path().c_str())!=DRIVE_FIXED)
            throw Hosted::Failure("A registered local fixed-volume WinFsp installation is required");
        auto root=open(rootPath,true);
        auto rootName=finalName(root.Value);while(rootName.size()>3&&rootName.back()==L'\\')rootName.pop_back();
        // WinFsp's official installer uses bin -> SxS/sxs.<identity>/bin.
        // Open the leaf without following a leaf reparse point, then pin the
        // direct target and every ancestor using the unchanged strict policy.
        auto image=open(rootPath/L"bin"/binary,false);auto resolved=finalName(image.Value);
        auto legacy=(fs::path(rootName)/L"bin"/binary).wstring();
        if(!Equal(resolved,legacy))
        {
            auto prefix=rootName+L"\\";
            if(resolved.size()<=prefix.size()||!Equal(std::wstring_view(resolved).substr(0,prefix.size()),prefix))
                throw Hosted::Failure("The WinFsp image resolves outside its installation");
            std::vector<std::wstring> parts;
            for(auto const& part:fs::path(resolved.substr(prefix.size())))parts.push_back(part.wstring());
            if(parts.size()!=4||!Equal(parts[0],L"SxS")||!Equal(parts[2],L"bin")||!Equal(parts[3],binary)||
                parts[1].size()<=4||parts[1].size()>36||!Equal(std::wstring_view(parts[1]).substr(0,4),L"sxs."))
                throw Hosted::Failure("Unexpected WinFsp side-by-side image layout");
            for(auto ch:std::wstring_view(parts[1]).substr(4))
                if(!((ch>=L'0'&&ch<=L'9')||(ch>=L'A'&&ch<=L'Z')||(ch>=L'a'&&ch<=L'z')||ch==L'_'||ch==L'-'))
                    throw Hosted::Failure("Invalid WinFsp side-by-side image identity");
        }
        return WinFsp::GuestProfiles(nullptr,resolved).PinLibrary();
    }
    inline HMODULE WinFspModule()
    {
        static std::once_flag once;static HMODULE module=nullptr;
        static std::optional<WinFsp::GuestProfiles::PinnedLibrary> pin;
        std::call_once(once,[&]()
        {
            auto root=Open(L"SOFTWARE\\WOW6432Node\\WinFsp");auto directory=Read(root,L"InstallDir");
#if defined(_M_ARM64)
            auto guard=PinRegisteredWinFspLibrary(directory,L"winfsp-a64.dll");
#else
            auto guard=PinRegisteredWinFspLibrary(directory,L"winfsp-x64.dll");
#endif
            auto const& path=guard.Path();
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
