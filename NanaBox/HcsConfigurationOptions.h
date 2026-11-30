// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsComputeOptions.h"
#include "HcsGuestServicesOptions.h"
#include "HcsNetworkAdapterOptions.h"
#include "HcsNamespaceIdentity.h"
#include <algorithm>
#include <set>

namespace NanaBox
{
    template<typename Configuration>
    std::uint32_t RequiredHcsOptionsSchemaMinor(Configuration const& value)
    {
        auto required=ValidateHcsComputeOptions(value.ComputeOptions);auto minor=value.ComputeOptions.Configured?required:1u;ValidateHcsGuestServicesOptions(value.GuestServices);
        if(value.GuestServices.Configured&&minor<5)minor=5;std::set<std::string> instances;
        for(auto const& adapter:value.NetworkAdapters)
        {
            ValidateHcsNetworkAdapterOptions(adapter.HcsOptions);if(adapter.HcsOptions.Configured&&minor<4)minor=4;
            if(adapter.HcsOptions.Configured&&!adapter.HcsOptions.InstanceId.empty())
            {
                auto id=winrt::to_string(winrt::to_hstring(winrt::guid(adapter.HcsOptions.InstanceId)));
                if(!instances.emplace(id).second)throw std::invalid_argument("Network device instance IDs must be unique within the VM");
            }
        }
        return minor;
    }
    template<typename Configuration>
    bool HasHcsConfigurationOptions(Configuration const& value)
    {
        if(value.ComputeOptions.Configured||value.GuestServices.Configured)return true;
        for(auto const& adapter:value.NetworkAdapters)if(adapter.HcsOptions.Configured)return true;return false;
    }
    template<typename Configuration>
    bool SameRunningHcsCreationOptions(Configuration const& active,Configuration const& desired)
    {
        if(!SameHcsNamespaceIdentity(active.HcsIdentity,desired.HcsIdentity))return false;
        auto activeCompute=active.ComputeOptions.Configured?FromHcsComputeOptions(active.ComputeOptions):FromHcsComputeOptions(HcsComputeOptions{});
        auto desiredCompute=desired.ComputeOptions.Configured?FromHcsComputeOptions(desired.ComputeOptions):FromHcsComputeOptions(HcsComputeOptions{});
        if(active.ComputeOptions.Configured!=desired.ComputeOptions.Configured||activeCompute!=desiredCompute||
            active.GuestServices.Configured!=desired.GuestServices.Configured||
            (active.GuestServices.Configured&&FromHcsGuestServicesOptions(active.GuestServices)!=FromHcsGuestServicesOptions(desired.GuestServices)))return false;
        for(auto const& adapter:desired.NetworkAdapters)
        {
            auto current=std::find_if(active.NetworkAdapters.begin(),active.NetworkAdapters.end(),
                [&](auto const& item){return item.EndpointId==adapter.EndpointId;});
            if(current==active.NetworkAdapters.end())
            {if(adapter.HcsOptions.Configured)return false;}
            else if(!SameHcsNetworkAdapterOptions(current->HcsOptions,adapter.HcsOptions))return false;
        }
        return true;
    }
}
