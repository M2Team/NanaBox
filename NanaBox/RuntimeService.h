#pragma once
#include <string>
#include <Mile.Json.h>

namespace NanaBox
{
    // Administrative API used by setup and the management frontend. The
    // service catalog and approved configurations are protected machine data.
    nlohmann::json ExecuteRuntimeServiceAction(nlohmann::json const& Request);
    int RunRuntimeService(std::wstring const& Root, std::wstring const& Name) noexcept;
    bool RuntimeServiceSelfTest();
}
