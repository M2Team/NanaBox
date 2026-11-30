// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsNamespaceIdentity.h"

namespace NanaBox
{
// Keep the discriminator in the persisted configuration, not in expert HCS
// settings. Older readers must reject version 6 instead of opening a global VM
// with the same friendly name.
inline HcsNamespaceIdentity ParseHcsNamespaceConfiguration(nlohmann::json const &configuration)
{
    if (!configuration.is_object() || !configuration.contains("Version") ||
        !configuration.at("Version").is_number_integer())
        throw winrt::hresult_invalid_argument(L"A persisted HCS identity requires an explicit configuration version.");
    auto version = configuration.at("Version").get<std::uint64_t>();
    if (version < 1 || version > 6)
        throw winrt::hresult_invalid_argument(L"Unsupported HCS identity configuration version.");
    if (!configuration.contains("HcsIdentity"))
    {
        if (version == 6)
            throw winrt::hresult_invalid_argument(L"A scoped configuration requires its persistent HCS identity.");
        return {};
    }
    if (version != 6)
        throw winrt::hresult_invalid_argument(L"Scoped HCS identities require configuration version 6.");
    auto identity = HcsNamespaceIdentity::Parse(configuration.at("HcsIdentity"));
    identity.Validate();
    return identity;
}

inline void WriteHcsNamespaceConfiguration(nlohmann::json &configuration, HcsNamespaceIdentity const &identity)
{
    identity.Validate();
    if (!configuration.is_object())
        throw winrt::hresult_invalid_argument();
    if (identity.Scoped())
    {
        configuration["Version"] = 6u;
        configuration["HcsIdentity"] = identity.Describe();
    }
    else
    {
        configuration.erase("HcsIdentity");
        // Explicitly removing a namespace returns to the latest global schema;
        // other feature validators still determine their own minimum version.
        if (configuration.value("Version", 1u) == 6)
            configuration["Version"] = 5u;
    }
}

struct PersistedHcsTarget
{
    HcsNamespaceIdentity Identity;
    std::string KernelId;

    static PersistedHcsTarget Parse(nlohmann::json const &configuration)
    {
        auto identity = ParseHcsNamespaceConfiguration(configuration);
        auto name = configuration.at("Name").get<std::string>();
        return {identity, identity.KernelName(name)};
    }
    bool Same(PersistedHcsTarget const &other) const
    {
        return SameHcsNamespaceIdentity(Identity, other.Identity) && KernelId == other.KernelId;
    }
    nlohmann::json Describe() const
    {
        Identity.Validate();
        return {{"NamespaceId", Identity.NamespaceId}, {"KernelId", KernelId}};
    }
};

// Call only from an explicit import-as-new/clone operation. Rename and ordinary
// serialization retain the identity; loading a copied file never silently
// changes the kernel identity and bypasses existing ownership checks.
inline void RegenerateClonedHcsNamespaceConfiguration(nlohmann::json &configuration)
{
    auto identity = ParseHcsNamespaceConfiguration(configuration);
    if (identity.Scoped())
    {
        identity.RegenerateForClone();
        WriteHcsNamespaceConfiguration(configuration, identity);
    }
}

inline void RequireSamePersistedHcsTarget(nlohmann::json const &expected, nlohmann::json const &actual)
{
    if (!PersistedHcsTarget::Parse(expected).Same(PersistedHcsTarget::Parse(actual)))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
                                   L"The persisted HCS namespace or kernel identity changed.");
}

template <class Configuration>
inline void RequireRuntimeHcsIdentity(Configuration const &configuration, nlohmann::json const &status)
{
    configuration.HcsIdentity.Validate();
    if (status.at("Name") != configuration.Name)
        throw winrt::hresult_access_denied(L"The runtime does not match the selected configuration.");
    HcsNamespaceIdentity actual;
    if (status.contains("HcsIdentity") && !status.at("HcsIdentity").is_null())
        actual = HcsNamespaceIdentity::Parse(status.at("HcsIdentity"));
    if (!SameHcsNamespaceIdentity(configuration.HcsIdentity, actual) ||
        (configuration.HcsIdentity.Scoped() && !status.contains("KernelId")) ||
        (status.contains("KernelId") &&
         status.at("KernelId") != configuration.HcsIdentity.KernelName(configuration.Name)))
        throw winrt::hresult_access_denied(
            L"The runtime HCS namespace or kernel identity differs from this configuration.");
}
} // namespace NanaBox
