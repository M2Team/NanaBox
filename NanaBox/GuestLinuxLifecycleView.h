// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "NativeCheckpointRequest.h"
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <functional>

namespace NanaBox
{
    struct GuestLinuxLifecycleOperations
    {
        std::function<nlohmann::json()> Query;
        std::function<nlohmann::json(std::string const&,std::string const&)> Shutdown;
    };
    inline winrt::Windows::Foundation::IAsyncAction ShowGuestLinuxLifecycle(
        winrt::Windows::UI::Xaml::FrameworkElement anchor,GuestLinuxLifecycleOperations operations)
    {
        namespace Xaml=winrt::Windows::UI::Xaml;namespace Controls=Xaml::Controls;
        if(!anchor||!anchor.IsLoaded()||!anchor.XamlRoot()||!operations.Query)co_return;
        struct State
        {
            Controls::ContentDialog Dialog;Controls::TextBox Observations;Controls::TextBlock Note,Result;
            GuestLinuxLifecycleOperations Operations;std::string Boot,Nonce;bool Closed=false,Busy=false,Available=false,Requested=false,Chinese=false;
            winrt::hstring Text(wchar_t const* en,wchar_t const* zh)const{return Chinese?zh:en;}
            void Buttons()
            {Dialog.IsPrimaryButtonEnabled(!Busy&&!Requested&&Available&&static_cast<bool>(Operations.Shutdown));Dialog.IsSecondaryButtonEnabled(!Busy);}
            void Fill(nlohmann::json const& value)
            {
                auto shutdown=value.value("GuestToolShutdown",nlohmann::json::object());Available=shutdown.value("Available",false);Boot=shutdown.value("BootId",std::string());
                if(Available)Boot=CanonicalNativeCheckpointId(Boot);
                Observations.Text(winrt::to_hstring(value.dump(2)));Buttons();
            }
        };
        auto state=std::make_shared<State>();state->Operations=std::move(operations);state->Chinese=PRIMARYLANGID(::GetUserDefaultUILanguage())==LANG_CHINESE;
        state->Dialog.XamlRoot(anchor.XamlRoot());state->Dialog.Title(winrt::box_value(state->Text(L"Linux guest lifecycle and GPU support",L"Linux 客体生命周期与 GPU 支持")));
        state->Dialog.PrimaryButtonText(state->Text(L"Request normal guest shutdown",L"请求客体正常关机"));state->Dialog.SecondaryButtonText(state->Text(L"Refresh observations",L"刷新观察结果"));state->Dialog.CloseButtonText(state->Text(L"Close",L"关闭"));
        state->Note.Text(state->Text(L"Use the connection's normal shutdown first. This fallback requires an explicitly enabled NanaBox guest service and a protected normal-shutdown helper. It does not force power off. A successful request or helper exit does not confirm the VM has stopped. GPU libraries, devices and tools are only observed; no vendor tool, loader, ioctl or workload runs.",
            L"请优先使用连接窗口的正常关机。此后备通道需要显式启用 NanaBox 客体服务权限，并具备受保护的正常关机程序，不会强制断电。请求成功或辅助程序退出不代表虚拟机已关闭。GPU 库、设备和工具仅做观察，不运行厂商工具、加载器、ioctl 或工作负载。"));state->Note.TextWrapping(Xaml::TextWrapping::Wrap);
        state->Observations.IsReadOnly(true);state->Observations.AcceptsReturn(true);state->Observations.TextWrapping(Xaml::TextWrapping::Wrap);state->Observations.MinWidth(540);state->Observations.MinHeight(220);state->Observations.MaxHeight(420);state->Result.TextWrapping(Xaml::TextWrapping::Wrap);
        Controls::StackPanel panel;panel.Spacing(10);panel.Children().Append(state->Note);panel.Children().Append(state->Observations);panel.Children().Append(state->Result);
        Controls::ScrollViewer scroll;scroll.MaxHeight(650);scroll.Content(panel);state->Dialog.Content(scroll);state->Buttons();std::weak_ptr<State> weak=state;
        state->Dialog.SecondaryButtonClick([weak](auto const&,Controls::ContentDialogButtonClickEventArgs args)->winrt::fire_and_forget
        {
            args.Cancel(true);auto state=weak.lock();if(!state||state->Closed||state->Busy)co_return;auto deferral=args.GetDeferral();auto ui=winrt::apartment_context();state->Busy=true;state->Buttons();winrt::hstring error;
            try{co_await winrt::resume_background();auto value=state->Operations.Query();co_await ui;if(!state->Closed)state->Fill(value);}
            catch(winrt::hresult_error const& failure){error=failure.message();}catch(std::exception const& failure){error=winrt::to_hstring(failure.what());}catch(...){error=winrt::hresult_error(winrt::to_hresult()).message();}
            co_await ui;if(!state->Closed){state->Busy=false;if(!error.empty())state->Result.Text(error);state->Buttons();}deferral.Complete();
        });
        state->Dialog.PrimaryButtonClick([weak](auto const&,Controls::ContentDialogButtonClickEventArgs args)->winrt::fire_and_forget
        {
            args.Cancel(true);auto state=weak.lock();if(!state||state->Closed||state->Busy||!state->Available||state->Requested||!state->Operations.Shutdown)co_return;
            auto deferral=args.GetDeferral();auto ui=winrt::apartment_context();state->Busy=true;state->Buttons();winrt::hstring error;
            try
            {
                if(state->Nonce.empty()){GUID id{};winrt::check_hresult(::CoCreateGuid(&id));wchar_t value[40]{};::StringFromGUID2(id,value,40);state->Nonce=CanonicalNativeCheckpointId(winrt::to_string(value));}
                auto boot=state->Boot,nonce=state->Nonce;co_await winrt::resume_background();auto result=state->Operations.Shutdown(boot,nonce);co_await ui;
                if(!state->Closed)
                {
                    state->Requested=true;state->Result.Text(state->Text(L"Normal shutdown was requested. Observe the runtime's stopped state before changing storage or starting it again.\n",L"已请求正常关机。在修改存储或再次启动前，请确认运行时已进入关闭状态。\n")+winrt::to_hstring(result.dump(2)));
                }
            }
            catch(winrt::hresult_error const& failure){error=failure.message();}catch(std::exception const& failure){error=winrt::to_hstring(failure.what());}catch(...){error=winrt::hresult_error(winrt::to_hresult()).message();}
            co_await ui;if(!state->Closed)
            {
                state->Busy=false;if(!error.empty())state->Result.Text(state->Text(L"The result is unconfirmed; the guest may already be shutting down. Refresh its runtime state. Retrying here reuses the same operation nonce; no forced shutdown is substituted.\n",L"结果尚未确认，客体可能已在关机。请刷新运行时状态。此处重试会复用同一操作标识，不会改用强制关机。\n")+error);state->Buttons();
            }
            deferral.Complete();
        });
        auto unloaded=anchor.Unloaded(winrt::auto_revoke,[weak](auto const&,auto const&){if(auto state=weak.lock()){state->Closed=true;state->Dialog.Hide();}});
        auto ui=winrt::apartment_context();co_await winrt::resume_background();auto initial=state->Operations.Query();co_await ui;
        if(state->Closed||!anchor.IsLoaded())co_return;state->Fill(initial);co_await state->Dialog.ShowAsync();state->Closed=true;
    }
}
