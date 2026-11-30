// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsProcessRequest.h"
#include <Windows.h>
#include <winrt/base.h>
#include <atomic>
#include <deque>
#include <exception>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <chrono>

namespace NanaBox
{
    // In-process owner-thread work queue. Window messages carry no pointers,
    // paths or operations; they only wake work already enqueued by callbacks.
    // Closing the owner completes pending promises without borrowing its window
    // or runtime object across background tasks.
    class HcsProcessOwnerQueue
    {
        struct Work {nlohmann::json Request;std::promise<nlohmann::json> Result;ULONGLONG Deadline=0;};
        HWND Window=nullptr;DWORD Thread=0;bool Closed=false;
        std::mutex Gate;std::deque<std::shared_ptr<Work>> Pending;
    public:
        static constexpr UINT Message=WM_APP+0x48;
        std::atomic<bool> DialogOpen{false};
        explicit HcsProcessOwnerQueue(HWND window):Window(window),Thread(::GetWindowThreadProcessId(window,nullptr)){}
        ~HcsProcessOwnerQueue(){Close();}
        void Close()noexcept
        {
            std::deque<std::shared_ptr<Work>> pending;
            {std::lock_guard lock(Gate);Closed=true;Window=nullptr;pending.swap(Pending);}
            for(auto const& item:pending)try{item->Result.set_exception(std::make_exception_ptr(
                winrt::hresult_error(RO_E_CLOSED,L"The VM connection window closed.")));}catch(...){}
        }
        nlohmann::json Execute(nlohmann::json request)
        {
            auto parsed=HcsWorkflows::ParseProcessRequest(request);
            if(::GetCurrentThreadId()==Thread)throw winrt::hresult_illegal_method_call(L"Process work must be awaited off the window owner thread.");
            auto item=std::make_shared<Work>();item->Request=std::move(request);auto result=item->Result.get_future();bool posted=false;
            item->Deadline=::GetTickCount64()+30000;
            {
                std::lock_guard lock(Gate);if(Closed)throw winrt::hresult_error(RO_E_CLOSED);
                if(Pending.size()>=64)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));Pending.push_back(item);posted=::PostMessageW(Window,Message,0,0)!=FALSE;
            }
            if(!posted)Close();
            if(item->Deadline&&result.wait_for(std::chrono::milliseconds(30000))!=std::future_status::ready)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT),L"The process owner did not return this read page within its budget.");
            return result.get();
        }
        void Drain(std::function<nlohmann::json(nlohmann::json const&)> const& execute)
        {
            if(::GetCurrentThreadId()!=Thread)throw winrt::hresult_wrong_thread();
            for(;;)
            {
                std::shared_ptr<Work> item;
                {std::lock_guard lock(Gate);if(Closed||Pending.empty())return;item=std::move(Pending.front());Pending.pop_front();}
                try
                {
                    if(item->Deadline&&::GetTickCount64()>=item->Deadline)
                        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT),L"The queued process request expired.");
                    item->Result.set_value(execute(item->Request));
                }
                catch(...){item->Result.set_exception(std::current_exception());}
            }
        }
    };
}
