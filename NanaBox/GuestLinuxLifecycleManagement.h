// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestLinuxLifecycleView.h"
#include "RuntimeService.h"
#include "RuntimeControlProtocol.h"
#include "MirroredNetworking.h"
#include "Utils.h"
#include <mutex>

namespace NanaBox
{
    inline GuestLinuxLifecycleOperations CreateGuestLinuxLifecycleOperations(std::wstring path)
    {
        struct State
        {
            std::wstring Path;std::string ManagedId;std::mutex Gate;nlohmann::json Instance=nullptr;
            winrt::guid Runtime()
            {
                auto list=ExecuteRuntimeServiceAction({{"Action","List"}});std::string selected;unsigned matches=0;
                for(auto const& item:list.at("Machines"))
                    if(!::_wcsicmp(::GetAbsolutePath(winrt::to_hstring(item.at("SourcePath").get<std::string>()).c_str()).c_str(),Path.c_str()))
                    {selected=CanonicalNativeCheckpointId(item.at("Id").get<std::string>());++matches;}
                if(matches!=1||(!ManagedId.empty()&&ManagedId!=selected))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The runtime registration changed; reopen guest lifecycle management.");ManagedId=selected;
                auto status=ExecuteRuntimeServiceAction({{"Action","GuestRuntimeStatus"},{"Id",ManagedId}});auto current=status.at("Instance");
                if(!Instance.is_null())RuntimeControlDetail::RequireInstance(Instance,current);else Instance=current;
                if(status.value("State",std::string())!="Running")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY),L"The guest must be running before lifecycle work.");
                return winrt::guid(CanonicalNativeCheckpointId(status.at("RuntimeId").get<std::string>()));
            }
            nlohmann::json Query()
            {std::lock_guard lock(Gate);auto runtime=Runtime();auto result=QueryGuestLinuxLifecycle(runtime);if(Runtime()!=runtime)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));return result;}
            nlohmann::json Shutdown(std::string const& boot,std::string const& nonce)
            {std::lock_guard lock(Gate);return RequestGuestLinuxShutdown(Runtime(),boot,nonce);}
        };
        auto state=std::make_shared<State>();state->Path=::GetAbsolutePath(path.c_str());
        return {[state](){return state->Query();},[state](std::string const& boot,std::string const& nonce){return state->Shutdown(boot,nonce);}};
    }
}
