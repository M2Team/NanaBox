#pragma once

#include <string>
#include <Mile.Json.h>

namespace NanaBox
{
    // Each worker owns one configuration and its HCS/HCN lifetime. Requests
    // contain operations, never executable commands or replacement paths.
    std::wstring RuntimeVmMutexName(std::string const& Name);
    std::wstring RuntimeControlPipe(std::wstring const& ConfigurationPath);
    nlohmann::json RequestRuntimeControl(std::wstring const& ConfigurationPath,
        nlohmann::json const& Request, unsigned long TimeoutMilliseconds = 30000);
    int RunRuntimeWorker(std::wstring const& ConfigurationPath, std::wstring const& WorkingDirectory = {},
        std::wstring const& ReadyEvent = {}) noexcept;
    unsigned long QueryRuntimeControlProcessId(std::wstring const& ConfigurationPath, unsigned long TimeoutMilliseconds = 1000);
    bool RuntimeControlSelfTest();
}
