// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WinFspLauncher.h"
#include "WddmMapping.h"
#include <sddl.h>
#include <aclapi.h>
#include <filesystem>
#include <memory>
#include <exception>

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
    // A distinct pair for one Windows account. Launcher authorizes classes,
    // not per-instance owners; sharing a class between users would share stop
    // and query permissions as well.
    enum class HostedProfileRole { Bootstrap, Host };
    struct HostedGuestProfile
    {
        std::wstring Id,ManagedId,RuntimeRoot,RuntimeService,UserSid;
    };
    struct PreparedHostedGuestProfile
    {
        std::wstring BootstrapClass,HostClass,BootstrapCommand,HostCommand;
        std::wstring BootstrapSecurity,HostSecurity,UserSid;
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
        using GetFunction=LONG (*)(PWSTR,PWSTR,Record**);
        using FreeFunction=void (*)(Record*);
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
        std::vector<std::unique_ptr<File>> ProtectExecutable(bool Library=false)const
        {
            namespace fs=std::filesystem;
            fs::path path(Executable);
            // A remote server can fabricate owners, ACLs and sharing guarantees.
            // Only a local fixed-volume installation can establish this trust.
            if(Executable.size()<4||Executable.size()>32700||Executable.find(L'\0')!=std::wstring::npos||
                !((Executable[0]>=L'A'&&Executable[0]<=L'Z')||(Executable[0]>=L'a'&&Executable[0]<=L'z'))||
                Executable[1]!=L':'||Executable[2]!=L'\\'||!path.is_absolute()||
                _wcsicmp(path.extension().c_str(),Library?L".dll":L".exe")!=0||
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
        bool OpenOwned(std::wstring const& name,Key& key,bool modify=true)const
        {
            auto path=std::wstring(Base)+L"\\"+name;
            auto status=RegOpenKeyExW(HKEY_LOCAL_MACHINE,path.c_str(),REG_OPTION_OPEN_LINK,
                KEY_QUERY_VALUE|READ_CONTROL|KEY_WOW64_64KEY|(modify?KEY_SET_VALUE:0),&key.Value);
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
            // The official Launcher may silently truncate a nonempty inventory
            // before an arbitrarily long next class/instance tuple. Absence of
            // this class in that prefix cannot authorize changing its record.
            if(std::any_of(buffer.begin(),buffer.begin()+bytes/sizeof(wchar_t),[](wchar_t c){return c!=0;}))
                throw std::runtime_error("Launcher inventory is nonempty and may be truncated; idle cannot be established for this profile");
        }
        static std::vector<std::wstring> NormalizePrincipals(std::vector<std::wstring> const& principals)
        {
            std::vector<std::wstring> normalized;
            if(principals.empty()||principals.size()>64)throw std::runtime_error("Specify explicit authorized user SIDs");
            for(auto const& principal:principals)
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
                normalized.emplace_back(static_cast<wchar_t*>(text.Value));
            }
            std::sort(normalized.begin(),normalized.end());
            normalized.erase(std::unique(normalized.begin(),normalized.end()),normalized.end());
            return normalized;
        }
        static std::wstring HostedClass(std::wstring_view id,bool host)
        {return std::wstring(host?L"NanaBox.GuestFiles.Host.":L"NanaBox.GuestFiles.Bootstrap.")+Launcher::CanonicalId(id);}
        static std::wstring TemplateLiteral(std::wstring const& value)
        {
            std::wstring quoted=L"\""; size_t slashes=0;
            for(auto c:value)
            {
                if(c==L'\\'){++slashes;continue;}
                if(c==L'\"'){quoted.append(slashes*2+1,L'\\');quoted+=c;}
                else {quoted.append(slashes,L'\\');quoted+=c;}
                slashes=0;
            }
            quoted.append(slashes*2,L'\\');quoted+=L'\"';
            std::wstring escaped;
            for(auto c:quoted){escaped+=c;if(c==L'%')escaped+=L'%';}
            return escaped;
        }
        static void CloseStartGate(Key const& key)
        {Win32(RegSetValueExW(key.Value,L"Security",0,REG_SZ,reinterpret_cast<BYTE const*>(ControlOnly),sizeof(ControlOnly)));}
        static void CloseStartGates(Key const& bootstrap,Key const& host)
        {
            std::exception_ptr failure;
            for(auto key:{&bootstrap,&host}) if(key->Value)
                try {CloseStartGate(*key);} catch(...) {if(!failure)failure=std::current_exception();}
            if(failure)std::rethrow_exception(failure);
        }
        static void PublishSecurity(Key const& key,std::wstring const& security)
        {Win32(RegSetValueExW(key.Value,L"Security",0,REG_SZ,reinterpret_cast<BYTE const*>(security.c_str()),
            static_cast<DWORD>((security.size()+1)*sizeof(wchar_t))));}
        void CreateHostedKey(Key const& parent,std::wstring const& name,std::wstring const& user,Key& created)const
        {
            auto sddl=L"O:BAG:BAD:P(A;;KA;;;SY)(A;;KA;;;BA)(A;;KR;;;"+user+L")";
            Local security;if(!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(),SDDL_REVISION_1,&security.Value,nullptr))
                throw std::runtime_error("Cannot build hosted profile registry permissions");
            SECURITY_ATTRIBUTES attributes{sizeof(attributes),security.Value,FALSE};DWORD disposition=0;
            Win32(RegCreateKeyExW(parent.Value,name.c_str(),0,nullptr,REG_OPTION_NON_VOLATILE,
                KEY_SET_VALUE|KEY_QUERY_VALUE|READ_CONTROL,&attributes,&created.Value,&disposition));
            if(disposition!=REG_CREATED_NEW_KEY)
            {
                // This handle belongs to the winner, not this transaction.
                // Never let rollback mutate a concurrently created record.
                RegCloseKey(created.Value);created.Value=nullptr;
                throw std::runtime_error("The hosted profile was registered concurrently");
            }
            try
            {
                Win32(RegSetValueExW(created.Value,L"NanaBoxOwner",0,REG_SZ,reinterpret_cast<BYTE const*>(Owner),sizeof(Owner)));
                CloseStartGate(created);
            }
            catch(...)
            {
                auto failure=std::current_exception();
                // No executable has been installed in this freshly created key.
                // Remove it now if its ownership marker could not be initialized.
                auto status=RegDeleteKeyExW(parent.Value,name.c_str(),KEY_WOW64_64KEY,0);
                if(status!=ERROR_SUCCESS&&status!=ERROR_FILE_NOT_FOUND)
                    throw std::runtime_error("Cannot recover an incomplete hosted profile key (Win32 "+std::to_string(status)+")");
                RegCloseKey(created.Value);created.Value=nullptr;
                std::rethrow_exception(failure);
            }
        }
        void ValidateHostedRecordSize(std::wstring const& command,wchar_t const* runAs,std::wstring const& security)const
        {
            // FspLaunchRegGetRecord uses a 2 KiB string buffer in the supported
            // SDK. Count each of its six non-null string values, including NULs,
            // using the final published ACL rather than the shorter closed gate.
            auto directory=std::filesystem::path(Executable).parent_path().wstring();
            auto characters=std::wstring(Owner).size()+Executable.size()+command.size()+directory.size()+wcslen(runAs)+security.size()+6;
            if(characters>2048/sizeof(wchar_t))throw std::runtime_error("The hosted profile exceeds the WinFsp registry record limit");
        }
        void VerifyHostedRecord(std::wstring name,std::wstring const& command,wchar_t const* runAs)const
        {
            Key owned;if(!OpenOwned(name,owned))throw std::runtime_error("The staged hosted profile is missing");
            auto get=Import<GetFunction>("FspLaunchRegGetRecord");
            auto release=Import<FreeFunction>("FspLaunchRegFreeRecord");
            Record* value=nullptr;auto status=get(name.data(),nullptr,&value);
            std::unique_ptr<Record,FreeFunction> record(value,release);Check(status);
            if(!record)throw std::runtime_error("The SDK did not return the staged hosted profile");
            auto directory=std::filesystem::path(Executable).parent_path().wstring();
            for(auto const& field:std::vector<std::pair<PWSTR,std::wstring>>{
                {record->Agent,Owner},{record->Executable,Executable},{record->CommandLine,command},
                {record->WorkDirectory,directory},{record->RunAs,runAs},{record->Security,ControlOnly}})
                if(!field.first||field.second!=field.first)throw std::runtime_error("The hosted profile was not completely staged");
            if(record->JobControl!=1||record->Credentials||record->AuthPackageId||record->Recovery||record->AuthPackage||record->Stderr)
                throw std::runtime_error("Unexpected hosted profile credential, logging or lifecycle override");
        }
        void WriteHostedRecord(std::wstring name,std::wstring command,std::wstring runAs)const
        {
            auto agent=std::wstring(Owner),security=std::wstring(ControlOnly);
            auto directory=std::filesystem::path(Executable).parent_path().wstring();
            Record record{};record.Agent=agent.data();record.Executable=const_cast<PWSTR>(Executable.c_str());record.CommandLine=command.data();
            record.WorkDirectory=directory.data();record.RunAs=runAs.data();record.Security=security.data();record.JobControl=1;
            Check(Import<SetFunction>("FspLaunchRegSetRecord")(name.data(),&record));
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
        class PinnedLibrary
        {
            friend class GuestProfiles;
            std::wstring Image;
            std::vector<std::unique_ptr<File>> Guards;
            PinnedLibrary(std::wstring image,std::vector<std::unique_ptr<File>> guards):
                Image(std::move(image)),Guards(std::move(guards)){}
        public:
            PinnedLibrary(PinnedLibrary&&)=default;
            PinnedLibrary& operator=(PinnedLibrary&&)=default;
            PinnedLibrary(PinnedLibrary const&)=delete;
            PinnedLibrary& operator=(PinnedLibrary const&)=delete;
            std::wstring const& Path()const noexcept{return Image;}
        };
        // Library pins cannot be used as executable pins for process launch.
        PinnedLibrary PinLibrary()const{return {Executable,ProtectExecutable(true)};}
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
            result.Principals=NormalizePrincipals(profile.Principals);
            result.Security=ControlOnly;
            for(auto const& sid:result.Principals)result.Security+=L"(A;;RPWPLC;;;"+sid+L")";
            result.Alias=profile.Alias;result.ReadOnly=profile.ReadOnly;
            std::wstring escaped;
            for(auto c:profile.Alias){escaped+=c;if(c==L'%')escaped+=L'%';}
            result.CommandLine=L"--guest "+result.RuntimeId+(profile.ReadOnly?L" 27458":L" 27459")+L" root %1 --volume-prefix \""+escaped+
                L"\" "+(profile.ReadOnly?L"--read-only":L"--read-write");
            return result;
        }
        static std::wstring HostedClassName(std::wstring_view profile,HostedProfileRole role)
        {
            if(role!=HostedProfileRole::Bootstrap&&role!=HostedProfileRole::Host)throw std::runtime_error("Invalid hosted profile role");
            return HostedClass(profile,role==HostedProfileRole::Host);
        }
        static std::wstring HostedExecutable(std::wstring_view profile,HostedProfileRole role)
        {
            GuestProfiles reader(nullptr,L"");Key key;
            if(!reader.OpenOwned(HostedClassName(profile,role),key,false))throw std::runtime_error("The hosted profile is not registered");
            auto read=[&](wchar_t const* field)
            {
                DWORD bytes=0;Win32(RegGetValueW(key.Value,nullptr,field,RRF_RT_REG_SZ,nullptr,nullptr,&bytes));
                if(bytes<sizeof(wchar_t)||bytes>65536||bytes%sizeof(wchar_t))throw std::runtime_error("Invalid hosted executable registration");
                std::vector<wchar_t> text(bytes/sizeof(wchar_t));auto capacity=bytes;
                Win32(RegGetValueW(key.Value,nullptr,field,RRF_RT_REG_SZ,nullptr,text.data(),&bytes));
                if(bytes<sizeof(wchar_t)||bytes>capacity||bytes%sizeof(wchar_t)||text[bytes/sizeof(wchar_t)-1]!=0)
                    throw std::runtime_error("Invalid hosted executable registration");
                auto count=bytes/sizeof(wchar_t);
                if(std::find(text.begin(),text.begin()+count-1,L'\0')!=text.begin()+count-1)
                    throw std::runtime_error("Invalid hosted executable registration");
                return std::wstring(text.data(),count-1);
            };
            if(read(L"RunAs")!=(role==HostedProfileRole::Host?L"LocalSystem":L"."))
                throw std::runtime_error("The hosted profile has an unexpected execution identity");
            return read(L"Executable");
        }
        static PreparedHostedGuestProfile PrepareHosted(HostedGuestProfile const& profile)
        {
            auto id=Launcher::CanonicalId(profile.Id),managed=Launcher::CanonicalId(profile.ManagedId);
            auto users=NormalizePrincipals({profile.UserSid});
            if(users.front().rfind(L"S-1-5-21-",0)!=0&&users.front().rfind(L"S-1-12-1-",0)!=0)
                throw std::runtime_error("Choose an individual Windows account for hosted file access");
            auto const& root=profile.RuntimeRoot;
            if(root.size()<4||root.size()>16000||root[1]!=L':'||root[2]!=L'\\'||
                !((root[0]>=L'A'&&root[0]<=L'Z')||(root[0]>=L'a'&&root[0]<=L'z'))||
                root.find_first_of(L"\r\n\"")!=std::wstring::npos||root.find(L'\0')!=std::wstring::npos||
                !std::filesystem::path(root).is_absolute()||std::filesystem::path(root)==std::filesystem::path(root).root_path())
                throw std::runtime_error("A local absolute runtime store directory is required");
            auto normalizedRoot=std::filesystem::path(root).lexically_normal();
            if(normalizedRoot==normalizedRoot.root_path())throw std::runtime_error("A runtime store directory is required");
            auto const& service=profile.RuntimeService;
            if((service!=L"NanaBox.Runtime"&&service.rfind(L"NanaBox.Runtime.Test-",0)!=0)||service.size()>128||
                std::any_of(service.begin(),service.end(),[](wchar_t c){return !((c>=L'a'&&c<=L'z')||(c>=L'A'&&c<=L'Z')||
                    (c>=L'0'&&c<=L'9')||c==L'.'||c==L'-');}))
                throw std::runtime_error("Invalid runtime service identity");
            PreparedHostedGuestProfile result;result.UserSid=users.front();
            result.BootstrapClass=HostedClass(id,false);result.HostClass=HostedClass(id,true);
            auto fixed=id+L" "+managed+L" --runtime-root "+TemplateLiteral(normalizedRoot.wstring())+
                L" --runtime-service "+TemplateLiteral(service)+L" --owner-sid "+result.UserSid;
            // WinFsp quotes substituted %1..%9 itself. Only fixed literals above
            // are quoted here. InstanceName is not automatically an argument.
            result.BootstrapCommand=L"--guest-bootstrap "+fixed+L" --mount %1 --instance %2";
            result.HostCommand=L"--guest-broker-host "+fixed+L" --bootstrap %1 --mount %2 --instance %3";
            result.BootstrapSecurity=std::wstring(ControlOnly)+L"(A;;RPWPLC;;;"+result.UserSid+L")";
            result.HostSecurity=std::wstring(ControlOnly)+L"(A;;RP;;;"+result.UserSid+L")";
            if(result.BootstrapCommand.size()>30000||result.HostCommand.size()>30000)
                throw std::runtime_error("The hosted profile command exceeds the process command limit");
            return result;
        }
        void RegisterHosted(HostedGuestProfile const& profile)const
        {RegisterHosted(profile,Executable);}
        void RegisterHosted(HostedGuestProfile const& profile,std::wstring const& hostExecutable)const
        {
            RequireAdministrator();auto prepared=PrepareHosted(profile);auto files=ProtectExecutable();
            GuestProfiles hostProfiles(Module,hostExecutable);auto hostFiles=hostProfiles.ProtectExecutable();
            ValidateHostedRecordSize(prepared.BootstrapCommand,L".",prepared.BootstrapSecurity);
            hostProfiles.ValidateHostedRecordSize(prepared.HostCommand,L"LocalSystem",prepared.HostSecurity);
            Key parent;Win32(RegOpenKeyExW(HKEY_LOCAL_MACHINE,Base,REG_OPTION_OPEN_LINK,
                KEY_CREATE_SUB_KEY|KEY_QUERY_VALUE|READ_CONTROL|KEY_WOW64_64KEY,&parent.Value));CheckRegistry(parent.Value);
            Key existingBootstrap,existingHost;
            if(OpenOwned(prepared.BootstrapClass,existingBootstrap)||OpenOwned(prepared.HostClass,existingHost))
                throw std::runtime_error("Retire the existing hosted pair before registering a replacement");
            // These are new protected class keys, not replacement records.
            // This lifecycle deletes a class only after proving idle, so a new
            // registration need not stop mounts belonging to other classes.
            // Administrative deletion outside this lifecycle is not supported.
            Key bootstrap,host;
            try
            {
                CreateHostedKey(parent,prepared.BootstrapClass,prepared.UserSid,bootstrap);
                CreateHostedKey(parent,prepared.HostClass,prepared.UserSid,host);
                WriteHostedRecord(prepared.BootstrapClass,prepared.BootstrapCommand,L".");
                hostProfiles.WriteHostedRecord(prepared.HostClass,prepared.HostCommand,L"LocalSystem");
                VerifyHostedRecord(prepared.BootstrapClass,prepared.BootstrapCommand,L".");
                hostProfiles.VerifyHostedRecord(prepared.HostClass,prepared.HostCommand,L"LocalSystem");
                // Publish the privileged host last. Before this point a caller
                // cannot start it even if its bootstrap starts concurrently.
                PublishSecurity(bootstrap,prepared.BootstrapSecurity);
                PublishSecurity(host,prepared.HostSecurity);
            }
            catch(...)
            {
                auto failure=std::current_exception();
                // Preserve owned keys for administrative recovery. Any failure
                // closing a gate is surfaced instead of reporting safe rollback.
                CloseStartGates(bootstrap,host);
                std::rethrow_exception(failure);
            }
        }
        // Recover an owned half-pair without inspecting or changing a foreign
        // key occupying the other role. Missing/foreign owner markers never grant
        // permission to delete a record.
        void RetireHostedPart(std::wstring_view profile,HostedProfileRole role)const
        {
            if(role!=HostedProfileRole::Bootstrap&&role!=HostedProfileRole::Host)
                throw std::runtime_error("Invalid hosted profile role");
            auto name=HostedClass(profile,role==HostedProfileRole::Host);RequireAdministrator();Key key;
            if(!OpenOwned(name,key))return;
            CloseStartGate(key);RequireIdle(name);
            Check(Import<SetFunction>("FspLaunchRegSetRecord")(name.data(),nullptr));
        }
        void RetireHosted(std::wstring_view profile)const
        {
            auto bootstrapName=HostedClass(profile,false),hostName=HostedClass(profile,true);RequireAdministrator();
            Key bootstrap,host;
            bool hasBootstrap=OpenOwned(bootstrapName,bootstrap),hasHost=OpenOwned(hostName,host);
            CloseStartGates(bootstrap,host);
            if(hasBootstrap)RequireIdle(bootstrapName);
            if(hasHost)RequireIdle(hostName);
            if(hasBootstrap)Check(Import<SetFunction>("FspLaunchRegSetRecord")(bootstrapName.data(),nullptr));
            if(hasHost)Check(Import<SetFunction>("FspLaunchRegSetRecord")(hostName.data(),nullptr));
        }
        void Register(GuestProfile const& profile)const
        {
            RequireAdministrator();auto prepared=Prepare(profile);auto files=ProtectExecutable();
            Key parent;Win32(RegOpenKeyExW(HKEY_LOCAL_MACHINE,Base,REG_OPTION_OPEN_LINK,
                KEY_CREATE_SUB_KEY|KEY_QUERY_VALUE|READ_CONTROL|KEY_WOW64_64KEY,&parent.Value));CheckRegistry(parent.Value);
            Key existing;
            if(OpenOwned(prepared.ClassName,existing))throw std::runtime_error("Retire the existing profile before registering a replacement");
            // A new class does not modify any existing active registration.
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
