// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "pch.h"
#include "GuestFilesystemHostMaintenance.h"
#include "../GuestTool/GuestFilesystemSessionSupport.h"
#include <shellapi.h>

nlohmann::json NanaBox::LaunchGuestFilesystemHostMaintenance(GuestFilesystemHostMaintenanceAction action,HWND owner)
{
    if(action!=GuestFilesystemHostMaintenanceAction::Repair&&action!=GuestFilesystemHostMaintenanceAction::Uninstall)throw winrt::hresult_invalid_argument();
    namespace Session=GuestFilesystemSession;namespace Hosted=GuestFilesystemHosted;
    auto installation=Session::Open(Session::InstallationRoot);
    if(Session::Read(installation,L"NanaBoxOwner")!=Session::InstallationOwner||Session::Read(installation,L"RuntimeService")!=L"NanaBox.Runtime")throw winrt::hresult_access_denied();
    auto executable=Session::Read(installation,L"Host");auto pin=WinFsp::GuestProfiles(nullptr,executable).PinExecutable();
    auto directory=std::filesystem::path(pin.Path()).parent_path().wstring();
    SHELLEXECUTEINFOW info{};info.cbSize=sizeof(info);info.hwnd=owner;
    info.fMask=SEE_MASK_NOCLOSEPROCESS|SEE_MASK_NOASYNC|SEE_MASK_FLAG_NO_UI;info.lpVerb=L"runas";
    info.lpFile=pin.Path().c_str();info.lpDirectory=directory.c_str();info.nShow=SW_HIDE;
    info.lpParameters=action==GuestFilesystemHostMaintenanceAction::Repair?L"--guest-files-repair-support":L"--guest-files-uninstall-support";
    if(!::ShellExecuteExW(&info))
    {
        auto code=::GetLastError();if(code==ERROR_CANCELLED)return {{"Version",1},{"Success",false},{"Cancelled",true}};
        winrt::throw_hresult(HRESULT_FROM_WIN32(code));
    }
    winrt::handle child(info.hProcess);if(!child)throw winrt::hresult_error(E_UNEXPECTED,L"Windows did not return the exact host maintenance process.");
    if(!Session::Equal(Hosted::Image(child.get()),pin.Path()))throw winrt::hresult_access_denied(L"The maintenance process did not use the protected installed image.");
    auto wait=::WaitForSingleObject(child.get(),90000);
    if(wait==WAIT_TIMEOUT)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT),L"Host maintenance has not completed. Its process and protected journal were retained; no forced termination was requested.");
    if(wait!=WAIT_OBJECT_0)winrt::throw_last_error();DWORD exit=0;winrt::check_bool(::GetExitCodeProcess(child.get(),&exit));
    if(exit&&exit!=ERROR_BUSY)throw winrt::hresult_error(exit<65536?HRESULT_FROM_WIN32(exit):static_cast<HRESULT>(exit));
    return {{"Version",1},{"Success",exit==0},{"Action",action==GuestFilesystemHostMaintenanceAction::Repair?"Repair":"Uninstall"},
        {"Pending",exit==ERROR_BUSY},{"InstalledFilesRetained",true},{"RuntimeServiceRemoved",false},{"GuestApprovalsChanged",false},
        {"Message",exit==ERROR_BUSY?"Maintenance is pending. Close guest file handles and review retained policies/profiles before retrying; the protected journal was retained.":
            "Host support maintenance completed. The runtime service and installed files were retained."}};
}
