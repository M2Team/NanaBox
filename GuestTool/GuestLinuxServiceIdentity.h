// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifndef _WIN32
#include <cerrno>
#include <cstdint>
#include <fcntl.h>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace NanaBox::GuestLinux::ServiceIdentity
{
struct Descriptor
{
    int Value = -1;
    explicit Descriptor(int value) : Value(value)
    {
    }
    ~Descriptor()
    {
        if (Value >= 0)
            ::close(Value);
    }
    Descriptor(Descriptor const &) = delete;
    Descriptor &operator=(Descriptor const &) = delete;
};
inline std::string ReadAt(int directory, char const *name, std::size_t maximum)
{
    Descriptor file(::openat(directory, name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
    if (file.Value < 0)
        throw std::runtime_error("Service process metadata is unavailable");
    std::string text;
    char bytes[2048];
    for (;;)
    {
        auto count = ::read(file.Value, bytes, sizeof(bytes));
        if (count < 0 && errno == EINTR)
            continue;
        if (count < 0)
            throw std::runtime_error("Service process metadata could not be read");
        if (!count)
            break;
        if (text.size() + static_cast<std::size_t>(count) > maximum)
            throw std::runtime_error("Service process metadata exceeds its bound");
        text.append(bytes, static_cast<std::size_t>(count));
    }
    return text;
}
struct ProcessStat
{
    std::uint64_t StartTicks = 0;
    char State = '?';
};
inline ProcessStat ParseStat(std::string const &text, pid_t expected)
{
    auto first = text.find('('), last = text.rfind(')');
    if (first == text.npos || last == text.npos || first >= last || text.size() > 65536)
        throw std::runtime_error("Invalid service process metadata");
    std::istringstream identity(text.substr(0, first));
    std::uint64_t pid = 0;
    identity >> pid;
    if (!identity || pid != static_cast<std::uint64_t>(expected))
        throw std::runtime_error("The service process identity changed");
    std::istringstream fields(text.substr(last + 1));
    ProcessStat result;
    std::string field;
    for (unsigned index = 0; index <= 19; ++index)
    {
        if (!(fields >> field))
            throw std::runtime_error("Incomplete service process metadata");
        if (index == 0)
        {
            if (field.size() != 1)
                throw std::runtime_error("Invalid service process state");
            result.State = field[0];
        }
        if (index == 19)
        {
            if (field.empty() || field.size() > 20 || field.find_first_not_of("0123456789") != field.npos)
                throw std::runtime_error("Invalid service process creation time");
            result.StartTicks = std::stoull(field);
        }
    }
    if (!result.StartTicks)
        throw std::runtime_error("A nonzero service creation time is required");
    return result;
}
inline char const *Image(std::string const &role)
{
    if (role == "Core" || role == "Network")
        return "nanabox-guest-tool";
    if (role == "Filesystem")
        return "nanabox-guest-files";
    if (role == "Plan9")
        return "nanabox-plan9";
    if (role == "Supervisor")
        return "nanabox-guest-supervisor";
    throw std::runtime_error("Unknown owned guest service role");
}
inline nlohmann::json Observe(pid_t pid, std::string const &role, std::uint64_t expectedStart = 0)
{
    using Json = nlohmann::json;
    Json result = {{"ReadOnly", true},
                   {"ProcessId", pid},
                   {"Role", role},
                   {"IdentityVerified", false},
                   {"ProcessLivenessVerified", false},
                   {"ProtocolReadinessVerified", false},
                   {"SignalSent", false}};
    if (pid <= 0)
        return result;
    try
    {
        auto expectedName = Image(role);
        auto path = "/proc/" + std::to_string(pid);
        Descriptor process(::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
        if (process.Value < 0)
            throw std::runtime_error("The published guest service process is unavailable");
        struct stat directory
        {
        };
        if (::fstat(process.Value, &directory) || directory.st_uid)
            throw std::runtime_error("The published guest service is not owned by root");
        auto before = ParseStat(ReadAt(process.Value, "stat", 65536), pid);
        result["StartTicks"] = before.StartTicks;
        if (expectedStart && before.StartTicks != expectedStart)
            throw std::runtime_error("The published service PID has been reused");
        Descriptor executable(::openat(process.Value, "exe", O_PATH | O_CLOEXEC));
        if (executable.Value < 0)
            throw std::runtime_error("The guest service executable identity is unavailable");
        Descriptor systemRoot(::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
        Descriptor opt(::open("/opt", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
        for (auto descriptor : {systemRoot.Value, opt.Value})
        {
            struct stat parent
            {
            };
            if (descriptor < 0 || ::fstat(descriptor, &parent) || parent.st_uid || (parent.st_mode & 0022))
                throw std::runtime_error("The guest service installation ancestors are not protected");
        }
        Descriptor installation(::open("/opt/nanabox-gns", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
        if (installation.Value < 0)
            throw std::runtime_error("The owned guest service installation is unavailable");
        struct stat installed
        {
        };
        if (::fstat(installation.Value, &installed) || installed.st_uid || (installed.st_mode & 0022))
            throw std::runtime_error("The guest service installation is not protected");
        Descriptor expectedImage(
            ::openat(installation.Value, expectedName, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
        if (expectedImage.Value < 0)
            throw std::runtime_error("The installed guest service executable is unavailable");
        struct stat actual
        {
        }, expectedFile{};
        if (::fstat(executable.Value, &actual) || ::fstat(expectedImage.Value, &expectedFile) ||
            !S_ISREG(actual.st_mode) || !S_ISREG(expectedFile.st_mode) || expectedFile.st_uid ||
            (expectedFile.st_mode & 0022) || actual.st_dev != expectedFile.st_dev ||
            actual.st_ino != expectedFile.st_ino)
            throw std::runtime_error("The published process is not the current installed guest service image");
        auto after = ParseStat(ReadAt(process.Value, "stat", 65536), pid);
        if (after.StartTicks != before.StartTicks || after.State == 'Z' || after.State == 'X')
            throw std::runtime_error("The guest service exited or changed during observation");
        result["ExecutableDevice"] = static_cast<std::uint64_t>(actual.st_dev);
        result["ExecutableInode"] = static_cast<std::uint64_t>(actual.st_ino);
        result["IdentityVerified"] = true;
        result["ProcessLivenessVerified"] = true;
    }
    catch (std::exception const &error)
    {
        result["ObservationError"] = error.what();
    }
    return result;
}
} // namespace NanaBox::GuestLinux::ServiceIdentity
#endif
