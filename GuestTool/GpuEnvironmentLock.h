// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifndef _WIN32
#include <cerrno>
#include <chrono>
#include <fcntl.h>
#include <stdexcept>
#include <sys/file.h>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

namespace NanaBox::GpuDeployment
{
class EnvironmentLock
{
    int Handle = -1;

  public:
    EnvironmentLock()
    {
        if (::geteuid())
            throw std::runtime_error("GPU environment registration requires root");
        int directory = ::open("/run", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (directory < 0)
            throw std::runtime_error("The GPU environment lock directory is unavailable");
        struct Close
        {
            int Value;
            ~Close()
            {
                ::close(Value);
            }
        } close{directory};
        struct stat parent
        {
        };
        if (::fstat(directory, &parent) || parent.st_uid || (parent.st_mode & 0022))
            throw std::runtime_error("The GPU environment lock directory is unprotected");
        Handle = ::openat(directory, "nanabox-gpu-environment.lock", O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (Handle < 0)
            throw std::runtime_error("The GPU environment lock is unavailable");
        try
        {
            struct stat value
            {
            };
            if (::fstat(Handle, &value) || !S_ISREG(value.st_mode) || value.st_uid || value.st_nlink != 1 ||
                (value.st_mode & 0077))
                throw std::runtime_error("The GPU environment lock is not private root storage");
            auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (::flock(Handle, LOCK_EX | LOCK_NB))
            {
                if (errno != EAGAIN && errno != EWOULDBLOCK)
                    throw std::runtime_error("Cannot lock GPU environment registration");
                if (std::chrono::steady_clock::now() >= deadline)
                    throw std::runtime_error("GPU environment registration is busy");
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        }
        catch (...)
        {
            ::close(Handle);
            Handle = -1;
            throw;
        }
    }
    ~EnvironmentLock()
    {
        if (Handle >= 0)
            ::close(Handle);
    }
    EnvironmentLock(EnvironmentLock const &) = delete;
    EnvironmentLock &operator=(EnvironmentLock const &) = delete;
};
} // namespace NanaBox::GpuDeployment
#endif
