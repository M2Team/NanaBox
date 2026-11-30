// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemApproval.h"
#include <functional>
#include <algorithm>
#include <cstdint>

namespace NanaBox
{
    inline constexpr std::size_t GuestFilesystemInventoryPageSize=8;
    // Discovery contains only approved aliases and a verified runtime binding.
    // It never includes source/configuration paths or other users' approvals.
    // CallerSid comes from authenticated Windows token inspection, never JSON.
    inline nlohmann::json BuildGuestFilesystemInventoryPage(nlohmann::json const& Machines,
        std::string const& CallerSid,std::uint32_t Offset,
        std::function<nlohmann::json(std::string const&)> const& ReadRuntime,
        std::function<void()> const& CheckDeadline)
    {
        using Json=nlohmann::json;
        if(!Machines.is_array()||Machines.size()>UINT32_MAX||Offset>Machines.size()||
            !IsGuestFilesystemAccountSid(CallerSid)||!ReadRuntime||!CheckDeadline)
            throw std::invalid_argument("Invalid guest filesystem discovery request");
        Json entries=Json::array();std::size_t visible=0;bool more=false;
        for(auto const& machine:Machines)
        {
            CheckDeadline();
            auto approval=machine.value("GuestFilesystemApproval",Json());
            if(approval.is_null())continue;
            if(!approval.is_object()||approval.size()!=2||!approval.contains("Access"))
                throw std::invalid_argument("Invalid protected filesystem discovery policy");
            auto access=ToGuestFilesystemAccess(approval.at("Access"));
            if(!access.Enabled||std::find(access.AuthorizedUserSids.begin(),access.AuthorizedUserSids.end(),CallerSid)==access.AuthorizedUserSids.end())
                continue;
            auto revision=GuestFilesystemApprovalRevision(approval.at("Revision"));
            if(!revision)throw std::invalid_argument("Invalid protected filesystem discovery revision");
            // This is only a cheap prefilter. Running metadata alone cannot
            // produce an entry: ReadRuntime must pin and query the live owner.
            if(machine.value("Phase",std::string())!="Running")continue;
            // The cursor counts only this account's approved running entries.
            // Exposing an index in Machines would reveal other users' VM count.
            if(visible++<Offset)continue;
            if(entries.size()==GuestFilesystemInventoryPageSize){more=true;break;}
            auto id=machine.at("Id").get<std::string>();
            ValidateGuestFilesystemAliasReservation(Machines,id,access);
            auto bound=ReadRuntime(id);CheckDeadline();
            if(!bound.at("Ready").is_boolean()||!bound.at("Ready").get<bool>()||
                bound.at("Alias")!=access.Alias||bound.at("ReadOnly")!=access.ReadOnly||
                bound.at("ApprovalRevision")!=revision||!bound.at("Instance").is_object())
                throw std::runtime_error("Guest filesystem discovery changed during enumeration");
            entries.push_back({{"Id",id},{"Alias",access.Alias},{"ReadOnly",access.ReadOnly},
                {"ApprovalRevision",revision},{"Instance",bound.at("Instance")}});
        }
        CheckDeadline();
        if(!more&&Offset>visible)throw std::invalid_argument("Invalid filesystem discovery cursor");
        auto nextOffset=Offset+static_cast<std::uint32_t>(entries.size());
        return {{"Version",1},{"Success",true},{"Items",std::move(entries)},
            {"NextOffset",nextOffset},{"Complete",!more}};
    }

    // Before publishing a page, reread protected policy. Revoked/renamed or
    // replaced registrations invalidate the whole page rather than exposing a
    // partial successful result with stale authorization.
    inline void ConfirmGuestFilesystemInventoryPolicy(nlohmann::json const& Machines,
        std::string const& CallerSid,nlohmann::json const& Page)
    {
        if(!Machines.is_array()||!IsGuestFilesystemAccountSid(CallerSid)||
            !Page.at("Items").is_array()||Page.at("Items").size()>GuestFilesystemInventoryPageSize)
            throw std::invalid_argument("Invalid filesystem discovery confirmation");
        for(auto const& item:Page.at("Items"))
        {
            auto id=item.at("Id").get<std::string>();unsigned matches=0;
            for(auto const& machine:Machines)if(machine.at("Id")==id)
            {
                ++matches;auto const& approval=machine.at("GuestFilesystemApproval");
                auto access=ToGuestFilesystemAccess(approval.at("Access"));
                if(!access.Enabled||std::find(access.AuthorizedUserSids.begin(),access.AuthorizedUserSids.end(),CallerSid)==access.AuthorizedUserSids.end()||
                    machine.value("Phase",std::string())!="Running"||item.at("Alias")!=access.Alias||
                    item.at("ReadOnly")!=access.ReadOnly||item.at("ApprovalRevision")!=GuestFilesystemApprovalRevision(approval.at("Revision")))
                    throw std::runtime_error("Guest filesystem discovery authorization changed");
                ValidateGuestFilesystemAliasReservation(Machines,id,access);
            }
            if(matches!=1)throw std::runtime_error("Guest filesystem discovery registration changed");
        }
    }
}
