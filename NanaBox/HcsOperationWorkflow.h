// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include <Windows.h>
#include <computecore.h>
#include <Mile.Json.h>
#include <winrt/base.h>
#include <atomic>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <vector>
#include <cstdint>

namespace NanaBox::HcsWorkflows
{
    struct Document
    {
        PWSTR Value=nullptr;~Document(){::LocalFree(Value);}PWSTR* put(){return &Value;}
        nlohmann::json Parse(std::size_t limit=1024*1024)const
        {
            if(!Value)return nullptr;auto length=::wcsnlen_s(Value,limit+1);if(length>limit)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW));
            return nlohmann::json::parse(winrt::to_string(std::wstring_view(Value,length)));
        }
        Document()=default;Document(Document const&)=delete;Document& operator=(Document const&)=delete;
    };
    class Operation
    {
        struct Api
        {
            HMODULE Module=nullptr;
            decltype(&::HcsCreateOperation) Create=nullptr;
            decltype(&::HcsCreateOperationWithNotifications) CreateNotifications=nullptr;
            decltype(&::HcsCloseOperation) Close=nullptr;
            decltype(&::HcsGetOperationId) Id=nullptr;
            decltype(&::HcsGetOperationType) Type=nullptr;
            decltype(&::HcsGetOperationContext) Context=nullptr;
            decltype(&::HcsSetOperationContext) SetContext=nullptr;
            decltype(&::HcsGetComputeSystemFromOperation) System=nullptr;
            decltype(&::HcsGetProcessFromOperation) Process=nullptr;
            decltype(&::HcsGetOperationResult) Result=nullptr;
            decltype(&::HcsGetOperationResultAndProcessInfo) ProcessResult=nullptr;
            decltype(&::HcsWaitForOperationResult) Wait=nullptr;
            decltype(&::HcsWaitForOperationResultAndProcessInfo) WaitProcess=nullptr;
            decltype(&::HcsAddResourceToOperation) AddResource=nullptr;
            template<class T>T Import(char const* name,bool required=true)
            {
                auto address=::GetProcAddress(Module,name);if(!address&&required)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND));return reinterpret_cast<T>(address);
            }
            Api()
            {
                Module=::LoadLibraryExW(L"computecore.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);winrt::check_pointer(Module);
                try
                {
                    Create=Import<decltype(Create)>("HcsCreateOperation");CreateNotifications=Import<decltype(CreateNotifications)>("HcsCreateOperationWithNotifications",false);
                    Close=Import<decltype(Close)>("HcsCloseOperation");Id=Import<decltype(Id)>("HcsGetOperationId");Type=Import<decltype(Type)>("HcsGetOperationType");
                    Context=Import<decltype(Context)>("HcsGetOperationContext");SetContext=Import<decltype(SetContext)>("HcsSetOperationContext");
                    System=Import<decltype(System)>("HcsGetComputeSystemFromOperation");Process=Import<decltype(Process)>("HcsGetProcessFromOperation");
                    Result=Import<decltype(Result)>("HcsGetOperationResult");ProcessResult=Import<decltype(ProcessResult)>("HcsGetOperationResultAndProcessInfo");
                    Wait=Import<decltype(Wait)>("HcsWaitForOperationResult");WaitProcess=Import<decltype(WaitProcess)>("HcsWaitForOperationResultAndProcessInfo");
                    AddResource=Import<decltype(AddResource)>("HcsAddResourceToOperation",false);
                }
                catch(...){::FreeLibrary(Module);Module=nullptr;throw;}
            }
            // One process-scoped lease backs the callback dispatcher. Closing
            // a tracking object never unloads code under a late OS callback.
        };
        struct Event{HCS_EVENT_TYPE Type;std::wstring Data;};
        struct State
        {
            std::mutex Gate;std::deque<Event> Events;std::size_t Bytes=0;bool Lost=false;
        };
        struct Dispatcher
        {
            std::mutex Gate;std::map<std::uintptr_t,std::weak_ptr<State>> States;std::uintptr_t Next=1;
        };
        static Dispatcher& Dispatch(){static auto value=new Dispatcher;return *value;}
        static Api& Functions(){static auto value=new Api;return *value;}
        static void CALLBACK Notify(HCS_EVENT* event,void* context)noexcept
        {
            if(!event)return;auto token=reinterpret_cast<std::uintptr_t>(context);std::shared_ptr<State> state;
            try
            {
                {auto& table=Dispatch();std::lock_guard lock(table.Gate);auto found=table.States.find(token);if(found==table.States.end())return;state=found->second.lock();}
                if(!state)return;std::lock_guard lock(state->Gate);auto length=event->EventData?::wcsnlen_s(event->EventData,4097):0;
                if(length>4096||state->Events.size()>=64||length>(128*1024-state->Bytes)/sizeof(wchar_t)){state->Lost=true;return;}
                state->Bytes+=length*sizeof(wchar_t);state->Events.push_back({event->Type,event->EventData?std::wstring(event->EventData,length):std::wstring()});
            }
            catch(...){if(state)try{std::lock_guard lock(state->Gate);state->Lost=true;}catch(...){}}
        }
        HCS_OPERATION Handle=nullptr;std::shared_ptr<State> Events=std::make_shared<State>();std::uintptr_t Token=0;
        std::vector<std::shared_ptr<void>> Resources;bool Notifications=false,Submitted=false;
        void Remove()noexcept
        {if(Token){auto& table=Dispatch();std::lock_guard lock(table.Gate);table.States.erase(Token);Token=0;}}
    public:
        explicit Operation(bool progress=false)
        {
            Resources.reserve(64);
            auto& api=Functions();
            if(progress&&!api.CreateNotifications)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND),L"This host does not export HCS operation progress notifications.");
            {
                auto& table=Dispatch();std::lock_guard lock(table.Gate);if(table.Next==UINTPTR_MAX)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TOO_MANY_SESS));
                Token=table.Next++;table.States.emplace(Token,Events);
            }
            try
            {
                if(api.CreateNotifications)
                {Handle=api.CreateNotifications(progress?HcsOperationOptionProgressUpdate:HcsOperationOptionNone,reinterpret_cast<void*>(Token),Notify);Notifications=true;}
                else
                {Handle=api.Create(nullptr,nullptr);if(Handle)winrt::check_hresult(api.SetContext(Handle,reinterpret_cast<void*>(Token)));}
                winrt::check_pointer(Handle);
                if(api.Context(Handle)!=reinterpret_cast<void*>(Token))throw winrt::hresult_error(E_UNEXPECTED);
            }
            catch(...){Remove();if(Handle)api.Close(Handle);Handle=nullptr;throw;}
        }
        ~Operation(){Remove();if(Handle)Functions().Close(Handle);}
        Operation(Operation const&)=delete;Operation& operator=(Operation const&)=delete;
        HCS_OPERATION get()const noexcept{return Handle;}
        void MarkSubmitted()noexcept{Submitted=true;}
        void KeepResource(HCS_RESOURCE_TYPE type,std::wstring const& uri,HANDLE handle,std::shared_ptr<void> lifetime)
        {
            if(Submitted||!lifetime||!handle||handle==INVALID_HANDLE_VALUE||uri.empty()||uri.size()>4096||uri.find(L'\0')!=uri.npos||Resources.size()>=64||
                (type!=HcsResourceTypeFile&&type!=HcsResourceTypeJob&&type!=HcsResourceTypeComObject&&type!=HcsResourceTypeSocket))throw winrt::hresult_invalid_argument();
            auto& api=Functions();if(!api.AddResource)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND));
            winrt::check_hresult(api.AddResource(Handle,type,uri.c_str(),handle));Resources.emplace_back(std::move(lifetime));
        }
        HRESULT Result(Document& document){return Functions().Result(Handle,document.put());}
        HRESULT Wait(DWORD milliseconds,Document& document)
        {if(milliseconds>30000)throw winrt::hresult_invalid_argument();return Functions().Wait(Handle,milliseconds,document.put());}
        HRESULT ProcessResult(HCS_PROCESS_INFORMATION& information,Document& document){return Functions().ProcessResult(Handle,&information,document.put());}
        HRESULT WaitProcess(DWORD milliseconds,HCS_PROCESS_INFORMATION& information,Document& document)
        {if(milliseconds>30000)throw winrt::hresult_invalid_argument();return Functions().WaitProcess(Handle,milliseconds,&information,document.put());}
        nlohmann::json Inspect()
        {
            auto& api=Functions();auto id=api.Id(Handle);auto type=api.Type(Handle);
            nlohmann::json result={{"Submitted",Submitted},{"OperationType",static_cast<unsigned>(type)},
                {"NativeIdAvailable",id!=HCS_INVALID_OPERATION_ID},{"NativeId",id==HCS_INVALID_OPERATION_ID?nlohmann::json(nullptr):nlohmann::json(id)},
                {"ContextVerified",api.Context(Handle)==reinterpret_cast<void*>(Token)},{"HasSystem",api.System(Handle)!=nullptr},
                {"HasProcess",api.Process(Handle)!=nullptr},{"Notifications",Notifications},{"Resources",Resources.size()},{"CancellationImplemented",false}};
            std::lock_guard lock(Events->Gate);result["EventsLost"]=Events->Lost;result["NotificationCount"]=Events->Events.size();
            // Native event documents can contain command output. The management
            // inventory publishes bounded operation metadata only.
            Events->Events.clear();Events->Bytes=0;Events->Lost=false;return result;
        }
    };
}
