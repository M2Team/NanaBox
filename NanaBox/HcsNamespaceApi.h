// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsNamespaceIdentity.h"
#include "HcsOperationWorkflow.h"

namespace NanaBox
{
class HcsNamespaceApi
{
    HMODULE Module = nullptr;
    decltype(&::HcsCreateComputeSystem) GlobalCreate = nullptr;
    decltype(&::HcsOpenComputeSystem) GlobalOpen = nullptr;
    decltype(&::HcsEnumerateComputeSystems) GlobalEnumerate = nullptr;
    decltype(&::HcsCreateComputeSystemInNamespace) ScopedCreate = nullptr;
    decltype(&::HcsOpenComputeSystemInNamespace) ScopedOpen = nullptr;
    decltype(&::HcsEnumerateComputeSystemsInNamespace) ScopedEnumerate = nullptr;
    template <class T> T Import(char const *name, bool required = false)
    {
        auto address = ::GetProcAddress(Module, name);
        if (!address && required)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND));
        return reinterpret_cast<T>(address);
    }
    HcsNamespaceApi()
    {
        Module = ::LoadLibraryExW(L"computecore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        winrt::check_pointer(Module);
        try
        {
            GlobalCreate = Import<decltype(GlobalCreate)>("HcsCreateComputeSystem", true);
            GlobalOpen = Import<decltype(GlobalOpen)>("HcsOpenComputeSystem", true);
            GlobalEnumerate = Import<decltype(GlobalEnumerate)>("HcsEnumerateComputeSystems", true);
            ScopedCreate = Import<decltype(ScopedCreate)>("HcsCreateComputeSystemInNamespace");
            ScopedOpen = Import<decltype(ScopedOpen)>("HcsOpenComputeSystemInNamespace");
            ScopedEnumerate = Import<decltype(ScopedEnumerate)>("HcsEnumerateComputeSystemsInNamespace");
        }
        catch (...)
        {
            ::FreeLibrary(Module);
            Module = nullptr;
            throw;
        }
    }
    static void Namespace(std::string const &value)
    {
        if (value.empty())
            return;
        if (CanonicalNativeCheckpointId(value) != value)
            throw winrt::hresult_invalid_argument();
    }
    static void Kernel(std::string const &value)
    {
        if (value.empty() || value.size() > 4096 || value.find('\0') != value.npos)
            throw winrt::hresult_invalid_argument();
    }

  public:
    static HcsNamespaceApi &Instance()
    {
        // The fixed OS module stays pinned for system/operation lifetimes.
        static auto value = new HcsNamespaceApi;
        return *value;
    }
    HcsNamespaceApi(HcsNamespaceApi const &) = delete;
    HcsNamespaceApi &operator=(HcsNamespaceApi const &) = delete;
    nlohmann::json Capabilities() const
    {
        return {{"CreateInNamespaceExport", ScopedCreate != nullptr},
                {"OpenInNamespaceExport", ScopedOpen != nullptr},
                {"EnumerateInNamespaceExport", ScopedEnumerate != nullptr},
                {"ScopedWorkflowExportsPresent", ScopedCreate && ScopedOpen && ScopedEnumerate},
                {"HostOperationVerified", false},
                {"NamespaceIsSecurityBoundary", false},
                {"GlobalFallbackForScopedRequests", false}};
    }
    void RequireScopedSupport() const
    {
        if (!ScopedCreate || !ScopedOpen || !ScopedEnumerate)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
                                       L"This host does not export the complete scoped HCS workflow. The global "
                                       L"namespace was not substituted.");
    }
    HRESULT Open(std::string const &namespaceId, std::string const &kernelId, HCS_SYSTEM *system) const
    {
        Namespace(namespaceId);
        Kernel(kernelId);
        if (!system)
            throw winrt::hresult_invalid_argument();
        *system = nullptr;
        if (namespaceId.empty())
            return GlobalOpen(winrt::to_hstring(kernelId).c_str(), GENERIC_ALL, system);
        RequireScopedSupport();
        return ScopedOpen(winrt::to_hstring(namespaceId).c_str(), winrt::to_hstring(kernelId).c_str(), GENERIC_ALL,
                          system);
    }
    HRESULT Create(std::string const &namespaceId, std::string const &kernelId, PCWSTR configuration,
                   HCS_OPERATION operation, HCS_SYSTEM *system) const
    {
        Namespace(namespaceId);
        Kernel(kernelId);
        if (!configuration || !operation || !system)
            throw winrt::hresult_invalid_argument();
        *system = nullptr;
        if (namespaceId.empty())
            return GlobalCreate(winrt::to_hstring(kernelId).c_str(), configuration, operation, nullptr, system);
        RequireScopedSupport();
        // No caller token/SD/credentials are accepted by the product flow.
        // The same owner protection as the existing HCS creator is used.
        return ScopedCreate(winrt::to_hstring(namespaceId).c_str(), winrt::to_hstring(kernelId).c_str(), configuration,
                            operation, nullptr, system);
    }
    HRESULT Enumerate(std::string const &namespaceId, PCWSTR query, HCS_OPERATION operation) const
    {
        Namespace(namespaceId);
        if (!operation)
            throw winrt::hresult_invalid_argument();
        if (namespaceId.empty())
            return GlobalEnumerate(query, operation);
        RequireScopedSupport();
        return ScopedEnumerate(winrt::to_hstring(namespaceId).c_str(), query, operation);
    }
    nlohmann::json ReadInventory(std::string const &namespaceId)
    {
        HcsWorkflows::Operation operation;
        winrt::check_hresult(Enumerate(namespaceId, L"{}", operation.get()));
        operation.MarkSubmitted();
        HcsWorkflows::Document document;
        winrt::check_hresult(operation.Wait(10000, document));
        auto result = document.Parse();
        if (!result.is_array() || result.size() > 4096)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW));
        return result;
    }
};
inline HRESULT OpenScopedHcsSystem(HcsNamespaceIdentity const &identity, std::string const &legacyName,
                                   HCS_SYSTEM *system)
{
    identity.Validate();
    return HcsNamespaceApi::Instance().Open(identity.NamespaceId, identity.KernelName(legacyName), system);
}
} // namespace NanaBox
