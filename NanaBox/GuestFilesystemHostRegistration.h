// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
namespace NanaBox
{
    // Publishes only protected installed components. No user-supplied paths,
    // scripts, credentials or VM identifiers participate in COM/startup setup.
    void EnsureGuestFilesystemHostRegistration(bool repair=false);
}
