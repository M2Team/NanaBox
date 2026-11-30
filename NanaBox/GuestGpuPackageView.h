// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "NativeCheckpointRequest.h"
#include <functional>
#include <memory>
#include <vector>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>

namespace NanaBox
{
struct GuestGpuPackageOperations
{
    std::function<nlohmann::json(std::string const &, nlohmann::json const &)> Execute;
};
inline winrt::Windows::Foundation::IAsyncAction ShowGuestGpuPackages(winrt::Windows::UI::Xaml::FrameworkElement anchor,
                                                                     GuestGpuPackageOperations operations)
{
    namespace Xaml = winrt::Windows::UI::Xaml;
    namespace Controls = Xaml::Controls;
    using Json = nlohmann::json;
    if (!anchor || !anchor.IsLoaded() || !anchor.XamlRoot() || !operations.Execute)
        co_return;
    struct State
    {
        Controls::ContentDialog Dialog;
        Controls::ComboBox Packages, Action;
        Controls::TextBlock Note, Result;
        GuestGpuPackageOperations Operations;
        Json Catalog = Json::object();
        bool Closed = false, Busy = false, Chinese = false;
        winrt::hstring Text(wchar_t const *en, wchar_t const *zh) const
        {
            return Chinese ? zh : en;
        }
        std::string SelectedAction() const
        {
            return winrt::to_string(
                winrt::unbox_value<winrt::hstring>(Action.SelectedItem().as<Controls::ComboBoxItem>().Tag()));
        }
        Json SelectedPackage() const
        {
            if (Packages.SelectedIndex() < 0)
                throw winrt::hresult_invalid_argument(L"Select an installed GPU package.");
            return Json::parse(winrt::to_string(
                winrt::unbox_value<winrt::hstring>(Packages.SelectedItem().as<Controls::ComboBoxItem>().Tag())));
        }
        void Buttons()
        {
            auto action = SelectedAction();
            bool pending = Catalog.value("TransactionPending", false),
                 enabled = Catalog.value("MutationEnabled", false);
            bool available = action == "Query" || action == "Next" && !Catalog.value("Complete", true) ||
                             action == "Verify" && Packages.SelectedIndex() >= 0 ||
                             action == "Recover" && enabled && pending ||
                             action == "Deactivate" && enabled && !pending &&
                                 !Catalog.value("ActivePackageId", std::string()).empty();
            Dialog.IsPrimaryButtonEnabled(!Busy && available);
            Action.IsEnabled(!Busy);
            Packages.IsEnabled(!Busy);
        }
        void Fill(Json const &value)
        {
            Catalog = value;
            Packages.Items().Clear();
            for (auto const &package : value.at("Packages"))
            {
                if (!package.contains("ManifestRevision"))
                    continue;
                auto id = package.at("PackageId").get<std::string>();
                Controls::ComboBoxItem item;
                item.Content(winrt::box_value(
                    winrt::to_hstring((package.value("Active", false) ? "Active · " : "Retained · ") + id)));
                item.Tag(winrt::box_value(winrt::to_hstring(package.dump())));
                Packages.Items().Append(item);
            }
            if (Packages.Items().Size())
                Packages.SelectedIndex(0);
            Result.Text(winrt::to_hstring(value.dump(2)));
            Buttons();
        }
    };
    auto state = std::make_shared<State>();
    state->Operations = std::move(operations);
    state->Chinese = PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE;
    state->Dialog.XamlRoot(anchor.XamlRoot());
    state->Dialog.Title(winrt::box_value(state->Text(L"Installed guest GPU packages", L"已安装的客体 GPU 部署包")));
    state->Dialog.PrimaryButtonText(state->Text(L"Run selected action", L"执行所选操作"));
    state->Dialog.CloseButtonText(state->Text(L"Close", L"关闭"));
    for (auto const &entry : std::vector<std::pair<std::string, std::pair<wchar_t const *, wchar_t const *>>>{
             {"Query", {L"Refresh status", L"刷新状态"}},
             {"Next", {L"Next package page", L"下一页部署包"}},
             {"Verify", {L"Verify selected files (read-only)", L"验证所选文件（只读）"}},
             {"Recover", {L"Recover pending registration", L"恢复未完成注册"}},
             {"Deactivate", {L"Deactivate owned GPU environment", L"停用本应用 GPU 环境"}}})
    {
        Controls::ComboBoxItem item;
        item.Content(winrt::box_value(state->Text(entry.second.first, entry.second.second)));
        item.Tag(winrt::box_value(winrt::to_hstring(entry.first)));
        state->Action.Items().Append(item);
    }
    state->Action.SelectedIndex(0);
    state->Packages.Header(winrt::box_value(state->Text(L"Installed package", L"已安装部署包")));
    state->Note.Text(state->Text(
        L"Status and file verification are read-only. Recovery and deactivation require AllowGpuManagement in the "
        L"protected guest installation profile; the default is disabled. These actions change only owned GPU "
        L"environment registration and retain package files. Existing mapped GPU libraries are preserved. Hash "
        L"verification does not verify vendor ABI or a working GPU workload. No GPU process, service or VM is forcibly "
        L"stopped.",
        L"状态和文件验证为只读操作。恢复与停用需要在受保护的客体安装 profile 中允许 "
        L"AllowGpuManagement，默认关闭。操作仅修改本应用拥有的 GPU 环境注册，并保留部署包文件；现有 GPU "
        L"库映射不受删除影响。哈希验证不证明厂商 ABI 或 GPU 工作负载可用，不会强行停止 GPU 进程、服务或虚拟机。"));
    state->Note.TextWrapping(Xaml::TextWrapping::Wrap);
    state->Result.TextWrapping(Xaml::TextWrapping::Wrap);
    state->Result.IsTextSelectionEnabled(true);
    Controls::StackPanel panel;
    panel.Spacing(10);
    panel.MinWidth(540);
    panel.Children().Append(state->Note);
    panel.Children().Append(state->Action);
    panel.Children().Append(state->Packages);
    panel.Children().Append(state->Result);
    Controls::ScrollViewer scroll;
    scroll.MaxHeight(650);
    scroll.Content(panel);
    state->Dialog.Content(scroll);
    std::weak_ptr<State> weak = state;
    state->Action.SelectionChanged([weak](auto const &, auto const &) {
        if (auto state = weak.lock())
            state->Buttons();
    });
    state->Packages.SelectionChanged([weak](auto const &, auto const &) {
        if (auto state = weak.lock())
            state->Buttons();
    });
    state->Dialog.PrimaryButtonClick(
        [weak](auto const &, Controls::ContentDialogButtonClickEventArgs args) -> winrt::fire_and_forget {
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
                auto action = state->SelectedAction();
                Json settings = Json::object();
                if (action == "Query" || action == "Next")
                {
                    settings["Offset"] = action == "Query" ? 0 : state->Catalog.at("NextOffset").get<unsigned>();
                    action = "Query";
                }
                else
                {
                    settings["ExpectedBootId"] =
                        CanonicalNativeCheckpointId(state->Catalog.at("BootId").get<std::string>());
                    if (action == "Verify")
                    {
                        auto selected = state->SelectedPackage();
                        settings["PackageId"] = selected.at("PackageId");
                        settings["ManifestRevision"] = selected.at("ManifestRevision");
                    }
                    else
                    {
                        settings["ExpectedControlRevision"] = state->Catalog.at("ControlRevision");
                        GUID id{};
                        winrt::check_hresult(::CoCreateGuid(&id));
                        wchar_t value[40]{};
                        ::StringFromGUID2(id, value, 40);
                        settings["OperationNonce"] = CanonicalNativeCheckpointId(winrt::to_string(value));
                    }
                }
                co_await winrt::resume_background();
                auto result = state->Operations.Execute(action, settings);
                auto catalog = action == "Query" ? result : state->Operations.Execute("Query", {{"Offset", 0}});
                co_await ui;
                if (!state->Closed)
                {
                    state->Fill(catalog);
                    if (action != "Query")
                        state->Result.Text(winrt::to_hstring(result.dump(2) + "\n\n" + catalog.dump(2)));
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
                    state->Result.Text(error);
                state->Buttons();
            }
            deferral.Complete();
        });
    auto unloaded = anchor.Unloaded(winrt::auto_revoke, [weak](auto const &, auto const &) {
        if (auto state = weak.lock())
        {
            state->Closed = true;
            state->Dialog.Hide();
        }
    });
    auto ui = winrt::apartment_context();
    co_await winrt::resume_background();
    auto catalog = state->Operations.Execute("Query", {{"Offset", 0}});
    co_await ui;
    if (state->Closed || !anchor.IsLoaded())
        co_return;
    state->Fill(catalog);
    co_await state->Dialog.ShowAsync();
    state->Closed = true;
}
} // namespace NanaBox
