// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "ConfigurationManager.h"
#include "HostCompute.h"
#include "HostComputeCpuGroups.h"
#include "MirroredNetworking.h"
#include "RuntimeControl.h"
#include "RuntimeControlProtocol.h"
#include "HcsNamespaceConfiguration.h"
#include <aclapi.h>
#include <cstdio>
#include <vector>

namespace NanaBox
{
namespace HeadlessGuestQuery
{
inline std::wstring Absolute(std::wstring const &input)
{
    if (input.size() < 3 || input.size() > 32767 || input[1] != L':' || (input[2] != L'\\' && input[2] != L'/') ||
        input.find(L'\0') != input.npos)
        throw winrt::hresult_invalid_argument(L"Use an absolute local path for the configuration and JSON report.");
    auto count = ::GetFullPathNameW(input.c_str(), 0, nullptr, nullptr);
    if (!count || count > 32768)
        winrt::throw_last_error();
    std::wstring result(count, L'\0');
    auto written = ::GetFullPathNameW(input.c_str(), count, result.data(), nullptr);
    if (!written || written >= count)
        winrt::throw_last_error();
    result.resize(written);
    if (result.find(L':', 2) != result.npos || ::GetDriveTypeW(result.substr(0, 3).c_str()) != DRIVE_FIXED)
        throw winrt::hresult_invalid_argument(L"Guest queries use ordinary local fixed-volume paths.");
    return result;
}
inline std::vector<BYTE> TokenSid(HANDLE token)
{
    DWORD size = 0;
    ::GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    if (!size)
        winrt::throw_last_error();
    std::vector<BYTE> bytes(size);
    winrt::check_bool(::GetTokenInformation(token, TokenUser, bytes.data(), size, &size));
    auto sid = reinterpret_cast<TOKEN_USER *>(bytes.data())->User.Sid;
    std::vector<BYTE> result(::GetLengthSid(sid));
    winrt::check_bool(::CopySid(static_cast<DWORD>(result.size()), result.data(), sid));
    return result;
}
class Paths
{
    std::vector<BYTE> Sid;
    std::vector<winrt::handle> Parents;
    bool Trusted(PSID value, bool systemOnly = false) const
    {
        return value &&
               (::IsWellKnownSid(value, WinLocalSystemSid) || ::IsWellKnownSid(value, WinBuiltinAdministratorsSid) ||
                (!systemOnly && ::EqualSid(value, const_cast<BYTE *>(Sid.data()))));
    }

  public:
    Paths()
    {
        HostCpuGroups::RequireAdministrator();
        winrt::handle token;
        winrt::check_bool(::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, token.put()));
        Sid = TokenSid(token.get());
    }
    PSID CurrentSid() const
    {
        return const_cast<BYTE *>(Sid.data());
    }
    void PinParents(std::wstring const &path)
    {
        for (auto directory = std::filesystem::path(path).parent_path(); !directory.empty();)
        {
            winrt::handle handle(::CreateFileW(directory.c_str(), FILE_READ_ATTRIBUTES,
                                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                               FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
            if (handle.get() == INVALID_HANDLE_VALUE)
                winrt::throw_last_error();
            FILE_ATTRIBUTE_TAG_INFO attributes{};
            winrt::check_bool(
                ::GetFileInformationByHandleEx(handle.get(), FileAttributeTagInfo, &attributes, sizeof(attributes)));
            if (!(attributes.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
                (attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                throw winrt::hresult_access_denied(L"Query paths cannot traverse directory aliases or reparse points.");
            Parents.emplace_back(std::move(handle));
            if (Parents.size() > 256)
                throw winrt::hresult_invalid_argument();
            auto parent = directory.parent_path();
            if (parent == directory)
                break;
            directory = std::move(parent);
        }
    }
    bool ValidateFile(HANDLE file, bool systemOnly = false)
    {
        FILE_STANDARD_INFO information{};
        FILE_ATTRIBUTE_TAG_INFO attributes{};
        winrt::check_bool(::GetFileInformationByHandleEx(file, FileStandardInfo, &information, sizeof(information)));
        winrt::check_bool(::GetFileInformationByHandleEx(file, FileAttributeTagInfo, &attributes, sizeof(attributes)));
        if (::GetFileType(file) != FILE_TYPE_DISK || information.Directory || information.NumberOfLinks != 1 ||
            (attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            throw winrt::hresult_access_denied(L"Query files must be ordinary files without aliases or hard links.");
        PSID owner = nullptr;
        PACL acl = nullptr;
        PSECURITY_DESCRIPTOR descriptor = nullptr;
        winrt::check_win32(::GetSecurityInfo(file, SE_FILE_OBJECT,
                                             OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, nullptr,
                                             &acl, nullptr, &descriptor));
        struct Free
        {
            PSECURITY_DESCRIPTOR Value;
            ~Free()
            {
                ::LocalFree(Value);
            }
        } free{descriptor};
        if (!Trusted(owner, systemOnly) || !acl || !::IsValidAcl(acl))
            throw winrt::hresult_access_denied(
                L"The query file is not owned by this caller or a protected platform owner.");
        for (DWORD index = 0; index < acl->AceCount; ++index)
        {
            void *raw = nullptr;
            winrt::check_bool(::GetAce(acl, index, &raw));
            auto header = static_cast<ACE_HEADER *>(raw);
            if ((header->AceFlags & INHERIT_ONLY_ACE) || header->AceType == ACCESS_DENIED_ACE_TYPE)
                continue;
            if (header->AceType != ACCESS_ALLOWED_ACE_TYPE)
                throw winrt::hresult_access_denied();
            auto allowed = static_cast<ACCESS_ALLOWED_ACE *>(raw);
            auto mask = allowed->Mask;
            GENERIC_MAPPING mapping{FILE_GENERIC_READ, FILE_GENERIC_WRITE, FILE_GENERIC_EXECUTE, FILE_ALL_ACCESS};
            ::MapGenericMask(&mask, &mapping);
            if ((mask & (FILE_WRITE_DATA | FILE_APPEND_DATA | FILE_WRITE_EA | FILE_WRITE_ATTRIBUTES | DELETE |
                         WRITE_DAC | WRITE_OWNER)) &&
                !Trusted(&allowed->SidStart, systemOnly))
                throw winrt::hresult_access_denied(L"A query file permits modification outside its trusted owner.");
        }
        return Trusted(owner, true);
    }
};
inline std::string Read(HANDLE file)
{
    LARGE_INTEGER size{}, zero{};
    winrt::check_bool(::GetFileSizeEx(file, &size));
    if (size.QuadPart < 0 || size.QuadPart > 16 * 1024 * 1024)
        throw winrt::hresult_invalid_argument();
    winrt::check_bool(::SetFilePointerEx(file, zero, nullptr, FILE_BEGIN));
    std::string text;
    char bytes[4096];
    for (;;)
    {
        DWORD count = 0;
        winrt::check_bool(::ReadFile(file, bytes, sizeof(bytes), &count, nullptr));
        if (!count)
            break;
        if (text.size() + count > 16 * 1024 * 1024)
            throw winrt::hresult_invalid_argument();
        text.append(bytes, count);
    }
    return text;
}
inline void Write(HANDLE file, nlohmann::json const &value)
{
    auto text = value.dump(2) + "\n";
    if (text.size() > 1024 * 1024)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW));
    LARGE_INTEGER zero{};
    winrt::check_bool(::SetFilePointerEx(file, zero, nullptr, FILE_BEGIN));
    winrt::check_bool(::SetEndOfFile(file));
    std::size_t offset = 0;
    while (offset < text.size())
    {
        DWORD written = 0;
        winrt::check_bool(
            ::WriteFile(file, text.data() + offset, static_cast<DWORD>(text.size() - offset), &written, nullptr));
        if (!written)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT));
        offset += written;
    }
    winrt::check_bool(::FlushFileBuffers(file));
}
inline nlohmann::json Query(Paths &paths, std::wstring const &configurationPath, std::string const &resource,
                            HANDLE configurationFile, bool protectedConfiguration)
{
    auto text = Read(configurationFile);
    auto configuration = DeserializeConfiguration(text);
    auto pid = QueryRuntimeControlProcessId(configurationPath, 3000);
    winrt::handle process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid));
    winrt::check_pointer(process.get());
    winrt::handle token;
    winrt::check_bool(::OpenProcessToken(process.get(), TOKEN_QUERY, token.put()));
    auto ownerSid = TokenSid(token.get());
    bool system = ::IsWellKnownSid(ownerSid.data(), WinLocalSystemSid) != FALSE;
    if (!::EqualSid(ownerSid.data(), paths.CurrentSid()) && !(system && protectedConfiguration))
        throw winrt::hresult_access_denied(L"The selected runtime belongs to a different caller.");
    if (system)
    {
        paths.ValidateFile(configurationFile, true);
        std::wstring image(32768, L'\0');
        DWORD count = static_cast<DWORD>(image.size());
        winrt::check_bool(::QueryFullProcessImageNameW(process.get(), 0, image.data(), &count));
        image.resize(count);
        paths.PinParents(image);
        winrt::handle executable(::CreateFileW(image.c_str(), READ_CONTROL | FILE_READ_ATTRIBUTES, FILE_SHARE_READ,
                                               nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (executable.get() == INVALID_HANDLE_VALUE)
            winrt::throw_last_error();
        paths.ValidateFile(executable.get(), true);
    }
    RuntimeControlOwner owner{pid, RuntimeControlDetail::CreationTime(process.get())};
    auto status =
        RequestRuntimeControlFromOwner(configurationPath, {{"Version", 1}, {"Command", "Status"}}, owner, 3000);
    RequireRuntimeHcsIdentity(configuration,status);
    if (status.value("State", std::string()) != "Running" || status.at("Name") != configuration.Name)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY), L"The exact selected runtime must be running.");
    auto instance = RuntimeInstanceFromStatus(status);
    auto compute = winrt::make_self<ComputeSystem>(
        winrt::to_hstring(configuration.HcsIdentity.KernelName(configuration.Name)), configuration.HcsIdentity.NamespaceId);
    auto runtime = [&]() {
        auto properties = nlohmann::json::parse(winrt::to_string(compute->GetProperties()));
        if (properties.value("State", std::string()) != "Running" || properties.value("Stopped", false))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_READY),
                                       L"The selected HCS runtime is not running.");
        return CanonicalNativeCheckpointId(properties.at("RuntimeId").get<std::string>());
    };
    auto epoch = runtime();
    if (epoch != CanonicalNativeCheckpointId(instance.at("RuntimeId").get<std::string>()))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    nlohmann::json data;
    if (resource == "lifecycle")
        data = QueryGuestLinuxLifecycle(winrt::guid(epoch));
    else
    {
        auto result = nlohmann::json::parse(
            QueryGuestTools(winrt::guid(epoch), resource == "system" ? "GuestInformation" : "Heartbeat"));
        if (!result.value("Success", false))
            throw winrt::hresult_error(E_FAIL);
        data = result.at("Data");
    }
    if (runtime() != epoch || Read(configurationFile) != text ||
        ::WaitForSingleObject(process.get(), 0) != WAIT_TIMEOUT)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
                                   L"The configuration or runtime changed during the guest query.");
    auto after = RequestRuntimeControlFromOwner(
        configurationPath, {{"Version", 1}, {"Command", "Status"}, {"ExpectedInstance", instance}}, owner, 3000);
    RuntimeControlDetail::RequireInstance(instance, RuntimeInstanceFromStatus(after));
    RequireRuntimeHcsIdentity(configuration,after);
    if (after.value("State", std::string()) != "Running" || after.at("Name") != configuration.Name)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    return {{"Version", 1},
            {"Success", true},
            {"Resource", resource},
            {"RuntimeId", epoch},
            {"RuntimeEpochVerified", true},
            {"ReadOnlyGuestQuery", true},
            {"Data", data}};
}
} // namespace HeadlessGuestQuery
inline int RunHeadlessGuestQuery(std::wstring const &configuration, std::string const &resource,
                                 std::wstring const &output) noexcept
{
    using Json = nlohmann::json;
    winrt::handle report;
    bool reportValidated = false;
    struct Apartment
    {
        bool Initialized = false;
        ~Apartment()
        {
            if (Initialized)
                winrt::uninit_apartment();
        }
    } apartment;
    Json result;
    int code = 0;
    try
    {
        HeadlessGuestQuery::Paths paths;
        auto sourcePath = HeadlessGuestQuery::Absolute(configuration),
             outputPath = HeadlessGuestQuery::Absolute(output);
        if (::_wcsicmp(sourcePath.c_str(), outputPath.c_str()) == 0 ||
            ::_wcsicmp(std::filesystem::path(outputPath).extension().c_str(), L".json"))
            throw winrt::hresult_invalid_argument(L"Choose a separate .json query report.");
        paths.PinParents(outputPath);
        report.attach(::CreateFileW(outputPath.c_str(), GENERIC_WRITE | READ_CONTROL | FILE_READ_ATTRIBUTES,
                                    FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (report.get() == INVALID_HANDLE_VALUE)
            winrt::throw_last_error();
        paths.ValidateFile(report.get());
        reportValidated = true;
        if (resource != "lifecycle" && resource != "system" && resource != "heartbeat")
            throw winrt::hresult_invalid_argument(L"Guest query resource must be lifecycle, system or heartbeat.");
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        apartment.Initialized = true;
        paths.PinParents(sourcePath);
        winrt::handle source(::CreateFileW(sourcePath.c_str(), GENERIC_READ | READ_CONTROL, FILE_SHARE_READ, nullptr,
                                           OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (source.get() == INVALID_HANDLE_VALUE)
            winrt::throw_last_error();
        bool protectedSource = paths.ValidateFile(source.get());
        result = HeadlessGuestQuery::Query(paths, sourcePath, resource, source.get(), protectedSource);
    }
    catch (winrt::hresult_error const &error)
    {
        code = static_cast<int>(error.code());
        result = {{"Version", 1},
                  {"Success", false},
                  {"Resource", resource},
                  {"HResult", static_cast<std::uint32_t>(error.code())},
                  {"Error", winrt::to_string(error.message())}};
    }
    catch (std::exception const &error)
    {
        code = static_cast<int>(E_FAIL);
        result = {{"Version", 1},
                  {"Success", false},
                  {"Resource", resource},
                  {"HResult", static_cast<std::uint32_t>(E_FAIL)},
                  {"Error", error.what()}};
    }
    catch (...)
    {
        code = static_cast<int>(E_FAIL);
        result = {{"Version", 1}, {"Success", false}, {"HResult", static_cast<std::uint32_t>(E_FAIL)}};
    }
    try
    {
        if (reportValidated && report && report.get() != INVALID_HANDLE_VALUE)
            HeadlessGuestQuery::Write(report.get(), result);
        else
            std::fprintf(stderr, "%s\n", result.dump().c_str());
    }
    catch (...)
    {
        std::fprintf(stderr, "%s\n",
                     Json{{"Version", 1}, {"Success", false}, {"Error", "The guest query report could not be written"}}
                         .dump()
                         .c_str());
        return static_cast<int>(E_FAIL);
    }
    return code;
}
} // namespace NanaBox
