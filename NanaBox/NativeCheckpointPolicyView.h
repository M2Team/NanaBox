// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointPolicy.h"
#include <Windows.h>
#include <ShObjIdl.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include "Utils.h"

namespace NanaBox
{
    class NativeCheckpointPolicyView
    {
        using Panel=winrt::Windows::UI::Xaml::Controls::StackPanel;
        using CheckBox=winrt::Windows::UI::Xaml::Controls::CheckBox;
        CheckBox Custom,Enabled,Fallback,Automatic;
        winrt::Windows::UI::Xaml::Controls::ComboBox Mode;
        winrt::Windows::UI::Xaml::Controls::TextBox Location;
    public:
        Panel Root;
        NativeCheckpointPolicyView(bool configured,CheckpointPolicy const& policy,HWND window)
        {
            namespace Controls=winrt::Windows::UI::Xaml::Controls;namespace Automation=winrt::Windows::UI::Xaml::Automation;
            (void)SerializeCheckpointPolicy(policy);bool chinese=PRIMARYLANGID(::GetUserDefaultUILanguage())==LANG_CHINESE;Root.Spacing(8);
            Custom.Content(winrt::box_value(chinese?L"自定义原生检查点策略":L"Customize native checkpoint policy"));Custom.IsChecked(configured);
            Automation::AutomationProperties::SetAutomationId(Custom,L"NativeCheckpointPolicyCustom");Root.Children().Append(Custom);
            Panel fields;fields.Spacing(8);fields.Visibility(configured?winrt::Windows::UI::Xaml::Visibility::Visible:winrt::Windows::UI::Xaml::Visibility::Collapsed);
            Enabled.Content(winrt::box_value(chinese?L"允许创建检查点":L"Allow checkpoint creation"));Enabled.IsChecked(policy.Enabled);
            Mode.Header(winrt::box_value(chinese?L"默认检查点类型":L"Default checkpoint type"));
            for(auto const& item:{std::pair{L"Production",chinese?L"生产":L"Production"},{L"Standard",chinese?L"标准（包含可用的执行状态）":L"Standard (includes available execution state)"}})
            {Controls::ComboBoxItem option;option.Tag(winrt::box_value(item.first));option.Content(winrt::box_value(item.second));Mode.Items().Append(option);}
            Mode.SelectedIndex(policy.Mode==CheckpointMode::Production?0:1);
            Fallback.Content(winrt::box_value(chinese?L"生产能力不可用时允许回退为标准检查点":L"Allow Standard fallback when production is unavailable"));Fallback.IsChecked(policy.FallbackToStandard);
            Automatic.Content(winrt::box_value(chinese?L"启动前自动创建磁盘检查点":L"Automatically checkpoint disks before startup"));Automatic.IsChecked(policy.Automatic);
            Location.Header(winrt::box_value(chinese?L"检查点数据位置（留空使用默认位置）":L"Checkpoint data location (empty uses default)"));Location.Text(winrt::to_hstring(policy.Location));Location.IsReadOnly(true);
            Controls::TextBlock note;note.Text(chinese?L"自动检查点在虚拟机启动前保存磁盘状态，不需要冻结客体。自定义位置必须位于受保护的本地固定卷文件夹；目录与日志始终保存在受保护的系统位置。":
                L"Automatic checkpoints capture disk state before the VM starts, without guest freezing. A custom location must be a protected folder on a local fixed volume; catalogs and journals stay in the protected system location.");note.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);note.Opacity(0.75);
            Panel buttons;buttons.Orientation(Controls::Orientation::Horizontal);buttons.Spacing(8);Controls::Button browse,clear;
            browse.Content(winrt::box_value(chinese?L"选择文件夹":L"Choose folder"));clear.Content(winrt::box_value(chinese?L"使用默认位置":L"Use default"));
            auto location=Location;
            browse.Click([location,window](auto const&,auto const&)
            {
                try
                {
                    if(!::IsWindow(window))throw winrt::hresult_error(RO_E_CLOSED);
                    winrt::com_ptr<IFileOpenDialog> picker;winrt::check_hresult(::CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,
                        __uuidof(IFileOpenDialog),picker.put_void()));DWORD options=0;winrt::check_hresult(picker->GetOptions(&options));
                    winrt::check_hresult(picker->SetOptions(options|FOS_PICKFOLDERS|FOS_FORCEFILESYSTEM|FOS_PATHMUSTEXIST|FOS_DONTADDTORECENT));
                    auto status=picker->Show(window);if(status==HRESULT_FROM_WIN32(ERROR_CANCELLED))return;winrt::check_hresult(status);
                    winrt::com_ptr<IShellItem> item;winrt::check_hresult(picker->GetResult(item.put()));PWSTR path=nullptr;
                    winrt::check_hresult(item->GetDisplayName(SIGDN_FILESYSPATH,&path));
                    struct Free {PWSTR Value;~Free(){::CoTaskMemFree(Value);}} free{path};location.Text(path);
                }
                catch(...){::ShowErrorMessageDialog(window,Mile::WinRT::ToHResultError());}
            });
            clear.Click([location](auto const&,auto const&){location.Text(L"");});buttons.Children().Append(browse);buttons.Children().Append(clear);
            Automation::AutomationProperties::SetAutomationId(Enabled,L"NativeCheckpointsEnabled");
            Automation::AutomationProperties::SetAutomationId(Mode,L"NativeCheckpointDefaultMode");
            Automation::AutomationProperties::SetAutomationId(Fallback,L"NativeCheckpointDefaultFallback");
            Automation::AutomationProperties::SetAutomationId(Automatic,L"NativeCheckpointAutomatic");
            Automation::AutomationProperties::SetAutomationId(Location,L"NativeCheckpointStorageLocation");
            Automation::AutomationProperties::SetAutomationId(browse,L"NativeCheckpointChooseLocation");
            Automation::AutomationProperties::SetAutomationId(clear,L"NativeCheckpointClearLocation");
            fields.Children().Append(Enabled);fields.Children().Append(Mode);fields.Children().Append(Fallback);fields.Children().Append(Automatic);
            fields.Children().Append(Location);fields.Children().Append(buttons);fields.Children().Append(note);Root.Children().Append(fields);
            Custom.Checked([fields](auto const&,auto const&){fields.Visibility(winrt::Windows::UI::Xaml::Visibility::Visible);});
            Custom.Unchecked([fields](auto const&,auto const&){fields.Visibility(winrt::Windows::UI::Xaml::Visibility::Collapsed);});
        }
        std::pair<bool,CheckpointPolicy> Read()const
        {
            CheckpointPolicy value;value.Enabled=Enabled.IsChecked().Value();value.Mode=ParseCheckpointMode(winrt::to_string(
                winrt::unbox_value<winrt::hstring>(Mode.SelectedItem().as<winrt::Windows::UI::Xaml::Controls::ComboBoxItem>().Tag())));
            value.FallbackToStandard=Fallback.IsChecked().Value();value.Automatic=Automatic.IsChecked().Value();value.Location=winrt::to_string(Location.Text());
            (void)SerializeCheckpointPolicy(value);return {Custom.IsChecked().Value(),std::move(value)};
        }
    };
}
