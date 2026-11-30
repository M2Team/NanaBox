// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <stdexcept>
#include <string>

namespace NanaBox::GuestFilesystemRpc
{
    // Shared numeric failure type without pulling RPC/socket headers into
    // Windows startup-policy and registry-maintenance translation units.
    class Error : public std::runtime_error
    {
    public:
        unsigned long Code;
        Error(char const* operation,unsigned long code):
            std::runtime_error(std::string(operation)+" (RPC "+std::to_string(code)+")"),Code(code){}
    };
}
