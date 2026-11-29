// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/GuestFilesystemAccessSettings.h"

#include <functional>
#include <iostream>
#include <string>
#include <vector>

namespace
{
    using nlohmann::json;
    int Failures = 0;
    int Cases = 0;

    void Check(bool Condition, std::string const& Label)
    {
        ++Cases;
        if (!Condition)
        {
            ++Failures;
            std::cerr << "FAIL: " << Label << '\n';
        }
    }

    void CheckInvalid(std::string const& Label, std::function<void()> const& Operation)
    {
        bool Threw = false;
        try { Operation(); }
        catch (std::exception const&) { Threw = true; }
        Check(Threw, Label);
    }

    void CheckAcceptedSid(std::string const& Sid, std::string const& Label)
    {
        Check(NanaBox::IsGuestFilesystemAccountSid(Sid), Label);
    }

    void CheckRejectedSid(std::string const& Sid, std::string const& Label)
    {
        Check(!NanaBox::IsGuestFilesystemAccountSid(Sid), Label);
    }

    void TestDefaultsAndStrictJson()
    {
        auto Defaults = NanaBox::ToGuestFilesystemAccess(json::object());
        Check(!Defaults.Enabled, "configuration defaults disabled");
        Check(Defaults.ReadOnly, "configuration defaults read-only");
        Check(Defaults.Alias.empty() && Defaults.AuthorizedUserSids.empty(), "configuration defaults have no alias or principals");

        CheckInvalid("null setting object rejected", [] { NanaBox::ToGuestFilesystemAccess(nullptr); });
        CheckInvalid("array setting object rejected", [] { NanaBox::ToGuestFilesystemAccess(json::array()); });
        CheckInvalid("unknown key rejected", [] { NanaBox::ToGuestFilesystemAccess({{"Enabled", false}, {"Unknown", true}}); });
        CheckInvalid("Enabled string rejected", [] { NanaBox::ToGuestFilesystemAccess({{"Enabled", "false"}}); });
        CheckInvalid("ReadOnly integer rejected", [] { NanaBox::ToGuestFilesystemAccess({{"ReadOnly", 1}}); });
        CheckInvalid("ReadOnly null rejected", [] { NanaBox::ToGuestFilesystemAccess({{"ReadOnly", nullptr}}); });
        CheckInvalid("Alias non-string rejected", [] { NanaBox::ToGuestFilesystemAccess({{"Alias", 4}}); });
        CheckInvalid("AuthorizedUserSids string rejected", [] { NanaBox::ToGuestFilesystemAccess({{"AuthorizedUserSids", "S-1-5-21-1-2-3-4"}}); });
        CheckInvalid("AuthorizedUserSids null rejected", [] { NanaBox::ToGuestFilesystemAccess({{"AuthorizedUserSids", nullptr}}); });
        CheckInvalid("AuthorizedUserSids non-string member rejected", [] { NanaBox::ToGuestFilesystemAccess({{"AuthorizedUserSids", json::array({"S-1-5-21-1-2-3-4", 5})}}); });

        json TooMany = json::object();
        TooMany["AuthorizedUserSids"] = json::array();
        for (unsigned Index = 0; Index < 65; ++Index) TooMany["AuthorizedUserSids"].push_back("S-1-5-21-1-2-3-" + std::to_string(Index));
        CheckInvalid("more than 64 SID entries rejected", [&] { NanaBox::ToGuestFilesystemAccess(TooMany); });
    }

    void TestEnabledRequirements()
    {
        constexpr char Sid[] = "S-1-5-21-111-222-333-1001";
        CheckInvalid("enabled requires alias", [] {
            NanaBox::ToGuestFilesystemAccess({{"Enabled", true}, {"AuthorizedUserSids", json::array({"S-1-5-21-1-2-3-4"})}});
        });
        CheckInvalid("enabled requires explicit user SID", [] {
            NanaBox::ToGuestFilesystemAccess({{"Enabled", true}, {"Alias", "GuestFiles"}});
        });
        CheckInvalid("enabled requires nonempty alias", [=] {
            NanaBox::ToGuestFilesystemAccess({{"Enabled", true}, {"Alias", ""}, {"AuthorizedUserSids", json::array({Sid})}});
        });
        CheckInvalid("enabled requires nonempty user list", [] {
            NanaBox::ToGuestFilesystemAccess({{"Enabled", true}, {"Alias", "GuestFiles"}, {"AuthorizedUserSids", json::array()}});
        });
        auto Enabled = NanaBox::ToGuestFilesystemAccess({{"Enabled", true}, {"Alias", "GuestFiles"}, {"AuthorizedUserSids", json::array({Sid})}});
        Check(Enabled.Enabled && Enabled.ReadOnly, "enabled configuration remains read-only by default");
        auto Writable = NanaBox::ToGuestFilesystemAccess({{"Enabled", true}, {"ReadOnly", false}, {"Alias", "GuestFiles"}, {"AuthorizedUserSids", json::array({Sid})}});
        Check(Writable.Enabled && !Writable.ReadOnly, "explicit boolean read-write preference is parsed");
    }

    void TestSidSyntaxAndBounds()
    {
        CheckAcceptedSid("S-1-5-21-111-222-333-1001", "canonical Windows account SID accepted");
        CheckAcceptedSid("S-1-12-1-321-654-987-123", "canonical Entra account SID accepted");
        CheckAcceptedSid("S-1-5-21-4294967295-0-0-4294967295", "uint32 maximum SID subauthorities accepted");
        CheckAcceptedSid("S-1-12-1-4294967295-4294967295-4294967295-4294967295", "Entra SID uint32 maximum accepted");

        CheckRejectedSid("", "empty SID rejected");
        CheckRejectedSid("S-1-5-21-01-2-3-4", "noncanonical leading zero rejected");
        CheckRejectedSid("S-1-5-21-4294967296-2-3-4", "uint32 overflow rejected");
        CheckRejectedSid("S-1-5-21-10000000000-2-3-4", "SID subauthority longer than uint32 rejected");
        CheckRejectedSid("S-1-5-21-1-2-3", "SID with too few subauthorities rejected");
        CheckRejectedSid("S-1-5-21-1-2-3-4-5", "SID with extra subauthority rejected");
        CheckRejectedSid("S-1-12-1-1-2-x-4", "nonnumeric SID subauthority rejected");
        CheckRejectedSid("S-1-5-22-1-2-3-4", "unsupported authority prefix rejected");

        CheckRejectedSid("S-1-1-0", "Everyone group SID rejected");
        CheckRejectedSid("S-1-5-18", "Local System SID rejected");
        CheckRejectedSid("S-1-5-11", "Authenticated Users group SID rejected");
        CheckRejectedSid("S-1-5-32-544", "Administrators group SID rejected");
        CheckRejectedSid("S-1-5-32-545", "Users group SID rejected");
        CheckRejectedSid("S-1-5-32-546", "Guests group SID rejected");
    }

    void TestAliasValidation()
    {
        auto WithAlias = [](std::string Alias) {
            return json{{"Enabled", false}, {"Alias", std::move(Alias)}};
        };
        Check(NanaBox::ToGuestFilesystemAccess(WithAlias("GuestFiles")).Alias == "GuestFiles", "ordinary alias accepted");
        Check(NanaBox::ToGuestFilesystemAccess(WithAlias("文件共享")).Alias == "文件共享", "valid UTF-8 alias accepted");
        Check(NanaBox::ToGuestFilesystemAccess(WithAlias(std::string(197, 'a') + "界")).Alias.size() == 200, "exact 200 UTF-8 byte alias accepted");
        CheckInvalid("201 UTF-8 byte alias rejected", [&] { NanaBox::ToGuestFilesystemAccess(WithAlias(std::string(198, 'a') + "界")); });
        CheckInvalid("invalid UTF-8 alias rejected", [&] { NanaBox::ToGuestFilesystemAccess(WithAlias(std::string("\xC3\x28", 2))); });
        for (auto const& Alias : {"bad,name", "bad;name", "bad/name", "bad\\name", "CON", "con.txt", "NUL", "COM1", "LPT9", ".", "..", "trailing.", "trailing "})
            CheckInvalid(std::string("unsafe alias rejected: ") + Alias, [&] { NanaBox::ToGuestFilesystemAccess(WithAlias(Alias)); });
    }

    void TestSortingDeduplicationRoundTrip()
    {
        constexpr char First[] = "S-1-5-21-100-200-300-400";
        constexpr char Second[] = "S-1-12-1-10-20-30-40";
        auto Parsed = NanaBox::ToGuestFilesystemAccess({{"Enabled", true}, {"ReadOnly", true}, {"Alias", "GuestFiles"},
            {"AuthorizedUserSids", json::array({Second, First, First})}});
        Check(Parsed.AuthorizedUserSids == std::vector<std::string>({Second, First}), "input SID list is sorted and deduplicated");
        auto Serialized = NanaBox::FromGuestFilesystemAccess(Parsed);
        Check(Serialized.at("AuthorizedUserSids") == json::array({Second, First}), "serialized SID list is canonical");
        auto RoundTrip = NanaBox::ToGuestFilesystemAccess(Serialized);
        Check(RoundTrip.Enabled == Parsed.Enabled && RoundTrip.ReadOnly == Parsed.ReadOnly &&
            RoundTrip.Alias == Parsed.Alias && RoundTrip.AuthorizedUserSids == Parsed.AuthorizedUserSids,
            "settings survive canonical JSON round-trip");
    }
}

int main()
{
    TestDefaultsAndStrictJson();
    TestEnabledRequirements();
    TestSidSyntaxAndBounds();
    TestAliasValidation();
    TestSortingDeduplicationRoundTrip();
    std::cout << Cases << " GuestFilesystemAccess settings checks; " << Failures << " failed\n";
    return Failures == 0 ? 0 : 1;
}
