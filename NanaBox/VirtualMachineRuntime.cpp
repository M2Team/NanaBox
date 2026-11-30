#include "pch.h"
#include "VirtualMachineRuntime.h"
#include "Utils.h"
#include "PowerTransition.h"
#include "RuntimeControl.h"
#include "NetworkReconciliation.h"
#include "Plan9Reconciliation.h"
#include "ScsiReconciliation.h"
#include "NativeCheckpointCoordinator.h"
#include "HcsConfigurationOptions.h"
#include "CheckpointArtifactNative.h"
#include "HcsNamespaceApi.h"
#include <map>
#include <Mile.Helpers.h>
#include <Shlwapi.h>
#include <algorithm>

void NanaBox::VirtualMachineRuntime::Start(ExitCallback Exited, std::function<void(char const*)> Progress,RuntimeStartReason Reason)
{
    auto Report = [&](char const* Stage) noexcept { if (Progress) try { Progress(Stage); } catch (...) {} };
    Report("Reading configuration");
    std::string ConfigurationFileContent = ::ReadAllTextFromUtf8TextFile(
        this->m_ConfigurationFilePath);

    if(Reason==RuntimeStartReason::CheckpointContinuation&&
        ConfigurationFileContent!=this->m_PersistedConfigurationContent)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"The configuration changed before saved-runtime continuation. Reload and inspect the VM before starting it.");

    this->m_Configuration = NanaBox::DeserializeConfiguration(
        ConfigurationFileContent);

    auto kernelId=this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name);
    winrt::hstring HcsVmId = winrt::to_hstring(kernelId);
    if(this->m_Configuration.HcsIdentity.Scoped())HcsNamespaceApi::Instance().RequireScopedSupport();
    if (this->m_Configuration.Name.empty()) throw winrt::hresult_invalid_argument(L"Virtual machine name is required.");
    Report("Acquiring VM ownership");
    if (!this->m_VmMutex)
    {
        auto MutexName = NanaBox::RuntimeVmMutexName(kernelId);
        winrt::handle Mutex(::CreateMutexW(nullptr, FALSE, MutexName.c_str()));
        winrt::check_pointer(Mutex.get());
        DWORD Wait = ::WaitForSingleObject(Mutex.get(), 0);
        if (Wait == WAIT_TIMEOUT) throw winrt::hresult_error(HCS_E_SYSTEM_ALREADY_EXISTS);
        if (Wait != WAIT_OBJECT_0 && Wait != WAIT_ABANDONED) winrt::throw_last_error();
        this->m_VmMutex = std::move(Mutex);
        this->m_LockedVmName = kernelId;
        this->m_LockedHcsIdentity = this->m_Configuration.HcsIdentity;
    }
    else if (::_stricmp(this->m_LockedVmName.c_str(), kernelId.c_str()) != 0 ||
        !SameHcsNamespaceIdentity(this->m_LockedHcsIdentity,this->m_Configuration.HcsIdentity))
        throw winrt::hresult_invalid_argument(L"The virtual machine name changed while it was running.");

    if (!NanaBox::NativeCheckpointCoordinator(this->m_ConfigurationFilePath).List().at("PendingOperation").is_null())
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY),
            L"Recover the pending native checkpoint transaction before starting the virtual machine.");

    {
        NanaBox::HcsSystem Existing;
        // HCS reserves requestedAccess for GENERIC_ALL, including existence checks.
        HRESULT Status = OpenScopedHcsSystem(this->m_Configuration.HcsIdentity,this->m_Configuration.Name,Existing.put());
        if (SUCCEEDED(Status)) winrt::throw_hresult(HCS_E_SYSTEM_ALREADY_EXISTS);
        if (Status != HCS_E_SYSTEM_NOT_FOUND) winrt::check_hresult(Status);
    }
    if(Reason==RuntimeStartReason::Normal&&this->m_Configuration.HasCheckpointSettings&&
        this->m_Configuration.CheckpointSettings.Enabled&&this->m_Configuration.CheckpointSettings.Automatic)
    {
        Report("Creating automatic disk checkpoint before startup");
        SYSTEMTIME now{};::GetSystemTime(&now);char name[96]{};
        sprintf_s(name,"Automatic %04u-%02u-%02u %02u:%02u:%02u UTC",now.wYear,now.wMonth,now.wDay,now.wHour,now.wMinute,now.wSecond);
        NativeCheckpointCoordinator coordinator(this->m_ConfigurationFilePath);auto catalog=coordinator.List();
        auto captured=coordinator.CaptureStopped(name,this->m_Configuration.CheckpointSettings,NativeCheckpointConsistency::Offline,
            catalog.at("Revision").get<std::uint64_t>(),ConfigurationFileContent);
        ConfigurationFileContent=::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
        if(captured.Configuration.HcsIdentity.KernelName(captured.Configuration.Name)!=this->m_LockedVmName||
            !SameHcsNamespaceIdentity(captured.Configuration.HcsIdentity,this->m_LockedHcsIdentity)||
            ConfigurationFileContent!=std::string("\xEF\xBB\xBF")+SerializeConfiguration(captured.Configuration))
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
                L"The automatic checkpoint configuration changed before startup.");
        this->m_Configuration=std::move(captured.Configuration);
    }
    NanaBox::NormalizeNetworkAdapterIds(this->m_Configuration.NetworkAdapters);
    CheckpointArtifactRegistry artifactRegistry;auto artifactWorkingDirectory=CheckpointArtifactWorkingDirectory();
    if(!this->m_CheckpointArtifactRuntimeLease.empty())
    {artifactRegistry.ReleaseStoppedReferences(this->m_CheckpointArtifactRuntimeLease);this->m_CheckpointArtifactRuntimeLease.clear();}
    artifactRegistry.EnrollConfiguration(this->m_ConfigurationFilePath,artifactWorkingDirectory);
    RegisterCheckpointConfigurationImports(artifactRegistry,this->m_ConfigurationFilePath,this->m_Configuration,artifactWorkingDirectory);
    RegisterCheckpointConfigurationExposures(artifactRegistry,this->m_Configuration,artifactWorkingDirectory);
    this->m_CheckpointArtifactRuntimeLease=artifactRegistry.AcquireReferences(this->m_ConfigurationFilePath,
        ExistingCheckpointConfigurationReferences(this->m_Configuration,artifactWorkingDirectory),"Runtime",kernelId,{},this->m_Configuration.HcsIdentity.NamespaceId);
    bool artifactLeaseTransferred=false;
    auto artifactLeaseRollback=Mile::ScopeExitTaskHandler([&]()
    {
        if(!artifactLeaseTransferred&&!this->m_CheckpointArtifactRuntimeLease.empty())try
        {artifactRegistry.ReleaseStoppedReferences(this->m_CheckpointArtifactRuntimeLease);this->m_CheckpointArtifactRuntimeLease.clear();}catch(...){}
    });

    for (NanaBox::ScsiDeviceConfiguration& ScsiDevice
        : this->m_Configuration.ScsiDevices)
    {
        NanaBox::ValidateScsiDeviceConfiguration(HcsVmId, ScsiDevice);
    }

    if (this->m_Configuration.GuestStateFile.empty())
    {
        this->m_Configuration.GuestStateFile =
            kernelId + ".vmgs";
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
            kernelId + ".vmrs";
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

    Report("Validating network endpoints");
    // Validate every existing endpoint before modifying any host resource.
    for (auto const& Adapter : this->m_Configuration.NetworkAdapters)
        (void)NanaBox::HcnOpenOwnedEndpoint(winrt::guid(Adapter.EndpointId), this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name));

    Report("Preparing network endpoints");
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
            try { NanaBox::ComputeNetworkDeleteEndpoint(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Adapter); } catch (...) {}
        }
    });
    for (auto& Adapter : this->m_Configuration.NetworkAdapters)
    {
        NanaBox::ComputeNetworkDeleteEndpoint(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Adapter);
        if (Adapter.Connected)
        {
            NanaBox::ComputeNetworkCreateEndpoint(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Adapter, !this->m_Configuration.SaveStateFile.empty());
            CreatedEndpoints.push_back(Adapter);
        }
    }

    Report("Building compute configuration");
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
            artifactRegistry.RegisterDirectoryExposure(Path.c_str());
        }
    }
    for (auto const& Share : this->m_Configuration.VirtualSmbShares)
        NanaBox::ValidateVirtualSmbHostDirectory(Share);
    if(Devices.contains("VirtualSmb"))for(auto const& share:Devices.at("VirtualSmb").at("Shares"))
        artifactRegistry.RegisterDirectoryExposure(winrt::to_hstring(share.at("Path").get<std::string>()).c_str());
    Report("Creating compute system");
    artifactRegistry.ExtendReferences(this->m_CheckpointArtifactRuntimeLease,ExistingCheckpointConfigurationReferences(this->m_Configuration,artifactWorkingDirectory));
    this->m_VirtualMachine = winrt::make_self<NanaBox::ComputeSystem>(
        HcsVmId, winrt::to_hstring(HcsConfiguration),this->m_Configuration.HcsIdentity.NamespaceId);

    UINT_PTR Generation = ++this->m_VirtualMachineGeneration;
    this->m_VirtualMachine->SystemExited.add([Exited = std::move(Exited), Generation](winrt::hstring const&)
    {
        if (Exited) Exited(Generation);
    });

    Report("Applying network port policies");
    // Configure switch ports before guest CPUs can send any network traffic.
    for (auto const& Adapter : this->m_Configuration.NetworkAdapters)
        if (Adapter.Connected) NanaBox::ComputeNetworkApplyPortSettings(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Adapter);

    Report("Starting compute system");
    this->m_VirtualMachine->Start();
    this->m_UnverifiedNetworkAdapters.clear();

    Report("Configuring GPU");
    NanaBox::ComputeSystemUpdateGpu(
        this->m_VirtualMachine,
        this->m_Configuration.Gpu);

    this->m_VirtualMachineRunning = true;

    nlohmann::json Properties = nlohmann::json::parse(
        winrt::to_string(this->m_VirtualMachine->GetProperties()));
    this->m_VirtualMachineGuid = Properties["RuntimeId"];
    artifactRegistry.ActivateRuntimeReferences(this->m_CheckpointArtifactRuntimeLease,this->m_VirtualMachineGuid);
    Report("Preparing guest services");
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
    {CheckpointArtifactStore::Guard publication;::WriteAllTextToUtf8TextFile(this->m_ConfigurationFilePath, UpdatedContent, &ConfigurationFileContent);}
    this->m_PersistedConfigurationContent = std::string("\xEF\xBB\xBF") + UpdatedContent;
    this->m_OwnsVmResources = true;
    this->m_VirtualMachinePaused = false;
    this->m_PowerTransitionPending = false;
    this->m_Presence.Publish(this->m_ConfigurationFilePath, this->m_Configuration.Name, this->m_VirtualMachineGuid, "Running");
    Report("Ready");
    Initialized = true;
    artifactLeaseTransferred=true;
    // An acknowledged checkpoint object follows the protected retirement and
    // reclamation transaction. Starting a saved guest is not deletion authority.
    if (!RestoredPath.empty())try
    {if(!IsAcknowledgedCheckpointArtifact(RestoredPath))::MileDeleteFileIgnoreReadonlyAttribute(RestoredPath.c_str());}
    catch(...){::OutputDebugStringW(L"Saved-state cleanup remains pending verified artifact ownership.\n");}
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
            {"GpuEnabled", Gpu.EnableHostDriverStore}, {"GpuDevices", Selected}, {"HcsId", this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name)}, {"HcsNamespaceId",this->m_Configuration.HcsIdentity.NamespaceId},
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
    this->m_Presence.Reset();
    this->m_ProcessManager.reset();
    this->m_Plan9MountManager.reset();
    if (this->m_MirroredNetworking) this->m_MirroredNetworking->VmExited();
    this->m_MirroredNetworking.reset();
    this->m_VirtualMachine = nullptr;
    if(!this->m_CheckpointArtifactRuntimeLease.empty())try
    {
        CheckpointArtifactRegistry registry;registry.ReleaseStoppedReferences(this->m_CheckpointArtifactRuntimeLease);this->m_CheckpointArtifactRuntimeLease.clear();
        auto catalog=NativeCheckpointCoordinator(this->m_ConfigurationFilePath).List();
        auto operation=catalog.value("LastOperationId",std::string());
        if(!operation.empty())registry.ReconcilePublishedRetirement(this->m_ConfigurationFilePath,operation,CheckpointArtifactWorkingDirectory());
    }
    catch(...){::OutputDebugStringW(L"Checkpoint artifact references remain retained pending verified stopped-owner maintenance.\n");}
    if (this->m_OwnsVmResources)
    {
        for (auto const& Adapter : this->m_Configuration.NetworkAdapters)
        {
            try { NanaBox::ComputeNetworkDeleteEndpoint(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Adapter); }
            catch (...) { ::OutputDebugStringW(Mile::WinRT::ToHResultError().message().c_str()); }
        }
    }
    this->m_OwnsVmResources = false;
}
 nlohmann::json NanaBox::VirtualMachineRuntime::ExecuteGuestProcessRequest(nlohmann::json const& value)
 {
     auto request=HcsWorkflows::ParseProcessRequest(value);
     if(!this->m_VirtualMachineRunning||this->m_VirtualMachinePaused||this->m_PowerTransitionPending||!this->m_VirtualMachine||
         this->m_VirtualMachineGuid.empty()||request.RuntimeId!=CanonicalNativeCheckpointId(this->m_VirtualMachineGuid))
         throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),L"Refresh a running, unpaused runtime before process work.");
     if(!this->m_ProcessManager)this->m_ProcessManager=std::make_unique<HcsWorkflows::OwnedProcessManager>(
         this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name),this->m_VirtualMachineGuid,this->m_Configuration.HcsIdentity.NamespaceId);
     return this->m_ProcessManager->Execute(request);
 }
void NanaBox::VirtualMachineRuntime::SetPaused(bool Paused)
{
    if (!Paused && !this->m_UnverifiedNetworkAdapters.empty())
        throw winrt::hresult_illegal_method_call(L"Disconnect or repair the adapter with an unverified port policy before resuming the guest.");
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
    this->m_Presence.Publish(this->m_ConfigurationFilePath, this->m_Configuration.Name, this->m_VirtualMachineGuid, Paused ? "Paused" : "Running");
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
    if(Original.MemorySize>UINT64_MAX/(1024ull*1024))throw winrt::hresult_invalid_argument();
    RequireCheckpointAvailableSpace(Path,Original.MemorySize*1024ull*1024);
    if (::PathFileExistsW(Path.c_str())) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_FILE_EXISTS));
    nlohmann::json Options = {{"SaveType", "ToFile"}, {"SaveStateFilePath", winrt::to_string(Path)}};
    auto SavedContent = NanaBox::SerializeConfiguration(Saved);
    auto PublishedContent = std::string("\xEF\xBB\xBF") + SavedContent;
    // The restricted VM worker needs an existing, authorized destination.
    // Grant access only to this VM, as for the guest/runtime files at startup.
    winrt::check_hresult(::HcsCreateEmptyRuntimeStateFile(Path.c_str()));
    bool SaveFileTransferred = false;
    auto RemoveUnusedSave = Mile::ScopeExitTaskHandler([&]()
    {
        if (!SaveFileTransferred) ::DeleteFileW(Path.c_str());
    });
    winrt::check_hresult(::HcsGrantVmAccess(winrt::to_hstring(Original.HcsIdentity.KernelName(Original.Name)).c_str(), Path.c_str()));
    if(!this->m_CheckpointArtifactRuntimeLease.empty())CheckpointArtifactRegistry().ExtendReferences(this->m_CheckpointArtifactRuntimeLease,{{Path,CheckpointArtifactKind::MemoryState}});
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
    Operations.Save = [&]()
    {
        // SaveStateTransaction owns cleanup once it attempts the save. It must
        // retain a published state file if configuration rollback fails.
        SaveFileTransferred = true;
        this->m_VirtualMachine->Save(winrt::to_hstring(Options.dump()));
    };
    Operations.Publish = [&]()
    {
        CheckpointArtifactStore::Guard publication;
        ::WriteAllTextToUtf8TextFile(this->m_ConfigurationFilePath, SavedContent, &Expected);
        this->m_Configuration = Saved;
        this->m_PersistedConfigurationContent = PublishedContent;
    };
    Operations.Unpublish = [&]()
    {
        CheckpointArtifactStore::Guard publication;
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
    this->m_Presence.Publish(this->m_ConfigurationFilePath, this->m_Configuration.Name, this->m_VirtualMachineGuid, "Stopping");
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
    bool GuestShutdownSubmitted = false;
    try
    {
        auto Runtime = winrt::guid(this->m_VirtualMachineGuid);
        nlohmann::json Capabilities;
        HRESULT CapabilityError = S_OK;
        winrt::hstring CapabilityMessage;
        // A successful native request need not mean that the guest has a
        // shutdown integration device. Select the explicitly enabled provider
        // before submitting any power operation when that channel is absent.
        try { Capabilities = NanaBox::QueryGuestLinuxLifecycle(Runtime); }
        catch (...)
        {
            auto Error = Mile::WinRT::ToHResultError();
            CapabilityError = Error.code(); CapabilityMessage = Error.message();
        } // Guests without this optional service keep native power.
        auto GuestAvailable = [&]()
        {
            return Capabilities.is_object() && Capabilities.value("Supported", false) &&
                Capabilities.contains("GuestToolShutdown") &&
                Capabilities.at("GuestToolShutdown").is_object() &&
                Capabilities.at("GuestToolShutdown").value("Enabled", false) &&
                Capabilities.at("GuestToolShutdown").value("Available", false);
        };
        auto SubmitGuestShutdown = [&]()
        {
            if (!GuestAvailable())
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED),
                    L"Native shutdown is unavailable. Enable normal shutdown in a compatible NanaBox guest service.");
            auto Boot = Capabilities.at("GuestToolShutdown").at("BootId").get<std::string>();
            if (CanonicalNativeCheckpointId(Boot) != Boot)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_DATA),
                    L"The guest did not provide a valid boot identity for normal shutdown.");
            GUID Operation{};winrt::check_hresult(::CoCreateGuid(&Operation));
            auto Nonce = CanonicalNativeCheckpointId(winrt::to_string(::FromGuid(Operation)));
            // Lost acknowledgement cannot prove that shutdown did not start.
            GuestShutdownSubmitted = true;
            this->m_PowerTransitionPending = true;
    this->m_Presence.Publish(this->m_ConfigurationFilePath, this->m_Configuration.Name, this->m_VirtualMachineGuid, "Stopping");
            (void)NanaBox::RequestGuestLinuxShutdown(Runtime, Boot, Nonce);
        };
        auto ExplicitlyAbsent = [&](char const* Key)
        {
            return Capabilities.contains(Key) && Capabilities.at(Key).is_boolean() &&
                !Capabilities.at(Key).get<bool>();
        };
        if (GuestAvailable() && (ExplicitlyAbsent("ShutdownIntegrationDeviceExposed") ||
            ExplicitlyAbsent("ShutdownIntegrationDriverBound")))
        {
            SubmitGuestShutdown();
        }
        else
        {
            try { this->m_VirtualMachine->Shutdown(); }
            catch (winrt::hresult_error const& NativeError)
            {
                // Never issue a second operation after native success, timeout
                // or an uncertain failure. Only unsupported permits fallback.
                if (NativeError.code() != HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED) &&
                    NativeError.code() != E_NOTIMPL) throw;
                if (FAILED(CapabilityError))
                    throw winrt::hresult_error(CapabilityError,
                        winrt::hstring(std::wstring(L"Native shutdown is unavailable; guest capability query failed: ") + CapabilityMessage.c_str()));
                SubmitGuestShutdown();
            }
        }
    }
    catch (...)
    {
        if (WasPaused && !GuestShutdownSubmitted) { try { this->SetPaused(true); } catch (...) {} }
        throw;
    }
    this->m_PowerTransitionPending = true;
    this->m_Presence.Publish(this->m_ConfigurationFilePath, this->m_Configuration.Name, this->m_VirtualMachineGuid, "Stopping");
}

void NanaBox::VirtualMachineRuntime::ForcePowerOff()
{
    if (!this->m_VirtualMachineRunning || !this->m_VirtualMachine)
        throw winrt::hresult_error(E_FAIL, L"The virtual machine is not running.");
    this->m_VirtualMachine->Terminate();
    this->m_PowerTransitionPending = true;
    this->m_Presence.Publish(this->m_ConfigurationFilePath, this->m_Configuration.Name, this->m_VirtualMachineGuid, "Stopping");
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

void NanaBox::VirtualMachineRuntime::AttachNetworkAdapter(NetworkAdapterConfiguration& Adapter)
{
    Adapter.Connected = false;
    auto AttachedConfiguration = Adapter;
    AttachedConfiguration.Connected = true;
    NanaBox::ComputeSystemAddNetworkAdapter(this->m_VirtualMachine, AttachedConfiguration);
    Adapter.Connected = true;
    try
    {
        NanaBox::ComputeNetworkApplyPortSettings(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Adapter);
        this->m_UnverifiedNetworkAdapters.erase(Adapter.EndpointId);
    }
    catch (...)
    {
        auto Failure = Mile::WinRT::ToHResultError();
        try
        {
            NanaBox::ComputeSystemRemoveNetworkAdapter(this->m_VirtualMachine, Adapter);
            Adapter.Connected = false;
            this->m_UnverifiedNetworkAdapters.erase(Adapter.EndpointId);
        }
        catch (...)
        {
            this->m_UnverifiedNetworkAdapters.insert(Adapter.EndpointId);
            throw winrt::hresult_error(Failure.code(), Failure.message() +
                L"\nThe guest remains paused because adapter rollback failed: " + Mile::WinRT::ToHResultError().message());
        }
        throw Failure;
    }
}

void NanaBox::VirtualMachineRuntime::SetNetworkAdapterConnected(size_t Index, bool Connected)
{
    if (!this->m_VirtualMachineRunning || this->m_PowerTransitionPending || !this->m_VirtualMachine)
        throw winrt::hresult_illegal_method_call();
    auto& Current = this->m_Configuration.NetworkAdapters.at(Index);
    if (Current.Connected == Connected) return;
    auto Expected = ::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
    if (Expected != this->m_PersistedConfigurationContent)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"Reload pending configuration changes before changing the network connection.");
    // Removing an adapter cannot expose an unconfigured port. HCS rejects
    // device modification while paused on some hosts, so do not pause merely
    // to disconnect an already configured adapter.
    bool OwnPause = Connected && Current.PortSettings.Configured && !this->m_VirtualMachinePaused;
    if (OwnPause) this->SetPaused(true);
    bool Finished = false;
    auto Resume = [&]() { if (OwnPause && this->m_UnverifiedNetworkAdapters.empty()) this->SetPaused(false); };
    auto Guard = Mile::ScopeExitTaskHandler([&]() { if (!Finished) try { Resume(); } catch (...) {} });
    auto Desired = Current;
    Desired.Connected = Connected;
    bool CreatedEndpoint = false;
    if (Connected)
    {
        auto Endpoint = NanaBox::HcnOpenOwnedEndpoint(winrt::guid(Current.EndpointId), this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name));
        if (!Endpoint)
        {
            NanaBox::ComputeNetworkCreateEndpoint(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Desired);
            CreatedEndpoint = true;
        }
        try { this->AttachNetworkAdapter(Desired); }
        catch (...)
        {
            auto Failure = Mile::WinRT::ToHResultError();
            if (Desired.Connected) Current = Desired;
            if (CreatedEndpoint && !Desired.Connected)
                try { NanaBox::ComputeNetworkDeleteEndpoint(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Desired); }
                catch (...) { throw winrt::hresult_error(Failure.code(), Failure.message() + L"\nEndpoint cleanup: " + Mile::WinRT::ToHResultError().message()); }
            throw Failure;
        }
    }
    else
    {
        NanaBox::ComputeSystemRemoveNetworkAdapter(this->m_VirtualMachine, Current);
        this->m_UnverifiedNetworkAdapters.erase(Current.EndpointId);
    }

    auto Updated = this->m_Configuration;
    Updated.NetworkAdapters[Index] = Desired;
    try
    {
        auto Content = NanaBox::SerializeConfiguration(Updated);
        ::WriteAllTextToUtf8TextFile(this->m_ConfigurationFilePath, Content, &Expected);
        this->m_Configuration = std::move(Updated);
        this->m_PersistedConfigurationContent = std::string("\xEF\xBB\xBF") + Content;
    }
    catch (...)
    {
        auto Failure = Mile::WinRT::ToHResultError();
        try
        {
            if (Connected)
            {
                NanaBox::ComputeSystemRemoveNetworkAdapter(this->m_VirtualMachine, Desired);
                this->m_UnverifiedNetworkAdapters.erase(Desired.EndpointId);
            }
            else
            {
                if (Current.PortSettings.Configured && !this->m_VirtualMachinePaused)
                {
                    // Persistence failed after a successful disconnect. A live
                    // rollback would expose the port before policies are applied.
                    // Keep the safe observed state and report the original error.
                    Current.Connected = false;
                    throw winrt::hresult_error(E_FAIL,
                        L"The adapter remains disconnected because restoring its port policies safely requires a stopped guest.");
                }
                auto Restored = Current;
                try { this->AttachNetworkAdapter(Restored); }
                catch (...) { Current = Restored; throw; }
            }
        }
        catch (...)
        {
            // Retain the actual runtime state when recovery fails.
            if (Connected) Current = Desired;
            throw winrt::hresult_error(Failure.code(), Failure.message() + L"\nRestore network connection: " + Mile::WinRT::ToHResultError().message());
        }
        if (CreatedEndpoint)
            try { NanaBox::ComputeNetworkDeleteEndpoint(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Desired); }
            catch (...) { throw winrt::hresult_error(Failure.code(), Failure.message() + L"\nEndpoint cleanup: " + Mile::WinRT::ToHResultError().message()); }
        throw Failure;
    }
    Resume(); Finished = true;
}

void NanaBox::VirtualMachineRuntime::ApplyDeviceConfiguration(VirtualMachineConfiguration& Configuration, std::wstring& Errors)
{
    if (!this->m_VirtualMachineRunning || !this->m_VirtualMachine || this->m_PowerTransitionPending)
        throw winrt::hresult_error(E_PENDING, L"The virtual machine is changing power state.");
    auto Report = [&](std::wstring const& Setting)
    {
        auto Error = Mile::WinRT::ToHResultError();
        Errors += Setting + L": " + Error.message().c_str() + L"\n";
    };
    NanaBox::NormalizeNetworkAdapterIds(Configuration.NetworkAdapters);
    if(!NanaBox::SameRunningHcsCreationOptions(this->m_Configuration,Configuration))
        throw winrt::hresult_illegal_method_call(
            L"These HCS device, processor or memory options require a full VM shutdown and startup. The live devices were not changed.");
    if(this->m_CheckpointArtifactRuntimeLease.empty())throw winrt::hresult_illegal_method_call(L"Restart this runtime before changing tracked storage references.");
    CheckpointArtifactRegistry artifactRegistry;auto workingDirectory=CheckpointArtifactWorkingDirectory();
    RegisterCheckpointConfigurationImports(artifactRegistry,this->m_ConfigurationFilePath,Configuration,workingDirectory);
    artifactRegistry.ExtendReferences(this->m_CheckpointArtifactRuntimeLease,ExistingCheckpointConfigurationReferences(Configuration,workingDirectory));
    RegisterCheckpointConfigurationExposures(artifactRegistry,Configuration,workingDirectory);
    if (this->m_Configuration.MemorySize != Configuration.MemorySize)
    {
        try
        {
            NanaBox::ComputeSystemUpdateMemorySize(
                this->m_VirtualMachine,
                Configuration.MemorySize);
            this->m_Configuration.MemorySize =
                Configuration.MemorySize;
        }
        catch (...)
        {
            Report(L"Memory");
        }
    }

    if (0 != ::_stricmp(
        this->m_Configuration.ComPorts.ComPort1.c_str(),
        Configuration.ComPorts.ComPort1.c_str()))
    {
        try
        {
            if (this->m_Configuration.ComPorts.ComPort1.empty())
            {
                NanaBox::ComputeSystemAddComPort(
                    this->m_VirtualMachine,
                    0,
                    Configuration.ComPorts.ComPort1);
            }
            else if (Configuration.ComPorts.ComPort1.empty())
            {
                NanaBox::ComputeSystemRemoveComPort(
                    this->m_VirtualMachine,
                    0,
                    this->m_Configuration.ComPorts.ComPort1);
            }
            else
            {
                NanaBox::ComputeSystemUpdateComPort(
                    this->m_VirtualMachine,
                    0,
                    Configuration.ComPorts.ComPort1);
            }

            this->m_Configuration.ComPorts.ComPort1 =
                Configuration.ComPorts.ComPort1;
        }
        catch (...)
        {
            Report(L"COM1");
        }
    }

    if (0 != ::_stricmp(
        this->m_Configuration.ComPorts.ComPort2.c_str(),
        Configuration.ComPorts.ComPort2.c_str()))
    {
        try
        {
            if (this->m_Configuration.ComPorts.ComPort2.empty())
            {
                NanaBox::ComputeSystemAddComPort(
                    this->m_VirtualMachine,
                    1,
                    Configuration.ComPorts.ComPort2);
            }
            else if (Configuration.ComPorts.ComPort2.empty())
            {
                NanaBox::ComputeSystemRemoveComPort(
                    this->m_VirtualMachine,
                    1,
                    this->m_Configuration.ComPorts.ComPort2);
            }
            else
            {
                NanaBox::ComputeSystemUpdateComPort(
                    this->m_VirtualMachine,
                    1,
                    Configuration.ComPorts.ComPort2);
            }

            this->m_Configuration.ComPorts.ComPort2 =
                Configuration.ComPorts.ComPort2;
        }
        catch (...)
        {
            Report(L"COM2");
        }
    }

    if (this->m_Configuration.Gpu.AssignmentMode != Configuration.Gpu.AssignmentMode ||
        this->m_Configuration.Gpu.SelectedDevices != Configuration.Gpu.SelectedDevices)
    try
    {
        NanaBox::ComputeSystemUpdateGpu(
            this->m_VirtualMachine,
            Configuration.Gpu);
        this->m_Configuration.Gpu.AssignmentMode = Configuration.Gpu.AssignmentMode;
        this->m_Configuration.Gpu.SelectedDevices = Configuration.Gpu.SelectedDevices;
        this->PublishPlan9Inventory();
    }
    catch (...)
    {
        Report(L"GPU assignment");
    }

    {
        auto ReportAdapter = [&](NanaBox::NetworkAdapterConfiguration const& Adapter, char const* Operation)
        {
            Report(winrt::to_hstring(std::string(Operation) + " network adapter " + Adapter.EndpointId).c_str());
        };
        bool HasPortPolicies = std::any_of(Configuration.NetworkAdapters.begin(), Configuration.NetworkAdapters.end(),
            [](auto const& Adapter) { return Adapter.PortSettings.Configured; }) ||
            std::any_of(this->m_Configuration.NetworkAdapters.begin(), this->m_Configuration.NetworkAdapters.end(),
                [](auto const& Adapter) { return Adapter.PortSettings.Configured; });
        bool NetworkChanged = Configuration.NetworkAdapters.size() != this->m_Configuration.NetworkAdapters.size();
        for (auto const& Adapter : Configuration.NetworkAdapters)
        {
            auto Previous = std::find_if(this->m_Configuration.NetworkAdapters.begin(), this->m_Configuration.NetworkAdapters.end(),
                [&](auto const& Entry) { return Entry.EndpointId == Adapter.EndpointId; });
            if (Previous == this->m_Configuration.NetworkAdapters.end() || !NanaBox::SameNetworkAdapter(*Previous, Adapter)) NetworkChanged = true;
        }
        bool OwnPause = HasPortPolicies && NetworkChanged && !this->m_VirtualMachinePaused;
        if (OwnPause) this->SetPaused(true);
        auto Resume = Mile::ScopeExitTaskHandler([&]()
        {
            if (OwnPause && this->m_UnverifiedNetworkAdapters.empty())
                try { this->SetPaused(false); } catch (...) { Report(L"Resume after network configuration"); }
        });
        this->m_Configuration.NetworkAdapters = NanaBox::ReconcileNetworkAdapters(
            this->m_Configuration.NetworkAdapters, Configuration.NetworkAdapters,
            [&](NanaBox::NetworkAdapterConfiguration& Adapter)
            {
                if (Adapter.Connected)
                {
                    NanaBox::ComputeSystemRemoveNetworkAdapter(this->m_VirtualMachine, Adapter);
                    Adapter.Connected = false;
                    this->m_UnverifiedNetworkAdapters.erase(Adapter.EndpointId);
                }
                NanaBox::ComputeNetworkDeleteEndpoint(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Adapter);
            },
            [&](NanaBox::NetworkAdapterConfiguration& Adapter)
            {
                NanaBox::ComputeNetworkDeleteEndpoint(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Adapter);
                NanaBox::ComputeNetworkCreateEndpoint(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Adapter);
                try
                {
                    this->AttachNetworkAdapter(Adapter);
                }
                catch (...)
                {
                    if (!Adapter.Connected)
                        try { NanaBox::ComputeNetworkDeleteEndpoint(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name), Adapter); } catch (...) {}
                    throw;
                }
            },
            ReportAdapter);
    }

    {
        NanaBox::NormalizeScsiTopology(this->m_Configuration);
        NanaBox::NormalizeScsiTopology(Configuration);
        std::map<std::string, std::string> BackingIdentities;
        auto Identity = [&](auto const& Device) -> std::string const&
        {
            auto Key = std::to_string(static_cast<unsigned>(Device.Type)) + ":" + Device.Path;
            auto Found = BackingIdentities.find(Key);
            if (Found == BackingIdentities.end())
                Found = BackingIdentities.emplace(Key, NanaBox::GetScsiBackingIdentity(Device)).first;
            return Found->second;
        };
        auto SameBacking = [&](auto const& Left, auto const& Right)
        {
            return Left.Type == Right.Type && !Left.Path.empty() && !Right.Path.empty() && Identity(Left) == Identity(Right);
        };
        try
        {
            this->m_Configuration.ScsiDevices = NanaBox::ReconcileScsiDevices(
                this->m_Configuration, Configuration, SameBacking,
                [&](auto const& Device)
                {
                    NanaBox::ValidateScsiDeviceConfiguration(winrt::to_hstring(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name)), Device);
                    NanaBox::ComputeSystemAddScsiDevice(this->m_VirtualMachine, Device);
                },
                [&](auto const& Device)
                {
                    NanaBox::ValidateScsiDeviceConfiguration(winrt::to_hstring(this->m_Configuration.HcsIdentity.KernelName(this->m_Configuration.Name)), Device);
                    NanaBox::ComputeSystemUpdateScsiDevice(this->m_VirtualMachine, Device);
                },
                [&](char const* Operation, auto const& Device)
                {
                    Report((std::wstring(winrt::to_hstring(Operation)) + L" SCSI device " +
                        winrt::to_hstring(Device.ControllerId).c_str() + L":" + std::to_wstring(Device.Location)).c_str());
                });
            for (auto& Controller : this->m_Configuration.ScsiControllers)
                for (auto const& Desired : Configuration.ScsiControllers)
                    if (NanaBox::ScsiControllerKey(Controller.Id) == NanaBox::ScsiControllerKey(Desired.Id)) Controller.Name = Desired.Name;
        }
        catch (...) { Report(L"SCSI configuration"); }
    }

    {
        auto const& Current = this->m_Configuration.Plan9Shares;
        auto const& Desired = Configuration.Plan9Shares;
        auto SameProvider = [](auto const& Left, auto const& Right)
        {
            return NanaBox::MakeHcsPlan9Share(Left) == NanaBox::MakeHcsPlan9Share(Right);
        };
        bool Changed = Current.size() != Desired.size() ||
            !std::equal(Current.begin(), Current.end(), Desired.begin(), Desired.end(),
                [&](auto const& Left, auto const& Right)
                { return Left.AutoMount == Right.AutoMount && SameProvider(Left, Right); });
        if (Changed)
        {
            try
            {
                if (this->m_Configuration.GuestType != NanaBox::GuestType::Linux || this->m_VirtualMachinePaused)
                    throw winrt::hresult_invalid_argument(L"Live Plan 9 changes require a running Linux guest.");
                for (auto const& Share : Desired)
                {
                    NanaBox::ValidatePlan9HostDirectory(Share);
                    for (auto const& Builtin : this->m_Plan9Builtins)
                    {
                        NanaBox::Plan9ShareConfiguration Identity;
                        Identity.Name = Builtin.at("Name").get<std::string>();
                        if (NanaBox::EqualPlan9ShareName(Share, Identity))
                            throw winrt::hresult_invalid_argument(L"The share name is reserved for the host driver store.");
                    }
                }
                // No inventory update can remount a share during its removal.
                this->m_Plan9MountManager.reset();
                this->m_Configuration.Plan9Shares = NanaBox::ReconcilePlan9Shares(
                    Current, Desired, NanaBox::EqualPlan9ShareName, SameProvider,
                    [&](auto const& Share)
                    {
                        NanaBox::PrepareGuestPlan9ShareRemoval(winrt::guid(this->m_VirtualMachineGuid),
                            Share.Name, Share.Port);
                    },
                    [&](auto const& Share)
                    {
                        NanaBox::ComputeSystemModifyPlan9Share(this->m_VirtualMachine, Share, false);
                    },
                    [&](auto const& Share)
                    {
                        NanaBox::ComputeSystemModifyPlan9Share(this->m_VirtualMachine, Share, true);
                    },
                    [&](auto const& Share, char const* Action)
                    {
                        Report(winrt::to_hstring(std::string(Action) + " Plan9 share " + Share.Name).c_str());
                    });
            }
            catch (...)
            {
                Report(L"Plan9 shares");
            }
            try { this->PublishPlan9Inventory(); }
            catch (...) { Report(L"Publish Plan9 inventory"); }
        }
    }

    {
        auto const& Current = this->m_Configuration.VirtualSmbShares;
        auto const& Desired = Configuration.VirtualSmbShares;
        auto SameProvider = [](auto const& Left, auto const& Right)
        {
            return NanaBox::MakeHcsVirtualSmbShare(Left) == NanaBox::MakeHcsVirtualSmbShare(Right);
        };
        bool Changed = Current.size() != Desired.size() ||
            !std::equal(Current.begin(), Current.end(), Desired.begin(), Desired.end(),
                [&](auto const& Left, auto const& Right)
                { return Left.AutoMount == Right.AutoMount && SameProvider(Left, Right); });
        if (Changed)
        {
            try
            {
                if (this->m_Configuration.GuestType != NanaBox::GuestType::Windows || this->m_VirtualMachinePaused)
                    throw winrt::hresult_invalid_argument(L"Live VSMB changes require a running Windows guest.");
                NanaBox::ValidatePlan9Shares(Configuration);
                this->m_Configuration.VirtualSmbShares = NanaBox::ReconcileVirtualSmbAdditions(
                    Current, Desired, NanaBox::EqualVirtualSmbShareName, SameProvider,
                    [&](auto const& Share)
                    {
                        if (this->m_VirtualSmbManifest.empty())
                            throw winrt::hresult_invalid_argument(L"Configure the first VSMB export while the VM is off.");
                        // Prepare the inventory entry before invoking HCS. Publish it only on success.
                        auto Entry = nlohmann::json{{"Name", Share.Name}, {"AutoMount", Share.AutoMount},
                            {"ReadOnly", Share.ReadOnly}, {"NoDirectmap", Share.NoDirectmap}};
                        auto Inventory = this->m_VirtualSmbManifest;
                        Inventory.push_back(std::move(Entry));
                        NanaBox::ComputeSystemAddVirtualSmbShare(this->m_VirtualMachine, Share);
                        this->m_VirtualSmbManifest = std::move(Inventory);
                    },
                    [&](auto const& Share, char const* Action)
                    {
                        auto Label = winrt::to_hstring(std::string(Action) + " VSMB share " + Share.Name);
                        if (std::string_view(Action) == "Add") Report(Label.c_str());
                        else if (std::string_view(Action) == "Limit")
                            Errors += std::wstring(Label.c_str()) + L": The VSMB share limit has been reached.\n";
                        else Errors += std::wstring(Label.c_str()) + L": Shut down the VM before removing or replacing a VSMB export.\n";
                    });
                for (auto& Entry : this->m_VirtualSmbManifest)
                    for (auto const& Share : this->m_Configuration.VirtualSmbShares)
                        if (Entry.at("Name") == Share.Name) Entry["AutoMount"] = Share.AutoMount;
            }
            catch (...)
            {
                Report(L"VSMB shares");
            }
            try { this->PublishPlan9Inventory(); }
            catch (...) { Report(L"Publish VSMB inventory"); }
        }
    }

}

void NanaBox::VirtualMachineRuntime::ReloadConfiguration()
{
    if (!this->m_VirtualMachineRunning || !this->m_VirtualMachine || this->m_PowerTransitionPending)
        throw winrt::hresult_error(E_PENDING, L"The virtual machine is changing power state.");
    auto Expected = ::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
    auto Desired = NanaBox::DeserializeConfiguration(Expected);
    std::wstring Errors;
    this->ApplyDeviceConfiguration(Desired, Errors);
    this->m_Configuration.HasCheckpointSettings=Desired.HasCheckpointSettings;
    this->m_Configuration.CheckpointSettings=Desired.CheckpointSettings;
    // Presentation properties do not modify the compute system. A connection
    // frontend validates and applies them when initializing its own RDP client.
    this->m_Configuration.Keyboard = Desired.Keyboard;
    this->m_Configuration.EnhancedSession = Desired.EnhancedSession;
    auto& Video = this->m_Configuration.VideoMonitor;
    Video.DisableBasicSessionDpiScaling = Desired.VideoMonitor.DisableBasicSessionDpiScaling;
    Video.EnableDpiScalingValueOverride = Desired.VideoMonitor.EnableDpiScalingValueOverride;
    Video.OverriddenDpiScalingValue = Desired.VideoMonitor.OverriddenDpiScalingValue;
    Video.EnableContentResizing = Desired.VideoMonitor.EnableContentResizing;
    Video.ShowFullScreenModeConnectionBar = Desired.VideoMonitor.ShowFullScreenModeConnectionBar;
    auto Actual = NanaBox::SerializeConfiguration(this->m_Configuration);
    {CheckpointArtifactStore::Guard publication;::WriteAllTextToUtf8TextFile(this->m_ConfigurationFilePath, Actual, &Expected);}
    this->m_PersistedConfigurationContent = std::string("\xEF\xBB\xBF") + Actual;
    if (!Errors.empty()) throw winrt::hresult_error(E_FAIL, winrt::hstring(Errors));
}
