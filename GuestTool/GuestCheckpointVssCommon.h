// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#ifdef _WIN32
#include <windows.h>
#include <vss.h>
#include <sddl.h>
#include <aclapi.h>
#include <objbase.h>
#include <cguid.h>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#pragma comment(lib,"advapi32.lib")
#pragma comment(lib,"ole32.lib")
#pragma comment(lib,"uuid.lib")

namespace NanaBox::GuestCheckpoint::Vss
{
    inline constexpr GUID ProviderId{0x5932c423,0x72d1,0x4a38,{0x82,0xca,0xba,0x6b,0x4c,0xc3,0x70,0xda}};
    inline constexpr GUID ProviderClass{0x72da615f,0x07f7,0x4ed7,{0x88,0xed,0xc8,0x86,0x1d,0x6b,0xbc,0x53}};
    inline constexpr GUID ProviderVersion{0x03b505a1,0x1ed1,0x44f4,{0x96,0xb0,0x85,0x27,0x2d,0xb7,0xe6,0x52}};
    inline constexpr wchar_t ServiceName[]=L"NanaBoxGuestCheckpointVss";
    inline constexpr wchar_t RequestGate[]=L"Global\\NanaBox.GuestCheckpoint.Vss.Request";
    inline constexpr DWORD FreezeBudget=8000;
    struct Handle
    {
        HANDLE Value=nullptr;Handle()=default;explicit Handle(HANDLE value):Value(value){}
        Handle(Handle&& other)noexcept:Value(std::exchange(other.Value,nullptr)){}
        Handle& operator=(Handle&& other)noexcept
        {if(this!=&other){if(Value&&Value!=INVALID_HANDLE_VALUE)::CloseHandle(Value);Value=std::exchange(other.Value,nullptr);}return *this;}
        Handle(Handle const&)=delete;Handle& operator=(Handle const&)=delete;
        ~Handle(){if(Value&&Value!=INVALID_HANDLE_VALUE)::CloseHandle(Value);}
    };
    struct Local {void* Value=nullptr;~Local(){::LocalFree(Value);}};
    inline void Check(HRESULT result){if(FAILED(result))throw std::runtime_error("Guest VSS operation failed");}
    inline void Win32(BOOL result){if(!result){auto code=::GetLastError();Check(HRESULT_FROM_WIN32(code?code:ERROR_GEN_FAILURE));}}
    inline std::wstring Guid(GUID const& value)
    {wchar_t text[39]{};if(!::StringFromGUID2(value,text,39))throw std::runtime_error("Invalid VSS snapshot-set identity");return text;}
    inline void RequireSystem()
    {
        Handle token;Win32(::OpenProcessToken(::GetCurrentProcess(),TOKEN_QUERY,&token.Value));
        BYTE data[sizeof(TOKEN_USER)+SECURITY_MAX_SID_SIZE]{};DWORD bytes=0;
        Win32(::GetTokenInformation(token.Value,TokenUser,data,sizeof(data),&bytes));
        if(!::IsWellKnownSid(reinterpret_cast<TOKEN_USER*>(data)->User.Sid,WinLocalSystemSid))
            throw std::runtime_error("The VSS integration requires the guest LocalSystem service");
        Handle thread;
        if(::OpenThreadToken(::GetCurrentThread(),TOKEN_QUERY,TRUE,&thread.Value)||::GetLastError()!=ERROR_NO_TOKEN)
            throw std::runtime_error("VSS setup cannot impersonate a caller");
    }
    inline void TrustedObject(HANDLE object)
    {
        PSID owner=nullptr;PACL acl=nullptr;Local descriptor;
        auto code=::GetSecurityInfo(object,SE_KERNEL_OBJECT,OWNER_SECURITY_INFORMATION|DACL_SECURITY_INFORMATION,&owner,nullptr,&acl,nullptr,
            reinterpret_cast<PSECURITY_DESCRIPTOR*>(&descriptor.Value));
        if(code||!owner||!::IsWellKnownSid(owner,WinLocalSystemSid)||!acl)throw std::runtime_error("Untrusted guest VSS rendezvous");
        for(DWORD i=0;i<acl->AceCount;++i)
        {
            void* value=nullptr;Win32(::GetAce(acl,i,&value));auto header=static_cast<ACE_HEADER*>(value);
            if(header->AceFlags&INHERIT_ONLY_ACE)continue;
            if(header->AceType!=ACCESS_ALLOWED_ACE_TYPE||!::IsWellKnownSid(&static_cast<ACCESS_ALLOWED_ACE*>(value)->SidStart,WinLocalSystemSid))
                throw std::runtime_error("Guest VSS rendezvous grants another identity access");
        }
    }
    struct Security
    {
        Local Descriptor;SECURITY_ATTRIBUTES Attributes{};
        Security()
        {
            Win32(::ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:SYG:SYD:P(A;;GA;;;SY)",SDDL_REVISION_1,
                reinterpret_cast<PSECURITY_DESCRIPTOR*>(&Descriptor.Value),nullptr));
            Attributes={sizeof(Attributes),Descriptor.Value,FALSE};
        }
    };
    inline std::wstring Name(GUID const& set,wchar_t const* role)
    {if(::IsEqualGUID(set,GUID{}))throw std::runtime_error("A nonzero VSS set is required");return L"Global\\NanaBox.GuestCheckpoint.Vss."+Guid(set)+L"."+role;}
    inline Handle Event(GUID const& set,wchar_t const* role,bool create)
    {
        auto name=Name(set,role);Handle result;
        if(create)
        {
            Security security;result.Value=::CreateEventW(&security.Attributes,TRUE,FALSE,name.c_str());auto code=::GetLastError();
            Win32(result.Value!=nullptr);if(code==ERROR_ALREADY_EXISTS)throw std::runtime_error("The VSS rendezvous already exists");
        }
        else{result.Value=::OpenEventW(SYNCHRONIZE|EVENT_MODIFY_STATE|READ_CONTROL,FALSE,name.c_str());Win32(result.Value!=nullptr);}
        TrustedObject(result.Value);return result;
    }
    // Pre-opened shared memory only; CommitSnapshots performs no disk/log I/O.
    struct alignas(8) SharedState {volatile LONG64 StartedTick=0;volatile LONG Phase=0;LONG Version=1;};
    class Rendezvous
    {
        Handle Mapping;
    public:
        Handle Frozen,Thaw,TimedOut;
        SharedState* State=nullptr;
        Rendezvous(GUID const& set,bool create):Frozen(Event(set,L"Frozen",create)),Thaw(Event(set,L"Thaw",create)),TimedOut(Event(set,L"TimedOut",create))
        {
            auto name=Name(set,L"State");
            if(create)
            {
                Security security;Mapping.Value=::CreateFileMappingW(INVALID_HANDLE_VALUE,&security.Attributes,PAGE_READWRITE,0,sizeof(SharedState),name.c_str());
                auto code=::GetLastError();Win32(Mapping.Value!=nullptr);if(code==ERROR_ALREADY_EXISTS)throw std::runtime_error("The VSS state already exists");
            }
            else{Mapping.Value=::OpenFileMappingW(FILE_MAP_ALL_ACCESS|READ_CONTROL,FALSE,name.c_str());Win32(Mapping.Value!=nullptr);}
            TrustedObject(Mapping.Value);State=static_cast<SharedState*>(::MapViewOfFile(Mapping.Value,FILE_MAP_ALL_ACCESS,0,0,sizeof(SharedState)));
            Win32(State!=nullptr);if(create){State->Version=1;State->StartedTick=0;State->Phase=0;}
            if(State->Version!=1){::UnmapViewOfFile(State);State=nullptr;throw std::runtime_error("Unsupported VSS shared state");}
        }
        ~Rendezvous(){if(State)::UnmapViewOfFile(State);}
        Rendezvous(Rendezvous const&)=delete;
        Rendezvous& operator=(Rendezvous const&)=delete;
    };
}
#endif
