// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsNamespaceProfiles.h"

namespace NanaBox
{
inline nlohmann::json ExecuteHcsNamespaceManagement(nlohmann::json const &request)
{
    using Json = nlohmann::json;
    HostCpuGroups::RequireAdministrator();
    if (!request.is_object() || request.dump().size() > 65536)
        throw winrt::hresult_invalid_argument();
    auto action = request.at("Action").get<std::string>();
    HcsNamespaceProfiles profiles;
    if (action == "HcsNamespaceProfiles" || action == "HcsNamespaceCreateProfile" ||
        action == "HcsNamespaceRenameProfile" || action == "HcsNamespaceForgetProfile")
        return profiles.Execute(request);
    if (action == "HcsNamespaceCapabilities")
    {
        if (request.size() != 1)
            throw winrt::hresult_invalid_argument();
        return {{"Version", 1},
                {"Success", true},
                {"ReadOnly", true},
                {"Capabilities", HcsNamespaceApi::Instance().Capabilities()}};
    }
    if (action != "HcsNamespaceInventory")
        throw winrt::hresult_invalid_argument();
    for (auto const &[key, value] : request.items())
        if (key != "Action" && key != "Id" && key != "ExpectedRevision")
            throw winrt::hresult_invalid_argument();
    if (request.size() != 3 || !request.at("ExpectedRevision").is_number_unsigned())
        throw winrt::hresult_invalid_argument();
    auto id = request.at("Id").get<std::string>();
    if (!id.empty())
        id = CanonicalNativeCheckpointId(id);
    auto revision = request.at("ExpectedRevision").get<std::uint64_t>();
    auto before = profiles.Execute({{"Action", "HcsNamespaceProfiles"}});
    if (before.at("Revision").get<std::uint64_t>() != revision)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    if (!id.empty())
    {
        bool registered = false;
        for (auto const &profile : before.at("Profiles"))
            registered = registered || profile.at("Id").get<std::string>() == id;
        if (!registered)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
    }
    // Empty scope is an explicit global selection. A scoped enumeration never
    // retries the global API when an export, namespace or permission is absent.
    auto inventory = HcsNamespaceApi::Instance().ReadInventory(id);
    auto after = profiles.Execute({{"Action", "HcsNamespaceProfiles"}});
    if (after.at("Revision").get<std::uint64_t>() != revision)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    Json items = Json::array();
    for (auto const &entry : inventory)
    {
        if (!entry.is_object() || !entry.contains("Id") || !entry.at("Id").is_string())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
        auto kernelId = entry.at("Id").get<std::string>();
        if (kernelId.empty() || kernelId.size() > 4096 || kernelId.find('\0') != kernelId.npos)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
        Json item{{"KernelId", kernelId}, {"NamespaceId", id}};
        for (auto const *key : {"RuntimeId", "State", "Owner", "SystemType"})
            if (entry.contains(key))
            {
                if (!entry.at(key).is_string() || entry.at(key).get_ref<std::string const &>().size() > 4096)
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
                item[key] = entry.at(key);
            }
        items.push_back(std::move(item));
    }
    return {{"Version", 1},
            {"Success", true},
            {"ReadOnly", true},
            {"NamespaceId", id},
            {"ProfileRevision", revision},
            {"Items", std::move(items)},
            {"NamespaceIsSecurityBoundary", false},
            {"VirtualMachinesModified", false}};
}
} // namespace NanaBox
