// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/NanaBox.Configuration.Parser.h"

#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>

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

    void CheckRejected(std::string const& Label, std::function<void()> const& Operation)
    {
        bool Threw = false;
        try { Operation(); }
        catch (std::exception const&) { Threw = true; }
        Check(Threw, Label);
    }

    json MinimalConfiguration()
    {
        // Parse the fixture as a .7b file would be parsed, so nonnegative
        // integer tokens use the same unsigned JSON representation.
        return json::parse(R"({"Version":1,"GuestType":"Linux","Name":"ParserRoundTrip","ProcessorCount":1,"MemorySize":512})");
    }

    void TestLegacyDefaultsDoNotEmitPreferences()
    {
        auto Parsed = NanaBox::ToVirtualMachineConfiguration(MinimalConfiguration());
        Check(Parsed.Version == 1, "legacy configuration version remains one");
        Check(!Parsed.GuestFilesystemAccess.Enabled && Parsed.GuestFilesystemAccess.ReadOnly &&
            Parsed.GuestFilesystemAccess.Alias.empty() && Parsed.GuestFilesystemAccess.AuthorizedUserSids.empty(),
            "parser applies disabled and read-only defaults");
        auto Serialized = NanaBox::FromVirtualMachineConfiguration(Parsed);
        Check(Serialized.value("Version", 0u) == 1, "legacy version survives serialization");
        Check(!Serialized.contains("GuestFilesystemAccess"), "default preferences are omitted from legacy output");
    }

    void TestPreferencesSurviveNativeParserRoundTrip()
    {
        auto Input = MinimalConfiguration();
        Input["GuestFilesystemAccess"] = {
            {"Enabled", true},
            {"ReadOnly", false},
            {"Alias", "GuestFiles"},
            {"AuthorizedUserSids", json::array({
                "S-1-5-21-111-222-333-1001",
                "S-1-12-1-321-654-987-123",
                "S-1-5-21-111-222-333-1001"
            })}
        };
        auto Parsed = NanaBox::ToVirtualMachineConfiguration(Input);
        Check(Parsed.GuestFilesystemAccess.Enabled, "native parser reads Enabled");
        Check(!Parsed.GuestFilesystemAccess.ReadOnly, "native parser reads ReadOnly");
        Check(Parsed.GuestFilesystemAccess.Alias == "GuestFiles", "native parser reads Alias");
        Check(Parsed.GuestFilesystemAccess.AuthorizedUserSids == std::vector<std::string>({
            "S-1-12-1-321-654-987-123", "S-1-5-21-111-222-333-1001"
        }), "native parser canonicalizes and deduplicates SIDs");

        auto Serialized = NanaBox::FromVirtualMachineConfiguration(Parsed);
        Check(Serialized.contains("GuestFilesystemAccess"), "nondefault preferences are serialized");
        auto const& Access = Serialized.at("GuestFilesystemAccess");
        Check(Access.at("Enabled") == true, "serialized Enabled retained");
        Check(Access.at("ReadOnly") == false, "serialized ReadOnly retained");
        Check(Access.at("Alias") == "GuestFiles", "serialized alias retained");
        Check(Access.at("AuthorizedUserSids") == json::array({
            "S-1-12-1-321-654-987-123", "S-1-5-21-111-222-333-1001"
        }), "serialized users remain canonical");

        auto Reparsed = NanaBox::ToVirtualMachineConfiguration(Serialized);
        auto Reserialized = NanaBox::FromVirtualMachineConfiguration(Reparsed);
        Check(Reserialized.at("GuestFilesystemAccess") == Access, "native parser JSON round-trip is stable");
    }

    void TestNativeParserRejectsInvalidPreferences()
    {
        const json ValidUsers = json::array({"S-1-5-21-111-222-333-1001"});
        for (auto const& Access : {
            json(nullptr),
            json::array(),
            json{{"Enabled", "true"}},
            json{{"ReadOnly", 0}},
            json{{"Unknown", false}},
            json{{"Enabled", true}, {"Alias", "GuestFiles"}},
            json{{"Enabled", true}, {"AuthorizedUserSids", ValidUsers}},
            json{{"Enabled", true}, {"Alias", "GuestFiles"}, {"AuthorizedUserSids", json::array()}},
            json{{"Enabled", true}, {"Alias", "GuestFiles"}, {"AuthorizedUserSids", json::array({"S-1-1-0"})}},
            json{{"Enabled", false}, {"Alias", "CON"}}
        })
        {
            auto Input = MinimalConfiguration();
            Input["GuestFilesystemAccess"] = Access;
            CheckRejected("NativeParser rejects invalid guest filesystem preferences", [&] {
                NanaBox::ToVirtualMachineConfiguration(Input);
            });
        }

        auto InvalidModel = NanaBox::ToVirtualMachineConfiguration(MinimalConfiguration());
        InvalidModel.GuestFilesystemAccess.Enabled = true;
        CheckRejected("NativeParser serializer rejects enabled access without explicit users", [&] {
            NanaBox::FromVirtualMachineConfiguration(InvalidModel);
        });
    }
}

int main()
{
    TestLegacyDefaultsDoNotEmitPreferences();
    TestPreferencesSurviveNativeParserRoundTrip();
    TestNativeParserRejectsInvalidPreferences();
    std::cout << Cases << " NativeParser GuestFilesystemAccess checks; " << Failures << " failed\n";
    return Failures == 0 ? 0 : 1;
}
