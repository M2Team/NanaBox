// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "RuntimeStorageTrust.h"
#include "RuntimeControl.h"
#include "Utils.h"
#include <sddl.h>
#include <vector>

namespace NanaBox
{
    // Bulk VHD/VMRS data may use a selected local volume. Catalogs and journals
    // remain in the fixed protected metadata store. Keep this object alive
    // throughout the transaction so names passed to native APIs stay pinned.
    class CheckpointStorageLocation
    {
        std::vector<winrt::handle> Guards;
        static bool Trusted(PSID sid)
        {
            if(!sid)return false;
            if(::IsWellKnownSid(sid,WinLocalSystemSid)||::IsWellKnownSid(sid,WinBuiltinAdministratorsSid))return true;
            PSID installer=nullptr;
            if(!::ConvertStringSidToSidW(L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464",&installer))return false;
            auto same=::EqualSid(sid,installer)!=FALSE;::LocalFree(installer);return same;
        }
        void PinAncestors(std::filesystem::path current)
        {
            unsigned depth=0;
            while(!current.empty())
            {
                winrt::handle handle(::CreateFileW(current.c_str(),READ_CONTROL|FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
                    FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
                if(handle.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();FILE_ATTRIBUTE_TAG_INFO tag{};
                winrt::check_bool(::GetFileInformationByHandleEx(handle.get(),FileAttributeTagInfo,&tag,sizeof(tag)));
                if(!(tag.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)||(tag.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))
                    throw winrt::hresult_access_denied(L"Checkpoint storage cannot traverse a linked directory.");
                PSID owner=nullptr;PACL acl=nullptr;PSECURITY_DESCRIPTOR descriptor=nullptr;
                winrt::check_win32(::GetSecurityInfo(handle.get(),SE_FILE_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,
                    &owner,nullptr,&acl,nullptr,&descriptor));
                struct Free {PSECURITY_DESCRIPTOR Value;~Free(){::LocalFree(Value);}} free{descriptor};
                if(!Trusted(owner)||!acl||!::IsValidAcl(acl))throw winrt::hresult_access_denied(L"Checkpoint storage has an untrusted ancestor owner or ACL.");
                // Creating unrelated siblings does not authorize modifying the
                // protected per-VM directory. Deleting/retargeting ancestors or
                // changing their security is refused even while handles pin it.
                constexpr DWORD mutation=DELETE|WRITE_DAC|WRITE_OWNER|FILE_DELETE_CHILD|FILE_WRITE_ATTRIBUTES|FILE_WRITE_EA;
                for(DWORD i=0;i<acl->AceCount;++i)
                {
                    void* raw=nullptr;winrt::check_bool(::GetAce(acl,i,&raw));auto header=static_cast<ACE_HEADER*>(raw);
                    if(header->AceFlags&INHERIT_ONLY_ACE)continue;
                    if(header->AceType==ACCESS_DENIED_ACE_TYPE)continue;
                    if(header->AceType!=ACCESS_ALLOWED_ACE_TYPE)throw winrt::hresult_access_denied(L"Checkpoint storage has an unsupported ancestor access rule.");
                    auto ace=static_cast<ACCESS_ALLOWED_ACE*>(raw);DWORD mask=ace->Mask;GENERIC_MAPPING mapping{FILE_GENERIC_READ,FILE_GENERIC_WRITE,FILE_GENERIC_EXECUTE,FILE_ALL_ACCESS};
                    ::MapGenericMask(&mask,&mapping);
                    if((mask&mutation)&&!Trusted(&ace->SidStart))throw winrt::hresult_access_denied(L"Checkpoint storage permits untrusted ancestor modification.");
                }
                Guards.emplace_back(std::move(handle));if(++depth>128)throw winrt::hresult_invalid_argument();
                auto parent=current.parent_path();if(parent==current)break;current=std::move(parent);
            }
        }
        void ProtectedDirectory(std::filesystem::path const& path)
        {
            PSECURITY_DESCRIPTOR descriptor=nullptr;winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)",SDDL_REVISION_1,&descriptor,nullptr));
            struct Free{PSECURITY_DESCRIPTOR Value;~Free(){::LocalFree(Value);}} free{descriptor};
            SECURITY_ATTRIBUTES attributes{sizeof(attributes),descriptor,FALSE};
            if(!::CreateDirectoryW(path.c_str(),&attributes)&&::GetLastError()!=ERROR_ALREADY_EXISTS)winrt::throw_last_error();
            // A pre-existing folder is verified; its ACL is never repaired or
            // recursively propagated into potentially foreign children.
            Guards.emplace_back(RuntimeStorage::RequireProtectedStorage(path));
        }
    public:
        std::wstring Path;
        CheckpointStorageLocation(std::wstring const& configuration,std::string const& selected,std::wstring const& defaultDirectory)
        {
            if(selected.empty())
            {Path=defaultDirectory;PinAncestors(std::filesystem::path(Path));Guards.emplace_back(RuntimeStorage::RequireProtectedStorage(Path));return;}
            auto location=std::wstring(winrt::to_hstring(selected));
            if(location.size()<3||location.size()>32767||location.find(L'\0')!=std::wstring::npos||
                !((location[0]>=L'A'&&location[0]<=L'Z')||(location[0]>=L'a'&&location[0]<=L'z'))||
                location[1]!=L':'||(location[2]!=L'\\'&&location[2]!=L'/')||location.find(L':',2)!=std::wstring::npos)
                throw winrt::hresult_invalid_argument(L"Choose an absolute folder on a local fixed volume for checkpoint storage.");
            auto root=std::filesystem::path(::GetAbsolutePath(location));auto volume=root.root_path().wstring();
            if(::GetDriveTypeW(volume.c_str())!=DRIVE_FIXED)throw winrt::hresult_invalid_argument(L"Checkpoint bulk storage requires a local fixed volume.");
            PinAncestors(root);auto base=root/L"NanaBox.Checkpoints";ProtectedDirectory(base);
            auto key=RuntimeControlPipe(::GetAbsolutePath(configuration));key=key.substr(key.find_last_of(L'.')+1);
            auto machine=base/key;ProtectedDirectory(machine);Path=machine.wstring();
        }
    };
}
