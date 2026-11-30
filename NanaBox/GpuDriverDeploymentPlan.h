// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "../GuestTool/GpuDeploymentManifest.h"
#include "../GuestTool/WddmMapping.h"
#include <filesystem>
#include <winrt/base.h>

namespace NanaBox::GpuDeployment
{
struct SourceRoot
{
    std::filesystem::path Path;
    std::string Package, Role, Destination;
    bool Recursive = false, ElfOnly = false;
};
struct DriverPlan
{
    Manifest Package;
    std::vector<SourceRoot> Roots;
    nlohmann::json Observations = nlohmann::json::object();
};
inline DriverPlan PlanDriverExport(nlohmann::json const &inventory, std::string const &target,
                                   std::string const &architecture, std::filesystem::path const &windows,
                                   std::string const &packageId)
{
    if ((target != "Windows" && target != "Linux") || (architecture != "amd64" && architecture != "arm64") ||
        !windows.is_absolute() || packageId.size() != 32 ||
        packageId.find_first_not_of("0123456789abcdef") != packageId.npos)
        throw winrt::hresult_invalid_argument();
    DriverPlan result;
    result.Package.Target = target;
    result.Package.Architecture = architecture;
    result.Package.Id = packageId;
    if (!inventory.is_object() || inventory.dump().size() > 8 * 1024 * 1024)
        throw winrt::hresult_invalid_argument();
    auto const &packages = inventory.at("Packages");
    auto const &errors = inventory.at("Errors");
    if (!packages.is_array() || packages.empty() || packages.size() > 64 || !errors.is_array() || !errors.empty())
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA),
                                   L"Refresh a complete selected GPU driver inventory before exporting it.");
    std::set<std::string> selected;
    for (auto const &item : packages)
    {
        auto name = item.get<std::string>();
        if (!Component(name) || !Wddm::SafeComponent(winrt::to_hstring(name).c_str()) ||
            !selected.emplace(Fold(name)).second)
            throw winrt::hresult_invalid_argument();
        auto destination = target == "Linux" ? "linux/drivers/" + name : "windows/packages/" + name;
        result.Roots.push_back(
            {windows / L"System32" / L"DriverStore" / L"FileRepository" / winrt::to_hstring(name).c_str(), name,
             target == "Linux" ? "LinuxDriver" : "WindowsDriver", destination, true, target == "Linux"});
    }
    std::set<std::string> recorded;
    for (auto const &driver : inventory.at("DriverVersions"))
    {
        auto name = driver.at("Package").get<std::string>();
        if (!selected.count(Fold(name)))
            throw winrt::hresult_invalid_argument();
        if (recorded.emplace(Fold(name)).second)
            result.Package.Drivers.push_back({{"Package", name},
                                              {"Version", driver.value("Version", std::string())},
                                              {"Date", driver.value("Date", std::string())}});
    }
    if (recorded.empty())
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA),
                                   L"The selected GPU has no installed version metadata.");
    auto unversioned = nlohmann::json::array();
    for (auto const &package : packages)
    {
        auto name = package.get<std::string>();
        if (recorded.count(Fold(name)))
            continue;
        result.Package.Drivers.push_back({{"Package", name}, {"Version", ""}, {"Date", ""}});
        unversioned.push_back(name);
    }
    if (target == "Linux")
    {
        result.Roots.push_back(
            {windows / L"System32" / L"lxss" / L"lib", "", "LinuxLibrary", "linux/lib", false, true});
        result.Observations = {
            {"KernelDriverProvided", false},
            {"RequiresGuestDxgkrnl", true},
            {"GuestAbiCompatibilityVerified", false},
            {"Registration",
             "Owned guest library/tool environment; kernel modules and vendor installers are not executed"}};
    }
    else
    {
        auto const &extras = inventory.at("ExtraShares");
        if (!extras.is_array() || extras.size() > 64)
            throw winrt::hresult_invalid_argument();
        // Supplemental paths come from fixed Windows-relative WDDM rules.
        // Never trust the inventory's absolute Path as a copy authority.
        for (auto const &extra : extras)
        {
            auto directory = extra.at("Directory").get<std::string>();
            auto wide = std::wstring(winrt::to_hstring(directory).c_str());
            if (!Wddm::SafeSystemDirectory(wide))
                throw winrt::hresult_invalid_argument();
            auto files = extra.at("AllowedFiles");
            if (!files.is_array() || files.size() > 4096)
                throw winrt::hresult_invalid_argument();
            for (auto const &file : files)
            {
                auto name = file.get<std::string>();
                if (!Component(name) || !Wddm::SafeComponent(winrt::to_hstring(name).c_str()))
                    throw winrt::hresult_invalid_argument();
                std::string relative = directory;
                for (auto &ch : relative)
                    if (ch == '\\')
                        ch = '/';
                result.Roots.push_back({windows / wide / winrt::to_hstring(name).c_str(), "", "WindowsMapping",
                                        "windows/extras/" + relative + "/" + name, false, false});
            }
        }
        result.Observations = {{"KernelDriverInstallationPerformed", false},
                               {"GuestDriverActivationVerified", false},
                               {"Registration", "Existing WDDM CopyToVm mapping rules remain authoritative"}};
    }
    result.Observations["AssociatedPackagesWithoutVersionMetadata"] = unversioned;
    return result;
}
} // namespace NanaBox::GpuDeployment
