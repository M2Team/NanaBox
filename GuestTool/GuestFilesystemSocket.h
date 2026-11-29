// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once

// Include before windows.h in a host executable (Winsock 2 is required).
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <hvsocket.h>
#include "GuestFilesystemClient.h"
#include <memory>
#include <system_error>
#pragma comment(lib, "ws2_32.lib")

namespace NanaBox::GuestFs
{
    constexpr unsigned SocketPort = 27458;

    // The broker supplies the runtime GUID from its authorized registry. A VM
    // display name or a guest-provided address is never accepted here.
    class HostSocket
    {
    public:
        HostSocket(GUID const& Runtime, DWORD TimeoutMilliseconds) : m_Timeout(TimeoutMilliseconds)
        {
            if (!TimeoutMilliseconds || TimeoutMilliseconds > 60000 || ::IsEqualGUID(Runtime, GUID{}))
                throw ProtocolError("Invalid guest filesystem socket parameters");
            WSADATA Data{};
            auto Error = ::WSAStartup(MAKEWORD(2, 2), &Data);
            if (Error) Fail(Error);
            m_Wsa = true;
            try
            {
                m_Socket = ::socket(AF_HYPERV, SOCK_STREAM, HV_PROTOCOL_RAW);
                if (m_Socket == INVALID_SOCKET) Fail(::WSAGetLastError());
                u_long Mode = 1;
                if (::ioctlsocket(m_Socket, FIONBIO, &Mode)) Fail(::WSAGetLastError());
                SOCKADDR_HV Address{};
                Address.Family = AF_HYPERV;
                Address.VmId = Runtime;
                Address.ServiceId = GUID{SocketPort, 0xfacb, 0x11e6, {0xbd, 0x58, 0x64, 0, 0x6a, 0x79, 0x86, 0xd3}};
                if (::connect(m_Socket, reinterpret_cast<sockaddr*>(&Address), sizeof(Address)) == SOCKET_ERROR)
                {
                    Error = ::WSAGetLastError();
                    if (Error != WSAEWOULDBLOCK && Error != WSAEINPROGRESS && Error != WSAEALREADY) Fail(Error);
                    Wait(true, ::GetTickCount64() + m_Timeout);
                    int ConnectError = 0, Length = sizeof(ConnectError);
                    if (::getsockopt(m_Socket, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&ConnectError), &Length))
                        Fail(::WSAGetLastError());
                    if (ConnectError) Fail(ConnectError);
                }
            }
            catch (...) { Close(); throw; }
        }
        ~HostSocket() { Close(); }
        HostSocket(HostSocket const&) = delete;
        HostSocket& operator=(HostSocket const&) = delete;

        void Read(void* Data, std::size_t Size) { Transfer(Data, Size, false); }
        void Write(void const* Data, std::size_t Size) { Transfer(const_cast<void*>(Data), Size, true); }

    private:
        SOCKET m_Socket = INVALID_SOCKET;
        bool m_Wsa = false;
        DWORD m_Timeout;
        [[noreturn]] static void Fail(int Code)
        { throw std::system_error(Code, std::system_category(), "Guest filesystem socket failed"); }
        void Close() noexcept
        {
            if (m_Socket != INVALID_SOCKET) { ::closesocket(m_Socket); m_Socket = INVALID_SOCKET; }
            if (m_Wsa) { ::WSACleanup(); m_Wsa = false; }
        }
        void Wait(bool Writing, ULONGLONG Deadline)
        {
            for (;;)
            {
                auto Now = ::GetTickCount64();
                if (Now >= Deadline) Fail(WSAETIMEDOUT);
                auto Remaining = Deadline - Now;
                timeval Timeout{static_cast<long>(Remaining / 1000), static_cast<long>((Remaining % 1000) * 1000)};
                fd_set Ready, Failed;
                FD_ZERO(&Ready); FD_SET(m_Socket, &Ready);
                FD_ZERO(&Failed); FD_SET(m_Socket, &Failed);
                auto Count = ::select(0, Writing ? nullptr : &Ready, Writing ? &Ready : nullptr, &Failed, &Timeout);
                if (Count == SOCKET_ERROR)
                {
                    auto Error = ::WSAGetLastError(); if (Error == WSAEINTR) continue; Fail(Error);
                }
                if (!Count) Fail(WSAETIMEDOUT);
                if (FD_ISSET(m_Socket, &Failed))
                {
                    int Error = 0, Length = sizeof(Error);
                    if (::getsockopt(m_Socket, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&Error), &Length))
                        Fail(::WSAGetLastError());
                    Fail(Error ? Error : WSAECONNABORTED);
                }
                if (FD_ISSET(m_Socket, &Ready)) return;
            }
        }
        void Transfer(void* Data, std::size_t Size, bool Writing)
        {
            if ((!Data && Size) || Size > MaximumPayload) throw ProtocolError("Invalid filesystem socket transfer");
            auto Deadline = ::GetTickCount64() + m_Timeout;
            auto Current = static_cast<char*>(Data);
            while (Size)
            {
                Wait(Writing, Deadline);
                auto Count = Writing ? ::send(m_Socket, Current, static_cast<int>(Size), 0)
                    : ::recv(m_Socket, Current, static_cast<int>(Size), 0);
                if (Count == SOCKET_ERROR)
                {
                    auto Error = ::WSAGetLastError();
                    if (Error == WSAEWOULDBLOCK || Error == WSAEINTR) continue;
                    Fail(Error);
                }
                if (!Count) Fail(WSAECONNRESET);
                Current += Count; Size -= static_cast<std::size_t>(Count);
            }
        }
    };

    inline std::unique_ptr<Client> ConnectRuntime(GUID const& Runtime, bool AllowWrites = false,
        DWORD TimeoutMilliseconds = 15000)
    {
        auto Transport = std::make_shared<HostSocket>(Runtime, TimeoutMilliseconds);
        auto Result = std::make_unique<Client>(
            [Transport](void* Data, std::size_t Size) { Transport->Read(Data, Size); },
            [Transport](void const* Data, std::size_t Size) { Transport->Write(Data, Size); });
        Result->Negotiate(AllowWrites);
        return Result;
    }
}
#endif
