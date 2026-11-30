// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "RuntimeControlProtocol.h"
#include "AbsolutePath.h"
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "ole32.lib")

using namespace NanaBox::RuntimeControlDetail;

std::wstring NanaBox::RuntimeVmMutexName(std::string const& Value)
{
    std::wstring Name(winrt::to_hstring(Value));
    ::CharUpperBuffW(Name.data(), static_cast<DWORD>(Name.size()));
    std::uint64_t Hash = 14695981039346656037ull;
    for (auto Character : Name) { Hash ^= Character; Hash *= 1099511628211ull; }
    return L"Global\\NanaBox.VM." + std::to_wstring(Hash);
}

std::wstring NanaBox::RuntimeControlPipe(std::wstring const& ConfigurationPath)
{
    auto Path = ::GetAbsolutePath(ConfigurationPath);
    ::CharUpperBuffW(Path.data(), static_cast<DWORD>(Path.size()));
    std::uint64_t Hash = 14695981039346656037ull;
    for (wchar_t Character : Path) { Hash ^= static_cast<std::uint16_t>(Character); Hash *= 1099511628211ull; }
    return L"\\\\.\\pipe\\NanaBox.Runtime." + std::to_wstring(Hash);
}

unsigned long NanaBox::QueryRuntimeControlProcessId(std::wstring const& ConfigurationPath, unsigned long TimeoutMilliseconds)
{
    auto Pipe = OpenPipe(RuntimeControlPipe(ConfigurationPath), ::GetTickCount64() + TimeoutMilliseconds);
    if (!IsTrustedServer(Pipe.get())) throw winrt::hresult_access_denied();
    ULONG ProcessId = 0;
    winrt::check_bool(::GetNamedPipeServerProcessId(Pipe.get(), &ProcessId));
    return ProcessId;
}

nlohmann::json NanaBox::RuntimeInstanceFromStatus(Json const& Status)
{
    auto Identity = Json{{"RuntimeId", Status.at("RuntimeId")}, {"ProcessId", Status.at("ProcessId")},
        {"ProcessCreationTime", Status.at("ProcessCreationTime")}, {"Generation", Status.at("Generation")}};
    ValidateInstance(Identity);
    return Identity;
}

nlohmann::json NanaBox::RequestRuntimeControl(std::wstring const& ConfigurationPath, Json const& Request, DWORD TimeoutMilliseconds)
{
    ValidateRequest(Request);
    return Call(RuntimeControlPipe(ConfigurationPath), Request, TimeoutMilliseconds, true);
}

nlohmann::json NanaBox::RequestRuntimeControlFromOwner(std::wstring const& ConfigurationPath, Json const& Request,
    RuntimeControlOwner const& Owner, DWORD TimeoutMilliseconds)
{
    ValidateRequest(Request);
    if (!Owner.ProcessId || !Owner.ProcessCreationTime) throw winrt::hresult_invalid_argument(L"Invalid runtime owner identity.");
    return Call(RuntimeControlPipe(ConfigurationPath), Request, TimeoutMilliseconds, true, &Owner);
}
