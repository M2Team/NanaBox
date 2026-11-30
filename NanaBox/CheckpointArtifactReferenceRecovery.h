// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointArtifactRegistry.h"
#include "HostCompute.h"
#include <computecore.h>

namespace NanaBox
{
    inline nlohmann::json RecoverStoppedCheckpointArtifactReferences()
    {
        CheckpointArtifactStore::Guard guard;CheckpointArtifactStore store;auto snapshot=store.Read(guard);
        std::vector<std::pair<std::string,std::string>> runtimeLeases;
        for(auto const& lease:snapshot.Value.at("ReferenceLeases"))if(lease.at("Role")=="Runtime")
        {if(runtimeLeases.size()>=64)break;runtimeLeases.emplace_back(CanonicalNativeCheckpointId(lease.at("Id").get<std::string>()),lease.at("KernelId").get<std::string>());}
        auto results=nlohmann::json::array();auto deadline=::GetTickCount64()+30000;CheckpointArtifactRegistry registry;
        for(auto const& [id,kernel]:runtimeLeases)
        {
            if(::GetTickCount64()>=deadline)break;
            try
            {
                if(kernel.empty()||kernel.size()>4096||kernel.find('\0')!=kernel.npos)throw winrt::hresult_invalid_argument();
                HcsSystem system;auto status=::HcsOpenComputeSystem(winrt::to_hstring(kernel).c_str(),GENERIC_ALL,system.put());
                if(status==HCS_E_SYSTEM_NOT_FOUND){registry.ReleaseStoppedReferences(id);results.push_back({{"Id",id},{"Outcome","StoppedOwnerReferenceReleased"}});}
                else results.push_back({{"Id",id},{"Outcome",SUCCEEDED(status)?"LiveOwnerRetained":"UnverifiedOwnerRetained"}});
            }
            catch(...){results.push_back({{"Id",id},{"Outcome","UnverifiedOwnerRetained"}});}
        }
        // Unknown creation/export work is not released by PID death. Its
        // protected transaction/provenance still needs explicit reconciliation.
        return {{"Version",1},{"Results",std::move(results)},{"RefreshRequired",true}};
    }
}
