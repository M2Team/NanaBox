// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointPolicy.h"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <optional>

namespace NanaBox
{
    enum class NativeCheckpointAction { List, Create, Restore, DeleteCurrentLeaf, DeleteGraph, Recover,InspectProcessorRequirements };
    struct NativeCheckpointRequest
    {
        NativeCheckpointAction Action=NativeCheckpointAction::List;
        std::string Id,Name;
        std::uint64_t ExpectedRevision=0;
        CheckpointPolicy Policy;
        std::uint32_t Offset=0,PageTimeoutMilliseconds=5000;
        std::optional<std::uint64_t> ListingRevision;
        bool IncludeDescendants=false;
        bool SavedMemory=false;
    };
    inline std::string CanonicalNativeCheckpointId(std::string value)
    {
        if(value.size()==38&&value.front()=='{'&&value.back()=='}')value=value.substr(1,36);
        if(value.size()!=36)throw std::invalid_argument("Select a native checkpoint GUID");
        bool nonzero=false;
        for(size_t i=0;i<value.size();++i)
        {
            auto& c=value[i];
            if(i==8||i==13||i==18||i==23){if(c!='-')throw std::invalid_argument("Invalid native checkpoint GUID");continue;}
            if(c>='A'&&c<='F')c=static_cast<char>(c+'a'-'A');
            if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')))throw std::invalid_argument("Invalid native checkpoint GUID");
            if(c!='0')nonzero=true;
        }
        if(!nonzero)throw std::invalid_argument("A nonzero native checkpoint GUID is required");return value;
    }
    // There are no caller-selected executables, runtime roots, storage paths,
    // guest capability claims or quiescing flags in this control request.
    inline NativeCheckpointRequest ParseNativeCheckpointRequest(nlohmann::json const& value)
    {
        if(!value.is_object()||!value.at("Version").is_number_integer()||value.at("Version")!=1||!value.at("Action").is_string())
            throw std::invalid_argument("Invalid native checkpoint request");
        auto action=value.at("Action").get<std::string>();NativeCheckpointRequest result;
        std::set<std::string> allowed{"Version","Action"};
        if(action=="List")
        {
            result.Action=NativeCheckpointAction::List;
            auto number=[](nlohmann::json const& item)->std::uint64_t
            {if(!item.is_number_integer()||(!item.is_number_unsigned()&&item.get<std::int64_t>()<0))throw std::invalid_argument("Invalid checkpoint listing integer");return item.get<std::uint64_t>();};
            for(auto key:{"Offset","ExpectedRevision","TimeoutMilliseconds"})allowed.emplace(key);
            if(value.contains("Offset")){auto offset=number(value.at("Offset"));if(offset>4096)throw std::invalid_argument("Checkpoint listing offset exceeds its bound");result.Offset=static_cast<std::uint32_t>(offset);}
            if(value.contains("ExpectedRevision"))result.ListingRevision=number(value.at("ExpectedRevision"));
            if(result.Offset&&!result.ListingRevision)throw std::invalid_argument("A checkpoint continuation requires its exact catalog revision");
            if(value.contains("TimeoutMilliseconds"))
            {auto timeout=number(value.at("TimeoutMilliseconds"));if(!timeout||timeout>30000)throw std::invalid_argument("Checkpoint page timeout is outside its bound");result.PageTimeoutMilliseconds=static_cast<std::uint32_t>(timeout);}
        }
        else
        {
            allowed.emplace("ExpectedRevision");auto const& revision=value.at("ExpectedRevision");
            if(!revision.is_number_integer()||(!revision.is_number_unsigned()&&revision.get<std::int64_t>()<0))
                throw std::invalid_argument("An exact checkpoint catalog revision is required");
            result.ExpectedRevision=revision.get<std::uint64_t>();
            if(action=="Create")
            {
                result.Action=NativeCheckpointAction::Create;allowed.emplace("Name");allowed.emplace("Policy");
                result.Name=value.at("Name").get<std::string>();
                if(result.Name.empty()||result.Name.size()>4096||result.Name.find('\0')!=std::string::npos||
                    std::all_of(result.Name.begin(),result.Name.end(),[](char c){return c==' '||c=='\r'||c=='\n'||c=='\t';}))
                    throw std::invalid_argument("Specify a checkpoint name");
                result.Policy=ParseCheckpointPolicy(value.at("Policy"));
                if(!result.Policy.Enabled)throw std::invalid_argument("Checkpoints are disabled");
                if(!result.Policy.Location.empty())throw std::invalid_argument("A control request cannot select a checkpoint storage location");
            }
            else if(action=="Restore"||action=="DeleteCurrentLeaf")
            {
                result.Action=action=="Restore"?NativeCheckpointAction::Restore:NativeCheckpointAction::DeleteCurrentLeaf;
                allowed.emplace("Id");result.Id=CanonicalNativeCheckpointId(value.at("Id").get<std::string>());
            }
            else if(action=="Delete")
            {
                result.Action=NativeCheckpointAction::DeleteGraph;allowed.emplace("Id");allowed.emplace("IncludeDescendants");
                result.Id=CanonicalNativeCheckpointId(value.at("Id").get<std::string>());
                if(value.contains("IncludeDescendants"))
                {if(!value.at("IncludeDescendants").is_boolean())throw std::invalid_argument("Checkpoint subtree selection must be Boolean");result.IncludeDescendants=value.at("IncludeDescendants").get<bool>();}
            }
            else if(action=="Recover")result.Action=NativeCheckpointAction::Recover;
            else if(action=="ProcessorRequirements")
            {
                result.Action=NativeCheckpointAction::InspectProcessorRequirements;allowed.emplace("Id");allowed.emplace("SavedMemory");
                result.Id=CanonicalNativeCheckpointId(value.at("Id").get<std::string>());
                if(value.contains("SavedMemory"))
                {if(!value.at("SavedMemory").is_boolean())throw std::invalid_argument("Saved-memory selection must be Boolean");result.SavedMemory=value.at("SavedMemory").get<bool>();}
            }
            else throw std::invalid_argument("Unsupported native checkpoint operation");
        }
        for(auto const& [key,entry]:value.items())if(!allowed.count(key))throw std::invalid_argument("Unknown native checkpoint request field: "+key);
        return result;
    }
}
