#include <windows.h>
#include <objbase.h>
#include <iostream>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>
#include "WinFspGuestProfile.h"
#include <lm.h>

using NanaBox::WinFsp::Launcher;

namespace
{
int Checks = 0;
int Failures = 0;
#define CHECK(expression) do { ++Checks; if (!(expression)) { ++Failures; std::cout << "FAIL line " << __LINE__ << ": " << #expression << "\n"; } } while (0)
void Throws(std::function<void()> action, char const* label)
{
    bool threw = false;
    try { action(); } catch (...) { threw = true; }
    CHECK(threw);
    if (!threw) std::cout << "Expected rejection: " << label << "\n";
}
std::vector<wchar_t> MultiString(std::initializer_list<std::wstring> values)
{
    std::vector<wchar_t> output;
    for (auto const& value : values) { output.insert(output.end(), value.begin(), value.end()); output.push_back(L'\0'); }
    output.push_back(L'\0');
    return output;
}
std::wstring GuidText(GUID const& guid)
{
    wchar_t text[40]{};
    if (!StringFromGUID2(guid, text, static_cast<int>(std::size(text)))) throw std::runtime_error("GUID formatting failed");
    return text;
}
class RegistryOverride
{
    HKEY Root = nullptr;
    bool Active = false;
    std::wstring Path;
public:
    RegistryOverride()
    {
        GUID guid{};
        if (CoCreateGuid(&guid) != S_OK) throw std::runtime_error("Cannot make isolated registry key");
        Path = L"Software\\NanaBoxLauncherTests\\" + GuidText(guid);
        auto result = RegCreateKeyExW(HKEY_CURRENT_USER, Path.c_str(), 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &Root, nullptr);
        if (result != ERROR_SUCCESS) throw std::runtime_error("Cannot create isolated HKCU registry key");
        Active = RegOverridePredefKey(HKEY_LOCAL_MACHINE, Root) == ERROR_SUCCESS;
        if (!Active) { RegCloseKey(Root); Root = nullptr; RegDeleteTreeW(HKEY_CURRENT_USER, Path.c_str()); throw std::runtime_error("Cannot install process-local HKLM override"); }
    }
    void Set(std::wstring const& runAs, std::wstring const& executable)
    {
        constexpr wchar_t keyPath[] = L"SOFTWARE\\WOW6432Node\\WinFsp\\Services\\NanaBox.GuestFiles.12345678-1234-4abc-9def-1234567890ab";
        HKEY key = nullptr;
        auto status = RegCreateKeyExW(HKEY_LOCAL_MACHINE, keyPath, 0, nullptr, 0, KEY_ALL_ACCESS | KEY_WOW64_64KEY, nullptr, &key, nullptr);
        if (status != ERROR_SUCCESS) throw std::runtime_error("Cannot create fake WinFsp registration");
        auto write = [&](wchar_t const* name, std::wstring const& value) {
            auto rc = RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<BYTE const*>(value.c_str()),
                static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
            if (rc != ERROR_SUCCESS) { RegCloseKey(key); throw std::runtime_error("Cannot write fake registration value"); }
        };
        write(L"RunAs", runAs);
        write(L"Executable", executable);
        RegCloseKey(key);
    }
    bool HasProfileKey(std::wstring const& profile) const
    {
        auto name = NanaBox::WinFsp::Launcher::ProfileClassName(profile);
        auto path = std::wstring(L"SOFTWARE\\WOW6432Node\\WinFsp\\Services\\") + name;
        HKEY key = nullptr;
        auto status = RegOpenKeyExW(HKEY_LOCAL_MACHINE, path.c_str(), 0, KEY_QUERY_VALUE, &key);
        if (status == ERROR_SUCCESS) RegCloseKey(key);
        return status == ERROR_SUCCESS;
    }
    ~RegistryOverride()
    {
        if (Active) RegOverridePredefKey(HKEY_LOCAL_MACHINE, nullptr);
        if (Root) RegCloseKey(Root);
        if (!Path.empty()) RegDeleteTreeW(HKEY_CURRENT_USER, Path.c_str());
    }
};
std::wstring TokenUserSid(HANDLE token)
{
    DWORD bytes = 0;
    if (GetTokenInformation(token, TokenUser, nullptr, 0, &bytes) || GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes < sizeof(TOKEN_USER) || bytes > 65536)
        throw std::runtime_error("Cannot inspect current user SID");
    std::vector<BYTE> data(bytes);
    if (!GetTokenInformation(token, TokenUser, data.data(), bytes, &bytes)) throw std::runtime_error("Cannot read current user SID");
    LPWSTR text = nullptr;
    if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(data.data())->User.Sid, &text)) throw std::runtime_error("Cannot format current user SID");
    std::wstring result(text);
    LocalFree(text);
    return result;
}
bool IsBuiltInServiceSid(HANDLE token)
{
    DWORD bytes = 0;
    if (GetTokenInformation(token, TokenUser, nullptr, 0, &bytes) || GetLastError() != ERROR_INSUFFICIENT_BUFFER || bytes < sizeof(TOKEN_USER) || bytes > 65536)
        throw std::runtime_error("Cannot inspect primary caller identity");
    std::vector<BYTE> data(bytes);
    if (!GetTokenInformation(token, TokenUser, data.data(), bytes, &bytes)) throw std::runtime_error("Cannot read primary caller identity");
    auto sid = reinterpret_cast<TOKEN_USER*>(data.data())->User.Sid;
    return IsWellKnownSid(sid, WinLocalSystemSid) || IsWellKnownSid(sid, WinLocalServiceSid) || IsWellKnownSid(sid, WinNetworkServiceSid);
}
std::wstring AccountSid(std::wstring const& account)
{
    DWORD sidBytes = 0, domainChars = 0;
    SID_NAME_USE use{};
    LookupAccountNameW(nullptr, account.c_str(), nullptr, &sidBytes, nullptr, &domainChars, &use);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || !sidBytes || sidBytes > 65536 || domainChars > 65536) return {};
    std::vector<BYTE> sid(sidBytes);
    std::vector<wchar_t> domain(domainChars ? domainChars : 1);
    if (!LookupAccountNameW(nullptr, account.c_str(), sid.data(), &sidBytes, domain.data(), &domainChars, &use) || use != SidTypeUser) return {};
    LPWSTR text = nullptr;
    if (!ConvertSidToStringSidW(sid.data(), &text)) return {};
    std::wstring result(text);
    LocalFree(text);
    return result;
}
std::wstring OtherLocalUserSid(std::wstring const& current)
{
    DWORD resume = 0, entries = 0, total = 0;
    LPUSER_INFO_0 users = nullptr;
    auto result = NetUserEnum(nullptr, 0, FILTER_NORMAL_ACCOUNT, reinterpret_cast<LPBYTE*>(&users), MAX_PREFERRED_LENGTH, &entries, &total, &resume);
    if (result != NERR_Success && result != ERROR_MORE_DATA) return {};
    wchar_t computer[MAX_COMPUTERNAME_LENGTH + 1]{};
    DWORD computerLength = static_cast<DWORD>(std::size(computer));
    if (!GetComputerNameW(computer, &computerLength)) { if (users) NetApiBufferFree(users); return {}; }
    std::wstring prefix(computer, computerLength);
    prefix += L"\\";
    std::wstring other;
    for (DWORD index = 0; index < entries; ++index)
    {
        auto account = prefix + users[index].usri0_name;
        auto sid = AccountSid(account);
        if (!sid.empty() && sid != current) { other = std::move(sid); break; }
    }
    if (users) NetApiBufferFree(users);
    return other;
}
std::wstring FreeDrive()
{
    auto drives = GetLogicalDrives();
    if (!drives) throw std::runtime_error("Cannot query local drive letters");
    for (int index = 25; index >= 0; --index)
        if (!(drives & (1UL << index))) return std::wstring{ wchar_t(L'A' + index), L':' };
    throw std::runtime_error("No free drive letter for fake launcher test");
}
std::wstring OccupiedDrive()
{
    auto drives = GetLogicalDrives();
    if (!drives) throw std::runtime_error("Cannot query local drive letters");
    for (int index = 0; index < 26; ++index)
        if (drives & (1UL << index)) return std::wstring{ wchar_t(L'A' + index), L':' };
    throw std::runtime_error("No occupied drive letter for fake launcher test");
}
struct ThreadTokenScope
{
    bool Active = false;
    explicit ThreadTokenScope(HANDLE token)
    {
        Active = SetThreadToken(nullptr, token) != FALSE;
    }
    ~ThreadTokenScope() { if (Active) RevertToSelf(); }
};
struct FakeApi
{
    using Reset = void (*)();
    using SetStrings = void (*)(const wchar_t*, ULONG, LONG, ULONG);
    using SetStart = void (*)(LONG, ULONG);
    using GetUlong = ULONG (*)();
    using GetBoolean = BOOLEAN (*)();
    using GetString = const wchar_t* (*)();
    Reset reset{}; SetStrings setList{}, setInfo{}; SetStart setStart{};
    GetUlong startCount{}, startArgumentCount{}, setRecordCount{}; GetBoolean hasSecret{}, allowImpersonation{};
    GetString startClass{}, startId{}, startArgument{};
    explicit FakeApi(HMODULE module)
    {
#define IMPORT(member, name) member = reinterpret_cast<decltype(member)>(GetProcAddress(module, name)); if (!member) throw std::runtime_error("Missing fake DLL export")
        IMPORT(reset, "FakeReset"); IMPORT(setList, "FakeSetList"); IMPORT(setInfo, "FakeSetInfo"); IMPORT(setStart, "FakeSetStart");
        IMPORT(startCount, "FakeGetStartCount"); IMPORT(startArgumentCount, "FakeGetStartArgumentCount"); IMPORT(setRecordCount, "FakeGetSetRecordCount");
        IMPORT(hasSecret, "FakeGetStartHasSecret"); IMPORT(allowImpersonation, "FakeGetStartAllowImpersonation");
        IMPORT(startClass, "FakeGetStartClass"); IMPORT(startId, "FakeGetStartId"); IMPORT(startArgument, "FakeGetStartArgument");
#undef IMPORT
    }
};
void TestGuestProfiles(HMODULE module, FakeApi const& fake, RegistryOverride& registry,
    std::wstring const& executable, std::wstring const& currentUserSid);
void TestPrepareHostedProfiles(std::wstring const& currentUserSid);
void RunTests(HMODULE module, FakeApi const& fake, Launcher const& launcher, RegistryOverride& registry,
    std::wstring const& executable, std::wstring const& freeDrive, std::wstring const& occupiedDrive, std::wstring const& currentUserSid)
{
    constexpr wchar_t profile[] = L"12345678-1234-4abc-9def-1234567890ab";
    constexpr wchar_t id[] = L"aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee";
    constexpr wchar_t className[] = L"NanaBox.GuestFiles.12345678-1234-4abc-9def-1234567890ab";

    fake.reset();
    Throws([&] { launcher.Start(L"00000000-0000-0000-0000-000000000000", id, freeDrive); }, "zero profile GUID");
    Throws([&] { launcher.Start(L"123456781234-4abc-9def-1234567890ab", id, freeDrive); }, "malformed profile GUID");
    Throws([&] { launcher.Start(profile, L"not-a-guid", freeDrive); }, "malformed instance GUID");
    for (auto const& target : { std::wstring(L"relative"), std::wstring(L"C:relative"), std::wstring(L"\\\\server\\share"),
        std::wstring(L"C:\\bad\"target"), std::wstring(L"C:\\bad\npath"), std::wstring(L"C:\\") + std::wstring(32700, L'x') })
        Throws([&] { launcher.Start(profile, id, target); }, "invalid target syntax or length");
    Throws([&] { launcher.Start(profile, id, occupiedDrive); }, "occupied drive");
    wchar_t windowsDirectory[32768]{};
    auto windowsLength = GetWindowsDirectoryW(windowsDirectory, static_cast<UINT>(std::size(windowsDirectory)));
    CHECK(windowsLength && windowsLength < std::size(windowsDirectory));
    Throws([&] { launcher.Start(profile, id, windowsDirectory); }, "existing directory");
    CHECK(fake.startCount() == 0);

    auto secretTarget = freeDrive + L"\\private-sentinel";
    fake.setStart(static_cast<LONG>(0xC0000001), ERROR_INVALID_FUNCTION);
    try { launcher.Start(profile, id, secretTarget); CHECK(false); }
    catch (std::exception const& error) { CHECK(std::string(error.what()).find("private-sentinel") == std::string::npos); }
    CHECK(fake.startCount() == 1);

    registry.Set(L"LocalService", executable);
    Throws([&] { launcher.Start(profile, id, freeDrive); }, "RunAs not caller");
    registry.Set(L".", L"C:\\untrusted.exe");
    Throws([&] { launcher.Start(profile, id, freeDrive); }, "registered executable mismatch");
    registry.Set(L".", executable);

    auto tempBase = std::wstring(32768, L'\0');
    auto tempLength = GetTempPathW(static_cast<DWORD>(tempBase.size()), tempBase.data());
    CHECK(tempLength && tempLength < tempBase.size());
    tempBase.resize(tempLength);
    GUID mountGuid{};
    if (CoCreateGuid(&mountGuid) != S_OK) throw std::runtime_error("Cannot make temporary mount target");
    auto directoryTarget = tempBase + GuidText(mountGuid);
    auto separatorTarget = directoryTarget + L"\\";
    fake.reset();
    launcher.Start(profile, id, freeDrive);
    CHECK(fake.startCount() == 1);
    CHECK(fake.startArgumentCount() == 1);
    CHECK(fake.hasSecret() == FALSE);
    CHECK(fake.allowImpersonation() == TRUE);
    CHECK(std::wstring(fake.startClass()) == className);
    CHECK(std::wstring(fake.startId()) == id);
    CHECK(std::wstring(fake.startArgument()) == freeDrive);

    fake.reset();
    launcher.Start(profile, id, separatorTarget);
    CHECK(std::wstring(fake.startArgument()) == directoryTarget);

    fake.reset();
    launcher.Start(L"{12345678-1234-4abc-9def-1234567890ab}", id, freeDrive);
    CHECK(fake.startCount() == 1);
    CHECK(std::wstring(fake.startClass()) == className);

    std::wstring helperExecutable = L"C:\\trusted-helper.exe";
    Launcher helperLauncher(module, helperExecutable);
    registry.Set(L".", executable);
    Throws([&] { helperLauncher.Start(profile, id, freeDrive); }, "explicit expected executable mismatch");
    registry.Set(L".", helperExecutable);
    fake.reset();
    helperLauncher.Start(profile, id, freeDrive);
    CHECK(fake.startCount() == 1);
    CHECK(std::wstring(fake.startArgument()) == freeDrive);
    registry.Set(L".", executable);

    auto wanted = className;
    auto setList = [&](std::vector<wchar_t> const& values, LONG status = 0, ULONG error = 0) {
        fake.setList(values.data(), static_cast<ULONG>(values.size()), status, error);
    };
    auto setInfo = [&](std::vector<wchar_t> const& values, LONG status = 0, ULONG error = 0) {
        fake.setInfo(values.data(), static_cast<ULONG>(values.size()), status, error);
    };
    setList(MultiString({ L"Other.Service.Class", id, wanted, id }));
    setInfo(MultiString({ wanted, id, L"running" }));
    auto instances = launcher.List();
    CHECK(instances.size() == 1 && instances[0].Profile == profile && instances[0].Id == id);
    CHECK(launcher.Running(profile, id));

    setList(MultiString({ wanted, id }));
    setInfo(MultiString({ wanted, id, L"running" }), 0, ERROR_ACCESS_DENIED);
    CHECK(launcher.List().empty());
    setInfo(MultiString({ wanted, id, L"running" }), 0, ERROR_FILE_NOT_FOUND);
    CHECK(launcher.List().empty());
    setInfo(MultiString({ wanted, id, L"running" }), 0, ERROR_NOT_FOUND);
    CHECK(launcher.List().empty());

    setInfo(MultiString({ L"Other.Service.Class", id, L"running" }));
    Throws([&] { (void)launcher.Running(profile, id); }, "GetInfo identity mismatch");
    setInfo(MultiString({ wanted, id, L"running" }), static_cast<LONG>(0xC0000001), 0);
    Throws([&] { (void)launcher.List(); }, "negative transport NTSTATUS");
    setInfo(MultiString({ wanted, id, L"running" }));
    setList(MultiString({ wanted, id }), static_cast<LONG>(0x80000005), ERROR_MORE_DATA);
    Throws([&] { (void)launcher.List(); }, "MoreData cannot return partial success");
    std::vector<wchar_t> oddList{ L'N', L'a', L'n', L'a', L'\0' };
    setList(oddList);
    Throws([&] { (void)launcher.List(); }, "odd name-list item count");
    std::vector<wchar_t> unterminated{ L'a', L'b', L'c' };
    setList(unterminated);
    Throws([&] { (void)launcher.List(); }, "unterminated name-list strings");
    setList(MultiString({ wanted, id }));
    setInfo(unterminated);
    Throws([&] { (void)launcher.Running(profile, id); }, "malformed GetInfo response");
    TestGuestProfiles(module, fake, registry, executable, currentUserSid);
}

void TestGuestProfiles(HMODULE module, FakeApi const& fake, RegistryOverride& registry,
    std::wstring const& executable, std::wstring const& currentUserSid)
{
    using namespace NanaBox::WinFsp;
    GuestProfile profile;
    profile.Id = L"87654321-4321-4abc-9def-abcdef012345";
    profile.RuntimeId = L"{bbbbbbbb-cccc-4ddd-8eee-ffffffffffff}";
    profile.Alias = L"disk%1 %%A";
    profile.Principals = { currentUserSid, currentUserSid };
    auto prepared = GuestProfiles::Prepare(profile);
    CHECK(prepared.ClassName == L"NanaBox.GuestFiles.87654321-4321-4abc-9def-abcdef012345");
    CHECK(prepared.RuntimeId == L"bbbbbbbb-cccc-4ddd-8eee-ffffffffffff");
    CHECK(prepared.ReadOnly);
    CHECK(prepared.Alias == profile.Alias);
    CHECK(prepared.Principals.size() == 1 && prepared.Principals[0] == currentUserSid);
    CHECK(prepared.CommandLine == L"--guest bbbbbbbb-cccc-4ddd-8eee-ffffffffffff 27458 root %1 --volume-prefix \"disk%%1 %%%%A\" --read-only");
    CHECK(prepared.Security == L"D:P(A;;WPLC;;;SY)(A;;WPLC;;;BA)(A;;RPWPLC;;;" + currentUserSid + L")");

    profile.Alias = L"NAS-测试-😀";
    auto utf16 = GuestProfiles::Prepare(profile);
    CHECK(utf16.Alias == profile.Alias);
    profile.Alias.assign(66, L'中');
    auto maxUtf8Alias = GuestProfiles::Prepare(profile);
    CHECK(maxUtf8Alias.Alias == profile.Alias);
    CHECK(WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, profile.Alias.data(), static_cast<int>(profile.Alias.size()), nullptr, 0, nullptr, nullptr) == 198);
    profile.Alias.assign(67, L'中');
    Throws([&] { (void)GuestProfiles::Prepare(profile); }, "alias UTF-8 byte limit");
    profile.Alias.assign(1, static_cast<wchar_t>(0xD800));
    Throws([&] { (void)GuestProfiles::Prepare(profile); }, "unpaired UTF-16 surrogate");

    profile.Alias = L"vm-safe";
    profile.RuntimeId = L"a42e7cda-d03f-480c-9cc2-a4deb8a37878";
    Throws([&] { (void)GuestProfiles::Prepare(profile); }, "parent partition identity");
    profile.RuntimeId = L"ffffffff-ffff-ffff-ffff-ffffffffffff";
    Throws([&] { (void)GuestProfiles::Prepare(profile); }, "any partition identity");
    profile.RuntimeId = L"bbbbbbbb-cccc-4ddd-8eee-ffffffffffff";
    profile.Alias = L"bad/name";
    Throws([&] { (void)GuestProfiles::Prepare(profile); }, "path separator alias");
    profile.Alias = std::wstring(201, L'x');
    Throws([&] { (void)GuestProfiles::Prepare(profile); }, "alias length cap");
    profile.Alias = L"vm-safe";
    profile.Principals.clear();
    Throws([&] { (void)GuestProfiles::Prepare(profile); }, "empty principal list");
    profile.Principals.assign(65, currentUserSid);
    Throws([&] { (void)GuestProfiles::Prepare(profile); }, "principal count cap");
    profile.Principals = { L"S-1-1-0" };
    Throws([&] { (void)GuestProfiles::Prepare(profile); }, "Everyone SID");
    profile.Principals = { L"S-1-5-11" };
    Throws([&] { (void)GuestProfiles::Prepare(profile); }, "Authenticated Users SID");
    profile.Principals = { L"S-1-5-32-545" };
    Throws([&] { (void)GuestProfiles::Prepare(profile); }, "Builtin Users SID");
    profile.Principals = { L"S-1-5-32-546" };
    Throws([&] { (void)GuestProfiles::Prepare(profile); }, "Builtin Guests SID");
    profile.Principals = { L"S-1-5-32-555" };
    Throws([&] { (void)GuestProfiles::Prepare(profile); }, "Builtin Remote Desktop Users group SID");
    profile.Principals = { L"S-1-5-32-544" };
    Throws([&] { (void)GuestProfiles::Prepare(profile); }, "Builtin Administrators SID");
    profile.Principals = { L"S-1-5-18" };
    Throws([&] { (void)GuestProfiles::Prepare(profile); }, "LocalSystem SID");
    profile.Principals = { L"S-1-5-19" };
    Throws([&] { (void)GuestProfiles::Prepare(profile); }, "LocalService SID");
    profile.Principals = { L"S-1-5-20" };
    Throws([&] { (void)GuestProfiles::Prepare(profile); }, "NetworkService SID");
    profile.Principals = { L"S-1-5-21-1111111111-2222222222-3333333333-513" };
    Throws([&] { (void)GuestProfiles::Prepare(profile); }, "unresolved domain group SID");

    TestPrepareHostedProfiles(currentUserSid);

    profile.Principals = { currentUserSid };
    profile.Alias = L"sorted";
    auto otherUserSid = OtherLocalUserSid(currentUserSid);
    if (!otherUserSid.empty()) {
        profile.Principals = { otherUserSid, currentUserSid, otherUserSid };
        auto ordered = GuestProfiles::Prepare(profile);
        CHECK(ordered.Principals.size() == 2);
        CHECK(std::is_sorted(ordered.Principals.begin(), ordered.Principals.end()));
        CHECK(ordered.Security.find(L"(A;;RPWPLC;;;" + ordered.Principals[0] + L")") < ordered.Security.find(L"(A;;RPWPLC;;;" + ordered.Principals[1] + L")"));
    } else {
        std::cout << "SKIP distinct-user SID ordering case: no second resolvable local user\\n";
    }

    profile.ReadOnly = false;
    auto writable = GuestProfiles::Prepare(profile);
    CHECK(!writable.ReadOnly);
    CHECK(writable.CommandLine == L"--guest bbbbbbbb-cccc-4ddd-8eee-ffffffffffff 27459 root %1 --volume-prefix \"sorted\" --read-write");
    CHECK(writable.CommandLine.find(L" 27458 ") == std::wstring::npos);
    CHECK(writable.CommandLine.find(L" 27459 root %1 ") != std::wstring::npos);

    GuestProfiles registrations(module, executable);
    fake.reset();
    try { registrations.Register(profile); CHECK(false); }
    catch (std::exception const& error) { CHECK(std::string(error.what()).find("administrator privileges") != std::string::npos); }
    CHECK(fake.setRecordCount() == 0);
    CHECK(!registry.HasProfileKey(profile.Id));
    try { registrations.Retire(profile.Id); CHECK(false); }
    catch (std::exception const& error) { CHECK(std::string(error.what()).find("administrator privileges") != std::string::npos); }
    CHECK(fake.setRecordCount() == 0);
    CHECK(!registry.HasProfileKey(profile.Id));
}

void TestPrepareHostedProfiles(std::wstring const& currentUserSid)
{
    using namespace NanaBox::WinFsp;
    HostedGuestProfile profile;
    profile.Id = L"87654321-4321-4abc-9def-abcdef012345";
    profile.ManagedId = L"aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee";
    profile.RuntimeRoot = L"C:\\Runtime Store\\literal%root\\";
    profile.RuntimeService = L"NanaBox.Runtime.Test-0123456789abcdef";
    profile.UserSid = currentUserSid;

    auto prepared = GuestProfiles::PrepareHosted(profile);
    auto expectedBootstrap = L"NanaBox.GuestFiles.Bootstrap." + profile.Id;
    auto expectedHost = L"NanaBox.GuestFiles.Host." + profile.Id;
    CHECK(prepared.BootstrapClass == expectedBootstrap);
    CHECK(prepared.HostClass == expectedHost);
    CHECK(prepared.BootstrapClass != prepared.HostClass);
    CHECK(prepared.BootstrapClass != Launcher::ProfileClassName(profile.Id));
    CHECK(prepared.HostClass != Launcher::ProfileClassName(profile.Id));
    CHECK(prepared.UserSid == currentUserSid);
    CHECK(prepared.BootstrapCommand == L"--guest-bootstrap " + profile.Id + L" " + profile.ManagedId +
        L" --runtime-root \"C:\\Runtime Store\\literal%%root\\\\\" --runtime-service \"" +
        profile.RuntimeService + L"\" --owner-sid " + currentUserSid + L" --mount %1 --instance %2");
    CHECK(prepared.HostCommand == L"--guest-broker-host " + profile.Id + L" " + profile.ManagedId +
        L" --runtime-root \"C:\\Runtime Store\\literal%%root\\\\\" --runtime-service \"" +
        profile.RuntimeService + L"\" --owner-sid " + currentUserSid + L" --bootstrap %1 --mount %2 --instance %3");
    CHECK(prepared.BootstrapCommand.find(L"%1") != std::wstring::npos && prepared.BootstrapCommand.find(L"%2") != std::wstring::npos);
    CHECK(prepared.HostCommand.find(L"%1") != std::wstring::npos && prepared.HostCommand.find(L"%2") != std::wstring::npos &&
        prepared.HostCommand.find(L"%3") != std::wstring::npos);
    CHECK(prepared.BootstrapSecurity == L"D:P(A;;WPLC;;;SY)(A;;WPLC;;;BA)(A;;RPWPLC;;;" + currentUserSid + L")");
    CHECK(prepared.HostSecurity == L"D:P(A;;WPLC;;;SY)(A;;WPLC;;;BA)(A;;RP;;;" + currentUserSid + L")");
    CHECK(prepared.HostSecurity.find(L"(A;;RPWPLC;;;" + currentUserSid + L")") == std::wstring::npos);

    auto invalid = profile;
    invalid.Id = L"not-a-guid";
    Throws([&] { (void)GuestProfiles::PrepareHosted(invalid); }, "invalid hosted profile ID");
    invalid = profile; invalid.Id = L"00000000-0000-0000-0000-000000000000";
    Throws([&] { (void)GuestProfiles::PrepareHosted(invalid); }, "zero hosted profile ID");
    invalid = profile; invalid.ManagedId = L"{not-a-guid}";
    Throws([&] { (void)GuestProfiles::PrepareHosted(invalid); }, "invalid managed runtime ID");
    invalid = profile; invalid.ManagedId = L"00000000-0000-0000-0000-000000000000";
    Throws([&] { (void)GuestProfiles::PrepareHosted(invalid); }, "zero managed runtime ID");

    for (auto const& root : { std::wstring(L"relative"), std::wstring(L"C:relative"), std::wstring(L"\\\\server\\share"),
        std::wstring(L"C:\\"), std::wstring(L"C:\\bad\"root"), std::wstring(L"C:\\bad\nroot"),
        std::wstring(L"C:\\") + std::wstring(16000, L'x') }) {
        invalid = profile; invalid.RuntimeRoot = root;
        Throws([&] { (void)GuestProfiles::PrepareHosted(invalid); }, "invalid hosted runtime root");
    }
    invalid = profile; invalid.RuntimeService.clear();
    Throws([&] { (void)GuestProfiles::PrepareHosted(invalid); }, "empty hosted runtime service");
    invalid = profile; invalid.RuntimeService = L"NanaBox.Runtime/foreign";
    Throws([&] { (void)GuestProfiles::PrepareHosted(invalid); }, "invalid hosted runtime service syntax");
    invalid = profile; invalid.RuntimeService = std::wstring(129, L'x');
    Throws([&] { (void)GuestProfiles::PrepareHosted(invalid); }, "overlong hosted runtime service");
    invalid = profile; invalid.UserSid = L"not-a-sid";
    Throws([&] { (void)GuestProfiles::PrepareHosted(invalid); }, "invalid hosted user SID");
    invalid = profile; invalid.UserSid = L"S-1-5-32-545";
    Throws([&] { (void)GuestProfiles::PrepareHosted(invalid); }, "broad hosted user SID");
}

void TestIdentificationToken(FakeApi const& fake, Launcher const& launcher,
    std::wstring const& profile, std::wstring const& id, std::wstring const& freeDrive, bool primaryPrivileged)
{
    HANDLE source = nullptr;
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY | TOKEN_DUPLICATE, TRUE, &source)) {
        if (GetLastError() != ERROR_NO_TOKEN && !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &source)) {
            std::cout << "SKIP identification-token case: cannot open caller token\n"; return;
        }
        if (!source && !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &source)) {
            std::cout << "SKIP identification-token case: cannot open process token\n"; return;
        }
    }
    HANDLE identification = nullptr;
    if (!DuplicateTokenEx(source, TOKEN_QUERY | TOKEN_IMPERSONATE | TOKEN_DUPLICATE, nullptr,
        SecurityIdentification, TokenImpersonation, &identification)) {
        CloseHandle(source); std::cout << "SKIP identification-token case: DuplicateTokenEx unavailable\n"; return;
    }
    CloseHandle(source);
    if (!SetThreadToken(nullptr, identification)) {
        CloseHandle(identification); std::cout << "SKIP identification-token case: SetThreadToken unavailable\n"; return;
    }
    Throws([&] { Launcher::RequireDecoderContext(); }, primaryPrivileged ? "decoder checks elevated primary token despite thread token" : "decoder rejects identification-level thread token");
    fake.reset();
    Throws([&] { launcher.Start(profile, id, freeDrive); }, "identification-level caller token");
    CHECK(fake.startCount() == 0);
    RevertToSelf();
    CloseHandle(identification);
}
}

int wmain(int argc, wchar_t** argv)
{
    if (argc != 2) { std::cout << "Usage: WinFspLauncherTests.exe <fake-dll>\n"; return 2; }
    auto module = LoadLibraryW(argv[1]);
    if (!module) { std::cout << "Could not load fake launcher DLL\n"; return 2; }
    int result = 0;
    try {
        FakeApi fake(module);
        Launcher launcher(module);
        RegistryOverride registry;
        wchar_t executableBuffer[32768]{};
        auto length = GetModuleFileNameW(nullptr, executableBuffer, static_cast<DWORD>(std::size(executableBuffer)));
        if (!length || length >= std::size(executableBuffer)) throw std::runtime_error("Cannot query test executable path");
        std::wstring executable(executableBuffer, length);
        constexpr wchar_t profile[] = L"12345678-1234-4abc-9def-1234567890ab";
        constexpr wchar_t id[] = L"aaaaaaaa-bbbb-4ccc-8ddd-eeeeeeeeeeee";
        auto freeDrive = FreeDrive();
        auto occupiedDrive = OccupiedDrive();
        registry.Set(L".", executable);

        HANDLE processToken = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &processToken))
            throw std::runtime_error("Cannot inspect test caller token");
        TOKEN_ELEVATION elevation{};
        DWORD returned = 0;
        if (!GetTokenInformation(processToken, TokenElevation, &elevation, sizeof(elevation), &returned)) {
            CloseHandle(processToken); throw std::runtime_error("Cannot inspect caller elevation");
        }
        bool serviceIdentity = IsBuiltInServiceSid(processToken);
        auto currentUserSid = TokenUserSid(processToken);
        if (elevation.TokenIsElevated || serviceIdentity) {
            Throws([&] { Launcher::RequireDecoderContext(); }, "privileged process identity cannot run decoder");
            fake.reset();
            Throws([&] { launcher.Start(profile, id, freeDrive); }, "elevated caller must be refused");
            CHECK(fake.startCount() == 0);

            if (serviceIdentity) {
                std::cout << "SKIP positive suite: built-in service primary identity has no real unelevated user context\n";
                CloseHandle(processToken); FreeLibrary(module); return Failures ? 1 : 0;
            }
            HANDLE restricted = nullptr, impersonation = nullptr;
            if (!CreateRestrictedToken(processToken, DISABLE_MAX_PRIVILEGE | LUA_TOKEN, 0, nullptr, 0, nullptr, 0, nullptr, &restricted) ||
                !DuplicateTokenEx(restricted, TOKEN_QUERY | TOKEN_IMPERSONATE | TOKEN_DUPLICATE, nullptr,
                    SecurityImpersonation, TokenImpersonation, &impersonation)) {
                if (restricted) CloseHandle(restricted);
                CloseHandle(processToken);
                std::cout << "SKIP positive suite: cannot create a restricted unelevated token\n";
                result = Failures ? 1 : 0;
                FreeLibrary(module);
                return result;
            }
            CloseHandle(restricted);
            TOKEN_ELEVATION restrictedElevation{};
            if (!GetTokenInformation(impersonation, TokenElevation, &restrictedElevation, sizeof(restrictedElevation), &returned) ||
                restrictedElevation.TokenIsElevated) {
                CloseHandle(impersonation); CloseHandle(processToken);
                std::cout << "SKIP positive suite: restricted token was not unelevated/impersonable\n";
                FreeLibrary(module); return Failures ? 1 : 0;
            }
            CloseHandle(processToken);
            { ThreadTokenScope caller(impersonation);
              if (!caller.Active) { std::cout << "SKIP positive suite: SetThreadToken unavailable\n"; CloseHandle(impersonation); FreeLibrary(module); return Failures ? 1 : 0; }
              Throws([&] { Launcher::RequireDecoderContext(); }, "thread impersonation cannot downgrade decoder process token");
              RunTests(module, fake, launcher, registry, executable, freeDrive, occupiedDrive, currentUserSid);
              TestIdentificationToken(fake, launcher, profile, id, freeDrive, true); }
            CloseHandle(impersonation);
        } else {
            try { Launcher::RequireDecoderContext(); CHECK(true); }
            catch (...) { CHECK(false); }
            CloseHandle(processToken);
            RunTests(module, fake, launcher, registry, executable, freeDrive, occupiedDrive, currentUserSid);
            TestIdentificationToken(fake, launcher, profile, id, freeDrive, false);
        }
    } catch (std::exception const& error) {
        std::cout << "Harness error: " << error.what() << "\n";
        ++Failures;
    }
    FreeLibrary(module);
    if (Failures) { std::cout << Failures << "/" << Checks << " checks failed\n"; result = 1; }
    else { std::cout << Checks << " checks passed\n"; result = 0; }
    return result;
}
