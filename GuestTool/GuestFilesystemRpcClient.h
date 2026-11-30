// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "SocketTransfer.h"
#include "NanaBox.GuestFilesystemRpc.h"
#include <rpc.h>
#include <array>
#include <string>

namespace NanaBox::GuestFilesystemRpc
{
    class Error : public std::runtime_error
    {
    public:
        unsigned long Code;
        Error(char const* Operation, unsigned long Value) :
            std::runtime_error(std::string(Operation) + " (RPC " + std::to_string(Value) + ")"), Code(Value) {}
    };

    // Uses Windows local RPC, its generated NDR stubs and authenticated server
    // SID pinning. No guest file payload is transported by this interface.
    class Client
    {
        RPC_BINDING_HANDLE Binding = nullptr;
        unsigned long Timeout = 5000;
        std::array<BYTE, SECURITY_MAX_SID_SIZE> ServerSid{};
    public:
        Client(std::wstring const& Endpoint, PSID ExpectedServerSid, unsigned long TimeoutMilliseconds = 5000);
        ~Client();
        Client(Client const&) = delete;
        Client& operator=(Client const&) = delete;
        Client(Client&&) = delete;
        Client& operator=(Client&&) = delete;
        NBGFS_STATUS Query() const;
        NBGFS_SOCKET_TICKET Acquire(NBGFS_EXPECTED_INSTANCE const& Expected) const;
        void Release(GUID const& LeaseId) const;
    };
}
