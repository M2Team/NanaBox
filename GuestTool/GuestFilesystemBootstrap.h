// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemHosted.h"
#include <rpc.h>
#pragma comment(lib,"advapi32.lib")

namespace NanaBox::GuestFilesystemHosted
{
    struct BootstrapStatus
    {
        bool InstancePresent=false,Initialized=false,Completed=false;
        char const* Phase()const noexcept
        {
            return !InstancePresent?"NotRunning":Completed?"Completed":Initialized?"Initialized":"Starting";
        }
    };
    inline bool BootstrapExists(HMODULE module,std::wstring& name,std::wstring& id)
    {
        using Info=LONG(*)(PWSTR,PWSTR,PWSTR,PULONG,PULONG);
        auto info=reinterpret_cast<Info>(::GetProcAddress(module,"FspLaunchGetInfo"));
        if(!info)throw Failure("WinFsp Launcher status is unavailable",ERROR_PROC_NOT_FOUND);
        std::vector<wchar_t> reply(32768);ULONG bytes=static_cast<ULONG>(reply.size()*sizeof(wchar_t)),error=0;
        auto status=info(name.data(),id.data(),reply.data(),&bytes,&error);
        if(status>=0&&(error==ERROR_NOT_FOUND||error==ERROR_FILE_NOT_FOUND))return false;
        if(status<0||error)throw WinFsp::LauncherError(status,error);
        return true;
    }
    // Advisory initialization state, never a permission or namespace proof.
    // Only SYSTEM-owned manual-reset result events may be sampled. In
    // particular, waiting on Busy or Stop would consume another request's
    // auto-reset notification and is deliberately excluded.
    inline BootstrapStatus QueryBootstrap(HMODULE module,std::wstring_view profile,std::wstring_view instance)
    {
        WinFsp::Launcher::RequireDecoderContext();
        auto name=WinFsp::GuestProfiles::HostedClassName(profile,WinFsp::HostedProfileRole::Bootstrap),id=Guid(instance);
        (void)WinFsp::GuestProfiles::HostedExecutable(profile,WinFsp::HostedProfileRole::Bootstrap);
        Handle token;if(!::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY,&token.Value))throw Failure("Cannot identify status caller",::GetLastError());
        Arguments args;args.Profile=Guid(profile);args.Instance=id;args.User=Sid(token.Value);
        BootstrapStatus result;
        if(!BootstrapExists(module,name,id))return result;
        result.InstancePresent=true;
        auto sample=[&](wchar_t const* role)
        {
            Handle event;
            try {event=OwnerEvent(args,role,false);}
            catch(Failure const& failure){if(failure.Code==ERROR_FILE_NOT_FOUND)return false;throw;}
            auto wait=::WaitForSingleObject(event.Value,0);
            if(wait==WAIT_OBJECT_0)return true;
            if(wait==WAIT_TIMEOUT)return false;
            throw Failure("Cannot inspect filesystem initialization",::GetLastError());
        };
        result.Initialized=sample(L"Initialized");result.Completed=sample(L"Completed");
        // A disappearing Launcher instance supersedes an earlier sample.
        // Reused identifiers still make this a snapshot, not an epoch binding.
        if(!BootstrapExists(module,name,id))return {};
        return result;
    }
    inline std::atomic<HANDLE> BootstrapStop{nullptr};
    inline BOOL WINAPI BootstrapConsole(DWORD code)
    {
        if(code!=CTRL_C_EVENT&&code!=CTRL_BREAK_EVENT&&code!=CTRL_CLOSE_EVENT&&code!=CTRL_LOGOFF_EVENT&&code!=CTRL_SHUTDOWN_EVENT)return FALSE;
        auto event=BootstrapStop.load();return event&&::SetEvent(event)?TRUE:FALSE;
    }
    inline void StartBootstrap(HMODULE module,std::wstring_view profile,std::wstring_view instance,std::wstring const& mount)
    {
        WinFsp::Launcher::RequireDecoderContext();
        if(mount!=L"*"&&(mount.size()!=2||mount[0]<L'A'||mount[0]>L'Z'||mount[1]!=L':'))throw Failure("Invalid hosted mount",ERROR_INVALID_PARAMETER);
        auto name=WinFsp::GuestProfiles::HostedClassName(profile,WinFsp::HostedProfileRole::Bootstrap),id=Guid(instance);
        auto executable=WinFsp::GuestProfiles::HostedExecutable(profile,WinFsp::HostedProfileRole::Bootstrap);
        if(::_wcsicmp(executable.c_str(),Image(::GetCurrentProcess()).c_str()))throw Failure("The hosted bootstrap uses a different helper");
        auto pin=WinFsp::GuestProfiles(module,executable).PinExecutable();
        using Start=LONG(*)(PWSTR,PWSTR,ULONG,PWSTR*,BOOLEAN,BOOLEAN,PULONG);
        auto start=reinterpret_cast<Start>(::GetProcAddress(module,"FspLaunchStartEx"));if(!start)throw Failure("WinFsp Launcher start is unavailable",ERROR_PROC_NOT_FOUND);
        auto target=mount;PWSTR arguments[]{target.data(),id.data()};ULONG error=0;
        auto status=start(name.data(),id.data(),2,arguments,FALSE,TRUE,&error);
        if(status<0||error)throw WinFsp::LauncherError(status,error);
    }
    inline DWORD StopBootstrap(HMODULE module,std::wstring_view profile,std::wstring_view instance,DWORD timeout=10000)
    {
        if(!timeout||timeout==INFINITE)throw Failure("A bounded unmount timeout is required",ERROR_INVALID_PARAMETER);
        WinFsp::Launcher::RequireDecoderContext();
        auto name=WinFsp::GuestProfiles::HostedClassName(profile,WinFsp::HostedProfileRole::Bootstrap),id=Guid(instance);
        (void)WinFsp::GuestProfiles::HostedExecutable(profile,WinFsp::HostedProfileRole::Bootstrap);
        if(!BootstrapExists(module,name,id))return ERROR_SUCCESS;
        Handle token;if(!::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY,&token.Value))throw Failure("Cannot identify unmount caller",::GetLastError());
        Arguments args;args.Instance=id;args.Profile=Guid(profile);args.User=Sid(token.Value);
        auto stop=OwnerEvent(args,L"Stop",false);
        Handle busy,completed;
        try {busy=OwnerEvent(args,L"Busy",false);completed=OwnerEvent(args,L"Completed",false);}
        catch(Failure const& failure)
        {
            if(failure.Code!=ERROR_FILE_NOT_FOUND)throw;
            if(!::SetEvent(stop.Value))throw Failure("Cannot cancel filesystem startup",::GetLastError());
            return ERROR_IO_PENDING;
        }
        // Consume an earlier auto-reset refusal, without gaining state-event
        // modification rights. The SYSTEM host owns all result notifications.
        (void)::WaitForSingleObject(busy.Value,0);
        if(!::SetEvent(stop.Value))throw Failure("Cannot request filesystem unmount",::GetLastError());
        HANDLE events[]{completed.Value,busy.Value};
        auto wait=::WaitForMultipleObjects(2,events,FALSE,timeout);
        if(wait==WAIT_OBJECT_0)return ERROR_SUCCESS;
        if(wait==WAIT_OBJECT_0+1)return ERROR_BUSY;
        if(wait==WAIT_TIMEOUT)return ERROR_TIMEOUT;
        throw Failure("Cannot observe filesystem unmount",::GetLastError());
    }
    inline int RunBootstrap(int argc,wchar_t** argv,HMODULE module)
    {
        auto args=Arguments::Parse(argc,argv);if(args.Host)throw Failure("Expected a bootstrap entry",ERROR_INVALID_PARAMETER);
        WinFsp::Launcher::RequireDecoderContext();
        Handle token;if(!::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY,&token.Value))throw Failure("Cannot identify bootstrap",::GetLastError());
        RequireSessionZero(::GetCurrentProcess(),token.Value);
        BOOL job=FALSE;
        if(Sid(token.Value)!=args.User||!::IsProcessInJob(::GetCurrentProcess(),nullptr,&job)||!job)throw Failure("An owned Launcher bootstrap is required");
        auto executable=WinFsp::GuestProfiles::HostedExecutable(args.Profile,WinFsp::HostedProfileRole::Bootstrap);
        if(::_wcsicmp(executable.c_str(),Image(::GetCurrentProcess()).c_str()))throw Failure("Unexpected bootstrap executable");
        auto selfPin=WinFsp::GuestProfiles(module,executable).PinExecutable();
        // Validate the protected host registration and its LocalSystem role.
        // The runtime host directory intentionally denies ordinary accounts.
        // Its SYSTEM entry pins its own executable and desktop helper; asking
        // this user bootstrap to open those files would require broadening the
        // service store ACL. The rendezvous below authenticates SYSTEM/session0.
        (void)WinFsp::GuestProfiles::HostedExecutable(args.Profile,WinFsp::HostedProfileRole::Host);
        auto stop=OwnerEvent(args,L"Stop",true);
        HANDLE retained=nullptr;
        if(!::DuplicateHandle(::GetCurrentProcess(),stop.Value,::GetCurrentProcess(),&retained,EVENT_MODIFY_STATE,FALSE,0))throw Failure("Cannot retain bootstrap stop control",::GetLastError());
        BootstrapStop.store(retained);
        if(!::SetConsoleCtrlHandler(BootstrapConsole,TRUE))throw Failure("Cannot observe bootstrap stop",::GetLastError());
        using Start=LONG(*)(PWSTR,PWSTR,ULONG,PWSTR*,BOOLEAN,BOOLEAN,PULONG);
        auto start=reinterpret_cast<Start>(::GetProcAddress(module,"FspLaunchStartEx"));if(!start)throw Failure("WinFsp Launcher start is unavailable",ERROR_PROC_NOT_FOUND);
        auto name=WinFsp::GuestProfiles::HostedClassName(args.Profile,WinFsp::HostedProfileRole::Host);
        PWSTR arguments[]{args.Instance.data(),args.Mount.data(),args.Instance.data()};ULONG error=0;
        auto status=start(name.data(),args.Instance.data(),3,arguments,FALSE,FALSE,&error);
        if(status<0||error)throw WinFsp::LauncherError(status,error);
        Handle pipe;auto deadline=::GetTickCount64()+30000;
        for(;;)
        {
            pipe.Value=::CreateFileW(args.Pipe().c_str(),GENERIC_READ|FILE_WRITE_DATA,0,nullptr,OPEN_EXISTING,
                FILE_FLAG_OVERLAPPED|SECURITY_SQOS_PRESENT|SECURITY_IDENTIFICATION,nullptr);
            if(pipe.Value!=INVALID_HANDLE_VALUE)break;
            auto code=::GetLastError();auto now=::GetTickCount64();
            if(now>=deadline)throw Failure("The filesystem host did not accept its bootstrap",ERROR_TIMEOUT);
            if(code==ERROR_PIPE_BUSY)::WaitNamedPipeW(args.Pipe().c_str(),250);
            else if(code==ERROR_FILE_NOT_FOUND)::Sleep(100);
            else throw Failure("Cannot connect to filesystem host",code);
        }
        // Match the official Launch API trust model: authenticate the kernel
        // pipe owner as SYSTEM, without requesting access to its primary token.
        PSID owner=nullptr;Local security;
        auto check=::GetSecurityInfo(pipe.Value,SE_KERNEL_OBJECT,OWNER_SECURITY_INFORMATION,&owner,nullptr,nullptr,nullptr,
            reinterpret_cast<PSECURITY_DESCRIPTOR*>(&security.Value));
        ULONG session=MAXDWORD;
        if(check||!owner||!::IsWellKnownSid(owner,WinLocalSystemSid)||!::GetNamedPipeServerSessionId(pipe.Value,&session)||session!=0)
            throw Failure("The filesystem rendezvous is not owned by session-zero SYSTEM");
        Handle event(::CreateEventW(nullptr,TRUE,FALSE,nullptr));if(!event.Value)throw Failure("Cannot observe bootstrap handoff",::GetLastError());
        BYTE marker=0;DWORD transferred=0;OVERLAPPED operation{};operation.hEvent=event.Value;
        if(!::WriteFile(pipe.Value,&marker,1,&transferred,&operation))
        {
            auto code=::GetLastError();if(code!=ERROR_IO_PENDING)throw Failure("Cannot establish bootstrap identity",code);
            auto now=::GetTickCount64();auto remaining=now<deadline?static_cast<DWORD>(deadline-now):0;
            auto wait=::WaitForSingleObject(event.Value,remaining);
            if(wait!=WAIT_OBJECT_0)
            {
                ::CancelIoEx(pipe.Value,&operation);DWORD ignored=0;::GetOverlappedResult(pipe.Value,&operation,&ignored,TRUE);
                throw Failure("Bootstrap identity handoff timed out",ERROR_TIMEOUT);
            }
            if(!::GetOverlappedResult(pipe.Value,&operation,&transferred,FALSE))throw Failure("Bootstrap identity handoff failed",::GetLastError());
        }
        if(transferred!=1)throw Failure("Incomplete bootstrap identity handoff",ERROR_INVALID_DATA);
        auto eventDeadline=::GetTickCount64()+30000;
        auto openState=[&](wchar_t const* role)
        {
            for(;;)
            {
                try{return OwnerEvent(args,role,false);}
                catch(Failure const& error)
                {
                    if(error.Code!=ERROR_FILE_NOT_FOUND)throw;
                    if(!::PeekNamedPipe(pipe.Value,nullptr,0,nullptr,nullptr,nullptr))throw Failure("The filesystem host exited before initialization",ERROR_PROCESS_ABORTED);
                    if(::GetTickCount64()>=eventDeadline)throw Failure("The filesystem host did not publish controls",ERROR_TIMEOUT);
                    ::Sleep(100);
                }
            }
        };
        auto ready=openState(L"Initialized"),completed=openState(L"Completed");
        // The host retains the connection for its entire lifetime and writes no
        // data. EOF is the OS-owned lifetime signal, not a custom control stream.
        ::ResetEvent(event.Value);operation={};operation.hEvent=event.Value;marker=255;
        auto read=::ReadFile(pipe.Value,&marker,1,&transferred,&operation);auto code=read?ERROR_SUCCESS : ::GetLastError();
        if(read)throw Failure("Unexpected bootstrap response",ERROR_INVALID_DATA);
        if(code==ERROR_IO_PENDING)
        {
            HANDLE events[]{event.Value,ready.Value};auto wait=::WaitForMultipleObjects(2,events,FALSE,90000);
            if(wait==WAIT_OBJECT_0+1)wait=::WaitForSingleObject(event.Value,INFINITE);
            if(wait!=WAIT_OBJECT_0)
            {
                ::SetEvent(stop.Value);::CancelIoEx(pipe.Value,&operation);DWORD ignored=0;::GetOverlappedResult(pipe.Value,&operation,&ignored,TRUE);
                throw Failure("The filesystem host did not initialize",wait==WAIT_TIMEOUT?ERROR_TIMEOUT : ::GetLastError());
            }
            if(::GetOverlappedResult(pipe.Value,&operation,&transferred,FALSE))throw Failure("Unexpected bootstrap response",ERROR_INVALID_DATA);
            code=::GetLastError();
        }
        if(code!=ERROR_BROKEN_PIPE&&code!=ERROR_PIPE_NOT_CONNECTED&&code!=ERROR_NO_DATA)throw Failure("Bootstrap lifetime observation failed",code);
        return ::WaitForSingleObject(completed.Value,0)==WAIT_OBJECT_0?0:ERROR_PROCESS_ABORTED;
    }
}
