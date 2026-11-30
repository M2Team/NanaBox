// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsNamespaceIdentity.h"
#include <functional>
#include <memory>
#include <optional>
#include <tuple>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>

namespace NanaBox
{
inline winrt::Windows::Foundation::IAsyncAction ShowHcsNamespaceManager(
    winrt::Windows::UI::Xaml::FrameworkElement anchor, HcsNamespaceIdentity currentIdentity,
    std::function<nlohmann::json(nlohmann::json const &)> execute,
    std::function<void(std::optional<std::string>)> selectForVm)
{
    namespace Xaml = winrt::Windows::UI::Xaml;
    namespace Controls = Xaml::Controls;
    using Json = nlohmann::json;
    if (!anchor || !anchor.IsLoaded() || !anchor.XamlRoot() || !execute)
        co_return;
    currentIdentity.Validate();
    struct State
    {
        Controls::ContentDialog Dialog;
        Controls::ComboBox Profiles;
        Controls::TextBox Name;
        Controls::TextBlock Result;
        Controls::Button Refresh, Create, Rename, Forget, Inventory, Assign;
        Json Catalog = Json::object();
        std::function<Json(Json const &)> Execute;
        std::function<void(std::optional<std::string>)> Select;
        std::string Current;
        bool Busy = false, Closed = false, Chinese = false;
        std::wstring Text(wchar_t const *english, wchar_t const *chinese) const
        {
            return Chinese ? chinese : english;
        }
        std::optional<Json> Selected() const
        {
            int index = Profiles.SelectedIndex();
            if (index <= 0 || !Catalog.contains("Profiles") ||
                static_cast<std::size_t>(index - 1) >= Catalog.at("Profiles").size())
                return {};
            return Catalog.at("Profiles").at(index - 1);
        }
        void Form()
        {
            if (Closed)
                return;
            auto selected = Selected();
            Profiles.IsEnabled(!Busy);
            Name.IsEnabled(!Busy);
            Refresh.IsEnabled(!Busy);
            Create.IsEnabled(!Busy && !Name.Text().empty());
            Rename.IsEnabled(!Busy && selected.has_value() && !Name.Text().empty());
            Forget.IsEnabled(!Busy && selected.has_value());
            Inventory.IsEnabled(!Busy && Catalog.contains("Revision"));
            Assign.IsEnabled(!Busy && bool(Select) && Catalog.contains("Revision"));
        }
        void Fill(Json catalog)
        {
            if (!catalog.value("Success", false) || !catalog.at("Profiles").is_array() ||
                catalog.at("Profiles").size() > 256)
                throw winrt::hresult_invalid_argument();
            auto selected = Selected();
            auto previous = selected ? selected->at("Id").get<std::string>() : Current;
            Catalog = std::move(catalog);
            Profiles.Items().Clear();
            Controls::ComboBoxItem global;
            global.Content(winrt::box_value(Text(L"Global (default)", L"全局（默认）")));
            Profiles.Items().Append(global);
            int index = 1, selection = 0;
            for (auto const &profile : Catalog.at("Profiles"))
            {
                auto id = CanonicalNativeCheckpointId(profile.at("Id").get<std::string>());
                Controls::ComboBoxItem item;
                item.Content(winrt::box_value(winrt::to_hstring(profile.at("Name").get<std::string>())));
                Profiles.Items().Append(item);
                if (id == previous)
                    selection = index;
                ++index;
            }
            Profiles.SelectedIndex(selection);
            if (!Current.empty() && selection == 0)
                Result.Text(Text(L"The configured namespace has no saved label. Its VM identity remains unchanged.",
                                 L"当前配置的命名空间没有已保存的标签，虚拟机身份保持不变。"));
            Form();
        }
        winrt::Windows::Foundation::IAsyncAction Run(std::string action)
        {
            if (Busy || Closed)
                co_return;
            Busy = true;
            Form();
            winrt::apartment_context ui;
            winrt::hstring failure;
            try
            {
                Json request{{"Action", action}};
                if (action != "HcsNamespaceProfiles")
                {
                    request["ExpectedRevision"] = Catalog.at("Revision");
                    auto selected = Selected();
                    if (action != "HcsNamespaceCreateProfile")
                        request["Id"] = selected ? selected->at("Id") : Json("");
                    if (action == "HcsNamespaceCreateProfile" || action == "HcsNamespaceRenameProfile")
                        request["Name"] = winrt::to_string(Name.Text());
                }
                co_await winrt::resume_background();
                auto result = Execute(request);
                if (!result.value("Success", false))
                    throw winrt::hresult_error(E_FAIL);
                bool inventory = action == "HcsNamespaceInventory";
                auto catalog =
                    action == "HcsNamespaceProfiles" ? result : Execute({{"Action", "HcsNamespaceProfiles"}});
                co_await ui;
                if (!Closed)
                {
                    Fill(std::move(catalog));
                    if (inventory)
                        Result.Text(winrt::to_hstring(result.dump(2)));
                    else if (action != "HcsNamespaceProfiles")
                        Result.Text(
                            Text(L"Namespace label saved. Existing VM identities and running VMs were not changed.",
                                 L"命名空间标签已保存，现有虚拟机身份及运行中的虚拟机未更改。"));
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
    state->Select = std::move(selectForVm);
    state->Current = currentIdentity.NamespaceId;
    state->Chinese = PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE;
    std::weak_ptr<State> weak = state;
    state->Dialog.XamlRoot(anchor.XamlRoot());
    state->Dialog.Title(winrt::box_value(state->Text(L"HCS namespaces", L"HCS 命名空间")));
    state->Dialog.CloseButtonText(state->Text(L"Close", L"关闭"));
    Xaml::Automation::AutomationProperties::SetAutomationId(state->Dialog, L"HcsNamespaceManager");
    state->Profiles.Header(winrt::box_value(state->Text(L"Namespace", L"命名空间")));
    state->Name.Header(winrt::box_value(state->Text(L"Namespace label", L"命名空间标签")));
    state->Name.MaxLength(128);
    state->Result.TextWrapping(Xaml::TextWrapping::Wrap);
    Controls::StackPanel content;
    content.Spacing(10);
    content.MinWidth(380);
    content.MaxWidth(700);
    Controls::TextBlock note;
    note.TextWrapping(Xaml::TextWrapping::Wrap);
    note.Text(state->Text(L"Namespaces organize HCS identities; they are not security boundaries. Select a namespace "
                          L"and save this VM's settings after a full shutdown. Saved-memory continuation cannot move "
                          L"between identities. Forgetting a label does not delete VMs.",
                          L"命名空间用于组织 HCS "
                          L"身份，并非安全边界。请完全关闭虚拟机后选择命名空间并保存设置。内存保存状态不能跨身份继续运"
                          L"行。移除标签不会删除虚拟机。"));
    content.Children().Append(note);
    content.Children().Append(state->Profiles);
    content.Children().Append(state->Name);
    for (auto const &[button, action, english, chinese] :
         {std::tuple{state->Refresh, "HcsNamespaceProfiles", L"Refresh", L"刷新"},
          std::tuple{state->Create, "HcsNamespaceCreateProfile", L"Create label", L"创建标签"},
          std::tuple{state->Rename, "HcsNamespaceRenameProfile", L"Rename label", L"重命名标签"},
          std::tuple{state->Forget, "HcsNamespaceForgetProfile", L"Forget label", L"移除标签"},
          std::tuple{state->Inventory, "HcsNamespaceInventory", L"Show running HCS inventory", L"查看 HCS 实例"}})
    {
        button.Content(winrt::box_value(state->Text(english, chinese)));
        button.Click([weak, action](auto const &, auto const &) -> winrt::fire_and_forget {
            if (auto current = weak.lock())
                co_await current->Run(action);
        });
        content.Children().Append(button);
    }
    state->Assign.Content(winrt::box_value(state->Text(L"Use selection for this VM", L"为此虚拟机使用所选项")));
    state->Assign.Click([weak](auto const &, auto const &) {
        if (auto current = weak.lock())
            if (!current->Busy && current->Select)
            {
                try
                {
                    auto selected = current->Selected();
                    current->Select(selected ? std::optional(selected->at("Id").template get<std::string>())
                                             : std::nullopt);
                    current->Result.Text(current->Text(L"Selection prepared. Save VM settings to apply it.",
                                                       L"已准备所选项，请保存虚拟机设置以应用。"));
                }
                catch (winrt::hresult_error const &error)
                {
                    current->Result.Text(error.message());
                }
                catch (std::exception const &error)
                {
                    current->Result.Text(winrt::to_hstring(error.what()));
                }
            }
    });
    content.Children().Append(state->Assign);
    content.Children().Append(state->Result);
    state->Profiles.SelectionChanged([weak](auto const &, auto const &) {
        if (auto current = weak.lock())
            current->Form();
    });
    state->Name.TextChanged([weak](auto const &, auto const &) {
        if (auto current = weak.lock())
            current->Form();
    });
    Controls::ScrollViewer scroll;
    scroll.MaxHeight(680);
    scroll.Content(content);
    state->Dialog.Content(scroll);
    auto unloaded = anchor.Unloaded(winrt::auto_revoke, [weak](auto const &, auto const &) {
        if (auto current = weak.lock())
        {
            current->Closed = true;
            current->Dialog.Hide();
        }
    });
    co_await state->Run("HcsNamespaceProfiles");
    if (!state->Closed && anchor.IsLoaded())
        co_await state->Dialog.ShowAsync();
    state->Closed = true;
}
} // namespace NanaBox
