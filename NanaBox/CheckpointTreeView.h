// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointTree.h"
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Data.h>
#include <memory>

namespace NanaBox
{
    // The existing selection control remains the operation's authoritative ID.
    // This tree adds parent/child navigation without selecting a VM by name or
    // turning display metadata into checkpoint storage authority.
    inline void UpdateVmmsCheckpointTree(
        winrt::Windows::UI::Xaml::Controls::ComboBox const& Selection,
        nlohmann::json const& Inventory)
    {
        namespace Xaml=winrt::Windows::UI::Xaml;
        namespace Controls=Xaml::Controls;
        auto Parent=Selection.Parent().try_as<Controls::Panel>();
        if(!Parent)return;
        auto Children=Parent.Children();
        for(std::uint32_t i=0;i<Children.Size();++i)
            if(auto Tree=Children.GetAt(i).try_as<Controls::TreeView>())
                if(Xaml::Automation::AutomationProperties::GetAutomationId(Tree)==L"VmmsCheckpointTree")
                {Children.RemoveAt(i);break;}
        if(!Inventory.is_array()||Inventory.empty())return;
        std::vector<CheckpointTreeEntry> Entries;
        std::map<std::string,std::string> SnapshotTypes;
        for(auto const& Item:Inventory)
        {
            auto Type=Item.value("Type",std::string());
            // VMMS SnapshotType identifies the snapshot category. It is not
            // evidence of RAM capture or production guest quiescing.
            auto Id=Item.at("Id").get<std::string>();
            SnapshotTypes.emplace(NormalizeCheckpointTreeId(Id),Type);
            Entries.push_back({Id,Item.value("ParentId",std::string()),
                Item.value("Name",std::string()),Item.value("CreationTime",std::string()),"Unknown"});
        }
        auto Layout=BuildCheckpointTree(Entries);
        Controls::TreeView Tree;
        Tree.SelectionMode(Controls::TreeViewSelectionMode::Single);
        Tree.MinHeight(72);Tree.MaxHeight(320);
        Xaml::Automation::AutomationProperties::SetAutomationId(Tree,L"VmmsCheckpointTree");
        auto Chinese=PRIMARYLANGID(::GetUserDefaultUILanguage())==LANG_CHINESE;
        Xaml::Automation::AutomationProperties::SetName(Tree,Chinese?L"检查点树":L"Checkpoint tree");
        Xaml::Data::Binding Visibility;
        Visibility.Source(Selection);Visibility.Path(Xaml::PropertyPath(L"Visibility"));
        Visibility.Mode(Xaml::Data::BindingMode::OneWay);
        Tree.SetBinding(Xaml::UIElement::VisibilityProperty(),Visibility);
        auto Nodes=std::make_shared<std::map<std::string,Controls::TreeViewNode>>();
        for(auto const& [Id,Entry]:Layout.Entries)
        {
            Controls::TreeViewNode Node;Node.IsExpanded(true);
            Controls::StackPanel Label;Label.Spacing(2);Label.Tag(winrt::box_value(winrt::to_hstring(Id)));
            Controls::TextBlock Name;Name.Text(winrt::to_hstring(Entry.Name));Name.TextWrapping(Xaml::TextWrapping::Wrap);
            Controls::TextBlock Detail;Detail.Opacity(0.7);Detail.FontSize(12);
            auto const& Type=SnapshotTypes.at(Id);
            Detail.Text(winrt::to_hstring(Entry.CreatedUtc+(Type.empty()?"":" · VMMS: "+Type)));
            Label.Children().Append(Name);Label.Children().Append(Detail);Node.Content(Label);
            Xaml::Automation::AutomationProperties::SetAutomationId(Label,L"VmmsCheckpoint_"+winrt::to_hstring(Id));
            Nodes->emplace(Id,Node);
        }
        for(auto const& [Id,ChildIds]:Layout.Children)
            for(auto const& ChildId:ChildIds)Nodes->at(Id).Children().Append(Nodes->at(ChildId));
        for(auto const& Id:Layout.Roots)Tree.RootNodes().Append(Nodes->at(Id));
        auto WeakSelection=winrt::make_weak(Selection);
        Tree.ItemInvoked([WeakSelection](auto const&,Controls::TreeViewItemInvokedEventArgs const& Args)
        {
            auto Box=WeakSelection.get();auto Node=Args.InvokedItem().try_as<Controls::TreeViewNode>();
            if(!Box||!Node)return;
            auto Id=winrt::unbox_value<winrt::hstring>(Node.Content().as<Controls::StackPanel>().Tag());
            for(std::uint32_t i=0;i<Box.Items().Size();++i)
                if(auto Item=Box.Items().GetAt(i).try_as<Controls::ComboBoxItem>())
                    if(winrt::unbox_value<winrt::hstring>(Item.Tag())==Id){Box.SelectedIndex(static_cast<int>(i));break;}
        });
        if(auto Item=Selection.SelectedItem().try_as<Controls::ComboBoxItem>())
        {
            auto Id=NormalizeCheckpointTreeId(winrt::to_string(winrt::unbox_value<winrt::hstring>(Item.Tag())));
            if(auto Found=Nodes->find(Id);Found!=Nodes->end())Tree.SelectedNodes().Append(Found->second);
        }
        // Place the tree directly above the existing operation selector.
        std::uint32_t Position=0;
        if(Children.IndexOf(Selection,Position))Children.InsertAt(Position,Tree);else Children.Append(Tree);
    }
}
