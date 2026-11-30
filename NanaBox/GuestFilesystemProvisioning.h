// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <cstdint>
#include <string>
namespace NanaBox
{
    // Administrative setup only. Reads the protected approval by managed ID,
    // verifies its exact revision and provisions each approved user automatically.
    nlohmann::json ReconcileGuestFilesystemProfiles(std::string const& ManagedId,std::uint64_t ExpectedApprovalRevision);
}
