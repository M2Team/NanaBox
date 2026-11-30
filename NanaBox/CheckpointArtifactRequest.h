// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "NativeCheckpointRequest.h"
#include <vector>

namespace NanaBox
{
    enum class CheckpointArtifactAction { Analyze,Reclaim,Recover };
    struct CheckpointArtifactRequest
    {
        CheckpointArtifactAction Action=CheckpointArtifactAction::Analyze;
        std::uint64_t ExpectedLedgerRevision=0;
        std::vector<std::string> Artifacts;
    };
    inline bool IsCheckpointArtifactAction(std::string const& action)
    {return action=="AnalyzeArtifacts"||action=="ReclaimArtifacts"||action=="RecoverArtifactDeletion";}
    inline CheckpointArtifactRequest ParseCheckpointArtifactRequest(nlohmann::json const& value)
    {
        if(!value.is_object()||!value.at("Version").is_number_integer()||value.at("Version")!=1||!value.at("Action").is_string())throw std::invalid_argument("Invalid checkpoint storage request");
        CheckpointArtifactRequest result;auto action=value.at("Action").get<std::string>();std::set<std::string> allowed{"Version","Action"};
        if(action=="AnalyzeArtifacts")result.Action=CheckpointArtifactAction::Analyze;
        else if(action=="RecoverArtifactDeletion")result.Action=CheckpointArtifactAction::Recover;
        else if(action=="ReclaimArtifacts")
        {
            result.Action=CheckpointArtifactAction::Reclaim;allowed.emplace("ExpectedLedgerRevision");allowed.emplace("ArtifactIds");
            auto const& revision=value.at("ExpectedLedgerRevision");
            if(!revision.is_number_integer()||(!revision.is_number_unsigned()&&revision.get<std::int64_t>()<0))throw std::invalid_argument("An exact artifact ledger revision is required");
            result.ExpectedLedgerRevision=revision.get<std::uint64_t>();auto const& ids=value.at("ArtifactIds");
            if(!ids.is_array()||ids.empty()||ids.size()>64)throw std::invalid_argument("Select between one and 64 checkpoint artifacts");
            std::set<std::string> unique;
            for(auto const& item:ids)
            {
                auto id=CanonicalNativeCheckpointId(item.get<std::string>());if(!unique.emplace(id).second)throw std::invalid_argument("Duplicate checkpoint artifact selection");
                result.Artifacts.push_back(std::move(id));
            }
        }
        else throw std::invalid_argument("Unsupported checkpoint storage request");
        for(auto const& [key,entry]:value.items())if(!allowed.count(key))throw std::invalid_argument("Unknown checkpoint storage request field");return result;
    }
}
