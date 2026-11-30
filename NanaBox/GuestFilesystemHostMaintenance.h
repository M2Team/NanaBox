// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <functional>
#include <Windows.h>

namespace NanaBox
{
    enum class GuestFilesystemHostMaintenanceAction { Repair=1,Uninstall=2 };
    // Called inside the existing runtime service only after its independent
    // administrative transport authenticates the effective caller and process.
    // No user path, SID, program, profile or instance is an input argument.
    nlohmann::json MaintainGuestFilesystemHostSupport(GuestFilesystemHostMaintenanceAction action,
        std::function<void()> const& repairRegistration);
    // The frontend launches the exact protected installed image through the
    // standard Windows elevation UI. It supplies only one fixed CLI action.
    nlohmann::json LaunchGuestFilesystemHostMaintenance(GuestFilesystemHostMaintenanceAction action,HWND owner);
}
