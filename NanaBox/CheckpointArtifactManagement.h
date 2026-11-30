// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointArtifactRequest.h"
#include "CheckpointArtifactRegistry.h"
#include "CheckpointArtifactReferenceRecovery.h"
#include "HostCompute.h"

namespace NanaBox
{
    inline nlohmann::json ExecuteCheckpointArtifactRequest(nlohmann::json const& value)
    {
        auto request=ParseCheckpointArtifactRequest(value);CheckpointArtifactRegistry registry;nlohmann::json result;
        // VMMS is a known external publisher even when the selected VM is a
        // standalone HCS configuration. Observe its current/snapshot references
        // before any global analysis or deletion proof is requested.
        auto vmms=RunHostManagement(L"VmmsReferenceInventory",L"{}");
        auto observation=nlohmann::json::parse(winrt::to_string(vmms));
        if(!observation.value("Success",false))throw winrt::hresult_error(E_FAIL,L"Known VMMS storage references could not be verified.");
        switch(request.Action)
        {
        case CheckpointArtifactAction::Analyze:result=registry.Analyze();break;
        case CheckpointArtifactAction::Reclaim:result=registry.Reclaim(request.Artifacts,request.ExpectedLedgerRevision);break;
        case CheckpointArtifactAction::Recover:
        {auto references=RecoverStoppedCheckpointArtifactReferences();result=registry.Recover();result["ReferenceRecovery"]=std::move(references);break;}
        }
        result["Success"]=true;return result;
    }
}
