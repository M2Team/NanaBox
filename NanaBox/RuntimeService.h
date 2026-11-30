#pragma once
#include <Windows.h>
#include <string>
#include <Mile.Json.h>

namespace NanaBox
{
    // Administrative API used by setup and the management frontend. The
    // service catalog and approved configurations are protected machine data.
    nlohmann::json ExecuteRuntimeServiceAction(nlohmann::json const& Request);
    int RunRuntimeService(std::wstring const& Root, std::wstring const& Name) noexcept;
    // Privileged broker API. CallerToken is an authenticated retained primary
    // user token, never an identity supplied in guest data or a JSON request.
    // Each call rereads protected approval and the actual live worker epoch.
    nlohmann::json ReadRuntimeGuestFilesystemState(std::wstring const& Root,
        std::wstring const& Name, std::string const& ManagedId, HANDLE CallerToken);
    bool RuntimeServiceSelfTest();
}
