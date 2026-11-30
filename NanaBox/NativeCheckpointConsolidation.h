// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "NativeCheckpointCoordinator.h"

namespace NanaBox
{
    // These operations are deliberately separate from legacy Delete recovery.
    // The caller cannot select output paths or an alternative runtime store.
    NativeCheckpointResult ConsolidateCurrentNativeCheckpointStopped(std::wstring const& ConfigurationPath,
        std::string const& CheckpointId,std::optional<std::uint64_t> ExpectedRevision = {});
    NativeCheckpointResult RecoverNativeCheckpointConsolidationStopped(std::wstring const& ConfigurationPath,
        std::optional<std::uint64_t> ExpectedRevision = {});
}
