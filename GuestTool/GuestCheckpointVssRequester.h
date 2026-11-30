// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifdef _WIN32
#include "GuestCheckpointVssCommon.h"
#include <vswriter.h>
#include <vsbackup.h>
#include <nlohmann/json.hpp>
#include <wrl/client.h>
#include <atomic>
#include <thread>
#include <mutex>
#include <vector>
#pragma comment(lib,"vssapi.lib")

namespace NanaBox::GuestCheckpoint::Vss
{
    class Requester
    {
        struct Operation
        {
            Handle Gate,Prepared,Done,Cancel;
            std::shared_ptr<Rendezvous> Events;
            std::mutex Lock;
            std::atomic<HRESULT> Result{E_PENDING};
            std::atomic<unsigned> Volumes{0};
            std::thread Worker;
            std::string Epoch,Nonce,Token;
            Operation()
            {
                Prepared.Value=::CreateEventW(nullptr,TRUE,FALSE,nullptr);Done.Value=::CreateEventW(nullptr,TRUE,FALSE,nullptr);
                Cancel.Value=::CreateEventW(nullptr,TRUE,FALSE,nullptr);
                Win32(Prepared.Value&&Done.Value&&Cancel.Value);
            }
            ~Operation()
            {
                ::SetEvent(Cancel.Value);
                {std::lock_guard lock(Lock);if(Events)::SetEvent(Events->Thaw.Value);}
                if(Worker.joinable())Worker.join();
            }
        };
        std::shared_ptr<Operation> Active;
        static void Wait(IVssAsync* operation,Operation const& state)
        {
            auto deadline=::GetTickCount64()+60000;
            for(;;)
            {
                HRESULT result=E_PENDING;Check(operation->QueryStatus(&result,nullptr));
                if(result==VSS_S_ASYNC_FINISHED||result==S_OK)return;
                if(result!=VSS_S_ASYNC_PENDING){Check(result);throw std::runtime_error("Unexpected VSS asynchronous state");}
                if(::WaitForSingleObject(state.Cancel.Value,0)==WAIT_OBJECT_0||::GetTickCount64()>=deadline)
                {operation->Cancel();throw std::runtime_error("VSS operation exceeded its preparation budget");}
                ::WaitForSingleObject(state.Cancel.Value,10);
            }
        }
        static std::vector<std::wstring> Volumes()
        {
            wchar_t name[1024]{};HANDLE raw=::FindFirstVolumeW(name,1024);if(raw==INVALID_HANDLE_VALUE)throw std::runtime_error("Cannot enumerate guest VSS volumes");
            struct Enumeration {HANDLE Value;~Enumeration(){::FindVolumeClose(Value);}} enumeration{raw};
            std::vector<std::wstring> result;
            do
            {
                if(::GetDriveTypeW(name)!=DRIVE_FIXED)continue;wchar_t fs[32]{};
                if(!::GetVolumeInformationW(name,nullptr,0,nullptr,nullptr,nullptr,fs,32))throw std::runtime_error("Cannot inspect a fixed guest volume");
                if(_wcsicmp(fs,L"NTFS")&&_wcsicmp(fs,L"ReFS"))throw std::runtime_error("A fixed guest volume has no supported VSS filesystem");
                result.emplace_back(name);if(result.size()>128)throw std::runtime_error("Too many guest VSS volumes");
            }while(::FindNextVolumeW(raw,name,1024));
            if(::GetLastError()!=ERROR_NO_MORE_FILES)throw std::runtime_error("The guest VSS volume inventory was incomplete");
            if(result.empty())throw std::runtime_error("There are no supported guest VSS volumes");return result;
        }
        static void Run(Operation* state)noexcept
        {
            Microsoft::WRL::ComPtr<IVssBackupComponents> backup;GUID set{};bool com=false;
            try
            {
                RequireSystem();Check(::CoInitializeEx(nullptr,COINIT_MULTITHREADED));com=true;
                auto security=::CoInitializeSecurity(nullptr,-1,nullptr,nullptr,RPC_C_AUTHN_LEVEL_PKT_PRIVACY,RPC_C_IMP_LEVEL_IDENTIFY,nullptr,EOAC_DISABLE_AAA,nullptr);
                if(security!=RPC_E_TOO_LATE)Check(security);
                Security access;state->Gate.Value=::CreateEventW(&access.Attributes,TRUE,TRUE,RequestGate);auto code=::GetLastError();Win32(state->Gate.Value!=nullptr);
                if(code==ERROR_ALREADY_EXISTS)throw std::runtime_error("Another guest VSS requester is active");TrustedObject(state->Gate.Value);
                auto volumes=Volumes();Check(::CreateVssBackupComponents(&backup));Check(backup->InitializeForBackup());
                Check(backup->SetContext(VSS_CTX_BACKUP));Check(backup->SetBackupState(FALSE,FALSE,VSS_BT_FULL,FALSE));
                Microsoft::WRL::ComPtr<IVssAsync> preparation;Check(backup->GatherWriterMetadata(&preparation));Wait(preparation.Get(),*state);preparation.Reset();
                Check(backup->StartSnapshotSet(&set));
                for(auto const& volume:volumes){GUID snapshot{};Check(backup->AddToSnapshotSet(const_cast<wchar_t*>(volume.c_str()),ProviderId,&snapshot));}
                Check(backup->PrepareForBackup(&preparation));Wait(preparation.Get(),*state);preparation.Reset();
                {
                    auto events=std::make_shared<Rendezvous>(set,true);std::lock_guard lock(state->Lock);state->Events=std::move(events);
                    state->Volumes=static_cast<unsigned>(volumes.size());
                }
                ::SetEvent(state->Prepared.Value);
                Microsoft::WRL::ComPtr<IVssAsync> snapshot;Check(backup->DoSnapshotSet(&snapshot));Wait(snapshot.Get(),*state);
                Microsoft::WRL::ComPtr<IVssAsync> completion;Check(backup->BackupComplete(&completion));Wait(completion.Get(),*state);
                state->Result=S_OK;
            }
            catch(...){state->Result=E_FAIL;if(backup)backup->AbortBackup();}
            if(backup)
            {
                if(!::IsEqualGUID(set,GUID{})){LONG deleted=0;GUID retained{};backup->DeleteSnapshots(set,VSS_OBJECT_SNAPSHOT_SET,TRUE,&deleted,&retained);}
                backup->FreeWriterMetadata();backup.Reset();
            }
            if(state->Gate.Value)::ResetEvent(state->Gate.Value);
            if(com)::CoUninitialize();::SetEvent(state->Prepared.Value);::SetEvent(state->Done.Value);
        }
        std::shared_ptr<Rendezvous> Events()const
        {if(!Active)throw std::runtime_error("There is no active guest VSS lease");std::lock_guard lock(Active->Lock);return Active->Events;}
    public:
        ~Requester(){Active.reset();}
        static bool Installed()
        {
            Handle token;if(!::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY,&token.Value))return false;
            try{RequireSystem();}catch(...){return false;}
            auto path=std::wstring(L"SYSTEM\\CurrentControlSet\\Services\\")+ServiceName;HKEY key=nullptr;
            auto result=::RegOpenKeyExW(HKEY_LOCAL_MACHINE,path.c_str(),0,KEY_QUERY_VALUE|KEY_WOW64_64KEY,&key);
            if(result)return false;::RegCloseKey(key);return true;
        }
        bool Present()const noexcept{return static_cast<bool>(Active);}
        nlohmann::json Freeze(std::string epoch,std::string nonce,std::string token)
        {
            if(Active)throw std::runtime_error("A VSS lease is already active");RequireSystem();
            Active=std::make_shared<Operation>();Active->Epoch=std::move(epoch);Active->Nonce=std::move(nonce);Active->Token=std::move(token);
            Active->Worker=std::thread([state=Active.get()](){Run(state);});
            if(::WaitForSingleObject(Active->Prepared.Value,65000)!=WAIT_OBJECT_0){::SetEvent(Active->Cancel.Value);throw std::runtime_error("VSS preparation timed out; cancellation is pending");}
            auto events=Events();if(!events)throw std::runtime_error("VSS preparation failed");
            HANDLE wait[]{events->Frozen.Value,Active->Done.Value};
            if(::WaitForMultipleObjects(2,wait,FALSE,10000)!=WAIT_OBJECT_0)throw std::runtime_error("VSS did not confirm the guest flush-and-hold window");
            auto status=Status();if(!status.at("Frozen").get<bool>())throw std::runtime_error("VSS freeze expired before confirmation");return status;
        }
        nlohmann::json Status()const
        {
            auto events=Events();if(!events)throw std::runtime_error("VSS rendezvous is not prepared");
            auto started=static_cast<ULONGLONG>(::InterlockedCompareExchange64(&events->State->StartedTick,0,0));
            auto elapsed=::GetTickCount64()-started;bool frozen=started&&elapsed<FreezeBudget&&
                ::WaitForSingleObject(events->Frozen.Value,0)==WAIT_OBJECT_0&&::WaitForSingleObject(events->TimedOut.Value,0)!=WAIT_OBJECT_0&&
                ::WaitForSingleObject(Active->Done.Value,0)!=WAIT_OBJECT_0;
            return {{"Frozen",frozen},{"Kind","WindowsVssFreeze"},{"ApplicationConsistent",true},{"Volumes",Active->Volumes.load()},
                {"RuntimeEpoch",Active->Epoch},{"OperationNonce",Active->Nonce},{"Token",Active->Token},
                {"LeaseMilliseconds",frozen?FreezeBudget-elapsed:0}};
        }
        nlohmann::json Thaw(std::string const& token,std::string const& epoch,std::string const& nonce)
        {
            if(!Active||Active->Token!=token||Active->Epoch!=epoch||Active->Nonce!=nonce)throw std::runtime_error("VSS lease identity mismatch");
            auto events=Events();if(!events)throw std::runtime_error("VSS preparation is incomplete");Win32(::SetEvent(events->Thaw.Value));
            if(::WaitForSingleObject(Active->Done.Value,15000)!=WAIT_OBJECT_0)throw std::runtime_error("VSS completion has not confirmed thaw");
            bool expired=::WaitForSingleObject(events->TimedOut.Value,0)==WAIT_OBJECT_0;auto result=Active->Result.load();Active.reset();
            if(FAILED(result)&&!expired)throw std::runtime_error("VSS backup completion failed");
            return {{"Thawed",true},{"Expired",expired}};
        }
    };
}
#endif
