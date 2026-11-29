#include "pch.h"
#include "VirtualMachineRuntime.h"
#include "Utils.h"
#include "PowerTransition.h"
#include <Mile.Helpers.h>
#include <Shlwapi.h>
#include <algorithm>

void NanaBox::VirtualMachineRuntime::Start(ExitCallback Exited)
{
    std::string ConfigurationFileContent = ::ReadAllTextFromUtf8TextFile(
        this->m_ConfigurationFilePath);

    this->m_Configuration = NanaBox::DeserializeConfiguration(
        ConfigurationFileContent);

    winrt::hstring HcsVmId = winrt::to_hstring(this->m_Configuration.Name);
    if (this->m_Configuration.Name.empty()) throw winrt::hresult_invalid_argument(L"Virtual machine name is required.");
    if (!this->m_VmMutex)
    {
        std::wstring Name(HcsVmId.c_str());
        ::CharUpperBuffW(Name.data(), static_cast<DWORD>(Name.size()));
        std::uint64_t Hash = 14695981039346656037ull;
        for (auto Ch : Name) { Hash ^= Ch; Hash *= 1099511628211ull; }
        std::wstring MutexName = L"Global\\NanaBox.VM." + std::to_wstring(Hash);
        winrt::handle Mutex(::CreateMutexW(nullptr, FALSE, MutexName.c_str()));
        winrt::check_pointer(Mutex.get());
        DWORD Wait = ::WaitForSingleObject(Mutex.get(), 0);
        if (Wait == WAIT_TIMEOUT) throw winrt::hresult_error(HCS_E_SYSTEM_ALREADY_EXISTS);
        if (Wait != WAIT_OBJECT_0 && Wait != WAIT_ABANDONED) winrt::throw_last_error();
        this->m_VmMutex = std::move(Mutex);
        this->m_LockedVmName = this->m_Configuration.Name;
    }
    else if (::_stricmp(this->m_LockedVmName.c_str(), this->m_Configuration.Name.c_str()) != 0)
        throw winrt::hresult_invalid_argument(L"The virtual machine name changed while it was running.");

    {
        NanaBox::HcsSystem Existing;
        // HCS reserves requestedAccess for GENERIC_ALL, including existence checks.
        HRESULT Status = ::HcsOpenComputeSystem(HcsVmId.c_str(), GENERIC_ALL, Existing.put());
        if (SUCCEEDED(Status)) winrt::throw_hresult(HCS_E_SYSTEM_ALREADY_EXISTS);
        if (Status != HCS_E_SYSTEM_NOT_FOUND) winrt::check_hresult(Status);
    }
    NanaBox::NormalizeNetworkAdapterIds(this->m_Configuration.NetworkAdapters);

    for (NanaBox::ScsiDeviceConfiguration& ScsiDevice
        : this->m_Configuration.ScsiDevices)
    {
        NanaBox::ValidateScsiDeviceConfiguration(HcsVmId, ScsiDevice);
    }

    if (this->m_Configuration.GuestStateFile.empty())
    {
        this->m_Configuration.GuestStateFile =
            this->m_Configuration.Name + ".vmgs";
    }
    {
        std::wstring GuestStateFile = ::GetAbsolutePath(Mile::ToWideString(
            CP_UTF8, this->m_Configuration.GuestStateFile));
        if (!::PathFileExistsW(GuestStateFile.c_str()))
        {
            winrt::check_hresult(::HcsCreateEmptyGuestStateFile(
                GuestStateFile.c_str()));
        }

        winrt::check_hresult(::HcsGrantVmAccess(
            HcsVmId.c_str(),
            GuestStateFile.c_str()));
    }

    if (this->m_Configuration.RuntimeStateFile.empty())
    {
        this->m_Configuration.RuntimeStateFile =
            this->m_Configuration.Name + ".vmrs";
    }
    {
        std::wstring RuntimeStateFile = ::GetAbsolutePath(Mile::ToWideString(
            CP_UTF8, this->m_Configuration.RuntimeStateFile));
        if (!::PathFileExistsW(RuntimeStateFile.c_str()))
        {
            winrt::check_hresult(::HcsCreateEmptyRuntimeStateFile(
                RuntimeStateFile.c_str()));
        }

        winrt::check_hresult(::HcsGrantVmAccess(
            HcsVmId.c_str(),
            RuntimeStateFile.c_str()));
    }

    if (!this->m_Configuration.SaveStateFile.empty())
    {
        std::wstring SaveStateFile = ::GetAbsolutePath(Mile::ToWideString(
            CP_UTF8, this->m_Configuration.SaveStateFile));
        if (::PathFileExistsW(SaveStateFile.c_str()))
        {
            winrt::check_hresult(::HcsGrantVmAccess(
                HcsVmId.c_str(),
                SaveStateFile.c_str()));
        }
    }

    // Validate every existing endpoint before modifying any host resource.
    for (auto const& Adapter : this->m_Configuration.NetworkAdapters)
        (void)NanaBox::HcnOpenOwnedEndpoint(winrt::guid(Adapter.EndpointId), this->m_Configuration.Name);

    std::vector<NanaBox::NetworkAdapterConfiguration> CreatedEndpoints;
    bool Initialized = false;
    auto Rollback = Mile::ScopeExitTaskHandler([&]()
    {
        if (Initialized) return;
        ++this->m_VirtualMachineGeneration;
        bool Stopped = !this->m_VirtualMachine;
        if (this->m_VirtualMachine)
        {
            try { this->m_VirtualMachine->Terminate(); Stopped = true; } catch (...) {}
        }
        this->m_Plan9MountManager.reset();
        if (Stopped && this->m_MirroredNetworking) this->m_MirroredNetworking->VmExited();
        this->m_MirroredNetworking.reset();
        this->m_VirtualMachine = nullptr;
        this->m_VirtualMachineRunning = false;
        if (!Stopped) return;
        for (auto const& Adapter : CreatedEndpoints)
        {
            try { NanaBox::ComputeNetworkDeleteEndpoint(this->m_Configuration.Name, Adapter); } catch (...) {}
        }
    });
    for (auto& Adapter : this->m_Configuration.NetworkAdapters)
    {
        NanaBox::ComputeNetworkDeleteEndpoint(this->m_Configuration.Name, Adapter);
        if (Adapter.Connected)
        {
            NanaBox::ComputeNetworkCreateEndpoint(this->m_Configuration.Name, Adapter);
            CreatedEndpoints.push_back(Adapter);
        }
    }

    auto HcsConfiguration = NanaBox::MakeHcsConfiguration(this->m_Configuration);
    auto HcsDocument = nlohmann::json::parse(HcsConfiguration);
    auto const& Devices = HcsDocument.at("VirtualMachine").at("Devices");
    if (Devices.contains("Plan9"))
    {
        for (auto const& Share : Devices.at("Plan9").at("Shares"))
        {
            auto Path = winrt::to_hstring(Share.at("Path").get<std::string>());
            auto Attributes = ::GetFileAttributesW(Path.c_str());
            if (Attributes == INVALID_FILE_ATTRIBUTES || !(Attributes & FILE_ATTRIBUTE_DIRECTORY))
                throw winrt::hresult_invalid_argument(L"Each Plan 9 share must refer to an existing host directory.");
        }
    }
    for (auto const& Share : this->m_Configuration.VirtualSmbShares)
        NanaBox::ValidateVirtualSmbHostDirectory(Share);
    this->m_VirtualMachine = winrt::make_self<NanaBox::ComputeSystem>(
        HcsVmId, winrt::to_hstring(HcsConfiguration));

    UINT_PTR Generation = ++this->m_VirtualMachineGeneration;
    this->m_VirtualMachine->SystemExited.add([Exited = std::move(Exited), Generation](winrt::hstring const&)
    {
        if (Exited) Exited(Generation);
    });

    this->m_VirtualMachine->Start();

    NanaBox::ComputeSystemUpdateGpu(
        this->m_VirtualMachine,
        this->m_Configuration.Gpu);

    this->m_VirtualMachineRunning = true;

    nlohmann::json Properties = nlohmann::json::parse(
        winrt::to_string(this->m_VirtualMachine->GetProperties()));
    this->m_VirtualMachineGuid = Properties["RuntimeId"];
    this->m_Plan9Builtins = nlohmann::json::array();
    for (auto const& Entry : NanaBox::MakePlan9GuestManifest(this->m_Configuration, HcsDocument))
    {
        if (std::none_of(this->m_Configuration.Plan9Shares.begin(), this->m_Configuration.Plan9Shares.end(),
            [&](auto const& Share) { return Entry.at("Name") == Share.Name; }))
            this->m_Plan9Builtins.push_back(Entry);
    }
    this->m_VirtualSmbManifest = nlohmann::json::array();
    auto const& HcsDevices = HcsDocument.at("VirtualMachine").at("Devices");
    if (HcsDevices.contains("VirtualSmb"))
    {
        for (auto const& Share : HcsDevices.at("VirtualSmb").at("Shares"))
        {
            auto Name = Share.at("Name").get<std::string>();
            auto Options = Share.value("Options", nlohmann::json::object());
            bool AutoMount = true;
            for (auto const& Configured : this->m_Configuration.VirtualSmbShares)
                if (Configured.Name == Name) AutoMount = Configured.AutoMount;
            this->m_VirtualSmbManifest.push_back({{"Name", Name}, {"AutoMount", AutoMount},
                {"ReadOnly", Options.value("ReadOnly", false)}, {"NoDirectmap", Options.value("NoDirectmap", false)}});
        }
    }
    this->PublishPlan9Inventory();
    if (this->m_Configuration.MirroredNetworking)
    {
        this->m_MirroredNetworking = std::make_unique<NanaBox::MirroredNetworking>(
            this->m_Configuration, winrt::guid(this->m_VirtualMachineGuid));
    }

    std::wstring RestoredPath;
    if (!this->m_Configuration.SaveStateFile.empty())
    {
        RestoredPath = ::GetAbsolutePath(winrt::to_hstring(this->m_Configuration.SaveStateFile).c_str());
        this->m_Configuration.SaveStateFile.clear();
    }
    auto UpdatedContent = NanaBox::SerializeConfiguration(this->m_Configuration);
    ::WriteAllTextToUtf8TextFile(this->m_ConfigurationFilePath, UpdatedContent, &ConfigurationFileContent);
    this->m_PersistedConfigurationContent = std::string("\xEF\xBB\xBF") + UpdatedContent;
    this->m_OwnsVmResources = true;
    this->m_VirtualMachinePaused = false;
    this->m_PowerTransitionPending = false;
    Initialized = true;
    if (!RestoredPath.empty()) ::MileDeleteFileIgnoreReadonlyAttribute(RestoredPath.c_str());
}

void NanaBox::VirtualMachineRuntime::PublishPlan9Inventory()
{
    bool Windows = this->m_Configuration.GuestType == NanaBox::GuestType::Windows;
    if (this->m_Configuration.GuestType != NanaBox::GuestType::Linux && !Windows) return;
    auto Manifest = this->m_Plan9Builtins;
    for (auto const& Share : this->m_Configuration.Plan9Shares)
        Manifest.push_back({{"Name", Share.Name}, {"Port", Share.Port},
            {"ReadOnly", Share.ReadOnly}, {"AutoMount", Share.AutoMount}});
    if (Windows)
    {
        auto const& Gpu = this->m_Configuration.Gpu;
        std::vector<std::string> Selected;
        if (Gpu.AssignmentMode == NanaBox::GpuAssignmentMode::List)
            for (auto const& Device : Gpu.SelectedDevices) Selected.push_back(Device.first);
        Manifest = {{"Shares", Manifest}, {"VirtualSmbShares", this->m_VirtualSmbManifest},
            {"GpuEnabled", Gpu.EnableHostDriverStore}, {"GpuDevices", Selected}, {"HcsId", this->m_Configuration.Name},
            {"AllGpuDevices", Gpu.AssignmentMode == NanaBox::GpuAssignmentMode::Mirror ||
                Gpu.AssignmentMode == NanaBox::GpuAssignmentMode::Default}};
    }
    if (this->m_Plan9MountManager)
        this->m_Plan9MountManager->Update(Manifest.dump());
    else
        this->m_Plan9MountManager = std::make_unique<NanaBox::Plan9MountManager>(
            winrt::guid(this->m_VirtualMachineGuid), Manifest.dump());
}

void NanaBox::VirtualMachineRuntime::ReleaseExitedResources()
{
    this->m_Plan9MountManager.reset();
    if (this->m_MirroredNetworking) this->m_MirroredNetworking->VmExited();
    this->m_MirroredNetworking.reset();
    this->m_VirtualMachine = nullptr;
    if (this->m_OwnsVmResources)
    {
        for (auto const& Adapter : this->m_Configuration.NetworkAdapters)
        {
            try { NanaBox::ComputeNetworkDeleteEndpoint(this->m_Configuration.Name, Adapter); }
            catch (...) { ::OutputDebugStringW(Mile::WinRT::ToHResultError().message().c_str()); }
        }
    }
    this->m_OwnsVmResources = false;
}
void NanaBox::VirtualMachineRuntime::SetPaused(bool Paused)
{
    if (!this->m_VirtualMachine || this->m_VirtualMachinePaused == Paused) return;
    if (Paused)
    {
        if (this->m_MirroredNetworking) this->m_MirroredNetworking->PauseSynchronization();
        try { this->m_VirtualMachine->Pause(); }
        catch (...)
        {
            if (this->m_MirroredNetworking) this->m_MirroredNetworking->ResumeSynchronization();
            throw;
        }
        this->m_VirtualMachinePaused = true;
    }
    else
    {
        this->m_VirtualMachine->Resume();
        this->m_VirtualMachinePaused = false;
        if (this->m_MirroredNetworking) this->m_MirroredNetworking->ResumeSynchronization();
    }
}

void NanaBox::VirtualMachineRuntime::SaveAndStop()
{
    if (!this->m_VirtualMachineRunning || !this->m_VirtualMachine || this->m_PowerTransitionPending) return;
    auto Expected = ::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
    if (Expected != this->m_PersistedConfigurationContent)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"Reload pending configuration changes before saving the virtual machine state.");
    auto Original = this->m_Configuration;
    auto Saved = Original;
    GUID Id{};
    winrt::check_hresult(::CoCreateGuid(&Id));
    Saved.SaveStateFile = "NanaBox.SaveState-" + winrt::to_string(::FromGuid(Id)) + ".vmrs";
    auto Path = ::GetAbsolutePath(winrt::to_hstring(Saved.SaveStateFile).c_str());
    if (::PathFileExistsW(Path.c_str())) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_FILE_EXISTS));
    nlohmann::json Options = {{"SaveType", "ToFile"}, {"SaveStateFilePath", winrt::to_string(Path)}};
    auto SavedContent = NanaBox::SerializeConfiguration(Saved);
    auto PublishedContent = std::string("\xEF\xBB\xBF") + SavedContent;
    bool InitiallyPaused = this->m_VirtualMachinePaused;
    std::wstring RecoveryErrors;
    NanaBox::SaveStateOperations Operations;
    Operations.ResumeVm = [&]() { this->m_VirtualMachine->Resume(); this->m_VirtualMachinePaused = false; };
    Operations.PauseVm = [&]()
    {
        this->m_VirtualMachine->Pause();
        this->m_VirtualMachinePaused = true;
    };
    Operations.DetachNetwork = [&]() { this->m_MirroredNetworking->DetachForSave(); };
    Operations.RestoreNetwork = [&]() { this->m_MirroredNetworking->ResumeSynchronization(); };
    Operations.DisableGpu = [&]()
    {
        NanaBox::GpuConfiguration Disabled;
        NanaBox::ComputeSystemUpdateGpu(this->m_VirtualMachine, Disabled);
    };
    Operations.RestoreGpu = [&]() { NanaBox::ComputeSystemUpdateGpu(this->m_VirtualMachine, Original.Gpu); };
    Operations.Save = [&]() { this->m_VirtualMachine->Save(winrt::to_hstring(Options.dump())); };
    Operations.Publish = [&]()
    {
        ::WriteAllTextToUtf8TextFile(this->m_ConfigurationFilePath, SavedContent, &Expected);
        this->m_Configuration = Saved;
        this->m_PersistedConfigurationContent = PublishedContent;
    };
    Operations.Unpublish = [&]()
    {
        ::WriteAllTextToUtf8TextFile(this->m_ConfigurationFilePath, Expected.substr(3), &PublishedContent);
        this->m_Configuration = Original;
        this->m_PersistedConfigurationContent = Expected;
    };
    Operations.RemoveSave = [&]()
    {
        if (!::DeleteFileW(Path.c_str()) && ::GetLastError() != ERROR_FILE_NOT_FOUND)
            winrt::throw_last_error();
    };
    Operations.Terminate = [&]() { this->m_VirtualMachine->Terminate(); };
    Operations.RollbackError = [&](char const* Stage)
    {
        RecoveryErrors += L"\n" + std::wstring(winrt::to_hstring(Stage).c_str()) + L": " +
            Mile::WinRT::ToHResultError().message().c_str();
    };
    try
    {
        NanaBox::SaveStateTransaction(InitiallyPaused,
            Original.Gpu.AssignmentMode != NanaBox::GpuAssignmentMode::Disabled,
            this->m_MirroredNetworking != nullptr, Operations);
        this->m_PowerTransitionPending = true;
    }
    catch (...)
    {
        auto Error = Mile::WinRT::ToHResultError();
        if (this->m_MirroredNetworking && this->m_VirtualMachinePaused)
        {
            try { this->m_MirroredNetworking->PauseSynchronization(); }
            catch (...) { RecoveryErrors += L"\n" + std::wstring(Mile::WinRT::ToHResultError().message().c_str()); }
        }
        throw winrt::hresult_error(Error.code(),
            winrt::hstring(std::wstring(Error.message().c_str()) + RecoveryErrors));
    }
}

void NanaBox::VirtualMachineRuntime::RequestShutdown()
{
    if (!this->m_VirtualMachineRunning || !this->m_VirtualMachine)
        throw winrt::hresult_error(E_FAIL, L"The virtual machine is not running.");
    if (this->m_PowerTransitionPending)
        throw winrt::hresult_error(E_PENDING, L"The virtual machine is changing power state.");
    bool WasPaused = this->m_VirtualMachinePaused;
    if (WasPaused) this->SetPaused(false);
    try { this->m_VirtualMachine->Shutdown(); }
    catch (...)
    {
        if (WasPaused) { try { this->SetPaused(true); } catch (...) {} }
        throw;
    }
    this->m_PowerTransitionPending = true;
}

void NanaBox::VirtualMachineRuntime::ForcePowerOff()
{
    if (!this->m_VirtualMachineRunning || !this->m_VirtualMachine)
        throw winrt::hresult_error(E_FAIL, L"The virtual machine is not running.");
    this->m_VirtualMachine->Terminate();
    this->m_PowerTransitionPending = true;
}

bool NanaBox::VirtualMachineRuntime::AcceptExit(UINT_PTR Generation)
{
    if (Generation != this->m_VirtualMachineGeneration || !this->m_OwnsVmResources) return false;
    this->m_VirtualMachineRunning = false;
    this->m_VirtualMachinePaused = false;
    this->m_PowerTransitionPending = false;
    this->ReleaseExitedResources();
    return true;
}
