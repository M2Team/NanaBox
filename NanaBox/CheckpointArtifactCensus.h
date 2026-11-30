// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointArtifactStore.h"
#include "CheckpointArtifactFile.h"
#include <functional>

namespace NanaBox
{
    struct CheckpointArtifactWitness
    {
        std::wstring Path;
        CheckpointArtifacts::FileStamp Stamp;
        winrt::handle File;
    };
    struct CheckpointArtifactCensusLease
    {
        CheckpointArtifactCensus Census;
        std::vector<CheckpointArtifactWitness> Witnesses;
        std::vector<winrt::handle> Directories;
        std::vector<std::function<void()>> ReferenceChecks;
        // Metadata handles deny writes/deletion for the entire proof lifetime.
        // Recheck immediately before reserving and disposing of each artifact.
        void Verify()const;
    };
    CheckpointArtifactCensusLease BuildCheckpointArtifactCensus(nlohmann::json const& ledger,
        std::wstring const& globalStoreAnchor={},std::uint32_t budgetMilliseconds=30000);
}
