// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestGpuPackageView.h"
#include "MirroredNetworking.h"
#include "RuntimeControlProtocol.h"
#include "RuntimeService.h"
#include "Utils.h"
#include <mutex>

namespace NanaBox
{
inline GuestGpuPackageOperations CreateGuestGpuPackageOperations(std::wstring path)
{
    struct State
    {
        std::wstring Path;
        std::string ManagedId;
        std::mutex Gate;
        nlohmann::json Instance = nullptr;
        nlohmann::json Execute(std::string const &action, nlohmann::json const &settings)
        {
            std::lock_guard lock(Gate);
            auto catalog = ExecuteRuntimeServiceAction({{"Action", "List"}});
            std::string selected;
            unsigned matches = 0;
            for (auto const &entry : catalog.at("Machines"))
                if (!::_wcsicmp(
                        ::GetAbsolutePath(winrt::to_hstring(entry.at("SourcePath").get<std::string>()).c_str()).c_str(),
                        Path.c_str()))
                {
                    selected = CanonicalNativeCheckpointId(entry.at("Id").get<std::string>());
                    ++matches;
                }
            if (matches != 1 || (!ManagedId.empty() && ManagedId != selected))
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
                                           L"The guest registration changed; reopen GPU maintenance.");
            ManagedId = selected;
            auto status = ExecuteRuntimeServiceAction({{"Action", "GuestRuntimeStatus"}, {"Id", ManagedId}});
            auto current = status.at("Instance");
            if (Instance.is_null())
                Instance = current;
            else
                RuntimeControlDetail::RequireInstance(Instance, current);
            if (status.value("State", std::string()) != "Running")
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY),
                                           L"The guest must be running before GPU package maintenance.");
            return RequestGuestGpuMaintenance(
                winrt::guid(CanonicalNativeCheckpointId(status.at("RuntimeId").get<std::string>())), action, settings);
        }
    };
    auto state = std::make_shared<State>();
    state->Path = ::GetAbsolutePath(path.c_str());
    return {[state](std::string const &action, nlohmann::json const &settings) {
        return state->Execute(action, settings);
    }};
}
} // namespace NanaBox
