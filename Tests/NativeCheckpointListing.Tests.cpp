#define NOMINMAX
#include "NativeCheckpointListing.h"
#include "NativeCheckpointGraph.h"
#include <cstdio>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    using Json = nlohmann::json;
    int Checks = 0;
    int Failures = 0;

    void Check(bool Value, char const* Name)
    {
        ++Checks;
        if (Value) return;
        ++Failures;
        std::cerr << "FAIL: " << Name << "\n";
    }

    template<class Action>
    bool Rejects(Action&& Value)
    {
        try { Value(); }
        catch (...) { return true; }
        return false;
    }

    Json Entry(unsigned Number)
    {
        char Id[37]{};
        std::snprintf(Id, sizeof(Id), "00000000-0000-0000-0000-%012u", Number + 1);
        return {{"Id", Id}, {"ParentId", ""}, {"Name", "checkpoint-" + std::to_string(Number)},
            {"CreatedUtc", "2026-01-01T00:00:00Z"}, {"Mode", "Standard"},
            {"Automatic", false}, {"Consistency", "Application"}};
    }

    Json Catalog(unsigned Count, std::uint64_t Revision = 17)
    {
        Json Entries = Json::array();
        for (unsigned I = 0; I < Count; ++I) Entries.push_back(Entry(I));
        return {{"Version", 1}, {"Revision", Revision}, {"CurrentParentId", ""},
            {"Checkpoints", std::move(Entries)}};
    }

    void TestEmptyAndPageBoundaries()
    {
        auto Empty = NanaBox::BuildNativeCheckpointManagementPage(Catalog(0), 0);
        Check(Empty.at("Complete").get<bool>() && Empty.at("Total") == 0 && Empty.at("NextOffset") == 0,
            "empty tree is one complete empty page");
        auto ThirtyTwo = NanaBox::BuildNativeCheckpointManagementPage(Catalog(32), 0);
        Check(ThirtyTwo.at("Complete").get<bool>() && ThirtyTwo.at("NextOffset") == 32 &&
            ThirtyTwo.at("Catalog").at("Checkpoints").size() == 32, "32 entries fit one complete page");
        auto ThirtyThreeFirst = NanaBox::BuildNativeCheckpointManagementPage(Catalog(33), 0);
        auto ThirtyThreeLast = NanaBox::BuildNativeCheckpointManagementPage(Catalog(33), 32, 17);
        Check(!ThirtyThreeFirst.at("Complete").get<bool>() && ThirtyThreeFirst.at("NextOffset") == 32,
            "33 entries advance exactly one 32-entry page");
        Check(ThirtyThreeLast.at("Complete").get<bool>() && ThirtyThreeLast.at("NextOffset") == 33 &&
            ThirtyThreeLast.at("Catalog").at("Checkpoints").size() == 1, "last page contains the remaining entry");
        Check(Rejects([&] { (void)NanaBox::BuildNativeCheckpointManagementPage(Catalog(33), 0, 18); }),
            "changed expected revision is rejected");
        Check(Rejects([&] { (void)NanaBox::BuildNativeCheckpointManagementPage(Catalog(33), 34); }),
            "offset past total is rejected");
        Check(Rejects([&] { (void)NanaBox::BuildNativeCheckpointManagementPage(Catalog(4097), 0); }),
            "catalog above 4096 entries is rejected");
        auto Maximum = NanaBox::BuildNativeCheckpointManagementPage(Catalog(4096), 0);
        Check(Maximum.at("Total") == 4096 && Maximum.at("NextOffset") == 32,
            "4096-entry catalog remains paged at the maximum");
    }

    void TestProjectionAndByteBudgets()
    {
        auto Source = Catalog(1);
        Source["Configuration"] = {{"Name", "private"}, {"Root", "C:\\synthetic\\private"}};
        Source["Disks"] = Json::array({Json{{"Path", "C:\\synthetic\\disk.vhdx"}}});
        Source["Checkpoints"][0]["DiskPath"] = "C:\\synthetic\\checkpoint.avhdx";
        Source["Checkpoints"][0]["Configuration"] = Json{{"VmPayload", std::string(100000, 'x')}};
        Source["PendingOperation"] = {{"Version", 1}, {"OwnerConfiguration", "C:\\synthetic\\config.7b"},
            {"Id", "11111111-2222-4333-8444-555555555555"}, {"Kind", "Create"}, {"Phase", "Prepared"},
            {"BaseRevision", 17}, {"Revision", 0},
            {"Payload", {{"ExpectedConfigurationContent", "synthetic"}, {"PrivatePayload", "must-not-be-projected"}}}};
        auto Page = NanaBox::BuildNativeCheckpointManagementPage(Source, 0);
        auto Dump = Page.dump();
        Check(Dump.size() <= 48 * 1024, "projected page stays under the 48 KiB wire cap");
        Check(Dump.find("private") == std::string::npos && Dump.find("disk.vhdx") == std::string::npos &&
            Dump.find("checkpoint.avhdx") == std::string::npos && Dump.find("VmPayload") == std::string::npos &&
            Dump.find("PrivatePayload") == std::string::npos,
            "page omits configuration, disk paths, and opaque payloads");
        auto const& Pending = Page.at("Catalog").at("PendingOperation");
        Check(Pending.at("Id") == "11111111-2222-4333-8444-555555555555" && Pending.at("BaseRevision") == 17 &&
            !Pending.contains("PrivatePayload"), "pending operation preserves BaseRevision only with approved fields");

        auto Unicode = Catalog(1);
        std::string Name;
        for (unsigned I = 0; I < 2048; ++I) Name += "\xC3\xA9";
        Unicode["Checkpoints"][0]["Name"] = Name;
        auto UnicodePage = NanaBox::BuildNativeCheckpointManagementPage(Unicode, 0);
        Check(UnicodePage.at("Catalog").at("Checkpoints")[0].at("Name").get<std::string>() == Name,
            "4096-byte UTF-8 non-ASCII name round-trips without truncation");

        auto Escaped = Catalog(32);
        for (auto& Item : Escaped["Checkpoints"]) Item["Name"] = std::string(4096, '"');
        auto EscapedPage = NanaBox::BuildNativeCheckpointManagementPage(Escaped, 0);
        Check(EscapedPage.dump().size() <= 48 * 1024 && EscapedPage.at("NextOffset") > 0 &&
            EscapedPage.at("NextOffset") < 32 && !EscapedPage.at("Complete").get<bool>(),
            "JSON escaping reduces page count without exceeding 48 KiB or truncating entries");
        Check(Rejects([&] {
            auto TooLarge = Catalog(1); TooLarge["Checkpoints"][0]["Name"] = std::string(4097, 'x');
            (void)NanaBox::BuildNativeCheckpointManagementPage(TooLarge, 0);
        }), "name beyond the 4096-byte model limit fails closed");
    }

    void TestGraphRemovalProjection()
    {
        auto A = "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa";
        auto B = "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb";
        auto C = "cccccccc-cccc-4ccc-8ccc-cccccccccccc";
        auto D = "dddddddd-dddd-4ddd-8ddd-dddddddddddd";
        auto E = "eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee";
        auto F = "ffffffff-ffff-4fff-8fff-ffffffffffff";
        auto CatalogValue = Json{
            {"Version", 1}, {"Revision", 44}, {"OwnerConfiguration", "synthetic-owner"},
            {"CurrentParentId", D}, {"LastOperationId", "prior-operation"},
            {"ActiveDisks", Json::array({Json{{"ControllerId", "ctl"}, {"Path", "synthetic-active.vhdx"}}})},
            {"Checkpoints", Json::array({
                Json{{"Id", A}, {"ParentId", ""}, {"Name", "root"}, {"Disks", Json::array({"root-disk"})}},
                Json{{"Id", B}, {"ParentId", A}, {"Name", "remove-one"}, {"Disks", Json::array({"removed-disk"})}},
                Json{{"Id", C}, {"ParentId", A}, {"Name", "sibling"}, {"Disks", Json::array({"sibling-disk"})}},
                Json{{"Id", D}, {"ParentId", B}, {"Name", "current"}, {"Disks", Json::array({"current-disk"})}},
                Json{{"Id", E}, {"ParentId", ""}, {"Name", "other-root"}, {"Disks", Json::array({"other-root-disk"})}},
                Json{{"Id", F}, {"ParentId", E}, {"Name", "external-sibling"}, {"Disks", Json::array({"external-disk"})}}
            })}
        };

        auto Single = NanaBox::PlanNativeCheckpointGraphRemoval(CatalogValue, B, false);
        auto SingleEntries = Single.Catalog.at("Checkpoints");
        auto Find = [](Json const& Entries, std::string const& Id) -> Json const&
        {
            for (auto const& EntryValue : Entries)
                if (NanaBox::NormalizeCheckpointTreeId(EntryValue.at("Id").get<std::string>()) == Id)
                    return EntryValue;
            throw std::runtime_error("Expected checkpoint was absent");
        };
        Check(Single.Removed == std::vector<std::string>{B} && SingleEntries.size() == 5,
            "single-node graph removal removes only the selected checkpoint");
        Check(Find(SingleEntries, D).at("ParentId") == A && Single.Catalog.at("CurrentParentId") == D,
            "single-node removal reparents child while preserving a surviving current checkpoint");
        Check(Find(SingleEntries, C) == Find(CatalogValue.at("Checkpoints"), C) &&
            Find(SingleEntries, E) == Find(CatalogValue.at("Checkpoints"), E) &&
            Find(SingleEntries, F) == Find(CatalogValue.at("Checkpoints"), F),
            "surviving sibling branch payloads remain unchanged");
        Check(Single.Catalog.at("Revision") == CatalogValue.at("Revision") &&
            Single.Catalog.at("OwnerConfiguration") == CatalogValue.at("OwnerConfiguration") &&
            Single.Catalog.at("ActiveDisks") == CatalogValue.at("ActiveDisks") &&
            Single.Catalog.at("LastOperationId") == CatalogValue.at("LastOperationId"),
            "graph planning changes only checkpoint ancestry and current-parent fields");

        auto Subtree = NanaBox::PlanNativeCheckpointGraphRemoval(CatalogValue, B, true);
        auto SubtreeEntries = Subtree.Catalog.at("Checkpoints");
        Check(Subtree.Removed.size() == 2 && SubtreeEntries.size() == 4 &&
            Subtree.Catalog.at("CurrentParentId") == A &&
            Find(SubtreeEntries, C) == Find(CatalogValue.at("Checkpoints"), C) &&
            Find(SubtreeEntries, E) == Find(CatalogValue.at("Checkpoints"), E) &&
            Find(SubtreeEntries, F) == Find(CatalogValue.at("Checkpoints"), F),
            "subtree removal retains unrelated branches and moves current parent to surviving ancestor");
        Check(Rejects([&] { (void)NanaBox::PlanNativeCheckpointGraphRemoval(CatalogValue, "missing", false); }),
            "graph removal rejects a missing checkpoint identity");
        Check(Rejects([&]
        {
            auto Duplicate = CatalogValue;
            Duplicate["Checkpoints"].push_back(Duplicate["Checkpoints"][0]);
            (void)NanaBox::PlanNativeCheckpointGraphRemoval(Duplicate, B, false);
        }), "graph removal rejects a malformed duplicate-ID catalog");
    }

    Json MakeResponse(Json CatalogValue, std::uint32_t Offset, bool Complete, Json Instance = Json::object())
    {
        auto Result = NanaBox::BuildNativeCheckpointManagementPage(CatalogValue, Offset,
            Offset ? std::optional<std::uint64_t>(CatalogValue.at("Revision").get<std::uint64_t>()) : std::nullopt);
        Result["Instance"] = std::move(Instance);
        if (Complete) Result["Complete"] = true;
        return Result;
    }

    void TestReaderAndSharedBudget()
    {
        auto Source = Catalog(33);
        Json Instance{{"ProcessId", 55}, {"ProcessCreationTime", 99}, {"Generation", 8}};
        std::vector<std::uint32_t> Offsets;
        std::vector<std::uint64_t> Timeouts;
        unsigned DeadlineCalls = 0;
        auto Complete = NanaBox::ReadAllNativeCheckpointManagementPages(
            [&](Json const& Request)
            {
                Offsets.push_back(Request.at("Offset").get<std::uint32_t>());
                Timeouts.push_back(Request.at("TimeoutMilliseconds").get<std::uint64_t>());
                if (Offsets.size() > 1) Check(Request.at("ExpectedRevision") == 17, "later request pins catalog revision");
                return MakeResponse(Source, Offsets.back(), Offsets.back() == 32, Instance);
            }, [&]() -> std::uint32_t { return 30000 - (DeadlineCalls++ * 1000); });
        Check(Complete.at("Checkpoints").size() == 33 && Offsets == std::vector<std::uint32_t>({0, 32}),
            "reader merges pages without omission or duplication");
        Check(Timeouts == std::vector<std::uint64_t>({30000, 28000}) && DeadlineCalls == 4,
            "one decreasing shared deadline budget is passed through every request and response");

        auto FailsWithoutReturningPartial = [&](auto MutateSecondPage, char const* Label)
        {
            unsigned Page = 0;
            bool Failed = Rejects([&]
            {
                (void)NanaBox::ReadAllNativeCheckpointManagementPages(
                    [&](Json const& Request)
                    {
                        auto Current = Source;
                        if (++Page > 1) MutateSecondPage(Current);
                        return MakeResponse(std::move(Current), Request.at("Offset").get<std::uint32_t>(),
                            Page > 1, Instance);
                    }, []() -> std::uint32_t { return 5000; });
            });
            Check(Failed, Label);
        };
        FailsWithoutReturningPartial([](Json& Value) { Value["Revision"] = 18; }, "revision change between pages is rejected");
        FailsWithoutReturningPartial([](Json& Value) { Value["CurrentParentId"] = Entry(0).at("Id"); },
            "current-parent change between pages is rejected");
        FailsWithoutReturningPartial([](Json& Value) { Value["Policy"] = {{"Enabled", true}, {"Mode", "Standard"}}; },
            "policy change between pages is rejected");
        FailsWithoutReturningPartial([](Json& Value) {
            Value["PendingOperation"] = {{"Id", "pending"}, {"Kind", "Create"}, {"Phase", "Capture"}, {"BaseRevision", 17}};
        }, "pending-operation change between pages is rejected");

        unsigned Calls = 0;
        Check(Rejects([&]
        {
            (void)NanaBox::ReadAllNativeCheckpointManagementPages(
                [&](Json const& Request)
                {
                    auto Response = MakeResponse(Source, Request.at("Offset").get<std::uint32_t>(), false, Instance);
                    Response["Catalog"]["Checkpoints"] = Json::array();
                    Response["NextOffset"] = Request.at("Offset");
                    Response["Complete"] = false;
                    ++Calls;
                    return Response;
                }, []() -> std::uint32_t { return 5000; });
        }) && Calls == 1, "non-progress continuation is rejected without a partial result");

        unsigned DeadlineChecks = 0;
        Check(Rejects([&]
        {
            (void)NanaBox::ReadAllNativeCheckpointManagementPages(
                [&](Json const& Request) { return MakeResponse(Source, Request.at("Offset").get<std::uint32_t>(), false, Instance); },
                [&]() -> std::uint32_t { if (++DeadlineChecks == 2) throw std::runtime_error("deadline"); return 1000; });
        }), "deadline failure after a page aborts the whole listing");

        unsigned InstancePage = 0;
        Check(Rejects([&]
        {
            (void)NanaBox::ReadAllNativeCheckpointManagementPages(
                [&](Json const& Request)
                {
                    Json PageInstance = Instance;
                    if (++InstancePage > 1) PageInstance["ProcessCreationTime"] = 100;
                    return MakeResponse(Source, Request.at("Offset").get<std::uint32_t>(), InstancePage > 1, PageInstance);
                }, []() -> std::uint32_t { return 1000; });
        }), "runtime instance change between pages is rejected");
    }

    void TestInvalidPagesFailClosed()
    {
        auto Duplicate = Catalog(2);
        Duplicate["Checkpoints"][1]["Id"] = Duplicate["Checkpoints"][0]["Id"];
        Check(Rejects([&] { (void)NanaBox::BuildNativeCheckpointManagementPage(Duplicate, 0); }),
            "duplicate checkpoint identities are rejected");
        auto Cycle = Catalog(2);
        Cycle["Checkpoints"][0]["ParentId"] = Cycle["Checkpoints"][1]["Id"];
        Cycle["Checkpoints"][1]["ParentId"] = Cycle["Checkpoints"][0]["Id"];
        Check(Rejects([&] { (void)NanaBox::BuildNativeCheckpointManagementPage(Cycle, 0); }),
            "cyclic checkpoint tree is rejected");
        auto BadPending = Catalog(1); BadPending["PendingOperation"] = {{"Id", "x"}, {"Kind", "Create"}};
        Check(Rejects([&] { (void)NanaBox::BuildNativeCheckpointManagementPage(BadPending, 0); }),
            "pending operation missing BaseRevision is rejected");
        Check(Rejects([&] {
            (void)NanaBox::BuildNativeCheckpointManagementPage(Catalog(2), 1);
        }) == false, "valid nonzero offset remains accepted");
    }
}

int main()
{
    try
    {
        TestEmptyAndPageBoundaries();
        TestProjectionAndByteBudgets();
    TestGraphRemovalProjection();
        TestReaderAndSharedBudget();
        TestInvalidPagesFailClosed();
    }
    catch (std::exception const& Error)
    {
        ++Failures;
        std::cerr << "UNEXPECTED EXCEPTION: " << Error.what() << "\n";
    }
    std::cout << "Native checkpoint listing tests: " << Checks << " checks, " << Failures << " failures\n";
    return Failures ? 1 : 0;
}
