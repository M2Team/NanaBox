#define NOMINMAX
#include "GuestFilesystemHostStatus.h"
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace
{
    using Json = nlohmann::json;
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

    Json Binding(std::string RuntimeId = "3d6cfae5-0295-4ee6-8fe1-565b483ba970",
        std::uint64_t Generation = 7, std::uint64_t CreationTime = 0xfedcba9876543210ull,
        std::uint64_t ProcessId = 7123, bool Ready = true, bool ReadOnly = true,
        std::string Alias = "approved-share")
    {
        return { {"Instance", {{"RuntimeId", std::move(RuntimeId)}, {"Generation", Generation},
                {"ProcessId", ProcessId}, {"ProcessCreationTime", CreationTime}}},
            {"ApprovalRevision", 0x123456789abcdef0ull}, {"Ready", Ready},
            {"ReadOnly", ReadOnly}, {"Alias", std::move(Alias)} };
    }

    void TestBareAndBracedGuid()
    {
        auto Bare = NanaBox::GuestFilesystemStatusFromBinding(Binding());
        auto Braced = NanaBox::GuestFilesystemStatusFromBinding(Binding("{3D6CFAE5-0295-4EE6-8FE1-565B483BA970}"));
        Check(::IsEqualGUID(Bare.Instance.RuntimeId, Braced.Instance.RuntimeId),
            "bare and braced forms bind to the same runtime GUID");
        Check(::IsEqualGUID(Bare.Instance.RuntimeId,
            GUID{0x3d6cfae5,0x0295,0x4ee6,{0x8f,0xe1,0x56,0x5b,0x48,0x3b,0xa9,0x70}}),
            "runtime GUID uses the canonical GUID parser");
        Check(Bare.Instance.Generation == 7 && Bare.Instance.OwnerProcessId == 7123 &&
            Bare.Instance.OwnerCreationTime == 0xfedcba9876543210ull,
            "status preserves runtime generation and process identity");
        Check(Bare.ApprovalRevision == 0x123456789abcdef0ull && Bare.Ready == 1 && Bare.ReadOnly == 1,
            "status preserves approval revision and boolean flags");
        Check(std::wstring(Bare.Alias) == L"approved-share" && Bare.Alias[200] == L'\0',
            "alias is copied and remains null terminated");

        auto MaxValues = Binding("3d6cfae5-0295-4ee6-8fe1-565b483ba970",
            (std::numeric_limits<std::uint64_t>::max)(),
            (std::numeric_limits<std::uint64_t>::max)());
        auto MaxStatus = NanaBox::GuestFilesystemStatusFromBinding(MaxValues);
        Check(MaxStatus.Instance.Generation == (std::numeric_limits<std::uint64_t>::max)() &&
            MaxStatus.Instance.OwnerCreationTime == (std::numeric_limits<std::uint64_t>::max)(),
            "valid unsigned 64-bit identity values are preserved");
    }

    void TestInvalidRuntimeIdentity()
    {
        for (auto const& Id : {std::string(""), std::string("not-a-guid"),
            std::string("3d6cfae5-0295-4ee6-8fe1-565b483ba97"),
            std::string("3d6cfae5_0295_4ee6_8fe1_565b483ba970"),
            std::string("{3d6cfae5-0295-4ee6-8fe1-565b483ba970"),
            std::string("00000000-0000-0000-0000-000000000000")})
            Check(Rejects([&] { (void)NanaBox::GuestFilesystemStatusFromBinding(Binding(Id)); }),
                "invalid or nil runtime GUID is rejected");

        auto ExtraIdentity = Binding();
        ExtraIdentity["Instance"]["Name"] = "extra";
        Check(Rejects([&] { (void)NanaBox::GuestFilesystemStatusFromBinding(ExtraIdentity); }),
            "runtime identity with an extra field is rejected");
        auto MissingIdentityField = Binding();
        MissingIdentityField["Instance"].erase("ProcessCreationTime");
        Check(Rejects([&] { (void)NanaBox::GuestFilesystemStatusFromBinding(MissingIdentityField); }),
            "runtime identity with a missing field is rejected");
        Check(Rejects([&] { (void)NanaBox::GuestFilesystemStatusFromBinding(Json::object()); }),
            "missing status fields are rejected");
        Check(Rejects([&] { (void)NanaBox::GuestFilesystemStatusFromBinding(Json::array()); }),
            "non-object status is rejected");

        for (auto const& Field : {"Generation", "ProcessCreationTime", "ProcessId"})
        {
            auto Zero = Binding();
            Zero["Instance"][Field] = 0;
            Check(Rejects([&] { (void)NanaBox::GuestFilesystemStatusFromBinding(Zero); }),
                "zero runtime identity component is rejected");
            auto WrongType = Binding();
            WrongType["Instance"][Field] = "7";
            Check(Rejects([&] { (void)NanaBox::GuestFilesystemStatusFromBinding(WrongType); }),
                "wrongly typed runtime identity component is rejected");
        }
        auto OverflowPid = Binding();
        OverflowPid["Instance"]["ProcessId"] = static_cast<std::uint64_t>((std::numeric_limits<DWORD>::max)()) + 1;
        Check(Rejects([&] { (void)NanaBox::GuestFilesystemStatusFromBinding(OverflowPid); }),
            "process ID above DWORD range is rejected");
        auto NegativeGeneration = Binding();
        NegativeGeneration["Instance"]["Generation"] = -1;
        Check(Rejects([&] { (void)NanaBox::GuestFilesystemStatusFromBinding(NegativeGeneration); }),
            "negative generation is rejected");
        auto FractionalCreation = Binding();
        FractionalCreation["Instance"]["ProcessCreationTime"] = 1.5;
        Check(Rejects([&] { (void)NanaBox::GuestFilesystemStatusFromBinding(FractionalCreation); }),
            "fractional owner creation time is rejected");
    }

    void TestReadinessRevisionAndAccessMode()
    {
        auto NotReady = Binding(); NotReady["Ready"] = false;
        Check(Rejects([&] { (void)NanaBox::GuestFilesystemStatusFromBinding(NotReady); }),
            "unready runtime is rejected");
        auto WrongReady = Binding(); WrongReady["Ready"] = 1;
        Check(Rejects([&] { (void)NanaBox::GuestFilesystemStatusFromBinding(WrongReady); }),
            "non-boolean readiness flag is rejected");
        auto WrongReadOnly = Binding(); WrongReadOnly["ReadOnly"] = 0;
        Check(Rejects([&] { (void)NanaBox::GuestFilesystemStatusFromBinding(WrongReadOnly); }),
            "non-boolean read-only flag is rejected");
        auto Writable = NanaBox::GuestFilesystemStatusFromBinding(Binding(
            "3d6cfae5-0295-4ee6-8fe1-565b483ba970", 1, 2, 3, true, false));
        Check(Writable.ReadOnly == 0, "writable approval flag is preserved");

        auto ZeroRevision = Binding(); ZeroRevision["ApprovalRevision"] = 0;
        Check(Rejects([&] { (void)NanaBox::GuestFilesystemStatusFromBinding(ZeroRevision); }),
            "zero approval revision is rejected");
        auto NegativeRevision = Binding(); NegativeRevision["ApprovalRevision"] = -1;
        Check(Rejects([&] { (void)NanaBox::GuestFilesystemStatusFromBinding(NegativeRevision); }),
            "negative approval revision is rejected");
        auto WrongRevision = Binding(); WrongRevision["ApprovalRevision"] = 1.5;
        Check(Rejects([&] { (void)NanaBox::GuestFilesystemStatusFromBinding(WrongRevision); }),
            "fractional approval revision is rejected");
        auto MaxRevision = Binding(); MaxRevision["ApprovalRevision"] = (std::numeric_limits<std::uint64_t>::max)();
        auto MaxRevisionStatus = NanaBox::GuestFilesystemStatusFromBinding(MaxRevision);
        Check(MaxRevisionStatus.ApprovalRevision == (std::numeric_limits<std::uint64_t>::max)(),
            "maximum unsigned approval revision is preserved");
    }

    void TestAliasValidation()
    {
        for (auto const& Alias : {std::string(), std::string("bad,name"), std::string("bad;name"),
            std::string("../outside"), std::string("a\\b"), std::string("a/b"),
            std::string("a\0b",3), std::string("bad\xc0\xaf",5)})
            Check(Rejects([&] { (void)NanaBox::GuestFilesystemStatusFromBinding(Binding(
                "3d6cfae5-0295-4ee6-8fe1-565b483ba970",7,11,13,true,true,Alias)); }),
                "empty, unsafe, or invalid UTF-8 alias is rejected");
        Check(Rejects([&] { (void)NanaBox::GuestFilesystemStatusFromBinding(Binding(
            "3d6cfae5-0295-4ee6-8fe1-565b483ba970",7,11,13,true,true,std::string(201,'a'))); }),
            "alias longer than 200 UTF-8 bytes is rejected");
        auto AtLimit = NanaBox::GuestFilesystemStatusFromBinding(Binding(
            "3d6cfae5-0295-4ee6-8fe1-565b483ba970",7,11,13,true,true,std::string(200,'a')));
        Check(std::wstring(AtLimit.Alias).size() == 200, "200-byte alias boundary is accepted");
        auto UnicodeAtLimit = NanaBox::GuestFilesystemStatusFromBinding(Binding(
            "3d6cfae5-0295-4ee6-8fe1-565b483ba970",7,11,13,true,true,std::string(100,'x')));
        Check(std::wstring(UnicodeAtLimit.Alias).size() == 100, "ASCII alias preserves character count");
        std::string UnicodeAlias;
        for (unsigned I=0; I<100; ++I) UnicodeAlias += "\xc3\xa9";
        auto UnicodeAtByteLimit = NanaBox::GuestFilesystemStatusFromBinding(Binding(
            "3d6cfae5-0295-4ee6-8fe1-565b483ba970",7,11,13,true,true,UnicodeAlias));
        Check(std::wstring(UnicodeAtByteLimit.Alias).size() == 100,
            "multibyte alias at 200-byte limit is accepted");
    }
}

int main()
{
    TestBareAndBracedGuid();
    TestInvalidRuntimeIdentity();
    TestReadinessRevisionAndAccessMode();
    TestAliasValidation();
    std::cout << "GuestFilesystemHostStatus checks=" << Checks << " failures=" << Failures << "\n";
    return Failures ? 1 : 0;
}
