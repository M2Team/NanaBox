#include <windows.h>
#include <cstring>
#include <string>
#include <vector>

namespace
{
std::vector<wchar_t> ListData;
std::vector<wchar_t> InfoData;
LONG ListStatus = 0;
LONG InfoStatus = 0;
LONG StartStatus = 0;
ULONG ListError = 0;
ULONG InfoError = 0;
ULONG StartError = 0;
ULONG StartCount = 0;
ULONG SetRecordCount = 0;
ULONG StartArgumentCount = 0;
BOOLEAN StartHasSecret = TRUE;
BOOLEAN StartAllowImpersonation = FALSE;
std::wstring StartClass;
std::wstring StartId;
std::wstring StartArgument;
}

extern "C" __declspec(dllexport) void FakeReset()
{
    ListData.clear(); InfoData.clear();
    ListStatus = InfoStatus = StartStatus = 0;
    ListError = InfoError = StartError = StartCount = StartArgumentCount = SetRecordCount = 0;
    StartHasSecret = TRUE; StartAllowImpersonation = FALSE;
    StartClass.clear(); StartId.clear(); StartArgument.clear();
}
extern "C" __declspec(dllexport) void FakeSetList(const wchar_t* data, ULONG count, LONG status, ULONG error)
{ ListData.assign(data, data + count); ListStatus = status; ListError = error; }
extern "C" __declspec(dllexport) void FakeSetInfo(const wchar_t* data, ULONG count, LONG status, ULONG error)
{ InfoData.assign(data, data + count); InfoStatus = status; InfoError = error; }
extern "C" __declspec(dllexport) void FakeSetStart(LONG status, ULONG error)
{ StartStatus = status; StartError = error; }
extern "C" __declspec(dllexport) ULONG FakeGetStartCount() { return StartCount; }
extern "C" __declspec(dllexport) ULONG FakeGetSetRecordCount() { return SetRecordCount; }
extern "C" __declspec(dllexport) ULONG FakeGetStartArgumentCount() { return StartArgumentCount; }
extern "C" __declspec(dllexport) BOOLEAN FakeGetStartHasSecret() { return StartHasSecret; }
extern "C" __declspec(dllexport) BOOLEAN FakeGetStartAllowImpersonation() { return StartAllowImpersonation; }
extern "C" __declspec(dllexport) const wchar_t* FakeGetStartClass() { return StartClass.c_str(); }
extern "C" __declspec(dllexport) const wchar_t* FakeGetStartId() { return StartId.c_str(); }
extern "C" __declspec(dllexport) const wchar_t* FakeGetStartArgument() { return StartArgument.c_str(); }

extern "C" __declspec(dllexport) LONG FspLaunchStartEx(PWSTR name, PWSTR id, ULONG count,
    PWSTR* arguments, BOOLEAN hasSecret, BOOLEAN allowImpersonation, PULONG error)
{
    ++StartCount;
    StartClass = name ? name : L"";
    StartId = id ? id : L"";
    StartArgumentCount = count;
    StartArgument = count && arguments && arguments[0] ? arguments[0] : L"";
    StartHasSecret = hasSecret;
    StartAllowImpersonation = allowImpersonation;
    *error = StartError;
    return StartStatus;
}
extern "C" __declspec(dllexport) LONG FspLaunchStop(PWSTR, PWSTR, PULONG error)
{ *error = 0; return 0; }
extern "C" __declspec(dllexport) LONG FspLaunchGetInfo(PWSTR, PWSTR, PWSTR output, PULONG bytes, PULONG error)
{
    *error = InfoError;
    if (InfoStatus < 0) return InfoStatus;
    if (!bytes || *bytes < InfoData.size() * sizeof(wchar_t)) { *error = ERROR_MORE_DATA; return static_cast<LONG>(0x80000005); }
    std::memcpy(output, InfoData.data(), InfoData.size() * sizeof(wchar_t));
    *bytes = static_cast<ULONG>(InfoData.size() * sizeof(wchar_t));
    return InfoStatus;
}
extern "C" __declspec(dllexport) LONG FspLaunchGetNameList(PWSTR output, PULONG bytes, PULONG error)
{
    *error = ListError;
    if (ListStatus < 0) return ListStatus;
    if (!bytes || *bytes < ListData.size() * sizeof(wchar_t)) { *error = ERROR_MORE_DATA; return static_cast<LONG>(0x80000005); }
    std::memcpy(output, ListData.data(), ListData.size() * sizeof(wchar_t));
    *bytes = static_cast<ULONG>(ListData.size() * sizeof(wchar_t));
    return ListStatus;
}

extern "C" __declspec(dllexport) LONG FspLaunchRegSetRecord(PWSTR, const void*)
{ ++SetRecordCount; return 0; }
