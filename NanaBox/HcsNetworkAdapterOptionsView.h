// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsNetworkAdapterOptions.h"
#include <Windows.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Automation.h>

namespace NanaBox
{
    class HcsNetworkAdapterOptionsView
    {
        using Panel=winrt::Windows::UI::Xaml::Controls::StackPanel;
        using CheckBox=winrt::Windows::UI::Xaml::Controls::CheckBox;
        using TextBox=winrt::Windows::UI::Xaml::Controls::TextBox;
        using ComboBox=winrt::Windows::UI::Xaml::Controls::ComboBox;
        HcsNetworkAdapterOptions Original;
        CheckBox Custom,DisableBatching;
        TextBox Weight,Queues;
        ComboBox Moderation;
        static std::uint32_t Number(TextBox const& input)
        {
            auto text=input.Text();if(text.empty())throw std::invalid_argument("Enter a network IOV value");std::uint32_t value=0;
            for(auto ch:text)
            {if(ch<L'0'||ch>L'9'||value>((std::numeric_limits<std::uint32_t>::max)()-static_cast<unsigned>(ch-L'0'))/10)
                throw std::invalid_argument("Network IOV values must be unsigned 32-bit integers");value=value*10+static_cast<unsigned>(ch-L'0');}
            return value;
        }
    public:
        Panel Root;
        explicit HcsNetworkAdapterOptionsView(HcsNetworkAdapterOptions value,winrt::hstring const& automationPrefix):Original(std::move(value))
        {
            namespace Controls=winrt::Windows::UI::Xaml::Controls;namespace Automation=winrt::Windows::UI::Xaml::Automation;
            bool chinese=PRIMARYLANGID(::GetUserDefaultUILanguage())==LANG_CHINESE;ValidateHcsNetworkAdapterOptions(Original);Root.Spacing(8);
            Custom.Content(winrt::box_value(chinese?L"自定义客体网卡性能选项":L"Customize guest network device performance"));Custom.IsChecked(Original.Configured);
            Automation::AutomationProperties::SetAutomationId(Custom,automationPrefix+L"Custom");Root.Children().Append(Custom);
            Panel fields;fields.Spacing(8);fields.Visibility(Original.Configured?winrt::Windows::UI::Xaml::Visibility::Visible:winrt::Windows::UI::Xaml::Visibility::Collapsed);
            Controls::TextBlock note;note.Text(chinese?L"完整关闭并重新启动虚拟机后应用。IOV 是否可用由当前宿主、交换机、硬件和驱动决定，配置数值不代表卸载已生效。":
                L"Applied after a full VM shutdown and startup. IOV availability depends on the host, switch, hardware and drivers; configured values do not prove active offload.");note.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);note.Opacity(0.75);fields.Children().Append(note);
            DisableBatching.Content(winrt::box_value(chinese?L"禁用中断批处理":L"Disable interrupt batching"));DisableBatching.IsChecked(Original.DisableInterruptBatching);
            Weight.Header(winrt::box_value(chinese?L"IOV 卸载权重（0 为禁用）":L"IOV offload weight (0 disables offload)"));Weight.Text(winrt::to_hstring(Original.IovOffloadWeight));Weight.MaxLength(10);
            Queues.Header(winrt::box_value(chinese?L"请求的 IOV 队列对数":L"Requested IOV queue pairs"));Queues.Text(winrt::to_hstring(Original.IovQueuePairsRequested));Queues.MaxLength(10);
            Moderation.Header(winrt::box_value(chinese?L"IOV 中断调节":L"IOV interrupt moderation"));int selected=0,index=0;
            for(auto const& item:{std::pair{L"Default",chinese?L"系统默认":L"System default"},{L"Adaptive",chinese?L"自适应":L"Adaptive"},
                {L"Off",chinese?L"关闭":L"Off"},{L"Low",chinese?L"低":L"Low"},{L"Medium",chinese?L"中":L"Medium"},{L"High",chinese?L"高":L"High"}})
            {Controls::ComboBoxItem option;option.Content(winrt::box_value(item.second));option.Tag(winrt::box_value(item.first));Moderation.Items().Append(option);
                if(winrt::to_string(item.first)==Original.IovInterruptModeration)selected=index;++index;}
            Moderation.SelectedIndex(selected);
            Automation::AutomationProperties::SetAutomationId(DisableBatching,automationPrefix+L"DisableInterruptBatching");
            Automation::AutomationProperties::SetAutomationId(Weight,automationPrefix+L"IovWeight");
            Automation::AutomationProperties::SetAutomationId(Queues,automationPrefix+L"IovQueues");
            Automation::AutomationProperties::SetAutomationId(Moderation,automationPrefix+L"IovModeration");
            fields.Children().Append(DisableBatching);fields.Children().Append(Weight);fields.Children().Append(Queues);fields.Children().Append(Moderation);Root.Children().Append(fields);
            Custom.Checked([fields](auto const&,auto const&){fields.Visibility(winrt::Windows::UI::Xaml::Visibility::Visible);});
            Custom.Unchecked([fields](auto const&,auto const&){fields.Visibility(winrt::Windows::UI::Xaml::Visibility::Collapsed);});
        }
        HcsNetworkAdapterOptions Read()const
        {
            auto value=Original;value.Configured=Custom.IsChecked().Value();if(!value.Configured)return value;
            value.DisableInterruptBatching=DisableBatching.IsChecked().Value();value.IovOffloadWeight=Number(Weight);value.IovQueuePairsRequested=Number(Queues);
            value.IovInterruptModeration=winrt::to_string(winrt::unbox_value<winrt::hstring>(Moderation.SelectedItem().as<winrt::Windows::UI::Xaml::Controls::ComboBoxItem>().Tag()));
            ValidateHcsNetworkAdapterOptions(value);return value;
        }
    };
}
