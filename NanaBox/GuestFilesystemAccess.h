#pragma once
#include <string>
#include <vector>

namespace NanaBox
{
    // Configuration preferences require separate approval by the host broker.
    // They never authorize guest export or a privileged decoder on their own.
    struct GuestFilesystemAccessConfiguration
    {
        bool Enabled = false;
        bool ReadOnly = true;
        std::string Alias;
        std::vector<std::string> AuthorizedUserSids;
    };
}
