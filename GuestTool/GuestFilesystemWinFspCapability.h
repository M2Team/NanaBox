// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemNativeError.h"
#include <windows.h>
#include <vector>

namespace NanaBox::GuestFilesystemRpc
{
    // A restricting SID, never an enabled account group or a replacement for
    // the per-decoder capability. Only SCM/WinFsp startup objects grant it access.
    inline std::vector<BYTE> const& WinFspStartupRestriction()
    {
        static auto const value=[]
        {
            struct Module {HMODULE Value;~Module(){if(Value)::FreeLibrary(Value);}};
            Module module{::LoadLibraryExW(L"kernelbase.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32)};
            if(!module.Value)throw Error("Windows capability derivation is unavailable",::GetLastError());
            using Derive=BOOL(WINAPI*)(LPCWSTR,PSID**,DWORD*,PSID**,DWORD*);
            auto derive=reinterpret_cast<Derive>(::GetProcAddress(module.Value,"DeriveCapabilitySidsFromName"));
            if(!derive)throw Error("Windows capability derivation is unavailable",ERROR_CALL_NOT_IMPLEMENTED);
            struct Array
            {
                PSID* Values=nullptr;DWORD Count=0;
                ~Array(){if(Values){for(DWORD i=0;i<Count;++i)::LocalFree(Values[i]);::LocalFree(Values);}}
            } groups,capabilities;
            if(!derive(L"NanaBox.GuestFilesystem.WinFspServiceStartup.v1",&groups.Values,&groups.Count,&capabilities.Values,&capabilities.Count))
                throw Error("Cannot derive WinFsp startup restriction",::GetLastError());
            if(groups.Count!=1||!groups.Values||!::IsValidSid(groups.Values[0]))
                throw Error("Invalid WinFsp startup restriction",ERROR_INVALID_SID);
            auto length=::GetLengthSid(groups.Values[0]);std::vector<BYTE> result(length);
            if(!::CopySid(length,result.data(),groups.Values[0]))throw Error("Cannot retain WinFsp startup restriction",::GetLastError());
            return result;
        }();
        return value;
    }
    inline bool IsWinFspStartupRestriction(PSID sid)
    {return sid&&::IsValidSid(sid)&&!!::EqualSid(sid,const_cast<BYTE*>(WinFspStartupRestriction().data()));}
}
