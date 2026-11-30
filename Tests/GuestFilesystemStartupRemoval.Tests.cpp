// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#include "GuestFilesystemWinFspStartupRemoval.h"
#include "GuestFilesystemHosted.h"
#include <iostream>
#include <stdexcept>
#include <vector>

using namespace NanaBox::GuestFilesystemRpc;
namespace
{
    int Checks=0,Failures=0;
    void Check(bool value,char const* name){++Checks;if(!value){++Failures;std::cerr<<"FAIL: "<<name<<"\n";}}
    struct LocalSid {PSID Value=nullptr;~LocalSid(){if(Value)::LocalFree(Value);}};
    struct SidArray
    {
        PSID* Values=nullptr;DWORD Count=0;
        ~SidArray(){if(Values){for(DWORD i=0;i<Count;++i)::LocalFree(Values[i]);::LocalFree(Values);}}
    };
    struct Acl
    {
        std::vector<BYTE> Bytes=std::vector<BYTE>(4096);PACL Value=reinterpret_cast<PACL>(Bytes.data());
        Acl(){if(!::InitializeAcl(Value,static_cast<DWORD>(Bytes.size()),ACL_REVISION))throw std::runtime_error("InitializeAcl failed");}
        void Add(BYTE type,BYTE flags,DWORD mask,PSID sid)
        {
            DWORD size=static_cast<DWORD>(sizeof(ACCESS_ALLOWED_ACE)-sizeof(DWORD)+::GetLengthSid(sid));
            std::vector<BYTE> storage(size);auto ace=reinterpret_cast<ACCESS_ALLOWED_ACE*>(storage.data());
            ace->Header.AceType=type;ace->Header.AceFlags=flags;ace->Header.AceSize=static_cast<WORD>(size);ace->Mask=mask;
            if(!::CopySid(size-FIELD_OFFSET(ACCESS_ALLOWED_ACE,SidStart),&ace->SidStart,sid)||
                !::AddAce(Value,ACL_REVISION,MAXDWORD,ace,size))throw std::runtime_error("AddAce failed");
        }
    };
    std::vector<std::vector<BYTE>> Aces(PACL acl)
    {
        std::vector<std::vector<BYTE>> result;
        for(DWORD i=0;i<acl->AceCount;++i){void* p=nullptr;if(!::GetAce(acl,i,&p))throw std::runtime_error("GetAce failed");auto size=static_cast<ACE_HEADER*>(p)->AceSize;result.emplace_back(static_cast<BYTE*>(p),static_cast<BYTE*>(p)+size);}
        return result;
    }
}
int main()
{
    using namespace NanaBox::GuestFilesystemRpc::StartupRemoval;
    bool nonSystemRejected=false;
    try {NanaBox::GuestFilesystemHosted::RequireSystem();}
    catch(NanaBox::GuestFilesystemHosted::Failure const& error){nonSystemRejected=error.Code==ERROR_ACCESS_DENIED;}
    Check(nonSystemRejected,"non-SYSTEM caller is refused before host maintenance setup");
    auto system=LocalSid{};auto users=LocalSid{};
    // Use SDDL conversion for stable synthetic trustees, and the production-derived startup SID.
    if(!::ConvertStringSidToSidW(L"S-1-5-18",&system.Value)||!::ConvertStringSidToSidW(L"S-1-5-32-545",&users.Value))return 2;
    SidArray groups,caps;using Derive=BOOL(WINAPI*)(LPCWSTR,PSID**,DWORD*,PSID**,DWORD*);
    auto module=::LoadLibraryExW(L"kernelbase.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if(!module)return 2;auto derive=reinterpret_cast<Derive>(::GetProcAddress(module,"DeriveCapabilitySidsFromName"));
    if(!derive||!derive(L"NanaBox.GuestFilesystem.WinFspServiceStartup.v1",&groups.Values,&groups.Count,&caps.Values,&caps.Count)||groups.Count!=1)return 2;
    auto startup=groups.Values[0];constexpr DWORD targetMask=SERVICE_QUERY_CONFIG|SERVICE_QUERY_STATUS|SERVICE_START;
    Acl acl;acl.Add(ACCESS_ALLOWED_ACE_TYPE,0,SERVICE_QUERY_CONFIG,system.Value);
    acl.Add(ACCESS_ALLOWED_ACE_TYPE,0,targetMask,startup);
    acl.Add(ACCESS_ALLOWED_ACE_TYPE,0,targetMask-1,startup);
    acl.Add(ACCESS_ALLOWED_ACE_TYPE,CONTAINER_INHERIT_ACE,targetMask,startup);
    acl.Add(ACCESS_DENIED_ACE_TYPE,0,targetMask,startup);
    acl.Add(ACCESS_ALLOWED_ACE_TYPE,0,targetMask,users.Value);
    auto original=Aces(acl.Value);Result result;auto output=Filter(acl.Value,targetMask,result);auto filtered=reinterpret_cast<PACL>(output.data());
    Check(result.Removed==1,"exact allow ACE removed once");
    Check(result.UnexpectedRetained==3,"wrong-mask, inherited, and deny capability ACEs are reported retained");
    auto actual=Aces(filtered);std::vector<std::vector<BYTE>> expected;
    for(std::size_t i=0;i<original.size();++i)if(i!=1)expected.push_back(original[i]);
    Check(actual==expected,"all non-target ACEs are retained byte-for-byte and in order");
    Result none;auto again=Filter(filtered,targetMask,none);
    Check(none.Removed==0&&again==output,"reapplying exact removal is idempotent");
    Check(OwnedServiceName(L"WinFsp")&&OwnedServiceName(L"winfsp+22")&&OwnedServiceName(L"WinFsp+Driver_1-x"),
        "official base and bounded versioned service names are owned");
    Check(!OwnedServiceName(L"WinFsp+" )&&!OwnedServiceName(L"WinFsp+2.2/other")&&
        !OwnedServiceName(L"WinFspOther")&&!OwnedServiceName(L"OtherWinFsp"),"foreign or malformed service names are excluded");
    std::cout<<"Guest filesystem startup removal tests: "<<Checks<<" checks, "<<Failures<<" failures\n";
    ::FreeLibrary(module);return Failures?1:0;
}
