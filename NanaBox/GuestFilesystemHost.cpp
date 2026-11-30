// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../GuestTool/GuestFilesystemBrokerSession.h"
#include "../GuestTool/GuestFilesystemHosted.h"
#include "../GuestTool/GuestFilesystemSessionSupport.h"
#include "../GuestTool/GuestFilesystemWinFspStartupAccess.h"
#include "GuestFilesystemHost.h"
#include "RuntimeService.h"
#include "GuestFilesystemHostStatus.h"
#include <winrt/base.h>
#include <optional>
#include <cstdio>

namespace
{
    using namespace NanaBox::GuestFilesystemRpc;
    using namespace NanaBox::GuestFilesystemHosted;
    std::atomic<HANDLE> StopTarget{nullptr};
    BOOL WINAPI StopConsole(DWORD code)
    {
        if(code!=CTRL_C_EVENT&&code!=CTRL_BREAK_EVENT&&code!=CTRL_CLOSE_EVENT&&code!=CTRL_LOGOFF_EVENT&&code!=CTRL_SHUTDOWN_EVENT)return FALSE;
        auto event=StopTarget.load();return event&&::SetEvent(event)?TRUE:FALSE;
    }
    NBGFS_STATUS State(nlohmann::json const& value)
    {
        auto result=NanaBox::GuestFilesystemStatusFromBinding(value);
        Broker::ValidateApproved(result);return result;
    }
}
int NanaBox::RunGuestFilesystemHost(int Count,wchar_t** Values) noexcept
{
    std::atomic<char const*> stage{"argument validation"};
    auto failed=[&](DWORD code)noexcept
    {
        if(!code)code=ERROR_GEN_FAILURE;
        // Fixed stage names and numeric codes only. Do not log the profile,
        // account, guest alias, filesystem path, or request contents.
        std::fprintf(stderr,"Guest filesystem host failed at %s: 0x%08lX\n",stage.load(),code);
        std::fflush(stderr);
        // Launcher-owned processes may have no readable stderr. Retain the
        // same bounded, host-authored stage/code in the local Application log;
        // no profile, account, alias, path or guest-provided text is included.
        auto source=::RegisterEventSourceW(nullptr,L"NanaBox.GuestFilesystem");
        if(source)
        {
            char message[256]{};
            std::snprintf(message,sizeof(message),"Guest filesystem host failed at %.160s: 0x%08lX (process %lu)",
                stage.load(),code,::GetCurrentProcessId());
            char const* strings[]{message};
            (void)::ReportEventA(source,EVENTLOG_ERROR_TYPE,0,1001,nullptr,1,0,strings,nullptr);
            (void)::DeregisterEventSource(source);
        }
        return static_cast<int>(code);
    };
    try
    {
        auto args=Arguments::Parse(Count,Values);if(!args.Host)throw Failure("Expected a hosted broker entry",ERROR_INVALID_PARAMETER);
        stage="SYSTEM context";
        RequireSystem();
        stage="protected executable validation";
        auto host=WinFsp::GuestProfiles::HostedExecutable(args.Profile,WinFsp::HostedProfileRole::Host);
        if(::_wcsicmp(Image(::GetCurrentProcess()).c_str(),host.c_str()))throw Failure("Unexpected hosted broker image");
        auto hostPin=WinFsp::GuestProfiles(nullptr,host).PinExecutable();
        auto bootstrap=WinFsp::GuestProfiles::HostedExecutable(args.Profile,WinFsp::HostedProfileRole::Bootstrap);
        auto image=WinFsp::GuestProfiles(nullptr,bootstrap).PinExecutable();
        auto desktopPath=(std::filesystem::path(host).parent_path()/L"NanaBox.DesktopHost.exe").wstring();
        auto desktopImage=WinFsp::GuestProfiles(nullptr,desktopPath).PinExecutable();
        stage="bootstrap authentication";
        auto identity=AcceptBootstrap(args,image.Path());
        stage="owner controls";
        auto stop=OwnerEvent(args,L"Stop",false),ready=OwnerEvent(args,L"Initialized",true,true),busy=OwnerEvent(args,L"Busy",true);
        auto completed=OwnerEvent(args,L"Completed",true,true);
        // Desktop creation runs in its own minimal SYSTEM process. This broker
        // does not switch its station and can retain its normal loader threads.
        std::optional<BrokerSession::PreparedIsolation> isolation;
        stage="private desktop preparation";
        try {isolation.emplace(BrokerSession::PrepareIsolation(identity.Token.Value,std::move(desktopImage),identity.Process.Value,stop.Value));}
        catch(Error const& error)
        {
            if(error.Code!=ERROR_CANCELLED)throw;
            if(!::SetEvent(completed.Value))throw Failure("Cannot publish canceled filesystem startup",::GetLastError());
            return ERROR_SUCCESS;
        }
        // The GUI executable attaches only in this dedicated headless mode.
        // Event-based owner control remains usable if no console is available.
        stage="console controls";
        if(::AttachConsole(ATTACH_PARENT_PROCESS)||::GetLastError()==ERROR_ACCESS_DENIED)
        {
            HANDLE retained=nullptr;
            if(!::DuplicateHandle(::GetCurrentProcess(),stop.Value,::GetCurrentProcess(),&retained,EVENT_MODIFY_STATE,FALSE,0))
                throw Failure("Cannot retain host console control",::GetLastError());
            // A single process-lifetime reference prevents callback/close races.
            StopTarget.store(retained);if(!::SetConsoleCtrlHandler(StopConsole,TRUE))throw Failure("Cannot observe host console control",::GetLastError());
        }
        struct Changes
        {
            HANDLE Value=INVALID_HANDLE_VALUE;
            ~Changes(){if(Value!=INVALID_HANDLE_VALUE)::FindCloseChangeNotification(Value);}
        } changes;
        stage="policy observation";
        changes.Value=::FindFirstChangeNotificationW(args.Root.c_str(),FALSE,
            FILE_NOTIFY_CHANGE_FILE_NAME|FILE_NOTIFY_CHANGE_LAST_WRITE|FILE_NOTIFY_CHANGE_SECURITY);
        if(changes.Value==INVALID_HANDLE_VALUE)throw Failure("Cannot observe runtime policy changes",::GetLastError());
        auto read=[&]()
        {
            auto previousStage=stage.load();
            // Rearm before reading. A change during the read remains signaled;
            // acknowledging after reading could erase a new revocation wakeup.
            if(!::FindNextChangeNotification(changes.Value))throw Failure("Cannot rearm runtime policy observation",::GetLastError());
            auto value=ReadRuntimeGuestFilesystemState(args.Root,args.Service,winrt::to_string(args.Managed),identity.Token.Value,
                [&](char const* Value){stage.store(Value);});
            stage="approved runtime status conversion";
            auto result=State(value);
            // Polling successful authorization must not relabel a later child
            // failure as a conversion failure. On an actual read/conversion
            // exception retain its precise failed stage for diagnosis.
            stage.store(previousStage);
            return result;
        };
        stage="initial runtime authorization";
        auto approved=read();
        // WinFsp's volume creation opens SCM even while its driver is running.
        // Keep the decoder confined; prepare only the dedicated startup SID's
        // exact service rights, using the protected registered runtime module.
        stage="registered WinFsp runtime loading";
        auto winFsp=GuestFilesystemSession::WinFspModule();
        stage="restricted WinFsp startup access";
        try {EnsureWinFspStartupAccess(winFsp);}
        catch(Error const& error)
        {
            // This policy routine throws only fixed host-authored operation
            // labels and numeric codes. Preserve its precise failing check;
            // do not apply this to exceptions containing guest/runtime data.
            stage.store(error.what());return failed(error.Code);
        }
        stage="restricted decoder creation";
        BrokerSession session(identity.Process.Value,std::move(*isolation),std::move(image),approved,read,args.Mount);
        stage="filesystem session";
        auto code=session.Run(changes.Value,30000,stop.Value,ready.Value,busy.Value);
        if(code)return failed(code);
        stage="clean completion publication";
        if(code==0&&!::SetEvent(completed.Value))throw Failure("Cannot publish clean filesystem exit",::GetLastError());
        return static_cast<int>(code);
    }
    catch(Failure const& error){return failed(error.Code);}
    catch(Error const& error){return failed(error.Code);}
    catch(winrt::hresult_error const& error){return failed(static_cast<DWORD>(error.code()));}
    catch(...){return failed(ERROR_ACCESS_DENIED);}
}
