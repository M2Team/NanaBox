#include "pch.h"
#include "GuestFilesystemProvisioning.h"
#include "GuestFilesystemNamespaceLock.h"
#include "GuestFilesystemHostRegistration.h"
#include "GuestFilesystemUsers.h"
#include "GuestFilesystemApproval.h"
#include "RuntimeService.h"
#include "../GuestTool/GuestFilesystemSessionSupport.h"
#include <set>
#include <ShlObj.h>

namespace
{
    namespace Session=NanaBox::GuestFilesystemSession;
    namespace Hosted=NanaBox::GuestFilesystemHosted;
    namespace WinFsp=NanaBox::WinFsp;
    using Json=nlohmann::json;
    std::wstring NewId(){GUID value{};winrt::check_hresult(::CoCreateGuid(&value));wchar_t text[39]{};winrt::check_bool(::StringFromGUID2(value,text,ARRAYSIZE(text))!=0);return Hosted::Guid(text);}
    using Lock=NanaBox::GuestFilesystemNamespaceLock;
    void Write(Session::Key const& key,wchar_t const* name,std::wstring const& value)
    {auto code=::RegSetValueExW(key.Value,name,0,REG_SZ,reinterpret_cast<BYTE const*>(value.c_str()),static_cast<DWORD>((value.size()+1)*sizeof(wchar_t)));if(code)winrt::throw_hresult(HRESULT_FROM_WIN32(code));}
    Session::Key Create(std::wstring const& path,bool marker)
    {
        auto existing=Session::Open(path,true,KEY_READ|KEY_WRITE|READ_CONTROL);if(existing.Value)
        {if(marker&&Session::Read(existing,L"NanaBoxOwner")!=Session::MappingOwner)throw winrt::hresult_access_denied();return existing;}
        Hosted::Local descriptor;winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
            L"O:BAG:BAD:P(A;CI;KA;;;SY)(A;CI;KA;;;BA)(A;CI;KR;;;BU)",SDDL_REVISION_1,reinterpret_cast<PSECURITY_DESCRIPTOR*>(&descriptor.Value),nullptr));
        SECURITY_ATTRIBUTES attributes{sizeof(attributes),descriptor.Value,FALSE};Session::Key result;DWORD disposition=0;
        auto code=::RegCreateKeyExW(HKEY_LOCAL_MACHINE,path.c_str(),0,nullptr,0,KEY_READ|KEY_WRITE|READ_CONTROL|KEY_WOW64_64KEY,&attributes,&result.Value,&disposition);
        if(code)winrt::throw_hresult(HRESULT_FROM_WIN32(code));Session::TrustedRegistry(result.Value);
        if(disposition!=REG_CREATED_NEW_KEY)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_RETRY));
        if(marker)Write(result,L"NanaBoxOwner",Session::MappingOwner);return result;
    }
    Json Approval(std::wstring const& managed,std::uint64_t revision)
    {
        auto catalog=NanaBox::ExecuteRuntimeServiceAction({{"Action","List"}});
        if(!catalog.value("Success",false)||!catalog.at("Machines").is_array())throw winrt::hresult_error(E_FAIL,L"Protected runtime discovery failed.");
        Json selected;for(auto const& entry:catalog.at("Machines"))
            if(Hosted::Guid(winrt::to_hstring(entry.at("Id").get<std::string>()).c_str())==managed)
            {if(!selected.is_null())throw winrt::hresult_access_denied();selected=entry.at("GuestFilesystemApproval");}
        if(selected.is_null()||NanaBox::GuestFilesystemApprovalRevision(selected.at("Revision"))!=revision)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"Host approval changed before filesystem setup.");
        return selected;
    }
    struct Installation {std::wstring Frontend,Host,Root;};
    Installation Installed()
    {
        auto key=Session::Open(Session::InstallationRoot);
        if(Session::Read(key,L"NanaBoxOwner")!=Session::InstallationOwner)throw winrt::hresult_access_denied();
        auto service=Session::Read(key,L"RuntimeService");if(service!=L"NanaBox.Runtime")throw winrt::hresult_access_denied();
        return {Session::Read(key,L"Frontend"),Session::Read(key,L"Host"),Session::Read(key,L"RuntimeRoot")};
    }
    void VerifyProfile(Installation const& installation,std::wstring const& managed,std::wstring const& user,Session::Mapping const& mapping)
    {
        WinFsp::HostedGuestProfile value{mapping.Profile,managed,installation.Root,L"NanaBox.Runtime",user};
        auto prepared=WinFsp::GuestProfiles::PrepareHosted(value);
        auto path=L"SOFTWARE\\WOW6432Node\\WinFsp\\Services\\"+prepared.BootstrapClass;auto key=Session::Open(path);
        if(Session::Read(key,L"CommandLine")!=prepared.BootstrapCommand||
            !Session::Equal(WinFsp::GuestProfiles::HostedExecutable(mapping.Profile,WinFsp::HostedProfileRole::Bootstrap),installation.Frontend)||
            !Session::Equal(WinFsp::GuestProfiles::HostedExecutable(mapping.Profile,WinFsp::HostedProfileRole::Host),installation.Host))
            throw winrt::hresult_access_denied(L"The existing hosted profile targets another VM, account or installation.");
    }
    std::vector<std::pair<std::wstring,Session::Mapping>> Existing(std::wstring const& managed)
    {
        std::vector<std::pair<std::wstring,Session::Mapping>> result;auto root=Session::Open(Session::MappingRoot,true);if(!root.Value)return result;
        if(Session::Read(root,L"NanaBoxOwner")!=Session::MappingOwner)throw winrt::hresult_access_denied();
        for(DWORD index=0;;++index)
        {
            wchar_t name[256]{};DWORD count=ARRAYSIZE(name);auto code=::RegEnumKeyExW(root.Value,index,name,&count,nullptr,nullptr,nullptr,nullptr);
            if(code==ERROR_NO_MORE_ITEMS)break;if(code)winrt::throw_hresult(HRESULT_FROM_WIN32(code));
            if(index>=4096)throw winrt::hresult_invalid_argument();
            auto sid=winrt::to_string(std::wstring_view(name,count));if(!NanaBox::IsGuestFilesystemAccountSid(sid))throw winrt::hresult_access_denied();
            if(auto value=Session::FindMapping(name,managed))result.emplace_back(name,std::move(*value));
        }
        return result;
    }
}

nlohmann::json NanaBox::ReconcileGuestFilesystemProfiles(std::string const& id,std::uint64_t revision)
{
    Lock lock;auto managed=Hosted::Guid(winrt::to_hstring(id).c_str());auto approval=Approval(managed,revision);
    auto access=ToGuestFilesystemAccess(approval.at("Access"));ValidateGuestFilesystemAccess(access);auto old=Existing(managed);
    if(!access.Enabled&&old.empty())return {{"Version",1},{"Success",true},{"Id",id},{"ApprovalRevision",revision},{"Users",Json::array()},{"RetirementPending",Json::array()},{"Mounted",false}};
    if(access.Enabled)EnsureGuestFilesystemHostRegistration();auto installation=Installed();
    auto frontendPin=WinFsp::GuestProfiles(nullptr,installation.Frontend).PinExecutable();
    auto hostPin=WinFsp::GuestProfiles(nullptr,installation.Host).PinExecutable();auto module=Session::WinFspModule();
    WinFsp::GuestProfiles profiles(module,installation.Frontend);std::set<std::wstring> approved;
    if(access.Enabled)for(auto const& sid:access.AuthorizedUserSids)
    {auto selected=ResolveGuestFilesystemUserSid(sid);approved.emplace(winrt::to_hstring(selected.Sid).c_str());}
    for(auto const& [user,mapping]:old)VerifyProfile(installation,managed,user,mapping);
    Json retained=Json::array(),prepared=Json::array();
    for(auto const& [user,mapping]:old)if(!approved.count(user))
    {
        auto path=std::wstring(Session::MappingRoot)+L"\\"+user+L"\\"+managed;
        auto current=Session::FindMapping(user,managed);if(!current||current->Profile!=mapping.Profile)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_RETRY));
        auto code=::RegDeleteKeyExW(HKEY_LOCAL_MACHINE,path.c_str(),KEY_WOW64_64KEY,0);if(code)winrt::throw_hresult(HRESULT_FROM_WIN32(code));
        try{profiles.RetireHosted(mapping.Profile);}
        catch(...){retained.push_back({{"UserSid",winrt::to_string(user)},{"RetirementPending",true}});}
    }
    for(auto const& user:approved)
    {
        if(auto existing=Session::FindMapping(user,managed))
        {VerifyProfile(installation,managed,user,*existing);prepared.push_back({{"UserSid",winrt::to_string(user)},{"Provisioned",true}});continue;}
        auto profile=NewId(),instance=NewId();WinFsp::HostedGuestProfile value{profile,managed,installation.Root,L"NanaBox.Runtime",user};
        profiles.RegisterHosted(value,installation.Host);
        auto parent=Create(L"SOFTWARE\\NanaBox",false);auto root=Create(Session::MappingRoot,true);
        auto account=Create(std::wstring(Session::MappingRoot)+L"\\"+user,false);
        auto mapping=Create(std::wstring(Session::MappingRoot)+L"\\"+user+L"\\"+managed,true);
        Write(mapping,L"Instance",instance);Write(mapping,L"Profile",profile);
        prepared.push_back({{"UserSid",winrt::to_string(user)},{"Provisioned",true}});
    }
    (void)Approval(managed,revision);
    return {{"Version",1},{"Success",true},{"Id",id},{"ApprovalRevision",revision},{"Users",std::move(prepared)},
        {"RetirementPending",std::move(retained)},{"Mounted",false}};
}
