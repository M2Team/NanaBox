// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WinFspLauncher.h"
#include "WddmMapping.h"
#include <sddl.h>
#include <aclapi.h>
#include <filesystem>
#include <memory>

namespace NanaBox::WinFsp
{
    struct GuestProfile
    {
        std::wstring Id,RuntimeId,Alias;
        std::vector<std::wstring> Principals;
        bool ReadOnly=true;
    };
    struct PreparedGuestProfile
    {
        std::wstring ClassName,RuntimeId,Alias,CommandLine,Security;
        std::vector<std::wstring> Principals;
        bool ReadOnly=true;
    };
    class GuestProfiles
    {
        // ABI of the published WinFsp Launch registry record (launch.h).
        struct Record
        {
            PWSTR Agent,Executable,CommandLine,WorkDirectory,RunAs,Security,AuthPackage,Stderr;
            void* Reserved0[4];
            ULONG JobControl,Credentials,AuthPackageId,Recovery,Reserved1[4];
        };
        static_assert(sizeof(Record)==(sizeof(void*)==8?128:80),"WinFsp registry record ABI");
        using SetFunction=LONG (*)(PWSTR,Record const*);
        using ListFunction=LONG (*)(PWSTR,PULONG,PULONG);
        static constexpr wchar_t Owner[]=L"NanaBox.GuestFilesystem.v1";
        static constexpr wchar_t ControlOnly[]=L"D:P(A;;WPLC;;;SY)(A;;WPLC;;;BA)";
        static constexpr wchar_t Base[]=L"SOFTWARE\\WOW6432Node\\WinFsp\\Services";
        HMODULE Module;
        std::wstring Executable;
        struct Key {HKEY Value=nullptr;~Key(){if(Value)RegCloseKey(Value);}};
        struct File {HANDLE Value=INVALID_HANDLE_VALUE;~File(){if(Value!=INVALID_HANDLE_VALUE)CloseHandle(Value);}};
        struct Local {void* Value=nullptr;~Local(){LocalFree(Value);}};
        template<class T>T Import(char const* name)const
        {
            auto value=GetProcAddress(Module,name);
            if(!value)throw std::runtime_error("The installed WinFsp does not provide profile registration");
            return reinterpret_cast<T>(value);
        }
        static void Check(LONG value){if(value<0)throw LauncherError(value,0);}
        static void Win32(LSTATUS value)
        {if(value!=ERROR_SUCCESS)throw std::runtime_error("Guest filesystem registration failed (Win32 "+std::to_string(value)+")");}
        static void RequireAdministrator()
        {
            BYTE sid[SECURITY_MAX_SID_SIZE];DWORD bytes=sizeof(sid);BOOL member=FALSE;
            if(!CreateWellKnownSid(WinBuiltinAdministratorsSid,nullptr,sid,&bytes)||
                !CheckTokenMembership(nullptr,sid,&member)||!member)
                throw std::runtime_error("Guest filesystem profile changes require administrator privileges");
        }
        static bool Trusted(PSID sid)
        {
            if(IsWellKnownSid(sid,WinLocalSystemSid)||IsWellKnownSid(sid,WinBuiltinAdministratorsSid))return true;
            Local installer;
            return ConvertStringSidToSidW(L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464",&installer.Value)&&
                EqualSid(sid,installer.Value);
        }
        static void Trust(HANDLE object,SE_OBJECT_TYPE type,DWORD mutation,bool protectedAcl)
        {
            PSID owner=nullptr;PACL acl=nullptr;Local storage;
            Win32(GetSecurityInfo(object,type,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,&owner,nullptr,&acl,nullptr,
                reinterpret_cast<PSECURITY_DESCRIPTOR*>(&storage.Value)));
            SECURITY_DESCRIPTOR_CONTROL control{};DWORD revision=0;
            if(!GetSecurityDescriptorControl(storage.Value,&control,&revision)||!owner||!Trusted(owner)||!acl||
                (protectedAcl&&!(control&SE_DACL_PROTECTED)))
                throw std::runtime_error("Untrusted guest filesystem installation permissions");
            GENERIC_MAPPING mapping=type==SE_REGISTRY_KEY?GENERIC_MAPPING{KEY_READ,KEY_WRITE,KEY_EXECUTE,KEY_ALL_ACCESS}:
                GENERIC_MAPPING{FILE_GENERIC_READ,FILE_GENERIC_WRITE,FILE_GENERIC_EXECUTE,FILE_ALL_ACCESS};
            for(DWORD i=0;i<acl->AceCount;++i)
            {
                void* value=nullptr;if(!GetAce(acl,i,&value))throw std::runtime_error("Invalid installation ACL");
                auto header=static_cast<ACE_HEADER*>(value);
                if(header->AceFlags&INHERIT_ONLY_ACE)continue;
                if(header->AceType==ACCESS_DENIED_ACE_TYPE)continue;
                if(header->AceType!=ACCESS_ALLOWED_ACE_TYPE)throw std::runtime_error("Unsupported installation ACL");
                auto allow=static_cast<ACCESS_ALLOWED_ACE*>(value);auto mask=allow->Mask;MapGenericMask(&mask,&mapping);
                if((mask&mutation)&&!Trusted(&allow->SidStart))throw std::runtime_error("The installation permits untrusted modification");
            }
        }
        std::vector<std::unique_ptr<File>> ProtectExecutable()const
        {
            namespace fs=std::filesystem;
            fs::path path(Executable);
            // A remote server can fabricate owners, ACLs and sharing guarantees.
            // Only a local fixed-volume installation can establish this trust.
            if(Executable.size()<4||Executable.size()>32700||Executable.find(L'\0')!=std::wstring::npos||
                !((Executable[0]>=L'A'&&Executable[0]<=L'Z')||(Executable[0]>=L'a'&&Executable[0]<=L'z'))||
                Executable[1]!=L':'||Executable[2]!=L'\\'||!path.is_absolute()||
                _wcsicmp(path.extension().c_str(),L".exe")!=0||
                GetDriveTypeW(path.root_path().c_str())!=DRIVE_FIXED)
                throw std::runtime_error("A protected local fixed-volume helper installation is required");
            std::vector<std::unique_ptr<File>> guards;
            bool leaf=true;
            for(auto current=path;!current.empty();)
            {
                auto file=std::make_unique<File>();
                file->Value=CreateFileW(current.c_str(),READ_CONTROL|FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,
                    OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS,nullptr);
                if(file->Value==INVALID_HANDLE_VALUE)throw std::runtime_error("Cannot open the protected helper installation");
                FILE_ATTRIBUTE_TAG_INFO attributes{};FILE_STANDARD_INFO standard{};
                if(!GetFileInformationByHandleEx(file->Value,FileAttributeTagInfo,&attributes,sizeof(attributes))||
                    !GetFileInformationByHandleEx(file->Value,FileStandardInfo,&standard,sizeof(standard))||
                    (attributes.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)||leaf==!!standard.Directory||(!standard.Directory&&standard.NumberOfLinks!=1))
                    throw std::runtime_error("Unsafe guest filesystem helper installation");
                DWORD mutation=FILE_WRITE_DATA|FILE_WRITE_EA|FILE_WRITE_ATTRIBUTES|DELETE|WRITE_DAC|WRITE_OWNER|FILE_DELETE_CHILD;
                // Ancestors may allow creating subdirectories (e.g. ProgramData),
                // but cannot allow replacement, file creation or ACL changes.
                if(leaf||guards.size()==1)mutation|=FILE_APPEND_DATA;
                Trust(file->Value,SE_FILE_OBJECT,mutation,false);
                guards.push_back(std::move(file));leaf=false;
                auto parent=current.parent_path();if(parent==current)break;current=std::move(parent);
                if(guards.size()>128)throw std::runtime_error("The helper installation path is too deep");
            }
            return guards;
        }
        static void CheckRegistry(HKEY key)
        {
            DWORD type=0,bytes=0;
            auto status=RegQueryValueExW(key,L"SymbolicLinkValue",nullptr,&type,nullptr,&bytes);
            if(status!=ERROR_SUCCESS&&status!=ERROR_FILE_NOT_FOUND)Win32(status);
            if(status==ERROR_SUCCESS&&type==REG_LINK)throw std::runtime_error("Registry links cannot contain guest profiles");
            Trust(key,SE_REGISTRY_KEY,KEY_SET_VALUE|KEY_CREATE_SUB_KEY|KEY_CREATE_LINK|DELETE|WRITE_DAC|WRITE_OWNER,false);
        }
        bool OpenOwned(std::wstring const& name,Key& key)const
        {
            auto path=std::wstring(Base)+L"\\"+name;
            auto status=RegOpenKeyExW(HKEY_LOCAL_MACHINE,path.c_str(),REG_OPTION_OPEN_LINK,
                KEY_QUERY_VALUE|KEY_SET_VALUE|READ_CONTROL|KEY_WOW64_64KEY,&key.Value);
            if(status==ERROR_FILE_NOT_FOUND)return false;
            Win32(status);CheckRegistry(key.Value);
            wchar_t marker[128]{};DWORD bytes=sizeof(marker);
            Win32(RegGetValueW(key.Value,nullptr,L"NanaBoxOwner",RRF_RT_REG_SZ,nullptr,marker,&bytes));
            if(bytes>sizeof(marker)||bytes<sizeof(wchar_t)||bytes%sizeof(wchar_t)||marker[bytes/sizeof(wchar_t)-1]!=0||
                std::wstring(marker)!=Owner||
                std::any_of(marker+wcslen(marker),marker+bytes/sizeof(wchar_t),[](wchar_t c){return c!=0;}))
                throw std::runtime_error("The launcher profile belongs to another installation");
            return true;
        }
        void RequireIdle(std::wstring const& name)const
        {
            std::vector<wchar_t> buffer(32768);ULONG bytes=static_cast<ULONG>(buffer.size()*sizeof(wchar_t)),error=0;
            auto status=Import<ListFunction>("FspLaunchGetNameList")(buffer.data(),&bytes,&error);
            if(status<0||error)throw LauncherError(status,error);
            if(bytes%sizeof(wchar_t)||bytes>buffer.size()*sizeof(wchar_t))throw std::runtime_error("Invalid launcher inventory");
            auto current=buffer.begin(),end=current+bytes/sizeof(wchar_t);bool className=true;
            while(current!=end)
            {
                auto zero=std::find(current,end,L'\0');
                if(zero==end)throw std::runtime_error("Invalid launcher inventory");
                if(zero==current)
                {
                    if(std::any_of(current,end,[](wchar_t c){return c!=0;})||!className)throw std::runtime_error("Invalid launcher inventory");
                    break;
                }
                if(className&&CompareStringOrdinal(&*current,static_cast<int>(zero-current),name.data(),static_cast<int>(name.size()),TRUE)==CSTR_EQUAL)
                    throw std::runtime_error("Stop this profile's filesystem instances before changing its registration");
                className=!className;current=zero+1;
            }
            if(!className)throw std::runtime_error("Invalid launcher inventory");
        }
    public:
        class PinnedExecutable
        {
            friend class GuestProfiles;
            std::wstring Image;
            std::vector<std::unique_ptr<File>> Guards;
            PinnedExecutable(std::wstring image,std::vector<std::unique_ptr<File>> guards):
                Image(std::move(image)),Guards(std::move(guards)){}
        public:
            PinnedExecutable(PinnedExecutable&&)=default;
            PinnedExecutable& operator=(PinnedExecutable&&)=default;
            PinnedExecutable(PinnedExecutable const&)=delete;
            PinnedExecutable& operator=(PinnedExecutable const&)=delete;
            std::wstring const& Path()const noexcept{return Image;}
        };
        explicit GuestProfiles(HMODULE module,std::wstring helper):Module(module),Executable(std::move(helper)){}
        // Retain the same protected-image guards used for Launcher registration
        // while creating and owning a restricted child of that helper.
        PinnedExecutable PinExecutable()const{return {Executable,ProtectExecutable()};}
        static PreparedGuestProfile Prepare(GuestProfile const& profile)
        {
            PreparedGuestProfile result;
            result.ClassName=Launcher::ProfileClassName(profile.Id);result.RuntimeId=Launcher::CanonicalId(profile.RuntimeId);
            // Special partition IDs cannot stand in for an owned VM runtime.
            if(_wcsicmp(result.RuntimeId.c_str(),L"a42e7cda-d03f-480c-9cc2-a4deb8a37878")==0||
                _wcsicmp(result.RuntimeId.c_str(),L"ffffffff-ffff-ffff-ffff-ffffffffffff")==0)
                throw std::runtime_error("An owned VM runtime is required");
            if(!Wddm::SafeComponent(profile.Alias)||profile.Alias.size()>200||profile.Alias.find_first_of(L",;\0",0,3)!=std::wstring::npos)
                throw std::runtime_error("Choose a valid guest filesystem alias");
            auto aliasBytes=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,profile.Alias.data(),static_cast<int>(profile.Alias.size()),nullptr,0,nullptr,nullptr);
            if(aliasBytes<=0||aliasBytes>200)
                throw std::runtime_error("The guest filesystem alias must fit in 200 UTF-8 bytes");
            if(profile.Principals.empty()||profile.Principals.size()>64)throw std::runtime_error("Specify explicit authorized user SIDs");
            for(auto const& principal:profile.Principals)
            {
                Local sid,text;
                if(principal.empty()||principal.size()>256||principal.find(L'\0')!=std::wstring::npos||
                    !ConvertStringSidToSidW(principal.c_str(),&sid.Value)||!IsValidSid(sid.Value))
                    throw std::runtime_error("Invalid authorized user SID");
                if(IsWellKnownSid(sid.Value,WinWorldSid)||IsWellKnownSid(sid.Value,WinAnonymousSid)||
                    IsWellKnownSid(sid.Value,WinAuthenticatedUserSid)||IsWellKnownSid(sid.Value,WinBuiltinUsersSid)||
                    IsWellKnownSid(sid.Value,WinBuiltinGuestsSid)||IsWellKnownSid(sid.Value,WinLocalSystemSid)||
                    IsWellKnownSid(sid.Value,WinLocalServiceSid)||IsWellKnownSid(sid.Value,WinNetworkServiceSid)||
                    IsWellKnownSid(sid.Value,WinBuiltinAdministratorsSid))
                    throw std::runtime_error("Broad or built-in service principals cannot receive guest file access");
                DWORD nameLength=0,domainLength=0;SID_NAME_USE kind{};
                LookupAccountSidW(nullptr,sid.Value,nullptr,&nameLength,nullptr,&domainLength,&kind);
                if(GetLastError()!=ERROR_INSUFFICIENT_BUFFER||!nameLength||nameLength>65536||domainLength>65536)
                    throw std::runtime_error("Select an existing Windows user account for guest file access");
                std::vector<wchar_t> name(nameLength),domain(domainLength?domainLength:1);
                if(!LookupAccountSidW(nullptr,sid.Value,name.data(),&nameLength,domain.data(),&domainLength,&kind)||kind!=SidTypeUser)
                    throw std::runtime_error("Guest file access requires an individually selected Windows user");
                if(!ConvertSidToStringSidW(sid.Value,reinterpret_cast<LPWSTR*>(&text.Value)))throw std::runtime_error("Cannot normalize the authorized SID");
                result.Principals.emplace_back(static_cast<wchar_t*>(text.Value));
            }
            std::sort(result.Principals.begin(),result.Principals.end());
            result.Principals.erase(std::unique(result.Principals.begin(),result.Principals.end()),result.Principals.end());
            result.Security=ControlOnly;
            for(auto const& sid:result.Principals)result.Security+=L"(A;;RPWPLC;;;"+sid+L")";
            result.Alias=profile.Alias;result.ReadOnly=profile.ReadOnly;
            std::wstring escaped;
            for(auto c:profile.Alias){escaped+=c;if(c==L'%')escaped+=L'%';}
            result.CommandLine=L"--guest "+result.RuntimeId+(profile.ReadOnly?L" 27458":L" 27459")+L" root %1 --volume-prefix \""+escaped+
                L"\" "+(profile.ReadOnly?L"--read-only":L"--read-write");
            return result;
        }
        void Register(GuestProfile const& profile)const
        {
            RequireAdministrator();auto prepared=Prepare(profile);auto files=ProtectExecutable();
            Key parent;Win32(RegOpenKeyExW(HKEY_LOCAL_MACHINE,Base,REG_OPTION_OPEN_LINK,
                KEY_CREATE_SUB_KEY|KEY_QUERY_VALUE|READ_CONTROL|KEY_WOW64_64KEY,&parent.Value));CheckRegistry(parent.Value);
            Key existing;
            if(OpenOwned(prepared.ClassName,existing))throw std::runtime_error("Retire the existing profile before registering a replacement");
            RequireIdle(prepared.ClassName);
            std::wstring sddl=L"O:BAG:BAD:P(A;;KA;;;SY)(A;;KA;;;BA)";
            for(auto const& sid:prepared.Principals)sddl+=L"(A;;KR;;;"+sid+L")";
            Local security;if(!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(),SDDL_REVISION_1,&security.Value,nullptr))
                throw std::runtime_error("Cannot build guest profile registry permissions");
            SECURITY_ATTRIBUTES attributes{sizeof(attributes),security.Value,FALSE};Key created;DWORD disposition=0;
            Win32(RegCreateKeyExW(parent.Value,prepared.ClassName.c_str(),0,nullptr,REG_OPTION_NON_VOLATILE,
                KEY_SET_VALUE|KEY_QUERY_VALUE|READ_CONTROL,&attributes,&created.Value,&disposition));
            if(disposition!=REG_CREATED_NEW_KEY)throw std::runtime_error("The guest profile was registered concurrently");
            Win32(RegSetValueExW(created.Value,L"NanaBoxOwner",0,REG_SZ,reinterpret_cast<BYTE const*>(Owner),sizeof(Owner)));
            auto agent=std::wstring(Owner),runAs=std::wstring(L"."),directory=std::filesystem::path(Executable).parent_path().wstring();
            Record record{};record.Agent=agent.data();record.Executable=const_cast<PWSTR>(Executable.c_str());record.CommandLine=prepared.CommandLine.data();
            record.WorkDirectory=directory.data();record.RunAs=runAs.data();record.Security=prepared.Security.data();record.JobControl=1;
            // WinFsp writes RunAs and the fixed command before publishing the
            // user start ACL. A failed publication remains disabled for recovery.
            try {Check(Import<SetFunction>("FspLaunchRegSetRecord")(prepared.ClassName.data(),&record));}
            catch(...)
            {
                RegSetValueExW(created.Value,L"Security",0,REG_SZ,reinterpret_cast<BYTE const*>(ControlOnly),sizeof(ControlOnly));
                throw;
            }
        }
        void Retire(std::wstring_view profile)const
        {
            auto name=Launcher::ProfileClassName(profile);RequireAdministrator();Key key;
            if(!OpenOwned(name,key))return;
            // Close the start gate before checking the launcher's serialized
            // inventory, so another authorized user cannot race a new instance.
            Win32(RegSetValueExW(key.Value,L"Security",0,REG_SZ,reinterpret_cast<BYTE const*>(ControlOnly),sizeof(ControlOnly)));
            RequireIdle(name);
            Check(Import<SetFunction>("FspLaunchRegSetRecord")(name.data(),nullptr));
        }
    };
}
