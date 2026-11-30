// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
// An out-of-process guest VSS provider for externally captured VM disk state.
// Uses Microsoft provider interfaces; it exposes no guest shadow-volume device.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "GuestCheckpointVssCommon.h"
#include <vsprov.h>
#include <vswriter.h>
#include <vsbackup.h>
#include <vsadmin.h>
#include <wrl/client.h>
#include <atomic>
#include <map>
#include <mutex>
#include <new>
#include <cstring>
#include <vector>
#pragma comment(lib,"vssapi.lib")
#pragma comment(lib,"uuid.lib")

namespace
{
    namespace Vss=NanaBox::GuestCheckpoint::Vss;
    Vss::Handle Stop;
    SERVICE_STATUS_HANDLE ServiceStatus=nullptr;
    std::atomic<long> Objects{0};
    struct GuidLess {bool operator()(GUID const& a,GUID const& b)const noexcept{return std::memcmp(&a,&b,sizeof(a))<0;}};
    struct Snapshot {GUID Set{};std::wstring Volume;};
    template<class F>HRESULT Boundary(F&& function)noexcept
    {try{return function();}catch(std::bad_alloc const&){return E_OUTOFMEMORY;}catch(...){return VSS_E_PROVIDER_VETO;}}
    bool RequestActive()
    {
        Vss::Handle gate(::OpenEventW(SYNCHRONIZE|READ_CONTROL,FALSE,Vss::RequestGate));
        if(!gate.Value)return false;Vss::TrustedObject(gate.Value);return ::WaitForSingleObject(gate.Value,0)==WAIT_OBJECT_0;
    }
    wchar_t* Copy(std::wstring const& text)
    {
        auto result=static_cast<wchar_t*>(::CoTaskMemAlloc((text.size()+1)*sizeof(wchar_t)));
        if(!result)throw std::bad_alloc();std::memcpy(result,text.c_str(),(text.size()+1)*sizeof(wchar_t));return result;
    }
    class EmptyEnumeration final:public IVssEnumObject
    {
        std::atomic<ULONG> References{1};
    public:
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** value)override
        {if(!value)return E_POINTER;*value=nullptr;if(id!=IID_IUnknown&&id!=__uuidof(IVssEnumObject))return E_NOINTERFACE;*value=this;AddRef();return S_OK;}
        ULONG STDMETHODCALLTYPE AddRef()override{return ++References;}
        ULONG STDMETHODCALLTYPE Release()override{auto count=--References;if(!count)delete this;return count;}
        HRESULT STDMETHODCALLTYPE Next(ULONG count,VSS_OBJECT_PROP* output,ULONG* fetched)override
        {if(!output||(!fetched&&count!=1))return E_POINTER;if(fetched)*fetched=0;return S_FALSE;}
        HRESULT STDMETHODCALLTYPE Skip(ULONG)override{return S_FALSE;}
        HRESULT STDMETHODCALLTYPE Reset()override{return S_OK;}
        HRESULT STDMETHODCALLTYPE Clone(IVssEnumObject** output)override
        {if(!output)return E_POINTER;*output=new(std::nothrow) EmptyEnumeration();return *output?S_OK:E_OUTOFMEMORY;}
    };
    class Provider final:public IVssSoftwareSnapshotProvider,public IVssProviderCreateSnapshotSet,public IVssProviderNotifications
    {
        std::atomic<ULONG> References{1};std::mutex Gate;
        std::map<GUID,Snapshot,GuidLess> Snapshots;
        GUID CurrentSet{};LONG Context=VSS_CTX_BACKUP;
        std::unique_ptr<Vss::Rendezvous> Session;
        HRESULT Match(GUID const& set)const noexcept
        {return ::IsEqualGUID(set,CurrentSet)&&!::IsEqualGUID(set,GUID{})?S_OK:VSS_E_OBJECT_NOT_FOUND;}
    public:
        Provider(){++Objects;}~Provider(){--Objects;}
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** value)override
        {
            if(!value)return E_POINTER;*value=nullptr;
            if(id==IID_IUnknown||id==__uuidof(IVssSoftwareSnapshotProvider))*value=static_cast<IVssSoftwareSnapshotProvider*>(this);
            else if(id==__uuidof(IVssProviderCreateSnapshotSet))*value=static_cast<IVssProviderCreateSnapshotSet*>(this);
            else if(id==__uuidof(IVssProviderNotifications))*value=static_cast<IVssProviderNotifications*>(this);
            else return E_NOINTERFACE;AddRef();return S_OK;
        }
        ULONG STDMETHODCALLTYPE AddRef()override{return ++References;}
        ULONG STDMETHODCALLTYPE Release()override{auto count=--References;if(!count)delete this;return count;}
        HRESULT STDMETHODCALLTYPE SetContext(LONG value)override
        {if(value!=VSS_CTX_BACKUP)return E_NOTIMPL;Context=value;return S_OK;}
        HRESULT STDMETHODCALLTYPE IsVolumeSupported(VSS_PWSZ volume,BOOL* supported)override
        {
            return Boundary([&]()->HRESULT
            {
                if(!volume||!supported)return E_POINTER;*supported=FALSE;
                // A private SYSTEM request gate prevents this external-only
                // provider from becoming the default for unrelated backups.
                if(!RequestActive())return S_OK;
                std::wstring path(volume);if(path.size()!=49||path.rfind(L"\\\\?\\Volume{",0)!=0||path.back()!=L'\\')return S_OK;
                wchar_t fs[32]{};
                if(::GetDriveTypeW(volume)==DRIVE_FIXED&&::GetVolumeInformationW(volume,nullptr,0,nullptr,nullptr,nullptr,fs,32)&&
                    (!_wcsicmp(fs,L"NTFS")||!_wcsicmp(fs,L"ReFS")))*supported=TRUE;
                return S_OK;
            });
        }
        HRESULT STDMETHODCALLTYPE IsVolumeSnapshotted(VSS_PWSZ,BOOL* present,LONG* compatibility)override
        {if(!present||!compatibility)return E_POINTER;*present=FALSE;*compatibility=0;return S_OK;}
        HRESULT STDMETHODCALLTYPE BeginPrepareSnapshot(VSS_ID set,VSS_ID id,VSS_PWSZ volume,LONG context)override
        {
            return Boundary([&]()->HRESULT
            {
                BOOL supported=FALSE;auto result=IsVolumeSupported(volume,&supported);if(FAILED(result)||!supported)return VSS_E_PROVIDER_VETO;
                if(::IsEqualGUID(set,GUID{})||::IsEqualGUID(id,GUID{})||context!=VSS_CTX_BACKUP)return E_INVALIDARG;
                std::lock_guard lock(Gate);
                if(!::IsEqualGUID(CurrentSet,set)){Snapshots.clear();Session.reset();CurrentSet=set;}
                if(!Snapshots.emplace(id,Snapshot{set,volume}).second)return VSS_E_OBJECT_ALREADY_EXISTS;
                return S_OK;
            });
        }
        HRESULT STDMETHODCALLTYPE EndPrepareSnapshots(VSS_ID set)override
        {
            return Boundary([&]()->HRESULT
            {std::lock_guard lock(Gate);auto result=Match(set);if(FAILED(result)||Snapshots.empty())return VSS_E_OBJECT_NOT_FOUND;
                Session=std::make_unique<Vss::Rendezvous>(set,false);return S_OK;});
        }
        HRESULT STDMETHODCALLTYPE PreCommitSnapshots(VSS_ID set)override
        {std::lock_guard lock(Gate);return Session?Match(set):VSS_E_OBJECT_NOT_FOUND;}
        HRESULT STDMETHODCALLTYPE CommitSnapshots(VSS_ID set)override
        {
            // All handles and memory were opened in EndPrepareSnapshots.
            // During the flush-and-hold window use only memory/event operations.
            std::lock_guard lock(Gate);auto result=Match(set);if(FAILED(result)||!Session)return VSS_E_OBJECT_NOT_FOUND;
            ::InterlockedExchange64(&Session->State->StartedTick,static_cast<LONG64>(::GetTickCount64()));
            ::InterlockedExchange(&Session->State->Phase,1);
            if(!::SetEvent(Session->Frozen.Value))return VSS_E_PROVIDER_VETO;
            HANDLE events[]{Session->Thaw.Value,Stop.Value};
            auto wait=::WaitForMultipleObjects(2,events,FALSE,Vss::FreezeBudget);
            ::ResetEvent(Session->Frozen.Value);
            ::InterlockedExchange(&Session->State->Phase,wait==WAIT_OBJECT_0?2:3);
            if(wait!=WAIT_OBJECT_0){::SetEvent(Session->TimedOut.Value);return VSS_E_PROVIDER_VETO;}
            return S_OK;
        }
        HRESULT STDMETHODCALLTYPE PostCommitSnapshots(VSS_ID set,LONG)override{std::lock_guard lock(Gate);return Match(set);}
        HRESULT STDMETHODCALLTYPE PreFinalCommitSnapshots(VSS_ID set)override{std::lock_guard lock(Gate);return Match(set);}
        HRESULT STDMETHODCALLTYPE PostFinalCommitSnapshots(VSS_ID set)override{std::lock_guard lock(Gate);return Match(set);}
        HRESULT STDMETHODCALLTYPE AbortSnapshots(VSS_ID set)override
        {std::lock_guard lock(Gate);auto result=Match(set);if(FAILED(result))return result;if(Session){::SetEvent(Session->Thaw.Value);::ResetEvent(Session->Frozen.Value);}
            Snapshots.clear();Session.reset();CurrentSet={};return S_OK;}
        HRESULT STDMETHODCALLTYPE GetSnapshotProperties(VSS_ID id,VSS_SNAPSHOT_PROP* output)override
        {
            return Boundary([&]()->HRESULT
            {
                if(!output)return E_POINTER;*output={};std::lock_guard lock(Gate);auto found=Snapshots.find(id);
                // Never claim another provider's snapshot, even during our cycle.
                if(found==Snapshots.end())return VSS_E_OBJECT_NOT_FOUND;
                VSS_SNAPSHOT_PROP value{};
                try
                {
                    value.m_SnapshotId=id;value.m_SnapshotSetId=found->second.Set;value.m_ProviderId=Vss::ProviderId;
                    value.m_lSnapshotsCount=static_cast<LONG>(Snapshots.size());value.m_eStatus=VSS_SS_CREATED;
                    value.m_pwszOriginalVolumeName=Copy(found->second.Volume);value.m_pwszSnapshotDeviceObject=Copy(L"");
                    value.m_pwszOriginatingMachine=Copy(L"");value.m_pwszServiceMachine=Copy(L"");
                    value.m_pwszExposedName=Copy(L"");value.m_pwszExposedPath=Copy(L"");
                    value.m_lSnapshotAttributes=VSS_VOLSNAP_ATTR_NO_AUTORECOVERY|VSS_VOLSNAP_ATTR_NOT_SURFACED;
                    *output=value;return S_OK;
                }
                catch(...){::VssFreeSnapshotProperties(&value);throw;}
            });
        }
        HRESULT STDMETHODCALLTYPE Query(VSS_ID,VSS_OBJECT_TYPE,VSS_OBJECT_TYPE,IVssEnumObject** output)override
        {if(!output)return E_POINTER;*output=new(std::nothrow) EmptyEnumeration();return *output?S_OK:E_OUTOFMEMORY;}
        HRESULT STDMETHODCALLTYPE DeleteSnapshots(VSS_ID id,VSS_OBJECT_TYPE type,BOOL,LONG* deleted,VSS_ID* retained)override
        {
            if(!deleted||!retained)return E_POINTER;*deleted=0;*retained=GUID{};std::lock_guard lock(Gate);
            if(type!=VSS_OBJECT_SNAPSHOT&&type!=VSS_OBJECT_SNAPSHOT_SET)return E_INVALIDARG;
            for(auto it=Snapshots.begin();it!=Snapshots.end();)
                if(::IsEqualGUID(type==VSS_OBJECT_SNAPSHOT?it->first:it->second.Set,id)){it=Snapshots.erase(it);++*deleted;}else ++it;
            return *deleted?S_OK:VSS_E_OBJECT_NOT_FOUND;
        }
        HRESULT STDMETHODCALLTYPE SetSnapshotProperty(VSS_ID,VSS_SNAPSHOT_PROPERTY_ID,VARIANT)override{return E_NOTIMPL;}
        HRESULT STDMETHODCALLTYPE RevertToSnapshot(VSS_ID)override{return E_NOTIMPL;}
        HRESULT STDMETHODCALLTYPE QueryRevertStatus(VSS_PWSZ,IVssAsync** output)override{if(output)*output=nullptr;return E_NOTIMPL;}
        HRESULT STDMETHODCALLTYPE OnLoad(IUnknown*)override{return S_OK;}
        HRESULT STDMETHODCALLTYPE OnUnload(BOOL)override{return S_OK;}
    };
    class Factory final:public IClassFactory
    {
        std::atomic<ULONG> References{1};
    public:
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id,void** value)override
        {if(!value)return E_POINTER;*value=nullptr;if(id!=IID_IUnknown&&id!=IID_IClassFactory)return E_NOINTERFACE;*value=this;AddRef();return S_OK;}
        ULONG STDMETHODCALLTYPE AddRef()override{return ++References;}
        ULONG STDMETHODCALLTYPE Release()override{auto count=--References;if(!count)delete this;return count;}
        HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer,REFIID id,void** value)override
        {if(!value)return E_POINTER;*value=nullptr;if(outer)return CLASS_E_NOAGGREGATION;auto object=new(std::nothrow) Provider();if(!object)return E_OUTOFMEMORY;
            auto result=object->QueryInterface(id,value);object->Release();return result;}
        HRESULT STDMETHODCALLTYPE LockServer(BOOL lock)override{if(lock)++Objects;else --Objects;return S_OK;}
    };
    void Status(DWORD state,DWORD error=ERROR_SUCCESS)
    {
        SERVICE_STATUS value{};value.dwServiceType=SERVICE_WIN32_OWN_PROCESS;value.dwCurrentState=state;
        value.dwControlsAccepted=state==SERVICE_RUNNING?SERVICE_ACCEPT_STOP|SERVICE_ACCEPT_SHUTDOWN:0;value.dwWin32ExitCode=error;
        if(ServiceStatus)::SetServiceStatus(ServiceStatus,&value);
    }
    void WINAPI Control(DWORD action)
    {if(action==SERVICE_CONTROL_STOP||action==SERVICE_CONTROL_SHUTDOWN){Status(SERVICE_STOP_PENDING);if(Stop.Value)::SetEvent(Stop.Value);}}
    void WINAPI ServiceMain(DWORD,LPWSTR*)
    {
        ServiceStatus=::RegisterServiceCtrlHandlerW(Vss::ServiceName,Control);if(!ServiceStatus)return;
        DWORD registration=0;bool initialized=false;
        try
        {
            Status(SERVICE_START_PENDING);Vss::RequireSystem();Stop.Value=::CreateEventW(nullptr,TRUE,FALSE,nullptr);Vss::Win32(Stop.Value!=nullptr);
            Vss::Check(::CoInitializeEx(nullptr,COINIT_MULTITHREADED));initialized=true;
            // This service accepts calls only from the SYSTEM VSS coordinator
            // and SYSTEM requester. Supply an absolute descriptor explicitly;
            // the machine's default COM permissions are not this boundary.
            alignas(SID) BYTE systemSid[SECURITY_MAX_SID_SIZE]{};DWORD sidBytes=sizeof(systemSid);
            Vss::Win32(::CreateWellKnownSid(WinLocalSystemSid,nullptr,systemSid,&sidBytes));
            alignas(DWORD) BYTE aclBytes[sizeof(ACL)+sizeof(ACCESS_ALLOWED_ACE)+SECURITY_MAX_SID_SIZE]{};
            auto acl=reinterpret_cast<PACL>(aclBytes);
            Vss::Win32(::InitializeAcl(acl,sizeof(aclBytes),ACL_REVISION));
            Vss::Win32(::AddAccessAllowedAce(acl,ACL_REVISION,COM_RIGHTS_EXECUTE|COM_RIGHTS_EXECUTE_LOCAL,systemSid));
            SECURITY_DESCRIPTOR security{};
            Vss::Win32(::InitializeSecurityDescriptor(&security,SECURITY_DESCRIPTOR_REVISION));
            Vss::Win32(::SetSecurityDescriptorOwner(&security,systemSid,FALSE));
            Vss::Win32(::SetSecurityDescriptorGroup(&security,systemSid,FALSE));
            Vss::Win32(::SetSecurityDescriptorDacl(&security,TRUE,acl,FALSE));
            Vss::Win32(::SetSecurityDescriptorControl(&security,SE_DACL_PROTECTED,SE_DACL_PROTECTED));
            Vss::Check(::CoInitializeSecurity(&security,-1,nullptr,nullptr,RPC_C_AUTHN_LEVEL_PKT_PRIVACY,RPC_C_IMP_LEVEL_IDENTIFY,nullptr,EOAC_DISABLE_AAA,nullptr));
            auto factory=new Factory();auto result=::CoRegisterClassObject(Vss::ProviderClass,factory,CLSCTX_LOCAL_SERVER,REGCLS_MULTIPLEUSE,&registration);factory->Release();Vss::Check(result);
            Status(SERVICE_RUNNING);::WaitForSingleObject(Stop.Value,INFINITE);::CoRevokeClassObject(registration);registration=0;
            ::CoUninitialize();initialized=false;Status(SERVICE_STOPPED);
        }
        catch(...){if(registration)::CoRevokeClassObject(registration);if(initialized)::CoUninitialize();Status(SERVICE_STOPPED,ERROR_SERVICE_SPECIFIC_ERROR);}
    }
}
int wmain(int argc,wchar_t** argv)
{
    if(argc==2&&(std::wstring_view(argv[1])==L"--register"||std::wstring_view(argv[1])==L"--unregister"))
    {
        try
        {
            BYTE sid[SECURITY_MAX_SID_SIZE]{};DWORD bytes=sizeof(sid);BOOL administrator=FALSE;
            Vss::Win32(::CreateWellKnownSid(WinBuiltinAdministratorsSid,nullptr,sid,&bytes));
            Vss::Win32(::CheckTokenMembership(nullptr,sid,&administrator));if(!administrator)return ERROR_ACCESS_DENIED;
            Vss::Check(::CoInitializeEx(nullptr,COINIT_MULTITHREADED));
            struct Apartment{~Apartment(){::CoUninitialize();}} apartment;
            Microsoft::WRL::ComPtr<IVssAdmin> admin;
            Vss::Check(::CoCreateInstance(__uuidof(VSSCoordinator),nullptr,CLSCTX_LOCAL_SERVER,IID_PPV_ARGS(&admin)));
            Microsoft::WRL::ComPtr<IVssEnumObject> providers;Vss::Check(admin->QueryProviders(&providers));
            VSS_OBJECT_PROP entry{};ULONG count=0;bool existing=false;
            while(providers->Next(1,&entry,&count)==S_OK&&count)
            {
                bool ours=::IsEqualGUID(entry.Obj.Prov.m_ProviderId,Vss::ProviderId);
                bool valid=!ours||::IsEqualGUID(entry.Obj.Prov.m_ClassId,Vss::ProviderClass);
                ::CoTaskMemFree(entry.Obj.Prov.m_pwszProviderName);::CoTaskMemFree(entry.Obj.Prov.m_pwszProviderVersion);
                if(!valid)return ERROR_ACCESS_DENIED;if(ours)existing=true;entry={};count=0;
            }
            if(std::wstring_view(argv[1])==L"--unregister")
            {if(existing)Vss::Check(admin->UnregisterProvider(Vss::ProviderId));return ERROR_SUCCESS;}
            if(!existing)Vss::Check(admin->RegisterProvider(Vss::ProviderId,Vss::ProviderClass,const_cast<wchar_t*>(L"NanaBox guest checkpoint provider"),
                VSS_PROV_SOFTWARE,const_cast<wchar_t*>(L"1.0"),Vss::ProviderVersion));
            return ERROR_SUCCESS;
        }
        catch(...){return ERROR_GEN_FAILURE;}
    }
    if(argc!=2||std::wstring_view(argv[1])!=L"--service")return ERROR_INVALID_PARAMETER;
    SERVICE_TABLE_ENTRYW table[]={{const_cast<wchar_t*>(Vss::ServiceName),ServiceMain},{nullptr,nullptr}};
    return ::StartServiceCtrlDispatcherW(table)?0:static_cast<int>(::GetLastError());
}
