// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "../NanaBox/GuestFilesystemManagement.h"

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
    constexpr auto ConfigPath = L"C:\\NanaBoxTest\\Machines\\one.7b";
    constexpr auto ManagedId = "11111111-2222-4333-8444-555555555555";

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

    std::string Utf8(std::wstring const& value)
    {
        auto count = ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
            static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
        if (!count) throw std::runtime_error("test path conversion failed");
        std::string result(count, '\0');
        if (::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
            static_cast<int>(value.size()), result.data(), count, nullptr, nullptr) != count)
            throw std::runtime_error("test path conversion failed");
        return result;
    }

    NanaBox::GuestFilesystemAccessConfiguration EnabledAccess()
    {
        NanaBox::GuestFilesystemAccessConfiguration value;
        value.Enabled = true;
        value.ReadOnly = true;
        value.Alias = "GuestFilesTest";
        value.AuthorizedUserSids = {"S-1-5-21-111-222-333-1001"};
        return value;
    }

    json Entry(std::wstring const& path, std::string id = ManagedId,
        std::string name = "Synthetic VM", json approval = nullptr)
    {
        json result = {{"Id", std::move(id)}, {"Name", std::move(name)}, {"SourcePath", Utf8(path)}};
        if (!approval.is_null()) result["GuestFilesystemApproval"] = std::move(approval);
        return result;
    }

    json Catalog(json machines)
    {
        return {{"Success", true}, {"Machines", std::move(machines)}};
    }

    json Approval(std::uint64_t revision, json access)
    {
        return {{"Revision", revision}, {"Access", std::move(access)}};
    }

    NanaBox::GuestFilesystemApprovalSelection Select(json const& catalog,
        std::wstring const& path = ConfigPath)
    {
        return NanaBox::SelectGuestFilesystemApproval(catalog, path);
    }

    void TestPathBindingAndRegistration()
    {
        auto source = L"c:\\nanaboxTEST\\machines\\folder\\..\\ONE.7b";
        auto catalog = Catalog(json::array({Entry(source)}));
        auto selected = Select(catalog);
        Check(selected.Id == ManagedId, "case-insensitive normalized source path selects the registration");
        Check(selected.SourcePath == NanaBox::GuestFilesystemConfigurationPath(ConfigPath),
            "selection stores the normalized active configuration path");

        Reject("a different source path cannot select the managed VM", [&] {
            (void)Select(catalog, L"C:\\NanaBoxTest\\Machines\\other.7b");
        });
        Reject("missing runtime service registration is rejected", [&] {
            (void)Select(Catalog(json::array()));
        });
        Reject("duplicate registrations for the same normalized path are rejected", [&] {
            (void)Select(Catalog(json::array({Entry(ConfigPath), Entry(source,
                "aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee", "Second VM")})));
        });
        Reject("a relative active configuration path is rejected", [&] {
            (void)Select(catalog, L"Machines\\one.7b");
        });
        Reject("a missing catalog Success marker is rejected", [&] {
            (void)Select({{"Machines", json::array({Entry(ConfigPath)})}});
        });
        Reject("a failed catalog response is rejected", [&] {
            (void)Select({{"Success", false}, {"Machines", json::array({Entry(ConfigPath)})}});
        });
        Reject("a non-array Machines value is rejected", [&] {
            (void)Select({{"Success", true}, {"Machines", "invalid"}});
        });
        Reject("an invalid UTF-8 catalog path is rejected", [&] {
            auto bad = Entry(ConfigPath);
            std::string invalidPath = "C:\\bad\\";
            invalidPath.push_back((std::numeric_limits<char>::min)());
            bad["SourcePath"] = std::move(invalidPath);
            (void)Select(Catalog(json::array({bad})));
        });
    }

    void TestSelectionIdentityAndApprovalShape()
    {
        Reject("malformed managed ID is rejected", [&] {
            (void)Select(Catalog(json::array({Entry(ConfigPath, "not-a-guid")})));
        });
        Reject("malformed GUID syntax with an accepted length is rejected", [&] {
            (void)Select(Catalog(json::array({Entry(ConfigPath, "xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx")})));
        });
        Reject("zero managed GUID is rejected", [&] {
            (void)Select(Catalog(json::array({Entry(ConfigPath, "00000000-0000-0000-0000-000000000000")})));
        });
        auto braced = Select(Catalog(json::array({Entry(ConfigPath, "{" + std::string(ManagedId) + "}")})));
        Check(braced.Id == "{" + std::string(ManagedId) + "}", "canonical braced managed GUID is preserved");
        Reject("missing managed identity is rejected", [&] {
            auto entry = Entry(ConfigPath);
            entry.erase("Id");
            (void)Select(Catalog(json::array({entry})));
        });
        Reject("approval with unknown shape is rejected", [&] {
            (void)Select(Catalog(json::array({Entry(ConfigPath, ManagedId, "Synthetic VM",
                {{"Revision", 1}, {"Access", json::object()}, {"Extra", true}})})));
        });
        Reject("approval missing Access is rejected", [&] {
            (void)Select(Catalog(json::array({Entry(ConfigPath, ManagedId, "Synthetic VM", {{"Revision", 1}})})));
        });
        Reject("approval missing Revision is rejected", [&] {
            (void)Select(Catalog(json::array({Entry(ConfigPath, ManagedId, "Synthetic VM", {{"Access", json::object()}})})));
        });
        Reject("string approval revision is rejected", [&] {
            auto invalid = json{{"Revision", "1"}, {"Access", json::object()}};
            (void)Select(Catalog(json::array({Entry(ConfigPath, ManagedId, "Synthetic VM", invalid)})));
        });
        Reject("zero approval revision is rejected", [&] {
            (void)Select(Catalog(json::array({Entry(ConfigPath, ManagedId, "Synthetic VM", Approval(0, json::object()))})));
        });
        Reject("negative approval revision is rejected", [&] {
            (void)Select(Catalog(json::array({Entry(ConfigPath, ManagedId, "Synthetic VM",
                {{"Revision", -1}, {"Access", json::object()}})})));
        });
        Check(Select(Catalog(json::array({Entry(ConfigPath)}))).Revision == 0,
            "newly registered VM selection starts with revision zero");
    }

    void TestRequestsAndStaleSelection()
    {
        auto catalog = Catalog(json::array({Entry(ConfigPath, ManagedId, "Synthetic VM",
            Approval(37, {{"Enabled", "damaged-but-revocable"}}))}));
        auto selected = Select(catalog);
        Check(selected.Revision == 37, "selection carries the protected approval revision");

        auto revoke = NanaBox::MakeGuestFilesystemApprovalRequest(selected, ConfigPath, true, EnabledAccess());
        Check(revoke.at("Action") == "RevokeGuestFilesystemAccess", "revoke request uses the revoke action");
        Check(revoke.at("Id") == ManagedId, "request binds to the selected managed ID");
        Check(revoke.at("ExpectedRevision") == 37, "revoke preserves the observed revision for CAS");
        Check(revoke.size() == 3 && !revoke.contains("Access") && !revoke.contains("Root") &&
            !revoke.contains("ServiceName"), "revoke request contains only action, ID and expected revision");

        auto approved = NanaBox::MakeGuestFilesystemApprovalRequest(selected, ConfigPath, false, EnabledAccess());
        Check(approved.at("Action") == "ApproveGuestFilesystemAccess", "approval request uses the approve action");
        Check(approved.at("ExpectedRevision") == 37, "approval preserves the observed revision for CAS");
        Check(approved.at("Access").at("Alias") == "GuestFilesTest", "approval serializes the selected access policy");
        Check(approved.size() == 4 && !approved.contains("Root") && !approved.contains("ServiceName"),
            "approval request contains only action, ID, revision and access");

        Reject("old selection cannot be used after active configuration changes", [&] {
            (void)NanaBox::MakeGuestFilesystemApprovalRequest(selected,
                L"C:\\NanaBoxTest\\Machines\\other.7b", false, EnabledAccess());
        });
        Reject("old selection cannot be used with a relative configuration path", [&] {
            (void)NanaBox::MakeGuestFilesystemApprovalRequest(selected, L"Machines\\one.7b", true, EnabledAccess());
        });
        auto caseAndDotEquivalent = NanaBox::MakeGuestFilesystemApprovalRequest(selected,
            L"c:\\nanaboxtest\\machines\\folder\\..\\one.7B", true, EnabledAccess());
        Check(caseAndDotEquivalent.at("ExpectedRevision") == 37,
            "equivalent case and normalized path retains the selected revision");

        auto missingSelection = selected;
        missingSelection.Id.clear();
        Reject("empty selection ID cannot form a request", [&] {
            (void)NanaBox::MakeGuestFilesystemApprovalRequest(missingSelection, ConfigPath, true, EnabledAccess());
        });
    }

    void TestApprovalInputValidation()
    {
        auto selected = Select(Catalog(json::array({Entry(ConfigPath)})));
        auto disabled = EnabledAccess();
        disabled.Enabled = false;
        Reject("disabled access cannot be approved", [&] {
            (void)NanaBox::MakeGuestFilesystemApprovalRequest(selected, ConfigPath, false, disabled);
        });
        auto noAlias = EnabledAccess();
        noAlias.Alias.clear();
        Reject("empty alias cannot be approved", [&] {
            (void)NanaBox::MakeGuestFilesystemApprovalRequest(selected, ConfigPath, false, noAlias);
        });
        auto invalidSid = EnabledAccess();
        invalidSid.AuthorizedUserSids = {"S-1-5-32-544"};
        Reject("a group SID cannot be approved as an individual user", [&] {
            (void)NanaBox::MakeGuestFilesystemApprovalRequest(selected, ConfigPath, false, invalidSid);
        });
        auto noUsers = EnabledAccess();
        noUsers.AuthorizedUserSids.clear();
        Reject("approval without users is rejected", [&] {
            (void)NanaBox::MakeGuestFilesystemApprovalRequest(selected, ConfigPath, false, noUsers);
        });
    }
}

int main()
{
    TestPathBindingAndRegistration();
    TestSelectionIdentityAndApprovalShape();
    TestRequestsAndStaleSelection();
    TestApprovalInputValidation();
    std::cout << Cases << " GuestFilesystemManagement checks; " << Failures << " failed\n";
    return Failures == 0 ? 0 : 1;
}
