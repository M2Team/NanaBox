// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "NativeCheckpointRequest.h"
#include <winrt/base.h>

namespace NanaBox
{
// Namespace is an HCS naming scope, not a Windows security boundary. Use an
// explicit globally unique kernel ID; never derive a VM SID or wire ID by
// concatenating the namespace and friendly display name.
struct HcsNamespaceIdentity
{
    std::string NamespaceId, KernelId;
    bool Scoped() const noexcept
    {
        return !NamespaceId.empty();
    }
    static HcsNamespaceIdentity Parse(nlohmann::json const &value)
    {
        if (!value.is_object() || value.size() != 2 || !value.contains("NamespaceId") || !value.contains("KernelId"))
            throw winrt::hresult_invalid_argument(
                L"A scoped HCS identity requires its namespace and persistent kernel identity.");
        return {CanonicalNativeCheckpointId(value.at("NamespaceId").get<std::string>()),
                CanonicalNativeCheckpointId(value.at("KernelId").get<std::string>())};
    }
    void Validate() const
    {
        if (NamespaceId.empty() && KernelId.empty())
            return;
        if (CanonicalNativeCheckpointId(NamespaceId) != NamespaceId ||
            CanonicalNativeCheckpointId(KernelId) != KernelId)
            throw winrt::hresult_invalid_argument(
                L"HCS namespace identities must be complete canonical nonzero GUIDs.");
    }
    nlohmann::json Describe() const
    {
        Validate();
        if (!Scoped())
            return nullptr;
        return {{"NamespaceId", NamespaceId}, {"KernelId", KernelId}};
    }
    static std::string NewKernelId()
    {
        GUID id{};
        winrt::check_hresult(::CoCreateGuid(&id));
        wchar_t text[40]{};
        ::StringFromGUID2(id, text, 40);
        return CanonicalNativeCheckpointId(winrt::to_string(text));
    }
    static HcsNamespaceIdentity Create(std::string const &namespaceId)
    {
        return {CanonicalNativeCheckpointId(namespaceId), NewKernelId()};
    }
    void RegenerateForClone()
    {
        Validate();
        if (Scoped())
            KernelId = NewKernelId();
    }
    std::string KernelName(std::string const &legacyName) const
    {
        Validate();
        if (Scoped())
            return KernelId;
        if (legacyName.empty() || legacyName.size() > 4096 || legacyName.find('\0') != legacyName.npos)
            throw winrt::hresult_invalid_argument();
        return legacyName;
    }
};
inline bool SameHcsNamespaceIdentity(HcsNamespaceIdentity const &first, HcsNamespaceIdentity const &second)
{
    first.Validate();
    second.Validate();
    return first.NamespaceId == second.NamespaceId && first.KernelId == second.KernelId;
}
} // namespace NanaBox
