// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifndef _WIN32
#include "GuestLinuxInstallationOptions.h"
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>

namespace NanaBox::GuestLinux
{
    struct InstallationProfile : InstallationOptions
    {
        InstallationProfile()=default;
        explicit InstallationProfile(InstallationOptions value):InstallationOptions(std::move(value)){}
        static InstallationProfile ReadProtected(std::string const& path)
        {
            if(::geteuid()!=0||path.empty()||path.size()>4096||path.front()!='/'||path.find('\0')!=path.npos)throw std::runtime_error("Read installation profiles as root from a protected absolute path.");
            struct Descriptor
            {
                int Value=-1;explicit Descriptor(int value):Value(value){}~Descriptor(){if(Value>=0)::close(Value);}
                Descriptor(Descriptor const&)=delete;Descriptor& operator=(Descriptor const&)=delete;
            };
            Descriptor directory(::open("/",O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC));if(directory.Value<0)throw std::runtime_error("The root directory could not be pinned.");
            std::vector<int> parents;
            struct Parents{std::vector<int>& Values;~Parents(){for(auto value:Values)::close(value);}} cleanup{parents};
            auto trusted=[](int fd,bool file)
            {
                struct stat info{};if(::fstat(fd,&info)||info.st_uid!=0||(info.st_mode&0022)||
                    (file?(!S_ISREG(info.st_mode)||info.st_nlink!=1):!S_ISDIR(info.st_mode)))throw std::runtime_error("Installation profiles and ancestors must be unlinked, root-owned and protected from other writers.");
                return info;
            };
            (void)trusted(directory.Value,false);int current=directory.Value;std::size_t offset=1;
            for(;;)
            {
                auto separator=path.find('/',offset);auto leaf=path.substr(offset,separator==path.npos?path.npos:separator-offset);
                if(leaf.empty()||leaf=="."||leaf==".."||leaf.size()>255||parents.size()>128)throw std::runtime_error("Invalid installation profile path component.");
                if(separator==path.npos)
                {
                    Descriptor file(::openat(current,leaf.c_str(),O_RDONLY|O_NOFOLLOW|O_CLOEXEC));if(file.Value<0)throw std::runtime_error("The installation profile could not be opened without following links.");
                    auto before=trusted(file.Value,true);if(before.st_size<0||before.st_size>65536)throw std::runtime_error("Installation profile size exceeds its bound.");std::string text;char buffer[4096];
                    for(;;)
                    {
                        auto count=::read(file.Value,buffer,sizeof(buffer));if(count<0&&errno==EINTR)continue;if(count<0)throw std::runtime_error("Installation profile read failed.");if(!count)break;
                        if(text.size()+static_cast<std::size_t>(count)>65536)throw std::runtime_error("Installation profile size exceeds its bound.");
                        text.append(buffer,static_cast<std::size_t>(count));
                    }
                    auto after=trusted(file.Value,true);
                    if(before.st_dev!=after.st_dev||before.st_ino!=after.st_ino||before.st_size!=after.st_size||before.st_mtim.tv_sec!=after.st_mtim.tv_sec||
                        before.st_mtim.tv_nsec!=after.st_mtim.tv_nsec||before.st_ctim.tv_sec!=after.st_ctim.tv_sec||before.st_ctim.tv_nsec!=after.st_ctim.tv_nsec)
                        throw std::runtime_error("The installation profile changed during validation.");
                    return InstallationProfile(InstallationOptions::Parse(nlohmann::json::parse(text)));
                }
                auto next=::openat(current,leaf.c_str(),O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);if(next<0)throw std::runtime_error("Installation profile ancestors cannot traverse links.");
                parents.push_back(next);(void)trusted(next,false);current=next;offset=separator+1;
            }
        }
    };
}
#endif
