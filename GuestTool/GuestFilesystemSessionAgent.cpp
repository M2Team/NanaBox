// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <oleauto.h>
#include <shellapi.h>
#include "GuestFilesystemSessionSupport.h"
#include "../NanaBox/GuestFilesystemInventoryRpc.h"
#include <atomic>
#include <thread>
#include <map>
#include <set>
#include <chrono>
#pragma comment(lib,"oleaut32.lib")
#pragma comment(lib,"user32.lib")
#pragma comment(lib,"shell32.lib")
#pragma comment(lib,"uuid.lib")

namespace
{
    namespace Session=NanaBox::GuestFilesystemSession;
    namespace Hosted=NanaBox::GuestFilesystemHosted;
    using Json=nlohmann::json;
    Hosted::Handle Stop;
    Hosted::Handle Wake;
    std::wstring Owner;
    DWORD SessionId=0;
    void Caller()
    {
        auto status=::CoImpersonateClient();if(FAILED(status))throw Hosted::Failure("An authenticated local COM caller is required");
        struct Revert{~Revert(){::CoRevertToSelf();}} revert;
        Hosted::Handle token;
        if(!::OpenThreadToken(::GetCurrentThread(),TOKEN_QUERY,TRUE,&token.Value)||Hosted::Sid(token.Value)!=Owner)
            throw Hosted::Failure("The filesystem session belongs to another Windows account");
        DWORD session=0,bytes=0;
        if(!::GetTokenInformation(token.Value,TokenSessionId,&session,sizeof(session),&bytes)||session!=SessionId)
            throw Hosted::Failure("The filesystem caller belongs to another logon session");
    }
    struct Entry
    {
        Json Binding;
        Session::Mapping Mapping;
        std::string Phase="Waiting",Error;
        bool Suppressed=false;
        unsigned Failures=0;
        std::chrono::steady_clock::time_point RetryAfter{};
    };
    class Manager
    {
        std::mutex Gate;
        std::map<std::string,Entry> Entries;
        std::string DiscoveryError;
        static std::wstring SuppressionPath(){return L"SOFTWARE\\NanaBox\\GuestFilesystem\\UserUnmounted";}
        static bool Suppressed(std::string const& id)
        {
            DWORD value=0,size=sizeof(value);auto name=Hosted::Guid(winrt::to_hstring(id).c_str());
            auto code=::RegGetValueW(HKEY_CURRENT_USER,SuppressionPath().c_str(),name.c_str(),RRF_RT_REG_DWORD,nullptr,&value,&size);
            if(code==ERROR_FILE_NOT_FOUND||code==ERROR_PATH_NOT_FOUND)return false;
            if(code||size!=sizeof(value)||value>1)throw Hosted::Failure("Invalid per-user unmount preference");return value!=0;
        }
        static void Suppress(std::string const& id,bool value)
        {
            Session::Key key;auto code=::RegCreateKeyExW(HKEY_CURRENT_USER,SuppressionPath().c_str(),0,nullptr,0,KEY_SET_VALUE,nullptr,&key.Value,nullptr);
            if(code)throw Hosted::Failure("Cannot save the current user's mount preference",code);
            auto name=Hosted::Guid(winrt::to_hstring(id).c_str());DWORD stored=value?1:0;
            code=::RegSetValueExW(key.Value,name.c_str(),0,REG_DWORD,reinterpret_cast<BYTE const*>(&stored),sizeof(stored));
            if(code)throw Hosted::Failure("Cannot save the current user's mount preference",code);
        }
        static std::wstring Path(Json const& binding)
        {return L"\\\\vm$\\"+std::wstring(winrt::to_hstring(binding.at("Alias").get<std::string>()).c_str())+L"\\";}
        static void RefreshStatus(Entry& value,bool verifyNamespace)
        {
            auto state=Hosted::QueryBootstrap(Session::WinFspModule(),value.Mapping.Profile,value.Mapping.Instance);
            value.Phase=state.Phase();
            if(verifyNamespace&&state.InstancePresent&&!state.Completed)
            {
                auto attributes=::GetFileAttributesW(Path(value.Binding).c_str());
                if(attributes!=INVALID_FILE_ATTRIBUTES&&(attributes&FILE_ATTRIBUTE_DIRECTORY))value.Phase="Ready";
            }
        }
        static bool StopEntry(Entry& value)
        {
            auto result=Hosted::StopBootstrap(Session::WinFspModule(),value.Mapping.Profile,value.Mapping.Instance,2000);
            if(result!=ERROR_SUCCESS){value.Phase=result==ERROR_BUSY?"Busy":"Stopping";return false;}
            value.Phase="Unmounted";return true;
        }
        void Reconcile(Json const& inventory)
        {
            std::set<std::string> desired;
            for(auto const& binding:inventory.at("Items"))
            {
                auto id=winrt::to_string(Hosted::Guid(winrt::to_hstring(binding.at("Id").get<std::string>()).c_str()));desired.emplace(id);
                try
                {
                    auto mapping=Session::FindMapping(Owner,winrt::to_hstring(id).c_str());
                    if(!mapping)
                    {
                        if(auto old=Entries.find(id);old!=Entries.end())
                        {if(old->second.Mapping.Profile.empty()||StopEntry(old->second))Entries.erase(old);}
                        continue;
                    }
                    auto& value=Entries[id];
                    if(!value.Binding.is_null()&&!value.Binding.empty()&&
                        (value.Binding!=binding||value.Mapping.Profile!=mapping->Profile||value.Mapping.Instance!=mapping->Instance))
                    {if(!StopEntry(value))continue;value.Failures=0;value.RetryAfter={};}
                    value.Binding=binding;value.Mapping=*mapping;value.Error.clear();value.Suppressed=Suppressed(id);
                    if(value.Suppressed){(void)StopEntry(value);continue;}
                    auto status=Hosted::QueryBootstrap(Session::WinFspModule(),mapping->Profile,mapping->Instance);
                    if(!status.InstancePresent&&std::chrono::steady_clock::now()>=value.RetryAfter)Session::Start(*mapping);
                    RefreshStatus(value,false);
                }
                catch(std::exception const& error)
                {
                    auto& value=Entries[id];value.Error=error.what();value.Phase="Error";value.Failures=std::min(5u,value.Failures+1);
                    value.RetryAfter=std::chrono::steady_clock::now()+std::chrono::seconds(1u<<value.Failures);
                }
            }
            for(auto current=Entries.begin();current!=Entries.end();)
            {
                if(desired.count(current->first)){++current;continue;}
                try{if(StopEntry(current->second)){current=Entries.erase(current);continue;}}
                catch(std::exception const& error){current->second.Phase="Retiring";current->second.Error=error.what();}
                ++current;
            }
        }
    public:
        bool Tick()
        {
            Session::OrdinaryDesktop();
            try
            {
                auto inventory=NanaBox::GuestFilesystemInventoryRpc::RequestAll(L"NanaBox.Runtime");
                std::lock_guard lock(Gate);DiscoveryError.clear();Reconcile(inventory);
                return true;
            }
            catch(std::exception const& error){std::lock_guard lock(Gate);DiscoveryError=error.what();}
            catch(...){std::lock_guard lock(Gate);DiscoveryError="Guest filesystem discovery is unavailable";}
            return false;
        }
        Json Command(Json const& request)
        {
            Session::OrdinaryDesktop();
            if(!request.is_object()||!request.at("Version").is_number_integer()||request.at("Version")!=1||!request.at("Action").is_string())throw Hosted::Failure("Invalid desktop filesystem request",ERROR_INVALID_PARAMETER);
            auto action=request.at("Action").get<std::string>();
            if(action!="List"&&action!="Status"&&action!="Mount"&&action!="Unmount"&&action!="Open")throw Hosted::Failure("Unsupported desktop filesystem action",ERROR_INVALID_PARAMETER);
            if(action=="List"&&request.contains("Id"))throw Hosted::Failure("List does not select a guest identity",ERROR_INVALID_PARAMETER);
            for(auto const& [key,value]:request.items())if(key!="Version"&&key!="Action"&&key!="Id")throw Hosted::Failure("Unexpected desktop filesystem request field",ERROR_INVALID_PARAMETER);
            ::SetEvent(Wake.Value);
            auto inventory=NanaBox::GuestFilesystemInventoryRpc::RequestAll(L"NanaBox.Runtime");
            std::string selected;
            if(action!="List")selected=winrt::to_string(Hosted::Guid(winrt::to_hstring(request.at("Id").get<std::string>()).c_str()));
            std::lock_guard lock(Gate);
            if(action=="Unmount")Suppress(selected,true);
            Reconcile(inventory);Json items=Json::array();bool found=false;
            for(auto const& binding:inventory.at("Items"))
            {
                auto id=winrt::to_string(Hosted::Guid(winrt::to_hstring(binding.at("Id").get<std::string>()).c_str()));
                if(!selected.empty()&&selected!=id)continue;found=true;
                Json item={{"Id",binding.at("Id")},{"Alias",binding.at("Alias")},{"ReadOnly",binding.at("ReadOnly")},
                    {"ApprovalRevision",binding.at("ApprovalRevision")},{"Instance",binding.at("Instance")}};
                auto current=Entries.find(id);
                if(current==Entries.end()){item["Phase"]="NeedsProvisioning";items.push_back(std::move(item));continue;}
                auto& value=current->second;
                if(value.Mapping.Profile.empty()||value.Binding!=binding)
                {item["Phase"]=value.Mapping.Profile.empty()?"NeedsProvisioning":"Replacing";if(!value.Error.empty())item["Error"]=value.Error;items.push_back(std::move(item));continue;}
                if(action=="Unmount"){Suppress(id,true);value.Suppressed=true;(void)StopEntry(value);}
                else if(action=="Mount")
                {Suppress(id,false);value.Suppressed=false;auto state=Hosted::QueryBootstrap(Session::WinFspModule(),value.Mapping.Profile,value.Mapping.Instance);if(!state.InstancePresent)Session::Start(value.Mapping);}
                if(action!="Unmount")RefreshStatus(value,true);
                if(action=="Open")
                {
                    if(value.Phase!="Ready")throw Hosted::Failure("The approved guest filesystem is not ready",ERROR_NOT_READY);
                    // This path comes only from the fresh authenticated inventory.
                    // The client cannot supply a shell target or command line.
                    auto path=Path(binding);
                    auto opened=::ShellExecuteW(nullptr,L"open",path.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
                    auto code=reinterpret_cast<INT_PTR>(opened);
                    if(code<=32)throw Hosted::Failure("Windows could not open the approved guest filesystem",static_cast<DWORD>(code));
                }
                item["Phase"]=value.Phase;item["Suppressed"]=value.Suppressed;if(!value.Error.empty())item["Error"]=value.Error;
                items.push_back(std::move(item));
            }
            if(!selected.empty()&&!found)throw Hosted::Failure("The selected guest is not currently authorized and running",ERROR_NOT_FOUND);
            return {{"Version",1},{"Success",true},{"Items",std::move(items)}};
        }
        void Retire()
        {std::lock_guard lock(Gate);for(auto& [id,value]:Entries)try{(void)StopEntry(value);}catch(...){}}
    };
    class Dispatch final:public IDispatch
    {
        std::atomic<ULONG> References{1};std::shared_ptr<Manager> Value;
    public:
        explicit Dispatch(std::shared_ptr<Manager> value):Value(std::move(value)){}
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** output)override
        {if(!output)return E_POINTER;*output=nullptr;if(id!=IID_IUnknown&&id!=IID_IDispatch)return E_NOINTERFACE;*output=this;AddRef();return S_OK;}
        ULONG STDMETHODCALLTYPE AddRef()override{return ++References;}
        ULONG STDMETHODCALLTYPE Release()override{auto count=--References;if(!count)delete this;return count;}
        HRESULT STDMETHODCALLTYPE GetTypeInfoCount(UINT* count)override{if(!count)return E_POINTER;*count=0;return S_OK;}
        HRESULT STDMETHODCALLTYPE GetTypeInfo(UINT,LCID,ITypeInfo** output)override{if(output)*output=nullptr;return E_NOTIMPL;}
        HRESULT STDMETHODCALLTYPE GetIDsOfNames(REFIID id,LPOLESTR* names,UINT count,LCID,DISPID* output)override
        {if(id!=IID_NULL)return DISP_E_UNKNOWNINTERFACE;if(!names||!output)return E_POINTER;if(count!=1||_wcsicmp(names[0],L"Command"))return DISP_E_UNKNOWNNAME;*output=1;return S_OK;}
        HRESULT STDMETHODCALLTYPE Invoke(DISPID member,REFIID id,LCID,WORD flags,DISPPARAMS* args,VARIANT* result,EXCEPINFO*,UINT*)override
        {
            try
            {
                if(member!=1||id!=IID_NULL||flags!=DISPATCH_METHOD)return DISP_E_MEMBERNOTFOUND;
                if(!args||args->cArgs!=1||args->cNamedArgs||args->rgvarg[0].vt!=VT_BSTR||!result)return DISP_E_BADPARAMCOUNT;
                auto text=args->rgvarg[0].bstrVal;auto count=::SysStringLen(text);if(!count||count>4096)return E_INVALIDARG;
                Caller();Session::OrdinaryDesktop();auto request=Json::parse(winrt::to_string(std::wstring_view(text,count)));
                Json response;
                try{response=Value->Command(request);}
                catch(std::exception const& error){response={{"Version",1},{"Success",false},{"Error",error.what()}};}
                auto encoded=winrt::to_hstring(response.dump());if(encoded.size()>1024*1024)return E_OUTOFMEMORY;
                ::VariantInit(result);result->vt=VT_BSTR;result->bstrVal=::SysAllocStringLen(encoded.data(),encoded.size());return result->bstrVal?S_OK:E_OUTOFMEMORY;
            }
            catch(...){return E_ACCESSDENIED;}
        }
    };
    class Factory final:public IClassFactory
    {
        std::atomic<ULONG> References{1};std::shared_ptr<Manager> Value;
    public:
        explicit Factory(std::shared_ptr<Manager> value):Value(std::move(value)){}
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** output)override
        {if(!output)return E_POINTER;*output=nullptr;if(id!=IID_IUnknown&&id!=IID_IClassFactory)return E_NOINTERFACE;*output=this;AddRef();return S_OK;}
        ULONG STDMETHODCALLTYPE AddRef()override{return ++References;}
        ULONG STDMETHODCALLTYPE Release()override{auto count=--References;if(!count)delete this;return count;}
        HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer,REFIID id,void** output)override
        {if(!output)return E_POINTER;*output=nullptr;if(outer)return CLASS_E_NOAGGREGATION;auto value=new(std::nothrow) Dispatch(Value);if(!value)return E_OUTOFMEMORY;
            auto status=value->QueryInterface(id,output);value->Release();return status;}
        HRESULT STDMETHODCALLTYPE LockServer(BOOL)override{return S_OK;}
    };
    LRESULT CALLBACK WindowProcedure(HWND window,UINT message,WPARAM wparam,LPARAM lparam)
    {
        if(message==WM_QUERYENDSESSION)return TRUE;
        if(message==WM_CLOSE||(message==WM_ENDSESSION&&wparam)){::SetEvent(Stop.Value);::PostQuitMessage(0);return 0;}
        return ::DefWindowProcW(window,message,wparam,lparam);
    }
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int)
{
    try
    {
        int count=0;Hosted::Local arguments;arguments.Value=::CommandLineToArgvW(::GetCommandLineW(),&count);
        if(!arguments.Value)return ERROR_INVALID_PARAMETER;auto values=static_cast<wchar_t**>(arguments.Value);
        for(int i=1;i<count;++i)if(std::wstring_view(values[i])!=L"--serve"&&std::wstring_view(values[i])!=L"-Embedding"&&std::wstring_view(values[i])!=L"/Embedding")return ERROR_INVALID_PARAMETER;
        Session::OrdinaryDesktop();Owner=Session::Account();
        if(!::ProcessIdToSessionId(::GetCurrentProcessId(),&SessionId)||!SessionId)return ERROR_ACCESS_DENIED;
        auto mutexName=L"Local\\NanaBox.GuestFilesystem.Session."+Owner;
        Hosted::Handle singleton(::CreateMutexW(nullptr,TRUE,mutexName.c_str()));auto mutexStatus=::GetLastError();
        if(!singleton.Value)return static_cast<int>(mutexStatus);
        if(mutexStatus==ERROR_ALREADY_EXISTS)return ERROR_ALREADY_EXISTS;
        auto image=Hosted::Image(::GetCurrentProcess());auto pin=NanaBox::WinFsp::GuestProfiles(nullptr,image).PinExecutable();
        Hosted::Local descriptor;
        auto sddl=L"O:"+Owner+L"G:"+Owner+L"D:P(A;;0xb;;;"+Owner+L")(A;;0xb;;;SY)";
        if(!::ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(),SDDL_REVISION_1,reinterpret_cast<PSECURITY_DESCRIPTOR*>(&descriptor.Value),nullptr))return ERROR_ACCESS_DENIED;
        SECURITY_DESCRIPTOR absolute{};PACL acl=nullptr;BOOL present=FALSE,defaulted=FALSE;
        if(!::InitializeSecurityDescriptor(&absolute,SECURITY_DESCRIPTOR_REVISION)||!::GetSecurityDescriptorDacl(descriptor.Value,&present,&acl,&defaulted)||
            !::SetSecurityDescriptorDacl(&absolute,present,acl,defaulted))return ERROR_ACCESS_DENIED;
        winrt::check_hresult(::CoInitializeEx(nullptr,COINIT_MULTITHREADED));struct Apartment{~Apartment(){::CoUninitialize();}} apartment;
        winrt::check_hresult(::CoInitializeSecurity(&absolute,-1,nullptr,nullptr,RPC_C_AUTHN_LEVEL_PKT_PRIVACY,RPC_C_IMP_LEVEL_IDENTIFY,nullptr,EOAC_DISABLE_AAA|EOAC_NO_CUSTOM_MARSHAL,nullptr));
        Stop.Value=::CreateEventW(nullptr,TRUE,FALSE,nullptr);if(!Stop.Value)return static_cast<int>(::GetLastError());
        Wake.Value=::CreateEventW(nullptr,FALSE,FALSE,nullptr);if(!Wake.Value)return static_cast<int>(::GetLastError());
        auto manager=std::make_shared<Manager>();auto factory=new Factory(manager);DWORD registration=0;
        auto status=::CoRegisterClassObject(Session::ClassId,factory,CLSCTX_LOCAL_SERVER,REGCLS_MULTIPLEUSE,&registration);factory->Release();winrt::check_hresult(status);
        WNDCLASSW type{};type.hInstance=instance;type.lpszClassName=L"NanaBox.GuestFilesystem.Session";type.lpfnWndProc=WindowProcedure;
        if(!::RegisterClassW(&type)){::CoRevokeClassObject(registration);return static_cast<int>(::GetLastError());}
        auto window=::CreateWindowExW(0,type.lpszClassName,L"NanaBox guest filesystem session",0,0,0,0,0,nullptr,nullptr,instance,nullptr);
        if(!window){::CoRevokeClassObject(registration);return static_cast<int>(::GetLastError());}
        std::thread worker([manager]()
        {
            Hosted::Handle changed(::CreateEventW(nullptr,FALSE,FALSE,nullptr));
            unsigned failures=0;
            while(::WaitForSingleObject(Stop.Value,0)!=WAIT_OBJECT_0)
            {
                // Keep the protected key open for the entire asynchronous watch.
                // Missing installation metadata is retried on the bounded fallback.
                Session::Key mapping;bool watching=false;
                if(changed.Value)try
                {
                    mapping=Session::Open(Session::MappingRoot,true,KEY_NOTIFY|READ_CONTROL);
                    if(mapping.Value)watching=::RegNotifyChangeKeyValue(mapping.Value,TRUE,
                        REG_NOTIFY_CHANGE_NAME|REG_NOTIFY_CHANGE_LAST_SET,changed.Value,TRUE)==ERROR_SUCCESS;
                }
                catch(...){ }
                failures=manager->Tick()?0:std::min(2u,failures+1);
                DWORD delay=15000u<<failures;
                HANDLE events[]={Stop.Value,Wake.Value,changed.Value};
                auto wait=::WaitForMultipleObjects(watching?3:2,events,FALSE,delay);
                if(wait==WAIT_OBJECT_0||wait==WAIT_FAILED)break;
            }
            manager->Retire();
        });
        MSG message{};while(::GetMessageW(&message,nullptr,0,0)>0){::TranslateMessage(&message);::DispatchMessageW(&message);}
        ::SetEvent(Stop.Value);worker.join();::CoRevokeClassObject(registration);::DestroyWindow(window);return 0;
    }
    catch(...){return ERROR_ACCESS_DENIED;}
}
