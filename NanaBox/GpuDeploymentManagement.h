// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "GpuDriverPackageExporter.h"
#include "HostCompute.h"
#include "HostComputeCpuGroups.h"
#include <functional>

namespace NanaBox::GpuDeployment
{
inline std::string InventoryFingerprint(nlohmann::json const &inventory)
{
    auto text = inventory.dump();
    if (text.size() > 8 * 1024 * 1024)
        throw winrt::hresult_invalid_argument();
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    winrt::check_hresult(
        HRESULT_FROM_NT(::BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0)));
    struct Close
    {
        BCRYPT_ALG_HANDLE Value;
        ~Close()
        {
            ::BCryptCloseAlgorithmProvider(Value, 0);
        }
    } close{algorithm};
    UCHAR digest[32]{};
    winrt::check_hresult(HRESULT_FROM_NT(::BCryptHash(algorithm, nullptr, 0, reinterpret_cast<PUCHAR>(text.data()),
                                                      static_cast<ULONG>(text.size()), digest, sizeof(digest))));
    std::string result;
    for (auto byte : digest)
    {
        result += "0123456789abcdef"[byte >> 4];
        result += "0123456789abcdef"[byte & 15];
    }
    return result;
}
inline std::string NewPackageId()
{
    GUID id{};
    winrt::check_hresult(::CoCreateGuid(&id));
    wchar_t text[40]{};
    ::StringFromGUID2(id, text, 40);
    std::string result;
    for (auto ch : winrt::to_string(text))
        if (ch != '{' && ch != '}' && ch != '-')
            result += ch;
    return Fold(result);
}
inline nlohmann::json ExecuteGpuDeployment(nlohmann::json const &request)
{
    using Json = nlohmann::json;
    if (!request.is_object() || request.dump().size() > 65536)
        throw winrt::hresult_invalid_argument();
    auto action = request.at("Action").get<std::string>();
    HostCpuGroups::RequireAdministrator();
    if (action == "GpuDriverPackageAdapters")
    {
        if (request.size() != 1)
            throw winrt::hresult_invalid_argument();
        Json adapters = Json::array();
        for (auto const &adapter : EnumeratePartitionableGpus())
            adapters.push_back({{"Name", winrt::to_string(adapter.Name)},
                                {"DeviceInterface", winrt::to_string(adapter.DeviceInterface)}});
        return {{"Version", 1}, {"Success", true}, {"ReadOnly", true}, {"Adapters", adapters}};
    }
    bool exporting = action == "GpuDriverPackageExport";
    if (!exporting && action != "GpuDriverPackageInspect")
        throw winrt::hresult_invalid_argument();
    for (auto const &[key, item] : request.items())
        if (key != "Action" && key != "Selection" && key != "TargetOs" && !(exporting && key == "ExpectedInventory"))
            throw winrt::hresult_invalid_argument();
    auto selection = request.at("Selection");
    if (!selection.is_object() || selection.size() != 2 || !selection.at("All").is_boolean() ||
        !selection.at("Devices").is_array())
        throw winrt::hresult_invalid_argument();
    bool all = selection.at("All").get<bool>();
    auto selected = selection.at("Devices").get<std::vector<std::string>>();
    if (selected.size() > 64 || (all && !selected.empty()) || (!all && selected.empty()))
        throw winrt::hresult_invalid_argument();
    std::set<std::wstring> available, unique;
    for (auto const &gpu : EnumeratePartitionableGpus())
        available.emplace(Wddm::Fold(std::wstring_view(gpu.DeviceInterface)));
    for (auto const &device : selected)
    {
        if (device.empty() || device.size() > 4096 || device.find('\0') != device.npos)
            throw winrt::hresult_invalid_argument();
        auto key = Wddm::Fold(std::wstring_view(winrt::to_hstring(device)));
        if (!available.count(key) || !unique.emplace(key).second)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
                                       L"A selected host GPU is no longer present; refresh the adapter list.");
    }
    auto inventory = Json::parse(winrt::to_string(EnumerateGpuDriverMappings(selected, all)));
    auto fingerprint = InventoryFingerprint(inventory);
    wchar_t windows[32768]{};
    auto length = ::GetWindowsDirectoryW(windows, ARRAYSIZE(windows));
    if (!length || length >= ARRAYSIZE(windows))
        winrt::throw_last_error();
    SYSTEM_INFO system{};
    ::GetNativeSystemInfo(&system);
    std::string architecture;
    if (system.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64)
        architecture = "amd64";
    else if (system.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_ARM64)
        architecture = "arm64";
    else
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED));
    auto plan = PlanDriverExport(inventory, request.at("TargetOs").get<std::string>(), architecture,
                                 std::filesystem::path(windows), NewPackageId());
    if (!exporting)
    {
        Json drivers = Json::array();
        for (auto const &driver : plan.Package.Drivers)
            drivers.push_back(driver);
        return {{"Version", 1},
                {"Success", true},
                {"ReadOnly", true},
                {"Fingerprint", fingerprint},
                {"TargetOs", plan.Package.Target},
                {"Architecture", architecture},
                {"Drivers", drivers},
                {"SourceRootCount", plan.Roots.size()},
                {"CopyRuleCount", inventory.at("Files").size()},
                {"Observations", plan.Observations},
                {"FileHashesComputed", false},
                {"GuestCompatibilityVerified", false}};
    }
    auto expected = request.at("ExpectedInventory").get<std::string>();
    if (expected != fingerprint)
        throw winrt::hresult_error(
            HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"Installed GPU drivers changed since inspection; review the new inventory before exporting.");
    PWSTR raw = nullptr;
    winrt::check_hresult(::SHGetKnownFolderPath(FOLDERID_ProgramData, KF_FLAG_DEFAULT, nullptr, &raw));
    struct Free
    {
        PWSTR Value;
        ~Free()
        {
            ::CoTaskMemFree(Value);
        }
    } free{raw};
    auto root = std::filesystem::path(raw) / L"NanaBox.GpuPackages";
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
        L"O:BAG:SYD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", SDDL_REVISION_1, &descriptor, nullptr));
    struct Local
    {
        PSECURITY_DESCRIPTOR Value;
        ~Local()
        {
            ::LocalFree(Value);
        }
    } local{descriptor};
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), descriptor, FALSE};
    auto parents = CheckpointArtifacts::PinAncestors(root);
    if (!::CreateDirectoryW(root.c_str(), &attributes) && ::GetLastError() != ERROR_ALREADY_EXISTS)
        winrt::throw_last_error();
    auto owned = RuntimeStorage::RequireProtectedStorage(root);
    auto output = root / winrt::to_hstring(plan.Package.Id).c_str();
    return DriverPackageExporter(std::move(plan), output,
                                 [selected, all, expected]() {
                                     if (InventoryFingerprint(Json::parse(
                                             winrt::to_string(EnumerateGpuDriverMappings(selected, all)))) != expected)
                                         throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
                                                                    L"GPU driver inventory changed during export; the "
                                                                    L"incomplete directory has no complete manifest.");
                                 })
        .Export();
}
} // namespace NanaBox::GpuDeployment
