// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerRequest.h"
#include <computestorage.h>
#include <winrt/base.h>

namespace NanaBox::HcsLayers
{
struct Parent
{
    std::string Id;
    std::wstring Path;
};
struct OsLayerOptions
{
    bool VirtualMachine = false;
    bool DisableCiCacheOptimization = false;
    bool SkipUpdateBcdForBoot = false;
    std::wstring Serialize() const
    {
        nlohmann::json value{{"Type", VirtualMachine ? "Vm" : "Container"},
                             {"DisableCiCacheOptimization", DisableCiCacheOptimization}};
        // This optional field was introduced in schema 2.5; omit its default
        // instead of making older hosts reject an otherwise 2.1 operation.
        if (SkipUpdateBcdForBoot)
            value["SkipUpdateBcdForBoot"] = true;
        return std::wstring(winrt::to_hstring(value.dump()));
    }
};
// Internal native adapter, not an authorization endpoint. The product store
// resolves managed IDs and pins all roots, parent layers and VHD handles before
// invoking these methods under its durable operation and ownership guards.
class Api
{
    HMODULE Module = nullptr;
    decltype(&::HcsImportLayer) ImportLayer = nullptr;
    decltype(&::HcsExportLayer) ExportLayer = nullptr;
    decltype(&::HcsExportLegacyWritableLayer) ExportLegacy = nullptr;
    decltype(&::HcsDestroyLayer) DestroyLayer = nullptr;
    decltype(&::HcsSetupBaseOSLayer) SetupLayer = nullptr;
    decltype(&::HcsInitializeWritableLayer) InitializeLayer = nullptr;
    decltype(&::HcsInitializeLegacyWritableLayer) InitializeLegacy = nullptr;
    decltype(&::HcsAttachLayerStorageFilter) AttachFilter = nullptr;
    decltype(&::HcsDetachLayerStorageFilter) DetachFilter = nullptr;
    decltype(&::HcsFormatWritableLayerVhd) FormatVhd = nullptr;
    decltype(&::HcsGetLayerVhdMountPath) VhdMountPath = nullptr;
    decltype(&::HcsSetupBaseOSVolume) SetupVolume = nullptr;
    decltype(&::HcsAttachOverlayFilter) AttachOverlay = nullptr;
    decltype(&::HcsDetachOverlayFilter) DetachOverlay = nullptr;
    template <class T> T Import(char const *name)
    {
        return reinterpret_cast<T>(::GetProcAddress(Module, name));
    }
    template <class T> static T Require(T function)
    {
        if (!function)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
                                       L"The selected HCS layer API is not exported by this host.");
        return function;
    }
    static void Path(std::wstring const &path)
    {
        if (path.empty() || path.size() > 32767 || path.find(L'\0') != path.npos)
            throw winrt::hresult_invalid_argument();
    }
    static void Vhd(HANDLE value)
    {
        if (!value || value == INVALID_HANDLE_VALUE)
            throw winrt::hresult_invalid_argument();
    }
    static std::wstring Data(std::vector<Parent> const &parents)
    {
        if (parents.size() > 128)
            throw winrt::hresult_invalid_argument();
        auto layers = nlohmann::json::array();
        std::set<std::string> ids;
        for (auto const &parent : parents)
        {
            auto id = CanonicalNativeCheckpointId(parent.Id);
            Path(parent.Path);
            if (!ids.emplace(id).second)
                throw winrt::hresult_invalid_argument();
            layers.push_back({{"Id", id}, {"Path", winrt::to_string(parent.Path)}, {"PathType", "AbsolutePath"}});
        }
        return std::wstring(winrt::to_hstring(
            nlohmann::json{{"SchemaVersion", {{"Major", 2}, {"Minor", 1}}}, {"Layers", std::move(layers)}}.dump()));
    }

  public:
    Api()
    {
        Module = ::LoadLibraryExW(L"computestorage.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!Module)
            winrt::throw_last_error();
        ImportLayer = Import<decltype(ImportLayer)>("HcsImportLayer");
        ExportLayer = Import<decltype(ExportLayer)>("HcsExportLayer");
        ExportLegacy = Import<decltype(ExportLegacy)>("HcsExportLegacyWritableLayer");
        DestroyLayer = Import<decltype(DestroyLayer)>("HcsDestroyLayer");
        SetupLayer = Import<decltype(SetupLayer)>("HcsSetupBaseOSLayer");
        InitializeLayer = Import<decltype(InitializeLayer)>("HcsInitializeWritableLayer");
        InitializeLegacy = Import<decltype(InitializeLegacy)>("HcsInitializeLegacyWritableLayer");
        AttachFilter = Import<decltype(AttachFilter)>("HcsAttachLayerStorageFilter");
        DetachFilter = Import<decltype(DetachFilter)>("HcsDetachLayerStorageFilter");
        FormatVhd = Import<decltype(FormatVhd)>("HcsFormatWritableLayerVhd");
        VhdMountPath = Import<decltype(VhdMountPath)>("HcsGetLayerVhdMountPath");
        SetupVolume = Import<decltype(SetupVolume)>("HcsSetupBaseOSVolume");
        AttachOverlay = Import<decltype(AttachOverlay)>("HcsAttachOverlayFilter");
        DetachOverlay = Import<decltype(DetachOverlay)>("HcsDetachOverlayFilter");
    }
    ~Api()
    {
        if (Module)
            ::FreeLibrary(Module);
    }
    Api(Api const &) = delete;
    Api &operator=(Api const &) = delete;
    nlohmann::json Capabilities() const
    {
        return {{"HostOperationVerified", false},
                {"Import", ImportLayer != nullptr},
                {"Export", ExportLayer != nullptr},
                {"ExportLegacyWritable", ExportLegacy != nullptr},
                {"Destroy", DestroyLayer != nullptr},
                {"SetupBaseOSLayer", SetupLayer != nullptr},
                {"InitializeWritable", InitializeLayer != nullptr},
                {"InitializeLegacyWritable", InitializeLegacy != nullptr},
                {"AttachStorageFilter", AttachFilter != nullptr},
                {"DetachStorageFilter", DetachFilter != nullptr},
                {"FormatWritableVhd", FormatVhd != nullptr},
                {"GetVhdMountPath", VhdMountPath != nullptr},
                {"SetupBaseOSVolume", SetupVolume != nullptr},
                {"AttachOverlayFilter", AttachOverlay != nullptr},
                {"DetachOverlayFilter", DetachOverlay != nullptr}};
    }
    HRESULT ImportReadOnly(std::wstring const &root, std::wstring const &source, std::vector<Parent> const &parents)
    {
        Path(root);
        Path(source);
        auto data = Data(parents);
        return Require(ImportLayer)(root.c_str(), source.c_str(), data.c_str());
    }
    HRESULT Initialize(std::wstring const &root, std::vector<Parent> const &parents,
                       std::wstring const &legacyMount = {})
    {
        Path(root);
        auto data = Data(parents);
        if (legacyMount.empty())
            return Require(InitializeLayer)(root.c_str(), data.c_str(), nullptr);
        Path(legacyMount);
        return Require(InitializeLegacy)(legacyMount.c_str(), root.c_str(), data.c_str(), nullptr);
    }
    HRESULT Export(std::wstring const &root, std::wstring const &destination, std::vector<Parent> const &parents,
                   bool writable, std::wstring const &legacyMount = {})
    {
        Path(root);
        Path(destination);
        auto data = Data(parents);
        if (!legacyMount.empty())
        {
            Path(legacyMount);
            return Require(ExportLegacy)(legacyMount.c_str(), root.c_str(), destination.c_str(), data.c_str());
        }
        auto options = winrt::to_hstring(nlohmann::json{{"IsWritableLayer", writable}}.dump());
        return Require(ExportLayer)(root.c_str(), destination.c_str(), data.c_str(), options.c_str());
    }
    HRESULT Destroy(std::wstring const &root)
    {
        Path(root);
        return Require(DestroyLayer)(root.c_str());
    }
    HRESULT StorageFilter(std::wstring const &root, std::vector<Parent> const &parents, bool attach)
    {
        Path(root);
        if (!attach)
            return Require(DetachFilter)(root.c_str());
        auto data = Data(parents);
        return Require(AttachFilter)(root.c_str(), data.c_str());
    }
    HRESULT Format(HANDLE vhd)
    {
        Vhd(vhd);
        return Require(FormatVhd)(vhd);
    }
    std::wstring MountPath(HANDLE vhd)
    {
        Vhd(vhd);
        struct Buffer
        {
            PWSTR Value = nullptr;
            ~Buffer()
            {
                ::LocalFree(Value);
            }
        } buffer;
        winrt::check_hresult(Require(VhdMountPath)(vhd, &buffer.Value));
        if (!buffer.Value || ::wcsnlen_s(buffer.Value, 32768) > 32767)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA));
        std::wstring result(buffer.Value);
        Path(result);
        return result;
    }
    HRESULT Setup(std::wstring const &root, HANDLE vhd, OsLayerOptions const &options, bool volume)
    {
        Path(root);
        Vhd(vhd);
        auto settings = options.Serialize();
        if (!volume)
            return Require(SetupLayer)(root.c_str(), vhd, settings.c_str());
        auto mount = MountPath(vhd);
        return Require(SetupVolume)(root.c_str(), mount.c_str(), settings.c_str());
    }
    HRESULT Overlay(HANDLE vhd, std::vector<Parent> const &parents, bool attach)
    {
        auto mount = MountPath(vhd);
        auto data = Data(parents);
        return attach ? Require(AttachOverlay)(mount.c_str(), data.c_str())
                      : Require(DetachOverlay)(mount.c_str(), data.c_str());
    }
};
} // namespace NanaBox::HcsLayers
