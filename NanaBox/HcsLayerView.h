// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerRequest.h"
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <shobjidl.h>
#include <functional>
#include <memory>

namespace NanaBox
{
inline winrt::Windows::Foundation::IAsyncAction ShowHcsLayerManager(
    winrt::Windows::UI::Xaml::FrameworkElement anchor, HWND owner,
    std::function<nlohmann::json(nlohmann::json const&)> execute)
{
    namespace Xaml = winrt::Windows::UI::Xaml;
    namespace Controls = Xaml::Controls;
    using Json = nlohmann::json;
    if (!anchor || !anchor.IsLoaded() || !execute) co_return;
    struct State
    {
        static winrt::hstring Text(wchar_t const* english, wchar_t const* chinese)
        { return PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE ? chinese : english; }
        Controls::ContentDialog Dialog;
        Controls::ComboBox Actions, Layers;
        Controls::ListView Parents;
        Controls::TextBlock Result, Folder;
        Controls::Button Browse, Refresh;
        Controls::CheckBox Confirm;
        Json Catalog = {{"Revision", 0}, {"Layers", Json::array()}};
        std::function<Json(Json const&)> Execute;
        bool Busy = false, Closed = false;
        std::string SelectedFolder;
        std::string Action() const
        {
            return winrt::to_string(winrt::unbox_value<winrt::hstring>(Actions.SelectedItem().as<Controls::ComboBoxItem>().Tag()));
        }
        void Form()
        {
            auto action = Action();
            bool create = action == "HcsLayerImport" || action == "HcsLayerInitializeWritable";
            bool folder = action == "HcsLayerImport" || action == "HcsLayerExport";
            Parents.Visibility(create ? Xaml::Visibility::Visible : Xaml::Visibility::Collapsed);
            Layers.Visibility(create ? Xaml::Visibility::Collapsed : Xaml::Visibility::Visible);
            Browse.Visibility(folder ? Xaml::Visibility::Visible : Xaml::Visibility::Collapsed);
            Folder.Visibility(Browse.Visibility());
            Confirm.Visibility(action == "HcsLayerDestroy" ? Xaml::Visibility::Visible : Xaml::Visibility::Collapsed);
            Actions.IsEnabled(!Busy); Layers.IsEnabled(!Busy); Parents.IsEnabled(!Busy);
            Browse.IsEnabled(!Busy); Refresh.IsEnabled(!Busy); Confirm.IsEnabled(!Busy);
            Dialog.IsPrimaryButtonEnabled(!Busy && (create || Layers.SelectedIndex() >= 0) &&
                (!folder || !SelectedFolder.empty()) &&
                (action != "HcsLayerDestroy" || (Confirm.IsChecked() && Confirm.IsChecked().Value())));
        }
        winrt::Windows::Foundation::IAsyncAction Run(bool read)
        {
            if (Busy || Closed) co_return;
            Busy = true; Form();
            auto ui = winrt::apartment_context();
            Json response; winrt::hstring error;
            try
            {
                Json request{{"Version", 1}, {"Action", read ? "HcsLayerList" : Action()}};
                if (!read)
                {
                    auto action = Action(); request["ExpectedRevision"] = Catalog.at("Revision");
                    if (action == "HcsLayerImport" || action == "HcsLayerInitializeWritable")
                    {
                        request["Parents"] = Json::array();
                        // Catalog order is the persisted antecedent order.
                        for (auto const& item : Parents.Items())
                            if (Parents.SelectedItems().IndexOf(item, Index))
                                request["Parents"].push_back(winrt::to_string(winrt::unbox_value<winrt::hstring>(item.as<Controls::ListViewItem>().Tag())));
                    }
                    else request["Id"] = winrt::to_string(winrt::unbox_value<winrt::hstring>(Layers.SelectedItem().as<Controls::ComboBoxItem>().Tag()));
                    if (action == "HcsLayerImport" || action == "HcsLayerExport") request["Folder"] = SelectedFolder;
                    if (action == "HcsLayerDestroy") request["Confirmed"] = true;
                }
                co_await winrt::resume_background();
                response = Execute(request);
            }
            catch (...) { error = Mile::WinRT::ToHResultError().message(); }
            co_await ui;
            if (Closed) co_return;
            if (!error.empty()) Result.Text(error);
            else
            {
                Catalog = response.at("Catalog"); Layers.Items().Clear(); Parents.Items().Clear();
                for (auto const& layer : Catalog.at("Layers"))
                {
                    if (layer.at("Phase") == "Deleted") continue;
                    auto id = layer.at("Id").get<std::string>();
                    auto label = winrt::to_hstring(layer.at("Kind").get<std::string>() + " · " +
                        layer.at("Phase").get<std::string>() + " · " + id);
                    Controls::ComboBoxItem choice; choice.Content(winrt::box_value(label)); choice.Tag(winrt::box_value(winrt::to_hstring(id)));
                    Layers.Items().Append(choice);
                    if (layer.at("Phase") == "Ready" && layer.at("Kind") == "ReadOnly")
                    {
                        Controls::ListViewItem parent; parent.Content(winrt::box_value(label)); parent.Tag(choice.Tag()); Parents.Items().Append(parent);
                    }
                }
                if (Layers.Items().Size()) Layers.SelectedIndex(0);
                Result.Text(read ? L"" : response.value("Success", false) ? State::Text(L"Operation completed.", L"操作完成。") :
                    State::Text(L"Operation is unconfirmed; retain its files and refresh the catalog.", L"操作未确认，请保留文件并刷新目录。"));
                Confirm.IsChecked(false);
            }
            Busy = false; Form();
        }
        std::uint32_t Index = 0;
    };
    auto state = std::make_shared<State>(); state->Execute = std::move(execute);
    std::weak_ptr<State> weak = state;
    state->Dialog.XamlRoot(anchor.XamlRoot()); state->Dialog.Title(winrt::box_value(State::Text(L"Container storage layers", L"容器存储层")));
    state->Dialog.PrimaryButtonText(State::Text(L"Apply", L"应用")); state->Dialog.CloseButtonText(State::Text(L"Close", L"关闭"));
    state->Dialog.DefaultButton(Controls::ContentDialogButton::Close);
    for (auto const& [action, text] : {std::pair{L"HcsLayerImport", State::Text(L"Import read-only layer", L"导入只读层")},
        {L"HcsLayerInitializeWritable", State::Text(L"Create writable layer", L"创建可写层")},
        {L"HcsLayerExport", State::Text(L"Export selected layer", L"导出所选层")}, {L"HcsLayerDestroy", State::Text(L"Delete selected layer", L"删除所选层")}})
    {
        Controls::ComboBoxItem item; item.Tag(winrt::box_value(action)); item.Content(winrt::box_value(text)); state->Actions.Items().Append(item);
    }
    state->Actions.SelectedIndex(0);
    state->Layers.Header(winrt::box_value(State::Text(L"Managed layer", L"管理的存储层")));
    state->Parents.Header(winrt::box_value(State::Text(L"Read-only antecedents (catalog order)", L"前置只读层（按目录顺序）")));
    state->Parents.SelectionMode(Controls::ListViewSelectionMode::Multiple); state->Parents.MaxHeight(200);
    state->Browse.Content(winrt::box_value(State::Text(L"Choose protected folder…", L"选择受保护文件夹…")));
    state->Refresh.Content(winrt::box_value(State::Text(L"Refresh catalog", L"刷新目录")));
    state->Confirm.Content(winrt::box_value(State::Text(L"Permanently delete this owned layer", L"永久删除此管理层")));
    Controls::StackPanel panel; panel.Spacing(12); panel.MinWidth(400); panel.MaxWidth(680);
    Controls::TextBlock note; note.TextWrapping(Xaml::TextWrapping::Wrap);
    note.Text(State::Text(L"Container layers are separate from VM disks and checkpoints. Import/export requires an Administrators/SYSTEM protected local folder. Busy, dependent or uncertain layers cannot be deleted.", L"容器层独立于虚拟机磁盘和检查点。导入导出需选择仅管理员和 SYSTEM 可访问的本地文件夹；占用、有依赖或状态不确定的层禁止删除。"));
    panel.Children().Append(note); panel.Children().Append(state->Actions); panel.Children().Append(state->Layers);
    panel.Children().Append(state->Parents); panel.Children().Append(state->Browse); panel.Children().Append(state->Folder);
    panel.Children().Append(state->Confirm); panel.Children().Append(state->Refresh); panel.Children().Append(state->Result);
    state->Folder.TextWrapping(Xaml::TextWrapping::Wrap); state->Result.TextWrapping(Xaml::TextWrapping::Wrap);
    Controls::ScrollViewer scroll; scroll.MaxHeight(640); scroll.Content(panel); state->Dialog.Content(scroll);
    state->Actions.SelectionChanged([weak](auto const&, auto const&) { if (auto s = weak.lock()) s->Form(); });
    state->Layers.SelectionChanged([weak](auto const&, auto const&) { if (auto s = weak.lock()) s->Form(); });
    state->Confirm.Checked([weak](auto const&, auto const&) { if (auto s = weak.lock()) s->Form(); });
    state->Confirm.Unchecked([weak](auto const&, auto const&) { if (auto s = weak.lock()) s->Form(); });
    state->Browse.Click([weak, owner](auto const&, auto const&)
    {
        if (auto s = weak.lock()) try
        {
            winrt::com_ptr<IFileOpenDialog> picker;
            winrt::check_hresult(::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(picker.put())));
            DWORD options = 0; winrt::check_hresult(picker->GetOptions(&options));
            winrt::check_hresult(picker->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_NOCHANGEDIR));
            auto result = picker->Show(owner); if (result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return; winrt::check_hresult(result);
            winrt::com_ptr<IShellItem> item; winrt::check_hresult(picker->GetResult(item.put()));
            PWSTR path = nullptr; winrt::check_hresult(item->GetDisplayName(SIGDN_FILESYSPATH, &path));
            struct Free { PWSTR Value; ~Free() { ::CoTaskMemFree(Value); } } free{path};
            s->SelectedFolder = winrt::to_string(path); s->Folder.Text(path); s->Form();
        }
        catch (...) { s->Result.Text(Mile::WinRT::ToHResultError().message()); }
    });
    state->Refresh.Click([weak](auto const&, auto const&) -> winrt::fire_and_forget { if (auto s = weak.lock()) co_await s->Run(true); });
    state->Dialog.PrimaryButtonClick([weak](auto const&, Controls::ContentDialogButtonClickEventArgs args) -> winrt::fire_and_forget
    { args.Cancel(true); auto deferral = args.GetDeferral(); if (auto s = weak.lock()) co_await s->Run(false); deferral.Complete(); });
    auto unloaded = anchor.Unloaded(winrt::auto_revoke, [weak](auto const&, auto const&) { if (auto s = weak.lock()) { s->Closed = true; s->Dialog.Hide(); } });
    co_await state->Run(true);
    if (!state->Closed && anchor.IsLoaded()) co_await state->Dialog.ShowAsync();
    state->Closed = true;
}
} // namespace NanaBox
