// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <stdexcept>
#include <string>

namespace NanaBox
{
    // HCS 2.5 service declarations. Configured=false preserves the previous
    // document. An omitted service declaration is not a live disable request
    // and is never reported as an observed guest operational state.
    struct HcsGuestServicesOptions
    {
        bool Configured=false;
        bool Heartbeat=false,Shutdown=false,Timesync=false;
        bool KvpExchange=false;
        nlohmann::json KvpSettings=nlohmann::json::object();
    };
    inline void ValidateHcsGuestServicesOptions(HcsGuestServicesOptions const& value)
    {
        if(!value.KvpSettings.is_object())throw std::invalid_argument("HCS key-value exchange settings must be an object");
        std::size_t bytes=0;
        auto text=[&](std::string const& item)
        {
            if(item.empty()||item.size()>65536||item.find('\0')!=std::string::npos)throw std::invalid_argument("Invalid guest key-value exchange text");
            bytes+=item.size();if(bytes>1024*1024)throw std::invalid_argument("Guest key-value exchange settings exceed 1 MiB");
        };
        for(auto const& [key,item]:value.KvpSettings.items())
        {
            if(key=="EnableHostOSInfoKvpItems")
            {
                if(!item.is_string())throw std::invalid_argument("The host information policy must be a state override");auto state=item.get<std::string>();
                if(state!="Default"&&state!="Enabled"&&state!="Disabled")throw std::invalid_argument("Invalid host information state override");
            }
            else if(key=="EntriesToBeAdded")
            {
                if(!item.is_object()||item.size()>4096)throw std::invalid_argument("Key-value additions must be a bounded text map");
                for(auto const& [name,data]:item.items())
                {text(name);if(!data.is_string())throw std::invalid_argument("Guest key-value values must be text");auto entry=data.get<std::string>();
                    if(entry.size()>65536||entry.find('\0')!=std::string::npos)throw std::invalid_argument("Invalid guest key-value text");bytes+=entry.size();
                    if(bytes>1024*1024)throw std::invalid_argument("Guest key-value exchange settings exceed 1 MiB");}
            }
            else if(key=="EntriesToBeRemoved")
            {
                if(!item.is_array()||item.size()>4096)throw std::invalid_argument("Key-value removals must be a bounded name array");
                for(auto const& name:item){if(!name.is_string())throw std::invalid_argument("Guest key names must be text");text(name.get<std::string>());}
            }
            else throw std::invalid_argument("Unknown HCS guest key-value setting: "+key);
        }
        // Disabled declarations may retain their editor preferences. They are
        // never emitted to HCS unless KvpExchange is explicitly selected.
    }
    inline nlohmann::json FromHcsGuestServicesOptions(HcsGuestServicesOptions const& value)
    {
        ValidateHcsGuestServicesOptions(value);return {{"Heartbeat",value.Heartbeat},{"Shutdown",value.Shutdown},
            {"Timesync",value.Timesync},{"KvpExchange",value.KvpExchange},{"KvpSettings",value.KvpSettings}};
    }
    inline HcsGuestServicesOptions ToHcsGuestServicesOptions(nlohmann::json const& object)
    {
        if(!object.is_object())throw std::invalid_argument("HCS guest services options must be an object");HcsGuestServicesOptions value;value.Configured=true;
        auto known=FromHcsGuestServicesOptions(value);
        for(auto const& [key,item]:object.items())
        {
            if(!known.contains(key))throw std::invalid_argument("Unknown HCS guest service option: "+key);
            if(known.at(key).is_boolean()&&!item.is_boolean())throw std::invalid_argument("A guest service declaration must be Boolean");
            if(key=="KvpSettings"&&!item.is_object())throw std::invalid_argument("Guest key-value settings must be an object");
        }
        value.Heartbeat=object.value("Heartbeat",false);value.Shutdown=object.value("Shutdown",false);
        value.Timesync=object.value("Timesync",false);value.KvpExchange=object.value("KvpExchange",false);
        value.KvpSettings=object.value("KvpSettings",nlohmann::json::object());ValidateHcsGuestServicesOptions(value);return value;
    }
    inline nlohmann::json MakeHcsGuestServicesDocument(HcsGuestServicesOptions const& value)
    {
        ValidateHcsGuestServicesOptions(value);auto result=nlohmann::json::object();
        if(value.Heartbeat)result["Heartbeat"]=nlohmann::json::object();
        if(value.Shutdown)result["Shutdown"]=nlohmann::json::object();
        if(value.Timesync)result["Timesync"]=nlohmann::json::object();
        if(value.KvpExchange)result["KvpExchange"]=value.KvpSettings;return result;
    }
}
