// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsNamespaceConfiguration.h"

namespace NanaBox
{
// Version 1 reference leases are explicitly legacy/global. A version 2 lease
// cannot be read as global by an older artifact-store reader: the containing
// store is promoted to schema 2 before publishing such a lease.
struct HcsNamespaceReferenceTarget
{
    std::string NamespaceId, KernelId;
    static HcsNamespaceReferenceTarget Parse(nlohmann::json const &lease)
    {
        if (!lease.is_object() || !lease.contains("ReferenceProtocol") ||
            !lease.at("ReferenceProtocol").is_number_integer())
            throw winrt::hresult_access_denied(L"The artifact reference protocol is unknown.");
        auto protocol = lease.at("ReferenceProtocol").get<std::uint64_t>();
        auto kernelId = lease.at("KernelId").get<std::string>();
        if (kernelId.size() > 4096 || kernelId.find('\0') != kernelId.npos)
            throw winrt::hresult_access_denied();
        if (protocol == 1)
        {
            if (lease.contains("NamespaceId"))
                throw winrt::hresult_access_denied(L"A legacy lease cannot carry an implicit namespace.");
            if (lease.at("Role") == "Runtime" && kernelId.empty())
                throw winrt::hresult_access_denied();
            return {{}, kernelId};
        }
        if (protocol != 2 || !lease.contains("NamespaceId"))
            throw winrt::hresult_access_denied(L"The artifact reference protocol is unsupported.");
        HcsNamespaceIdentity identity{lease.at("NamespaceId").get<std::string>(), kernelId};
        identity.Validate();
        if (!identity.Scoped())
            throw winrt::hresult_access_denied(L"A scoped reference requires an explicit persistent identity.");
        return {identity.NamespaceId, identity.KernelId};
    }
    void Publish(nlohmann::json &ledger, nlohmann::json &lease) const
    {
        if (!ledger.is_object() || !lease.is_object())
            throw winrt::hresult_invalid_argument();
        auto schema = ledger.at("ArtifactLedgerSchema").get<std::uint64_t>();
        if (schema != 1 && schema != 2)
            throw winrt::hresult_access_denied();
        lease["KernelId"] = KernelId;
        if (NamespaceId.empty())
        {
            if (KernelId.size() > 4096 || KernelId.find('\0') != KernelId.npos ||
                (lease.at("Role") == "Runtime" && KernelId.empty()))
                throw winrt::hresult_invalid_argument();
            lease["ReferenceProtocol"] = 1;
            lease.erase("NamespaceId");
        }
        else
        {
            HcsNamespaceIdentity identity{NamespaceId, KernelId};
            identity.Validate();
            ledger["ArtifactLedgerSchema"] = 2;
            lease["ReferenceProtocol"] = 2;
            lease["NamespaceId"] = NamespaceId;
        }
    }
    bool Same(PersistedHcsTarget const &target) const
    {
        return NamespaceId == target.Identity.NamespaceId && KernelId == target.KernelId;
    }
};
} // namespace NanaBox
