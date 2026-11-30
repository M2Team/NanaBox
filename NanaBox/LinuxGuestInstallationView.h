// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "../GuestTool/GuestLinuxInstallationOptions.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Automation.h>

namespace NanaBox
{
    inline winrt::Windows::Foundation::IAsyncOperation<winrt::hstring> ShowLinuxGuestInstallationProfile(
        winrt::Windows::UI::Xaml::FrameworkElement anchor)
    {
        namespace Xaml=winrt::Windows::UI::Xaml;namespace Controls=Xaml::Controls;
        if(!anchor||!anchor.IsLoaded()||!anchor.XamlRoot())co_return winrt::hstring();
        bool chinese=PRIMARYLANGID(::GetUserDefaultUILanguage())==LANG_CHINESE;
        auto text=[chinese](wchar_t const* english,wchar_t const* local){return chinese?local:english;};
        Controls::ContentDialog dialog;dialog.XamlRoot(anchor.XamlRoot());dialog.Title(winrt::box_value(text(L"Portable Linux guest installation",L"便携 Linux 客体安装")));
        dialog.PrimaryButtonText(text(L"Export installation profile",L"导出安装配置"));dialog.CloseButtonText(text(L"Cancel",L"取消"));dialog.DefaultButton(Controls::ContentDialogButton::Close);
        Xaml::Automation::AutomationProperties::SetAutomationId(dialog,L"LinuxGuestInstallationProfile");
        Controls::StackPanel panel;panel.Spacing(10);panel.MinWidth(380);panel.MaxWidth(680);Controls::TextBlock note;
        note.Text(text(L"Create a reusable configuration for the offline static Linux guest package. Copy the package and this JSON profile to a protected root-owned directory inside the guest, then run its installer with --profile. No guest connection, package download, service start or shutdown occurs here.",
            L"为离线静态 Linux 客体包创建可复用配置。将安装包和此 JSON 配置复制到客体中受保护的 root 所有目录，再使用 --profile 运行安装程序。此处不会连接客体、下载软件包、启动服务或关机。"));note.TextWrapping(Xaml::TextWrapping::Wrap);panel.Children().Append(note);
        Controls::ComboBox architecture,backend;
        auto choices=[](Controls::ComboBox const& control,std::initializer_list<std::pair<wchar_t const*,wchar_t const*>> items)
        {for(auto const& [value,title]:items){Controls::ComboBoxItem choice;choice.Tag(winrt::box_value(value));choice.Content(winrt::box_value(title));control.Items().Append(choice);}control.SelectedIndex(0);};
        architecture.Header(winrt::box_value(text(L"Package architecture",L"安装包架构")));
        choices(architecture,{{L"auto",text(L"Match the guest",L"与客体匹配")},{L"amd64",L"AMD64 / x86-64"},{L"arm64",L"ARM64"}});
        backend.Header(winrt::box_value(text(L"Startup manager",L"启动管理器")));
        choices(backend,{{L"auto",text(L"Detect supported manager; manual if unknown",L"检测受支持的管理器，未知时手动启动")},{L"manual",text(L"Manual / platform-managed",L"手动 / 由平台管理")},
            {L"systemd",L"systemd"},{L"openrc",L"OpenRC"},{L"sysv",L"SysV"}});
        panel.Children().Append(architecture);panel.Children().Append(backend);
        Controls::CheckBox files,write,network,plan9,exchange,clock,checkpoint,shutdown,gpumanagement,start,transport;
        auto check=[&](Controls::CheckBox const& box,wchar_t const* label,wchar_t const* id,bool initial)
        {box.Content(winrt::box_value(label));box.IsChecked(initial);Xaml::Automation::AutomationProperties::SetAutomationId(box,id);panel.Children().Append(box);};
        check(files,text(L"Enable guest filesystem access",L"启用客体文件系统访问"),L"LinuxGuestProfileFilesystem",true);
        check(write,text(L"Allow guest filesystem writes",L"允许写入客体文件系统"),L"LinuxGuestProfileWrite",false);
        check(network,text(L"Enable guest network integration",L"启用客体网络集成"),L"LinuxGuestProfileNetwork",false);
        check(plan9,text(L"Enable legacy host-to-guest Plan 9 shares",L"启用传统主机到客体 Plan 9 共享"),L"LinuxGuestProfilePlan9",false);
        check(exchange,text(L"Enable guest file exchange",L"启用客体文件交换"),L"LinuxGuestProfileExchange",false);
        check(clock,text(L"Allow host clock synchronization",L"允许与主机同步时间"),L"LinuxGuestProfileClock",false);
        check(checkpoint,text(L"Allow guest checkpoint quiescing",L"允许客体检查点静默"),L"LinuxGuestProfileCheckpoint",false);
        check(shutdown,text(L"Allow explicit normal shutdown through the guest tool",L"允许通过客体工具显式请求正常关机"),L"LinuxGuestProfileShutdown",false);
        check(gpumanagement,text(L"Allow explicit GPU package recovery and deactivation",L"允许显式恢复与停用 GPU 部署包"),L"LinuxGuestProfileGpuManagement",false);
        check(transport,text(L"Require exposed Hyper-V VMBus and VSOCK before installation",L"安装前要求已提供 Hyper-V VMBus 和 VSOCK"),L"LinuxGuestProfileTransport",true);
        check(start,text(L"Start guest services after installation",L"安装后启动客体服务"),L"LinuxGuestProfileStart",false);
        files.Unchecked([write](auto const&,auto const&){write.IsChecked(false);write.IsEnabled(false);});files.Checked([write](auto const&,auto const&){write.IsEnabled(true);});
        Controls::TextBlock limits;limits.Text(text(L"Static packages avoid a build toolchain and guest glibc dependency. They still require a compatible guest kernel and drivers. Unknown startup managers remain manual; no vendor boot scripts are changed. Driver/GPU exposure is observation, and does not prove transport, shutdown or GPU workload success.",
            L"静态包不依赖客体编译工具链或 glibc，但仍需要兼容的客体内核和驱动。未知启动管理器使用手动模式，不修改厂商启动脚本。驱动或 GPU 暴露仅是观察结果，不证明传输、关机或 GPU 负载成功。"));limits.TextWrapping(Xaml::TextWrapping::Wrap);panel.Children().Append(limits);
        Controls::ScrollViewer scroll;scroll.MaxHeight(650);scroll.Content(panel);dialog.Content(scroll);
        auto unloaded=anchor.Unloaded(winrt::auto_revoke,[dialog](auto const&,auto const&){dialog.Hide();});
        if(co_await dialog.ShowAsync()!=Controls::ContentDialogResult::Primary)co_return winrt::hstring();
        GuestLinux::InstallationOptions options;
        options.Architecture=winrt::to_string(winrt::unbox_value<winrt::hstring>(architecture.SelectedItem().as<Controls::ComboBoxItem>().Tag()));
        options.ServiceBackend=winrt::to_string(winrt::unbox_value<winrt::hstring>(backend.SelectedItem().as<Controls::ComboBoxItem>().Tag()));
        options.GuestFilesystem=files.IsChecked().Value();options.AllowFilesystemWrite=write.IsChecked().Value();options.Network=network.IsChecked().Value();
        options.Plan9=plan9.IsChecked().Value();options.FileExchange=exchange.IsChecked().Value();options.ClockSet=clock.IsChecked().Value();
        options.CheckpointQuiesce=checkpoint.IsChecked().Value();options.RequireHyperVTransport=transport.IsChecked().Value();options.StartAfterInstall=start.IsChecked().Value();
        options.AllowShutdown=shutdown.IsChecked().Value();
        options.AllowGpuManagement=gpumanagement.IsChecked().Value();
        auto validated=GuestLinux::InstallationOptions::Parse(options.Describe());co_return winrt::to_hstring(validated.Describe().dump(2));
    }
}
