// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// In-memory tests for the guest filesystem wire protocol. No VM, WinFSP mount,
// or filesystem path is opened by this executable.
#include "../GuestTool/GuestFilesystemClient.h"
#include "../GuestTool/GuestFilesystemReadOnlyServer.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <hvsocket.h>

namespace
{
    int SocketApiStartupCalls = 0;
    int SocketApiCreateCalls = 0;
}

int WSAAPI GuestFsTestWsaStartup(WORD, LPWSADATA);
SOCKET WSAAPI GuestFsTestSocket(int, int, int);
#define WSAStartup GuestFsTestWsaStartup
#define socket GuestFsTestSocket
#include "../GuestTool/GuestFilesystemSocket.h"
#undef socket
#undef WSAStartup

int WSAAPI GuestFsTestWsaStartup(WORD, LPWSADATA)
{
    ++SocketApiStartupCalls;
    return 0;
}

SOCKET WSAAPI GuestFsTestSocket(int, int, int)
{
    ++SocketApiCreateCalls;
    return INVALID_SOCKET;
}
#endif

namespace
{
    using namespace NanaBox::GuestFs;

    int Checks = 0;

    void Check(bool Value, char const* Expression, int Line)
    {
        ++Checks;
        if (!Value)
            throw std::runtime_error(std::string("line ") + std::to_string(Line) +
                ": assertion failed: " + Expression);
    }

#define CHECK(Expression) Check(static_cast<bool>(Expression), #Expression, __LINE__)

    template<typename Function>
    void ThrowsProtocol(Function&& Call, int Line)
    {
        ++Checks;
        try { Call(); }
        catch (ProtocolError const&) { return; }
        throw std::runtime_error("line " + std::to_string(Line) + ": expected ProtocolError");
    }

#define THROWS_PROTOCOL(Expression) ThrowsProtocol([&] { (void)(Expression); }, __LINE__)

    struct Reply
    {
        MessageKind Kind = MessageKind::Reply;
        std::uint64_t Handle = 0;
        Bytes Data;
    };

    struct MemoryPeer
    {
        using Handler = std::function<Reply(Header const&, Bytes const&)>;
        Handler OnRequest;
        std::vector<std::uint8_t> Written;
        std::deque<std::uint8_t> Incoming;
        std::vector<Operation> Operations;
        std::function<void(Bytes&)> MutateResponse;
        std::size_t WriteCalls = 0;
        std::size_t ReadCalls = 0;
        bool FailShortRead = false;

        void Write(void const* Data, std::size_t Length)
        {
            ++WriteCalls;
            auto First = static_cast<std::uint8_t const*>(Data);
            Written.insert(Written.end(), First, First + Length);
        }

        void Read(void* Data, std::size_t Length)
        {
            ++ReadCalls;
            ProcessRequest();
            if (FailShortRead)
            {
                FailShortRead = false;
                auto Partial = (std::min)(Length ? Length - 1 : 0, Incoming.size());
                for (std::size_t I = 0; I < Partial; ++I)
                {
                    static_cast<std::uint8_t*>(Data)[I] = Incoming.front();
                    Incoming.pop_front();
                }
                throw std::runtime_error("simulated peer short read");
            }
            if (Incoming.size() < Length)
                throw std::runtime_error("peer has fewer bytes than ReadExact requested");
            for (std::size_t I = 0; I < Length; ++I)
            {
                static_cast<std::uint8_t*>(Data)[I] = Incoming.front();
                Incoming.pop_front();
            }
        }

        void ProcessRequest()
        {
            if (Written.size() < HeaderBytes) return;
            auto Request = DecodeHeader(Written.data(), HeaderBytes);
            auto Total = HeaderBytes + Request.Length;
            if (Written.size() < Total) return;
            Bytes Payload(Written.begin() + HeaderBytes, Written.begin() + Total);
            Written.erase(Written.begin(), Written.begin() + Total);
            Operations.push_back(Request.Code);
            Reply Value = OnRequest(Request, Payload);
            Header Envelope{Request.Code, Value.Kind,
                static_cast<std::uint32_t>(Value.Data.size()), Request.RequestId, Value.Handle};
            auto Wire = EncodeHeader(Envelope);
            Bytes Frame(Wire.begin(), Wire.end());
            Frame.insert(Frame.end(), Value.Data.begin(), Value.Data.end());
            if (MutateResponse)
            {
                auto Mutation = std::move(MutateResponse);
                MutateResponse = {};
                Mutation(Frame);
            }
            Incoming.insert(Incoming.end(), Frame.begin(), Frame.end());
        }
    };

    MemoryPeer MakePeer()
    {
        MemoryPeer Peer;
        Peer.OnRequest = [](Header const& Request, Bytes const& Payload)
        {
            Reply Result;
            Result.Handle = Request.HandleId;
            switch (Request.Code)
            {
            case Operation::Hello:
            {
                Decoder In(Payload.data(), Payload.size());
                auto VersionValue = In.Number(2);
                auto RequestedFeatures = In.Number(4);
                auto Limit = In.Number(4);
                In.End();
                Encoder Out;
                Out.Number(VersionValue, 2).Number(RequestedFeatures, 4).Number(Limit, 4);
                Result.Data = std::move(Out.Data);
                break;
            }
            case Operation::Open:
                Result.Handle = 0xA17E;
                break;
            case Operation::Read:
                Result.Data = { 'r', 'e', 'a', 'd' };
                break;
            case Operation::Write:
            {
                Decoder In(Payload.data(), Payload.size());
                (void)In.Number(8); auto Length = In.Number(4); (void)In.Raw(Length); In.End();
                Encoder Out; Out.Number(Length, 4); Result.Data = std::move(Out.Data);
                break;
            }
            case Operation::Flush:
            case Operation::Close:
                break;
            default:
                throw std::runtime_error("unexpected operation in success peer");
            }
            return Result;
        };
        return Peer;
    }

    Client MakeClient(MemoryPeer& Peer)
    {
        return Client(
            [&Peer](void* Data, std::size_t Length) { Peer.Read(Data, Length); },
            [&Peer](void const* Data, std::size_t Length) { Peer.Write(Data, Length); });
    }

    Bytes HeaderBytesFor(Header Value)
    {
        auto Wire = EncodeHeader(Value);
        return Bytes(Wire.begin(), Wire.end());
    }

    void SetLittleEndian(Bytes& Wire, std::size_t Offset, std::uint64_t Value, unsigned Width)
    {
        for (unsigned I = 0; I < Width; ++I)
            Wire.at(Offset + I) = static_cast<std::uint8_t>(Value >> (I * 8));
    }

    void TestValidRoundTrip()
    {
        auto Peer = MakePeer(); auto Client = MakeClient(Peer);
        Client.Negotiate(true);
        auto Handle = Client.Open({ "folder", "hello.txt" }, true);
        CHECK(Handle == 0xA17E);
        auto Data = Client.Read(Handle, 7, 8);
        CHECK(std::string(Data.begin(), Data.end()) == "read");
        char const Text[] = "xyz";
        CHECK(Client.Write(Handle, 9, Text, 3) == 3);
        Client.Flush(Handle); Client.Close(Handle);
        CHECK(Peer.Operations == std::vector<Operation>({ Operation::Hello, Operation::Open,
            Operation::Read, Operation::Write, Operation::Flush, Operation::Close }));
    }

    void TestReadOnlyNegotiation()
    {
        auto Peer = MakePeer(); auto Client = MakeClient(Peer);
        Client.Negotiate(false);
        auto Handle = Client.Open({ "readonly.bin" }, false);
        auto Calls = Peer.WriteCalls;
        try { (void)Client.Open({ "blocked.bin" }, true); CHECK(false); }
        catch (RemoteError const& Error) { CHECK(Error.Code == ErrorCode::ReadOnly); }
        CHECK(Peer.WriteCalls == Calls);
        try { (void)Client.Write(Handle, 0, "x", 1); CHECK(false); }
        catch (RemoteError const& Error) { CHECK(Error.Code == ErrorCode::ReadOnly); }
        CHECK(Peer.WriteCalls == Calls);
        CHECK(Client.Read(Handle, 0, 8).size() == 4);
    }

    void TestHeaderValidation()
    {
        Header Valid{Operation::Read, MessageKind::Request, 0, 1, 9};
        auto Wire = HeaderBytesFor(Valid);
        THROWS_PROTOCOL(DecodeHeader(Wire.data(), HeaderBytes - 1));
        THROWS_PROTOCOL(DecodeHeader(Wire.data(), HeaderBytes + 1));

        auto Bad = Wire; Bad[0] = 'X'; THROWS_PROTOCOL(DecodeHeader(Bad.data(), Bad.size()));
        Bad = Wire; SetLittleEndian(Bad, 4, Version + 1, 2); THROWS_PROTOCOL(DecodeHeader(Bad.data(), Bad.size()));
        Bad = Wire; SetLittleEndian(Bad, 6, 0xFFFF, 2); THROWS_PROTOCOL(DecodeHeader(Bad.data(), Bad.size()));
        Bad = Wire; SetLittleEndian(Bad, 8, 3, 4); THROWS_PROTOCOL(DecodeHeader(Bad.data(), Bad.size()));
        Bad = Wire; SetLittleEndian(Bad, 12, MaximumPayload + 1ull, 4); THROWS_PROTOCOL(DecodeHeader(Bad.data(), Bad.size()));
        Bad = Wire; SetLittleEndian(Bad, 16, 0, 8); THROWS_PROTOCOL(DecodeHeader(Bad.data(), Bad.size()));

        Header Invalid{static_cast<Operation>(0), MessageKind::Request, 0, 1, 0};
        THROWS_PROTOCOL(EncodeHeader(Invalid));
        Invalid = Header{Operation::Hello, static_cast<MessageKind>(3), 0, 1, 0};
        THROWS_PROTOCOL(EncodeHeader(Invalid));
        Invalid = Header{Operation::Hello, MessageKind::Request, MaximumPayload + 1, 1, 0};
        THROWS_PROTOCOL(EncodeHeader(Invalid));
        Invalid = Header{Operation::Hello, MessageKind::Request, 0, 0, 0};
        THROWS_PROTOCOL(EncodeHeader(Invalid));
    }

    void TestLengthsUtf8PathsAndOffsets()
    {
        Encoder Out;
        THROWS_PROTOCOL(Out.Number(256, 1));
        THROWS_PROTOCOL(Out.Number(1, 3));
        std::string InvalidUtf8(1, static_cast<char>(0xC0));
        THROWS_PROTOCOL(Out.Text(InvalidUtf8));
        THROWS_PROTOCOL(Out.Text(std::string(1, '\0')));
        THROWS_PROTOCOL(Out.Text(std::string("\xC0\xAF", 2))); // overlong encoding
        THROWS_PROTOCOL(Out.Text(std::string("\xED\xA0\x80", 3))); // surrogate
        THROWS_PROTOCOL(Out.Text(std::string("\xF4\x90\x80\x80", 4))); // above U+10FFFF
        THROWS_PROTOCOL(Out.Text(std::string(MaximumPathBytes + 1, 'a')));
        Bytes TooLarge(MaximumPayload + 1);
        THROWS_PROTOCOL(Out.Raw(TooLarge.data(), TooLarge.size()));
        THROWS_PROTOCOL(Decoder(nullptr, 1));
        THROWS_PROTOCOL(Decoder(TooLarge.data(), TooLarge.size()));

        Decoder Truncated("\x01", 1); THROWS_PROTOCOL(Truncated.Number(2));
        Decoder Trailing("\x01\x00", 2); (void)Trailing.Number(1); THROWS_PROTOCOL(Trailing.End());
        Bytes BadText{1, 0, 0, 0, 0xFF}; Decoder InvalidText(BadText.data(), BadText.size());
        THROWS_PROTOCOL(InvalidText.Text());

        for (auto const& Component : { std::string("."), std::string(".."), std::string("a/b"),
            std::string("a\\b"), std::string("x:y"), InvalidUtf8 })
            THROWS_PROTOCOL(ValidateComponent(Component));
        THROWS_PROTOCOL(EncodePath(Out, std::vector<std::string>(MaximumComponents + 1, "x")));
        THROWS_PROTOCOL(EncodePath(Out, std::vector<std::string>(33, std::string(1024, 'x'))));
        THROWS_PROTOCOL(ValidateIoRange(static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)()), 1));
        THROWS_PROTOCOL(ValidateIoRange(0, MaximumPayload));

        auto Peer = MakePeer(); auto Client = MakeClient(Peer); Client.Negotiate(true);
        auto Before = Peer.WriteCalls;
        THROWS_PROTOCOL(Client.Open({ ".." }, false));
        THROWS_PROTOCOL(Client.Open({ InvalidUtf8 }, false));
        THROWS_PROTOCOL(Client.Read(0xA17E, static_cast<std::uint64_t>((std::numeric_limits<std::int64_t>::max)()), 1));
        CHECK(Peer.WriteCalls == Before);
        CHECK(Client.Open({ "valid" }, false) == 0xA17E);
    }

    enum class Mismatch { RequestId, Operation, Handle, RequestKind, OpenZeroHandle };

    void TestReplyMismatches()
    {
        for (auto Case : { Mismatch::RequestId, Mismatch::Operation, Mismatch::Handle,
            Mismatch::RequestKind, Mismatch::OpenZeroHandle })
        {
            auto Peer = MakePeer(); auto Client = MakeClient(Peer); Client.Negotiate(true);
            auto Handle = Client.Open({ "file" }, false);
            Peer.MutateResponse = [Case, Handle](Bytes& Frame)
            {
                if (Case == Mismatch::OpenZeroHandle)
                {
                    SetLittleEndian(Frame, 24, 0, 8);
                    return;
                }
                if (Case == Mismatch::RequestId) SetLittleEndian(Frame, 16, 9000, 8);
                else if (Case == Mismatch::Operation) SetLittleEndian(Frame, 6, static_cast<std::uint16_t>(Operation::Close), 2);
                else if (Case == Mismatch::Handle) SetLittleEndian(Frame, 24, Handle + 1, 8);
                else if (Case == Mismatch::RequestKind) SetLittleEndian(Frame, 8, static_cast<std::uint32_t>(MessageKind::Request), 4);
            };
            THROWS_PROTOCOL(Client.Read(Handle, 0, 4));
            auto Writes = Peer.WriteCalls; auto Reads = Peer.ReadCalls;
            THROWS_PROTOCOL(Client.Close(Handle));
            CHECK(Peer.WriteCalls == Writes && Peer.ReadCalls == Reads);
        }
    }

    void TestOversizedReadAndFrame()
    {
        {
            auto Peer = MakePeer(); auto Client = MakeClient(Peer); Client.Negotiate(true);
            auto Handle = Client.Open({ "file" }, false);
            Peer.MutateResponse = [](Bytes& Frame) { SetLittleEndian(Frame, 12, MaximumPayload + 1ull, 4); };
            THROWS_PROTOCOL(Client.Read(Handle, 0, 1));
            auto Writes = Peer.WriteCalls; auto Reads = Peer.ReadCalls;
            THROWS_PROTOCOL(Client.Close(Handle));
            CHECK(Peer.WriteCalls == Writes && Peer.ReadCalls == Reads);
        }
        {
            auto Peer = MakePeer(); auto Client = MakeClient(Peer); Client.Negotiate(true);
            auto Handle = Client.Open({ "file" }, false);
            Peer.MutateResponse = [](Bytes& Frame) { Frame.insert(Frame.end(), 4, 'x'); };
            THROWS_PROTOCOL(Client.Read(Handle, 0, 1));
            auto Writes = Peer.WriteCalls;
            THROWS_PROTOCOL(Client.Close(Handle)); CHECK(Peer.WriteCalls == Writes);
        }
    }

    void TestTransportFailurePoisons()
    {
        auto Peer = MakePeer(); auto Client = MakeClient(Peer); Client.Negotiate(true);
        auto Handle = Client.Open({ "file" }, false);
        Peer.FailShortRead = true;
        ++Checks;
        bool ShortReadPropagated = false;
        try { (void)Client.Read(Handle, 0, 4); }
        catch (std::runtime_error const& Error)
        {
            ShortReadPropagated = std::string(Error.what()) == "simulated peer short read";
        }
        if (!ShortReadPropagated) throw std::runtime_error("short-read transport exception was not propagated");
        auto Writes = Peer.WriteCalls; auto Reads = Peer.ReadCalls;
        THROWS_PROTOCOL(Client.Read(Handle, 4, 4));
        CHECK(Peer.WriteCalls == Writes && Peer.ReadCalls == Reads);
    }

    void TestRemoteErrorRangeAndRecovery()
    {
        {
            auto Peer = MakePeer(); auto Client = MakeClient(Peer); Client.Negotiate(true);
            auto Handle = Client.Open({ "file" }, false);
            Peer.OnRequest = [](Header const& Request, Bytes const&)
            {
                if (Request.Code == Operation::Read)
                {
                    Encoder Out; Out.Number(static_cast<std::uint32_t>(ErrorCode::NotFound), 4);
                    return Reply{MessageKind::Error, Request.HandleId, std::move(Out.Data)};
                }
                Reply Result;
                if (Request.Code == Operation::Open) Result.Handle = 0xA17E;
                else if (Request.Code == Operation::Hello)
                { Encoder Out; Out.Number(Version, 2).Number(3, 4).Number(MaximumPayload, 4); Result.Data = std::move(Out.Data); }
                return Result;
            };
            try { (void)Client.Read(Handle, 0, 4); CHECK(false); }
            catch (RemoteError const& Error) { CHECK(Error.Code == ErrorCode::NotFound); }
            auto Writes = Peer.WriteCalls;
            // Change the peer back to a successful read. A valid remote error is recoverable.
            Peer.OnRequest = [](Header const& Request, Bytes const&)
            {
                Reply Result; Result.Handle = Request.HandleId;
                if (Request.Code == Operation::Read) Result.Data = { 'o', 'k' };
                return Result;
            };
            CHECK(Client.Read(Handle, 0, 4) == Bytes({ 'o', 'k' })); CHECK(Peer.WriteCalls > Writes);
        }
        for (auto Invalid : { 0u, static_cast<unsigned>(ErrorCode::IoError) + 1 })
        {
            auto Peer = MakePeer(); auto Client = MakeClient(Peer); Client.Negotiate(true);
            auto Handle = Client.Open({ "file" }, false);
            Peer.OnRequest = [Invalid](Header const& Request, Bytes const&)
            {
                Encoder Out; Out.Number(Invalid, 4);
                return Reply{MessageKind::Error, Request.HandleId, std::move(Out.Data)};
            };
            THROWS_PROTOCOL(Client.Read(Handle, 0, 4));
            auto Writes = Peer.WriteCalls;
            THROWS_PROTOCOL(Client.Close(Handle)); CHECK(Peer.WriteCalls == Writes);
        }
    }

    void TestInvalidNegotiationPoisons()
    {
        auto Peer = MakePeer();
        Peer.OnRequest = [](Header const&, Bytes const&)
        {
            Encoder Out; Out.Number(Version + 1, 2).Number(1, 4).Number(MaximumPayload, 4);
            return Reply{MessageKind::Reply, 0, std::move(Out.Data)};
        };
        auto Client = MakeClient(Peer);
        THROWS_PROTOCOL(Client.Negotiate(true));
        auto Writes = Peer.WriteCalls; auto Reads = Peer.ReadCalls;
        THROWS_PROTOCOL(Client.Negotiate(true));
        CHECK(Peer.WriteCalls == Writes && Peer.ReadCalls == Reads);
    }

    struct BackendState
    {
        std::string Content = "memory";
        std::vector<std::string> LastPath;
        std::size_t Opens = 0, Reads = 0, Destructors = 0;
        bool ThrowOnRead = false, Overread = false, ReturnNull = false;
    };

    class MemoryFile final : public ReadOnlyFile
    {
        std::shared_ptr<BackendState> State;
    public:
        explicit MemoryFile(std::shared_ptr<BackendState> Value) : State(std::move(Value)) { }
        ~MemoryFile() override { ++State->Destructors; }
        Bytes Read(std::uint64_t Offset, std::uint32_t Length) override
        {
            ++State->Reads;
            if (State->ThrowOnRead) throw std::runtime_error("SECRET guest path and backend details");
            if (State->Overread) return Bytes(static_cast<std::size_t>(Length) + 1, 'X');
            if (Offset >= State->Content.size()) return {};
            auto Count = (std::min)(static_cast<std::size_t>(Length), State->Content.size() - static_cast<std::size_t>(Offset));
            return Bytes(State->Content.begin() + static_cast<std::ptrdiff_t>(Offset),
                State->Content.begin() + static_cast<std::ptrdiff_t>(Offset + Count));
        }
    };

    ReadOnlySession::OpenFile MakeBackend(std::shared_ptr<BackendState> State)
    {
        return [State = std::move(State)](std::vector<std::string> const& Path)
        {
            ++State->Opens; State->LastPath = Path;
            if (State->ReturnNull) return std::unique_ptr<ReadOnlyFile>{};
            return std::unique_ptr<ReadOnlyFile>(new MemoryFile(State));
        };
    }

    Bytes HelloPayload(std::uint64_t Features = 3)
    {
        Encoder Out; Out.Number(Version, 2).Number(Features, 4).Number(MaximumPayload, 4);
        return std::move(Out.Data);
    }

    Bytes OpenPayload(std::vector<std::string> const& Path, bool Writable = false)
    {
        Encoder Out; EncodePath(Out, Path); Out.Number(Writable ? 1 : 0, 4);
        return std::move(Out.Data);
    }

    Bytes ReadPayload(std::uint64_t Offset, std::uint32_t Length)
    {
        Encoder Out; Out.Number(Offset, 8).Number(Length, 4); return std::move(Out.Data);
    }

    ReadOnlySession::Response SessionCall(ReadOnlySession& Session, Operation Code,
        std::uint64_t RequestId, std::uint64_t Handle = 0, Bytes Payload = {})
    {
        Header Request{Code, MessageKind::Request, static_cast<std::uint32_t>(Payload.size()), RequestId, Handle};
        return Session.Process(Request, Payload);
    }

    ErrorCode ErrorOf(ReadOnlySession::Response const& Response)
    {
        CHECK(Response.Envelope.Kind == MessageKind::Error);
        Decoder In(Response.Data.data(), Response.Data.size());
        auto Code = In.Number(4); In.End(); return static_cast<ErrorCode>(Code);
    }

    void TestReadOnlySessionClientRoundTrip()
    {
        {
            auto RawState = std::make_shared<BackendState>(); ReadOnlySession Raw(MakeBackend(RawState));
            (void)SessionCall(Raw, Operation::Hello, 1, 0, HelloPayload());
            auto WritableOpen = SessionCall(Raw, Operation::Open, 2, 0, OpenPayload({ "denied" }, true));
            CHECK(ErrorOf(WritableOpen) == ErrorCode::ReadOnly && RawState->Opens == 0);
            Encoder WriteBody; WriteBody.Number(0, 8).Number(1, 4).Number('x', 1);
            auto WriteReply = SessionCall(Raw, Operation::Write, 3, 77, std::move(WriteBody.Data));
            CHECK(ErrorOf(WriteReply) == ErrorCode::ReadOnly && RawState->Reads == 0);
        }
        auto State = std::make_shared<BackendState>(); State->Content = "session contents";
        ReadOnlySession Session(MakeBackend(State));
        auto Peer = MakePeer();
        Peer.OnRequest = [&Session](Header const& Request, Bytes const& Payload)
        {
            auto Response = Session.Process(Request, Payload);
            return Reply{Response.Envelope.Kind, Response.Envelope.HandleId, std::move(Response.Data)};
        };
        auto Client = MakeClient(Peer);
        Client.Negotiate(true); // Server advertises read only even when client permits writes.
        auto Handle = Client.Open({ "export", "file.bin" }, false);
        CHECK(Handle == 1);
        CHECK(State->Opens == 1 && State->LastPath == std::vector<std::string>({ "export", "file.bin" }));
        auto Data = Client.Read(Handle, 0, 32);
        CHECK(std::string(Data.begin(), Data.end()) == State->Content);
        auto WritesBefore = Peer.WriteCalls;
        try { (void)Client.Open({ "export", "write.bin" }, true); CHECK(false); }
        catch (RemoteError const& Error) { CHECK(Error.Code == ErrorCode::ReadOnly); }
        try { (void)Client.Write(Handle, 0, "x", 1); CHECK(false); }
        catch (RemoteError const& Error) { CHECK(Error.Code == ErrorCode::ReadOnly); }
        CHECK(Peer.WriteCalls == WritesBefore); // Client blocks both without sending frames.
        Client.Close(Handle);
        CHECK(State->Destructors == 1);
    }

    void TestSessionHandshakeAndPoisonCleanup()
    {
        {
            auto State = std::make_shared<BackendState>(); ReadOnlySession Session(MakeBackend(State));
            auto Open = OpenPayload({ "before-hello" });
            ++Checks;
            try { (void)SessionCall(Session, Operation::Open, 1, 0, Open); throw std::runtime_error("expected protocol rejection"); }
            catch (ProtocolError const&) { }
            CHECK(State->Opens == 0);
        }
        {
            auto State = std::make_shared<BackendState>(); ReadOnlySession Session(MakeBackend(State));
            (void)SessionCall(Session, Operation::Hello, 1, 0, HelloPayload());
            auto First = SessionCall(Session, Operation::Open, 2, 0, OpenPayload({ "held" }));
            CHECK(First.Envelope.HandleId == 1);
            ++Checks;
            try { (void)SessionCall(Session, Operation::Hello, 3, 0, HelloPayload()); throw std::runtime_error("expected repeated hello rejection"); }
            catch (ProtocolError const&) { }
            CHECK(State->Destructors == 1);
            ++Checks;
            try { (void)SessionCall(Session, Operation::Close, 4, 1); throw std::runtime_error("poisoned session remained usable"); }
            catch (ProtocolError const&) { }
        }
        {
            auto State = std::make_shared<BackendState>(); ReadOnlySession Session(MakeBackend(State));
            (void)SessionCall(Session, Operation::Hello, 1, 0, HelloPayload());
            auto First = SessionCall(Session, Operation::Open, 2, 0, OpenPayload({ "held" }));
            CHECK(First.Envelope.HandleId == 1);
            ++Checks;
            try { (void)SessionCall(Session, Operation::Read, 2, 1, ReadPayload(0, 1)); throw std::runtime_error("expected request id rejection"); }
            catch (ProtocolError const&) { }
            CHECK(State->Destructors == 1);
        }
    }

    void TestHandleQuotaAndUnknownHandle()
    {
        auto State = std::make_shared<BackendState>(); ReadOnlySession Session(MakeBackend(State));
        (void)SessionCall(Session, Operation::Hello, 1, 0, HelloPayload());
        std::vector<std::uint64_t> Handles;
        for (std::uint64_t Id = 2; Id < 66; ++Id)
        {
            auto Open = SessionCall(Session, Operation::Open, Id, 0, OpenPayload({ "handle" }));
            CHECK(Open.Envelope.Kind == MessageKind::Reply);
            Handles.push_back(Open.Envelope.HandleId);
        }
        CHECK(Handles.size() == 64 && State->Opens == 64);
        auto Full = SessionCall(Session, Operation::Open, 66, 0, OpenPayload({ "overflow" }));
        CHECK(ErrorOf(Full) == ErrorCode::Busy && State->Opens == 64);
        auto Closed = SessionCall(Session, Operation::Close, 67, Handles.front());
        CHECK(Closed.Envelope.Kind == MessageKind::Reply && State->Destructors == 1);
        auto Replacement = SessionCall(Session, Operation::Open, 68, 0, OpenPayload({ "replacement" }));
        CHECK(Replacement.Envelope.Kind == MessageKind::Reply && Replacement.Envelope.HandleId == 65);
        CHECK(State->Opens == 65);
        auto Unknown = SessionCall(Session, Operation::Read, 69, 999, ReadPayload(0, 1));
        CHECK(ErrorOf(Unknown) == ErrorCode::StaleHandle);
        auto Valid = SessionCall(Session, Operation::Read, 70, Handles[1], ReadPayload(0, 4));
        CHECK(Valid.Envelope.Kind == MessageKind::Reply);
    }

    void TestBackendErrorContainmentAndRecovery()
    {
        auto State = std::make_shared<BackendState>(); ReadOnlySession Session(MakeBackend(State));
        (void)SessionCall(Session, Operation::Hello, 1, 0, HelloPayload());
        auto Open = SessionCall(Session, Operation::Open, 2, 0, OpenPayload({ "opaque" }));
        auto Handle = Open.Envelope.HandleId;

        State->Overread = true;
        auto TooMuch = SessionCall(Session, Operation::Read, 3, Handle, ReadPayload(0, 4));
        CHECK(ErrorOf(TooMuch) == ErrorCode::IoError);
        CHECK(TooMuch.Data.size() == 4);

        State->Overread = false; State->ThrowOnRead = true;
        auto Exception = SessionCall(Session, Operation::Read, 4, Handle, ReadPayload(0, 4));
        CHECK(ErrorOf(Exception) == ErrorCode::IoError);
        std::string ErrorWire(Exception.Data.begin(), Exception.Data.end());
        CHECK(ErrorWire.find("SECRET") == std::string::npos);
        CHECK(State->Destructors == 0); // Remote errors leave this session usable.

        State->ThrowOnRead = false;
        auto Recovered = SessionCall(Session, Operation::Read, 5, Handle, ReadPayload(0, 4));
        CHECK(Recovered.Envelope.Kind == MessageKind::Reply);
        auto Write = SessionCall(Session, Operation::Write, 6, Handle, Bytes{});
        CHECK(ErrorOf(Write) == ErrorCode::ReadOnly);
        auto Unsupported = SessionCall(Session, Operation::Enumerate, 7, Handle, Bytes{});
        CHECK(ErrorOf(Unsupported) == ErrorCode::Unsupported);
    }

    void TestSessionLifetimeIsolation()
    {
        auto State = std::make_shared<BackendState>();
        {
            ReadOnlySession Session(MakeBackend(State));
            (void)SessionCall(Session, Operation::Hello, 1, 0, HelloPayload());
            CHECK(SessionCall(Session, Operation::Open, 2, 0, OpenPayload({ "one" })).Envelope.HandleId == 1);
            CHECK(SessionCall(Session, Operation::Open, 3, 0, OpenPayload({ "two" })).Envelope.HandleId == 2);
            CHECK(State->Destructors == 0);
        }
        CHECK(State->Destructors == 2); // Session destruction closes every outstanding file.

        auto StateA = std::make_shared<BackendState>(); StateA->Content = "A";
        auto StateB = std::make_shared<BackendState>(); StateB->Content = "B";
        ReadOnlySession A(MakeBackend(StateA)); ReadOnlySession B(MakeBackend(StateB));
        for (auto* Session : { &A, &B }) (void)SessionCall(*Session, Operation::Hello, 1, 0, HelloPayload());
        auto OpenA = SessionCall(A, Operation::Open, 2, 0, OpenPayload({ "same-number" }));
        auto OpenB = SessionCall(B, Operation::Open, 2, 0, OpenPayload({ "same-number" }));
        CHECK(OpenA.Envelope.HandleId == 1 && OpenB.Envelope.HandleId == 1);
        auto ReadA = SessionCall(A, Operation::Read, 3, 1, ReadPayload(0, 8));
        auto ReadB = SessionCall(B, Operation::Read, 3, 1, ReadPayload(0, 8));
        CHECK(ReadA.Data == Bytes({ 'A' }) && ReadB.Data == Bytes({ 'B' }));
    }

#ifdef _WIN32
    void TestSocketParametersFailBeforeWsaOrSocket()
    {
        using NanaBox::GuestFs::HostSocket;
        GUID Runtime{0x12345678, 0x1234, 0x5678, {1, 2, 3, 4, 5, 6, 7, 8}};
        GUID Nil{};
        auto ExpectRejectedWithoutSocket = [](GUID const& Id, DWORD Timeout)
        {
            auto StartupBefore = SocketApiStartupCalls;
            auto SocketBefore = SocketApiCreateCalls;
            ++Checks;
            try { HostSocket Invalid(Id, Timeout); (void)Invalid; }
            catch (ProtocolError const&) { }
            catch (...) { throw std::runtime_error("socket parameter rejection used wrong exception"); }
            CHECK(SocketApiStartupCalls == StartupBefore);
            CHECK(SocketApiCreateCalls == SocketBefore);
        };
        ExpectRejectedWithoutSocket(Nil, 1000);
        ExpectRejectedWithoutSocket(Runtime, 0);
        ExpectRejectedWithoutSocket(Runtime, 60001);
    }
#endif
}

int main()
{
    try
    {
        TestValidRoundTrip(); std::cout << "valid-roundtrip ok\n";
        TestReadOnlyNegotiation(); std::cout << "readonly ok\n";
        TestHeaderValidation(); std::cout << "headers ok\n";
        TestLengthsUtf8PathsAndOffsets(); std::cout << "bounds ok\n";
        TestReplyMismatches(); std::cout << "mismatch ok\n";
        TestOversizedReadAndFrame(); std::cout << "oversize ok\n";
        TestTransportFailurePoisons(); std::cout << "transport ok\n";
        TestRemoteErrorRangeAndRecovery(); std::cout << "remote-errors ok\n";
        TestInvalidNegotiationPoisons(); std::cout << "negotiation ok\n";
        TestReadOnlySessionClientRoundTrip(); std::cout << "readonly-session-client ok\n";
        TestSessionHandshakeAndPoisonCleanup(); std::cout << "session-poison-cleanup ok\n";
        TestHandleQuotaAndUnknownHandle(); std::cout << "handle-quota ok\n";
        TestBackendErrorContainmentAndRecovery(); std::cout << "backend-errors ok\n";
        TestSessionLifetimeIsolation(); std::cout << "session-isolation ok\n";
#ifdef _WIN32
        TestSocketParametersFailBeforeWsaOrSocket(); std::cout << "socket-guard ok\n";
#endif
        std::cout << "GuestFilesystemProtocolTests: PASS (" << Checks << " assertions)\n";
        return 0;
    }
    catch (std::exception const& Error)
    {
        std::cerr << "GuestFilesystemProtocolTests: FAIL: " << Error.what() << "\n";
        return 1;
    }
}
