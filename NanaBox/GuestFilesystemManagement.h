// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemApproval.h"
#include <filesystem>

namespace NanaBox
{
    struct GuestFilesystemApprovalSelection
    {
        std::string Id,Name;
        std::wstring SourcePath;
        std::uint64_t Revision=0;
    };
    inline bool ValidGuestFilesystemManagedId(std::string const& Id)
    {
        auto value=std::string_view(Id);
        if(value.size()==38&&value.front()=='{'&&value.back()=='}')value=value.substr(1,36);
        if(value.size()!=36)return false;
        bool nonzero=false;
        for(std::size_t i=0;i<value.size();++i)
        {
            auto c=value[i];
            if(i==8||i==13||i==18||i==23){if(c!='-')return false;continue;}
            if(!((c>='0'&&c<='9')||(c>='a'&&c<='f')||(c>='A'&&c<='F')))return false;
            nonzero=nonzero||c!='0';
        }
        return nonzero;
    }
    inline std::wstring GuestFilesystemConfigurationPath(std::wstring const& Path)
    {
        if(Path.empty()||Path.size()>32700||Path.find(L'\0')!=std::wstring::npos||
            !std::filesystem::path(Path).is_absolute())
            throw std::invalid_argument("Save this virtual machine before managing host file access");
        return std::filesystem::path(Path).lexically_normal().wstring();
    }
    inline bool SameGuestFilesystemConfiguration(std::wstring const& Left,std::wstring const& Right)
    {
        auto a=GuestFilesystemConfigurationPath(Left),b=GuestFilesystemConfigurationPath(Right);
        auto result=::CompareStringOrdinal(a.data(),static_cast<int>(a.size()),b.data(),static_cast<int>(b.size()),TRUE);
        if(!result)throw std::runtime_error("Cannot compare managed configuration paths");
        return result==CSTR_EQUAL;
    }
    inline GuestFilesystemApprovalSelection SelectGuestFilesystemApproval(nlohmann::json const& Catalog,
        std::wstring const& ConfigurationPath)
    {
        auto path=GuestFilesystemConfigurationPath(ConfigurationPath);
        if(!Catalog.is_object()||!Catalog.value("Success",false)||!Catalog.at("Machines").is_array()||
            Catalog.at("Machines").size()>4096)throw std::invalid_argument("Invalid runtime service catalog");
        GuestFilesystemApprovalSelection selected;bool found=false;
        for(auto const& entry:Catalog.at("Machines"))
        {
            auto utf8=entry.at("SourcePath").get<std::string>();
            if(utf8.empty()||utf8.size()>131072)throw std::invalid_argument("Invalid managed configuration path");
            auto count=::MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,utf8.data(),static_cast<int>(utf8.size()),nullptr,0);
            if(!count)throw std::invalid_argument("Invalid managed configuration path encoding");
            std::wstring source(count,L'\0');
            if(::MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,utf8.data(),static_cast<int>(utf8.size()),source.data(),count)!=count)
                throw std::invalid_argument("Invalid managed configuration path encoding");
            if(!SameGuestFilesystemConfiguration(path,source))continue;
            if(found)throw std::invalid_argument("The configuration has more than one managed registration");
            found=true;selected.Id=entry.at("Id").get<std::string>();selected.Name=entry.at("Name").get<std::string>();
            if(!ValidGuestFilesystemManagedId(selected.Id)||
                selected.Name.size()>2048||selected.Name.find('\0')!=std::string::npos)
                throw std::invalid_argument("Invalid managed virtual machine identity");
            selected.SourcePath=path;
            auto approval=entry.value("GuestFilesystemApproval",nlohmann::json());
            if(!approval.is_null())
            {
                if(!approval.is_object()||approval.size()!=2||!approval.contains("Access"))
                    throw std::invalid_argument("Invalid protected guest filesystem approval");
                selected.Revision=GuestFilesystemApprovalRevision(approval.at("Revision"));
                if(!selected.Revision)throw std::invalid_argument("Invalid protected guest filesystem revision");
                // A damaged Access value must not prevent explicit revocation.
            }
        }
        if(!found)throw std::invalid_argument("Register this virtual machine with the host runtime service first");
        return selected;
    }
    inline nlohmann::json MakeGuestFilesystemApprovalRequest(GuestFilesystemApprovalSelection const& Selected,
        std::wstring const& ConfigurationPath,bool Revoke,GuestFilesystemAccessConfiguration const& Access)
    {
        if(!ValidGuestFilesystemManagedId(Selected.Id)||!SameGuestFilesystemConfiguration(Selected.SourcePath,ConfigurationPath))
            throw std::invalid_argument("Reload host authorization for the selected virtual machine");
        nlohmann::json request={{"Action",Revoke?"RevokeGuestFilesystemAccess":"ApproveGuestFilesystemAccess"},
            {"Id",Selected.Id},{"ExpectedRevision",Selected.Revision}};
        if(!Revoke)
        {
            ValidateGuestFilesystemAccess(Access);
            if(!Access.Enabled)throw std::invalid_argument("Enable the guest file access request before approving it");
            request["Access"]=FromGuestFilesystemAccess(Access);
        }
        return request;
    }
}
