// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <winsock2.h>
#include <windows.h>
#include <array>
#include <cstring>
#include <cwchar>
#include <string>
#include <stdexcept>
#include <utility>
#pragma comment(lib, "ws2_32.lib")

namespace NanaBox::SocketTransfer
{
    inline constexpr size_t TicketSize = 628;
    static_assert(sizeof(WSAPROTOCOL_INFOW) == TicketSize, "Windows socket ticket ABI changed");
    using Ticket = std::array<unsigned char, TicketSize>;

    class Error : public std::runtime_error
    {
    public:
        int Code;
        Error(char const* Message, int Value) : std::runtime_error(std::string(Message) + " (Winsock " + std::to_string(Value) + ")"), Code(Value) {}
    };

    // The caller owns WSAStartup/WSACleanup. Socket and ticket contents must
    // never be logged or read from guest file metadata.
    class Socket
    {
        SOCKET Value = INVALID_SOCKET;
    public:
        explicit Socket(SOCKET Handle = INVALID_SOCKET) noexcept : Value(Handle) {}
        ~Socket() { if (Value != INVALID_SOCKET) ::closesocket(Value); }
        Socket(Socket const&) = delete;
        Socket& operator=(Socket const&) = delete;
        Socket(Socket&& Other) noexcept : Value(std::exchange(Other.Value, INVALID_SOCKET)) {}
        Socket& operator=(Socket&& Other) noexcept
        {
            if (this != &Other)
            {
                if (Value != INVALID_SOCKET) ::closesocket(Value);
                Value = std::exchange(Other.Value, INVALID_SOCKET);
            }
            return *this;
        }
        SOCKET Get() const noexcept { return Value; }
        SOCKET Release() noexcept { return std::exchange(Value, INVALID_SOCKET); }
        void Revoke() const noexcept { if (Value != INVALID_SOCKET) ::shutdown(Value, SD_BOTH); }
    };

    inline Ticket ExportConnected(SOCKET Source, HANDLE PinnedReceiverProcess)
    {
        DWORD ActualReceiverProcessId = ::GetProcessId(PinnedReceiverProcess);
        if (!ActualReceiverProcessId || ::WaitForSingleObject(PinnedReceiverProcess, 0) != WAIT_TIMEOUT)
            throw Error("A live pinned receiver process is required", WSAEINVAL);
        sockaddr_storage Peer{}; int Length = sizeof(Peer);
        if (::getpeername(Source, reinterpret_cast<sockaddr*>(&Peer), &Length) == SOCKET_ERROR)
            throw Error("Only a connected socket can be handed off", ::WSAGetLastError());
        WSAPROTOCOL_INFOW Info{};
        // The broker must obtain this PID from authenticated local RPC and pin
        // its process handle; a claimed PID in a request is never sufficient.
        if (::WSADuplicateSocketW(Source, ActualReceiverProcessId, &Info) == SOCKET_ERROR)
            throw Error("Cannot export the connected socket", ::WSAGetLastError());
        Ticket Result{}; std::memcpy(Result.data(), &Info, sizeof(Info));
        return Result;
    }

    inline Socket ImportConnected(Ticket const& Value, int ExpectedFamily, int ExpectedProtocol)
    {
        WSAPROTOCOL_INFOW Info{}; std::memcpy(&Info, Value.data(), sizeof(Info));
        if (Info.iSocketType != SOCK_STREAM || Info.iAddressFamily != ExpectedFamily ||
            Info.iProtocol != ExpectedProtocol || Info.iProtocolMaxOffset != 0 ||
            !std::wmemchr(Info.szProtocol, L'\0', sizeof(Info.szProtocol) / sizeof(Info.szProtocol[0])))
            throw Error("The socket ticket does not match the approved transport", WSAEINVAL);
        Socket Result(::WSASocketW(FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO, FROM_PROTOCOL_INFO,
            &Info, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT));
        if (Result.Get() == INVALID_SOCKET) throw Error("Cannot import the socket ticket", ::WSAGetLastError());
        sockaddr_storage Peer{}; int Length = sizeof(Peer);
        if (::getpeername(Result.Get(), reinterpret_cast<sockaddr*>(&Peer), &Length) == SOCKET_ERROR)
            throw Error("The imported socket is not connected", ::WSAGetLastError());
        if (Length < static_cast<int>(sizeof(ADDRESS_FAMILY)) || Peer.ss_family != ExpectedFamily)
            throw Error("The imported socket peer has the wrong transport", WSAEINVAL);
        return Result;
    }
}
