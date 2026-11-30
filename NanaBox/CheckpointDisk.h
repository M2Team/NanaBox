#pragma once

#include <winrt/base.h>
#include <cstdint>
#include <functional>
#include <string>

namespace NanaBox
{
    struct CheckpointDiskInformation
    {
        // A VHDX child can inherit its parent's logical disk identifier.
        // BackingIdentity identifies the distinct host file instead.
        winrt::guid Identifier;
        std::string BackingIdentity;
        std::uint64_t VirtualSize = 0;
        std::uint64_t PhysicalSize = 0;
        std::uint32_t StorageType = 0;
        std::uint32_t SectorSize = 0;
    };

    CheckpointDiskInformation QueryCheckpointDisk(std::wstring const& Path);

    // The coordinator must hold VM ownership and confirm the VM is stopped.
    // This creates a new child only; it never changes or deletes the parent.
    CheckpointDiskInformation CreateCheckpointDiskChild(
        std::wstring const& ParentPath, std::wstring const& NewChildPath,
        bool ProtectedArtifact = false);

    enum class CheckpointDiskMergeResult { Complete, WaitingForSpace };

    // Only for a detached, exclusively owned chain whose parent is no longer
    // referenced by a retained checkpoint or another branch. The coordinator
    // journals that proof and repairs descendant locators before removing files.
    // This function never deletes a file, including after a failed merge.
    CheckpointDiskMergeResult MergeDetachedCheckpointChildIntoParent(
        std::wstring const& ChildPath, std::wstring const& ParentPath,
        CheckpointDiskInformation const& ExpectedChild,
        CheckpointDiskInformation const& ExpectedParent,
        std::function<void(std::uint64_t, std::uint64_t)> const& Progress = {});
}
