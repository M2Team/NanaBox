// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointTree.h"
#include "NativeCheckpointCoordinator.h"

namespace NanaBox
{
    struct NativeCheckpointGraphRemoval
    {
        nlohmann::json Catalog;
        std::vector<std::string> Removed;
    };
    // Logical ancestry is distinct from physical disk ancestry. Reparenting a
    // surviving entry never authorizes changing or deleting a backing file.
    inline NativeCheckpointGraphRemoval PlanNativeCheckpointGraphRemoval(
        nlohmann::json const& catalog,std::string const& selected,bool subtree)
    {
        auto tree=BuildCheckpointTree(ParseCheckpointTreeEntries(catalog.at("Checkpoints")),
            catalog.value("CurrentParentId",std::string()));
        auto removal=PlanCheckpointRemoval(tree,selected,subtree);
        std::map<std::string,CheckpointTreeEntry> remaining;
        for(auto const& entry:removal.Remaining)remaining.emplace(entry.Id,entry);
        NativeCheckpointGraphRemoval result{catalog,std::move(removal.Removed)};
        result.Catalog["CurrentParentId"]=removal.CurrentParentId;
        auto entries=nlohmann::json::array();
        for(auto entry:catalog.at("Checkpoints"))
        {
            auto found=remaining.find(NormalizeCheckpointTreeId(entry.at("Id").get<std::string>()));
            if(found==remaining.end())continue;
            entry["ParentId"]=found->second.ParentId;entries.push_back(std::move(entry));
        }
        result.Catalog["Checkpoints"]=std::move(entries);
        (void)BuildCheckpointTree(ParseCheckpointTreeEntries(result.Catalog.at("Checkpoints")),removal.CurrentParentId);
        return result;
    }
    // Both forms preserve the active VM and every surviving checkpoint. Source
    // files remain retained, including dependencies of saved execution states
    // and external catalogs. Physical reclamation requires a separate proof.
    NativeCheckpointResult RemoveNativeCheckpointGraphStopped(std::wstring const& configurationPath,
        std::string const& checkpointId,bool includeDescendants,std::uint64_t expectedRevision);
    NativeCheckpointResult RecoverNativeCheckpointGraphStopped(std::wstring const& configurationPath,
        std::uint64_t expectedRevision);
}
