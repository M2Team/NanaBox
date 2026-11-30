#define NOMINMAX
#include "GuestFilesystemInventoryCollection.h"
#include <cstdint>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    using Json = nlohmann::json;
    unsigned Checks = 0;
    unsigned Failures = 0;

    void Check(bool Condition, char const* Name)
    {
        ++Checks;
        if (Condition) return;
        ++Failures;
        std::cerr << "FAIL: " << Name << '\n';
    }

    template<class Action>
    bool Rejects(Action&& Operation)
    {
        try { Operation(); }
        catch (...) { return true; }
        return false;
    }

    std::string Id(std::uint32_t Value)
    {
        char Buffer[13]{};
        sprintf_s(Buffer, "%012x", Value);
        return std::string("00000000-0000-4000-8000-") + Buffer;
    }

    Json Service(std::uint32_t ProcessId = 9134, std::uint64_t CreationTime = 0xfedcba9876543210ull)
    {
        return {{"ProcessId", ProcessId}, {"ProcessCreationTime", CreationTime}};
    }

    Json Entry(std::uint32_t Number, std::string Alias)
    {
        return {{"Id", Id(Number)}, {"Alias", std::move(Alias)}, {"ReadOnly", true},
            {"ApprovalRevision", static_cast<std::uint64_t>(Number + 1)},
            {"Instance", {{"RuntimeId", Id(Number + 10000)}, {"Generation", 7},
                {"ProcessId", 12000 + Number}, {"ProcessCreationTime", 0x123456789abcdef0ull}}}};
    }

    Json Page(Json Items, std::uint32_t Offset, bool Complete, Json Instance = Service())
    {
        auto Count = Items.size();
        return {{"Version", 1}, {"Success", true}, {"Items", std::move(Items)},
            {"NextOffset", static_cast<std::uint64_t>(Offset) + Count},
            {"Complete", Complete}, {"ServiceInstance", std::move(Instance)}};
    }

    Json FullPage(std::uint32_t Offset, bool Complete, std::uint32_t FirstId,
        std::string const& AliasPrefix, Json Instance = Service())
    {
        Json Items = Json::array();
        for (std::uint32_t I = 0; I < 8; ++I)
            Items.push_back(Entry(FirstId + I, AliasPrefix + std::to_string(FirstId + I)));
        return Page(std::move(Items), Offset, Complete, std::move(Instance));
    }

    void TestMultiplePages()
    {
        std::vector<std::uint32_t> Offsets;
        auto Result = NanaBox::CollectGuestFilesystemInventory([&](std::uint32_t Offset)
        {
            Offsets.push_back(Offset);
            if (Offset == 0) return FullPage(Offset, false, 100, "share-");
            if (Offset == 8) return FullPage(Offset, false, 108, "share-");
            if (Offset == 16)
            {
                Json Last = Json::array({Entry(116, "share-116")});
                return Page(std::move(Last), Offset, true);
            }
            throw std::runtime_error("unexpected page offset");
        }, [] {});
        Check(Offsets == std::vector<std::uint32_t>{0,8,16}, "all pages are read at the exact expected cursors");
        Check(Result.at("Success").get<bool>() && Result.at("Complete").get<bool>() &&
            Result.at("Items").size() == 17, "a multi-page collection returns the complete item set");
        Check(Result.at("ServiceInstance") == Service(), "service instance is retained in the collection envelope");
        for (std::size_t I = 0; I < 17; ++I)
            Check(Result.at("Items").at(I).at("Id") == Id(100 + static_cast<std::uint32_t>(I)),
                "multi-page collection preserves item order without gaps");
    }

    void TestEmptyAndRequiredCallbacks()
    {
        unsigned Reads = 0, Deadlines = 0;
        auto Empty = NanaBox::CollectGuestFilesystemInventory([&](std::uint32_t Offset)
        {
            ++Reads;
            Check(Offset == 0, "empty inventory begins at cursor zero");
            return Page(Json::array(), 0, true);
        }, [&] { ++Deadlines; });
        Check(Reads == 1 && Deadlines == 3, "empty inventory still checks the bounded deadline");
        Check(Empty.at("Success").get<bool>() && Empty.at("Complete").get<bool>() &&
            Empty.at("Items").empty(), "an empty inventory is successful and complete");
        Check(Rejects([] { (void)NanaBox::CollectGuestFilesystemInventory({}, [] {}); }),
            "missing page reader callback is rejected");
        Check(Rejects([] { (void)NanaBox::CollectGuestFilesystemInventory([](std::uint32_t) { return Json::object(); }, {}); }),
            "missing deadline callback is rejected");
    }

    void TestServiceEpochAndDuplicateIdentity()
    {
        unsigned Reads = 0;
        Check(Rejects([&]
        {
            (void)NanaBox::CollectGuestFilesystemInventory([&](std::uint32_t Offset)
            {
                ++Reads;
                if (!Offset) return FullPage(Offset, false, 200, "epoch-");
                auto Last = Json::array({Entry(208, "epoch-208")});
                return Page(std::move(Last), Offset, true, Service(9135));
            }, [] {});
        }), "service PID or creation-time change invalidates the whole collection");
        Check(Reads == 2, "collection stops immediately when the service epoch changes");

        for (auto const& DuplicateId : {std::string("{00000000-0000-4000-8000-0000000000C8}"),
                Id(200)})
        {
            Check(Rejects([&]
            {
                (void)NanaBox::CollectGuestFilesystemInventory([&](std::uint32_t Offset)
                {
                    if (!Offset) return FullPage(0, false, 200, "id-");
                    Json Last = Json::array({Entry(208, "id-duplicate")});
                    Last[0]["Id"] = DuplicateId;
                    return Page(std::move(Last), Offset, true);
                }, [] {});
            }), "duplicate GUID identity is rejected across bare/braced or case variants");
        }
    }

    void TestAliasCollisions()
    {
        for (auto const& Alias : {std::string("share-200"), std::string("SHARE-200"),
                std::string("\xc3\xa5")})
        {
            Check(Rejects([&]
            {
                (void)NanaBox::CollectGuestFilesystemInventory([&](std::uint32_t Offset)
                {
                    if (!Offset)
                    {
                        auto First = FullPage(0, false, 200, "share-");
                        if (Alias == std::string("\xc3\xa5")) First["Items"][0]["Alias"] = "\xc3\xa5";
                        return First;
                    }
                    Json Last = Json::array({Entry(208, Alias)});
                    if (Alias == std::string("\xc3\xa5")) Last[0]["Alias"] = "\xc3\x85";
                    return Page(std::move(Last), Offset, true);
                }, [] {});
            }), "case-insensitive or ordinal Unicode duplicate alias is rejected");
        }
    }

    void TestMalformedPagesAndCursors()
    {
        auto BadNext = Page(Json::array({Entry(301, "cursor-301")}), 0, true);
        BadNext["NextOffset"] = 2;
        Check(Rejects([&] { (void)NanaBox::CollectGuestFilesystemInventory(
            [&](std::uint32_t) { return BadNext; }, [] {}); }), "incorrect next cursor is rejected");

        auto ShortNonfinal = Page(Json::array({Entry(302, "cursor-302")}), 0, false);
        Check(Rejects([&] { (void)NanaBox::CollectGuestFilesystemInventory(
            [&](std::uint32_t) { return ShortNonfinal; }, [] {}); }), "short nonfinal page is rejected");

        Json Oversized = Json::array();
        for (std::uint32_t I = 0; I < 9; ++I) Oversized.push_back(Entry(310 + I, "oversized-" + std::to_string(I)));
        Check(Rejects([&] { (void)NanaBox::CollectGuestFilesystemInventory(
            [&](std::uint32_t) { return Page(Oversized, 0, true); }, [] {}); }), "page exceeding eight items is rejected");

        auto Failed = Page(Json::array(), 0, true); Failed["Success"] = false;
        Check(Rejects([&] { (void)NanaBox::CollectGuestFilesystemInventory(
            [&](std::uint32_t) { return Failed; }, [] {}); }), "unsuccessful page response is rejected");
        auto BadVersion = Page(Json::array(), 0, true); BadVersion["Version"] = 2;
        Check(Rejects([&] { (void)NanaBox::CollectGuestFilesystemInventory(
            [&](std::uint32_t) { return BadVersion; }, [] {}); }), "unknown page version is rejected");
    }

    void TestLimitAndFailClosedCallbacks()
    {
        unsigned Pages = 0;
        auto LimitReached = Rejects([&]
        {
            (void)NanaBox::CollectGuestFilesystemInventory([&](std::uint32_t Offset)
            {
                ++Pages;
                return FullPage(Offset, false, 1000 + Offset, "limit-");
            }, [] {});
        });
        Check(LimitReached && Pages == 512,
            "collection refuses to claim completion when 4096 items all say another page exists");

        bool Returned = false;
        unsigned DeadlineChecks = 0;
        Check(Rejects([&]
        {
            auto Value = NanaBox::CollectGuestFilesystemInventory([&](std::uint32_t Offset)
            {
                if (!Offset) return FullPage(0, false, 2000, "deadline-");
                throw std::runtime_error("injected later-page failure");
            }, [&]
            {
                if (++DeadlineChecks == 5) throw std::runtime_error("deadline");
            });
            Returned = !Value.is_discarded();
        }), "deadline interruption during a page rejects the collection");
        Check(!Returned && DeadlineChecks == 5,
            "a partially accumulated collection is not returned after cancellation/deadline");

        unsigned Calls = 0;
        Returned = false;
        Check(Rejects([&]
        {
            auto Value = NanaBox::CollectGuestFilesystemInventory([&](std::uint32_t Offset)
            {
                ++Calls;
                if (!Offset) return FullPage(0, false, 3000, "error-");
                throw std::runtime_error("injected page error");
            }, [] {});
            Returned = !Value.is_discarded();
        }), "later-page error rejects the collection");
        Check(!Returned && Calls == 2, "later-page error does not return earlier pages as success");
    }
}

int main()
{
    TestMultiplePages();
    TestEmptyAndRequiredCallbacks();
    TestServiceEpochAndDuplicateIdentity();
    TestAliasCollisions();
    TestMalformedPagesAndCursors();
    TestLimitAndFailClosedCallbacks();
    std::cout << "GuestFilesystemInventoryCollection checks=" << Checks << " failures=" << Failures << '\n';
    return Failures ? 1 : 0;
}
