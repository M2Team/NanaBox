// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcnDiagnostics.h"
#include "NativeCheckpointRequest.h"

namespace NanaBox
{
    inline nlohmann::json ExecuteHcnDiagnosticManagement(nlohmann::json const& request)
    {
        using Json=nlohmann::json;if(!request.is_object())throw winrt::hresult_invalid_argument();
        auto action=request.at("Action").get<std::string>();std::set<std::string> allowed{"Action"};HcnDiagnostics::Api api;
        if(action=="HcnEndpointObservation")
        {
            allowed.emplace("Id");for(auto const& [key,value]:request.items())if(!allowed.count(key))throw winrt::hresult_invalid_argument();
            auto id=winrt::guid(CanonicalNativeCheckpointId(request.at("Id").get<std::string>()));
            auto capabilities=api.Capabilities();Json result={{"Version",1},{"Success",true},{"ReadOnly",true},{"Id",winrt::to_string(winrt::to_hstring(id))},{"Capabilities",capabilities}};
            for(auto statistics:{false,true})
            {
                auto field=statistics?"Statistics":"Addresses";bool available=capabilities.at(statistics?"EndpointStatistics":"EndpointAddresses").get<bool>();
                Json observation={{"Available",available},{"Success",false}};
                if(available)try{observation["Data"]=api.Endpoint(id,statistics);observation["Success"]=true;}
                catch(winrt::hresult_error const& error){observation["Code"]=static_cast<std::int32_t>(error.code());}
                result[field]=std::move(observation);
            }
            return result;
        }
        if(action=="HcnGuestPortReservationInventory")
        {
            allowed.emplace("TargetPartitionId");for(auto const& [key,value]:request.items())if(!allowed.count(key))throw winrt::hresult_invalid_argument();
            std::optional<winrt::guid> target;if(request.contains("TargetPartitionId"))target=winrt::guid(CanonicalNativeCheckpointId(request.at("TargetPartitionId").get<std::string>()));
            auto result=api.PortReservations(target);result["Version"]=1;result["Success"]=true;result["Capabilities"]=api.Capabilities();return result;
        }
        throw winrt::hresult_invalid_argument(L"Unsupported HCN observation action.");
    }
}
