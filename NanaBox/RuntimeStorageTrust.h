// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Windows.h>
#include <aclapi.h>
#include <winrt/base.h>
#include <filesystem>
#include <string>
#include <utility>

namespace NanaBox::RuntimeStorage
{
    namespace Fs = std::filesystem;
    inline void CheckNoReparse(Fs::path const& Path)
    {
        for (auto Current = Path; !Current.empty();)
        {
            auto Attributes = ::GetFileAttributesW(Current.c_str());
            if (Attributes != INVALID_FILE_ATTRIBUTES && (Attributes & FILE_ATTRIBUTE_REPARSE_POINT))
                throw winrt::hresult_access_denied(L"The runtime service directory cannot traverse reparse points.");
            auto Parent = Current.parent_path();
            if (Parent == Current) break;
            Current = std::move(Parent);
        }
    }
    inline winrt::handle RequireProtectedStorage(Fs::path const& Path, bool ReadContents = false)
    {
        CheckNoReparse(Path);
        winrt::handle File(::CreateFileW(Path.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES | (ReadContents ? GENERIC_READ : 0),
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
        if (File.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        FILE_ATTRIBUTE_TAG_INFO Attributes{};
        winrt::check_bool(::GetFileInformationByHandleEx(File.get(), FileAttributeTagInfo, &Attributes, sizeof(Attributes)));
        if (Attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            throw winrt::hresult_access_denied(L"Runtime service storage cannot be a reparse point.");
        FILE_STANDARD_INFO Information{};
        winrt::check_bool(::GetFileInformationByHandleEx(File.get(), FileStandardInfo, &Information, sizeof(Information)));
        if (!Information.Directory && Information.NumberOfLinks != 1)
            throw winrt::hresult_access_denied(L"Runtime service storage cannot use hard links.");
        PSID Owner = nullptr; PACL Acl = nullptr; PSECURITY_DESCRIPTOR Security = nullptr;
        winrt::check_win32(::GetSecurityInfo(File.get(), SE_FILE_OBJECT,
            OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &Owner, nullptr, &Acl, nullptr, &Security));
        struct DescriptorGuard { PSECURITY_DESCRIPTOR Value; ~DescriptorGuard() { ::LocalFree(Value); } } Free{ Security };
        auto Trusted = [](PSID Sid)
        { return Sid && (::IsWellKnownSid(Sid, WinLocalSystemSid) || ::IsWellKnownSid(Sid, WinBuiltinAdministratorsSid)); };
        SECURITY_DESCRIPTOR_CONTROL Control{}; DWORD Revision = 0;
        winrt::check_bool(::GetSecurityDescriptorControl(Security, &Control, &Revision));
        if (!Trusted(Owner) || !Acl || (Information.Directory && !(Control & SE_DACL_PROTECTED)))
            throw winrt::hresult_access_denied(L"Runtime service storage requires a protected Administrators/SYSTEM owner and ACL.");
        for (DWORD Index = 0; Index != Acl->AceCount; ++Index)
        {
            void* Value = nullptr; winrt::check_bool(::GetAce(Acl, Index, &Value));
            auto Header = static_cast<ACE_HEADER*>(Value);
            if (Header->AceType == ACCESS_DENIED_ACE_TYPE) continue;
            if (Header->AceType != ACCESS_ALLOWED_ACE_TYPE ||
                !Trusted(&static_cast<ACCESS_ALLOWED_ACE*>(Value)->SidStart))
                throw winrt::hresult_access_denied(L"Runtime service storage grants access outside Administrators/SYSTEM.");
        }
        // Keep this handle alive while accessing children. Omitting DELETE
        // sharing prevents the validated entry from being renamed or replaced.
        return File;
    }

    // The caller retains protected ancestor directory handles. Read the same
    // leaf handle whose identity and ACL were checked, rather than reopening it.
    inline std::string ReadProtectedText(Fs::path const& Path, DWORD MaximumBytes = 1024 * 1024)
    {
        if (!MaximumBytes) throw winrt::hresult_invalid_argument(L"A storage read limit is required.");
        auto File = RequireProtectedStorage(Path, true);
        FILE_STANDARD_INFO Information{};
        winrt::check_bool(::GetFileInformationByHandleEx(File.get(), FileStandardInfo, &Information, sizeof(Information)));
        if (Information.Directory || Information.EndOfFile.QuadPart < 0 ||
            static_cast<ULONGLONG>(Information.EndOfFile.QuadPart) > MaximumBytes)
            throw winrt::hresult_invalid_argument(L"Protected runtime metadata exceeds its read limit.");
        std::string Text;
        char Buffer[4096];
        for (;;)
        {
            DWORD Read = 0;
            winrt::check_bool(::ReadFile(File.get(), Buffer, sizeof(Buffer), &Read, nullptr));
            if (!Read) break;
            if (Text.size() > MaximumBytes || Read > MaximumBytes - Text.size())
                throw winrt::hresult_invalid_argument(L"Protected runtime metadata exceeds its read limit.");
            Text.append(Buffer, Read);
        }
        return Text;
    }
}
