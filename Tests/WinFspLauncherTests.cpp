#include <windows.h>
#include <objbase.h>
#include <iostream>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>
#include "WinFspLauncher.h"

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
    ~RegistryOverride()
    {
        if (Active) RegOverridePredefKey(HKEY_LOCAL_MACHINE, nullptr);
        if (Root) RegCloseKey(Root);
        if (!Path.empty()) RegDeleteTreeW(HKEY_CURRENT_USER, Path.c_str());
    }
};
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
    GetUlong startCount{}, startArgumentCount{}; GetBoolean hasSecret{}, allowImpersonation{};
    GetString startClass{}, startId{}, startArgument{};
    explicit FakeApi(HMODULE module)
    {
#define IMPORT(member, name) member = reinterpret_cast<decltype(member)>(GetProcAddress(module, name)); if (!member) throw std::runtime_error("Missing fake DLL export")
        IMPORT(reset, "FakeReset"); IMPORT(setList, "FakeSetList"); IMPORT(setInfo, "FakeSetInfo"); IMPORT(setStart, "FakeSetStart");
        IMPORT(startCount, "FakeGetStartCount"); IMPORT(startArgumentCount, "FakeGetStartArgumentCount");
        IMPORT(hasSecret, "FakeGetStartHasSecret"); IMPORT(allowImpersonation, "FakeGetStartAllowImpersonation");
        IMPORT(startClass, "FakeGetStartClass"); IMPORT(startId, "FakeGetStartId"); IMPORT(startArgument, "FakeGetStartArgument");
#undef IMPORT
    }
};
void RunTests(HMODULE module, FakeApi const& fake, Launcher const& launcher, RegistryOverride& registry,
    std::wstring const& executable, std::wstring const& freeDrive, std::wstring const& occupiedDrive)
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
              RunTests(module, fake, launcher, registry, executable, freeDrive, occupiedDrive);
              TestIdentificationToken(fake, launcher, profile, id, freeDrive, true); }
            CloseHandle(impersonation);
        } else {
            try { Launcher::RequireDecoderContext(); CHECK(true); }
            catch (...) { CHECK(false); }
            CloseHandle(processToken);
            RunTests(module, fake, launcher, registry, executable, freeDrive, occupiedDrive);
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
