// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifndef _WIN32
#include <nlohmann/json.hpp>
#include <sys/stat.h>
#include <unistd.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <array>

namespace NanaBox::GuestLinux::Devices
{
    inline std::string Read(std::filesystem::path const& path,std::size_t limit=256)
    {
        std::ifstream input(path,std::ios::binary);std::string result;char ch=0;
        while(result.size()<limit&&input.get(ch))result+=ch;
        while(!result.empty()&&(result.back()=='\n'||result.back()=='\r'||result.back()==' '))result.pop_back();
        return result;
    }
    inline bool Exists(std::filesystem::path const& path)
    {std::error_code error;return std::filesystem::exists(path,error);}
    inline std::string LinkName(std::filesystem::path const& path)
    {
        std::error_code error;auto target=std::filesystem::read_symlink(path,error);if(error)return {};
        auto result=target.filename().string();if(result.size()>256)return {};return result;
    }
    inline nlohmann::json Device(std::filesystem::path const& path)
    {
        struct stat info{};bool present=::lstat(path.c_str(),&info)==0;
        return {{"Exposed",present},{"CharacterDevice",present&&S_ISCHR(info.st_mode)},
            {"ReadableByService",present&&::access(path.c_str(),R_OK)==0},{"WritableByService",present&&::access(path.c_str(),W_OK)==0},{"Opened",false}};
    }
    inline bool Numbered(std::string const& name,char const* prefix)
    {
        auto length=std::char_traits<char>::length(prefix);if(name.compare(0,length,prefix)||name.size()==length)return false;
        for(std::size_t index=length;index<name.size();++index)if(name[index]<'0'||name[index]>'9')return false;
        return true;
    }
    inline nlohmann::json Inspect()
    {
        namespace fs=std::filesystem;using Json=nlohmann::json;
        Json result={{"Version",1},{"ReadOnly",true},{"GpuWorkloadTested",false},{"KernelDriverCompatibilityVerified",false},
            {"DeviceNodesOpened",false},{"IoctlsExecuted",false},{"ModuleLoadsAttempted",false},{"DisplayPciDevices",Json::array()},
            {"DrmNodes",Json::array()},{"ObservationComplete",true}};
        for(auto const& name:{"hv_vmbus","hv_sock","hv_utils","hv_netvsc","hv_storvsc","hv_balloon","dxgkrnl"})
            result["HyperVModules"][name]={{"ModuleDirectoryExposed",Exists(fs::path("/sys/module")/name)},
                {"VmbusDriverDirectoryExposed",Exists(fs::path("/sys/bus/vmbus/drivers")/name)}};
        result["DxgDevice"]=Device("/dev/dxg");
        std::error_code error;fs::directory_iterator pci("/sys/bus/pci/devices",error),end;std::size_t count=0;
        if(error&&error!=std::errc::no_such_file_or_directory)result["ObservationComplete"]=false;
        for(;!error&&pci!=end;pci.increment(error))
        {
            if(++count>4096){result["ObservationComplete"]=false;break;}auto code=Read(pci->path()/"class");
            if(code.size()<4||(code.compare(0,4,"0x03")&&code.compare(0,4,"0X03")))continue;
            if(result["DisplayPciDevices"].size()>=64){result["ObservationComplete"]=false;break;}
            auto address=pci->path().filename().string();if(address.size()>64){result["ObservationComplete"]=false;continue;}
            auto driver=LinkName(pci->path()/"driver");auto module=LinkName(pci->path()/"driver"/"module");
            result["DisplayPciDevices"].push_back({{"PciAddress",address},{"Class",code},{"Vendor",Read(pci->path()/"vendor")},
                {"Device",Read(pci->path()/"device")},{"Driver",driver},{"DriverModule",module},{"DriverBound",!driver.empty()}});
        }
        if(error)result["ObservationComplete"]=false;
        error.clear();fs::directory_iterator drm("/sys/class/drm",error);count=0;
        if(error&&error!=std::errc::no_such_file_or_directory)result["ObservationComplete"]=false;
        for(;!error&&drm!=end;drm.increment(error))
        {
            if(++count>4096){result["ObservationComplete"]=false;break;}auto name=drm->path().filename().string();
            if(!Numbered(name,"card")&&!Numbered(name,"renderD"))continue;
            if(result["DrmNodes"].size()>=128){result["ObservationComplete"]=false;break;}
            auto node=Device(fs::path("/dev/dri")/name);node["Name"]=name;node["RenderNode"]=Numbered(name,"renderD");
            node["Driver"]=LinkName(drm->path()/"device"/"driver");result["DrmNodes"].push_back(std::move(node));
        }
        if(error)result["ObservationComplete"]=false;
        return result;
    }
}
#endif
