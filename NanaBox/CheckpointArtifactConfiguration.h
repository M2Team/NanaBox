// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointArtifactRegistry.h"
#include "Utils.h"
#include <filesystem>

namespace NanaBox
{
    inline std::wstring ResolveCheckpointArtifactPath(std::string const& path,std::wstring const& workingDirectory)
    {
        if(path.empty()||path.size()>131072||path.find('\0')!=path.npos||workingDirectory.empty())throw winrt::hresult_invalid_argument();
        auto value=std::filesystem::path(winrt::to_hstring(path).c_str());
        if(value.is_relative())value=std::filesystem::path(workingDirectory)/value;
        return ::GetAbsolutePath(value.wstring());
    }
    inline std::vector<CheckpointArtifactReference> CheckpointConfigurationReferences(VirtualMachineConfiguration const& configuration,
        std::wstring const& workingDirectory)
    {
        std::vector<CheckpointArtifactReference> result;
        auto add=[&](std::string const& path,CheckpointArtifactKind kind)
        {if(!path.empty())result.push_back({ResolveCheckpointArtifactPath(path,workingDirectory),kind});};
        for(auto const& disk:configuration.ScsiDevices)
        {
            if(disk.Type==ScsiDeviceType::VirtualDisk)add(disk.Path,CheckpointArtifactKind::VirtualDisk);
            // An attached image is a direct file reference without a VHD parent
            // chain. It can protect an existing identity but grants no creation
            // ownership and will never be adopted as an artifact by this helper.
            else if(disk.Type==ScsiDeviceType::VirtualImage)add(disk.Path,CheckpointArtifactKind::GuestState);
        }
        add(configuration.GuestStateFile,CheckpointArtifactKind::GuestState);
        add(configuration.RuntimeStateFile,CheckpointArtifactKind::RuntimeState);
        add(configuration.SaveStateFile,CheckpointArtifactKind::MemoryState);return result;
    }
    inline void RegisterCheckpointConfigurationExposures(CheckpointArtifactRegistry& registry,VirtualMachineConfiguration const& configuration,
        std::wstring const& workingDirectory)
    {
        for(auto const& share:configuration.Plan9Shares)registry.RegisterDirectoryExposure(ResolveCheckpointArtifactPath(share.Path,workingDirectory));
        for(auto const& share:configuration.VirtualSmbShares)registry.RegisterDirectoryExposure(ResolveCheckpointArtifactPath(share.Path,workingDirectory));
    }
}
