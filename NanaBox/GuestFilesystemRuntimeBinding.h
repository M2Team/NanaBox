// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemApproval.h"
#include "RuntimeControl.h"
#include <algorithm>
#include <functional>
#include <winrt/base.h>

namespace NanaBox
{
    // Inputs must come from protected catalog data, an owner-pinned Status
    // response, and the OS identity of the authenticated bootstrap token.
    // This helper never promotes settings from a user-writable VM file.
    inline GuestFilesystemAccessConfiguration RequireApprovedGuestFilesystemAccess(
        nlohmann::json const& Approval, std::string const& AuthenticatedSid)
    {
        if (!Approval.is_object() || Approval.size() != 2 || !Approval.contains("Revision") || !Approval.contains("Access"))
            throw std::invalid_argument("Guest filesystem access has not been approved");
        auto Revision = GuestFilesystemApprovalRevision(Approval.at("Revision"));
        auto Access = ToGuestFilesystemAccess(Approval.at("Access"));
        if (!Revision || !Access.Enabled || !IsGuestFilesystemAccountSid(AuthenticatedSid) ||
            std::find(Access.AuthorizedUserSids.begin(), Access.AuthorizedUserSids.end(), AuthenticatedSid) == Access.AuthorizedUserSids.end())
            throw std::invalid_argument("Guest filesystem access is not approved for this caller");
        return Access;
    }
    inline nlohmann::json BindGuestFilesystemRuntime(nlohmann::json const& Approval,
        nlohmann::json const& Status, RuntimeControlOwner const& Owner, std::string const& AuthenticatedSid)
    {
        auto Access = RequireApprovedGuestFilesystemAccess(Approval, AuthenticatedSid);
        auto Revision = GuestFilesystemApprovalRevision(Approval.at("Revision"));
        if (!Owner.ProcessId || !Owner.ProcessCreationTime || !Status.at("Success").is_boolean() ||
            !Status.at("Success").get<bool>() || Status.at("State") != "Running" ||
            !Status.at("RestartPending").is_boolean() || Status.at("RestartPending").get<bool>())
            throw std::invalid_argument("The approved guest runtime is not ready");
        auto Instance = RuntimeInstanceFromStatus(Status);
        if (Instance.at("ProcessId").get<unsigned long>() != Owner.ProcessId ||
            Instance.at("ProcessCreationTime").get<std::uint64_t>() != Owner.ProcessCreationTime)
            throw std::invalid_argument("The approved guest runtime owner changed");
        auto Runtime = winrt::guid(Instance.at("RuntimeId").get<std::string>());
        if (Runtime == winrt::guid("a42e7cda-d03f-480c-9cc2-a4deb8a37878") ||
            Runtime == winrt::guid("ffffffff-ffff-ffff-ffff-ffffffffffff"))
            throw std::invalid_argument("An owned guest runtime is required");
        return {{"Instance", Instance}, {"ApprovalRevision", Revision}, {"Ready", true},
            {"ReadOnly", Access.ReadOnly}, {"Alias", Access.Alias}};
    }
    // Query the final runtime epoch before the last protected policy read.
    // In particular, revocation during the status call must not return an old
    // enabled binding. Changes after return still require broker revocation.
    inline nlohmann::json ConfirmGuestFilesystemRuntime(nlohmann::json const& Entry,
        nlohmann::json const& Bound, RuntimeControlOwner const& Owner, std::string const& AuthenticatedSid,
        std::function<nlohmann::json()> const& ReadStatus, std::function<nlohmann::json()> const& ReadEntry)
    {
        if (!ReadStatus || !ReadEntry) throw std::invalid_argument("Authoritative runtime and policy readers are required");
        auto Final = ReadStatus();
        auto Result = BindGuestFilesystemRuntime(Entry.at("GuestFilesystemApproval"), Final, Owner, AuthenticatedSid);
        if (Result != Bound) throw std::invalid_argument("The approved runtime changed");
        auto Current = ReadEntry();
        for (auto Key : {"Id", "Name", "SnapshotPath", "GuestFilesystemApproval"})
            if (Current.at(Key) != Entry.at(Key))
                throw std::invalid_argument("Guest filesystem approval or configuration changed while binding the runtime");
        return Result;
    }

}
