// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemRpcClient.h"
#include <hvsocket.h>
#include <memory>

namespace NanaBox::GuestFilesystemRpc
{
    // A single approved connection, never a reconnecting transport. The caller
    // initializes Winsock and must keep it alive until this object is destroyed.
    class Connection
    {
        std::unique_ptr<Client> Broker;
        GUID Lease{};
        SocketTransfer::Socket Wire;

        static bool SameInstance(NBGFS_EXPECTED_INSTANCE const& Left, NBGFS_EXPECTED_INSTANCE const& Right) noexcept
        {
            return ::IsEqualGUID(Left.RuntimeId, Right.RuntimeId) && Left.Generation == Right.Generation &&
                Left.OwnerProcessId == Right.OwnerProcessId && Left.OwnerCreationTime == Right.OwnerCreationTime;
        }
        void Release() noexcept
        {
            // Close our imported descriptor before asking the broker to retire
            // its lease. Never let a destructor RPC failure hide a mount error.
            Wire = SocketTransfer::Socket();
            if (Broker && !::IsEqualGUID(Lease, GUID{}))
            {
                try { Broker->Release(Lease); } catch (...) {}
                Lease = GUID{};
            }
        }
    public:
        Connection(std::wstring const& Endpoint, GUID const& RuntimeId, bool ReadOnly, std::wstring const& Alias)
        {
            BYTE SystemSid[SECURITY_MAX_SID_SIZE]{}; DWORD Size = sizeof(SystemSid);
            if (!::CreateWellKnownSid(WinLocalSystemSid, nullptr, SystemSid, &Size))
                throw Error("Cannot identify the filesystem broker", ERROR_ACCESS_DENIED);
            Broker = std::make_unique<Client>(Endpoint, SystemSid);
            auto Before = Broker->Query();
            if (!Before.Ready || !Before.ApprovalRevision || Before.ReadOnly != static_cast<unsigned long>(ReadOnly) ||
                !::IsEqualGUID(Before.Instance.RuntimeId, RuntimeId) || Alias.empty() || Alias != Before.Alias)
                throw Error("Filesystem approval does not match this mount", ERROR_ACCESS_DENIED);
            try
            {
                auto Ticket = Broker->Acquire(Before.Instance);
                Lease = Ticket.LeaseId;
                SocketTransfer::Ticket Info{};
                std::memcpy(Info.data(), Ticket.ProtocolInfo, Info.size());
                Wire = SocketTransfer::ImportConnected(Info, AF_HYPERV, HV_PROTOCOL_RAW);
                SOCKADDR_HV Peer{}; int PeerBytes = sizeof(Peer);
                GUID Service{ReadOnly ? 27458UL : 27459UL, 0xfacb, 0x11e6,
                    {0xbd, 0x58, 0x64, 0, 0x6a, 0x79, 0x86, 0xd3}};
                if (::getpeername(Wire.Get(), reinterpret_cast<sockaddr*>(&Peer), &PeerBytes) == SOCKET_ERROR ||
                    PeerBytes != static_cast<int>(sizeof(Peer)) || Peer.Family != AF_HYPERV ||
                    !::IsEqualGUID(Peer.VmId, RuntimeId) || !::IsEqualGUID(Peer.ServiceId, Service))
                    throw Error("The socket peer does not match the approved guest endpoint", ERROR_ACCESS_DENIED);
                auto After = Broker->Query();
                if (!After.Ready || !SameInstance(Before.Instance, After.Instance) ||
                    Before.ApprovalRevision != After.ApprovalRevision || Before.ReadOnly != After.ReadOnly ||
                    std::wstring(Before.Alias) != After.Alias)
                    throw Error("Filesystem approval changed while connecting", ERROR_REVISION_MISMATCH);
            }
            catch (...) { Release(); throw; }
        }
        ~Connection() { Release(); }
        Connection(Connection const&) = delete;
        Connection& operator=(Connection const&) = delete;
        SOCKET Get() const noexcept { return Wire.Get(); }
    };
}
