#include "pch.h"
#include "CheckpointDisk.h"
#include "CheckpointArtifactFile.h"
#include "Utils.h"
#include <Mile.Helpers.h>
#include <virtdisk.h>
#include <vector>
#include <cstddef>
#pragma comment(lib, "virtdisk.lib")

namespace
{
    struct BackingFile
    {
        winrt::file_handle Handle;
        std::string Identity;
        explicit BackingFile(std::wstring const& Path) : Handle(::CreateFileW(Path.c_str(),
            FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT, nullptr))
        {
            if (!Handle) winrt::throw_last_error();
            BY_HANDLE_FILE_INFORMATION Attributes{};
            winrt::check_bool(::GetFileInformationByHandle(Handle.get(), &Attributes));
            if (Attributes.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT))
                throw winrt::hresult_access_denied(L"Checkpoint disks must be regular backing files.");
            FILE_ID_INFO Id{};
            winrt::check_bool(::GetFileInformationByHandleEx(Handle.get(), FileIdInfo, &Id, sizeof(Id)));
            Identity = std::to_string(Id.VolumeSerialNumber) + ":";
            constexpr char Hex[] = "0123456789abcdef";
            for (auto Byte : Id.FileId.Identifier) { Identity += Hex[Byte >> 4]; Identity += Hex[Byte & 15]; }
        }
    };

    std::wstring ResolvedParent(HANDLE Disk)
    {
        ULONG Size = sizeof(GET_VIRTUAL_DISK_INFO) + 1024;
        std::vector<std::uint64_t> Buffer;
        for (unsigned Attempt = 0; Attempt < 3; ++Attempt)
        {
            if (Size > 65536 || Size < sizeof(GET_VIRTUAL_DISK_INFO))
                throw winrt::hresult_invalid_argument(L"Invalid virtual disk parent metadata.");
            Buffer.assign((Size + 7) / 8, 0);
            auto Info = reinterpret_cast<GET_VIRTUAL_DISK_INFO*>(Buffer.data());
            Info->Version = GET_VIRTUAL_DISK_INFO_PARENT_LOCATION;
            auto Capacity = static_cast<ULONG>(Buffer.size() * 8);
            Size = Capacity;
            auto Error = ::GetVirtualDiskInformation(Disk, &Size, Info, nullptr);
            if (Error == ERROR_INSUFFICIENT_BUFFER) continue;
            winrt::check_hresult(HRESULT_FROM_WIN32(Error));
            if (!Info->ParentLocation.ParentResolved)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND), L"The checkpoint parent cannot be resolved.");
            auto Offset = reinterpret_cast<unsigned char*>(Info->ParentLocation.ParentLocationBuffer) -
                reinterpret_cast<unsigned char*>(Info);
            if (Offset >= Capacity) throw winrt::hresult_invalid_argument();
            auto Count = (Capacity - Offset) / sizeof(wchar_t);
            auto Length = ::wcsnlen_s(Info->ParentLocation.ParentLocationBuffer, Count);
            if (!Length || Length >= Count) throw winrt::hresult_invalid_argument(L"Invalid virtual disk parent path.");
            return std::wstring(Info->ParentLocation.ParentLocationBuffer, Length);
        }
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_RETRY));
    }

    winrt::handle OpenInformation(std::wstring const& Path)
    {
        VIRTUAL_STORAGE_TYPE Type{};
        Type.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_UNKNOWN;
        Type.VendorId = VIRTUAL_STORAGE_TYPE_VENDOR_UNKNOWN;
        OPEN_VIRTUAL_DISK_PARAMETERS Parameters{};
        Parameters.Version = OPEN_VIRTUAL_DISK_VERSION_1;
        Parameters.Version1.RWDepth = 0;
        HANDLE Raw = nullptr;
        auto Error = ::OpenVirtualDisk(&Type, Path.c_str(), VIRTUAL_DISK_ACCESS_GET_INFO,
            OPEN_VIRTUAL_DISK_FLAG_NONE, &Parameters, &Raw);
        winrt::check_hresult(HRESULT_FROM_WIN32(Error));
        return winrt::handle(Raw);
    }

    GET_VIRTUAL_DISK_INFO Information(HANDLE Disk, GET_VIRTUAL_DISK_INFO_VERSION Version)
    {
        GET_VIRTUAL_DISK_INFO Result{};
        Result.Version = Version;
        ULONG Size = sizeof(Result);
        winrt::check_hresult(HRESULT_FROM_WIN32(::GetVirtualDiskInformation(Disk, &Size, &Result, nullptr)));
        return Result;
    }

    NanaBox::CheckpointDiskInformation ReadInformation(HANDLE Disk)
    {
        auto Type = Information(Disk, GET_VIRTUAL_DISK_INFO_VIRTUAL_STORAGE_TYPE).VirtualStorageType;
        if (Type.DeviceId != VIRTUAL_STORAGE_TYPE_DEVICE_VHD && Type.DeviceId != VIRTUAL_STORAGE_TYPE_DEVICE_VHDX)
            throw winrt::hresult_invalid_argument(L"Checkpoints require VHD or VHDX virtual disks.");
        auto Size = Information(Disk, GET_VIRTUAL_DISK_INFO_SIZE).Size;
        return {Information(Disk, GET_VIRTUAL_DISK_INFO_IDENTIFIER).Identifier, {},
            Size.VirtualSize, Size.PhysicalSize, Type.DeviceId, Size.SectorSize};
    }
}

NanaBox::CheckpointDiskInformation NanaBox::QueryCheckpointDisk(std::wstring const& Path)
{
    auto AbsolutePath = ::GetAbsolutePath(Path);
    BackingFile Backing(AbsolutePath);
    auto Disk = OpenInformation(AbsolutePath);
    auto Result = ReadInformation(Disk.get());
    Result.BackingIdentity = Backing.Identity;
    return Result;
}

NanaBox::CheckpointDiskInformation NanaBox::CreateCheckpointDiskChild(
    std::wstring const& ParentPath, std::wstring const& NewChildPath,bool ProtectedArtifact)
{
    auto Parent = ::GetAbsolutePath(ParentPath);
    auto Child = ::GetAbsolutePath(NewChildPath);
    if (::_wcsicmp(Parent.c_str(), Child.c_str()) == 0)
        throw winrt::hresult_invalid_argument(L"A checkpoint child must be a new virtual disk.");
    BackingFile ParentBacking(Parent);
    auto Before = QueryCheckpointDisk(Parent);
    VIRTUAL_STORAGE_TYPE Type{};
    Type.DeviceId = Before.StorageType;
    Type.VendorId = VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT;
    CREATE_VIRTUAL_DISK_PARAMETERS Parameters{};
    Parameters.Version = CREATE_VIRTUAL_DISK_VERSION_2;
    Parameters.Version2.ParentPath = Parent.c_str();
    Parameters.Version2.ParentVirtualStorageType = Type;
    Parameters.Version2.SectorSizeInBytes = Before.SectorSize;
    HANDLE Raw = nullptr;
    CheckpointArtifacts::CreationSecurity Security;
    auto Error = ::CreateVirtualDisk(&Type, Child.c_str(), VIRTUAL_DISK_ACCESS_NONE,
        ProtectedArtifact?Security.Descriptor:nullptr, CREATE_VIRTUAL_DISK_FLAG_NONE, 0, &Parameters, nullptr, &Raw);
    winrt::check_hresult(HRESULT_FROM_WIN32(Error));
    winrt::handle Created(Raw);
    bool Verified = false;
    auto Cleanup = Mile::ScopeExitTaskHandler([&]()
    {
        Created.close();
        if (!Verified && !ProtectedArtifact) ::DeleteFileW(Child.c_str());
    });
    BackingFile ChildBacking(Child);
    auto After = ReadInformation(Created.get());
    After.BackingIdentity = ChildBacking.Identity;
    auto ParentId = Information(Created.get(), GET_VIRTUAL_DISK_INFO_PARENT_IDENTIFIER).ParentIdentifier;
    if (winrt::guid(ParentId) != Before.Identifier || After.BackingIdentity == Before.BackingIdentity ||
        After.StorageType != Before.StorageType || After.VirtualSize != Before.VirtualSize ||
        After.SectorSize != Before.SectorSize || BackingFile(ResolvedParent(Created.get())).Identity != Before.BackingIdentity)
        throw winrt::hresult_error(E_FAIL, L"The checkpoint differencing disk identity could not be verified.");
    Verified = true;
    return After;
}

NanaBox::CheckpointDiskMergeResult NanaBox::MergeDetachedCheckpointChildIntoParent(
    std::wstring const& ChildPath, std::wstring const& ParentPath,
    CheckpointDiskInformation const& ExpectedChild,
    CheckpointDiskInformation const& ExpectedParent,
    std::function<void(std::uint64_t, std::uint64_t)> const& Progress)
{
    auto ChildAbsolute = ::GetAbsolutePath(ChildPath);
    auto ParentAbsolute = ::GetAbsolutePath(ParentPath);
    BackingFile ChildBacking(ChildAbsolute), ParentBacking(ParentAbsolute);
    auto Parent = QueryCheckpointDisk(ParentAbsolute);
    if (ExpectedChild.BackingIdentity.empty() || ExpectedParent.BackingIdentity.empty() ||
        ChildBacking.Identity != ExpectedChild.BackingIdentity || ParentBacking.Identity != ExpectedParent.BackingIdentity ||
        ChildBacking.Identity == ParentBacking.Identity || Parent.Identifier != ExpectedParent.Identifier ||
        Parent.VirtualSize != ExpectedParent.VirtualSize || Parent.StorageType != ExpectedParent.StorageType ||
        Parent.SectorSize != ExpectedParent.SectorSize)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH), L"The checkpoint backing files changed before merging.");
    VIRTUAL_STORAGE_TYPE Type{};
    Type.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_UNKNOWN;
    Type.VendorId = VIRTUAL_STORAGE_TYPE_VENDOR_UNKNOWN;
    OPEN_VIRTUAL_DISK_PARAMETERS Open{};
    Open.Version = OPEN_VIRTUAL_DISK_VERSION_1;
    Open.Version1.RWDepth = 2;
    HANDLE Raw = nullptr;
    winrt::check_hresult(HRESULT_FROM_WIN32(::OpenVirtualDisk(&Type,
        ChildAbsolute.c_str(),
        static_cast<VIRTUAL_DISK_ACCESS_MASK>(VIRTUAL_DISK_ACCESS_METAOPS | VIRTUAL_DISK_ACCESS_GET_INFO),
        OPEN_VIRTUAL_DISK_FLAG_NONE, &Open, &Raw)));
    winrt::handle Disk(Raw);
    auto Child = ReadInformation(Disk.get());
    auto ParentId = winrt::guid(Information(Disk.get(), GET_VIRTUAL_DISK_INFO_PARENT_IDENTIFIER).ParentIdentifier);
    if (Child.Identifier != ExpectedChild.Identifier || ParentId != ExpectedParent.Identifier ||
        Child.VirtualSize != ExpectedChild.VirtualSize || Child.StorageType != ExpectedChild.StorageType ||
        Child.SectorSize != ExpectedChild.SectorSize ||
        BackingFile(ResolvedParent(Disk.get())).Identity != ExpectedParent.BackingIdentity)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"The checkpoint disk chain changed before merging.");
    MERGE_VIRTUAL_DISK_PARAMETERS Parameters{};
    Parameters.Version = MERGE_VIRTUAL_DISK_VERSION_2;
    Parameters.Version2.MergeSourceDepth = 1;
    Parameters.Version2.MergeTargetDepth = 2;
    winrt::handle Event(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
    winrt::check_pointer(Event.get());
    OVERLAPPED Operation{};
    Operation.hEvent = Event.get();
    auto Error = ::MergeVirtualDisk(Disk.get(), MERGE_VIRTUAL_DISK_FLAG_NONE, &Parameters, &Operation);
    if (Error == ERROR_IO_PENDING)
    {
        // Keep OVERLAPPED and the disk alive even if an observer fails. Closing
        // a progress window must not abandon an in-flight disk mutation.
        auto Drain = Mile::ScopeExitTaskHandler([&]() { ::WaitForSingleObject(Event.get(), INFINITE); });
        for (;;)
        {
            auto Wait = ::WaitForSingleObject(Event.get(), 1000);
            if (Wait == WAIT_FAILED) winrt::throw_last_error();
            VIRTUAL_DISK_PROGRESS Status{};
            winrt::check_hresult(HRESULT_FROM_WIN32(::GetVirtualDiskOperationProgress(Disk.get(), &Operation, &Status)));
            if (Progress) try { Progress(Status.CurrentValue, Status.CompletionValue); } catch (...) {}
            if (Status.OperationStatus != ERROR_IO_PENDING)
            {
                Error = Status.OperationStatus;
                break;
            }
        }
    }
    // The child remains usable after interruption and can be merged again.
    // Preserve its journal and files until the coordinator resumes the job.
    if (Error == ERROR_DISK_FULL || Error == ERROR_HANDLE_DISK_FULL || Error == ERROR_DISK_QUOTA_EXCEEDED)
        return CheckpointDiskMergeResult::WaitingForSpace;
    winrt::check_hresult(HRESULT_FROM_WIN32(Error));
    return CheckpointDiskMergeResult::Complete;
}
