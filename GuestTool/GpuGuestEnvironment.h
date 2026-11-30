// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GpuDeploymentManifest.h"

namespace NanaBox::GpuDeployment
{
inline bool LinuxEnvironmentPath(std::string const &value)
{
    if (!Relative(value))
        return false;
    for (unsigned char ch : value)
        if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
              std::string("/._+-@").find(static_cast<char>(ch)) != std::string::npos))
            return false;
    return true;
}
struct LinuxEnvironment
{
    std::string PackageRoot, LoaderConfiguration, ShellProfile, LaunchEnvironment;
    std::vector<std::string> LibraryDirectories;
    bool HasTools = false;
};
inline LinuxEnvironment PlanLinuxEnvironment(Manifest const &package)
{
    auto validated = Manifest::Parse(package.Describe());
    if (validated.Target != "Linux")
        throw std::runtime_error("Use a Linux GPU user-mode package in this guest");
    LinuxEnvironment result;
    result.PackageRoot = "/var/lib/nanabox-gpu/packages/" + validated.Id;
    std::set<std::string> directories;
    bool dxcore = false, d3d12 = false;
    for (auto const &file : validated.Files)
    {
        if (!LinuxEnvironmentPath(file.Name))
            throw std::runtime_error("A GPU environment path contains unsupported characters");
        if (file.Role == "LinuxTool")
        {
            auto name = file.Name.substr(10);
            if (name != "nvidia-smi" && name != "xpu-smi")
                throw std::runtime_error("The GPU package contains an unrecognized diagnostic tool");
            result.HasTools = true;
        }
        else
        {
            auto separator = file.Name.find_last_of('/');
            directories.emplace(result.PackageRoot + "/" + file.Name.substr(0, separator));
            dxcore = dxcore || file.Name == "linux/lib/libdxcore.so";
            d3d12 = d3d12 || file.Name == "linux/lib/libd3d12.so";
        }
    }
    if (!dxcore || !d3d12 || directories.size() > 512)
        throw std::runtime_error("The DirectX GPU-PV user-mode package is incomplete or exceeds its directory bound");
    // Prefer the matching common GPU-PV ABI library set over per-adapter
    // auxiliary directories. No choice is based on an adapter display name.
    auto common = result.PackageRoot + "/linux/lib";
    result.LibraryDirectories.push_back(common);
    directories.erase(common);
    result.LibraryDirectories.insert(result.LibraryDirectories.end(), directories.begin(), directories.end());
    std::string joined;
    result.LoaderConfiguration = "# Managed by NanaBox GPU Deployment v1\n";
    for (auto const &directory : result.LibraryDirectories)
    {
        if (!joined.empty())
            joined += ':';
        joined += directory;
        result.LoaderConfiguration += directory + '\n';
    }
    result.ShellProfile = "# Managed by NanaBox GPU Deployment v1\n";
    result.ShellProfile += "export LD_LIBRARY_PATH='" + joined + "'${LD_LIBRARY_PATH:+:\"$LD_LIBRARY_PATH\"}\n";
    result.ShellProfile += "export LIBRARY_PATH='" + joined + "'${LIBRARY_PATH:+:\"$LIBRARY_PATH\"}\n";
    if (result.HasTools)
        result.ShellProfile += "export PATH='" + result.PackageRoot + "/linux/bin'${PATH:+:\"$PATH\"}\n";
    // Fixed NAME=value text for platform-managed services. Consumers parse
    // data rather than source it as shell or receive arbitrary commands.
    result.LaunchEnvironment = "LD_LIBRARY_PATH=" + joined + "\nLIBRARY_PATH=" + joined + "\n";
    if (result.HasTools)
        result.LaunchEnvironment += "GPU_TOOL_DIRECTORY=" + result.PackageRoot + "/linux/bin\n";
    return result;
}
} // namespace NanaBox::GpuDeployment
