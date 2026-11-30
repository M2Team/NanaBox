// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemRpcServer.h"
#include "GuestFilesystemDecoderProcess.h"
#include <hvsocket.h>
#include <functional>
#include <mutex>

namespace NanaBox::GuestFilesystemRpc
{
    // One known decoder and one approved runtime epoch. The native service
    // supplies an authoritative, bounded reader of its protected policy/owner.
    // No guest path or 9P data is parsed by this SYSTEM-side manager.
    class Broker final : public Manager
    {
        struct Winsock
        {
            Winsock()
            {
                WSADATA Data{}; auto Result = ::WSAStartup(MAKEWORD(2, 2), &Data);
                if (Result) throw Error("Cannot initialize broker transport", Result);
            }
            ~Winsock() { ::WSACleanup(); }
        };
        struct Lease
        {
            std::shared_ptr<Winsock> Network;
            std::shared_ptr<DecoderProcess> Decoder;
            SocketTransfer::Socket Wire;
            GUID Id{};
            PTP_WAIT ExitWait = nullptr;
            static void CALLBACK OnExit(PTP_CALLBACK_INSTANCE, void* Context, PTP_WAIT, TP_WAIT_RESULT)
            { delete static_cast<Lease*>(Context); }
            Lease(std::shared_ptr<Winsock> Context, std::shared_ptr<DecoderProcess> Child) : Network(std::move(Context)), Decoder(std::move(Child))
            {
                if (FAILED(::CoCreateGuid(&Id))) throw Error("Cannot allocate socket lease", ERROR_GEN_FAILURE);
                ExitWait = ::CreateThreadpoolWait(OnExit, this, nullptr);
                if (!ExitWait) throw Error("Cannot allocate socket lease exit observer", ::GetLastError());
            }
            ~Lease()
            {
                if (ExitWait) ::CloseThreadpoolWait(ExitWait);
                if (Wire.Get() != INVALID_SOCKET)
                {
                    // A duplicate shares options. Retirement calls this only
                    // before export or after the sole decoder has exited, so
                    // it cannot race a hostile receiver changing SO_LINGER.
                    linger Disabled{};
                    (void)::setsockopt(Wire.Get(), SOL_SOCKET, SO_LINGER, reinterpret_cast<char*>(&Disabled), sizeof(Disabled));
                }
            }
        };
        std::mutex Gate;
        std::shared_ptr<DecoderProcess> Decoder;
        std::shared_ptr<Winsock> Network;
        std::function<NBGFS_STATUS()> Read;
        NBGFS_STATUS Bound{};
        std::unique_ptr<Lease> Connection;
        GUID IssuedId{};
        bool Issued = false, Closed = false;
        ULONGLONG GracefulDeadline = 0;

        static bool SameInstance(NBGFS_EXPECTED_INSTANCE const& Left, NBGFS_EXPECTED_INSTANCE const& Right) noexcept
        {
            return ::IsEqualGUID(Left.RuntimeId, Right.RuntimeId) && Left.Generation == Right.Generation &&
                Left.OwnerProcessId == Right.OwnerProcessId && Left.OwnerCreationTime == Right.OwnerCreationTime;
        }
        static bool Valid(NBGFS_STATUS const& Status)
        {
            if (Status.Ready != 1 || Status.ReadOnly > 1 || !Status.ApprovalRevision || !Status.Instance.Generation ||
                !Status.Instance.OwnerProcessId || !Status.Instance.OwnerCreationTime ||
                ::IsEqualGUID(Status.Instance.RuntimeId, GUID{}) || Status.Alias[200] || !Status.Alias[0]) return false;
            constexpr GUID Parent{0xa42e7cda, 0xd03f, 0x480c, {0x9c,0xc2,0xa4,0xde,0x20,0xab,0xb8,0x78}};
            constexpr GUID Any{0xffffffff, 0xffff, 0xffff, {0xff,0xff,0xff,0xff,0xff,0xff,0xff,0xff}};
            if (::IsEqualGUID(Status.Instance.RuntimeId, Parent) || ::IsEqualGUID(Status.Instance.RuntimeId, Any)) return false;
            std::wstring Alias(Status.Alias);
            if (!Wddm::SafeComponent(Alias) || Alias.find_first_of(L",;") != std::wstring::npos) return false;
            auto Bytes = ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, Alias.data(), static_cast<int>(Alias.size()), nullptr, 0, nullptr, nullptr);
            return Bytes > 0 && Bytes <= 200;
        }
        void RetireLocked(bool Kill) noexcept
        {
            Closed = true;
            if (Connection) Connection->Wire.Revoke();
            if (Kill) { GracefulDeadline = 0; Decoder->Stop(); }
            else GracefulDeadline = ::GetTickCount64() + 5000;
            if (Connection)
            {
                if (Decoder->HasExited()) Connection.reset();
                else
                {
                    auto Retained = Connection.release();
                    ::SetThreadpoolWait(Retained->ExitWait, Retained->Decoder->ProcessHandle(), nullptr);
                }
            }
        }
        void RequireCurrentLocked()
        {
            try
            {
                auto Current = Read();
                if (!Valid(Current) || !SameInstance(Current.Instance, Bound.Instance) ||
                    Current.ApprovalRevision != Bound.ApprovalRevision || Current.ReadOnly != Bound.ReadOnly ||
                    std::wstring(Current.Alias) != Bound.Alias)
                    throw Error("Guest filesystem policy or runtime changed", ERROR_REVISION_MISMATCH);
            }
            catch (...) { RetireLocked(true); throw; }
        }
        static void Connect(Lease& Target, NBGFS_STATUS const& Status)
        {
            Target.Wire = SocketTransfer::Socket(::WSASocketW(AF_HYPERV, SOCK_STREAM, HV_PROTOCOL_RAW, nullptr, 0,
                WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT));
            if (Target.Wire.Get() == INVALID_SOCKET) throw Error("Cannot open approved guest transport", ::WSAGetLastError());
            u_long Nonblocking = 1;
            if (::ioctlsocket(Target.Wire.Get(), FIONBIO, &Nonblocking)) throw Error("Cannot configure guest connect deadline", ::WSAGetLastError());
            SOCKADDR_HV Address{}; Address.Family = AF_HYPERV; Address.VmId = Status.Instance.RuntimeId;
            Address.ServiceId = GUID{Status.ReadOnly ? 27458UL : 27459UL, 0xfacb, 0x11e6, {0xbd,0x58,0x64,0,0x6a,0x79,0x86,0xd3}};
            if (::connect(Target.Wire.Get(), reinterpret_cast<sockaddr*>(&Address), sizeof(Address)) == SOCKET_ERROR)
            {
                auto ErrorCode = ::WSAGetLastError();
                if (ErrorCode != WSAEWOULDBLOCK) throw Error("Cannot connect to the approved guest", ErrorCode);
                fd_set Write, Errors; FD_ZERO(&Write); FD_ZERO(&Errors); FD_SET(Target.Wire.Get(), &Write); FD_SET(Target.Wire.Get(), &Errors);
                timeval Timeout{5, 0}; auto Selected = ::select(0, nullptr, &Write, &Errors, &Timeout);
                if (Selected <= 0) throw Error("Approved guest connection did not complete", Selected == 0 ? WSAETIMEDOUT : ::WSAGetLastError());
                int Result = 0, Size = sizeof(Result);
                if (::getsockopt(Target.Wire.Get(), SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&Result), &Size) == SOCKET_ERROR)
                    throw Error("Cannot query approved guest connection", ::WSAGetLastError());
                if (Result) throw Error("Approved guest connection failed", Result);
            }
            SOCKADDR_HV Peer{}; int Size = sizeof(Peer);
            if (::getpeername(Target.Wire.Get(), reinterpret_cast<sockaddr*>(&Peer), &Size) == SOCKET_ERROR ||
                Size != static_cast<int>(sizeof(Peer)) || Peer.Family != AF_HYPERV ||
                !::IsEqualGUID(Peer.VmId, Address.VmId) || !::IsEqualGUID(Peer.ServiceId, Address.ServiceId))
                throw Error("Guest transport peer differs from approved policy", ERROR_ACCESS_DENIED);
            Nonblocking = 0;
            if (::ioctlsocket(Target.Wire.Get(), FIONBIO, &Nonblocking)) throw Error("Cannot finish guest transport setup", ::WSAGetLastError());
        }
    public:
        static void ValidateApproved(NBGFS_STATUS const& Status)
        { if (!Valid(Status)) throw Error("Invalid approved guest filesystem policy", ERROR_INVALID_PARAMETER); }
        Broker(std::shared_ptr<DecoderProcess> Child, NBGFS_STATUS const& Approved, std::function<NBGFS_STATUS()> AuthoritativeReader) :
            Decoder(std::move(Child)), Read(std::move(AuthoritativeReader)), Bound(Approved)
        {
            if (!Decoder || !Read || !Valid(Bound)) throw Error("An owned decoder and approved runtime are required", ERROR_INVALID_PARAMETER);
            Network = std::make_shared<Winsock>();
        }
        ~Broker() override { std::lock_guard Lock(Gate); RetireLocked(true); }
        NBGFS_STATUS Query(Caller const& Identity) override
        {
            std::lock_guard Lock(Gate); Decoder->Authorize(Identity);
            if (Closed) throw Error("Guest filesystem session is closed", ERROR_INVALID_STATE);
            RequireCurrentLocked(); return Bound;
        }
        NBGFS_SOCKET_TICKET Acquire(Caller const& Identity, NBGFS_EXPECTED_INSTANCE const& Expected) override
        {
            std::lock_guard Lock(Gate); Decoder->Authorize(Identity);
            if (Closed || Issued) throw Error("Guest filesystem connection was already issued or closed", ERROR_INVALID_STATE);
            if (!SameInstance(Expected, Bound.Instance)) throw Error("Stale guest filesystem runtime", ERROR_REVISION_MISMATCH);
            RequireCurrentLocked();
            auto Pending = std::make_unique<Lease>(Network, Decoder);
            Connect(*Pending, Bound);
            RequireCurrentLocked(); Decoder->Authorize(Identity);
            auto Protocol = SocketTransfer::ExportConnected(Pending->Wire.Get(), Identity.ProcessHandle());
            NBGFS_SOCKET_TICKET Ticket{}; Ticket.LeaseId = Pending->Id; Ticket.Size = static_cast<unsigned long>(Protocol.size());
            std::memcpy(Ticket.ProtocolInfo, Protocol.data(), Protocol.size());
            IssuedId = Pending->Id; Issued = true; Connection = std::move(Pending); return Ticket;
        }
        void Release(Caller const& Identity, GUID const& LeaseId) override
        {
            std::lock_guard Lock(Gate); Decoder->Authorize(Identity);
            if (!Issued || Closed || !::IsEqualGUID(LeaseId, IssuedId)) throw Error("Unknown guest filesystem lease", ERROR_ACCESS_DENIED);
            // Let a correctly unmounting decoder return from RPC and exit
            // normally; Tick enforces a five-second retirement deadline.
            RetireLocked(false);
        }
        void Abandon(GUID const& LeaseId) noexcept override
        {
            std::lock_guard Lock(Gate);
            if (Issued && ::IsEqualGUID(LeaseId, IssuedId)) RetireLocked(true);
        }
        // The dedicated helper drives this on policy-change/owner-exit signals
        // and a bounded fallback timer; it must not stop driving it after Release.
        void Tick() noexcept
        {
            std::lock_guard Lock(Gate);
            if (Closed)
            {
                if (GracefulDeadline && ::GetTickCount64() >= GracefulDeadline) { GracefulDeadline = 0; Decoder->Stop(); }
                return;
            }
            try
            {
                if (!Decoder->IsLive()) { RetireLocked(true); return; }
                RequireCurrentLocked();
            }
            catch (...) {}
        }
        void Revoke() noexcept { std::lock_guard Lock(Gate); RetireLocked(true); }
        bool IsRetiring() { std::lock_guard Lock(Gate); return Closed; }
    };
}
