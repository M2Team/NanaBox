// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Windows.h>
#include <objbase.h>
#include <winrt/base.h>
#include <algorithm>
#include <string>
#include "RuntimeControl.h"
#include "NativeCheckpointRequest.h"
#include "HcsProcessRequest.h"

// Shared wire/identity rules for the client, worker and their internal checks.
// No HCS ownership, XAML or application-window dependency belongs here.
namespace NanaBox::RuntimeControlDetail
{
    using Json = nlohmann::json;
    constexpr DWORD MaximumMessage = 64 * 1024;

    inline winrt::handle MakeEvent()
    {
        winrt::handle Result(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
        winrt::check_pointer(Result.get());
        return Result;
    }

    inline void Transfer(HANDLE Pipe, void* Buffer, DWORD Size, bool Write, ULONGLONG Deadline)
    {
        auto Position = static_cast<unsigned char*>(Buffer);
        while (Size)
        {
            auto Event = MakeEvent();
            OVERLAPPED Operation{};
            Operation.hEvent = Event.get();
            DWORD Transferred = 0;
            BOOL Done = Write ? ::WriteFile(Pipe, Position, Size, &Transferred, &Operation)
                : ::ReadFile(Pipe, Position, Size, &Transferred, &Operation);
            if (!Done)
            {
                auto Error = ::GetLastError();
                if (Error != ERROR_IO_PENDING) winrt::throw_hresult(HRESULT_FROM_WIN32(Error));
                auto Now = ::GetTickCount64();
                auto Wait = ::WaitForSingleObject(Event.get(), Now >= Deadline ? 0 :
                    static_cast<DWORD>((std::min)(Deadline - Now, static_cast<ULONGLONG>(MAXDWORD - 1))));
                if (Wait != WAIT_OBJECT_0)
                {
                    ::CancelIoEx(Pipe, &Operation);
                    // OVERLAPPED and its event must outlive cancellation.
                    BOOL Completed = ::GetOverlappedResult(Pipe, &Operation, &Transferred, TRUE);
                    if (Wait == WAIT_TIMEOUT && Completed && Transferred)
                    {
                        Position += Transferred;
                        Size -= Transferred;
                        continue;
                    }
                    winrt::throw_hresult(HRESULT_FROM_WIN32(Wait == WAIT_TIMEOUT ? ERROR_TIMEOUT : ERROR_OPERATION_ABORTED));
                }
                winrt::check_bool(::GetOverlappedResult(Pipe, &Operation, &Transferred, FALSE));
            }
            if (!Transferred) winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_BROKEN_PIPE));
            Position += Transferred;
            Size -= Transferred;
        }
    }

    inline Json ReadMessage(HANDLE Pipe, ULONGLONG Deadline)
    {
        DWORD Size = 0;
        Transfer(Pipe, &Size, sizeof(Size), false, Deadline);
        if (!Size || Size > MaximumMessage) throw winrt::hresult_invalid_argument(L"Invalid runtime message size.");
        std::string Text(Size, '\0');
        Transfer(Pipe, Text.data(), Size, false, Deadline);
        return Json::parse(Text, [](int Depth, Json::parse_event_t, Json&)
        {
            if (Depth > 16) throw winrt::hresult_invalid_argument(L"Runtime message nesting is too deep.");
            return true;
        });
    }

    inline void WriteMessage(HANDLE Pipe, Json const& Message, ULONGLONG Deadline)
    {
        auto Text = Message.dump();
        if (Text.empty() || Text.size() > MaximumMessage) throw winrt::hresult_invalid_argument(L"Runtime message is too large.");
        DWORD Size = static_cast<DWORD>(Text.size());
        Transfer(Pipe, &Size, sizeof(Size), true, Deadline);
        Transfer(Pipe, Text.data(), Size, true, Deadline);
    }

    inline bool HasProtocolVersion(Json const& Message)
    {
        return Message.is_object() && Message.contains("Version") && Message.at("Version").is_number_integer() &&
            Message.at("Version").get<std::uint64_t>() == 1;
    }

    inline std::string ValidateInstance(Json const& Instance)
    {
        if (!Instance.is_object() || Instance.size() != 4 || !Instance.contains("RuntimeId") ||
            !Instance.at("RuntimeId").is_string())
            throw winrt::hresult_invalid_argument(L"Invalid runtime instance identity.");
        auto Id = Instance.at("RuntimeId").get<std::string>();
        if (Id.size() == 38 && Id.front() == '{' && Id.back() == '}') Id = Id.substr(1, 36);
        if (Id.size() != 36) throw winrt::hresult_invalid_argument(L"Invalid runtime instance identity.");
        for (size_t Index = 0; Index < Id.size(); ++Index)
        {
            char Ch = Id[Index];
            bool Separator = Index == 8 || Index == 13 || Index == 18 || Index == 23;
            if (Separator ? Ch != '-' : !((Ch >= '0' && Ch <= '9') || (Ch >= 'a' && Ch <= 'f') || (Ch >= 'A' && Ch <= 'F')))
                throw winrt::hresult_invalid_argument(L"Invalid runtime instance identity.");
        }
        GUID Parsed{};
        auto Text = winrt::to_hstring("{" + Id + "}");
        if (FAILED(::CLSIDFromString(Text.c_str(), &Parsed)) || ::IsEqualGUID(Parsed, GUID{}))
            throw winrt::hresult_invalid_argument(L"Invalid runtime instance identity.");
        for (auto Key : {"ProcessId", "ProcessCreationTime", "Generation"})
        {
            if (!Instance.contains(Key) || !Instance.at(Key).is_number_integer() ||
                (!Instance.at(Key).is_number_unsigned() && Instance.at(Key).get<std::int64_t>() <= 0) ||
                Instance.at(Key).get<std::uint64_t>() == 0)
                throw winrt::hresult_invalid_argument(L"Invalid runtime instance identity.");
        }
        if (Instance.at("ProcessId").get<std::uint64_t>() > MAXDWORD)
            throw winrt::hresult_invalid_argument(L"Invalid runtime owner process.");
        return Id;
    }

    inline std::uint64_t CreationTime(HANDLE Process)
    {
        FILETIME Created{}, Exited{}, Kernel{}, User{};
        winrt::check_bool(::GetProcessTimes(Process, &Created, &Exited, &Kernel, &User));
        return (static_cast<std::uint64_t>(Created.dwHighDateTime) << 32) | Created.dwLowDateTime;
    }

    inline void RequireInstance(Json const& Expected, Json const& Current)
    {
        auto ExpectedId = ValidateInstance(Expected), CurrentId = ValidateInstance(Current);
        if (::_stricmp(ExpectedId.c_str(), CurrentId.c_str()) != 0 ||
            Expected.at("ProcessId") != Current.at("ProcessId") ||
            Expected.at("ProcessCreationTime") != Current.at("ProcessCreationTime") ||
            Expected.at("Generation") != Current.at("Generation"))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH), L"The virtual machine runtime instance has changed.");
    }

    inline std::string ValidateRequest(Json const& Request)
    {
        if (!HasProtocolVersion(Request) || !Request.contains("Command") ||
            !Request.at("Command").is_string()) throw winrt::hresult_invalid_argument(L"Unsupported runtime control request.");
        auto Command = Request.at("Command").get<std::string>();
        bool Network = Command == "SetNetworkConnection";
        bool Checkpoint = Command == "NativeCheckpoint";
        bool Process = Command == "GuestProcess";
        if (!Network && !Checkpoint && !Process && Command != "Status" && Command != "Pause" && Command != "Resume" &&
            Command != "Shutdown" && Command != "Restart" && Command != "ForcePowerOff" &&
            Command != "ForceRestart" && Command != "Save" && Command != "Reload")
            throw winrt::hresult_invalid_argument(L"Unknown runtime operation.");
        for (auto It = Request.begin(); It != Request.end(); ++It)
            if (It.key() != "Version" && It.key() != "Command" && It.key() != "ExpectedInstance" &&
                !(Network && (It.key() == "Index" || It.key() == "Connected")) && !((Checkpoint||Process) && It.key() == "Request"))
                throw winrt::hresult_invalid_argument(L"Unexpected runtime control argument.");
        if (Request.contains("ExpectedInstance")) ValidateInstance(Request.at("ExpectedInstance"));
        if(Process)
        {
            if(!Request.contains("ExpectedInstance"))throw winrt::hresult_invalid_argument(L"Process control requires the exact runtime instance.");
            (void)HcsWorkflows::ParseProcessRequest(Request.at("Request"));
        }
        if (Checkpoint)
        {
            if (!Request.contains("ExpectedInstance"))
                throw winrt::hresult_invalid_argument(L"Checkpoint control requires the exact runtime instance.");
            (void)NanaBox::ParseNativeCheckpointRequest(Request.at("Request"));
        }
        if (Network && (!Request.contains("Index") || !Request.at("Index").is_number_integer() ||
            Request.at("Index").get<std::int64_t>() < 0 || Request.at("Index").get<std::uint64_t>() > 1023 ||
            !Request.contains("Connected") || !Request.at("Connected").is_boolean()))
            throw winrt::hresult_invalid_argument(L"Invalid network connection request.");
        return Command;
    }

    inline bool IsTrustedServer(HANDLE Pipe)
    {
        ULONG ProcessId = 0;
        winrt::check_bool(::GetNamedPipeServerProcessId(Pipe, &ProcessId));
        winrt::handle Process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, ProcessId));
        winrt::check_pointer(Process.get());
        HANDLE RawToken = nullptr;
        winrt::check_bool(::OpenProcessToken(Process.get(), TOKEN_QUERY, &RawToken));
        winrt::handle Token(RawToken);
        TOKEN_ELEVATION Elevation{};
        DWORD Size = 0;
        winrt::check_bool(::GetTokenInformation(Token.get(), TokenElevation, &Elevation, sizeof(Elevation), &Size));
        return Elevation.TokenIsElevated != 0;
    }

    inline winrt::handle OpenPipe(std::wstring const& PipeName, ULONGLONG Deadline)
    {
        winrt::handle Pipe;
        for (;;)
        {
            Pipe.attach(::CreateFileW(PipeName.c_str(), FILE_READ_DATA | FILE_WRITE_DATA | SYNCHRONIZE,
                0, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr));
            if (Pipe.get() != INVALID_HANDLE_VALUE) break;
            auto Error = ::GetLastError();
            if (Error != ERROR_PIPE_BUSY && Error != ERROR_FILE_NOT_FOUND) winrt::throw_hresult(HRESULT_FROM_WIN32(Error));
            auto Now = ::GetTickCount64();
            if (Now >= Deadline) winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
            if (!::WaitNamedPipeW(PipeName.c_str(), static_cast<DWORD>((std::min)(Deadline - Now, 100ULL))))
            {
                Error = ::GetLastError();
                if (Error != ERROR_SEM_TIMEOUT && Error != ERROR_FILE_NOT_FOUND) winrt::throw_hresult(HRESULT_FROM_WIN32(Error));
                ::Sleep(10);
            }
        }
        return Pipe;
    }

    inline Json Call(std::wstring const& PipeName, Json const& Request, DWORD Timeout, bool VerifyServer,
        NanaBox::RuntimeControlOwner const* ExpectedOwner = nullptr)
    {
        auto Deadline = ::GetTickCount64() + Timeout;
        auto Pipe = OpenPipe(PipeName, Deadline);
        if (VerifyServer && !IsTrustedServer(Pipe.get())) throw winrt::hresult_access_denied();
        winrt::handle Owner;
        if (Request.contains("ExpectedInstance") || ExpectedOwner)
        {
            NanaBox::RuntimeControlOwner Expected;
            if (ExpectedOwner) Expected = *ExpectedOwner;
            if (Request.contains("ExpectedInstance"))
            {
                auto const& Instance = Request.at("ExpectedInstance"); ValidateInstance(Instance);
                NanaBox::RuntimeControlOwner Bound{Instance.at("ProcessId").get<DWORD>(), Instance.at("ProcessCreationTime").get<std::uint64_t>()};
                if (ExpectedOwner && (Expected.ProcessId != Bound.ProcessId || Expected.ProcessCreationTime != Bound.ProcessCreationTime))
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH), L"Conflicting runtime owner identities.");
                Expected = Bound;
            }
            if (!Expected.ProcessId || !Expected.ProcessCreationTime) throw winrt::hresult_invalid_argument(L"Invalid runtime owner identity.");
            ULONG Pid = 0; winrt::check_bool(::GetNamedPipeServerProcessId(Pipe.get(), &Pid));
            if (Pid != Expected.ProcessId)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH), L"The runtime pipe owner has changed.");
            Owner.attach(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, Pid));
            winrt::check_pointer(Owner.get());
            if (::WaitForSingleObject(Owner.get(), 0) != WAIT_TIMEOUT || CreationTime(Owner.get()) != Expected.ProcessCreationTime)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH), L"The runtime owner process has changed.");
        }
        WriteMessage(Pipe.get(), Request, Deadline);
        auto Response = ReadMessage(Pipe.get(), Deadline);
        unsigned char Acknowledged = 1;
        // A complete response establishes the result. A failed cleanup ACK
        // must not turn a known successful operation into an apparent failure.
        try { Transfer(Pipe.get(), &Acknowledged, 1, true, Deadline); } catch (...) {}
        if (!HasProtocolVersion(Response) || !Response.contains("Success") ||
            !Response.at("Success").is_boolean()) throw winrt::hresult_invalid_argument(L"Invalid runtime response.");
        return Response;
    }
}
