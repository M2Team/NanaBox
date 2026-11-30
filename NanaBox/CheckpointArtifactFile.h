// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointArtifactGraph.h"
#include "RuntimeStorageTrust.h"
#include "Utils.h"
#include <sddl.h>
#include <filesystem>

namespace NanaBox::CheckpointArtifacts
{
    struct FileStamp
    {
        std::string Identity;
        std::uint64_t Creation=0,Write=0,Change=0,Length=0,Allocated=0;
    };
    struct CreationSecurity
    {
        PSECURITY_DESCRIPTOR Descriptor=nullptr;
        SECURITY_ATTRIBUTES Attributes{sizeof(SECURITY_ATTRIBUTES),nullptr,FALSE};
        CreationSecurity()
        {
            winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"O:BAG:BAD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)",SDDL_REVISION_1,&Descriptor,nullptr));Attributes.lpSecurityDescriptor=Descriptor;
        }
        ~CreationSecurity(){if(Descriptor)::LocalFree(Descriptor);}
        CreationSecurity(CreationSecurity const&)=delete;CreationSecurity& operator=(CreationSecurity const&)=delete;
    };
    inline FileStamp Inspect(HANDLE file)
    {
        FILE_ATTRIBUTE_TAG_INFO attributes{};FILE_STANDARD_INFO standard{};FILE_BASIC_INFO basic{};FILE_ID_INFO identity{};
        winrt::check_bool(::GetFileInformationByHandleEx(file,FileAttributeTagInfo,&attributes,sizeof(attributes)));
        winrt::check_bool(::GetFileInformationByHandleEx(file,FileStandardInfo,&standard,sizeof(standard)));
        winrt::check_bool(::GetFileInformationByHandleEx(file,FileBasicInfo,&basic,sizeof(basic)));
        winrt::check_bool(::GetFileInformationByHandleEx(file,FileIdInfo,&identity,sizeof(identity)));
        if((attributes.FileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))||standard.NumberOfLinks!=1||
            standard.DeletePending||standard.EndOfFile.QuadPart<0||standard.AllocationSize.QuadPart<0||basic.CreationTime.QuadPart<=0)
            throw winrt::hresult_access_denied(L"Checkpoint artifacts require regular, singly linked files with stable identities.");
        FileStamp result;result.Identity=std::to_string(identity.VolumeSerialNumber)+":";constexpr char hex[]="0123456789abcdef";
        for(auto byte:identity.FileId.Identifier){result.Identity+=hex[byte>>4];result.Identity+=hex[byte&15];}
        result.Creation=static_cast<std::uint64_t>(basic.CreationTime.QuadPart);result.Write=static_cast<std::uint64_t>(basic.LastWriteTime.QuadPart);
        result.Change=static_cast<std::uint64_t>(basic.ChangeTime.QuadPart);result.Length=static_cast<std::uint64_t>(standard.EndOfFile.QuadPart);
        result.Allocated=static_cast<std::uint64_t>(standard.AllocationSize.QuadPart);return result;
    }
    inline bool Trusted(PSID sid)
    {return sid&&(::IsWellKnownSid(sid,WinLocalSystemSid)||::IsWellKnownSid(sid,WinBuiltinAdministratorsSid));}
    inline void PrivateAcl(HANDLE file)
    {
        PSID owner=nullptr;PACL acl=nullptr;PSECURITY_DESCRIPTOR descriptor=nullptr;
        winrt::check_win32(::GetSecurityInfo(file,SE_FILE_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,&owner,nullptr,&acl,nullptr,&descriptor));
        struct Local{PSECURITY_DESCRIPTOR Value;~Local(){::LocalFree(Value);}} storage{descriptor};
        SECURITY_DESCRIPTOR_CONTROL control{};DWORD revision=0;winrt::check_bool(::GetSecurityDescriptorControl(descriptor,&control,&revision));
        if(!Trusted(owner)||!acl||!::IsValidAcl(acl)||!(control&SE_DACL_PROTECTED))throw winrt::hresult_access_denied(L"Checkpoint artifact ownership or private ACL changed.");
        for(DWORD index=0;index<acl->AceCount;++index)
        {
            void* raw=nullptr;winrt::check_bool(::GetAce(acl,index,&raw));auto header=static_cast<ACE_HEADER*>(raw);
            if(header->AceType==ACCESS_DENIED_ACE_TYPE)continue;
            if(header->AceType!=ACCESS_ALLOWED_ACE_TYPE||!Trusted(&static_cast<ACCESS_ALLOWED_ACE*>(raw)->SidStart))
                throw winrt::hresult_access_denied(L"Checkpoint artifact exposure is no longer closed to managed storage.");
        }
    }
    inline std::wstring Canonical(std::string const& path)
    {
        if(path.empty()||path.find('\0')!=std::string::npos)throw winrt::hresult_invalid_argument();
        auto result=::GetAbsolutePath(winrt::to_hstring(path).c_str());
        if(result.size()<4||result.size()>32767||result[1]!=L':'||result[2]!=L'\\'||result.find(L':',2)!=result.npos)
            throw winrt::hresult_invalid_argument(L"Owned checkpoint artifacts require ordinary local absolute filenames.");
        auto volume=std::filesystem::path(result).root_path().wstring();
        if(::GetDriveTypeW(volume.c_str())!=DRIVE_FIXED)throw winrt::hresult_invalid_argument(L"Owned checkpoint artifacts require a local fixed volume.");return result;
    }
    inline bool Below(std::wstring const& path,std::wstring const& root)
    {return path.size()>root.size()&&path[root.size()]==L'\\'&&!::_wcsnicmp(path.c_str(),root.c_str(),root.size());}
    inline std::vector<winrt::handle> PinAncestors(std::filesystem::path path)
    {
        std::vector<winrt::handle> result;
        for(auto directory=path.parent_path();!directory.empty();)
        {
            winrt::handle file(::CreateFileW(directory.c_str(),READ_CONTROL|FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,
                nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();FILE_ATTRIBUTE_TAG_INFO attributes{};
            winrt::check_bool(::GetFileInformationByHandleEx(file.get(),FileAttributeTagInfo,&attributes,sizeof(attributes)));
            if(!(attributes.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)||(attributes.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))throw winrt::hresult_access_denied();
            PSID owner=nullptr;PACL acl=nullptr;PSECURITY_DESCRIPTOR descriptor=nullptr;
            winrt::check_win32(::GetSecurityInfo(file.get(),SE_FILE_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,&owner,nullptr,&acl,nullptr,&descriptor));
            struct Local{PSECURITY_DESCRIPTOR Value;~Local(){::LocalFree(Value);}} storage{descriptor};
            PSID installer=nullptr;winrt::check_bool(::ConvertStringSidToSidW(L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464",&installer));
            struct Sid{PSID Value;~Sid(){::LocalFree(Value);}} installerOwner{installer};
            auto trusted=[&](PSID value){return Trusted(value)||(value&&::EqualSid(value,installer));};
            if(!trusted(owner)||!acl||!::IsValidAcl(acl))throw winrt::hresult_access_denied(L"Checkpoint artifact ancestor ownership changed.");
            constexpr DWORD mutation=DELETE|WRITE_DAC|WRITE_OWNER|FILE_DELETE_CHILD|FILE_WRITE_ATTRIBUTES|FILE_WRITE_EA;
            for(DWORD index=0;index<acl->AceCount;++index)
            {
                void* raw=nullptr;winrt::check_bool(::GetAce(acl,index,&raw));auto header=static_cast<ACE_HEADER*>(raw);
                if(header->AceFlags&INHERIT_ONLY_ACE)continue;if(header->AceType==ACCESS_DENIED_ACE_TYPE)continue;
                if(header->AceType!=ACCESS_ALLOWED_ACE_TYPE)throw winrt::hresult_access_denied();
                auto allowed=static_cast<ACCESS_ALLOWED_ACE*>(raw);auto mask=allowed->Mask;
                GENERIC_MAPPING mapping{FILE_GENERIC_READ,FILE_GENERIC_WRITE,FILE_GENERIC_EXECUTE,FILE_ALL_ACCESS};::MapGenericMask(&mask,&mapping);
                if((mask&mutation)&&!trusted(&allowed->SidStart))throw winrt::hresult_access_denied(L"Checkpoint artifact ancestor permits untrusted replacement.");
            }
            result.push_back(std::move(file));if(result.size()>128)throw winrt::hresult_invalid_argument();
            auto parent=directory.parent_path();if(parent==directory)break;directory=std::move(parent);
        }
        return result;
    }
    // The caller first durably publishes a protected PendingDelete record and
    // pins all reference witnesses. No pathname deletion or POSIX force-delete
    // mode is used. A live/read-only/mapped/changed file is retained on failure.
    class ExclusiveFile
    {
        std::vector<winrt::handle> Directories;
        std::vector<winrt::handle> Ancestors;
        winrt::handle File;
        CheckpointArtifact Expected;
    public:
        explicit ExclusiveFile(CheckpointArtifact artifact):Expected(std::move(artifact))
        {
            auto path=Canonical(Expected.Path),root=Canonical(Expected.StorageRoot);
            if(!Below(path,root))throw winrt::hresult_access_denied(L"An artifact escaped its recorded private storage root.");
            Ancestors=PinAncestors(root);
            for(auto directory=std::filesystem::path(path).parent_path();!directory.empty();)
            {
                auto guard=RuntimeStorage::RequireProtectedStorage(directory);
                Directories.push_back(std::move(guard));
                if(!::_wcsicmp(directory.c_str(),root.c_str()))break;
                auto parent=directory.parent_path();if(parent==directory||Directories.size()>128)throw winrt::hresult_access_denied();directory=std::move(parent);
            }
            File.attach(::CreateFileW(path.c_str(),DELETE|FILE_READ_ATTRIBUTES|READ_CONTROL,0,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            if(File.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();Verify();
            wchar_t final[32768]{};auto size=::GetFinalPathNameByHandleW(File.get(),final,ARRAYSIZE(final),FILE_NAME_NORMALIZED|VOLUME_NAME_DOS);
            if(!size||size>=ARRAYSIZE(final))winrt::throw_last_error();std::wstring actual(final,size);
            if(actual.rfind(L"\\\\?\\",0)==0)actual.erase(0,4);
            if(::_wcsicmp(actual.c_str(),path.c_str()))throw winrt::hresult_access_denied(L"The artifact filename resolved to an unexpected identity path.");
        }
        void Verify()const
        {
            PrivateAcl(File.get());auto stamp=Inspect(File.get());
            if(stamp.Identity!=Expected.BackingIdentity||stamp.Creation!=Expected.CreationTime||stamp.Write!=Expected.RetiredWriteTime||
                stamp.Change!=Expected.RetiredChangeTime||stamp.Length!=Expected.RetiredLength)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The retired checkpoint artifact changed; it was retained.");
        }
        void Delete()
        {
            Verify();FILE_DISPOSITION_INFO information{};information.DeleteFile=TRUE;
            winrt::check_bool(::SetFileInformationByHandle(File.get(),FileDispositionInfo,&information,sizeof(information)));
            File.close();
        }
    };
}
