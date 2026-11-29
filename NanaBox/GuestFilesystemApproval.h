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
}
