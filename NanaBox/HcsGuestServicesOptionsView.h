// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsGuestServicesOptions.h"
#include <Windows.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Automation.h>

namespace NanaBox
{
    class HcsGuestServicesOptionsView
    {
        using Panel=winrt::Windows::UI::Xaml::Controls::StackPanel;
        using CheckBox=winrt::Windows::UI::Xaml::Controls::CheckBox;
        HcsGuestServicesOptions Original;
        CheckBox Custom,Heartbeat,Shutdown,Timesync,Kvp;
    public:
        Panel Root;
        explicit HcsGuestServicesOptionsView(HcsGuestServicesOptions options):Original(std::move(options))
        {
            namespace Controls=winrt::Windows::UI::Xaml::Controls;namespace Automation=winrt::Windows::UI::Xaml::Automation;
            bool chinese=PRIMARYLANGID(::GetUserDefaultUILanguage())==LANG_CHINESE;ValidateHcsGuestServicesOptions(Original);Root.Spacing(8);
            Custom.Content(winrt::box_value(chinese?L"自定义 HCS 客体集成服务声明":L"Customize HCS guest service declarations"));Custom.IsChecked(Original.Configured);
            Automation::AutomationProperties::SetAutomationId(Custom,L"HcsGuestServicesCustom");Root.Children().Append(Custom);
            Panel services;services.Spacing(8);services.Visibility(Original.Configured?winrt::Windows::UI::Xaml::Visibility::Visible:winrt::Windows::UI::Xaml::Visibility::Collapsed);
            Controls::TextBlock note;note.Text(chinese?L"在下次创建虚拟机时应用。选择项目会加入相应 HCS 服务声明；此处不修改运行中的服务，也不表示客体服务当前可用。":
                L"Applied on the next VM creation. Selected entries add HCS service declarations. This does not change live services or prove their current guest availability.");
            note.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);note.Opacity(0.75);services.Children().Append(note);
            auto add=[&](CheckBox const& control,wchar_t const* english,wchar_t const* translated,bool selected,wchar_t const* id)
            {control.Content(winrt::box_value(chinese?translated:english));control.IsChecked(selected);Automation::AutomationProperties::SetAutomationId(control,id);services.Children().Append(control);};
            add(Heartbeat,L"Include heartbeat",L"加入心跳服务",Original.Heartbeat,L"HcsGuestHeartbeat");
            add(Shutdown,L"Include guest shutdown",L"加入客体关闭服务",Original.Shutdown,L"HcsGuestShutdown");
            add(Timesync,L"Include time synchronization",L"加入时间同步服务",Original.Timesync,L"HcsGuestTimesync");
            add(Kvp,L"Include key-value exchange",L"加入键值交换服务",Original.KvpExchange,L"HcsGuestKvp");Root.Children().Append(services);
            Custom.Checked([services](auto const&,auto const&){services.Visibility(winrt::Windows::UI::Xaml::Visibility::Visible);});
            Custom.Unchecked([services](auto const&,auto const&){services.Visibility(winrt::Windows::UI::Xaml::Visibility::Collapsed);});
        }
        HcsGuestServicesOptions Read()const
        {
            auto value=Original;value.Configured=Custom.IsChecked().Value();value.Heartbeat=Heartbeat.IsChecked().Value();
            value.Shutdown=Shutdown.IsChecked().Value();value.Timesync=Timesync.IsChecked().Value();value.KvpExchange=Kvp.IsChecked().Value();
            ValidateHcsGuestServicesOptions(value);return value;
        }
    };
}
