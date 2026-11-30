// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifndef _WIN32
#include "GpuEnvironmentLock.h"
#include "GpuGuestEnvironment.h"
#include "GuestLinuxRandom.h"
#include <cerrno>
#include <chrono>
#include <dirent.h>
#include <fcntl.h>
#include <filesystem>
#include <functional>
#include <openssl/evp.h>
#include <sys/file.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace NanaBox::GpuDeployment
{
class LinuxPackageStore
{
    friend class LinuxPackageMaintenance;
    using Json = nlohmann::json;
    struct Fd
    {
        int Value = -1;
        Fd() = default;
        explicit Fd(int value) : Value(value)
        {
        }
        ~Fd()
        {
            if (Value >= 0)
                ::close(Value);
        }
        Fd(Fd const &) = delete;
        Fd &operator=(Fd const &) = delete;
        Fd(Fd &&other) noexcept : Value(other.Value)
        {
            other.Value = -1;
        }
        Fd &operator=(Fd &&other) noexcept
        {
            if (this != &other)
            {
                if (Value >= 0)
                    ::close(Value);
                Value = other.Value;
                other.Value = -1;
            }
            return *this;
        }
    };
    static constexpr char Root[] = "/var/lib/nanabox-gpu";
    static constexpr char Owner[] = "NanaBox.GpuDeployment.v1\n";
    static constexpr char Loader[] = "90-nanabox-gpu-package.conf";
    static constexpr char Profile[] = "nanabox-gpu-package.sh";
    Fd Directory, Packages, Lock;
    [[noreturn]] static void Fail(char const *message)
    {
        throw std::runtime_error(std::string(message) + " (errno=" + std::to_string(errno) + ")");
    }
    static struct stat Protected(int file, bool directory)
    {
        struct stat value
        {
        };
        if (::fstat(file, &value) || value.st_uid || (value.st_mode & 0022) ||
            (directory ? !S_ISDIR(value.st_mode) : (!S_ISREG(value.st_mode) || value.st_nlink != 1)))
            throw std::runtime_error(
                "GPU package storage must be root-owned, regular and protected from other writers");
        return value;
    }
    static Fd OpenDirectory(std::string path, bool create = false)
    {
        namespace Fs = std::filesystem;
        if (path.empty() || path[0] != '/' || path.find('\0') != path.npos)
            throw std::runtime_error("GPU storage requires an absolute path");
        if (create)
        {
            auto parent = Fs::path(path).parent_path();
            auto pinned = OpenDirectory(parent.string());
            if (::mkdirat(pinned.Value, Fs::path(path).filename().c_str(), 0755) && errno != EEXIST)
                Fail("Cannot create GPU storage");
        }
        // Appliance layouts can use root-owned directory aliases. Resolve
        // those once; validate and retain every physical ancestor afterward.
        std::error_code error;
        auto canonical = Fs::canonical(path, error);
        if (error)
            throw std::runtime_error("GPU storage directory is unavailable");
        Fd current(::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
        if (current.Value < 0)
            Fail("Cannot open GPU storage root");
        (void)Protected(current.Value, true);
        for (auto const &component : canonical.relative_path())
        {
            Fd next(::openat(current.Value, component.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
            if (next.Value < 0)
                Fail("Cannot pin GPU storage directory");
            (void)Protected(next.Value, true);
            current = std::move(next);
        }
        return current;
    }
    static Fd Child(int parent, std::string const &name, bool create = false)
    {
        if (!Component(name))
            throw std::runtime_error("Invalid GPU storage component");
        if (create && ::mkdirat(parent, name.c_str(), 0755) && errno != EEXIST)
            Fail("Cannot create GPU package directory");
        Fd result(::openat(parent, name.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW));
        if (result.Value < 0)
            Fail("Cannot pin GPU package directory");
        (void)Protected(result.Value, true);
        return result;
    }
    static Fd FileAt(int parent, std::string const &name)
    {
        if (!Component(name))
            throw std::runtime_error("Invalid GPU storage filename");
        Fd result(::openat(parent, name.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK));
        if (result.Value < 0)
            Fail("Cannot open GPU metadata");
        (void)Protected(result.Value, false);
        return result;
    }
    static std::string Read(int parent, std::string const &name, std::size_t maximum = 16 * 1024 * 1024)
    {
        auto file = FileAt(parent, name);
        auto before = Protected(file.Value, false);
        if (before.st_size < 0 || static_cast<std::uint64_t>(before.st_size) > maximum)
            throw std::runtime_error("GPU metadata exceeds its bound");
        std::string text;
        char bytes[4096];
        for (;;)
        {
            auto count = ::read(file.Value, bytes, sizeof(bytes));
            if (count < 0 && errno == EINTR)
                continue;
            if (count < 0)
                Fail("Cannot read GPU metadata");
            if (!count)
                break;
            if (text.size() + static_cast<std::size_t>(count) > maximum)
                throw std::runtime_error("GPU metadata exceeds its bound");
            text.append(bytes, static_cast<std::size_t>(count));
        }
        auto after = Protected(file.Value, false);
        if (!Same(before, after))
            throw std::runtime_error("GPU metadata changed during observation");
        return text;
    }
    static bool Exists(int parent, char const *name)
    {
        struct stat value
        {
        };
        if (::fstatat(parent, name, &value, AT_SYMLINK_NOFOLLOW) == 0)
            return true;
        if (errno == ENOENT)
            return false;
        Fail("Cannot inspect GPU metadata");
    }
    static bool Same(struct stat const &before, struct stat const &after)
    {
        return before.st_dev == after.st_dev && before.st_ino == after.st_ino && before.st_size == after.st_size &&
               before.st_mtim.tv_sec == after.st_mtim.tv_sec && before.st_mtim.tv_nsec == after.st_mtim.tv_nsec &&
               before.st_ctim.tv_sec == after.st_ctim.tv_sec && before.st_ctim.tv_nsec == after.st_ctim.tv_nsec;
    }
    static std::string Nonce()
    {
        unsigned char bytes[16]{};
        GuestLinux::Random::Fill(bytes, sizeof(bytes));
        std::string result;
        for (auto byte : bytes)
        {
            result += "0123456789abcdef"[byte >> 4];
            result += "0123456789abcdef"[byte & 15];
        }
        return result;
    }
    static void WriteBytes(int file, char const *data, std::size_t count)
    {
        std::size_t offset = 0;
        while (offset < count)
        {
            auto written = ::write(file, data + offset, count - offset);
            if (written < 0 && errno == EINTR)
                continue;
            if (written <= 0)
                Fail("Cannot write GPU package data");
            offset += static_cast<std::size_t>(written);
        }
    }
    static void Atomic(int directory, std::string const &name, std::string const &text, mode_t mode = 0644)
    {
        auto temporary = ".gpu-stage-" + Nonce();
        Fd file(::openat(directory, temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, mode));
        if (file.Value < 0)
            Fail("Cannot stage GPU metadata");
        WriteBytes(file.Value, text.data(), text.size());
        if (::fsync(file.Value) || ::renameat(directory, temporary.c_str(), directory, name.c_str()) ||
            ::fsync(directory))
            Fail("Cannot publish GPU metadata");
    }
    static Fd RelativeParent(int root, std::string const &relative, bool create)
    {
        if (!Relative(relative))
            throw std::runtime_error("Invalid GPU package path");
        Fd directory(::fcntl(root, F_DUPFD_CLOEXEC, 3));
        if (directory.Value < 0)
            Fail("Cannot pin GPU package root");
        std::size_t start = 0;
        for (;;)
        {
            auto separator = relative.find('/', start);
            if (separator == relative.npos)
                return directory;
            directory = Child(directory.Value, relative.substr(start, separator - start), create);
            start = separator + 1;
        }
    }
    static void Transfer(int sourceRoot, int destinationRoot, File const &expected, bool write,
                         std::function<void()> checkBudget = {})
    {
        auto sourceParent = RelativeParent(sourceRoot, expected.Name, false);
        auto name = expected.Name.substr(expected.Name.find_last_of('/') + 1);
        auto source = FileAt(sourceParent.Value, name);
        auto before = Protected(source.Value, false);
        if (before.st_size < 0 || static_cast<std::uint64_t>(before.st_size) != expected.Size)
            throw std::runtime_error("GPU package file size changed");
        unsigned char header[20]{};
        auto headerSize = ::pread(source.Value, header, sizeof(header), 0);
        if (headerSize != static_cast<ssize_t>(sizeof(header)) || header[0] != 0x7f || header[1] != 'E' ||
            header[2] != 'L' || header[3] != 'F' || header[4] != 2 || header[5] != 1)
            throw std::runtime_error("Linux GPU packages may install only matching ELF files");
        utsname kernel{};
        if (::uname(&kernel))
            Fail("Cannot identify guest architecture");
        auto machine = static_cast<unsigned>(header[18]) | (static_cast<unsigned>(header[19]) << 8);
        if ((std::string(kernel.machine) == "x86_64"    ? machine != 62
             : std::string(kernel.machine) == "aarch64" ? machine != 183
                                                        : true))
            throw std::runtime_error("A GPU package ELF file has the wrong guest architecture");
        Fd destinationParent, destination;
        if (write)
        {
            destinationParent = RelativeParent(destinationRoot, expected.Name, true);
            destination =
                Fd(::openat(destinationParent.Value, name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW,
                            expected.Role == "LinuxTool" ? 0755 : 0644));
            if (destination.Value < 0)
                Fail("Cannot create owned GPU file");
        }
        EVP_MD_CTX *raw = ::EVP_MD_CTX_new();
        if (!raw)
            throw std::runtime_error("Cannot allocate GPU digest context");
        struct Digest
        {
            EVP_MD_CTX *Value;
            ~Digest()
            {
                ::EVP_MD_CTX_free(Value);
            }
        } digest{raw};
        if (::EVP_DigestInit_ex(raw, ::EVP_sha256(), nullptr) != 1)
            throw std::runtime_error("Cannot initialize GPU digest");
        std::vector<char> buffer(1024 * 1024);
        std::uint64_t total = 0;
        for (;;)
        {
            if (checkBudget)
                checkBudget();
            auto count = ::read(source.Value, buffer.data(), buffer.size());
            if (count < 0 && errno == EINTR)
                continue;
            if (count < 0)
                Fail("Cannot read GPU file");
            if (!count)
                break;
            if (static_cast<std::uint64_t>(count) > expected.Size - total)
                throw std::runtime_error("GPU file grew during verification");
            if (::EVP_DigestUpdate(raw, buffer.data(), static_cast<std::size_t>(count)) != 1)
                throw std::runtime_error("Cannot hash GPU data");
            if (write)
                WriteBytes(destination.Value, buffer.data(), static_cast<std::size_t>(count));
            total += static_cast<std::uint64_t>(count);
        }
        unsigned char bytes[32]{};
        unsigned length = 0;
        if (::EVP_DigestFinal_ex(raw, bytes, &length) != 1 || length != 32)
            throw std::runtime_error("Cannot finish GPU digest");
        std::string actual;
        for (auto byte : bytes)
        {
            actual += "0123456789abcdef"[byte >> 4];
            actual += "0123456789abcdef"[byte & 15];
        }
        if (total != expected.Size || actual != expected.Sha256 || !Same(before, Protected(source.Value, false)))
            throw std::runtime_error("GPU package data failed its exact digest/identity check");
        if (write && (::fsync(destination.Value) || ::fsync(destinationParent.Value)))
            Fail("Cannot flush GPU package file");
    }
    static Manifest ReadManifest(int root)
    {
        return Manifest::Parse(Json::parse(Read(root, "gpu-package.json")));
    }
    static void GuestArchitecture(Manifest const &manifest)
    {
        utsname kernel{};
        if (::uname(&kernel))
            Fail("Cannot identify guest package architecture");
        std::string machine = kernel.machine;
        auto architecture = machine == "x86_64" ? "amd64" : machine == "aarch64" ? "arm64" : "unsupported";
        if (manifest.Architecture != architecture)
            throw std::runtime_error("The GPU package target differs from the current guest architecture");
    }
    std::string Active()
    {
        if (!Exists(Directory.Value, "active.json"))
            return {};
        auto value = Json::parse(Read(Directory.Value, "active.json", 4096));
        auto id = value.at("PackageId").get<std::string>();
        if (value.at("Version") != 1 ||
            (!id.empty() && (id.size() != 32 || id.find_first_not_of("0123456789abcdef") != id.npos)))
            throw std::runtime_error("The active GPU package identity is invalid");
        return id;
    }
    LinuxEnvironment Environment(std::string const &id)
    {
        auto directory = Child(Packages.Value, id);
        auto manifest = ReadManifest(directory.Value);
        if (manifest.Id != id)
            throw std::runtime_error("The installed GPU manifest identity changed");
        return PlanLinuxEnvironment(manifest);
    }
    static std::string Optional(int directory, char const *name)
    {
        return Exists(directory, name) ? Read(directory, name, 256 * 1024) : std::string();
    }
    static void RefreshLoader()
    {
        auto directory = OpenDirectory("/opt/nanabox-gns");
        auto executable = FileAt(directory.Value, "nanabox-plan9");
        auto metadata = Protected(executable.Value, false);
        if (!(metadata.st_mode & 0111))
            throw std::runtime_error("The protected guest loader-cache helper is not executable");
        auto child = ::fork();
        if (child < 0)
            Fail("Cannot invoke guest loader-cache helper");
        if (!child)
        {
            char image[] = "nanabox-plan9", action[] = "refresh-gpu-loader",
                 path[] = "PATH=/usr/sbin:/usr/bin:/sbin:/bin", locale[] = "LANG=C";
            char *arguments[] = {image, action, nullptr};
            char *environment[] = {path, locale, nullptr};
            ::fexecve(executable.Value, arguments, environment);
            ::_exit(127);
        }
        int status = 0;
        pid_t result;
        do
        {
            result = ::waitpid(child, &status, 0);
        } while (result < 0 && errno == EINTR);
        if (result != child || !WIFEXITED(status) || WEXITSTATUS(status))
            throw std::runtime_error("GPU environment files are registered but loader-cache refresh failed; retain and "
                                     "recover the transaction");
    }
    static void ActivationPreflight()
    {
        auto loader = OpenDirectory("/etc/ld.so.conf.d"), profile = OpenDirectory("/etc/profile.d");
        if (Exists(loader.Value, "90-nanabox-gpu.conf") || Exists(profile.Value, "nanabox-gpu.sh"))
            throw std::runtime_error(
                "Disable live Plan 9 GPU library registration before activating an offline package");
        struct stat dxg
        {
        };
        if (::lstat("/dev/dxg", &dxg) || !S_ISCHR(dxg.st_mode))
            throw std::runtime_error("A compatible guest dxgkrnl and /dev/dxg are required before activation; use "
                                     "stage mode without activation on unsupported guests");
        auto tools = OpenDirectory("/opt/nanabox-gns");
        auto cache = FileAt(tools.Value, "nanabox-plan9");
        if (!(Protected(cache.Value, false).st_mode & 0111))
            throw std::runtime_error("Install the protected NanaBox guest tools before activating GPU libraries");
    }
    void PublishEnvironment(std::string const &oldId, std::string const &newId)
    {
        EnvironmentLock registration;
        auto loader = OpenDirectory("/etc/ld.so.conf.d"), profile = OpenDirectory("/etc/profile.d");
        auto old = oldId.empty() ? LinuxEnvironment{} : Environment(oldId);
        auto next = newId.empty() ? LinuxEnvironment{} : Environment(newId);
        auto write = [&](int directory, char const *name, std::string const &prior, std::string const &wanted) {
            auto current = Optional(directory, name);
            if (current != prior && current != wanted)
                throw std::runtime_error("A GPU environment file changed; preserve it and recover explicitly");
            if (current == wanted)
                return;
            if (wanted.empty())
            {
                if (Exists(directory, name) && ::unlinkat(directory, name, 0))
                    Fail("Cannot retire owned GPU environment");
                if (::fsync(directory))
                    Fail("Cannot flush GPU environment retirement");
            }
            else
                Atomic(directory, name, wanted);
        };
        if (!newId.empty())
        {
            ActivationPreflight();
        }
        // Check both files before writing either. The durable journal also
        // accepts exact old/new contents after a partial publication.
        auto currentLoader = Optional(loader.Value, Loader), currentProfile = Optional(profile.Value, Profile);
        if (oldId.empty() && ((Exists(loader.Value, Loader) && currentLoader != next.LoaderConfiguration) ||
                              (Exists(profile.Value, Profile) && currentProfile != next.ShellProfile)))
            throw std::runtime_error("An unowned GPU environment file occupies the registration name");
        if ((currentLoader != old.LoaderConfiguration && currentLoader != next.LoaderConfiguration) ||
            (currentProfile != old.ShellProfile && currentProfile != next.ShellProfile))
            throw std::runtime_error("GPU environment ownership/content changed");
        write(loader.Value, Loader, old.LoaderConfiguration, next.LoaderConfiguration);
        write(profile.Value, Profile, old.ShellProfile, next.ShellProfile);
        Atomic(Directory.Value, "environment", next.LaunchEnvironment);
        Atomic(Directory.Value, "active.json", Json{{"Version", 1}, {"PackageId", newId}}.dump() + "\n");
        Atomic(Directory.Value, "control-revision", Nonce() + "\n", 0600);
    }

  public:
    explicit LinuxPackageStore(bool create = true)
    {
        if (::geteuid())
            throw std::runtime_error("GPU package management requires guest root");
        Directory = OpenDirectory(Root, create);
        if (!Exists(Directory.Value, "owner"))
        {
            if (!create)
                throw std::runtime_error("No owned GPU installation is registered");
            auto copied = ::fcntl(Directory.Value, F_DUPFD_CLOEXEC, 3);
            if (copied < 0)
                Fail("Cannot inspect GPU installation ownership");
            DIR *raw = ::fdopendir(copied);
            if (!raw)
            {
                ::close(copied);
                Fail("Cannot enumerate GPU installation ownership");
            }
            struct Stream
            {
                DIR *Value;
                ~Stream()
                {
                    ::closedir(Value);
                }
            } stream{raw};
            while (auto entry = ::readdir(raw))
                if (std::string(entry->d_name) != "." && std::string(entry->d_name) != "..")
                    throw std::runtime_error("Refusing to adopt a populated unowned GPU installation");
            Atomic(Directory.Value, "owner", Owner);
        }
        if (Read(Directory.Value, "owner", 128) != Owner)
            throw std::runtime_error("A foreign installation owns this GPU directory");
        Lock = Fd(::openat(Directory.Value, "install.lock", O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600));
        if (Lock.Value < 0)
            Fail("Cannot open GPU install lock");
        (void)Protected(Lock.Value, false);
        auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (::flock(Lock.Value, LOCK_EX | LOCK_NB))
        {
            if (errno != EWOULDBLOCK && errno != EAGAIN)
                Fail("Cannot lock GPU installation");
            if (std::chrono::steady_clock::now() >= deadline)
                throw std::runtime_error("Another GPU package operation remains active");
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }
        Packages = Child(Directory.Value, "packages", create);
    }
    static Json Inspect(std::string const &sourcePath)
    {
        auto source = OpenDirectory(sourcePath);
        auto manifest = ReadManifest(source.Value);
        GuestArchitecture(manifest);
        auto environment = PlanLinuxEnvironment(manifest);
        for (auto const &file : manifest.Files)
            Transfer(source.Value, -1, file, false);
        return {{"Version", 1},
                {"Success", true},
                {"ReadOnly", true},
                {"Manifest", manifest.Describe()},
                {"Environment", environment.LaunchEnvironment},
                {"GpuWorkloadTested", false},
                {"GuestAbiCompatibilityVerified", false},
                {"KernelDriverInstalled", false}};
    }
    Json Stage(std::string const &sourcePath, bool activate)
    {
        if (Exists(Directory.Value, "journal.json"))
            throw std::runtime_error("Recover the pending GPU transaction before installing another package");
        if (activate)
            ActivationPreflight();
        auto source = OpenDirectory(sourcePath);
        auto manifest = ReadManifest(source.Value);
        GuestArchitecture(manifest);
        (void)PlanLinuxEnvironment(manifest);
        std::uint64_t bytes = 0;
        for (auto const &file : manifest.Files)
            bytes += file.Size;
        struct statvfs space
        {
        };
        if (::fstatvfs(Packages.Value, &space))
            Fail("Cannot inspect GPU package free space");
        bool present = Exists(Packages.Value, manifest.Id.c_str());
        if (!space.f_frsize || space.f_bavail > UINT64_MAX / space.f_frsize ||
            space.f_bavail * space.f_frsize < (present ? 0 : bytes) + 64ull * 1024 * 1024)
            throw std::runtime_error("WaitingForSpace: retain the current GPU package and free space before retrying");
        if (present)
        {
            auto existing = Child(Packages.Value, manifest.Id);
            if (ReadManifest(existing.Value).Describe() != manifest.Describe())
                throw std::runtime_error("An installed GPU package identity has conflicting contents");
            for (auto const &file : manifest.Files)
                Transfer(existing.Value, -1, file, false);
        }
        else
        {
            auto temporary = ".stage-" + Nonce();
            auto staged = Child(Packages.Value, temporary, true);
            for (auto const &file : manifest.Files)
                Transfer(source.Value, staged.Value, file, true);
            Atomic(staged.Value, "gpu-package.json", manifest.Describe().dump(2) + "\n");
            if (::fsync(staged.Value) ||
                ::renameat(Packages.Value, temporary.c_str(), Packages.Value, manifest.Id.c_str()) ||
                ::fsync(Packages.Value))
                Fail("Cannot publish verified GPU files");
        }
        if (activate)
        {
            auto prior = Active();
            Atomic(Directory.Value, "journal.json",
                   Json{{"Version", 1}, {"OldId", prior}, {"NewId", manifest.Id}, {"Phase", "Prepared"}}.dump() + "\n");
            PublishEnvironment(prior, manifest.Id);
            RefreshLoader();
            if (::unlinkat(Directory.Value, "journal.json", 0) || ::fsync(Directory.Value))
                Fail("Cannot commit GPU activation journal");
        }
        return {{"Version", 1},
                {"Success", true},
                {"PackageId", manifest.Id},
                {"FilesVerified", manifest.Files.size()},
                {"Staged", true},
                {"EnvironmentRegistered", activate},
                {"NewProcessesRequired", activate},
                {"LoaderCacheRefreshed", activate},
                {"GpuWorkloadTested", false},
                {"KernelDriverInstalled", false}};
    }
    Json Recover()
    {
        if (!Exists(Directory.Value, "journal.json"))
            return {{"Success", true}, {"Pending", false}};
        auto journal = Json::parse(Read(Directory.Value, "journal.json", 4096));
        auto old = journal.at("OldId").get<std::string>(), next = journal.at("NewId").get<std::string>();
        for (auto const &id : {old, next})
            if (!id.empty() && (id.size() != 32 || id.find_first_not_of("0123456789abcdef") != id.npos))
                throw std::runtime_error("Invalid retained GPU transaction identity");
        if (journal.at("Version") != 1 || journal.at("Phase") != "Prepared")
            throw std::runtime_error("Unsupported GPU transaction phase");
        auto active = Active();
        if (active != old && active != next)
            throw std::runtime_error("GPU activation diverged from its retained journal");
        if (!next.empty())
        {
            auto package = Child(Packages.Value, next);
            auto manifest = ReadManifest(package.Value);
            if (manifest.Id != next)
                throw std::runtime_error("Retained GPU package identity changed");
            for (auto const &file : manifest.Files)
                Transfer(package.Value, -1, file, false);
        }
        PublishEnvironment(old, next);
        RefreshLoader();
        if (::unlinkat(Directory.Value, "journal.json", 0) || ::fsync(Directory.Value))
            Fail("Cannot finish GPU recovery");
        return {{"Success", true}, {"Recovered", true}, {"ActivePackageId", next}, {"LoaderCacheRefreshed", true}};
    }
    Json Deactivate()
    {
        if (Exists(Directory.Value, "journal.json"))
            throw std::runtime_error("Recover the retained GPU transaction before deactivation");
        auto old = Active();
        if (old.empty())
            return {{"Success", true}, {"Active", false}};
        Atomic(Directory.Value, "journal.json",
               Json{{"Version", 1}, {"OldId", old}, {"NewId", ""}, {"Phase", "Prepared"}}.dump() + "\n");
        PublishEnvironment(old, "");
        RefreshLoader();
        if (::unlinkat(Directory.Value, "journal.json", 0) || ::fsync(Directory.Value))
            Fail("Cannot commit GPU deactivation");
        return {
            {"Success", true},
            {"Active", false},
            {"FilesRetained", true},
            {"Reason", "Existing processes can retain mapped libraries; deactivation does not delete package files"},
            {"LoaderCacheRefreshed", true}};
    }
};
} // namespace NanaBox::GpuDeployment
#endif
