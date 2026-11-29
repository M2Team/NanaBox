// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

#include "GuestFilesystemClient.h"
#include <map>
#include <memory>

namespace NanaBox::GuestFs
{
    class ReadOnlyFile
    {
    public:
        virtual ~ReadOnlyFile() = default;
        virtual Bytes Read(std::uint64_t Offset, std::uint32_t Length) = 0;
    };

    // One instance belongs to one parent-only guest socket. The filesystem
    // backend executes entirely inside the guest. It must open regular files
    // according to an explicit export policy, not arbitrary device handles.
    // The host must never instantiate this backend to resolve guest paths.
    class ReadOnlySession
    {
    public:
        using OpenFile = std::function<std::unique_ptr<ReadOnlyFile>(std::vector<std::string> const&)>;
        struct Response { Header Envelope; Bytes Data; };
        explicit ReadOnlySession(OpenFile Open) : m_Open(std::move(Open))
        {
            if (!m_Open) throw ProtocolError("Missing guest filesystem backend");
        }
        ReadOnlySession(ReadOnlySession const&) = delete;
        ReadOnlySession& operator=(ReadOnlySession const&) = delete;

        Response Process(Header const& Request, Bytes const& Payload)
        {
            if (m_Poisoned) throw ProtocolError("Guest filesystem session is unavailable");
            Response Result{{Request.Code, MessageKind::Reply, 0, Request.RequestId, Request.HandleId}, {}};
            try
            {
                ValidateHeader(Request);
                if (Request.Kind != MessageKind::Request || Request.Length != Payload.size() ||
                    Request.Length > m_Limit || Request.RequestId <= m_LastRequest)
                    throw ProtocolError("Invalid guest filesystem request");
                m_LastRequest = Request.RequestId;
                Decoder In(Payload.data(), Payload.size());
                if (!m_Negotiated)
                {
                    if (Request.Code != Operation::Hello || Request.HandleId)
                        throw ProtocolError("Filesystem negotiation required");
                    auto PeerVersion = In.Number(2), Features = In.Number(4), Limit = In.Number(4);
                    In.End();
                    if (PeerVersion != Version || !(Features & 1) || (Features & ~3ull) ||
                        Limit < 4096 || Limit > MaximumPayload)
                        throw ProtocolError("Invalid filesystem negotiation");
                    m_Limit = static_cast<std::uint32_t>(Limit);
                    Encoder Out; Out.Number(Version, 2).Number(1, 4).Number(m_Limit, 4);
                    Result.Data = std::move(Out.Data); m_Negotiated = true;
                }
                else if (Request.Code == Operation::Hello)
                    throw ProtocolError("Filesystem session already negotiated");
                else if (Request.Code == Operation::Open)
                {
                    if (Request.HandleId) throw ProtocolError("Open must not supply a handle");
                    auto Path = DecodePath(In); auto Flags = In.Number(4); In.End();
                    if (Flags > 1) throw ProtocolError("Invalid file open flags");
                    if (Flags) throw RemoteError(ErrorCode::ReadOnly);
                    if (m_Handles.size() >= MaximumHandles || m_NextHandle == (std::numeric_limits<std::uint64_t>::max)())
                        throw RemoteError(ErrorCode::Busy);
                    auto File = m_Open(Path);
                    if (!File) throw RemoteError(ErrorCode::IoError);
                    auto Handle = ++m_NextHandle;
                    m_Handles.emplace(Handle, std::move(File));
                    Result.Envelope.HandleId = Handle;
                }
                else if (Request.Code == Operation::Read)
                {
                    auto Offset = In.Number(8); auto Length = static_cast<std::uint32_t>(In.Number(4)); In.End();
                    ValidateIoRange(Offset, Length);
                    if (Length > m_Limit - 16) throw ProtocolError("Read exceeds negotiated limit");
                    auto& File = Find(Request.HandleId);
                    Result.Data = File.Read(Offset, Length);
                    if (Result.Data.size() > Length) throw RemoteError(ErrorCode::IoError);
                }
                else if (Request.Code == Operation::Close)
                {
                    In.End(); (void)Find(Request.HandleId); m_Handles.erase(Request.HandleId);
                }
                else if (Request.Code == Operation::Flush)
                {
                    In.End(); (void)Find(Request.HandleId); // No writable state exists.
                }
                else if (Request.Code == Operation::Write || Request.Code == Operation::CreateDirectory ||
                    Request.Code == Operation::Remove || Request.Code == Operation::Rename ||
                    Request.Code == Operation::SetAttributes)
                    throw RemoteError(ErrorCode::ReadOnly);
                else throw RemoteError(ErrorCode::Unsupported);
            }
            catch (ProtocolError const&)
            {
                m_Poisoned = true; m_Handles.clear(); throw;
            }
            catch (RemoteError const& Error)
            {
                auto Code = static_cast<std::uint32_t>(Error.Code);
                if (Code < 1 || Code > static_cast<std::uint32_t>(ErrorCode::IoError)) Code = static_cast<std::uint32_t>(ErrorCode::IoError);
                Encoder Out; Out.Number(Code, 4);
                Result.Envelope.Kind = MessageKind::Error; Result.Data = std::move(Out.Data);
            }
            catch (...)
            {
                // Exception text can contain guest paths, environment data or
                // backend details. Only a fixed numeric error crosses the wire.
                Encoder Out; Out.Number(static_cast<std::uint32_t>(ErrorCode::IoError), 4);
                Result.Envelope.Kind = MessageKind::Error; Result.Data = std::move(Out.Data);
            }
            Result.Envelope.Length = static_cast<std::uint32_t>(Result.Data.size());
            return Result;
        }

    private:
        static constexpr std::size_t MaximumHandles = 64;
        OpenFile m_Open;
        std::map<std::uint64_t, std::unique_ptr<ReadOnlyFile>> m_Handles;
        std::uint64_t m_LastRequest = 0, m_NextHandle = 0;
        std::uint32_t m_Limit = MaximumPayload;
        bool m_Negotiated = false, m_Poisoned = false;
        ReadOnlyFile& Find(std::uint64_t Handle)
        {
            auto Found = m_Handles.find(Handle);
            if (!Handle || Found == m_Handles.end()) throw RemoteError(ErrorCode::StaleHandle);
            return *Found->second;
        }
    };
}
