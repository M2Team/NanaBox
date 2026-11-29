// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <windows.h>
#include <algorithm>
#include <string>
#include <string_view>
#include <vector>
#include <stdexcept>
#include <utility>

namespace NanaBox::WinFsp
{
    class LauncherError : public std::runtime_error
    {
    public:
        LONG Status;
        ULONG Error;
        LauncherError(LONG status,ULONG error):std::runtime_error("WinFsp Launcher failed (NTSTATUS "+
            std::to_string(static_cast<ULONG>(status))+", Win32 "+std::to_string(error)+")"),Status(status),Error(error){}
    };
    // Bind the installed WinFsp Launch API. The caller owns the loaded module;
    // this adapter does not implement the launcher's named-pipe protocol.
    class Launcher
    {
        using StartFunction = LONG (*)(PWSTR,PWSTR,ULONG,PWSTR*,BOOLEAN,BOOLEAN,PULONG);
        using StopFunction = LONG (*)(PWSTR,PWSTR,PULONG);
        using InfoFunction = LONG (*)(PWSTR,PWSTR,PWSTR,PULONG,PULONG);
        using ListFunction = LONG (*)(PWSTR,PULONG,PULONG);
        StartFunction StartCall;
        StopFunction StopCall;
        InfoFunction InfoCall;
        ListFunction ListCall;
        std::wstring Executable;
        static constexpr std::wstring_view Prefix=L"NanaBox.GuestFiles.";

        template<class T> static T Import(HMODULE module,char const* name)
        {
            auto value=GetProcAddress(module,name);
            if(!value)throw std::runtime_error("The installed WinFsp does not provide the Launch API");
            return reinterpret_cast<T>(value);
        }
        static void Check(LONG status,ULONG error)
        {
            if(status<0||error)throw LauncherError(status,error);
        }
        static std::wstring Guid(std::wstring_view value)
        {
            if(value.size()==38&&value.front()==L'{'&&value.back()==L'}')value=value.substr(1,36);
            if(value.size()!=36)throw std::runtime_error("Expected a canonical GUID");
            bool nonzero=false;
            for(size_t i=0;i<value.size();++i)
            {
                auto c=value[i];
                if(i==8||i==13||i==18||i==23)
                {if(c!=L'-')throw std::runtime_error("Expected a canonical GUID");}
                else
                {
                    if(!((c>=L'0'&&c<=L'9')||(c>=L'a'&&c<=L'f')||(c>=L'A'&&c<=L'F')))
                        throw std::runtime_error("Expected a canonical GUID");
                    if(c!=L'0')nonzero=true;
                }
            }
            if(!nonzero)throw std::runtime_error("A nonzero GUID is required");
            return std::wstring(value);
        }
        static std::wstring Class(std::wstring_view profile)
        {return std::wstring(Prefix)+Guid(profile);}
        static bool Equal(std::wstring const& left,std::wstring const& right)
        {return CompareStringOrdinal(left.data(),static_cast<int>(left.size()),right.data(),static_cast<int>(right.size()),TRUE)==CSTR_EQUAL;}
        static std::vector<std::wstring> Strings(std::vector<wchar_t> const& buffer,ULONG bytes)
        {
            if(bytes%sizeof(wchar_t)||bytes>buffer.size()*sizeof(wchar_t))
                throw std::runtime_error("Invalid WinFsp Launcher response length");
            auto current=buffer.begin(),end=current+bytes/sizeof(wchar_t);
            std::vector<std::wstring> result;
            while(current!=end)
            {
                auto zero=std::find(current,end,L'\0');
                if(zero==end)throw std::runtime_error("Unterminated WinFsp Launcher response");
                if(zero==current)
                {
                    if(std::any_of(current,end,[](wchar_t c){return c!=0;}))
                        throw std::runtime_error("Invalid WinFsp Launcher terminator");
                    break;
                }
                result.emplace_back(current,zero);current=zero+1;
            }
            return result;
        }
        static std::wstring RegistryString(HKEY key,wchar_t const* name)
        {
            DWORD bytes=0;
            auto status=RegGetValueW(key,nullptr,name,RRF_RT_REG_SZ,nullptr,nullptr,&bytes);
            if(status!=ERROR_SUCCESS||bytes<sizeof(wchar_t)||bytes>65536||bytes%sizeof(wchar_t))
                throw std::runtime_error("Missing or invalid guest filesystem launcher registration");
            std::vector<wchar_t> text(bytes/sizeof(wchar_t));
            status=RegGetValueW(key,nullptr,name,RRF_RT_REG_SZ,nullptr,text.data(),&bytes);
            if(status!=ERROR_SUCCESS||bytes<sizeof(wchar_t)||bytes>text.size()*sizeof(wchar_t)||bytes%sizeof(wchar_t))
                throw std::runtime_error("Cannot read guest filesystem launcher registration");
            text.resize(bytes/sizeof(wchar_t));
            if(text.back()!=0)throw std::runtime_error("Unterminated guest filesystem launcher registration");
            auto zero=std::find(text.begin(),text.end(),L'\0');
            if(std::any_of(zero+1,text.end(),[](wchar_t c){return c!=0;}))
                throw std::runtime_error("Invalid guest filesystem launcher registration");
            return std::wstring(text.begin(),zero);
        }
        static void RequireCallerToken(bool processOnly=false)
        {
            struct Token {HANDLE Value=nullptr;~Token(){if(Value)CloseHandle(Value);}} token;
            if(processOnly)
            {
                if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token.Value))
                    throw std::runtime_error("Cannot query the filesystem process token");
            }
            else if(!OpenThreadToken(GetCurrentThread(),TOKEN_QUERY,TRUE,&token.Value))
            {
                if(GetLastError()!=ERROR_NO_TOKEN||!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token.Value))
                    throw std::runtime_error("Cannot query the filesystem caller token");
            }
            DWORD bytes=0;TOKEN_ELEVATION elevation{};TOKEN_TYPE type{};
            if(!GetTokenInformation(token.Value,TokenElevation,&elevation,sizeof(elevation),&bytes)||
                !GetTokenInformation(token.Value,TokenType,&type,sizeof(type),&bytes))
                throw std::runtime_error("Cannot query the filesystem caller token");
            if(elevation.TokenIsElevated)
                throw std::runtime_error("Start guest filesystem mounts from an unelevated caller context");
            if(type==TokenImpersonation)
            {
                SECURITY_IMPERSONATION_LEVEL level{};
                if(!GetTokenInformation(token.Value,TokenImpersonationLevel,&level,sizeof(level),&bytes)||level<SecurityImpersonation)
                    throw std::runtime_error("The filesystem caller cannot be impersonated safely");
            }
            if(GetTokenInformation(token.Value,TokenUser,nullptr,0,&bytes)||GetLastError()!=ERROR_INSUFFICIENT_BUFFER||bytes<sizeof(TOKEN_USER)||bytes>65536)
                throw std::runtime_error("Cannot query the filesystem caller identity");
            std::vector<BYTE> data(bytes);
            if(!GetTokenInformation(token.Value,TokenUser,data.data(),bytes,&bytes))
                throw std::runtime_error("Cannot query the filesystem caller identity");
            auto sid=reinterpret_cast<TOKEN_USER*>(data.data())->User.Sid;
            if(IsWellKnownSid(sid,WinLocalSystemSid)||IsWellKnownSid(sid,WinLocalServiceSid)||IsWellKnownSid(sid,WinNetworkServiceSid))
                throw std::runtime_error("A guest filesystem mount requires its actual user identity");
        }
        static void RequireCallerRegistration(std::wstring const& name,std::wstring const& executable)
        {
            // Match WinFsp's documented registry view on both native platforms.
            auto path=L"SOFTWARE\\WOW6432Node\\WinFsp\\Services\\"+name;
            struct Key {HKEY Value=nullptr;~Key(){if(Value)RegCloseKey(Value);}} key;
            if(RegOpenKeyExW(HKEY_LOCAL_MACHINE,path.c_str(),0,KEY_QUERY_VALUE|KEY_WOW64_64KEY,&key.Value)!=ERROR_SUCCESS)
                throw std::runtime_error("The guest filesystem profile is not registered");
            if(RegistryString(key.Value,L"RunAs")!=L".")
                throw std::runtime_error("Guest filesystem profiles must run as their caller");
            if(!Equal(RegistryString(key.Value,L"Executable"),executable))
                throw std::runtime_error("The guest filesystem profile uses a different executable");
        }
    public:
        struct Instance {std::wstring Profile,Id;};
        static std::wstring CanonicalId(std::wstring_view id){return Guid(id);}
        static std::wstring ProfileClassName(std::wstring_view id){return Class(id);}
        // A decoder's primary process token must be unprivileged, even when
        // an elevated management process can impersonate its caller safely.
        static void RequireDecoderContext(){RequireCallerToken(true);}
        explicit Launcher(HMODULE module,std::wstring expectedExecutable={}):
            StartCall(Import<StartFunction>(module,"FspLaunchStartEx")),
            StopCall(Import<StopFunction>(module,"FspLaunchStop")),
            InfoCall(Import<InfoFunction>(module,"FspLaunchGetInfo")),
            ListCall(Import<ListFunction>(module,"FspLaunchGetNameList")),Executable(std::move(expectedExecutable))
        {
            if(Executable.empty())
            {
                std::vector<wchar_t> image(32768);
                auto size=GetModuleFileNameW(nullptr,image.data(),static_cast<DWORD>(image.size()));
                if(!size||size>=image.size())throw std::runtime_error("Cannot locate the filesystem executable");
                Executable.assign(image.data(),size);
            }
        }
        void Start(std::wstring_view profile,std::wstring_view id,std::wstring const& target)const
        {
            auto name=Class(profile),instance=Guid(id);
            if(target.size()<2||target.size()>32700||
                !((target[0]>=L'A'&&target[0]<=L'Z')||(target[0]>=L'a'&&target[0]<=L'z'))||target[1]!=L':'||
                (target.size()>2&&(target.size()<4||target[2]!=L'\\'))||target.find_first_of(L"\r\n\"")!=std::wstring::npos||
                target.find(L'\0')!=std::wstring::npos)
                throw std::runtime_error("Choose a local drive or absolute local mount directory");
            RequireCallerToken();RequireCallerRegistration(name,Executable);
            if(target.size()==2)
            {
                auto drives=GetLogicalDrives();
                if(!drives)throw std::runtime_error("Cannot query the caller's drive mappings");
                auto letter=target[0]>=L'a'&&target[0]<=L'z'?target[0]-L'a':target[0]-L'A';
                if(drives&(1UL<<letter))throw std::runtime_error("The mount drive is already in use");
            }
            else
            {
                if(GetFileAttributesW(target.c_str())!=INVALID_FILE_ATTRIBUTES)
                    throw std::runtime_error("The mount directory already exists");
                auto error=GetLastError();
                if(error!=ERROR_FILE_NOT_FOUND&&error!=ERROR_PATH_NOT_FOUND)
                    throw std::runtime_error("Cannot inspect the mount directory");
            }
            auto argument=target;
            // A directory's final separator is optional. Removing it also
            // avoids closing-quote ambiguity in older launcher runtimes.
            while(argument.size()>3&&argument.back()==L'\\')argument.pop_back();
            PWSTR arguments[]={argument.data()};ULONG error=0;
            auto status=StartCall(name.data(),instance.data(),1,arguments,FALSE,TRUE,&error);
            Check(status,error);
        }
        void Stop(std::wstring_view profile,std::wstring_view id)const
        {
            auto name=Class(profile),instance=Guid(id);ULONG error=0;
            auto status=StopCall(name.data(),instance.data(),&error);Check(status,error);
        }
        bool Running(std::wstring_view profile,std::wstring_view id)const
        {
            auto name=Class(profile),instance=Guid(id);ULONG error=0;
            std::vector<wchar_t> buffer(32768);ULONG bytes=static_cast<ULONG>(buffer.size()*sizeof(wchar_t));
            auto status=InfoCall(name.data(),instance.data(),buffer.data(),&bytes,&error);
            if(status>=0&&(error==ERROR_FILE_NOT_FOUND||error==ERROR_NOT_FOUND))return false;
            Check(status,error);
            auto values=Strings(buffer,bytes);
            if(values.size()!=3||!Equal(values[0],name)||!Equal(values[1],instance))
                throw std::runtime_error("Unexpected WinFsp Launcher instance identity");
            return true;
        }
        std::vector<Instance> List()const
        {
            std::vector<wchar_t> buffer(32768);ULONG bytes=static_cast<ULONG>(buffer.size()*sizeof(wchar_t)),error=0;
            auto status=ListCall(buffer.data(),&bytes,&error);Check(status,error);
            auto values=Strings(buffer,bytes);
            if(values.size()%2)throw std::runtime_error("Invalid WinFsp Launcher instance list");
            std::vector<Instance> result;
            for(size_t i=0;i<values.size();i+=2)
            {
                if(values[i].size()<Prefix.size()||CompareStringOrdinal(values[i].data(),static_cast<int>(Prefix.size()),
                    Prefix.data(),static_cast<int>(Prefix.size()),TRUE)!=CSTR_EQUAL)continue;
                std::wstring profile,id;
                try
                {
                    profile=Guid(std::wstring_view(values[i]).substr(Prefix.size()));id=Guid(values[i+1]);
                }
                catch(std::runtime_error const&){continue;}
                try
                {
                    // GetNameList is global. Never expose another user's class
                    // merely because it has this prefix: ask the launcher ACL.
                    if(Running(profile,id))result.push_back({std::move(profile),std::move(id)});
                }
                catch(LauncherError const& e)
                {
                    if(e.Status<0||(e.Error!=ERROR_ACCESS_DENIED&&e.Error!=ERROR_FILE_NOT_FOUND&&e.Error!=ERROR_NOT_FOUND))throw;
                }
            }
            return result;
        }
    };
}
