// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifndef _WIN32
#include "GuestLinuxGpuPackage.h"
#include <algorithm>

namespace NanaBox::GpuDeployment
{
class LinuxPackageMaintenance
{
    using Store = LinuxPackageStore;
    using Fd = Store::Fd;
    using Json = nlohmann::json;
    Fd Root, Packages, Lock;
    static bool Id(std::string const &value)
    {
        return value.size() == 32 && value.find_first_not_of("0123456789abcdef") == value.npos;
    }
    static std::string Digest(std::string const &text)
    {
        unsigned char bytes[32]{};
        unsigned length = 0;
        if (::EVP_Digest(text.data(), text.size(), bytes, &length, ::EVP_sha256(), nullptr) != 1 || length != 32)
            throw std::runtime_error("Cannot identify GPU package metadata");
        std::string result;
        for (auto byte : bytes)
        {
            result += "0123456789abcdef"[byte >> 4];
            result += "0123456789abcdef"[byte & 15];
        }
        return result;
    }
    static void Shared(int lock)
    {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
        while (::flock(lock, LOCK_SH | LOCK_NB))
        {
            if (errno != EAGAIN && errno != EWOULDBLOCK)
                throw std::runtime_error("Cannot read GPU installation under its ownership lock");
            if (std::chrono::steady_clock::now() >= deadline)
                throw std::runtime_error("GPU installation maintenance is busy");
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
    }
    explicit LinuxPackageMaintenance()
    {
        if (::geteuid())
            throw std::runtime_error("GPU package maintenance requires guest root");
        Root = Store::OpenDirectory(Store::Root);
        if (Store::Read(Root.Value, "owner", 128) != Store::Owner)
            throw std::runtime_error("No matching GPU installation ownership marker");
        Lock = Store::FileAt(Root.Value, "install.lock");
        Shared(Lock.Value);
        Packages = Store::Child(Root.Value, "packages");
    }
    std::string Active() const
    {
        if (!Store::Exists(Root.Value, "active.json"))
            return {};
        auto value = Json::parse(Store::Read(Root.Value, "active.json", 4096));
        auto id = value.at("PackageId").get<std::string>();
        if (value.at("Version") != 1 || (!id.empty() && !Id(id)))
            throw std::runtime_error("Invalid active GPU package metadata");
        return id;
    }
    static Json Entry(Manifest const &manifest, std::string const &active)
    {
        std::uint64_t bytes = 0;
        for (auto const &file : manifest.Files)
            bytes += file.Size;
        Json drivers = Json::array();
        for (std::size_t index = 0; index < manifest.Drivers.size() && index < 16; ++index)
            drivers.push_back(manifest.Drivers[index]);
        return {{"PackageId", manifest.Id},
                {"TargetOs", manifest.Target},
                {"Architecture", manifest.Architecture},
                {"Drivers", drivers},
                {"DriverCount", manifest.Drivers.size()},
                {"Files", manifest.Files.size()},
                {"Bytes", bytes},
                {"Active", manifest.Id == active},
                {"ManifestRevision", Digest(manifest.Describe().dump())},
                {"FileHashesVerified", false},
                {"SafePurgeImplemented", false}};
    }
    static std::string Revision(int root)
    {
        Json value = Json::object();
        for (auto name : {"active.json", "journal.json", "control-revision"})
        {
            if (!Store::Exists(root, name))
            {
                value[name] = nullptr;
                continue;
            }
            auto file = Store::FileAt(root, name);
            auto metadata = Store::Protected(file.Value, false);
            value[name] = {{"Data", Store::Read(root, name, 4096)},
                           {"Device", metadata.st_dev},
                           {"Inode", metadata.st_ino},
                           {"ChangeSeconds", metadata.st_ctim.tv_sec},
                           {"ChangeNanoseconds", metadata.st_ctim.tv_nsec}};
        }
        return Digest(value.dump());
    }

  public:
    static bool OperationNonce(std::string const &value)
    {
        if (value.size() != 36)
            return false;
        bool nonzero = false;
        for (std::size_t index = 0; index < value.size(); ++index)
        {
            auto ch = value[index];
            if (index == 8 || index == 13 || index == 18 || index == 23)
            {
                if (ch != '-')
                    return false;
                continue;
            }
            if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f')))
                return false;
            if (ch != '0')
                nonzero = true;
        }
        return nonzero;
    }
    static Json Query(std::uint32_t offset = 0)
    {
        if (offset > 4096)
            throw std::runtime_error("GPU package page offset exceeds its bound");
        if (::geteuid())
            throw std::runtime_error("GPU package status requires guest root");
        struct stat information
        {
        };
        if (::lstat(Store::Root, &information) && errno == ENOENT)
            return {{"Version", 1},       {"Success", true},           {"ReadOnly", true},
                    {"Installed", false}, {"Packages", Json::array()}, {"Complete", true},
                    {"NextOffset", 0},    {"GpuWorkloadTested", false}};
        LinuxPackageMaintenance view;
        auto active = view.Active();
        auto list = Json::array();
        std::vector<std::string> names;
        int copied = ::openat(view.Packages.Value, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (copied < 0)
            Store::Fail("Cannot enumerate owned GPU packages");
        DIR *raw = ::fdopendir(copied);
        if (!raw)
        {
            ::close(copied);
            Store::Fail("Cannot enumerate owned GPU packages");
        }
        struct Close
        {
            DIR *Value;
            ~Close()
            {
                ::closedir(Value);
            }
        } close{raw};
        std::uint32_t incomplete = 0;
        for (;;)
        {
            errno = 0;
            auto item = ::readdir(raw);
            if (!item)
            {
                if (errno)
                    Store::Fail("GPU package enumeration is incomplete");
                break;
            }
            std::string name = item->d_name;
            if (Id(name))
            {
                if (names.size() >= 4096)
                    throw std::runtime_error("GPU package inventory exceeds its bound");
                names.push_back(name);
            }
            else if (name.rfind(".stage-", 0) == 0)
                ++incomplete;
        }
        std::sort(names.begin(), names.end());
        auto end = (std::min)(names.size(), static_cast<std::size_t>(offset) + 8);
        for (std::size_t index = offset; index < end; ++index)
        {
            try
            {
                auto directory = Store::Child(view.Packages.Value, names[index]);
                auto manifest = Store::ReadManifest(directory.Value);
                if (manifest.Id != names[index])
                    throw std::runtime_error("Installed package manifest identity changed");
                list.push_back(Entry(manifest, active));
            }
            catch (std::exception const &error)
            {
                list.push_back({{"PackageId", names[index]},
                                {"MetadataValid", false},
                                {"Error", error.what()},
                                {"FilesRetained", true}});
            }
        }
        auto pending = Store::Exists(view.Root.Value, "journal.json");
        return {{"Version", 1},
                {"Success", true},
                {"ReadOnly", true},
                {"Installed", true},
                {"ActivePackageId", active},
                {"TransactionPending", pending},
                {"ControlRevision", Revision(view.Root.Value)},
                {"Packages", list},
                {"Offset", offset},
                {"NextOffset", end},
                {"Complete", end == names.size()},
                {"IncompleteStagingDirectories", incomplete},
                {"PackageFilesDeleted", false},
                {"ProtocolReadinessVerified", false},
                {"GpuWorkloadTested", false}};
    }
    static Json Change(std::string const &action, std::string const &expectedRevision)
    {
        if ((action != "Recover" && action != "Deactivate") || expectedRevision.size() != 64 ||
            expectedRevision.find_first_not_of("0123456789abcdef") != expectedRevision.npos)
            throw std::runtime_error("Refresh GPU package maintenance before changing registration");
        Store store(false);
        if (Revision(store.Directory.Value) != expectedRevision)
            throw std::runtime_error("GPU registration changed; refresh before maintenance");
        auto result = action == "Recover" ? store.Recover() : store.Deactivate();
        result["ControlRevision"] = Revision(store.Directory.Value);
        result["PackageFilesDeleted"] = false;
        return result;
    }
    static Json VerifyActive()
    {
        LinuxPackageMaintenance view;
        auto id = view.Active();
        if (id.empty())
            throw std::runtime_error("No active GPU package is registered");
        auto directory = Store::Child(view.Packages.Value, id);
        auto manifest = Store::ReadManifest(directory.Value);
        return Verify(id, Digest(manifest.Describe().dump()), 30000);
    }
    static Json Verify(std::string const &id, std::string const &revision, unsigned budgetMilliseconds = 15000)
    {
        if (!Id(id) || revision.size() != 64 || revision.find_first_not_of("0123456789abcdef") != revision.npos ||
            !budgetMilliseconds || budgetMilliseconds > 30000)
            throw std::runtime_error("Select a package from the current GPU installation inventory");
        LinuxPackageMaintenance view;
        auto directory = Store::Child(view.Packages.Value, id);
        auto manifest = Store::ReadManifest(directory.Value);
        if (manifest.Id != id || Digest(manifest.Describe().dump()) != revision)
            throw std::runtime_error("GPU package metadata changed; refresh before verification");
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(budgetMilliseconds);
        std::uint32_t verified = 0;
        for (auto const &file : manifest.Files)
        {
            Store::Transfer(directory.Value, -1, file, false, [deadline]() {
                if (std::chrono::steady_clock::now() >= deadline)
                    throw std::runtime_error("GPU package verification exceeded its control-channel budget; no "
                                             "complete verification is claimed");
            });
            ++verified;
        }
        if (Digest(Store::ReadManifest(directory.Value).Describe().dump()) != revision)
            throw std::runtime_error("GPU package metadata changed during verification");
        return {{"Version", 1},
                {"Success", true},
                {"ReadOnly", true},
                {"PackageId", id},
                {"ManifestRevision", revision},
                {"FileHashesVerified", true},
                {"FilesVerified", verified},
                {"GuestAbiCompatibilityVerified", false},
                {"GpuWorkloadTested", false}};
    }
};
} // namespace NanaBox::GpuDeployment
#endif
