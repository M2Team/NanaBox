// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "NativeCheckpointRequest.h"
#include <winrt/base.h>
#include <set>
#include <vector>

namespace NanaBox::HcsLayers
{
enum class Action
{
    Capabilities,
    List,
    Import,
    InitializeWritable,
    Export,
    Destroy,
    InitializeLegacyWritable,
    ExportLegacyWritable,
    AttachStorageFilter,
    DetachStorageFilter,
    FormatWritableVhd,
    GetVhdMountPath,
    SetupBaseOSLayer,
    SetupBaseOSVolume,
    AttachOverlayFilter,
    DetachOverlayFilter
};
struct Request
{
    Action Operation = Action::List;
    std::string Id, Folder, VirtualDiskId;
    std::vector<std::string> Parents;
    std::uint64_t ExpectedRevision = 0;
    bool Confirmed = false;
};
inline std::uint64_t Unsigned(nlohmann::json const &value)
{
    if (!value.is_number_integer() || (!value.is_number_unsigned() && value.get<std::int64_t>() < 0))
        throw winrt::hresult_invalid_argument();
    return value.get<std::uint64_t>();
}
inline std::string Folder(nlohmann::json const &value)
{
    auto path = value.get<std::string>();
    if (path.size() < 3 || path.size() > 32767 ||
        !((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) || path[1] != ':' ||
        (path[2] != '\\' && path[2] != '/') || path.find('\0') != path.npos || path.find(':', 2) != path.npos)
        throw winrt::hresult_invalid_argument(L"Select an absolute local folder.");
    // This is syntax only. The execution backend must pin the canonical local
    // directory, reject reparse/foreign writers and retain its identity witness.
    return path;
}
inline Request Parse(nlohmann::json const &value)
{
    if (!value.is_object() || value.dump().size() > 65536 || Unsigned(value.at("Version")) != 1)
        throw winrt::hresult_invalid_argument();
    auto action = value.at("Action").get<std::string>();
    Request result;
    if (action == "HcsLayerCapabilities")
        result.Operation = Action::Capabilities;
    else if (action == "HcsLayerList")
        result.Operation = Action::List;
    else if (action == "HcsLayerImport")
        result.Operation = Action::Import;
    else if (action == "HcsLayerInitializeWritable")
        result.Operation = Action::InitializeWritable;
    else if (action == "HcsLayerInitializeLegacyWritable")
        result.Operation = Action::InitializeLegacyWritable;
    else if (action == "HcsLayerExport")
        result.Operation = Action::Export;
    else if (action == "HcsLayerExportLegacyWritable")
        result.Operation = Action::ExportLegacyWritable;
    else if (action == "HcsLayerDestroy")
        result.Operation = Action::Destroy;
    else if (action == "HcsLayerAttachStorageFilter")
        result.Operation = Action::AttachStorageFilter;
    else if (action == "HcsLayerDetachStorageFilter")
        result.Operation = Action::DetachStorageFilter;
    else if (action == "HcsLayerFormatWritableVhd")
        result.Operation = Action::FormatWritableVhd;
    else if (action == "HcsLayerGetVhdMountPath")
        result.Operation = Action::GetVhdMountPath;
    else if (action == "HcsLayerSetupBaseOSLayer")
        result.Operation = Action::SetupBaseOSLayer;
    else if (action == "HcsLayerSetupBaseOSVolume")
        result.Operation = Action::SetupBaseOSVolume;
    else if (action == "HcsLayerAttachOverlayFilter")
        result.Operation = Action::AttachOverlayFilter;
    else if (action == "HcsLayerDetachOverlayFilter")
        result.Operation = Action::DetachOverlayFilter;
    else
        throw winrt::hresult_invalid_argument(L"Unknown managed HCS layer operation.");
    bool read = result.Operation == Action::Capabilities || result.Operation == Action::List;
    bool create = result.Operation == Action::Import || result.Operation == Action::InitializeWritable ||
                  result.Operation == Action::InitializeLegacyWritable;
    bool folder = result.Operation == Action::Import || result.Operation == Action::Export ||
                  result.Operation == Action::ExportLegacyWritable;
    bool disk = result.Operation == Action::FormatWritableVhd || result.Operation == Action::GetVhdMountPath ||
                result.Operation == Action::SetupBaseOSLayer || result.Operation == Action::SetupBaseOSVolume;
    bool confirmation = result.Operation == Action::Destroy || result.Operation == Action::FormatWritableVhd;
    for (auto const &[key, field] : value.items())
        if (key != "Version" && key != "Action" && !(key == "ExpectedRevision" && !read) &&
            !(key == "Id" && !read && !create) && !(key == "Parents" && create) && !(key == "Folder" && folder) &&
            !(key == "VirtualDiskId" && disk) && !(key == "Confirmed" && confirmation))
            throw winrt::hresult_invalid_argument();
    if (read)
        return result;
    result.ExpectedRevision = Unsigned(value.at("ExpectedRevision"));
    if (!create)
        result.Id = CanonicalNativeCheckpointId(value.at("Id").get<std::string>());
    if (create)
    {
        auto const &parents = value.at("Parents");
        if (!parents.is_array() || parents.size() > 128)
            throw winrt::hresult_invalid_argument();
        std::set<std::string> unique;
        for (auto const &parent : parents)
        {
            auto id = CanonicalNativeCheckpointId(parent.get<std::string>());
            if (!unique.emplace(id).second)
                throw winrt::hresult_invalid_argument(L"Duplicate antecedent layer.");
            result.Parents.push_back(std::move(id));
        }
    }
    if (folder)
        result.Folder = Folder(value.at("Folder"));
    if (disk)
        result.VirtualDiskId = CanonicalNativeCheckpointId(value.at("VirtualDiskId").get<std::string>());
    if (confirmation)
    {
        if (!value.at("Confirmed").is_boolean() || !value.at("Confirmed").get<bool>())
            throw winrt::hresult_invalid_argument(L"Confirm the selected managed layer operation.");
        result.Confirmed = true;
    }
    return result;
}
} // namespace NanaBox::HcsLayers
