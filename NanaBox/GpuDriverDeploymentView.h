// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "NanaBox.Configuration.Specification.h"
#include <Mile.Json.h>
#include <functional>
#include <memory>
#include <vector>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>

namespace NanaBox
{
inline winrt::Windows::Foundation::IAsyncAction ShowGpuDriverDeployment(
    winrt::Windows::UI::Xaml::FrameworkElement anchor, GpuConfiguration const &policy,
    std::function<nlohmann::json(nlohmann::json const &)> execute)
{
    namespace Xaml = winrt::Windows::UI::Xaml;
    namespace Controls = Xaml::Controls;
    using Json = nlohmann::json;
    if (!anchor || !anchor.IsLoaded() || !anchor.XamlRoot() || !execute)
        co_return;
    struct State
    {
        Controls::ContentDialog Dialog;
        Controls::ListView Adapters;
        Controls::CheckBox All;
        Controls::ComboBox Target;
        Controls::TextBlock Note, Result;
        std::function<Json(Json const &)> Execute;
        std::string Fingerprint;
        Json InspectedSelection = nullptr;
        std::string InspectedTarget;
        bool Chinese = false, Closed = false, Busy = false;
        winrt::hstring Text(wchar_t const *en, wchar_t const *zh) const
        {
            return Chinese ? zh : en;
        }
        Json Selection() const
        {
            auto devices = Json::array();
            if (!All.IsChecked().Value())
                for (auto const &item : Adapters.SelectedItems())
                    devices.push_back(
                        winrt::to_string(winrt::unbox_value<winrt::hstring>(item.as<Controls::ListViewItem>().Tag())));
            if (!All.IsChecked().Value() && devices.empty())
                throw winrt::hresult_invalid_argument(L"Select at least one host graphics adapter.");
            return {{"All", All.IsChecked().Value()}, {"Devices", devices}};
        }
        std::string TargetName() const
        {
            return Target.SelectedIndex() == 0 ? "Linux" : "Windows";
        }
        void Invalidate()
        {
            Fingerprint.clear();
            Buttons();
        }
        void Buttons()
        {
            Adapters.IsEnabled(!Busy && !All.IsChecked().Value());
            All.IsEnabled(!Busy);
            Target.IsEnabled(!Busy);
            Dialog.IsPrimaryButtonEnabled(!Busy);
            Dialog.IsSecondaryButtonEnabled(!Busy && !Fingerprint.empty());
        }
    };
    auto state = std::make_shared<State>();
    state->Chinese = PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE;
    state->Execute = std::move(execute);
    state->Dialog.XamlRoot(anchor.XamlRoot());
    state->Dialog.Title(winrt::box_value(state->Text(L"GPU-PV driver deployment", L"GPU-PV 驱动部署")));
    state->Dialog.PrimaryButtonText(state->Text(L"Inspect selected drivers", L"检查所选驱动"));
    state->Dialog.SecondaryButtonText(state->Text(L"Export offline package", L"导出离线包"));
    state->Dialog.CloseButtonText(state->Text(L"Close", L"关闭"));
    state->All.Content(
        winrt::box_value(state->Text(L"All partitionable adapters (Mirror policy)", L"全部可分区显卡（Mirror 策略）")));
    state->All.IsChecked(policy.AssignmentMode == GpuAssignmentMode::Mirror);
    state->Adapters.SelectionMode(Controls::ListViewSelectionMode::Multiple);
    state->Adapters.MaxHeight(220);
    state->Target.Header(winrt::box_value(state->Text(L"Guest package target", L"客体部署包目标")));
    for (auto label : {L"Linux GPU-PV user-mode libraries", L"Windows installed driver packages"})
    {
        Controls::ComboBoxItem item;
        item.Content(winrt::box_value(label));
        state->Target.Items().Append(item);
    }
    state->Target.SelectedIndex(0);
    state->Note.Text(state->Text(
        L"Live host-driver sharing already uses the selected GPU policy and managed guest integration. This export is "
        L"a separate offline deployment option. Inspection reads installed SetupAPI/WDDM metadata; export copies only "
        L"selected OS driver roots into a new protected local package, with relative names and SHA-256. Review again "
        L"if drivers change. No GPU, VM, device or guest is changed by inspection/export. Linux activation requires a "
        L"compatible guest dxgkrnl, /dev/dxg and user-mode ABI. An offline library registration and live Plan 9 "
        L"registration cannot own the environment together.",
        L"实时宿主驱动共享已经使用所选 GPU 策略和客体集成。此处另外提供离线部署。检查读取已安装的 SetupAPI/WDDM "
        L"元数据；导出仅把所选系统驱动目录复制到新的受保护本地部署包，记录相对文件名和 "
        L"SHA-256。驱动变化后需重新检查。检查和导出不修改 GPU、虚拟机、设备或客体。Linux 激活仍需要兼容的客体 "
        L"dxgkrnl、/dev/dxg 和用户态 ABI。离线库与实时 Plan 9 不能同时拥有环境注册。"));
    state->Note.TextWrapping(Xaml::TextWrapping::Wrap);
    state->Result.TextWrapping(Xaml::TextWrapping::Wrap);
    state->Result.IsTextSelectionEnabled(true);
    Controls::StackPanel panel;
    panel.Spacing(10);
    panel.MinWidth(560);
    for (auto const &element :
         std::vector<Xaml::UIElement>{state->Note, state->All, state->Adapters, state->Target, state->Result})
        panel.Children().Append(element);
    Controls::ScrollViewer scroll;
    scroll.MaxHeight(680);
    scroll.Content(panel);
    state->Dialog.Content(scroll);
    std::weak_ptr<State> weak = state;
    state->All.Checked([weak](auto const &, auto const &) {
        if (auto state = weak.lock())
            state->Invalidate();
    });
    state->All.Unchecked([weak](auto const &, auto const &) {
        if (auto state = weak.lock())
            state->Invalidate();
    });
    state->Adapters.SelectionChanged([weak](auto const &, auto const &) {
        if (auto state = weak.lock())
            state->Invalidate();
    });
    state->Target.SelectionChanged([weak](auto const &, auto const &) {
        if (auto state = weak.lock())
            state->Invalidate();
    });
    auto run = [weak](bool exporting, Controls::ContentDialogButtonClickEventArgs args) -> winrt::fire_and_forget {
        args.Cancel(true);
        auto state = weak.lock();
        if (!state || state->Closed || state->Busy)
            co_return;
        auto deferral = args.GetDeferral();
        auto ui = winrt::apartment_context();
        state->Busy = true;
        state->Buttons();
        winrt::hstring error;
        try
        {
            auto selection = state->Selection();
            auto target = state->TargetName();
            if (exporting && (state->Fingerprint.empty() || state->InspectedSelection != selection ||
                              state->InspectedTarget != target))
                throw winrt::hresult_invalid_argument(
                    L"Inspect the current target and adapter selection before exporting.");
            Json request = {{"Action", exporting ? "GpuDriverPackageExport" : "GpuDriverPackageInspect"},
                            {"Selection", selection},
                            {"TargetOs", target}};
            if (exporting)
                request["ExpectedInventory"] = state->Fingerprint;
            co_await winrt::resume_background();
            auto result = state->Execute(request);
            if (!result.value("Success", false))
                throw winrt::hresult_error(
                    E_FAIL, winrt::to_hstring(result.value("Message", std::string("GPU driver action failed"))));
            co_await ui;
            if (!state->Closed)
            {
                if (!exporting)
                {
                    state->Fingerprint = result.at("Fingerprint").get<std::string>();
                    state->InspectedSelection = selection;
                    state->InspectedTarget = target;
                }
                auto instructions =
                    exporting && target == "Linux"
                        ? state->Text(
                              L"\nCopy the complete directory to protected root-owned guest storage. Use "
                              L"nanabox-guest-tool --inspect-gpu-package DIRECTORY, then --stage-gpu-package DIRECTORY "
                              L"or --install-gpu-package DIRECTORY. Installation refreshes the guest loader cache and "
                              L"registers new-process environment; it does not supply a missing kernel driver. "
                              L"--deactivate-gpu-package removes owned environment registration and retains mapped "
                              L"package files; --recover-gpu-install resumes an interrupted transaction.",
                              L"\n将完整目录复制到客体中 root 所有且受保护的存储。先用 nanabox-guest-tool "
                              L"--inspect-gpu-package DIRECTORY 检查，再用 --stage-gpu-package DIRECTORY 暂存，或 "
                              L"--install-gpu-package DIRECTORY "
                              L"安装。安装会刷新客体加载器缓存并注册新进程环境，不会补充缺失的内核驱动。--deactivate-"
                              L"gpu-package 移除本应用环境注册并保留已映射文件；--recover-gpu-install 恢复未完成事务。")
                    : exporting
                        ? state->Text(L"\nThe existing Windows GPU guest service uses verified WDDM CopyToVm mappings "
                                      L"and managed live shares. This export is an offline installed-driver "
                                      L"inventory/data package; no guest PnP installation or activation is claimed.",
                                      L"\n现有 Windows GPU 客体服务使用经验证的 WDDM CopyToVm "
                                      L"映射和受管理实时共享。此导出是离线已安装驱动清单与数据包，不表示已在客体中执行 "
                                      L"PnP 安装或激活。")
                        : state->Text(
                              L"\nMetadata inspection is complete; export performs file hashing and copying. Review "
                              L"the target ABI and package redistribution terms before sharing vendor files.",
                              L"\n元数据检查完成；导出才会计算文件哈希并复制数据。在共享厂商文件前，请审查目标 ABI "
                              L"和软件再分发条款。");
                state->Result.Text(winrt::to_hstring(result.dump(2)) + instructions);
            }
        }
        catch (winrt::hresult_error const &failure)
        {
            error = failure.message();
        }
        catch (std::exception const &failure)
        {
            error = winrt::to_hstring(failure.what());
        }
        catch (...)
        {
            error = winrt::hresult_error(winrt::to_hresult()).message();
        }
        co_await ui;
        if (!state->Closed)
        {
            state->Busy = false;
            if (!error.empty())
            {
                state->Result.Text(error);
                state->Fingerprint.clear();
            }
            state->Buttons();
        }
        deferral.Complete();
    };
    state->Dialog.PrimaryButtonClick(
        [run](auto const &, Controls::ContentDialogButtonClickEventArgs args) { run(false, args); });
    state->Dialog.SecondaryButtonClick(
        [run](auto const &, Controls::ContentDialogButtonClickEventArgs args) { run(true, args); });
    auto unloaded = anchor.Unloaded(winrt::auto_revoke, [weak](auto const &, auto const &) {
        if (auto state = weak.lock())
        {
            state->Closed = true;
            state->Dialog.Hide();
        }
    });
    auto ui = winrt::apartment_context();
    co_await winrt::resume_background();
    auto inventory = state->Execute({{"Action", "GpuDriverPackageAdapters"}});
    co_await ui;
    if (state->Closed || !anchor.IsLoaded())
        co_return;
    for (auto const &adapter : inventory.at("Adapters"))
    {
        auto id = adapter.at("DeviceInterface").get<std::string>();
        Controls::ListViewItem row;
        row.Content(winrt::box_value(winrt::to_hstring(adapter.at("Name").get<std::string>())));
        row.Tag(winrt::box_value(winrt::to_hstring(id)));
        state->Adapters.Items().Append(row);
        for (auto const &[configured, partition] : policy.SelectedDevices)
            if (!::_stricmp(id.c_str(), configured.c_str()))
            {
                row.IsSelected(true);
                break;
            }
    }
    state->Buttons();
    co_await state->Dialog.ShowAsync();
    state->Closed = true;
}
} // namespace NanaBox
