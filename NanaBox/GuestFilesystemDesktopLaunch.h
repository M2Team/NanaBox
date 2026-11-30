// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "../GuestTool/GuestFilesystemHosted.h"
#include <shlobj.h>
#include <shlguid.h>
#include <shldisp.h>
#include <exdisp.h>
#include <wrl/client.h>
#pragma comment(lib,"oleaut32.lib")
#pragma comment(lib,"user32.lib")
#pragma comment(lib,"uuid.lib")

namespace NanaBox::GuestFilesystemHosted
{
    // The elevated management UI must not become the filesystem identity.
    // Ask the existing desktop shell to start the protected bootstrap frontend,
    // using Microsoft's Execute In Explorer API pattern. Never fall back to
    // launching it elevated or create a task with stored credentials.
    inline void StartBootstrapFromDesktop(std::wstring_view profile,
        std::wstring_view instance,std::wstring const& mount)
    {
        auto profileId=Guid(profile),instanceId=Guid(instance);
        if(mount!=L"*"&&(mount.size()!=2||mount[0]<L'A'||mount[0]>L'Z'||mount[1]!=L':'))
            throw Failure("Invalid hosted mount",ERROR_INVALID_PARAMETER);
        Handle threadToken;
        if(::OpenThreadToken(::GetCurrentThread(),TOKEN_QUERY,TRUE,&threadToken.Value)||::GetLastError()!=ERROR_NO_TOKEN)
            throw Failure("An impersonating caller cannot request desktop file access");
        Handle token;
        if(!::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY,&token.Value))
            throw Failure("Cannot identify desktop launch caller",::GetLastError());
        TOKEN_ELEVATION elevation{};DWORD bytes=0;
        auto executable=WinFsp::GuestProfiles::HostedExecutable(profileId,WinFsp::HostedProfileRole::Bootstrap);
        auto pin=WinFsp::GuestProfiles(nullptr,executable).PinExecutable();
        auto window=::GetShellWindow();DWORD pid=0,session=0,ownSession=0;
        if(!window||!::GetWindowThreadProcessId(window,&pid)||!pid||
            !::ProcessIdToSessionId(pid,&session)||!session||
            !::ProcessIdToSessionId(::GetCurrentProcessId(),&ownSession)||session!=ownSession)
            throw Failure("An interactive desktop in the same session is required");
        Handle shell(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION|SYNCHRONIZE,FALSE,pid)),shellToken;
        if(!shell.Value||!::OpenProcessToken(shell.Value,TOKEN_QUERY,&shellToken.Value)||
            !::GetTokenInformation(shellToken.Value,TokenElevation,&elevation,sizeof(elevation),&bytes)||
            elevation.TokenIsElevated||Sid(shellToken.Value)!=Sid(token.Value))
            throw Failure("The desktop must belong to the same unelevated Windows account");

        auto check=[](HRESULT result){if(FAILED(result))throw Failure("Cannot request file access through the desktop shell",
            HRESULT_FACILITY(result)==FACILITY_WIN32?HRESULT_CODE(result):ERROR_GEN_FAILURE);};
        auto initialized=::CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        check(initialized);
        struct Apartment {~Apartment(){::CoUninitialize();}} apartment;
        using Microsoft::WRL::ComPtr;
        ComPtr<IShellWindows> windows;
        check(::CoCreateInstance(CLSID_ShellWindows,nullptr,CLSCTX_LOCAL_SERVER,IID_PPV_ARGS(&windows)));
        VARIANT location{};location.vt=VT_I4;location.lVal=CSIDL_DESKTOP;
        VARIANT root{};long desktop=0;ComPtr<IDispatch> dispatch;
        check(windows->FindWindowSW(&location,&root,SWC_DESKTOP,&desktop,SWFO_NEEDDISPATCH,&dispatch));
        if(!dispatch||desktop!=HandleToLong(window))
            throw Failure("The desktop shell changed during file access setup");
        ComPtr<IServiceProvider> provider;check(dispatch.As(&provider));
        ComPtr<IShellBrowser> browser;check(provider->QueryService(SID_STopLevelBrowser,IID_PPV_ARGS(&browser)));
        ComPtr<IShellView> view;check(browser->QueryActiveShellView(&view));
        ComPtr<IDispatch> background;check(view->GetItemObject(SVGIO_BACKGROUND,IID_PPV_ARGS(&background)));
        ComPtr<IShellFolderViewDual> folder;check(background.As(&folder));
        ComPtr<IDispatch> application;check(folder->get_Application(&application));
        ComPtr<IShellDispatch2> automation;check(application.As(&automation));
        if(::WaitForSingleObject(shell.Value,0)!=WAIT_TIMEOUT||::GetShellWindow()!=window)
            throw Failure("The desktop shell exited during file access setup");
        struct Text
        {
            VARIANT Value{};
            explicit Text(std::wstring const& text)
            {
                Value.vt=VT_BSTR;Value.bstrVal=::SysAllocStringLen(text.data(),static_cast<UINT>(text.size()));
                if(!Value.bstrVal)throw std::bad_alloc();
            }
            ~Text(){::VariantClear(&Value);}
            Text(Text const&)=delete;Text& operator=(Text const&)=delete;
        };
        Text file(executable),arguments(L"--hosted-start "+profileId+L" "+instanceId+L" "+mount),
            directory(std::filesystem::path(executable).parent_path().wstring()),operation(L"open");
        VARIANT show{};show.vt=VT_I4;show.lVal=SW_HIDE;
        check(automation->ShellExecute(file.Value.bstrVal,arguments.Value,directory.Value,operation.Value,show));
        // This is dispatch acknowledgement only. The normal user's hosted
        // status and actual namespace access must still confirm initialization.
    }
}
