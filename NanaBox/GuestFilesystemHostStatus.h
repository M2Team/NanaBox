// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "../GuestTool/GuestFilesystemRpcClient.h"
#include "RuntimeControlProtocol.h"
#include "GuestFilesystemApproval.h"

namespace NanaBox
{
    inline NBGFS_STATUS GuestFilesystemStatusFromBinding(nlohmann::json const& Value)
    {
        auto const& Instance=Value.at("Instance");
        auto Id=RuntimeControlDetail::ValidateInstance(Instance);
        NBGFS_STATUS Result{};
        // HCS returns bare GUIDs; the control protocol also accepts braced
        // GUIDs. Parse the already validated canonical form, never a ProgID.
        Result.Instance.RuntimeId=winrt::guid(Id);
        Result.Instance.Generation=Instance.at("Generation").get<std::uint64_t>();
        Result.Instance.OwnerProcessId=Instance.at("ProcessId").get<DWORD>();
        Result.Instance.OwnerCreationTime=Instance.at("ProcessCreationTime").get<std::uint64_t>();
        Result.ApprovalRevision=GuestFilesystemApprovalRevision(Value.at("ApprovalRevision"));
        Result.Ready=Value.at("Ready").get<bool>();Result.ReadOnly=Value.at("ReadOnly").get<bool>();
        if(!Result.Ready||!Result.ApprovalRevision)throw std::invalid_argument("The approved runtime is not ready");
        GuestFilesystemAccessConfiguration Access;Access.Alias=Value.at("Alias").get<std::string>();
        ValidateGuestFilesystemAccess(Access);
        auto Alias=winrt::to_hstring(Access.Alias);
        if(Alias.empty()||Alias.size()>200)throw std::invalid_argument("Invalid approved guest filesystem alias");
        std::copy(Alias.begin(),Alias.end(),Result.Alias);
        return Result;
    }
}
