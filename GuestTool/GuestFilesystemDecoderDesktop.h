// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemDecoderToken.h"
#include "GuestFilesystemDesktopProtocol.h"
#include "WinFspGuestProfile.h"
#include <sddl.h>
#include <tlhelp32.h>
#include <algorithm>
#include <memory>
#pragma comment(lib, "user32.lib")

namespace NanaBox::GuestFilesystemRpc
{
    enum class DecoderObject { WindowStation, Desktop, Process, Thread, StopEvent, BusyEvent, Job };

    // Only SYSTEM and this exact user/restriction pair receive access. Broad
    // Users/Everyone ACEs here would let unrelated decoders share the object.
    class DecoderObjectSecurity
    {
        PSECURITY_DESCRIPTOR Value = nullptr;
        static std::wstring Text(PSID Sid)
        {
            LPWSTR String = nullptr;
            if (!::ConvertSidToStringSidW(Sid, &String)) throw Error("Cannot encode decoder identity", ::GetLastError());
            struct Local { LPWSTR Value; ~Local() { ::LocalFree(Value); } } Owner{String};
            return String;
        }
        static std::wstring Mask(DWORD Access)
        {
            wchar_t String[11]{};
            if (::swprintf_s(String, ARRAYSIZE(String), L"0x%08lX", Access) < 0)
                throw Error("Cannot encode decoder object access", ERROR_INVALID_PARAMETER);
            return String;
        }
    public:
        DecoderObjectSecurity(DecoderToken const& Token, DecoderObject Kind)
        {
            DWORD User = 0, Restricted = 0;
            switch (Kind)
            {
            case DecoderObject::WindowStation: User = Restricted = WINSTA_ALL_ACCESS | READ_CONTROL; break;
            case DecoderObject::Desktop: User = Restricted = 0x01ff | READ_CONTROL; break;
            case DecoderObject::Process: User = Restricted = PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE; break;
            case DecoderObject::Thread: User = Restricted = THREAD_QUERY_LIMITED_INFORMATION | SYNCHRONIZE; break;
            case DecoderObject::StopEvent: User = Restricted = SYNCHRONIZE; break;
            case DecoderObject::BusyEvent: User = SYNCHRONIZE; Restricted = EVENT_MODIFY_STATE; break;
            case DecoderObject::Job: User = Restricted = JOB_OBJECT_QUERY | SYNCHRONIZE; break;
            default: throw Error("Invalid decoder object kind", ERROR_INVALID_PARAMETER);
            }
            // Both normal and restricting access checks must succeed. The user
            // ACE therefore also needs the restricted side's operation rights.
            User |= Restricted;
            auto Descriptor = std::wstring(L"O:SYG:SYD:P(A;;GA;;;SY)(A;;") + Mask(User) + L";;;" +
                Text(Token.UserIdentity()) + L")(A;;" + Mask(Restricted) + L";;;" + Text(Token.Capability()) + L")";
            if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(Descriptor.c_str(), SDDL_REVISION_1, &Value, nullptr))
                throw Error("Cannot create decoder object security", ::GetLastError());
        }
        ~DecoderObjectSecurity() { ::LocalFree(Value); }
        DecoderObjectSecurity(DecoderObjectSecurity const&) = delete;
        DecoderObjectSecurity& operator=(DecoderObjectSecurity const&) = delete;
        PSECURITY_DESCRIPTOR Get() const noexcept { return Value; }
        SECURITY_ATTRIBUTES Attributes() const noexcept { return {sizeof(SECURITY_ATTRIBUTES), Value, FALSE}; }
    };

    class DecoderDesktop
    {
        struct Station
        {
            HWINSTA Value = nullptr;
            ~Station() { if (Value) ::CloseWindowStation(Value); }
        } WindowStation;
        struct DesktopHandle
        {
            HDESK Value = nullptr;
            ~DesktopHandle() { if (Value) ::CloseDesktop(Value); }
        } Desktop;
        std::wstring QualifiedName;
        struct Handle
        {
            HANDLE Value=nullptr;
            ~Handle(){if(Value&&Value!=INVALID_HANDLE_VALUE)::CloseHandle(Value);}
        };
        struct RemoteLifetime
        {
            WinFsp::GuestProfiles::PinnedExecutable Image;
            Handle Process,Job,Stop;
            PTP_WAIT ExitWait=nullptr;
            static void CALLBACK OnExit(PTP_CALLBACK_INSTANCE,void* context,PTP_WAIT,TP_WAIT_RESULT)
            {delete static_cast<RemoteLifetime*>(context);}
            explicit RemoteLifetime(WinFsp::GuestProfiles::PinnedExecutable image):Image(std::move(image))
            {
                ExitWait=::CreateThreadpoolWait(OnExit,this,nullptr);
                if(!ExitWait)throw Error("Cannot retain desktop setup lifetime",::GetLastError());
            }
            ~RemoteLifetime(){if(ExitWait)::CloseThreadpoolWait(ExitWait);}
            void Retire()noexcept
            {
                if(Stop.Value)::SetEvent(Stop.Value);
                if(Process.Value&&::WaitForSingleObject(Process.Value,5000)!=WAIT_OBJECT_0)
                {
                    if(Job.Value)::TerminateJobObject(Job.Value,ERROR_PROCESS_ABORTED);
                    // A termination request is not actual exit. Keep the image,
                    // job and process guards until the preallocated wait fires.
                    ::SetThreadpoolWait(ExitWait,Process.Value,nullptr);
                    return;
                }
                delete this;
            }
        };
        struct RemoteDeleter{void operator()(RemoteLifetime* value)const noexcept{if(value)value->Retire();}};
        std::unique_ptr<RemoteLifetime,RemoteDeleter> Remote;

        static void RequireSetupContext()
        {
            // SetProcessWindowStation changes process-wide state. This helper
            // belongs in a dedicated, single-threaded headless setup process,
            // before starting RPC/listener/GUI threads; never in the UI process.
            HANDLE Token = nullptr;
            if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &Token))
                throw Error("Cannot identify decoder setup process", ::GetLastError());
            Handle Owner{Token};
            alignas(TOKEN_USER) BYTE User[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{}; DWORD Size = 0, Session = MAXDWORD;
            if (!::GetTokenInformation(Token, TokenUser, User, sizeof(User), &Size) ||
                !::IsWellKnownSid(reinterpret_cast<TOKEN_USER*>(User)->User.Sid, WinLocalSystemSid) ||
                !::ProcessIdToSessionId(::GetCurrentProcessId(), &Session) || Session != 0)
                throw Error("Decoder desktop setup requires a SYSTEM session-zero helper", ERROR_ACCESS_DENIED);
            HANDLE Effective = nullptr;
            if (::OpenThreadToken(::GetCurrentThread(), TOKEN_QUERY, TRUE, &Effective))
            { ::CloseHandle(Effective); throw Error("Decoder setup must not impersonate a client", ERROR_ACCESS_DENIED); }
            if (::GetLastError() != ERROR_NO_TOKEN)
                throw Error("Cannot inspect decoder setup context", ERROR_ACCESS_DENIED);
        }
        static void RequireSetupProcess(DWORD Timeout,HANDLE Owner,HANDLE Cancel)
        {
            if(Timeout==INFINITE)throw Error("A bounded desktop preparation budget is required",ERROR_INVALID_PARAMETER);
            RequireSetupContext();auto Deadline=::GetTickCount64()+Timeout;
            for(;;)
            {
                auto Canceled=[&](DWORD Delay)
                {
                    HANDLE Events[2]{};DWORD Count=0,OwnerIndex=MAXDWORD,CancelIndex=MAXDWORD;
                    if(Owner){OwnerIndex=Count;Events[Count++]=Owner;}
                    if(Cancel){CancelIndex=Count;Events[Count++]=Cancel;}
                    if(!Count){if(Delay)::Sleep(Delay);return;}
                    auto Wait=::WaitForMultipleObjects(Count,Events,FALSE,Delay);
                    if(Wait==WAIT_FAILED)throw Error("Cannot observe desktop setup cancellation",::GetLastError());
                    if(OwnerIndex!=MAXDWORD&&Wait==WAIT_OBJECT_0+OwnerIndex)throw Error("Desktop setup owner exited",ERROR_PROCESS_ABORTED);
                    if(CancelIndex!=MAXDWORD&&Wait==WAIT_OBJECT_0+CancelIndex)throw Error("Desktop setup was canceled",ERROR_CANCELLED);
                };
                Canceled(0);
                Handle Snapshot{::CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD,0)};
                if(Snapshot.Value==INVALID_HANDLE_VALUE)throw Error("Cannot inspect decoder setup threads",::GetLastError());
                THREADENTRY32 Entry{};Entry.dwSize=sizeof(Entry);DWORD Threads=0;
                if(!::Thread32First(Snapshot.Value,&Entry))throw Error("Cannot inspect decoder setup threads",::GetLastError());
                do {if(Entry.th32OwnerProcessID==::GetCurrentProcessId())++Threads;}while(::Thread32Next(Snapshot.Value,&Entry));
                if(::GetLastError()!=ERROR_NO_MORE_FILES)throw Error("Cannot enumerate decoder setup threads",::GetLastError());
                if(Threads==1){Canceled(0);return;}
                auto Now=::GetTickCount64();
                if(!Timeout||Now>=Deadline)throw Error("Decoder desktop setup requires a dedicated single-threaded helper",ERROR_BUSY);
                Canceled(static_cast<DWORD>((std::min)(250ULL,Deadline-Now)));
            }
        }
    public:
        // Create private objects in a small protected SYSTEM process. The full
        // broker may own COM/RPC/loader threads and never changes its station.
        // This lifetime is retained by DecoderProcess until its actual exit.
        DecoderDesktop(DecoderToken const& Token,WinFsp::GuestProfiles::PinnedExecutable Helper,HANDLE Owner,HANDLE Cancel)
        {
            RequireSetupContext();
            Remote.reset(new RemoteLifetime(std::move(Helper)));
            GUID id{};wchar_t text[39]{};
            if(FAILED(::CoCreateGuid(&id))||!::StringFromGUID2(id,text,ARRAYSIZE(text)))throw Error("Cannot allocate desktop identity",ERROR_GEN_FAILURE);
            auto name=std::wstring(L"NanaBox.GuestFiles.")+text;
            DecoderObjectSecurity station(Token,DecoderObject::WindowStation),desktop(Token,DecoderObject::Desktop);
            PSECURITY_DESCRIPTOR security=nullptr;
            if(!::ConvertStringSecurityDescriptorToSecurityDescriptorW(L"O:SYG:SYD:P(A;;GA;;;SY)",SDDL_REVISION_1,&security,nullptr))
                throw Error("Cannot protect desktop setup controls",::GetLastError());
            struct LocalSecurity{PSECURITY_DESCRIPTOR Value;~LocalSecurity(){::LocalFree(Value);}} securityOwner{security};
            SECURITY_ATTRIBUTES attributes{sizeof(attributes),security,FALSE};
            Handle section{::CreateFileMappingW(INVALID_HANDLE_VALUE,&attributes,PAGE_READWRITE,0,sizeof(NBGFS_DESKTOP_SETUP),nullptr)};
            Handle ready{::CreateEventW(&attributes,TRUE,FALSE,nullptr)};
            Remote->Stop.Value=::CreateEventW(&attributes,TRUE,FALSE,nullptr);
            Remote->Job.Value=::CreateJobObjectW(&attributes,nullptr);
            if(!section.Value||!ready.Value||!Remote->Stop.Value||!Remote->Job.Value)throw Error("Cannot create desktop setup controls",::GetLastError());
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
            limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE|JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
            limits.BasicLimitInformation.ActiveProcessLimit=1;
            if(!::SetInformationJobObject(Remote->Job.Value,JobObjectExtendedLimitInformation,&limits,sizeof(limits)))
                throw Error("Cannot constrain desktop setup process",::GetLastError());
            auto request=static_cast<NBGFS_DESKTOP_SETUP*>(::MapViewOfFile(section.Value,FILE_MAP_READ|FILE_MAP_WRITE,0,0,sizeof(NBGFS_DESKTOP_SETUP)));
            if(!request)throw Error("Cannot map desktop setup request",::GetLastError());
            struct View{void* Value;~View(){::UnmapViewOfFile(Value);}} view{request};
            request->Magic=NBGFS_DESKTOP_MAGIC;request->Size=sizeof(*request);request->Result=ERROR_IO_PENDING;
            if(name.size()>=ARRAYSIZE(request->Name))throw Error("Invalid desktop setup identity",ERROR_INVALID_NAME);
            std::copy(name.begin(),name.end(),request->Name);request->Name[name.size()]=0;
            request->StationBytes=::GetSecurityDescriptorLength(station.Get());request->DesktopBytes=::GetSecurityDescriptorLength(desktop.Get());
            if(request->StationBytes>NBGFS_DESKTOP_SD_BYTES||request->DesktopBytes>NBGFS_DESKTOP_SD_BYTES)
                throw Error("Desktop setup descriptor exceeds protocol limit",ERROR_INVALID_SECURITY_DESCR);
            ::CopyMemory(request->StationSecurity,station.Get(),request->StationBytes);
            ::CopyMemory(request->DesktopSecurity,desktop.Get(),request->DesktopBytes);
            // Duplicate only these four explicit handles as inheritable. No
            // guest/decoder/socket handle is present in the inheritance list.
            Handle inherited[4];HANDLE values[4]{};
            HANDLE sources[]{section.Value,ready.Value,Remote->Stop.Value,::GetCurrentProcess()};
            DWORD rights[]{FILE_MAP_READ|FILE_MAP_WRITE,EVENT_MODIFY_STATE,SYNCHRONIZE,SYNCHRONIZE};
            for(unsigned i=0;i<4;++i)
            {
                if(!::DuplicateHandle(::GetCurrentProcess(),sources[i],::GetCurrentProcess(),&inherited[i].Value,rights[i],TRUE,0))
                    throw Error("Cannot pass desktop setup controls",::GetLastError());
                values[i]=inherited[i].Value;
            }
            SIZE_T bytes=0;::InitializeProcThreadAttributeList(nullptr,2,0,&bytes);
            std::vector<BYTE> storage(bytes);auto list=reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
            if(!::InitializeProcThreadAttributeList(list,2,0,&bytes))throw Error("Cannot prepare desktop setup attributes",::GetLastError());
            struct AttributeList{LPPROC_THREAD_ATTRIBUTE_LIST Value;~AttributeList(){::DeleteProcThreadAttributeList(Value);}} listOwner{list};
            // This trusted SYSTEM holder receives no guest bytes. Its one-
            // process, non-breakaway job constrains process creation. Adding
            // the child-process-policy attribute caused STATUS_DLL_INIT_FAILED
            // before helper entry on the tested Windows 10 host. The separate
            // restricted decoder retains its own strict child-process policy.
            if(!::UpdateProcThreadAttribute(list,0,PROC_THREAD_ATTRIBUTE_HANDLE_LIST,values,sizeof(values),nullptr,nullptr)||
                !::UpdateProcThreadAttribute(list,0,PROC_THREAD_ATTRIBUTE_JOB_LIST,&Remote->Job.Value,sizeof(HANDLE),nullptr,nullptr))
                throw Error("Cannot isolate desktop setup process",::GetLastError());
            auto executable=Remote->Image.Path();auto command=L"\""+executable+L"\" --decoder-desktop-setup";
            for(auto value:values)command+=L" "+std::to_wstring(reinterpret_cast<ULONG_PTR>(value));
            STARTUPINFOEXW startup{};startup.StartupInfo.cb=sizeof(startup);startup.lpAttributeList=list;
            // No USER object handle is inherited. Explicitly select the
            // SYSTEM logon session's default noninteractive station instead
            // of inheriting the full broker's desktop association (NULL).
            wchar_t initialDesktop[]=L"";startup.StartupInfo.lpDesktop=initialDesktop;
            auto directory=std::filesystem::path(executable).parent_path().wstring();
            PROCESS_INFORMATION process{};
            if(!::CreateProcessW(executable.c_str(),command.data(),nullptr,nullptr,TRUE,EXTENDED_STARTUPINFO_PRESENT|CREATE_SUSPENDED|CREATE_NO_WINDOW,
                nullptr,directory.c_str(),&startup.StartupInfo,&process))throw Error("Cannot start private desktop setup",::GetLastError());
            Remote->Process.Value=process.hProcess;Handle thread{process.hThread};
            if(::ResumeThread(thread.Value)==MAXDWORD)throw Error("Cannot resume desktop setup",::GetLastError());
            HANDLE waits[]{ready.Value,Remote->Process.Value,Owner,Cancel};DWORD count=2;
            if(Owner)waits[count++]=Owner;
            if(Cancel)waits[count++]=Cancel;
            auto wait=::WaitForMultipleObjects(count,waits,FALSE,60000);
            if(wait!=WAIT_OBJECT_0)
            {
                DWORD error=wait==WAIT_TIMEOUT?ERROR_TIMEOUT:wait==WAIT_FAILED?::GetLastError():ERROR_PROCESS_ABORTED;
                if(wait==WAIT_OBJECT_0+1)
                {
                    DWORD exitCode=0;
                    if(!::GetExitCodeProcess(Remote->Process.Value,&exitCode))error=::GetLastError();
                    else error=exitCode?exitCode:ERROR_INVALID_DATA;
                }
                if(Cancel&&::WaitForSingleObject(Cancel,0)==WAIT_OBJECT_0)error=ERROR_CANCELLED;
                throw Error("Private desktop setup did not complete",error);
            }
            auto result=static_cast<DWORD>(::InterlockedCompareExchange(&request->Result,0,0));
            if(result)throw Error("Private desktop setup failed",result);
            if((Owner&&::WaitForSingleObject(Owner,0)!=WAIT_TIMEOUT)||(Cancel&&::WaitForSingleObject(Cancel,0)!=WAIT_TIMEOUT))
                throw Error("Private desktop setup was canceled",ERROR_CANCELLED);
            if(::WaitForSingleObject(Remote->Process.Value,0)!=WAIT_TIMEOUT)throw Error("Private desktop setup exited",ERROR_PROCESS_ABORTED);
            QualifiedName=name+L"\\Default";
        }

        bool IsAlive()const noexcept
        {return !Remote||::WaitForSingleObject(Remote->Process.Value,0)==WAIT_TIMEOUT;}

        // Keep this object alive until every child on its desktop has exited.
        // It creates new objects only; existing window-station ACLs are untouched.
        explicit DecoderDesktop(DecoderToken const& Token,DWORD StartupThreadTimeout=0,HANDLE Owner=nullptr,HANDLE Cancel=nullptr)
        {
            RequireSetupContext();
            GUID Id{}; wchar_t Text[39]{};
            if (FAILED(::CoCreateGuid(&Id)) || !::StringFromGUID2(Id, Text, ARRAYSIZE(Text)))
                throw Error("Cannot allocate decoder desktop name", ERROR_GEN_FAILURE);
            auto Name = std::wstring(L"NanaBox.GuestFiles.") + Text;
            DecoderObjectSecurity StationSecurity(Token, DecoderObject::WindowStation);
            DecoderObjectSecurity DesktopSecurity(Token, DecoderObject::Desktop);
            auto StationAttributes = StationSecurity.Attributes(), DesktopAttributes = DesktopSecurity.Attributes();
            auto Previous = ::GetProcessWindowStation();
            if (!Previous) throw Error("Cannot retain decoder setup window station", ERROR_INVALID_HANDLE);
            auto PreviousDesktop=::GetThreadDesktop(::GetCurrentThreadId());
            if(!PreviousDesktop)throw Error("Cannot retain decoder setup thread desktop",ERROR_INVALID_HANDLE);
            WindowStation.Value = ::CreateWindowStationW(Name.c_str(), CWF_CREATE_ONLY, WINSTA_ALL_ACCESS | READ_CONTROL, &StationAttributes);
            if (!WindowStation.Value) throw Error("Cannot create private decoder window station", ::GetLastError());
            // Creating a new object does not switch the process station (the
            // previous association above must exist). Wait for startup workers
            // to retire naturally before the process-wide switch; never suspend
            // or terminate them, and never accept a count greater than one.
            RequireSetupProcess(StartupThreadTimeout,Owner,Cancel);
            if (!::SetProcessWindowStation(WindowStation.Value))
                throw Error("Cannot select private decoder window station", ::GetLastError());
            Desktop.Value = ::CreateDesktopW(L"Default", nullptr, nullptr, 0, 0x01ff | READ_CONTROL, &DesktopAttributes);
            auto DesktopError = ::GetLastError();
            // Restore before throwing or allowing any listener/child code to run.
            if (!::SetProcessWindowStation(Previous))
                throw Error("Cannot restore headless setup window station; exit the setup helper", ::GetLastError());
            if(::GetThreadDesktop(::GetCurrentThreadId())!=PreviousDesktop&&!::SetThreadDesktop(PreviousDesktop))
                throw Error("Cannot restore setup thread desktop; exit the setup helper",::GetLastError());
            if (!Desktop.Value) throw Error("Cannot create private decoder desktop", DesktopError);
            QualifiedName = Name + L"\\Default";
        }
        DecoderDesktop(DecoderDesktop const&) = delete;
        DecoderDesktop& operator=(DecoderDesktop const&) = delete;
        std::wstring const& Name() const noexcept { return QualifiedName; }
    };
}
