#pragma once
#include "GuestFilesystemAccessSettings.h"
#include <limits>

namespace NanaBox
{
    class GuestFilesystemApprovalConflict : public std::runtime_error
    {
    public:
        GuestFilesystemApprovalConflict() : std::runtime_error("Guest filesystem approval changed; reload it before applying changes") {}
    };
    inline std::uint64_t GuestFilesystemApprovalRevision(nlohmann::json const& Value)
    {
        if (!Value.is_number_integer() || (!Value.is_number_unsigned() && Value.get<std::int64_t>() < 0))
            throw std::invalid_argument("Guest filesystem approval revision must be an unsigned integer");
        return Value.get<std::uint64_t>();
    }

    // The caller must hold the protected catalog transaction and independently
    // authenticate the administrator and resolve selected account identities.
    inline nlohmann::json UpdateGuestFilesystemApproval(nlohmann::json const& Previous,
        nlohmann::json const& ExpectedRevision, GuestFilesystemAccessConfiguration const& Access)
    {
        auto Expected = GuestFilesystemApprovalRevision(ExpectedRevision);
        std::uint64_t Current = 0;
        if (!Previous.is_null())
        {
            if (!Previous.is_object() || Previous.size() != 2 || !Previous.contains("Revision") || !Previous.contains("Access"))
                throw std::invalid_argument("Invalid protected guest filesystem approval");
            Current = GuestFilesystemApprovalRevision(Previous.at("Revision"));
            if (!Current) throw std::invalid_argument("Invalid protected guest filesystem approval revision");
            // Disabling access must remain possible when the previous access
            // payload is damaged. Its valid revision still prevents stale writes.
            if (Access.Enabled) (void)ToGuestFilesystemAccess(Previous.at("Access"));
        }
        if (Current != Expected) throw GuestFilesystemApprovalConflict();
        if (Current == (std::numeric_limits<std::uint64_t>::max)())
            throw std::overflow_error("Guest filesystem approval revision is exhausted");
        return {{"Revision", Current + 1}, {"Access", FromGuestFilesystemAccess(Access)}};
    }

    class GuestFilesystemAliasConflict : public std::runtime_error
    {
    public:
        GuestFilesystemAliasConflict():std::runtime_error("Another virtual machine already reserves this guest filesystem alias"){}
    };

    // Invoke in the same protected catalog transaction as approval publication,
    // and again when authorizing a mount. An enabled stopped VM keeps its name
    // reserved so starting it cannot redirect an existing UNC prefix. Revoking
    // a damaged approval must not depend on the health of unrelated entries.
    inline void ValidateGuestFilesystemAliasReservation(nlohmann::json const& Machines,
        std::string const& ManagedId,GuestFilesystemAccessConfiguration const& Access)
    {
        if(!Access.Enabled)return;
        ValidateGuestFilesystemAccess(Access);
        if(!Machines.is_array())throw std::invalid_argument("Invalid protected runtime catalog");
        auto wide=[](std::string const& alias)
        {
            auto count=::MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,alias.data(),static_cast<int>(alias.size()),nullptr,0);
            if(!count)throw std::invalid_argument("Invalid protected guest filesystem alias");
            std::wstring result(count,L'\0');
            if(::MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,alias.data(),static_cast<int>(alias.size()),result.data(),count)!=count)
                throw std::invalid_argument("Invalid protected guest filesystem alias");
            return result;
        };
        auto candidate=wide(Access.Alias);
        for(auto const& entry:Machines)
        {
            if(entry.at("Id").get<std::string>()==ManagedId)continue;
            if(!entry.contains("GuestFilesystemApproval")||entry.at("GuestFilesystemApproval").is_null())continue;
            auto const& approval=entry.at("GuestFilesystemApproval");
            if(!approval.is_object()||approval.size()!=2||!approval.contains("Revision")||!approval.contains("Access")||
                !GuestFilesystemApprovalRevision(approval.at("Revision")))
                throw std::invalid_argument("Invalid protected guest filesystem approval");
            auto other=ToGuestFilesystemAccess(approval.at("Access"));
            if(!other.Enabled)continue;
            auto alias=wide(other.Alias);
            auto comparison=::CompareStringOrdinal(candidate.data(),static_cast<int>(candidate.size()),alias.data(),static_cast<int>(alias.size()),TRUE);
            if(!comparison)throw std::runtime_error("Cannot compare protected guest filesystem aliases");
            if(comparison==CSTR_EQUAL)throw GuestFilesystemAliasConflict();
        }
    }
}
