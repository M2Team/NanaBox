// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "pch.h"
#include "CheckpointArtifactStore.h"
#include "HcsNamespaceReference.h"
#include <ShlObj.h>
#include <aclapi.h>
#include <sddl.h>
#include <filesystem>

namespace
{
    using Json=nlohmann::json;
    bool Trusted(PSID value)
    {return value&&(::IsWellKnownSid(value,WinLocalSystemSid)||::IsWellKnownSid(value,WinBuiltinAdministratorsSid));}
    std::uint64_t Number(Json const& value)
    {
        if(!value.is_number_integer()||(!value.is_number_unsigned()&&value.get<std::int64_t>()<0))throw winrt::hresult_invalid_argument();
        return value.get<std::uint64_t>();
    }
    template<class Enum>Enum Choice(Json const& value,std::initializer_list<std::pair<char const*,Enum>> options)
    {
        auto text=value.get<std::string>();for(auto const& option:options)if(text==option.first)return option.second;
        throw winrt::hresult_invalid_argument(L"Unknown checkpoint artifact schema value.");
    }
    char const* Kind(NanaBox::CheckpointArtifactKind value)
    {
        using E=NanaBox::CheckpointArtifactKind;
        switch(value){case E::VirtualDisk:return "VirtualDisk";case E::GuestState:return "GuestState";case E::RuntimeState:return "RuntimeState";case E::MemoryState:return "MemoryState";}
        throw winrt::hresult_invalid_argument();
    }
}

std::wstring NanaBox::CheckpointArtifactStore::Anchor()
{
    PWSTR common=nullptr;winrt::check_hresult(::SHGetKnownFolderPath(FOLDERID_ProgramData,0,nullptr,&common));
    struct Local{PWSTR Value;~Local(){::CoTaskMemFree(Value);}} storage{common};
    return(std::filesystem::path(common)/L"NanaBox"/L"CheckpointArtifacts.anchor").wstring();
}
NanaBox::CheckpointArtifactStore::CheckpointArtifactStore():Store(Anchor()){}

NanaBox::CheckpointArtifactStore::Guard::Guard()
{
    if(!::IsUserAnAdmin())throw winrt::hresult_access_denied();
    winrt::handle token;if(!::OpenThreadToken(::GetCurrentThread(),TOKEN_QUERY,TRUE,token.put()))
    {if(::GetLastError()!=ERROR_NO_TOKEN||!::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY,token.put()))winrt::throw_last_error();}
    DWORD appContainer=0,size=0;winrt::check_bool(::GetTokenInformation(token.get(),TokenIsAppContainer,&appContainer,sizeof(appContainer),&size));
    if(appContainer||::IsTokenRestricted(token.get()))throw winrt::hresult_access_denied();
    PSECURITY_DESCRIPTOR descriptor=nullptr;winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
        L"O:BAG:BAD:P(A;;GA;;;SY)(A;;GA;;;BA)",SDDL_REVISION_1,&descriptor,nullptr));
    struct Local{PSECURITY_DESCRIPTOR Value;~Local(){::LocalFree(Value);}} storage{descriptor};
    SECURITY_ATTRIBUTES attributes{sizeof(attributes),descriptor,FALSE};
    Mutex.attach(::CreateMutexW(&attributes,FALSE,L"Global\\NanaBox.CheckpointArtifacts.Policy.v1"));winrt::check_bool(bool(Mutex));
    PSID owner=nullptr;PACL acl=nullptr;PSECURITY_DESCRIPTOR actual=nullptr;
    winrt::check_win32(::GetSecurityInfo(Mutex.get(),SE_KERNEL_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,&owner,nullptr,&acl,nullptr,&actual));
    Local actualOwner{actual};if(!Trusted(owner)||!acl||!::IsValidAcl(acl)||acl->AceCount!=2)throw winrt::hresult_access_denied();
    bool system=false,administrators=false;
    for(DWORD index=0;index<acl->AceCount;++index)
    {
        void* raw=nullptr;winrt::check_bool(::GetAce(acl,index,&raw));auto header=static_cast<ACE_HEADER*>(raw);
        if(header->AceType!=ACCESS_ALLOWED_ACE_TYPE||header->AceFlags)throw winrt::hresult_access_denied();
        auto allow=static_cast<ACCESS_ALLOWED_ACE*>(raw);
        if(!Trusted(&allow->SidStart)||(allow->Mask!=GENERIC_ALL&&allow->Mask!=MUTEX_ALL_ACCESS))throw winrt::hresult_access_denied();
        system=system||::IsWellKnownSid(&allow->SidStart,WinLocalSystemSid);administrators=administrators||::IsWellKnownSid(&allow->SidStart,WinBuiltinAdministratorsSid);
    }
    if(!system||!administrators)throw winrt::hresult_access_denied();auto wait=::WaitForSingleObject(Mutex.get(),5000);
    if(wait==WAIT_TIMEOUT)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT),L"Checkpoint artifact metadata is busy.");
    if(wait!=WAIT_OBJECT_0&&wait!=WAIT_ABANDONED)winrt::throw_last_error();Held=true;
}
NanaBox::CheckpointArtifactStore::Guard::~Guard(){if(Held)::ReleaseMutex(Mutex.get());}

NanaBox::CheckpointCatalogSnapshot NanaBox::CheckpointArtifactStore::Read(Guard const&)const
{
    auto result=Store.Read();
    if(!result.Exists)
    {
        result.Value["ArtifactLedgerSchema"]=1;result.Value["Artifacts"]=Json::array();result.Value["Configurations"]=Json::array();
        result.Value["ExternalConsumers"]=Json::array();result.Value["CreationIntents"]=Json::array();
        result.Value["ReferenceLeases"]=Json::array();
    }
    Validate(result.Value);return result;
}
NanaBox::CheckpointCatalogSnapshot NanaBox::CheckpointArtifactStore::Commit(Guard const&,CheckpointCatalogSnapshot const& expected,Json next)const
{
    Validate(next);auto baseline=expected;
    // Read exposes normalized empty ledger fields without creating a metadata
    // file. The underlying catalog CAS still compares its exact raw default.
    if(!baseline.Exists)for(auto key:{"ArtifactLedgerSchema","Artifacts","Configurations","ExternalConsumers","CreationIntents","ReferenceLeases"})baseline.Value.erase(key);
    return Store.Commit(baseline,std::move(next));
}

nlohmann::json NanaBox::CheckpointArtifactStore::Describe(CheckpointArtifact const& value)
{
    return {{"Id",value.Id},{"Path",value.Path},{"StorageRoot",value.StorageRoot},{"BackingIdentity",value.BackingIdentity},{"OwnerConfiguration",value.OwnerConfiguration},
        {"CreationOperation",value.CreationOperation},{"RetirementOperation",value.RetirementOperation},{"Kind",Kind(value.Kind)},
        {"Origin",value.Origin==CheckpointArtifactOrigin::AcknowledgedCreation?"AcknowledgedCreation":value.Origin==CheckpointArtifactOrigin::Imported?"Imported":"Unknown"},
        {"Exposure",value.Exposure==CheckpointArtifactExposure::ClosedManaged?"ClosedManaged":value.Exposure==CheckpointArtifactExposure::KnownExternal?"KnownExternal":"Unknown"},
        {"State",value.State==CheckpointArtifactState::Live?"Live":value.State==CheckpointArtifactState::Retired?"Retired":value.State==CheckpointArtifactState::PendingDelete?"PendingDelete":"Deleted"},
        {"CreationTime",value.CreationTime},{"RetiredWriteTime",value.RetiredWriteTime},{"RetiredChangeTime",value.RetiredChangeTime},
        {"RetiredLength",value.RetiredLength},{"AllocatedBytes",value.AllocatedBytes},{"CreationFlushed",value.CreationFlushed}};
}
std::vector<NanaBox::CheckpointArtifact> NanaBox::CheckpointArtifactStore::Artifacts(Json const& ledger)
{
    auto const& entries=ledger.at("Artifacts");if(!entries.is_array()||entries.size()>65536)throw winrt::hresult_invalid_argument();
    std::vector<CheckpointArtifact> result;std::set<std::string> ids;
    for(auto const& entry:entries)
    {
        CheckpointArtifact value;value.Id=CanonicalNativeCheckpointId(entry.at("Id").get<std::string>());
        if(!ids.emplace(value.Id).second)throw winrt::hresult_invalid_argument();
        for(auto const& field:{std::pair{"Path",&value.Path},{"StorageRoot",&value.StorageRoot},{"BackingIdentity",&value.BackingIdentity},
            {"OwnerConfiguration",&value.OwnerConfiguration},{"CreationOperation",&value.CreationOperation},{"RetirementOperation",&value.RetirementOperation}})
        {auto text=entry.at(field.first).get<std::string>();if(text.size()>131072||text.find('\0')!=text.npos)throw winrt::hresult_invalid_argument();*field.second=std::move(text);}
        ValidateCheckpointArtifactIdentity(value.BackingIdentity);
        using K=CheckpointArtifactKind;using O=CheckpointArtifactOrigin;using E=CheckpointArtifactExposure;using S=CheckpointArtifactState;
        value.Kind=Choice<K>(entry.at("Kind"),{{"VirtualDisk",K::VirtualDisk},{"GuestState",K::GuestState},{"RuntimeState",K::RuntimeState},{"MemoryState",K::MemoryState}});
        value.Origin=Choice<O>(entry.at("Origin"),{{"AcknowledgedCreation",O::AcknowledgedCreation},{"Imported",O::Imported},{"Unknown",O::Unknown}});
        value.Exposure=Choice<E>(entry.at("Exposure"),{{"ClosedManaged",E::ClosedManaged},{"KnownExternal",E::KnownExternal},{"Unknown",E::Unknown}});
        value.State=Choice<S>(entry.at("State"),{{"Live",S::Live},{"Retired",S::Retired},{"PendingDelete",S::PendingDelete},{"Deleted",S::Deleted}});
        value.CreationTime=Number(entry.at("CreationTime"));value.RetiredWriteTime=Number(entry.at("RetiredWriteTime"));value.RetiredChangeTime=Number(entry.at("RetiredChangeTime"));
        value.RetiredLength=Number(entry.at("RetiredLength"));value.AllocatedBytes=Number(entry.at("AllocatedBytes"));
        if(!entry.at("CreationFlushed").is_boolean())throw winrt::hresult_invalid_argument();value.CreationFlushed=entry.at("CreationFlushed").get<bool>();
        if(value.Path.empty()||value.StorageRoot.empty()||value.OwnerConfiguration.empty())throw winrt::hresult_invalid_argument();
        if(!value.CreationOperation.empty())(void)CanonicalNativeCheckpointId(value.CreationOperation);
        if(!value.RetirementOperation.empty())(void)CanonicalNativeCheckpointId(value.RetirementOperation);
        result.push_back(std::move(value));
    }
    return result;
}
void NanaBox::CheckpointArtifactStore::Validate(Json const& ledger)
{
    if(!ledger.is_object()||(ledger.value("ArtifactLedgerSchema",0)!=1&&ledger.value("ArtifactLedgerSchema",0)!=2)||!ledger.at("Checkpoints").is_array()||!ledger.at("Checkpoints").empty()||
        !ledger.value("CurrentParentId",std::string()).empty())throw winrt::hresult_access_denied(L"The global artifact store contains a foreign schema.");
    (void)Number(ledger.at("Revision"));(void)Artifacts(ledger);
    for(auto key:{"Configurations","ExternalConsumers","CreationIntents","ReferenceLeases"})
        if(!ledger.at(key).is_array()||ledger.at(key).size()>65536)throw winrt::hresult_invalid_argument();
    for(auto const& lease:ledger.at("ReferenceLeases"))
    {
        auto target=HcsNamespaceReferenceTarget::Parse(lease);
        if(!target.NamespaceId.empty()&&ledger.at("ArtifactLedgerSchema")!=2)
            throw winrt::hresult_access_denied(L"A scoped reference requires the scoped artifact-store schema.");
    }
}
