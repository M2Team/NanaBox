// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <winrt/base.h>
#include <cstdint>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>

namespace NanaBox
{
    // Optional documented HCS compute fields. Empty objects preserve platform
    // defaults. VMMS NUMA setters are not translated into invented HCS fields.
    struct HcsComputeOptions
    {
        bool Configured=false;
        nlohmann::json Processor=nlohmann::json::object();
        nlohmann::json Memory=nlohmann::json::object();
    };
    inline std::uint32_t ValidateHcsComputeOptions(HcsComputeOptions const& value)
    {
        struct Field {char const* Type;std::uint32_t Minor;};
        static std::map<std::string,Field> const processor={
            {"Reservation",{"uint64",4}},{"MaximumFrequencyMHz",{"uint32",4}},
            {"CpuGroupId",{"guid",5}},{"EnablePerfmonPmu",{"bool",2}},
            {"EnablePerfmonArchPmu",{"bool",5}},{"EnablePerfmonPebs",{"bool",2}},
            {"EnablePerfmonLbr",{"bool",2}},{"EnablePerfmonIpt",{"bool",2}}};
        static std::map<std::string,Field> const memory={
            {"BackingPageSize",{"page",2}},{"FaultClusterSizeShift",{"uint32",4}},
            {"DirectMapFaultClusterSizeShift",{"uint32",4}},{"PinBackingPages",{"bool",2}},
            {"ForbidSmallBackingPages",{"bool",2}},{"EnableHotHint",{"bool",0}},
            {"EnableColdHint",{"bool",0}},{"EnableColdDiscardHint",{"bool",2}},
            {"LowMmioGapInMB",{"uint64",3}},{"HighMmioBaseInMB",{"uint64",3}},{"HighMmioGapInMB",{"uint64",3}}};
        std::uint32_t minor=1;
        auto validate=[&](nlohmann::json const& object,auto const& fields)
        {
            if(!object.is_object())throw std::invalid_argument("HCS processor and memory options must be objects");
            for(auto const& [key,item]:object.items())
            {
                auto known=fields.find(key);if(known==fields.end())throw std::invalid_argument("Unknown HCS compute option: "+key);
                auto const& type=std::string(known->second.Type);auto version=known->second.Minor;if(version>minor)minor=version;
                if(type=="bool")
                {if(!item.is_boolean())throw std::invalid_argument("An HCS compute switch must be Boolean");}
                else if(type=="uint64"||type=="uint32")
                {
                    if(!item.is_number_integer()||(!item.is_number_unsigned()&&item.get<std::int64_t>()<0)||
                        (type=="uint32"&&item.get<std::uint64_t>()>(std::numeric_limits<std::uint32_t>::max)()))
                        throw std::invalid_argument("An HCS compute value is outside its unsigned integer type");
                }
                else
                {
                    if(!item.is_string())throw std::invalid_argument("An HCS compute option must be text");auto text=item.get<std::string>();
                    if(type=="page"&&text!="Small"&&text!="Large")throw std::invalid_argument("HCS memory backing pages must be Small or Large");
                    if(type=="guid"&&((text.size()!=36&&text.size()!=38)||winrt::guid(text)==winrt::guid{}))
                        throw std::invalid_argument("The existing host CPU group ID must be a nonzero GUID");
                }
            }
        };
        validate(value.Processor,processor);validate(value.Memory,memory);return minor;
    }
    inline nlohmann::json FromHcsComputeOptions(HcsComputeOptions const& value)
    {(void)ValidateHcsComputeOptions(value);return {{"Processor",value.Processor},{"Memory",value.Memory}};}
    inline HcsComputeOptions ToHcsComputeOptions(nlohmann::json const& object)
    {
        if(!object.is_object())throw std::invalid_argument("HCS compute options must be an object");
        for(auto const& [key,value]:object.items())if(key!="Processor"&&key!="Memory")throw std::invalid_argument("Unknown HCS compute group: "+key);
        HcsComputeOptions result;result.Configured=true;result.Processor=object.value("Processor",nlohmann::json::object());
        result.Memory=object.value("Memory",nlohmann::json::object());(void)ValidateHcsComputeOptions(result);return result;
    }
    inline void ApplyHcsComputeOptions(nlohmann::json& topology,HcsComputeOptions const& options)
    {
        if(!options.Configured)return;
        (void)ValidateHcsComputeOptions(options);
        auto append=[](nlohmann::json& target,nlohmann::json const& source)
        {
            for(auto const& [key,value]:source.items())
            {
                auto field=key=="CpuGroupId"?"CpuGroup":key;
                if(target.contains(field))throw std::invalid_argument("An HCS compute option collides with a managed field");
                if(key=="CpuGroupId")target[field]={{"Id",winrt::to_string(winrt::to_hstring(winrt::guid(value.get<std::string>())))}};
                else target[field]=value;
            }
        };
        append(topology["Processor"],options.Processor);append(topology["Memory"],options.Memory);
    }
}
