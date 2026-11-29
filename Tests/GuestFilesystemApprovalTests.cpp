// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/GuestFilesystemApproval.h"

#include <cstdint>
#include <functional>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace
{
    using nlohmann::json;
    int Cases = 0;
    int Failures = 0;

    void Check(bool Condition, char const* Label)
    {
        ++Cases;
        if (!Condition)
        {
            ++Failures;
            std::cerr << "FAIL: " << Label << '\n';
        }
    }

    void Reject(char const* Label, std::function<void()> const& Operation)
    {
        bool Threw = false;
        try { Operation(); }
        catch (std::exception const&) { Threw = true; }
        Check(Threw, Label);
    }

    void Conflict(char const* Label, std::function<void()> const& Operation)
    {
        bool Threw = false;
        try { Operation(); }
        catch (NanaBox::GuestFilesystemApprovalConflict const&) { Threw = true; }
        catch (...) {}
        Check(Threw, Label);
    }

    NanaBox::GuestFilesystemAccessConfiguration EnabledAccess()
    {
        NanaBox::GuestFilesystemAccessConfiguration Value;
        Value.Enabled = true;
        Value.ReadOnly = false;
        Value.Alias = "Guest-资料";
        Value.AuthorizedUserSids = {
            "S-1-5-21-111-222-333-1001",
            "S-1-12-1-321-654-987-123",
            "S-1-5-21-111-222-333-1001"
        };
        return Value;
    }

    void TestDefaultsAndInitialApproval()
    {
        auto Defaults = NanaBox::ToGuestFilesystemAccess(json::object());
        Check(!Defaults.Enabled && Defaults.ReadOnly && Defaults.Alias.empty() && Defaults.AuthorizedUserSids.empty(),
            "access defaults to disabled and read-only");

        auto Approval = NanaBox::UpdateGuestFilesystemApproval(json(), json(std::uint64_t{0}), EnabledAccess());
        Check(Approval.at("Revision") == 1, "initial approval starts at revision one");
        auto const& Access = Approval.at("Access");
        Check(Access.at("Enabled") == true, "approved access is enabled");
        Check(Access.at("ReadOnly") == false, "write intent is preserved in approval");
        Check(Access.at("Alias") == "Guest-资料", "Unicode alias is preserved");
        Check(Access.at("AuthorizedUserSids") == json::array({
            "S-1-12-1-321-654-987-123", "S-1-5-21-111-222-333-1001"}),
            "approved identities are canonicalized, sorted and deduplicated");
    }

    void TestRevisionAndRevoke()
    {
        auto First = NanaBox::UpdateGuestFilesystemApproval(json(), json(std::uint64_t{0}), EnabledAccess());
        auto Changed = EnabledAccess();
        Changed.ReadOnly = true;
        Changed.Alias = "Changed";
        auto Second = NanaBox::UpdateGuestFilesystemApproval(First, json(std::uint64_t{1}), Changed);
        Check(Second.at("Revision") == 2, "revision increments on approved change");
        Check(Second.at("Access").at("ReadOnly") == true && Second.at("Access").at("Alias") == "Changed",
            "revised access fields are persisted");

        NanaBox::GuestFilesystemAccessConfiguration Disabled;
        auto Revoked = NanaBox::UpdateGuestFilesystemApproval(Second, json(std::uint64_t{2}), Disabled);
        Check(Revoked.at("Revision") == 3, "revoke increments approval revision");
        auto const& Access = Revoked.at("Access");
        Check(Access.at("Enabled") == false && Access.at("ReadOnly") == true &&
            Access.at("Alias").get<std::string>().empty() && Access.at("AuthorizedUserSids").empty(),
            "revoke clears access and restores safe defaults");
    }

    void TestStaleRevisionAndProtectedRecordValidation()
    {
        auto Previous = NanaBox::UpdateGuestFilesystemApproval(json(), json(std::uint64_t{0}), EnabledAccess());
        auto Before = Previous;
        Conflict("stale revision reports a conflict", [&] {
            (void)NanaBox::UpdateGuestFilesystemApproval(Previous, json(std::uint64_t{0}), EnabledAccess());
        });
        Check(Previous == Before, "stale conflict leaves previous record unchanged");

        auto BadAccess = Previous;
        BadAccess["Access"] = json{{"Enabled", true}, {"ReadOnly", false}};
        auto BadAccessBefore = BadAccess;
        Reject("approve rejects malformed prior access", [&] {
            (void)NanaBox::UpdateGuestFilesystemApproval(BadAccess, json(std::uint64_t{1}), EnabledAccess());
        });
        Check(BadAccess == BadAccessBefore, "failed approve preserves malformed prior record");

        NanaBox::GuestFilesystemAccessConfiguration Disabled;
        auto Revoked = NanaBox::UpdateGuestFilesystemApproval(BadAccess, json(std::uint64_t{1}), Disabled);
        Check(Revoked.at("Revision") == 2 && !Revoked.at("Access").at("Enabled"),
            "revoke clears malformed old access without reading snapshot content");

        std::vector<json> Malformed{
            json{{"Revision", 0}, {"Access", NanaBox::FromGuestFilesystemAccess(EnabledAccess())}},
            json{{"Revision", 1}},
            json{{"Access", NanaBox::FromGuestFilesystemAccess(EnabledAccess())}},
            json{{"Revision", 1}, {"Access", NanaBox::FromGuestFilesystemAccess(EnabledAccess())}, {"Extra", true}},
            json{{"Revision", true}, {"Access", NanaBox::FromGuestFilesystemAccess(EnabledAccess())}},
            json{{"Revision", 1.0}, {"Access", NanaBox::FromGuestFilesystemAccess(EnabledAccess())}},
            json{{"Revision", -1}, {"Access", NanaBox::FromGuestFilesystemAccess(EnabledAccess())}},
            json{{"Revision", 1}, {"Access", json::array()}}
        };
        for (auto const& Record : Malformed)
            Reject("malformed protected approval record rejected", [&] {
                (void)NanaBox::UpdateGuestFilesystemApproval(Record, json(std::uint64_t{1}), EnabledAccess());
            });
    }

    void TestRevisionTypeAndOverflowRejection()
    {
        for (auto const& Value : {json(true), json(1.0), json(-1), json("1"), json(nullptr)})
            Reject("invalid expected revision type rejected", [&] {
                (void)NanaBox::UpdateGuestFilesystemApproval(json(), Value, EnabledAccess());
            });

        auto Maximum = (std::numeric_limits<std::uint64_t>::max)();
        auto Protected = json{{"Revision", Maximum}, {"Access", NanaBox::FromGuestFilesystemAccess(EnabledAccess())}};
        Reject("maximum revision cannot overflow", [&] {
            (void)NanaBox::UpdateGuestFilesystemApproval(Protected, json(Maximum), EnabledAccess());
        });
        Reject("maximum unsigned integer over signed range is accepted as a value then conflicts", [&] {
            (void)NanaBox::UpdateGuestFilesystemApproval(json(), json(Maximum), EnabledAccess());
        });
    }
}

int main()
{
    TestDefaultsAndInitialApproval();
    TestRevisionAndRevoke();
    TestStaleRevisionAndProtectedRecordValidation();
    TestRevisionTypeAndOverflowRejection();
    std::cout << Cases << " GuestFilesystemApproval checks; " << Failures << " failed\n";
    return Failures == 0 ? 0 : 1;
}
