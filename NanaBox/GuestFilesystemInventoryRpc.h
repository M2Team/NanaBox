// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Windows.h>
#include <Mile.Json.h>
#include <memory>
#include <string>
#include <cstdint>

namespace NanaBox::GuestFilesystemInventoryRpc
{
    // Hosted in the existing SYSTEM runtime service. Discovery grants neither
    // a filesystem lease nor a command channel to a VM.
    class Server
    {
        struct State;
        std::unique_ptr<State> Value;
    public:
        Server(std::wstring const& Root,std::wstring const& ServiceName);
        ~Server();
        Server(Server const&)=delete;Server& operator=(Server const&)=delete;
    };
    nlohmann::json RequestPage(std::wstring const& ServiceName,std::uint32_t Offset);
    nlohmann::json RequestAll(std::wstring const& ServiceName);
}
