// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "../GuestTool/GuestFilesystemBrokerSession.h"
#include "../GuestTool/GuestFilesystemHosted.h"
#include "GuestFilesystemHost.h"
#include "RuntimeService.h"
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
        NBGFS_STATUS result{};auto const& instance=value.at("Instance");
        auto text=winrt::to_hstring(instance.at("RuntimeId").get<std::string>());
        if(FAILED(::CLSIDFromString(text.c_str(),&result.Instance.RuntimeId)))throw Failure("Invalid approved runtime");
        result.Instance.Generation=instance.at("Generation").get<std::uint64_t>();
        result.Instance.OwnerProcessId=instance.at("ProcessId").get<DWORD>();
        result.Instance.OwnerCreationTime=instance.at("ProcessCreationTime").get<std::uint64_t>();
        result.ApprovalRevision=value.at("ApprovalRevision").get<std::uint64_t>();
        result.Ready=value.at("Ready").get<bool>()?1:0;result.ReadOnly=value.at("ReadOnly").get<bool>()?1:0;
        auto alias=winrt::to_hstring(value.at("Alias").get<std::string>());
        if(alias.empty()||alias.size()>200)throw Failure("Invalid approved alias");
        std::copy(alias.begin(),alias.end(),result.Alias);Broker::ValidateApproved(result);return result;
    }
}
int NanaBox::RunGuestFilesystemHost(int Count,wchar_t** Values) noexcept
{
    char const* stage="argument validation";
    auto failed=[&](DWORD code)noexcept
    {
        if(!code)code=ERROR_GEN_FAILURE;
        // Fixed stage names and numeric codes only. Do not log the profile,
        // account, guest alias, filesystem path, or request contents.
        std::fprintf(stderr,"Guest filesystem host failed at %s: 0x%08lX\n",stage,code);
        std::fflush(stderr);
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
            // Rearm before reading. A change during the read remains signaled;
            // acknowledging after reading could erase a new revocation wakeup.
            if(!::FindNextChangeNotification(changes.Value))throw Failure("Cannot rearm runtime policy observation",::GetLastError());
            return State(ReadRuntimeGuestFilesystemState(args.Root,args.Service,winrt::to_string(args.Managed),identity.Token.Value));
        };
        stage="initial runtime authorization";
        auto approved=read();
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
