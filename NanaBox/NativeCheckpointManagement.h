// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "NativeCheckpointManagerView.h"
#include "VirtualMachineRuntime.h"
#include "RuntimeService.h"
#include "NativeCheckpointListing.h"
#include "Utils.h"
#include <mutex>

namespace NanaBox
{
    inline NativeCheckpointViewOperations CreateNativeCheckpointManagementOperations(std::wstring path)
    {
        struct State
        {
            std::wstring Path;std::mutex Gate;bool Resolved=false;std::string ManagedId;
            nlohmann::json Instance=nullptr;
            nlohmann::json Execute(nlohmann::json const& request)
            {
                auto operation=ParseNativeCheckpointRequest(request);std::lock_guard lock(Gate);
                auto catalog=ExecuteRuntimeServiceAction({{"Action","List"}});std::string selected;unsigned matches=0;
                for(auto const& machine:catalog.at("Machines"))
                    if(!::_wcsicmp(::GetAbsolutePath(winrt::to_hstring(machine.at("SourcePath").get<std::string>()).c_str()).c_str(),Path.c_str()))
                    {selected=CanonicalNativeCheckpointId(machine.at("Id").get<std::string>());++matches;}
                if(matches>1)throw winrt::hresult_access_denied(L"The managed configuration identity is ambiguous.");
                if(!Resolved){ManagedId=selected;Resolved=true;}
                else if(selected!=ManagedId)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"The runtime registration changed; reopen checkpoint management.");
                if(!ManagedId.empty())
                {
                    nlohmann::json action={{"Action","NativeCheckpoint"},{"Id",ManagedId},{"Request",request}};
                    if((operation.Action!=NativeCheckpointAction::List||operation.Offset)&&!Instance.is_null())action["ExpectedInstance"]=Instance;
                    auto result=ExecuteRuntimeServiceAction(action);
                    if(!result.value("Success",false))throw winrt::hresult_error(E_FAIL,winrt::to_hstring(result.value("Message",std::string("Checkpoint operation failed"))));
                    Instance=result.value("Instance",nlohmann::json(nullptr));return result;
                }
                // This path never starts a VM. Storage mutation independently
                // proves stopped ownership; a live direct frontend uses its
                // owner queue instead of being displaced by this settings page.
                VirtualMachineRuntime stopped(Path);return stopped.ExecuteNativeCheckpointRequest(request,{});
            }
        };
        auto state=std::make_shared<State>();state->Path=::GetAbsolutePath(path);
        NativeCheckpointViewOperations operations;
        operations.Read=[state](){return ReadNativeCheckpointManagementTree([state](nlohmann::json const& request){return state->Execute(request);});};
        operations.Execute=[state](nlohmann::json const& request){return state->Execute(request);};return operations;
    }
}
