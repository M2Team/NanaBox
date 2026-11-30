/*
 * PROJECT:    NanaBox
 * FILE:       NanaBox.Configuration.Specification.h
 * PURPOSE:    Definition for the Virtual Machine Configuration Specification
 *
 * LICENSE:    The MIT License
 *
 * MAINTAINER: MouriNaruto (Kenji.Mouri@outlook.com)
 */

#ifndef NANABOX_CONFIGURATION_SPECIFICATION
#define NANABOX_CONFIGURATION_SPECIFICATION

#if (defined(__cplusplus) && __cplusplus >= 201703L)
#elif (defined(_MSVC_LANG) && _MSVC_LANG >= 201703L)
#else
#error "[NanaBox] You should use a C++ compiler with the C++17 standard."
#endif

#include <Windows.h>

#include <cstdint>
#include <map>
#include <string>
#include <vector>
#include "GuestFilesystemAccess.h"
#include "CheckpointPolicy.h"
#include "HcsNetworkAdapterOptions.h"
#include "HcsComputeOptions.h"
#include "HcsGuestServicesOptions.h"
#include "HcsNamespaceIdentity.h"

namespace NanaBox
{
    enum class GuestType : std::int32_t
    {
        Unknown = 0,
        Windows = 1,
        Linux = 2,
    };

    enum class UefiConsoleMode : std::int32_t
    {
        Disabled = 0,
        Default = 1,
        ComPort1 = 2,
        ComPort2 = 3,
    };

    enum class GpuAssignmentMode : std::int32_t
    {
        Disabled = 0,
        Default = 1,
        List = 2,
        Mirror = 3,
    };

    enum class ScsiDeviceType : std::int32_t
    {
        Unknown = 0, // Private and only used for configuration parsing.
        VirtualDisk = 1,
        VirtualImage = 2,
        PhysicalDevice = 3,
    };

    struct ComPortsConfiguration
    {
        UefiConsoleMode UefiConsole = UefiConsoleMode::Disabled;
        std::string ComPort1;
        std::string ComPort2;
    };

    struct GpuConfiguration
    {
        GpuAssignmentMode AssignmentMode = GpuAssignmentMode::Disabled;
        bool EnableHostDriverStore = false;
        std::map<std::string, std::uint16_t> SelectedDevices;
    };

    struct NetworkPortConfiguration
    {
        bool Configured = false;
        bool AllowMacSpoofing = false;
        bool AllowDhcpServer = true;
        bool RouterGuard = false;
        std::uint32_t VlanId = 0;
        std::uint64_t MinimumBandwidth = 0; // Bits per second; zero means no reservation.
        std::uint64_t MaximumBandwidth = 0; // Bits per second; zero means unlimited.
        std::string PortMirroring = "None";
        bool AllowTeaming = false;
        bool VmqEnabled = true;
        std::uint32_t IpsecOffloadMaximumSecurityAssociation = 512; // Zero disables offload.
    };

    struct NetworkAdapterConfiguration
    {
        bool Connected = false;
        std::string MacAddress;
        std::string MacAddressMode; // Empty preserves legacy behavior; Dynamic or Static is explicit.
        std::string EndpointId;
        std::string NetworkId;
        std::string FirewallCreatorId;
        NetworkPortConfiguration PortSettings;
        std::string SuggestedSwitchId;
        std::string SuggestedSwitchName;
        std::string SuggestedSwitchSubnet;
        std::string Name;
        HcsNetworkAdapterOptions HcsOptions;
    };

    inline constexpr char DefaultScsiControllerId[] = "NanaBox Scsi Controller";
    inline constexpr std::uint32_t UnassignedScsiLocation = UINT32_MAX;

    struct ScsiControllerConfiguration
    {
        std::string Id = DefaultScsiControllerId;
        std::string Name;
    };

    struct ScsiDeviceConfiguration
    {
        ScsiDeviceType Type;
        std::string Path;
        std::string ControllerId;
        std::uint32_t Location = UnassignedScsiLocation;
    };

    struct KeyboardConfiguration
    {
        bool RedirectKeyCombinations = true;
        std::string ClipboardKeyboardLayout = "00000409";
        bool ClipboardGtkUnicode = false;
        bool ClipboardWindowsUnicode = false;
        std::int32_t FullScreenHotkey = VK_CANCEL; // CTRL + ALT + ?
        std::int32_t CtrlEscHotkey = VK_HOME; // ALT + ?
        std::int32_t AltEscHotkey = VK_INSERT; // ALT + ?
        std::int32_t AltTabHotkey = VK_PRIOR; // ALT + ?
        std::int32_t AltShiftTabHotkey = VK_NEXT; // ALT + ?
        std::int32_t AltSpaceHotkey = VK_DELETE; // ALT + ?
        std::int32_t CtrlAltDelHotkey = VK_END; // CTRL + ALT + ?
        std::int32_t FocusReleaseLeftHotkey = VK_LEFT; // CTRL + ALT + ?
        std::int32_t FocusReleaseRightHotkey = VK_RIGHT; // CTRL + ALT + ?
    };

    struct EnhancedSessionConfiguration
    {
        bool RedirectAudio = true;
        bool RedirectAudioCapture = false;
        bool RedirectDrives = false;
        bool RedirectPrinters = false;
        bool RedirectPorts = false;
        bool RedirectSmartCards = false;
        bool RedirectClipboard = true;
        bool RedirectDevices = false;
        bool RedirectPOSDevices = false;
        bool RedirectDynamicDrives = false;
        bool RedirectDynamicDevices = false;
        std::vector<std::string> Drives;
        std::vector<std::string> Devices;
    };

    struct ChipsetInformationConfiguration
    {
        std::string BaseBoardSerialNumber;
        std::string ChassisSerialNumber;
        std::string ChassisAssetTag;
        std::string Manufacturer; // At least 20348.
        std::string ProductName; // At least 20348.
        std::string Version; // At least 20348.
        std::string SerialNumber; // At least 20348.
        std::string UUID; // At least 20348.
        std::string SKUNumber; // At least 20348.
        std::string Family; // At least 20348.
    };

    struct VideoMonitorConfiguration
    {
        std::uint16_t HorizontalResolution = 1024;
        std::uint16_t VerticalResolution = 768;
        bool DisableBasicSessionDpiScaling = false;
        bool EnableDpiScalingValueOverride = false;
        bool EnableContentResizing = true;
        bool ShowFullScreenModeConnectionBar = true;
        std::uint32_t OverriddenDpiScalingValue = 100;
    };

    inline std::uint32_t EffectiveDisplayScale(VideoMonitorConfiguration const& Video,
        std::uint32_t SystemScale, bool BasicSession) noexcept
    {
        if (BasicSession && Video.DisableBasicSessionDpiScaling) return 100;
        auto Value = Video.EnableDpiScalingValueOverride ? Video.OverriddenDpiScalingValue : SystemScale;
        return Value < 100 ? 100 : Value > 500 ? 500 : Value;
    }

    struct Plan9ShareConfiguration
    {
        bool ReadOnly = false;
        bool AutoMount = true;
        bool LinuxMetadata = false;
        bool CaseSensitive = false;
        bool UseShareRootIdentity = false;
        bool AllowOptions = false;
        bool AllowSubPaths = false;
        bool UnlimitedConnections = false;
        std::uint32_t Port = 50001;
        std::string Path;
        std::string Name;
        std::vector<std::string> AllowedFiles;
    };

    inline constexpr char const* VirtualSmbDirectoryOptions[] = {
        "ShareRead", "CacheIo", "NonCacheIo", "NoOplocks", "ForceLevelIIOplocks", "PseudoOplocks", "NoLocks", "NoDirnotify", "PseudoDirnotify", "UseShareRootIdentity", "TakeBackupPrivilege", "SupportCloudFiles"
    };

    struct VirtualSmbShareConfiguration
    {
        bool ReadOnly = false;
        bool AutoMount = true;
        bool NoDirectmap = false;
        std::map<std::string, bool> Options;
        std::string Path;
        std::string Name;
    };

    struct VirtualMachineConfiguration
    {
        std::uint32_t Version = 1;
        GuestType GuestType = GuestType::Unknown;
        std::string Name;
        std::uint32_t ProcessorCount = 0;
        HcsNamespaceIdentity HcsIdentity;
        std::uint64_t MemorySize = 0;
        std::uint64_t ProcessorLimit = 0;
        std::uint64_t ProcessorWeight = 0;
        bool AllowMemoryOvercommit = true;
        bool EnableDeferredCommit = false;
        std::uint64_t StorageIopsMaximum = 0;
        std::uint64_t StorageBandwidthMaximum = 0;
        ComPortsConfiguration ComPorts;
        GpuConfiguration Gpu;
        std::vector<NetworkAdapterConfiguration> NetworkAdapters;
        bool MirroredNetworking = false;
        bool MirroredAutoReservePorts = true;
        bool MirroredBindCoordination = false;
        bool MirroredDnsTunneling = false;
        bool MirroredLoopback = false;
        bool MirroredHostAddressLoopback = false;
        std::string MirroredFirewallCreatorId;
        std::vector<std::string> MirroredTcpPorts;
        std::vector<std::string> MirroredUdpPorts;
        std::vector<std::string> MirroredIgnoredPorts;
        std::vector<ScsiDeviceConfiguration> ScsiDevices;
        bool SecureBoot = false;
        bool Tpm = false;
        std::string GuestStateFile;
        std::string RuntimeStateFile;
        std::string SaveStateFile;
        bool ExposeVirtualizationExtensions = false;
        KeyboardConfiguration Keyboard;
        EnhancedSessionConfiguration EnhancedSession;
        ChipsetInformationConfiguration ChipsetInformation;
        VideoMonitorConfiguration VideoMonitor;
        std::vector<std::string> Policies;
        std::uint32_t HcsSchemaMinor = 1;
        std::string AdditionalHcsSettings;
        std::vector<Plan9ShareConfiguration> Plan9Shares;
        std::vector<VirtualSmbShareConfiguration> VirtualSmbShares;
        GuestFilesystemAccessConfiguration GuestFilesystemAccess;
        std::vector<ScsiControllerConfiguration> ScsiControllers = {{DefaultScsiControllerId, ""}};
        bool HasCheckpointSettings = false;
        CheckpointPolicy CheckpointSettings;
        HcsComputeOptions ComputeOptions;
        HcsGuestServicesOptions GuestServices;
    };
}

#endif // !NANABOX_CONFIGURATION_SPECIFICATION
