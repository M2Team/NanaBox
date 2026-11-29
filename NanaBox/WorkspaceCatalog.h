#pragma once

#include "WorkspaceHistory.h"
#include <filesystem>
#include <system_error>

namespace NanaBox::WorkspaceCatalog
{
    inline constexpr wchar_t FolderValue[] = L"Folders";

    inline std::wstring NormalizeFolder(std::wstring const& Path)
    {
        if (Path.empty()) throw winrt::hresult_invalid_argument(L"A workspace directory is required.");
        auto Folder = std::filesystem::path(::GetAbsolutePath(Path)).lexically_normal();
        while (Folder != Folder.root_path() && Folder.filename().empty()) Folder = Folder.parent_path();
        return Folder.wstring();
    }

    inline std::vector<std::wstring> Read(std::wstring const& Key = WorkspaceHistory::DefaultKey)
    {
        return WorkspaceHistory::Read(Key, FolderValue);
    }

    inline void Add(std::wstring const& Path, std::wstring const& Key = WorkspaceHistory::DefaultKey)
    {
        auto Folder = NormalizeFolder(Path);
        auto Attributes = ::GetFileAttributesW(Folder.c_str());
        if (Attributes == INVALID_FILE_ATTRIBUTES) winrt::throw_last_error();
        if (!(Attributes & FILE_ATTRIBUTE_DIRECTORY))
            throw winrt::hresult_invalid_argument(L"A workspace must refer to a directory.");
        WorkspaceHistory::Modify(Key, [&](auto& Folders)
        {
            std::erase_if(Folders, [&](auto const& Entry) { return WorkspaceHistory::SamePath(Entry, Folder); });
            Folders.insert(Folders.begin(), Folder);
        }, FolderValue);
    }

    inline void Remove(std::wstring const& Path, std::wstring const& Key = WorkspaceHistory::DefaultKey)
    {
        WorkspaceHistory::Modify(Key, [&](auto& Folders)
        {
            std::erase_if(Folders, [&](auto const& Entry) { return WorkspaceHistory::SamePath(Entry, Path); });
        }, FolderValue);
    }

    struct Discovery
    {
        std::vector<std::wstring> Paths;
        bool Unavailable = false, Incomplete = false;
    };

    // Discovery reads configuration names only. It never follows junctions,
    // opens virtual disks, writes guest files or starts virtual machines.
    inline Discovery Discover(std::wstring const& Folder, std::size_t MaximumFiles = 500,
        std::size_t MaximumEntries = 10000)
    {
        Discovery Result;
        std::error_code Error;
        auto Attributes = ::GetFileAttributesW(Folder.c_str());
        if (Attributes == INVALID_FILE_ATTRIBUTES || !(Attributes & FILE_ATTRIBUTE_DIRECTORY))
        {
            Result.Unavailable = true;
            return Result;
        }
        std::vector<std::filesystem::path> Pending{std::filesystem::path(Folder)};
        std::size_t Visited = 0;
        while (!Pending.empty())
        {
            auto Directory = std::move(Pending.back());
            Pending.pop_back();
            std::filesystem::directory_iterator Iterator(Directory, Error), End;
            if (Error)
            {
                Result.Incomplete = true;
                if (WorkspaceHistory::SamePath(Directory.wstring(), Folder)) Result.Unavailable = true;
                Error.clear();
                continue;
            }
            while (Iterator != End)
            {
                if (++Visited > MaximumEntries) { Result.Incomplete = true; Pending.clear(); break; }
                auto Path = Iterator->path();
                auto EntryAttributes = ::GetFileAttributesW(Path.c_str());
                if (EntryAttributes == INVALID_FILE_ATTRIBUTES) Result.Incomplete = true;
                else if (!(EntryAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                {
                    if (EntryAttributes & FILE_ATTRIBUTE_DIRECTORY) Pending.push_back(Path);
                    else if (::CompareStringOrdinal(Path.extension().c_str(), -1, L".7b", -1, TRUE) == CSTR_EQUAL)
                    {
                        if (Result.Paths.size() >= MaximumFiles)
                        {
                            Result.Incomplete = true;
                            Pending.clear();
                            break;
                        }
                        Result.Paths.push_back(Path.wstring());
                    }
                }
                Iterator.increment(Error);
                if (Error) { Result.Incomplete = true; Error.clear(); break; }
            }
        }
        std::sort(Result.Paths.begin(), Result.Paths.end(), [](auto const& Left, auto const& Right)
        {
            return ::CompareStringOrdinal(Left.c_str(), -1, Right.c_str(), -1, TRUE) == CSTR_LESS_THAN;
        });
        return Result;
    }
}
