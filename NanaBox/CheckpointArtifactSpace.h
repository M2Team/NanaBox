// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointDiskConsolidation.h"
#include <limits>
#include <algorithm>

namespace NanaBox
{
    inline std::uint64_t CheckpointSpaceAdd(std::uint64_t left,std::uint64_t right)
    {
        if(right>(std::numeric_limits<std::uint64_t>::max)()-left)throw winrt::hresult_invalid_argument();return left+right;
    }
    inline void RequireCheckpointAvailableSpace(std::wstring const& target,std::uint64_t payloadBytes)
    {
        auto directory=std::filesystem::path(::GetAbsolutePath(target)).parent_path();ULARGE_INTEGER available{},total{},free{};
        winrt::check_bool(::GetDiskFreeSpaceExW(directory.c_str(),&available,&total,&free));
        // Keep a safety margin for metadata/journal publication and the source
        // guest's later continuation. Never deliberately consume the last byte.
        auto required=CheckpointSpaceAdd(payloadBytes,64ull*1024*1024);
        if(available.QuadPart<required)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_DISK_FULL),L"Checkpoint storage is waiting for sufficient free space.");
    }
    inline void RequireCheckpointStateCopySpace(std::wstring const& source,std::wstring const& target)
    {
        auto path=::GetAbsolutePath(source);winrt::handle file(::CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();FILE_STANDARD_INFO size{};FILE_ATTRIBUTE_TAG_INFO attributes{};
        winrt::check_bool(::GetFileInformationByHandleEx(file.get(),FileStandardInfo,&size,sizeof(size)));
        winrt::check_bool(::GetFileInformationByHandleEx(file.get(),FileAttributeTagInfo,&attributes,sizeof(attributes)));
        if(size.EndOfFile.QuadPart<0||size.Directory||size.NumberOfLinks!=1||(attributes.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))throw winrt::hresult_invalid_argument();
        RequireCheckpointAvailableSpace(target,static_cast<std::uint64_t>(size.EndOfFile.QuadPart));
    }
    inline void RequireCheckpointDiskCopySpace(std::wstring const& source,std::wstring const& target)
    {
        std::vector<CheckpointConsolidation::Source> pinned;std::set<std::string> identities;std::uint64_t logicalFiles=0,virtualSize=0;winrt::guid expectedParent{};
        for(auto path=::GetAbsolutePath(source);;)
        {
            if(pinned.size()>=256)throw winrt::hresult_invalid_argument();pinned.emplace_back(path);auto const& file=pinned.back();
            if((expectedParent!=winrt::guid{}&&file.Identity.Identifier!=expectedParent)||!identities.emplace(file.Identity.BackingIdentity).second)throw winrt::hresult_invalid_argument();
            if(pinned.size()==1)virtualSize=file.Identity.VirtualSize;
            FILE_STANDARD_INFO size{};winrt::check_bool(::GetFileInformationByHandleEx(file.Guard.get(),FileStandardInfo,&size,sizeof(size)));
            if(size.EndOfFile.QuadPart<0)throw winrt::hresult_invalid_argument();logicalFiles=CheckpointSpaceAdd(logicalFiles,static_cast<std::uint64_t>(size.EndOfFile.QuadPart));
            auto disk=CheckpointConsolidation::Open(path);auto subtype=CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_PROVIDER_SUBTYPE).ProviderSubtype;
            if(subtype==2||subtype==3)break;if(subtype!=4)throw winrt::hresult_not_implemented();
            expectedParent=winrt::guid(CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_PARENT_IDENTIFIER).ParentIdentifier);
            if(expectedParent==winrt::guid{})throw winrt::hresult_invalid_argument();path=CheckpointConsolidation::Parent(disk.get());
        }
        // Logical file lengths conservatively bound the source chain's payload
        // without assuming sparse allocation or counting overlapping data twice.
        // Reserve BAT/bitmap/header and block-rounding overhead separately.
        auto payload=(std::min)(virtualSize,logicalFiles);
        auto bitmap=virtualSize/32768+(virtualSize%32768?1:0);
        auto bat=CheckpointSpaceAdd(virtualSize/(1024*1024),1)*8;
        auto headers=CheckpointSpaceAdd(32ull*1024*1024,static_cast<std::uint64_t>(pinned.size())*32ull*1024*1024);
        RequireCheckpointAvailableSpace(target,CheckpointSpaceAdd(CheckpointSpaceAdd(payload,bitmap),CheckpointSpaceAdd(bat,headers)));
    }
}
