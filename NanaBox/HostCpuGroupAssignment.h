// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsComputeOptions.h"
#include "NativeCheckpointRequest.h"

namespace NanaBox
{
    inline HcsComputeOptions SetConfiguredCpuGroup(HcsComputeOptions options,std::optional<std::string> const& selected)
    {
        if(selected)
        {options.Processor["CpuGroupId"]=CanonicalNativeCheckpointId(*selected);options.Configured=true;}
        else options.Processor.erase("CpuGroupId");
        (void)ValidateHcsComputeOptions(options);return options;
    }
}
