// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointTree.h"
#include "NativeCheckpointRequest.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <functional>
#include <memory>

namespace NanaBox
{
    // Callbacks carry a fixed, authenticated worker/configuration binding.
    // They must not borrow a connection-window pointer across background work.
    struct NativeCheckpointViewOperations
    {
        std::function<nlohmann::json()> Read;
        std::function<nlohmann::json(nlohmann::json const&)> Execute;
    };
    inline winrt::Windows::Foundation::IAsyncAction ShowNativeCheckpointManager(
        winrt::Windows::UI::Xaml::FrameworkElement Anchor,NativeCheckpointViewOperations Operations)
    {
        namespace Xaml=winrt::Windows::UI::Xaml;
        namespace Controls=Xaml::Controls;
        using Json=nlohmann::json;
        if(!Anchor||!Anchor.IsLoaded()||!Anchor.XamlRoot()||!Operations.Read||!Operations.Execute)co_return;
        bool Chinese=PRIMARYLANGID(::GetUserDefaultUILanguage())==LANG_CHINESE;
        struct State
        {
            Controls::ContentDialog Dialog;
            Controls::TreeView Tree;
            Controls::ComboBox Action,Mode;
            Controls::TextBox Name;
            Controls::CheckBox Fallback;
            Controls::TextBlock Description,Result;
            Controls::StackPanel Fields;
            Json Catalog=Json::object();
            NativeCheckpointViewOperations Operations;
            bool Closed=false,Busy=false,Chinese=false;
            std::string Selected;
            std::uint64_t Revision=0;
            std::wstring Text(wchar_t const* English,wchar_t const* Local)const{return Chinese?Local:English;}
            std::string ActionName()const
            {return winrt::to_string(winrt::unbox_value<winrt::hstring>(Action.SelectedItem().as<Controls::ComboBoxItem>().Tag()));}
            void Form()
            {
                auto action=ActionName();bool create=action=="Create",inspect=action=="ProcessorRequirements"||action=="MemoryProcessorRequirements";
                Name.Visibility(create?Xaml::Visibility::Visible:Xaml::Visibility::Collapsed);
                Mode.Visibility(Name.Visibility());Fallback.Visibility(Name.Visibility());
                bool selected=!Selected.empty();bool pending=Catalog.contains("PendingOperation")&&!Catalog.at("PendingOperation").is_null();
                bool enabled=!Catalog.contains("Policy")||ParseCheckpointPolicy(Catalog.at("Policy")).Enabled;
                Dialog.IsPrimaryButtonEnabled(!Busy&&(inspect?selected:action=="Refresh"||action=="Recover"?action=="Refresh"||pending:!pending&&((create&&enabled)||(!create&&selected))));
                auto label=inspect?Text(L"Read saved CPU requirements",L"读取保存的 CPU 要求"):action=="Create"?Text(L"Create checkpoint",L"创建检查点"):action=="Restore"?Text(L"Restore selected",L"还原所选检查点"):
                    action=="Delete"?Text(L"Delete selected checkpoint",L"删除所选检查点"):action=="DeleteSubtree"?Text(L"Delete selected subtree",L"删除所选子树"):
                    action=="DeleteCurrentLeaf"?Text(L"Delete and consolidate",L"删除并整理"):action=="Recover"?Text(L"Recover operation",L"恢复未完成操作"):Text(L"Refresh",L"刷新");
                Dialog.PrimaryButtonText(label);
                Description.Text(inspect?Text(L"Read CPU requirements from the selected immutable saved-state file. This does not test the current host, restore memory, start or migrate the VM.",L"读取所选不可变保存状态文件中的 CPU 要求。此项不测试当前宿主，也不会还原内存、启动或迁移虚拟机。"):
                    action=="Restore"?Text(L"Shut down the VM first. Restoring replaces its current disk and saved execution state. The VM remains stopped until you start it.",L"请先关闭虚拟机。还原会替换其当前磁盘和保存的执行状态，之后虚拟机保持关闭，直到你主动启动。"):
                    action=="Delete"?Text(L"Shut down the VM first. Remove only the selected restore point and preserve its descendants. Current contents are preserved. Cold disks are copied into independent files; RAM checkpoints retain their exact original bindings. Extra space is required, and original files are retained.",L"请先关闭虚拟机。仅删除所选还原点，其后代和当前内容均保留。冷磁盘复制到独立文件，含内存的检查点保留原有精确绑定。需要额外空间，原文件保留。"):
                    action=="DeleteSubtree"?Text(L"Shut down the VM first. Remove the selected restore point and ALL descendant restore points. The active VM's current contents remain intact even when its logical parent is removed. This requires extra copy space and does not immediately reclaim original files.",L"请先关闭虚拟机。删除所选还原点及其全部后代还原点。即使当前逻辑父节点被移除，虚拟机当前内容仍保留。操作需要额外复制空间，不会立即回收原文件。"):
                    action=="DeleteCurrentLeaf"?Text(L"Shut down the VM first. The current leaf restore point is removed after current contents are copied into new standalone disks. Original disks and other branches are retained. Extra free space is required; this does not immediately reclaim the old files.",L"请先关闭虚拟机。当前内容复制到新的独立磁盘后，当前叶还原点才会移除。原磁盘和其他分支保留，需要额外可用空间，不会立即回收旧文件。"):
                    action=="Recover"?Text(L"Shut down the VM first. Continue or safely retire the exact protected operation journal. Disk files are retained when ownership is uncertain.",L"请先关闭虚拟机。继续或安全结束对应的受保护操作日志；无法确认所有权时保留磁盘文件。"):
                    action=="Create"?Text(L"Standard captures a running VM's RAM. Production requires real guest quiescing and excludes RAM from the checkpoint. The fallback option permits Standard when production is unavailable.",L"标准检查点会保存运行中虚拟机的内存。生产检查点需要真正冻结客体文件系统，且检查点不包含内存。允许回退时，生产能力不可用会改用标准检查点。"):
                    Text(L"Refresh the checkpoint tree and protected catalog revision.",L"刷新检查点树和受保护目录的修订版本。"));
            }
            void Fill(Json value)
            {
                if(Catalog.empty()&&value.contains("Policy"))
                {
                    auto policy=ParseCheckpointPolicy(value.at("Policy"));
                    Mode.SelectedIndex(policy.Mode==CheckpointMode::Production?0:1);Fallback.IsChecked(policy.FallbackToStandard);
                }
                auto layout=BuildCheckpointTree(ParseCheckpointTreeEntries(value.at("Checkpoints")),value.value("CurrentParentId",std::string()));
                Catalog=std::move(value);Revision=Catalog.at("Revision").get<std::uint64_t>();Tree.RootNodes().Clear();Selected.clear();
                std::map<std::string,Controls::TreeViewNode> nodes;
                for(auto const& [id,entry]:layout.Entries)
                {
                    Controls::TreeViewNode node;node.IsExpanded(true);Controls::StackPanel panel;panel.Spacing(2);panel.Tag(winrt::box_value(winrt::to_hstring(id)));
                    auto label=winrt::to_hstring(entry.Name);
                    if(id==layout.CurrentParentId)label=label+(Chinese?L" · 当前位置":L" · Current");
                    Controls::TextBlock name;name.Text(label);
                    Controls::TextBlock detail;detail.FontSize(12);detail.Opacity(0.7);detail.Text(winrt::to_hstring(entry.CreatedUtc)+L" · "+winrt::to_hstring(entry.Mode));
                    panel.Children().Append(name);panel.Children().Append(detail);node.Content(panel);nodes.emplace(id,node);
                }
                for(auto const& [id,children]:layout.Children)for(auto const& child:children)nodes.at(id).Children().Append(nodes.at(child));
                for(auto const& root:layout.Roots)Tree.RootNodes().Append(nodes.at(root));Form();
            }
        };
        auto Current=std::make_shared<State>();Current->Chinese=Chinese;Current->Operations=std::move(Operations);
        auto Weak=std::weak_ptr<State>(Current);
        Current->Dialog.XamlRoot(Anchor.XamlRoot());Current->Dialog.Title(winrt::box_value(Chinese?L"原生检查点":L"Native checkpoints"));
        Current->Dialog.CloseButtonText(Chinese?L"关闭":L"Close");Current->Dialog.DefaultButton(Controls::ContentDialogButton::Close);
        Xaml::Automation::AutomationProperties::SetAutomationId(Current->Dialog,L"NativeCheckpointManager");
        Controls::StackPanel Content;Content.Spacing(12);Content.MinWidth(360);Content.MaxWidth(680);
        Current->Tree.SelectionMode(Controls::TreeViewSelectionMode::Single);Current->Tree.MinHeight(100);Current->Tree.MaxHeight(260);
        Xaml::Automation::AutomationProperties::SetAutomationId(Current->Tree,L"NativeCheckpointTree");
        for(auto const& item:{std::pair{L"Create",Chinese?L"创建检查点":L"Create checkpoint"},
            {L"Restore",Chinese?L"还原检查点":L"Restore checkpoint"},
            {L"Delete",Chinese?L"删除所选检查点（保留后代）":L"Delete selected checkpoint (preserve descendants)"},
            {L"DeleteSubtree",Chinese?L"删除所选检查点及全部后代":L"Delete selected checkpoint and all descendants"},
            {L"Recover",Chinese?L"恢复未完成操作":L"Recover pending operation"},
            {L"ProcessorRequirements",Chinese?L"检查运行时 CPU 要求":L"Inspect runtime CPU requirements"},
            {L"MemoryProcessorRequirements",Chinese?L"检查保存内存的 CPU 要求":L"Inspect saved-memory CPU requirements"},{L"Refresh",Chinese?L"刷新":L"Refresh"}})
        {Controls::ComboBoxItem choice;choice.Tag(winrt::box_value(item.first));choice.Content(winrt::box_value(item.second));Current->Action.Items().Append(choice);}
        Current->Action.Header(winrt::box_value(Chinese?L"操作":L"Operation"));Current->Action.SelectedIndex(0);
        Current->Name.Header(winrt::box_value(Chinese?L"检查点名称":L"Checkpoint name"));Current->Name.MaxLength(1024);
        for(auto const& item:{std::pair{L"Production",Chinese?L"生产":L"Production"},{L"Standard",Chinese?L"标准（含内存）":L"Standard (includes RAM)"}})
        {Controls::ComboBoxItem choice;choice.Tag(winrt::box_value(item.first));choice.Content(winrt::box_value(item.second));Current->Mode.Items().Append(choice);}
        Current->Mode.Header(winrt::box_value(Chinese?L"检查点类型":L"Checkpoint type"));Current->Mode.SelectedIndex(0);
        Current->Fallback.Content(winrt::box_value(Chinese?L"生产能力不可用时允许回退到标准检查点":L"Allow Standard fallback when production is unavailable"));Current->Fallback.IsChecked(true);
        Current->Description.TextWrapping(Xaml::TextWrapping::Wrap);Current->Result.TextWrapping(Xaml::TextWrapping::Wrap);Current->Result.IsTextSelectionEnabled(true);
        Content.Children().Append(Current->Tree);Content.Children().Append(Current->Action);Content.Children().Append(Current->Name);Content.Children().Append(Current->Mode);
        Content.Children().Append(Current->Fallback);Content.Children().Append(Current->Description);Content.Children().Append(Current->Result);
        Controls::ScrollViewer Scroll;Scroll.MaxHeight(680);Scroll.Content(Content);Scroll.HorizontalScrollBarVisibility(Controls::ScrollBarVisibility::Disabled);Current->Dialog.Content(Scroll);
        Current->Tree.ItemInvoked([Weak](auto const&,Controls::TreeViewItemInvokedEventArgs const& args)
        {if(auto state=Weak.lock())if(auto node=args.InvokedItem().try_as<Controls::TreeViewNode>())
            {state->Selected=winrt::to_string(winrt::unbox_value<winrt::hstring>(node.Content().as<Controls::StackPanel>().Tag()));state->Form();}});
        Current->Action.SelectionChanged([Weak](auto const&,auto const&){if(auto state=Weak.lock())state->Form();});
        Current->Dialog.PrimaryButtonClick([Weak](auto const&,Controls::ContentDialogButtonClickEventArgs args)->winrt::fire_and_forget
        {
            args.Cancel(true);auto state=Weak.lock();if(!state||state->Closed||state->Busy)co_return;auto deferral=args.GetDeferral();
            auto ui=winrt::apartment_context();state->Busy=true;state->Form();state->Action.IsEnabled(false);state->Tree.IsEnabled(false);
            winrt::hresult failure{S_OK};
            winrt::hstring failureMessage;
            try
            {
                auto action=state->ActionName();Json request={{"Version",1},{"Action",action},{"ExpectedRevision",state->Revision}};
                if(action=="DeleteSubtree"){request["Action"]="Delete";request["IncludeDescendants"]=true;}
                if(action=="ProcessorRequirements"||action=="MemoryProcessorRequirements")
                {request["Action"]="ProcessorRequirements";request["SavedMemory"]=action=="MemoryProcessorRequirements";request["Id"]=state->Selected;}
                if(action=="Create")
                {
                    request["Name"]=winrt::to_string(state->Name.Text());CheckpointPolicy policy;
                    policy.Mode=ParseCheckpointMode(winrt::to_string(winrt::unbox_value<winrt::hstring>(state->Mode.SelectedItem().as<Controls::ComboBoxItem>().Tag())));
                    policy.FallbackToStandard=state->Fallback.IsChecked().Value();request["Policy"]=SerializeCheckpointPolicy(policy);
                }
                else if(action=="Restore"||action=="DeleteCurrentLeaf"||action=="Delete"||action=="DeleteSubtree")request["Id"]=state->Selected;
                if(action!="Refresh")(void)ParseNativeCheckpointRequest(request);
                co_await winrt::resume_background();Json result=Json::object();
                if(action!="Refresh")
                {
                    result=state->Operations.Execute(request);
                    if(!result.is_object()||!result.value("Success",false))
                        throw winrt::hresult_error(E_FAIL,winrt::to_hstring(result.value("Error",std::string("Checkpoint operation failed"))));
                }
                auto catalog=state->Operations.Read();co_await ui;
                if(!state->Closed)
                {
                    state->Fill(std::move(catalog));
                    state->Result.Text(result.contains("Requirements")?state->Text(L"Saved processor requirements (this is not a host compatibility test):\n",L"保存的处理器要求（此项不是宿主兼容性测试）：\n")+std::wstring(winrt::to_hstring(result.at("Requirements").dump(2)).c_str()):
                        result.value("ArtifactMaintenancePending",false)?state->Text(L"The checkpoint operation completed. Storage retirement remains pending verification; review checkpoint storage maintenance.",L"检查点操作已完成。存储退役仍待验证，请审查检查点存储维护。"):
                        result.value("FellBackToStandard",false)?state->Text(L"Created using Standard fallback; RAM was captured.",L"已回退为标准检查点，并保存了内存。"):
                        state->Text(L"Operation completed.",L"操作已完成。"));
                }
            }
            catch(winrt::hresult_error const& error){failure=error.code();failureMessage=error.message();}
            catch(std::exception const& error){failure=winrt::to_hresult();failureMessage=winrt::to_hstring(error.what());}
            catch(...){failure=winrt::to_hresult();}
            co_await ui;if(FAILED(failure)&&!state->Closed)
                state->Result.Text(failureMessage.empty()?winrt::hresult_error(failure).message():failureMessage);
            state->Busy=false;if(!state->Closed){state->Action.IsEnabled(true);state->Tree.IsEnabled(true);state->Form();}deferral.Complete();
        });
        auto unloaded=Anchor.Unloaded(winrt::auto_revoke,[Weak](auto const&,auto const&){if(auto state=Weak.lock()){state->Closed=true;state->Dialog.Hide();}});
        try
        {
            auto ui=winrt::apartment_context();co_await winrt::resume_background();auto initial=Current->Operations.Read();co_await ui;
            if(!Current->Closed&&Anchor.IsLoaded()){Current->Fill(std::move(initial));co_await Current->Dialog.ShowAsync();}
        }
        catch(...){Current->Closed=true;throw;}
        Current->Closed=true;
    }
}
