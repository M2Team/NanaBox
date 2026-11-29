// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

#include "GuestFilesystemProtocol.h"
#include <functional>
#include <mutex>
#include <utility>

namespace NanaBox::GuestFs
{
    enum class ErrorCode : std::uint32_t
    {
        NotFound = 1, AccessDenied, AlreadyExists, NotDirectory, IsDirectory,
        InvalidArgument, ReadOnly, NoSpace, Busy, Unsupported, StaleHandle, IoError
    };
    struct RemoteError : std::runtime_error
    {
        ErrorCode Code;
        explicit RemoteError(ErrorCode Value) : std::runtime_error("Guest filesystem operation failed"), Code(Value) {}
    };

    // The caller owns a VM-pinned Hyper-V socket with finite I/O deadlines.
    // Callbacks must transfer exactly Length bytes or throw. No transport is
    // selected from peer metadata. A framing failure permanently poisons this
    // connection; retrying must establish and negotiate a new one.
    class Client
    {
    public:
        using ReadExact = std::function<void(void*, std::size_t)>;
        using WriteExact = std::function<void(void const*, std::size_t)>;
        Client(ReadExact Read, WriteExact Write) : m_Read(std::move(Read)), m_Write(std::move(Write))
        {
            if (!m_Read || !m_Write) throw ProtocolError("Missing filesystem transport");
        }
        Client(Client const&) = delete;
        Client& operator=(Client const&) = delete;

        // Guest capabilities can reduce access but never grant host access.
        // The host's per-user/per-VM policy remains the authority for writes.
        void Negotiate(bool AllowWrites)
        {
            std::lock_guard<std::mutex> Lock(m_Mutex);
            if (m_Negotiated) throw ProtocolError("Filesystem session already negotiated");
            Encoder Request;
            Request.Number(Version, 2).Number(AllowWrites ? 3 : 1, 4).Number(MaximumPayload, 4);
            auto Reply = Exchange(Operation::Hello, 0, Request.Data);
            try
            {
                Decoder In(Reply.Data.data(), Reply.Data.size());
                auto PeerVersion = In.Number(2), Features = In.Number(4), Limit = In.Number(4);
                In.End();
                if (PeerVersion != Version || !(Features & 1) || (Features & ~3ull) ||
                    Limit < 4096 || Limit > MaximumPayload)
                    throw ProtocolError("Invalid filesystem negotiation");
                m_Writable = AllowWrites && (Features & 2);
                m_Limit = static_cast<std::uint32_t>(Limit);
                m_Negotiated = true;
            }
            catch (...) { m_Poisoned = true; throw; }
        }

        Bytes Read(std::uint64_t Handle, std::uint64_t Offset, std::uint32_t Length)
        {
            ValidateIoRange(Offset, Length);
            std::lock_guard<std::mutex> Lock(m_Mutex); RequireSession(Handle);
            if (Length > m_Limit - 16) throw ProtocolError("Read exceeds negotiated limit");
            Encoder Body; Body.Number(Offset, 8).Number(Length, 4);
            auto Reply = Exchange(Operation::Read, Handle, Body.Data);
            if (Reply.Data.size() > Length) { m_Poisoned = true; throw ProtocolError("Guest read exceeds requested range"); }
            return std::move(Reply.Data);
        }
        std::uint32_t Write(std::uint64_t Handle, std::uint64_t Offset, void const* Data, std::uint32_t Length)
        {
            ValidateIoRange(Offset, Length);
            Encoder Body; Body.Number(Offset, 8).Number(Length, 4).Raw(Data, Length);
            std::lock_guard<std::mutex> Lock(m_Mutex); RequireSession(Handle);
            if (!m_Writable) throw RemoteError(ErrorCode::ReadOnly);
            if (Body.Data.size() > m_Limit) throw ProtocolError("Write exceeds negotiated limit");
            auto Reply = Exchange(Operation::Write, Handle, Body.Data);
            try
            {
                Decoder In(Reply.Data.data(), Reply.Data.size());
                auto Written = In.Number(4); In.End();
                if (Written > Length) throw ProtocolError("Guest write exceeds requested range");
                return static_cast<std::uint32_t>(Written);
            }
            catch (...) { m_Poisoned = true; throw; }
        }
        std::uint64_t Open(std::vector<std::string> const& Path, bool Writable)
        {
            Encoder Body; EncodePath(Body, Path); Body.Number(Writable ? 1 : 0, 4);
            std::lock_guard<std::mutex> Lock(m_Mutex); RequireSession();
            if (Writable && !m_Writable) throw RemoteError(ErrorCode::ReadOnly);
            auto Reply = Exchange(Operation::Open, 0, Body.Data);
            if (!Reply.Envelope.HandleId || !Reply.Data.empty())
            { m_Poisoned = true; throw ProtocolError("Invalid guest open response"); }
            return Reply.Envelope.HandleId;
        }
        void Close(std::uint64_t Handle) { EmptyOperation(Operation::Close, Handle); }
        void Flush(std::uint64_t Handle) { EmptyOperation(Operation::Flush, Handle); }

    private:
        struct Response { Header Envelope; Bytes Data; };
        std::mutex m_Mutex;
        ReadExact m_Read;
        WriteExact m_Write;
        bool m_Negotiated = false, m_Writable = false, m_Poisoned = false;
        std::uint32_t m_Limit = MaximumPayload;
        std::uint64_t m_RequestId = 0;

        void RequireSession() const
        {
            if (m_Poisoned || !m_Negotiated) throw ProtocolError("Filesystem session is unavailable");
        }
        void RequireSession(std::uint64_t Handle) const
        {
            RequireSession(); if (!Handle) throw ProtocolError("Invalid guest handle");
        }
        void EmptyOperation(Operation Code, std::uint64_t Handle)
        {
            std::lock_guard<std::mutex> Lock(m_Mutex); RequireSession(Handle);
            auto Reply = Exchange(Code, Handle, {});
            if (!Reply.Data.empty()) { m_Poisoned = true; throw ProtocolError("Unexpected guest operation data"); }
        }
        Response Exchange(Operation Code, std::uint64_t Handle, Bytes const& Payload)
        {
            if (m_Poisoned || Payload.size() > m_Limit || m_RequestId == (std::numeric_limits<std::uint64_t>::max)())
                throw ProtocolError("Filesystem session is unavailable");
            Header Request{Code, MessageKind::Request, static_cast<std::uint32_t>(Payload.size()), ++m_RequestId, Handle};
            Response Result;
            // Frame validation happens before allocating the advertised body.
            try
            {
                auto Wire = EncodeHeader(Request);
                m_Write(Wire.data(), Wire.size());
                if (!Payload.empty()) m_Write(Payload.data(), Payload.size());
                m_Read(Wire.data(), Wire.size());
                Result.Envelope = DecodeHeader(Wire.data(), Wire.size());
                ValidateReply(Request, Result.Envelope);
                if (Result.Envelope.Length > m_Limit) throw ProtocolError("Guest exceeded negotiated frame size");
                Result.Data.resize(Result.Envelope.Length);
                if (!Result.Data.empty()) m_Read(Result.Data.data(), Result.Data.size());
            }
            catch (...) { m_Poisoned = true; throw; }
            if (Result.Envelope.Kind == MessageKind::Error)
            {
                try
                {
                    Decoder In(Result.Data.data(), Result.Data.size());
                    auto CodeValue = In.Number(4); In.End();
                    if (CodeValue < 1 || CodeValue > static_cast<std::uint32_t>(ErrorCode::IoError))
                        throw ProtocolError("Invalid guest filesystem error");
                    throw RemoteError(static_cast<ErrorCode>(CodeValue));
                }
                catch (RemoteError const&) { throw; }
                catch (...) { m_Poisoned = true; throw; }
            }
            return Result;
        }
    };
}
