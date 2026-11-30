// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "WinFspGuestProfile.h"
#include <atomic>
#include <utility>

namespace NanaBox::GuestFilesystemHosted
{
    class Failure : public std::runtime_error
    {
    public:
        DWORD Code;
        Failure(char const* text,DWORD code=ERROR_ACCESS_DENIED):std::runtime_error(text),Code(code){}
    };
    struct Handle
    {
        HANDLE Value=nullptr;
        Handle()=default;
        explicit Handle(HANDLE value):Value(value){}
        ~Handle(){if(Value&&Value!=INVALID_HANDLE_VALUE)::CloseHandle(Value);}
        Handle(Handle&& other)noexcept:Value(std::exchange(other.Value,nullptr)){}
        Handle& operator=(Handle&& other)noexcept
        {if(this!=&other){if(Value&&Value!=INVALID_HANDLE_VALUE)::CloseHandle(Value);Value=std::exchange(other.Value,nullptr);}return *this;}
        Handle(Handle const&)=delete;
        Handle& operator=(Handle const&)=delete;
    };
    struct Local
    {
        void* Value=nullptr;
        ~Local(){::LocalFree(Value);}
    };
    inline std::wstring Guid(std::wstring_view value)
    {
        auto result=WinFsp::Launcher::CanonicalId(value);
        for(auto& c:result)if(c>=L'A'&&c<=L'F')c=static_cast<wchar_t>(c+L'a'-L'A');
        return result;
    }
    inline std::wstring Sid(HANDLE token)
    {
        DWORD bytes=0;::GetTokenInformation(token,TokenUser,nullptr,0,&bytes);
        if(::GetLastError()!=ERROR_INSUFFICIENT_BUFFER||bytes<sizeof(TOKEN_USER)||bytes>65536)throw Failure("Cannot identify hosted token");
        std::vector<BYTE> data(bytes);
        if(!::GetTokenInformation(token,TokenUser,data.data(),bytes,&bytes))throw Failure("Cannot identify hosted token",::GetLastError());
        Local text;if(!::ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(data.data())->User.Sid,reinterpret_cast<LPWSTR*>(&text.Value)))
            throw Failure("Cannot encode hosted token",::GetLastError());
        return static_cast<wchar_t*>(text.Value);
    }
    inline std::wstring Image(HANDLE process)
    {
        std::wstring result(32768,L'\0');DWORD size=static_cast<DWORD>(result.size());
        if(!::QueryFullProcessImageNameW(process,0,result.data(),&size)||!size)throw Failure("Cannot identify hosted process",::GetLastError());
        result.resize(size);return result;
    }
    inline void RequireSessionZero(HANDLE process,HANDLE token)
    {
        DWORD session=MAXDWORD,tokenSession=MAXDWORD,bytes=0;
        if(!::ProcessIdToSessionId(::GetProcessId(process),&session)||session!=0||
            !::GetTokenInformation(token,TokenSessionId,&tokenSession,sizeof(tokenSession),&bytes)||tokenSession!=0)
            throw Failure("A session-zero hosted process is required");
    }
    inline void RequireSystem()
    {
        Handle token;if(!::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY,&token.Value))throw Failure("Cannot identify hosted process",::GetLastError());
        RequireSessionZero(::GetCurrentProcess(),token.Value);
        if(Sid(token.Value)!=L"S-1-5-18")throw Failure("The filesystem host requires SYSTEM");
        Handle thread;
        if(::OpenThreadToken(::GetCurrentThread(),TOKEN_QUERY,TRUE,&thread.Value)||::GetLastError()!=ERROR_NO_TOKEN)
            throw Failure("The filesystem host cannot impersonate during setup");
    }
    struct Arguments
    {
        bool Host=false;
        std::wstring Profile,Managed,Root,Service,User,Mount,Instance,Rendezvous;
        static Arguments Parse(int argc,wchar_t** argv)
        {
            if(!argv||argc<2)throw Failure("Missing hosted arguments",ERROR_INVALID_PARAMETER);
            Arguments result;
            auto mode=std::wstring_view(argv[1]);
            if(mode!=L"--guest-bootstrap"&&mode!=L"--guest-broker-host")throw Failure("Invalid hosted mode",ERROR_INVALID_PARAMETER);
            result.Host=mode==L"--guest-broker-host";
            if(argc!=(result.Host?16:14))throw Failure("Invalid hosted argument count",ERROR_INVALID_PARAMETER);
            result.Profile=Guid(argv[2]);result.Managed=Guid(argv[3]);
            std::vector<std::wstring> seen;
            for(int i=4;i<argc;i+=2)
            {
                std::wstring key(argv[i]),value(argv[i+1]);
                if(std::find(seen.begin(),seen.end(),key)!=seen.end())throw Failure("Duplicate hosted option",ERROR_INVALID_PARAMETER);
                seen.push_back(key);
                if(key==L"--runtime-root")result.Root=value;
                else if(key==L"--runtime-service")result.Service=value;
                else if(key==L"--owner-sid")result.User=value;
                else if(key==L"--mount")result.Mount=value;
                else if(key==L"--instance")result.Instance=Guid(value);
                else if(result.Host&&key==L"--bootstrap")result.Rendezvous=Guid(value);
                else throw Failure("Unknown hosted option",ERROR_INVALID_PARAMETER);
            }
            if(result.Root.size()<4||result.Root.size()>16000||result.Root[1]!=L':'||result.Root[2]!=L'\\'||
                !((result.Root[0]>=L'A'&&result.Root[0]<=L'Z')||(result.Root[0]>=L'a'&&result.Root[0]<=L'z'))||
                result.Root.find_first_of(L"\r\n\"")!=std::wstring::npos||result.Root.find(L'\0')!=std::wstring::npos)
                throw Failure("Invalid runtime store directory",ERROR_INVALID_PARAMETER);
            auto path=std::filesystem::path(result.Root).lexically_normal();
            if(!path.is_absolute()||path==path.root_path())throw Failure("Invalid runtime store directory",ERROR_INVALID_PARAMETER);
            result.Root=path.wstring();
            if((result.Service!=L"NanaBox.Runtime"&&result.Service.rfind(L"NanaBox.Runtime.Test-",0)!=0)||result.Service.size()>128||
                std::any_of(result.Service.begin(),result.Service.end(),[](wchar_t c){return !((c>=L'a'&&c<=L'z')||(c>=L'A'&&c<=L'Z')||
                    (c>=L'0'&&c<=L'9')||c==L'.'||c==L'-');}))throw Failure("Invalid runtime service",ERROR_INVALID_PARAMETER);
            Local sid,text;
            if((result.User.rfind(L"S-1-5-21-",0)!=0&&result.User.rfind(L"S-1-12-1-",0)!=0)||
                !::ConvertStringSidToSidW(result.User.c_str(),&sid.Value)||!::IsValidSid(sid.Value)||
                !::ConvertSidToStringSidW(sid.Value,reinterpret_cast<LPWSTR*>(&text.Value))||result.User!=static_cast<wchar_t*>(text.Value))
                throw Failure("Invalid hosted user",ERROR_INVALID_PARAMETER);
            if(result.Mount!=L"*"&&(result.Mount.size()!=2||result.Mount[0]<L'A'||result.Mount[0]>L'Z'||result.Mount[1]!=L':'))
                throw Failure("Choose automatic mounting or an unused drive letter",ERROR_INVALID_PARAMETER);
            if(result.Instance.empty()||(result.Host&&result.Rendezvous.empty()))throw Failure("Missing hosted instance",ERROR_INVALID_PARAMETER);
            return result;
        }
        std::wstring Pipe()const{return L"\\\\.\\pipe\\NanaBox.GuestBootstrap."+(Host?Rendezvous:Instance);}
        std::wstring Event(wchar_t const* role)const{return std::wstring(L"Global\\NanaBox.GuestBootstrap.")+role+L"."+(Host?Rendezvous:Instance);}
    };
    inline Handle OwnerEvent(Arguments const& args,wchar_t const* role,bool create,bool manualReset=false)
    {
        auto name=args.Event(role);Handle result;
        auto roleName=std::wstring_view(role);
        bool state=roleName!=L"Stop";
        if(state&&roleName!=L"Initialized"&&roleName!=L"Busy"&&roleName!=L"Completed")throw Failure("Invalid hosted event role",ERROR_INVALID_PARAMETER);
        if(create)
        {
            if(state)RequireSystem();
            auto sddl=state?L"O:SYG:SYD:P(A;;GA;;;SY)(A;;0x00120000;;;"+args.User+L")":
                L"O:"+args.User+L"D:P(A;;GA;;;SY)(A;;0x00120002;;;"+args.User+L")";
            Local security;
            if(!::ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(),SDDL_REVISION_1,&security.Value,nullptr))
                throw Failure("Cannot protect hosted event",::GetLastError());
            SECURITY_ATTRIBUTES attributes{sizeof(attributes),security.Value,FALSE};
            result.Value=::CreateEventExW(&attributes,name.c_str(),manualReset?CREATE_EVENT_MANUAL_RESET:0,
                SYNCHRONIZE|READ_CONTROL|EVENT_MODIFY_STATE);auto code=::GetLastError();
            if(!result.Value)throw Failure("Cannot create hosted event",code);
            if(code==ERROR_ALREADY_EXISTS)throw Failure("Hosted event already exists",code);
        }
        else
        {
            result.Value=::OpenEventW(SYNCHRONIZE|READ_CONTROL|(state?0:EVENT_MODIFY_STATE),FALSE,name.c_str());
            if(!result.Value)throw Failure("Cannot open hosted event",::GetLastError());
            PSID owner=nullptr;PACL acl=nullptr;Local storage,user;
            if(!::ConvertStringSidToSidW(args.User.c_str(),&user.Value))throw Failure("Invalid hosted user");
            auto status=::GetSecurityInfo(result.Value,SE_KERNEL_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,
                &owner,nullptr,&acl,nullptr,reinterpret_cast<PSECURITY_DESCRIPTOR*>(&storage.Value));
            if(status||!owner||!acl||(state?!::IsWellKnownSid(owner,WinLocalSystemSid):!::EqualSid(owner,user.Value)))
                throw Failure("Unexpected hosted event owner");
            for(DWORD i=0;i<acl->AceCount;++i)
            {
                void* value=nullptr;if(!::GetAce(acl,i,&value))throw Failure("Invalid hosted event ACL");
                auto header=static_cast<ACE_HEADER*>(value);
                if(header->AceType!=ACCESS_ALLOWED_ACE_TYPE)throw Failure("Unexpected hosted event ACL");
                auto allow=static_cast<ACCESS_ALLOWED_ACE*>(value);
                if(::EqualSid(&allow->SidStart,user.Value))
                {
                    DWORD mask=allow->Mask;
                    GENERIC_MAPPING mapping{READ_CONTROL|0x0001,READ_CONTROL|EVENT_MODIFY_STATE,
                        READ_CONTROL|SYNCHRONIZE,EVENT_ALL_ACCESS};::MapGenericMask(&mask,&mapping);
                    auto allowed=static_cast<DWORD>(SYNCHRONIZE|READ_CONTROL|(state?0:EVENT_MODIFY_STATE));
                    if(mask&~allowed)throw Failure("Unexpected hosted event user rights");
                }
                else if(!::IsWellKnownSid(&allow->SidStart,WinLocalSystemSid))throw Failure("Unexpected hosted event principal");
            }
        }
        return result;
    }
    struct BootstrapIdentity {Handle Process,Token,Connection;};
    inline BootstrapIdentity AcceptBootstrap(Arguments const& args,std::wstring const& executable,DWORD timeout=30000)
    {
        if(!timeout||timeout==INFINITE)throw Failure("A bounded bootstrap timeout is required",ERROR_INVALID_PARAMETER);
        Local security;auto sddl=L"O:SYG:SYD:P(A;;GA;;;SY)(A;;0x12008b;;;"+args.User+L")";
        if(!::ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(),SDDL_REVISION_1,&security.Value,nullptr))throw Failure("Cannot protect bootstrap rendezvous",::GetLastError());
        SECURITY_ATTRIBUTES attributes{sizeof(attributes),security.Value,FALSE};
        Handle pipe(::CreateNamedPipeW(args.Pipe().c_str(),PIPE_ACCESS_DUPLEX|FILE_FLAG_FIRST_PIPE_INSTANCE|FILE_FLAG_OVERLAPPED,
            PIPE_TYPE_BYTE|PIPE_WAIT|PIPE_REJECT_REMOTE_CLIENTS,1,0,0,timeout,&attributes));
        if(pipe.Value==INVALID_HANDLE_VALUE)throw Failure("Cannot create bootstrap rendezvous",::GetLastError());
        Handle event(::CreateEventW(nullptr,TRUE,FALSE,nullptr));if(!event.Value)throw Failure("Cannot observe bootstrap rendezvous",::GetLastError());
        auto deadline=::GetTickCount64()+timeout;
        OVERLAPPED operation{};operation.hEvent=event.Value;
        if(!::ConnectNamedPipe(pipe.Value,&operation))
        {
            auto code=::GetLastError();
            if(code!=ERROR_PIPE_CONNECTED)
            {
                if(code!=ERROR_IO_PENDING)throw Failure("Cannot accept bootstrap rendezvous",code);
                auto wait=::WaitForSingleObject(event.Value,timeout);
                if(wait!=WAIT_OBJECT_0)
                {
                    ::CancelIoEx(pipe.Value,&operation);
                    DWORD ignored=0;::GetOverlappedResult(pipe.Value,&operation,&ignored,TRUE);
                    throw Failure("Bootstrap rendezvous did not complete",wait==WAIT_TIMEOUT?ERROR_TIMEOUT : ::GetLastError());
                }
                DWORD ignored=0;if(!::GetOverlappedResult(pipe.Value,&operation,&ignored,FALSE))throw Failure("Bootstrap rendezvous failed",::GetLastError());
            }
        }
        ULONG pid=0;if(!::GetNamedPipeClientProcessId(pipe.Value,&pid)||!pid)throw Failure("Cannot identify bootstrap client",::GetLastError());
        BootstrapIdentity identity;identity.Process.Value=::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,pid);
        if(!identity.Process.Value||::WaitForSingleObject(identity.Process.Value,0)!=WAIT_TIMEOUT||
            !::OpenProcessToken(identity.Process.Value,TOKEN_QUERY|TOKEN_DUPLICATE,&identity.Token.Value))throw Failure("Cannot retain bootstrap identity",::GetLastError());
        RequireSessionZero(identity.Process.Value,identity.Token.Value);
        if(Sid(identity.Token.Value)!=args.User||::_wcsicmp(Image(identity.Process.Value).c_str(),executable.c_str()))throw Failure("Unexpected bootstrap identity");
        // ImpersonateNamedPipeClient authenticates the last message read.
        // One fixed byte establishes that OS security context; no request,
        // identity, guest path or length-framed protocol is accepted here.
        BYTE marker=255;DWORD transferred=0;
        ::ResetEvent(event.Value);operation={};operation.hEvent=event.Value;
        if(!::ReadFile(pipe.Value,&marker,1,&transferred,&operation))
        {
            auto code=::GetLastError();if(code!=ERROR_IO_PENDING)throw Failure("Cannot authenticate bootstrap message",code);
            auto now=::GetTickCount64();auto remaining=now<deadline?static_cast<DWORD>(deadline-now):0;
            auto wait=::WaitForSingleObject(event.Value,remaining);
            if(wait!=WAIT_OBJECT_0)
            {
                ::CancelIoEx(pipe.Value,&operation);DWORD ignored=0;::GetOverlappedResult(pipe.Value,&operation,&ignored,TRUE);
                throw Failure("Bootstrap authentication timed out",wait==WAIT_TIMEOUT?ERROR_TIMEOUT : ::GetLastError());
            }
            if(!::GetOverlappedResult(pipe.Value,&operation,&transferred,FALSE))throw Failure("Cannot authenticate bootstrap message",::GetLastError());
        }
        if(transferred!=1||marker!=0)throw Failure("Invalid bootstrap authentication marker",ERROR_INVALID_DATA);
        if(!::ImpersonateNamedPipeClient(pipe.Value))throw Failure("Cannot authenticate bootstrap subject",::GetLastError());
        struct Revert {~Revert(){if(!::RevertToSelf())::TerminateProcess(::GetCurrentProcess(),ERROR_CANNOT_IMPERSONATE);}} revert;
        Handle subject;if(!::OpenThreadToken(::GetCurrentThread(),TOKEN_QUERY,TRUE,&subject.Value)||Sid(subject.Value)!=args.User)
            throw Failure("Bootstrap subject does not match its process");
        identity.Connection=std::move(pipe);
        return identity;
    }
}
