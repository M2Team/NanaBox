// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HostComputeCpuGroups.h"

namespace NanaBox
{
    inline nlohmann::json ExecuteHostCpuGroupManagement(nlohmann::json const& request)
    {
        using Json=nlohmann::json;if(!request.is_object())throw winrt::hresult_invalid_argument();
        auto action=request.at("Action").get<std::string>();std::set<std::string> allowed{"Action"};HostCpuGroups::Api api;
        auto exact=[&](){for(auto const& [key,value]:request.items())if(!allowed.count(key))throw winrt::hresult_invalid_argument(L"Unexpected CPU group management argument.");};
        if(action=="CpuGroupInventory")
        {exact();return {{"Version",1},{"Success",true},{"Capabilities",api.Capabilities()},{"Groups",api.List()},{"Topology",api.Topology()}};}
        if(action=="CpuGroupCreate")
        {
            allowed.emplace("Processors");exact();auto const& values=request.at("Processors");if(!values.is_array()||values.empty()||values.size()>65536)throw winrt::hresult_invalid_argument();
            std::vector<std::uint32_t> processors;
            for(auto const& value:values)
            {if(!value.is_number_integer()||(!value.is_number_unsigned()&&value.get<std::int64_t>()<0)||value.get<std::uint64_t>()>65535)throw winrt::hresult_invalid_argument();processors.push_back(value.get<std::uint32_t>());}
            GUID id{};winrt::check_hresult(::CoCreateGuid(&id));auto result=api.Create(winrt::to_string(winrt::to_hstring(winrt::guid(id))),processors);result["Success"]=true;return result;
        }
        allowed.emplace("GroupId");allowed.emplace("ExpectedGroup");
        if(action!="CpuGroupDelete")allowed.emplace("Value");exact();
        auto id=CanonicalNativeCheckpointId(request.at("GroupId").get<std::string>());auto const& expected=request.at("ExpectedGroup");
        if(!expected.is_object()||expected.dump().size()>65536||CanonicalNativeCheckpointId(expected.at("GroupId").get<std::string>())!=id)throw winrt::hresult_invalid_argument();
        Json result;
        if(action=="CpuGroupDelete")result=api.Delete(id,expected);
        else
        {
            auto const& value=request.at("Value");if(!value.is_number_integer()||(!value.is_number_unsigned()&&value.get<std::int64_t>()<0)||value.get<std::uint64_t>()>UINT32_MAX)throw winrt::hresult_invalid_argument();
            HostCpuGroups::Property property;
            if(action=="CpuGroupCapacity")property=HostCpuGroups::Property::Capacity;
            else if(action=="CpuGroupPriority")property=HostCpuGroups::Property::SchedulingPriority;
            else if(action=="CpuGroupIdleReserve")property=HostCpuGroups::Property::IdleLogicalProcessorReserve;
            else throw winrt::hresult_invalid_argument(L"Unsupported CPU group action.");
            result=api.SetProperty(id,property,value.get<std::uint32_t>(),expected);
        }
        result["Success"]=true;return result;
    }
}
