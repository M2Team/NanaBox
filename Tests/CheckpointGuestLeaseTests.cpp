#include "CheckpointGuestLease.h"
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

namespace
{
    using Json = nlohmann::json;
    using Clock = std::chrono::steady_clock;
    int Checks = 0;
    int Failures = 0;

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

    constexpr char Epoch[] = "8f7a6b5c-4d3e-4210-9abc-def012345678";
    constexpr char Nonce[] = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    constexpr char Token[] = "abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789";

    Json FreezeReply(std::uint64_t Budget = 15000)
    {
        return {{"Frozen",true},{"Token",Token},{"LeaseMilliseconds",Budget},
            {"Kind","LinuxFilesystemFreeze"},{"RuntimeEpoch",Epoch},{"OperationNonce",Nonce},
            {"ApplicationConsistent",false}};
    }

    Json Status(std::uint64_t Budget = 10000)
    {
        return {{"Frozen",true},{"Token",Token},{"LeaseMilliseconds",Budget},
            {"RuntimeEpoch",Epoch},{"OperationNonce",Nonce}};
    }

    void TestIdentityAndSerialization()
    {
        Check(Rejects([] { NanaBox::CheckpointGuestLease("00000000-0000-0000-0000-000000000000", Nonce); }),
            "zero runtime epoch is rejected");
        Check(Rejects([] { NanaBox::CheckpointGuestLease("8F7A6B5C-4D3E-4210-9ABC-DEF012345678", Nonce); }),
            "noncanonical uppercase runtime epoch is rejected");
        Check(Rejects([] { NanaBox::CheckpointGuestLease("8f7a6b5c4d3e42109abcdef012345678", Nonce); }),
            "runtime epoch without canonical separators is rejected");
        Check(Rejects([] { NanaBox::CheckpointGuestLease(Epoch, "xyz"); }),
            "malformed operation nonce is rejected");

        NanaBox::CheckpointGuestLease Lease(Epoch, Nonce);
        Check(Lease.OriginalEpoch() == Epoch && Lease.Nonce() == Nonce,
            "lease preserves the caller's exact epoch and nonce");
        Check(Lease.FreezeSettings() == Json{{"RuntimeEpoch",Epoch},{"OperationNonce",Nonce}},
            "freeze request contains only the exact binding fields");
        Check(Rejects([&] { (void)Lease.ThawSettings(); }),
            "thaw settings are unavailable before a validated freeze token");
    }

    void TestFreezeAcceptanceAndBinding()
    {
        NanaBox::CheckpointGuestLease Lease(Epoch, Nonce);
        auto Start = Clock::now();
        Lease.AcceptFreeze(FreezeReply(), Start);
        Check(Lease.Token() == Token, "validated freeze token is retained for thaw");
        auto Thaw = Lease.ThawSettings();
        Check(Thaw == Json{{"RuntimeEpoch",Epoch},{"OperationNonce",Nonce},{"Token",Token}},
            "thaw request binds token, epoch, and nonce");
        Check(Rejects([&] { Lease.RequireCutBudget(); }),
            "a fresh freeze requires an active status confirmation before the cut");
        Lease.AcceptActiveStatus(Status(), Clock::now());
        Lease.RequireCutBudget();

        auto WrongEpoch = Status(); WrongEpoch["RuntimeEpoch"] = "11111111-2222-4333-8444-555555555555";
        Check(Rejects([&] { Lease.AcceptActiveStatus(WrongEpoch, Clock::now()); }),
            "active status with a different runtime epoch is rejected");
        auto WrongNonce = Status(); WrongNonce["OperationNonce"] = std::string(64, '1');
        Check(Rejects([&] { Lease.AcceptActiveStatus(WrongNonce, Clock::now()); }),
            "active status with a different operation nonce is rejected");
        auto WrongToken = Status(); WrongToken["Token"] = std::string(64, '1');
        Check(Rejects([&] { Lease.AcceptActiveStatus(WrongToken, Clock::now()); }),
            "active status with a different token is rejected");

        Check(Rejects([&] { Lease.AcceptFreeze(FreezeReply(), Clock::now()); }),
            "a lease object cannot accept a second freeze operation");
        Check(Rejects([&] { Lease.AcceptThaw(Json{{"Thawed",false}}); }),
            "unconfirmed thaw is rejected");
        Lease.AcceptThaw(Json{{"Thawed",true}});
        Check(Rejects([&] { Lease.RequireCutBudget(); }),
            "cut budget cannot be used after thaw confirmation");
    }

    void TestLeaseBudgetAndThawRecovery()
    {
        auto RejectFreeze = [](Json const& Reply, Clock::time_point Started)
        {
            return Rejects([&]
            {
                NanaBox::CheckpointGuestLease Invalid(Epoch, Nonce);
                Invalid.AcceptFreeze(Reply, Started);
            });
        };
        NanaBox::CheckpointGuestLease TooLate(Epoch, Nonce);
        auto ExpiredStart = Clock::now() - std::chrono::seconds(2);
        Check(Rejects([&] { TooLate.AcceptFreeze(FreezeReply(1000), ExpiredStart); }),
            "freeze reply that misses the 500ms cut margin is rejected");
        Check(TooLate.Token() == Token,
            "validated token is retained when the freeze reply arrives too late");
        Check(TooLate.ThawSettings().at("Token") == Token,
            "late confirmation still permits a finally-thaw request");

        Check(RejectFreeze(FreezeReply(999), Clock::now()), "lease below the 1000ms minimum is rejected");
        Check(RejectFreeze(FreezeReply(15001), Clock::now()), "lease above the 15000ms maximum is rejected");
        auto InvalidToken = FreezeReply(); InvalidToken["Token"] = "not-a-token";
        Check(RejectFreeze(InvalidToken, Clock::now()), "malformed freeze token is rejected");
        auto WrongKind = FreezeReply(); WrongKind["Kind"] = "WindowsVss";
        Check(RejectFreeze(WrongKind, Clock::now()), "unsupported consistency kind is rejected");
        auto NotFrozen = FreezeReply(); NotFrozen["Frozen"] = false;
        Check(RejectFreeze(NotFrozen, Clock::now()), "unconfirmed freeze is rejected");
    }

    void TestStatusOnlyShortensDeadline()
    {
        auto Start = Clock::now();
        NanaBox::CheckpointGuestLease Lease(Epoch, Nonce);
        Lease.AcceptFreeze(FreezeReply(12000), Start);

        // A future timestamp with a full lease must not extend the original
        // host deadline; this assertion requires enough budget at the original
        // start but rejects a later status whose shortened deadline is stale.
        auto OldStatus = Status(1000);
        Check(Rejects([&] { Lease.AcceptActiveStatus(OldStatus, Start - std::chrono::seconds(2)); }),
            "status response can shorten the lease deadline");

        NanaBox::CheckpointGuestLease NonRenewable(Epoch, Nonce);
        auto SecondStart = Clock::now();
        NonRenewable.AcceptFreeze(FreezeReply(1500), SecondStart - std::chrono::milliseconds(500));
        NonRenewable.AcceptActiveStatus(Status(15000), Clock::now() + std::chrono::hours(24));
        std::this_thread::sleep_for(std::chrono::milliseconds(600));
        Check(Rejects([&] { NonRenewable.RequireCutBudget(); }),
            "a later status cannot renew a lease whose original deadline is near");
    }
}

int main()
{
    try
    {
        TestIdentityAndSerialization();
        TestFreezeAcceptanceAndBinding();
        TestLeaseBudgetAndThawRecovery();
        TestStatusOnlyShortensDeadline();
    }
    catch (std::exception const& Error)
    {
        ++Failures;
        std::cerr << "UNEXPECTED: " << Error.what() << "\n";
    }
    std::cout << "CheckpointGuestLease checks=" << Checks << " failures=" << Failures << "\n";
    return Failures ? 1 : 0;
}
