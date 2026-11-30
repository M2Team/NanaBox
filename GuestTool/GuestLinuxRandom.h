// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifndef _WIN32
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <fcntl.h>
#include <unistd.h>
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <stdexcept>
#include <string>

namespace NanaBox::GuestLinux::Random
{
    struct System
    {
        static ssize_t Get(void* data,std::size_t bytes){return ::getrandom(data,bytes,0);}
        static int Open(){return ::open("/dev/urandom",O_RDONLY|O_CLOEXEC|O_NOFOLLOW);}
        static bool Verify(int file)
        {
            struct stat value{};int code;do{code=::fstat(file,&value);}while(code<0&&errno==EINTR);
            return !code&&!value.st_uid&&S_ISCHR(value.st_mode)&&
                ::major(value.st_rdev)==1&&::minor(value.st_rdev)==9;
        }
        static ssize_t Read(int file,void* data,std::size_t bytes){return ::read(file,data,bytes);}
        static void Close(int file){(void)::close(file);}
    };
    [[noreturn]]inline void Fail(char const* message)
    {throw std::runtime_error(std::string(message)+": "+std::strerror(errno));}
    // The production entry always uses kernel System calls. This template lets
    // an isolated fixture supply ENOSYS/EINTR/short-read outcomes without
    // touching devices or exposing a configurable random provider in the tool.
    template<class Calls>void FillUsing(void* output,std::size_t bytes)
    {
        if(bytes&&!output)throw std::invalid_argument("A random output buffer is required");
        auto data=static_cast<unsigned char*>(output);std::size_t offset=0;
        while(offset<bytes)
        {
            auto request=(std::min)(bytes-offset,std::size_t(256));auto count=Calls::Get(data+offset,request);
            if(count<0&&errno==EINTR)continue;
            if(count<0&&errno==ENOSYS)break;
            if(count<0)Fail("Kernel random generation failed");
            if(!count||static_cast<std::size_t>(count)>request)throw std::runtime_error("Invalid kernel random read length");
            offset+=static_cast<std::size_t>(count);
        }
        if(offset==bytes)return;
        struct File
        {
            int Value=-1;~File(){if(Value>=0)Calls::Close(Value);}
        } file;
        do{file.Value=Calls::Open();}while(file.Value<0&&errno==EINTR);
        if(file.Value<0)Fail("The legacy kernel random device is unavailable");
        if(!Calls::Verify(file.Value))throw std::runtime_error("The legacy random source is not the root-owned kernel urandom device");
        while(offset<bytes)
        {
            auto request=(std::min)(bytes-offset,std::size_t(256));auto count=Calls::Read(file.Value,data+offset,request);
            if(count<0&&errno==EINTR)continue;
            if(count<0)Fail("Legacy kernel random read failed");
            if(!count||static_cast<std::size_t>(count)>request)throw std::runtime_error("Invalid legacy random read length");
            offset+=static_cast<std::size_t>(count);
        }
    }
    inline void Fill(void* output,std::size_t bytes){FillUsing<System>(output,bytes);}
}
#endif
