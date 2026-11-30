// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifndef _WIN32
#include <nlohmann/json.hpp>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <fcntl.h>
#include <unistd.h>
#include <array>
#include <cerrno>
#include <filesystem>
#include <string>

namespace NanaBox::GuestLinux::GpuLibraries
{
    inline nlohmann::json Observe(char const* path,bool executable)
    {
        using Json=nlohmann::json;struct stat link{},file{};bool present=::lstat(path,&link)==0;
        Json result={{"Path",path},{"Exposed",present},{"ExecutableTool",executable},{"Executed",false},{"DynamicallyLoaded",false},{"AbiCompatibilityVerified",false}};
        if(!present)return result;
        result["SymbolicLink"]=S_ISLNK(link.st_mode);
        std::error_code error;auto resolved=std::filesystem::canonical(path,error);
        if(error){result["MetadataError"]=error.value();return result;}
        bool protectedParents=true;auto parent=resolved.parent_path();
        for(;;)
        {
            struct stat directory{};
            if(::lstat(parent.c_str(),&directory)||!S_ISDIR(directory.st_mode)||directory.st_uid||(directory.st_mode&0022)){protectedParents=false;break;}
            if(parent==parent.root_path())break;
            parent=parent.parent_path();
        }
        result["RootProtectedAncestors"]=protectedParents;
        struct stat expected{};bool regular=::lstat(resolved.c_str(),&expected)==0&&S_ISREG(expected.st_mode);
        result["RegularFile"]=regular;
        if(!protectedParents||!regular||expected.st_uid||(expected.st_mode&0022))return result;
        // Read only the ELF identification bytes. Never dlopen a discovered
        // library: constructors and vendor utilities can access live devices.
        int descriptor=::open(resolved.c_str(),O_RDONLY|O_CLOEXEC|O_NONBLOCK|O_NOFOLLOW);
        if(descriptor<0){result["ReadError"]=errno;return result;}
        struct Close{int Value;~Close(){::close(Value);}}close{descriptor};
        if(::fstat(descriptor,&file)){result["ReadError"]=errno;return result;}
        result["RegularFile"]=S_ISREG(file.st_mode);result["RootOwned"]=file.st_uid==0;result["OtherUsersCanWrite"]=(file.st_mode&0022)!=0;
        result["ExecutablePermission"]=(file.st_mode&0111)!=0;result["Size"]=file.st_size;
        if(!S_ISREG(file.st_mode)||file.st_dev!=expected.st_dev||file.st_ino!=expected.st_ino)return result;
        std::array<unsigned char,20> bytes{};std::size_t used=0;
        while(used<bytes.size())
        {
            auto count=::pread(descriptor,bytes.data()+used,bytes.size()-used,static_cast<off_t>(used));
            if(count<0&&errno==EINTR)continue;
            if(count<0){result["ReadError"]=errno;return result;}
            if(!count)break;
            used+=static_cast<std::size_t>(count);
        }
        bool elf=used==bytes.size()&&bytes[0]==0x7f&&bytes[1]=='E'&&bytes[2]=='L'&&bytes[3]=='F';result["ElfIdentified"]=elf;
        if(elf)
        {
            auto machine=bytes[5]==1?static_cast<unsigned>(bytes[18])|(static_cast<unsigned>(bytes[19])<<8):
                (static_cast<unsigned>(bytes[18])<<8)|static_cast<unsigned>(bytes[19]);
            result["ElfClass"]=bytes[4];result["ElfByteOrder"]=bytes[5];result["ElfMachine"]=machine;
            utsname kernel{};bool identified=::uname(&kernel)==0;std::string arch=identified?kernel.machine:"";
            result["MachineMatchesGuest"]=bytes[4]==2&&bytes[5]==1&&((arch=="x86_64"&&machine==62)||(arch=="aarch64"&&machine==183));
        }
        struct stat after{};result["StableObservation"]=::fstat(descriptor,&after)==0&&file.st_dev==after.st_dev&&file.st_ino==after.st_ino&&
            file.st_size==after.st_size&&file.st_mtim.tv_sec==after.st_mtim.tv_sec&&file.st_mtim.tv_nsec==after.st_mtim.tv_nsec&&
            file.st_ctim.tv_sec==after.st_ctim.tv_sec&&file.st_ctim.tv_nsec==after.st_ctim.tv_nsec;
        return result;
    }
    inline nlohmann::json Inspect()
    {
        using Json=nlohmann::json;Json result={{"Version",1},{"ReadOnly",true},{"Libraries",Json::array()},{"Tools",Json::array()},
            {"SearchScope","Fixed standard guest locations; no environment search paths"},{"GpuWorkloadTested",false},{"VendorDriverCompatibilityVerified",false},
            {"RequiredKernelInterface","dxgkrnl and /dev/dxg for the DirectX GPU-PV path; DRM is a separate interface"}};
        for(auto const* directory:{"/usr/lib/wsl/lib","/usr/lib","/usr/lib64","/usr/lib/x86_64-linux-gnu","/usr/lib/aarch64-linux-gnu","/usr/local/lib"})
            for(auto const* name:{"libdxcore.so","libd3d12.so","libd3d12core.so","libcuda.so.1","libnvidia-ml.so.1","libOpenCL.so.1","libvulkan.so.1"})
            {
                auto path=std::string(directory)+"/"+name;auto observation=Observe(path.c_str(),false);
                if(observation.value("Exposed",false))result["Libraries"].push_back(std::move(observation));
            }
        for(auto path:{"/usr/lib/wsl/lib/nvidia-smi","/usr/bin/nvidia-smi","/usr/bin/vulkaninfo","/usr/bin/clinfo","/usr/bin/glxinfo","/usr/bin/rocminfo"})
        {auto observation=Observe(path,true);if(observation.value("Exposed",false))result["Tools"].push_back(std::move(observation));}
        result["LibraryCandidatesFound"]=result["Libraries"].size();result["ToolCandidatesFound"]=result["Tools"].size();
        return result;
    }
}
#endif
