// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointCatalog.h"
#include "CheckpointArtifactGraph.h"
#include <memory>

namespace NanaBox
{
    // This global store reuses the protected catalog CAS/flush implementation,
    // anchored by a fixed internal identity rather than a user VM/configuration.
    // Its Checkpoints tree is always empty; only the artifact schema is allowed.
    class CheckpointArtifactStore
    {
        CheckpointCatalogStore Store;
        static std::wstring Anchor();
    public:
        class Guard
        {
            winrt::handle Mutex;bool Held=false;
        public:
            Guard();~Guard();Guard(Guard const&)=delete;Guard& operator=(Guard const&)=delete;
        };
        CheckpointArtifactStore();
#ifdef NANABOX_CHECKPOINT_FIXTURE
        explicit CheckpointArtifactStore(std::wstring const& isolatedAnchor):Store(isolatedAnchor){}
#endif
        CheckpointCatalogSnapshot Read(Guard const&)const;
        CheckpointCatalogSnapshot Commit(Guard const&,CheckpointCatalogSnapshot const& expected,nlohmann::json next)const;
        static std::vector<CheckpointArtifact> Artifacts(nlohmann::json const& ledger);
        static nlohmann::json Describe(CheckpointArtifact const& artifact);
        static void Validate(nlohmann::json const& ledger);
    };
}
