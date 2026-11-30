// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <winrt/base.h>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>

namespace NanaBox
{
    // HCS 2.4 guest-device settings. These are separate from the HCN endpoint's
    // VLAN/ACL/VMQ policies and do not establish host SR-IOV availability.
    struct HcsNetworkAdapterOptions
    {
        bool Configured=false;
        std::string InstanceId;
        bool DisableInterruptBatching=false;
        std::uint32_t IovOffloadWeight=0;
        std::uint32_t IovQueuePairsRequested=0;
        std::string IovInterruptModeration="Default";
    };
    inline void ValidateHcsNetworkAdapterOptions(HcsNetworkAdapterOptions const& value)
    {
        if(!value.InstanceId.empty())
        {
            if(value.InstanceId.size()!=36&&value.InstanceId.size()!=38)throw std::invalid_argument("The network device instance ID must be a GUID");
            if(winrt::guid(value.InstanceId)==winrt::guid{})throw std::invalid_argument("The network device instance ID cannot be zero");
        }
        auto const& mode=value.IovInterruptModeration;
        if(mode!="Default"&&mode!="Adaptive"&&mode!="Off"&&mode!="Low"&&mode!="Medium"&&mode!="High")
            throw std::invalid_argument("Unknown HCS IOV interrupt moderation mode");
    }
    inline nlohmann::json FromHcsNetworkAdapterOptions(HcsNetworkAdapterOptions const& value)
    {
        ValidateHcsNetworkAdapterOptions(value);
        return {{"InstanceId",value.InstanceId},{"DisableInterruptBatching",value.DisableInterruptBatching},
            {"IovOffloadWeight",value.IovOffloadWeight},{"IovQueuePairsRequested",value.IovQueuePairsRequested},
            {"IovInterruptModeration",value.IovInterruptModeration}};
    }
    inline HcsNetworkAdapterOptions ToHcsNetworkAdapterOptions(nlohmann::json const& object)
    {
        if(!object.is_object())throw std::invalid_argument("HCS network device options must be an object");
        HcsNetworkAdapterOptions value;value.Configured=true;auto defaults=FromHcsNetworkAdapterOptions(value);
        for(auto const& [key,item]:object.items())
        {
            if(!defaults.contains(key))throw std::invalid_argument("Unknown HCS network device option: "+key);
            if(defaults.at(key).is_boolean()&&!item.is_boolean())throw std::invalid_argument("A network device switch must be Boolean");
            if(defaults.at(key).is_string()&&!item.is_string())throw std::invalid_argument("A network device option must be text");
            if(defaults.at(key).is_number_integer()&&(!item.is_number_integer()||
                (!item.is_number_unsigned()&&item.get<std::int64_t>()<0)||
                item.get<std::uint64_t>()>(std::numeric_limits<std::uint32_t>::max)()))
                throw std::invalid_argument("A network IOV value must be an unsigned 32-bit integer");
        }
        value.InstanceId=object.value("InstanceId",std::string());
        value.DisableInterruptBatching=object.value("DisableInterruptBatching",false);
        value.IovOffloadWeight=object.value("IovOffloadWeight",std::uint32_t(0));
        value.IovQueuePairsRequested=object.value("IovQueuePairsRequested",std::uint32_t(0));
        value.IovInterruptModeration=object.value("IovInterruptModeration",std::string("Default"));
        ValidateHcsNetworkAdapterOptions(value);return value;
    }
    inline bool SameHcsNetworkAdapterOptions(HcsNetworkAdapterOptions const& left,HcsNetworkAdapterOptions const& right)
    {
        return left.Configured==right.Configured&&(!left.Configured||FromHcsNetworkAdapterOptions(left)==FromHcsNetworkAdapterOptions(right));
    }
    inline void ApplyHcsNetworkAdapterOptions(nlohmann::json& device,HcsNetworkAdapterOptions const& value)
    {
        if(!value.Configured)return;ValidateHcsNetworkAdapterOptions(value);
        if(!value.InstanceId.empty())device["InstanceId"]=winrt::to_string(winrt::to_hstring(winrt::guid(value.InstanceId)));
        device["DisableInterruptBatching"]=value.DisableInterruptBatching;
        device["IovSettings"]={{"OffloadWeight",value.IovOffloadWeight},{"QueuePairsRequested",value.IovQueuePairsRequested},
            {"InterruptModeration",value.IovInterruptModeration}};
    }
}
