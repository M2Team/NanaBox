// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifdef _WIN32
#include <Mile.Json.h>
#else
#include <nlohmann/json.hpp>
#endif
#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace NanaBox::GpuDeployment
{
inline bool Component(std::string const &value)
{
    if (value.empty() || value.size() > 255 || value == "." || value == ".." || value.back() == '.' ||
        value.back() == ' ')
        return false;
    for (unsigned char ch : value)
        if (ch < 32 || ch == 127 || std::string("\\/:*?\"<>|;").find(static_cast<char>(ch)) != std::string::npos)
            return false;
    std::string stem = value.substr(0, value.find('.'));
    for (auto &ch : stem)
        if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch + 'a' - 'A');
    if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul" || stem == "conin$" || stem == "conout$")
        return false;
    if (stem.size() == 4 && (stem.compare(0, 3, "com") == 0 || stem.compare(0, 3, "lpt") == 0) && stem[3] >= '0' &&
        stem[3] <= '9')
        return false;
    return true;
}
inline bool Relative(std::string const &value)
{
    if (value.empty() || value.size() > 2048)
        return false;
    std::size_t start = 0;
    for (;;)
    {
        auto separator = value.find('/', start);
        if (!Component(value.substr(start, separator == value.npos ? value.npos : separator - start)))
            return false;
        if (separator == value.npos)
            return true;
        start = separator + 1;
    }
}
inline std::string Fold(std::string value)
{
    for (auto &ch : value)
        if (ch >= 'A' && ch <= 'Z')
            ch = static_cast<char>(ch + 'a' - 'A');
    return value;
}
inline std::uint64_t Unsigned(nlohmann::json const &value, std::uint64_t maximum)
{
    if (!value.is_number_integer() || (!value.is_number_unsigned() && value.get<std::int64_t>() < 0) ||
        value.get<std::uint64_t>() > maximum)
        throw std::runtime_error("Invalid GPU package size");
    return value.get<std::uint64_t>();
}
struct File
{
    std::string Name, Role, Sha256;
    std::uint64_t Size = 0;
    static File Parse(nlohmann::json const &value, std::string const &target)
    {
        if (!value.is_object())
            throw std::runtime_error("Invalid GPU package file");
        for (auto const &[key, item] : value.items())
            if (key != "Name" && key != "Role" && key != "SHA256" && key != "Size")
                throw std::runtime_error("Unknown GPU package file field");
        File result{value.at("Name").get<std::string>(), value.at("Role").get<std::string>(),
                    value.at("SHA256").get<std::string>(), Unsigned(value.at("Size"), 2ull * 1024 * 1024 * 1024)};
        if (!Relative(result.Name) || result.Sha256.size() != 64 ||
            result.Sha256.find_first_not_of("0123456789abcdef") != std::string::npos)
            throw std::runtime_error("Invalid GPU file path or digest");
        bool library = target == "Linux" && result.Role == "LinuxLibrary" && result.Name.rfind("linux/lib/", 0) == 0 &&
                       Component(result.Name.substr(10));
        bool tool = target == "Linux" && result.Role == "LinuxTool" && result.Name.rfind("linux/bin/", 0) == 0 &&
                    Component(result.Name.substr(10));
        bool driver = target == "Linux" && result.Role == "LinuxDriver" && result.Name.rfind("linux/drivers/", 0) == 0;
        bool windows = target == "Windows" && (result.Role == "WindowsDriver" || result.Role == "WindowsMapping") &&
                       result.Name.rfind("windows/", 0) == 0;
        if (!library && !tool && !driver && !windows)
            throw std::runtime_error("GPU package role does not match its target and location");
        return result;
    }
    nlohmann::json Describe() const
    {
        return {{"Name", Name}, {"Role", Role}, {"SHA256", Sha256}, {"Size", Size}};
    }
};
struct Manifest
{
    std::string Target, Architecture, Id;
    std::vector<File> Files;
    nlohmann::json Drivers = nlohmann::json::array();
    static Manifest Parse(nlohmann::json const &value)
    {
        if (!value.is_object() || value.dump().size() > 16 * 1024 * 1024 || !value.at("Version").is_number_integer() ||
            value.at("Version") != 1)
            throw std::runtime_error("Unsupported GPU deployment manifest");
        for (auto const &[key, item] : value.items())
            if (key != "Version" && key != "TargetOs" && key != "Architecture" && key != "PackageId" &&
                key != "Files" && key != "Drivers")
                throw std::runtime_error("Unknown GPU manifest field");
        Manifest result;
        result.Target = value.at("TargetOs").get<std::string>();
        result.Architecture = value.at("Architecture").get<std::string>();
        result.Id = value.at("PackageId").get<std::string>();
        if ((result.Target != "Linux" && result.Target != "Windows") ||
            (result.Architecture != "amd64" && result.Architecture != "arm64") || result.Id.size() != 32 ||
            result.Id.find_first_not_of("0123456789abcdef") != std::string::npos)
            throw std::runtime_error("Invalid GPU package target, architecture or identity");
        auto const &files = value.at("Files");
        if (!files.is_array() || files.empty() || files.size() > 32768)
            throw std::runtime_error("GPU file inventory exceeds its bound");
        std::set<std::string> names;
        std::uint64_t total = 0;
        for (auto const &item : files)
        {
            auto file = File::Parse(item, result.Target);
            if (!names.emplace(Fold(file.Name)).second)
                throw std::runtime_error("GPU package names collide across filesystem case rules");
            total += file.Size;
            if (total > 16ull * 1024 * 1024 * 1024)
                throw std::runtime_error("GPU package exceeds 16 GiB");
            result.Files.emplace_back(std::move(file));
        }
        result.Drivers = value.at("Drivers");
        if (!result.Drivers.is_array() || result.Drivers.size() > 64)
            throw std::runtime_error("GPU driver inventory exceeds its bound");
        std::set<std::string> packages;
        for (auto const &driver : result.Drivers)
        {
            if (!driver.is_object())
                throw std::runtime_error("Invalid GPU driver metadata");
            for (auto const &[key, item] : driver.items())
                if (key != "Package" && key != "Version" && key != "Date")
                    throw std::runtime_error("Unknown GPU driver metadata field");
            auto package = driver.at("Package").get<std::string>();
            if (!Component(package) || !packages.emplace(Fold(package)).second)
                throw std::runtime_error("GPU driver package is invalid or duplicated");
            for (auto field : {"Version", "Date"})
            {
                auto text = driver.value(field, std::string());
                if (text.size() > 128 || text.find('\0') != text.npos)
                    throw std::runtime_error("GPU driver metadata exceeds its bound");
            }
        }
        // The package intentionally has no source root, device interface,
        // VM identity, credentials, or arbitrary install command fields.
        return result;
    }
    nlohmann::json Describe() const
    {
        auto files = nlohmann::json::array();
        for (auto const &item : Files)
            files.push_back(item.Describe());
        return {{"Version", 1},    {"TargetOs", Target}, {"Architecture", Architecture},
                {"PackageId", Id}, {"Files", files},     {"Drivers", Drivers}};
    }
};
} // namespace NanaBox::GpuDeployment
