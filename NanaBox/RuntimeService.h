#pragma once
#include <Windows.h>
#include <string>
#include <cstdint>
#include <functional>
#include <Mile.Json.h>

namespace NanaBox
{
    // Administrative API used by setup and the management frontend. The
    // service catalog and approved configurations are protected machine data.
    nlohmann::json ExecuteRuntimeServiceAction(nlohmann::json const& Request);
    // Read-only administrative inventory across verified installed runtime
    // services, including stopped registrations with automatic start policies.
    nlohmann::json DiscoverRuntimeServiceMachines();
    int RunRuntimeService(std::wstring const& Root, std::wstring const& Name) noexcept;
    // Privileged broker API. CallerToken is an authenticated retained primary
    // user token, never an identity supplied in guest data or a JSON request.
    // Each call rereads protected approval and the actual live worker epoch.
    nlohmann::json ReadRuntimeGuestFilesystemState(std::wstring const& Root,
        std::wstring const& Name, std::string const& ManagedId, HANDLE CallerToken,
        std::function<void(char const*)> const& Trace = {});
    // Read-only discovery for an authenticated ordinary interactive account.
    // The caller supplies its retained kernel token, never a claimed user SID.
    nlohmann::json ReadRuntimeGuestFilesystemInventory(std::wstring const& Root,
        std::wstring const& Name,HANDLE CallerToken,std::uint32_t Offset,
        std::function<void()> const& CheckCancellation = {});
    bool RuntimeServiceSelfTest();
}
