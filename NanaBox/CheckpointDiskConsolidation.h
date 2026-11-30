// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointDisk.h"
#include "CheckpointArtifactFile.h"
#include "Utils.h"
#include <virtdisk.h>
#include <filesystem>
#include <set>
#include <vector>
#pragma comment(lib,"virtdisk.lib")

namespace NanaBox::CheckpointConsolidation
{
    inline GET_VIRTUAL_DISK_INFO Information(HANDLE disk,GET_VIRTUAL_DISK_INFO_VERSION version)
    {
        GET_VIRTUAL_DISK_INFO value{};value.Version=version;ULONG size=sizeof(value);
        winrt::check_hresult(HRESULT_FROM_WIN32(::GetVirtualDiskInformation(disk,&size,&value,nullptr)));return value;
    }
    inline winrt::handle Open(std::wstring const& path)
    {
        VIRTUAL_STORAGE_TYPE type{VIRTUAL_STORAGE_TYPE_DEVICE_UNKNOWN,VIRTUAL_STORAGE_TYPE_VENDOR_UNKNOWN};
        OPEN_VIRTUAL_DISK_PARAMETERS parameters{};parameters.Version=OPEN_VIRTUAL_DISK_VERSION_1;
        HANDLE raw=nullptr;winrt::check_hresult(HRESULT_FROM_WIN32(::OpenVirtualDisk(&type,path.c_str(),
            VIRTUAL_DISK_ACCESS_GET_INFO,OPEN_VIRTUAL_DISK_FLAG_NONE,&parameters,&raw)));return winrt::handle(raw);
    }
    inline std::wstring Parent(HANDLE disk)
    {
        ULONG size=sizeof(GET_VIRTUAL_DISK_INFO)+2048;
        for(unsigned attempt=0;attempt<4;++attempt)
        {
            if(size>65536||size<sizeof(GET_VIRTUAL_DISK_INFO))throw winrt::hresult_invalid_argument();
            std::vector<std::uint64_t> buffer((size+7)/8,0);auto value=reinterpret_cast<GET_VIRTUAL_DISK_INFO*>(buffer.data());
            value->Version=GET_VIRTUAL_DISK_INFO_PARENT_LOCATION;auto capacity=static_cast<ULONG>(buffer.size()*8);size=capacity;
            auto result=::GetVirtualDiskInformation(disk,&size,value,nullptr);if(result==ERROR_INSUFFICIENT_BUFFER)continue;
            winrt::check_hresult(HRESULT_FROM_WIN32(result));
            if(!value->ParentLocation.ParentResolved)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND));
            auto offset=reinterpret_cast<BYTE*>(value->ParentLocation.ParentLocationBuffer)-reinterpret_cast<BYTE*>(value);
            if(offset>=capacity)throw winrt::hresult_invalid_argument();auto count=(capacity-offset)/sizeof(wchar_t);
            auto length=::wcsnlen_s(value->ParentLocation.ParentLocationBuffer,count);
            if(!length||length>=count)throw winrt::hresult_invalid_argument();
            return ::GetAbsolutePath(std::wstring(value->ParentLocation.ParentLocationBuffer,length));
        }
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_RETRY));
    }
    inline bool Same(CheckpointDiskInformation const& left,CheckpointDiskInformation const& right)
    {
        return left.BackingIdentity==right.BackingIdentity&&left.Identifier==right.Identifier&&
            left.VirtualSize==right.VirtualSize&&left.StorageType==right.StorageType&&left.SectorSize==right.SectorSize;
    }
    struct Source
    {
        std::wstring Path;
        std::vector<winrt::file_handle> Directories;
        winrt::file_handle Guard;
        CheckpointDiskInformation Identity;
        explicit Source(std::wstring path):Path(std::move(path))
        {
            // Deny ancestor rename/deletion as well as source-file writes;
            // CreateVirtualDisk receives names rather than our pinned handles.
            for(auto directory=std::filesystem::path(Path).parent_path();!directory.empty();)
            {
                winrt::file_handle handle(::CreateFileW(directory.c_str(),FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,
                    FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
                if(!handle)winrt::throw_last_error();FILE_ATTRIBUTE_TAG_INFO tag{};
                winrt::check_bool(::GetFileInformationByHandleEx(handle.get(),FileAttributeTagInfo,&tag,sizeof(tag)));
                if(!(tag.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)||(tag.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))
                    throw winrt::hresult_access_denied(L"Consolidation source paths cannot traverse links.");
                Directories.emplace_back(std::move(handle));if(Directories.size()>128)throw winrt::hresult_invalid_argument();
                auto parent=directory.parent_path();if(parent==directory)break;directory=std::move(parent);
            }
            Guard.attach(::CreateFileW(Path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            if(!Guard)winrt::throw_last_error();
            FILE_ATTRIBUTE_TAG_INFO attributes{};FILE_STANDARD_INFO standard{};
            winrt::check_bool(::GetFileInformationByHandleEx(Guard.get(),FileAttributeTagInfo,&attributes,sizeof(attributes)));
            winrt::check_bool(::GetFileInformationByHandleEx(Guard.get(),FileStandardInfo,&standard,sizeof(standard)));
            if((attributes.FileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY))||standard.NumberOfLinks!=1)
                throw winrt::hresult_access_denied(L"Consolidation requires regular, singly linked source disks.");
            Identity=QueryCheckpointDisk(Path);
        }
    };
    // The owner must first prove a stopped VM and durably journal this NEW
    // target. Every backing file in the resolved source chain is held against
    // writes/deletion during copying. Parents and external children are retained.
    // Failed/partial target files are deliberately never deleted or reused here.
    inline CheckpointDiskInformation CreateStandalone(std::wstring const& sourcePath,std::wstring const& targetPath,
        CheckpointDiskInformation const& expected)
    {
        auto source=::GetAbsolutePath(sourcePath),target=::GetAbsolutePath(targetPath);
        if(!::_wcsicmp(source.c_str(),target.c_str()))throw winrt::hresult_invalid_argument();
        std::vector<Source> chain;std::set<std::string> identities;winrt::guid requiredParent{};
        for(auto path=source;;)
        {
            if(chain.size()>=256)throw winrt::hresult_invalid_argument(L"The source disk chain is too deep.");
            chain.emplace_back(path);auto const& item=chain.back();
            if(requiredParent!=winrt::guid{}&&item.Identity.Identifier!=requiredParent)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The resolved parent disk identity changed.");
            if(!identities.emplace(item.Identity.BackingIdentity).second)throw winrt::hresult_invalid_argument(L"The source disk chain is cyclic.");
            auto disk=Open(path);auto subtype=Information(disk.get(),GET_VIRTUAL_DISK_INFO_PROVIDER_SUBTYPE).ProviderSubtype;
            // Microsoft provider subtypes: fixed=2, dynamic=3, differencing=4.
            if(subtype==2||subtype==3)break;
            if(subtype!=4)throw winrt::hresult_not_implemented(L"The source disk subtype is not supported.");
            auto parent=Parent(disk.get());auto id=Information(disk.get(),GET_VIRTUAL_DISK_INFO_PARENT_IDENTIFIER).ParentIdentifier;
            requiredParent=winrt::guid(id);
            if(requiredParent==winrt::guid{})throw winrt::hresult_invalid_argument(L"A differencing disk has no parent identity.");
            path=std::move(parent);
        }
        if(!Same(chain.front().Identity,expected))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        VIRTUAL_STORAGE_TYPE type{expected.StorageType,VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT};
        CREATE_VIRTUAL_DISK_PARAMETERS parameters{};parameters.Version=CREATE_VIRTUAL_DISK_VERSION_2;
        parameters.Version2.UniqueId=expected.Identifier;parameters.Version2.SourcePath=source.c_str();
        parameters.Version2.SourceVirtualStorageType=type;parameters.Version2.SectorSizeInBytes=expected.SectorSize;
        CheckpointArtifacts::CreationSecurity security;
        HANDLE raw=nullptr;auto status=::CreateVirtualDisk(&type,target.c_str(),VIRTUAL_DISK_ACCESS_NONE,security.Descriptor,
            CREATE_VIRTUAL_DISK_FLAG_NONE,0,&parameters,nullptr,&raw);
        winrt::check_hresult(HRESULT_FROM_WIN32(status));winrt::handle created(raw);
        if(Information(created.get(),GET_VIRTUAL_DISK_INFO_PROVIDER_SUBTYPE).ProviderSubtype!=3)
            throw winrt::hresult_error(E_FAIL,L"The consolidation output is not a standalone dynamic disk.");
        created.close();
        // Do not durably acknowledge TargetInfo before the copied backing data
        // has reached the filesystem's flush boundary.
        winrt::file_handle durable(::CreateFileW(target.c_str(),GENERIC_READ|GENERIC_WRITE,FILE_SHARE_READ,
            nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(!durable)winrt::throw_last_error();winrt::check_bool(::FlushFileBuffers(durable.get()));
        auto result=QueryCheckpointDisk(target);
        if(identities.count(result.BackingIdentity)||result.VirtualSize!=expected.VirtualSize||
            result.StorageType!=expected.StorageType||result.SectorSize!=expected.SectorSize)
            throw winrt::hresult_error(E_FAIL,L"The consolidation output identity could not be verified.");
        for(auto const& item:chain)if(!Same(QueryCheckpointDisk(item.Path),item.Identity))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"A source disk changed during consolidation.");
        return result;
    }
}
