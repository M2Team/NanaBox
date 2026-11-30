// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsProcessRequest.h"
#include "RuntimeService.h"
#include "Utils.h"
#include <functional>
#include <mutex>

namespace NanaBox
{
    struct GuestProcessViewOperations
    {
        std::function<nlohmann::json()> Bind;
        std::function<nlohmann::json(nlohmann::json const&)> Execute;
    };
    inline GuestProcessViewOperations CreateGuestProcessManagementOperations(std::wstring path)
    {
        struct State
        {
            std::wstring Path;std::mutex Gate;std::string ManagedId;nlohmann::json Instance=nullptr;
            void RequireRegistration()
            {
                auto catalog=ExecuteRuntimeServiceAction({{"Action","List"}});std::string selected;unsigned matches=0;
                for(auto const& machine:catalog.at("Machines"))
                    if(!::_wcsicmp(::GetAbsolutePath(winrt::to_hstring(machine.at("SourcePath").get<std::string>()).c_str()).c_str(),Path.c_str()))
                    {selected=CanonicalNativeCheckpointId(machine.at("Id").get<std::string>());++matches;}
                if(matches!=1||(!ManagedId.empty()&&ManagedId!=selected))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"Select a registered running VM and reopen process management.");ManagedId=selected;
            }
            nlohmann::json Bind()
            {
                std::lock_guard lock(Gate);RequireRegistration();auto result=ExecuteRuntimeServiceAction({{"Action","GuestProcessStatus"},{"Id",ManagedId}});
                Instance=result.at("Instance");return result;
            }
            nlohmann::json Execute(nlohmann::json const& request)
            {
                (void)HcsWorkflows::ParseProcessRequest(request);std::lock_guard lock(Gate);RequireRegistration();
                if(Instance.is_null())throw winrt::hresult_error(RO_E_CLOSED);
                return ExecuteRuntimeServiceAction({{"Action","GuestProcess"},{"Id",ManagedId},{"ExpectedInstance",Instance},{"Request",request}});
            }
        };
        auto state=std::make_shared<State>();state->Path=::GetAbsolutePath(path.c_str());
        return {[state](){return state->Bind();},[state](nlohmann::json const& request){return state->Execute(request);}};
    }
}
