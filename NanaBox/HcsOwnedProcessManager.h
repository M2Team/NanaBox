// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsProcessRequest.h"
#include "HcsProcessStreams.h"
#include "HcsNamespaceApi.h"

namespace NanaBox::HcsWorkflows
{
    // Owned by the runtime worker, not a settings window. All methods execute
    // on that worker's serialized command queue; stream threads own no runtime.
    class OwnedProcessManager
    {
        struct Api
        {
            HMODULE Module=nullptr;
            decltype(&::HcsOpenComputeSystem) OpenSystem=nullptr;decltype(&::HcsCloseComputeSystem) CloseSystem=nullptr;
            decltype(&::HcsGetComputeSystemProperties) SystemProperties=nullptr;
            decltype(&::HcsCreateProcess) Create=nullptr;decltype(&::HcsCloseProcess) Close=nullptr;
            decltype(&::HcsOpenProcess) Open=nullptr;decltype(&::HcsGetProcessProperties) Properties=nullptr;
            decltype(&::HcsSignalProcess) Signal=nullptr;decltype(&::HcsTerminateProcess) Terminate=nullptr;
            decltype(&::HcsModifyProcess) Modify=nullptr;decltype(&::HcsWaitForProcessExit) WaitExit=nullptr;
            template<class T>T Import(char const* name)
            {auto address=::GetProcAddress(Module,name);if(!address)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND));return reinterpret_cast<T>(address);}
            Api()
            {
                Module=::LoadLibraryExW(L"computecore.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);winrt::check_pointer(Module);
                try
                {
                    OpenSystem=Import<decltype(OpenSystem)>("HcsOpenComputeSystem");CloseSystem=Import<decltype(CloseSystem)>("HcsCloseComputeSystem");
                    SystemProperties=Import<decltype(SystemProperties)>("HcsGetComputeSystemProperties");Create=Import<decltype(Create)>("HcsCreateProcess");
                    Close=Import<decltype(Close)>("HcsCloseProcess");Open=Import<decltype(Open)>("HcsOpenProcess");Properties=Import<decltype(Properties)>("HcsGetProcessProperties");
                    Signal=Import<decltype(Signal)>("HcsSignalProcess");Terminate=Import<decltype(Terminate)>("HcsTerminateProcess");
                    Modify=Import<decltype(Modify)>("HcsModifyProcess");WaitExit=Import<decltype(WaitExit)>("HcsWaitForProcessExit");
                }
                catch(...){::FreeLibrary(Module);Module=nullptr;throw;}
            }
            ~Api(){if(Module)::FreeLibrary(Module);}
        } Functions;
        struct Session
        {
            Api* Functions=nullptr;HCS_PROCESS Handle=nullptr;DWORD Pid=0;
            std::string Id,RequestId; nlohmann::json Launch,Exit=nullptr;
            std::unique_ptr<Operation> Creation,Control;ProcessStreams Streams;
            HRESULT CreationStatus=E_PENDING,ControlStatus=S_OK;bool Ready=false,Released=false,Exited=false;
            ~Session(){Streams.Stop();Control.reset();Creation.reset();if(Handle)Functions->Close(Handle);}
        };
        HCS_SYSTEM System=nullptr;std::string Runtime;bool Linux=false;
        std::map<std::string,std::unique_ptr<Session>> Sessions;std::map<std::string,std::string> Requests;
        static std::string NewId()
        {GUID value{};winrt::check_hresult(::CoCreateGuid(&value));wchar_t text[40]{};::StringFromGUID2(value,text,40);return CanonicalNativeCheckpointId(winrt::to_string(text));}
        nlohmann::json QuerySystem(PCWSTR query)
        {
            Operation operation;winrt::check_hresult(Functions.SystemProperties(System,operation.get(),query));operation.MarkSubmitted();Document document;
            winrt::check_hresult(operation.Wait(5000,document));return document.Parse();
        }
        nlohmann::json CheckEpoch()
        {
            auto properties=QuerySystem(L"{}");
            if(!properties.is_object()||CanonicalNativeCheckpointId(properties.at("RuntimeId").get<std::string>())!=Runtime||
                properties.value("Stopped",false))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"This runtime has stopped or changed. Refresh the connection.");
            return properties;
        }
        static void CloseInformation(HCS_PROCESS_INFORMATION& information)noexcept
        {for(auto handle:{information.StdInput,information.StdOutput,information.StdError})if(handle&&handle!=INVALID_HANDLE_VALUE)::CloseHandle(handle);information={};}
        void Poll(Session& session)
        {
            if(session.Creation&&!session.Ready)
            {
                Document document;HCS_PROCESS_INFORMATION information{};
                auto status=session.Creation->WaitProcess(0,information,document);
                if(status==HRESULT_FROM_WIN32(ERROR_TIMEOUT)||status==static_cast<HRESULT>(0x80370117)||status==static_cast<HRESULT>(0x80370118))return;
                session.CreationStatus=status;
                if(SUCCEEDED(status))
                {
                    session.Pid=information.ProcessId;
                    try{session.Streams.Adopt(information);session.Ready=true;}catch(...){CloseInformation(information);session.Creation.reset();throw;}
                }
                CloseInformation(information);session.Creation.reset();
            }
            if(session.Control)
            {
                Document document;auto status=session.Control->Wait(0,document);
                if(status!=HRESULT_FROM_WIN32(ERROR_TIMEOUT)&&status!=static_cast<HRESULT>(0x80370117)&&status!=static_cast<HRESULT>(0x80370118))
                {session.ControlStatus=status;session.Control.reset();}
            }
            if(session.Ready&&!session.Exited)
            {
                Document document;auto status=Functions.WaitExit(session.Handle,0,document.put());
                if(SUCCEEDED(status)){session.Exited=true;session.Exit=document.Parse();}
            }
        }
        nlohmann::json Summary(Session& session)
        {
            Poll(session);return {{"SessionId",session.Id},{"RequestId",session.RequestId},{"ProcessId",session.Ready?nlohmann::json(session.Pid):nlohmann::json(nullptr)},
                {"Ready",session.Ready},{"Starting",session.Creation!=nullptr},{"CreationStatus",static_cast<std::int32_t>(session.CreationStatus)},
                {"ControlPending",session.Control!=nullptr},{"ControlStatus",static_cast<std::int32_t>(session.ControlStatus)},
                {"Released",session.Released},{"Exited",session.Exited},{"Exit",session.Exit},
                {"CreationOperation",session.Creation?session.Creation->Inspect():nlohmann::json(nullptr)},
                {"ControlOperation",session.Control?session.Control->Inspect():nlohmann::json(nullptr)}};
        }
        nlohmann::json ProcessInventory()
        {
            auto properties=QuerySystem(L"{\"PropertyTypes\":[\"ProcessList\"]}");auto list=properties.value("ProcessList",nlohmann::json::array());
            if(!list.is_array()||list.size()>4096)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW));
            for(auto& item:list)
            {
                auto pid=static_cast<DWORD>(Number(item.at("ProcessId"),UINT32_MAX));auto name=item.value("ImageName",std::string());
                auto stamp=item.value("CreateTimestamp",std::string());Text(stamp,128);
                bool truncated=name.size()>512;if(truncated)name.resize(512);
                // Truncate only at a UTF-8 codepoint boundary.
                if(truncated)while(!name.empty()&&(static_cast<unsigned char>(name.back())&0xC0)==0x80)name.pop_back();
                if(truncated&&!name.empty()&&(static_cast<unsigned char>(name.back())&0x80))name.pop_back();
                nlohmann::json bounded={{"ProcessId",pid},{"ImageName",name},{"ImageNameTruncated",truncated}};
                if(!stamp.empty())bounded["CreateTimestamp"]=stamp;
                for(auto key:{"UserTime100ns","KernelTime100ns","MemoryCommitBytes","MemoryWorkingSetPrivateBytes","MemoryWorkingSetSharedBytes"})
                    if(item.contains(key))bounded[key]=Number(item.at(key),UINT64_MAX);
                item=std::move(bounded);
            }
            CheckEpoch();return list;
        }
        nlohmann::json InspectExisting(ProcessRequest const& request)
        {
            auto find=[&](nlohmann::json const& list)
            {
                nlohmann::json result=nullptr;for(auto const& item:list)
                    if(item.value("ProcessId",DWORD(0))==request.ProcessId&&item.value("CreateTimestamp",std::string())==request.CreateTimestamp)
                    {if(!result.is_null())throw winrt::hresult_error(E_UNEXPECTED);result=item;}
                if(result.is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));return result;
            };
            auto before=find(ProcessInventory());HCS_PROCESS process=nullptr;
            winrt::check_hresult(Functions.Open(System,request.ProcessId,GENERIC_READ,&process));
            struct Cleanup{Api& Functions;HCS_PROCESS Handle;~Cleanup(){Functions.Close(Handle);}}cleanup{Functions,process};
            Operation operation;winrt::check_hresult(Functions.Properties(process,operation.get(),L"{}"));operation.MarkSubmitted();Document document;
            winrt::check_hresult(operation.Wait(5000,document));auto after=find(ProcessInventory());
            if(before.at("CreateTimestamp")!=after.at("CreateTimestamp"))throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            return {{"ReadOnly",true},{"Inventory",after},{"Properties",document.Parse()},{"MutationAuthorized",false}};
        }
    public:
        OwnedProcessManager(std::string const& ownedSystemName,std::string const& expectedRuntime,std::string const& namespaceId={}):Runtime(CanonicalNativeCheckpointId(expectedRuntime))
        {
            Text(ownedSystemName,1024,false);winrt::check_hresult(HcsNamespaceApi::Instance().Open(namespaceId,ownedSystemName,&System));
            try
            {
                auto properties=CheckEpoch();auto os=properties.at("RuntimeOsType").get<std::string>();
                if(os!="Linux"&&os!="Windows")throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));Linux=os=="Linux";
            }
            catch(...){Functions.CloseSystem(System);System=nullptr;throw;}
        }
        ~OwnedProcessManager(){Sessions.clear();if(System)Functions.CloseSystem(System);}
        OwnedProcessManager(OwnedProcessManager const&)=delete;OwnedProcessManager& operator=(OwnedProcessManager const&)=delete;
        nlohmann::json Execute(ProcessRequest const& request)
        {
            if(request.RuntimeId!=Runtime)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));CheckEpoch();
            nlohmann::json result={{"Version",1},{"Success",true},{"RuntimeId",Runtime},{"RuntimeOsType",Linux?"Linux":"Windows"}};
            if(request.Action==ProcessAction::List)
            {
                auto inventory=ProcessInventory();result["Processes"]=nlohmann::json::array();
                auto end=(std::min)(inventory.size(),static_cast<std::size_t>(request.Offset)+32);
                for(std::size_t index=request.Offset;index<end;++index)result["Processes"].push_back(inventory[index]);
                result["Offset"]=request.Offset;result["NextOffset"]=end;result["Complete"]=end==inventory.size();result["Sessions"]=nlohmann::json::array();
                for(auto& [id,session]:Sessions)
                {
                    Poll(*session);result["Sessions"].push_back({{"SessionId",id},{"ProcessId",session->Ready?nlohmann::json(session->Pid):nlohmann::json(nullptr)},
                        {"Ready",session->Ready},{"Starting",session->Creation!=nullptr},{"CreationStatus",static_cast<std::int32_t>(session->CreationStatus)},
                        {"Released",session->Released},{"Exited",session->Exited},{"ControlPending",session->Control!=nullptr}});
                }
                return result;
            }
            if(request.Action==ProcessAction::InspectExisting){result["Observation"]=InspectExisting(request);return result;}
            if(request.Action==ProcessAction::Launch)
            {
                auto existing=Requests.find(request.RequestId);
                if(existing!=Requests.end())
                {
                    auto& session=*Sessions.at(existing->second);if(session.Launch!=request.Launch.Describe())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
                    result["Session"]=Summary(session);return result;
                }
                if(Sessions.size()>=64)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TOO_MANY_SESS));
                auto native=request.Launch.Native(Linux);auto session=std::make_unique<Session>();session->Functions=&Functions;session->Id=NewId();session->RequestId=request.RequestId;session->Launch=request.Launch.Describe();
                session->Creation=std::make_unique<Operation>();auto id=session->Id;
                // Allocate both nonce/session entries before submitting work.
                auto inserted=Sessions.emplace(id,std::move(session));
                try{Requests.emplace(request.RequestId,id);}catch(...){Sessions.erase(inserted.first);throw;}
                auto& created=*inserted.first->second;
                auto status=Functions.Create(System,winrt::to_hstring(native.dump()).c_str(),created.Creation->get(),nullptr,&created.Handle);
                created.CreationStatus=status;
                if(FAILED(status)){created.Creation.reset();winrt::check_hresult(status);}created.Creation->MarkSubmitted();
                result["Session"]=Summary(created);return result;
            }
            auto found=Sessions.find(request.Session);if(found==Sessions.end())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));auto& session=*found->second;Poll(session);
            if(request.Action==ProcessAction::Read){result["Session"]=Summary(session);result["Streams"]=session.Streams.Read(request.StdoutOffset,request.StderrOffset);return result;}
            if(request.Action==ProcessAction::Release)
            {
                if(session.Creation||session.Control)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY));
                session.Streams.Stop();if(session.Handle){Functions.Close(session.Handle);session.Handle=nullptr;}session.Released=true;session.Ready=false;
                result["Session"]=Summary(session);return result;
            }
            if(!session.Ready||session.Released||session.Exited)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE));
            if(request.Action==ProcessAction::Write){result["Input"]=session.Streams.Write(request.Data,request.InputOffset);return result;}
            if(request.Action==ProcessAction::CloseInput){session.Streams.CloseInput();return result;}
            if(session.Control)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),L"The prior process operation is still pending; refresh its status.");
            auto operation=std::make_unique<Operation>();HRESULT status=E_INVALIDARG;
            if(request.Action==ProcessAction::Terminate)status=Functions.Terminate(session.Handle,operation->get(),nullptr);
            else if(request.Action==ProcessAction::Resize)
            {
                nlohmann::json settings={{"Operation","ConsoleSize"},{"ConsoleSize",{{"Height",request.Height},{"Width",request.Width}}}};
                status=Functions.Modify(session.Handle,operation->get(),winrt::to_hstring(settings.dump()).c_str());
            }
            else if(request.Action==ProcessAction::Signal)
            {
                nlohmann::json options;
                if(Linux)
                {
                    static std::map<std::string,int> const signals{{"SIGHUP",1},{"SIGINT",2},{"SIGTERM",15},{"SIGUSR1",10},{"SIGUSR2",12}};
                    auto signal=signals.find(request.Signal);if(signal==signals.end())throw winrt::hresult_invalid_argument();options={{"Signal",signal->second}};
                }
                else
                {if(request.Signal.rfind("Ctrl",0)!=0)throw winrt::hresult_invalid_argument();options={{"Signal",request.Signal}};}
                status=Functions.Signal(session.Handle,operation->get(),winrt::to_hstring(options.dump()).c_str());
            }
            winrt::check_hresult(status);operation->MarkSubmitted();session.Control=std::move(operation);session.ControlStatus=E_PENDING;
            result["Session"]=Summary(session);return result;
        }
    };
}
