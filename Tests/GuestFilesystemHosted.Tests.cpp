#include "GuestFilesystemBootstrap.h"
#include <aclapi.h>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
    DWORD FakeLauncherError = ERROR_NOT_FOUND;
}

extern "C" __declspec(dllexport) LONG WINAPI FspLaunchGetInfo(
    PWSTR, PWSTR, PWSTR, PULONG bytes, PULONG error)
{
    if (bytes) *bytes = 0;
    if (error) *error = FakeLauncherError;
    return 0;
}

namespace
{
    using NanaBox::GuestFilesystemHosted::Arguments;
    using NanaBox::GuestFilesystemHosted::Failure;
    using NanaBox::GuestFilesystemHosted::Guid;

    int Checks = 0;
    int Failures = 0;
    void Check(bool Value, char const* Name)
    {
        ++Checks;
        if (Value) return;
        ++Failures;
        std::cerr << "FAIL: " << Name << '\n';
    }

    Arguments Parse(std::vector<std::wstring> Values)
    {
        std::vector<wchar_t*> Pointers;
        Pointers.reserve(Values.size());
        for (auto& Value : Values) Pointers.push_back(Value.data());
        return Arguments::Parse(static_cast<int>(Pointers.size()), Pointers.data());
    }

    std::vector<std::wstring> BootstrapArgs(std::wstring Instance = L"cccccccc-dddd-4eee-8fff-000000000001")
    {
        return {L"nanabox.exe", L"--guest-bootstrap", L"AAAAAAAA-BBBB-4CCC-8DDD-EEEEEEEEEEEE",
            L"ffffffff-ffff-ffff-ffff-ffffffffffff", L"--runtime-root", L"C:\\Runtime Store\\tree\\",
            L"--runtime-service", L"NanaBox.Runtime.Test-0123456789abcdef", L"--owner-sid",
            L"S-1-12-1-1-2-3-4", L"--mount", L"*", L"--instance", std::move(Instance)};
    }

    std::vector<std::wstring> HostArgs()
    {
        auto Values = BootstrapArgs();
        Values[1] = L"--guest-broker-host";
        Values.push_back(L"--bootstrap");
        Values.push_back(L"bbbbbbbb-cccc-4ddd-8eee-ffffffffffff");
        return Values;
    }

    std::wstring CurrentUserSid()
    {
        NanaBox::GuestFilesystemHosted::Handle Token;
        if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &Token.Value))
            throw std::runtime_error("Cannot inspect test process token");
        return NanaBox::GuestFilesystemHosted::Sid(Token.Value);
    }

    std::wstring UniqueGuid()
    {
        GUID Value{}; wchar_t Text[39]{};
        if (FAILED(::CoCreateGuid(&Value)) || !::StringFromGUID2(Value, Text, ARRAYSIZE(Text)))
            throw std::runtime_error("Cannot make unique event test identity");
        return Text;
    }

    NanaBox::GuestFilesystemHosted::Handle CreateTestEvent(std::wstring const& Name, std::wstring const& Sddl)
    {
        NanaBox::GuestFilesystemHosted::Local Descriptor;
        if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(Sddl.c_str(), SDDL_REVISION_1,
            reinterpret_cast<PSECURITY_DESCRIPTOR*>(&Descriptor.Value), nullptr))
            throw std::runtime_error("Cannot create private event security descriptor");
        SECURITY_ATTRIBUTES Attributes{sizeof(Attributes), Descriptor.Value, FALSE};
        ::SetLastError(ERROR_SUCCESS);
        NanaBox::GuestFilesystemHosted::Handle Event(::CreateEventExW(&Attributes, Name.c_str(),
            CREATE_EVENT_MANUAL_RESET, SYNCHRONIZE | READ_CONTROL | EVENT_MODIFY_STATE));
        if (!Event.Value || ::GetLastError() == ERROR_ALREADY_EXISTS)
            throw std::runtime_error("Cannot create unique hosted event test fixture");
        return Event;
    }

    bool Rejects(std::vector<std::wstring> Values)
    {
        try { (void)Parse(std::move(Values)); }
        catch (...) { return true; }
        return false;
    }

    void TestGuidAndValidBootstrap()
    {
        auto ParsedGuid = Guid(L"{AAAAAAAA-BBBB-4CCC-8DDD-EEEEEEEEEEEE}");
        Check(ParsedGuid == L"aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee", "GUID braces and uppercase normalize canonically");
        Check(Guid(L"ffffffff-ffff-ffff-ffff-ffffffffffff") == L"ffffffff-ffff-ffff-ffff-ffffffffffff",
            "nonzero special GUID remains an opaque identifier");
        Check(Rejects({L"nanabox.exe", L"--guest-bootstrap"}), "too few arguments are rejected");
        Check(Rejects({L"nanabox.exe", L"--guest-bootstrap", L"x"}), "partial argument list is rejected");
        Check(Rejects({L"nanabox.exe", L"--unknown"}), "unknown hosted mode is rejected");
        Check(Rejects({L"nanabox.exe", L"--guest-bootstrap", L"aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee",
            L"bbbbbbbb-cccc-4ddd-8eee-ffffffffffff", L"--runtime-root", L"C:\\Root", L"--runtime-service",
            L"NanaBox.Runtime", L"--owner-sid", L"S-1-12-1-1-2-3-4", L"--mount", L"*", L"--instance",
            L"cccccccc-dddd-4eee-8fff-000000000001", L"extra"}), "trailing extra argument is rejected");

        auto Parsed = Parse(BootstrapArgs());
        Check(!Parsed.Host, "bootstrap mode is selected");
        Check(Parsed.Profile == L"aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee", "profile GUID is canonicalized");
        Check(Parsed.Managed == L"ffffffff-ffff-ffff-ffff-ffffffffffff", "managed ID accepts any nonzero GUID");
        Check(Parsed.Instance == L"cccccccc-dddd-4eee-8fff-000000000001", "instance GUID is canonicalized");
        Check(Parsed.Root == std::filesystem::path(L"C:\\Runtime Store\\tree\\").lexically_normal().wstring(),
            "runtime root is normalized as a local absolute path");
        Check(Parsed.Service == L"NanaBox.Runtime.Test-0123456789abcdef", "unique test service name is preserved");
        Check(Parsed.User == L"S-1-12-1-1-2-3-4", "canonical Entra user SID is accepted");
        Check(Parsed.Mount == L"*", "automatic mount selection is accepted");
        Check(Parsed.Pipe() == L"\\\\.\\pipe\\NanaBox.GuestBootstrap.cccccccc-dddd-4eee-8fff-000000000001",
            "bootstrap pipe uses its instance identity");
        Check(Parsed.Event(L"Ready") == L"Global\\NanaBox.GuestBootstrap.Ready.cccccccc-dddd-4eee-8fff-000000000001",
            "bootstrap event name is deterministic from instance identity");

        auto DriveArgs = BootstrapArgs(); DriveArgs[11] = L"Z:";
        Check(Parse(std::move(DriveArgs)).Mount == L"Z:", "uppercase drive-letter mount is accepted");
        auto SpecialRuntimeArgs = BootstrapArgs(L"a42e7cda-d03f-480c-9cc2-a4deb8a37878");
        Check(Parse(std::move(SpecialRuntimeArgs)).Instance == L"a42e7cda-d03f-480c-9cc2-a4deb8a37878",
            "special nonzero runtime-shaped identifiers remain opaque at argument parsing");
    }

    void TestValidHostAndOptions()
    {
        auto Parsed = Parse(HostArgs());
        Check(Parsed.Host, "host mode is selected");
        Check(Parsed.Rendezvous == L"bbbbbbbb-cccc-4ddd-8eee-ffffffffffff", "bootstrap rendezvous GUID is canonicalized");
        Check(Parsed.Pipe() == L"\\\\.\\pipe\\NanaBox.GuestBootstrap.bbbbbbbb-cccc-4ddd-8eee-ffffffffffff",
            "host pipe uses the rendezvous identity");
        Check(Parsed.Event(L"Stop") == L"Global\\NanaBox.GuestBootstrap.Stop.bbbbbbbb-cccc-4ddd-8eee-ffffffffffff",
            "host control event uses the rendezvous identity");

        auto Duplicate = BootstrapArgs(); Duplicate[6] = L"--runtime-root";
        Check(Rejects(std::move(Duplicate)), "duplicate option is rejected");
        auto Unknown = BootstrapArgs(); Unknown[6] = L"--unknown";
        Check(Rejects(std::move(Unknown)), "unknown option is rejected");
        auto Missing = BootstrapArgs(); Missing.pop_back();
        Check(Rejects(std::move(Missing)), "missing option value is rejected by argument count");
        auto HostWithoutBootstrap = HostArgs(); HostWithoutBootstrap.pop_back(); HostWithoutBootstrap.pop_back();
        Check(Rejects(std::move(HostWithoutBootstrap)), "host without bootstrap rendezvous is rejected");
    }

    void TestInvalidInputs()
    {
        auto Values = BootstrapArgs(); Values[2] = L"not-a-guid";
        Check(Rejects(std::move(Values)), "malformed profile GUID is rejected");
        Values = BootstrapArgs(); Values[2] = L"00000000-0000-0000-0000-000000000000";
        Check(Rejects(std::move(Values)), "zero profile GUID is rejected");
        Values = BootstrapArgs(); Values[3] = L"not-a-guid";
        Check(Rejects(std::move(Values)), "malformed managed ID is rejected");
        Values = BootstrapArgs(); Values[3] = L"00000000-0000-0000-0000-000000000000";
        Check(Rejects(std::move(Values)), "zero managed ID is rejected");
        Values = BootstrapArgs(L"not-a-guid");
        Check(Rejects(std::move(Values)), "malformed instance GUID is rejected");
        Values = BootstrapArgs(L"00000000-0000-0000-0000-000000000000");
        Check(Rejects(std::move(Values)), "zero instance GUID is rejected");

        for (auto const& Root : {L"relative", L"C:relative", L"\\\\server\\share", L"C:\\", L"C:\\bad\"root", L"C:\\bad\nroot"})
        {
            Values = BootstrapArgs(); Values[5] = Root;
            Check(Rejects(std::move(Values)), "invalid, remote, or root-only runtime path is rejected");
        }
        Values = BootstrapArgs(); Values[5] = L"C:\\" + std::wstring(16001, L'x');
        Check(Rejects(std::move(Values)), "oversized runtime path is rejected");
        Values = BootstrapArgs(); Values[7] = L"";
        Check(Rejects(std::move(Values)), "empty runtime service is rejected");
        Values = BootstrapArgs(); Values[7] = L"NanaBox.Runtime/foreign";
        Check(Rejects(std::move(Values)), "service path syntax is rejected");
        Values = BootstrapArgs(); Values[7] = L"NanaBox.Runtime.Test-" + std::wstring(110, L'x');
        Check(Rejects(std::move(Values)), "overlong runtime service is rejected");
        Values = BootstrapArgs(); Values[9] = L"invalid-sid";
        Check(Rejects(std::move(Values)), "invalid SID is rejected");
        Values = BootstrapArgs(); Values[9] = L"S-1-5-32-545";
        Check(Rejects(std::move(Values)), "SID outside individual user prefixes is rejected");
        Values = BootstrapArgs(); Values[9] = L"S-1-5-21-1-2-3-1001";
        Check(Parse(std::move(Values)).User == L"S-1-5-21-1-2-3-1001", "canonical local/domain user SID is accepted");

        for (auto const& Mount : {L"z:", L"Z:\\", L"C:relative", L"\\\\server\\share", L""})
        {
            Values = BootstrapArgs(); Values[11] = Mount;
            Check(Rejects(std::move(Values)), "invalid mount target is rejected");
        }
    }

    void TestNoSystemEntryForOrdinaryToken()
    {
        NanaBox::GuestFilesystemHosted::Handle Token;
        if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &Token.Value))
            throw std::runtime_error("Cannot inspect test process token");
        if (NanaBox::GuestFilesystemHosted::Sid(Token.Value) == L"S-1-5-18")
        {
            std::cout << "SKIP ordinary-token SYSTEM gate case: process is LocalSystem\n";
            return;
        }
        bool Rejected = false;
        try { NanaBox::GuestFilesystemHosted::RequireSystem(); }
        catch (Failure const&) { Rejected = true; }
        Check(Rejected, "ordinary token is rejected by RequireSystem before hosted IPC setup");
        auto Args = Parse(BootstrapArgs());
        bool ZeroTimeoutRejected = false, InfiniteTimeoutRejected = false;
        try { (void)NanaBox::GuestFilesystemHosted::AcceptBootstrap(Args, L"C:\\synthetic\\bootstrap.exe", 0); }
        catch (Failure const& Error) { ZeroTimeoutRejected = Error.Code == ERROR_INVALID_PARAMETER; }
        try { (void)NanaBox::GuestFilesystemHosted::AcceptBootstrap(Args, L"C:\\synthetic\\bootstrap.exe", INFINITE); }
        catch (Failure const& Error) { InfiniteTimeoutRejected = Error.Code == ERROR_INVALID_PARAMETER; }
        Check(ZeroTimeoutRejected && InfiniteTimeoutRejected, "bootstrap acceptance refuses unbounded waits before creating IPC");
    }

    void TestHostedEventPermissions()
    {
        auto User = CurrentUserSid();
        if (User == L"S-1-5-18")
        {
            std::cout << "SKIP ordinary-user hosted event cases: process is LocalSystem\n";
            return;
        }
        auto Values = BootstrapArgs(UniqueGuid());
        Values[9] = User;
        auto Args = Parse(Values);
        auto Stop = NanaBox::GuestFilesystemHosted::OwnerEvent(Args, L"Stop", true);
        Check(Stop.Value != nullptr && ::SetEvent(Stop.Value) && ::ResetEvent(Stop.Value),
            "ordinary owner can create and control its stop event");
        auto OpenedStop = NanaBox::GuestFilesystemHosted::OwnerEvent(Args, L"Stop", false);
        Check(OpenedStop.Value != nullptr, "ordinary owner can reopen the stop event with the permitted mask");

        auto TamperArgs = Parse(BootstrapArgs(UniqueGuid()));
        TamperArgs.User = User;
        auto TamperName = TamperArgs.Event(L"Stop");
        auto BroadStop = CreateTestEvent(TamperName,
            L"O:" + User + L"D:P(A;;GA;;;SY)(A;;GA;;;" + User + L")");
        bool MaskRejected = false;
        try { (void)NanaBox::GuestFilesystemHosted::OwnerEvent(TamperArgs, L"Stop", false); }
        catch (Failure const&) { MaskRejected = true; }
        Check(MaskRejected, "stop event with a broadened owner mask is rejected");

        auto StateArgs = Parse(BootstrapArgs(UniqueGuid()));
        StateArgs.User = User;
        bool StateCreateRejected = false;
        try { (void)NanaBox::GuestFilesystemHosted::OwnerEvent(StateArgs, L"Initialized", true); }
        catch (Failure const&) { StateCreateRejected = true; }
        Check(StateCreateRejected, "ordinary token cannot create a SYSTEM-owned state event");
        auto ProbeName = StateArgs.Event(L"Initialized");
        ::SetLastError(ERROR_SUCCESS);
        auto Probe = ::CreateEventExW(nullptr, ProbeName.c_str(), 0, SYNCHRONIZE | READ_CONTROL);
        auto ProbeCode = ::GetLastError();
        Check(Probe && ProbeCode != ERROR_ALREADY_EXISTS,
            "denied ordinary state-event creation leaves no shared event object behind");
        if (Probe) ::CloseHandle(Probe);

        auto WrongOwnerArgs = Parse(BootstrapArgs(UniqueGuid()));
        WrongOwnerArgs.User = User;
        auto WrongOwnerName = WrongOwnerArgs.Event(L"Busy");
        auto WrongOwner = CreateTestEvent(WrongOwnerName,
            L"O:" + User + L"D:P(A;;GA;;;SY)(A;;0x00120000;;;" + User + L")");
        Check(::SetEvent(WrongOwner.Value), "synthetic user-owned Busy event is signaled before validation");
        bool OwnerRejected = false;
        try { (void)NanaBox::GuestFilesystemHosted::OwnerEvent(WrongOwnerArgs, L"Busy", false); }
        catch (Failure const&) { OwnerRejected = true; }
        Check(OwnerRejected, "state event not owned by SYSTEM is rejected");
        Check(::WaitForSingleObject(WrongOwner.Value, 0) == WAIT_OBJECT_0,
            "rejecting a forged Busy event does not consume its signal");
    }

    void TestBootstrapStatus()
    {
        using NanaBox::GuestFilesystemHosted::BootstrapStatus;
        Check(BootstrapStatus{}.Phase() == std::string_view("NotRunning"), "absent bootstrap reports NotRunning");
        Check(BootstrapStatus{true,false,false}.Phase() == std::string_view("Starting"), "present bootstrap without state reports Starting");
        Check(BootstrapStatus{true,true,false}.Phase() == std::string_view("Initialized"), "initialized bootstrap reports Initialized");
        Check(BootstrapStatus{true,false,true}.Phase() == std::string_view("Completed"), "completed bootstrap reports Completed");
        Check(BootstrapStatus{true,true,true}.Phase() == std::string_view("Completed"), "Completed takes precedence over Initialized");

        auto module = ::GetModuleHandleW(nullptr);
        Check(module && ::GetProcAddress(module, "FspLaunchGetInfo") != nullptr,
            "test-only launcher status stub is available");
        if (!module || !::GetProcAddress(module, "FspLaunchGetInfo")) return;
        std::wstring name = L"NanaBox.GuestFiles.Test", id = L"aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee";
        FakeLauncherError = ERROR_NOT_FOUND;
        Check(!NanaBox::GuestFilesystemHosted::BootstrapExists(module, name, id),
            "unknown Launcher instance maps to absent status");
        FakeLauncherError = ERROR_SUCCESS;
        Check(NanaBox::GuestFilesystemHosted::BootstrapExists(module, name, id),
            "present Launcher instance maps to present status");
    }
}

int wmain()
{
    try
    {
        TestGuidAndValidBootstrap();
        TestValidHostAndOptions();
        TestInvalidInputs();
        TestNoSystemEntryForOrdinaryToken();
        TestHostedEventPermissions();
        TestBootstrapStatus();
    }
    catch (std::exception const& Error)
    {
        std::cerr << "Harness error: " << Error.what() << '\n';
        ++Failures;
    }
    if (Failures) { std::cerr << Failures << '/' << Checks << " hosted parser checks failed\n"; return 1; }
    std::cout << Checks << " hosted parser checks passed\n";
    return 0;
}
