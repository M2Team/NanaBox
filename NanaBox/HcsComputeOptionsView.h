// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsComputeOptions.h"
#include "HostCpuGroupAssignment.h"
#include <Windows.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <functional>
#include <vector>

namespace NanaBox
{
    // Optional fields are explicit: an unchecked row keeps the HCS default.
    // This editor returns a model; it does not write files or change a live VM.
    class HcsComputeOptionsView
    {
        using Panel=winrt::Windows::UI::Xaml::Controls::StackPanel;
        using CheckBox=winrt::Windows::UI::Xaml::Controls::CheckBox;
        using TextBox=winrt::Windows::UI::Xaml::Controls::TextBox;
        using ComboBox=winrt::Windows::UI::Xaml::Controls::ComboBox;
        using Json=nlohmann::json;
        struct Field {std::string Group,Key;CheckBox Included;std::function<Json()> Read;};
        std::vector<Field> Fields;HcsComputeOptions Original;bool Chinese=false;
        winrt::Windows::UI::Xaml::Controls::TextBlock CpuGroupSummary;
        wchar_t const* Text(wchar_t const* english,wchar_t const* chinese)const{return Chinese?chinese:english;}
        void Row(Panel const& panel,std::string const& group,std::string const& key,wchar_t const* label,std::string const& type,
            std::vector<std::pair<std::string,std::wstring>> const& choices={})
        {
            namespace Controls=winrt::Windows::UI::Xaml::Controls;
            auto const& initial=group=="Processor"?Original.Processor:Original.Memory;
            auto automation=L"Hcs"+winrt::to_hstring(group)+winrt::to_hstring(key);
            Panel row;row.Spacing(4);CheckBox included;included.Content(winrt::box_value(label));included.IsChecked(initial.contains(key));
            winrt::Windows::UI::Xaml::Automation::AutomationProperties::SetAutomationId(included,automation+L"Custom");
            row.Children().Append(included);std::function<Json()> read;Controls::Control editor{nullptr};
            if(type=="bool")
            {
                Controls::ToggleSwitch value;value.OnContent(winrt::box_value(Text(L"Enabled",L"启用")));value.OffContent(winrt::box_value(Text(L"Disabled",L"禁用")));
                value.IsOn(initial.value(key,false));editor=value;read=[value](){return Json(value.IsOn());};
            }
            else if(type=="choice")
            {
                ComboBox value;int index=0,selected=0;auto current=initial.value(key,choices.front().first);
                for(auto const& [name,title]:choices)
                {Controls::ComboBoxItem item;item.Content(winrt::box_value(winrt::hstring(title)));item.Tag(winrt::box_value(winrt::to_hstring(name)));value.Items().Append(item);if(name==current)selected=index;++index;}
                value.SelectedIndex(selected);editor=value;read=[value](){return Json(winrt::to_string(winrt::unbox_value<winrt::hstring>(value.SelectedItem().as<Controls::ComboBoxItem>().Tag())));};
            }
            else
            {
                TextBox value;value.Text(winrt::to_hstring(initial.contains(key)?initial.at(key).dump():"0"));value.MaxLength(20);editor=value;
                read=[value]()
                {
                    auto text=value.Text();if(text.empty())throw std::invalid_argument("Enter an unsigned integer for the selected compute option");std::uint64_t number=0;
                    for(auto ch:text)
                    {if(ch<L'0'||ch>L'9'||number>((std::numeric_limits<std::uint64_t>::max)()-static_cast<unsigned>(ch-L'0'))/10)
                        throw std::invalid_argument("Invalid unsigned compute option value");number=number*10+static_cast<unsigned>(ch-L'0');}
                    return Json(number);
                };
            }
            editor.HorizontalAlignment(winrt::Windows::UI::Xaml::HorizontalAlignment::Stretch);editor.IsEnabled(initial.contains(key));
            winrt::Windows::UI::Xaml::Automation::AutomationProperties::SetAutomationId(editor,automation+L"Value");
            winrt::Windows::UI::Xaml::Automation::AutomationProperties::SetName(editor,label);
            included.Checked([editor](auto const&,auto const&){editor.IsEnabled(true);});included.Unchecked([editor](auto const&,auto const&){editor.IsEnabled(false);});
            row.Children().Append(editor);panel.Children().Append(row);Fields.push_back({group,key,included,std::move(read)});
        }
        Panel Group(wchar_t const* title)
        {
            namespace Controls=winrt::Windows::UI::Xaml::Controls;Panel wrapper;wrapper.Spacing(8);
            Controls::Primitives::ToggleButton toggle;toggle.Content(winrt::box_value(title));toggle.IsChecked(false);toggle.HorizontalAlignment(winrt::Windows::UI::Xaml::HorizontalAlignment::Stretch);
            Panel contents;contents.Spacing(10);contents.Visibility(winrt::Windows::UI::Xaml::Visibility::Collapsed);
            toggle.Checked([contents](auto const&,auto const&){contents.Visibility(winrt::Windows::UI::Xaml::Visibility::Visible);});
            toggle.Unchecked([contents](auto const&,auto const&){contents.Visibility(winrt::Windows::UI::Xaml::Visibility::Collapsed);});
            wrapper.Children().Append(toggle);wrapper.Children().Append(contents);Root.Children().Append(wrapper);return contents;
        }
    public:
        Panel Root;
        explicit HcsComputeOptionsView(HcsComputeOptions value):Original(std::move(value)),Chinese(PRIMARYLANGID(::GetUserDefaultUILanguage())==LANG_CHINESE)
        {
            (void)ValidateHcsComputeOptions(Original);Root.Spacing(10);
            auto processor=Group(Text(L"Additional processor options",L"更多处理器选项"));
            CpuGroupSummary.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
            CpuGroupSummary.Text(Original.Processor.contains("CpuGroupId")?winrt::to_hstring(std::string("CPU group: ")+Original.Processor.at("CpuGroupId").get<std::string>()):winrt::hstring(Text(L"CPU group: host default",L"CPU 组：宿主默认")));
            processor.Children().Append(CpuGroupSummary);
            Row(processor,"Processor","Reservation",Text(L"CPU reservation",L"CPU 预留"),"number");
            Row(processor,"Processor","MaximumFrequencyMHz",Text(L"Maximum frequency (MHz)",L"最高频率 (MHz)"),"number");
            for(auto const& item:{std::pair{"EnablePerfmonPmu",Text(L"Performance monitoring unit",L"性能监控单元")},
                {"EnablePerfmonArchPmu",Text(L"Architectural performance monitoring",L"架构性能监控")},
                {"EnablePerfmonPebs",Text(L"Precise event-based sampling",L"精确事件采样")},
                {"EnablePerfmonLbr",Text(L"Last branch records",L"最近分支记录")},{"EnablePerfmonIpt",Text(L"Processor tracing",L"处理器跟踪")}})
                Row(processor,"Processor",item.first,item.second,"bool");
            auto memory=Group(Text(L"Additional memory options",L"更多内存选项"));
            Row(memory,"Memory","BackingPageSize",Text(L"Backing page size",L"后备页大小"),"choice",{{"Small",Text(L"Small (4 KB)",L"小页 (4 KB)")},{"Large",Text(L"Large (2 MB)",L"大页 (2 MB)")}});
            for(auto const& item:{std::pair{"PinBackingPages",Text(L"Pin backing pages",L"固定后备页")},
                {"ForbidSmallBackingPages",Text(L"Prefer large backing chunks",L"优先使用较大的后备块")},
                {"EnableHotHint",Text(L"Guest memory prefetch hints",L"客体内存预取提示")},
                {"EnableColdHint",Text(L"Guest zero-page reclamation hints",L"客体零页回收提示")},
                {"EnableColdDiscardHint",Text(L"Guest nonzero-page discard hints",L"客体非零页丢弃提示")}})
                Row(memory,"Memory",item.first,item.second,"bool");
            for(auto const& item:{std::pair{"FaultClusterSizeShift",Text(L"RAM fault cluster shift",L"RAM 缺页簇位移")},
                {"DirectMapFaultClusterSizeShift",Text(L"Direct-map fault cluster shift",L"直接映射缺页簇位移")},
                {"LowMmioGapInMB",Text(L"Low MMIO gap (MB)",L"低位 MMIO 空间 (MB)")},
                {"HighMmioBaseInMB",Text(L"High MMIO base (MB)",L"高位 MMIO 基址 (MB)")},
                {"HighMmioGapInMB",Text(L"High MMIO gap (MB)",L"高位 MMIO 空间 (MB)")}})
                Row(memory,"Memory",item.first,item.second,"number");
        }
        void SetCpuGroup(std::optional<std::string> const& selected)
        {
            Original=SetConfiguredCpuGroup(Original,selected);
            CpuGroupSummary.Text(selected?winrt::to_hstring(std::string("CPU group: ")+*selected):winrt::hstring(Text(L"CPU group: host default",L"CPU 组：宿主默认")));
        }
        HcsComputeOptions Read()const
        {
            auto value=Original;
            for(auto const& field:Fields)
            {auto& group=field.Group=="Processor"?value.Processor:value.Memory;if(field.Included.IsChecked().Value())group[field.Key]=field.Read();else group.erase(field.Key);}
            value.Configured=value.Configured||!value.Processor.empty()||!value.Memory.empty();
            (void)ValidateHcsComputeOptions(value);return value;
        }
    };
}
