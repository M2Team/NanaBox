// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Mile.Json.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <functional>
#include <memory>
#include <algorithm>

namespace NanaBox
{
    inline winrt::Windows::Foundation::IAsyncAction ShowHcnDiagnosticView(winrt::Windows::UI::Xaml::FrameworkElement anchor,
        std::function<nlohmann::json()> read,bool reservations)
    {
        namespace Xaml=winrt::Windows::UI::Xaml;namespace Controls=Xaml::Controls;using Json=nlohmann::json;
        if(!anchor||!anchor.IsLoaded()||!anchor.XamlRoot()||!read)co_return;
        struct State
        {
            Controls::ContentDialog Dialog;Controls::StackPanel Rows;Controls::TextBlock Result;Controls::Button Refresh,Previous,Next;
            std::function<Json()> Read;bool Reservations=false,Chinese=false,Busy=false,Closed=false;unsigned Count=0;
            Json Cached=Json::object();std::size_t Page=0;
            wchar_t const* Text(wchar_t const* english,wchar_t const* chinese)const{return Chinese?chinese:english;}
            void Row(std::wstring const& name,std::wstring value)
            {
                if(++Count>512)return;if(value.size()>1024)value=value.substr(0,1024)+L"…";
                Controls::Grid row;Controls::ColumnDefinition label,valueColumn;label.Width(Xaml::GridLength{2,Xaml::GridUnitType::Star});valueColumn.Width(Xaml::GridLength{3,Xaml::GridUnitType::Star});
                row.ColumnDefinitions().Append(label);row.ColumnDefinitions().Append(valueColumn);row.ColumnSpacing(12);
                Controls::TextBlock left,right;left.Text(name);right.Text(value);left.TextWrapping(Xaml::TextWrapping::Wrap);right.TextWrapping(Xaml::TextWrapping::Wrap);right.IsTextSelectionEnabled(true);
                Controls::Grid::SetColumn(right,1);row.Children().Append(left);row.Children().Append(right);Rows.Children().Append(row);
            }
            void Fields(Json const& value,std::wstring const& prefix,unsigned depth=0)
            {
                if(Count>=512||depth>6)return;
                if(value.is_object())for(auto const& [key,item]:value.items())
                    Fields(item,prefix.empty()?std::wstring(winrt::to_hstring(key).c_str()):prefix+L" / "+winrt::to_hstring(key).c_str(),depth+1);
                else if(value.is_array())
                {unsigned index=0;for(auto const& item:value){if(Count>=512)break;Fields(item,prefix+L" ["+std::to_wstring(++index)+L"]",depth+1);}}
                else Row(prefix,value.is_string()?std::wstring(winrt::to_hstring(value.get<std::string>()).c_str()):std::wstring(winrt::to_hstring(value.dump()).c_str()));
            }
            void Buttons()
            {
                Refresh.IsEnabled(!Busy);Previous.IsEnabled(!Busy&&Reservations&&Page>0);
                Next.IsEnabled(!Busy&&Reservations&&Cached.contains("Items")&&(Page+1)*48<Cached.at("Items").size());
            }
            void Fill(Json const& observation,bool reset=true)
            {
                if(!observation.is_object()||observation.value("Version",0)!=1||!observation.value("Success",false)||!observation.value("ReadOnly",false))throw winrt::hresult_invalid_argument();
                Rows.Children().Clear();Count=0;
                if(reset){Cached=observation;Page=0;}
                if(Reservations)
                {
                    auto const& items=observation.at("Items");if(!items.is_array()||items.size()>65536)throw winrt::hresult_invalid_argument();
                    auto end=(std::min)(items.size(),(Page+1)*48);
                    for(auto index=Page*48;index<end;++index)
                    {
                        auto const& item=items.at(index);Row(Text(L"Protocol / ports",L"协议 / 端口"),std::wstring(winrt::to_hstring(item.at("Protocol").get<std::string>()).c_str())+L" "+
                            std::to_wstring(item.at("StartingPort").get<std::uint32_t>())+L"–"+std::to_wstring(item.at("EndingPort").get<std::uint32_t>()));
                        Row(Text(L"Target partition",L"目标分区"),std::wstring(winrt::to_hstring(item.at("TargetPartitionId").get<std::string>()).c_str()));
                        Row(Text(L"Owning partition",L"所属分区"),std::wstring(winrt::to_hstring(item.at("OwningPartitionId").get<std::string>()).c_str()));
                        for(auto field:{"Priority","ReservationType","SharingFlags","DeliveryMode"})Fields(item.at(field),std::wstring(winrt::to_hstring(field).c_str()));
                    }
                    Result.Text(std::to_wstring(items.size())+Text(L" reservations observed. Page ",L" 条预留记录。第 ")+std::to_wstring(Page+1)+L" / "+
                        std::to_wstring((std::max)(std::size_t(1),(items.size()+47)/48))+Text(L". No reservation was released.",L" 页。未释放任何预留。"));
                }
                else
                {
                    for(auto field:{"Addresses","Statistics"})
                    {
                        auto const& section=observation.at(field);auto label=field==std::string("Addresses")?Text(L"Addresses",L"地址"):Text(L"Statistics",L"统计");
                        if(!section.at("Available").get<bool>())Row(label,Text(L"Not exported by this Windows build",L"此 Windows 版本未提供相应接口"));
                        else if(!section.at("Success").get<bool>())Row(label,Text(L"Observation unavailable; refresh the endpoint inventory",L"观察不可用，请刷新端点列表"));
                        else Fields(section.at("Data"),label);
                    }
                    Result.Text(Text(L"Read-only OS observations. Addresses and counters may change after this snapshot.",L"只读系统观察结果。地址与计数器可能在快照后变化。"));
                }
                Buttons();
            }
            winrt::Windows::Foundation::IAsyncAction Load()
            {
                if(Busy||Closed)co_return;Busy=true;Buttons();auto ui=winrt::apartment_context();winrt::hstring failure;
                try{co_await winrt::resume_background();auto result=Read();co_await ui;if(!Closed)Fill(result);}
                catch(winrt::hresult_error const& error){failure=error.message();}catch(std::exception const& error){failure=winrt::to_hstring(error.what());}catch(...){failure=winrt::hresult_error(winrt::to_hresult()).message();}
                co_await ui;Busy=false;if(!Closed){Buttons();if(!failure.empty())Result.Text(failure);}
            }
        };
        auto state=std::make_shared<State>();state->Read=std::move(read);state->Reservations=reservations;state->Chinese=PRIMARYLANGID(::GetUserDefaultUILanguage())==LANG_CHINESE;std::weak_ptr<State> weak=state;
        state->Dialog.XamlRoot(anchor.XamlRoot());state->Dialog.Title(winrt::box_value(reservations?state->Text(L"Guest network port reservations",L"客体网络端口预留"):state->Text(L"Endpoint addresses and activity",L"端点地址与活动")));
        state->Dialog.CloseButtonText(state->Text(L"Close",L"关闭"));state->Refresh.Content(winrt::box_value(state->Text(L"Refresh observation",L"刷新观察结果")));
        state->Previous.Content(winrt::box_value(state->Text(L"Previous page",L"上一页")));state->Next.Content(winrt::box_value(state->Text(L"Next page",L"下一页")));
        state->Previous.Visibility(reservations?Xaml::Visibility::Visible:Xaml::Visibility::Collapsed);state->Next.Visibility(state->Previous.Visibility());
        Xaml::Automation::AutomationProperties::SetAutomationId(state->Dialog,reservations?L"HcnPortReservationView":L"HcnEndpointObservationView");
        Controls::StackPanel content;content.Spacing(12);content.MinWidth(400);content.MaxWidth(780);state->Rows.Spacing(8);state->Result.TextWrapping(Xaml::TextWrapping::Wrap);
        Controls::StackPanel pages;pages.Orientation(Controls::Orientation::Horizontal);pages.Spacing(8);pages.Children().Append(state->Previous);pages.Children().Append(state->Next);
        content.Children().Append(state->Refresh);content.Children().Append(pages);content.Children().Append(state->Rows);content.Children().Append(state->Result);Controls::ScrollViewer scroll;scroll.MaxHeight(650);scroll.Content(content);state->Dialog.Content(scroll);
        state->Refresh.Click([weak](auto const&,auto const&)->winrt::fire_and_forget{if(auto current=weak.lock())co_await current->Load();});
        state->Previous.Click([weak](auto const&,auto const&){if(auto current=weak.lock())if(!current->Busy&&current->Page){--current->Page;current->Fill(current->Cached,false);}});
        state->Next.Click([weak](auto const&,auto const&){if(auto current=weak.lock())if(!current->Busy&&(current->Page+1)*48<current->Cached.at("Items").size()){++current->Page;current->Fill(current->Cached,false);}});
        auto unloaded=anchor.Unloaded(winrt::auto_revoke,[weak](auto const&,auto const&){if(auto current=weak.lock()){current->Closed=true;current->Dialog.Hide();}});
        co_await state->Load();if(!state->Closed&&anchor.IsLoaded())co_await state->Dialog.ShowAsync();state->Closed=true;
    }
}
