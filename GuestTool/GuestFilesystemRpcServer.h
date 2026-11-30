// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemDecoderToken.h"
#include <memory>

namespace NanaBox::GuestFilesystemRpc
{
    class Manager
    {
    public:
        virtual ~Manager() = default;
        virtual NBGFS_STATUS Query(Caller const& Identity) = 0;
        virtual NBGFS_SOCKET_TICKET Acquire(Caller const& Identity, NBGFS_EXPECTED_INSTANCE const& Expected) = 0;
        virtual void Release(Caller const& Identity, GUID const& LeaseId) = 0;
        // An async reply can fail after a connection was allocated. The trusted
        // manager must revoke/retire that lease without awaiting another request.
        virtual void Abandon(GUID const& LeaseId) noexcept = 0;
    };

    // One dedicated helper process, one interface/manager. Windows RPC performs
    // the NDR framing, authentication and scheduling. Manager callbacks must be
    // bounded and independently authorize the actual caller for every operation.
    class Server
    {
        struct State;
        std::unique_ptr<State> Value;
    public:
        Server(std::wstring const& Endpoint, DecoderToken const& Decoder, std::shared_ptr<Manager> Handler);
        ~Server();
        Server(Server const&) = delete;
        Server& operator=(Server const&) = delete;
        Server(Server&&) = delete;
        Server& operator=(Server&&) = delete;
    };
}
