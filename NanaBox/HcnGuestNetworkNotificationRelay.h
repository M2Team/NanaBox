// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcnGuestNetworkNotifications.h"
#include <functional>
#include <thread>

namespace NanaBox
{
    // Bridges a dedicated OS GNS inbox into the owner's serial worker without
    // invoking that owner from the native callback. Wake only marks work ready.
    class HcnGuestNetworkNotificationRelay
    {
        winrt::handle StopEvent,Consumed;
        std::unique_ptr<HcnGuestNetworkNotifications> Inbox;
        std::thread Thread;
        std::function<void()> Wake;
        void Run()noexcept
        {
            HANDLE ready[]={StopEvent.get(),Inbox->Event()},consumed[]={StopEvent.get(),Consumed.get()};
            for(;;)
            {
                if(::WaitForMultipleObjects(2,ready,FALSE,INFINITE)!=WAIT_OBJECT_0+1)return;
                try{Wake();}catch(...){}
                // Do not spin on a manual-reset inbox event while the runtime
                // is paused/busy. One wake stays outstanding until its worker
                // drains the inbox; new events coalesce in the bounded queue.
                if(::WaitForMultipleObjects(2,consumed,FALSE,INFINITE)!=WAIT_OBJECT_0+1)return;
            }
        }
    public:
        HcnGuestNetworkNotificationRelay(HCN_GUESTNETWORKSERVICE service,winrt::guid const& epoch,std::function<void()> wake)
            :StopEvent(::CreateEventW(nullptr,TRUE,FALSE,nullptr)),Consumed(::CreateEventW(nullptr,FALSE,FALSE,nullptr)),Wake(std::move(wake))
        {
            winrt::check_bool(bool(StopEvent));winrt::check_bool(bool(Consumed));if(!Wake)throw winrt::hresult_invalid_argument();
            Inbox=std::make_unique<HcnGuestNetworkNotifications>(service,epoch);Thread=std::thread([this](){Run();});
        }
        ~HcnGuestNetworkNotificationRelay(){Stop();}
        HcnGuestNetworkNotificationRelay(HcnGuestNetworkNotificationRelay const&)=delete;
        HcnGuestNetworkNotificationRelay& operator=(HcnGuestNetworkNotificationRelay const&)=delete;
        std::vector<HcnGuestNetworkNotification> Drain(winrt::guid const& epoch,bool& resynchronize)
        {
            if(!Inbox)throw winrt::hresult_illegal_method_call();auto result=Inbox->Drain(epoch,resynchronize);::SetEvent(Consumed.get());return result;
        }
        HRESULT Stop()noexcept
        {
            ::SetEvent(StopEvent.get());if(Thread.joinable())Thread.join();Wake={};
            if(!Inbox)return S_OK;auto result=Inbox->Stop();Inbox.reset();return result;
        }
    };
}
