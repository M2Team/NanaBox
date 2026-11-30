#pragma once

#include "ConfigurationManager.h"
#include "MirroredNetworking.h"
#include "CheckpointPolicy.h"
#include "NativeCheckpointRequest.h"
#include "HcsOwnedProcessManager.h"
#include "RuntimePresence.h"
#include <optional>
#include <functional>
#include <memory>
#include <utility>
#include <set>

namespace NanaBox
{
    enum class RuntimeStartReason { Normal, CheckpointContinuation };
    // The runtime owns HCS handles and only its own endpoints. A frontend
    // marshals exit notifications to its owner thread before cleaning up.
    class VirtualMachineRuntime
    {
    public:
        using ExitCallback = std::function<void(UINT_PTR)>;

        explicit VirtualMachineRuntime(std::wstring const& ConfigurationFilePath)
            : m_ConfigurationFilePath(ConfigurationFilePath) {}

        VirtualMachineRuntime(VirtualMachineRuntime const&) = delete;
        VirtualMachineRuntime& operator=(VirtualMachineRuntime const&) = delete;

        void Start(ExitCallback Exited, std::function<void(char const*)> Progress = {},RuntimeStartReason Reason = RuntimeStartReason::Normal);
        void SetPaused(bool Paused);
        void SaveAndStop();
        void ReloadConfiguration();
        void RequestShutdown();
        void ForcePowerOff();
        void SetNetworkAdapterConnected(size_t Index, bool Connected);
        nlohmann::json ListNativeCheckpoints() const;
        nlohmann::json CaptureNativeCheckpoint(std::string const& Name, CheckpointPolicy const& Policy,
            ExitCallback Exited, std::function<void(char const*)> Progress = {},
            std::optional<std::uint64_t> ExpectedRevision = {});
        nlohmann::json RestoreNativeCheckpoint(std::string const& Id,std::optional<std::uint64_t> ExpectedRevision = {});
        nlohmann::json RemoveNativeCheckpointLeaf(std::string const& Id,std::optional<std::uint64_t> ExpectedRevision = {});
        nlohmann::json ExecuteNativeCheckpointRequest(nlohmann::json const& Request,ExitCallback Exited,
            std::function<void(char const*)> Progress = {});
        bool AcceptExit(UINT_PTR Generation);
        nlohmann::json ExecuteGuestProcessRequest(nlohmann::json const& Request);

        bool IsRunning() const noexcept { return m_VirtualMachineRunning; }
        bool IsPaused() const noexcept { return m_VirtualMachinePaused; }
        bool IsPowerTransitionPending() const noexcept { return m_PowerTransitionPending; }
        VirtualMachineConfiguration const& Configuration() const noexcept { return m_Configuration; }
        std::string const& RuntimeId() const noexcept { return m_VirtualMachineGuid; }
        UINT_PTR Generation() const noexcept { return m_VirtualMachineGeneration; }

    protected:
        void ApplyDeviceConfiguration(VirtualMachineConfiguration& Configuration, std::wstring& Errors);
        void PublishPlan9Inventory();
        void AttachNetworkAdapter(NetworkAdapterConfiguration& Adapter);
        void ReleaseExitedResources();

        RuntimePresence m_Presence;
        std::wstring m_ConfigurationFilePath;
        NanaBox::VirtualMachineConfiguration m_Configuration;
        winrt::com_ptr<NanaBox::ComputeSystem> m_VirtualMachine;
        std::unique_ptr<NanaBox::MirroredNetworking> m_MirroredNetworking;
        std::unique_ptr<NanaBox::Plan9MountManager> m_Plan9MountManager;
        std::unique_ptr<HcsWorkflows::OwnedProcessManager> m_ProcessManager;
        nlohmann::json m_Plan9Builtins = nlohmann::json::array();
        nlohmann::json m_VirtualSmbManifest = nlohmann::json::array();
        std::string m_VirtualMachineGuid;
        bool m_VirtualMachineRunning = false;
        bool m_VirtualMachinePaused = false;
        bool m_PowerTransitionPending = false;
        std::set<std::string> m_UnverifiedNetworkAdapters;
        bool m_OwnsVmResources = false;
        UINT_PTR m_VirtualMachineGeneration = 0;
        winrt::handle m_VmMutex;
        std::string m_LockedVmName;
        HcsNamespaceIdentity m_LockedHcsIdentity;
        std::string m_PersistedConfigurationContent;
        std::string m_CheckpointArtifactRuntimeLease;
    };
}
