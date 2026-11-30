// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointArtifactStore.h"
#include "NanaBox.Configuration.Specification.h"
#include <optional>

namespace NanaBox
{
    struct CheckpointArtifactReference
    {
        std::wstring Path;
        CheckpointArtifactKind Kind=CheckpointArtifactKind::VirtualDisk;
    };
    class CheckpointArtifactRegistry
    {
        CheckpointArtifactStore Store;
    public:
        CheckpointArtifactRegistry()=default;
#ifdef NANABOX_CHECKPOINT_FIXTURE
        explicit CheckpointArtifactRegistry(std::wstring const& isolatedAnchor):Store(isolatedAnchor){}
#endif
        // Register before native creation. This is a new path in a validated
        // private directory; an existing file can never become a creation proof.
        std::string BeginCreation(std::wstring const& configuration,std::string const& operation,
            std::wstring const& storageRoot,std::wstring const& target,CheckpointArtifactKind kind,
            std::vector<CheckpointArtifactReference> const& sourceFiles={});
        // Identity is supplied by the native API's successful creation result,
        // never by a management request. Data is flushed/sealed before ack.
        std::string AcknowledgeCreation(std::string const& intent,std::string const& expectedBackingIdentity);
        void CompleteCreationOperation(std::string const& operation);
        void RetirePublished(std::wstring const& configuration,std::string const& operation,
            std::vector<std::wstring> const& files);
        void ReconcilePublishedRetirement(std::wstring const& configuration,std::string const& operation,
            std::wstring const& workingDirectory);
        void EnrollConfiguration(std::wstring const& configuration,std::wstring const& workingDirectory={});
        // Leases protect active/in-flight references until an explicit stopped
        // owner or the corresponding published transaction releases them.
        std::string AcquireReferences(std::wstring const& configuration,std::vector<CheckpointArtifactReference> const& files,
            std::string const& role,std::string const& kernelId={},std::optional<std::string> runtimeId={},
            std::string const& namespaceId={});
        void ActivateRuntimeReferences(std::string const& lease,std::string const& runtimeId);
        // Extend before live attachment; old references remain until HCS proves
        // the exact owner absent, so failed/partial detach cannot release data.
        void ExtendReferences(std::string const& lease,std::vector<CheckpointArtifactReference> const& files);
        void ReleaseStoppedReferences(std::string const& lease);
        void RegisterExternalDisk(std::wstring const& disk);
        void RegisterDirectoryExposure(std::wstring const& directory);
        nlohmann::json Analyze();
        nlohmann::json Reclaim(std::vector<std::string> const& artifacts,std::uint64_t expectedLedgerRevision);
        nlohmann::json Recover();
    };
}
