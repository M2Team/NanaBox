#define NOMINMAX
#include "RuntimeControlProtocol.h"
#include <Windows.h>
#include <objbase.h>
#include <future>
#include <chrono>
#include <functional>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>

namespace
{
    int Checks = 0;
    int Failures = 0;

    void Check(bool Condition, char const* Name)
    {
        ++Checks;
        if (Condition) return;
        ++Failures;
        std::cerr << "FAIL: " << Name << "\n";
    }

    struct Handle
    {
        HANDLE Value = nullptr;
        ~Handle() { if (Value && Value != INVALID_HANDLE_VALUE) ::CloseHandle(Value); }
    };

    void ReadExact(HANDLE Pipe, void* Buffer, DWORD Bytes)
    {
        auto Position = static_cast<BYTE*>(Buffer);
        while (Bytes)
        {
            DWORD Read = 0;
            if (!::ReadFile(Pipe, Position, Bytes, &Read, nullptr) || !Read)
                throw std::runtime_error("Fake pipe server could not read a complete frame");
            Position += Read;
            Bytes -= Read;
        }
    }

    void WriteExact(HANDLE Pipe, void const* Buffer, DWORD Bytes)
    {
        auto Position = static_cast<BYTE const*>(Buffer);
        while (Bytes)
        {
            DWORD Written = 0;
            if (!::WriteFile(Pipe, Position, Bytes, &Written, nullptr) || !Written)
                throw std::runtime_error("Fake pipe server could not write a complete frame");
            Position += Written;
            Bytes -= Written;
        }
    }

    std::wstring NewPipeName()
    {
        GUID Id{}; wchar_t Text[39]{};
        if (FAILED(::CoCreateGuid(&Id)) || !::StringFromGUID2(Id, Text, ARRAYSIZE(Text)))
            throw std::runtime_error("Cannot allocate fake pipe name");
        return std::wstring(L"\\\\.\\pipe\\NanaBox.RuntimeClientTest.") + Text;
    }

    struct PipeServer
    {
        std::wstring Name = NewPipeName();
        std::promise<void> ListeningPromise;
        std::future<void> Listening = ListeningPromise.get_future();
        std::promise<void> ConnectedPromise;
        std::future<void> Connected = ConnectedPromise.get_future();
        std::promise<void> InspectPromise;
        std::shared_future<void> Inspect = InspectPromise.get_future().share();
        std::thread Worker;
        bool NoRequestBytes = false;
        bool FrameValid = false;
        bool AckValid = false;
        bool ObserveNoWrite = false;
        std::string Error;

        explicit PipeServer(bool ObserveBeforeWrite = false) : ObserveNoWrite(ObserveBeforeWrite)
        {
            Worker = std::thread([this]
            {
                Handle Pipe{::CreateNamedPipeW(Name.c_str(), PIPE_ACCESS_DUPLEX,
                    PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT, 1, 65536, 65536, 0, nullptr)};
                if (!Pipe.Value || Pipe.Value == INVALID_HANDLE_VALUE)
                {
                    Error = "CreateNamedPipe failed";
                    ListeningPromise.set_value();
                    return;
                }
                ListeningPromise.set_value();
                BOOL ConnectedResult = ::ConnectNamedPipe(Pipe.Value, nullptr);
                if (!ConnectedResult && ::GetLastError() != ERROR_PIPE_CONNECTED)
                {
                    Error = "ConnectNamedPipe failed";
                    ConnectedPromise.set_value();
                    return;
                }
                ConnectedPromise.set_value();
                if (ObserveNoWrite)
                {
                    Inspect.wait();
                    DWORD Available = 0;
                    BOOL Peeked = ::PeekNamedPipe(Pipe.Value, nullptr, 0, nullptr, &Available, nullptr);
                    DWORD PeekError = Peeked ? ERROR_SUCCESS : ::GetLastError();
                    NoRequestBytes = (Peeked && Available == 0) || (!Peeked && PeekError == ERROR_BROKEN_PIPE);
                    if (!Peeked && PeekError != ERROR_BROKEN_PIPE)
                    {
                        Error = "PeekNamedPipe failed";
                        return;
                    }
                    if (NoRequestBytes) return;
                }

                try
                {
                    DWORD Size = 0;
                    ReadExact(Pipe.Value, &Size, sizeof(Size));
                    if (!Size || Size > NanaBox::RuntimeControlDetail::MaximumMessage)
                        throw std::runtime_error("Invalid request length");
                    std::string Text(Size, '\0');
                    ReadExact(Pipe.Value, Text.data(), Size);
                    auto Request = NanaBox::RuntimeControlDetail::Json::parse(Text);
                    constexpr std::uint64_t HighGeneration = 0xfedcba9876543210ull;
                    FrameValid = Request.is_object() && Request.at("Command") == "Status" &&
                        Request.at("Version").get<std::uint64_t>() == 1 &&
                        Request.at("ExpectedInstance").at("Generation").get<std::uint64_t>() == HighGeneration;
                    auto Response = NanaBox::RuntimeControlDetail::Json{
                        {"Version", 1}, {"Success", true}, {"Value", std::numeric_limits<std::uint64_t>::max()}};
                    auto ResponseText = Response.dump();
                    DWORD ResponseSize = static_cast<DWORD>(ResponseText.size());
                    WriteExact(Pipe.Value, &ResponseSize, sizeof(ResponseSize));
                    WriteExact(Pipe.Value, ResponseText.data(), ResponseSize);
                    unsigned char Acknowledgement = 0;
                    ReadExact(Pipe.Value, &Acknowledgement, sizeof(Acknowledgement));
                    AckValid = Acknowledgement == 1;
                }
                catch (std::exception const& Failure) { Error = Failure.what(); }
            });
            Listening.wait();
            if (!Error.empty()) throw std::runtime_error(Error);
        }
        ~PipeServer()
        {
            if (Worker.joinable())
            {
                try { InspectPromise.set_value(); } catch (...) {}
                (void)::CancelSynchronousIo(Worker.native_handle());
                Worker.join();
            }
        }
        void WaitConnected()
        {
            if (Connected.wait_for(std::chrono::seconds(5)) != std::future_status::ready)
                throw std::runtime_error("Timed out waiting for test client connection");
            if (!Error.empty()) throw std::runtime_error(Error);
        }
        void InspectNow() { InspectPromise.set_value(); }
    };

    NanaBox::RuntimeControlDetail::Json Request()
    {
        constexpr std::uint64_t HighGeneration = 0xfedcba9876543210ull;
        return {
            {"Version", 1}, {"Command", "Status"},
            {"ExpectedInstance", {
                {"RuntimeId", "3d6cfae5-0295-4ee6-8fe1-565b483ba970"},
                {"ProcessId", static_cast<std::uint64_t>(::GetCurrentProcessId())},
                {"ProcessCreationTime", NanaBox::RuntimeControlDetail::CreationTime(::GetCurrentProcess())},
                {"Generation", HighGeneration}}}
        };
    }

    template<class Action>
    bool IsRevisionMismatch(Action&& Call)
    {
        try { Call(); }
        catch (winrt::hresult_error const& Error)
        { return static_cast<HRESULT>(Error.code()) == HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH); }
        catch (...) { return false; }
        return false;
    }

    void TestOwnerRejectedBeforeWrite(bool WrongProcess)
    {
        PipeServer Server(true);
        auto RequestValue = Request();
        auto ProcessId = ::GetCurrentProcessId();
        auto Creation = NanaBox::RuntimeControlDetail::CreationTime(::GetCurrentProcess());
        NanaBox::RuntimeControlOwner Owner{
            WrongProcess ? ProcessId + 1 : ProcessId,
            WrongProcess ? Creation : Creation + 1};
        bool Rejected = IsRevisionMismatch([&]
        {
            (void)NanaBox::RuntimeControlDetail::Call(Server.Name, RequestValue, 3000, false, &Owner);
        });
        Server.WaitConnected();
        Server.InspectNow();
        if (Server.Worker.joinable()) Server.Worker.join();
        Check(Rejected, WrongProcess ? "wrong expected PID is rejected" : "wrong expected process creation time is rejected");
        Check(Server.NoRequestBytes, WrongProcess ? "wrong PID is rejected before request write" : "wrong creation time is rejected before request write");
    }

    void TestFramedRoundTrip()
    {
        PipeServer Server;
        auto RequestValue = Request();
        auto ProcessId = ::GetCurrentProcessId();
        NanaBox::RuntimeControlOwner Owner{ProcessId, NanaBox::RuntimeControlDetail::CreationTime(::GetCurrentProcess())};
        auto Response = NanaBox::RuntimeControlDetail::Call(Server.Name, RequestValue, 5000, false, &Owner);
        Server.Worker.join();
        Check(Server.FrameValid, "client writes a framed request with a uint64 generation intact");
        Check(Server.AckValid, "client acknowledges a complete response frame");
        Check(Response.at("Value").get<std::uint64_t>() == std::numeric_limits<std::uint64_t>::max(),
            "client preserves the maximum uint64 response value");
        Check(Response.at("Success").get<bool>(), "client returns a valid protocol response");
        Check(Server.Error.empty(), "fake server completed the framed exchange");
    }
}

int wmain()
{
    try
    {
        TestOwnerRejectedBeforeWrite(true);
        TestOwnerRejectedBeforeWrite(false);
        TestFramedRoundTrip();
        if (Failures)
        {
            std::cerr << Failures << " of " << Checks << " checks failed.\n";
            return 1;
        }
        std::cout << Checks << " standalone RuntimeControl client checks passed; no VM, host, or UI code was linked.\n";
        return 0;
    }
    catch (std::exception const& Error)
    {
        std::cerr << "Harness error: " << Error.what() << "\n";
        return 2;
    }
}
