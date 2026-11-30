// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <windows.h>

// Local SYSTEM-to-SYSTEM setup only. No guest strings or file contents cross
// this fixed inherited section. Descriptor buffers remain DWORD-aligned.
#define NBGFS_DESKTOP_MAGIC 0x3144534eUL
#define NBGFS_DESKTOP_SD_BYTES 4096UL
typedef struct NBGFS_DESKTOP_SETUP
{
    DWORD Magic, Size;
    WCHAR Name[80];
    DWORD StationBytes, DesktopBytes;
    DWORD StationSecurity[NBGFS_DESKTOP_SD_BYTES / sizeof(DWORD)];
    DWORD DesktopSecurity[NBGFS_DESKTOP_SD_BYTES / sizeof(DWORD)];
    volatile LONG Result;
} NBGFS_DESKTOP_SETUP;
