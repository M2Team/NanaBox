// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointArtifactGraph.h"

namespace NanaBox
{
    struct CheckpointArtifactBatch
    {
        std::vector<std::string> Order;
        std::vector<CheckpointArtifactDecision> Retained;
    };
    // Choose leaves first across the entire eligible inventory before applying
    // the request bound. A lexical prefix could retain every parent in a batch
    // merely because its otherwise eligible child fell outside that prefix.
    inline std::vector<std::string> SuggestCheckpointArtifactBatch(std::vector<CheckpointArtifact> const& artifacts,
        std::vector<CheckpointArtifactDecision> const& decisions,CheckpointArtifactCensus const& census)
    {
        std::map<std::string,std::string> byIdentity;std::map<std::string,std::size_t> incoming;
        std::set<std::string> eligible;for(auto const& decision:decisions)if(decision.Reclaimable)eligible.emplace(decision.Id);
        for(auto const& artifact:artifacts)if(eligible.count(artifact.Id))
        {byIdentity.emplace(artifact.BackingIdentity,artifact.Id);incoming.emplace(artifact.Id,0);}
        for(auto const& [identity,id]:byIdentity)
        {
            auto found=census.Dependencies.find(identity);if(found==census.Dependencies.end())continue;
            for(auto const& parent:found->second)if(byIdentity.count(parent))++incoming.at(byIdentity.at(parent));
        }
        std::vector<std::string> ready;for(auto const& [id,count]:incoming)if(!count)ready.push_back(id);
        std::map<std::string,std::string> identityById;for(auto const& [identity,id]:byIdentity)identityById.emplace(id,identity);
        for(std::size_t cursor=0;cursor<ready.size();++cursor)
        {
            auto found=census.Dependencies.find(identityById.at(ready[cursor]));if(found==census.Dependencies.end())continue;
            for(auto const& parent:found->second)if(byIdentity.count(parent)&&!--incoming.at(byIdentity.at(parent)))ready.push_back(byIdentity.at(parent));
        }
        if(ready.size()!=incoming.size())throw std::invalid_argument("Eligible checkpoint artifact graph is cyclic");
        if(ready.size()>64)ready.resize(64);return ready;
    }
    inline CheckpointArtifactBatch SelectCheckpointArtifactBatch(std::vector<CheckpointArtifact> const& artifacts,
        std::vector<CheckpointArtifactDecision> const& decisions,CheckpointArtifactCensus const& census,
        std::vector<std::string> const& selected)
    {
        if(selected.size()>64)throw std::invalid_argument("Reclaim at most 64 checkpoint artifacts in one batch");
        std::set<std::string> wanted;for(auto const& id:selected)if(!wanted.emplace(CanonicalNativeCheckpointId(id)).second)throw std::invalid_argument("Duplicate checkpoint artifact selection");
        std::map<std::string,CheckpointArtifact const*> records;std::map<std::string,CheckpointArtifactDecision> plans;
        for(auto const& artifact:artifacts)records.emplace(CanonicalNativeCheckpointId(artifact.Id),&artifact);
        for(auto const& decision:decisions)plans.emplace(CanonicalNativeCheckpointId(decision.Id),decision);
        for(auto const& id:wanted)if(!records.count(id)||!plans.count(id))
            throw std::invalid_argument("A selected checkpoint artifact no longer exists");
        auto protectedCensus=census;
        // Selection is a request, not proof that the child will be removed.
        // Failed/retained selected children protect their ancestors just like
        // unselected children do; compute that closure before ordering deletes.
        for(auto const& artifact:artifacts)if(artifact.State!=CheckpointArtifactState::Deleted)
        {
            auto id=CanonicalNativeCheckpointId(artifact.Id);auto plan=plans.find(id);
            if(!wanted.count(id)||plan==plans.end()||!plan->second.Reclaimable)
                protectedCensus.DirectReferences.emplace(artifact.BackingIdentity);
        }
        auto protectedIds=CheckpointReferencedClosure(protectedCensus);CheckpointArtifactBatch result;
        std::map<std::string,std::string> byIdentity;std::map<std::string,std::size_t> indegree;
        for(auto const& id:wanted)
        {
            if(!records.count(id)||!plans.count(id))throw std::invalid_argument("A selected checkpoint artifact no longer exists");
            auto decision=plans.at(id);
            if(!decision.Reclaimable){result.Retained.push_back(std::move(decision));continue;}
            auto const& artifact=*records.at(id);
            if(protectedIds.count(artifact.BackingIdentity))
            {decision.Reclaimable=false;decision.Reason="RetainedArtifactDependency";result.Retained.push_back(std::move(decision));continue;}
            byIdentity.emplace(artifact.BackingIdentity,id);indegree.emplace(id,0);
        }
        for(auto const& [identity,id]:byIdentity)
        {
            auto found=census.Dependencies.find(identity);if(found==census.Dependencies.end())continue;
            for(auto const& parent:found->second)if(byIdentity.count(parent))++indegree.at(byIdentity.at(parent));
        }
        for(auto const& [id,count]:indegree)if(!count)result.Order.push_back(id);
        for(std::size_t cursor=0;cursor<result.Order.size();++cursor)
        {
            auto const& identity=records.at(result.Order[cursor])->BackingIdentity;auto found=census.Dependencies.find(identity);if(found==census.Dependencies.end())continue;
            for(auto const& parent:found->second)if(byIdentity.count(parent)&&!--indegree.at(byIdentity.at(parent)))result.Order.push_back(byIdentity.at(parent));
        }
        if(result.Order.size()!=indegree.size())throw std::invalid_argument("Selected checkpoint artifact graph is cyclic");return result;
    }
}
