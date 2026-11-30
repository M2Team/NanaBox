// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/GuestFilesystemInventoryModel.h"

#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <unordered_set>

namespace
{
    using nlohmann::json;
    constexpr auto CallerSid = "S-1-5-21-111-222-333-1001";
    unsigned Cases = 0;
    unsigned Failures = 0;

    void Check(bool condition, char const* label)
    {
        ++Cases;
        if (!condition)
        {
            ++Failures;
            std::cerr << "FAIL: " << label << '\n';
        }
    }

    void Reject(char const* label, std::function<void()> const& operation)
    {
        bool rejected = false;
        try { operation(); }
        catch (std::exception const&) { rejected = true; }
        Check(rejected, label);
    }

    std::string Id(unsigned value)
    {
        char buffer[13]{};
        sprintf_s(buffer, "%012x", value);
        return std::string("00000000-0000-4000-8000-") + buffer;
    }

    json Access(std::string alias, bool enabled = true, bool readOnly = true,
        std::string user = CallerSid)
    {
        return {{"Enabled", enabled}, {"ReadOnly", readOnly}, {"Alias", std::move(alias)},
            {"AuthorizedUserSids", json::array({std::move(user)})}};
    }

    json Machine(std::string id, std::string phase, json access = nullptr,
        std::uint64_t revision = 1)
    {
        json result = {{"Id", std::move(id)}, {"Name", "Synthetic"}, {"Phase", std::move(phase)}};
        if (!access.is_null()) result["GuestFilesystemApproval"] = {{"Revision", revision}, {"Access", std::move(access)}};
        return result;
    }

    json Bound(json const& machine)
    {
        auto const& approval = machine.at("GuestFilesystemApproval");
        auto const& access = approval.at("Access");
        return {{"Ready", true}, {"Alias", access.at("Alias")}, {"ReadOnly", access.at("ReadOnly")},
            {"ApprovalRevision", approval.at("Revision")},
            {"Instance", {{"ProcessId", 1234}, {"Epoch", "synthetic"}}}};
    }

    json Build(json const& machines, std::uint32_t offset,
        std::function<json(std::string const&)> reader,
        std::function<void()> deadline = [] {})
    {
        return NanaBox::BuildGuestFilesystemInventoryPage(machines, CallerSid, offset, reader, deadline);
    }

    void TestAuthorizationFiltering()
    {
        auto machines = json::array({
            Machine(Id(1), "Running"),
            Machine(Id(2), "Running", Access("OtherUser", true, true, "S-1-5-21-111-222-333-1002")),
            Machine(Id(3), "Running", Access("Disabled", false)),
            Machine(Id(4), "Stopped", Access("Stopped", true)),
            Machine(Id(5), "Running", Access("Approved", true, false), 9)
        });
        unsigned reads = 0;
        auto page = Build(machines, 0, [&](std::string const& id)
        {
            ++reads;
            Check(id == Id(5), "only the caller-approved running machine reaches the runtime reader");
            return Bound(machines.at(4));
        });
        Check(reads == 1, "unapproved, unauthorized, disabled and stopped rows skip the runtime reader");
        Check(page.at("Success").get<bool>() && page.at("Version").get<int>() == 1,
            "inventory page has the supported success envelope");
        Check(page.at("Items").size() == 1 && page.at("Items")[0].at("Id") == Id(5),
            "only the explicitly authorized running VM appears");
        Check(page.at("Items")[0].at("Alias") == "Approved" && !page.at("Items")[0].at("ReadOnly").get<bool>() &&
            page.at("Items")[0].at("ApprovalRevision") == 9 && page.at("Items")[0].contains("Instance"),
            "inventory item carries the final approved policy and live instance metadata");
        Check(!page.at("Items")[0].contains("SourcePath") && !page.at("Items")[0].contains("GuestFilesystemApproval") &&
            !page.at("Items")[0].contains("AuthorizedUserSids"),
            "inventory does not disclose source paths or approval user lists");
    }

    void TestPaginationAndNoDuplicates()
    {
        auto machines = json::array();
        for (unsigned i = 0; i < 25; ++i)
            machines.push_back(Machine(Id(100 + i), "Running", Access("Alias" + std::to_string(i)), i + 1));

        std::unordered_set<std::string> allIds;
        std::uint32_t offset = 0;
        unsigned pageCount = 0;
        while (true)
        {
            auto page = Build(machines, offset, [&](std::string const& id)
            {
                for (auto const& machine : machines)
                    if (machine.at("Id") == id) return Bound(machine);
                throw std::runtime_error("unexpected reader ID");
            });
            ++pageCount;
            Check(page.at("Items").size() <= NanaBox::GuestFilesystemInventoryPageSize,
                "page respects the eight-item limit");
            for (auto const& item : page.at("Items"))
                Check(allIds.insert(item.at("Id").get<std::string>()).second,
                    "continuation pages do not repeat an inventory item");
            auto next = page.at("NextOffset").get<std::uint32_t>();
            Check(next > offset || page.at("Complete").get<bool>(), "nonfinal page advances its offset");
            offset = next;
            if (page.at("Complete").get<bool>()) break;
            if (pageCount > 8) throw std::runtime_error("pagination did not converge");
        }
        Check(pageCount == 4 && allIds.size() == 25 && offset == 25,
            "all registrations appear exactly once across bounded pages");
    }

    void TestPrivateCursorAndEmptyPages()
    {
        auto visible = json::array();
        for (unsigned i = 0; i < 9; ++i)
            visible.push_back(Machine(Id(300 + i), "Running", Access("Visible" + std::to_string(i)), i + 1));
        auto withHidden = json::array();
        for (unsigned i = 0; i < 100; ++i)
            withHidden.push_back(Machine(Id(500 + i), "Running", Access("Hidden" + std::to_string(i), true, true,
                "S-1-5-21-111-222-333-1002")));
        for (auto const& machine : visible) withHidden.push_back(machine);

        auto reader = [&](json const& machines)
        {
            return [&](std::string const& id)
            {
                for (auto const& machine : machines)
                    if (machine.at("Id") == id) return Bound(machine);
                throw std::runtime_error("unexpected reader ID");
            };
        };
        auto firstClean = Build(visible, 0, reader(visible));
        auto firstWithHidden = Build(withHidden, 0, reader(withHidden));
        Check(firstClean == firstWithHidden,
            "adding 100 unauthorized registrations does not change the visible page or cursor");
        Check(firstWithHidden.at("Items").size() == 8 && firstWithHidden.at("NextOffset") == 8 &&
            !firstWithHidden.at("Complete").get<bool>(),
            "nine visible candidates yield a full first page and private cursor 8");

        auto second = Build(withHidden, firstWithHidden.at("NextOffset").get<std::uint32_t>(), reader(withHidden));
        Check(second.at("Items").size() == 1 && second.at("NextOffset") == 9 && second.at("Complete").get<bool>(),
            "the ninth visible candidate is returned once on the final page");
        std::unordered_set<std::string> ids;
        for (auto const& item : firstWithHidden.at("Items")) ids.insert(item.at("Id").get<std::string>());
        for (auto const& item : second.at("Items"))
            Check(ids.insert(item.at("Id").get<std::string>()).second, "private-cursor pages do not repeat items");
        Check(ids.size() == 9, "all nine visible registrations appear across two pages");

        auto exactlyEight = json::array();
        for (unsigned i = 0; i < 8; ++i) exactlyEight.push_back(visible.at(i));
        auto fullFinal = Build(exactlyEight, 0, reader(exactlyEight));
        Check(fullFinal.at("Items").size() == 8 && fullFinal.at("NextOffset") == 8 &&
            fullFinal.at("Complete").get<bool>(), "exactly eight visible candidates complete in one page");

        auto noVisible = json::array();
        for (unsigned i = 0; i < 100; ++i)
            noVisible.push_back(Machine(Id(700 + i), "Running", Access("HiddenOnly" + std::to_string(i), true, true,
                "S-1-5-21-111-222-333-1002")));
        unsigned reads = 0;
        auto emptyWithHidden = Build(noVisible, 0, [&](std::string const&) -> json
        {
            ++reads; throw std::runtime_error("unauthorized machine must not be read");
        });
        Check(emptyWithHidden.at("Items").empty() && emptyWithHidden.at("NextOffset") == 0 &&
            emptyWithHidden.at("Complete").get<bool>(),
            "an empty visible result keeps cursor zero and does not disclose hidden registration count");
        Check(reads == 0, "no visible registrations invoke the authoritative runtime reader");
        Reject("cursor beyond the visible candidate range is rejected", [&]
        {
            (void)Build(withHidden, 10, reader(withHidden));
        });
        auto exhausted = Build(json::array(), 0, [](std::string const&) -> json
        {
            throw std::runtime_error("empty inventory must not read a runtime");
        });
        Check(exhausted.at("Items").empty() && exhausted.at("NextOffset") == 0 &&
            exhausted.at("Complete").get<bool>(), "truly empty inventory is a complete empty page");
    }

    void TestFinalRuntimeVerification()
    {
        auto machines = json::array({Machine(Id(300), "Running", Access("Current"), 4)});
        auto valid = Build(machines, 0, [&](std::string const&) { return Bound(machines.at(0)); });
        NanaBox::ConfirmGuestFilesystemInventoryPolicy(machines, CallerSid, valid);

        auto changed = machines;
        changed[0]["GuestFilesystemApproval"]["Revision"] = 5;
        Reject("a changed approval revision invalidates the page", [&] {
            NanaBox::ConfirmGuestFilesystemInventoryPolicy(changed, CallerSid, valid);
        });
        changed = machines;
        changed[0]["GuestFilesystemApproval"]["Access"]["Alias"] = "Renamed";
        Reject("a changed alias invalidates the page", [&] {
            NanaBox::ConfirmGuestFilesystemInventoryPolicy(changed, CallerSid, valid);
        });
        changed = machines;
        changed[0]["GuestFilesystemApproval"]["Access"]["Enabled"] = false;
        Reject("revoked final policy invalidates the page", [&] {
            NanaBox::ConfirmGuestFilesystemInventoryPolicy(changed, CallerSid, valid);
        });
        Reject("removed registration invalidates the page", [&] {
            NanaBox::ConfirmGuestFilesystemInventoryPolicy(json::array(), CallerSid, valid);
        });
        changed = machines;
        changed.push_back(Machine(Id(301), "Stopped", Access("current", true)));
        Reject("a newly conflicting reserved alias invalidates the page", [&] {
            NanaBox::ConfirmGuestFilesystemInventoryPolicy(changed, CallerSid, valid);
        });
    }

    void TestReaderMismatchAndDeadline()
    {
        auto machines = json::array({Machine(Id(400), "Running", Access("Expected"), 7)});
        auto altered = Bound(machines.at(0));
        altered["Ready"] = false;
        Reject("a not-ready live runtime cannot produce a successful item", [&] {
            (void)Build(machines, 0, [&](std::string const&) { return altered; });
        });
        altered = Bound(machines.at(0)); altered["Alias"] = "Different";
        Reject("live alias mismatch fails closed", [&] {
            (void)Build(machines, 0, [&](std::string const&) { return altered; });
        });
        altered = Bound(machines.at(0)); altered["ApprovalRevision"] = 8;
        Reject("live approval revision mismatch fails closed", [&] {
            (void)Build(machines, 0, [&](std::string const&) { return altered; });
        });
        unsigned checks = 0;
        Reject("deadline cancellation interrupts enumeration instead of returning success", [&] {
            (void)Build(machines, 0, [&](std::string const&) { return Bound(machines.at(0)); }, [&]
            {
                if (++checks == 3) throw std::runtime_error("deadline");
            });
        });
    }
}

int main()
{
    TestAuthorizationFiltering();
    TestPaginationAndNoDuplicates();
    TestPrivateCursorAndEmptyPages();
    TestFinalRuntimeVerification();
    TestReaderMismatchAndDeadline();
    std::cout << Cases << " GuestFilesystemInventory checks; " << Failures << " failed\n";
    return Failures == 0 ? 0 : 1;
}
