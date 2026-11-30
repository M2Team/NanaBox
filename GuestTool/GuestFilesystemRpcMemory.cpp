// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include <rpc.h>
#include <cstdlib>

extern "C" void* __RPC_USER midl_user_allocate(size_t Size)
{
    // This control interface carries fixed-size status and socket tickets,
    // never file contents. Reject unexpected large stub allocations.
    return Size <= 65536 ? std::calloc(Size ? Size : 1, 1) : nullptr;
}

extern "C" void __RPC_USER midl_user_free(void* Value)
{
    std::free(Value);
}
