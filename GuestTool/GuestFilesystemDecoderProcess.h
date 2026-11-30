// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GuestFilesystemDecoderDesktop.h"
#include "WinFspGuestProfile.h"
#include <atomic>

namespace NanaBox::GuestFilesystemRpc
{
    class DecoderProcess
    {
        struct Handle
        {
            HANDLE Value = nullptr;
            ~Handle() { if (Value) ::CloseHandle(Value); }
        };
        struct Lifetime
        {
            std::shared_ptr<DecoderToken const> TokenOwner;
            std::shared_ptr<DecoderDesktop const> DesktopOwner;
            WinFsp::GuestProfiles::PinnedExecutable Image;
            Handle Process;
            PTP_WAIT ExitWait = nullptr;
            static void CALLBACK OnExit(PTP_CALLBACK_INSTANCE, void* Context, PTP_WAIT, TP_WAIT_RESULT)
            { delete static_cast<Lifetime*>(Context); }
            Lifetime(std::shared_ptr<DecoderToken const> Token, std::shared_ptr<DecoderDesktop const> Desktop,
                WinFsp::GuestProfiles::PinnedExecutable InstalledImage) : TokenOwner(std::move(Token)),
                DesktopOwner(std::move(Desktop)), Image(std::move(InstalledImage))
            {
                if (!TokenOwner || !DesktopOwner) throw Error("Decoder token and private desktop are required", ERROR_INVALID_PARAMETER);
                // Reserve the wait before creating a child. Retirement then
                // needs no allocation and cannot block on asynchronous death.
                ExitWait = ::CreateThreadpoolWait(OnExit, this, nullptr);
                if (!ExitWait) throw Error("Cannot allocate decoder exit observer", ::GetLastError());
            }
            ~Lifetime() { if (ExitWait) ::CloseThreadpoolWait(ExitWait); }
        };
        std::unique_ptr<Lifetime> Owners;
        Handle Parent, Job, Thread;
        SIZE_T MemoryBudget=0;
        std::atomic<bool> Started{false}, Stopping{false};

        void Retire() noexcept
        {
            if (Owners && Owners->Process.Value && ::WaitForSingleObject(Owners->Process.Value, 0) != WAIT_OBJECT_0)
            {
                auto Retained = Owners.release();
                // The one-shot observer owns all guards through actual exit,
                // not merely through acceptance of TerminateJobObject.
                ::SetThreadpoolWait(Retained->ExitWait, Retained->Process.Value, nullptr);
            }
        }

        static std::wstring Quote(std::wstring const& Argument)
        {
            if (Argument.find(L'\0') != std::wstring::npos) throw Error("Invalid decoder argument", ERROR_INVALID_PARAMETER);
            std::wstring Result(1, L'"'); size_t Slashes = 0;
            for (auto Character : Argument)
            {
                if (Character == L'\\') { ++Slashes; continue; }
                if (Character == L'"') { Result.append(Slashes * 2 + 1, L'\\'); Result.push_back(Character); }
                else { Result.append(Slashes, L'\\'); Result.push_back(Character); }
                Slashes = 0;
            }
            Result.append(Slashes * 2, L'\\'); Result.push_back(L'"'); return Result;
        }
        static void RequireSystem()
        {
            HANDLE Token = nullptr;
            if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &Token))
                throw Error("Cannot identify decoder process creator", ::GetLastError());
            Handle Owner{Token};
            alignas(TOKEN_USER) BYTE User[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
            DWORD Size = 0, Session = MAXDWORD;
            if (!::GetTokenInformation(Token, TokenUser, User, sizeof(User), &Size) ||
                !::IsWellKnownSid(reinterpret_cast<TOKEN_USER*>(User)->User.Sid, WinLocalSystemSid) ||
                !::ProcessIdToSessionId(::GetCurrentProcessId(), &Session) || Session != 0)
                throw Error("A SYSTEM session-zero decoder creator is required", ERROR_ACCESS_DENIED);
            HANDLE Effective = nullptr;
            if (::OpenThreadToken(::GetCurrentThread(), TOKEN_QUERY, TRUE, &Effective))
            { ::CloseHandle(Effective); throw Error("Decoder creation must not impersonate a client", ERROR_ACCESS_DENIED); }
            if (::GetLastError() != ERROR_NO_TOKEN) throw Error("Cannot inspect decoder creator context", ERROR_ACCESS_DENIED);
        }
        static std::unique_ptr<Lifetime> CreateLifetime(std::shared_ptr<DecoderToken const> Token,
            std::shared_ptr<DecoderDesktop const> Desktop, WinFsp::GuestProfiles::PinnedExecutable Image)
        {
            RequireSystem();
            return std::make_unique<Lifetime>(std::move(Token), std::move(Desktop), std::move(Image));
        }
    public:
        // The caller has authenticated the Launcher bootstrap and approved the
        // VM policy. This class accepts OS handles, never a claimed request PID.
        // Retained desktop/token/image owners outlive the process handles. The
        // returned process is suspended until the broker has recorded its owner.
        DecoderProcess(HANDLE PinnedBootstrap, std::shared_ptr<DecoderToken const> SecurityToken, std::shared_ptr<DecoderDesktop const> PrivateDesktop,
            WinFsp::GuestProfiles::PinnedExecutable InstalledImage, std::vector<std::wstring> const& Arguments,
            size_t MemoryLimitBytes = 512ULL * 1024 * 1024) :
                Owners(CreateLifetime(std::move(SecurityToken), std::move(PrivateDesktop), std::move(InstalledImage))),
                MemoryBudget(MemoryLimitBytes)
        {
            auto const& Token = *Owners->TokenOwner; auto const& Desktop = *Owners->DesktopOwner;
            auto& Image = Owners->Image; auto& Process = Owners->Process;
            if (MemoryLimitBytes < 64ULL * 1024 * 1024)
                throw Error("Decoder memory budget is too small", ERROR_INVALID_PARAMETER);
            auto Pid = ::GetProcessId(PinnedBootstrap);
            if (!Pid || ::WaitForSingleObject(PinnedBootstrap, 0) != WAIT_TIMEOUT)
                throw Error("A live pinned Launcher bootstrap is required", ERROR_ACCESS_DENIED);
            // Opening more rights is safe only while the actual RPC caller's
            // original process handle pins its identity. Compare creation time
            // as well; never use a bare PID supplied by a message.
            Parent.Value = ::OpenProcess(PROCESS_CREATE_PROCESS | PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, Pid);
            if (!Parent.Value) throw Error("Cannot retain Launcher parent process", ::GetLastError());
            FILETIME First{}, Second{}, End{}, Kernel{}, User{};
            if (!::GetProcessTimes(PinnedBootstrap, &First, &End, &Kernel, &User) ||
                !::GetProcessTimes(Parent.Value, &Second, &End, &Kernel, &User) ||
                First.dwHighDateTime != Second.dwHighDateTime || First.dwLowDateTime != Second.dwLowDateTime)
                throw Error("Launcher bootstrap identity changed", ERROR_ACCESS_DENIED);
            DWORD Session = MAXDWORD, TokenSession = MAXDWORD, Size = 0;
            BOOL InJob = FALSE;
            if (!::ProcessIdToSessionId(Pid, &Session) || Session != 0 ||
                !::GetTokenInformation(Token.Get(), TokenSessionId, &TokenSession, sizeof(TokenSession), &Size) || TokenSession != 0 ||
                !::IsProcessInJob(Parent.Value, nullptr, &InJob) || !InJob)
                throw Error("A session-zero job-owned Launcher bootstrap is required", ERROR_ACCESS_DENIED);
            Handle ParentToken;
            if (!::OpenProcessToken(Parent.Value, TOKEN_QUERY, &ParentToken.Value))
                throw Error("Cannot inspect Launcher primary token", ::GetLastError());
            alignas(TOKEN_USER) BYTE ParentUser[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE]{};
            if (!::GetTokenInformation(ParentToken.Value, TokenUser, ParentUser, sizeof(ParentUser), &Size) ||
                !::EqualSid(Token.UserIdentity(), reinterpret_cast<TOKEN_USER*>(ParentUser)->User.Sid))
                throw Error("Launcher and decoder users differ", ERROR_ACCESS_DENIED);
            std::wstring ParentImage(32768, L'\0'); DWORD Characters = static_cast<DWORD>(ParentImage.size());
            if (!::QueryFullProcessImageNameW(Parent.Value, 0, ParentImage.data(), &Characters))
                throw Error("Cannot identify Launcher bootstrap image", ::GetLastError());
            ParentImage.resize(Characters);
            if (::_wcsicmp(ParentImage.c_str(), Image.Path().c_str()))
                throw Error("Launcher bootstrap image does not match the protected helper", ERROR_ACCESS_DENIED);

            DecoderObjectSecurity JobSecurity(Token, DecoderObject::Job);
            auto JobAttributes = JobSecurity.Attributes();
            Job.Value = ::CreateJobObjectW(&JobAttributes, nullptr);
            if (!Job.Value) throw Error("Cannot create decoder resource job", ::GetLastError());
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits{};
            Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_PROCESS_MEMORY;
            Limits.BasicLimitInformation.ActiveProcessLimit = 1; Limits.ProcessMemoryLimit = MemoryLimitBytes;
            if (!::SetInformationJobObject(Job.Value, JobObjectExtendedLimitInformation, &Limits, sizeof(Limits)))
                throw Error("Cannot constrain decoder resource job", ::GetLastError());

            SIZE_T AttributeBytes = 0;
            ::InitializeProcThreadAttributeList(nullptr, 3, 0, &AttributeBytes);
            if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || !AttributeBytes || AttributeBytes > 65536)
                throw Error("Cannot size decoder startup attributes", ERROR_INVALID_PARAMETER);
            std::vector<BYTE> Storage(AttributeBytes);
            auto Attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(Storage.data());
            if (!::InitializeProcThreadAttributeList(Attributes, 3, 0, &AttributeBytes))
                throw Error("Cannot initialize decoder startup attributes", ::GetLastError());
            struct Cleanup { LPPROC_THREAD_ATTRIBUTE_LIST Value; ~Cleanup() { ::DeleteProcThreadAttributeList(Value); } } Owner{Attributes};
            // No guest data is supplied during loader initialization. The
            // atomically assigned non-breakaway one-process job confines that
            // phase. The protected frontend sets NoChildProcessCreation at its
            // first brokered entry, before requesting a guest socket, and the
            // broker independently verifies the kernel policy in Authorize.
            // Applying it as a creation attribute prevents USER initialization
            // on tested Windows 10 builds (STATUS_DLL_INIT_FAILED).
            DWORD64 Mitigation = PROCESS_CREATION_MITIGATION_POLICY_DEP_ENABLE |
                PROCESS_CREATION_MITIGATION_POLICY_SEHOP_ENABLE |
                PROCESS_CREATION_MITIGATION_POLICY_BOTTOM_UP_ASLR_ALWAYS_ON |
                PROCESS_CREATION_MITIGATION_POLICY_HEAP_TERMINATE_ALWAYS_ON |
                PROCESS_CREATION_MITIGATION_POLICY_EXTENSION_POINT_DISABLE_ALWAYS_ON |
                PROCESS_CREATION_MITIGATION_POLICY_PROHIBIT_DYNAMIC_CODE_ALWAYS_ON |
                PROCESS_CREATION_MITIGATION_POLICY_IMAGE_LOAD_NO_REMOTE_ALWAYS_ON |
                PROCESS_CREATION_MITIGATION_POLICY_IMAGE_LOAD_NO_LOW_LABEL_ALWAYS_ON;
            if (!::UpdateProcThreadAttribute(Attributes, 0, PROC_THREAD_ATTRIBUTE_PARENT_PROCESS, &Parent.Value, sizeof(Parent.Value), nullptr, nullptr) ||
                !::UpdateProcThreadAttribute(Attributes, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST, &Job.Value, sizeof(Job.Value), nullptr, nullptr) ||
                !::UpdateProcThreadAttribute(Attributes, 0, PROC_THREAD_ATTRIBUTE_MITIGATION_POLICY, &Mitigation, sizeof(Mitigation), nullptr, nullptr))
                throw Error("Cannot configure decoder startup protection", ::GetLastError());
            std::wstring Command = Quote(Image.Path());
            for (auto const& Argument : Arguments)
            {
                Command += L" " + Quote(Argument);
                if (Command.size() > 32766) throw Error("Decoder command line is too long", ERROR_INVALID_PARAMETER);
            }
            wchar_t Windows[32768]{};
            auto WindowsLength = ::GetWindowsDirectoryW(Windows, ARRAYSIZE(Windows));
            if (!WindowsLength || WindowsLength >= ARRAYSIZE(Windows)) throw Error("Cannot identify Windows directory", ERROR_INVALID_DATA);
            std::wstring Environment = std::wstring(L"SystemRoot=") + Windows;
            Environment.push_back(L'\0'); Environment += std::wstring(L"WINDIR=") + Windows;
            Environment.push_back(L'\0'); Environment += std::wstring(L"PATH=") + Windows + L"\\System32";
            Environment.append(2, L'\0');
            auto Directory = std::filesystem::path(Image.Path()).parent_path().wstring();
            auto DesktopName = Desktop.Name();
            STARTUPINFOEXW Startup{}; Startup.StartupInfo.cb = sizeof(Startup);
            Startup.StartupInfo.lpDesktop = DesktopName.data(); Startup.lpAttributeList = Attributes;
            DecoderObjectSecurity ProcessSecurity(Token, DecoderObject::Process), ThreadSecurity(Token, DecoderObject::Thread);
            auto ProcessAttributes = ProcessSecurity.Attributes(), ThreadAttributes = ThreadSecurity.Attributes();
            PROCESS_INFORMATION Child{};
            if (!::CreateProcessAsUserW(Token.Get(), Image.Path().c_str(), Command.data(), &ProcessAttributes, &ThreadAttributes, FALSE,
                CREATE_SUSPENDED | CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT,
                Environment.data(), Directory.c_str(), &Startup.StartupInfo, &Child))
                throw Error("Cannot create restricted decoder process", ::GetLastError());
            Process.Value = Child.hProcess; Thread.Value = Child.hThread;
            if (::WaitForSingleObject(Parent.Value, 0) != WAIT_TIMEOUT)
            { Stop(); Retire(); throw Error("Launcher bootstrap exited during decoder creation", ERROR_PROCESS_ABORTED); }
        }
        ~DecoderProcess() { Stop(); Retire(); }
        DecoderProcess(DecoderProcess const&) = delete;
        DecoderProcess& operator=(DecoderProcess const&) = delete;
        HANDLE ProcessHandle() const noexcept { return Owners ? Owners->Process.Value : nullptr; }
        DWORD ProcessId() const noexcept { return ::GetProcessId(ProcessHandle()); }
        void Resume()
        {
            if (Stopping.load() || !Owners->DesktopOwner->IsAlive() || ::WaitForSingleObject(Parent.Value, 0) != WAIT_TIMEOUT)
                throw Error("Decoder is already started or its Launcher has exited", ERROR_INVALID_STATE);
            bool Expected = false;
            if (!Started.compare_exchange_strong(Expected, true))
                throw Error("Decoder is already started", ERROR_INVALID_STATE);
            if (Stopping.load()) throw Error("Decoder is stopping", ERROR_INVALID_STATE);
            auto Previous = ::ResumeThread(Thread.Value);
            if (Previous != 1) { Stop(); throw Error("Unexpected restricted decoder suspend state", ERROR_INVALID_STATE); }
        }
        void Stop() noexcept
        { Stopping.store(true); if (Job.Value) (void)::TerminateJobObject(Job.Value, ERROR_CANCELLED); }
        bool HasExited() const noexcept { return ProcessHandle() && ::WaitForSingleObject(ProcessHandle(), 0) == WAIT_OBJECT_0; }
        bool IsLive() const noexcept
        {
            auto Child = ProcessHandle();
            return Child && Started.load() && !Stopping.load() && Owners->DesktopOwner->IsAlive() && ::WaitForSingleObject(Child, 0) == WAIT_TIMEOUT &&
                ::WaitForSingleObject(Parent.Value, 0) == WAIT_TIMEOUT;
        }
        bool StopAndWait(DWORD TimeoutMilliseconds) noexcept
        { Stop(); return ProcessHandle() && ::WaitForSingleObject(ProcessHandle(), TimeoutMilliseconds) == WAIT_OBJECT_0; }
        // The broker separately validates current policy/runtime identity. Call
        // this before handing off a connection, and serialize ownership teardown
        // against manager calls; a matching executable path alone is not a role.
        void Authorize(Caller const& Identity) const
        {
            auto Child = ProcessHandle();
            if (!Child || !Started.load() || Stopping.load() || !Owners->DesktopOwner->IsAlive() || Identity.ProcessId() != ::GetProcessId(Child) ||
                ::WaitForSingleObject(Child, 0) != WAIT_TIMEOUT || ::WaitForSingleObject(Parent.Value, 0) != WAIT_TIMEOUT ||
                !Identity.IsUser(Owners->TokenOwner->UserIdentity()))
                throw Error("The caller is not this live decoder", ERROR_ACCESS_DENIED);
            FILETIME First{}, Second{}, End{}, Kernel{}, User{};
            if (!::GetProcessTimes(Child, &First, &End, &Kernel, &User) ||
                !::GetProcessTimes(Identity.ProcessHandle(), &Second, &End, &Kernel, &User) ||
                First.dwHighDateTime != Second.dwHighDateTime || First.dwLowDateTime != Second.dwLowDateTime)
                throw Error("The decoder process identity changed", ERROR_ACCESS_DENIED);
            Identity.RequireRestrictedDecoder(Owners->TokenOwner->Capability());
            BOOL InJob = FALSE;
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits{};
            PROCESS_MITIGATION_CHILD_PROCESS_POLICY Children{};
            PROCESS_MITIGATION_DYNAMIC_CODE_POLICY Code{};
            if (!::IsProcessInJob(Child, Job.Value, &InJob) || !InJob ||
                !::QueryInformationJobObject(Job.Value,JobObjectExtendedLimitInformation,&Limits,sizeof(Limits),nullptr)||
                Limits.BasicLimitInformation.LimitFlags!=(JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE|
                    JOB_OBJECT_LIMIT_ACTIVE_PROCESS|JOB_OBJECT_LIMIT_PROCESS_MEMORY)||
                Limits.BasicLimitInformation.ActiveProcessLimit!=1||Limits.ProcessMemoryLimit!=MemoryBudget||
                !::GetProcessMitigationPolicy(Child, ProcessChildProcessPolicy, &Children, sizeof(Children)) ||
                !Children.NoChildProcessCreation || Children.AllowSecureProcessCreation ||
                !::GetProcessMitigationPolicy(Child, ProcessDynamicCodePolicy, &Code, sizeof(Code)) ||
                !Code.ProhibitDynamicCode || Code.AllowThreadOptOut || Code.AllowRemoteDowngrade || Stopping.load())
                throw Error("The decoder protections do not match its launch policy", ERROR_ACCESS_DENIED);
        }
    };
}
