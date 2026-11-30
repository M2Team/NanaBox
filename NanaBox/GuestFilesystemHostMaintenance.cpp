// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "pch.h"
#include "GuestFilesystemHostMaintenance.h"
#include "GuestFilesystemNamespaceLock.h"
#include "GuestFilesystemUsers.h"
#include "../GuestTool/GuestFilesystemSessionSupport.h"
#include "../GuestTool/GuestFilesystemWinFspStartupRemoval.h"
#include <set>
#include <shellapi.h>
#include <Mile.Helpers.h>
#include <Mile.Helpers.CppWinRT.h>

namespace
{
    namespace Session=NanaBox::GuestFilesystemSession;
    namespace Hosted=NanaBox::GuestFilesystemHosted;
    namespace WinFsp=NanaBox::WinFsp;
    using Json=nlohmann::json;
    constexpr wchar_t Journal[]=L"SOFTWARE\\NanaBox\\GuestFilesystemHost\\Maintenance";
    void Write(Session::Key const& key,wchar_t const* name,std::wstring const& value)
    {auto code=::RegSetValueExW(key.Value,name,0,REG_SZ,reinterpret_cast<BYTE const*>(value.c_str()),static_cast<DWORD>((value.size()+1)*sizeof(wchar_t)));if(code)winrt::throw_hresult(HRESULT_FROM_WIN32(code));}
    bool Ready(Session::Key const& key)
    {
        if(Session::Read(key,L"NanaBoxOwner")!=Session::InstallationOwner)throw winrt::hresult_access_denied();
        DWORD value=0,size=sizeof(value);auto code=::RegGetValueW(key.Value,nullptr,L"Ready",RRF_RT_REG_DWORD,nullptr,&value,&size);
        if(code==ERROR_FILE_NOT_FOUND)return false;
        if(code||size!=sizeof(value)||value!=1)throw winrt::hresult_access_denied();return true;
    }
    Session::Key Create(std::wstring const& path)
    {
        auto existing=Session::Open(path,true,KEY_READ|KEY_WRITE|READ_CONTROL);
        if(existing.Value){if(Session::Read(existing,L"NanaBoxOwner")!=Session::InstallationOwner)throw winrt::hresult_access_denied();return existing;}
        Hosted::Local descriptor;winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"O:BAG:BAD:P(A;CI;KA;;;SY)(A;CI;KA;;;BA)",SDDL_REVISION_1,reinterpret_cast<PSECURITY_DESCRIPTOR*>(&descriptor.Value),nullptr));
        SECURITY_ATTRIBUTES attributes{sizeof(attributes),descriptor.Value,FALSE};Session::Key result;DWORD disposition=0;
        auto code=::RegCreateKeyExW(HKEY_LOCAL_MACHINE,path.c_str(),0,nullptr,0,KEY_READ|KEY_WRITE|READ_CONTROL|KEY_WOW64_64KEY,&attributes,&result.Value,&disposition);
        if(code)winrt::throw_hresult(HRESULT_FROM_WIN32(code));Session::TrustedRegistry(result.Value);
        if(disposition!=REG_CREATED_NEW_KEY)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_RETRY));
        Write(result,L"NanaBoxOwner",Session::InstallationOwner);return result;
    }
    std::vector<std::wstring> Children(Session::Key const& parent)
    {
        std::vector<std::wstring> result;
        for(DWORD index=0;;++index)
        {
            wchar_t name[256]{};DWORD count=ARRAYSIZE(name);auto code=::RegEnumKeyExW(parent.Value,index,name,&count,nullptr,nullptr,nullptr,nullptr);
            if(code==ERROR_NO_MORE_ITEMS)break;if(code)winrt::throw_hresult(HRESULT_FROM_WIN32(code));
            if(index>=4096)throw winrt::hresult_invalid_argument(L"Guest filesystem maintenance inventory exceeds its bound.");
            result.emplace_back(name,count);
        }
        return result;
    }
    void DeleteLeaf(std::wstring const& path)
    {
        auto key=Session::Open(path,true);if(!key.Value)return;
        if(!Children(key).empty())throw winrt::hresult_access_denied(L"An unexpected registry child was retained.");
        auto code=::RegDeleteKeyExW(HKEY_LOCAL_MACHINE,path.c_str(),KEY_WOW64_64KEY,0);if(code)winrt::throw_hresult(HRESULT_FROM_WIN32(code));
    }
    struct Installation
    {
        std::wstring Host,Frontend,Agent,Root;
        explicit Installation(Session::Key const& key)
        {
            if(Session::Read(key,L"NanaBoxOwner")!=Session::InstallationOwner||Session::Read(key,L"RuntimeService")!=L"NanaBox.Runtime")throw winrt::hresult_access_denied();
            Host=Session::Read(key,L"Host");Frontend=Session::Read(key,L"Frontend");Agent=Session::Read(key,L"SessionAgent");Root=Session::Read(key,L"RuntimeRoot");
        }
    };
    struct Profile {std::wstring User,Managed,Id,Instance;};
    void Verify(Installation const& installation,Profile const& profile)
    {
        if(!NanaBox::IsGuestFilesystemAccountSid(winrt::to_string(profile.User)))throw winrt::hresult_access_denied();
        WinFsp::HostedGuestProfile value{Hosted::Guid(profile.Id),Hosted::Guid(profile.Managed),installation.Root,L"NanaBox.Runtime",profile.User};
        auto prepared=WinFsp::GuestProfiles::PrepareHosted(value);
        for(auto host:{false,true})
        {
            auto path=L"SOFTWARE\\WOW6432Node\\WinFsp\\Services\\"+(host?prepared.HostClass:prepared.BootstrapClass);
            auto key=Session::Open(path,true);if(!key.Value)continue;
            if(Session::Read(key,L"NanaBoxOwner")!=L"NanaBox.GuestFilesystem.v1"||
                Session::Read(key,L"CommandLine")!=(host?prepared.HostCommand:prepared.BootstrapCommand)||
                !Session::Equal(WinFsp::GuestProfiles::HostedExecutable(profile.Id,host?WinFsp::HostedProfileRole::Host:WinFsp::HostedProfileRole::Bootstrap),host?installation.Host:installation.Frontend))
                throw winrt::hresult_access_denied(L"A hosted profile belongs to another installation or mapping.");
        }
    }
    DWORD Stop(HMODULE module,Profile const& profile,DWORD timeout)
    {
        auto name=WinFsp::GuestProfiles::HostedClassName(profile.Id,WinFsp::HostedProfileRole::Bootstrap),instance=profile.Instance;
        if(!Hosted::BootstrapExists(module,name,instance))return ERROR_SUCCESS;
        Hosted::Arguments arguments;arguments.Profile=profile.Id;arguments.Instance=Hosted::Guid(profile.Instance);arguments.User=profile.User;
        auto stop=Hosted::OwnerEvent(arguments,L"Stop",false);Hosted::Handle busy,completed;
        try{busy=Hosted::OwnerEvent(arguments,L"Busy",false);completed=Hosted::OwnerEvent(arguments,L"Completed",false);}
        catch(Hosted::Failure const& error)
        {if(error.Code!=ERROR_FILE_NOT_FOUND)throw;winrt::check_bool(::SetEvent(stop.Value));return ERROR_IO_PENDING;}
        (void)::WaitForSingleObject(busy.Value,0);winrt::check_bool(::SetEvent(stop.Value));HANDLE events[]={completed.Value,busy.Value};
        auto wait=::WaitForMultipleObjects(2,events,FALSE,timeout);
        if(wait==WAIT_OBJECT_0)return ERROR_SUCCESS;if(wait==WAIT_OBJECT_0+1)return ERROR_BUSY;if(wait==WAIT_TIMEOUT)return ERROR_TIMEOUT;
        winrt::throw_last_error();
    }
    void RemoveMapping(Profile const& profile)
    {
        auto found=Session::FindMapping(profile.User,profile.Managed);if(!found)return;
        if(found->Profile!=profile.Id||found->Instance!=profile.Instance)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        DeleteLeaf(std::wstring(Session::MappingRoot)+L"\\"+profile.User+L"\\"+profile.Managed);
    }
    std::vector<std::wstring> Instances(HMODULE module,std::wstring const& profile)
    {
        using Names=LONG(*)(PWSTR,PULONG,PULONG);
        auto names=reinterpret_cast<Names>(::GetProcAddress(module,"FspLaunchGetNameList"));if(!names)throw winrt::hresult_not_implemented();
        std::vector<wchar_t> buffer(32768);ULONG bytes=static_cast<ULONG>(buffer.size()*sizeof(wchar_t)),error=0;
        auto status=names(buffer.data(),&bytes,&error);if(status<0||error)throw WinFsp::LauncherError(status,error);
        if(bytes>buffer.size()*sizeof(wchar_t)||bytes%sizeof(wchar_t))throw winrt::hresult_access_denied();
        auto wanted=WinFsp::GuestProfiles::HostedClassName(profile,WinFsp::HostedProfileRole::Bootstrap);
        std::vector<std::wstring> result;bool className=true;std::wstring current;auto cursor=buffer.begin(),end=cursor+bytes/sizeof(wchar_t);
        while(cursor!=end)
        {
            auto zero=std::find(cursor,end,L'\0');if(zero==end)throw winrt::hresult_access_denied();
            if(zero==cursor)
            {if(!className||std::any_of(cursor,end,[](wchar_t value){return value!=0;}))throw winrt::hresult_access_denied();break;}
            if(className)current.assign(cursor,zero);
            else if(Session::Equal(current,wanted))
            {
                std::wstring instance(cursor,zero);(void)Hosted::Guid(instance);result.push_back(std::move(instance));
                if(result.size()>256)throw winrt::hresult_invalid_argument(L"Hosted instance maintenance exceeds its bound.");
            }
            className=!className;cursor=zero+1;
        }
        if(!className)throw winrt::hresult_access_denied();
        // This list authorizes only positive tuples returned by the official
        // API. Absence from a possibly truncated list is never an idle proof;
        // RetireHosted performs the independent conservative idle check.
        return result;
    }
    void RetireUnmapped(Installation const& installation,HMODULE& module,std::set<std::wstring> const& known,Json& pending,ULONGLONG deadline)
    {
        constexpr wchar_t base[]=L"SOFTWARE\\WOW6432Node\\WinFsp\\Services";
        auto root=Session::Open(base,true);if(!root.Value)return;std::set<std::wstring> inspected;
        for(auto const& name:Children(root))
        {
            std::wstring id;bool host=false;
            for(auto const& prefix:{std::wstring(L"NanaBox.GuestFiles.Bootstrap."),std::wstring(L"NanaBox.GuestFiles.Host.")})
                if(name.size()>prefix.size()&&Session::Equal(std::wstring_view(name).substr(0,prefix.size()),prefix))
                {id=Hosted::Guid(name.substr(prefix.size()));host=prefix==L"NanaBox.GuestFiles.Host.";break;}
            if(id.empty()||known.count(id)||!inspected.emplace(id).second)continue;
            try
            {
                auto record=Session::Open(std::wstring(base)+L"\\"+name);
                if(Session::Read(record,L"NanaBoxOwner")!=L"NanaBox.GuestFilesystem.v1")throw winrt::hresult_access_denied();
                auto command=Session::Read(record,L"CommandLine");auto parse=L"NanaBox "+command;int count=0;
                auto args=::CommandLineToArgvW(parse.c_str(),&count);if(!args)winrt::throw_last_error();
                struct Local{wchar_t** Value;~Local(){::LocalFree(Value);}} arguments{args};
                if(count!=(host?16:14)||std::wstring_view(args[1])!=(host?L"--guest-broker-host":L"--guest-bootstrap")||
                    Hosted::Guid(args[2])!=id||std::wstring_view(args[8])!=L"--owner-sid")throw winrt::hresult_access_denied();
                Profile profile{args[9],Hosted::Guid(args[3]),id,L""};Verify(installation,profile);
                if(!module)module=Session::WinFspModule();
                for(auto const& instance:Instances(module,id))
                {
                    auto now=::GetTickCount64();if(now>=deadline)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
                    profile.Instance=instance;auto result=Stop(module,profile,static_cast<DWORD>((std::min)(deadline-now,5000ull)));
                    if(result)throw winrt::hresult_error(HRESULT_FROM_WIN32(result));
                }
                // A missing mapping can be recovered from its protected fixed
                // command and actual SDK instance tuples. No instance ID is
                // guessed, and only the official idle proof permits retirement.
                WinFsp::GuestProfiles(module,installation.Frontend).RetireHosted(id);
            }
            catch(...)
            {auto error=Mile::WinRT::ToHResultError();pending.push_back({{"ProfileId",winrt::to_string(id)},
                {"UnmappedProfileRetained",true},{"Error",winrt::to_string(error.message())}});}
        }
    }
    void RemoveDiscovery(Installation const& installation)
    {
        auto startup=Session::Open(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Run",false,KEY_READ|KEY_SET_VALUE|READ_CONTROL);
        DWORD type=0,size=0;auto code=::RegQueryValueExW(startup.Value,L"NanaBoxGuestFilesystemSession",nullptr,&type,nullptr,&size);
        if(code==ERROR_SUCCESS)
        {
            if(Session::Read(startup,L"NanaBoxGuestFilesystemSession")!=L"\""+installation.Agent+L"\" --serve")throw winrt::hresult_access_denied();
            winrt::check_win32(::RegDeleteValueW(startup.Value,L"NanaBoxGuestFilesystemSession"));
        }
        else if(code!=ERROR_FILE_NOT_FOUND)winrt::throw_hresult(HRESULT_FROM_WIN32(code));
        wchar_t id[39]{};winrt::check_bool(::StringFromGUID2(Session::ClassId,id,ARRAYSIZE(id))!=0);
        auto classPath=std::wstring(L"SOFTWARE\\Classes\\CLSID\\")+id;
        for(auto const& path:{classPath+L"\\LocalServer32",classPath,std::wstring(L"SOFTWARE\\Classes\\AppID\\")+id})
        {
            auto key=Session::Open(path,true);if(!key.Value)continue;
            if(Session::Read(key,L"NanaBoxOwner")!=Session::InstallationOwner)throw winrt::hresult_access_denied();DeleteLeaf(path);
        }
        constexpr wchar_t service[]=L"SYSTEM\\CurrentControlSet\\Services\\NanaBox.GuestFilesystem.Namespace";
        if(auto key=Session::Open(service,true);key.Value)
        {
            if(Session::Read(key,L"NanaBoxOwner")!=Session::MappingOwner)throw winrt::hresult_access_denied();
            auto order=Session::Open(L"SYSTEM\\CurrentControlSet\\Control\\NetworkProvider\\Order",false,KEY_READ|KEY_SET_VALUE|READ_CONTROL);
            auto previous=Session::Read(order,L"ProviderOrder");std::vector<std::wstring> entries;std::size_t start=0;
            while(start<=previous.size())
            {
                auto end=previous.find(L',',start);auto entry=previous.substr(start,end==previous.npos?end:end-start);
                if(!Session::Equal(entry,L"NanaBox.GuestFilesystem.Namespace"))entries.push_back(entry);
                if(end==previous.npos)break;start=end+1;
            }
            std::wstring updated;for(std::size_t index=0;index<entries.size();++index){if(index)updated+=L',';updated+=entries[index];}
            if(updated!=previous)Write(order,L"ProviderOrder",updated);
            DeleteLeaf(std::wstring(service)+L"\\NetworkProvider");DeleteLeaf(service);
        }
    }
}

nlohmann::json NanaBox::MaintainGuestFilesystemHostSupport(GuestFilesystemHostMaintenanceAction action,
    std::function<void()> const& repairRegistration)
{
    Hosted::RequireSystem();GuestFilesystemNamespaceLock lock;
    auto installationKey=Session::Open(Session::InstallationRoot,false,KEY_READ|KEY_WRITE|READ_CONTROL);Installation installation(installationKey);
    // Retain image guards for the entire administrative transaction.
    auto hostPin=WinFsp::GuestProfiles(nullptr,installation.Host).PinExecutable();
    auto frontendPin=WinFsp::GuestProfiles(nullptr,installation.Frontend).PinExecutable();
    auto agentPin=WinFsp::GuestProfiles(nullptr,installation.Agent).PinExecutable();
    if(action==GuestFilesystemHostMaintenanceAction::Repair)
    {
        if(auto pending=Session::Open(Journal,true);pending.Value)throw winrt::hresult_illegal_method_call(L"Finish the pending uninstall before reinstalling host support.");
        if(!repairRegistration)throw winrt::hresult_illegal_method_call(L"The protected repair registration handler is unavailable.");
        repairRegistration();return {{"Version",1},{"Success",true},{"Action","Repair"},{"GuestApprovalsChanged",false}};
    }
    if(action!=GuestFilesystemHostMaintenanceAction::Uninstall)throw winrt::hresult_invalid_argument();
    auto journal=Create(Journal);std::set<std::wstring> known,complete;
    for(auto const& id:Children(journal))
    {auto canonical=Hosted::Guid(id);auto record=Session::Open(std::wstring(Journal)+L"\\"+canonical);if(Ready(record))complete.emplace(canonical);known.emplace(canonical);}
    if(auto root=Session::Open(Session::MappingRoot,true);root.Value)
    {
        if(Session::Read(root,L"NanaBoxOwner")!=Session::MappingOwner)throw winrt::hresult_access_denied();
        for(auto const& user:Children(root))
        {
            if(!IsGuestFilesystemAccountSid(winrt::to_string(user)))throw winrt::hresult_access_denied();
            auto account=Session::Open(std::wstring(Session::MappingRoot)+L"\\"+user);
            for(auto const& managed:Children(account))
            {
                auto id=Hosted::Guid(managed);auto mapping=Session::FindMapping(user,id);if(!mapping)throw winrt::hresult_access_denied();
                Profile profile{user,id,mapping->Profile,mapping->Instance};Verify(installation,profile);
                if(!known.count(profile.Id)&&known.size()>=4096)throw winrt::hresult_invalid_argument(L"Hosted profile maintenance exceeds its bounded inventory.");
                auto record=Create(std::wstring(Journal)+L"\\"+profile.Id);
                if(complete.count(profile.Id)&&(Session::Read(record,L"UserSid")!=user||Session::Read(record,L"ManagedId")!=id||
                    Session::Read(record,L"Instance")!=profile.Instance))throw winrt::hresult_access_denied();
                Write(record,L"UserSid",user);Write(record,L"ManagedId",id);Write(record,L"Instance",profile.Instance);known.emplace(profile.Id);
                DWORD ready=1;auto code=::RegSetValueExW(record.Value,L"Ready",0,REG_DWORD,reinterpret_cast<BYTE const*>(&ready),sizeof(ready));
                if(code)winrt::throw_hresult(HRESULT_FROM_WIN32(code));complete.emplace(profile.Id);
            }
        }
    }
    winrt::check_win32(::RegFlushKey(journal.Value));
    Json pending=Json::array();auto module=known.empty()?nullptr:Session::WinFspModule();auto deadline=::GetTickCount64()+30000;
    for(auto const& id:known)
    {
        if(!complete.count(id)){pending.push_back({{"ProfileId",winrt::to_string(id)},{"Error","An incomplete journal entry has no matching protected mapping; it was retained"}});continue;}
        auto record=Session::Open(std::wstring(Journal)+L"\\"+id);Profile profile{Session::Read(record,L"UserSid"),Hosted::Guid(Session::Read(record,L"ManagedId")),id,Hosted::Guid(Session::Read(record,L"Instance"))};
        try
        {
            Verify(installation,profile);RemoveMapping(profile);
            auto instances=Instances(module,profile.Id);
            if(std::none_of(instances.begin(),instances.end(),[&](auto const& value){return Hosted::Guid(value)==profile.Instance;}))instances.push_back(profile.Instance);
            for(auto const& instance:instances)
            {
                auto now=::GetTickCount64();if(now>=deadline)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
                auto selected=profile;selected.Instance=instance;
                auto result=Stop(module,selected,static_cast<DWORD>((std::min)(deadline-now,5000ull)));
                if(result)throw winrt::hresult_error(HRESULT_FROM_WIN32(result));
            }
            WinFsp::GuestProfiles(module,installation.Frontend).RetireHosted(profile.Id);
            DeleteLeaf(std::wstring(Journal)+L"\\"+id);
        }
        catch(...)
        {auto error=Mile::WinRT::ToHResultError();pending.push_back({{"ProfileId",winrt::to_string(id)},{"Error",winrt::to_string(error.message())}});}
    }
    RetireUnmapped(installation,module,known,pending,deadline);
    if(!pending.empty())return {{"Version",1},{"Success",false},{"Action","Uninstall"},{"Pending",std::move(pending)},{"Forced",false}};
    auto removed=GuestFilesystemRpc::StartupRemoval::RemoveInstalledAndHistorical();Json policies=Json::array();bool unexpected=false;
    for(auto const& item:removed){unexpected=unexpected||item.UnexpectedRetained!=0;policies.push_back({{"Service",winrt::to_string(item.Name)},
        {"Removed",item.Removed},{"UnexpectedRetained",item.UnexpectedRetained}});}
    if(unexpected)return {{"Version",1},{"Success",false},{"Action","Uninstall"},{"Policies",std::move(policies)},{"UnexpectedPoliciesRetained",true}};
    RemoveDiscovery(installation);
    if(auto root=Session::Open(Session::MappingRoot,true);root.Value)
    {
        for(auto const& user:Children(root))DeleteLeaf(std::wstring(Session::MappingRoot)+L"\\"+user);
        DeleteLeaf(Session::MappingRoot);
    }
    DeleteLeaf(Journal);DeleteLeaf(Session::InstallationRoot);
    return {{"Version",1},{"Success",true},{"Action","Uninstall"},{"Policies",std::move(policies)},
        {"RuntimeServiceRemoved",false},{"GuestApprovalsChanged",false},{"InstalledFilesRetained",true},{"SignOutMayBeRequired",true}};
}
