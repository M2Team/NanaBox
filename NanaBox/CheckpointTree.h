#pragma once

#include <Mile.Json.h>
#include <algorithm>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace NanaBox
{
    // This shared tree model contains no filesystem paths. Storage ownership and
    // disk-chain changes belong to the checkpoint backend, never to tree edits.
    struct CheckpointTreeEntry
    {
        std::string Id, ParentId, Name, CreatedUtc;
        std::string Mode = "Unknown";
    };

    inline std::string NormalizeCheckpointTreeId(std::string Value)
    {
        auto Guid = Value;
        if (Guid.size() == 38 && Guid.front() == '{' && Guid.back() == '}')
            Guid = Guid.substr(1, 36);
        if (Guid.size() == 36)
        {
            bool Valid = true;
            for (std::size_t I = 0; I < Guid.size(); ++I)
            {
                auto C = Guid[I];
                if (I == 8 || I == 13 || I == 18 || I == 23) Valid &= C == '-';
                else Valid &= (C >= '0' && C <= '9') || (C >= 'a' && C <= 'f') || (C >= 'A' && C <= 'F');
            }
            if (Valid)
            {
                for (auto& C : Guid) if (C >= 'A' && C <= 'F') C += 'a' - 'A';
                return Guid;
            }
        }
        return Value;
    }

    inline std::string NormalizeCheckpointParentId(std::string const& Value)
    {
        auto Result = NormalizeCheckpointTreeId(Value);
        return Result == "00000000-0000-0000-0000-000000000000" ? std::string() : Result;
    }

    struct CheckpointTreeLayout
    {
        std::map<std::string, CheckpointTreeEntry> Entries;
        std::map<std::string, std::vector<std::string>> Children;
        std::vector<std::string> Roots;
        std::string CurrentParentId;
    };

    inline CheckpointTreeLayout BuildCheckpointTree(
        std::vector<CheckpointTreeEntry> const& Entries, std::string const& CurrentParentId = {})
    {
        if (Entries.size() > 10000) throw std::invalid_argument("The checkpoint inventory is too large");
        CheckpointTreeLayout Result;
        auto CheckText = [](std::string const& Text, std::size_t Maximum)
        {
            if (Text.size() > Maximum || Text.find('\0') != std::string::npos)
                throw std::invalid_argument("Invalid checkpoint inventory text");
        };
        for (auto Entry : Entries)
        {
            CheckText(Entry.Id, 128); CheckText(Entry.ParentId, 128);
            CheckText(Entry.Name, 4096); CheckText(Entry.CreatedUtc, 128);
            Entry.Id = NormalizeCheckpointTreeId(Entry.Id);
            Entry.ParentId = NormalizeCheckpointParentId(Entry.ParentId);
            if (Entry.Id.empty() || Entry.Id == "00000000-0000-0000-0000-000000000000" ||
                (Entry.Mode != "Standard" && Entry.Mode != "Production" && Entry.Mode != "Unknown"))
                throw std::invalid_argument("Invalid checkpoint identity or mode");
            if (!Result.Entries.emplace(Entry.Id, Entry).second)
                throw std::invalid_argument("Duplicate checkpoint identity");
        }
        Result.CurrentParentId = NormalizeCheckpointParentId(CurrentParentId);
        if (!Result.CurrentParentId.empty() && !Result.Entries.count(Result.CurrentParentId))
            throw std::invalid_argument("The current checkpoint parent is missing");
        for (auto const& [Id, Entry] : Result.Entries)
        {
            if (Entry.ParentId.empty()) Result.Roots.push_back(Id);
            else
            {
                if (Entry.ParentId == Id || !Result.Entries.count(Entry.ParentId))
                    throw std::invalid_argument("A checkpoint has an invalid or missing parent");
                Result.Children[Entry.ParentId].push_back(Id);
            }
        }
        auto Sort = [&](auto& Values)
        {
            std::sort(Values.begin(), Values.end(), [&](auto const& A, auto const& B)
            {
                auto const& Left = Result.Entries.at(A);
                auto const& Right = Result.Entries.at(B);
                return Left.CreatedUtc == Right.CreatedUtc ? A < B : Left.CreatedUtc < Right.CreatedUtc;
            });
        };
        Sort(Result.Roots);
        for (auto& [Id, Children] : Result.Children) Sort(Children);
        // Iterative traversal also validates disconnected cycles without using
        // the C++ call stack for imported or provider-supplied inventories.
        auto Queue = Result.Roots;
        std::size_t Cursor = 0;
        while (Cursor < Queue.size())
        {
            auto Found = Result.Children.find(Queue[Cursor++]);
            if (Found != Result.Children.end()) Queue.insert(Queue.end(), Found->second.begin(), Found->second.end());
        }
        if (Queue.size() != Result.Entries.size()) throw std::invalid_argument("The checkpoint inventory contains a cycle");
        return Result;
    }

    struct CheckpointRemovalPlan
    {
        std::vector<CheckpointTreeEntry> Remaining;
        std::vector<std::string> Removed;
        std::string CurrentParentId;
    };

    inline CheckpointRemovalPlan PlanCheckpointRemoval(CheckpointTreeLayout const& Tree,
        std::string const& SelectedId, bool IncludeDescendants)
    {
        auto Selected = NormalizeCheckpointTreeId(SelectedId);
        if (!Tree.Entries.count(Selected)) throw std::invalid_argument("The selected checkpoint no longer exists");
        CheckpointRemovalPlan Result;
        Result.Removed.push_back(Selected);
        if (IncludeDescendants)
            for (std::size_t I = 0; I < Result.Removed.size(); ++I)
            {
                auto Found = Tree.Children.find(Result.Removed[I]);
                if (Found != Tree.Children.end()) Result.Removed.insert(Result.Removed.end(), Found->second.begin(), Found->second.end());
            }
        std::set<std::string> Removed(Result.Removed.begin(), Result.Removed.end());
        Result.CurrentParentId = Tree.CurrentParentId;
        while (Removed.count(Result.CurrentParentId))
            Result.CurrentParentId = Tree.Entries.at(Result.CurrentParentId).ParentId;
        for (auto const& [Id, Original] : Tree.Entries)
        {
            if (Removed.count(Id)) continue;
            auto Entry = Original;
            while (Removed.count(Entry.ParentId)) Entry.ParentId = Tree.Entries.at(Entry.ParentId).ParentId;
            Result.Remaining.push_back(std::move(Entry));
        }
        (void)BuildCheckpointTree(Result.Remaining, Result.CurrentParentId);
        return Result;
    }

    inline std::vector<CheckpointTreeEntry> ParseCheckpointTreeEntries(nlohmann::json const& Value)
    {
        if (!Value.is_array() || Value.size() > 10000) throw std::invalid_argument("Invalid checkpoint inventory");
        std::vector<CheckpointTreeEntry> Result;
        for (auto const& Item : Value)
        {
            if (!Item.is_object() || !Item.contains("Id") || !Item.at("Id").is_string())
                throw std::invalid_argument("A checkpoint identity is required");
            CheckpointTreeEntry Entry;
            Entry.Id = Item.at("Id").get<std::string>();
            Entry.ParentId = Item.value("ParentId", std::string());
            Entry.Name = Item.value("Name", std::string());
            Entry.CreatedUtc = Item.value("CreatedUtc", std::string());
            Entry.Mode = Item.value("Mode", std::string("Unknown"));
            Result.push_back(std::move(Entry));
        }
        (void)BuildCheckpointTree(Result);
        return Result;
    }
}
