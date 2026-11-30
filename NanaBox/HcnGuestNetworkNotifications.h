// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Windows.h>
#include <computenetwork.h>
#include <winrt/base.h>
#include <atomic>
#include <deque>
#include <memory>
#include <mutex>
#include <vector>

namespace NanaBox
{
    struct HcnGuestNetworkNotification
    {
        winrt::guid RuntimeEpoch;
        DWORD Type=0;HRESULT Status=S_OK;std::wstring Data;
    };
    // The OS callback only copies into this bounded inbox. It never mutates
    // HCN/HCS, parses guest JSON, invokes an owner pointer or runs a user delegate.
    // The owning runtime drains it on its existing serial network/GNS queue.
    class HcnGuestNetworkNotifications
    {
        using Register=decltype(&::HcnRegisterGuestNetworkServiceCallback);
        using Unregister=decltype(&::HcnUnregisterGuestNetworkServiceCallback);
        struct Context
        {
            winrt::guid Epoch;winrt::handle Changed;std::mutex Mutex;bool Accepting=true,Lost=false;
            std::size_t Bytes=0;std::deque<HcnGuestNetworkNotification> Queue;
            explicit Context(winrt::guid const& epoch):Epoch(epoch),Changed(::CreateEventW(nullptr,TRUE,FALSE,nullptr)){winrt::check_bool(bool(Changed));}
        };
        struct Retained {HMODULE Module;HCN_CALLBACK Callback;std::shared_ptr<Context> State;};
        static std::atomic<bool>& FailedStop(){static std::atomic<bool> value{false};return value;}
        static void CALLBACK Notify(DWORD type,void* raw,HRESULT status,PCWSTR data)noexcept
        {
            auto state=static_cast<Context*>(raw);if(!state)return;
            try
            {
                std::lock_guard lock(state->Mutex);if(!state->Accepting)return;auto size=data?::wcsnlen_s(data,65537):0;
                if(size>65536||state->Queue.size()>=128||size>(1024*1024-state->Bytes)/sizeof(wchar_t))state->Lost=true;
                else
                {
                    HcnGuestNetworkNotification item{state->Epoch,type,status,data?std::wstring(data,size):std::wstring()};
                    state->Bytes+=size*sizeof(wchar_t);state->Queue.emplace_back(std::move(item));
                }
                ::SetEvent(state->Changed.get());
            }
            catch(...)
            {try{std::lock_guard lock(state->Mutex);state->Lost=true;::SetEvent(state->Changed.get());}catch(...){}}
        }
        HMODULE Module=nullptr;HCN_CALLBACK Callback=nullptr;Unregister Remove=nullptr;
        std::shared_ptr<Context> State;HRESULT LastStop=S_OK;
        std::unique_ptr<Retained> Retention;
    public:
        HcnGuestNetworkNotifications(HCN_GUESTNETWORKSERVICE service,winrt::guid const& epoch)
        {
            if(!service||epoch==winrt::guid{})throw winrt::hresult_invalid_argument();
            if(FailedStop().load())throw winrt::hresult_illegal_method_call(L"Restart this runtime owner after an unverified GNS callback shutdown.");
            Module=::LoadLibraryExW(L"computenetwork.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);winrt::check_pointer(Module);
            auto add=reinterpret_cast<Register>(::GetProcAddress(Module,"HcnRegisterGuestNetworkServiceCallback"));
            Remove=reinterpret_cast<Unregister>(::GetProcAddress(Module,"HcnUnregisterGuestNetworkServiceCallback"));
            if(!add||!Remove){::FreeLibrary(Module);Module=nullptr;throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND),L"This Windows build lacks dedicated GNS notification exports.");}
            try
            {
                State=std::make_shared<Context>(epoch);Retention=std::make_unique<Retained>(Retained{Module,nullptr,State});
                auto status=add(service,Notify,State.get(),&Callback);
                if(FAILED(status)){Stop();winrt::throw_hresult(status);}if(!Callback){Stop();throw winrt::hresult_error(E_UNEXPECTED);}
            }
            catch(...){if(Module)Stop();throw;}
        }
        ~HcnGuestNetworkNotifications(){Stop();}
        HcnGuestNetworkNotifications(HcnGuestNetworkNotifications const&)=delete;HcnGuestNetworkNotifications& operator=(HcnGuestNetworkNotifications const&)=delete;
        HANDLE Event()const noexcept{return State?State->Changed.get():nullptr;}
        std::vector<HcnGuestNetworkNotification> Drain(winrt::guid const& epoch,bool& resynchronize)
        {
            if(!State||epoch!=State->Epoch)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            std::lock_guard lock(State->Mutex);std::vector<HcnGuestNetworkNotification> result;
            result.reserve(State->Queue.size());while(!State->Queue.empty()){result.emplace_back(std::move(State->Queue.front()));State->Queue.pop_front();}
            resynchronize=State->Lost;State->Lost=false;State->Bytes=0;::ResetEvent(State->Changed.get());return result;
        }
        HRESULT Stop()noexcept
        {
            if(State){std::lock_guard lock(State->Mutex);State->Accepting=false;State->Queue.clear();State->Bytes=0;::SetEvent(State->Changed.get());}
            if(Callback)
            {
                LastStop=Remove(Callback);
                if(FAILED(LastStop))
                {
                    FailedStop().store(true);Retention->Module=Module;Retention->Callback=Callback;Retention->State=std::move(State);
                    // Preallocated before registration: retaining an OS-visible
                    // callback target cannot require allocation during failure.
                    // No owner pointer or user delegate survives here.
                    (void)Retention.release();Module=nullptr;Callback=nullptr;return LastStop;
                }
                Callback=nullptr;
            }
            Retention.reset();State.reset();if(Module){::FreeLibrary(Module);Module=nullptr;}return LastStop;
        }
        static bool RestartRequired()noexcept{return FailedStop().load();}
    };
}
