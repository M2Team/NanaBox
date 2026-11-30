// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemAccessSettings.h"
#include <functional>
#include <set>
#include <winrt/base.h>
#pragma comment(lib,"ole32.lib")

namespace NanaBox
{
    // A complete browse is assembled privately. Never publish an earlier page
    // after a later page fails or a service restart changes its identity.
    inline nlohmann::json CollectGuestFilesystemInventory(
        std::function<nlohmann::json(std::uint32_t)> const& ReadPage,
        std::function<void()> const& CheckDeadline)
    {
        using Json=nlohmann::json;
        if(!ReadPage||!CheckDeadline)throw std::invalid_argument("Missing discovery callbacks");
        Json items=Json::array(),service;
        std::set<std::wstring> ids;
        std::vector<std::wstring> aliases;
        std::uint32_t offset=0;
        // Bound both memory and calls even if the service/catalog changes on
        // every page. The caller may retry; a truncated browse is not success.
        constexpr std::uint32_t limit=4096;
        for(;;)
        {
            CheckDeadline();auto page=ReadPage(offset);CheckDeadline();
            if(page.at("Version")!=1||!page.at("Success").is_boolean()||!page.at("Success").get<bool>()||
                !page.at("Complete").is_boolean()||!page.at("Items").is_array())
                throw std::runtime_error("Invalid discovery page");
            auto const& instance=page.at("ServiceInstance");
            auto positive=[](Json const& value,std::uint64_t maximum)
            {
                return (value.is_number_unsigned()||(value.is_number_integer()&&value.get<std::int64_t>()>0))&&
                    value.get<std::uint64_t>()>0&&value.get<std::uint64_t>()<=maximum;
            };
            if(!instance.is_object()||instance.size()!=2||
                !positive(instance.at("ProcessId"),UINT32_MAX)||!positive(instance.at("ProcessCreationTime"),UINT64_MAX))
                throw std::runtime_error("Invalid discovery service identity");
            if(offset==0)service=instance;
            else if(service!=instance)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_RETRY),L"The discovery service restarted");
            auto const& entries=page.at("Items");auto count=entries.size();
            bool complete=page.at("Complete").get<bool>();
            if(count>8||(!complete&&count!=8)||count>limit-offset||
                page.at("NextOffset")!=offset+count)
                throw std::runtime_error("Invalid discovery cursor or collection limit");
            for(auto const& entry:entries)
            {
                CheckDeadline();
                auto id=winrt::to_hstring(entry.at("Id").get<std::string>());
                GUID parsed=winrt::guid(id);wchar_t canonical[39]{};
                if(::IsEqualGUID(parsed,GUID{})||!::StringFromGUID2(parsed,canonical,ARRAYSIZE(canonical)))
                    throw std::runtime_error("Invalid discovery registration identity");
                if(!ids.emplace(canonical).second)
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_RETRY),L"Guest registrations changed during discovery");
                GuestFilesystemAccessConfiguration access;access.Alias=entry.at("Alias").get<std::string>();
                ValidateGuestFilesystemAccess(access);
                auto alias=winrt::to_hstring(access.Alias);
                if(alias.empty())throw std::runtime_error("Empty discovery alias");
                for(auto const& previous:aliases)
                    if(::CompareStringOrdinal(previous.data(),static_cast<int>(previous.size()),alias.data(),
                        static_cast<int>(alias.size()),TRUE)==CSTR_EQUAL)
                        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_RETRY),L"Guest aliases changed during discovery");
                aliases.emplace_back(alias.c_str());items.push_back(entry);
            }
            offset+=static_cast<std::uint32_t>(count);
            if(complete)break;
            if(offset==limit)throw std::runtime_error("Discovery collection limit exceeded");
        }
        CheckDeadline();
        // This is a bounded browse, not an atomic catalog snapshot. A mount
        // must independently revalidate approval and the live runtime epoch.
        return {{"Version",1},{"Success",true},{"Items",std::move(items)},
            {"Complete",true},{"ServiceInstance",std::move(service)}};
    }
}
