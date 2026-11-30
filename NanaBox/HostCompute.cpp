/*
 * PROJECT:    NanaBox
 * FILE:       HostCompute.cpp
 * PURPOSE:    Implementation for the Host Compute API C++/WinRT wrapper
 *
 * LICENSE:    The MIT License
 *
 * MAINTAINER: MouriNaruto (Kenji.Mouri@outlook.com)
 */

#include "HostCompute.h"

#pragma comment(lib, "computecore.lib")
#pragma comment(lib, "computenetwork.lib")
#pragma comment(lib, "advapi32.lib")

#include <Mile.Json.h>
#include "NetworkPortSettings.h"
#include "CheckpointArtifactRegistry.h"
#include "CheckpointVmmsExposure.h"
#include "HostComputeCpuGroupManagement.h"
#include "HcnDiagnosticManagement.h"
#include "Utils.h"
#include "../GuestTool/WddmMapping.h"
#include "GpuDeploymentManagement.h"
#include "HcsNamespaceManagement.h"
#include "HcsLayerManagement.h"
#include <functional>
#include <wbemidl.h>
#include <oleauto.h>
#include <map>
#include <sstream>
#include <iomanip>
#pragma comment(lib, "wbemuuid.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "oleaut32.lib")
#include <SetupAPI.h>
#include <wincrypt.h>
#include <cwchar>
#include <string>
#pragma comment(lib, "crypt32.lib")
#include <memory>
#include <type_traits>
#include <string_view>
#include <set>
#include <vector>
#pragma comment(lib, "setupapi.lib")

namespace winrt
{
    struct hlocal_string_traits
    {
        using type = PWSTR;

        static void close(type value) noexcept
        {
            ::LocalFree(value);
        }

        static constexpr type invalid() noexcept
        {
            return nullptr;
        }
    };

    using hlocal_string = handle_type<hlocal_string_traits>;

    struct cotaskmem_string_traits
    {
        using type = PWSTR;

        static void close(type value) noexcept
        {
            ::CoTaskMemFree(value);
        }

        static constexpr type invalid() noexcept
        {
            return nullptr;
        }
    };

    using cotaskmem_string = handle_type<cotaskmem_string_traits>;
}

namespace
{
    winrt::hstring WaitForOperationResult(
        NanaBox::HcsOperation const& Operation)
    {
        winrt::hstring Result;

        winrt::hlocal_string RawResult;
        HRESULT hr = ::HcsWaitForOperationResult(
            Operation.get(),
            INFINITE,
            RawResult.put());
        if (RawResult)
        {
            Result = winrt::hstring(RawResult.get());
        }
        if (FAILED(hr))
        {
            winrt::hresult_error Exception;
            try
            {
                nlohmann::json ResultError = nlohmann::json::parse(
                    winrt::to_string(Result));
                Exception = winrt::hresult_error(
                    ResultError["Error"].get<std::int32_t>(),
                    winrt::to_hstring(
                        ResultError["ErrorMessage"].get<std::string>()));
            }
            catch (...)
            {
                Exception = winrt::hresult_error(hr, Result);
            }
            throw Exception;
        }

        return Result;
    }

    void CheckHcnCall(
        HRESULT RawErrorCode,
        winrt::cotaskmem_string const& RawErrorRecord)
    {
        winrt::hstring ErrorRecord;
        if (RawErrorRecord)
        {
            ErrorRecord = winrt::hstring(RawErrorRecord.get());
        }
        if (FAILED(RawErrorCode))
        {
            winrt::hresult_error Exception;
            try
            {
                nlohmann::json ResultError = nlohmann::json::parse(
                    winrt::to_string(ErrorRecord));
                Exception = winrt::hresult_error(
                    ResultError["ErrorCode"].get<std::int32_t>(),
                    winrt::to_hstring(
                        ResultError["Error"].get<std::string>()));
            }
            catch (...)
            {
                Exception = winrt::hresult_error(RawErrorCode, ErrorRecord);
            }
            throw Exception;
        }
    }
}

NanaBox::ComputeSystem::ComputeSystem(
    winrt::hstring const& Id,
    winrt::hstring const& Configuration)
    : ComputeSystem(Id, Configuration, std::string())
{
}

NanaBox::ComputeSystem::ComputeSystem(winrt::hstring const& Id,
    winrt::hstring const& Configuration, std::string const& NamespaceId)
{
    this->m_Operation.attach(::HcsCreateOperation(
        nullptr,
        nullptr));
    winrt::check_pointer(
        this->m_Operation.get());

    winrt::check_hresult(HcsNamespaceApi::Instance().Create(
        NamespaceId, winrt::to_string(Id),
        Configuration.c_str(),
        this->m_Operation.get(),
        this->m_ComputeSystem.put()));

    ::WaitForOperationResult(
        this->m_Operation);

    winrt::check_hresult(::HcsSetComputeSystemCallback(
        this->m_ComputeSystem.get(),
        HcsEventOptionNone,
        this,
        NanaBox::ComputeSystem::ComputeSystemCallback));
}

NanaBox::ComputeSystem::ComputeSystem(
    winrt::hstring const& Id)
    : ComputeSystem(Id, std::string())
{
}

NanaBox::ComputeSystem::ComputeSystem(winrt::hstring const& Id, std::string const& NamespaceId)
{
    this->m_Operation.attach(::HcsCreateOperation(
        nullptr,
        nullptr));
    winrt::check_pointer(
        this->m_Operation.get());

    winrt::check_hresult(HcsNamespaceApi::Instance().Open(
        NamespaceId, winrt::to_string(Id),
        this->m_ComputeSystem.put()));

    winrt::check_hresult(::HcsSetComputeSystemCallback(
        this->m_ComputeSystem.get(),
        HcsEventOptionNone,
        this,
        NanaBox::ComputeSystem::ComputeSystemCallback));
}

void NanaBox::ComputeSystem::Start()
{
    winrt::check_hresult(::HcsStartComputeSystem(
        this->m_ComputeSystem.get(),
        this->m_Operation.get(),
        nullptr));

    ::WaitForOperationResult(
        this->m_Operation);
}

void NanaBox::ComputeSystem::Shutdown()
{
    winrt::check_hresult(::HcsShutDownComputeSystem(
        this->m_ComputeSystem.get(),
        this->m_Operation.get(),
        nullptr));

    ::WaitForOperationResult(
        this->m_Operation);
}

void NanaBox::ComputeSystem::Terminate()
{
    winrt::check_hresult(::HcsTerminateComputeSystem(
        this->m_ComputeSystem.get(),
        this->m_Operation.get(),
        nullptr));

    ::WaitForOperationResult(
        this->m_Operation);
}

void NanaBox::ComputeSystem::Pause(
    winrt::hstring const& Options)
{
    winrt::check_hresult(::HcsPauseComputeSystem(
        this->m_ComputeSystem.get(),
        this->m_Operation.get(),
        Options.empty() ? nullptr : Options.c_str()));

    ::WaitForOperationResult(
        this->m_Operation);
}

void NanaBox::ComputeSystem::Resume()
{
    winrt::check_hresult(::HcsResumeComputeSystem(
        this->m_ComputeSystem.get(),
        this->m_Operation.get(),
        nullptr));

    ::WaitForOperationResult(
        this->m_Operation);
}

void NanaBox::ComputeSystem::Save(
    winrt::hstring const& Options)
{
    winrt::check_hresult(::HcsSaveComputeSystem(
        this->m_ComputeSystem.get(),
        this->m_Operation.get(),
        Options.empty() ? nullptr : Options.c_str()));

    ::WaitForOperationResult(
        this->m_Operation);
}

winrt::hstring NanaBox::ComputeSystem::GetProperties(
    winrt::hstring const& PropertyQuery)
{
    winrt::check_hresult(::HcsGetComputeSystemProperties(
        this->m_ComputeSystem.get(),
        this->m_Operation.get(),
        PropertyQuery.empty() ? nullptr : PropertyQuery.c_str()));

    return ::WaitForOperationResult(
        this->m_Operation);
}

void NanaBox::ComputeSystem::Modify(
    winrt::hstring const& Configuration)
{
    winrt::check_hresult(::HcsModifyComputeSystem(
        this->m_ComputeSystem.get(),
        this->m_Operation.get(),
        Configuration.c_str(),
        nullptr));

    ::WaitForOperationResult(
        this->m_Operation);
}

void CALLBACK NanaBox::ComputeSystem::ComputeSystemCallback(
    HCS_EVENT* Event,
    void* Context)
{
    NanaBox::ComputeSystem* Object =
        reinterpret_cast<NanaBox::ComputeSystem*>(Context);

    switch (Event->Type)
    {
    case HcsEventSystemExited:
        Object->SystemExited(winrt::hstring(Event->EventData));
        break;
    case HcsEventSystemCrashInitiated:
        break;
    case HcsEventSystemCrashReport:
        break;
    case HcsEventSystemRdpEnhancedModeStateChanged:
        Object->SystemRdpEnhancedModeStateChanged();
        break;
    case HcsEventSystemGuestConnectionClosed:
        break;
    case HcsEventServiceDisconnect:
        break;
    default:
        break;
    }
}

winrt::hstring NanaBox::HcsGetServiceProperties(
    winrt::hstring const& PropertyQuery)
{
    winrt::hstring Result;

    winrt::hlocal_string RawResult;
    HRESULT hr = ::HcsGetServiceProperties(
        PropertyQuery.empty() ? nullptr : PropertyQuery.c_str(),
        RawResult.put());
    if (RawResult)
    {
        Result = winrt::hstring(RawResult.get());
    }
    if (FAILED(hr))
    {
        winrt::hresult_error Exception;
        try
        {
            nlohmann::json ResultError = nlohmann::json::parse(
                winrt::to_string(Result));
            Exception = winrt::hresult_error(
                ResultError["Error"].get<std::int32_t>(),
                winrt::to_hstring(
                    ResultError["ErrorMessage"].get<std::string>()));
        }
        catch (...)
        {
            Exception = winrt::hresult_error(hr, Result);
        }
        throw Exception;
    }

    return Result;
}

NanaBox::HcnNetwork NanaBox::HcnCreateNetwork(
    winrt::guid const& NetworkId,
    winrt::hstring const& Settings)
{
    NanaBox::HcnNetwork Result;
    winrt::cotaskmem_string RawErrorRecord;
    ::CheckHcnCall(
        ::HcnCreateNetwork(
            NetworkId,
            Settings.c_str(),
            Result.put(),
            RawErrorRecord.put()),
        RawErrorRecord);
    return Result;
}

NanaBox::HcnNetwork NanaBox::HcnOpenNetwork(
    winrt::guid const& NetworkId)
{
    NanaBox::HcnNetwork Result;

    winrt::cotaskmem_string RawErrorRecord;
    ::CheckHcnCall(
        ::HcnOpenNetwork(
            NetworkId,
            Result.put(),
            RawErrorRecord.put()),
        RawErrorRecord);

    return Result;
}

NanaBox::HcnEndpoint NanaBox::HcnCreateEndpoint(
    NanaBox::HcnNetwork const& NetworkHandle,
    winrt::guid const& EndpointId,
    winrt::hstring const& Settings)
{
    NanaBox::HcnEndpoint Result;

    winrt::cotaskmem_string RawErrorRecord;
    ::CheckHcnCall(
        ::HcnCreateEndpoint(
            NetworkHandle.get(),
            EndpointId,
            Settings.c_str(),
            Result.put(),
            RawErrorRecord.put()),
        RawErrorRecord);

    return Result;
}

void NanaBox::HcnDeleteEndpoint(
    winrt::guid const& EndpointId)
{
    winrt::cotaskmem_string RawErrorRecord;
    ::CheckHcnCall(
        ::HcnDeleteEndpoint(
            EndpointId,
            RawErrorRecord.put()),
        RawErrorRecord);
}

bool NanaBox::IsEndpointOwnedBy(winrt::hstring const& Properties, std::string const& Owner)
{
    auto Data = nlohmann::json::parse(winrt::to_string(Properties));
    auto Field = Data.find("Owner");
    return !Owner.empty() && Field != Data.end() && Field->is_string() &&
        Field->get<std::string>() == Owner;
}

NanaBox::HcnEndpoint NanaBox::HcnOpenOwnedEndpoint(
    winrt::guid const& EndpointId, std::string const& Owner)
{
    HcnEndpoint Endpoint;
    winrt::cotaskmem_string Error;
    HRESULT Status = ::HcnOpenEndpoint(EndpointId, Endpoint.put(), Error.put());
    if (Status == HCN_E_ENDPOINT_NOT_FOUND) return {};
    ::CheckHcnCall(Status, Error);
    if (!NanaBox::IsEndpointOwnedBy(NanaBox::HcnQueryEndpointProperties(Endpoint), Owner))
        throw winrt::hresult_error(E_ACCESSDENIED, L"The network endpoint belongs to another owner.");
    return Endpoint;
}

void NanaBox::HcnDeleteOwnedEndpoint(winrt::guid const& EndpointId, std::string const& Owner)
{
    auto Endpoint = NanaBox::HcnOpenOwnedEndpoint(EndpointId, Owner);
    if (!Endpoint) return;
    Endpoint.close();
    try { NanaBox::HcnDeleteEndpoint(EndpointId); }
    catch (winrt::hresult_error const& Error)
    {
        if (Error.code() != HCN_E_ENDPOINT_NOT_FOUND) throw;
    }
}

winrt::hstring NanaBox::HcnQueryEndpointProperties(
    NanaBox::HcnEndpoint const& EndpointHandle,
    winrt::hstring const& Query)
{
    winrt::hstring Result;

    winrt::cotaskmem_string RawResult;
    winrt::cotaskmem_string RawErrorRecord;
    ::CheckHcnCall(
        ::HcnQueryEndpointProperties(
            EndpointHandle.get(),
            Query.empty() ? nullptr : Query.c_str(),
            RawResult.put(),
            RawErrorRecord.put()),
        RawErrorRecord);
    if (RawResult)
    {
        Result = winrt::hstring(RawResult.get());
    }

    return Result;
}


namespace
{
    constexpr wchar_t ManagedNetworkPrefix[] = L"NanaBox.Managed.";
    constexpr GUID GpuInterfaceClass =
        {0x064092b3, 0x625e, 0x43bf, {0x9e, 0xb5, 0xdc, 0x84, 0x58, 0x97, 0xdd, 0x59}};

    struct DeviceInfoSet
    {
        HDEVINFO Value;
        ~DeviceInfoSet()
        {
            if (Value != INVALID_HANDLE_VALUE)
                ::SetupDiDestroyDeviceInfoList(Value);
        }
    };

    winrt::hstring DeviceName(HDEVINFO Set, SP_DEVINFO_DATA& Device)
    {
        for (DWORD Property : {SPDRP_FRIENDLYNAME, SPDRP_DEVICEDESC})
        {
            DWORD Bytes = 0;
            ::SetupDiGetDeviceRegistryPropertyW(Set, &Device, Property, nullptr, nullptr, 0, &Bytes);
            if (!Bytes) continue;
            std::vector<wchar_t> Buffer(Bytes / sizeof(wchar_t) + 1);
            if (::SetupDiGetDeviceRegistryPropertyW(Set, &Device, Property, nullptr,
                reinterpret_cast<PBYTE>(Buffer.data()), Bytes, nullptr))
                return winrt::hstring(Buffer.data());
        }
        return winrt::hstring(L"GPU");
    }

    nlohmann::json ReadHcnIds(bool Networks)
    {
        winrt::cotaskmem_string Result, Error;
        HRESULT Status = Networks
            ? ::HcnEnumerateNetworks(nullptr, Result.put(), Error.put())
            : ::HcnEnumerateEndpoints(nullptr, Result.put(), Error.put());
        ::CheckHcnCall(Status, Error);
        if (!Result) throw winrt::hresult_error(E_UNEXPECTED);
        auto Ids = nlohmann::json::parse(winrt::to_string(winrt::hstring(Result.get())));
        if (!Ids.is_array()) throw winrt::hresult_error(E_UNEXPECTED);
        return Ids;
    }
}

namespace
{
void VisitPartitionableGpus(std::function<void(HDEVINFO, SP_DEVINFO_DATA&, std::wstring const&)> const& Visit)
{
    DeviceInfoSet Set{::SetupDiGetClassDevsW(&GpuInterfaceClass, nullptr, nullptr,
        DIGCF_PRESENT | DIGCF_DEVICEINTERFACE)};
    winrt::check_bool(Set.Value != INVALID_HANDLE_VALUE);
    for (DWORD Index = 0;; ++Index)
    {
        SP_DEVICE_INTERFACE_DATA Interface{};
        Interface.cbSize = sizeof(Interface);
        if (!::SetupDiEnumDeviceInterfaces(Set.Value, nullptr, &GpuInterfaceClass, Index, &Interface))
        {
            if (::GetLastError() == ERROR_NO_MORE_ITEMS) break;
            winrt::throw_last_error();
        }
        DWORD Bytes = 0;
        ::SetupDiGetDeviceInterfaceDetailW(Set.Value, &Interface, nullptr, 0, &Bytes, nullptr);
        if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || Bytes < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W))
            winrt::throw_last_error();
        auto Buffer = std::make_unique<BYTE[]>(Bytes);
        auto Detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(Buffer.get());
        Detail->cbSize = sizeof(*Detail);
        SP_DEVINFO_DATA Device{};
        Device.cbSize = sizeof(Device);
        winrt::check_bool(::SetupDiGetDeviceInterfaceDetailW(Set.Value, &Interface,
            Detail, Bytes, nullptr, &Device));
        std::wstring Path(Detail->DevicePath);
        constexpr wchar_t Suffix[] = L"\\GPUPARAV";
        constexpr size_t SuffixLength = _countof(Suffix) - 1;
        if (Path.size() < SuffixLength ||
            ::_wcsicmp(Path.c_str() + Path.size() - SuffixLength, Suffix) != 0)
            continue;
        Visit(Set.Value, Device, Path);
    }
}
}

std::vector<NanaBox::HostGpuInfo> NanaBox::EnumeratePartitionableGpus()
{
    std::vector<HostGpuInfo> Result;
    VisitPartitionableGpus([&](HDEVINFO Set, SP_DEVINFO_DATA& Device, std::wstring const& Path)
    {
        Result.push_back({DeviceName(Set, Device), winrt::hstring(Path)});
    });
    return Result;
}


namespace
{
    struct DriverRegistryKey
    {
        HKEY Value = nullptr;
        ~DriverRegistryKey() { if (Value && Value != INVALID_HANDLE_VALUE) ::RegCloseKey(Value); }
        DriverRegistryKey() = default;
        DriverRegistryKey(DriverRegistryKey const&) = delete;
        DriverRegistryKey& operator=(DriverRegistryKey const&) = delete;
    };

    std::wstring RegistryText(HKEY Key, wchar_t const* Name, DWORD Flags = RRF_RT_REG_SZ)
    {
        DWORD Bytes = 0;
        if (::RegGetValueW(Key, nullptr, Name, Flags, nullptr, nullptr, &Bytes) != ERROR_SUCCESS ||
            Bytes < sizeof(wchar_t) || Bytes > 65536) return {};
        std::vector<wchar_t> Data(Bytes / sizeof(wchar_t) + 1);
        if (::RegGetValueW(Key, nullptr, Name, Flags, nullptr, Data.data(), &Bytes) != ERROR_SUCCESS)
            return {};
        return Data.data();
    }

    std::wstring AdapterService(HDEVINFO Set, SP_DEVINFO_DATA& Device)
    {
        wchar_t Data[512]{};
        if (!::SetupDiGetDeviceRegistryPropertyW(Set, &Device, SPDRP_SERVICE, nullptr,
            reinterpret_cast<PBYTE>(Data), sizeof(Data), nullptr)) return {};
        Data[ARRAYSIZE(Data)-1] = 0;
        return Data;
    }

    std::wstring ServiceDriverImage(std::wstring const& Service)
    {
        if (!NanaBox::Wddm::SafeComponent(Service)) return {};
        DriverRegistryKey Key;
        auto Path = std::wstring(L"SYSTEM\\CurrentControlSet\\Services\\") + Service;
        if (::RegOpenKeyExW(HKEY_LOCAL_MACHINE, Path.c_str(), 0, KEY_READ, &Key.Value) != ERROR_SUCCESS)
            return {};
        auto Image = RegistryText(Key.Value, L"ImagePath", RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ);
        wchar_t Windows[MAX_PATH]{};
        auto Length = ::GetWindowsDirectoryW(Windows, ARRAYSIZE(Windows));
        if (!Length || Length >= ARRAYSIZE(Windows)) return {};
        return NanaBox::Wddm::NormalizeServiceImage(Image, Windows);
    }

    std::wstring DriverPackage(HKEY Key)
    {
        auto Inf = RegistryText(Key, L"InfPath");
        if (Inf.empty()) return {};
        wchar_t Store[MAX_PATH]{}, System[MAX_PATH]{};
        if (!::SetupGetInfDriverStoreLocationW(Inf.c_str(), nullptr, nullptr, Store, ARRAYSIZE(Store), nullptr))
            return {};
        auto Length = ::GetSystemDirectoryW(System, ARRAYSIZE(System));
        if (!Length || Length >= ARRAYSIZE(System)) return {};
        std::wstring Root = std::wstring(System) + L"\\DriverStore\\FileRepository\\";
        std::wstring Full(Store);
        auto Slash = Full.find_last_of(L'\\');
        if (Slash == std::wstring::npos || Slash <= Root.size() ||
            ::_wcsnicmp(Full.c_str(), Root.c_str(), Root.size()) != 0) return {};
        auto Package = Full.substr(Root.size(), Slash - Root.size());
        return NanaBox::Wddm::SafeComponent(Package) ? Package : std::wstring();
    }


    struct WmiString
    {
        BSTR Value;
        explicit WmiString(wchar_t const* ValueText) : Value(::SysAllocString(ValueText))
        { if (!Value) throw std::bad_alloc(); }
        ~WmiString() { ::SysFreeString(Value); }
        WmiString(WmiString const&) = delete;
        WmiString& operator=(WmiString const&) = delete;
    };

    struct WmiApartment
    {
        HRESULT Status = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ~WmiApartment() { if (SUCCEEDED(Status)) ::CoUninitialize(); }
        WmiApartment() { if (FAILED(Status) && Status != RPC_E_CHANGED_MODE) winrt::throw_hresult(Status); }
        WmiApartment(WmiApartment const&) = delete;
        WmiApartment& operator=(WmiApartment const&) = delete;
    };

    std::wstring DriverDeviceId(HDEVINFO Set, SP_DEVINFO_DATA& Device)
    {
        wchar_t Id[4096]{};
        if (!::SetupDiGetDeviceInstanceIdW(Set, &Device, Id, ARRAYSIZE(Id), nullptr)) return {};
        return Id;
    }

    std::vector<std::wstring> AssociatedDriverFiles(IWbemServices* Services, std::wstring const& Id)
    {
        std::wstring Escaped;
        for (auto Ch : Id)
        {
            if (Ch == L'\\' || Ch == L'"') Escaped += L'\\';
            Escaped += Ch;
        }
        std::wstring Query = L"ASSOCIATORS OF {Win32_PNPSignedDriver.DeviceID=\"" + Escaped +
            L"\"} WHERE AssocClass=Win32_PNPSignedDriverCIMDataFile ResultClass=CIM_DataFile";
        WmiString Language(L"WQL"), QueryText(Query.c_str());
        winrt::com_ptr<IEnumWbemClassObject> Items;
        winrt::check_hresult(Services->ExecQuery(Language.Value, QueryText.Value,
            WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, Items.put()));
        std::vector<std::wstring> Result;
        while (Result.size() < 4096)
        {
            winrt::com_ptr<IWbemClassObject> Item;
            ULONG Count = 0;
            HRESULT Status = Items->Next(2000, 1, Item.put(), &Count);
            if (Status == WBEM_S_TIMEDOUT) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
            winrt::check_hresult(Status);
            if (!Count) break;
            VARIANT Value;
            ::VariantInit(&Value);
            struct ClearVariant { VARIANT& Value; ~ClearVariant() { ::VariantClear(&Value); } } Clear{Value};
            if (SUCCEEDED(Item->Get(L"Name", 0, &Value, nullptr, nullptr)) &&
                Value.vt == VT_BSTR && Value.bstrVal) Result.emplace_back(Value.bstrVal);
        }
        if (Result.size() == 4096) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW));
        return Result;
    }

    winrt::com_ptr<IWbemServices> ConnectDriverWmi()
    {
        winrt::com_ptr<IWbemLocator> Locator;
        winrt::check_hresult(::CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
            __uuidof(IWbemLocator), Locator.put_void()));
        WmiString Namespace(L"ROOT\\CIMV2");
        winrt::com_ptr<IWbemServices> Services;
        winrt::check_hresult(Locator->ConnectServer(Namespace.Value, nullptr, nullptr, nullptr,
            WBEM_FLAG_CONNECT_USE_MAX_WAIT, nullptr, nullptr, Services.put()));
        winrt::check_hresult(::CoSetProxyBlanket(Services.get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE,
            nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE));
        return Services;
    }

    std::string ExtraShareName(std::wstring const& Path, std::set<std::wstring> const& Files)
    {
        std::uint64_t Hash = 14695981039346656037ull;
        auto Add = [&](std::wstring const& Value)
        {
            for (auto Ch : NanaBox::Wddm::Fold(Value))
            {
                Hash ^= static_cast<std::uint16_t>(Ch);
                Hash *= 1099511628211ull;
            }
            Hash ^= 0;
            Hash *= 1099511628211ull;
        };
        Add(Path);
        for (auto const& File : Files) Add(File);
        std::ostringstream Name;
        Name << "NanaBox.GpuExtra." << std::hex << std::setfill('0') << std::setw(16) << Hash;
        return Name.str();
    }

    void AddAssociatedFiles(std::vector<std::wstring> const& Files, std::set<std::wstring>& Packages,
        std::map<std::wstring, std::set<std::wstring>>& Extras, nlohmann::json& Result)
    {
        wchar_t RootBuffer[MAX_PATH]{};
        auto Length = ::GetWindowsDirectoryW(RootBuffer, ARRAYSIZE(RootBuffer));
        if (!Length || Length >= ARRAYSIZE(RootBuffer)) winrt::throw_last_error();
        std::wstring Root = std::wstring(RootBuffer) + L"\\";
        for (auto const& Full : Files)
        {
            if (Full.size() <= Root.size() || ::_wcsnicmp(Full.c_str(), Root.c_str(), Root.size()) != 0)
                continue;
            auto Relative = Full.substr(Root.size());
            if (!NanaBox::Wddm::SafeRelativePath(Relative)) continue;
            auto Lower = NanaBox::Wddm::Fold(Relative);
            std::wstring const Repository = L"system32\\driverstore\\filerepository\\";
            if (Lower.rfind(Repository, 0) == 0)
            {
                auto End = Relative.find(L'\\', Repository.size());
                if (End == std::wstring::npos) continue;
                auto Package = Relative.substr(Repository.size(), End - Repository.size());
                if (NanaBox::Wddm::SafeComponent(Package) && Packages.insert(NanaBox::Wddm::Fold(Package)).second)
                    Result["Packages"].push_back(winrt::to_string(Package));
                continue;
            }
            if (Lower.rfind(L"system32\\", 0) != 0 && Lower.rfind(L"syswow64\\", 0) != 0) continue;
            if (Lower.rfind(L"system32\\driverstore\\", 0) == 0) continue;
            auto Dot = Lower.find_last_of(L'.');
            auto Extension = Dot == std::wstring::npos ? std::wstring() : Lower.substr(Dot);
            // Guest WDDM supplies its own kernel-mode graphics stack.
            if (Extension == L".sys" || Extension == L".inf" || Extension == L".cat" || Extension == L".pnf")
                continue;
            auto Slash = Relative.find_last_of(L'\\');
            auto Directory = Relative.substr(0, Slash);
            auto Name = Relative.substr(Slash + 1);
            if (!NanaBox::Wddm::SafeSystemDirectory(Directory)) continue;
            DWORD Attributes = ::GetFileAttributesW(Full.c_str());
            if (Attributes == INVALID_FILE_ATTRIBUTES || (Attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
                continue;
            bool Safe = true;
            for (size_t End = 0; ; )
            {
                End = Directory.find(L'\\', End);
                auto Part = Directory.substr(0, End);
                auto Attr = ::GetFileAttributesW((Root + Part).c_str());
                if (Attr == INVALID_FILE_ATTRIBUTES || !(Attr & FILE_ATTRIBUTE_DIRECTORY) ||
                    (Attr & FILE_ATTRIBUTE_REPARSE_POINT)) { Safe = false; break; }
                if (End == std::wstring::npos) break;
                ++End;
            }
            if (!Safe) continue;
            Extras[NanaBox::Wddm::Fold(Directory)].insert(Name);
        }
        for (auto const& Entry : Extras)
        {
            if (Entry.second.size() > 1024)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW));
        }
    }

    void ReadCopyRules(HKEY Key, std::wstring const& Package, nlohmann::json& Result)
    {
        struct Rule { wchar_t const* Name; bool Wow64; bool Newer; };
        constexpr Rule Rules[] = {
            {L"CopyToVmOverwrite", false, false}, {L"CopyToVmWhenNewer", false, true},
            {L"CopyToVmOverwriteWow64", true, false}, {L"CopyToVmWhenNewerWow64", true, true}
        };
        for (auto const& RuleEntry : Rules)
        {
            DriverRegistryKey Sub;
            auto Open = ::RegOpenKeyExW(Key, RuleEntry.Name, 0, KEY_READ, &Sub.Value);
            if (Open == ERROR_FILE_NOT_FOUND) continue;
            if (Open != ERROR_SUCCESS)
            {
                Result["Errors"].push_back("Cannot open GPU copy rule registry key");
                continue;
            }
            for (DWORD Index = 0;; ++Index)
            {
                wchar_t Name[16384]{};
                DWORD NameLength = ARRAYSIZE(Name), Type = 0, Bytes = 0;
                auto Status = ::RegEnumValueW(Sub.Value, Index, Name, &NameLength, nullptr, &Type, nullptr, &Bytes);
                if (Status == ERROR_NO_MORE_ITEMS) break;
                if (Status != ERROR_SUCCESS || (Type != REG_SZ && Type != REG_MULTI_SZ) ||
                    !Bytes || Bytes > 65536 || Bytes % sizeof(wchar_t))
                {
                    Result["Errors"].push_back("Invalid GPU copy rule registry value");
                    if (Status != ERROR_SUCCESS) break;
                    continue;
                }
                std::vector<wchar_t> Data(Bytes / sizeof(wchar_t) + 2);
                if (::RegQueryValueExW(Sub.Value, Name, nullptr, &Type,
                    reinterpret_cast<PBYTE>(Data.data()), &Bytes) != ERROR_SUCCESS ||
                    (Type != REG_SZ && Type != REG_MULTI_SZ))
                {
                    Result["Errors"].push_back("Cannot read GPU copy rule registry value");
                    continue;
                }
                std::vector<std::wstring> Values;
                for (size_t Offset = 0, Count = Bytes / sizeof(wchar_t);
                    Offset < Count && Data[Offset];)
                {
                    std::wstring Entry(Data.data() + Offset);
                    Values.push_back(Entry);
                    Offset += Entry.size() + 1;
                }
                if (Type == REG_SZ && Values.size() != 1)
                {
                    Result["Errors"].push_back("Invalid GPU copy rule string");
                    continue;
                }
                auto Mapping = NanaBox::Wddm::MakeMapping(Package, Values, RuleEntry.Wow64, RuleEntry.Newer);
                if (!Mapping)
                {
                    Result["Errors"].push_back("Invalid GPU copy rule path");
                    continue;
                }
                nlohmann::json Item = {{"Source", winrt::to_string(Mapping->Source)},
                    {"Destination", winrt::to_string(Mapping->Destination)},
                    {"Directory", winrt::to_string(Mapping->Directory)},
                    {"WhenNewer", Mapping->WhenNewer}};
                auto& Files = Result["Files"];
                if (std::find(Files.begin(), Files.end(), Item) == Files.end())
                    Files.push_back(std::move(Item));
            }
        }
    }
}

winrt::hstring NanaBox::EnumerateGpuDriverMappings(std::vector<std::string> const& Selected, bool All)
{
    using Json = nlohmann::json;
    Json Result = {{"Packages", Json::array()}, {"Files", Json::array()}, {"Errors", Json::array()},
        {"ExtraShares", Json::array()}, {"DriverVersions", Json::array()}};
    if (!All && Selected.empty()) return winrt::to_hstring(Result.dump());
    std::set<std::wstring> Packages;
    std::map<std::wstring, std::set<std::wstring>> Extras;
    WmiApartment Apartment;
    winrt::com_ptr<IWbemServices> Wmi;
    try { Wmi = ConnectDriverWmi(); }
    catch (...) { Result["Errors"].push_back("Cannot connect to installed GPU driver file inventory"); }
    VisitPartitionableGpus([&](HDEVINFO Set, SP_DEVINFO_DATA& Device, std::wstring const& Path)
    {
        if (!All && std::none_of(Selected.begin(), Selected.end(), [&](std::string const& Id)
            { return ::_wcsicmp(winrt::to_hstring(Id).c_str(), Path.c_str()) == 0; })) return;
        DriverRegistryKey Key;
        Key.Value = ::SetupDiOpenDevRegKey(Set, &Device, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_READ);
        if (Key.Value == INVALID_HANDLE_VALUE)
        {
            Result["Errors"].push_back("Cannot open GPU adapter software registry key");
            return;
        }
        auto Package = DriverPackage(Key.Value);
        if (Package.empty())
        {
            Result["Errors"].push_back("Cannot resolve installed GPU INF in DriverStore");
            return;
        }
        if (Packages.insert(Wddm::Fold(Package)).second)
            Result["Packages"].push_back(winrt::to_string(Package));
        Result["DriverVersions"].push_back({{"Device", winrt::to_string(Path)},
            {"Package", winrt::to_string(Package)}, {"Version", winrt::to_string(RegistryText(Key.Value, L"DriverVersion"))},
            {"Date", winrt::to_string(RegistryText(Key.Value, L"DriverDate"))}});
        ReadCopyRules(Key.Value, Package, Result);
        if (Wmi)
        {
            auto Id = DriverDeviceId(Set, Device);
            if (!Id.empty())
            {
                try { AddAssociatedFiles(AssociatedDriverFiles(Wmi.get(), Id), Packages, Extras, Result); }
                catch (...) { Result["Errors"].push_back("Cannot enumerate associated GPU driver files"); }
            }
            else Result["Errors"].push_back("Cannot resolve GPU device instance ID");
        }
        auto Service = AdapterService(Set, Device);
        if (!Wddm::SafeComponent(Service)) return;
        auto Image = ServiceDriverImage(Service);
        if (!Image.empty())
        {
            try { AddAssociatedFiles({Image}, Packages, Extras, Result); }
            catch (...) { Result["Errors"].push_back("Cannot resolve GPU service driver package"); }
        }
        DriverRegistryKey ServiceKey;
        if (::RegOpenKeyExW(Key.Value, Service.c_str(), 0, KEY_READ, &ServiceKey.Value) == ERROR_SUCCESS)
            ReadCopyRules(ServiceKey.Value, Package, Result);
    });
    wchar_t Windows[MAX_PATH]{};
    auto Length = ::GetWindowsDirectoryW(Windows, ARRAYSIZE(Windows));
    if (!Length || Length >= ARRAYSIZE(Windows)) winrt::throw_last_error();
    if (Extras.size() > 64)
    {
        Result["Errors"].push_back("Too many supplemental GPU directories");
        return winrt::to_hstring(Result.dump());
    }
    for (auto const& Extra : Extras)
    {
        auto Path = std::wstring(Windows) + L"\\" + Extra.first;
        Json Files = Json::array();
        for (auto const& File : Extra.second) Files.push_back(winrt::to_string(File));
        Result["ExtraShares"].push_back({{"Name", ExtraShareName(Path, Extra.second)},
            {"Path", winrt::to_string(Path)}, {"Directory", winrt::to_string(Extra.first)},
            {"AllowedFiles", Files}});
    }
    return winrt::to_hstring(Result.dump());
}

NanaBox::HostNetworkInfo NanaBox::QueryHostNetwork(winrt::guid const& Id)
{
    auto Network = NanaBox::HcnOpenNetwork(Id);
    winrt::cotaskmem_string Result, Error;
    HRESULT Status = ::HcnQueryNetworkProperties(Network.get(), nullptr, Result.put(), Error.put());
    ::CheckHcnCall(Status, Error);
    if (!Result) throw winrt::hresult_error(E_UNEXPECTED);
    winrt::hstring Raw(Result.get());
    auto Json = nlohmann::json::parse(winrt::to_string(Raw));
    return {Id, winrt::to_hstring(Json.value("Name", std::string())),
        winrt::to_hstring(Json.value("Type", std::string())),
        Json.value("Flags", 0u), Raw};
}

std::vector<NanaBox::HostNetworkInfo> NanaBox::EnumerateHostNetworks()
{
    std::vector<HostNetworkInfo> Result;
    for (auto const& Id : ReadHcnIds(true))
    {
        try
        {
            Result.push_back(QueryHostNetwork(winrt::guid(Id.get<std::string>())));
        }
        catch (winrt::hresult_error const& Error)
        {
            if (Error.code() != HCN_E_NETWORK_NOT_FOUND) throw;
        }
    }
    return Result;
}

winrt::hstring NanaBox::BuildManagedNetworkSettings(winrt::hstring const& Name, bool Firewall,
    winrt::hstring const& CustomSettings)
{
    using Json = nlohmann::json;
    std::wstring_view InputName(Name.c_str(), Name.size());
    if (InputName.empty() || InputName.size() > 128 ||
        InputName.find_first_not_of(L" \t\r\n") == std::wstring_view::npos ||
        InputName.find(L'\0') != std::wstring_view::npos)
        throw winrt::hresult_invalid_argument(L"A non-empty network name of at most 128 characters is required.");
    Json Settings;
    auto Text = winrt::to_string(CustomSettings);
    if (Text.size() > 1024 * 1024)
        throw winrt::hresult_invalid_argument(L"HCN network settings exceed 1 MiB.");
    if (Text.find_first_not_of(" \t\r\n") == std::string::npos)
        Settings = {{"Type", "ICS"}, {"IsolateSwitch", true},
            {"Flags", HcnNetworkFlags::EnableDns | HcnNetworkFlags::EnableDhcp}};
    else
    {
        Settings = Json::parse(Text);
        if (!Settings.is_object() || !Settings.contains("Type") ||
            !Settings["Type"].is_string() || Settings["Type"].get<std::string>().empty())
            throw winrt::hresult_invalid_argument(L"HCN network settings must be an object with a non-empty Type.");
        for (auto It = Settings.begin(); It != Settings.end(); ++It)
        {
            const auto Key = winrt::to_hstring(It.key());
            if (_wcsicmp(Key.c_str(), L"Name") == 0 || _wcsicmp(Key.c_str(), L"Id") == 0 ||
                _wcsicmp(Key.c_str(), L"Owner") == 0 ||
                (_wcsicmp(Key.c_str(), L"Flags") == 0 && It.key() != "Flags"))
                throw winrt::hresult_invalid_argument(L"Name, Id and Owner are managed by NanaBox; use the canonical Flags key.");
        }
    }
    std::uint32_t Flags = 0;
    if (Settings.contains("Flags"))
    {
        auto const& Value = Settings["Flags"];
        if (!Value.is_number_integer() || Value < 0 || Value > UINT32_MAX)
            throw winrt::hresult_invalid_argument(L"HCN network Flags must be an unsigned 32-bit integer.");
        Flags = Value.get<std::uint32_t>();
    }
    if (Flags & (HcnNetworkFlags::EnableNonPersistent | HcnNetworkFlags::EnableFlowSteering))
        throw winrt::hresult_invalid_argument(L"Managed networks must be persistent and cannot enable host-controlled flow steering.");
    Flags |= HcnNetworkFlags::EnablePersistent;
    if (Firewall) Flags |= HcnNetworkFlags::EnableFirewall;
    Settings["Flags"] = Flags;
    Settings["Name"] = winrt::to_string(winrt::hstring(ManagedNetworkPrefix)) + winrt::to_string(Name);
    return winrt::to_hstring(Settings.dump());
}

void NanaBox::CreateManagedNetwork(winrt::hstring const& Name, bool Firewall,
    winrt::hstring const& CustomSettings)
{
    auto Settings = BuildManagedNetworkSettings(Name, Firewall, CustomSettings);
    auto FullName = winrt::to_hstring(nlohmann::json::parse(winrt::to_string(Settings))["Name"].get<std::string>());
    for (auto const& Network : EnumerateHostNetworks())
        if (_wcsicmp(Network.Name.c_str(), FullName.c_str()) == 0)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS), L"Network name already exists.");
    GUID Id{};
    winrt::check_hresult(::CoCreateGuid(&Id));
    NanaBox::HcnCreateNetwork(Id, Settings);
}

void NanaBox::DeleteManagedNetwork(winrt::guid const& Id)
{
    auto Info = QueryHostNetwork(Id);
    if (std::wstring_view(Info.Name.c_str()).find(ManagedNetworkPrefix) != 0)
        throw winrt::hresult_error(E_ACCESSDENIED, L"Only NanaBox-managed networks can be deleted here.");
    for (auto const& Entry : ReadHcnIds(false))
    {
        HcnEndpoint Endpoint;
        winrt::cotaskmem_string Error;
        auto EndpointId = winrt::guid(Entry.get<std::string>());
        HRESULT Status = ::HcnOpenEndpoint(EndpointId, Endpoint.put(), Error.put());
        if (Status == HCN_E_ENDPOINT_NOT_FOUND) continue;
        ::CheckHcnCall(Status, Error);
        auto Properties = nlohmann::json::parse(winrt::to_string(HcnQueryEndpointProperties(Endpoint)));
        auto NetworkId = Properties.value("HostComputeNetwork", std::string());
        if (NetworkId.empty()) NetworkId = Properties.value("VirtualNetwork", std::string());
        if (!NetworkId.empty() && winrt::guid(NetworkId) == Id)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"Disconnect all endpoints before deleting the network.");
    }
    winrt::cotaskmem_string Error;
    HRESULT Status = ::HcnDeleteNetwork(Id, Error.put());
    ::CheckHcnCall(Status, Error);
}


namespace
{
    std::wstring EncodeHostCommand(void const* Data, size_t Size)
    {
        if (Size > 1024 * 1024) throw winrt::hresult_invalid_argument();
        DWORD Count = 0;
        auto Bytes = reinterpret_cast<BYTE const*>(Data);
        winrt::check_bool(::CryptBinaryToStringW(Bytes, static_cast<DWORD>(Size),
            CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &Count));
        std::wstring Result(Count, L'\0');
        winrt::check_bool(::CryptBinaryToStringW(Bytes, static_cast<DWORD>(Size),
            CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, Result.data(), &Count));
        Result.resize(std::wcslen(Result.c_str()));
        return Result;
    }

    // Only this fixed command set is executable. User data is supplied as encoded JSON.
    // Keep each raw literal below MSVC's 16,380-byte limit. Adjacent parts
    // form one script; the script tests reconstruct the same complete text.
    constexpr wchar_t NetworkSelectionScript[] = LR"PS(
function HasPhysicalHostConfiguration($adapter) {
    $index = $adapter.ifIndex
    if (@(Get-NetIPAddress -ErrorAction Stop | Where-Object { $_.InterfaceIndex -eq $index -and $_.IPAddress -notlike 'fe80:*' -and $_.IPAddress -notlike '169.254.*' }).Count) { return $true }
    if (@(Get-NetRoute -ErrorAction Stop | Where-Object { $_.InterfaceIndex -eq $index -and ($_.Protocol -eq 'NetMgmt' -or $_.DestinationPrefix -in @('0.0.0.0/0','::/0')) }).Count) { return $true }
    foreach ($protocol in @('Tcpip','Tcpip6')) {
        $key = 'HKLM:\SYSTEM\CurrentControlSet\Services\' + $protocol + '\Parameters\Interfaces\' + ([guid]$adapter.InterfaceGuid).ToString('B')
        if (Test-Path -LiteralPath $key) {
            $settings = Get-ItemProperty -LiteralPath $key -ErrorAction Stop
            if ($settings.NameServer) { return $true }
        }
    }
    return $false
}

function SelectPhysicalUplinks($data, $existing) {
    $all = @(Get-NetAdapter -Physical -ErrorAction Stop)
    $selected = @()
    $ids = @($data.Adapters | Where-Object { $_ })
    if ($ids.Count) {
        foreach ($id in $ids) {
            $parsed = [guid]$id
            $match = @($all | Where-Object { $_.InterfaceGuid -eq $parsed })
            if ($match.Count -ne 1) { throw 'A selected physical adapter is unavailable. Refresh the adapter list.' }
            $selected += $match[0]
        }
    } else {
        $selected = @($all | Where-Object Name -eq $data.Adapter)
    }
    if ($selected.Count -lt 1 -or $selected.Count -gt 8 -or @($selected.InterfaceGuid | Select-Object -Unique).Count -ne $selected.Count) { throw 'Select one to eight distinct physical adapters.' }
    if ($selected.Count -gt 1) {
        if (-not (Get-Command New-VMSwitch).Parameters.ContainsKey('EnableEmbeddedTeaming')) { throw 'This host does not expose Switch Embedded Teaming.' }
        if (@($selected | Where-Object { [string]$_.PhysicalMediaType -match '802.11|Wireless|Wi-Fi' }).Count) { throw 'SET requires compatible Ethernet adapters; wireless uplinks cannot be teamed.' }
        $models = @($selected | ForEach-Object { ([string]$_.InterfaceDescription -replace '\s*#\d+$','') + '|' + [string]$_.DriverVersion } | Select-Object -Unique)
        if ($models.Count -ne 1) { throw 'SET requires symmetric adapters with matching models and drivers.' }
    }
    $switches = @(Get-VMSwitch)
    foreach ($adapter in $selected) {
        foreach ($switch in $switches) {
            $descriptions = @($switch.NetAdapterInterfaceDescriptions)
            if (-not $descriptions.Count) { $descriptions = @($switch.NetAdapterInterfaceDescription) }
            if ($switch.SwitchType -eq 'External' -and $adapter.InterfaceDescription -in $descriptions -and (-not $existing -or $switch.Id -ne $existing.Id)) {
                throw 'A selected physical adapter already belongs to another external switch.'
            }
        }
    }
    return $selected
}
)PS";

    constexpr wchar_t ManagementScript[] = LR"PS(

# Run both in the caller's finally block and in an independent hidden watchdog.
function RepairExternalHostPath($snapshot) {
    $switch = @(Get-VMSwitch | Where-Object Name -eq $snapshot.SwitchName)
    if ($switch.Count -gt 1) { throw 'Ambiguous recovery switch.' }
    if ($switch.Count -eq 1) {
        $actual = @($switch[0].NetAdapterInterfaceDescriptions)
        if (-not $actual.Count) { $actual = @($switch[0].NetAdapterInterfaceDescription) }
        $expected = @($snapshot.Descriptions)
        if (-not $expected.Count) { $expected = @($snapshot.Description) }
        if ($switch[0].SwitchType -ne 'External' -or @(Compare-Object $actual $expected).Count) { throw 'Recovery switch identity changed.' }
        if (-not @(Get-VMNetworkAdapter -ManagementOS | Where-Object SwitchId -eq $switch[0].Id).Count) {
            Set-VMSwitch -VMSwitch $switch[0] -AllowManagementOS $true -Confirm:$false
        }
        $hostNic = @(Get-VMNetworkAdapter -ManagementOS | Where-Object SwitchId -eq $switch[0].Id)
        $macs = @($hostNic | ForEach-Object { $_.MacAddress -replace '[-:]','' })
        $target = @()
        for ($attempt = 0; $attempt -lt 20 -and $target.Count -eq 0; $attempt++) {
            $target = @(Get-NetAdapter -IncludeHidden | Where-Object {
                $_.InterfaceDescription -like 'Hyper-V Virtual Ethernet Adapter*' -and ($_.MacAddress -replace '[-:]','') -in $macs
            })
            if (-not $target.Count) { Start-Sleep -Milliseconds 250 }
        }
        if ($target.Count -ne 1) { throw 'Cannot identify the host management interface for recovery.' }
    } else {
        if (@($snapshot.Members).Count -gt 1) {
            foreach ($member in $snapshot.Members) { RepairExternalHostPath $member }
            return
        }
        $target = @(Get-NetAdapter -IncludeHidden | Where-Object { $_.InterfaceGuid -eq [guid]$snapshot.InterfaceGuid })
        if ($target.Count -ne 1) { throw 'The original host interface is unavailable.' }
    }
    foreach ($binding in $snapshot.Bindings) {
        $record = @(Get-NetAdapterBinding -Name '*' -AllBindings | Where-Object { $_.Name -eq $target[0].Name -and $_.ComponentID -eq $binding.ComponentID })
        if ($record.Count -ne 1) { throw 'Cannot identify the protocol binding for recovery.' }
        Set-NetAdapterBinding -InputObject $record[0] -Enabled ([bool]$binding.Enabled) -Confirm:$false
    }
    foreach ($ip in $snapshot.Addresses) {
        $exists = @(Get-NetIPAddress -InterfaceIndex $target[0].ifIndex -ErrorAction SilentlyContinue | Where-Object IPAddress -eq $ip.IPAddress)
        if (-not $exists.Count) { New-NetIPAddress -InterfaceIndex $target[0].ifIndex -IPAddress $ip.IPAddress -PrefixLength $ip.PrefixLength -SkipAsSource ([bool]$ip.SkipAsSource) | Out-Null }
    }
    foreach ($route in $snapshot.Routes) {
        if (-not @(Get-NetRoute -InterfaceIndex $target[0].ifIndex -ErrorAction SilentlyContinue | Where-Object { $_.DestinationPrefix -eq $route.DestinationPrefix -and $_.NextHop -eq $route.NextHop }).Count) {
            New-NetRoute -InterfaceIndex $target[0].ifIndex -DestinationPrefix $route.DestinationPrefix -NextHop $route.NextHop -RouteMetric $route.RouteMetric | Out-Null
        }
    }
    foreach ($family in $snapshot.Families) {
        Set-NetIPInterface -InterfaceIndex $target[0].ifIndex -AddressFamily $family.AddressFamily -Dhcp $family.Dhcp -ErrorAction Stop
    }
    foreach ($dns in $snapshot.DnsFamilies) {
        $record = @(Get-DnsClientServerAddress -InterfaceIndex $target[0].ifIndex -AddressFamily $dns.AddressFamily -ErrorAction Stop)
        if ($record.Count -ne 1) { throw 'Cannot identify the DNS address family for recovery.' }
        if (@($dns.Servers).Count) { Set-DnsClientServerAddress -InputObject $record[0] -ServerAddresses $dns.Servers }
        else { Set-DnsClientServerAddress -InputObject $record[0] -ResetServerAddresses }
    }
}
function ReadExternalAdapterSnapshot($name, $adapter) {
    $snapshot = @{
        SwitchName=$name; InterfaceGuid=[string]$adapter.InterfaceGuid; Description=$adapter.InterfaceDescription
        Bindings=@(Get-NetAdapterBinding -Name '*' -AllBindings | Where-Object { $_.Name -eq $adapter.Name -and $_.ComponentID -in @('ms_tcpip','ms_tcpip6') } | Select-Object ComponentID,Enabled)
        Families=@(Get-NetIPInterface -ErrorAction Stop | Where-Object InterfaceIndex -eq $adapter.ifIndex | Select-Object @{n='AddressFamily';e={[string]$_.AddressFamily}},@{n='Dhcp';e={[string]$_.Dhcp}})
        Addresses=@(Get-NetIPAddress -ErrorAction Stop | Where-Object { $_.InterfaceIndex -eq $adapter.ifIndex -and $_.PrefixOrigin -eq 'Manual' -and $_.IPAddress -notlike 'fe80:*' } | Select-Object IPAddress,PrefixLength,SkipAsSource)
        Routes=@(Get-NetRoute -ErrorAction Stop | Where-Object { $_.InterfaceIndex -eq $adapter.ifIndex -and $_.Protocol -eq 'NetMgmt' } | Select-Object DestinationPrefix,NextHop,RouteMetric)
        DnsFamilies=@(foreach ($protocol in @('Tcpip','Tcpip6')) {
            $key = 'HKLM:\SYSTEM\CurrentControlSet\Services\' + $protocol + '\Parameters\Interfaces\' + ([guid]$adapter.InterfaceGuid).ToString('B')
            $configured = (Get-ItemProperty -LiteralPath $key -Name NameServer -ErrorAction SilentlyContinue).NameServer
            [pscustomobject]@{AddressFamily=$(if ($protocol -eq 'Tcpip') {'IPv4'} else {'IPv6'}); Servers=@(if ($configured) { $configured -split '[,;\s]+' | Where-Object { $_ } })}
        })
    }
    return $snapshot
}
function StartNetworkRecoveryWatchdog($script) {
    $bootstrap = '$ErrorActionPreference="Stop";$source=[Console]::In.ReadToEnd();& ([ScriptBlock]::Create($source))'
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName = Join-Path $PSHOME 'powershell.exe'
    $start.Arguments = '-NoLogo -NoProfile -NonInteractive -EncodedCommand ' + [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($bootstrap))
)PS"
LR"PS(    $start.UseShellExecute = $false; $start.CreateNoWindow = $true
    $start.WindowStyle = [Diagnostics.ProcessWindowStyle]::Hidden
    $start.RedirectStandardInput = $true; $start.RedirectStandardOutput = $true; $start.RedirectStandardError = $true
    $process = [Diagnostics.Process]::Start($start)
    $output = $process.StandardOutput.ReadToEndAsync(); $errorRead = $process.StandardError.ReadToEndAsync()
    try { $process.StandardInput.Write($script); $process.StandardInput.Close() }
    catch { $process.Dispose(); throw }
    return [pscustomobject]@{Process=$process;Output=$output;Error=$errorRead}
}
function NewProtectedExternalSwitch($name, $adapters) {
    $adapters = @($adapters)
    $configured = @($adapters | Where-Object { HasPhysicalHostConfiguration $_ })
    if ($configured.Count -gt 1) { throw 'Multiple uplinks currently carry host IP configurations. Move secondary host addresses to separate host virtual adapters before teaming.' }
    $primary = if ($configured.Count) { $configured[0] } else { $adapters[0] }
    $members = @($adapters | ForEach-Object { ReadExternalAdapterSnapshot $name $_ })
    $snapshot = @{} + (ReadExternalAdapterSnapshot $name $primary)
    $snapshot.Members = $members
    $snapshot.Descriptions = @($adapters | ForEach-Object InterfaceDescription)
    $token = 'Local\NanaBox.NetworkRecovery.' + [guid]::NewGuid().ToString('N')
    $done = [Threading.EventWaitHandle]::new($false,[Threading.EventResetMode]::ManualReset,$token)
    $ready = [Threading.EventWaitHandle]::new($false,[Threading.EventResetMode]::ManualReset,$token+'.Ready')
    $payload = [Convert]::ToBase64String([Text.Encoding]::UTF8.GetBytes((ConvertTo-Json -InputObject $snapshot -Depth 8 -Compress)))
    $watchdog = '$ErrorActionPreference="Stop";function RepairExternalHostPath {' + ${function:RepairExternalHostPath}.ToString() + '};' +
        '$snapshot=ConvertFrom-Json ([Text.Encoding]::UTF8.GetString([Convert]::FromBase64String("'+$payload+'")));' +
        '$done=[Threading.EventWaitHandle]::OpenExisting("'+$token+'");$ready=[Threading.EventWaitHandle]::OpenExisting("'+$token+'.Ready");' +
        '$null=$ready.Set();try{if(-not $done.WaitOne(20000)){for($i=0;$i -lt 6;$i++){try{RepairExternalHostPath $snapshot;break}catch{Start-Sleep -Seconds 5}}}}finally{$ready.Dispose();$done.Dispose()}'
    $watch = $null
    try {
        # The watchdog must be running before any binding changes are attempted.
        $watch = StartNetworkRecoveryWatchdog $watchdog
        if (-not $ready.WaitOne(10000)) { throw 'Network recovery watchdog did not start; no switch was created.' }
        try {
            $parameters = @{Name=$name;NetAdapterName=@($adapters | ForEach-Object Name);AllowManagementOS=$true}
            if ($adapters.Count -gt 1) { $parameters.EnableEmbeddedTeaming = $true }
            New-VMSwitch @parameters | Out-Null
        }
        finally {
            RepairExternalHostPath $snapshot
            $null = $done.Set()
        }
    } finally { $ready.Dispose(); $done.Dispose(); if ($watch) { $watch.Process.Dispose() } }
}


function ManagedCreator($id) {
    $id = ([guid]$id).ToString('B')
    $c = @(Get-NetFirewallHyperVVMCreator | Where-Object { [guid]$_.VMCreatorId -eq [guid]$id })
    if ($c.Count -ne 1 -or $c[0].FriendlyName -notlike 'NanaBox.Managed.*') {
        throw 'Select a NanaBox-managed firewall creator.'
    }
    return $id
}
function ManagedSwitch($id) {
    $s = @(Get-VMSwitch | Where-Object { $_.Id -eq [guid]$id })
    if ($s.Count -ne 1 -or $s[0].Name -notlike 'NanaBox.Managed.*') {
        throw 'Select a NanaBox-managed switch.'
    }
    return $s[0]
}
function Rule($id, $name) {
    $r = @(Get-NetFirewallHyperVRule -VMCreatorId $id | Where-Object {
        $_.Name -eq $name -and $_.Name -like 'NanaBox.Managed.*'
    })
    if ($r.Count -ne 1) { throw 'Select a NanaBox-managed rule.' }
    return $r[0]
}
try {
    $result = switch ($a.Action) {
        'SwitchList' {
            @(Get-VMSwitch | ForEach-Object {
                [pscustomobject]@{Id=[string]$_.Id; Name=$_.Name; Type=[string]$_.SwitchType; Adapter=$_.NetAdapterInterfaceDescription}
            })
        }
        'SwitchCreate' {
            $name = 'NanaBox.Managed.' + $a.Name.Trim()
            if ($name -eq 'NanaBox.Managed.' -or $a.Name.Length -gt 100) { throw 'Invalid switch name.' }
            if (@(Get-VMSwitch | Where-Object Name -eq $name).Count) { throw 'Switch name already exists.' }
            if ($a.Type -eq 'External') {
                $adapters = @(SelectPhysicalUplinks $a $null)
                NewProtectedExternalSwitch $name $adapters
            } elseif ($a.Type -in @('Internal','Private')) {
                New-VMSwitch -Name $name -SwitchType $a.Type | Out-Null
            } else { throw 'Invalid switch type.' }
            @{Success=$true; Name=$name}
        }
        'SwitchDelete' {
            $s = ManagedSwitch $a.Id
            $connected = @(Get-VM | Get-VMNetworkAdapter | Where-Object SwitchId -eq $s.Id)
            if ($connected.Count) { throw 'Disconnect all virtual machine adapters first.' }
            # No force deletion of a switch that may be in use by another workload.
            Remove-VMSwitch -VMSwitch $s -Confirm:$false
            @{Success=$true}
        }
        'AdapterList' {
            @(Get-NetAdapter -Physical | ForEach-Object {
                [pscustomobject]@{Id=[string]$_.InterfaceGuid; Name=$_.Name; Description=$_.InterfaceDescription; Status=[string]$_.Status; PhysicalMediaType=[string]$_.PhysicalMediaType; DriverVersion=[string]$_.DriverVersion}
            })
        }
        'CreatorList' {
            @(Get-NetFirewallHyperVVMCreator | ForEach-Object {
                [pscustomobject]@{Id=[string]$_.VMCreatorId; Name=$_.FriendlyName}
            })
        }
        'CreatorRegister' {
            $name = 'NanaBox.Managed.' + $a.Name.Trim()
)PS"
LR"PS(            if ($name -eq 'NanaBox.Managed.' -or $a.Name.Length -gt 100) { throw 'Invalid creator name.' }
            $id = [guid]::NewGuid().ToString('B')
            $r = Invoke-CimMethod -Namespace root/standardcimv2 -ClassName MSFT_NetFirewallHyperVVMCreator -MethodName RegisterHyperVVMCreator -Arguments @{VMCreatorId=$id;FriendlyName=$name}
            if ($r.ReturnValue -ne 0) { throw ('Registration failed: ' + $r.ReturnValue) }
            @{Id=$id; Name=$name}
        }
        'FirewallInspect' {
            $id = ([guid]$a.Id).ToString('B')
            $setting = @(Get-NetFirewallHyperVVMSetting -Name $id -PolicyStore ActiveStore)
            $rules = @(Get-NetFirewallHyperVRule -VMCreatorId $id | ForEach-Object {
                [pscustomobject]@{Id=$_.Name; Name=$_.DisplayName; Direction=[string]$_.Direction; Action=[string]$_.Action; Protocol=[string]$_.Protocol; LocalPorts=@($_.LocalPorts); RemotePorts=@($_.RemotePorts); Enabled=[string]$_.Enabled}
            })
            @{Settings=@($setting | ForEach-Object {
                [pscustomobject]@{Name=$_.Name; Enabled=[string]$_.Enabled; DefaultInboundAction=[string]$_.DefaultInboundAction; DefaultOutboundAction=[string]$_.DefaultOutboundAction; LoopbackEnabled=[string]$_.LoopbackEnabled; AllowHostPolicyMerge=[string]$_.AllowHostPolicyMerge}
            }); Rules=$rules}
        }
        'FirewallConfigure' {
            $id = ManagedCreator $a.Id
            if ($a.Inbound -notin @('Allow','Block') -or $a.Outbound -notin @('Allow','Block')) { throw 'Invalid firewall action.' }
            Set-NetFirewallHyperVVMSetting -Name $id -Enabled True -DefaultInboundAction $a.Inbound -DefaultOutboundAction $a.Outbound -LoopbackEnabled ([string][bool]$a.Loopback) -AllowHostPolicyMerge ([string][bool]$a.Merge)
            @{Success=$true}
        }
        'RuleCreate' {
            $id = ManagedCreator $a.Id
            if ($a.Name.Trim() -eq '' -or $a.Direction -notin @('Inbound','Outbound') -or $a.RuleAction -notin @('Allow','Block') -or $a.Protocol -notin @('TCP','UDP')) { throw 'Invalid rule.' }
            $ports = @($a.Ports -split '[,\s]+' | Where-Object { $_ })
            if (-not $ports.Count) { throw 'Specify at least one port.' }
            foreach ($port in $ports) {
                if ($port -notmatch '^\d{1,5}$' -or [int]$port -lt 1 -or [int]$port -gt 65535) { throw 'Invalid port.' }
            }
            $name = 'NanaBox.Managed.' + [guid]::NewGuid().ToString()
            $parameters = @{Name=$name; DisplayName=$a.Name; VMCreatorId=$id; Direction=$a.Direction; Action=$a.RuleAction; Protocol=$a.Protocol}
            if ($a.Direction -eq 'Inbound') { $parameters.LocalPorts=$ports } else { $parameters.RemotePorts=$ports }
            New-NetFirewallHyperVRule @parameters | Out-Null
            @{Success=$true; Id=$name}
        }
        'RuleEnable' {
            $id = ManagedCreator $a.Id
            $rule = Rule $id $a.Rule
            Enable-NetFirewallHyperVRule -InputObject $rule | Out-Null
            @{Success=$true}
        }
        'RuleDisable' {
            $id = ManagedCreator $a.Id
            $rule = Rule $id $a.Rule
            Disable-NetFirewallHyperVRule -InputObject $rule | Out-Null
            @{Success=$true}
        }
        'RuleDelete' {
            $id = ManagedCreator $a.Id
            $rule = Rule $id $a.Rule
            Remove-NetFirewallHyperVRule -InputObject $rule -Confirm:$false | Out-Null
            @{Success=$true}
        }
        default { throw 'Unsupported host management operation.' }
    }
    if ($a.Action -in @('SwitchList','AdapterList','CreatorList')) { $result = @($result | Where-Object { $_ -ne $null }) }
    [Console]::WriteLine((ConvertTo-Json -InputObject $result -Depth 8 -Compress))
    exit 0
} catch {
    [Console]::Error.WriteLine($_.Exception.Message)
    exit 1
}
)PS";

    constexpr wchar_t HostNetworkScript[] = LR"PS(
function HostNic($id) {
    $items = @(Get-VMNetworkAdapter -ManagementOS | Where-Object { [string]$_.Id -eq [string]$id })
    if ($items.Count -ne 1) { throw 'Select an existing host virtual adapter.' }
    return $items[0]
}
function HostSwitch($id) {
    $items = @(Get-VMSwitch | Where-Object { $_.Id -eq [guid]$id })
    if ($items.Count -ne 1) { throw 'Select an existing virtual switch.' }
    return $items[0]
}
function HostName($name) {
    if ([string]::IsNullOrWhiteSpace($name) -or $name.Length -gt 128 -or $name -match '[\x00-\x1f]') { throw 'Enter a name of 1 to 128 characters.' }
    return [string]$name.Trim()
}
function HostInterface($nic) {
    $mac = $nic.MacAddress -replace '[-:]',''
    $items = @(Get-NetAdapter -IncludeHidden | Where-Object {
        ($_.MacAddress -replace '[-:]','') -eq $mac -and $_.InterfaceDescription -like 'Hyper-V Virtual Ethernet Adapter*'
    })
    if ($items.Count -gt 1) { throw 'The host interface could not be identified uniquely.' }
    if ($items.Count -eq 1) { return $items[0] }
}
function NormalizeHostIPAddress($value) {
    $ip = [Net.IPAddress]::Parse(([string]$value -split '%',2)[0])
    if ($ip.IsIPv4MappedToIPv6) { $ip = $ip.MapToIPv4() }
    return $ip.ToString()
}
function AssertHostNicSafe($nic) {
    $interface = HostInterface $nic
    if (-not $interface) { throw 'The host interface cannot be identified safely. No network setting was changed.' }
    $routes = @(Get-NetRoute -InterfaceIndex $interface.ifIndex -ErrorAction Stop | Where-Object { $_.DestinationPrefix -in @('0.0.0.0/0','::/0') })
    if ($routes.Count) { throw 'This adapter carries a host default route. Use a local console to reconfigure the management connection first.' }
    $addresses = @(Get-NetIPAddress -InterfaceIndex $interface.ifIndex -ErrorAction Stop | ForEach-Object { NormalizeHostIPAddress $_.IPAddress })
    $rdpPort = (Get-ItemProperty -LiteralPath 'HKLM:\SYSTEM\CurrentControlSet\Control\Terminal Server\WinStations\RDP-Tcp' -Name PortNumber -ErrorAction Stop).PortNumber
    $rdp = @(Get-NetTCPConnection -State Established -ErrorAction Stop | Where-Object { $_.LocalPort -in @(3389,$rdpPort) -and (NormalizeHostIPAddress $_.LocalAddress) -in $addresses })
    if ($rdp.Count) { throw 'This adapter carries an active Remote Desktop connection.' }
}
try {
    switch ($a.Action) {
        'SwitchDelete' {
            $switch = HostSwitch $a.Id
            if ($switch.Name -notlike 'NanaBox.Managed.*') { throw 'Only NanaBox-managed switches can be deleted here.' }
            if (@(Get-VM | Get-VMNetworkAdapter | Where-Object SwitchId -eq $switch.Id).Count) { throw 'Disconnect all virtual machine adapters first.' }
            foreach ($nic in @(Get-VMNetworkAdapter -ManagementOS | Where-Object SwitchId -eq $switch.Id)) { AssertHostNicSafe $nic }
            Remove-VMSwitch -VMSwitch $switch -Confirm:$false
            [Console]::WriteLine('{"Success":true}')
            exit 0
        }

        'HostSwitchUplinks' {
            $switch = HostSwitch $a.Id
            if (-not $switch.EmbeddedTeamingEnabled) { throw 'This switch was created without SET. Create a SET switch to use multiple uplinks.' }
            foreach ($nic in @(Get-VMNetworkAdapter -ManagementOS | Where-Object SwitchId -eq $switch.Id)) { AssertHostNicSafe $nic }
            $adapters = @(SelectPhysicalUplinks $a $switch)
            $oldDescriptions = @($switch.NetAdapterInterfaceDescriptions)
            foreach ($adapter in $adapters) {
                if ($adapter.InterfaceDescription -notin $oldDescriptions) {
                    if (HasPhysicalHostConfiguration $adapter) { throw 'A new SET member already carries host addresses, routes, or static DNS. Move that host configuration before adding it.' }
                }
            }
            try { Set-VMSwitchTeam -VMSwitch $switch -NetAdapterName @($adapters | ForEach-Object Name) -Confirm:$false }
            catch {
                $failure = $_
                try { Set-VMSwitchTeam -VMSwitch $switch -NetAdapterInterfaceDescription $oldDescriptions -Confirm:$false }
                catch { throw ('SET update failed: ' + $failure.Exception.Message + '; restoring members failed: ' + $_.Exception.Message) }
                throw $failure
            }
        }
        'HostNicList' {}
        'HostNicCreate' {
            $switch = HostSwitch $a.SwitchId
            if ($switch.SwitchType -eq 'Private') { throw 'A private switch cannot connect the management operating system.' }
            $name = HostName $a.Name
            if (@(Get-VMNetworkAdapter -ManagementOS | Where-Object Name -eq $name).Count) { throw 'A host adapter with that name already exists.' }
            Add-VMNetworkAdapter -ManagementOS -SwitchName $switch.Name -Name $name | Out-Null
        }
        'HostNicRename' {
            $nic = HostNic $a.Id
            $name = HostName $a.Name
            if (@(Get-VMNetworkAdapter -ManagementOS | Where-Object { $_.Name -eq $name -and $_.Id -ne $nic.Id }).Count) { throw 'A host adapter with that name already exists.' }
            $interface = HostInterface $nic
            if (-not $interface) { throw 'The host interface cannot be identified safely.' }
            $alias = 'vEthernet (' + $name + ')'
            if (@(Get-NetAdapter -IncludeHidden | Where-Object { $_.Name -eq $alias -and $_.InterfaceGuid -ne $interface.InterfaceGuid }).Count) { throw 'A host interface with that name already exists.' }
            $original = $nic.Name
            Rename-VMNetworkAdapter -VMNetworkAdapter $nic -NewName $name -Confirm:$false
            try { if ($interface.Name -ne $alias) { Rename-NetAdapter -InputObject $interface -NewName $alias -Confirm:$false } }
            catch {
                $failure = $_
                try { Rename-VMNetworkAdapter -VMNetworkAdapter $nic -NewName $original -Confirm:$false }
)PS"
LR"PS(                catch { throw ('Renaming the host interface failed: ' + $failure.Exception.Message + '; restoring the adapter name failed: ' + $_.Exception.Message) }
                throw $failure
            }
        }
        'HostNicEnable' {
            $nic = HostNic $a.Id
            $interface = HostInterface $nic
            if (-not $interface) { throw 'The host interface is unavailable.' }
            Enable-NetAdapter -InputObject $interface -Confirm:$false
        }
        'HostNicDisable' {
            $nic = HostNic $a.Id
            AssertHostNicSafe $nic
            $interface = HostInterface $nic
            if (-not $interface) { throw 'The host interface is unavailable.' }
            Disable-NetAdapter -InputObject $interface -Confirm:$false
        }
        'HostNicDelete' {
            $nic = HostNic $a.Id
            AssertHostNicSafe $nic
            Remove-VMNetworkAdapter -VMNetworkAdapter $nic -Confirm:$false
        }
        'HostNicVlan' {
            $nic = HostNic $a.Id
            AssertHostNicSafe $nic
            $vlan = [int]$a.Vlan
            if ($vlan -lt 0 -or $vlan -gt 4094) { throw 'VLAN must be 0 (untagged) or 1 to 4094.' }
            if ($vlan -eq 0) { Set-VMNetworkAdapterVlan -VMNetworkAdapter $nic -Untagged }
            else { Set-VMNetworkAdapterVlan -VMNetworkAdapter $nic -Access -VlanId $vlan }
        }
        'HostSwitchRename' {
            $switch = HostSwitch $a.Id
            if ($switch.Name -eq 'Default Switch') { throw 'The Windows-managed Default Switch cannot be renamed.' }
            $name = HostName $a.Name
            if ($switch.Name -like 'NanaBox.Managed.*' -and $name -notlike 'NanaBox.Managed.*') { $name = 'NanaBox.Managed.' + $name }
            Rename-VMSwitch -VMSwitch $switch -NewName $name -Confirm:$false
            [Console]::WriteLine('{"Success":true}')
            exit 0
        }
        default { throw 'Unsupported host network operation.' }
    }
    $items = @(Get-VMNetworkAdapter -ManagementOS | ForEach-Object {
        $nic = $_
        $interface = HostInterface $nic
        $addresses = if ($interface) { @(Get-NetIPAddress -InterfaceIndex $interface.ifIndex -ErrorAction SilentlyContinue | ForEach-Object IPAddress) } else { @() }
        $vlan = Get-VMNetworkAdapterVlan -VMNetworkAdapter $nic
        [pscustomobject]@{Id=[string]$nic.Id; Name=$nic.Name; SwitchId=[string]$nic.SwitchId; Switch=$nic.SwitchName; MacAddress=$nic.MacAddress; InterfaceAlias=$(if ($interface) {$interface.Name} else {''}); Addresses=$addresses; Status=$(if ($interface) {[string]$interface.Status} else {'Unavailable'}); AdminStatus=$(if ($interface) {[string]$interface.AdminStatus} else {'Unknown'}); VlanMode=[string]$vlan.OperationMode; AccessVlanId=$vlan.AccessVlanId}
    })
    $physical = @(Get-NetAdapter -Physical)
    $switches = @(Get-VMSwitch | ForEach-Object {
        $switch = $_
        $descriptions = @($switch.NetAdapterInterfaceDescriptions)
        if (-not $descriptions.Count) { $descriptions = @($switch.NetAdapterInterfaceDescription) }
        [pscustomobject]@{Id=[string]$switch.Id; Name=$switch.Name; Type=[string]$switch.SwitchType; EmbeddedTeaming=[bool]$switch.EmbeddedTeamingEnabled; UplinkIds=@($physical | Where-Object InterfaceDescription -in $descriptions | ForEach-Object { [string]$_.InterfaceGuid })}
    })
    [Console]::WriteLine((ConvertTo-Json -Depth 8 -Compress -InputObject @{Items=$items;Switches=$switches}))
    exit 0
} catch { [Console]::Error.WriteLine($_.Exception.Message); exit 1 }
)PS";

    constexpr wchar_t VmmsManagementScript[] = LR"PS(
function Get-SelectedVM($id) {
    $items = @(Get-VM -Id ([guid]$id))
    if ($items.Count -ne 1) { throw 'The selected Hyper-V VM is no longer available.' }
    return $items[0]
}
function Get-SelectedCheckpoint($vm, $id) {
    $items = @(Get-VMSnapshot -VM $vm | Where-Object { $_.Id -eq [guid]$id })
    if ($items.Count -ne 1) { throw 'The selected checkpoint is no longer available.' }
    return $items[0]
}
function RequireName($name) {
    $value = ([string]$name).Trim()
    if (!$value -or $value.Length -gt 100 -or $value.IndexOfAny([IO.Path]::GetInvalidFileNameChars()) -ge 0 -or $value -in @('.','..')) { throw 'Specify a valid name.' }
    return $value
}
function RequireDirectory($path) {
    $item = Get-Item -LiteralPath $path
    if (!$item.PSIsContainer -or $item.PSProvider.Name -ne 'FileSystem') { throw 'Select an existing filesystem directory.' }
    return $item.FullName
}
function RequireConfiguration($path) {
    $item = Get-Item -LiteralPath $path
    if ($item.PSIsContainer -or $item.PSProvider.Name -ne 'FileSystem' -or $item.Extension -notin @('.vmcx','.xml')) { throw 'Select a Hyper-V configuration file (.vmcx or .xml).' }
    return $item.FullName
}
function RequireHost($name) {
    $value = ([string]$name).Trim()
    if ($value.Length -gt 253 -or $value -notmatch '^[A-Za-z0-9][A-Za-z0-9.-]*$') { throw 'Specify a valid destination host name.' }
    return $value
}
function RequireRemotePath($path) {
    $value = ([string]$path).Trim()
    if ($value -notmatch '^(?:[A-Za-z]:\\|\\\\[^\\]+\\[^\\]+)') { throw 'Specify an absolute path on the destination host.' }
    return $value
}
function VmInfo($vm) {
    [pscustomobject]@{
        Id=[string]$vm.Id; Name=$vm.Name; State=[string]$vm.State
        Generation=[int]$vm.Generation; Version=[string]$vm.Version; Path=$vm.Path
        CPUUsage=$vm.CPUUsage; MemoryAssigned=$vm.MemoryAssigned; Uptime=[string]$vm.Uptime
        CheckpointType=[string]$vm.CheckpointType; ReplicationState=[string]$vm.ReplicationState
        AutomaticStartAction=[string]$vm.AutomaticStartAction; AutomaticStartDelay=$vm.AutomaticStartDelay
        AutomaticStopAction=[string]$vm.AutomaticStopAction; AutomaticCheckpointsEnabled=$vm.AutomaticCheckpointsEnabled
    }
}
function RequireMedia($path, $extensions) {
    $item = Get-Item -LiteralPath $path
    if ($item.PSIsContainer -or $item.PSProvider.Name -ne 'FileSystem' -or $item.Extension -notin $extensions) { throw 'Choose an existing media file of the required type.' }
    return $item.FullName
}
function RequireSlot($vm, $type, $number, $location) {
    if ($type -notin @('IDE','SCSI') -or ($vm.Generation -eq 2 -and $type -eq 'IDE') -or
        $number -lt 0 -or $number -gt 3 -or $location -lt 0 -or $location -gt 63 -or
        ($type -eq 'IDE' -and ($number -gt 1 -or $location -gt 1))) { throw 'Invalid controller or slot.' }
    $occupied = @(Get-VMHardDiskDrive -VM $vm) + @(Get-VMDvdDrive -VM $vm)
    if (@($occupied | Where-Object { [string]$_.ControllerType -eq $type -and $_.ControllerNumber -eq $number -and $_.ControllerLocation -eq $location }).Count) { throw 'The selected controller slot is occupied.' }
}
function Select-Device($items, $id, $kind) {
    if ([string]::IsNullOrEmpty($id) -or !$id.StartsWith($kind + ':', [StringComparison]::Ordinal)) { throw 'Select the appropriate device first.' }
    $rawId = $id.Substring($kind.Length + 1)
    $matches = @($items | Where-Object { if ($kind -eq 'Service') { $_.Name -ceq $rawId } else { [string]$_.Id -ceq $rawId } })
    if ($matches.Count -ne 1) { throw 'The selected device is no longer available.' }
    return $matches[0]
}
$gpuQuotaKeys = @('MinPartitionVRAM','OptimalPartitionVRAM','MaxPartitionVRAM','MinPartitionEncode','OptimalPartitionEncode','MaxPartitionEncode','MinPartitionDecode','OptimalPartitionDecode','MaxPartitionDecode','MinPartitionCompute','OptimalPartitionCompute','MaxPartitionCompute')
function Get-PartitionableGpuSources {
    if (Get-Command Get-VMHostPartitionableGpu -ErrorAction SilentlyContinue) {
        Get-VMHostPartitionableGpu -ErrorAction Stop
    } elseif (Get-Command Get-VMPartitionableGpu -ErrorAction SilentlyContinue) {
        Get-VMPartitionableGpu -ErrorAction Stop
    } else { throw 'This Hyper-V version cannot enumerate partitionable GPUs.' }
}
function Get-GpuQuotaParameters($quotas, $current) {
    if ($null -eq $quotas -or $quotas -isnot [pscustomobject]) { throw 'Invalid GPU quota object.' }
    $parameters = @{}
    foreach ($property in $quotas.PSObject.Properties) {
        if ($property.Name -cnotin $gpuQuotaKeys -or $property.Value -isnot [string]) { throw 'Invalid GPU quota field.' }
        $value = [uint64]0
        if ($property.Value -notmatch '^[0-9]+$' -or -not [uint64]::TryParse($property.Value, [ref]$value) -or $value -eq 0) { throw 'GPU quotas must be positive UInt64 values.' }
        $parameters[$property.Name] = $value
    }
    foreach ($resource in @('VRAM','Encode','Decode','Compute')) {
        $last = $null
        foreach ($limit in @('Min','Optimal','Max')) {
            $key = $limit + 'Partition' + $resource
            $value = $null
            if ($parameters.ContainsKey($key)) { $value = $parameters[$key] }
            elseif ($null -ne $current -and $null -ne $current.PSObject.Properties[$key] -and [uint64]$current.$key -gt 0) { $value = [uint64]$current.$key }
            if ($null -ne $value) {
                if ($null -ne $last -and $last -gt $value) { throw ('GPU quota must satisfy minimum <= optimal <= maximum for ' + $resource + '.') }
                $last = $value
            }
        }
    }
    return $parameters
}
function Describe-GpuAdapter($gpu) {
    $quotas = @{}
    foreach ($key in $gpuQuotaKeys) {
        if ($null -ne $gpu.PSObject.Properties[$key] -and $null -ne $gpu.$key) { $quotas[$key] = [string]$gpu.$key }
    }
)PS"
        LR"PS(    [pscustomobject]@{Id=('Gpu:'+[string]$gpu.Id);Name='GPU partition adapter';Kind='Gpu';InstancePath=[string]$gpu.InstancePath;Quotas=$quotas}
}
function Describe-Devices($vm) {
    if (Get-Command Get-VMAssignableDevice -ErrorAction SilentlyContinue) {
        foreach ($device in @(Get-VMAssignableDevice -VM $vm -ErrorAction Stop)) {
            [pscustomobject]@{Id=('Dda:'+[string]$device.LocationPath);Name=('Assigned PCI device '+[string]$device.LocationPath);Kind='Dda';LocationPath=[string]$device.LocationPath;InstancePath=[string]$device.InstancePath}
        }
    }
    foreach ($disk in @(Get-VMHardDiskDrive -VM $vm)) {
        [pscustomobject]@{Id=('Disk:'+[string]$disk.Id);Name=($disk.ControllerType.ToString()+':'+$disk.ControllerNumber+':'+$disk.ControllerLocation+' '+$disk.Path);Kind='Disk';Path=$disk.Path;ControllerType=[string]$disk.ControllerType;ControllerNumber=$disk.ControllerNumber;ControllerLocation=$disk.ControllerLocation;MinimumIOPS=$disk.MinimumIOPS;MaximumIOPS=$disk.MaximumIOPS}
    }
    foreach ($dvd in @(Get-VMDvdDrive -VM $vm)) {
        [pscustomobject]@{Id=('Dvd:'+[string]$dvd.Id);Name=('DVD '+$dvd.ControllerNumber+':'+$dvd.ControllerLocation+' '+$dvd.Path);Kind='Dvd';Path=$dvd.Path;ControllerType=[string]$dvd.ControllerType;ControllerNumber=$dvd.ControllerNumber;ControllerLocation=$dvd.ControllerLocation}
    }
    foreach ($nic in @(Get-VMNetworkAdapter -VM $vm)) {
        [pscustomobject]@{Id=('Nic:'+[string]$nic.Id);Name=$nic.Name;Kind='Nic';SwitchName=$nic.SwitchName;MacAddress=$nic.MacAddress;DynamicMacAddressEnabled=$nic.DynamicMacAddressEnabled;DhcpGuard=[string]$nic.DhcpGuard;RouterGuard=[string]$nic.RouterGuard;MacAddressSpoofing=[string]$nic.MacAddressSpoofing}
    }
    foreach ($service in @(Get-VMIntegrationService -VM $vm)) {
        [pscustomobject]@{Id=('Service:'+$service.Name);Name=$service.Name;Kind='Service';Enabled=$service.Enabled;Status=$service.PrimaryStatusDescription}
    }
}
function VmDetails($vm) {
    $cpu = Get-VMProcessor -VM $vm
    $memory = Get-VMMemory -VM $vm
    $security = $null
    if ($vm.Generation -eq 2) {
        try {
            $settings = Get-VMSecurity -VM $vm
            $security = @{TpmEnabled=$settings.TpmEnabled; Shielded=$settings.Shielded; EncryptStateAndVmMigrationTraffic=$settings.EncryptStateAndVmMigrationTraffic; HasKeyProtector=(([byte[]](Get-VMKeyProtector -VM $vm)).Length -gt 0)}
        } catch { $security = @{Error=$_.Exception.Message} }
    }
    $gpuAdapters = @(); $gpuSources = @(); $gpuErrors = @()
    if (Get-Command Get-VMGpuPartitionAdapter -ErrorAction SilentlyContinue) {
        try { $gpuAdapters = @(Get-VMGpuPartitionAdapter -VM $vm -ErrorAction Stop | ForEach-Object { Describe-GpuAdapter $_ }) }
        catch { $gpuErrors += $_.Exception.Message }
    } else { $gpuErrors += 'GPU partition adapter management is unavailable on this Hyper-V version.' }
    if (Get-Command Add-VMGpuPartitionAdapter -ErrorAction SilentlyContinue) {
        $gpuSources += [pscustomobject]@{Id='auto';Name='Automatic GPU selection'}
        try {
            $gpuSources += @(Get-PartitionableGpuSources | Where-Object { $_.Name } | ForEach-Object {
                [pscustomobject]@{Id=[string]$_.Name;Name=[string]$_.Name;PartitionCount=$_.PartitionCount;ValidPartitionCounts=@($_.ValidPartitionCounts)}
            })
        } catch { $gpuErrors += $_.Exception.Message }
    }
    $physicalDisks = @(); $assignableDevices = @(); $passthroughErrors = @()
    try {
        $physicalDisks = @(Get-Disk -ErrorAction Stop | Where-Object {
            $_.IsOffline -and !$_.IsBoot -and !$_.IsSystem -and $_.UniqueId
        } | ForEach-Object {
            [pscustomobject]@{Id=[string]$_.UniqueId;Name=([string]$_.FriendlyName+' · Disk '+$_.Number+' · '+$_.Size+' bytes');Number=$_.Number;Size=$_.Size;SerialNumber=[string]$_.SerialNumber}
        })
    } catch { $passthroughErrors += $_.Exception.Message }
    if (Get-Command Get-VMHostAssignableDevice -ErrorAction SilentlyContinue) {
        try {
            $assignableDevices = @(Get-VMHostAssignableDevice -ErrorAction Stop | Where-Object { $_.LocationPath } | ForEach-Object {
                [pscustomobject]@{Id=[string]$_.LocationPath;Name=[string]$_.LocationPath;InstancePath=[string]$_.InstancePath}
            })
        } catch { $passthroughErrors += $_.Exception.Message }
    } else { $passthroughErrors += 'Discrete Device Assignment is unavailable on this Hyper-V version.' }
    @{
        PhysicalDisks=$physicalDisks
        AssignableDevices=$assignableDevices
        PassthroughInventoryErrors=$passthroughErrors
        Security=$security
        VM=(VmInfo $vm)
        Devices=@(Describe-Devices $vm) + $gpuAdapters
        PartitionableGpus=$gpuSources
        GpuInventoryErrors=$gpuErrors
        Switches=@(Get-VMSwitch | ForEach-Object { [pscustomobject]@{Id=[string]$_.Id;Name=$_.Name;State=[string]$_.SwitchType} })
        Processor=@{Count=$cpu.Count; Maximum=$cpu.Maximum; Reserve=$cpu.Reserve; RelativeWeight=$cpu.RelativeWeight; ExposeVirtualizationExtensions=$cpu.ExposeVirtualizationExtensions; MaximumCountPerNumaNode=$cpu.MaximumCountPerNumaNode; MaximumCountPerNumaSocket=$cpu.MaximumCountPerNumaSocket}
        Memory=@{Startup=$memory.Startup; Minimum=$memory.Minimum; Maximum=$memory.Maximum; DynamicMemoryEnabled=$memory.DynamicMemoryEnabled; Buffer=$memory.Buffer; Priority=$memory.Priority}
        Checkpoints=@(Get-VMSnapshot -VM $vm | ForEach-Object { [pscustomobject]@{Id=[string]$_.Id; Name=$_.Name; CreationTime=[string]$_.CreationTime; ParentId=[string]$_.ParentSnapshotId; Type=[string]$_.SnapshotType} })
        Disks=@(Get-VMHardDiskDrive -VM $vm | Select-Object ControllerType,ControllerNumber,ControllerLocation,Path,DiskNumber)
        NetworkAdapters=@(Get-VMNetworkAdapter -VM $vm | Select-Object Name,SwitchName,MacAddress,IPAddresses,Status)
        IntegrationServices=@(Get-VMIntegrationService -VM $vm | Select-Object Name,Enabled,PrimaryStatusDescription,SecondaryStatusDescription)
        Replication=@(Get-VMReplication -VM $vm -ErrorAction SilentlyContinue | Select-Object ReplicationMode,ReplicationState,ReplicationHealth,PrimaryServer,ReplicaServer,ReplicaPort,AuthenticationType,FrequencySec,LastReplicationTime)
    }
}
try {
    Import-Module Hyper-V -ErrorAction Stop
    $selected = $null
    $result = @{Success=$true}
    if ($a.Action -eq 'VmmsCreate') {
        $name = RequireName $a.Name
        if (@(Get-VM | Where-Object Name -eq $name).Count) { throw 'A virtual machine with this name already exists.' }
        $generation = [int]$a.Generation
        $memory = [long]$a.MemoryMiB
        if ($generation -notin @(1,2) -or $memory -lt 32 -or $memory -gt 16777216) { throw 'Invalid virtual machine generation or startup memory.' }
        $new = @{Name=$name; Generation=$generation; MemoryStartupBytes=($memory*1MB); NoVHD=$true}
        if ($a.Path) { $new.Path = RequireDirectory $a.Path }
        $vm = New-VM @new
        $selected = [string]$vm.Id
    } elseif ($a.Action -in @('VmmsImportRegister','VmmsImportCopy')) {
        $config = RequireConfiguration $a.Path
        $sourceReport = Compare-VM -Path $config -Register -ErrorAction Stop
        Assert-NanaBoxVmmsExposure @(Get-NanaBoxVmmsExposure $sourceReport.VM) @($a.CheckpointExposureDisks)
        if ($a.Action -eq 'VmmsImportCopy') {
            $destination = RequireDirectory $a.Destination
            if (@(Get-ChildItem -LiteralPath $destination -Force).Count) { throw 'Choose an empty destination directory for the imported copy.' }
            $report = New-NanaBoxVmmsImportReport $a
            $vm = Import-VM -CompatibilityReport $report -Confirm:$false
        } else { $vm = Import-VM -CompatibilityReport $sourceReport -Confirm:$false }
)PS"
        LR"PS(        $selected = [string]$vm.Id
    } elseif ($a.Action -ne 'VmmsList') {
        $vm = Get-SelectedVM $a.Id
        if ($null -ne $a.CheckpointExposureDisks) { Assert-NanaBoxVmmsExposure @(Get-NanaBoxVmmsExposure $vm) @($a.CheckpointExposureDisks) }
        $selected = [string]$vm.Id
        switch ($a.Action) {
            'VmmsInspect' {}
            'VmmsStart' { Start-VM -VM $vm | Out-Null }
            'VmmsShutdown' { Stop-VM -VM $vm -Confirm:$false | Out-Null }
            'VmmsPowerOff' { Stop-VM -VM $vm -TurnOff -Force -Confirm:$false | Out-Null }
            'VmmsPause' { Suspend-VM -VM $vm | Out-Null }
            'VmmsResume' { Resume-VM -VM $vm | Out-Null }
            'VmmsSave' { Save-VM -VM $vm | Out-Null }
            'VmmsRestart' { Restart-VM -VM $vm -Confirm:$false | Out-Null }
            'VmmsRename' { Rename-VM -VM $vm -NewName (RequireName $a.Name) | Out-Null }
            'VmmsRemove' {
                if ([string]$vm.State -ne 'Off') { throw 'Shut down the virtual machine before deleting its configuration.' }
                Remove-VM -VM $vm -Confirm:$false
                $selected = $null
            }
            'VmmsAutomaticActions' {
                if ($a.StartAction -notin @('Nothing','StartIfRunning','Start') -or $a.StopAction -notin @('TurnOff','Save','ShutDown')) { throw 'Invalid automatic VM action.' }
                $delay = [int]$a.Delay
                if ($delay -lt 0) { throw 'Invalid automatic start delay.' }
                Set-VM -VM $vm -AutomaticStartAction $a.StartAction -AutomaticStartDelay $delay -AutomaticStopAction $a.StopAction -Confirm:$false | Out-Null
            }
            'VmmsCheckpointPolicy' {
                if ($a.Type -notin @('Disabled','Standard','Production','ProductionOnly') -or $a.Enabled -isnot [bool]) { throw 'Invalid checkpoint policy.' }
                if ($a.Type -eq 'Disabled' -and $a.Enabled) { throw 'Automatic checkpoints require checkpoints to be enabled.' }
                Set-VM -VM $vm -CheckpointType $a.Type -AutomaticCheckpointsEnabled $a.Enabled -Confirm:$false | Out-Null
            }
            'VmmsDeleteSavedState' {
                if ([string]$vm.State -ne 'Saved') { throw 'The virtual machine does not have a saved state.' }
                Remove-VMSavedState -VM $vm -Confirm:$false | Out-Null
            }
            'VmmsCheckpointRename' {
                Rename-VMSnapshot -VMSnapshot (Get-SelectedCheckpoint $vm $a.CheckpointId) -NewName (RequireName $a.Name) -Confirm:$false | Out-Null
            }
            'VmmsCheckpointExport' {
                Export-VMSnapshot -VMSnapshot (Get-SelectedCheckpoint $vm $a.CheckpointId) -Path (RequireDirectory $a.Path) | Out-Null
            }
            'VmmsLocalKeyProtector' {
                if ($vm.Generation -ne 2 -or [string]$vm.State -ne 'Off') { throw 'Shut down the Generation 2 VM before provisioning a key protector.' }
                if (([byte[]](Get-VMKeyProtector -VM $vm)).Length -gt 0) { throw 'A key protector is already configured. It will not be replaced.' }
                Set-VMKeyProtector -VM $vm -NewLocalKeyProtector -Confirm:$false | Out-Null
            }
            'VmmsTpmEnable' {
                if ($vm.Generation -ne 2 -or [string]$vm.State -ne 'Off') { throw 'Shut down the Generation 2 VM before enabling TPM.' }
                if (([byte[]](Get-VMKeyProtector -VM $vm)).Length -eq 0) { throw 'Provision a key protector before enabling TPM.' }
                Enable-VMTPM -VM $vm -Confirm:$false | Out-Null
            }
            'VmmsTpmDisable' {
                if ($vm.Generation -ne 2 -or [string]$vm.State -ne 'Off') { throw 'Shut down the Generation 2 VM before disabling TPM.' }
                Disable-VMTPM -VM $vm -Confirm:$false | Out-Null
            }
            'VmmsCheckpointCreate' { Checkpoint-VM -VM $vm -SnapshotName (RequireName $a.Name) | Out-Null }
            'VmmsCheckpointRestore' { Restore-VMSnapshot -VMSnapshot (Get-SelectedCheckpoint $vm $a.CheckpointId) -Confirm:$false | Out-Null }
            'VmmsCheckpointRemove' { Remove-VMSnapshot -VMSnapshot (Get-SelectedCheckpoint $vm $a.CheckpointId) -Confirm:$false | Out-Null }
            'VmmsCheckpointRemoveTree' {
                $snapshot = Get-SelectedCheckpoint $vm $a.CheckpointId
                # VMMS owns AVHD(X) merging and recovery. Never unlink backing
                # files or rewrite parent locators from the presentation layer.
                Remove-VMSnapshot -VMSnapshot $snapshot -IncludeAllChildSnapshots -Confirm:$false | Out-Null
                $result.CheckpointRemoval = @{IncludesDescendants=$true;MergeOwner='VMMS'}
            }
            'VmmsExport' { Export-VM -VM $vm -Path (RequireDirectory $a.Path) | Out-Null }
            'VmmsMoveStorage' { Move-VMStorage -VM $vm -DestinationStoragePath (RequireDirectory $a.Path) -Confirm:$false | Out-Null }
            'VmmsSetProcessor' {
                $count = [int]$a.Count
                if ($count -lt 1 -or $count -gt 2048) { throw 'Invalid virtual processor count.' }
                Set-VMProcessor -VM $vm -Count $count -Confirm:$false | Out-Null
            }
            'VmmsSetMemory' {
                $memory = [long]$a.MemoryMiB
                if ($memory -lt 32 -or $memory -gt 16777216) { throw 'Invalid startup memory.' }
                Set-VMMemory -VM $vm -StartupBytes ($memory*1MB) -Confirm:$false | Out-Null
            }
            'VmmsDynamicMemory' {
                $min = [long]$a.MinimumMiB; $startup = [long]$a.MemoryMiB; $max = [long]$a.MaximumMiB
                $buffer = [int]$a.Buffer; $priority = [int]$a.Priority
                if ($min -lt 32 -or $min -gt $startup -or $startup -gt $max -or $max -gt 16777216 -or $buffer -lt 5 -or $buffer -gt 2000 -or $priority -lt 0 -or $priority -gt 100) { throw 'Invalid dynamic memory configuration.' }
                Set-VMMemory -VM $vm -DynamicMemoryEnabled $true -MinimumBytes ($min*1MB) -StartupBytes ($startup*1MB) -MaximumBytes ($max*1MB) -Buffer $buffer -Priority $priority -Confirm:$false | Out-Null
            }
            'VmmsStaticMemory' {
                $memory = [long]$a.MemoryMiB
                if ($memory -lt 32 -or $memory -gt 16777216) { throw 'Invalid startup memory.' }
                Set-VMMemory -VM $vm -DynamicMemoryEnabled $false -StartupBytes ($memory*1MB) -Confirm:$false | Out-Null
            }
            'VmmsMigrate' {
                $destination = RequireHost $a.Host
                $parameters = @{VM=$vm; DestinationHost=$destination; Confirm=$false}
                if ($a.Path) {
)PS"
        LR"PS(                    $parameters.IncludeStorage = $true
                    $parameters.DestinationStoragePath = RequireRemotePath $a.Path
                }
                Move-VM @parameters | Out-Null
                $result.MigratedTo = $destination
                $result.MigratedId = $selected
                $selected = $null
            }
            'VmmsReplicationEnable' {
                $destination = RequireHost $a.Host
                $port = [int]$a.Port; $frequency = [int]$a.Frequency; $history = [int]$a.RecoveryHistory
                if ($port -lt 1 -or $port -gt 65535 -or $frequency -notin @(30,300,900) -or $history -lt 0 -or $history -gt 24 -or $a.Authentication -notin @('Kerberos','Certificate')) { throw 'Invalid replica configuration.' }
                $parameters = @{VM=$vm; ReplicaServerName=$destination; ReplicaServerPort=$port; AuthenticationType=$a.Authentication; ReplicationFrequencySec=$frequency; RecoveryHistory=$history; CompressionEnabled=[bool]$a.Compression; Confirm=$false}
                if ($a.Authentication -eq 'Certificate') {
                    $thumbprint = ([string]$a.Thumbprint) -replace '\s',''
                    if ($thumbprint -notmatch '^[0-9A-Fa-f]{40}$') { throw 'Specify a valid certificate thumbprint.' }
                    $parameters.CertificateThumbprint = $thumbprint
                }
                Enable-VMReplication @parameters | Out-Null
            }
            'VmmsReplicationStart' { Start-VMInitialReplication -VM $vm -Confirm:$false | Out-Null }
            'VmmsReplicationSuspend' { Suspend-VMReplication -VM $vm -Confirm:$false | Out-Null }
            'VmmsReplicationResume' { Resume-VMReplication -VM $vm -Confirm:$false | Out-Null }
            'VmmsReplicationRemove' { Remove-VMReplication -VM $vm -Confirm:$false | Out-Null }
            'VmmsCpuPolicy' {
                $reserve = [int]$a.Reserve; $maximum = [int]$a.Maximum; $weight = [int]$a.Weight
                if ($reserve -lt 0 -or $maximum -gt 100 -or $maximum -lt $reserve -or $weight -lt 1 -or $weight -gt 10000) { throw 'Invalid processor allocation.' }
                Set-VMProcessor -VM $vm -Reserve $reserve -Maximum $maximum -RelativeWeight $weight -ExposeVirtualizationExtensions ([bool]$a.Nested) -Confirm:$false | Out-Null
            }
            'VmmsNumaProcessor' {
                if ($vm.State -ne 'Off') { throw 'Shut down the VM before changing virtual NUMA topology.' }
                if ((Get-VMMemory -VM $vm).DynamicMemoryEnabled) { throw 'Virtual NUMA topology requires static VM memory.' }
                $node = [int]$a.MaximumCountPerNumaNode; $socket = [int]$a.MaximumCountPerNumaSocket
                if ($node -lt 1 -or $node -gt 2048 -or $socket -lt 1 -or $socket -gt 2048) { throw 'NUMA processor and socket limits must be between 1 and 2048.' }
                Set-VMProcessor -VM $vm -MaximumCountPerNumaNode $node -MaximumCountPerNumaSocket $socket -Confirm:$false | Out-Null
            }
            'VmmsNumaMemory' {
                if ($vm.State -ne 'Off') { throw 'Shut down the VM before changing the virtual NUMA memory limit.' }
                if ((Get-VMMemory -VM $vm).DynamicMemoryEnabled) { throw 'Virtual NUMA memory topology requires static VM memory.' }
                $memoryMiB = [uint64]$a.MemoryMiB
                if ($memoryMiB -lt 32 -or $memoryMiB -gt 16777216) { throw 'The virtual NUMA memory limit is out of range.' }
                Set-VMMemory -VM $vm -MaximumAmountPerNumaNodeBytes ([int64]($memoryMiB * 1MB)) -Confirm:$false | Out-Null
            }
)PS"
        LR"PS(            'VmmsGpuAdd' {
                if ([string]$vm.State -ne 'Off') { throw 'Shut down the virtual machine before adding a GPU partition adapter.' }
                $command = Get-Command Add-VMGpuPartitionAdapter -ErrorAction Stop
                $parameters = Get-GpuQuotaParameters $a.Quotas $null
                $parameters.VM = $vm
                $parameters.Confirm = $false
                if ($a.GpuId -ne 'auto') {
                    if (!$command.Parameters.ContainsKey('InstancePath')) { throw 'This Hyper-V version does not support selecting a physical GPU.' }
                    $source = @(Get-PartitionableGpuSources | Where-Object { $_.Name -eq [string]$a.GpuId })
                    if ($source.Count -ne 1) { throw 'The selected partitionable GPU is no longer available.' }
                    $parameters.InstancePath = [string]$source[0].Name
                }
                Add-VMGpuPartitionAdapter @parameters | Out-Null
            }
            'VmmsGpuRemove' {
                if ([string]$vm.State -ne 'Off') { throw 'Shut down the virtual machine before removing a GPU partition adapter.' }
                $gpu = Select-Device @(Get-VMGpuPartitionAdapter -VM $vm) $a.DeviceId Gpu
                Remove-VMGpuPartitionAdapter -VMGpuPartitionAdapter $gpu -Confirm:$false | Out-Null
            }
            'VmmsGpuQuotas' {
                if ([string]$vm.State -ne 'Off') { throw 'Shut down the virtual machine before changing GPU quotas.' }
                $gpu = Select-Device @(Get-VMGpuPartitionAdapter -VM $vm) $a.DeviceId Gpu
                $parameters = Get-GpuQuotaParameters $a.Quotas $gpu
                if (!$parameters.Count) { throw 'Specify at least one GPU quota to change.' }
                $parameters.VMGpuPartitionAdapter = $gpu
                $parameters.Confirm = $false
                Set-VMGpuPartitionAdapter @parameters | Out-Null
            }
            'VmmsDiskAttach' {
                RequireSlot $vm $a.ControllerType ([int]$a.ControllerNumber) ([int]$a.ControllerLocation)
                Add-VMHardDiskDrive -VM $vm -ControllerType $a.ControllerType -ControllerNumber ([int]$a.ControllerNumber) -ControllerLocation ([int]$a.ControllerLocation) -Path (RequireMedia $a.Path @('.vhd','.vhdx','.avhd','.avhdx')) -Confirm:$false | Out-Null
            }
            'VmmsPhysicalDiskAttach' {
                if ($vm.State -ne 'Off') { throw 'Shut down the VM before attaching a physical disk.' }
                RequireSlot $vm $a.ControllerType ([int]$a.ControllerNumber) ([int]$a.ControllerLocation)
                $uniqueId = [string]$a.DiskUniqueId
                if (!$uniqueId -or $uniqueId.Length -gt 4096) { throw 'Select a physical disk from the inspected inventory.' }
                $disks = @(Get-Disk -ErrorAction Stop | Where-Object { [string]$_.UniqueId -ceq $uniqueId })
                if ($disks.Count -ne 1) { throw 'The selected physical disk is missing or ambiguous. Inspect again.' }
                $disk = $disks[0]
                if (!$disk.IsOffline -or $disk.IsBoot -or $disk.IsSystem) { throw 'Only an already offline non-system, non-boot disk can be passed through.' }
                if (@(Get-VM | Get-VMHardDiskDrive | Where-Object { [string]::IsNullOrEmpty($_.Path) -and $_.DiskNumber -eq $disk.Number }).Count) {
                    throw 'This physical disk is already assigned to a VM.'
                }
                # Never change host disk online state, partitioning, formatting,
                # drive letters or mount points as a side effect of attachment.
                Add-VMHardDiskDrive -VM $vm -ControllerType $a.ControllerType -ControllerNumber ([int]$a.ControllerNumber) -ControllerLocation ([int]$a.ControllerLocation) -DiskNumber $disk.Number -Confirm:$false | Out-Null
            }
)PS"
        LR"PS(            'VmmsDdaAttach' {
                if ($vm.State -ne 'Off') { throw 'Shut down the VM before assigning a PCI device.' }
                if ((Get-VMMemory -VM $vm).DynamicMemoryEnabled) { throw 'Discrete Device Assignment requires static VM memory.' }
                if ($vm.AutomaticStopAction -ne 'TurnOff') { throw 'Set the VM automatic stop action to TurnOff before using DDA; saved state is unsupported.' }
                $location = [string]$a.LocationPath
                if (!$location -or $location.Length -gt 4096) { throw 'Select a prepared assignable device from the inventory.' }
                $devices = @(Get-VMHostAssignableDevice -ErrorAction Stop | Where-Object { [string]$_.LocationPath -ceq $location })
                if ($devices.Count -ne 1) { throw 'The selected prepared device is missing or ambiguous. Inspect again.' }
                # Host device preparation is a separate explicit administrative
                # operation. Do not disable/dismount a host NIC, disk or GPU here.
                Add-VMAssignableDevice -VM $vm -LocationPath $devices[0].LocationPath -Confirm:$false | Out-Null
            }
            'VmmsDdaRemove' {
                if ($vm.State -ne 'Off') { throw 'Shut down the VM before removing an assigned PCI device.' }
                $id = [string]$a.DeviceId
                if (!$id.StartsWith('Dda:',[StringComparison]::Ordinal)) { throw 'Select an assigned PCI device.' }
                $devices = @(Get-VMAssignableDevice -VM $vm -ErrorAction Stop | Where-Object { [string]$_.LocationPath -ceq $id.Substring(4) })
                if ($devices.Count -ne 1) { throw 'The selected assigned device is missing or ambiguous.' }
                Remove-VMAssignableDevice -VMAssignableDevice $devices[0] -Confirm:$false | Out-Null
                # Removing assignment does not automatically remount hardware
                # into the host or enable its PnP device.
            }
            'VmmsDiskDetach' {
                Remove-VMHardDiskDrive -VMHardDiskDrive (Select-Device @(Get-VMHardDiskDrive -VM $vm) $a.DeviceId Disk) -Confirm:$false | Out-Null
            }
            'VmmsDiskQoS' {
                $minimum = [uint64]$a.MinimumIOPS; $maximum = [uint64]$a.MaximumIOPS
                if ($maximum -ne 0 -and $minimum -gt $maximum) { throw 'Minimum IOPS exceeds maximum IOPS.' }
                Set-VMHardDiskDrive -VMHardDiskDrive (Select-Device @(Get-VMHardDiskDrive -VM $vm) $a.DeviceId Disk) -MinimumIOPS $minimum -MaximumIOPS $maximum -Confirm:$false | Out-Null
            }
            'VmmsDvdAdd' {
                $type = if ($vm.Generation -eq 1) {'IDE'} else {'SCSI'}
                RequireSlot $vm $type ([int]$a.ControllerNumber) ([int]$a.ControllerLocation)
                $p = @{VM=$vm;ControllerNumber=[int]$a.ControllerNumber;ControllerLocation=[int]$a.ControllerLocation;Confirm=$false}
                if ($a.Path) { $p.Path = RequireMedia $a.Path @('.iso') }
                Add-VMDvdDrive @p | Out-Null
            }
            'VmmsDvdMount' {
                $path = if ($a.Path) { RequireMedia $a.Path @('.iso') } else { $null }
                Set-VMDvdDrive -VMDvdDrive (Select-Device @(Get-VMDvdDrive -VM $vm) $a.DeviceId Dvd) -Path $path -Confirm:$false | Out-Null
            }
)PS"
        LR"PS(            'VmmsDvdRemove' {
                Remove-VMDvdDrive -VMDvdDrive (Select-Device @(Get-VMDvdDrive -VM $vm) $a.DeviceId Dvd) -Confirm:$false | Out-Null
            }
            'VmmsNicAdd' {
                $name = RequireName $a.Name
                if (@(Get-VMNetworkAdapter -VM $vm | Where-Object Name -eq $name).Count) { throw 'A network adapter with that name already exists.' }
                Add-VMNetworkAdapter -VM $vm -Name $name -DynamicMacAddress -Confirm:$false | Out-Null
            }
            'VmmsNicRemove' { Remove-VMNetworkAdapter -VMNetworkAdapter (Select-Device @(Get-VMNetworkAdapter -VM $vm) $a.DeviceId Nic) -Confirm:$false | Out-Null }
            'VmmsNicConnect' {
                $switch = @(Get-VMSwitch -Id ([guid]$a.SwitchId))
                if ($switch.Count -ne 1) { throw 'The selected switch is no longer available.' }
                Connect-VMNetworkAdapter -VMNetworkAdapter (Select-Device @(Get-VMNetworkAdapter -VM $vm) $a.DeviceId Nic) -VMSwitch $switch[0] -Confirm:$false | Out-Null
            }
            'VmmsNicDisconnect' { Disconnect-VMNetworkAdapter -VMNetworkAdapter (Select-Device @(Get-VMNetworkAdapter -VM $vm) $a.DeviceId Nic) -Confirm:$false | Out-Null }
            'VmmsNicRename' {
                $nic = Select-Device @(Get-VMNetworkAdapter -VM $vm) $a.DeviceId Nic
                Rename-VMNetworkAdapter -VMNetworkAdapter $nic -NewName (RequireName $a.Name) -Confirm:$false | Out-Null
            }
            'VmmsNicMac' {
                $nic = Select-Device @(Get-VMNetworkAdapter -VM $vm) $a.DeviceId Nic
                $mac = ([string]$a.Mac) -replace '[:-]',''
                if (!$mac) { Set-VMNetworkAdapter -VMNetworkAdapter $nic -DynamicMacAddress -Confirm:$false | Out-Null }
                else {
                    if ($mac -notmatch '^[0-9a-fA-F]{12}$' -or $mac -eq '000000000000' -or ([Convert]::ToInt32($mac.Substring(0,2),16) -band 1)) { throw 'Specify a nonzero unicast MAC address.' }
                    Set-VMNetworkAdapter -VMNetworkAdapter $nic -StaticMacAddress $mac -Confirm:$false | Out-Null
                }
            }
            'VmmsNicVlan' {
                $nic = Select-Device @(Get-VMNetworkAdapter -VM $vm) $a.DeviceId Nic
                $vlan = [int]$a.Vlan
                if ($vlan -lt 0 -or $vlan -gt 4094) { throw 'Invalid VLAN ID.' }
                if ($vlan -eq 0) { Set-VMNetworkAdapterVlan -VMNetworkAdapter $nic -Untagged -Confirm:$false | Out-Null }
                else { Set-VMNetworkAdapterVlan -VMNetworkAdapter $nic -Access -VlanId $vlan -Confirm:$false | Out-Null }
            }
            'VmmsNicGuard' {
                $nic = Select-Device @(Get-VMNetworkAdapter -VM $vm) $a.DeviceId Nic
                $dhcp = if ($a.DhcpGuard) {'On'} else {'Off'}
                $router = if ($a.RouterGuard) {'On'} else {'Off'}
                $spoof = if ($a.Spoofing) {'On'} else {'Off'}
                Set-VMNetworkAdapter -VMNetworkAdapter $nic -DhcpGuard $dhcp -RouterGuard $router -MacAddressSpoofing $spoof -Confirm:$false | Out-Null
            }
            'VmmsIntegration' {
                $service = Select-Device @(Get-VMIntegrationService -VM $vm) $a.DeviceId Service
                if ($a.Enabled) { Enable-VMIntegrationService -VMIntegrationService $service -Confirm:$false | Out-Null }
                else { Disable-VMIntegrationService -VMIntegrationService $service -Confirm:$false | Out-Null }
            }
            'VmmsSecureBoot' {
                if ($vm.Generation -ne 2) { throw 'Secure Boot requires a Generation 2 VM.' }
                if ($a.Template -notin @('MicrosoftWindows','MicrosoftUEFICertificateAuthority','OpenSourceShieldedVM')) { throw 'Invalid Secure Boot template.' }
                $enabled = if ($a.Enabled) {'On'} else {'Off'}
                Set-VMFirmware -VM $vm -EnableSecureBoot $enabled -SecureBootTemplate $a.Template -Confirm:$false | Out-Null
            }
            default { throw 'Unsupported Hyper-V management operation.' }
        }
    }
    $result.Items = @(Get-VM | ForEach-Object { VmInfo $_ })
    $result.SelectedId = $selected
    $result.Details = $null
    if ($selected) {
        try { $result.Details = VmDetails (Get-SelectedVM $selected) }
        catch {
            # The requested operation may have succeeded even if a later read fails.
            $result.RefreshError = $_.Exception.Message
        }
    }
    [Console]::WriteLine((ConvertTo-Json -InputObject $result -Depth 12 -Compress))
    exit 0
} catch {
    [Console]::Error.WriteLine($_.Exception.Message)
    exit 1
}
)PS";
}

namespace
{
    std::string RunHostScript(std::wstring const& Script, DWORD Timeout, bool BoundLifetime = false)
    {
        auto Encoded = EncodeHostCommand(Script.data(), Script.size() * sizeof(wchar_t));
        constexpr wchar_t Bootstrap[] =
            L"$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue';$WarningPreference='SilentlyContinue';"
            L"[Console]::OutputEncoding=[Text.UTF8Encoding]::new($false);"
            L"try{$scriptText=[Text.Encoding]::Unicode.GetString([Convert]::FromBase64String([Console]::In.ReadToEnd()));"
            L"& ([ScriptBlock]::Create($scriptText));exit ([int]$LASTEXITCODE)}"
            L"catch{[Console]::Error.WriteLine($_.Exception.Message);exit 1}";
        std::wstring Command = L"powershell.exe -NoLogo -NoProfile -NonInteractive -EncodedCommand ";
        Command += EncodeHostCommand(Bootstrap, (ARRAYSIZE(Bootstrap) - 1) * sizeof(wchar_t));
        wchar_t System[MAX_PATH]{}, Temp[MAX_PATH]{}, Name[40]{};
        auto N = ::GetSystemDirectoryW(System, ARRAYSIZE(System));
        if (!N || N >= ARRAYSIZE(System)) winrt::throw_last_error();
        N = ::GetTempPathW(ARRAYSIZE(Temp), Temp);
        if (!N || N >= ARRAYSIZE(Temp)) winrt::throw_last_error();
        GUID Id{};
        winrt::check_hresult(::CoCreateGuid(&Id));
        winrt::check_bool(::StringFromGUID2(Id, Name, ARRAYSIZE(Name)) != 0);
        std::wstring Exe = std::wstring(System) + L"\\WindowsPowerShell\\v1.0\\powershell.exe";
        std::wstring File = std::wstring(Temp) + L"NanaBox-" + Name + L".log";
        SECURITY_ATTRIBUTES Security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        HANDLE RawOutput = ::CreateFileW(File.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE,
            &Security, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (RawOutput == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        winrt::handle Output(RawOutput);
        std::wstring ErrorFile = std::wstring(Temp) + L"NanaBox-" + Name + L".error";
        HANDLE RawError = ::CreateFileW(ErrorFile.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE,
            &Security, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (RawError == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        winrt::handle ErrorOutput(RawError);
        std::wstring InputFile = std::wstring(Temp) + L"NanaBox-" + Name + L".input";
        HANDLE RawInput = ::CreateFileW(InputFile.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE,
            &Security, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (RawInput == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        winrt::handle Input(RawInput);
        // The encoded script consists entirely of ASCII base64 characters.
        // Keep the process command line independent of the payload length.
        std::string Bytes = winrt::to_string(winrt::hstring(Encoded));
        DWORD Written = 0;
        winrt::check_bool(::WriteFile(Input.get(), Bytes.data(), static_cast<DWORD>(Bytes.size()), &Written, nullptr));
        if (Written != Bytes.size()) winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT));
        LARGE_INTEGER Beginning{};
        winrt::check_bool(::SetFilePointerEx(Input.get(), Beginning, nullptr, FILE_BEGIN));

        // Port-policy helpers cannot outlive their owner. Host switch actions
        // deliberately keep their independent recovery watchdogs outside this job.
        winrt::handle Job;
        if (BoundLifetime)
        {
            Job.attach(::CreateJobObjectW(nullptr, nullptr));
            winrt::check_pointer(Job.get());
            JOBOBJECT_EXTENDED_LIMIT_INFORMATION Limits{};
            Limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
            winrt::check_bool(::SetInformationJobObject(Job.get(), JobObjectExtendedLimitInformation, &Limits, sizeof(Limits)));
        }
        DWORD AttributeCount = BoundLifetime ? 2 : 1;
        SIZE_T AttributeSize = 0;
        ::InitializeProcThreadAttributeList(nullptr, AttributeCount, 0, &AttributeSize);
        if (!AttributeSize) winrt::throw_last_error();
        auto Attributes = std::make_unique<BYTE[]>(AttributeSize);
        auto AttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(Attributes.get());
        winrt::check_bool(::InitializeProcThreadAttributeList(AttributeList, AttributeCount, 0, &AttributeSize));
        std::unique_ptr<std::remove_pointer_t<LPPROC_THREAD_ATTRIBUTE_LIST>, decltype(&::DeleteProcThreadAttributeList)>
            DeleteAttributes(AttributeList, &::DeleteProcThreadAttributeList);
        HANDLE Inherited[] = {Input.get(), Output.get(), ErrorOutput.get()};
        winrt::check_bool(::UpdateProcThreadAttribute(AttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
            Inherited, sizeof(Inherited), nullptr, nullptr));
        HANDLE Jobs[]{Job.get()};
        if (BoundLifetime)
            winrt::check_bool(::UpdateProcThreadAttribute(AttributeList, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
                Jobs, sizeof(Jobs), nullptr, nullptr));

        STARTUPINFOEXW Startup{};
        Startup.StartupInfo.cb = sizeof(Startup);
        Startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        Startup.StartupInfo.hStdOutput = Output.get();
        Startup.StartupInfo.hStdError = ErrorOutput.get();
        Startup.StartupInfo.hStdInput = Input.get();
        Startup.lpAttributeList = AttributeList;
        PROCESS_INFORMATION Process{};
        winrt::check_bool(::CreateProcessW(Exe.c_str(), Command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
            nullptr, nullptr, &Startup.StartupInfo, &Process));
        winrt::handle Child(Process.hProcess), Thread(Process.hThread);
        DWORD Wait = ::WaitForSingleObject(Child.get(), Timeout);
        if (Wait == WAIT_TIMEOUT)
        {
            ::TerminateProcess(Child.get(), ERROR_TIMEOUT);
            ::WaitForSingleObject(Child.get(), 5000);
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT), L"Host management timed out. Refresh the affected resources before retrying.");
        }
        if (Wait != WAIT_OBJECT_0) winrt::throw_last_error();
        DWORD Exit = 0;
        winrt::check_bool(::GetExitCodeProcess(Child.get(), &Exit));
        auto ReadOutput = [](HANDLE FileHandle)
        {
            LARGE_INTEGER Size{}, Start{};
            winrt::check_bool(::GetFileSizeEx(FileHandle, &Size));
            if (Size.QuadPart < 0 || Size.QuadPart > 4 * 1024 * 1024) throw winrt::hresult_error(E_UNEXPECTED);
            winrt::check_bool(::SetFilePointerEx(FileHandle, Start, nullptr, FILE_BEGIN));
            std::string Result(static_cast<size_t>(Size.QuadPart), '\0');
            DWORD Read = 0;
            if (!Result.empty())
                winrt::check_bool(::ReadFile(FileHandle, Result.data(), static_cast<DWORD>(Result.size()), &Read, nullptr));
            Result.resize(Read);
            return Result;
        };
        auto Result = ReadOutput(Output.get());
        if (Exit != 0)
        {
            auto Error = ReadOutput(ErrorOutput.get());
            if (Error.empty()) Error = Result;
            if (Error.empty()) Error = "Host management exited with code " + std::to_string(Exit);
            throw winrt::hresult_error(E_FAIL, winrt::to_hstring(Error));
        }
        return Result;
    }
}

void NanaBox::ConfigureOwnedEndpointPort(winrt::guid const& EndpointId, std::string const& Owner,
    winrt::hstring const& Settings)
{
    auto Policy = NanaBox::ToNetworkPortSettings(nlohmann::json::parse(winrt::to_string(Settings)));
    auto Endpoint = NanaBox::HcnOpenOwnedEndpoint(EndpointId, Owner);
    if (!Endpoint) throw winrt::hresult_error(HCN_E_ENDPOINT_NOT_FOUND);
    auto PortName = "NanaBox.Endpoint." + winrt::to_string(::FromGuid(EndpointId));
    auto Properties = nlohmann::json::parse(winrt::to_string(NanaBox::HcnQueryEndpointProperties(Endpoint)));
    if (Properties.value("Name", "") != PortName)
        throw winrt::hresult_access_denied(L"The endpoint does not have its expected owned port identity.");
    auto Payload = nlohmann::json{{"PortName", PortName}, {"Settings", NanaBox::FromNetworkPortSettings(Policy)}}.dump();
    std::wstring Script = L"$a=ConvertFrom-Json ([Text.Encoding]::UTF8.GetString([Convert]::FromBase64String('";
    Script += EncodeHostCommand(Payload.data(), Payload.size());
    Script += L"')));";
    Script += LR"NBPORT(
$ErrorActionPreference='Stop'
$namespace='root\virtualization\v2'
$queryOptions=[System.Management.EnumerationOptions]::new()
$queryOptions.Timeout=[TimeSpan]::FromSeconds(8)
$queryOptions.ReturnImmediately=$false
function Get-PortWmi([string]$Class,[string]$Filter=''){
    $query='SELECT * FROM '+$Class
    if($Filter){$query+=' WHERE '+$Filter}
    $searcher=[System.Management.ManagementObjectSearcher]::new($namespace,$query,$queryOptions)
    try{return @($searcher.Get())}finally{$searcher.Dispose()}
}
function Get-PortRelated($Object,[string]$Class){
    return @($Object.GetRelated($Class,$null,$null,$null,$null,$null,$false,$queryOptions))
}
$service=@(Get-PortWmi 'Msvm_VirtualEthernetSwitchManagementService')
if($service.Count -ne 1){throw 'The switch management service is not available.'}
$service=$service[0]
$ports=@(Get-PortWmi 'Msvm_EthernetSwitchPort' ("ElementName='"+$a.PortName+"'"))
if($ports.Count -ne 1){throw 'The exact owned endpoint switch port is not available yet.'}
$allocations=@(Get-PortRelated $ports[0] 'Msvm_EthernetPortAllocationSettingData')
if($allocations.Count -ne 1){throw 'The owned endpoint has no unique port allocation.'}
$allocation=$allocations[0]
function Invoke-PortFeature([string]$Method,[string[]]$Features){
    $parameters=$service.GetMethodParameters($Method)
    $parameters['FeatureSettings']=$Features
    if($Method -eq 'AddFeatureSettings'){$parameters['AffectedConfiguration']=$allocation.__PATH}
    $invokeOptions=[System.Management.InvokeMethodOptions]::new()
    $invokeOptions.Timeout=[TimeSpan]::FromSeconds(8)
    $result=$service.InvokeMethod($Method,$parameters,$invokeOptions)
    if([uint32]$result.ReturnValue -eq 4096){
        $deadline=[DateTime]::UtcNow.AddSeconds(20)
        $job=[wmi]$result.Job
        $job.Options.Timeout=[TimeSpan]::FromSeconds(8)
        do{$job.Get();if([int]$job.JobState -in 7,8,9,10){break};Start-Sleep -Milliseconds 100}while([DateTime]::UtcNow -lt $deadline)
        if([int]$job.JobState -ne 7 -or [uint32]$job.ErrorCode -ne 0){throw ('Switch port feature job failed ('+$Method+', state='+$job.JobState+', code='+$job.ErrorCode+'): '+$job.ErrorDescription)}
    }elseif([uint32]$result.ReturnValue -ne 0){throw ('Switch port feature operation failed: '+$result.ReturnValue)}
}
$mirror=if($a.Settings.PortMirroring -eq 'Source'){2}elseif($a.Settings.PortMirroring -eq 'Destination'){1}else{0}
$wanted=[ordered]@{
    Msvm_EthernetSwitchPortSecuritySettingData=@{
        AllowMacSpoofing=[bool]$a.Settings.AllowMacSpoofing
        EnableDhcpGuard=(-not [bool]$a.Settings.AllowDhcpServer)
        EnableRouterGuard=[bool]$a.Settings.RouterGuard
        MonitorMode=[byte]$mirror
        AllowTeaming=[bool]$a.Settings.AllowTeaming
    }
    Msvm_EthernetSwitchPortVlanSettingData=$(if($a.Settings.VlanId){@{OperationMode=[uint32]1;AccessVlanId=[uint16]$a.Settings.VlanId}}else{$null})
    Msvm_EthernetSwitchPortBandwidthSettingData=@{Reservation=[uint64]$a.Settings.MinimumBandwidth;Limit=[uint64]$a.Settings.MaximumBandwidth;Weight=[uint64]0}
    Msvm_EthernetSwitchPortOffloadSettingData=@{VMQOffloadWeight=[uint32]$(if($a.Settings.VmqEnabled){100}else{0});IPSecOffloadLimit=[uint32]$a.Settings.IpsecOffloadMaximumSecurityAssociation}
}
$changes=New-Object 'System.Collections.Generic.List[object]'
# Resolve every feature and property before changing any of them.
foreach($class in $wanted.Keys){
    $prior=@(Get-PortRelated $allocation $class)
    if($prior.Count -gt 1){throw ('Ambiguous existing switch port feature: '+$class)}
    $before=$null
    if($prior.Count){$feature=$prior[0];$before=$feature.GetText([System.Management.TextFormat]::CimDtd20)}
    if($null -eq $wanted[$class]){
        if($prior.Count){$changes.Add([pscustomobject]@{Class=$class;Before=$before;After=$null;Reference=$feature.__PATH;Attempted=$false})}
        continue
    }
    if(-not $prior.Count){$featureClass=[System.Management.ManagementClass]::new($namespace+':'+$class);$featureClass.Options.Timeout=[TimeSpan]::FromSeconds(8);$feature=$featureClass.CreateInstance()}
    foreach($key in $wanted[$class].Keys){
        if($null -eq $feature.Properties[$key]){throw ('This host does not expose switch port property '+$class+'.'+$key)}
        $feature[$key]=$wanted[$class][$key]
    }
    $changes.Add([pscustomobject]@{Class=$class;Before=$before;After=$feature.GetText([System.Management.TextFormat]::CimDtd20);Attempted=$false})
}
try{
    foreach($change in $changes){
        $change.Attempted=$true
        $method=if($null -eq $change.After){'RemoveFeatureSettings'}elseif($null -eq $change.Before){'AddFeatureSettings'}else{'ModifyFeatureSettings'}
        $argument=if($null -eq $change.After){$change.Reference}else{$change.After}
        try{Invoke-PortFeature $method ([string[]]@($argument))}
        catch{throw ($change.Class+': '+$_.Exception.Message)}
    }
    $readback=[ordered]@{}
    foreach($class in $wanted.Keys){
        $actual=@(Get-PortRelated $allocation $class)
        if($null -eq $wanted[$class]){
            if($actual.Count){throw ('Cannot verify untagged switch port: '+$class)}
            $readback[$class]=$null
            continue
        }
        if($actual.Count -ne 1){throw ('Cannot verify switch port feature '+$class)}
        $values=[ordered]@{}
        foreach($key in $wanted[$class].Keys){
            if($actual[0][$key] -ne $wanted[$class][$key]){throw ('Switch rejected setting '+$class+'.'+$key)}
            $values[$key]=$actual[0][$key]
        }
        $readback[$class]=$values
    }
    ConvertTo-Json -InputObject @{Success=$true;Features=$readback} -Depth 8 -Compress
}catch{
    $original=$_.Exception.Message
    $rollback=New-Object 'System.Collections.Generic.List[string]'
    for($index=$changes.Count-1;$index -ge 0;$index--){
        $change=$changes[$index];if(-not $change.Attempted){continue}
        try{
            if($null -ne $change.Before){
                $existing=@(Get-PortRelated $allocation $change.Class)
                if($existing.Count -gt 1){throw 'Ambiguous rollback feature'}
                $restore=if($existing.Count){'ModifyFeatureSettings'}else{'AddFeatureSettings'}
                Invoke-PortFeature $restore ([string[]]@($change.Before))
            }
            else{
                $created=@(Get-PortRelated $allocation $change.Class)
                if($created.Count -gt 1){throw 'Ambiguous rollback feature'}
                if($created.Count){Invoke-PortFeature 'RemoveFeatureSettings' ([string[]]@($created[0].__PATH))}
            }
        }catch{$rollback.Add($change.Class+': '+$_.Exception.Message)}
    }
    if($rollback.Count){$original+='; rollback: '+($rollback -join '; ')}
    throw $original
}
)NBPORT";
    auto Result = nlohmann::json::parse(RunHostScript(Script, 180000, true));
    if (!Result.value("Success", false)) throw winrt::hresult_error(E_FAIL, L"Switch port configuration was not verified.");
}

bool NanaBox::HostManagementSelfTest()
{
    // Exercise the same process, stdin, handle inheritance and UTF-8 output
    // used by both host management backends, beyond the Win32 command limit.
    std::wstring Script = L"$ErrorActionPreference='Stop';"
        L"[Console]::OutputEncoding=New-Object System.Text.UTF8Encoding($false);"
        L"$value='";
    Script.append(48000, L'x');
    Script += L"';[Console]::Error.WriteLine('diagnostic');[Console]::WriteLine((ConvertTo-Json -InputObject @{Length=$value.Length;Text=[string][char]0x6D4B} -Compress));exit 0";
    auto Result = nlohmann::json::parse(RunHostScript(Script, 30000, true));
    if (Result["Length"] != 48000 || Result["Text"] != winrt::to_string(winrt::hstring(L"\u6D4B")))
        return false;
    try { (void)RunHostScript(L"[Console]::Error.WriteLine('test failure');exit 7", 30000, true); }
    catch (winrt::hresult_error const& Error)
    {
        return std::wstring_view(Error.message().c_str()).find(L"test failure") != std::wstring_view::npos;
    }
    return false;
}


namespace
{
    using HcnJson = nlohmann::json;
    constexpr wchar_t ResourceRegistry[] = L"SOFTWARE\\NanaBox\\ManagedHcnResources";

    std::wstring HcnGuidName(GUID const& Id)
    {
        wchar_t Name[40]{};
        winrt::check_bool(::StringFromGUID2(Id, Name, ARRAYSIZE(Name)) != 0);
        return Name;
    }

    winrt::guid ResourceId(HcnJson const& Value)
    {
        auto Id = winrt::guid(Value.get<std::string>());
        if (Id == winrt::guid{}) throw winrt::hresult_invalid_argument(L"An object ID is required.");
        return Id;
    }

    bool RegisteredResource(std::string const& Kind, GUID const& Id)
    {
        wchar_t Value[32]{};
        DWORD Size = sizeof(Value);
        auto Status = ::RegGetValueW(HKEY_LOCAL_MACHINE, ResourceRegistry, HcnGuidName(Id).c_str(),
            RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, Value, &Size);
        if (Status == ERROR_FILE_NOT_FOUND || Status == ERROR_PATH_NOT_FOUND) return false;
        winrt::check_win32(Status);
        return winrt::to_string(winrt::hstring(Value)) == Kind;
    }

    struct RegistryKey
    {
        HKEY Value = nullptr;
        ~RegistryKey() { if (Value) ::RegCloseKey(Value); }
    };

    void RecordResource(std::string const& Kind, GUID const& Id)
    {
        RegistryKey Key;
        winrt::check_win32(::RegCreateKeyExW(HKEY_LOCAL_MACHINE, ResourceRegistry, 0, nullptr, 0,
            KEY_SET_VALUE | KEY_WOW64_64KEY, nullptr, &Key.Value, nullptr));
        auto Value = winrt::to_hstring(Kind);
        winrt::check_win32(::RegSetValueExW(Key.Value, HcnGuidName(Id).c_str(), 0, REG_SZ,
            reinterpret_cast<BYTE const*>(Value.c_str()), static_cast<DWORD>((Value.size() + 1) * sizeof(wchar_t))));
    }

    void ForgetResource(GUID const& Id)
    {
        RegistryKey Key;
        auto Status = ::RegOpenKeyExW(HKEY_LOCAL_MACHINE, ResourceRegistry, 0,
            KEY_SET_VALUE | KEY_WOW64_64KEY, &Key.Value);
        if (Status == ERROR_FILE_NOT_FOUND) return;
        winrt::check_win32(Status);
        Status = ::RegDeleteValueW(Key.Value, HcnGuidName(Id).c_str());
        if (Status != ERROR_FILE_NOT_FOUND) winrt::check_win32(Status);
    }

    void RequireManagedNetwork(winrt::guid const& Id)
    {
        auto Network = NanaBox::QueryHostNetwork(Id);
        if (!std::wstring_view(Network.Name.c_str()).starts_with(ManagedNetworkPrefix) ||
            (Network.Flags & NanaBox::HcnNetworkFlags::EnableFlowSteering))
            throw winrt::hresult_error(E_ACCESSDENIED, L"Select a NanaBox-managed non-mirrored network.");
    }

    struct HcnResourceApi
    {
        using Enumerate = HRESULT (WINAPI*)(PCWSTR, PWSTR*, PWSTR*);
        using Open = HRESULT (WINAPI*)(REFGUID, void**, PWSTR*);
        using Query = HRESULT (WINAPI*)(void*, PCWSTR, PWSTR*, PWSTR*);
        using Modify = HRESULT (WINAPI*)(void*, PCWSTR, PWSTR*);
        using Create = HRESULT (WINAPI*)(REFGUID, PCWSTR, void**, PWSTR*);
        using Delete = HRESULT (WINAPI*)(REFGUID, PWSTR*);
        using Close = HRESULT (WINAPI*)(void*);

        HMODULE Module = nullptr;
        std::string Suffix, Plural;

        explicit HcnResourceApi(std::string const& Kind)
        {
            if (Kind == "Network") { Suffix = "Network"; Plural = "Networks"; }
            else if (Kind == "Endpoint") { Suffix = "Endpoint"; Plural = "Endpoints"; }
            else if (Kind == "Namespace") { Suffix = "Namespace"; Plural = "Namespaces"; }
            else if (Kind == "LoadBalancer") { Suffix = "LoadBalancer"; Plural = "LoadBalancers"; }
            else if (Kind == "Route") { Suffix = "SdnRoute"; Plural = "SdnRoutes"; }
            else throw winrt::hresult_invalid_argument(L"Unknown HCN resource type.");
            Module = ::LoadLibraryExW(L"computenetwork.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            winrt::check_pointer(Module);
        }

        ~HcnResourceApi() { if (Module) ::FreeLibrary(Module); }
        HcnResourceApi(HcnResourceApi const&) = delete;
        HcnResourceApi& operator=(HcnResourceApi const&) = delete;

        template<typename T> T Import(std::string const& Name) const
        {
            auto Address = ::GetProcAddress(Module, Name.c_str());
            if (!Address) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND), winrt::to_hstring(Name));
            return reinterpret_cast<T>(Address);
        }

        struct Handle
        {
            Close Release;
            void* Value = nullptr;
            ~Handle() { if (Value) Release(Value); }
        };

        HcnJson Ids() const
        {
            winrt::cotaskmem_string Result, Error;
            auto Status = Import<Enumerate>("HcnEnumerate" + Plural)(nullptr, Result.put(), Error.put());
            ::CheckHcnCall(Status, Error);
            if (!Result) throw winrt::hresult_error(E_UNEXPECTED);
            auto Values = HcnJson::parse(winrt::to_string(winrt::hstring(Result.get())));
            if (!Values.is_array()) throw winrt::hresult_error(E_UNEXPECTED);
            return Values;
        }

        HcnJson Properties(winrt::guid const& Id) const
        {
            Handle Object{Import<Close>("HcnClose" + Suffix)};
            winrt::cotaskmem_string Result, Error;
            auto Status = Import<Open>("HcnOpen" + Suffix)(Id, &Object.Value, Error.put());
            ::CheckHcnCall(Status, Error);
            Error.close();
            Status = Import<Query>("HcnQuery" + Suffix + "Properties")(Object.Value, nullptr, Result.put(), Error.put());
            ::CheckHcnCall(Status, Error);
            if (!Result) throw winrt::hresult_error(E_UNEXPECTED);
            return HcnJson::parse(winrt::to_string(winrt::hstring(Result.get())));
        }

        void Apply(winrt::guid const& Id, HcnJson const& Data) const
        {
            Handle Object{Import<Close>("HcnClose" + Suffix)};
            winrt::cotaskmem_string Error;
            auto Status = Import<Open>("HcnOpen" + Suffix)(Id, &Object.Value, Error.put());
            ::CheckHcnCall(Status, Error);
            Error.close();
            Status = Import<Modify>("HcnModify" + Suffix)(Object.Value, winrt::to_hstring(Data.dump()).c_str(), Error.put());
            ::CheckHcnCall(Status, Error);
        }

        void Make(winrt::guid const& Id, HcnJson const& Data) const
        {
            Handle Object{Import<Close>("HcnClose" + Suffix)};
            winrt::cotaskmem_string Error;
            auto Status = Import<Create>("HcnCreate" + Suffix)(Id, winrt::to_hstring(Data.dump()).c_str(), &Object.Value, Error.put());
            ::CheckHcnCall(Status, Error);
        }

        void Remove(winrt::guid const& Id) const
        {
            winrt::cotaskmem_string Error;
            auto Status = Import<Delete>("HcnDelete" + Suffix)(Id, Error.put());
            ::CheckHcnCall(Status, Error);
        }
    };

    void CheckHcnKeyCase(HcnJson const& Data, unsigned Depth = 0)
    {
        if (Depth > 64) throw winrt::hresult_invalid_argument(L"HCN settings are nested too deeply.");
        if (Data.is_object())
        {
            std::set<std::wstring> Keys;
            for (auto It = Data.begin(); It != Data.end(); ++It)
            {
                auto WideKey = winrt::to_hstring(It.key());
                std::wstring Key(WideKey.c_str(), WideKey.size());
                if (!Key.empty()) ::CharLowerBuffW(Key.data(), static_cast<DWORD>(Key.size()));
                if (!Keys.insert(Key).second)
                    throw winrt::hresult_invalid_argument(L"HCN settings must not repeat a property with different casing.");
                CheckHcnKeyCase(*It, Depth + 1);
            }
        }
        else if (Data.is_array())
            for (auto const& Item : Data) CheckHcnKeyCase(Item, Depth + 1);
    }

    void CheckResourceSettings(HcnJson const& Data)
    {
        if (!Data.is_object() || Data.dump().size() > 1024 * 1024)
            throw winrt::hresult_invalid_argument(L"Supply a JSON object smaller than 1 MiB.");
        CheckHcnKeyCase(Data);
        for (auto It = Data.begin(); It != Data.end(); ++It)
        {
            auto Key = winrt::to_hstring(It.key());
            if (_wcsicmp(Key.c_str(), L"ID") == 0 || _wcsicmp(Key.c_str(), L"Owner") == 0)
                throw winrt::hresult_invalid_argument(L"Resource ID and owner are assigned by NanaBox.");
        }
    }

    void CheckEndpointReferences(HcnJson const& Data)
    {
        // Load balancers and routes must only reference endpoints created
        // by this resource manager, not VM adapters or system endpoints.
        if (!Data.contains("HostComputeEndpoints") || !Data["HostComputeEndpoints"].is_array() ||
            Data["HostComputeEndpoints"].empty())
            throw winrt::hresult_invalid_argument(L"HostComputeEndpoints must contain managed endpoint IDs.");
        for (auto const& Value : Data["HostComputeEndpoints"])
            if (!RegisteredResource("Endpoint", ResourceId(Value)))
                throw winrt::hresult_error(E_ACCESSDENIED, L"Referenced endpoint is not managed by NanaBox.");
    }

    HcnJson HcnManagement(std::string const& Action, HcnJson const& Arguments)
    {
        auto Kind = Arguments.at("Kind").get<std::string>();
        HcnResourceApi Api(Kind);
        if (Action == "HcnList")
        {
            auto Items = HcnJson::array();
            for (auto const& Value : Api.Ids())
            {
                auto Id = ResourceId(Value);
                auto IdText = winrt::to_string(winrt::hstring(HcnGuidName(Id)));
                HcnJson Item = {{"Id", IdText}, {"Kind", Kind}};
                try
                {
                    auto Properties = Api.Properties(Id);
                    auto Name = Properties.value("Name", Kind);
                    bool Managed = Kind == "Network"
                        ? std::wstring_view(winrt::to_hstring(Name).c_str()).starts_with(ManagedNetworkPrefix)
                        : RegisteredResource(Kind, Id);
                    Item["Managed"] = Managed;
                    Item["Name"] = Name + (Managed ? " [managed]" : " [read-only]");
                }
                catch (winrt::hresult_error const& Error)
                {
                    Item["Name"] = Kind + " [unavailable]";
                    Item["Managed"] = false;
                    Item["Error"] = winrt::to_string(Error.message());
                }
                Items.push_back(std::move(Item));
            }
            return {{"Items", std::move(Items)}};
        }
        if (Action == "HcnCreate")
        {
            auto Data = Arguments.at("Settings");
            CheckResourceSettings(Data);
            if (!Data.contains("SchemaVersion")) Data["SchemaVersion"] = {{"Major", 2}, {"Minor", 0}};
            CheckHcnKeyCase(Data);
            GUID NewId{};
            winrt::check_hresult(::CoCreateGuid(&NewId));
            auto Id = winrt::guid(NewId);
            if (Kind == "Network")
            {
                auto Name = Arguments.at("Name").get<std::string>();
                auto Settings = NanaBox::BuildManagedNetworkSettings(winrt::to_hstring(Name), false, winrt::to_hstring(Data.dump()));
                auto FullName = winrt::to_hstring(HcnJson::parse(winrt::to_string(Settings)).at("Name").get<std::string>());
                for (auto const& Network : NanaBox::EnumerateHostNetworks())
                    if (_wcsicmp(Network.Name.c_str(), FullName.c_str()) == 0)
                        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS), L"Network name already exists.");
                NanaBox::HcnCreateNetwork(Id, Settings);
            }
            else
            {
                if (Kind == "Endpoint")
                {
                    auto NetworkId = ResourceId(Arguments.at("NetworkId"));
                    RequireManagedNetwork(NetworkId);
                    for (auto It = Data.begin(); It != Data.end(); ++It)
                    {
                        auto Key = winrt::to_hstring(It.key());
                        if (_wcsicmp(Key.c_str(), L"HostComputeNetwork") == 0 ||
                            _wcsicmp(Key.c_str(), L"HostComputeNamespace") == 0 ||
                            _wcsicmp(Key.c_str(), L"VirtualNetwork") == 0 ||
                            _wcsicmp(Key.c_str(), L"VirtualMachine") == 0)
                            throw winrt::hresult_invalid_argument(L"Endpoint associations are managed separately.");
                    }
                    Data["HostComputeNetwork"] = winrt::to_string(winrt::hstring(HcnGuidName(NetworkId)));
                    Data["Owner"] = "NanaBox.ResourceManager";
                    auto Network = NanaBox::HcnOpenNetwork(NetworkId);
                    NanaBox::HcnCreateEndpoint(Network, Id, winrt::to_hstring(Data.dump()));
                }
                else
                {
                    if (Kind == "Namespace")
                    {
                        auto Type = Data.value("Type", std::string("Host"));
                        if (Type != "Host" && Type != "Guest")
                            throw winrt::hresult_invalid_argument(L"Only non-default namespaces can be created.");
                        for (auto It = Data.begin(); It != Data.end(); ++It)
                        {
                            auto Key = winrt::to_hstring(It.key());
                            if (_wcsicmp(Key.c_str(), L"NamespaceId") == 0 ||
                                (_wcsicmp(Key.c_str(), L"Resources") == 0 && !It->empty()))
                                throw winrt::hresult_invalid_argument(L"Create an empty namespace and attach endpoints separately.");
                        }
                        Data["Type"] = Type;
                        CheckHcnKeyCase(Data);
                    }
                    else CheckEndpointReferences(Data);
                    Api.Make(Id, Data);
                }
                try { RecordResource(Kind, Id); }
                catch (...) { try { Api.Remove(Id); } catch (...) {} throw; }
            }
            return {{"Id", winrt::to_string(winrt::hstring(HcnGuidName(Id)))}, {"Kind", Kind}};
        }
        auto Id = ResourceId(Arguments.at("Id"));
        auto IdText = winrt::to_string(winrt::hstring(HcnGuidName(Id)));
        if (Action == "HcnInspect")
        {
            auto Properties = Api.Properties(Id);
            bool Managed = Kind == "Network"
                ? std::wstring_view(winrt::to_hstring(Properties.value("Name", std::string())).c_str()).starts_with(ManagedNetworkPrefix)
                : RegisteredResource(Kind, Id);
            return {{"Id", IdText}, {"Kind", Kind}, {"Managed", Managed}, {"Properties", std::move(Properties)}};
        }
        if (Kind == "Network") RequireManagedNetwork(Id);
        else if (!RegisteredResource(Kind, Id))
            throw winrt::hresult_error(E_ACCESSDENIED, L"Select a resource created by the NanaBox resource manager.");
        if (Action == "HcnDelete")
        {
            if (Kind == "Network") NanaBox::DeleteManagedNetwork(Id);
            else
            {
                if (Kind == "Namespace" && !Api.Properties(Id).value("Resources", HcnJson::array()).empty())
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"Remove namespace resources before deleting it.");
                Api.Remove(Id);
                ForgetResource(Id);
            }
        }
        else if (Action == "HcnModify")
        {
            auto Data = Arguments.at("Settings");
            CheckResourceSettings(Data);
            if (Kind == "Route")
                throw winrt::hresult_error(E_NOTIMPL, L"HCN SDN routes must be deleted and recreated to change their settings.");
            if (Kind == "LoadBalancer") CheckEndpointReferences(Data);
            else
            {
                auto Resource = Data.at("ResourceType").get<std::string>();
                auto Request = Data.at("RequestType").get<std::string>();
                if ((Request != "Add" && Request != "Remove" && Request != "Update") ||
                    (Kind == "Namespace" ? Resource != "Endpoint" : Resource != "Policy"))
                    throw winrt::hresult_invalid_argument(L"Use Policy or Endpoint modification requests for this resource type.");
                if (Kind == "Namespace")
                {
                    if (Request == "Update") throw winrt::hresult_invalid_argument(L"Use Add or Remove for namespace membership.");
                    auto Endpoint = ResourceId(Data.at("Settings").at("EndpointId"));
                    if (!RegisteredResource("Endpoint", Endpoint))
                        throw winrt::hresult_error(E_ACCESSDENIED, L"Select an endpoint created by the resource manager.");
                    Data = {{"ResourceType", Resource}, {"RequestType", Request},
                        {"Settings", {{"EndpointId", winrt::to_string(winrt::hstring(HcnGuidName(Endpoint)))}}}};
                }
                else if (!Data.at("Settings").is_object() || !Data.at("Settings").contains("Policies") ||
                    !Data.at("Settings").at("Policies").is_array())
                    throw winrt::hresult_invalid_argument(L"Settings.Policies must be an array.");
            }
            Api.Apply(Id, Data);
        }
        else throw winrt::hresult_invalid_argument();
        return {{"Id", IdText}, {"Kind", Kind}};
    }
}

winrt::hstring NanaBox::RunHostManagement(winrt::hstring const& Action, winrt::hstring const& Arguments)
{
    auto Data = nlohmann::json::parse(winrt::to_string(Arguments));
    if (!Data.is_object()) throw winrt::hresult_invalid_argument();
    Data["Action"] = winrt::to_string(Action);
    if(std::wstring_view(Action.c_str()).starts_with(L"HcsLayer"))
        return winrt::to_hstring(HcsLayers::Execute(Data).dump());
    if(std::wstring_view(Action.c_str()).starts_with(L"HcsNamespace"))
        return winrt::to_hstring(ExecuteHcsNamespaceManagement(Data).dump());
    if(Action==L"GpuDriverPackageAdapters"||Action==L"GpuDriverPackageInspect"||Action==L"GpuDriverPackageExport")
        return winrt::to_hstring(GpuDeployment::ExecuteGpuDeployment(Data).dump());
    if(std::wstring_view(Action.c_str()).starts_with(L"CpuGroup"))
        return winrt::to_hstring(ExecuteHostCpuGroupManagement(Data).dump());
    if(Action==L"HcnEndpointObservation"||Action==L"HcnGuestPortReservationInventory")
        return winrt::to_hstring(ExecuteHcnDiagnosticManagement(Data).dump());
    if(Action==L"VmmsDiskAttach")
    {
        auto path=Data.at("Path").get<std::string>();if(path.empty()||path.size()>131072||path.find('\0')!=path.npos)throw winrt::hresult_invalid_argument();
        // VMMS is an external publisher relative to the native artifact tree.
        // A failed attachment leaves this exposure sticky and conservative.
        (void)RegisterCheckpointExternalDiskIfOwned(::GetAbsolutePath(winrt::to_hstring(path).c_str()));
    }
    if(Action==L"VmmsReferenceInventory")
    {
        struct Scm{SC_HANDLE Value=nullptr;~Scm(){if(Value)::CloseServiceHandle(Value);}} manager,service;
        manager.Value=::OpenSCManagerW(nullptr,nullptr,SC_MANAGER_CONNECT);winrt::check_bool(manager.Value!=nullptr);
        service.Value=::OpenServiceW(manager.Value,L"vmms",SERVICE_QUERY_STATUS);
        if(!service.Value)
        {
            auto error=::GetLastError();if(error!=ERROR_SERVICE_DOES_NOT_EXIST)winrt::throw_hresult(HRESULT_FROM_WIN32(error));
            return winrt::to_hstring(nlohmann::json{{"Version",1},{"Success",true},{"NoVmmsServiceInstalled",true},{"DiskPaths",nlohmann::json::array()}}.dump());
        }
        SERVICE_STATUS_PROCESS status{};DWORD size=0;winrt::check_bool(::QueryServiceStatusEx(service.Value,SC_STATUS_PROCESS_INFO,reinterpret_cast<BYTE*>(&status),sizeof(status),&size));
        if(status.dwCurrentState!=SERVICE_RUNNING)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_SERVICE_NOT_ACTIVE),L"Start the installed VMMS service before verifying its persistent storage references.");
        auto observation=nlohmann::json::parse(RunHostScript(BuildCheckpointVmmsExposureQuery(Data),30000));
        auto paths=PublishCheckpointVmmsExposure(observation);return winrt::to_hstring(nlohmann::json{{"Version",1},{"Success",true},{"DiskPaths",std::move(paths)}}.dump());
    }
    if(CheckpointVmmsStorageAction(std::wstring_view(Action.c_str())))
    {
        auto observation=nlohmann::json::parse(RunHostScript(BuildCheckpointVmmsExposureQuery(Data),30000));
        Data["CheckpointExposureDisks"]=PublishCheckpointVmmsExposure(observation);
        if(Action==L"VmmsImportRegister"||Action==L"VmmsImportCopy")
        {
            auto config=::GetAbsolutePath(winrt::to_hstring(Data.at("Path").get<std::string>()).c_str());
            CheckpointArtifactRegistry().RegisterDirectoryExposure(std::filesystem::path(config).parent_path().wstring());
        }
    }
    if (std::wstring_view(Action.c_str()).starts_with(L"Hcn"))
        return winrt::to_hstring(HcnManagement(winrt::to_string(Action), Data).dump());
    if (Action == L"SwitchDelete")
    {
        auto Id = winrt::guid(Data.at("Id").get<std::string>());
        for (auto const& Entry : ReadHcnIds(false))
        {
            HcnEndpoint Endpoint;
            winrt::cotaskmem_string Error;
            auto Status = ::HcnOpenEndpoint(winrt::guid(Entry.get<std::string>()), Endpoint.put(), Error.put());
            if (Status == HCN_E_ENDPOINT_NOT_FOUND) continue;
            ::CheckHcnCall(Status, Error);
            auto Properties = nlohmann::json::parse(winrt::to_string(HcnQueryEndpointProperties(Endpoint)));
            auto NetworkId = Properties.value("HostComputeNetwork", std::string());
            if (NetworkId.empty()) NetworkId = Properties.value("VirtualNetwork", std::string());
            if (!NetworkId.empty() && winrt::guid(NetworkId) == Id)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"Disconnect and release HCN endpoints before deleting the switch.");
        }
    }
    if (Action == L"HcsServiceProperties" || Action == L"HcsSystemProperties")
    {
        auto Query = Data.value("Query", nlohmann::json::object());
        if (!Query.is_object()) throw winrt::hresult_invalid_argument(L"Property query must be a JSON object.");
        auto QueryText = Query.empty() ? winrt::hstring() : winrt::to_hstring(Query.dump());
        winrt::hstring Result;
        if (Action == L"HcsServiceProperties")
            Result = NanaBox::HcsGetServiceProperties(QueryText);
        else
        {
            auto Id = Data.at("Id").get<std::string>();
            if (Id.empty() || Id.find('\0') != std::string::npos) throw winrt::hresult_invalid_argument();
            NanaBox::HcsSystem System;
            // The HCS API requires GENERIC_ALL even for property queries.
            // Do not register callbacks or perform any state-changing operation.
            winrt::check_hresult(::HcsOpenComputeSystem(winrt::to_hstring(Id).c_str(), GENERIC_ALL, System.put()));
            NanaBox::HcsOperation Operation(::HcsCreateOperation(nullptr, nullptr));
            winrt::check_pointer(Operation.get());
            winrt::check_hresult(::HcsGetComputeSystemProperties(System.get(), Operation.get(),
                QueryText.empty() ? nullptr : QueryText.c_str()));
            Result = ::WaitForOperationResult(Operation);
        }
        return winrt::to_hstring(nlohmann::json{{"Properties", nlohmann::json::parse(winrt::to_string(Result))}}.dump());
    }
    if (Action == L"HcsInventory")
    {
        NanaBox::HcsOperation Operation(::HcsCreateOperation(nullptr, nullptr));
        winrt::check_pointer(Operation.get());
        winrt::check_hresult(::HcsEnumerateComputeSystems(nullptr, Operation.get()));
        auto Items = nlohmann::json::parse(winrt::to_string(::WaitForOperationResult(Operation)));
        if (!Items.is_array()) throw winrt::hresult_error(E_UNEXPECTED);
        return winrt::to_hstring(nlohmann::json{{"Items", std::move(Items)}}.dump());
    }
    bool Vmms = std::wstring_view(Action.c_str()).starts_with(L"Vmms");
    auto Payload = Data.dump();
    std::wstring Script = L"$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue';"
        L"$WarningPreference='SilentlyContinue';[Console]::OutputEncoding=New-Object System.Text.UTF8Encoding($false);"
        L"$a=ConvertFrom-Json ([Text.Encoding]::UTF8.GetString([Convert]::FromBase64String('";
    Script += EncodeHostCommand(Payload.data(), Payload.size());
    Script += L"')));";
    bool HostNetwork = std::wstring_view(Action.c_str()).starts_with(L"HostNic") || Action == L"HostSwitchRename" || Action == L"SwitchDelete" || Action == L"HostSwitchUplinks";
    if (!Vmms) Script += NetworkSelectionScript;
    if(Vmms)Script+=CheckpointVmmsReferenceFunctions;
    Script += Vmms ? VmmsManagementScript : HostNetwork ? HostNetworkScript : ManagementScript;
    return winrt::to_hstring(nlohmann::json::parse(RunHostScript(Script, Vmms ? 30u * 60u * 1000u :
        (Action == L"SwitchCreate" || Action == L"HostSwitchUplinks") ? 180000u : 60000u)).dump());
}
