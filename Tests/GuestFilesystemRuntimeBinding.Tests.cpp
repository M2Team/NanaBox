#define NOMINMAX
#include "GuestFilesystemRuntimeBinding.h"
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace
{
    using Json = nlohmann::json;
    int Checks = 0;
    int Failures = 0;
    constexpr char UserSid[] = "S-1-5-21-111111111-222222222-333333333-1001";
    constexpr std::uint64_t High = 0xfedcba9876543210ull;

    void Check(bool Condition, char const* Name)
    {
        ++Checks;
        if (Condition) return;
        ++Failures;
        std::cerr << "FAIL: " << Name << "\n";
    }

    template<class Action>
    bool Rejects(Action&& Operation)
    {
        try { Operation(); }
        catch (...) { return true; }
        return false;
    }

    Json Approval(Json Access = Json{
        {"Enabled", true}, {"ReadOnly", false}, {"Alias", "approved-share"},
        {"AuthorizedUserSids", Json::array({UserSid})}})
    {
        return {{"Revision", High}, {"Access", std::move(Access)}};
    }

    Json Status(std::string RuntimeId = "3d6cfae5-0295-4ee6-8fe1-565b483ba970")
    {
        return {{"Success", true}, {"State", "Running"}, {"RestartPending", false},
            {"RuntimeId", std::move(RuntimeId)}, {"ProcessId", 7123},
            {"ProcessCreationTime", High - 1}, {"Generation", High}};
    }

    Json Entry(Json ApprovalValue = Approval())
    {
        return {{"Id", "managed-instance-1"}, {"Name", "approved-config"},
            {"SnapshotPath", "C:\\synthetic\\managed-instance.7b"},
            {"GuestFilesystemApproval", std::move(ApprovalValue)}};
    }

    void TestApprovedIdentityAndUInt64Fields()
    {
        NanaBox::RuntimeControlOwner Owner{7123, High - 1};
        auto Input = Status();
        // These untrusted-looking fields are deliberately ignored. Access mode
        // and alias must come from the protected approval object only.
        Input["ReadOnly"] = true;
        Input["Alias"] = "status-supplied-alias";
        auto Result = NanaBox::BindGuestFilesystemRuntime(Approval(), Input, Owner, UserSid);
        Check(Result.at("Ready").get<bool>(), "approved runtime binding is ready");
        Check(Result.at("ApprovalRevision").get<std::uint64_t>() == High,
            "approval revision preserves a high uint64 value");
        Check(Result.at("Instance").at("ProcessCreationTime").get<std::uint64_t>() == High - 1,
            "owner creation time preserves a high uint64 value");
        Check(Result.at("Instance").at("Generation").get<std::uint64_t>() == High,
            "runtime generation preserves a high uint64 value");
        Check(Result.at("Instance").at("ProcessId").get<unsigned long>() == Owner.ProcessId,
            "runtime PID matches the pinned owner");
        Check(!Result.at("ReadOnly").get<bool>() && Result.at("Alias") == "approved-share",
            "read-only mode and alias come from protected approval, not status fields");
    }

    void TestMissingMalformedAndDisabledApproval()
    {
        NanaBox::RuntimeControlOwner Owner{7123, High - 1};
        auto GoodStatus = Status();
        Check(Rejects([&] { (void)NanaBox::BindGuestFilesystemRuntime(nullptr, GoodStatus, Owner, UserSid); }),
            "missing approval is rejected");
        Check(Rejects([&] { (void)NanaBox::BindGuestFilesystemRuntime(Json{{"Revision", 1}}, GoodStatus, Owner, UserSid); }),
            "approval missing its access object is rejected");
        auto ExtraApproval = Approval(); ExtraApproval["Unexpected"] = true;
        Check(Rejects([&] { (void)NanaBox::BindGuestFilesystemRuntime(ExtraApproval, GoodStatus, Owner, UserSid); }),
            "approval with an unexpected field is rejected");
        Check(Rejects([&] { (void)NanaBox::BindGuestFilesystemRuntime(Approval(), GoodStatus, Owner, "S-1-5-32-545"); }),
            "unauthorized or broad-group SID is rejected");
        Check(Rejects([&] { (void)NanaBox::BindGuestFilesystemRuntime(Approval(), GoodStatus, Owner,
            "S-1-5-21-111111111-222222222-333333333-1002"); }),
            "valid but unapproved account SID is rejected");
        auto Disabled = Approval(Json{{"Enabled", false}, {"ReadOnly", true}, {"Alias", ""}, {"AuthorizedUserSids", Json::array()}});
        Check(Rejects([&] { (void)NanaBox::BindGuestFilesystemRuntime(Disabled, GoodStatus, Owner, UserSid); }),
            "disabled guest filesystem approval is rejected");
        auto ZeroRevision = Approval(); ZeroRevision["Revision"] = 0;
        Check(Rejects([&] { (void)NanaBox::BindGuestFilesystemRuntime(ZeroRevision, GoodStatus, Owner, UserSid); }),
            "zero approval revision is rejected");
    }

    void TestRuntimeReadinessAndPinnedOwner()
    {
        NanaBox::RuntimeControlOwner Owner{7123, High - 1};
        auto Paused = Status(); Paused["State"] = "Paused";
        Check(Rejects([&] { (void)NanaBox::BindGuestFilesystemRuntime(Approval(), Paused, Owner, UserSid); }),
            "paused runtime is rejected");
        auto Stopping = Status(); Stopping["State"] = "Stopping";
        Check(Rejects([&] { (void)NanaBox::BindGuestFilesystemRuntime(Approval(), Stopping, Owner, UserSid); }),
            "stopping runtime is rejected");
        auto Restarting = Status(); Restarting["RestartPending"] = true;
        Check(Rejects([&] { (void)NanaBox::BindGuestFilesystemRuntime(Approval(), Restarting, Owner, UserSid); }),
            "restart-pending runtime is rejected");
        auto Failed = Status(); Failed["Success"] = false;
        Check(Rejects([&] { (void)NanaBox::BindGuestFilesystemRuntime(Approval(), Failed, Owner, UserSid); }),
            "false status success flag is rejected");
        auto WrongPid = Status(); WrongPid["ProcessId"] = Owner.ProcessId + 1;
        Check(Rejects([&] { (void)NanaBox::BindGuestFilesystemRuntime(Approval(), WrongPid, Owner, UserSid); }),
            "status PID different from pinned owner is rejected");
        auto WrongCreation = Status(); WrongCreation["ProcessCreationTime"] = High;
        Check(Rejects([&] { (void)NanaBox::BindGuestFilesystemRuntime(Approval(), WrongCreation, Owner, UserSid); }),
            "status creation time different from pinned owner is rejected");
        NanaBox::RuntimeControlOwner InvalidOwner{};
        Check(Rejects([&] { (void)NanaBox::BindGuestFilesystemRuntime(Approval(), Status(), InvalidOwner, UserSid); }),
            "zero pinned owner identity is rejected");
    }

    void TestInvalidRuntimeIdentity()
    {
        NanaBox::RuntimeControlOwner Owner{7123, High - 1};
        auto ZeroGuid = Status("00000000-0000-0000-0000-000000000000");
        Check(Rejects([&] { (void)NanaBox::BindGuestFilesystemRuntime(Approval(), ZeroGuid, Owner, UserSid); }),
            "zero runtime GUID is rejected");
        auto MalformedGuid = Status("not-a-guid");
        Check(Rejects([&] { (void)NanaBox::BindGuestFilesystemRuntime(Approval(), MalformedGuid, Owner, UserSid); }),
            "malformed runtime GUID is rejected");
        auto ZeroGeneration = Status(); ZeroGeneration["Generation"] = 0;
        Check(Rejects([&] { (void)NanaBox::BindGuestFilesystemRuntime(Approval(), ZeroGeneration, Owner, UserSid); }),
            "zero runtime generation is rejected");
        auto Parent = Status("a42e7cda-d03f-480c-9cc2-a4deb8a37878");
        Check(Rejects([&] { (void)NanaBox::BindGuestFilesystemRuntime(Approval(), Parent, Owner, UserSid); }),
            "special parent runtime GUID is rejected");
        auto Any = Status("ffffffff-ffff-ffff-ffff-ffffffffffff");
        Check(Rejects([&] { (void)NanaBox::BindGuestFilesystemRuntime(Approval(), Any, Owner, UserSid); }),
            "wildcard runtime GUID is rejected");
    }

    void TestConfirmSuccessAndApprovalChanges()
    {
        NanaBox::RuntimeControlOwner Owner{7123, High - 1};
        auto ProtectedEntry = Entry();
        auto Bound = NanaBox::BindGuestFilesystemRuntime(ProtectedEntry.at("GuestFilesystemApproval"), Status(), Owner, UserSid);
        int StatusReads = 0, EntryReads = 0;
        auto Confirmed = NanaBox::ConfirmGuestFilesystemRuntime(ProtectedEntry, Bound, Owner, UserSid,
            [&] { ++StatusReads; return Status(); }, [&] { ++EntryReads; return ProtectedEntry; });
        Check(Confirmed == Bound && StatusReads == 1 && EntryReads == 1,
            "matching final status and protected catalog entry confirm successfully");

        std::vector<std::pair<char const*, std::function<void(Json&)>>> Mutations{
            {"revoked approval", [](Json& Value) { Value["Access"]["Enabled"] = false; }},
            {"new approval revision", [](Json& Value) { Value["Revision"] = High + 1; }},
            {"read-only mode change", [](Json& Value) { Value["Access"]["ReadOnly"] = true; }},
            {"alias change", [](Json& Value) { Value["Access"]["Alias"] = "different-share"; }}
        };
        for (auto const& Mutation : Mutations)
        {
            auto Current = ProtectedEntry;
            bool Rejected = Rejects([&]
            {
                (void)NanaBox::ConfirmGuestFilesystemRuntime(ProtectedEntry, Bound, Owner, UserSid,
                    [&]
                    {
                        Mutation.second(Current["GuestFilesystemApproval"]);
                        return Status();
                    },
                    [&] { return Current; });
            });
            Check(Rejected, (std::string("status-time ") + Mutation.first + " is rejected by final reread").c_str());
        }
    }

    void TestConfirmConfigurationAndEpochChanges()
    {
        NanaBox::RuntimeControlOwner Owner{7123, High - 1};
        auto ProtectedEntry = Entry();
        auto Bound = NanaBox::BindGuestFilesystemRuntime(ProtectedEntry.at("GuestFilesystemApproval"), Status(), Owner, UserSid);
        std::vector<std::pair<char const*, char const*>> Fields{
            {"Id", "different-id"}, {"Name", "different-name"},
            {"SnapshotPath", "C:\\synthetic\\other.7b"}
        };
        for (auto const& Field : Fields)
        {
            auto Current = ProtectedEntry;
            bool Rejected = Rejects([&]
            {
                (void)NanaBox::ConfirmGuestFilesystemRuntime(ProtectedEntry, Bound, Owner, UserSid,
                    [&] { return Status(); }, [&] { Current[Field.first] = Field.second; return Current; });
            });
            Check(Rejected, (std::string("final protected entry ") + Field.first + " change is rejected").c_str());
        }

        auto NewEpoch = Status(); NewEpoch["Generation"] = High - 1;
        int EntryReads = 0;
        Check(Rejects([&]
        {
            (void)NanaBox::ConfirmGuestFilesystemRuntime(ProtectedEntry, Bound, Owner, UserSid,
                [&] { return NewEpoch; }, [&] { ++EntryReads; return ProtectedEntry; });
        }), "final runtime epoch change is rejected");
        Check(EntryReads == 0, "catalog is not reread after a mismatched final runtime epoch");

        auto DifferentRuntime = Status("3d6cfae5-0295-4ee6-8fe1-565b483ba971");
        Check(Rejects([&]
        {
            (void)NanaBox::ConfirmGuestFilesystemRuntime(ProtectedEntry, Bound, Owner, UserSid,
                [&] { return DifferentRuntime; }, [&] { ++EntryReads; return ProtectedEntry; });
        }), "final runtime ID change is rejected");
        Check(EntryReads == 0, "catalog is not reread after a changed final runtime ID");
    }

    void TestConfirmReadersFailClosed()
    {
        NanaBox::RuntimeControlOwner Owner{7123, High - 1};
        auto ProtectedEntry = Entry();
        auto Bound = NanaBox::BindGuestFilesystemRuntime(ProtectedEntry.at("GuestFilesystemApproval"), Status(), Owner, UserSid);
        int EntryReads = 0;
        Check(Rejects([&]
        {
            (void)NanaBox::ConfirmGuestFilesystemRuntime(ProtectedEntry, Bound, Owner, UserSid,
                std::function<Json()>{}, [&] { ++EntryReads; return ProtectedEntry; });
        }), "missing status reader is rejected");
        Check(Rejects([&]
        {
            (void)NanaBox::ConfirmGuestFilesystemRuntime(ProtectedEntry, Bound, Owner, UserSid,
                [&] { return Status(); }, std::function<Json()>{});
        }), "missing entry reader is rejected");
        Check(Rejects([&]
        {
            (void)NanaBox::ConfirmGuestFilesystemRuntime(ProtectedEntry, Bound, Owner, UserSid,
                []() -> Json { throw std::runtime_error("synthetic status reader failure"); },
                [&] { ++EntryReads; return ProtectedEntry; });
        }), "status reader failure is rejected");
        Check(EntryReads == 0, "catalog is not reread when status reader fails");
        auto Paused = Status(); Paused["State"] = "Paused";
        Check(Rejects([&]
        {
            (void)NanaBox::ConfirmGuestFilesystemRuntime(ProtectedEntry, Bound, Owner, UserSid,
                [&] { return Paused; }, [&] { ++EntryReads; return ProtectedEntry; });
        }), "unready final status is rejected");
        Check(EntryReads == 0, "catalog is not reread after unready final status");
        Check(Rejects([&]
        {
            (void)NanaBox::ConfirmGuestFilesystemRuntime(ProtectedEntry, Bound, Owner, UserSid,
                [&] { return Status(); }, []() -> Json { throw std::runtime_error("synthetic entry reader failure"); });
        }), "protected catalog reader failure is rejected");
    }
}

int wmain()
{
    TestApprovedIdentityAndUInt64Fields();
    TestMissingMalformedAndDisabledApproval();
    TestRuntimeReadinessAndPinnedOwner();
    TestInvalidRuntimeIdentity();
    TestConfirmSuccessAndApprovalChanges();
    TestConfirmConfigurationAndEpochChanges();
    TestConfirmReadersFailClosed();
    if (Failures)
    {
        std::cerr << Failures << " of " << Checks << " checks failed.\n";
        return 1;
    }
    std::cout << Checks << " synthetic GuestFilesystem runtime binding checks passed; no VM, UAC, service, or host operation was used.\n";
    return 0;
}
