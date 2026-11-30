// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "AbsolutePath.h"
#include <Windows.h>
#include <winrt/base.h>

std::wstring GetAbsolutePath(
    std::wstring const& FileName)
{
    if (FileName.empty()) return {};
    DWORD Required = ::GetFullPathNameW(FileName.c_str(), 0, nullptr, nullptr);
    if (!Required) winrt::throw_last_error();
    std::wstring Path(Required, L'\0');
    DWORD Written = ::GetFullPathNameW(FileName.c_str(), Required, Path.data(), nullptr);
    if (!Written) winrt::throw_last_error();
    if (Written >= Required)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER));
    Path.resize(Written);
    return Path;
}
