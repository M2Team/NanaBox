// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>

namespace NanaBox
{
inline nlohmann::json ExecuteGpuDeploymentMock(nlohmann::json const &request)
{
    using Json = nlohmann::json;
    auto action = request.at("Action").get<std::string>();
    if (action == "GpuDriverPackageAdapters")
        return {{"Version", 1},
                {"Success", true},
                {"Synthetic", true},
                {"ReadOnly", true},
                {"Adapters",
                 Json::array({{{"Name", "Synthetic graphics adapter A"}, {"DeviceInterface", "GPU-SYNTHETIC-A"}},
                              {{"Name", "Synthetic graphics adapter B"}, {"DeviceInterface", "GPU-SYNTHETIC-B"}}})}};
    if (action != "GpuDriverPackageInspect" && action != "GpuDriverPackageExport")
        throw std::invalid_argument("Unknown synthetic GPU deployment action");
    auto selection = request.at("Selection");
    if (!selection.at("All").get<bool>() && selection.at("Devices").empty())
        throw std::invalid_argument("Select a synthetic adapter");
    auto target = request.at("TargetOs").get<std::string>();
    if (target != "Linux" && target != "Windows")
        throw std::invalid_argument("Invalid synthetic GPU target");
    std::string fingerprint(64, '1');
    if (action == "GpuDriverPackageInspect")
        return {
            {"Version", 1},
            {"Success", true},
            {"Synthetic", true},
            {"ReadOnly", true},
            {"Fingerprint", fingerprint},
            {"TargetOs", target},
            {"Architecture", "amd64"},
            {"Drivers", Json::array({{{"Package", "synthetic-display.inf_amd64"}, {"Version", "1.0"}, {"Date", ""}}})},
            {"SourceRootCount", 2},
            {"CopyRuleCount", 2},
            {"FileHashesComputed", false},
            {"GuestCompatibilityVerified", false}};
    if (request.at("ExpectedInventory") != fingerprint)
        throw std::invalid_argument("The synthetic GPU inventory changed");
    return {{"Version", 1},
            {"Success", true},
            {"Synthetic", true},
            {"TargetOs", target},
            {"Architecture", "amd64"},
            {"Files", 2},
            {"Bytes", 4096},
            {"FilesystemWritten", false},
            {"GuestInstallationPerformed", false},
            {"Directory", "Synthetic output; no directory was created"}};
}
} // namespace NanaBox
