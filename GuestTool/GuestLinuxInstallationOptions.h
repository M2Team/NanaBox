// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifdef _WIN32
#include <Mile.Json.h>
#else
#include <nlohmann/json.hpp>
#endif
#include <cstdint>
#include <stdexcept>
#include <string>
#include <set>
#include <vector>
#include <utility>

namespace NanaBox::GuestLinux
{
    struct InstallationOptions
    {
        std::string Architecture="auto",ServiceBackend="auto";
        bool StartAfterInstall=false,GuestFilesystem=false,AllowFilesystemWrite=false,Network=false,Plan9=false,
            FileExchange=false,ClockSet=false,CheckpointQuiesce=false,AllowShutdown=false,AllowGpuManagement=false,RequireHyperVTransport=true;
        static InstallationOptions Parse(nlohmann::json const& value)
        {
            if(!value.is_object()||!value.at("Version").is_number_integer()||value.at("Version")!=1)throw std::runtime_error("Invalid guest installation profile version.");
            std::set<std::string> allowed{"Version","Architecture","ServiceBackend","StartAfterInstall","GuestFilesystem","AllowFilesystemWrite",
                "Network","Plan9","FileExchange","ClockSet","CheckpointQuiesce","AllowShutdown","AllowGpuManagement","RequireHyperVTransport"};
            for(auto const& [key,item]:value.items())if(!allowed.count(key))throw std::runtime_error("Unknown guest installation profile field.");
            InstallationOptions result;
            if(value.contains("Architecture"))result.Architecture=value.at("Architecture").get<std::string>();
            if(value.contains("ServiceBackend"))result.ServiceBackend=value.at("ServiceBackend").get<std::string>();
            if(result.Architecture!="auto"&&result.Architecture!="amd64"&&result.Architecture!="arm64")throw std::runtime_error("Choose auto, amd64 or arm64 package architecture.");
            if(result.ServiceBackend!="auto"&&result.ServiceBackend!="systemd"&&result.ServiceBackend!="openrc"&&result.ServiceBackend!="sysv"&&result.ServiceBackend!="manual")throw std::runtime_error("Unrecognized guest startup backend.");
            for(auto const& field:{std::pair{"StartAfterInstall",&result.StartAfterInstall},{"GuestFilesystem",&result.GuestFilesystem},
                {"AllowFilesystemWrite",&result.AllowFilesystemWrite},{"Network",&result.Network},{"Plan9",&result.Plan9},{"FileExchange",&result.FileExchange},
                {"ClockSet",&result.ClockSet},{"CheckpointQuiesce",&result.CheckpointQuiesce},{"AllowShutdown",&result.AllowShutdown},{"AllowGpuManagement",&result.AllowGpuManagement},{"RequireHyperVTransport",&result.RequireHyperVTransport}})
                if(value.contains(field.first))
                {if(!value.at(field.first).is_boolean())throw std::runtime_error("Guest installation capability flags must be Boolean.");*field.second=value.at(field.first).get<bool>();}
            if(result.AllowFilesystemWrite&&!result.GuestFilesystem)throw std::runtime_error("Writable guest files require the guest filesystem service.");
            return result;
        }
        nlohmann::json Describe()const
        {
            return {{"Version",1},{"Architecture",Architecture},{"ServiceBackend",ServiceBackend},{"StartAfterInstall",StartAfterInstall},
                {"GuestFilesystem",GuestFilesystem},{"AllowFilesystemWrite",AllowFilesystemWrite},{"Network",Network},{"Plan9",Plan9},
                {"FileExchange",FileExchange},{"ClockSet",ClockSet},{"CheckpointQuiesce",CheckpointQuiesce},{"AllowShutdown",AllowShutdown},{"AllowGpuManagement",AllowGpuManagement},{"RequireHyperVTransport",RequireHyperVTransport}};
        }
        void RequireCompatible(nlohmann::json const& observation)const
        {
            auto machine=observation.at("Architecture").get<std::string>();
            auto actual=(machine=="x86_64"||machine=="amd64")?"amd64":(machine=="aarch64"||machine=="arm64")?"arm64":"unknown";
            if(Architecture!="auto"&&Architecture!=actual)throw std::runtime_error("Installation profile architecture differs from this guest.");
            if(RequireHyperVTransport&&(!observation.value("HyperVBusExposed",false)||!observation.value("VsockProtocolExposed",false)))
                throw std::runtime_error("Required Hyper-V VMBus/VSOCK support is not exposed. Use a supported matching guest kernel/driver before installing transport services; no module was loaded.");
        }
        std::string InstallerValues()const
        {
            // Shell consumers parse these fixed names and Boolean literals;
            // this is neither shell code nor an executable/argument template.
            std::string result="backend="+ServiceBackend+"\n";
            for(auto const& field:{std::pair{"start",StartAfterInstall},{"files",GuestFilesystem},{"write",AllowFilesystemWrite},{"network",Network},
                {"plan9",Plan9},{"exchange",FileExchange},{"clock",ClockSet},{"checkpoint",CheckpointQuiesce},{"shutdown",AllowShutdown},{"gpumanagement",AllowGpuManagement}})
                result+=std::string(field.first)+(field.second?"=true\n":"=false\n");
            return result;
        }
    };
}
