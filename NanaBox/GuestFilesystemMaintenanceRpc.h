// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemHostMaintenance.h"
#include <memory>

namespace NanaBox::GuestFilesystemMaintenanceRpc
{
    class Server
    {
        struct State;std::unique_ptr<State> Value;
    public:
        explicit Server(std::function<void()> repairRegistration);
        ~Server();
        Server(Server const&)=delete;Server& operator=(Server const&)=delete;
    };
    // Uses only the installed production service and its pinned protected host
    // registration. Installing/starting the runtime service is an explicit
    // separate user action; this call cannot launch an alternative SYSTEM host.
    nlohmann::json Request(GuestFilesystemHostMaintenanceAction action);
}
