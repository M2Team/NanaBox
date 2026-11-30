// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointCatalog.h"
#include "CheckpointPolicy.h"
#include "NanaBox.Configuration.Specification.h"
#include <string>
#include <optional>

namespace NanaBox
{
    // Offline is not a claim that a live guest was quiesced. A runtime owner
    // must provide the corresponding evidence before requesting either live
    // capture consistency level; a missing guest capability is never success.
    enum class NativeCheckpointConsistency { Offline, SavedExecutionState, GuestQuiesced };
    struct NativeCheckpointResult
    {
        std::string Id;
        nlohmann::json Catalog;
        VirtualMachineConfiguration Configuration;
    };
    // Storage transactions run after the owner has released the HCS system.
    // They reacquire the same VM mutex and independently reject any live HCS
    // instance. The live runtime adapter owns pause/save/quiesce/restart.
    class NativeCheckpointCoordinator
    {
        std::wstring ConfigurationPath;
        CheckpointCatalogStore Store;
    public:
        explicit NativeCheckpointCoordinator(std::wstring const& ConfigurationFile);
        nlohmann::json List() const;
        NativeCheckpointResult CaptureStopped(std::string const& Name,
            CheckpointPolicy const& Policy,NativeCheckpointConsistency Consistency,
            std::optional<std::uint64_t> ExpectedRevision = {},
            std::optional<std::string> ExpectedConfigurationContent = {});
        NativeCheckpointResult RestoreStopped(std::string const& Id,std::optional<std::uint64_t> ExpectedRevision = {});
        NativeCheckpointResult RecoverStopped(std::optional<std::uint64_t> ExpectedRevision = {},
            std::optional<std::string> ExpectedCaptureConfigurationContent = {});
        // Copies active contents into new standalone disks, retaining the
        // original parent and external children. Legacy in-place merge recovery
        // stays refused. Old files are retained for dependency-aware cleanup.
        NativeCheckpointResult RemoveCurrentLeafStopped(std::string const& Id,
            std::optional<std::uint64_t> ExpectedRevision = {});
    };
}
