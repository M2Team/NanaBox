// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemAccessSettings.h"
#include "NativeCheckpointRequest.h"
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <tuple>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>

namespace NanaBox
{
// This is the application's authorized guest directory. It does not claim that
// Windows MPR has installed a provider or can enumerate the UNC server root.
inline winrt::Windows::Foundation::IAsyncAction ShowGuestFilesystemCatalog(
    winrt::Windows::UI::Xaml::FrameworkElement anchor, std::function<nlohmann::json(nlohmann::json const &)> execute)
{
    namespace Xaml = winrt::Windows::UI::Xaml;
    namespace Controls = Xaml::Controls;
    using Json = nlohmann::json;
    if (!anchor || !anchor.IsLoaded() || !anchor.XamlRoot() || !execute)
        co_return;
    struct State
    {
        Controls::ContentDialog Dialog;
        Controls::ListView Guests;
        Controls::TextBlock Summary, Details, Result;
        Controls::Button Refresh, Mount, Unmount, Open;
        Json Items = Json::array();
        std::function<Json(Json const &)> Execute;
        bool Busy = false, Closed = false, Chinese = false;
        std::wstring Text(wchar_t const *english, wchar_t const *chinese) const
        {
            return Chinese ? chinese : english;
        }
        std::optional<Json> Selected() const
        {
            int index = Guests.SelectedIndex();
            if (index < 0 || static_cast<std::size_t>(index) >= Items.size())
                return {};
            return Items.at(index);
        }
        std::wstring PhaseLabel(std::string const &phase) const
        {
            if (phase == "Ready")
                return Text(L"Ready", L"已就绪");
            if (phase == "NeedsProvisioning")
                return Text(L"Host setup required", L"需要设置宿主支持");
            if (phase == "Busy")
                return Text(L"Files are still in use", L"文件仍在使用中");
            if (phase == "Stopping" || phase == "Retiring")
                return Text(L"Unmounting", L"正在卸载");
            if (phase == "Unmounted" || phase == "Completed" || phase == "NotRunning")
                return Text(L"Unmounted", L"已卸载");
            if (phase == "Error")
                return Text(L"Mount unavailable", L"挂载不可用");
            if (phase == "Replacing")
                return Text(L"Refreshing runtime binding", L"正在更新运行实例绑定");
            return Text(L"Preparing mount", L"正在准备挂载");
        }
        void Form()
        {
            if (Closed)
                return;
            auto selected = Selected();
            auto phase = selected ? selected->value("Phase", std::string()) : std::string();
            bool provisioned = selected && phase != "NeedsProvisioning";
            Refresh.IsEnabled(!Busy);
            Guests.IsEnabled(!Busy);
            Mount.IsEnabled(!Busy && provisioned && phase != "Ready");
            Unmount.IsEnabled(!Busy && provisioned && phase != "Unmounted");
            Open.IsEnabled(!Busy && selected && phase == "Ready");
            if (selected)
            {
                auto text = std::wstring(L"\\\\vm$\\") +
                            std::wstring(winrt::to_hstring(selected->at("Alias").get<std::string>())) + L"\\\n" +
                            PhaseLabel(phase);
                if (phase == "NeedsProvisioning")
                    text += Text(L". Use the VM's file access settings to provision its approved host support.",
                                 L"。请在虚拟机的文件访问设置中配置已授权的宿主支持。");
                auto error = selected->value("Error", std::string());
                if (!error.empty())
                    text += L"\n" + std::wstring(winrt::to_hstring(error.substr(0, 2048)));
                Details.Text(text);
            }
            else
                Details.Text(L"");
        }
        void Fill(Json const &response, std::string const &previous)
        {
            if (!response.value("Success", false) || !response.at("Items").is_array() ||
                response.at("Items").size() > 4096)
                throw winrt::hresult_error(E_UNEXPECTED);
            Json next = Json::array();
            std::set<std::string> ids;
            for (auto const &item : response.at("Items"))
            {
                auto id = CanonicalNativeCheckpointId(item.at("Id").get<std::string>());
                if (!ids.emplace(id).second || !item.at("ReadOnly").is_boolean())
                    throw winrt::hresult_error(E_UNEXPECTED);
                GuestFilesystemAccessConfiguration access;
                access.Alias = item.at("Alias").get<std::string>();
                ValidateGuestFilesystemAccess(access);
                auto phase = item.at("Phase").get<std::string>();
                if (access.Alias.empty() || phase.empty() || phase.size() > 64)
                    throw winrt::hresult_error(E_UNEXPECTED);
                auto value = item;
                value["Id"] = id;
                next.push_back(std::move(value));
            }
            Items = std::move(next);
            Guests.Items().Clear();
            int selection = -1, index = 0;
            for (auto const &item : Items)
            {
                Controls::ListViewItem row;
                auto label = std::wstring(winrt::to_hstring(item.at("Alias").get<std::string>())) + L" · " +
                             PhaseLabel(item.at("Phase").get<std::string>()) +
                             (item.at("ReadOnly").get<bool>() ? Text(L" · Read only", L" · 只读")
                                                              : Text(L" · Read and write", L" · 读写"));
                row.Content(winrt::box_value(label));
                Guests.Items().Append(row);
                if (item.at("Id").get<std::string>() == previous)
                    selection = index;
                ++index;
            }
            Guests.SelectedIndex(selection >= 0 ? selection : Items.empty() ? -1 : 0);
            Summary.Text(Items.empty()
                             ? Text(L"No running VM is currently authorized for this account.",
                                    L"当前没有为此账户授权且运行中的虚拟机。")
                             : Text(L"Running VMs authorized for this account: ", L"为此账户授权且运行中的虚拟机：") +
                                   std::to_wstring(Items.size()));
            Form();
        }
        winrt::Windows::Foundation::IAsyncAction Run(std::string action)
        {
            if (Busy || Closed)
                co_return;
            auto selected = Selected();
            if (action != "List" && !selected)
                co_return;
            std::string previous = selected ? selected->at("Id").get<std::string>() : std::string();
            Json request{{"Version", 1}, {"Action", action}};
            if (action != "List")
                request["Id"] = previous;
            Busy = true;
            Form();
            winrt::apartment_context ui;
            winrt::hstring failure;
            try
            {
                co_await winrt::resume_background();
                auto operation = Execute(request);
                if (!operation.value("Success", false))
                    throw winrt::hresult_error(E_FAIL);
                auto inventory = action == "List" ? operation : Execute({{"Version", 1}, {"Action", "List"}});
                co_await ui;
                if (!Closed)
                {
                    Fill(inventory, previous);
                    Result.Text(
                        action == "List"
                            ? winrt::hstring()
                            : winrt::hstring(
                                  Text(L"The desktop session processed the request. Review the refreshed mount state.",
                                       L"桌面会话已处理请求，请查看刷新后的挂载状态。")));
                }
            }
            catch (winrt::hresult_error const &error)
            {
                failure = error.message();
            }
            catch (std::exception const &error)
            {
                failure = winrt::to_hstring(error.what());
            }
            catch (...)
            {
                failure = winrt::hresult_error(winrt::to_hresult()).message();
            }
            co_await ui;
            Busy = false;
            if (!Closed)
            {
                if (!failure.empty())
                    Result.Text(failure);
                Form();
            }
        }
    };
    auto state = std::make_shared<State>();
    state->Execute = std::move(execute);
    state->Chinese = PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE;
    std::weak_ptr<State> weak = state;
    state->Dialog.XamlRoot(anchor.XamlRoot());
    state->Dialog.Title(winrt::box_value(state->Text(L"Guest files", L"客体文件")));
    state->Dialog.CloseButtonText(state->Text(L"Close", L"关闭"));
    Xaml::Automation::AutomationProperties::SetAutomationId(state->Dialog, L"GuestFilesystemCatalog");
    Controls::TextBlock note;
    note.TextWrapping(Xaml::TextWrapping::Wrap);
    note.Text(state->Text(
        L"This directory uses your desktop account's approved running VMs. Open is available after a real mount is "
        L"ready. Busy files can delay unmounting. Closing this window does not stop the runtime service.",
        L"此目录列出为当前桌面账户授权且运行中的虚拟机。挂载实际就绪后可打开；正在使用的文件可能延迟卸载。关闭窗口不会"
        L"停止运行服务。"));
    state->Summary.TextWrapping(Xaml::TextWrapping::Wrap);
    state->Details.TextWrapping(Xaml::TextWrapping::Wrap);
    state->Result.TextWrapping(Xaml::TextWrapping::Wrap);
    state->Guests.MaxHeight(360);
    Controls::StackPanel panel;
    panel.Spacing(10);
    panel.MinWidth(380);
    panel.MaxWidth(700);
    panel.Children().Append(note);
    panel.Children().Append(state->Summary);
    panel.Children().Append(state->Guests);
    panel.Children().Append(state->Details);
    for (auto const &[button, action, english, chinese] :
         {std::tuple{state->Refresh, "List", L"Refresh", L"刷新"}, std::tuple{state->Mount, "Mount", L"Mount", L"挂载"},
          std::tuple{state->Open, "Open", L"Open in Explorer", L"在资源管理器中打开"},
          std::tuple{state->Unmount, "Unmount", L"Unmount", L"卸载"}})
    {
        button.Content(winrt::box_value(state->Text(english, chinese)));
        Xaml::Automation::AutomationProperties::SetAutomationId(button, winrt::hstring(L"GuestFilesystemCatalog") +
                                                                            winrt::to_hstring(action));
        button.Click([weak, action](auto const &, auto const &) -> winrt::fire_and_forget {
            if (auto current = weak.lock())
                co_await current->Run(action);
        });
        panel.Children().Append(button);
    }
    panel.Children().Append(state->Result);
    state->Guests.SelectionChanged([weak](auto const &, auto const &) {
        if (auto current = weak.lock())
            current->Form();
    });
    Controls::ScrollViewer scroll;
    scroll.MaxHeight(680);
    scroll.Content(panel);
    state->Dialog.Content(scroll);
    auto unloaded = anchor.Unloaded(winrt::auto_revoke, [weak](auto const &, auto const &) {
        if (auto current = weak.lock())
        {
            current->Closed = true;
            current->Dialog.Hide();
        }
    });
    co_await state->Run("List");
    if (!state->Closed && anchor.IsLoaded())
        co_await state->Dialog.ShowAsync();
    state->Closed = true;
}
} // namespace NanaBox
