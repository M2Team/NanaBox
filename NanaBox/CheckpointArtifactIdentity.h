// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointArtifactFile.h"
#include <cstring>

namespace NanaBox::CheckpointArtifacts
{
    inline std::wstring VolumePath(HANDLE file)
    {
        std::vector<wchar_t> buffer(32768);auto size=::GetFinalPathNameByHandleW(file,buffer.data(),static_cast<DWORD>(buffer.size()),FILE_NAME_NORMALIZED|VOLUME_NAME_GUID);
        if(!size||size>=buffer.size())winrt::throw_last_error();std::wstring result(buffer.data(),size);
        if(result.rfind(L"\\\\?\\Volume{",0)!=0||result.size()<49||result[47]!=L'}'||result[48]!=L'\\')throw winrt::hresult_access_denied();
        (void)CanonicalNativeCheckpointId(winrt::to_string(std::wstring_view(result).substr(11,36)));return result;
    }
    inline std::wstring ValidateVolumePath(std::string const& value)
    {
        auto path=std::wstring(winrt::to_hstring(value).c_str());
        if(path.size()<49||path.size()>32767||path.find(L'\0')!=path.npos||path.rfind(L"\\\\?\\Volume{",0)!=0||path[47]!=L'}'||path[48]!=L'\\'||path.find(L':')!=path.npos)
            throw winrt::hresult_access_denied();
        (void)CanonicalNativeCheckpointId(winrt::to_string(std::wstring_view(path).substr(11,36)));
        for(auto const& part:std::filesystem::path(path))if(part==L"."||part==L"..")throw winrt::hresult_access_denied();return path;
    }
    inline FILE_ID_DESCRIPTOR Descriptor(std::string const& identity)
    {
        ValidateCheckpointArtifactIdentity(identity);auto separator=identity.find(':');FILE_ID_DESCRIPTOR result{};result.dwSize=sizeof(result);result.Type=ExtendedFileIdType;
        auto nibble=[](char ch)->BYTE{return static_cast<BYTE>(ch<='9'?ch-'0':ch-'a'+10);};
        for(std::size_t index=0;index<16;++index)result.ExtendedFileId.Identifier[index]=static_cast<BYTE>((nibble(identity[separator+1+index*2])<<4)|nibble(identity[separator+2+index*2]));
        return result;
    }
    inline winrt::handle OpenIdentity(HANDLE hint,std::string const& identity,DWORD access,DWORD share)
    {
        auto descriptor=Descriptor(identity);winrt::handle result(::OpenFileById(hint,&descriptor,access,share,nullptr,FILE_FLAG_OPEN_REPARSE_POINT));
        if(result.get()!=INVALID_HANDLE_VALUE)return result;auto error=::GetLastError();
        bool fits=true;for(unsigned index=8;index<16;++index)fits=fits&&!descriptor.ExtendedFileId.Identifier[index];
        if(fits&&(error==ERROR_INVALID_PARAMETER||error==ERROR_NOT_SUPPORTED||error==ERROR_FILE_NOT_FOUND))
        {
            LONGLONG value=0;std::memcpy(&value,descriptor.ExtendedFileId.Identifier,sizeof(value));descriptor.Type=FileIdType;descriptor.FileId.QuadPart=value;
            result.attach(::OpenFileById(hint,&descriptor,access,share,nullptr,FILE_FLAG_OPEN_REPARSE_POINT));
            if(result.get()!=INVALID_HANDLE_VALUE)return result;error=::GetLastError();
        }
        winrt::throw_hresult(HRESULT_FROM_WIN32(error));
    }
    enum class OriginalPresence { Missing,Present,ChangedOrMoved,Unknown };
    inline std::vector<winrt::handle> PinVolumeParents(std::wstring path)
    {
        std::vector<winrt::handle> result;auto volume=path.substr(0,49);
        while(path.size()>49)
        {
            auto separator=path.find_last_of(L'\\');path=separator<49?volume:path.substr(0,separator);
            winrt::handle file(::CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES|READ_CONTROL,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
                FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();
            FILE_ATTRIBUTE_TAG_INFO attributes{};winrt::check_bool(::GetFileInformationByHandleEx(file.get(),FileAttributeTagInfo,&attributes,sizeof(attributes)));
            if(!(attributes.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)||(attributes.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))throw winrt::hresult_access_denied();
            PSID owner=nullptr;PACL acl=nullptr;PSECURITY_DESCRIPTOR descriptor=nullptr;
            winrt::check_win32(::GetSecurityInfo(file.get(),SE_FILE_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,&owner,nullptr,&acl,nullptr,&descriptor));
            struct Local{PSECURITY_DESCRIPTOR Value;~Local(){::LocalFree(Value);}} memory{descriptor};
            PSID installer=nullptr;winrt::check_bool(::ConvertStringSidToSidW(L"S-1-5-80-956008885-3418522649-1831038044-1853292631-2271478464",&installer));
            struct Sid{PSID Value;~Sid(){::LocalFree(Value);}} installerOwner{installer};
            auto trusted=[&](PSID value){return Trusted(value)||(value&&::EqualSid(value,installer));};
            if(!trusted(owner)||!acl||!::IsValidAcl(acl))throw winrt::hresult_access_denied();
            for(DWORD index=0;index<acl->AceCount;++index)
            {
                void* raw=nullptr;winrt::check_bool(::GetAce(acl,index,&raw));auto header=static_cast<ACE_HEADER*>(raw);
                if(header->AceFlags&INHERIT_ONLY_ACE||header->AceType==ACCESS_DENIED_ACE_TYPE)continue;
                if(header->AceType!=ACCESS_ALLOWED_ACE_TYPE)throw winrt::hresult_access_denied();auto allowed=static_cast<ACCESS_ALLOWED_ACE*>(raw);auto mask=allowed->Mask;
                GENERIC_MAPPING mapping{FILE_GENERIC_READ,FILE_GENERIC_WRITE,FILE_GENERIC_EXECUTE,FILE_ALL_ACCESS};::MapGenericMask(&mask,&mapping);
                if((mask&(DELETE|WRITE_OWNER|WRITE_DAC|FILE_DELETE_CHILD|FILE_WRITE_ATTRIBUTES|FILE_WRITE_EA))&&!trusted(&allowed->SidStart))throw winrt::hresult_access_denied();
            }
            result.push_back(std::move(file));if(result.size()>128)throw winrt::hresult_invalid_argument();
        }
        return result;
    }
    inline OriginalPresence ProbeOriginal(CheckpointArtifact const& artifact,nlohmann::json const& record)
    {
        try
        {
            if(!record.contains("VolumePath")||!record.contains("StorageRootVolumePath"))return OriginalPresence::Unknown;
            auto path=ValidateVolumePath(record.at("VolumePath").get<std::string>()),root=ValidateVolumePath(record.at("StorageRootVolumePath").get<std::string>());
            if(!Below(path,root)||::_wcsnicmp(path.c_str(),root.c_str(),49))return OriginalPresence::Unknown;
            auto volume=path.substr(0,49);winrt::handle hint(::CreateFileW(volume.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));if(hint.get()==INVALID_HANDLE_VALUE)return OriginalPresence::Unknown;
            FILE_ID_INFO volumeInfo{};winrt::check_bool(::GetFileInformationByHandleEx(hint.get(),FileIdInfo,&volumeInfo,sizeof(volumeInfo)));
            auto separator=artifact.BackingIdentity.find(':');if(std::to_string(volumeInfo.VolumeSerialNumber)!=artifact.BackingIdentity.substr(0,separator))return OriginalPresence::Unknown;
            winrt::handle file;
            try{file=OpenIdentity(hint.get(),artifact.BackingIdentity,FILE_READ_ATTRIBUTES|READ_CONTROL,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE);}
            catch(winrt::hresult_error const& error)
            {if(error.code()==HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))return OriginalPresence::Missing;return OriginalPresence::Unknown;}
            auto observed=Inspect(file.get());
            if(observed.Identity!=artifact.BackingIdentity||observed.Creation!=artifact.CreationTime||::_wcsicmp(VolumePath(file.get()).c_str(),path.c_str()))return OriginalPresence::ChangedOrMoved;
            return OriginalPresence::Present;
        }
        catch(...){return OriginalPresence::Unknown;}
    }
    // A stable volume GUID and file ID select the object. DOS drive-letter
    // reassignment, rename, a new file occupying an old name, and cloned VHD
    // UniqueIds cannot select a different file for the protected disposition.
    class DispositionLease
    {
        std::vector<winrt::handle> Parents;
        winrt::handle Root,File;
        CheckpointArtifact Artifact;
        std::wstring ExpectedPath;
    public:
        DispositionLease(CheckpointArtifact artifact,nlohmann::json const& record):Artifact(std::move(artifact))
        {
            ExpectedPath=ValidateVolumePath(record.at("VolumePath").get<std::string>());
            auto root=ValidateVolumePath(record.at("StorageRootVolumePath").get<std::string>());
            if(!Below(ExpectedPath,root)||::_wcsnicmp(ExpectedPath.c_str(),root.c_str(),49))throw winrt::hresult_access_denied();
            Parents=PinVolumeParents(root);Root=RuntimeStorage::RequireProtectedStorage(root);
            for(auto directory=ExpectedPath.substr(0,ExpectedPath.find_last_of(L'\\'));;)
            {
                Parents.push_back(RuntimeStorage::RequireProtectedStorage(directory));if(!::_wcsicmp(directory.c_str(),root.c_str()))break;
                auto separator=directory.find_last_of(L'\\');if(separator<root.size()||Parents.size()>256)throw winrt::hresult_access_denied();directory.resize(separator);
            }
            File=OpenIdentity(Root.get(),Artifact.BackingIdentity,DELETE|FILE_READ_ATTRIBUTES|READ_CONTROL,0);Verify();
        }
        void Verify()const
        {
            PrivateAcl(File.get());auto observed=Inspect(File.get());
            if(observed.Identity!=Artifact.BackingIdentity||observed.Creation!=Artifact.CreationTime||observed.Write!=Artifact.RetiredWriteTime||
                observed.Change!=Artifact.RetiredChangeTime||observed.Length!=Artifact.RetiredLength||::_wcsicmp(VolumePath(File.get()).c_str(),ExpectedPath.c_str()))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        }
        void Delete()
        {Verify();FILE_DISPOSITION_INFO disposition{};disposition.DeleteFile=TRUE;winrt::check_bool(::SetFileInformationByHandle(File.get(),FileDispositionInfo,&disposition,sizeof(disposition)));File.close();}
    };
}
