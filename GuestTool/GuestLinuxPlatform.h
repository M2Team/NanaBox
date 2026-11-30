// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifndef _WIN32
#include <nlohmann/json.hpp>
#include <sys/utsname.h>
#include <unistd.h>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <string>
#include "GuestLinuxDevices.h"
#ifdef __GLIBC__
#include <gnu/libc-version.h>
#endif

namespace NanaBox::GuestLinux
{
    inline std::string Read(std::filesystem::path const& path,std::size_t limit=4096)
    {
        std::ifstream input(path,std::ios::binary);if(!input)return {};
        std::string text;char ch=0;while(text.size()<limit&&input.get(ch))text+=ch;
        while(!text.empty()&&(text.back()=='\n'||text.back()=='\r'||text.back()==' '))text.pop_back();
        return text;
    }
    inline bool Exists(std::filesystem::path const& path)
    {std::error_code error;return std::filesystem::exists(path,error);}
    inline nlohmann::json Inspect()
    {
        namespace fs=std::filesystem;using Json=nlohmann::json;utsname kernel{};
        auto identified=::uname(&kernel)==0;auto init=Read("/proc/1/comm",256);std::string backend="Unrecognized";
        if(init=="systemd"&&Exists("/run/systemd/system"))backend="systemd";
        else if(Exists("/run/openrc/softlevel"))backend="openrc";
        else if(init=="init"||init=="busybox"||init=="linuxrc")backend="sysv-or-busybox";
        else if(init=="runit"||init=="runsvdir")backend="runit";
        else if(init=="s6-svscan")backend="s6";
        auto protocols=Read("/proc/net/protocols",65536);bool shutdownDevice=false,shutdownBound=false;
        std::error_code error;fs::directory_iterator devices("/sys/bus/vmbus/devices",error),end;
        for(;!error&&devices!=end;devices.increment(error))
        {
            auto id=Read(devices->path()/"class_id",128);std::transform(id.begin(),id.end(),id.begin(),
                [](unsigned char ch){return static_cast<char>(ch>='A'&&ch<='Z'?ch+('a'-'A'):ch);});
            if(id=="{0e0b6031-5213-4934-818b-38d90ced39db}"||id=="0e0b6031-5213-4934-818b-38d90ced39db")
            {shutdownDevice=true;shutdownBound=Exists(devices->path()/"driver");break;}
        }
        Json result={{"Version",1},{"ReadOnly",true},{"KernelIdentified",identified},
            {"KernelRelease",identified?kernel.release:""},{"Architecture",identified?kernel.machine:""},
            {"InitProcess",init},{"SuggestedServiceBackend",backend},{"RootUser",::geteuid()==0},
            {"HyperVBusExposed",Exists("/sys/bus/vmbus")},{"HyperVSocketModuleExposed",Exists("/sys/module/hv_sock")},
            {"VsockProtocolExposed",protocols.find("VSOCK")!=std::string::npos||protocols.find("vsock")!=std::string::npos},
            {"TransportConnectionTested",false},{"ShutdownIntegrationDeviceExposed",shutdownDevice},
            {"ShutdownIntegrationDriverBound",shutdownBound},{"ShutdownCommandExecuted",false},
            {"PoweroffExecutableExposed",::access("/sbin/poweroff",X_OK)==0},
            {"ProcAvailable",Exists("/proc/self/stat")},{"RuntimeDirectoryExposed",Exists("/run")}};
#ifdef __GLIBC__
        result["CompiledLibc"]="glibc";result["CompiledLibcVersion"]=::gnu_get_libc_version();
#else
        result["CompiledLibc"]="non-glibc";
#endif
        result["ShutdownConfirmed"]=false;result["DeviceCapabilities"]=Devices::Inspect();return result;
    }
}
#endif
