// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointTree.h"
#include "CheckpointPolicy.h"
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <chrono>

namespace NanaBox
{
    // The management tree does not need saved VM configurations, disk paths or
    // operation payloads. Project metadata before fitting it into the bounded
    // existing control transport; never truncate a name or hide an entry.
    inline nlohmann::json BuildNativeCheckpointManagementPage(nlohmann::json const& catalog,std::uint32_t offset,
        std::optional<std::uint64_t> expectedRevision={})
    {
        using Json=nlohmann::json;auto revision=catalog.at("Revision").get<std::uint64_t>();
        if(expectedRevision&&*expectedRevision!=revision)throw std::invalid_argument("The checkpoint tree changed between pages");
        auto const& entries=catalog.at("Checkpoints");if(!entries.is_array()||entries.size()>4096||offset>entries.size())
            throw std::invalid_argument("The checkpoint management listing is outside its bounded range");
        (void)BuildCheckpointTree(ParseCheckpointTreeEntries(entries),catalog.value("CurrentParentId",std::string()));
        Json pending=nullptr;
        if(catalog.contains("PendingOperation")&&!catalog.at("PendingOperation").is_null())
        {
            auto const& operation=catalog.at("PendingOperation");pending={{"Id",operation.at("Id")},{"Kind",operation.at("Kind")},
                {"Phase",operation.at("Phase")},{"BaseRevision",operation.at("BaseRevision")}};
        }
        auto policy=catalog.contains("Policy")?ParseCheckpointPolicy(catalog.at("Policy")):CheckpointPolicy{};policy.Location.clear();
        Json projected={{"Version",1},{"Revision",revision},{"CurrentParentId",catalog.value("CurrentParentId",std::string())},
            {"Policy",SerializeCheckpointPolicy(policy)},{"PendingOperation",std::move(pending)},{"Checkpoints",Json::array()}};
        Json result={{"Version",1},{"Success",true},{"ListingVersion",1},{"Catalog",std::move(projected)},
            {"Offset",offset},{"NextOffset",offset},{"Total",entries.size()},{"Complete",false}};
        std::uint32_t next=offset;
        for(;next<entries.size()&&next-offset<32;++next)
        {
            auto const& entry=entries.at(next);Json item;
            for(auto key:{"Id","ParentId","Name","CreatedUtc","Mode"})item[key]=entry.at(key);
            for(auto key:{"Automatic","Consistency"})if(entry.contains(key))item[key]=entry.at(key);
            result["Catalog"]["Checkpoints"].push_back(std::move(item));result["NextOffset"]=next+1;
            result["Complete"]=next+1==entries.size();
            if(result.dump().size()>48*1024)
            {
                result["Catalog"]["Checkpoints"].erase(result["Catalog"]["Checkpoints"].end()-1);
                result["NextOffset"]=next;result["Complete"]=false;break;
            }
        }
        result["NextOffset"]=next;result["Complete"]=next==entries.size();
        if(next==offset&&next<entries.size())throw std::invalid_argument("A checkpoint tree entry exceeds the management transport budget");
        return result;
    }
    // Caller supplies a fixed authenticated configuration/runtime operation.
    // An exact revision binds all pages; the transport must additionally bind
    // a live instance and apply one shared end-to-end deadline.
    template<typename Request,typename CheckDeadline>
    nlohmann::json ReadAllNativeCheckpointManagementPages(Request request,CheckDeadline checkDeadline)
    {
        using Json=nlohmann::json;Json combined,instance;std::uint32_t offset=0,total=0;std::uint64_t revision=0;
        for(unsigned page=0;page<4096;++page)
        {
            auto remaining=checkDeadline();Json input={{"Version",1},{"Action","List"},{"Offset",offset},{"TimeoutMilliseconds",remaining}};
            if(page)input["ExpectedRevision"]=revision;auto response=request(input);checkDeadline();
            auto number=[](Json const& value)->std::uint64_t
            {
                if(!value.is_number_integer()||(!value.is_number_unsigned()&&value.template get<std::int64_t>()<0))
                    throw std::invalid_argument("Invalid checkpoint listing integer");return value.template get<std::uint64_t>();
            };
            if(!response.is_object()||!response.at("Success").is_boolean()||!response.at("Success").template get<bool>()||
                number(response.at("Version"))!=1||number(response.at("ListingVersion"))!=1||number(response.at("Offset"))!=offset)
                throw std::invalid_argument("Invalid native checkpoint management page");
            auto const& catalog=response.at("Catalog");auto currentRevision=number(catalog.at("Revision"));
            auto currentTotal=number(response.at("Total"));auto next=number(response.at("NextOffset"));
            auto const& items=catalog.at("Checkpoints");
            if(currentTotal>4096||!items.is_array()||items.size()>32||next!=offset+items.size()||next>currentTotal||!response.at("Complete").is_boolean())
                throw std::invalid_argument("Invalid native checkpoint management continuation");
            auto currentInstance=response.value("Instance",Json(nullptr));
            if(!page){combined=catalog;combined["Checkpoints"]=Json::array();revision=currentRevision;total=static_cast<std::uint32_t>(currentTotal);instance=currentInstance;}
            else if(revision!=currentRevision||total!=currentTotal||combined.at("CurrentParentId")!=catalog.at("CurrentParentId")||
                combined.at("PendingOperation")!=catalog.at("PendingOperation")||combined.at("Policy")!=catalog.at("Policy")||instance!=currentInstance)
                throw std::invalid_argument("The native checkpoint management epoch changed between pages");
            for(auto const& item:items)combined["Checkpoints"].push_back(item);
            if(response.at("Complete").template get<bool>())
            {
                if(next!=total)throw std::invalid_argument("An incomplete checkpoint tree was marked complete");
                (void)BuildCheckpointTree(ParseCheckpointTreeEntries(combined.at("Checkpoints")),combined.value("CurrentParentId",std::string()));return combined;
            }
            if(next<=offset)throw std::invalid_argument("Checkpoint management pagination made no progress");offset=static_cast<std::uint32_t>(next);
        }
        throw std::invalid_argument("Checkpoint management pagination exceeded its bounded range");
    }
    template<typename Request>
    nlohmann::json ReadNativeCheckpointManagementTree(Request request)
    {
        auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
        return ReadAllNativeCheckpointManagementPages(std::move(request),[deadline]()->std::uint32_t
        {
            auto remaining=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-std::chrono::steady_clock::now()).count();
            if(remaining<=0)throw std::runtime_error("Checkpoint tree discovery exceeded its shared deadline");
            return static_cast<std::uint32_t>(remaining>5000?5000:remaining);
        });
    }
}
