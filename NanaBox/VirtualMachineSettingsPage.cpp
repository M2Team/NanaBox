#include "pch.h"
#include "VirtualMachineSettingsPage.h"
#if __has_include("VirtualMachineSettingsPage.g.cpp")
#include "VirtualMachineSettingsPage.g.cpp"
#endif

#include "Utils.h"
#include "ConfigurationManager.h"
#include "NanaBoxResources.h"
#include "MainWindow.h"
#include "SettingsText.h"
#include "WorkspaceHistory.h"
#include "ScsiTopology.h"
#include "NetworkPortSettings.h"
#include "GuestFilesystemUsers.h"
#include "RuntimeService.h"
#include "CheckpointTreeView.h"
#include "GuestFilesystemProvisioning.h"
#include "GuestFilesystemHostMaintenance.h"
#include "NativeCheckpointManagement.h"
#include "HcsProcessManagerView.h"
#include "GuestLinuxLifecycleManagement.h"
#include "GpuDriverDeploymentView.h"
#include "GuestGpuPackageManagement.h"
#include "NativeCheckpointListing.h"
#include "NativeCheckpointCoordinator.h"
#include "CheckpointArtifactManagement.h"
#include "CheckpointArtifactManagerView.h"
#include "LinuxGuestInstallationView.h"
#include "HostComputeCpuGroupView.h"
#include "HcsNamespaceView.h"
#include "HcsStoppedOwnership.h"
#include "HcnDiagnosticView.h"
#include "NativeCheckpointPolicyView.h"
#include "HcsComputeOptionsView.h"
#include "HcsGuestServicesOptionsView.h"
#include "HcsNetworkAdapterOptionsView.h"
#include "GuestFilesystemSessionClient.h"
#include <shellapi.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cwchar>
#include <deque>
#include <map>
#include <sstream>
#include <string_view>
#include <set>
#include <ShlObj.h>
#include <Shlwapi.h>
#include <virtdisk.h>
#pragma comment(lib, "virtdisk.lib")
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Media.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>

namespace winrt
{
    using Windows::UI::Core::CoreDispatcherPriority;
    using Windows::UI::Xaml::Visibility;
    using Windows::UI::Xaml::ThicknessHelper;
    using Windows::UI::Xaml::TextWrapping;
    using Windows::UI::Xaml::FrameworkElement;
    using Windows::UI::Xaml::GridLengthHelper;
    using Windows::UI::Xaml::HorizontalAlignment;
    using Windows::UI::Xaml::VerticalAlignment;
    using Windows::UI::Xaml::Automation::AutomationProperties;
    using Windows::UI::Xaml::Controls::ColumnDefinition;
    using Windows::UI::Xaml::Controls::Grid;
    using Windows::UI::Xaml::Controls::SelectionChangedEventArgs;
    using Windows::UI::Xaml::Controls::TextBlock;
    using Windows::UI::Xaml::Controls::ToolTipService;
}

namespace
{
    winrt::hstring GetSettingsString(
        _In_ LPCWSTR Name)
    {
        std::wstring ResourcePath = L"VirtualMachineSettingsPage/";
        ResourcePath.append(Name);
        wchar_t const* Fallback = L"Settings";
        bool Chinese = PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE;
        for (auto const& Entry : ::NanaBox::SettingsText::Strings)
        {
            if (Entry.Key == Name)
            {
                Fallback = Chinese ? Entry.Chinese : Entry.English;
                break;
            }
        }
        return Mile::WinRT::GetLocalizedString(winrt::hstring(ResourcePath), Fallback);
    }

    using VmmsFieldMap = std::map<std::wstring_view, std::vector<LPCWSTR>>;

    VmmsFieldMap const& VmmsActionFields()
    {
        static const VmmsFieldMap Fields = {
            {L"VmmsCreate", {L"VmmsNameTextBox", L"VmmsGenerationComboBox", L"VmmsMemoryRangePanel", L"VmmsPathTextBox"}},
            {L"VmmsRename", {L"VmmsNameTextBox"}},
            {L"VmmsCheckpointCreate", {L"VmmsNameTextBox"}},
            {L"VmmsCheckpointRename", {L"VmmsNameTextBox", L"VmmsCheckpointsComboBox"}},
            {L"VmmsSetMemory", {L"VmmsMemoryRangePanel"}},
            {L"VmmsDynamicMemory", {L"VmmsMemoryRangePanel", L"SettingsLabel206", L"VmmsMinimumMemoryRangePanel", L"VmmsMaximumMemoryRangePanel", L"VmmsMemoryBufferRangePanel", L"VmmsMemoryPriorityRangePanel"}},
            {L"VmmsStaticMemory", {L"VmmsMemoryRangePanel"}},
            {L"VmmsSetProcessor", {L"VmmsProcessorRangePanel"}},
            {L"VmmsCheckpointRestore", {L"VmmsCheckpointsComboBox"}},
            {L"VmmsCheckpointRemove", {L"VmmsCheckpointsComboBox"}},
            {L"VmmsCheckpointRemoveTree", {L"VmmsCheckpointsComboBox"}},
            {L"VmmsCheckpointExport", {L"VmmsCheckpointsComboBox", L"VmmsPathTextBox"}},
            {L"VmmsImportRegister", {L"VmmsPathTextBox"}},
            {L"VmmsImportCopy", {L"VmmsPathTextBox", L"VmmsDestinationTextBox"}},
            {L"VmmsExport", {L"VmmsPathTextBox"}},
            {L"VmmsMoveStorage", {L"VmmsPathTextBox"}},
            {L"VmmsMigrate", {L"SettingsLabel207", L"SettingsLabel208", L"VmmsRemoteHostTextBox", L"VmmsRemotePathTextBox"}},
            {L"VmmsReplicationEnable", {L"SettingsLabel207", L"SettingsLabel208", L"VmmsRemoteHostTextBox", L"VmmsReplicaPortTextBox", L"VmmsReplicaFrequencyComboBox", L"VmmsReplicaHistoryRangePanel", L"VmmsReplicaCertificateTextBox", L"VmmsReplicaAuthComboBox", L"VmmsReplicaCompressionCheckBox"}},
            {L"VmmsCpuPolicy", {L"VmmsCpuReserveRangePanel", L"VmmsCpuMaximumRangePanel", L"VmmsCpuWeightRangePanel", L"VmmsCpuNestedCheckBox"}},
            {L"VmmsNumaProcessor", {L"VmmsNumaProcessorsTextBox", L"VmmsNumaSocketsTextBox", L"VmmsNumaNote"}},
            {L"VmmsNumaMemory", {L"VmmsNumaMemoryTextBox", L"VmmsNumaNote"}},
            {L"VmmsGpuAdd", {L"SettingsLabel210", L"SettingsLabel211", L"VmmsGpuSourceComboBox", L"SettingsLabel212", L"VmmsGpuVRAMGrid", L"VmmsGpuEncodeGrid", L"VmmsGpuDecodeGrid", L"VmmsGpuComputeGrid"}},
            {L"VmmsGpuRemove", {L"SettingsLabel210", L"SettingsLabel211", L"VmmsDevicesComboBox"}},
            {L"VmmsGpuQuotas", {L"SettingsLabel210", L"SettingsLabel211", L"VmmsDevicesComboBox", L"SettingsLabel212", L"VmmsGpuVRAMGrid", L"VmmsGpuEncodeGrid", L"VmmsGpuDecodeGrid", L"VmmsGpuComputeGrid"}},
            {L"VmmsDiskAttach", {L"SettingsLabel210", L"SettingsLabel211", L"VmmsDevicePathTextBox", L"VmmsControllerTypeComboBox", L"VmmsControllerNumberRangePanel", L"VmmsControllerLocationRangePanel"}},
            {L"VmmsPhysicalDiskAttach", {L"VmmsPhysicalDisksComboBox", L"VmmsPassthroughNote", L"VmmsControllerTypeComboBox", L"VmmsControllerNumberRangePanel", L"VmmsControllerLocationRangePanel"}},
            {L"VmmsDdaAttach", {L"VmmsAssignableDevicesComboBox", L"VmmsPassthroughNote"}},
            {L"VmmsDdaRemove", {L"VmmsDevicesComboBox", L"VmmsPassthroughNote"}},
            {L"VmmsDiskDetach", {L"SettingsLabel210", L"SettingsLabel211", L"VmmsDevicesComboBox"}},
            {L"VmmsDiskQoS", {L"SettingsLabel210", L"SettingsLabel211", L"VmmsDevicesComboBox", L"VmmsDiskMinIopsTextBox", L"VmmsDiskMaxIopsTextBox"}},
            {L"VmmsDvdAdd", {L"SettingsLabel210", L"SettingsLabel211", L"VmmsDevicePathTextBox", L"VmmsControllerTypeComboBox", L"VmmsControllerNumberRangePanel", L"VmmsControllerLocationRangePanel"}},
            {L"VmmsDvdMount", {L"SettingsLabel210", L"SettingsLabel211", L"VmmsDevicesComboBox", L"VmmsDevicePathTextBox"}},
            {L"VmmsDvdRemove", {L"SettingsLabel210", L"SettingsLabel211", L"VmmsDevicesComboBox"}},
            {L"VmmsNicAdd", {L"SettingsLabel210", L"SettingsLabel211", L"VmmsDeviceNameTextBox"}},
            {L"VmmsNicRename", {L"SettingsLabel210", L"SettingsLabel211", L"VmmsDevicesComboBox", L"VmmsDeviceNameTextBox"}},
            {L"VmmsNicRemove", {L"SettingsLabel210", L"SettingsLabel211", L"VmmsDevicesComboBox"}},
            {L"VmmsNicConnect", {L"SettingsLabel210", L"SettingsLabel211", L"VmmsDevicesComboBox", L"VmmsDeviceSwitchComboBox"}},
            {L"VmmsNicDisconnect", {L"SettingsLabel210", L"SettingsLabel211", L"VmmsDevicesComboBox"}},
            {L"VmmsNicMac", {L"SettingsLabel210", L"SettingsLabel211", L"VmmsDevicesComboBox", L"VmmsNicMacTextBox"}},
            {L"VmmsNicVlan", {L"SettingsLabel210", L"SettingsLabel211", L"VmmsDevicesComboBox", L"VmmsNicVlanRangePanel"}},
            {L"VmmsNicGuard", {L"SettingsLabel210", L"SettingsLabel211", L"VmmsDevicesComboBox", L"VmmsNicDhcpGuardCheckBox", L"VmmsNicRouterGuardCheckBox", L"VmmsNicSpoofCheckBox"}},
            {L"VmmsIntegration", {L"SettingsLabel210", L"SettingsLabel211", L"VmmsDevicesComboBox", L"VmmsIntegrationEnabledCheckBox"}},
            {L"VmmsSecureBoot", {L"VmmsSecureBootCheckBox", L"VmmsSecureBootTemplateComboBox"}},
            {L"VmmsAutomaticActions", {L"VmmsAutomaticStartComboBox", L"VmmsAutomaticStopComboBox", L"VmmsAutomaticDelayTextBox"}},
            {L"VmmsCheckpointPolicy", {L"VmmsCheckpointTypeComboBox", L"VmmsAutomaticCheckpointsCheckBox"}},
        };
        return Fields;
    }

    template<typename PageType>
    void UpdateVmmsActionFields(PageType* Root, winrt::ComboBox const& Picker)
    {
        auto Item = Picker.SelectedItem().try_as<winrt::Windows::UI::Xaml::Controls::ComboBoxItem>();
        if (!Item) return;
        auto Action = winrt::unbox_value<winrt::hstring>(Item.Tag());
        if (auto Execute = Root->FindName(L"SettingsLabel223").template try_as<winrt::Windows::UI::Xaml::Controls::Button>())
        {
            bool Destructive = Action == L"VmmsPowerOff" || Action == L"VmmsRemove" ||
                Action == L"VmmsCheckpointRemove" || Action == L"VmmsCheckpointRemoveTree" || Action == L"VmmsDeleteSavedState" ||
                Action == L"VmmsReplicationRemove";
            Execute.Style(winrt::Windows::UI::Xaml::Application::Current().Resources().Lookup(
                winrt::box_value(Destructive ? L"NanaBoxDangerButtonStyle" : L"AccentButtonStyle"))
                .template as<winrt::Windows::UI::Xaml::Style>());
        }
        auto const& Fields = ::VmmsActionFields();
        auto Current = Fields.find(std::wstring_view(Action.c_str()));
        for (auto const& Entry : Fields)
            for (auto Name : Entry.second)
                if (auto Control = Root->FindName(Name).template try_as<winrt::FrameworkElement>())
                    Control.Visibility(Current != Fields.end() &&
                        std::any_of(Current->second.begin(), Current->second.end(),
                            [Name](LPCWSTR Candidate) { return std::wstring_view(Candidate) == Name; })
                        ? winrt::Visibility::Visible : winrt::Visibility::Collapsed);
    }

    template<typename PageType>
    std::wstring DescribeVmmsParameters(PageType* Root, winrt::hstring const& Action)
    {
        auto const& Fields = ::VmmsActionFields();
        auto Current = Fields.find(std::wstring_view(Action.c_str()));
        if (Current == Fields.end()) return {};
        std::wstring Result;
        using namespace winrt::Windows::UI::Xaml::Controls;
        auto Add = [&](winrt::hstring const& Label, winrt::hstring const& Value)
        {
            if (!Label.empty() && !Value.empty())
                Result += L"\n" + std::wstring(Label.c_str()) + L": " + Value.c_str();
        };
        std::function<void(winrt::FrameworkElement const&)> Describe;
        Describe = [&](winrt::FrameworkElement const& Control)
        {
            if (auto Input = Control.try_as<TextBox>())
            {
                auto Label = winrt::unbox_value_or<winrt::hstring>(Input.Header(), winrt::hstring());
                if (Label.empty()) Label = winrt::AutomationProperties::GetName(Input);
                Add(Label, Input.Text());
            }
            else if (auto Choice = Control.try_as<ComboBox>())
            {
                if (auto Selected = Choice.SelectedItem().try_as<ComboBoxItem>())
                    Add(winrt::unbox_value_or<winrt::hstring>(Choice.Header(), winrt::hstring()),
                        winrt::unbox_value_or<winrt::hstring>(Selected.Content(), winrt::hstring()));
            }
            else if (auto Check = Control.try_as<CheckBox>())
            {
                auto Caption = winrt::AutomationProperties::GetName(Check);
                if (Caption.empty())
                    Caption = winrt::unbox_value_or<winrt::hstring>(Check.Content(), winrt::hstring());
                if (Caption.empty())
                    if (auto Text = Check.Content().try_as<winrt::TextBlock>()) Caption = Text.Text();
                Add(Caption, ::GetSettingsString(Check.IsChecked().Value() ? L"ResultYes" : L"ResultNo"));
            }
            else if (auto Group = Control.try_as<Panel>())
                for (auto const& Child : Group.Children())
                    if (auto Field = Child.try_as<winrt::FrameworkElement>()) Describe(Field);
        };
        for (auto Name : Current->second)
            if (auto Control = Root->FindName(Name).template try_as<winrt::FrameworkElement>())
                Describe(Control);
        return Result;
    }

    void ShowSettingsError(
        _In_ HWND WindowHandle)
    {
        ::ShowErrorMessageDialog(WindowHandle, Mile::WinRT::ToHResultError());
    }



    void BindRange(winrt::Windows::UI::Xaml::Controls::Slider const& Slider,
        winrt::TextBox const& Input, winrt::hstring const& Label,
        bool GrowMaximum, double AbsoluteMaximum, int DecimalPlaces)
    {
        winrt::AutomationProperties::SetName(Slider, Label);
        winrt::AutomationProperties::SetName(Input, Label);
        // The adjacent editable field already displays the precise value.
        // Avoid a duplicate popup that can also displace the automation tree
        // while the slider is being adjusted on older XAML hosts.
        Slider.IsThumbToolTipEnabled(false);
        auto Updating = std::make_shared<bool>(false);
        auto SyncSlider = [Weak = winrt::make_weak(Slider), Updating, GrowMaximum, AbsoluteMaximum](
            winrt::IInspectable const& Sender, winrt::Windows::UI::Xaml::Controls::TextChangedEventArgs const&)
        {
            if (*Updating) return;
            auto Text = winrt::to_string(Sender.as<winrt::TextBox>().Text());
            double Value = 0;
            auto Parsed = std::from_chars(Text.data(), Text.data() + Text.size(), Value);
            if (Text.empty() || Parsed.ec != std::errc() || Parsed.ptr != Text.data() + Text.size() || !std::isfinite(Value)) return;
            if (auto Control = Weak.get())
            {
                if (Value < Control.Minimum() || Value > AbsoluteMaximum) return;
                *Updating = true;
                if (GrowMaximum && Value > Control.Maximum()) Control.Maximum(Value);
                if (Value <= Control.Maximum()) Control.Value(Value);
                *Updating = false;
            }
        };
        auto SyncInput = [Weak = winrt::make_weak(Input), Updating, DecimalPlaces](
            winrt::IInspectable const&, winrt::Windows::UI::Xaml::Controls::Primitives::RangeBaseValueChangedEventArgs const& Args)
        {
            if (*Updating) return;
            if (auto Control = Weak.get())
            {
                char Buffer[64];
                auto Converted = std::to_chars(Buffer, Buffer + sizeof(Buffer), Args.NewValue(), std::chars_format::fixed, DecimalPlaces);
                if (Converted.ec != std::errc()) return;
                std::string Value(Buffer, Converted.ptr);
                if (DecimalPlaces > 0)
                {
                    while (!Value.empty() && Value.back() == '0') Value.pop_back();
                    if (!Value.empty() && Value.back() == '.') Value.pop_back();
                }
                *Updating = true;
                Control.Text(winrt::to_hstring(Value));
                *Updating = false;
            }
        };
        Input.TextChanged(SyncSlider);
        Slider.ValueChanged(SyncInput);
        Input.Loaded([SyncSlider](winrt::IInspectable const& Sender, winrt::RoutedEventArgs const&)
        {
            // The template may initialize its range while loading. Reapply
            // the saved numeric value once both controls are in the visual tree.
            SyncSlider(Sender, nullptr);
        });
        SyncSlider(Input, nullptr);
    }

    double RecommendedProcessorMaximum()
    {
        auto Count = ::GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
        return (std::max)(4.0, static_cast<double>(Count));
    }

    double RecommendedMemoryMaximum()
    {
        MEMORYSTATUSEX Status{};
        Status.dwLength = sizeof(Status);
        if (!::GlobalMemoryStatusEx(&Status)) return 16384;
        return (std::max)(4096.0, static_cast<double>(Status.ullTotalPhys / (1024 * 1024)));
    }

    void SetChoiceButtonContent(winrt::Windows::UI::Xaml::Controls::Button const& Button, winrt::hstring const& Text, wchar_t const* LabelResource)
    {
        winrt::Grid Content;
        winrt::ColumnDefinition LabelColumn, ArrowColumn;
        LabelColumn.Width(winrt::GridLengthHelper::FromValueAndType(1, winrt::Windows::UI::Xaml::GridUnitType::Star));
        ArrowColumn.Width(winrt::GridLengthHelper::Auto());
        Content.ColumnDefinitions().Append(LabelColumn); Content.ColumnDefinitions().Append(ArrowColumn);
        winrt::TextBlock Label; Label.Text(Text); Label.TextWrapping(winrt::TextWrapping::Wrap);
        Label.VerticalAlignment(winrt::VerticalAlignment::Center);
        winrt::Windows::UI::Xaml::Controls::FontIcon Arrow;
        Arrow.FontFamily(winrt::Windows::UI::Xaml::Media::FontFamily(L"Segoe MDL2 Assets"));
        Arrow.Glyph(L"\uE70D"); Arrow.FontSize(12);
        Arrow.Margin(winrt::ThicknessHelper::FromLengths(12, 0, 0, 0));
        Arrow.VerticalAlignment(winrt::VerticalAlignment::Center);
        winrt::Grid::SetColumn(Arrow, 1);
        Content.Children().Append(Label); Content.Children().Append(Arrow);
        Button.HorizontalContentAlignment(winrt::HorizontalAlignment::Stretch);
        Button.Content(Content);
        winrt::AutomationProperties::SetName(Button,
            winrt::hstring(std::wstring(::GetSettingsString(LabelResource)) + L": " + Text.c_str()));
    }

    void BindEnabled(winrt::CheckBox const& Toggle, winrt::Windows::UI::Xaml::Controls::Control const& Element)
    {
        Element.IsEnabled(Toggle.IsChecked().Value());
        auto Update = [WeakToggle = winrt::make_weak(Toggle), WeakElement = winrt::make_weak(Element)](auto const&, auto const&)
        {
            if (auto Current = WeakToggle.get()) if (auto Target = WeakElement.get())
                Target.IsEnabled(Current.IsChecked().Value());
        };
        Toggle.Checked(Update); Toggle.Unchecked(Update);
    }

    void BindVisibility(winrt::CheckBox const& Toggle, winrt::FrameworkElement const& Element)
    {
        auto Update = [Weak = winrt::make_weak(Element)](
            winrt::IInspectable const& Sender, winrt::RoutedEventArgs const&)
        {
            if (auto Target = Weak.get())
                Target.Visibility(Sender.as<winrt::CheckBox>().IsChecked().Value()
                    ? winrt::Visibility::Visible : winrt::Visibility::Collapsed);
        };
        Toggle.Checked(Update);
        Toggle.Unchecked(Update);
        Update(Toggle, nullptr);
    }

    winrt::hstring DescribeSettingsResult(winrt::hstring const& Raw)
    {
        if (Raw.empty()) return ::GetSettingsString(L"ResultWaiting");
        using Json = nlohmann::json;
        auto Data = Json::parse(winrt::to_string(Raw), nullptr, false);
        if (Data.is_array()) return ::GetSettingsString(L"ResultInfo");
        if (Data.is_discarded() || !Data.is_object())
        {
            auto Text = winrt::to_string(Raw);
            auto Position = Text.find('{');
            if (Position != std::string::npos && Json::parse(Text.substr(Position), nullptr, false).is_structured())
                return winrt::to_hstring(Text.substr(0, Position));
            return Raw;
        }
        std::wstring Summary;
        auto Add = [&](LPCWSTR Label, std::wstring const& Value)
        {
            if (Value.empty()) return;
            if (!Summary.empty()) Summary += L"\n";
            Summary += ::GetSettingsString(Label).c_str();
            Summary += L": ";
            Summary += Value;
        };
        auto Operation = Data.value("Operation", std::string());
        if (Data.contains("Success") && Data["Success"].is_boolean())
        {
            LPCWSTR Key = Data["Success"].get<bool>() ? L"ResultSuccess" : L"ResultFailure";
            if (Data["Success"].get<bool>())
            {
                if (Operation == "Refresh") Key = L"ResultRefresh";
                else if (Operation == "Create" && Data.contains("Count")) Key = L"ResultCreateNetwork";
                else if (Operation == "Delete" && Data.contains("Count")) Key = L"ResultDeleteNetwork";
            }
            Summary = ::GetSettingsString(Key).c_str();
        }
        else Summary = ::GetSettingsString(L"ResultInfo").c_str();

        auto Fields = [&](Json const& Object)
        {
            if (!Object.is_object()) return;
            auto Field = [&](char const* Name, LPCWSTR Label)
            {
                auto It = Object.find(Name);
                if (It == Object.end()) return;
                if (It->is_string())
                {
                    auto Text = It->get<std::string>();
                    auto Position = Text.find('{');
                    auto Parsed = Json::parse(Text, nullptr, false);
                    if (Parsed.is_structured()) Add(Label, ::GetSettingsString(L"PropertyStructuredValue").c_str());
                    else if (Position != std::string::npos && Json::parse(Text.substr(Position), nullptr, false).is_structured())
                        Add(Label, winrt::to_hstring(Text.substr(0, Position)).c_str());
                    else Add(Label, winrt::to_hstring(Text).c_str());
                }
                else if (It->is_boolean()) Add(Label, ::GetSettingsString(It->get<bool>() ? L"ResultYes" : L"ResultNo").c_str());
                else if (It->is_number()) Add(Label, winrt::to_hstring(It->dump()).c_str());
            };
            Field("Name", L"ResultName");
            Field("Type", L"ResultType");
            Field("State", L"ResultState");
            Field("Count", L"ResultCount");
            Field("HostName", L"ResultHost");
            Field("Alive", L"ResultAlive");
            Field("Path", L"ResultPath");
            Field("IpAddress", L"ResultAddress");
            Field("ApiAvailable", L"ResultApi");
            Field("WslDependencyAvailable", L"ResultWsl");
            Field("HcnReachable", L"ResultHcn");
            Field("Error", L"ResultError");
            if (!Object.contains("Count"))
                for (auto const& Key : {"Items", "Rules", "Shares", "Networks"})
                    if (Object.contains(Key) && Object[Key].is_array())
                        Add(L"ResultCount", std::to_wstring(Object[Key].size()));
            for (auto const& Entry : {std::pair{"VirtualSize", L"ResultSize"}, std::pair{"PhysicalSize", L"ResultPhysicalSize"}})
                if (Object.contains(Entry.first) && Object[Entry.first].is_number_unsigned())
                    Add(Entry.second, std::to_wstring(Object[Entry.first].get<std::uint64_t>() / (1024 * 1024)));
        };
        Fields(Data);
        if (Data.contains("Data")) Fields(Data["Data"]);
        if (Data.contains("Properties")) Fields(Data["Properties"]);
        return winrt::hstring(Summary);
    }


    winrt::hstring PropertyCaption(std::string const& Key)
    {
        static const std::map<std::string, LPCWSTR> Labels = {
            {"Id", L"PropertyId"}, {"Name", L"ResultName"}, {"Type", L"ResultType"},
            {"Flags", L"PropertyFlags"}, {"SchemaVersion", L"PropertySchemaVersion"},
            {"Major", L"PropertyMajor"}, {"Minor", L"PropertyMinor"},
            {"Subnets", L"PropertySubnets"}, {"Routes", L"PropertyRoutes"},
            {"NextHop", L"PropertyGateway"}, {"GatewayAddress", L"PropertyGateway"},
            {"Policies", L"PropertyPolicies"}, {"IpAddressPrefix", L"PropertyAddressPrefix"},
            {"DestinationPrefix", L"PropertyAddressPrefix"}, {"Protocol", L"PropertyProtocol"},
            {"PortMappings", L"PropertyPortMappings"}, {"ExternalPort", L"PropertyExternalPort"},
            {"InternalPort", L"PropertyInternalPort"}, {"HostComputeEndpoints", L"PropertyEndpoints"},
            {"UseUtc", L"PropertyUseUtc"}, {"Chipset", L"PropertyChipset"},
            {"PropertyTypes", L"PropertyPropertyTypes"}, {"RequestType", L"PropertyRequestType"},
            {"ResourceType", L"PropertyResourceType"}, {"Settings", L"PropertySettings"},
            {"Properties", L"PropertyProperties"}, {"Items", L"PropertyItems"},
            {"Operation", L"PropertyOperation"}, {"Success", L"PropertySuccess"},
            {"Data", L"PropertyData"}, {"Details", L"PropertyDetails"}, {"VM", L"PropertyVm"},
            {"State", L"ResultState"}, {"Error", L"ResultError"}, {"Count", L"ResultCount"},
            {"MemoryMiB", L"PropertyMemoryMiB"}, {"ProcessorCount", L"PropertyProcessorCount"},
            {"Devices", L"PropertyDevices"}, {"Checkpoints", L"PropertyCheckpoints"},
            {"FrontendVIPs", L"PropertyFrontendAddresses"}, {"Path", L"ResultPath"}
        };
        if (auto Found = Labels.find(Key); Found != Labels.end()) return ::GetSettingsString(Found->second);
        std::string Label;
        for (std::size_t Index = 0; Index < Key.size(); ++Index)
        {
            char Ch = Key[Index];
            if (Ch == '_') { Label += ' '; continue; }
            if (Index && Ch >= 'A' && Ch <= 'Z' &&
                ((Key[Index-1] >= 'a' && Key[Index-1] <= 'z') ||
                 (Index+1 < Key.size() && Key[Index+1] >= 'a' && Key[Index+1] <= 'z')))
                Label += ' ';
            Label += Ch;
        }
        return winrt::to_hstring(Label);
    }

    nlohmann::json ExpandStructuredValue(nlohmann::json const& Value)
    {
        if (Value.is_string())
        {
            auto Text = Value.get<std::string>();
            auto Parsed = nlohmann::json::parse(Text, nullptr, false);
            if (Parsed.is_structured()) return Parsed;
            auto Position = Text.find('{');
            if (Position != std::string::npos)
            {
                Parsed = nlohmann::json::parse(Text.substr(Position), nullptr, false);
                if (Parsed.is_structured())
                    return nlohmann::json{{"Error", Text.substr(0, Position)}, {"Details", std::move(Parsed)}};
            }
        }
        return Value;
    }

    winrt::hstring PropertyValue(nlohmann::json const& Value)
    {
        if (Value.is_boolean()) return ::GetSettingsString(Value.get<bool>() ? L"PropertyOn" : L"PropertyOff");
        if (Value.is_null()) return ::GetSettingsString(L"PropertyEmpty");
        if (Value.is_structured()) return ::GetSettingsString(L"PropertyStructuredValue");
        if (Value.is_string()) return winrt::to_hstring(Value.get<std::string>());
        return winrt::to_hstring(Value.dump());
    }

    using ResultNode = winrt::Windows::UI::Xaml::Controls::TreeViewNode;
    ResultNode BuildResultNode(winrt::hstring const& Name, nlohmann::json const& Input,
        unsigned Depth, std::size_t& Remaining)
    {
        ResultNode Node;
        auto Value = ::ExpandStructuredValue(Input);
        std::wstring Caption(Name.c_str());
        if (Remaining) --Remaining;
        if (!Value.is_structured())
            Caption += L": " + std::wstring(::PropertyValue(Value).c_str());
        else if (Value.empty())
            Caption += L": " + std::wstring(::GetSettingsString(L"PropertyEmptyGroup").c_str());
        Node.Content(winrt::box_value(winrt::hstring(Caption)));
        if (Value.is_structured() && !Value.empty())
        {
            if (Depth >= 24 || !Remaining)
            {
                ResultNode More;
                More.Content(winrt::box_value(::GetSettingsString(L"PropertyMore")));
                Node.Children().Append(More);
                return Node;
            }
            std::size_t Index = 0;
            for (auto It = Value.begin(); It != Value.end(); ++It)
            {
                if (!Remaining)
                {
                    ResultNode More;
                    More.Content(winrt::box_value(::GetSettingsString(L"PropertyMore")));
                    Node.Children().Append(More);
                    break;
                }
                auto Label = Value.is_object() ? ::PropertyCaption(It.key()) :
                    winrt::hstring(std::wstring(::GetSettingsString(L"PropertyItem").c_str()) + L" " + std::to_wstring(++Index));
                Node.Children().Append(::BuildResultNode(Label, It.value(), Depth + 1, Remaining));
            }
            Node.IsExpanded(Depth == 0);
        }
        return Node;
    }

    void FillResultTree(winrt::Windows::UI::Xaml::Controls::TreeView const& Tree,
        winrt::hstring const& Raw)
    {
        Tree.RootNodes().Clear();
        auto Value = ::ExpandStructuredValue(nlohmann::json(winrt::to_string(Raw)));
        if (!Value.is_structured()) return;
        std::size_t Remaining = 8192;
        if (Value.is_object())
            for (auto It = Value.begin(); It != Value.end() && Remaining; ++It)
                Tree.RootNodes().Append(::BuildResultNode(::PropertyCaption(It.key()), It.value(), 0, Remaining));
        else
            Tree.RootNodes().Append(::BuildResultNode(::GetSettingsString(L"PropertyItems"), Value, 0, Remaining));
    }

    std::wstring CopyResultTree(winrt::Windows::UI::Xaml::Controls::TreeView const& Tree)
    {
        std::wstring Text;
        std::function<void(ResultNode const&, unsigned)> Append = [&](ResultNode const& Node, unsigned Depth)
        {
            Text.append(Depth * 2, L' ');
            Text += winrt::unbox_value<winrt::hstring>(Node.Content()).c_str();
            Text += L"\r\n";
            for (auto const& Child : Node.Children()) Append(Child, Depth + 1);
        };
        for (auto const& Root : Tree.RootNodes()) Append(Root, 0);
        return Text;
    }

    bool ParseIpv4(std::string_view Text, std::uint32_t& Value)
    {
        Value = 0;
        for (int Part = 0; Part < 4; ++Part)
        {
            auto Dot = Text.find('.');
            if ((Part == 3) != (Dot == std::string_view::npos)) return false;
            auto Octet = Text.substr(0, Dot);
            unsigned int Number = 0;
            auto Parsed = std::from_chars(Octet.data(), Octet.data() + Octet.size(), Number);
            if (Octet.empty() || Parsed.ec != std::errc() || Parsed.ptr != Octet.data() + Octet.size() || Number > 255)
                return false;
            Value = (Value << 8) | Number;
            if (Part != 3) Text.remove_prefix(Dot + 1);
        }
        return true;
    }

    winrt::hstring BuildNatNetworkSettings(winrt::hstring const& Subnet, winrt::hstring const& Gateway)
    {
        using Json = nlohmann::json;
        auto PrefixText = winrt::to_string(Subnet);
        auto Slash = PrefixText.find('/');
        std::uint32_t Address = 0;
        unsigned int Prefix = 0;
        if (Slash == std::string::npos || !::ParseIpv4(std::string_view(PrefixText).substr(0, Slash), Address))
            throw winrt::hresult_invalid_argument(::GetSettingsString(L"InvalidIpv4Subnet"));
        auto Begin = PrefixText.data() + Slash + 1;
        auto End = PrefixText.data() + PrefixText.size();
        auto Parsed = std::from_chars(Begin, End, Prefix);
        if (Parsed.ec != std::errc() || Parsed.ptr != End || Prefix < 1 || Prefix > 30)
            throw winrt::hresult_invalid_argument(::GetSettingsString(L"InvalidIpv4Subnet"));
        std::uint32_t Mask = 0xffffffffu << (32 - Prefix);
        if (Address & ~Mask) throw winrt::hresult_invalid_argument(::GetSettingsString(L"InvalidIpv4Subnet"));
        Json SubnetSettings = {{"IpAddressPrefix", PrefixText}};
        auto GatewayText = winrt::to_string(Gateway);
        if (!GatewayText.empty())
        {
            std::uint32_t NextHop = 0;
            if (!::ParseIpv4(GatewayText, NextHop) || (NextHop & Mask) != Address ||
                NextHop == Address || (NextHop & ~Mask) == ~Mask)
                throw winrt::hresult_invalid_argument(::GetSettingsString(L"InvalidIpv4Gateway"));
            SubnetSettings["Routes"] = Json::array({{{"NextHop", GatewayText}, {"DestinationPrefix", "0.0.0.0/0"}}});
        }
        Json Settings = {{"Type", "NAT"}, {"SchemaVersion", {{"Major", 2}, {"Minor", 0}}},
            {"Ipams", Json::array({{{"Type", "Static"}, {"Subnets", Json::array({SubnetSettings})}}})}};
        return winrt::to_hstring(Settings.dump());
    }

    std::wstring GetRelativeFilePath(
        std::wstring const& ConfigurationFilePath,
        std::wstring const& FilePath)
    {
        if (!ConfigurationFilePath.empty() && !FilePath.empty() &&
            !::PathIsRelativeW(FilePath.c_str()))
        {
            std::wstring RelativePath(MAX_PATH, L'\0');
            if (::PathRelativePathToW(
                &RelativePath[0],
                ConfigurationFilePath.c_str(),
                FILE_ATTRIBUTE_NORMAL,
                FilePath.c_str(),
                FILE_ATTRIBUTE_NORMAL))
            {
                RelativePath.resize(std::wcslen(RelativePath.c_str()));
                return RelativePath;
            }
        }
        return FilePath;
    }

    void InvalidSetting(
        winrt::hstring const& Name)
    {
        throw winrt::hresult_invalid_argument(winrt::hstring(
            Mile::FormatWideString(
                ::GetSettingsString(L"InvalidValue").c_str(),
                Name.c_str())));
    }


    winrt::hstring FormatCpuPercentage(std::uint64_t Value)
    {
        auto Text = std::to_wstring(Value / 1000);
        if (auto Remainder = Value % 1000)
        {
            auto Fraction = std::to_wstring(Remainder + 1000).substr(1);
            while (!Fraction.empty() && Fraction.back() == L'0') Fraction.pop_back();
            Text += L"." + Fraction;
        }
        return winrt::hstring(Text);
    }

    std::uint64_t ReadCpuPercentage(winrt::TextBox const& Input)
    {
        auto Text = winrt::to_string(Input.Text());
        auto Dot = Text.find('.');
        auto Whole = std::string_view(Text).substr(0, Dot);
        auto Fraction = Dot == std::string::npos ? std::string_view() : std::string_view(Text).substr(Dot + 1);
        unsigned int Integer = 0, Decimal = 0;
        auto Parsed = std::from_chars(Whole.data(), Whole.data() + Whole.size(), Integer);
        if (Whole.empty() || Parsed.ec != std::errc() || Parsed.ptr != Whole.data() + Whole.size() ||
            Integer > 100 || (Dot != std::string::npos && (Fraction.empty() || Fraction.size() > 3)))
            ::InvalidSetting(::GetSettingsString(L"ProcessorLimitTextBox.Header"));
        if (!Fraction.empty())
        {
            auto ParsedFraction = std::from_chars(Fraction.data(), Fraction.data() + Fraction.size(), Decimal);
            if (ParsedFraction.ec != std::errc() || ParsedFraction.ptr != Fraction.data() + Fraction.size())
                ::InvalidSetting(::GetSettingsString(L"ProcessorLimitTextBox.Header"));
            for (std::size_t Index = Fraction.size(); Index < 3; ++Index) Decimal *= 10;
        }
        auto Result = static_cast<std::uint64_t>(Integer) * 1000 + Decimal;
        if (Result > 100000) ::InvalidSetting(::GetSettingsString(L"ProcessorLimitTextBox.Header"));
        return Result;
    }

    template <typename ValueType>
    ValueType ReadSettingInteger(
        winrt::TextBox const& Input)
    {
        std::string Text = winrt::to_string(Input.Text());
        ValueType Value = 0;
        const char* End = Text.data() + Text.size();
        std::from_chars_result Result = std::from_chars(
            Text.data(),
            End,
            Value);
        if (Result.ec != std::errc() || Result.ptr != End)
        {
            ::InvalidSetting(winrt::AutomationProperties::GetName(Input));
        }
        return Value;
    }

    std::int32_t ReadSettingIndex(
        winrt::ComboBox const& Input)
    {
        std::int32_t Index = Input.SelectedIndex();
        if (Index < 0 ||
            static_cast<std::uint32_t>(Index) >= Input.Items().Size())
        {
            ::InvalidSetting(winrt::AutomationProperties::GetName(Input));
        }
        return Index;
    }

    std::vector<std::string> ReadSettingLines(
        winrt::TextBox const& Input)
    {
        std::vector<std::string> Result;
        std::string Text = winrt::to_string(Input.Text());
        std::replace(Text.begin(), Text.end(), '\r', '\n');
        std::istringstream Stream(Text);
        std::string Line;
        while (std::getline(Stream, Line))
        {
            if (!Line.empty())
            {
                Result.push_back(Line);
            }
        }
        return Result;
    }

    winrt::hstring MakeSettingLines(
        std::vector<std::string> const& Values)
    {
        std::string Result;
        for (std::string const& Value : Values)
        {
            if (!Result.empty())
            {
                Result.push_back('\n');
            }
            Result.append(Value);
        }
        return winrt::to_hstring(Result);
    }

    winrt::Grid AddSettingRow(
        winrt::StackPanel const& Panel,
        winrt::FrameworkElement const& Input,
        _In_ LPCWSTR LabelResource,
        _In_ LPCWSTR HelpResource,
        _In_ bool Visible)
    {
        winrt::Grid Row;
        Row.Visibility(Visible
            ? winrt::Visibility::Visible
            : winrt::Visibility::Collapsed);
        winrt::Windows::UI::Xaml::Controls::RowDefinition LabelRow;
        LabelRow.Height(winrt::GridLengthHelper::Auto());
        Row.RowDefinitions().Append(LabelRow);
        winrt::Windows::UI::Xaml::Controls::RowDefinition InputRow;
        InputRow.Height(winrt::GridLengthHelper::Auto());
        Row.RowDefinitions().Append(InputRow);
        Row.RowSpacing(4);

        winrt::TextBlock Label;
        Label.Text(::GetSettingsString(LabelResource));
        Label.TextWrapping(winrt::TextWrapping::Wrap);
        Label.VerticalAlignment(winrt::VerticalAlignment::Center);

        winrt::hstring Help = ::GetSettingsString(HelpResource);
        winrt::AutomationProperties::SetName(Input, Label.Text());
        winrt::AutomationProperties::SetAutomationId(Input, winrt::hstring(LabelResource));
        winrt::AutomationProperties::SetHelpText(Input, Help);
        winrt::ToolTipService::SetToolTip(Input, winrt::box_value(Help));
        if (auto Check = Input.try_as<winrt::CheckBox>())
        {
            // A check box owns its label. A separate label row doubles the
            // height and separates the text from its interactive target.
            Row.RowDefinitions().Clear();
            Row.RowSpacing(0);
            Check.Content(Label);
            Check.MinHeight(32);
            Check.HorizontalAlignment(winrt::HorizontalAlignment::Stretch);
            winrt::Grid::SetRow(Input, 0);
        }
        else
        {
            Row.Children().Append(Label);
            winrt::Grid::SetRow(Input, 1);
        }
        Row.Children().Append(Input);
        Panel.Children().Append(Row);
        return Row;
    }

    winrt::TextBox AddSettingTextBox(
        winrt::StackPanel const& Panel,
        _In_ LPCWSTR LabelResource,
        _In_ LPCWSTR HelpResource,
        winrt::hstring const& Value,
        _In_ bool Hidden)
    {
        winrt::TextBox Input;
        Input.Text(Value);
        Input.MinWidth(0);
        Input.HorizontalAlignment(winrt::HorizontalAlignment::Stretch);
        ::AddSettingRow(Panel, Input, LabelResource, HelpResource, !Hidden);
        return Input;
    }

    winrt::CheckBox AddSettingCheckBox(
        winrt::StackPanel const& Panel,
        _In_ LPCWSTR LabelResource,
        _In_ LPCWSTR HelpResource,
        _In_ bool Value,
        _In_ bool Hidden)
    {
        winrt::CheckBox Input;
        Input.IsChecked(Value);
        Input.HorizontalAlignment(winrt::HorizontalAlignment::Left);
        ::AddSettingRow(Panel, Input, LabelResource, HelpResource, !Hidden);
        return Input;
    }

    winrt::ComboBox MakeHostPicker(
        winrt::StackPanel const& Panel, winrt::TextBox const& Target,
        LPCWSTR Label, LPCWSTR Help)
    {
        winrt::ComboBox Picker;
        Picker.HorizontalAlignment(winrt::HorizontalAlignment::Stretch);
        ::AddSettingRow(Panel, Picker, Label, Help, true);
        Picker.SelectionChanged([WeakTarget = winrt::make_weak(Target)](
            winrt::IInspectable const& Sender, winrt::SelectionChangedEventArgs const&)
        {
            auto Item = Sender.as<winrt::ComboBox>().SelectedItem();
            if (auto Text = WeakTarget.get())
                if (Item) Text.Text(winrt::unbox_value<winrt::hstring>(
                    Item.as<winrt::Windows::UI::Xaml::Controls::ComboBoxItem>().Tag()));
        });
        return Picker;
    }

    winrt::CheckBox AddSettingOption(
        winrt::Grid const& Panel, unsigned Index,
        LPCWSTR LabelResource, LPCWSTR HelpResource, bool Value)
    {
        while (Panel.RowDefinitions().Size() <= Index / 2)
        {
            winrt::Windows::UI::Xaml::Controls::RowDefinition Row;
            Row.Height(winrt::GridLengthHelper::Auto());
            Panel.RowDefinitions().Append(Row);
        }
        winrt::TextBlock Label;
        Label.Text(::GetSettingsString(LabelResource));
        Label.TextWrapping(winrt::TextWrapping::Wrap);
        winrt::CheckBox Check;
        Check.Content(Label);
        Check.IsChecked(Value);
        Check.MinHeight(32);
        Check.HorizontalAlignment(winrt::HorizontalAlignment::Stretch);
        auto Help = ::GetSettingsString(HelpResource);
        winrt::AutomationProperties::SetName(Check, Label.Text());
        winrt::AutomationProperties::SetAutomationId(Check, LabelResource);
        winrt::AutomationProperties::SetHelpText(Check, Help);
        winrt::ToolTipService::SetToolTip(Check, winrt::box_value(Help));
        winrt::Grid::SetColumn(Check, Index % 2);
        winrt::Grid::SetRow(Check, Index / 2);
        Panel.Children().Append(Check);
        return Check;
    }

    void AddPickerItem(winrt::ComboBox const& Picker, winrt::hstring const& Name,
        winrt::hstring const& Value)
    {
        winrt::Windows::UI::Xaml::Controls::ComboBoxItem Item;
        Item.Content(winrt::box_value(Name));
        Item.Tag(winrt::box_value(Value));
        auto Prefix = winrt::AutomationProperties::GetAutomationId(Picker);
        if (!Prefix.empty())
            winrt::AutomationProperties::SetAutomationId(Item,
                winrt::hstring(std::wstring(Prefix.c_str()) + L"_" + Value.c_str()));
        winrt::ToolTipService::SetToolTip(Item, winrt::box_value(Value));
        Picker.Items().Append(Item);
    }


    using ValueChoices = std::vector<std::pair<winrt::hstring, winrt::hstring>>;

    void BindValuePicker(winrt::ComboBox const& Picker, winrt::TextBox const& Input)
    {
        winrt::AutomationProperties::SetName(Picker, winrt::AutomationProperties::GetName(Input));
        winrt::AutomationProperties::SetHelpText(Picker, winrt::AutomationProperties::GetHelpText(Input));
        Picker.SelectionChanged([Weak = winrt::make_weak(Input)](
            winrt::IInspectable const& Sender, winrt::SelectionChangedEventArgs const&)
        {
            if (auto Target = Weak.get())
            {
                auto Choice = Sender.as<winrt::ComboBox>().SelectedItem().try_as<winrt::Windows::UI::Xaml::Controls::ComboBoxItem>();
                if (!Choice) return;
                auto Value = winrt::unbox_value<winrt::hstring>(Choice.Tag());
                bool Custom = Value == L"@custom";
                Target.Visibility(Custom ? winrt::Visibility::Visible : winrt::Visibility::Collapsed);
                if (!Custom && Target.Text() != Value) Target.Text(Value);
            }
        });
    }

    void PopulateValuePicker(winrt::ComboBox const& Picker, winrt::TextBox const& Input,
        ValueChoices const& Choices, LPCWSTR CustomResource)
    {
        auto Current = Input.Text();
        Picker.Items().Clear();
        int Selection = static_cast<int>(Choices.size());
        auto Prefix = winrt::AutomationProperties::GetAutomationId(Picker);
        for (auto const& Choice : Choices)
        {
            if (Choice.second == Current) Selection = static_cast<int>(Picker.Items().Size());
            ::AddPickerItem(Picker, Choice.first, Choice.second);
            winrt::AutomationProperties::SetAutomationId(Picker.Items().GetAt(Picker.Items().Size() - 1)
                .as<winrt::Windows::UI::Xaml::Controls::ComboBoxItem>(),
                winrt::hstring(std::wstring(Prefix.c_str()) + L"_" + Choice.second.c_str()));
        }
        ::AddPickerItem(Picker, ::GetSettingsString(CustomResource), L"@custom");
        Picker.SelectedIndex(Selection);
        Input.Visibility(Selection == static_cast<int>(Choices.size()) ? winrt::Visibility::Visible : winrt::Visibility::Collapsed);
    }

    ValueChoices KeyboardLayouts()
    {
        return {
            {::GetSettingsString(L"LayoutHost"), L"Host"},
            {::GetSettingsString(L"LayoutUs"), L"00000409"},
            {::GetSettingsString(L"LayoutUk"), L"00000809"},
            {::GetSettingsString(L"LayoutJapanese"), L"00000411"},
            {::GetSettingsString(L"LayoutGerman"), L"00000407"},
            {::GetSettingsString(L"LayoutFrench"), L"0000040C"},
            {::GetSettingsString(L"LayoutChinese"), L"00000804"},
            {::GetSettingsString(L"LayoutKorean"), L"00000412"},
            {::GetSettingsString(L"LayoutSpanish"), L"0000040A"}
        };
    }

    ValueChoices HotkeyChoices()
    {
        ValueChoices Choices = {
            {::GetSettingsString(L"KeyBreak"), winrt::to_hstring(VK_CANCEL)},
            {L"Home", winrt::to_hstring(VK_HOME)},
            {L"End", winrt::to_hstring(VK_END)},
            {L"Insert", winrt::to_hstring(VK_INSERT)},
            {L"Delete", winrt::to_hstring(VK_DELETE)},
            {::GetSettingsString(L"KeyPageUp"), winrt::to_hstring(VK_PRIOR)},
            {::GetSettingsString(L"KeyPageDown"), winrt::to_hstring(VK_NEXT)},
            {::GetSettingsString(L"KeyLeft"), winrt::to_hstring(VK_LEFT)},
            {::GetSettingsString(L"KeyRight"), winrt::to_hstring(VK_RIGHT)},
            {::GetSettingsString(L"KeyUp"), winrt::to_hstring(VK_UP)},
            {::GetSettingsString(L"KeyDown"), winrt::to_hstring(VK_DOWN)},
            {::GetSettingsString(L"KeySpace"), winrt::to_hstring(VK_SPACE)},
            {::GetSettingsString(L"KeyEnter"), winrt::to_hstring(VK_RETURN)},
            {::GetSettingsString(L"KeyEscape"), winrt::to_hstring(VK_ESCAPE)},
            {L"Tab", winrt::to_hstring(VK_TAB)}
        };
        for (int Key = 'A'; Key <= 'Z'; ++Key)
            Choices.emplace_back(winrt::hstring(std::wstring(1, static_cast<wchar_t>(Key))), winrt::to_hstring(Key));
        for (int Key = '0'; Key <= '9'; ++Key)
            Choices.emplace_back(winrt::hstring(std::wstring(1, static_cast<wchar_t>(Key))), winrt::to_hstring(Key));
        for (int Key = VK_F1; Key <= VK_F24; ++Key)
            Choices.emplace_back(winrt::hstring(L"F" + std::to_wstring(Key - VK_F1 + 1)), winrt::to_hstring(Key));
        return Choices;
    }

    void FillNetworkPicker(winrt::ComboBox const& Picker, std::vector<::NanaBox::HostNetworkInfo> const& Networks,
        bool AttachableOnly = false, winrt::hstring const& CurrentNetwork = {})
    {
        using Item = winrt::Windows::UI::Xaml::Controls::ComboBoxItem;
        winrt::hstring Previous = CurrentNetwork;
        if (!AttachableOnly)
            if (auto Selected = Picker.SelectedItem().try_as<Item>())
                Previous = winrt::unbox_value<winrt::hstring>(Selected.Tag());
        Picker.Items().Clear();
        if (AttachableOnly) ::AddPickerItem(Picker, ::GetSettingsString(L"DefaultNetworkChoice"), L"");
        for (auto const& Network : Networks)
        {
            bool Mirrored = (Network.Flags & NanaBox::HcnNetworkFlags::EnableFlowSteering) != 0;
            if (AttachableOnly && Mirrored) continue;
            auto Id = ::FromGuid(Network.Id);
            std::wstring Label(Network.Name.c_str());
            Label += L" (";
            Label += Network.Type.c_str();
            if (Mirrored) Label += L", Mirrored";
            Label += L")";
            ::AddPickerItem(Picker, winrt::hstring(Label), Id);
        }
        if (AttachableOnly && !Previous.empty())
        {
            bool Present = false;
            for (auto const& Entry : Picker.Items())
                if (winrt::unbox_value<winrt::hstring>(Entry.as<Item>().Tag()) == Previous) Present = true;
            if (!Present) ::AddPickerItem(Picker, winrt::hstring(Mile::FormatWideString(
                ::GetSettingsString(L"Unavailable").c_str(), Previous.c_str())), Previous);
        }
        int Selection = Picker.Items().Size() ? 0 : -1;
        for (std::uint32_t Index = 0; Index < Picker.Items().Size(); ++Index)
            if (winrt::unbox_value<winrt::hstring>(Picker.Items().GetAt(Index).as<Item>().Tag()) == Previous)
            {
                Selection = static_cast<int>(Index);
                break;
            }
        Picker.SelectedIndex(Selection);
        Picker.PlaceholderText(Picker.Items().Size() ? winrt::hstring() : ::GetSettingsString(L"NoHostNetworks"));
    }

    std::vector<std::string> ReadRedirectionSelection(
        winrt::StackPanel const& Panel)
    {
        std::vector<std::string> Result;
        for (winrt::IInspectable const& Child : Panel.Children())
        {
            winrt::CheckBox Choice = Child.as<winrt::CheckBox>();
            if (Choice.IsChecked().Value())
            {
                Result.push_back(winrt::to_string(
                    winrt::unbox_value<winrt::hstring>(Choice.Tag())));
            }
        }
        return Result;
    }

    void PopulateRedirectionChoices(
        winrt::StackPanel const& Panel,
        std::map<std::string, winrt::hstring> const& Available,
        std::vector<std::string> const& Selected)
    {
        std::map<std::string, winrt::hstring> Choices = Available;
        for (std::string const& Key : Selected)
        {
            if (Choices.end() == Choices.find(Key))
            {
                Choices[Key] = winrt::hstring(Mile::FormatWideString(
                    ::GetSettingsString(L"Unavailable").c_str(),
                    winrt::to_hstring(Key).c_str()));
            }
        }

        winrt::StackPanel Updated;
        for (auto const& Choice : Choices)
        {
            winrt::CheckBox Input;
            Input.Content(winrt::box_value(Choice.second));
            Input.Tag(winrt::box_value(winrt::to_hstring(Choice.first)));
            Input.IsChecked(Selected.end() != std::find(
                Selected.begin(), Selected.end(), Choice.first));
            Updated.Children().Append(Input);
        }
        Panel.Children().Clear();
        while (Updated.Children().Size())
        {
            auto Child = Updated.Children().GetAt(0);
            Updated.Children().RemoveAt(0);
            Panel.Children().Append(Child);
        }
    }
}


namespace NanaBox
{
    class StructuredSettingsEditor
    {
        using Json = nlohmann::json;
        using Panel = winrt::Windows::UI::Xaml::Controls::StackPanel;
        using Box = winrt::Windows::UI::Xaml::Controls::TextBox;
        using Choice = winrt::Windows::UI::Xaml::Controls::ComboBox;
        using Check = winrt::Windows::UI::Xaml::Controls::CheckBox;
        using Button = winrt::Windows::UI::Xaml::Controls::Button;
        using Item = winrt::Windows::UI::Xaml::Controls::ComboBoxItem;
        using Block = winrt::Windows::UI::Xaml::Controls::TextBlock;
        using Automation = winrt::Windows::UI::Xaml::Automation::AutomationProperties;
        enum class Kind { Text, Integer, Decimal, Boolean, Object, List, Empty };

        static Kind ValueKind(Json const& Value)
        {
            if (Value.is_object()) return Kind::Object;
            if (Value.is_array()) return Kind::List;
            if (Value.is_boolean()) return Kind::Boolean;
            if (Value.is_number_integer()) return Kind::Integer;
            if (Value.is_number_float()) return Kind::Decimal;
            if (Value.is_null()) return Kind::Empty;
            return Kind::Text;
        }

        static void Identify(winrt::Windows::UI::Xaml::DependencyObject const& Element,
            std::wstring const& Name)
        {
            Automation::SetAutomationId(Element, winrt::hstring(Name));
        }

        struct Node : std::enable_shared_from_this<Node>
        {
            Panel Container{nullptr}, Values{nullptr}, ChildrenPanel{nullptr};
            Box NameInput{nullptr}, Scalar{nullptr};
            Choice TypeInput{nullptr};
            Check Boolean{nullptr};
            std::vector<std::shared_ptr<Node>> Children;
            std::wstring Id;
            Kind Type = Kind::Object;
            unsigned Depth = 0;
            std::size_t Next = 0;

            static std::shared_ptr<Node> Make(Panel const& Host, std::wstring Identifier,
                unsigned Level, bool IsRoot, bool HasName, std::string const& Key, Json const& Value)
            {
                auto Result = std::make_shared<Node>();
                Result->Id = std::move(Identifier);
                Result->Depth = Level;
                Result->Container = IsRoot ? Host : Panel();
                Result->Container.Spacing(6);
                if (!IsRoot)
                {
                    Result->Container.Margin(winrt::ThicknessHelper::FromLengths(10, 4, 0, 8));
                    if (HasName)
                    {
                        Result->NameInput = Box();
                        Result->NameInput.Header(winrt::box_value(::GetSettingsString(L"PropertyName")));
                        Result->NameInput.Text(winrt::to_hstring(Key));
                        Identify(Result->NameInput, Result->Id + L"_Name");
                        Result->Container.Children().Append(Result->NameInput);
                    }
                    Result->TypeInput = Choice();
                    Result->TypeInput.Header(winrt::box_value(::GetSettingsString(L"PropertyType")));
                    Result->TypeInput.HorizontalAlignment(winrt::HorizontalAlignment::Stretch);
                    Identify(Result->TypeInput, Result->Id + L"_Type");
                    constexpr std::pair<LPCWSTR, LPCWSTR> Types[] = {
                        {L"Text", L"PropertyText"}, {L"Integer", L"PropertyInteger"},
                        {L"Decimal", L"PropertyDecimal"}, {L"Boolean", L"PropertyBoolean"},
                        {L"Object", L"PropertyObject"}, {L"List", L"PropertyList"},
                        {L"Empty", L"PropertyEmpty"}
                    };
                    for (auto const& Entry : Types)
                    {
                        Item Option;
                        Option.Content(winrt::box_value(::GetSettingsString(Entry.second)));
                        Identify(Option, Result->Id + L"_Type_" + Entry.first);
                        Result->TypeInput.Items().Append(Option);
                    }
                    Result->TypeInput.SelectedIndex(static_cast<int>(ValueKind(Value)));
                    Result->Container.Children().Append(Result->TypeInput);
                }
                Result->Values = Panel();
                Result->Values.Spacing(6);
                Result->Container.Children().Append(Result->Values);
                Result->LoadValue(Value);
                if (!IsRoot)
                {
                    Result->TypeInput.SelectionChanged([Weak = std::weak_ptr<Node>(Result)](
                        winrt::IInspectable const& Sender, winrt::SelectionChangedEventArgs const&)
                    {
                        if (auto Self = Weak.lock())
                        {
                            auto Index = Sender.as<Choice>().SelectedIndex();
                            if (Index < 0 || static_cast<Kind>(Index) == Self->Type) return;
                            switch (static_cast<Kind>(Index))
                            {
                            case Kind::Text: Self->LoadValue(""); break;
                            case Kind::Integer: Self->LoadValue(0); break;
                            case Kind::Decimal: Self->LoadValue(0.0); break;
                            case Kind::Boolean: Self->LoadValue(false); break;
                            case Kind::Object: Self->LoadValue(Json::object()); break;
                            case Kind::List: Self->LoadValue(Json::array()); break;
                            case Kind::Empty: Self->LoadValue(nullptr); break;
                            }
                        }
                    });
                }
                return Result;
            }

            void Append(std::string const& Key, Json const& Value)
            {
                if (Depth >= 32) throw winrt::hresult_invalid_argument(::GetSettingsString(L"PropertyDepth"));
                auto Child = Make(ChildrenPanel, Id + L"_" + std::to_wstring(Next++),
                    Depth + 1, false, Type == Kind::Object, Key, Value);
                Button Remove;
                Remove.Content(winrt::box_value(::GetSettingsString(L"PropertyRemove")));
                Identify(Remove, Child->Id + L"_Remove");
                Remove.Click([Weak = weak_from_this(), ChildId = Child->Id](
                    winrt::IInspectable const&, winrt::RoutedEventArgs const&)
                {
                    if (auto Self = Weak.lock())
                    {
                        for (std::size_t Index = 0; Index < Self->Children.size(); ++Index)
                            if (Self->Children[Index]->Id == ChildId)
                            {
                                Self->ChildrenPanel.Children().RemoveAt(static_cast<std::uint32_t>(Index));
                                Self->Children.erase(Self->Children.begin() + Index);
                                break;
                            }
                    }
                });
                Child->Container.Children().Append(Remove);
                ChildrenPanel.Children().Append(Child->Container);
                Children.push_back(std::move(Child));
            }

            void LoadValue(Json const& Value)
            {
                Type = ValueKind(Value);
                Values.Children().Clear();
                Children.clear();
                Scalar = nullptr;
                Boolean = nullptr;
                ChildrenPanel = nullptr;
                Next = 0;
                if (Type == Kind::Object || Type == Kind::List)
                {
                    ChildrenPanel = Panel();
                    ChildrenPanel.Spacing(8);
                    Values.Children().Append(ChildrenPanel);
                    if (Type == Kind::Object)
                        for (auto It = Value.begin(); It != Value.end(); ++It) Append(It.key(), It.value());
                    else
                        for (auto const& Entry : Value) Append("", Entry);
                    Button Add;
                    Add.Content(winrt::box_value(::GetSettingsString(Type == Kind::Object ? L"PropertyAdd" : L"PropertyAddItem")));
                    Identify(Add, Id + L"_Add");
                    Add.IsEnabled(Depth < 32);
                    Add.Click([Weak = weak_from_this()](
                        winrt::IInspectable const&, winrt::RoutedEventArgs const&)
                    {
                        if (auto Self = Weak.lock()) Self->Append("", "");
                    });
                    Values.Children().Append(Add);
                }
                else if (Type == Kind::Boolean)
                {
                    Boolean = Check();
                    Boolean.Content(winrt::box_value(::GetSettingsString(L"PropertyOn")));
                    Boolean.IsChecked(Value.get<bool>());
                    Identify(Boolean, Id + L"_Value");
                    Values.Children().Append(Boolean);
                }
                else if (Type != Kind::Empty)
                {
                    Scalar = Box();
                    Scalar.Header(winrt::box_value(::GetSettingsString(L"PropertyValue")));
                    Scalar.Text(Value.is_string() ? winrt::to_hstring(Value.get<std::string>()) : winrt::to_hstring(Value.dump()));
                    Scalar.TextWrapping(winrt::TextWrapping::Wrap);
                    Identify(Scalar, Id + L"_Value");
                    Values.Children().Append(Scalar);
                }
                else
                {
                    Block Empty;
                    Empty.Text(::GetSettingsString(L"PropertyEmpty"));
                    Values.Children().Append(Empty);
                }
            }

            Json Read() const
            {
                if (Type == Kind::Object)
                {
                    Json Value = Json::object();
                    for (auto const& Child : Children)
                    {
                        auto Key = winrt::to_string(Child->NameInput.Text());
                        if (Key.empty() || Value.contains(Key))
                            throw winrt::hresult_invalid_argument(::GetSettingsString(L"PropertyInvalidName"));
                        Value[Key] = Child->Read();
                    }
                    return Value;
                }
                if (Type == Kind::List)
                {
                    Json Value = Json::array();
                    for (auto const& Child : Children) Value.push_back(Child->Read());
                    return Value;
                }
                if (Type == Kind::Boolean) return Boolean.IsChecked().Value();
                if (Type == Kind::Empty) return nullptr;
                auto Text = winrt::to_string(Scalar.Text());
                if (Type == Kind::Text) return Text;
                auto Number = Json::parse(Text, nullptr, false);
                if ((Type == Kind::Integer && !Number.is_number_integer()) ||
                    (Type == Kind::Decimal && !Number.is_number()))
                    throw winrt::hresult_invalid_argument(::GetSettingsString(L"PropertyInvalidNumber"));
                if (Type == Kind::Decimal) return Number.get<double>();
                return Number;
            }
        };
        std::shared_ptr<Node> m_Root;

    public:
        StructuredSettingsEditor(Panel const& Host, std::wstring Id)
        {
            m_Root = Node::Make(Host, std::move(Id), 0, true, false, "", Json::object());
            Button Clear;
            Clear.Content(winrt::box_value(::GetSettingsString(L"PropertyClear")));
            Identify(Clear, m_Root->Id + L"_Clear");
            Clear.Click([Weak = std::weak_ptr<Node>(m_Root)](
                winrt::IInspectable const&, winrt::RoutedEventArgs const&)
            {
                if (auto Root = Weak.lock()) Root->LoadValue(Json::object());
            });
            Host.Children().InsertAt(0, Clear);
        }

        void Load(Json const& Value)
        {
            if (!Value.is_object())
                throw winrt::hresult_invalid_argument(::GetSettingsString(L"PropertyObjectExpected"));
            m_Root->LoadValue(Value);
        }
        Json Read() const { return m_Root->Read(); }
    };
}

namespace winrt::NanaBox::implementation
{
    VirtualMachineSettingsPage::VirtualMachineSettingsPage(
        _In_ HWND WindowHandle,
        std::wstring const& ConfigurationFilePath,
        std::wstring const& Name,
        _In_opt_ NanaBox::MainWindow* MainWindow,
        std::function<std::string(std::string const&)> GuestQuery,
        std::shared_ptr<::NanaBox::SettingsHostOperations> HostOperations, bool HostOnly) :
        m_HostOnly(HostOnly),
        m_HostOperations(HostOperations ? std::move(HostOperations) : std::make_shared<::NanaBox::SettingsHostOperations>()),
        m_GuestQuery(std::move(GuestQuery)),
        m_WindowHandle(WindowHandle),
        m_ConfigurationFilePath(ConfigurationFilePath),
        m_MainWindow(MainWindow)
    {
        this->m_Configuration.Name = winrt::to_string(Name);
        if (ConfigurationFilePath.empty())
        {
            this->m_Configuration.GuestType = NanaBox::GuestType::Windows;
            this->m_Configuration.ProcessorCount = 2;
            this->m_Configuration.MemorySize = 2048;
            NanaBox::NetworkAdapterConfiguration NetworkAdapter;
            NetworkAdapter.Connected = true;
            NetworkAdapter.MacAddressMode = "Dynamic";
            this->m_Configuration.NetworkAdapters.push_back(NetworkAdapter);
        }
        this->UpdateWindowTitle();

        HICON ApplicationIconHandle = reinterpret_cast<HICON>(::LoadImageW(
            ::GetModuleHandleW(nullptr),
            MAKEINTRESOURCE(IDI_NANABOX),
            IMAGE_ICON,
            256,
            256,
            LR_SHARED));
        if (ApplicationIconHandle)
        {
            ::SendMessageW(
                this->m_WindowHandle,
                WM_SETICON,
                ICON_BIG,
                reinterpret_cast<LPARAM>(ApplicationIconHandle));
            ::SendMessageW(
                this->m_WindowHandle,
                WM_SETICON,
                ICON_SMALL,
                reinterpret_cast<LPARAM>(ApplicationIconHandle));
        }
    }

    VirtualMachineSettingsPage::~VirtualMachineSettingsPage() = default;


    void VirtualMachineSettingsPage::SetOperationResult(std::wstring const& Id, winrt::hstring const& Raw)
    {
        if (Id == L"ConfigurationStatusTextBox")
            this->ConfigurationStatusTextBox().Text(::DescribeSettingsResult(Raw));
        else
        {
            auto Summary = this->FindName(winrt::hstring(L"Summary" + Id)).try_as<winrt::TextBlock>();
            auto Tree = this->FindName(winrt::hstring(Id + L"Tree")).try_as<winrt::Windows::UI::Xaml::Controls::TreeView>();
            try
            {
                if (Summary) Summary.Text(::DescribeSettingsResult(Raw));
                if (Tree) ::FillResultTree(Tree, Raw);
            }
            catch (...)
            {
                if (Summary) Summary.Text(::GetSettingsString(L"ResultInfo"));
                if (Tree) Tree.RootNodes().Clear();
            }
            if (auto Details = this->FindName(winrt::hstring(L"Details" + Id)).try_as<winrt::CheckBox>())
            {
                bool Available = Tree && Tree.RootNodes().Size();
                Details.Visibility(Available ? winrt::Visibility::Visible : winrt::Visibility::Collapsed);
                if (Tree) Tree.Visibility(Available && Details.IsChecked().Value()
                    ? winrt::Visibility::Visible : winrt::Visibility::Collapsed);
            }
        }
        if (this->m_HostOnly && Id == L"HostManagementResult")
            this->ConfigurationStatusTextBox().Text(::DescribeSettingsResult(Raw));
        if (this->m_HostOperations->ReportTestResult)
            this->m_HostOperations->ReportTestResult(Id, Raw);
    }

    void VirtualMachineSettingsPage::ReloadConfiguration()
    {
        auto Content = ::ReadAllTextFromUtf8TextFile(this->m_ConfigurationFilePath);
        auto Configuration = NanaBox::DeserializeConfiguration(Content);
        this->m_LoadedConfigurationContent = std::move(Content);
        this->m_Configuration = Configuration;
        this->m_NativeCheckpointPolicy=std::make_shared<::NanaBox::NativeCheckpointPolicyView>(
            Configuration.HasCheckpointSettings,Configuration.CheckpointSettings,this->m_WindowHandle);
        this->NativeCheckpointPolicyContainer().Children().Clear();
        this->NativeCheckpointPolicyContainer().Children().Append(this->m_NativeCheckpointPolicy->Root);
        this->m_HcsComputeOptions=std::make_shared<::NanaBox::HcsComputeOptionsView>(Configuration.ComputeOptions);
        this->m_HcsGuestServices=std::make_shared<::NanaBox::HcsGuestServicesOptionsView>(Configuration.GuestServices);
        this->HcsTypedOptionsContainer().Children().Clear();
        this->HcsTypedOptionsContainer().Children().Append(this->m_HcsComputeOptions->Root);
        this->HcsTypedOptionsContainer().Children().Append(this->m_HcsGuestServices->Root);
        this->PopulateControls();
        this->ConfigurationStatusTextBox().Text(::GetSettingsString(L"ConfigurationLoaded"));
    }

    void VirtualMachineSettingsPage::ShowConfigurationError()
    {
        this->ConfigurationStatusTextBox().Text(Mile::WinRT::ToHResultError().message());
    }

    void VirtualMachineSettingsPage::UpdateWindowTitle()
    {
        if (this->m_HostOnly)
        {
            ::SetWindowTextW(this->m_WindowHandle, ::GetSettingsString(L"HostNetworkManagerTitle").c_str());
            return;
        }
        LPCWSTR TitleResource = this->m_ConfigurationFilePath.empty()
            ? L"CreateTitle"
            : L"Title";
        if (!this->m_Configuration.Name.empty())
        {
            TitleResource = this->m_ConfigurationFilePath.empty()
                ? L"NamedCreateTitle"
                : L"NamedTitle";
        }
        winrt::hstring Name = winrt::to_hstring(this->m_Configuration.Name);
        ::SetWindowTextW(
            this->m_WindowHandle,
            Mile::FormatWideString(
                ::GetSettingsString(TitleResource).c_str(),
                Name.c_str()).c_str());
    }

    void VirtualMachineSettingsPage::InitializeComponent()
    {
        VirtualMachineSettingsPageT::InitializeComponent();
        using namespace winrt::Windows::UI::Xaml::Controls;
        for (auto const& Binding : ::NanaBox::SettingsText::Bindings)
        {
            auto Element = this->FindName(Binding.Element).try_as<winrt::Windows::UI::Xaml::DependencyObject>();
            if (!Element) continue;
            auto Value = ::GetSettingsString(Binding.Key);
            std::wstring_view Property = Binding.Property;
            if (Property == L"Text")
            {
                if (auto Text = Element.try_as<TextBlock>()) Text.Text(Value);
                else if (auto Item = Element.try_as<winrt::Windows::UI::Xaml::Controls::MenuFlyoutItem>()) Item.Text(Value);
            }
            else if (Property == L"Content")
            {
                if (auto Control = Element.try_as<ContentControl>()) Control.Content(winrt::box_value(Value));
            }
            else if (Property == L"Header")
            {
                if (auto Box = Element.try_as<TextBox>()) Box.Header(winrt::box_value(Value));
                else if (auto Choice = Element.try_as<ComboBox>()) Choice.Header(winrt::box_value(Value));
                else if (auto Toggle = Element.try_as<winrt::Windows::UI::Xaml::Controls::ToggleSwitch>()) Toggle.Header(winrt::box_value(Value));
            }
            else if (Property == L"AutomationProperties.Name")
                winrt::AutomationProperties::SetName(Element, Value);
            else if (Property == L"AutomationProperties.HelpText")
                winrt::AutomationProperties::SetHelpText(Element, Value);
            else if (Property == L"ToolTipService.ToolTip")
                winrt::ToolTipService::SetToolTip(Element, winrt::box_value(Value));
        }
        this->AddScsiControllerButton().Content(winrt::box_value(::GetSettingsString(L"ScsiControllerAdd")));
        this->AddScsiControllerButton().Click([Weak = this->get_weak()](auto const&, auto const&)
        {
            if (auto Page = Weak.get()) try
            {
                if (Page->m_MainWindow || Page->m_ScsiControllerSettings.size() >= 4) return;
                GUID Id{};
                winrt::check_hresult(::CoCreateGuid(&Id));
                Page->AddScsiController({winrt::to_string(::FromGuid(Id)), {}});
            }
            catch (...) { ::ShowSettingsError(Page->m_WindowHandle); }
        });
        this->SettingsNavigation().ItemInvoked([Weak = this->get_weak()](
            winrt::IInspectable const&, TreeViewItemInvokedEventArgs const& Args)
        {
            if (auto Page = Weak.get())
                if (auto Node = Args.InvokedItem().try_as<TreeViewNode>())
                    Page->SelectNavigation(Node);
        });
        this->SettingsNavigation().LayoutUpdated([Weak = this->get_weak()](
            winrt::IInspectable const&, winrt::IInspectable const&)
        {
            if (auto Page = Weak.get()) Page->BindNavigationContainers();
        });
        this->SettingsNavigation().Loaded([Weak = this->get_weak()](
            winrt::IInspectable const&, winrt::RoutedEventArgs const&)
        {
            if (auto Page = Weak.get())
            {
                Page->m_NavigationAccessibilityBound = false;
                Page->RebuildNavigation();
            }
        });
        wchar_t TraceFlag[2]{};
        if (this->m_HostOperations->ReportTestResult &&
            ::GetEnvironmentVariableW(L"NANABOX_TEST_TRACE_LAYOUT", TraceFlag, 2) == 1 && TraceFlag[0] == L'1')
        {
            struct LayoutHistory
            {
                nlohmann::json Last;
                std::deque<nlohmann::json> Frames;
                std::uint64_t Sequence = 0, Repeated = 0;
            };
            auto History = std::make_shared<LayoutHistory>();
            this->LayoutUpdated([Weak = this->get_weak(), History](auto const&, auto const&)
            {
                auto Page = Weak.get();
                if (!Page || !Page->IsLoaded()) return;
                try
                {
                    // Opt-in test diagnostics read geometry only. No captions,
                    // configuration values, or layout properties are changed.
                    using Object = winrt::Windows::UI::Xaml::DependencyObject;
                    using Tree = winrt::Windows::UI::Xaml::Media::VisualTreeHelper;
                    auto Nodes = nlohmann::json::array();
                    std::function<void(Object const&, std::string const&, unsigned)> Visit;
                    Visit = [&](Object const& Current, std::string const& Path, unsigned Depth)
                    {
                        if (Depth > 32 || Nodes.size() >= 1200) return;
                        if (auto Element = Current.try_as<winrt::FrameworkElement>())
                        {
                            auto Desired = Element.DesiredSize();
                            nlohmann::json Node = {
                                {"Path", Path}, {"Name", winrt::to_string(Element.Name())},
                                {"Type", winrt::to_string(winrt::get_class_name(Current))},
                                {"Width", Element.ActualWidth()}, {"Height", Element.ActualHeight()},
                                {"DesiredWidth", Desired.Width}, {"DesiredHeight", Desired.Height},
                                {"Visibility", static_cast<std::int32_t>(Element.Visibility())}
                            };
                            if (auto Scroll = Current.try_as<ScrollViewer>())
                            {
                                Node["ExtentHeight"] = Scroll.ExtentHeight();
                                Node["ViewportHeight"] = Scroll.ViewportHeight();
                                Node["VerticalOffset"] = Scroll.VerticalOffset();
                            }
                            if (auto Bar = Current.try_as<winrt::Windows::UI::Xaml::Controls::Primitives::ScrollBar>())
                                Node["IndicatorMode"] = static_cast<std::int32_t>(Bar.IndicatorMode());
                            Nodes.push_back(std::move(Node));
                            if (Element.Visibility() == winrt::Visibility::Collapsed) return;
                        }
                        auto Count = Tree::GetChildrenCount(Current);
                        for (int Index = 0; Index < Count; ++Index)
                            Visit(Tree::GetChild(Current, Index), Path + "/" + std::to_string(Index), Depth + 1);
                    };
                    Visit(Page->Content().as<Object>(), "root", 0);
                    nlohmann::json Frame = {{"Navigation", winrt::to_string(Page->m_SelectedNavigation)},
                        {"RootWidth", Page->ActualWidth()}, {"RootHeight", Page->ActualHeight()}, {"Nodes", std::move(Nodes)}};
                    ++History->Sequence;
                    if (Frame == History->Last)
                    {
                        ++History->Repeated;
                        if (History->Repeated & (History->Repeated - 1)) return;
                    }
                    else { History->Last = Frame; History->Repeated = 0; }
                    Frame["Sequence"] = History->Sequence;
                    Frame["Repeated"] = History->Repeated;
                    if (History->Frames.size() == 16) History->Frames.pop_front();
                    History->Frames.push_back(std::move(Frame));
                    Page->m_HostOperations->ReportTestResult(L"LayoutTrace", winrt::to_hstring(
                        nlohmann::json(History->Frames).dump()));
                }
                catch (...) { /* Diagnostics must not affect the editor. */ }
            });
        }
        this->ProcessorCountSlider().Maximum((std::min)(::RecommendedProcessorMaximum(), 4294967295.0));
        ::BindRange(this->ProcessorCountSlider(), this->ProcessorCountTextBox(), ::GetSettingsString(L"ProcessorCountLabel.Text"), true, 4294967295.0, 0);
        this->MemorySizeSlider().Maximum((std::min)(::RecommendedMemoryMaximum(), 9007199254740991.0));
        ::BindRange(this->MemorySizeSlider(), this->MemorySizeTextBox(), ::GetSettingsString(L"MemorySizeLabel.Text"), true, 9007199254740991.0, 0);
        ::BindRange(this->ProcessorLimitSlider(), this->ProcessorLimitTextBox(), ::GetSettingsString(L"ProcessorLimitTextBox.Header"), false, 100.0, 3);
        ::BindRange(this->ProcessorWeightSlider(), this->ProcessorWeightTextBox(), ::GetSettingsString(L"ProcessorWeightTextBox.Header"), false, 10000.0, 0);
        ::BindRange(this->DpiScaleSlider(), this->DpiScaleTextBox(), ::GetSettingsString(L"DpiScale.Header"), false, 500.0, 0);
        this->VmmsMemorySlider().Maximum((std::min)(::RecommendedMemoryMaximum(), 16777216.0));
        ::BindRange(this->VmmsMemorySlider(), this->VmmsMemoryTextBox(), ::GetSettingsString(L"VmmsMemoryTextBox.Header"), true, 16777216.0, 0);
        this->VmmsProcessorSlider().Maximum((std::min)(::RecommendedProcessorMaximum(), 2048.0));
        ::BindRange(this->VmmsProcessorSlider(), this->VmmsProcessorTextBox(), ::GetSettingsString(L"VmmsProcessorTextBox.Header"), true, 2048.0, 0);
        this->VmmsMinimumMemorySlider().Maximum((std::min)(::RecommendedMemoryMaximum(), 16777216.0));
        ::BindRange(this->VmmsMinimumMemorySlider(), this->VmmsMinimumMemoryTextBox(), ::GetSettingsString(L"VmmsMinimumMemoryTextBox.Header"), true, 16777216.0, 0);
        this->VmmsMaximumMemorySlider().Maximum((std::min)(::RecommendedMemoryMaximum(), 16777216.0));
        ::BindRange(this->VmmsMaximumMemorySlider(), this->VmmsMaximumMemoryTextBox(), ::GetSettingsString(L"VmmsMaximumMemoryTextBox.Header"), true, 16777216.0, 0);
        ::BindRange(this->VmmsMemoryBufferSlider(), this->VmmsMemoryBufferTextBox(), ::GetSettingsString(L"VmmsMemoryBufferTextBox.Header"), false, 2000.0, 0);
        ::BindRange(this->VmmsMemoryPrioritySlider(), this->VmmsMemoryPriorityTextBox(), ::GetSettingsString(L"VmmsMemoryPriorityTextBox.Header"), false, 100.0, 0);
        ::BindRange(this->VmmsCpuReserveSlider(), this->VmmsCpuReserveTextBox(), ::GetSettingsString(L"VmmsCpuReserveTextBox.Header"), false, 100.0, 0);
        ::BindRange(this->VmmsCpuMaximumSlider(), this->VmmsCpuMaximumTextBox(), ::GetSettingsString(L"VmmsCpuMaximumTextBox.Header"), false, 100.0, 0);
        ::BindRange(this->VmmsCpuWeightSlider(), this->VmmsCpuWeightTextBox(), ::GetSettingsString(L"VmmsCpuWeightTextBox.Header"), false, 10000.0, 0);
        ::BindRange(this->VmmsReplicaHistorySlider(), this->VmmsReplicaHistoryTextBox(), ::GetSettingsString(L"VmmsReplicaHistoryTextBox.Header"), false, 24.0, 0);
        ::BindRange(this->VmmsNicVlanSlider(), this->VmmsNicVlanTextBox(), ::GetSettingsString(L"VmmsNicVlanTextBox.Header"), false, 4094.0, 0);
        ::BindRange(this->VmmsControllerNumberSlider(), this->VmmsControllerNumberTextBox(), ::GetSettingsString(L"VmmsControllerNumberTextBox.Header"), false, 3.0, 0);
        ::BindRange(this->VmmsControllerLocationSlider(), this->VmmsControllerLocationTextBox(), ::GetSettingsString(L"VmmsControllerLocationTextBox.Header"), false, 63.0, 0);
        // Keep spacing on the visible action fields themselves. A collapsed
        // parameter must not reserve a gap in the surrounding action form.
        auto VmmsFields = this->VmmsForm().Content().as<winrt::StackPanel>();
        VmmsFields.Spacing(0);
        for (auto const& Child : VmmsFields.Children())
        {
            if (auto Field = Child.try_as<winrt::FrameworkElement>())
            {
                auto Margin = Field.Margin();
                Margin.Bottom += 8;
                Field.Margin(Margin);
            }
        }
        this->RebuildNavigation();
        this->VmmsActionComboBox().SelectionChanged([Weak = this->get_weak()](
            winrt::IInspectable const& Sender, winrt::SelectionChangedEventArgs const&)
        {
            if (auto Page = Weak.get())
                ::UpdateVmmsActionFields(Page.get(), Sender.as<winrt::ComboBox>());
        });
        ::UpdateVmmsActionFields(this, this->VmmsActionComboBox());
        this->SectionHeading().Text(::GetSettingsString(L"TabGeneral.Content"));
        this->SizeChanged([Weak = this->get_weak()](winrt::IInspectable const&, winrt::Windows::UI::Xaml::SizeChangedEventArgs const& Args)
        {
            if (auto Page = Weak.get())
            {
                double Width = Args.NewSize().Width < 720 ? 184 : 232;
                if (Page->SettingsNavigationColumn().Width().Value != Width)
                    Page->SettingsNavigationColumn().Width(winrt::GridLengthHelper::FromPixels(Width));
            }
        });
        this->m_NetworkEditor = std::make_shared<::NanaBox::StructuredSettingsEditor>(this->NetworkAdvancedSettingsEditor(), L"NetworkAdvancedSettingsEditor");
        this->m_HcnEditor = std::make_shared<::NanaBox::StructuredSettingsEditor>(this->HcnSettingsEditor(), L"HcnSettingsEditor");
        this->HcnResourceComboBox().PlaceholderText(::GetSettingsString(L"HcnResourcesNotLoaded"));
        this->HcnGuidedPanel().Spacing(0);
        for (auto const& Child : this->HcnGuidedPanel().Children())
        {
            if (auto Field = Child.try_as<winrt::FrameworkElement>())
            {
                auto Margin = Field.Margin();
                Margin.Bottom += 8;
                Field.Margin(Margin);
            }
        }
        this->m_QueryEditor = std::make_shared<::NanaBox::StructuredSettingsEditor>(this->HcsQueryEditor(), L"HcsQueryEditor");
        this->m_SystemEditor = std::make_shared<::NanaBox::StructuredSettingsEditor>(this->AdditionalHcsSettingsEditor(), L"AdditionalHcsSettingsEditor");
        ::BindVisibility(this->DetailsNetworkPropertiesTextBox(), this->NetworkPropertiesTextBoxTree());
        this->SummaryNetworkPropertiesTextBox().Text(::GetSettingsString(L"ResultWaiting"));
        ::BindVisibility(this->DetailsNetworkDiagnosticsTextBox(), this->NetworkDiagnosticsTextBoxTree());
        this->SummaryNetworkDiagnosticsTextBox().Text(::GetSettingsString(L"ResultWaiting"));
        ::BindVisibility(this->DetailsHostManagementResult(), this->HostManagementResultTree());
        this->SummaryHostManagementResult().Text(::GetSettingsString(L"ResultWaiting"));
        ::BindVisibility(this->DetailsHcnResultTextBox(), this->HcnResultTextBoxTree());
        this->SummaryHcnResultTextBox().Text(::GetSettingsString(L"ResultWaiting"));
        ::BindVisibility(this->DetailsDiskResultTextBox(), this->DiskResultTextBoxTree());
        this->SummaryDiskResultTextBox().Text(::GetSettingsString(L"ResultWaiting"));
        ::BindVisibility(this->DetailsGuestToolsResult(), this->GuestToolsResultTree());
        this->SummaryGuestToolsResult().Text(::GetSettingsString(L"ResultWaiting"));
        ::BindVisibility(this->DetailsVmmsResultTextBox(), this->VmmsResultTextBoxTree());
        this->SummaryVmmsResultTextBox().Text(::GetSettingsString(L"ResultWaiting"));
        for (auto const& Details : { this->DetailsNetworkPropertiesTextBox(),
            this->DetailsNetworkDiagnosticsTextBox(), this->DetailsHostManagementResult(),
            this->DetailsHcnResultTextBox(), this->DetailsDiskResultTextBox(),
            this->DetailsGuestToolsResult(), this->DetailsVmmsResultTextBox() })
            Details.Visibility(winrt::Visibility::Collapsed);
        ::BindVisibility(this->MirroredNetworkingCheckBox(), this->MirroredOptionsPanel());
        ::BindVisibility(this->NetworkExpertCheckBox(), this->NetworkExpertCheckBoxPanel());
        ::BindVisibility(this->HcnExpertCheckBox(), this->HcnExpertCheckBoxPanel());
        auto UpdateHcnForm = [Weak = this->get_weak()]()
        {
            if (auto Page = Weak.get())
            {
                auto Choice = Page->HcnKindComboBox().SelectedItem().try_as<ComboBoxItem>();
                if (!Choice) return;
                auto Kind = winrt::unbox_value<winrt::hstring>(Choice.Tag());
                bool Expert = Page->HcnExpertCheckBox().IsChecked().Value();
                auto Visible = [](bool Show) { return Show ? winrt::Visibility::Visible : winrt::Visibility::Collapsed; };
                Page->HcnGuidedPanel().Visibility(Visible(!Expert));
                Page->HcnNameTextBox().Visibility(Visible(Expert || Kind == L"Network"));
                Page->HcnNetworkIdTextBox().Visibility(Visible(Expert));
                Page->HcnParentNetworkPanel().Visibility(Visible(Kind == L"Endpoint"));
                Page->HcnNamespacePanel().Visibility(Visible(Kind == L"Namespace"));
                Page->HcnEndpointReferencesPanel().Visibility(Visible(Kind == L"Namespace" || Kind == L"LoadBalancer" || Kind == L"Route"));
                Page->HcnLoadBalancerPanel().Visibility(Visible(Kind == L"LoadBalancer"));
                Page->HcnRoutePanel().Visibility(Visible(Kind == L"Route"));
            }
        };
        this->HcnKindComboBox().SelectionChanged([UpdateHcnForm](winrt::IInspectable const&, winrt::SelectionChangedEventArgs const&) { UpdateHcnForm(); });
        this->HcnExpertCheckBox().Checked([UpdateHcnForm](winrt::IInspectable const&, winrt::RoutedEventArgs const&) { UpdateHcnForm(); });
        this->HcnExpertCheckBox().Unchecked([UpdateHcnForm](winrt::IInspectable const&, winrt::RoutedEventArgs const&) { UpdateHcnForm(); });
        UpdateHcnForm();
        ::BindVisibility(this->HcsQueryExpertCheckBox(), this->HcsQueryExpertCheckBoxPanel());
        auto UpdateQueryMode = [Weak = winrt::make_weak(this->HcsQueryModeComboBox())](winrt::IInspectable const& Sender, winrt::RoutedEventArgs const&)
        {
            if (auto Choice = Weak.get()) Choice.Visibility(Sender.as<winrt::CheckBox>().IsChecked().Value()
                ? winrt::Visibility::Collapsed : winrt::Visibility::Visible);
        };
        this->HcsQueryExpertCheckBox().Checked(UpdateQueryMode);
        this->HcsQueryExpertCheckBox().Unchecked(UpdateQueryMode);
        ::BindVisibility(this->HcsExtensionsExpertCheckBox(), this->HcsExtensionsExpertCheckBoxPanel());
        auto UpdateNetworkMode = [Weak = this->get_weak()]()
        {
            if (auto Page = Weak.get())
            {
                bool Expert = Page->NetworkExpertCheckBox().IsChecked().Value();
                Page->NetworkBasicPanel().Visibility(Expert ? winrt::Visibility::Collapsed : winrt::Visibility::Visible);
                Page->NetworkNatPanel().Visibility(Page->NetworkModeComboBox().SelectedIndex() == 1
                    ? winrt::Visibility::Visible : winrt::Visibility::Collapsed);
            }
        };
        this->HostNicNameTextBox().TextChanged([Weak = this->get_weak()](auto const&, auto const&)
        { if (auto Page = Weak.get()) Page->UpdateHostNicActions(); });
        this->HostNicVlanTextBox().TextChanged([Weak = this->get_weak()](auto const&, auto const&)
        { if (auto Page = Weak.get()) Page->UpdateHostNicActions(); });
        this->HostNicSwitchComboBox().SelectionChanged([Weak = this->get_weak()](auto const&, auto const&)
        { if (auto Page = Weak.get()) Page->UpdateHostNicActions(); });
        this->HostNicEnabledToggle().Toggled([Weak = this->get_weak()](auto const&, auto const&)
        {
            if (auto Page = Weak.get())
            {
                if (Page->m_UpdatingHostNicControls) return;
                bool Enabled = Page->HostNicEnabledToggle().IsOn();
                Page->m_UpdatingHostNicControls = true;
                Page->HostNicEnabledToggle().IsOn(!Enabled);
                Page->m_UpdatingHostNicControls = false;
                winrt::Windows::UI::Xaml::Controls::Button Action;
                Action.Tag(winrt::box_value(Enabled ? L"HostNicEnable" : L"HostNicDisable"));
                Page->HostManagementButtonClick(Action, nullptr);
            }
        });
        this->ManagedSwitchTypeComboBox().SelectionChanged([Weak = this->get_weak()](auto const&, auto const&)
        { if (auto Page = Weak.get()) Page->UpdateHostSwitchForm(); });
        this->HostNicsComboBox().SelectionChanged([Weak = this->get_weak()](auto const&, auto const&)
        { if (auto Page = Weak.get()) Page->UpdateHostNicSelection(); });
        this->NetworkModeComboBox().SelectionChanged([UpdateNetworkMode](winrt::IInspectable const&, winrt::SelectionChangedEventArgs const&) { UpdateNetworkMode(); });
        this->NetworkExpertCheckBox().Checked([UpdateNetworkMode](winrt::IInspectable const&, winrt::RoutedEventArgs const&) { UpdateNetworkMode(); });
        this->NetworkExpertCheckBox().Unchecked([UpdateNetworkMode](winrt::IInspectable const&, winrt::RoutedEventArgs const&) { UpdateNetworkMode(); });
        UpdateNetworkMode();
        ::BindValuePicker(this->ClipboardKeyboardLayoutComboBox(), this->ClipboardKeyboardLayoutTextBox());
        ::BindValuePicker(this->FullScreenHotkeyComboBox(), this->FullScreenHotkeyTextBox());
        ::BindValuePicker(this->CtrlEscHotkeyComboBox(), this->CtrlEscHotkeyTextBox());
        ::BindValuePicker(this->AltEscHotkeyComboBox(), this->AltEscHotkeyTextBox());
        ::BindValuePicker(this->AltTabHotkeyComboBox(), this->AltTabHotkeyTextBox());
        ::BindValuePicker(this->AltShiftTabHotkeyComboBox(), this->AltShiftTabHotkeyTextBox());
        ::BindValuePicker(this->AltSpaceHotkeyComboBox(), this->AltSpaceHotkeyTextBox());
        ::BindValuePicker(this->CtrlAltDelHotkeyComboBox(), this->CtrlAltDelHotkeyTextBox());
        ::BindValuePicker(this->FocusReleaseLeftHotkeyComboBox(), this->FocusReleaseLeftHotkeyTextBox());
        ::BindValuePicker(this->FocusReleaseRightHotkeyComboBox(), this->FocusReleaseRightHotkeyTextBox());
        this->AssignmentModeComboBox().SelectionChanged([
            WeakSection = winrt::make_weak(this->GpuDeviceSection())](
                winrt::IInspectable const& Sender,
                winrt::SelectionChangedEventArgs const& Arguments)
        {
            UNREFERENCED_PARAMETER(Arguments);
            if (auto Section = WeakSection.get())
            {
                Section.Visibility(
                    Sender.as<winrt::ComboBox>().SelectedIndex() ==
                        static_cast<std::int32_t>(NanaBox::GpuAssignmentMode::List)
                        ? winrt::Visibility::Visible : winrt::Visibility::Collapsed);
            }
        });
        if (this->m_ConfigurationFilePath.empty())
        {
            this->PopulateControls();
        }
        else
        {
            try
            {
                this->ReloadConfiguration();
            }
            catch (...)
            {
                this->PopulateControls();
                this->ShowConfigurationError();
            }
        }
        if (this->m_HostOnly)
        {
            this->ReloadButton().Visibility(winrt::Visibility::Collapsed);
            this->OpenButton().Visibility(winrt::Visibility::Collapsed);
            this->ApplyButton().Visibility(winrt::Visibility::Collapsed);
            this->ValidateConfigurationButton().Visibility(winrt::Visibility::Collapsed);
            this->SettingsLabel4().Text(::GetSettingsString(L"HostNetworkNavigationTitle"));
            this->SettingsLabel127().Visibility(winrt::Visibility::Collapsed);
            this->ConfigurationStatusTextBox().Text(::GetSettingsString(L"HostNetworkManagerNote"));
        }
        this->RunNetworkManagementOperation(L"Refresh");
    }

    void VirtualMachineSettingsPage::SelectNavigation(
        winrt::Windows::UI::Xaml::Controls::TreeViewNode const& Node)
    {
        if (this->m_NavigationUpdating) return;
        for (auto const& Entry : this->m_NavigationEntries)
        {
            if (Entry.Node != Node) continue;
            if (this->m_ActiveNavigationNode == Node) return;
            bool ChangingPage = this->m_ActiveNavigation != Entry.Id;
            this->m_ActiveNavigationNode = Node;
            this->m_ActiveNavigation = Entry.Id;
            this->m_SelectedNavigation = Entry.Id;
            winrt::Windows::UI::Xaml::Controls::ScrollViewer Sections[] = {
                this->SectionGeneral(), this->SectionGpu(), this->SectionStorage(),
                this->SectionNetwork(), this->SectionShares(), this->SectionSession(),
                this->SectionSerial(), this->SectionGuestTools(), this->SectionHostManagement(),
                this->SectionVmms(), this->SectionHcn(), this->SectionAdvanced(),
                this->SectionSecurity(), this->SectionFirmware()
            };
            for (auto const& Section : Sections)
                Section.Visibility(Section == Entry.Section
                    ? winrt::Visibility::Visible : winrt::Visibility::Collapsed);
            auto ShowDevice = [&](auto const& Devices)
            {
                for (auto const& Device : Devices)
                    Device.Container.Visibility(Device.Container == Entry.Device
                        ? winrt::Visibility::Visible : winrt::Visibility::Collapsed);
            };
            ShowDevice(this->m_GpuDeviceSettings);
            ShowDevice(this->m_ScsiDeviceSettings);
            ShowDevice(this->m_ScsiControllerSettings);
            ShowDevice(this->m_NetworkAdapterSettings);
            ShowDevice(this->m_Plan9ShareSettings);
            ShowDevice(this->m_VirtualSmbShareSettings);
            bool Overview = !Entry.Device;
            for (auto const& Panel : { this->StorageOverviewPanel(), this->StorageActionsPanel(),
                this->NetworkOverviewPanel(), this->NetworkActionsPanel(),
                this->Plan9OverviewPanel(), this->Plan9ActionsPanel(),
                this->SmbOverviewPanel(), this->SmbActionsPanel() })
                Panel.Visibility(Overview ? winrt::Visibility::Visible : winrt::Visibility::Collapsed);
            for (auto const& Panel : { this->GuestStatusPanel(), this->GuestMountToolsPanel(),
                this->GuestClockToolsPanel(), this->GuestFileToolsPanel(), this->GuestFilesystemAccessPanel(),
                this->SessionKeyboardPanel(), this->SessionRedirectionPanel(), this->SessionDisplayPanel(),
                this->HostNetworkToolsPanel(), this->HostSwitchOverviewPanel(), this->HostSwitchToolsPanel(), this->HostNicToolsPanel(), this->HostFirewallToolsPanel() })
                Panel.Visibility(Panel == Entry.Device
                    ? winrt::Visibility::Visible : winrt::Visibility::Collapsed);
            this->SelectHostNetworkContext(Entry.Id, ChangingPage);
            this->SectionHeading().Text(winrt::unbox_value<winrt::hstring>(Node.Content()));
            if (ChangingPage) Entry.Section.ChangeView(nullptr, 0.0, nullptr, true);
            if (ChangingPage && !this->m_HostManagementRunning &&
                (Entry.Id == L"TabHostNics" || Entry.Id == L"TabHostSwitches"))
            {
                this->m_HostManagementRunning = true;
                this->RunHostManagementOperation(Entry.Id == L"TabHostNics" ? L"HostNicList" : L"SwitchList", "{}");
            }
            return;
        }
    }

    void VirtualMachineSettingsPage::BindNavigationContainers()
    {
        // ContainerFromNode requires the TreeView template's internal list.
        // Initialization and collection mutation can run before that list exists.
        if (this->m_NavigationUpdating || !this->SettingsNavigation().IsLoaded()) return;
        using namespace winrt::Windows::UI::Xaml::Controls;
        if (!this->m_NavigationAccessibilityBound)
        {
            // TreeView delegates its automation peer to the template's list.
            // Give that actual tree a stable identity and an accessible name.
            using Object = winrt::Windows::UI::Xaml::DependencyObject;
            using VisualTree = winrt::Windows::UI::Xaml::Media::VisualTreeHelper;
            std::function<bool(Object const&)> BindTree = [&](Object const& Current)
            {
                if (auto List = Current.try_as<TreeViewList>())
                {
                    winrt::AutomationProperties::SetAutomationId(List, L"SettingsNavigation");
                    winrt::AutomationProperties::SetName(List, ::GetSettingsString(L"SettingsNavigationTitle.Text"));
                    return true;
                }
                for (int Index = 0; Index < VisualTree::GetChildrenCount(Current); ++Index)
                    if (BindTree(VisualTree::GetChild(Current, Index))) return true;
                return false;
            };
            this->m_NavigationAccessibilityBound = BindTree(this->SettingsNavigation());
        }
        for (auto const& Entry : this->m_NavigationEntries)
        {
            auto Item = this->SettingsNavigation().ContainerFromNode(Entry.Node).try_as<TreeViewItem>();
            if (!Item) continue;
            auto Id = winrt::hstring(Entry.Id);
            auto Caption = winrt::unbox_value<winrt::hstring>(Entry.Node.Content());
            if (winrt::AutomationProperties::GetAutomationId(Item) != Id)
                winrt::AutomationProperties::SetAutomationId(Item, Id);
            if (winrt::AutomationProperties::GetName(Item) != Caption)
                winrt::AutomationProperties::SetName(Item, Caption);
            if (Item.Tag()) continue;
            Item.Tag(winrt::box_value(true));
            Item.RegisterPropertyChangedCallback(Primitives::SelectorItem::IsSelectedProperty(),
                [Weak = this->get_weak()](auto const& Sender, auto const&)
            {
                if (auto Page = Weak.get())
                {
                    auto Container = Sender.template as<TreeViewItem>();
                    if (Container.IsSelected())
                        Page->SelectNavigation(Page->SettingsNavigation().NodeFromContainer(Container));
                }
            });
        }
    }

    void VirtualMachineSettingsPage::RefreshNavigationLabels()
    {
        // Update captions in place so leaving a text field does not reset focus or scroll position.
        auto Refresh = [&](auto const& Rows, auto const& Detail)
        {
            for (std::size_t Index = 0; Index < Rows.size(); ++Index)
                for (auto const& Entry : this->m_NavigationEntries)
                    if (Entry.Device == Rows[Index].Container)
                    {
                        auto Label = std::to_wstring(Index + 1) + L"  " + std::wstring(Detail(Rows[Index]));
                        Entry.Node.Content(winrt::box_value(winrt::hstring(Label)));
                        if (Entry.Id == this->m_SelectedNavigation)
                            this->SectionHeading().Text(winrt::hstring(Label));
                        break;
                    }
        };
        Refresh(this->m_GpuDeviceSettings, [](auto const& Row) { return Row.DeviceInterface.Text(); });
        for (std::size_t Index = 0; Index < this->m_ScsiControllerSettings.size(); ++Index)
            for (auto const& Entry : this->m_NavigationEntries)
                if (Entry.Device == this->m_ScsiControllerSettings[Index].Container)
                {
                    auto Name = this->m_ScsiControllerSettings[Index].Name.Text();
                    auto Label = Name.empty() ? std::wstring(::GetSettingsString(L"ScsiControllerTitle").c_str()) + L" " + std::to_wstring(Index) : std::wstring(Name);
                    Entry.Node.Content(winrt::box_value(winrt::hstring(Label)));
                    if (Entry.Id == this->m_SelectedNavigation) this->SectionHeading().Text(winrt::hstring(Label));
                }
        for (auto const& Device : this->m_ScsiDeviceSettings)
            for (auto const& Entry : this->m_NavigationEntries)
                if (Entry.Device == Device.Container)
                {
                    auto Label = std::to_wstring(Device.Slot) + L"  " + std::filesystem::path(Device.Path.Text().c_str()).filename().wstring();
                    Entry.Node.Content(winrt::box_value(winrt::hstring(Label)));
                    if (Entry.Id == this->m_SelectedNavigation) this->SectionHeading().Text(winrt::hstring(Label));
                }
        Refresh(this->m_NetworkAdapterSettings, [](auto const& Row) {
            if (!Row.Name.Text().empty()) return Row.Name.Text();
            return Row.MacAddress.Text().empty() ? ::GetSettingsString(L"NetworkAdapterDefaultName") : Row.MacAddress.Text(); });
        Refresh(this->m_Plan9ShareSettings, [](auto const& Row) { return Row.Name.Text(); });
        Refresh(this->m_VirtualSmbShareSettings, [](auto const& Row) { return Row.Name.Text(); });
        this->BindNavigationContainers();
    }

    void VirtualMachineSettingsPage::RebuildNavigation()
    {
        if (this->m_PopulatingControls || !this->SettingsNavigation().IsLoaded()) return;
        using namespace winrt::Windows::UI::Xaml::Controls;
        this->m_NavigationUpdating = true;
        auto Reset = Mile::ScopeExitTaskHandler([this]() { this->m_NavigationUpdating = false; });
        // Preserve expansion by stable identifiers; a rebuild never reads or saves the guest configuration.
        std::map<std::wstring, bool> Expanded;
        for (auto const& Entry : this->m_NavigationEntries)
            Expanded[Entry.Id] = Entry.Node.IsExpanded();
        this->SettingsNavigation().RootNodes().Clear();
        this->m_NavigationEntries.clear();
        auto Add = [&](LPCWSTR Id, winrt::hstring const& Title, ScrollViewer const& Section,
            TreeViewNode const& Parent = nullptr, winrt::StackPanel const& Device = nullptr)
        {
            TreeViewNode Node;
            Node.Content(winrt::box_value(Title));
            auto Previous = Expanded.find(Id);
            Node.IsExpanded(Previous == Expanded.end()
                ? std::wstring_view(Id) == L"TabGeneral" : Previous->second);
            if (Parent) Parent.Children().Append(Node);
            else this->SettingsNavigation().RootNodes().Append(Node);
            this->m_NavigationEntries.push_back({Node, Section, Device, Id});
            return Node;
        };
        auto General = Add(L"TabGeneral", ::GetSettingsString(L"TabGeneral.Content"), this->SectionGeneral());
        if (!this->m_MainWindow)
        {
            Add(L"TabSecurity", ::GetSettingsString(L"TabSecurity.Content"), this->SectionSecurity(), General);
            Add(L"TabFirmware", ::GetSettingsString(L"TabFirmware.Content"), this->SectionFirmware(), General);
            Add(L"TabAdvanced", ::GetSettingsString(L"TabAdvanced.Content"), this->SectionAdvanced(), General);
        }
        auto Gpu = Add(L"TabGpu", ::GetSettingsString(L"TabGpu.Content"), this->SectionGpu());
        auto Storage = Add(L"TabStorage", ::GetSettingsString(L"TabStorage.Content"), this->SectionStorage());
        auto Network = Add(L"TabNetwork", ::GetSettingsString(L"TabNetwork.Content"), this->SectionNetwork());
        auto Shares = Add(L"TabShares", ::GetSettingsString(L"TabShares.Content"), this->SectionShares());
        auto Devices = [&](auto const& Rows, TreeViewNode const& Parent, ScrollViewer const& Section,
            LPCWSTR Prefix, auto const& GetDetail)
        {
            for (std::size_t Index = 0; Index < Rows.size(); ++Index)
            {
                auto Id = std::wstring(Prefix) + std::to_wstring(Index);
                auto Label = std::to_wstring(Index + 1) + L"  " + std::wstring(GetDetail(Rows[Index]));
                Add(Id.c_str(), winrt::hstring(Label), Section, Parent, Rows[Index].Container);
            }
        };
        Devices(this->m_GpuDeviceSettings, Gpu, this->SectionGpu(), L"DeviceGpu",
            [](auto const& Row) { return Row.DeviceInterface.Text(); });
        for (std::size_t ControllerIndex = 0; ControllerIndex < this->m_ScsiControllerSettings.size(); ++ControllerIndex)
        {
            auto const& Controller = this->m_ScsiControllerSettings[ControllerIndex];
            auto Id = L"ScsiController" + std::to_wstring(ControllerIndex);
            auto Caption = Controller.Name.Text().empty()
                ? std::wstring(::GetSettingsString(L"ScsiControllerTitle").c_str()) + L" " + std::to_wstring(ControllerIndex)
                : std::wstring(Controller.Name.Text());
            auto Parent = Add(Id.c_str(), winrt::hstring(Caption), this->SectionStorage(), Storage, Controller.Container);
            for (std::size_t Index = 0; Index < this->m_ScsiDeviceSettings.size(); ++Index)
            {
                auto const& Device = this->m_ScsiDeviceSettings[Index];
                if (Device.ControllerId != Controller.Id) continue;
                auto DeviceId = L"DeviceStorage" + std::to_wstring(Index);
                auto Label = std::to_wstring(Device.Slot) + L"  " + std::filesystem::path(Device.Path.Text().c_str()).filename().wstring();
                Add(DeviceId.c_str(), winrt::hstring(Label), this->SectionStorage(), Parent, Device.Container);
            }
        }
        Devices(this->m_NetworkAdapterSettings, Network, this->SectionNetwork(), L"DeviceNetwork",
            [](auto const& Row) {
            if (!Row.Name.Text().empty()) return Row.Name.Text();
            return Row.MacAddress.Text().empty() ? ::GetSettingsString(L"NetworkAdapterDefaultName") : Row.MacAddress.Text(); });
        Devices(this->m_Plan9ShareSettings, Shares, this->SectionShares(), L"DevicePlan9",
            [](auto const& Row) { return Row.Name.Text(); });
        Devices(this->m_VirtualSmbShareSettings, Shares, this->SectionShares(), L"DeviceSmb",
            [](auto const& Row) { return Row.Name.Text(); });
        auto Session = Add(L"TabSession", ::GetSettingsString(L"TabSession.Content"),
            this->SectionSession(), nullptr, this->SessionKeyboardPanel());
        Add(L"TabSessionRedirection", ::GetSettingsString(L"EnhancedSessionTitle.Text"),
            this->SectionSession(), Session, this->SessionRedirectionPanel());
        Add(L"TabSessionDisplay", ::GetSettingsString(L"VideoMonitorTitle.Text"),
            this->SectionSession(), Session, this->SessionDisplayPanel());
        Add(L"TabSerial", ::GetSettingsString(L"TabSerial.Content"), this->SectionSerial());
        Add(L"TabGuestMounts", ::GetSettingsString(L"GuestPlan9Title.Text"),
            this->SectionGuestTools(), Shares, this->GuestMountToolsPanel());
        auto GuestTools = Add(L"TabGuestTools", ::GetSettingsString(L"TabGuestTools.Content"),
            this->SectionGuestTools(), nullptr, this->GuestStatusPanel());
        Add(L"TabGuestClock", ::GetSettingsString(L"GuestClockTitle.Text"),
            this->SectionGuestTools(), GuestTools, this->GuestClockToolsPanel());
        Add(L"TabGuestFiles", ::GetSettingsString(L"GuestExchangeTitle.Text"),
            this->SectionGuestTools(), GuestTools, this->GuestFileToolsPanel());
        Add(L"TabGuestFilesystemAccess", ::GetSettingsString(L"GuestFilesystemAccessTitle"),
            this->SectionGuestTools(), GuestTools, this->GuestFilesystemAccessPanel());
        auto Host = Add(L"TabHostManagement", ::GetSettingsString(L"TabHostManagement.Content"),
            this->SectionHostManagement(), nullptr, this->HostNetworkToolsPanel());
        auto Switches = Add(L"TabHostSwitches", ::GetSettingsString(L"ManagedSwitchTitle.Text"),
            this->SectionHostManagement(), this->m_HostOnly ? TreeViewNode{nullptr} : Host, this->HostSwitchOverviewPanel());
        Add(L"HostSwitchCreate", ::GetSettingsString(L"HostSwitchNewTitle"), this->SectionHostManagement(), Switches, this->HostSwitchToolsPanel());
        auto NicInventory = nlohmann::json::parse(this->m_HostNicInventory);
        for (auto const& Switch : nlohmann::json::parse(this->m_HostSwitchInventory))
        {
            auto Id = Switch.at("Id").get<std::string>();
            auto Label = Switch.at("Name").get<std::string>();
            if (Label.starts_with("NanaBox.Managed.")) Label.erase(0, 16);
            auto Node = Add(winrt::to_hstring("HostSwitch_" + Id).c_str(), winrt::to_hstring(Label),
                this->SectionHostManagement(), Switches, this->HostSwitchToolsPanel());
            for (auto const& Nic : NicInventory)
                if (Nic.value("SwitchId", std::string()) == Id)
                    Add(winrt::to_hstring("HostNic_" + Nic.at("Id").get<std::string>()).c_str(),
                        winrt::to_hstring(Nic.at("Name").get<std::string>()), this->SectionHostManagement(), Node, this->HostNicToolsPanel());
            if (Switch.value("Type", std::string()) != "Private")
                Add(winrt::to_hstring("HostNicAdd_" + Id).c_str(), ::GetSettingsString(L"HostNicAddTitle"),
                    this->SectionHostManagement(), Node, this->HostNicToolsPanel());
        }
        Add(L"TabHostNics", ::GetSettingsString(L"HostNicTitle"),
            this->SectionHostManagement(), Host, this->HostNicToolsPanel());
        Add(L"TabHostFirewall", ::GetSettingsString(L"FirewallManagerTitle.Text"),
            this->SectionHostManagement(), Host, this->HostFirewallToolsPanel());
        Add(L"TabVmms", ::GetSettingsString(L"TabVmms.Content"), this->SectionVmms());
        Add(L"TabHcn", ::GetSettingsString(L"TabHcn.Content"), this->SectionHcn());
        if (this->m_HostOnly)
        {
            auto Keep = [&](auto const& Entry) { return Entry.Section == this->SectionHostManagement() || Entry.Section == this->SectionHcn(); };
            for (auto It = this->m_NavigationEntries.begin(); It != this->m_NavigationEntries.end();)
                if (!Keep(*It)) It = this->m_NavigationEntries.erase(It); else ++It;
            this->SettingsNavigation().RootNodes().Clear();
            this->SettingsNavigation().RootNodes().Append(Switches);
            this->SettingsNavigation().RootNodes().Append(Host);
            for (auto const& Entry : this->m_NavigationEntries)
                if (Entry.Section == this->SectionHcn() && !Entry.Node.Parent())
                    this->SettingsNavigation().RootNodes().Append(Entry.Node);
            Host.IsExpanded(true);
            Switches.IsExpanded(true);
        }
        auto Selected = this->m_HostOnly ? Switches : this->m_NavigationEntries.front().Node;
        for (auto const& Entry : this->m_NavigationEntries)
            if (Entry.Id == this->m_SelectedNavigation) Selected = Entry.Node;
        if (Selected.Parent()) Selected.Parent().IsExpanded(true);
        this->SettingsNavigation().SelectedNodes().Clear();
        this->SettingsNavigation().SelectedNodes().Append(Selected);
        this->m_NavigationUpdating = false;
        this->SelectNavigation(Selected);
    }

    void VirtualMachineSettingsPage::PopulateCompatibilityPolicies()
    {
        auto Panel = this->CompatibilityPolicyChoices();
        Panel.Children().Clear();
        this->m_CompatibilityPolicyChoices.clear();
        auto Add = [&](std::string const& Name, winrt::hstring const& Label, winrt::hstring const& Help)
        {
            winrt::StackPanel Card; Card.Spacing(4);
            winrt::CheckBox Choice;
            winrt::TextBlock Caption; Caption.Text(Label); Caption.TextWrapping(winrt::TextWrapping::Wrap);
            Choice.Content(Caption); Choice.HorizontalAlignment(winrt::HorizontalAlignment::Stretch);
            Choice.IsChecked(std::find(this->m_Configuration.Policies.begin(), this->m_Configuration.Policies.end(), Name) != this->m_Configuration.Policies.end());
            winrt::AutomationProperties::SetAutomationId(Choice, winrt::to_hstring("CompatibilityPolicy_" + Name));
            winrt::AutomationProperties::SetName(Choice, Label);
            winrt::AutomationProperties::SetHelpText(Choice, Help);
            winrt::TextBlock Detail; Detail.Text(Help); Detail.TextWrapping(winrt::TextWrapping::Wrap);
            Detail.FontSize(12); Detail.Opacity(0.75); Detail.Margin(winrt::ThicknessHelper::FromLengths(32, 0, 0, 0));
            Card.Children().Append(Choice); Card.Children().Append(Detail); Panel.Children().Append(Card);
            this->m_CompatibilityPolicyChoices.emplace_back(Name, Choice);
        };
        for (auto const* Name : {"LegacyPcrMeasurement", "DisableSha384Pcr", "LegacyRteWidth", "LegacyTrustedLaunchMemoryMap", "LegacyApicSelectionLogic", "LegacyApicManganeseOverride", "LegacyGpaLayout", "ForceLegacyHcl", "ForceCurrentHcl", "UseExtendedMaxVpPerSocketLimit"})
        {
            auto Key = winrt::to_hstring(std::string("CompatibilityPolicy_") + Name);
            Add(Name, ::GetSettingsString((Key + L"Label").c_str()), ::GetSettingsString((Key + L"Help").c_str()));
        }
        std::set<std::string> Seen;
        for (auto const& Name : this->m_Configuration.Policies)
            if (Seen.insert(Name).second && std::none_of(this->m_CompatibilityPolicyChoices.begin(), this->m_CompatibilityPolicyChoices.end(), [&](auto const& Entry) { return Entry.first == Name; }))
                Add(Name, winrt::to_hstring(Name), ::GetSettingsString(L"CompatibilityUnknownHelp"));
    }

    void VirtualMachineSettingsPage::PopulateControls()
    {
        this->m_PopulatingControls = true;
        auto ResetPopulating = Mile::ScopeExitTaskHandler([this]() { this->m_PopulatingControls = false; });
        this->UpdateWindowTitle();
        this->ReloadButton().IsEnabled(!this->m_ConfigurationFilePath.empty());
        this->OpenButton().IsEnabled(!this->m_ConfigurationFilePath.empty());
        this->RuntimeNotice().Visibility(this->m_MainWindow
            ? winrt::Visibility::Visible
            : winrt::Visibility::Collapsed);

        {
            this->GuestTypeRow().Visibility(this->m_MainWindow ? winrt::Visibility::Collapsed : winrt::Visibility::Visible);
            this->GuestTypeComboBox().SelectedIndex(static_cast<std::int32_t>(this->m_Configuration.GuestType));
            this->GuestTypeSelectionChanged(nullptr, nullptr);
            this->NameTextBox().Text(
                winrt::to_hstring(this->m_Configuration.Name));
            this->NameRow().Visibility(this->m_MainWindow
                ? winrt::Visibility::Collapsed
                : winrt::Visibility::Visible);
            this->ProcessorCountTextBox().Text(
                winrt::to_hstring(this->m_Configuration.ProcessorCount));
            this->ProcessorCountRow().Visibility(this->m_MainWindow
                ? winrt::Visibility::Collapsed
                : winrt::Visibility::Visible);
            this->MemorySizeTextBox().Text(
                winrt::to_hstring(this->m_Configuration.MemorySize));
            this->ResourceAllocationPanel().Visibility(this->m_MainWindow
                ? winrt::Visibility::Collapsed : winrt::Visibility::Visible);
            this->ProcessorLimitTextBox().Text(::FormatCpuPercentage(this->m_Configuration.ProcessorLimit));
            this->ProcessorWeightTextBox().Text(winrt::to_hstring(this->m_Configuration.ProcessorWeight));
            this->MemoryOvercommitCheckBox().IsChecked(this->m_Configuration.AllowMemoryOvercommit);
            this->DeferredCommitCheckBox().IsChecked(this->m_Configuration.EnableDeferredCommit);
            this->StorageIopsMaximumTextBox().Text(winrt::to_hstring(this->m_Configuration.StorageIopsMaximum));
            this->StorageBandwidthMaximumTextBox().Text(winrt::to_hstring(this->m_Configuration.StorageBandwidthMaximum));
            this->SecureBootCheckBox().IsChecked(
                this->m_Configuration.SecureBoot);
            this->SecureBootRow().Visibility(this->m_MainWindow
                ? winrt::Visibility::Collapsed
                : winrt::Visibility::Visible);
            this->TpmCheckBox().IsChecked(this->m_Configuration.Tpm);
            this->TpmRow().Visibility(this->m_MainWindow
                ? winrt::Visibility::Collapsed
                : winrt::Visibility::Visible);
            this->VirtualizationExtensionsCheckBox().IsChecked(
                this->m_Configuration.ExposeVirtualizationExtensions);
            this->VirtualizationExtensionsRow().Visibility(this->m_MainWindow
                ? winrt::Visibility::Collapsed
                : winrt::Visibility::Visible);
        }

        {
            NanaBox::ComPortsConfiguration const& Configuration =
                this->m_Configuration.ComPorts;
            this->UefiConsoleComboBox().SelectedIndex(
                static_cast<std::int32_t>(Configuration.UefiConsole));
            this->UefiConsoleRow().Visibility(this->m_MainWindow
                ? winrt::Visibility::Collapsed
                : winrt::Visibility::Visible);
            this->ComPort1TextBox().Text(
                winrt::to_hstring(Configuration.ComPort1));
            this->ComPort2TextBox().Text(
                winrt::to_hstring(Configuration.ComPort2));
        }

        {
            NanaBox::GpuConfiguration const& Configuration =
                this->m_Configuration.Gpu;
            this->AssignmentModeComboBox().SelectedIndex(
                static_cast<std::int32_t>(Configuration.AssignmentMode));
            this->EnableHostDriverStoreCheckBox().IsChecked(
                Configuration.EnableHostDriverStore);
            this->EnableHostDriverStoreRow().Visibility(this->m_MainWindow
                ? winrt::Visibility::Collapsed
                : winrt::Visibility::Visible);
        }

        {
            this->GpuDevicePanel().Children().Clear();
            this->m_GpuDeviceSettings.clear();
            this->AddGpuDeviceButton().IsEnabled(true);
            for (auto const& Configuration :
                this->m_Configuration.Gpu.SelectedDevices)
            {
                this->AddGpuDevice(Configuration.first, Configuration.second);
            }
        }

        {
            this->NetworkStatusButton().IsEnabled(this->m_MainWindow != nullptr || bool(this->m_HostOperations->NetworkDiagnostics));
            this->NetworkRetryButton().IsEnabled((this->m_MainWindow != nullptr && this->m_Configuration.MirroredNetworking) ||
                bool(this->m_HostOperations->NetworkDiagnostics));
            this->MirroredNetworkingPanel().Visibility(this->m_MainWindow
                ? winrt::Visibility::Collapsed : winrt::Visibility::Visible);
            this->MirroredNetworkingCheckBox().IsChecked(this->m_Configuration.MirroredNetworking);
            this->MirroredAutoReservePortsCheckBox().IsChecked(this->m_Configuration.MirroredAutoReservePorts);
            this->MirroredBindCoordinationCheckBox().IsChecked(this->m_Configuration.MirroredBindCoordination);
            this->MirroredDnsTunnelingCheckBox().IsChecked(this->m_Configuration.MirroredDnsTunneling);
            this->MirroredLoopbackCheckBox().IsChecked(this->m_Configuration.MirroredLoopback);
            this->MirroredHostAddressLoopbackCheckBox().IsChecked(this->m_Configuration.MirroredHostAddressLoopback);
            this->MirroredFirewallCreatorTextBox().Text(winrt::to_hstring(this->m_Configuration.MirroredFirewallCreatorId));
            this->MirroredTcpPortsTextBox().Text(::MakeSettingLines(this->m_Configuration.MirroredTcpPorts));
            this->MirroredUdpPortsTextBox().Text(::MakeSettingLines(this->m_Configuration.MirroredUdpPorts));
            this->MirroredIgnoredPortsTextBox().Text(::MakeSettingLines(this->m_Configuration.MirroredIgnoredPorts));
            this->NetworkAdapterPanel().Children().Clear();
            this->m_NetworkAdapterSettings.clear();
            this->AddNetworkAdapterButton().IsEnabled(true);
            for (auto const& Configuration :
                this->m_Configuration.NetworkAdapters)
            {
                this->AddNetworkAdapter(Configuration, true);
            }
        }

        {
            NanaBox::NormalizeScsiTopology(this->m_Configuration);
            this->ScsiDevicePanel().Children().Clear();
            this->m_ScsiDeviceSettings.clear();
            this->ScsiControllerPanel().Children().Clear();
            this->m_ScsiControllerSettings.clear();
            for (auto const& Controller : this->m_Configuration.ScsiControllers)
                this->AddScsiController(Controller);
            for (auto const& Configuration :
                this->m_Configuration.ScsiDevices)
            {
                this->AddScsiDevice(Configuration, true);
            }
        }

        {
            this->StateFilesSection().Visibility(this->m_MainWindow
                ? winrt::Visibility::Collapsed
                : winrt::Visibility::Visible);
            this->GuestStateFileTextBox().Text(
                winrt::to_hstring(this->m_Configuration.GuestStateFile));
            this->RuntimeStateFileTextBox().Text(
                winrt::to_hstring(this->m_Configuration.RuntimeStateFile));
        }

        {
            NanaBox::KeyboardConfiguration const& Configuration =
                this->m_Configuration.Keyboard;
            this->RedirectKeyCombinationsCheckBox().IsChecked(
                Configuration.RedirectKeyCombinations);
            this->ClipboardKeyboardLayoutTextBox().Text(winrt::to_hstring(Configuration.ClipboardKeyboardLayout));
            this->ClipboardGtkUnicodeCheckBox().IsChecked(Configuration.ClipboardGtkUnicode);
            this->ClipboardWindowsUnicodeCheckBox().IsChecked(Configuration.ClipboardWindowsUnicode);
            this->FullScreenHotkeyTextBox().Text(
                winrt::to_hstring(Configuration.FullScreenHotkey));
            this->CtrlEscHotkeyTextBox().Text(
                winrt::to_hstring(Configuration.CtrlEscHotkey));
            this->AltEscHotkeyTextBox().Text(
                winrt::to_hstring(Configuration.AltEscHotkey));
            this->AltTabHotkeyTextBox().Text(
                winrt::to_hstring(Configuration.AltTabHotkey));
            this->AltShiftTabHotkeyTextBox().Text(
                winrt::to_hstring(Configuration.AltShiftTabHotkey));
            this->AltSpaceHotkeyTextBox().Text(
                winrt::to_hstring(Configuration.AltSpaceHotkey));
            this->CtrlAltDelHotkeyTextBox().Text(
                winrt::to_hstring(Configuration.CtrlAltDelHotkey));
            this->FocusReleaseLeftHotkeyTextBox().Text(
                winrt::to_hstring(Configuration.FocusReleaseLeftHotkey));
            this->FocusReleaseRightHotkeyTextBox().Text(
                winrt::to_hstring(Configuration.FocusReleaseRightHotkey));
            ::PopulateValuePicker(this->ClipboardKeyboardLayoutComboBox(), this->ClipboardKeyboardLayoutTextBox(), ::KeyboardLayouts(), L"LayoutCustom");
            auto KeyChoices = ::HotkeyChoices();
            ::PopulateValuePicker(this->FullScreenHotkeyComboBox(), this->FullScreenHotkeyTextBox(), KeyChoices, L"KeyCustom");
            ::PopulateValuePicker(this->CtrlEscHotkeyComboBox(), this->CtrlEscHotkeyTextBox(), KeyChoices, L"KeyCustom");
            ::PopulateValuePicker(this->AltEscHotkeyComboBox(), this->AltEscHotkeyTextBox(), KeyChoices, L"KeyCustom");
            ::PopulateValuePicker(this->AltTabHotkeyComboBox(), this->AltTabHotkeyTextBox(), KeyChoices, L"KeyCustom");
            ::PopulateValuePicker(this->AltShiftTabHotkeyComboBox(), this->AltShiftTabHotkeyTextBox(), KeyChoices, L"KeyCustom");
            ::PopulateValuePicker(this->AltSpaceHotkeyComboBox(), this->AltSpaceHotkeyTextBox(), KeyChoices, L"KeyCustom");
            ::PopulateValuePicker(this->CtrlAltDelHotkeyComboBox(), this->CtrlAltDelHotkeyTextBox(), KeyChoices, L"KeyCustom");
            ::PopulateValuePicker(this->FocusReleaseLeftHotkeyComboBox(), this->FocusReleaseLeftHotkeyTextBox(), KeyChoices, L"KeyCustom");
            ::PopulateValuePicker(this->FocusReleaseRightHotkeyComboBox(), this->FocusReleaseRightHotkeyTextBox(), KeyChoices, L"KeyCustom");
        }

        {
            NanaBox::EnhancedSessionConfiguration const& Configuration =
                this->m_Configuration.EnhancedSession;
            this->RedirectAudioCheckBox().IsChecked(
                Configuration.RedirectAudio);
            this->RedirectAudioCaptureCheckBox().IsChecked(
                Configuration.RedirectAudioCapture);
            this->RedirectDrivesCheckBox().IsChecked(
                Configuration.RedirectDrives);
            this->RedirectPrintersCheckBox().IsChecked(
                Configuration.RedirectPrinters);
            this->RedirectPortsCheckBox().IsChecked(
                Configuration.RedirectPorts);
            this->RedirectSmartCardsCheckBox().IsChecked(
                Configuration.RedirectSmartCards);
            this->RedirectClipboardCheckBox().IsChecked(
                Configuration.RedirectClipboard);
            this->RedirectDevicesCheckBox().IsChecked(
                Configuration.RedirectDevices);
            this->RedirectPOSDevicesCheckBox().IsChecked(
                Configuration.RedirectPOSDevices);
            this->RedirectDynamicDrivesCheckBox().IsChecked(
                Configuration.RedirectDynamicDrives);
            this->RedirectDynamicDevicesCheckBox().IsChecked(
                Configuration.RedirectDynamicDevices);
        }

        {
            ::PopulateRedirectionChoices(
                this->DrivePanel(),
                std::map<std::string, winrt::hstring>(),
                this->m_Configuration.EnhancedSession.Drives);
            this->RefreshDrives();
        }

        {
            ::PopulateRedirectionChoices(
                this->DevicePanel(),
                std::map<std::string, winrt::hstring>(),
                this->m_Configuration.EnhancedSession.Devices);
            this->RefreshDevices();
        }

        {
            this->ChipsetInformationSection().Visibility(this->m_MainWindow
                ? winrt::Visibility::Collapsed
                : winrt::Visibility::Visible);
            NanaBox::ChipsetInformationConfiguration const& Configuration =
                this->m_Configuration.ChipsetInformation;
            this->BaseBoardSerialNumberTextBox().Text(
                winrt::to_hstring(Configuration.BaseBoardSerialNumber));
            this->ChassisSerialNumberTextBox().Text(
                winrt::to_hstring(Configuration.ChassisSerialNumber));
            this->ChassisAssetTagTextBox().Text(
                winrt::to_hstring(Configuration.ChassisAssetTag));
            this->ManufacturerTextBox().Text(
                winrt::to_hstring(Configuration.Manufacturer));
            this->ProductNameTextBox().Text(
                winrt::to_hstring(Configuration.ProductName));
            this->ChipsetVersionTextBox().Text(
                winrt::to_hstring(Configuration.Version));
            this->SerialNumberTextBox().Text(
                winrt::to_hstring(Configuration.SerialNumber));
            this->UUIDTextBox().Text(
                winrt::to_hstring(Configuration.UUID));
            this->SKUNumberTextBox().Text(
                winrt::to_hstring(Configuration.SKUNumber));
            this->FamilyTextBox().Text(
                winrt::to_hstring(Configuration.Family));
        }

        {
            NanaBox::VideoMonitorConfiguration const& Configuration =
                this->m_Configuration.VideoMonitor;
            this->HorizontalResolutionTextBox().Text(
                winrt::to_hstring(Configuration.HorizontalResolution));
            this->HorizontalResolutionRow().Visibility(this->m_MainWindow
                ? winrt::Visibility::Collapsed
                : winrt::Visibility::Visible);
            this->VerticalResolutionTextBox().Text(
                winrt::to_hstring(Configuration.VerticalResolution));
            this->VerticalResolutionRow().Visibility(this->m_MainWindow
                ? winrt::Visibility::Collapsed
                : winrt::Visibility::Visible);
            this->DisableDpiScalingCheckBox().IsChecked(
                Configuration.DisableBasicSessionDpiScaling);
            this->DpiOverrideCheckBox().IsChecked(Configuration.EnableDpiScalingValueOverride);
            this->DpiScaleTextBox().Text(winrt::to_hstring(Configuration.OverriddenDpiScalingValue));
            this->ContentResizingCheckBox().IsChecked(Configuration.EnableContentResizing);
            this->ConnectionBarCheckBox().IsChecked(Configuration.ShowFullScreenModeConnectionBar);
        }

        {
            this->PoliciesSection().Visibility(this->m_MainWindow
                ? winrt::Visibility::Collapsed
                : winrt::Visibility::Visible);
            this->PopulateCompatibilityPolicies();
            this->HcsExtensionsSection().Visibility(this->m_MainWindow
                ? winrt::Visibility::Collapsed : winrt::Visibility::Visible);
            this->HcsSchemaMinorTextBox().Text(winrt::to_hstring(this->m_Configuration.HcsSchemaMinor));
            this->m_SystemEditor->Load(this->m_Configuration.AdditionalHcsSettings.empty()
                ? nlohmann::json::object() : nlohmann::json::parse(this->m_Configuration.AdditionalHcsSettings));
        }

        {
            bool CanEdit = !this->m_MainWindow || this->m_Configuration.GuestType == NanaBox::GuestType::Linux;
            this->Plan9ShareSection().Visibility(CanEdit
                ? winrt::Visibility::Visible : winrt::Visibility::Collapsed);
            this->Plan9SharePanel().Children().Clear();
            this->m_Plan9ShareSettings.clear();
            this->AddPlan9ShareButton().IsEnabled(CanEdit);
            if (CanEdit)
            {
                for (auto const& Configuration :
                    this->m_Configuration.Plan9Shares)
                {
                    this->AddPlan9Share(Configuration);
                }
            }
        }

        {
            bool CanEdit = !this->m_MainWindow ||
                this->m_Configuration.GuestType == NanaBox::GuestType::Windows;
            this->VirtualSmbShareSection().Visibility(CanEdit
                ? winrt::Visibility::Visible : winrt::Visibility::Collapsed);
            this->VirtualSmbLiveNote().Visibility(this->m_MainWindow
                ? winrt::Visibility::Visible : winrt::Visibility::Collapsed);
            this->VirtualSmbSharePanel().Children().Clear();
            this->m_VirtualSmbShareSettings.clear();
            this->AddVirtualSmbShareButton().IsEnabled(CanEdit && (!this->m_MainWindow ||
                !this->m_Configuration.VirtualSmbShares.empty() || this->m_Configuration.Gpu.EnableHostDriverStore));
            if (CanEdit)
            {
                for (auto const& Configuration :
                    this->m_Configuration.VirtualSmbShares)
                {
                    this->AddVirtualSmbShare(Configuration, this->m_MainWindow != nullptr);
                }
            }
        }

        auto const& Files = this->m_Configuration.GuestFilesystemAccess;
        this->GuestFilesystemAccessEnabled().IsOn(Files.Enabled);
        this->GuestFilesystemAccessMode().SelectedIndex(Files.ReadOnly ? 0 : 1);
        this->GuestFilesystemAccessAlias().Text(winrt::to_hstring(Files.Alias));
        this->GuestFilesystemAccessUsers().Items().Clear();
        for (auto const& Sid : Files.AuthorizedUserSids)
        {
            winrt::Windows::UI::Xaml::Controls::ListViewItem Item;
            Item.Content(winrt::box_value(::GetSettingsString(L"GuestFilesystemAccessUnresolvedUser")));
            Item.Tag(winrt::box_value(winrt::to_hstring(Sid)));
            this->GuestFilesystemAccessUsers().Items().Append(Item);
        }
        this->GuestFilesystemAccessOptions().IsEnabled(Files.Enabled);
        this->GuestFilesystemAccessPreview().Text(winrt::hstring(L"\\\\vm$\\") + this->GuestFilesystemAccessAlias().Text());
        if (!this->m_HostOnly) this->LoadGuestFilesystemAccessUsers();
        this->m_PopulatingControls = false;
        this->RebuildNavigation();
    }

    NanaBox::VirtualMachineConfiguration
        VirtualMachineSettingsPage::ReadConfiguration()
    {
        NanaBox::VirtualMachineConfiguration Result = this->m_Configuration;
        if(this->m_NativeCheckpointPolicy)
        {auto policy=this->m_NativeCheckpointPolicy->Read();Result.HasCheckpointSettings=policy.first;Result.CheckpointSettings=std::move(policy.second);}
        if(this->m_HcsComputeOptions)Result.ComputeOptions=this->m_HcsComputeOptions->Read();
        if(this->m_HcsGuestServices)Result.GuestServices=this->m_HcsGuestServices->Read();

        Result.GuestFilesystemAccess.Enabled = this->GuestFilesystemAccessEnabled().IsOn();
        Result.GuestFilesystemAccess.ReadOnly = this->GuestFilesystemAccessMode().SelectedIndex() != 1;
        Result.GuestFilesystemAccess.Alias = winrt::to_string(this->GuestFilesystemAccessAlias().Text());
        Result.GuestFilesystemAccess.AuthorizedUserSids.clear();
        for (auto const& Value : this->GuestFilesystemAccessUsers().Items())
        {
            auto Item = Value.as<winrt::Windows::UI::Xaml::Controls::ListViewItem>();
            Result.GuestFilesystemAccess.AuthorizedUserSids.push_back(winrt::to_string(winrt::unbox_value<winrt::hstring>(Item.Tag())));
        }
        ::NanaBox::ValidateGuestFilesystemAccess(Result.GuestFilesystemAccess);

        {
            if (!this->m_MainWindow)
            {
                Result.GuestType = static_cast<NanaBox::GuestType>(::ReadSettingIndex(this->GuestTypeComboBox()));
                Result.Name =
                    winrt::to_string(
                        this->NameTextBox().Text());
                Result.ProcessorCount =
                    ::ReadSettingInteger<std::uint32_t>(
                        this->ProcessorCountTextBox());
                Result.ProcessorLimit = ::ReadCpuPercentage(this->ProcessorLimitTextBox());
                Result.ProcessorWeight = ::ReadSettingInteger<std::uint64_t>(this->ProcessorWeightTextBox());
                Result.AllowMemoryOvercommit = winrt::unbox_value<bool>(this->MemoryOvercommitCheckBox().IsChecked());
                Result.EnableDeferredCommit = winrt::unbox_value<bool>(this->DeferredCommitCheckBox().IsChecked());
                Result.StorageIopsMaximum = ::ReadSettingInteger<std::uint64_t>(this->StorageIopsMaximumTextBox());
                Result.StorageBandwidthMaximum = ::ReadSettingInteger<std::uint64_t>(this->StorageBandwidthMaximumTextBox());
                if (Result.ProcessorLimit > 100000)
                    ::InvalidSetting(::GetSettingsString(L"ProcessorLimitTextBox.Header"));
                if (Result.ProcessorWeight > 10000)
                    ::InvalidSetting(::GetSettingsString(L"ProcessorWeightTextBox.Header"));
                if (Result.EnableDeferredCommit && !Result.AllowMemoryOvercommit)
                    ::InvalidSetting(::GetSettingsString(L"DeferredCommitCheckBox.Content"));
                Result.SecureBoot =
                    winrt::unbox_value<bool>(
                        this->SecureBootCheckBox().IsChecked());
                Result.Tpm =
                    winrt::unbox_value<bool>(
                        this->TpmCheckBox().IsChecked());
                Result.ExposeVirtualizationExtensions =
                    winrt::unbox_value<bool>(
                        this->VirtualizationExtensionsCheckBox().IsChecked());
            }
            Result.MemorySize =
                ::ReadSettingInteger<std::uint64_t>(
                    this->MemorySizeTextBox());

            if (!this->m_MainWindow && Result.Name.empty())
            {
                ::InvalidSetting(::GetSettingsString(L"NameLabel.Text"));
            }
            if (!this->m_MainWindow && !Result.ProcessorCount)
            {
                ::InvalidSetting(::GetSettingsString(
                    L"ProcessorCountLabel.Text"));
            }
            if (!Result.MemorySize)
            {
                ::InvalidSetting(::GetSettingsString(
                    L"MemorySizeLabel.Text"));
            }
        }

        {
            if (!this->m_MainWindow)
            {
                Result.ComPorts.UefiConsole =
                    static_cast<NanaBox::UefiConsoleMode>(
                        ::ReadSettingIndex(this->UefiConsoleComboBox()));
            }
            Result.ComPorts.ComPort1 =
                winrt::to_string(
                    this->ComPort1TextBox().Text());
            Result.ComPorts.ComPort2 =
                winrt::to_string(
                    this->ComPort2TextBox().Text());
        }

        {
            if (!this->m_MainWindow)
            {
                Result.Gpu.EnableHostDriverStore = winrt::unbox_value<bool>(
                    this->EnableHostDriverStoreCheckBox().IsChecked());
            }
            Result.Gpu.AssignmentMode = static_cast<NanaBox::GpuAssignmentMode>(
                ::ReadSettingIndex(this->AssignmentModeComboBox()));
        }

        {
            Result.Gpu.SelectedDevices.clear();
            if (Result.Gpu.AssignmentMode == NanaBox::GpuAssignmentMode::List)
            for (GpuDeviceSettings const& Row : this->m_GpuDeviceSettings)
            {
                std::string DeviceInterface =
                    winrt::to_string(Row.DeviceInterface.Text());
                std::uint16_t PartitionId =
                    ::ReadSettingInteger<std::uint16_t>(Row.PartitionId);
                if (DeviceInterface.empty() ||
                    !Result.Gpu.SelectedDevices.emplace(
                        DeviceInterface,
                        PartitionId).second)
                {
                    ::InvalidSetting(::GetSettingsString(
                        L"GpuDeviceDeviceInterfaceLabel"));
                }
            }
        }

        {
            if (Result.Gpu.AssignmentMode == NanaBox::GpuAssignmentMode::List && Result.Gpu.SelectedDevices.empty())
                ::InvalidSetting(::GetSettingsString(L"GpuDeviceDeviceInterfaceLabel"));
            if (!this->m_MainWindow)
            {
                Result.MirroredNetworking = this->MirroredNetworkingCheckBox().IsChecked().Value();
                Result.MirroredAutoReservePorts = this->MirroredAutoReservePortsCheckBox().IsChecked().Value();
                Result.MirroredBindCoordination = this->MirroredBindCoordinationCheckBox().IsChecked().Value();
                Result.MirroredDnsTunneling = this->MirroredDnsTunnelingCheckBox().IsChecked().Value();
                Result.MirroredLoopback = this->MirroredLoopbackCheckBox().IsChecked().Value();
                Result.MirroredHostAddressLoopback = this->MirroredHostAddressLoopbackCheckBox().IsChecked().Value();
                if (Result.MirroredDnsTunneling && !Result.MirroredNetworking)
                    ::InvalidSetting(::GetSettingsString(L"MirroredDnsRequiresMirrored"));
                Result.MirroredFirewallCreatorId = winrt::to_string(this->MirroredFirewallCreatorTextBox().Text());
                if (!Result.MirroredFirewallCreatorId.empty())
                    (void)winrt::guid(Result.MirroredFirewallCreatorId);
                Result.MirroredTcpPorts = ::ReadSettingLines(this->MirroredTcpPortsTextBox());
                Result.MirroredUdpPorts = ::ReadSettingLines(this->MirroredUdpPortsTextBox());
                Result.MirroredIgnoredPorts = ::ReadSettingLines(this->MirroredIgnoredPortsTextBox());
                for (auto const& Ports : {Result.MirroredTcpPorts, Result.MirroredUdpPorts, Result.MirroredIgnoredPorts})
                {
                    std::set<unsigned> Unique;
                    for (auto const& Port : Ports)
                    {
                        unsigned Value = 0;
                        auto End = Port.data() + Port.size();
                        auto Parse = std::from_chars(Port.data(), End, Value);
                        if (Parse.ec != std::errc() || Parse.ptr != End || !Value || Value > 65535 || !Unique.insert(Value).second)
                            ::InvalidSetting(::GetSettingsString(L"MirroredPortsLabel"));
                    }
                }
                for (auto const& Port : Result.MirroredIgnoredPorts)
                    for (auto const& Ports : {Result.MirroredTcpPorts, Result.MirroredUdpPorts})
                        for (auto const& Explicit : Ports)
                            if (std::stoul(Port) == std::stoul(Explicit))
                                ::InvalidSetting(::GetSettingsString(L"MirroredPortsLabel"));
            }
            Result.NetworkAdapters.clear();
            std::set<std::string> EndpointIds;
            for (NetworkAdapterSettings const& Row :
                this->m_NetworkAdapterSettings)
            {
                NanaBox::NetworkAdapterConfiguration Configuration;
                Configuration.Name = winrt::to_string(Row.Name.Text());
                if(Row.HcsOptions)Configuration.HcsOptions=Row.HcsOptions->Read();
                Configuration.EndpointId = Row.EndpointId;
                Configuration.Connected =
                    Row.Connected.IsChecked().Value();
                Configuration.MacAddress = winrt::to_string(Row.MacAddress.Text());
                auto MacMode = winrt::to_string(winrt::unbox_value<winrt::hstring>(Row.MacAddressMode.Tag()));
                if (Row.MacModeExplicit || MacMode != Row.InitialMacAddressMode || Configuration.MacAddress != Row.InitialMacAddress)
                    Configuration.MacAddressMode = MacMode;
                if (MacMode == "Static")
                {
                    try { (void)NanaBox::NormalizeNetworkMacAddress(Configuration.MacAddress); }
                    catch (...) { ::InvalidSetting(::GetSettingsString(L"NetworkMacInvalid")); }
                }
                auto& Port = Configuration.PortSettings;
                Port.AllowMacSpoofing = Row.AllowMacSpoofing.IsChecked().Value();
                Port.AllowDhcpServer = Row.AllowDhcpServer.IsChecked().Value();
                Port.RouterGuard = Row.RouterGuard.IsChecked().Value();
                Port.VlanId = Row.VlanEnabled.IsChecked().Value() ? ::ReadSettingInteger<std::uint32_t>(Row.VlanId) : 0;
                if (Row.VlanEnabled.IsChecked().Value() && (!Port.VlanId || Port.VlanId > 4094))
                    ::InvalidSetting(::GetSettingsString(L"NetworkPortVlanIdLabel"));
                if (Row.BandwidthEnabled.IsChecked().Value())
                {
                    Port.MinimumBandwidth = NanaBox::ParseNetworkBandwidth(Row.MinimumBandwidth.Text().c_str());
                    Port.MaximumBandwidth = NanaBox::ParseNetworkBandwidth(Row.MaximumBandwidth.Text().c_str());
                }
                Port.PortMirroring = winrt::to_string(winrt::unbox_value<winrt::hstring>(Row.PortMirroring.Tag()));
                Port.AllowTeaming = Row.AllowTeaming.IsChecked().Value();
                Port.VmqEnabled = Row.VmqEnabled.IsChecked().Value();
                Port.IpsecOffloadMaximumSecurityAssociation = Row.IpsecEnabled.IsChecked().Value()
                    ? ::ReadSettingInteger<std::uint32_t>(Row.IpsecSaLimit) : 0;
                if (Row.IpsecEnabled.IsChecked().Value() && !Port.IpsecOffloadMaximumSecurityAssociation)
                    ::InvalidSetting(::GetSettingsString(L"NetworkPortIpsecSaLabel"));
                NanaBox::ValidateNetworkPortSettings(Port);
                Port.Configured = true;
                NanaBox::NetworkPortConfiguration Defaults; Defaults.Configured = true;
                Port.Configured = Row.PortConfigured || !NanaBox::SameNetworkPortSettings(Port, Defaults);
                Configuration.NetworkId = winrt::to_string(Row.NetworkId.Text());
                Configuration.FirewallCreatorId = winrt::to_string(Row.FirewallCreatorId.Text());
                if (!Configuration.NetworkId.empty())
                    (void)winrt::guid(Configuration.NetworkId);
                if (!Configuration.FirewallCreatorId.empty())
                {
                    (void)winrt::guid(Configuration.FirewallCreatorId);
                    if (Configuration.NetworkId.empty()) ::InvalidSetting(::GetSettingsString(L"NetworkIdLabel"));
                }
                Configuration.SuggestedSwitchId =
                    winrt::to_string(Row.SuggestedSwitchId.Text());
                Configuration.SuggestedSwitchName =
                    winrt::to_string(Row.SuggestedSwitchName.Text());
                Configuration.SuggestedSwitchSubnet =
                    winrt::to_string(Row.SuggestedSwitchSubnet.Text());
                if (Configuration.EndpointId.empty())
                {
                    GUID EndpointId;
                    winrt::check_hresult(::CoCreateGuid(&EndpointId));
                    Configuration.EndpointId = winrt::to_string(
                        ::FromGuid(EndpointId));
                }
                if (!Configuration.EndpointId.empty())
                {
                    winrt::guid EndpointId(Configuration.EndpointId);
                    std::string Key = winrt::to_string(::FromGuid(EndpointId));
                    Configuration.EndpointId = Key;
                    if (!EndpointIds.insert(Key).second)
                    {
                        ::InvalidSetting(::GetSettingsString(
                            L"NetworkAdapterTitle.Text"));
                    }
                }
                Result.NetworkAdapters.push_back(Configuration);
            }
        }

        {
            Result.ScsiControllers.clear();
            for (auto const& Row : this->m_ScsiControllerSettings)
                Result.ScsiControllers.push_back({Row.Id, winrt::to_string(Row.Name.Text())});
            Result.ScsiDevices.clear();
            for (ScsiDeviceSettings const& Row : this->m_ScsiDeviceSettings)
            {
                NanaBox::ScsiDeviceConfiguration Configuration;
                Configuration.Type = static_cast<NanaBox::ScsiDeviceType>(
                    ::ReadSettingIndex(Row.Type) + 1);
                Configuration.Path = winrt::to_string(Row.Path.Text());
                Configuration.ControllerId = Row.ControllerId;
                Configuration.Location = Row.Slot;
                if (Configuration.Path.empty() &&
                    NanaBox::ScsiDeviceType::VirtualImage != Configuration.Type)
                {
                    if (!this->m_MainWindow)
                    {
                        continue;
                    }
                    ::InvalidSetting(::GetSettingsString(
                        L"ScsiDevicePathLabel"));
                }
                Result.ScsiDevices.push_back(Configuration);
            }
            NanaBox::NormalizeScsiTopology(Result);
        }

        {
            if (!this->m_MainWindow)
            {
                Result.GuestStateFile =
                    winrt::to_string(
                        this->GuestStateFileTextBox().Text());
                Result.RuntimeStateFile =
                    winrt::to_string(
                        this->RuntimeStateFileTextBox().Text());
            }
        }

        {
            Result.Keyboard.RedirectKeyCombinations =
                winrt::unbox_value<bool>(
                    this->RedirectKeyCombinationsCheckBox().IsChecked());
            Result.Keyboard.ClipboardKeyboardLayout = winrt::to_string(this->ClipboardKeyboardLayoutTextBox().Text());
            Result.Keyboard.ClipboardGtkUnicode = Result.GuestType == NanaBox::GuestType::Linux &&
                winrt::unbox_value<bool>(this->ClipboardGtkUnicodeCheckBox().IsChecked());
            Result.Keyboard.ClipboardWindowsUnicode = Result.GuestType == NanaBox::GuestType::Windows &&
                winrt::unbox_value<bool>(this->ClipboardWindowsUnicodeCheckBox().IsChecked());
            Result.Keyboard.FullScreenHotkey =
                ::ReadSettingInteger<std::int32_t>(
                    this->FullScreenHotkeyTextBox());
            Result.Keyboard.CtrlEscHotkey =
                ::ReadSettingInteger<std::int32_t>(
                    this->CtrlEscHotkeyTextBox());
            Result.Keyboard.AltEscHotkey =
                ::ReadSettingInteger<std::int32_t>(
                    this->AltEscHotkeyTextBox());
            Result.Keyboard.AltTabHotkey =
                ::ReadSettingInteger<std::int32_t>(
                    this->AltTabHotkeyTextBox());
            Result.Keyboard.AltShiftTabHotkey =
                ::ReadSettingInteger<std::int32_t>(
                    this->AltShiftTabHotkeyTextBox());
            Result.Keyboard.AltSpaceHotkey =
                ::ReadSettingInteger<std::int32_t>(
                    this->AltSpaceHotkeyTextBox());
            Result.Keyboard.CtrlAltDelHotkey =
                ::ReadSettingInteger<std::int32_t>(
                    this->CtrlAltDelHotkeyTextBox());
            Result.Keyboard.FocusReleaseLeftHotkey =
                ::ReadSettingInteger<std::int32_t>(
                    this->FocusReleaseLeftHotkeyTextBox());
            Result.Keyboard.FocusReleaseRightHotkey =
                ::ReadSettingInteger<std::int32_t>(
                    this->FocusReleaseRightHotkeyTextBox());
        }

        {
            Result.EnhancedSession.RedirectAudio =
                winrt::unbox_value<bool>(
                    this->RedirectAudioCheckBox().IsChecked());
            Result.EnhancedSession.RedirectAudioCapture =
                winrt::unbox_value<bool>(
                    this->RedirectAudioCaptureCheckBox().IsChecked());
            Result.EnhancedSession.RedirectDrives =
                winrt::unbox_value<bool>(
                    this->RedirectDrivesCheckBox().IsChecked());
            Result.EnhancedSession.RedirectPrinters =
                winrt::unbox_value<bool>(
                    this->RedirectPrintersCheckBox().IsChecked());
            Result.EnhancedSession.RedirectPorts =
                winrt::unbox_value<bool>(
                    this->RedirectPortsCheckBox().IsChecked());
            Result.EnhancedSession.RedirectSmartCards =
                winrt::unbox_value<bool>(
                    this->RedirectSmartCardsCheckBox().IsChecked());
            Result.EnhancedSession.RedirectClipboard =
                winrt::unbox_value<bool>(
                    this->RedirectClipboardCheckBox().IsChecked());
            Result.EnhancedSession.RedirectDevices =
                winrt::unbox_value<bool>(
                    this->RedirectDevicesCheckBox().IsChecked());
            Result.EnhancedSession.RedirectPOSDevices =
                winrt::unbox_value<bool>(
                    this->RedirectPOSDevicesCheckBox().IsChecked());
            Result.EnhancedSession.RedirectDynamicDrives =
                winrt::unbox_value<bool>(
                    this->RedirectDynamicDrivesCheckBox().IsChecked());
            Result.EnhancedSession.RedirectDynamicDevices =
                winrt::unbox_value<bool>(
                    this->RedirectDynamicDevicesCheckBox().IsChecked());
        }

        {
            Result.EnhancedSession.Drives =
                ::ReadRedirectionSelection(this->DrivePanel());
            Result.EnhancedSession.Devices =
                ::ReadRedirectionSelection(this->DevicePanel());
        }

        {
            if (!this->m_MainWindow)
            {
                Result.ChipsetInformation.BaseBoardSerialNumber =
                    winrt::to_string(
                        this->BaseBoardSerialNumberTextBox().Text());
                Result.ChipsetInformation.ChassisSerialNumber =
                    winrt::to_string(
                        this->ChassisSerialNumberTextBox().Text());
                Result.ChipsetInformation.ChassisAssetTag =
                    winrt::to_string(
                        this->ChassisAssetTagTextBox().Text());
                Result.ChipsetInformation.Manufacturer =
                    winrt::to_string(
                        this->ManufacturerTextBox().Text());
                Result.ChipsetInformation.ProductName =
                    winrt::to_string(
                        this->ProductNameTextBox().Text());
                Result.ChipsetInformation.Version =
                    winrt::to_string(
                        this->ChipsetVersionTextBox().Text());
                Result.ChipsetInformation.SerialNumber =
                    winrt::to_string(
                        this->SerialNumberTextBox().Text());
                Result.ChipsetInformation.UUID =
                    winrt::to_string(
                        this->UUIDTextBox().Text());
                Result.ChipsetInformation.SKUNumber =
                    winrt::to_string(
                        this->SKUNumberTextBox().Text());
                Result.ChipsetInformation.Family =
                    winrt::to_string(
                        this->FamilyTextBox().Text());
            }
        }

        {
            if (!this->m_MainWindow)
            {
                Result.VideoMonitor.HorizontalResolution =
                    ::ReadSettingInteger<std::uint16_t>(
                        this->HorizontalResolutionTextBox());
                Result.VideoMonitor.VerticalResolution =
                    ::ReadSettingInteger<std::uint16_t>(
                        this->VerticalResolutionTextBox());
            }
            Result.VideoMonitor.DisableBasicSessionDpiScaling =
                winrt::unbox_value<bool>(
                    this->DisableDpiScalingCheckBox().IsChecked());
            Result.VideoMonitor.EnableDpiScalingValueOverride = this->DpiOverrideCheckBox().IsChecked().Value();
            Result.VideoMonitor.OverriddenDpiScalingValue = ::ReadSettingInteger<std::uint32_t>(this->DpiScaleTextBox());
            if (Result.VideoMonitor.OverriddenDpiScalingValue < 100 || Result.VideoMonitor.OverriddenDpiScalingValue > 500)
                ::InvalidSetting(::GetSettingsString(L"DpiScale.Header"));
            Result.VideoMonitor.EnableContentResizing = this->ContentResizingCheckBox().IsChecked().Value();
            Result.VideoMonitor.ShowFullScreenModeConnectionBar = this->ConnectionBarCheckBox().IsChecked().Value();
        }

        {
            if (!this->m_MainWindow)
            {
                Result.Policies.clear();
                for (auto const& [Name, Choice] : this->m_CompatibilityPolicyChoices)
                    if (Choice.IsChecked().Value()) Result.Policies.push_back(Name);
                auto HasPolicy = [&](char const* Name) { return std::find(Result.Policies.begin(), Result.Policies.end(), Name) != Result.Policies.end(); };
                if (HasPolicy("ForceLegacyHcl") && HasPolicy("ForceCurrentHcl"))
                    ::InvalidSetting(::GetSettingsString(L"CompatibilityHclConflict"));
                Result.HcsSchemaMinor = ::ReadSettingInteger<std::uint32_t>(this->HcsSchemaMinorTextBox());
                if (!Result.HcsSchemaMinor || Result.HcsSchemaMinor > 65535)
                    ::InvalidSetting(::GetSettingsString(L"HcsSchemaMinor.Header"));
                auto Additional = this->m_SystemEditor->Read();
                Result.AdditionalHcsSettings = Additional.empty() ? std::string() : Additional.dump();
            }
        }

        {
            if (!this->m_MainWindow || Result.GuestType == NanaBox::GuestType::Linux)
            {
                Result.Plan9Shares.clear();
                for (Plan9ShareSettings const& Row :
                    this->m_Plan9ShareSettings)
                {
                    NanaBox::Plan9ShareConfiguration Configuration;
                    Configuration.ReadOnly =
                        Row.ReadOnly.IsChecked().Value();
                    Configuration.AutoMount = Row.AutoMount.IsChecked().Value();
                    Configuration.LinuxMetadata = Row.LinuxMetadata.IsChecked().Value();
                    Configuration.CaseSensitive = Row.CaseSensitive.IsChecked().Value();
                    Configuration.UseShareRootIdentity = Row.UseShareRootIdentity.IsChecked().Value();
                    Configuration.AllowOptions = Row.AllowOptions.IsChecked().Value();
                    Configuration.AllowSubPaths = Row.AllowSubPaths.IsChecked().Value();
                    Configuration.UnlimitedConnections = Row.UnlimitedConnections.IsChecked().Value();
                    Configuration.AllowedFiles = ::ReadSettingLines(Row.AllowedFiles);
                    Configuration.Port =
                        ::ReadSettingInteger<std::uint32_t>(Row.Port);
                    Configuration.Path =
                        winrt::to_string(Row.Path.Text());
                    Configuration.Name =
                        winrt::to_string(Row.Name.Text());
                    if (Configuration.Path.empty() ||
                        Configuration.Name.empty())
                    {
                        ::InvalidSetting(::GetSettingsString(
                            L"Plan9ShareTitle.Text"));
                    }
                    if (Result.Gpu.EnableHostDriverStore &&
                        ("HostDriverStore" == Configuration.Name ||
                         "NanaBox.HostDrivers" == Configuration.Name ||
                         "NanaBox.HostLxssLib" == Configuration.Name))
                    {
                        ::InvalidSetting(::GetSettingsString(
                            L"Plan9ShareNameLabel"));
                    }
                    Result.Plan9Shares.push_back(Configuration);
                }
            }
        }

        {
            if (!this->m_MainWindow || Result.GuestType == NanaBox::GuestType::Windows)
            {
                Result.VirtualSmbShares.clear();
                for (VirtualSmbShareSettings const& Row :
                    this->m_VirtualSmbShareSettings)
                {
                    NanaBox::VirtualSmbShareConfiguration Configuration;
                    Configuration.ReadOnly =
                        Row.ReadOnly.IsChecked().Value();
                    Configuration.AutoMount = Row.AutoMount.IsChecked().Value();
                    Configuration.NoDirectmap = Row.NoDirectmap.IsChecked().Value();
                    for (auto const& [Key, Control] : Row.Options)
                    {
                        auto Index = Control.SelectedIndex();
                        if (Index == 1 || Index == 2) Configuration.Options.emplace(Key, Index == 1);
                    }
                    Configuration.Path =
                        winrt::to_string(Row.Path.Text());
                    Configuration.Name =
                        winrt::to_string(Row.Name.Text());
                    if (Configuration.Path.empty() ||
                        Configuration.Name.empty())
                    {
                        ::InvalidSetting(::GetSettingsString(
                            L"VirtualSmbShareTitle.Text"));
                    }
                    if (Result.Gpu.EnableHostDriverStore &&
                        ("NanaBox.HostDrivers" == Configuration.Name ||
                         "NanaBox.HostLxssLib" == Configuration.Name))
                    {
                        ::InvalidSetting(::GetSettingsString(
                            L"VirtualSmbShareNameLabel"));
                    }
                    Result.VirtualSmbShares.push_back(Configuration);
                }
            }
        }

        return NanaBox::DeserializeConfiguration(
            NanaBox::SerializeConfiguration(Result));
    }

    void VirtualMachineSettingsPage::ReloadButtonClick(
        winrt::IInspectable const& Sender,
        winrt::RoutedEventArgs const& Arguments)
    {
        UNREFERENCED_PARAMETER(Sender);
        UNREFERENCED_PARAMETER(Arguments);

        try
        {
            this->ReloadConfiguration();
        }
        catch (...)
        {
            this->ShowConfigurationError();
        }
    }

    void VirtualMachineSettingsPage::OpenButtonClick(
        winrt::IInspectable const& Sender,
        winrt::RoutedEventArgs const& Arguments)
    {
        UNREFERENCED_PARAMETER(Sender);
        UNREFERENCED_PARAMETER(Arguments);
        try
        {
            auto Path = this->m_ConfigurationFilePath;
            if (Path.empty()) return;
            if (this->m_HostOperations->ExternalAction)
            {
                this->SetOperationResult(L"ConfigurationStatusTextBox", this->m_HostOperations->ExternalAction(L"OpenConfiguration", Path));
                return;
            }
            Path = ::GetAbsolutePath(Path);
            DWORD Attributes = ::GetFileAttributesW(Path.c_str());
            if (Attributes == INVALID_FILE_ATTRIBUTES) winrt::throw_last_error();
            if (Attributes & FILE_ATTRIBUTE_DIRECTORY) throw winrt::hresult_invalid_argument();
            wchar_t SystemDirectory[MAX_PATH] = {};
            UINT Length = ::GetSystemDirectoryW(SystemDirectory, MAX_PATH);
            if (Length == 0) winrt::throw_last_error();
            if (Length >= MAX_PATH) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER));
            std::wstring Editor = std::wstring(SystemDirectory, Length) + L"\\notepad.exe";
            std::wstring Parameters = ::QuoteCommandLineArgument(Path);
            SHELLEXECUTEINFOW Info = {};
            Info.cbSize = sizeof(Info);
            Info.hwnd = this->m_WindowHandle;
            Info.fMask = SEE_MASK_FLAG_NO_UI;
            Info.lpVerb = L"open";
            Info.lpFile = Editor.c_str();
            Info.lpParameters = Parameters.c_str();
            Info.nShow = SW_SHOWNORMAL;
            winrt::check_bool(::ShellExecuteExW(&Info));
            this->ConfigurationStatusTextBox().Text(::GetSettingsString(L"ConfigurationEditorOpened"));
        }
        catch (...) { ::ShowSettingsError(this->m_WindowHandle); }
    }

    void VirtualMachineSettingsPage::ReferenceButtonClick(
        winrt::IInspectable const& Sender,
        winrt::RoutedEventArgs const& Arguments)
    {
        UNREFERENCED_PARAMETER(Sender);
        UNREFERENCED_PARAMETER(Arguments);

        try
        {
            if (this->m_HostOperations->ExternalAction)
                this->SetOperationResult(L"ConfigurationStatusTextBox", this->m_HostOperations->ExternalAction(L"Reference", L""));
            else
                ::LaunchDocumentation();
        }
        catch (...) { ::ShowSettingsError(this->m_WindowHandle); }
    }

    void VirtualMachineSettingsPage::ValidateConfigurationButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        if (this->m_ApplyPending) return;
        try
        {
            auto Configuration = this->ReadConfiguration();
            auto Text = NanaBox::SerializeConfiguration(Configuration);
            (void)NanaBox::DeserializeConfiguration(Text);
            this->ConfigurationStatusTextBox().Text(::GetSettingsString(L"ConfigurationValid"));
        }
        catch (...) { this->ShowConfigurationError(); }
    }

    void VirtualMachineSettingsPage::ApplyButtonClick(
        winrt::IInspectable const& Sender,
        winrt::RoutedEventArgs const& Arguments)
    {
        UNREFERENCED_PARAMETER(Sender);
        UNREFERENCED_PARAMETER(Arguments);

        if (this->m_ApplyPending) return;
        try
        {
            auto Configuration = this->ReadConfiguration();
            {
                std::wstring FilePath = this->m_ConfigurationFilePath;
                if (FilePath.empty())
                {
                    winrt::hstring FileTypeName =
                        ::GetSettingsString(L"ConfigurationFileTypeName");
                    COMDLG_FILTERSPEC FileType = {};
                    FileType.pszName = FileTypeName.c_str();
                    FileType.pszSpec = L"*.7b";
                    LPWSTR RawFilePath = nullptr;
                    HRESULT Result = ::ShowFileDialog(
                        this->m_WindowHandle,
                        TRUE,
                        1,
                        &FileType,
                        nullptr,
                        L"7b",
                        winrt::to_hstring(Configuration.Name + ".7b").c_str(),
                        &RawFilePath);
                    if (HRESULT_FROM_WIN32(ERROR_CANCELLED) == Result)
                    {
                        return;
                    }
                    winrt::check_hresult(Result);
                    auto FreeFilePath = Mile::ScopeExitTaskHandler(
                        [RawFilePath]()
                    {
                        ::CoTaskMemFree(RawFilePath);
                    });
                    FilePath = RawFilePath;
                    if (FilePath.empty())
                    {
                        return;
                    }
                    for (auto& Device : Configuration.ScsiDevices)
                    {
                        if (Device.Type ==
                            NanaBox::ScsiDeviceType::VirtualDisk ||
                            Device.Type ==
                            NanaBox::ScsiDeviceType::VirtualImage)
                        {
                            Device.Path = winrt::to_string(
                                ::GetRelativeFilePath(
                                    FilePath,
                                    winrt::to_hstring(Device.Path).c_str()));
                        }
                    }
                }

                if(this->m_ConfigurationFilePath.empty()&&Configuration.HcsIdentity.Scoped())
                {
                    // Publishing a new configuration creates a new VM identity;
                    // a scope picked in the editor is not a reusable kernel ID.
                    Configuration.HcsIdentity.RegenerateForClone();
                }
                std::string Content =
                    NanaBox::SerializeConfiguration(Configuration);
                std::unique_ptr<::NanaBox::HcsStoppedOwnership> oldIdentityOwner,newIdentityOwner;
                if(!this->m_LoadedConfigurationContent.empty())
                {
                    auto previous=::NanaBox::DeserializeConfiguration(this->m_LoadedConfigurationContent);
                    if(!::NanaBox::SameHcsNamespaceIdentity(previous.HcsIdentity,Configuration.HcsIdentity)||
                        previous.HcsIdentity.KernelName(previous.Name)!=Configuration.HcsIdentity.KernelName(Configuration.Name))
                    {
                        oldIdentityOwner=std::make_unique<::NanaBox::HcsStoppedOwnership>(previous);
                        newIdentityOwner=std::make_unique<::NanaBox::HcsStoppedOwnership>(Configuration);
                        if(!previous.SaveStateFile.empty()||!Configuration.SaveStateFile.empty())
                            throw winrt::hresult_illegal_method_call(L"Saved execution state must be resumed and normally shut down before changing HCS identity.");
                        auto catalog=::NanaBox::NativeCheckpointCoordinator(FilePath).List();
                        if(!catalog.at("PendingOperation").is_null()||!catalog.at("Checkpoints").empty())
                            throw winrt::hresult_illegal_method_call(L"The checkpoint tree still belongs to the previous HCS identity.");
                    }
                }
                if(Configuration.HcsIdentity.Scoped())::NanaBox::HcsNamespaceApi::Instance().RequireScopedSupport();
                ::WriteAllTextToUtf8TextFile(FilePath, Content,
                    this->m_ConfigurationFilePath.empty() ? nullptr : &this->m_LoadedConfigurationContent);
                this->m_LoadedConfigurationContent = "\xEF\xBB\xBF" + Content;
                this->m_ConfigurationFilePath = FilePath;
                ::NanaBox::WorkspaceHistory::TryRemember(FilePath);
            }
            this->m_Configuration = Configuration;
            this->PopulateControls();
            this->ConfigurationStatusTextBox().Text(::GetSettingsString(L"ConfigurationSaved"));
            if (this->m_MainWindow)
            {
                this->m_ApplyPending = true;
                this->ApplyButton().IsEnabled(false);
                this->ReloadButton().IsEnabled(false);
                this->ValidateConfigurationButton().IsEnabled(false);
                this->ConfigurationStatusTextBox().Text(::GetSettingsString(L"DiskOperationRunning"));
                auto Dispatcher = this->Dispatcher();
                auto Weak = this->get_weak();
                auto Generation = ++this->m_ApplyGeneration;
                this->m_MainWindow->ReloadVirtualMachineSettings([Dispatcher, Weak, Generation](winrt::hstring Error)
                {
                    Dispatcher.RunAsync(winrt::CoreDispatcherPriority::Normal, [Weak, Generation, Error]()
                    {
                        auto Instance = Weak.get();
                        if (!Instance || Instance->m_ApplyGeneration != Generation) return;
                        Instance->m_ApplyPending = false;
                        Instance->ApplyButton().IsEnabled(true);
                        Instance->ReloadButton().IsEnabled(true);
                        Instance->ValidateConfigurationButton().IsEnabled(true);
                        try
                        {
                            Instance->ReloadConfiguration();
                            Instance->ConfigurationStatusTextBox().Text(Error.empty() ? ::GetSettingsString(L"ConfigurationSaved") : Error);
                        }
                        catch (...) { Instance->ShowConfigurationError(); }
                    });
                });
            }
        }
        catch (...)
        {
            this->m_ApplyPending = false;
            this->ApplyButton().IsEnabled(true);
            this->ReloadButton().IsEnabled(!this->m_ConfigurationFilePath.empty());
            this->ValidateConfigurationButton().IsEnabled(true);
            this->ShowConfigurationError();
        }
    }

    void VirtualMachineSettingsPage::RefreshDrives()
    {
        try
        {
            auto Selected = ::ReadRedirectionSelection(this->DrivePanel());
            if (!this->m_EnumerationClient)
            {
                this->m_EnumerationClient =
                    winrt::make_self<NanaBox::RdpClient>();
            }
            this->m_EnumerationClient->RescanDrives(false);
            std::map<std::string, winrt::hstring> Available;
            ULONG Count = this->m_EnumerationClient->DriveCount();
            for (ULONG Index = 0; Index < Count; ++Index)
            {
                auto Drive =
                    this->m_EnumerationClient->DriveByIndex(Index);
                ULONG LetterIndex = Drive.DriveLetterIndex();
                const std::string Letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
                if (LetterIndex < Letters.size())
                {
                    std::string Key = Letters.substr(LetterIndex, 1);
                    Available[Key] = winrt::to_hstring(Key + ":");
                }
            }
            ::PopulateRedirectionChoices(
                this->DrivePanel(), Available, Selected);
            this->DriveRefreshError().Text(L"");
            this->DriveRefreshError().Visibility(winrt::Visibility::Collapsed);
        }
        catch (...)
        {
            this->DriveRefreshError().Text(
                ::GetSettingsString(L"EnumerationFailed"));
            this->DriveRefreshError().Visibility(winrt::Visibility::Visible);
        }
    }

    void VirtualMachineSettingsPage::RefreshDriveButtonClick(
        winrt::IInspectable const& Sender,
        winrt::RoutedEventArgs const& Arguments)
    {
        UNREFERENCED_PARAMETER(Sender);
        UNREFERENCED_PARAMETER(Arguments);

        try
        {
            this->RefreshDrives();
        }
        catch (...)
        {
            ::ShowSettingsError(this->m_WindowHandle);
        }
    }

    void VirtualMachineSettingsPage::RefreshDevices()
    {
        try
        {
            auto Selected = ::ReadRedirectionSelection(this->DevicePanel());
            if (!this->m_EnumerationClient)
            {
                this->m_EnumerationClient =
                    winrt::make_self<NanaBox::RdpClient>();
            }
            this->m_EnumerationClient->RescanDevices(false);
            std::map<std::string, winrt::hstring> Available;
            ULONG Count = this->m_EnumerationClient->DeviceCount();
            for (ULONG Index = 0; Index < Count; ++Index)
            {
                auto Device =
                    this->m_EnumerationClient->DeviceByIndex(Index);
                std::string Key = winrt::to_string(
                    Device.DeviceInstanceId());
                winrt::hstring Label = winrt::to_hstring(Key);
                try
                {
                    winrt::hstring FriendlyName = Device.FriendlyName();
                    if (!FriendlyName.empty())
                    {
                        Label = FriendlyName;
                    }
                }
                catch (...)
                {
                }
                Available[Key] = Label;
            }
            ::PopulateRedirectionChoices(
                this->DevicePanel(), Available, Selected);
            this->DeviceRefreshError().Text(L"");
            this->DeviceRefreshError().Visibility(winrt::Visibility::Collapsed);
        }
        catch (...)
        {
            this->DeviceRefreshError().Text(
                ::GetSettingsString(L"EnumerationFailed"));
            this->DeviceRefreshError().Visibility(winrt::Visibility::Visible);
        }
    }

    void VirtualMachineSettingsPage::RefreshDeviceButtonClick(
        winrt::IInspectable const& Sender,
        winrt::RoutedEventArgs const& Arguments)
    {
        UNREFERENCED_PARAMETER(Sender);
        UNREFERENCED_PARAMETER(Arguments);

        try
        {
            this->RefreshDevices();
        }
        catch (...)
        {
            ::ShowSettingsError(this->m_WindowHandle);
        }
    }

    void VirtualMachineSettingsPage::AddGpuDevice(
        std::string const& DeviceInterface,
        _In_ std::uint16_t PartitionId)
    {
        GpuDeviceSettings Row;
        Row.Container = winrt::StackPanel();
        Row.Container.Spacing(4);
        Row.Container.Margin(winrt::ThicknessHelper::FromLengths(
            8, 0, 0, 8));
        winrt::StackPanel Advanced;
        Advanced.Spacing(8);
        Row.DeviceInterface = ::AddSettingTextBox(
            Advanced,
            L"GpuDeviceDeviceInterfaceLabel",
            L"GpuDeviceDeviceInterfaceHelp",
            winrt::to_hstring(DeviceInterface),
            false);
        auto Picker = ::MakeHostPicker(Row.Container, Row.DeviceInterface, L"HostGpuLabel", L"HostGpuHelp");
        try
        {
            for (auto const& Gpu : NanaBox::EnumeratePartitionableGpus())
                ::AddPickerItem(Picker, Gpu.Name, Gpu.DeviceInterface);
            if (!Picker.Items().Size()) Picker.PlaceholderText(::GetSettingsString(L"NoHostGpus"));
        }
        catch (...)
        {
            Picker.PlaceholderText(Mile::WinRT::ToHResultError().message());
        }
        Row.PartitionId = ::AddSettingTextBox(
            Advanced,
            L"GpuDevicePartitionIdLabel",
            L"GpuDevicePartitionIdHelp",
            winrt::to_hstring(PartitionId),
            false);
        Row.PartitionId.HorizontalAlignment(winrt::HorizontalAlignment::Left);
        Row.PartitionId.Width(160);

        winrt::CheckBox Expert;
        Expert.Content(winrt::box_value(::GetSettingsString(L"GpuExpert")));
        winrt::AutomationProperties::SetAutomationId(Expert, L"GpuAdapterExpertCheckBox");
        Row.Container.Children().Append(Expert);
        Row.Container.Children().Append(Advanced);
        ::BindVisibility(Expert, Advanced);

        winrt::Windows::UI::Xaml::Controls::Button RemoveButton;
        winrt::AutomationProperties::SetAutomationId(RemoveButton, L"GpuRemove");
        RemoveButton.Content(winrt::box_value(
            ::GetSettingsString(L"Remove")));
        RemoveButton.Visibility(winrt::Visibility::Visible);
        RemoveButton.Click([
            Weak = this->get_weak(),
            WeakContainer = winrt::make_weak(Row.Container)](
                winrt::IInspectable const& Sender,
                winrt::RoutedEventArgs const& Arguments)
        {
            UNREFERENCED_PARAMETER(Sender);
            UNREFERENCED_PARAMETER(Arguments);

            auto Instance = Weak.get();
            if (!Instance)
            {
                return;
            }
            try
            {
                auto Container = WeakContainer.get();
                if (!Container)
                {
                    return;
                }
                std::uint32_t Index = 0;
                if (!Instance->GpuDevicePanel().Children().IndexOf(
                    Container, Index))
                {
                    return;
                }
                Instance->GpuDevicePanel().Children().RemoveAt(Index);
                auto& Settings = Instance->m_GpuDeviceSettings;
                Settings.erase(Settings.begin() + Index);
                Instance->m_SelectedNavigation = L"TabGpu";
                Instance->RebuildNavigation();
            }
            catch (...)
            {
                ::ShowSettingsError(Instance->m_WindowHandle);
            }
        });
        Row.Container.Children().Append(RemoveButton);
        this->m_GpuDeviceSettings.push_back(Row);
        try
        {
            this->GpuDevicePanel().Children().Append(Row.Container);
        }
        catch (...)
        {
            this->m_GpuDeviceSettings.pop_back();
            throw;
        }
        Row.DeviceInterface.LostFocus([Weak = this->get_weak()](auto const&, auto const&)
        {
            if (auto Page = Weak.get()) Page->RefreshNavigationLabels();
        });
        if (!this->m_PopulatingControls)
            this->m_SelectedNavigation = L"DeviceGpu" + std::to_wstring(this->m_GpuDeviceSettings.size() - 1);
        this->RebuildNavigation();
    }


    void VirtualMachineSettingsPage::GuestTypeSelectionChanged(winrt::IInspectable const&,
        winrt::Windows::UI::Xaml::Controls::SelectionChangedEventArgs const&)
    {
        if (!this->GuestTypeComboBox() || !this->GuestManualMountPanel() ||
            !this->GuestLinuxShareNote() || !this->GuestWindowsShareNote() || !this->GuestVsmbMountPanel()) return;
        auto Type = static_cast<NanaBox::GuestType>(this->GuestTypeComboBox().SelectedIndex());
        bool WindowsGuest = Type == NanaBox::GuestType::Windows;
        if (this->ClipboardGtkUnicodeCheckBox())
            this->ClipboardGtkUnicodeCheckBox().IsEnabled(Type == NanaBox::GuestType::Linux);
        if (this->ClipboardWindowsUnicodeCheckBox())
            this->ClipboardWindowsUnicodeCheckBox().IsEnabled(WindowsGuest);
        this->GuestManualMountPanel().Visibility(winrt::Visibility::Visible);
        this->GuestVsmbMountPanel().Visibility(WindowsGuest ? winrt::Visibility::Visible : winrt::Visibility::Collapsed);
        this->GuestLinuxShareNote().Visibility(WindowsGuest ? winrt::Visibility::Collapsed : winrt::Visibility::Visible);
        this->GuestWindowsShareNote().Visibility(WindowsGuest ? winrt::Visibility::Visible : winrt::Visibility::Collapsed);
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::GuestToolsButtonClick(winrt::IInspectable const& Sender, winrt::RoutedEventArgs const&)
    {
        auto Lifetime = this->get_strong();
        try
        {
            auto Resource = winrt::to_string(winrt::unbox_value<winrt::hstring>(
                Sender.as<winrt::Windows::UI::Xaml::Controls::Button>().Tag()));
            if (Resource == "Cancel")
            {
                if (this->m_GuestCancellation) this->m_GuestCancellation->store(true);
                this->GuestCancelControl().IsEnabled(false);
                co_return;
            }
            if (this->m_GuestToolsRunning) co_return;
            if (Resource == "Plan9Shares" && static_cast<NanaBox::GuestType>(this->GuestTypeComboBox().SelectedIndex()) ==
                NanaBox::GuestType::Windows) Resource = "VirtualSmbShares";

            if (Resource == "BrowseUpload" || Resource == "BrowseDownload")
            {
                COMDLG_FILTERSPEC Types[] = {{L"All files (*.*)", L"*.*"}};
                LPWSTR Raw = nullptr;
                auto DefaultName = this->GuestFileNameTextBox().Text();
                HRESULT Hr = ::ShowFileDialog(this->m_WindowHandle, Resource == "BrowseDownload",
                    ARRAYSIZE(Types), Types, nullptr, nullptr,
                    Resource == "BrowseDownload" ? DefaultName.c_str() : nullptr, &Raw);
                auto Free = Mile::ScopeExitTaskHandler([&]() { ::CoTaskMemFree(Raw); });
                if (Hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) co_return;
                winrt::check_hresult(Hr);
                if (Raw)
                {
                    std::wstring Path(Raw);
                    this->GuestFilePathTextBox().Text(winrt::hstring(Path));
                    if (Resource == "BrowseUpload" && this->GuestFileNameTextBox().Text().empty())
                        this->GuestFileNameTextBox().Text(winrt::hstring(Path.substr(Path.find_last_of(L"\\/") + 1)));
                }
                co_return;
            }

            bool Transfer = Resource == "FileUpload" || Resource == "FileDownload";
            std::wstring Path;
            std::string Name;
            bool Overwrite = false;
            if (Transfer)
            {
                Path = this->GuestFilePathTextBox().Text().c_str();
                Name = winrt::to_string(this->GuestFileNameTextBox().Text());
                Overwrite = this->GuestFileOverwriteCheckBox().IsChecked().Value();
                if (Path.empty() || Name.empty())
                    throw winrt::hresult_invalid_argument(::GetSettingsString(L"GuestFileRequired"));
            }
            if (Resource == "Plan9Mount" || Resource == "Plan9Unmount" ||
                Resource == "VirtualSmbMount" || Resource == "VirtualSmbUnmount")
            {
                Name = winrt::to_string(this->GuestPlan9NameTextBox().Text());
                if (Name.empty()) throw winrt::hresult_invalid_argument(::GetSettingsString(
                    Resource == "VirtualSmbMount" || Resource == "VirtualSmbUnmount" ?
                    L"VirtualSmbShareNameLabel" : L"Plan9ShareNameLabel"));
                if (Resource == "Plan9Mount") Path = this->GuestPlan9PathTextBox().Text().c_str();
            }
            if ((Resource == "TimeSync" || (Transfer && Overwrite)) &&
                (co_await ::ShowModernMessageBoxAsync(this->m_WindowHandle,
                    ::GetSettingsString(Resource == "TimeSync" ? L"GuestClockConfirm" : L"GuestOverwriteConfirm").c_str(),
                    L"NanaBox", MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2)) != IDYES) co_return;

            auto Cancellation = std::make_shared<std::atomic<bool>>(false);
            std::function<std::string(std::string const&)> Query;
            if ((Resource == "Heartbeat" || Resource == "GuestInformation" || Resource == "Diagnostics" || Resource == "GuestLifecycle") && this->m_GuestQuery)
                Query = this->m_GuestQuery;
            else if (this->m_HostOperations->GuestAction)
                Query = [Operations = this->m_HostOperations, Path, Name, Overwrite, Cancellation](std::string const& Action)
                {
                    return Operations->GuestAction(Action, Path, Name, Overwrite, Cancellation);
                };
            else
            {
                if (!this->m_MainWindow) throw winrt::hresult_error(E_FAIL, ::GetSettingsString(L"GuestToolsUnavailable"));
                auto Id = this->m_MainWindow->GuestRuntimeId();
                Query = [Id, Path, Name, Overwrite, Cancellation](std::string const& Action)
                {
                    return ::NanaBox::RunGuestToolsAction(Id, Action, Path, Name, Overwrite, Cancellation);
                };
            }
            this->m_GuestCancellation = std::move(Cancellation);
            this->RunGuestToolsQuery(std::move(Resource), std::move(Query));
        }
        catch (...)
        {
            auto Error = Mile::WinRT::ToHResultError();
            this->SetOperationResult(L"GuestToolsResult", winrt::to_hstring(nlohmann::json{
                {"Success", false}, {"Error", winrt::to_string(Error.message())}}.dump(2)));
        }
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::GuestFilesystemHostActionClick(winrt::IInspectable const& Sender,winrt::RoutedEventArgs const&)
    {
        if(this->m_GuestFilesystemHostRunning)co_return;
        auto Lifetime=this->get_strong();winrt::apartment_context Foreground;
        auto action=winrt::unbox_value<winrt::hstring>(Sender.as<winrt::Windows::UI::Xaml::FrameworkElement>().Tag());
        auto path=this->m_ConfigurationFilePath;auto operations=this->m_HostOperations;
        auto selection=this->m_GuestFilesystemApproval;
        this->m_GuestFilesystemHostRunning=true;
        this->GuestFilesystemHostControls().IsEnabled(false);
        winrt::hstring message;bool failed=false,profilesPrepared=false;
        try
        {
            using Json=nlohmann::json;
            (void)::NanaBox::GuestFilesystemConfigurationPath(path);
            Json request;
            if(action==L"Refresh")request={{"Action","List"}};
            else
            {
                if(action!=L"Approve"&&action!=L"Revoke")throw winrt::hresult_invalid_argument();
                bool revoke=action==L"Revoke";
                ::NanaBox::GuestFilesystemAccessConfiguration access;
                if(!revoke)
                {
                    access.Enabled=this->GuestFilesystemAccessEnabled().IsOn();
                    access.ReadOnly=this->GuestFilesystemAccessMode().SelectedIndex()!=1;
                    access.Alias=winrt::to_string(this->GuestFilesystemAccessAlias().Text());
                    for(auto const& value:this->GuestFilesystemAccessUsers().Items())
                        access.AuthorizedUserSids.push_back(winrt::to_string(winrt::unbox_value<winrt::hstring>(
                            value.as<winrt::Windows::UI::Xaml::Controls::ListViewItem>().Tag())));
                }
                request=::NanaBox::MakeGuestFilesystemApprovalRequest(selection,path,revoke,access);
                auto confirmation=std::wstring(::GetSettingsString(revoke?L"GuestFilesystemHostRevokeConfirm":L"GuestFilesystemHostApproveConfirm").c_str());
                confirmation+=L"\n\n"+std::wstring(winrt::to_hstring(selection.Name).c_str());
                if(!revoke)
                {
                    confirmation+=L"\n\\\\vm$\\"+std::wstring(winrt::to_hstring(access.Alias).c_str());
                    confirmation+=L"\n"+std::wstring(::GetSettingsString(access.ReadOnly?L"GuestFilesystemAccessReadOnly":L"GuestFilesystemAccessReadWrite").c_str());
                    for(auto const& value:this->GuestFilesystemAccessUsers().Items())
                        confirmation+=L"\n"+std::wstring(winrt::unbox_value<winrt::hstring>(
                            value.as<winrt::Windows::UI::Xaml::Controls::ListViewItem>().Content()).c_str());
                }
                auto answer=co_await ::ShowModernMessageBoxAsync(this->m_WindowHandle,confirmation.c_str(),L"NanaBox",MB_ICONWARNING|MB_YESNO|MB_DEFBUTTON2);
                if(answer!=IDYES)
                {
                    this->m_GuestFilesystemHostRunning=false;this->GuestFilesystemHostControls().IsEnabled(true);co_return;
                }
                if(!::NanaBox::SameGuestFilesystemConfiguration(path,this->m_ConfigurationFilePath))
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            }
            co_await winrt::resume_background();
            auto result=operations->RuntimeServiceAction?Json::parse(operations->RuntimeServiceAction(request.dump())):
                ::NanaBox::ExecuteRuntimeServiceAction(request);
            if(!result.value("Success",false))throw std::runtime_error("Host authorization was not applied");
            if(action==L"Refresh")selection=::NanaBox::SelectGuestFilesystemApproval(result,path);
            else
            {
                if(result.at("Id").get<std::string>()!=selection.Id)throw std::runtime_error("Unexpected managed virtual machine response");
                auto revision=::NanaBox::GuestFilesystemApprovalRevision(result.at("GuestFilesystemApproval").at("Revision"));
                if(selection.Revision==UINT64_MAX||revision!=selection.Revision+1)
                    throw std::runtime_error("Unexpected host authorization revision");
                selection.Revision=revision;
                // Synthetic settings backends never fall through to native
                // machine installation or desktop activation.
                if(operations->GuestFilesystemProvision||!operations->RuntimeServiceAction)
                {
                    try
                    {
                        auto setup=operations->GuestFilesystemProvision?Json::parse(operations->GuestFilesystemProvision(selection.Id,revision)):
                            ::NanaBox::ReconcileGuestFilesystemProfiles(selection.Id,revision);
                        if(!setup.value("Success",false)||setup.at("Id")!=selection.Id||setup.at("ApprovalRevision")!=revision)
                            throw std::runtime_error("Desktop filesystem setup returned an unexpected result");
                        profilesPrepared=true;
                        if(action==L"Approve"&&(operations->GuestFilesystemSessionAction||!operations->RuntimeServiceAction))
                        {
                            // Start/wake the ordinary desktop session without
                            // making dispatch acknowledgement a mount-ready claim.
                            try
                            {
                                Json wake={{"Version",1},{"Action","List"}};
                                if(operations->GuestFilesystemSessionAction)(void)operations->GuestFilesystemSessionAction(wake.dump());
                                else (void)::NanaBox::ExecuteGuestFilesystemSessionAction(wake);
                            }
                            catch(...){/* The explicit desktop actions surface session routing/readiness errors. */}
                        }
                    }
                    catch(winrt::hresult_error const& error)
                    {throw winrt::hresult_error(error.code(),::GetSettingsString(L"GuestFilesystemSetupSavedError")+L" "+error.message());}
                    catch(std::exception const& error)
                    {throw winrt::hresult_error(E_FAIL,::GetSettingsString(L"GuestFilesystemSetupSavedError")+L" "+winrt::to_hstring(error.what()));}
                }
            }
            co_await Foreground;
            if(::NanaBox::SameGuestFilesystemConfiguration(path,this->m_ConfigurationFilePath))
            {
                this->m_GuestFilesystemApproval=selection;
                this->GuestFilesystemHostApprove().IsEnabled(true);
                this->GuestFilesystemHostRevoke().IsEnabled(selection.Revision!=0);
                this->GuestFilesystemDesktopControls().IsEnabled(selection.Revision!=0);
                message=::GetSettingsString(action==L"Refresh"?L"GuestFilesystemHostLoaded":
                    action==L"Revoke"?L"GuestFilesystemHostRevoked":L"GuestFilesystemHostApproved");
                if(profilesPrepared&&action==L"Approve")message=::GetSettingsString(L"GuestFilesystemHostPrepared");
            }
        }
        catch(winrt::hresult_error const& error){message=error.message();failed=true;}
        catch(std::exception const& error){message=winrt::to_hstring(error.what());failed=true;}
        catch(...){message=Mile::WinRT::ToHResultError().message();failed=true;}
        try
        {
            co_await Foreground;
            if(failed)
            {
                this->m_GuestFilesystemApproval={};
                this->GuestFilesystemHostApprove().IsEnabled(false);this->GuestFilesystemHostRevoke().IsEnabled(false);
                this->GuestFilesystemDesktopControls().IsEnabled(false);
            }
            this->m_GuestFilesystemHostRunning=false;this->GuestFilesystemHostControls().IsEnabled(true);
            if(!message.empty())this->GuestFilesystemHostStatus().Text(message);
        }
        catch(...){/* The settings window or its dispatcher may have closed. */}
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::GuestGpuMaintenanceClick(winrt::IInspectable const&,winrt::RoutedEventArgs const&)
    {
        auto lifetime=this->get_strong();auto button=this->GuestGpuMaintenanceButton();if(!button.IsEnabled())co_return;button.IsEnabled(false);
        auto enable=Mile::ScopeExitTaskHandler([button](){button.IsEnabled(true);});
        try
        {
            ::NanaBox::GuestGpuPackageOperations actions;auto operations=this->m_HostOperations;
            if(operations->GuestGpuMaintenance)
            {auto execute=operations->GuestGpuMaintenance;actions.Execute=[execute](std::string const& action,nlohmann::json const& settings){return nlohmann::json::parse(execute(nlohmann::json{{"Action",action},{"Settings",settings}}.dump()));};}
            else if(operations->RuntimeServiceAction||operations->GuestAction||this->m_GuestQuery)
                throw winrt::hresult_illegal_method_call(L"The settings backend requires an explicit GPU package maintenance operation.");
            else if(this->m_MainWindow)
            {auto runtime=this->m_MainWindow->GuestRuntimeId();actions.Execute=[runtime](std::string const& action,nlohmann::json const& settings){return ::NanaBox::RequestGuestGpuMaintenance(runtime,action,settings);};}
            else actions=::NanaBox::CreateGuestGpuPackageOperations(this->m_ConfigurationFilePath);
            co_await ::NanaBox::ShowGuestGpuPackages(lifetime.as<winrt::Windows::UI::Xaml::FrameworkElement>(),std::move(actions));
        }
        catch(...){::ShowErrorMessageDialog(this->m_WindowHandle,Mile::WinRT::ToHResultError());}
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::GpuDeploymentClick(winrt::IInspectable const&,winrt::RoutedEventArgs const&)
    {
        auto lifetime=this->get_strong();auto button=this->GpuDeploymentButton();if(!button.IsEnabled())co_return;button.IsEnabled(false);
        auto enable=Mile::ScopeExitTaskHandler([button](){button.IsEnabled(true);});
        try
        {
            auto policy=this->m_Configuration.Gpu;policy.AssignmentMode=static_cast<::NanaBox::GpuAssignmentMode>(::ReadSettingIndex(this->AssignmentModeComboBox()));
            policy.SelectedDevices.clear();if(policy.AssignmentMode==::NanaBox::GpuAssignmentMode::List)
                for(auto const& row:this->m_GpuDeviceSettings)
                {
                    auto id=winrt::to_string(row.DeviceInterface.Text());if(id.empty()||!policy.SelectedDevices.emplace(id,::ReadSettingInteger<std::uint16_t>(row.PartitionId)).second)throw winrt::hresult_invalid_argument(L"Select distinct host GPU interfaces.");
                }
            auto manage=this->m_HostOperations->Manage;
            co_await ::NanaBox::ShowGpuDriverDeployment(lifetime.as<winrt::Windows::UI::Xaml::FrameworkElement>(),policy,
                [manage](nlohmann::json const& request){return nlohmann::json::parse(winrt::to_string(manage(winrt::to_hstring(request.at("Action").get<std::string>()),winrt::to_hstring(request.dump()))));});
        }
        catch(...){::ShowErrorMessageDialog(this->m_WindowHandle,Mile::WinRT::ToHResultError());}
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::GuestLinuxLifecycleClick(winrt::IInspectable const&,winrt::RoutedEventArgs const&)
    {
        auto lifetime=this->get_strong();auto button=this->GuestLinuxLifecycleButton();if(!button.IsEnabled())co_return;button.IsEnabled(false);
        auto enable=Mile::ScopeExitTaskHandler([button](){button.IsEnabled(true);});
        try
        {
            ::NanaBox::GuestLinuxLifecycleOperations actions;auto operations=this->m_HostOperations;
            auto query=this->m_GuestQuery;
            if(!query&&operations->GuestAction)
            {auto execute=operations->GuestAction;query=[execute](std::string const& action){return execute(action,L"","",false,{});};}
            if(query)
            {
                actions.Query=[query](){auto value=nlohmann::json::parse(query("GuestLifecycle"));return value.value("Data",value);};
                if(operations->GuestLinuxShutdown)
                {auto execute=operations->GuestLinuxShutdown;actions.Shutdown=[execute](std::string const& boot,std::string const& nonce){return nlohmann::json::parse(execute(boot,nonce));};}
            }
            else if(operations->RuntimeServiceAction)
                throw winrt::hresult_illegal_method_call(L"The settings backend requires explicit guest lifecycle operations.");
            else if(this->m_MainWindow)
            {
                auto runtime=this->m_MainWindow->GuestRuntimeId();
                actions.Query=[runtime](){return ::NanaBox::QueryGuestLinuxLifecycle(runtime);};
                actions.Shutdown=[runtime](std::string const& boot,std::string const& nonce){return ::NanaBox::RequestGuestLinuxShutdown(runtime,boot,nonce);};
            }
            else actions=::NanaBox::CreateGuestLinuxLifecycleOperations(this->m_ConfigurationFilePath);
            co_await ::NanaBox::ShowGuestLinuxLifecycle(lifetime.as<winrt::Windows::UI::Xaml::FrameworkElement>(),std::move(actions));
        }
        catch(...){::ShowErrorMessageDialog(this->m_WindowHandle,Mile::WinRT::ToHResultError());}
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::GuestProcessesClick(winrt::IInspectable const&,winrt::RoutedEventArgs const&)
    {
        auto lifetime=this->get_strong();auto button=this->GuestProcessesButton();if(!button.IsEnabled())co_return;button.IsEnabled(false);
        auto enable=Mile::ScopeExitTaskHandler([button](){button.IsEnabled(true);});
        try
        {
            ::NanaBox::GuestProcessViewOperations actions;auto operations=this->m_HostOperations;
            if(operations->GuestProcessBind&&operations->GuestProcessAction)
            {
                auto bind=operations->GuestProcessBind;auto execute=operations->GuestProcessAction;
                actions.Bind=[bind](){return nlohmann::json::parse(bind());};
                actions.Execute=[execute](nlohmann::json const& request){return nlohmann::json::parse(execute(request.dump()));};
            }
            else if(operations->RuntimeServiceAction)
                throw winrt::hresult_illegal_method_call(L"The settings backend requires explicit process operations.");
            else if(this->m_MainWindow)
            {
                auto runtime=winrt::to_string(winrt::to_hstring(this->m_MainWindow->GuestRuntimeId()));
                actions.Bind=[runtime](){return nlohmann::json{{"RuntimeId",runtime}};};actions.Execute=this->m_MainWindow->GuestProcessOperation();
            }
            else actions=::NanaBox::CreateGuestProcessManagementOperations(this->m_ConfigurationFilePath);
            co_await ::NanaBox::ShowGuestProcessManager(lifetime.as<winrt::Windows::UI::Xaml::FrameworkElement>(),std::move(actions));
        }
        catch(...){::ShowErrorMessageDialog(this->m_WindowHandle,Mile::WinRT::ToHResultError());}
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::NativeCheckpointsClick(winrt::IInspectable const&,winrt::RoutedEventArgs const&)
    {
        auto lifetime=this->get_strong();auto button=this->NativeCheckpointsButton();if(!button.IsEnabled())co_return;button.IsEnabled(false);
        auto enable=Mile::ScopeExitTaskHandler([button](){button.IsEnabled(true);});
        try
        {
            ::NanaBox::NativeCheckpointViewOperations actions;auto operations=this->m_HostOperations;
            if(operations->NativeCheckpointAction)
            {
                auto execute=operations->NativeCheckpointAction;
                actions.Read=[execute](){return ::NanaBox::ReadNativeCheckpointManagementTree([execute](nlohmann::json const& request){return nlohmann::json::parse(execute(request.dump()));});};
                actions.Execute=[execute](nlohmann::json const& request){return nlohmann::json::parse(execute(request.dump()));};
            }
            else if(operations->RuntimeServiceAction)
                throw winrt::hresult_illegal_method_call(L"The settings test backend requires an explicit native checkpoint operation.");
            else if(this->m_MainWindow)
            {
                auto execute=this->m_MainWindow->NativeCheckpointOperation();
                actions.Read=[execute](){return ::NanaBox::ReadNativeCheckpointManagementTree(execute);};actions.Execute=std::move(execute);
            }
            else actions=::NanaBox::CreateNativeCheckpointManagementOperations(this->m_ConfigurationFilePath);
            co_await ::NanaBox::ShowNativeCheckpointManager(lifetime.as<winrt::Windows::UI::Xaml::FrameworkElement>(),std::move(actions));
        }
        catch(...){::ShowErrorMessageDialog(this->m_WindowHandle,Mile::WinRT::ToHResultError());}
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::CheckpointArtifactsClick(winrt::IInspectable const&,winrt::RoutedEventArgs const&)
    {
        auto lifetime=this->get_strong();auto button=this->CheckpointArtifactsButton();if(!button.IsEnabled())co_return;button.IsEnabled(false);
        auto enable=Mile::ScopeExitTaskHandler([button](){button.IsEnabled(true);});
        try
        {
            auto operations=this->m_HostOperations;std::function<nlohmann::json(nlohmann::json const&)> execute;
            if(operations->CheckpointArtifactAction)
            {auto callback=operations->CheckpointArtifactAction;execute=[callback](auto const& request){return nlohmann::json::parse(callback(request.dump()));};}
            else if(operations->RuntimeServiceAction)
                throw winrt::hresult_illegal_method_call(L"The settings test backend requires an explicit checkpoint storage operation.");
            else execute=[](auto const& request){return ::NanaBox::ExecuteCheckpointArtifactRequest(request);};
            co_await ::NanaBox::ShowCheckpointArtifactManager(lifetime.as<winrt::Windows::UI::Xaml::FrameworkElement>(),std::move(execute));
        }
        catch(...){::ShowErrorMessageDialog(this->m_WindowHandle,Mile::WinRT::ToHResultError());}
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::LinuxGuestProfileClick(winrt::IInspectable const&,winrt::RoutedEventArgs const&)
    {
        auto lifetime=this->get_strong();auto button=this->LinuxGuestProfileButton();if(!button.IsEnabled())co_return;button.IsEnabled(false);
        auto enable=Mile::ScopeExitTaskHandler([button](){button.IsEnabled(true);});
        try
        {
            auto profile=co_await ::NanaBox::ShowLinuxGuestInstallationProfile(lifetime.as<winrt::Windows::UI::Xaml::FrameworkElement>());if(profile.empty())co_return;
            auto operations=this->m_HostOperations;
            if(operations->LinuxGuestProfileExport)
            {
                auto result=nlohmann::json::parse(operations->LinuxGuestProfileExport(winrt::to_string(profile)));
                if(!result.value("Success",false))throw winrt::hresult_error(E_FAIL,L"The guest installation profile was not exported.");
            }
            else
            {
                if(operations->RuntimeServiceAction)throw winrt::hresult_illegal_method_call(L"The settings test backend requires an explicit Linux profile export operation.");
                COMDLG_FILTERSPEC types[]={{L"JSON installation profile (*.json)",L"*.json"}};LPWSTR raw=nullptr;
                auto status=::ShowFileDialog(this->m_WindowHandle,TRUE,ARRAYSIZE(types),types,L"Export Linux guest installation profile",L"json",L"LinuxGuestInstallation.json",&raw);
                auto free=Mile::ScopeExitTaskHandler([&](){::CoTaskMemFree(raw);});if(status==HRESULT_FROM_WIN32(ERROR_CANCELLED))co_return;winrt::check_hresult(status);
                if(!raw)throw winrt::hresult_error(E_UNEXPECTED);::WriteAllTextToUtf8TextFile(raw,winrt::to_string(profile));
            }
            this->SetOperationResult(L"GuestToolsResult",::GetSettingsString(L"LinuxGuestProfileExported"));
        }
        catch(...){::ShowErrorMessageDialog(this->m_WindowHandle,Mile::WinRT::ToHResultError());}
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::HcsNamespacesClick(winrt::IInspectable const&,winrt::RoutedEventArgs const&)
    {
        auto lifetime=this->get_strong();auto button=this->HcsNamespacesButton();if(!button.IsEnabled())co_return;
        button.IsEnabled(false);auto enable=Mile::ScopeExitTaskHandler([button](){button.IsEnabled(true);});
        try
        {
            auto manage=this->m_HostOperations->Manage;
            auto execute=[manage](nlohmann::json request)
            {auto action=request.at("Action").get<std::string>();request.erase("Action");return nlohmann::json::parse(winrt::to_string(manage(winrt::to_hstring(action),winrt::to_hstring(request.dump()))));};
            auto weak=this->get_weak();auto select=[weak](std::optional<std::string> scope)
            {
                if(auto page=weak.get())
                {
                    auto& configuration=page->m_Configuration;
                    auto previous=configuration.HcsIdentity;
                    auto next=previous;
                    if(scope)
                    {
                        if(previous.Scoped())next.NamespaceId=::NanaBox::CanonicalNativeCheckpointId(*scope);
                        else next=::NanaBox::HcsNamespaceIdentity::Create(*scope);
                    }
                    else next={};
                    if(::NanaBox::SameHcsNamespaceIdentity(previous,next))return;
                    std::unique_ptr<::NanaBox::HcsStoppedOwnership> owner;
                    if(!page->m_ConfigurationFilePath.empty())
                        owner=std::make_unique<::NanaBox::HcsStoppedOwnership>(previous,configuration.Name);
                    if(!configuration.SaveStateFile.empty())
                        throw winrt::hresult_illegal_method_call(L"Resume and normally shut down saved memory before changing HCS identity.");
                    if(!page->m_ConfigurationFilePath.empty())
                    {
                        auto catalog=::NanaBox::NativeCheckpointCoordinator(page->m_ConfigurationFilePath).List();
                        if(!catalog.at("PendingOperation").is_null()||!catalog.at("Checkpoints").empty())
                            throw winrt::hresult_illegal_method_call(L"Resolve the existing checkpoint tree before changing HCS identity.");
                    }
                    configuration.HcsIdentity=next;
                    configuration.Version=next.Scoped()?6u:(std::min)(configuration.Version,5u);
                    for(auto& adapter:configuration.NetworkAdapters)adapter.EndpointId.clear();
                    for(auto& row:page->m_NetworkAdapterSettings)row.EndpointId.clear();
                }
            };
            co_await ::NanaBox::ShowHcsNamespaceManager(lifetime.as<winrt::Windows::UI::Xaml::FrameworkElement>(),
                this->m_Configuration.HcsIdentity,std::move(execute),std::move(select));
        }
        catch(...){::ShowErrorMessageDialog(this->m_WindowHandle,Mile::WinRT::ToHResultError());}
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::HostCpuGroupsClick(winrt::IInspectable const&,winrt::RoutedEventArgs const&)
    {
        auto lifetime=this->get_strong();auto button=this->HostCpuGroupsButton();if(!button.IsEnabled())co_return;button.IsEnabled(false);
        auto enable=Mile::ScopeExitTaskHandler([button](){button.IsEnabled(true);});
        try
        {
            auto manage=this->m_HostOperations->Manage;
            auto execute=[manage](nlohmann::json request)
            {auto action=request.at("Action").get<std::string>();request.erase("Action");return nlohmann::json::parse(winrt::to_string(manage(winrt::to_hstring(action),winrt::to_hstring(request.dump()))));};
            auto weak=this->get_weak();auto select=[weak](std::optional<std::string> group)
            {if(auto page=weak.get())if(page->m_HcsComputeOptions)page->m_HcsComputeOptions->SetCpuGroup(group);};
            co_await ::NanaBox::ShowHostCpuGroupManager(lifetime.as<winrt::Windows::UI::Xaml::FrameworkElement>(),std::move(execute),std::move(select));
        }
        catch(...){::ShowErrorMessageDialog(this->m_WindowHandle,Mile::WinRT::ToHResultError());}
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::HcnObservationClick(winrt::IInspectable const& sender,winrt::RoutedEventArgs const&)
    {
        auto lifetime=this->get_strong();if(this->m_HcnResourceRunning)co_return;
        auto button=sender.as<winrt::Windows::UI::Xaml::Controls::Button>();button.IsEnabled(false);this->m_HcnResourceRunning=true;
        auto enable=Mile::ScopeExitTaskHandler([this,button](){this->m_HcnResourceRunning=false;button.IsEnabled(true);});
        try
        {
            bool reservations=winrt::unbox_value<winrt::hstring>(button.Tag())==L"Reservations";
            nlohmann::json request=nlohmann::json::object();
            if(!reservations)
            {
                auto kind=this->HcnKindComboBox().SelectedItem().as<winrt::Windows::UI::Xaml::Controls::ComboBoxItem>();
                if(winrt::unbox_value<winrt::hstring>(kind.Tag())!=L"Endpoint"||!this->HcnResourceComboBox().SelectedItem())
                    throw winrt::hresult_invalid_argument(L"Select an endpoint from the refreshed HCN resource inventory.");
                request["Id"]=winrt::to_string(winrt::unbox_value<winrt::hstring>(this->HcnResourceComboBox().SelectedItem().as<winrt::Windows::UI::Xaml::Controls::ComboBoxItem>().Tag()));
            }
            auto manage=this->m_HostOperations->Manage;auto action=reservations?winrt::hstring(L"HcnGuestPortReservationInventory"):winrt::hstring(L"HcnEndpointObservation");
            auto read=[manage,action,request](){return nlohmann::json::parse(winrt::to_string(manage(action,winrt::to_hstring(request.dump()))));};
            co_await ::NanaBox::ShowHcnDiagnosticView(lifetime.as<winrt::Windows::UI::Xaml::FrameworkElement>(),std::move(read),reservations);
        }
        catch(...){::ShowErrorMessageDialog(this->m_WindowHandle,Mile::WinRT::ToHResultError());}
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::GuestFilesystemDesktopActionClick(winrt::IInspectable const& sender,winrt::RoutedEventArgs const&)
    {
        if(this->m_GuestFilesystemHostRunning)co_return;
        auto lifetime=this->get_strong();winrt::apartment_context foreground;auto operations=this->m_HostOperations;
        auto path=this->m_ConfigurationFilePath;auto selected=this->m_GuestFilesystemApproval;
        auto action=winrt::unbox_value<winrt::hstring>(sender.as<winrt::Windows::UI::Xaml::FrameworkElement>().Tag());
        this->m_GuestFilesystemHostRunning=true;this->GuestFilesystemHostControls().IsEnabled(false);winrt::hstring message;
        try
        {
            if(!::NanaBox::ValidGuestFilesystemManagedId(selected.Id)||
                !::NanaBox::SameGuestFilesystemConfiguration(path,selected.SourcePath))
                throw winrt::hresult_illegal_method_call(::GetSettingsString(L"GuestFilesystemDesktopNeedsAuthorization"));
            auto verb=winrt::to_string(action);
            if(verb!="Mount"&&verb!="Unmount"&&verb!="Status"&&verb!="Open")throw winrt::hresult_invalid_argument();
            nlohmann::json request={{"Version",1},{"Action",verb},{"Id",selected.Id}};
            if(operations->RuntimeServiceAction&&!operations->GuestFilesystemSessionAction)
                throw winrt::hresult_not_implemented(L"The selected settings backend has no desktop session implementation.");
            co_await winrt::resume_background();
            auto result=operations->GuestFilesystemSessionAction?nlohmann::json::parse(operations->GuestFilesystemSessionAction(request.dump())):
                ::NanaBox::ExecuteGuestFilesystemSessionAction(request);
            if(!result.value("Success",false)||!result.at("Items").is_array()||result.at("Items").size()!=1)
                throw winrt::hresult_error(E_FAIL,::GetSettingsString(L"GuestFilesystemDesktopUnavailable"));
            auto const& item=result.at("Items").at(0);
            if(!::NanaBox::GuestFilesystemSession::Equal(::NanaBox::GuestFilesystemHosted::Guid(winrt::to_hstring(item.at("Id").get<std::string>()).c_str()),
                ::NanaBox::GuestFilesystemHosted::Guid(winrt::to_hstring(selected.Id).c_str())))throw winrt::hresult_access_denied();
            auto phase=item.at("Phase").get<std::string>();
            message=::GetSettingsString(phase=="Ready"?L"GuestFilesystemDesktopReady":phase=="Busy"?L"GuestFilesystemDesktopBusy":
                phase=="NeedsProvisioning"?L"GuestFilesystemDesktopNeedsSetup":phase=="Unmounted"||phase=="NotRunning"||phase=="Completed"?L"GuestFilesystemDesktopUnmounted":
                phase=="Error"?L"GuestFilesystemDesktopUnavailable":L"GuestFilesystemDesktopStarting");
        }
        catch(winrt::hresult_error const& error){message=error.message();}
        catch(std::exception const& error){message=winrt::to_hstring(error.what());}
        catch(...){message=Mile::WinRT::ToHResultError().message();}
        try
        {
            co_await foreground;this->m_GuestFilesystemHostRunning=false;this->GuestFilesystemHostControls().IsEnabled(true);
            if(::NanaBox::SameGuestFilesystemConfiguration(path,this->m_ConfigurationFilePath))this->GuestFilesystemDesktopStatus().Text(message);
        }
        catch(...){/* Owner closed; the separate desktop session keeps its own lifecycle. */}
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::GuestFilesystemMaintenanceActionClick(winrt::IInspectable const& sender,winrt::RoutedEventArgs const&)
    {
        auto lifetime=this->get_strong();winrt::apartment_context foreground;
        if(this->m_GuestFilesystemHostRunning)co_return;
        auto operations=this->m_HostOperations;auto owner=this->m_WindowHandle;
        std::string text;bool entered=false,desktopEnabled=false;
        try
        {
            auto action=winrt::to_string(winrt::unbox_value<winrt::hstring>(sender.as<winrt::Windows::UI::Xaml::Controls::Button>().Tag()));
            if(action!="Repair"&&action!="Uninstall")throw winrt::hresult_invalid_argument();
            namespace Controls=winrt::Windows::UI::Xaml::Controls;
            Controls::ContentDialog dialog;dialog.XamlRoot(this->XamlRoot());dialog.Title(winrt::box_value(::GetSettingsString(L"GuestFilesystemMaintenanceTitle")));
            Controls::TextBlock content;content.Text(::GetSettingsString(action=="Repair"?L"GuestFilesystemRepairConfirm":L"GuestFilesystemUninstallConfirm"));
            content.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);content.MaxWidth(560);dialog.Content(content);
            dialog.PrimaryButtonText(::GetSettingsString(action=="Repair"?L"GuestFilesystemRepair":L"GuestFilesystemUninstall"));
            dialog.CloseButtonText(::GetSettingsString(L"GuestFilesystemMaintenanceCancel"));dialog.DefaultButton(Controls::ContentDialogButton::Close);
            winrt::Windows::UI::Xaml::Automation::AutomationProperties::SetAutomationId(dialog,L"GuestFilesystemMaintenanceConfirm");
            if(co_await dialog.ShowAsync()!=Controls::ContentDialogResult::Primary)co_return;
            if(this->m_GuestFilesystemHostRunning)co_return;
            desktopEnabled=this->GuestFilesystemDesktopControls().IsEnabled();
            this->m_GuestFilesystemHostRunning=true;entered=true;this->GuestFilesystemHostControls().IsEnabled(false);
            this->GuestFilesystemDesktopControls().IsEnabled(false);this->GuestFilesystemMaintenanceControls().IsEnabled(false);
            this->SetOperationResult(L"GuestToolsResult",::GetSettingsString(L"DiskOperationRunning"));
            if(operations->RuntimeServiceAction&&!operations->GuestFilesystemMaintenance)
                throw winrt::hresult_not_implemented(L"The synthetic host backend does not expose maintenance.");
            co_await winrt::resume_background();
            auto result=operations->GuestFilesystemMaintenance?nlohmann::json::parse(operations->GuestFilesystemMaintenance(action)):
                ::NanaBox::LaunchGuestFilesystemHostMaintenance(action=="Repair"?::NanaBox::GuestFilesystemHostMaintenanceAction::Repair:
                    ::NanaBox::GuestFilesystemHostMaintenanceAction::Uninstall,owner);
            text=result.dump(2);
        }
        catch(...){auto error=Mile::WinRT::ToHResultError();text=nlohmann::json{{"Success",false},{"Error",winrt::to_string(error.message())}}.dump(2);}
        co_await foreground;
        if(entered)
        {this->m_GuestFilesystemHostRunning=false;this->GuestFilesystemHostControls().IsEnabled(true);this->GuestFilesystemDesktopControls().IsEnabled(desktopEnabled);this->GuestFilesystemMaintenanceControls().IsEnabled(true);}
        if(!text.empty())this->SetOperationResult(L"GuestToolsResult",winrt::to_hstring(text));
    }

    void VirtualMachineSettingsPage::GuestFilesystemAccessChanged(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        if (auto Options = this->GuestFilesystemAccessOptions()) Options.IsEnabled(this->GuestFilesystemAccessEnabled().IsOn());
    }

    void VirtualMachineSettingsPage::GuestFilesystemAccessAliasChanged(winrt::IInspectable const&,
        winrt::Windows::UI::Xaml::Controls::TextChangedEventArgs const&)
    {
        if (auto Preview = this->GuestFilesystemAccessPreview()) Preview.Text(winrt::hstring(L"\\\\vm$\\") + this->GuestFilesystemAccessAlias().Text());
    }

    void VirtualMachineSettingsPage::GuestFilesystemAccessAddUserClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        auto Selected = this->GuestFilesystemAccessUserPicker().SelectedItem();
        if (!Selected) return;
        auto Choice = Selected.as<winrt::Windows::UI::Xaml::Controls::ComboBoxItem>();
        auto Sid = winrt::unbox_value<winrt::hstring>(Choice.Tag());
        for (auto const& Value : this->GuestFilesystemAccessUsers().Items())
            if (winrt::unbox_value<winrt::hstring>(Value.as<winrt::Windows::UI::Xaml::Controls::ListViewItem>().Tag()) == Sid) return;
        if (this->GuestFilesystemAccessUsers().Items().Size() >= 64) return;
        winrt::Windows::UI::Xaml::Controls::ListViewItem Item;
        Item.Tag(Choice.Tag()); Item.Content(Choice.Content());
        this->GuestFilesystemAccessUsers().Items().Append(Item);
        this->GuestFilesystemAccessUsers().SelectedItem(Item);
        this->UpdateGuestFilesystemAccessUserActions();
    }

    void VirtualMachineSettingsPage::GuestFilesystemAccessRemoveUserClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        auto Index = this->GuestFilesystemAccessUsers().SelectedIndex();
        if (Index >= 0) this->GuestFilesystemAccessUsers().Items().RemoveAt(static_cast<std::uint32_t>(Index));
        this->UpdateGuestFilesystemAccessUserActions();
    }

    void VirtualMachineSettingsPage::GuestFilesystemAccessUserSelectionChanged(winrt::IInspectable const&,
        winrt::Windows::UI::Xaml::Controls::SelectionChangedEventArgs const&)
    {
        this->UpdateGuestFilesystemAccessUserActions();
    }

    void VirtualMachineSettingsPage::UpdateGuestFilesystemAccessUserActions()
    {
        auto Users = this->GuestFilesystemAccessUsers();
        auto Picker = this->GuestFilesystemAccessUserPicker();
        auto Add = this->GuestFilesystemAccessAddUser();
        auto Remove = this->GuestFilesystemAccessRemoveUser();
        if (!Users || !Picker || !Add || !Remove) return;
        Remove.IsEnabled(Users.SelectedIndex() >= 0);
        auto Choice = Picker.SelectedItem().try_as<winrt::Windows::UI::Xaml::Controls::ComboBoxItem>();
        bool Available = Choice && Users.Items().Size() < 64;
        if (Available)
            for (auto const& Value : Users.Items())
                if (winrt::unbox_value<winrt::hstring>(Value.as<winrt::Windows::UI::Xaml::Controls::ListViewItem>().Tag()) == winrt::unbox_value<winrt::hstring>(Choice.Tag())) Available = false;
        Add.IsEnabled(Available);
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::LoadGuestFilesystemAccessUsers()
    {
        auto Lifetime = this->get_strong();
        auto Sequence = ++this->m_GuestFilesystemUsersRefresh;
        auto SavedUsers = this->m_Configuration.GuestFilesystemAccess.AuthorizedUserSids;
        winrt::apartment_context Ui;
        std::vector<::NanaBox::GuestFilesystemUserChoice> Users;
        bool Complete = true;
        co_await winrt::resume_background();
        try { Users.push_back(::NanaBox::CurrentGuestFilesystemUser()); } catch (...) { Complete = false; }
        try
        {
            for (auto& Choice : ::NanaBox::LocalGuestFilesystemUsers())
                if (std::none_of(Users.begin(), Users.end(), [&](auto const& User) { return User.Sid == Choice.Sid; })) Users.push_back(std::move(Choice));
        }
        catch (...) { Complete = false; }
        for (auto const& Sid : SavedUsers)
        {
            if (std::any_of(Users.begin(), Users.end(), [&](auto const& User) { return User.Sid == Sid; })) continue;
            try { Users.push_back(::NanaBox::ResolveGuestFilesystemUserSid(Sid)); }
            catch (...) { Complete = false; }
        }
        try { co_await Ui; } catch (...) { co_return; }
        if (Sequence != this->m_GuestFilesystemUsersRefresh) co_return;
        this->GuestFilesystemAccessUserPicker().Items().Clear();
        for (auto const& User : Users)
        {
            winrt::Windows::UI::Xaml::Controls::ComboBoxItem Choice;
            Choice.Content(winrt::box_value(winrt::hstring(User.Name)));
            Choice.Tag(winrt::box_value(winrt::to_hstring(User.Sid)));
            this->GuestFilesystemAccessUserPicker().Items().Append(Choice);
            for (auto const& Value : this->GuestFilesystemAccessUsers().Items())
            {
                auto Item = Value.as<winrt::Windows::UI::Xaml::Controls::ListViewItem>();
                if (winrt::unbox_value<winrt::hstring>(Item.Tag()) == winrt::to_hstring(User.Sid)) Item.Content(Choice.Content());
            }
        }
        this->GuestFilesystemAccessUserPicker().SelectedIndex(Users.empty() ? -1 : 0);
        this->UpdateGuestFilesystemAccessUserActions();
        this->GuestFilesystemAccessAccountStatus().Text(Complete ? winrt::hstring() : ::GetSettingsString(L"GuestFilesystemAccessAccountsIncomplete"));
    }

    void VirtualMachineSettingsPage::SetGuestToolsBusy(bool Busy, bool Cancellable)
    {
        this->m_GuestToolsRunning = Busy;
        for (auto const& Button : {this->GuestHeartbeatControl(), this->GuestInformationControl(),
            this->GuestDiagnosticsControl(), this->GuestLifecycleControl(), this->GuestPlan9Control(), this->GuestPlan9MountControl(),
            this->GuestPlan9UnmountControl(), this->GuestVsmbMountControl(), this->GuestVsmbUnmountControl(),
            this->GuestClockQueryControl(), this->GuestClockSyncControl(),
            this->GuestUploadControl(), this->GuestDownloadControl(), this->GuestBrowseUploadControl(),
            this->GuestBrowseDownloadControl()})
            Button.IsEnabled(!Busy);
        this->GuestPlan9NameTextBox().IsEnabled(!Busy);
        this->GuestPlan9PathTextBox().IsEnabled(!Busy);
        this->GuestFileNameTextBox().IsEnabled(!Busy);
        this->GuestFilePathTextBox().IsEnabled(!Busy);
        this->GuestFileOverwriteCheckBox().IsEnabled(!Busy);
        this->GuestCancelControl().IsEnabled(Busy && Cancellable);
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::RunGuestToolsQuery(std::string Resource,
        std::function<std::string(std::string const&)> Query)
    {
        auto Lifetime = this->get_strong();
        winrt::apartment_context Foreground;
        this->SetGuestToolsBusy(true, Resource == "FileUpload" || Resource == "FileDownload");
        this->SetOperationResult(L"GuestToolsResult", ::GetSettingsString(L"DiskOperationRunning"));
        std::string Result;
        try
        {
            co_await winrt::resume_background();
            Result = Query(Resource);
        }
        catch (...)
        {
            auto Error = Mile::WinRT::ToHResultError();
            Result = nlohmann::json{{"Success", false}, {"ResourceType", Resource},
                {"Cancelled", Error.code() == E_ABORT}, {"Error", winrt::to_string(Error.message())}}.dump(2);
        }
        try
        {
            co_await Foreground;
            this->m_GuestCancellation.reset();
            this->SetGuestToolsBusy(false);
            this->SetOperationResult(L"GuestToolsResult", winrt::to_hstring(Result));
        }
        catch (...) {}
    }

    void VirtualMachineSettingsPage::NetworkDiagnosticsButtonClick(
        winrt::IInspectable const& Sender, winrt::RoutedEventArgs const&)
    {
        try
        {
            auto Action = winrt::unbox_value<winrt::hstring>(
                Sender.as<winrt::Windows::UI::Xaml::Controls::Button>().Tag());
            if (Action == L"Copy")
            {
                winrt::Windows::ApplicationModel::DataTransfer::DataPackage Data;
                Data.SetText(winrt::hstring(std::wstring(this->SummaryNetworkDiagnosticsTextBox().Text().c_str()) + L"\r\n" + ::CopyResultTree(this->NetworkDiagnosticsTextBoxTree())));
                winrt::Windows::ApplicationModel::DataTransfer::Clipboard::SetContent(Data);
                winrt::Windows::ApplicationModel::DataTransfer::Clipboard::Flush();
                return;
            }
            if (Action != L"Host" && this->m_HostOperations->NetworkDiagnostics)
            {
                this->SetOperationResult(L"NetworkDiagnosticsTextBox", this->m_HostOperations->NetworkDiagnostics(Action == L"Retry"));
                return;
            }
            if (Action == L"Host" || !this->m_MainWindow)
            {
                this->RunHostPreflight();
                return;
            }
            auto Dispatcher = this->Dispatcher();
            auto Weak = this->get_weak();
            this->m_MainWindow->RequestNetworkDiagnostics(Action == L"Retry", [Dispatcher, Weak](winrt::hstring Report)
            {
                Dispatcher.RunAsync(winrt::CoreDispatcherPriority::Normal, [Weak, Report]()
                {
                    if (auto Page = Weak.get()) Page->SetOperationResult(L"NetworkDiagnosticsTextBox", Report);
                });
            });
        }
        catch (...) { this->SetOperationResult(L"NetworkDiagnosticsTextBox", Mile::WinRT::ToHResultError().message()); }
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::RunHostPreflight()
    {
        auto Lifetime = this->get_strong();
        winrt::apartment_context Foreground;
        this->SetOperationResult(L"NetworkDiagnosticsTextBox", ::GetSettingsString(L"DiskOperationRunning"));
        this->NetworkPreflightButton().IsEnabled(false);
        winrt::hstring Result;
        try
        {
            co_await winrt::resume_background();
            Result = winrt::to_hstring(::NanaBox::CheckMirroredHostSupport());
        }
        catch (...) { Result = Mile::WinRT::ToHResultError().message(); }
        try
        {
            co_await Foreground;
            this->SetOperationResult(L"NetworkDiagnosticsTextBox", Result);
            this->NetworkPreflightButton().IsEnabled(true);
        }
        catch (...) {}
    }

    void VirtualMachineSettingsPage::SetNetworkManagementBusy(bool Busy)
    {
        this->m_NetworkManagementRunning = Busy;
        this->RefreshNetworksControl().IsEnabled(!Busy);
        this->CreateNetworkControl().IsEnabled(!Busy);
        this->DeleteNetworkControl().IsEnabled(!Busy);
        this->InspectNetworkControl().IsEnabled(!Busy);
        this->HostNetworksComboBox().IsEnabled(!Busy);
        this->NetworkNameTextBox().IsEnabled(!Busy);
        this->NetworkFirewallCheckBox().IsEnabled(!Busy);
        this->NetworkAdvancedSettingsEditorContainer().IsEnabled(!Busy);
        this->NetworkModeComboBox().IsEnabled(!Busy);
        this->NetworkSubnetTextBox().IsEnabled(!Busy);
        this->NetworkGatewayTextBox().IsEnabled(!Busy);
        this->NetworkExpertCheckBox().IsEnabled(!Busy);
    }

    void VirtualMachineSettingsPage::RefreshNetworksButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        this->RunNetworkManagementOperation(L"Refresh");
    }

    void VirtualMachineSettingsPage::CreateNetworkButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        if (this->m_NetworkManagementRunning) return;
        try
        {
            winrt::hstring Settings;
            if (this->NetworkExpertCheckBox().IsChecked().Value())
                {
                    auto Properties = this->m_NetworkEditor->Read();
                    Settings = Properties.empty() ? winrt::hstring() : winrt::to_hstring(Properties.dump());
                }
            else if (this->NetworkModeComboBox().SelectedIndex() == 1)
                Settings = ::BuildNatNetworkSettings(this->NetworkSubnetTextBox().Text(), this->NetworkGatewayTextBox().Text());
            this->RunNetworkManagementOperation(L"Create", this->NetworkNameTextBox().Text(),
                this->NetworkFirewallCheckBox().IsChecked().Value(), Settings);
        }
        catch (...)
        {
            this->SetOperationResult(L"NetworkPropertiesTextBox", winrt::to_hstring(nlohmann::json{
                {"Success", false}, {"Operation", "Create"}, {"Error", winrt::to_string(Mile::WinRT::ToHResultError().message())}}.dump(2)));
        }
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::DeleteNetworkButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        auto Lifetime = this->get_strong();
        if (this->m_NetworkManagementRunning) co_return;
        try
        {
            auto Item = this->HostNetworksComboBox().SelectedItem();
            if (!Item) co_return;
            auto Id = winrt::unbox_value<winrt::hstring>(
                Item.as<winrt::Windows::UI::Xaml::Controls::ComboBoxItem>().Tag());
            if ((co_await ::ShowModernMessageBoxAsync(this->m_WindowHandle, ::GetSettingsString(L"DeleteNetworkConfirm").c_str(),
                L"NanaBox", MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2)) != IDYES) co_return;
            this->RunNetworkManagementOperation(L"Delete", Id);
        }
        catch (...) { ::ShowSettingsError(this->m_WindowHandle); }
    }

    void VirtualMachineSettingsPage::InspectNetworkButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        if (this->m_NetworkManagementRunning) return;
        try
        {
            auto Item = this->HostNetworksComboBox().SelectedItem();
            if (!Item) return;
            this->RunNetworkManagementOperation(L"Inspect", winrt::unbox_value<winrt::hstring>(
                Item.as<winrt::Windows::UI::Xaml::Controls::ComboBoxItem>().Tag()));
        }
        catch (...) { ::ShowSettingsError(this->m_WindowHandle); }
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::RunNetworkManagementOperation(
        winrt::hstring Action, winrt::hstring Value, bool Firewall, winrt::hstring CustomSettings)
    {
        if (this->m_NetworkManagementRunning) co_return;
        auto Lifetime = this->get_strong();
        winrt::apartment_context Foreground;
        using Json = nlohmann::json;
        std::vector<::NanaBox::HostNetworkInfo> Networks;
        Json Result;
        this->SetNetworkManagementBusy(true);
        this->SetOperationResult(L"NetworkPropertiesTextBox", ::GetSettingsString(L"DiskOperationRunning"));
        try
        {
            co_await winrt::resume_background();
            if (Action == L"Inspect")
            {
                Result = Json::parse(winrt::to_string(this->m_HostOperations->QueryNetwork(
                    winrt::guid(winrt::to_string(Value))).Properties));
                Result["Success"] = true;
                Result["Operation"] = "Inspect";
            }
            else
            {
                if (Action == L"Create") this->m_HostOperations->CreateNetwork(Value, Firewall, CustomSettings);
                else if (Action == L"Delete") this->m_HostOperations->DeleteNetwork(winrt::guid(winrt::to_string(Value)));
                Networks = this->m_HostOperations->EnumerateNetworks();
                Result = {{"Success", true}, {"Operation", winrt::to_string(Action)}, {"Count", Networks.size()},
                    {"Networks", Json::array()}};
                for (auto const& Network : Networks)
                    Result["Networks"].push_back({{"Id", winrt::to_string(::FromGuid(Network.Id))},
                        {"Name", winrt::to_string(Network.Name)}, {"Type", winrt::to_string(Network.Type)}});
            }
        }
        catch (...) { Result = {{"Success", false}, {"Operation", winrt::to_string(Action)},
            {"Error", winrt::to_string(Mile::WinRT::ToHResultError().message())}}; }
        try
        {
            co_await Foreground;
            this->SetNetworkManagementBusy(false);
            if (Action != L"Inspect" && Result.value("Success", false))
            {
                this->m_HostNetworks = std::move(Networks);
                ::FillNetworkPicker(this->HostNetworksComboBox(), this->m_HostNetworks);
                for (auto& Row : this->m_NetworkAdapterSettings)
                    if (Row.NetworkPicker) ::FillNetworkPicker(Row.NetworkPicker, this->m_HostNetworks, true, Row.NetworkId.Text());
                if (Action == L"Create" && this->NetworkNameTextBox().Text() == Value)
                {
                    this->NetworkNameTextBox().Text(L"");
                    this->m_NetworkEditor->Load(nlohmann::json::object());
                }
            }
            this->SetOperationResult(L"NetworkPropertiesTextBox", winrt::to_hstring(Result.dump(2)));
        }
        catch (...)
        {
            this->m_NetworkManagementRunning = false;
            try { this->SetNetworkManagementBusy(false); this->SetOperationResult(L"NetworkPropertiesTextBox", Mile::WinRT::ToHResultError().message()); }
            catch (...) {}
        }
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::HostManagementButtonClick(winrt::IInspectable const& Sender, winrt::RoutedEventArgs const&)
    {
        auto Lifetime = this->get_strong();
        if (this->m_HostManagementRunning) co_return;
        using Json = nlohmann::json;
        using Item = winrt::Windows::UI::Xaml::Controls::ComboBoxItem;
        auto Selected = [](winrt::ComboBox const& Box) -> std::string
        {
            if (!Box.SelectedItem()) throw winrt::hresult_invalid_argument(L"Select an item first.");
            return winrt::to_string(winrt::unbox_value<winrt::hstring>(Box.SelectedItem().as<Item>().Tag()));
        };
        auto Confirm = [this]() -> winrt::Windows::Foundation::IAsyncOperation<bool>
        {
            co_return (co_await ::ShowModernMessageBoxAsync(this->m_WindowHandle, ::GetSettingsString(L"HostManagementConfirm").c_str(),
                L"NanaBox", MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2)) == IDYES;
        };
        try
        {
            auto Action = winrt::unbox_value<winrt::hstring>(
                Sender.as<winrt::Windows::UI::Xaml::Controls::Button>().Tag());
            Json Data = Json::object();
            if (Action == L"HostNicBeginCreate")
            {
                auto Wanted = L"HostNicAdd_" + std::wstring(winrt::to_hstring(this->m_SelectedHostSwitchId).c_str());
                for (auto const& Entry : this->m_NavigationEntries)
                    if (Entry.Id == Wanted) { this->SettingsNavigation().SelectedNodes().Clear(); this->SettingsNavigation().SelectedNodes().Append(Entry.Node); this->SelectNavigation(Entry.Node); co_return; }
                co_return;
            }
            if (Action == L"HostNicList") {}
            else if (Action == L"HostSwitchRename")
                Data = {{"Id", this->m_SelectedHostSwitchId.empty() ? Selected(this->ManagedSwitchesComboBox()) : this->m_SelectedHostSwitchId}, {"Name", winrt::to_string(this->ManagedSwitchNameTextBox().Text())}};
            else if (std::wstring_view(Action.c_str()).starts_with(L"HostNic"))
            {
                if (Action != L"HostNicCreate") Data["Id"] = this->m_SelectedHostNicId.empty() ? Selected(this->HostNicsComboBox()) : this->m_SelectedHostNicId;
                if (Action == L"HostNicCreate" || Action == L"HostNicRename")
                    Data["Name"] = winrt::to_string(this->HostNicNameTextBox().Text());
                if (Action == L"HostNicCreate")
                    Data["SwitchId"] = this->m_SelectedHostSwitchId.empty() ? Selected(this->HostNicSwitchComboBox()) : this->m_SelectedHostSwitchId;
                if (Action == L"HostNicVlan")
                    {
                    auto Text = winrt::to_string(this->HostNicVlanTextBox().Text());
                    if (Text.empty() || Text.find_first_not_of("0123456789") != std::string::npos)
                        throw winrt::hresult_invalid_argument(::GetSettingsString(L"HostNicVlanError"));
                    auto Value = std::stoul(Text);
                    if (Value > 4094) throw winrt::hresult_invalid_argument(::GetSettingsString(L"HostNicVlanError"));
                    Data["Vlan"] = Value;
                }
                if (Action != L"HostNicCreate" && Action != L"HostNicRename" && !(co_await Confirm())) co_return;
            }
            else if (Action == L"SwitchCreate" || Action == L"HostSwitchUplinks")
            {
                auto Type = Selected(this->ManagedSwitchTypeComboBox());
                if (Type == "External" && !(co_await Confirm())) co_return;
                Data = {{"Name", winrt::to_string(this->ManagedSwitchNameTextBox().Text())}, {"Type", Type}, {"Adapters", Json::array()},
                    {"Adapter", this->PhysicalAdaptersComboBox().SelectedItem() ? Selected(this->PhysicalAdaptersComboBox()) : ""}};
                if (Type == "External")
                {
                    for (auto const& Member : this->PhysicalAdaptersListView().SelectedItems())
                        Data["Adapters"].push_back(winrt::to_string(winrt::unbox_value<winrt::hstring>(Member.as<winrt::Windows::UI::Xaml::Controls::ListViewItem>().Tag())));
                    if (Data["Adapters"].empty()) throw winrt::hresult_invalid_argument(::GetSettingsString(L"HostSwitchSelectUplinkError"));
                }
                if (Action == L"HostSwitchUplinks") Data["Id"] = this->m_SelectedHostSwitchId;
            }
            else if (Action == L"SwitchDelete")
            {
                Data["Id"] = this->m_SelectedHostSwitchId.empty() ? Selected(this->ManagedSwitchesComboBox()) : this->m_SelectedHostSwitchId;
                if (!(co_await Confirm())) co_return;
            }
            else if (Action == L"CreatorRegister")
                Data["Name"] = winrt::to_string(this->FirewallCreatorNameTextBox().Text());
            else if (Action == L"FirewallInspect")
                Data["Id"] = Selected(this->FirewallCreatorsComboBox());
            else if (Action == L"UseCreator")
            {
                if (this->m_MainWindow) throw winrt::hresult_invalid_argument(L"Stop the VM before changing mirrored firewall settings.");
                this->MirroredFirewallCreatorTextBox().Text(winrt::to_hstring(Selected(this->FirewallCreatorsComboBox())));
                co_return;
            }
            else if (Action == L"FirewallConfigure")
            {
                if (!(co_await Confirm())) co_return;
                Data = {{"Id", Selected(this->FirewallCreatorsComboBox())},
                    {"Inbound", Selected(this->FirewallInboundComboBox())}, {"Outbound", Selected(this->FirewallOutboundComboBox())},
                    {"Loopback", this->FirewallLoopbackCheckBox().IsChecked().Value()},
                    {"Merge", this->FirewallMergeCheckBox().IsChecked().Value()}};
            }
            else if (Action == L"RuleCreate")
            {
                Data = {{"Id", Selected(this->FirewallCreatorsComboBox())},
                    {"Name", winrt::to_string(this->FirewallRuleNameTextBox().Text())},
                    {"Direction", Selected(this->FirewallDirectionComboBox())}, {"RuleAction", Selected(this->FirewallActionComboBox())},
                    {"Protocol", Selected(this->FirewallProtocolComboBox())}, {"Ports", winrt::to_string(this->FirewallPortsTextBox().Text())}};
            }
            else if (Action == L"RuleEnable" || Action == L"RuleDisable" || Action == L"RuleDelete")
            {
                Data = {{"Id", Selected(this->FirewallCreatorsComboBox())}, {"Rule", Selected(this->FirewallRulesComboBox())}};
                if (Action == L"RuleDelete" && !(co_await Confirm())) co_return;
            }
            else if (Action != L"SwitchList" && Action != L"AdapterList" && Action != L"CreatorList")
                throw winrt::hresult_invalid_argument();
            this->m_HostManagementRunning = true;
            this->SetOperationResult(L"HostManagementResult", ::GetSettingsString(L"DiskOperationRunning"));
            this->RunHostManagementOperation(Action, Data.dump());
        }
        catch (...) { this->m_HostManagementRunning = false; ::ShowSettingsError(this->m_WindowHandle); }
    }


    void VirtualMachineSettingsPage::UpdateHostSwitchForm()
    {
        if (this->m_UpdatingHostSwitchForm) return;
        this->m_UpdatingHostSwitchForm = true;
        auto Reset = Mile::ScopeExitTaskHandler([&]() { this->m_UpdatingHostSwitchForm = false; });
        auto Visible = [](bool Value) { return Value ? winrt::Visibility::Visible : winrt::Visibility::Collapsed; };
        bool Existing = !this->m_SelectedHostSwitchId.empty();
        bool Team = false, Managed = false;
        nlohmann::json Uplinks = nlohmann::json::array();
        if (Existing)
            for (auto const& Switch : nlohmann::json::parse(this->m_HostSwitchInventory))
                if (Switch.at("Id") == this->m_SelectedHostSwitchId)
                {
                    auto Type = Switch.value("Type", std::string());
                    this->ManagedSwitchTypeComboBox().SelectedIndex(Type == "External" ? 2 : Type == "Private" ? 1 : 0);
                    Team = Switch.value("EmbeddedTeaming", false);
                    Managed = Switch.at("Name").get<std::string>().starts_with("NanaBox.Managed.");
                    Uplinks = Switch.value("UplinkIds", nlohmann::json::array());
                    break;
                }
        bool External = this->ManagedSwitchTypeComboBox().SelectedIndex() == 2;
        this->ManagedSwitchTypeComboBox().IsEnabled(!Existing);
        this->HostSwitchRename().Visibility(Visible(Existing));
        this->SettingsLabel122().Visibility(Visible(!Existing));
        this->HostSwitchHostGroup().Visibility(Visible(Existing && this->ManagedSwitchTypeComboBox().SelectedIndex() != 1));
        this->HostSwitchRemoveGroup().Visibility(Visible(Existing));
        this->SettingsLabel117().IsEnabled(Managed);
        this->HostSwitchUplinkPanel().Visibility(Visible(External));
        this->PhysicalAdaptersListView().IsEnabled(!Existing || Team);
        this->HostSwitchUplinksApply().Visibility(Visible(Existing && External && Team));
        this->HostSwitchUplinkStatus().Text(Existing && External && !Team
            ? ::GetSettingsString(L"HostSwitchSingleUplinkNote") : winrt::hstring());
        if (Existing)
        {
            auto Selected = this->PhysicalAdaptersListView().SelectedItems();
            Selected.Clear();
            for (auto const& Item : this->PhysicalAdaptersListView().Items())
            {
                auto Id = winrt::to_string(winrt::unbox_value<winrt::hstring>(Item.as<winrt::Windows::UI::Xaml::Controls::ListViewItem>().Tag()));
                if (std::find(Uplinks.begin(), Uplinks.end(), Id) != Uplinks.end()) Selected.Append(Item);
            }
        }
    }

    void VirtualMachineSettingsPage::SelectHostNetworkContext(std::wstring const& Id, bool Changed)
    {
        using Item = winrt::Windows::UI::Xaml::Controls::ComboBoxItem;
        auto Select = [](winrt::ComboBox const& Box, std::string const& Value)
        {
            for (uint32_t Index = 0; Index < Box.Items().Size(); ++Index)
                if (winrt::to_string(winrt::unbox_value<winrt::hstring>(Box.Items().GetAt(Index).as<Item>().Tag())) == Value)
                { Box.SelectedIndex(Index); return; }
        };
        if (Id.starts_with(L"HostSwitch_"))
        {
            this->m_SelectedHostNicId.clear();
            this->m_SelectedHostSwitchId = winrt::to_string(winrt::hstring(Id.substr(11)));
            Select(this->ManagedSwitchesComboBox(), this->m_SelectedHostSwitchId);
            for (auto const& Switch : nlohmann::json::parse(this->m_HostSwitchInventory))
                if (Switch.at("Id") == this->m_SelectedHostSwitchId)
                {
                    auto Name = Switch.at("Name").get<std::string>();
                    if (Name.starts_with("NanaBox.Managed.")) Name.erase(0, 16);
                    this->ManagedSwitchNameTextBox().Text(winrt::to_hstring(Name));
                    this->HostSwitchRename().IsEnabled(Name != "Default Switch");
                    break;
                }
            this->UpdateHostSwitchForm();
        }
        else if (Id == L"HostSwitchCreate")
        {
            this->m_SelectedHostSwitchId.clear(); this->m_SelectedHostNicId.clear();
            if (Changed) { this->ManagedSwitchNameTextBox().Text(L""); this->PhysicalAdaptersListView().SelectedItems().Clear(); }
            this->UpdateHostSwitchForm();
        }
        else if (Id.starts_with(L"HostNic_"))
        {
            this->m_SelectedHostNicId = winrt::to_string(winrt::hstring(Id.substr(8)));
            Select(this->HostNicsComboBox(), this->m_SelectedHostNicId);
            this->UpdateHostNicSelection();
        }
        else if (Id.starts_with(L"HostNicAdd_"))
        {
            this->m_SelectedHostSwitchId = winrt::to_string(winrt::hstring(Id.substr(11)));
            this->m_SelectedHostNicId.clear();
            this->HostNicsComboBox().SelectedIndex(-1);
            Select(this->HostNicSwitchComboBox(), this->m_SelectedHostSwitchId);
            if (Changed) this->HostNicNameTextBox().Text(L"");
            this->UpdateHostNicSelection();
        }
        else if (Id == L"TabHostNics")
        {
            this->m_SelectedHostSwitchId.clear();
            this->UpdateHostNicSelection();
        }
    }

    void VirtualMachineSettingsPage::UpdateHostNicActions()
    {
        bool Existing = static_cast<bool>(this->HostNicsComboBox().SelectedItem());
        auto Name = this->HostNicNameTextBox().Text();
        bool Named = std::any_of(Name.begin(), Name.end(), [](wchar_t Character) { return !::iswspace(Character); });
        bool Ready = !this->m_HostManagementRunning;
        this->HostNicCreate().IsEnabled(Ready && Named && static_cast<bool>(this->HostNicSwitchComboBox().SelectedItem()));
        this->HostNicRename().IsEnabled(Ready && Existing && Named);
        this->HostNicEnabledToggle().IsEnabled(Ready && Existing);
        this->HostNicDelete().IsEnabled(Ready && Existing);
        auto Vlan = winrt::to_string(this->HostNicVlanTextBox().Text());
        bool Valid = !Vlan.empty() && Vlan.find_first_not_of("0123456789") == std::string::npos;
        if (Valid) try { Valid = std::stoul(Vlan) <= 4094; } catch (...) { Valid = false; }
        this->HostNicVlan().IsEnabled(Ready && Existing && Valid);
    }

    void VirtualMachineSettingsPage::UpdateHostNicSelection()
    {
        using Item = winrt::Windows::UI::Xaml::Controls::ComboBoxItem;
        auto Selected = this->HostNicsComboBox().SelectedItem().try_as<Item>();
        auto Visible = [](bool Value) { return Value ? winrt::Visibility::Visible : winrt::Visibility::Collapsed; };
        bool Existing = static_cast<bool>(Selected);
        this->HostNicSelectorPanel().Visibility(Visible(this->m_SelectedNavigation == L"TabHostNics"));
        this->HostNicRename().Visibility(Visible(Existing));
        this->HostNicCreate().Visibility(Visible(!Existing));
        this->HostNicEnabledPanel().Visibility(Visible(Existing));
        this->HostNicVlanGroup().Visibility(Visible(Existing));
        this->HostNicRemoveGroup().Visibility(Visible(Existing));
        this->HostNicSwitchComboBox().IsEnabled(!Existing && this->m_SelectedHostSwitchId.empty());

        if (!Selected)
        {
            this->HostNicSelectedDetails().Text(::GetSettingsString(L"HostNicCreateNote"));
            this->UpdateHostNicActions();
            return;
        }
        try
        {
            auto Id = winrt::to_string(winrt::unbox_value<winrt::hstring>(Selected.Tag()));
            this->m_SelectedHostNicId = Id;
            for (auto const& Nic : nlohmann::json::parse(this->m_HostNicInventory))
            {
                if (Nic.at("Id") != Id) continue;
                this->HostNicNameTextBox().Text(winrt::to_hstring(Nic.at("Name").get<std::string>()));
                this->m_SelectedHostSwitchId = Nic.value("SwitchId", std::string());
                this->m_UpdatingHostNicControls = true;
                this->HostNicEnabledToggle().IsOn(Nic.value("AdminStatus", Nic.value("Status", std::string())) != "Disabled" && Nic.value("AdminStatus", "Up") != "Down");
                this->m_UpdatingHostNicControls = false;
                this->HostNicVlanTextBox().Text(winrt::to_hstring(Nic.value("AccessVlanId", 0)));
                std::wstring Text;
                for (auto const& Field : {std::pair{"Switch", L"HostNicDetailSwitch"},
                    {"InterfaceAlias", L"HostNicDetailInterface"}, {"MacAddress", L"HostNicDetailMac"},
                    {"Status", L"HostNicDetailStatus"}})
                {
                    auto Value = Nic.value(Field.first, std::string());
                    if (!Value.empty()) Text += std::wstring(::GetSettingsString(Field.second).c_str()) + L": " + winrt::to_hstring(Value).c_str() + L"\n";
                }
                if (Nic.contains("Addresses"))
                    for (auto const& Address : Nic.at("Addresses"))
                        Text += std::wstring(winrt::to_hstring(Address.get<std::string>()).c_str()) + L"  ";
                this->HostNicSelectedDetails().Text(winrt::hstring(Text));
                auto SwitchId = Nic.value("SwitchId", std::string());
                auto Choices = this->HostNicSwitchComboBox().Items();
                for (uint32_t Index = 0; Index < Choices.Size(); ++Index)
                    if (winrt::to_string(winrt::unbox_value<winrt::hstring>(Choices.GetAt(Index).as<Item>().Tag())) == SwitchId)
                        this->HostNicSwitchComboBox().SelectedIndex(Index);
                break;
            }
        }
        catch (...) { this->HostNicSelectedDetails().Text(Mile::WinRT::ToHResultError().message()); }
        this->UpdateHostNicActions();
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::RunHostManagementOperation(
        winrt::hstring Action, std::string Arguments)
    {
        auto Lifetime = this->get_strong();
        winrt::apartment_context Foreground;
        using Json = nlohmann::json;
        using Item = winrt::Windows::UI::Xaml::Controls::ComboBoxItem;
        this->SectionHostManagement().IsEnabled(false);
        Json Result, List, Details, NetworkInventory;
        std::wstring ErrorText;
        try
        {
            co_await winrt::resume_background();
            auto Run = [Operations = this->m_HostOperations](winrt::hstring const& Command, Json const& Data) -> Json
            {
                return Json::parse(winrt::to_string(Operations->Manage(Command, winrt::to_hstring(Data.dump()))));
            };
            auto Data = Json::parse(Arguments);
            Result = Run(Action, Data);
            if (std::wstring_view(Action.c_str()).starts_with(L"HostNic")) NetworkInventory = Result;
            else if (std::wstring_view(Action.c_str()).starts_with(L"Switch") ||
                Action == L"HostSwitchRename" || Action == L"HostSwitchUplinks")
                NetworkInventory = Run(L"HostNicList", Json::object());
            if (Action == L"SwitchCreate" || Action == L"SwitchDelete" || Action == L"HostSwitchRename")
                List = Run(L"SwitchList", Json::object());
            else if (Action == L"CreatorRegister")
                List = Run(L"CreatorList", Json::object());
            else if (Action == L"FirewallConfigure" || Action == L"RuleCreate" ||
                Action == L"RuleEnable" || Action == L"RuleDisable" || Action == L"RuleDelete")
                Details = Run(L"FirewallInspect", Json{{"Id", Data.at("Id")}});
        }
        catch (...) { ErrorText = Mile::WinRT::ToHResultError().message().c_str(); }

        try
        {
            co_await Foreground;
            this->m_HostManagementRunning = false;
            this->SectionHostManagement().IsEnabled(true);
            this->UpdateHostNicActions();
            if (!ErrorText.empty())
            {
                this->SetOperationResult(L"HostManagementResult", winrt::to_hstring(Json{{"Success", false}, {"Operation", winrt::to_string(Action)},
                    {"Error", winrt::to_string(ErrorText)}}.dump(2)));
                co_return;
            }
            auto Fill = [](winrt::ComboBox const& Box, Json const& Items, char const* Key, std::string Preferred)
            {
                if (Preferred.empty() && Box.SelectedItem())
                    Preferred = winrt::to_string(winrt::unbox_value<winrt::hstring>(Box.SelectedItem().as<Item>().Tag()));
                Box.Items().Clear();
                int Selection = -1;
                for (auto const& Entry : Items)
                {
                    Item Value;
                    auto Id = Entry.at(Key).get<std::string>();
                    Value.Tag(winrt::box_value(winrt::to_hstring(Id)));
                    auto Name = Entry.value("Name", Id);
                    Value.Content(winrt::box_value(winrt::to_hstring(Name)));
                    winrt::Windows::UI::Xaml::Controls::ToolTipService::SetToolTip(Value, winrt::box_value(winrt::to_hstring(Id)));
                    if (Id == Preferred) Selection = static_cast<int>(Box.Items().Size());
                    winrt::AutomationProperties::SetAutomationId(Value, winrt::hstring(
                        std::wstring(winrt::AutomationProperties::GetAutomationId(Box).c_str()) + L"_" + winrt::to_hstring(Id).c_str()));
                    Box.Items().Append(Value);
                }
                if (Selection >= 0) Box.SelectedIndex(Selection);
                else if (Box.Items().Size()) Box.SelectedIndex(0);
            };
            if (Action == L"SwitchList" || Action == L"SwitchCreate" || Action == L"SwitchDelete" || Action == L"HostSwitchRename")
                Fill(this->ManagedSwitchesComboBox(), List.is_null() ? Result : List, "Id", "");
            else if (std::wstring_view(Action.c_str()).starts_with(L"HostNic"))
            {
                this->m_HostNicInventory = Result.at("Items").dump();
                auto HostSwitches = Json::array();
                for (auto const& Switch : Result.at("Switches"))
                    if (Switch.value("Type", std::string()) != "Private") HostSwitches.push_back(Switch);
                Fill(this->HostNicSwitchComboBox(), HostSwitches, "Id", "");
                Fill(this->HostNicsComboBox(), Result.at("Items"), "Id", "");
                this->UpdateHostNicSelection();
            }
            else if (Action == L"AdapterList")
            {
                Fill(this->PhysicalAdaptersComboBox(), Result, "Name", "");
                this->m_PhysicalAdapterInventory = Result.dump();
                this->PhysicalAdaptersListView().Items().Clear();
                for (auto const& Adapter : Result)
                {
                    winrt::Windows::UI::Xaml::Controls::ListViewItem Row;
                    auto Name = Adapter.at("Name").get<std::string>();
                    auto Id = Adapter.value("Id", Name);
                    Row.Content(winrt::box_value(winrt::to_hstring(Name) + L" — " + winrt::to_hstring(Adapter.value("Description", std::string()))));
                    Row.Tag(winrt::box_value(winrt::to_hstring(Id)));
                    winrt::AutomationProperties::SetAutomationId(Row, winrt::to_hstring("PhysicalAdapter_" + Id));
                    this->PhysicalAdaptersListView().Items().Append(Row);
                }
                this->UpdateHostSwitchForm();
            }
            else if (Action == L"CreatorList" || Action == L"CreatorRegister")
            {
                Fill(this->FirewallCreatorsComboBox(), List.is_null() ? Result : List, "Id",
                    Action == L"CreatorRegister" ? Result.at("Id").get<std::string>() : "");
                this->FirewallRulesComboBox().Items().Clear();
            }
            if (NetworkInventory.is_object() && NetworkInventory.contains("Switches") && NetworkInventory.contains("Items"))
            {
                this->m_HostSwitchInventory = NetworkInventory.at("Switches").dump();
                this->m_HostNicInventory = NetworkInventory.at("Items").dump();
                Fill(this->ManagedSwitchesComboBox(), NetworkInventory.at("Switches"), "Id", this->m_SelectedHostSwitchId);
                auto HostSwitches = Json::array();
                for (auto const& Switch : NetworkInventory.at("Switches"))
                    if (Switch.value("Type", std::string()) != "Private") HostSwitches.push_back(Switch);
                Fill(this->HostNicSwitchComboBox(), HostSwitches, "Id", this->m_SelectedHostSwitchId);
                Fill(this->HostNicsComboBox(), NetworkInventory.at("Items"), "Id", this->m_SelectedHostNicId);
                if (Action == L"SwitchCreate")
                    for (auto const& Switch : NetworkInventory.at("Switches"))
                        if (Switch.at("Name") == Result.value("Name", std::string())) this->m_SelectedNavigation = L"HostSwitch_" + std::wstring(winrt::to_hstring(Switch.at("Id").get<std::string>()).c_str());
                if (Action == L"HostNicCreate")
                    for (auto const& Nic : NetworkInventory.at("Items"))
                        if (Nic.at("Name") == Json::parse(Arguments).value("Name", std::string())) this->m_SelectedNavigation = L"HostNic_" + std::wstring(winrt::to_hstring(Nic.at("Id").get<std::string>()).c_str());
                if (Action == L"HostNicDelete") this->m_SelectedNavigation = L"HostSwitch_" + std::wstring(winrt::to_hstring(this->m_SelectedHostSwitchId).c_str());
                if (Action == L"SwitchDelete") this->m_SelectedNavigation = L"TabHostSwitches";
                this->RebuildNavigation();
            }
            if (Action == L"FirewallInspect") Details = Result;
            if (!Details.is_null())
            {
                Fill(this->FirewallRulesComboBox(), Details.at("Rules"), "Id", "");
                Result = Details;
            }
            if (Result.is_array())
                Result = Json{{"Items", std::move(Result)}};
            Result["Success"] = true;
            Result["Operation"] = winrt::to_string(Action);
            this->SetOperationResult(L"HostManagementResult", winrt::to_hstring(Result.dump(2)));
        }
        catch (...)
        {
            this->m_HostManagementRunning = false;
            try { this->SetOperationResult(L"HostManagementResult", Mile::WinRT::ToHResultError().message()); }
            catch (...) {}
        }
    }


    void VirtualMachineSettingsPage::HcnKindChanged(winrt::IInspectable const&,
        winrt::Windows::UI::Xaml::Controls::SelectionChangedEventArgs const&)
    {
        if (auto Box = this->HcnResourceComboBox())
        {
            Box.Items().Clear();
            Box.PlaceholderText(::GetSettingsString(L"HcnResourcesNotLoaded"));
        }
        if (auto Button = this->HcnModifyButton())
        {
            auto Selected = this->HcnKindComboBox().SelectedItem().try_as<winrt::Windows::UI::Xaml::Controls::ComboBoxItem>();
            Button.IsEnabled(!Selected || winrt::unbox_value<winrt::hstring>(Selected.Tag()) != L"Route");
        }
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::HcnResourceButtonClick(winrt::IInspectable const& Sender, winrt::RoutedEventArgs const&)
    {
        auto Lifetime = this->get_strong();
        if (this->m_HcnResourceRunning) co_return;
        using Json = nlohmann::json;
        using Item = winrt::Windows::UI::Xaml::Controls::ComboBoxItem;
        auto Selected = [](winrt::ComboBox const& Box)
        {
            if (!Box.SelectedItem()) throw winrt::hresult_invalid_argument(L"Select an item first.");
            return winrt::to_string(winrt::unbox_value<winrt::hstring>(Box.SelectedItem().as<Item>().Tag()));
        };
        try
        {
            auto Action = winrt::unbox_value<winrt::hstring>(
                Sender.as<winrt::Windows::UI::Xaml::Controls::Button>().Tag());
            Json Data = {{"Kind", Selected(this->HcnKindComboBox())}};
            if (Action != L"HcnList" && Action != L"HcnCreate")
                Data["Id"] = Selected(this->HcnResourceComboBox());
            if (Action == L"HcnCreate")
            {
                Data["Name"] = winrt::to_string(this->HcnNameTextBox().Text());
                Data["NetworkId"] = winrt::to_string(this->HcnNetworkIdTextBox().Text());
            }
            if (Action == L"HcnCreate" || Action == L"HcnModify")
            {
                if (this->HcnExpertCheckBox().IsChecked().Value())
                    Data["Settings"] = this->m_HcnEditor->Read();
                else
                {
                    auto Kind = Data.at("Kind").get<std::string>();
                    Json Settings = {{"SchemaVersion", {{"Major", 2}, {"Minor", 0}}}};
                    auto References = [&]()
                    {
                        Json Ids = Json::array();
                        for (auto const& Entry : this->HcnEndpointReferencesList().SelectedItems())
                            Ids.push_back(winrt::to_string(winrt::unbox_value<winrt::hstring>(
                                Entry.as<winrt::Windows::UI::Xaml::Controls::ListViewItem>().Tag())));
                        if (Ids.empty()) throw winrt::hresult_invalid_argument(::GetSettingsString(L"HcnSelectReferences"));
                        return Ids;
                    };
                    auto Address = [](winrt::TextBox const& Input)
                    {
                        auto Value = winrt::to_string(Input.Text());
                        std::uint32_t AddressValue = 0;
                        if (!::ParseIpv4(Value, AddressValue))
                            throw winrt::hresult_invalid_argument(::GetSettingsString(L"HcnInvalidAddress"));
                        return Value;
                    };
                    auto Port = [](winrt::TextBox const& Input)
                    {
                        auto Value = winrt::to_string(Input.Text());
                        unsigned int PortValue = 0;
                        auto Parsed = std::from_chars(Value.data(), Value.data() + Value.size(), PortValue);
                        if (Parsed.ec != std::errc() || Parsed.ptr != Value.data() + Value.size() ||
                            PortValue < 1 || PortValue > 65535)
                            throw winrt::hresult_invalid_argument(::GetSettingsString(L"HcnInvalidPort"));
                        return PortValue;
                    };
                    if (Kind == "Network" && Action == L"HcnCreate")
                    {
                        Settings["Type"] = "ICS";
                        Settings["IsolateSwitch"] = true;
                        Settings["Flags"] = ::NanaBox::HcnNetworkFlags::EnableDns | ::NanaBox::HcnNetworkFlags::EnableDhcp;
                    }
                    else if (Kind == "Endpoint" && Action == L"HcnCreate")
                    {
                        if (!this->HcnParentNetworkComboBox().SelectedItem())
                            throw winrt::hresult_invalid_argument(::GetSettingsString(L"HcnSelectParentNetwork"));
                        Data["NetworkId"] = Selected(this->HcnParentNetworkComboBox());
                    }
                    else if (Kind == "Namespace" && Action == L"HcnCreate")
                        Settings["Type"] = Selected(this->HcnNamespaceTypeComboBox());
                    else if (Kind == "Namespace" && Action == L"HcnModify")
                    {
                        auto Ids = References();
                        if (Ids.size() != 1) throw winrt::hresult_invalid_argument(::GetSettingsString(L"HcnSelectNamespaceEndpoint"));
                        Settings = {{"ResourceType", "Endpoint"}, {"RequestType", Selected(this->HcnNamespaceActionComboBox())},
                            {"Settings", {{"EndpointId", Ids[0]}}}};
                    }
                    else if (Kind == "LoadBalancer")
                    {
                        Settings["HostComputeEndpoints"] = References();
                        Settings["FrontendVIPs"] = Json::array({Address(this->HcnFrontendIpTextBox())});
                        Settings["PortMappings"] = Json::array({{
                            {"Protocol", this->HcnProtocolComboBox().SelectedIndex() == 1 ? 17 : 6},
                            {"ExternalPort", Port(this->HcnExternalPortTextBox())},
                            {"InternalPort", Port(this->HcnInternalPortTextBox())}}});
                    }
                    else if (Kind == "Route" && Action == L"HcnCreate")
                    {
                        auto Destination = winrt::to_string(this->HcnDestinationTextBox().Text());
                        auto Slash = Destination.find('/');
                        std::uint32_t NetworkAddress = 0;
                        unsigned int Prefix = 0;
                        if (Slash == std::string::npos || !::ParseIpv4(std::string_view(Destination).substr(0, Slash), NetworkAddress))
                            throw winrt::hresult_invalid_argument(::GetSettingsString(L"InvalidIpv4Subnet"));
                        auto PrefixEnd = Destination.data() + Destination.size();
                        auto ParsedPrefix = std::from_chars(Destination.data() + Slash + 1, PrefixEnd, Prefix);
                        if (ParsedPrefix.ec != std::errc() || ParsedPrefix.ptr != PrefixEnd || Prefix > 32 ||
                            (Prefix == 0 ? NetworkAddress != 0 : (NetworkAddress & ~(0xffffffffu << (32 - Prefix))) != 0))
                            throw winrt::hresult_invalid_argument(::GetSettingsString(L"InvalidIpv4Subnet"));
                        Settings["HostComputeEndpoints"] = References();
                        Settings["Setting"] = Json::array({{
                            {"DestinationPrefix", Destination}, {"NextHop", Address(this->HcnNextHopTextBox())},
                            {"NeedEncap", this->HcnEncapsulationCheckBox().IsChecked().Value()}}});
                    }
                    else throw winrt::hresult_invalid_argument(::GetSettingsString(L"HcnExpertRequired"));
                    Data["Settings"] = std::move(Settings);
                }
            }
            if ((Action == L"HcnModify" || Action == L"HcnDelete") &&
                (co_await ::ShowModernMessageBoxAsync(this->m_WindowHandle, ::GetSettingsString(L"HostManagementConfirm").c_str(),
                    L"NanaBox", MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2)) != IDYES) co_return;
            this->m_HcnResourceRunning = true;
            this->HcnKindComboBox().IsEnabled(false);
            this->SetOperationResult(L"HcnResultTextBox", ::GetSettingsString(L"DiskOperationRunning"));
            this->RunHcnResourceOperation(Action, Data.dump());
        }
        catch (...)
        {
            this->m_HcnResourceRunning = false;
            this->HcnKindComboBox().IsEnabled(true);
            this->SetOperationResult(L"HcnResultTextBox", Mile::WinRT::ToHResultError().message());
        }
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::RunHcnResourceOperation(
        winrt::hstring Action, std::string Arguments)
    {
        auto Lifetime = this->get_strong();
        winrt::apartment_context Foreground;
        using Json = nlohmann::json;
        Json Result, Items, ParentNetworks, EndpointReferences;
        std::wstring ErrorText;
        try
        {
            co_await winrt::resume_background();
            auto Data = Json::parse(Arguments);
            auto Run = [Operations = this->m_HostOperations](winrt::hstring const& Command, Json const& Request)
            {
                return Json::parse(winrt::to_string(Operations->Manage(Command, winrt::to_hstring(Request.dump()))));
            };
            Result = Run(Action, Data);
            if (Action == L"HcnList")
            {
                Items = Result.at("Items");
                auto Kind = Data.at("Kind").get<std::string>();
                try
                {
                    if (Kind == "Endpoint")
                        ParentNetworks = Run(L"HcnList", Json{{"Kind", "Network"}}).at("Items");
                    if (Kind == "Namespace" || Kind == "LoadBalancer" || Kind == "Route")
                        EndpointReferences = Run(L"HcnList", Json{{"Kind", "Endpoint"}}).at("Items");
                }
                catch (...) { Result["ReferenceRefreshError"] = winrt::to_string(Mile::WinRT::ToHResultError().message()); }
            }
            else if (Action != L"HcnInspect")
            {
                try { Items = Run(L"HcnList", Json{{"Kind", Data.at("Kind")}}).at("Items"); }
                catch (...) { Result["RefreshError"] = winrt::to_string(Mile::WinRT::ToHResultError().message()); }
            }
        }
        catch (...) { ErrorText = Mile::WinRT::ToHResultError().message().c_str(); }
        co_await Foreground;
        this->m_HcnResourceRunning = false;
        this->HcnKindComboBox().IsEnabled(true);
        try
        {
            if (!ErrorText.empty())
                Result = {{"Success", false}, {"Error", winrt::to_string(ErrorText)}};
            else
            {
                Result["Success"] = true;
                if (ParentNetworks.is_array())
                {
                    auto ParentChoice = this->HcnParentNetworkComboBox();
                    ParentChoice.Items().Clear();
                    for (auto const& Parent : ParentNetworks)
                        if (Parent.value("Managed", false))
                            ::AddPickerItem(ParentChoice, winrt::to_hstring(Parent.at("Name").get<std::string>()),
                                winrt::to_hstring(Parent.at("Id").get<std::string>()));
                    if (ParentChoice.Items().Size()) ParentChoice.SelectedIndex(0);
                }
                if (EndpointReferences.is_array())
                {
                    auto ReferenceList = this->HcnEndpointReferencesList();
                    ReferenceList.Items().Clear();
                    for (auto const& Reference : EndpointReferences)
                    {
                        if (!Reference.value("Managed", false)) continue;
                        winrt::Windows::UI::Xaml::Controls::ListViewItem ReferenceItem;
                        ReferenceItem.Content(winrt::box_value(winrt::to_hstring(Reference.at("Name").get<std::string>())));
                        ReferenceItem.Tag(winrt::box_value(winrt::to_hstring(Reference.at("Id").get<std::string>())));
                        winrt::AutomationProperties::SetAutomationId(ReferenceItem, L"HcnEndpointReference");
                        ReferenceList.Items().Append(ReferenceItem);
                    }
                }
                if (Items.is_array())
                {
                    auto Box = this->HcnResourceComboBox();
                    Box.Items().Clear();
                    int Selection = -1;
                    for (auto const& Entry : Items)
                    {
                        auto Id = Entry.at("Id").get<std::string>();
                        winrt::Windows::UI::Xaml::Controls::ComboBoxItem Item;
                        Item.Tag(winrt::box_value(winrt::to_hstring(Id)));
                        Item.Content(winrt::box_value(winrt::to_hstring(Entry.at("Name").get<std::string>() + " (" + Id + ")")));
                        if (Result.value("Id", std::string()) == Id) Selection = static_cast<int>(Box.Items().Size());
                        winrt::AutomationProperties::SetAutomationId(Item, winrt::hstring(
                            std::wstring(winrt::AutomationProperties::GetAutomationId(Box).c_str()) + L"_" + winrt::to_hstring(Id).c_str()));
                        Box.Items().Append(Item);
                    }
                    if (Selection >= 0) Box.SelectedIndex(Selection);
                    else if (Box.Items().Size()) Box.SelectedIndex(0);
                    Box.PlaceholderText(Box.Items().Size() ? winrt::hstring()
                        : ::GetSettingsString(L"HcnResourcesEmpty"));
                }
            }
            Result["Operation"] = winrt::to_string(Action);
            this->SetOperationResult(L"HcnResultTextBox", winrt::to_hstring(Result.dump(2)));
        }
        catch (...) { this->SetOperationResult(L"HcnResultTextBox", Mile::WinRT::ToHResultError().message()); }
    }

    void VirtualMachineSettingsPage::VmmsSelectionChanged(winrt::IInspectable const&,
        winrt::Windows::UI::Xaml::Controls::SelectionChangedEventArgs const&)
    {
        if (auto Box = this->VmmsCheckpointsComboBox())
        {
            Box.Items().Clear();
            ::NanaBox::UpdateVmmsCheckpointTree(Box, nlohmann::json::array());
        }
        if (auto Box = this->VmmsDevicesComboBox()) Box.Items().Clear();
        if (auto Box = this->VmmsDeviceSwitchComboBox()) Box.Items().Clear();
        if (auto Box = this->VmmsGpuSourceComboBox()) Box.Items().Clear();
        if (auto Box = this->VmmsPhysicalDisksComboBox()) Box.Items().Clear();
        if (auto Box = this->VmmsAssignableDevicesComboBox()) Box.Items().Clear();
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::VmmsButtonClick(winrt::IInspectable const& Sender, winrt::RoutedEventArgs const&)
    {
        auto Lifetime = this->get_strong();
        if (this->m_VmmsRunning) co_return;
        using Json = nlohmann::json;
        using Item = winrt::Windows::UI::Xaml::Controls::ComboBoxItem;
        auto Selected = [](winrt::ComboBox const& Box) -> std::string
        {
            if (!Box.SelectedItem()) throw winrt::hresult_invalid_argument(L"Select an item first.");
            return winrt::to_string(winrt::unbox_value<winrt::hstring>(Box.SelectedItem().as<Item>().Tag()));
        };
        auto Number = [](winrt::TextBox const& Box, std::uint64_t Minimum, std::uint64_t Maximum)
        {
            auto Text = winrt::to_string(Box.Text());
            std::uint64_t Value = 0;
            auto Parsed = std::from_chars(Text.data(), Text.data() + Text.size(), Value);
            if (Parsed.ec != std::errc() || Parsed.ptr != Text.data() + Text.size() ||
                Value < Minimum || Value > Maximum) throw winrt::hresult_invalid_argument(L"Invalid numeric value.");
            return Value;
        };
        try
        {
            auto Action = winrt::unbox_value<winrt::hstring>(
                Sender.as<winrt::Windows::UI::Xaml::Controls::Button>().Tag());
            std::wstring Confirmation;
            Json Data = Json::object();
            if (Action == L"Execute")
            {
                Action = winrt::to_hstring(Selected(this->VmmsActionComboBox()));
                Confirmation = winrt::unbox_value<winrt::hstring>(this->VmmsActionComboBox().SelectedItem().as<Item>().Content()).c_str();
                if (Action == L"VmmsCreate")
                {
                    Data["Name"] = winrt::to_string(this->VmmsNameTextBox().Text());
                    Data["Generation"] = this->VmmsGenerationComboBox().SelectedIndex() + 1;
                    Data["MemoryMiB"] = Number(this->VmmsMemoryTextBox(), 32, 16777216);
                    Data["Path"] = winrt::to_string(this->VmmsPathTextBox().Text());
                    Confirmation += L"\n" + std::wstring(this->VmmsNameTextBox().Text().c_str());
                }
                else if (Action == L"VmmsImportRegister" || Action == L"VmmsImportCopy")
                {
                    Data["Path"] = winrt::to_string(this->VmmsPathTextBox().Text());
                    Data["Destination"] = winrt::to_string(this->VmmsDestinationTextBox().Text());
                    Confirmation += L"\n" + std::wstring(this->VmmsPathTextBox().Text().c_str());
                    if (Action == L"VmmsImportCopy")
                        Confirmation += L"\n" + std::wstring(this->VmmsDestinationTextBox().Text().c_str());
                }
                else
                {
                    Data["Id"] = Selected(this->VmmsMachinesComboBox());
                    Confirmation += L"\n" + std::wstring(winrt::unbox_value<winrt::hstring>(this->VmmsMachinesComboBox().SelectedItem().as<Item>().Content()).c_str());
                    if (Action == L"VmmsRename" || Action == L"VmmsCheckpointCreate")
                    {
                        Data["Name"] = winrt::to_string(this->VmmsNameTextBox().Text());
                        Confirmation += L"\n" + std::wstring(this->VmmsNameTextBox().Text().c_str());
                    }
                    else if (Action == L"VmmsAutomaticActions")
                    {
                        Data["StartAction"] = Selected(this->VmmsAutomaticStartComboBox());
                        Data["StopAction"] = Selected(this->VmmsAutomaticStopComboBox());
                        Data["Delay"] = Number(this->VmmsAutomaticDelayTextBox(), 0, 2147483647);
                        Confirmation += ::DescribeVmmsParameters(this, Action);
                    }
                    else if (Action == L"VmmsCheckpointPolicy")
                    {
                        Data["Type"] = Selected(this->VmmsCheckpointTypeComboBox());
                        Data["Enabled"] = this->VmmsAutomaticCheckpointsCheckBox().IsChecked().Value();
                        if (Data["Type"] == "Disabled" && Data["Enabled"] == true)
                            throw winrt::hresult_invalid_argument(L"Automatic checkpoints require checkpoints to be enabled.");
                        Confirmation += ::DescribeVmmsParameters(this, Action);
                    }
                    else if (Action == L"VmmsTpmDisable" || Action == L"VmmsDeleteSavedState")
                    {
                        Confirmation += Action == L"VmmsTpmDisable"
                            ? L"\nEnsure that guest encryption recovery keys are available before disabling TPM."
                            : L"\nThe saved execution state will be discarded.";
                    }
                    else if (Action == L"VmmsCheckpointRestore" || Action == L"VmmsCheckpointRemove" || Action == L"VmmsCheckpointRemoveTree" ||
                        Action == L"VmmsCheckpointRename" || Action == L"VmmsCheckpointExport")
                    {
                        Data["CheckpointId"] = Selected(this->VmmsCheckpointsComboBox());
                        Confirmation += L"\n" + std::wstring(winrt::unbox_value<winrt::hstring>(this->VmmsCheckpointsComboBox().SelectedItem().as<Item>().Content()).c_str());
                        if (Action == L"VmmsCheckpointRemoveTree")
                            Confirmation += L"\n\n" + std::wstring(::GetSettingsString(L"VmmsCheckpointRemoveTreeWarning").c_str());
                        if (Action == L"VmmsCheckpointRename")
                        {
                            Data["Name"] = winrt::to_string(this->VmmsNameTextBox().Text());
                            Confirmation += L"\n" + std::wstring(this->VmmsNameTextBox().Text().c_str());
                        }
                        else if (Action == L"VmmsCheckpointExport")
                        {
                            Data["Path"] = winrt::to_string(this->VmmsPathTextBox().Text());
                            Confirmation += L"\n" + std::wstring(this->VmmsPathTextBox().Text().c_str());
                        }
                    }
                    else if (Action == L"VmmsExport" || Action == L"VmmsMoveStorage")
                    {
                        Data["Path"] = winrt::to_string(this->VmmsPathTextBox().Text());
                        Confirmation += L"\n" + std::wstring(this->VmmsPathTextBox().Text().c_str());
                    }
                    else if (Action == L"VmmsSetProcessor")
                    {
                        Data["Count"] = Number(this->VmmsProcessorTextBox(), 1, 2048);
                        Confirmation += L"\n" + std::wstring(this->VmmsProcessorTextBox().Text().c_str());
                    }
                    else if (Action == L"VmmsDynamicMemory")
                    {
                        Data["MinimumMiB"] = Number(this->VmmsMinimumMemoryTextBox(), 32, 16777216);
                        Data["MemoryMiB"] = Number(this->VmmsMemoryTextBox(), 32, 16777216);
                        Data["MaximumMiB"] = Number(this->VmmsMaximumMemoryTextBox(), 32, 16777216);
                        Data["Buffer"] = Number(this->VmmsMemoryBufferTextBox(), 5, 2000);
                        Data["Priority"] = Number(this->VmmsMemoryPriorityTextBox(), 0, 100);
                        if (Data["MinimumMiB"] > Data["MemoryMiB"] || Data["MemoryMiB"] > Data["MaximumMiB"])
                            throw winrt::hresult_invalid_argument(L"Invalid dynamic memory range.");
                        Confirmation += ::DescribeVmmsParameters(this, Action);
                    }
                    else if (Action == L"VmmsMigrate" || Action == L"VmmsReplicationEnable")
                    {
                        Data["Host"] = winrt::to_string(this->VmmsRemoteHostTextBox().Text());
                        if (Data["Host"].get<std::string>().empty()) throw winrt::hresult_invalid_argument(L"Specify a destination host.");
                        if (Action == L"VmmsMigrate")
                            Data["Path"] = winrt::to_string(this->VmmsRemotePathTextBox().Text());
                        else
                        {
                            Data["Port"] = Number(this->VmmsReplicaPortTextBox(), 1, 65535);
                            Data["Frequency"] = std::stoul(Selected(this->VmmsReplicaFrequencyComboBox()));
                            if (Data["Frequency"] != 30 && Data["Frequency"] != 300 && Data["Frequency"] != 900)
                                throw winrt::hresult_invalid_argument(L"Replication interval must be 30, 300 or 900 seconds.");
                            Data["RecoveryHistory"] = Number(this->VmmsReplicaHistoryTextBox(), 0, 24);
                            Data["Authentication"] = Selected(this->VmmsReplicaAuthComboBox());
                            Data["Thumbprint"] = winrt::to_string(this->VmmsReplicaCertificateTextBox().Text());
                            Data["Compression"] = this->VmmsReplicaCompressionCheckBox().IsChecked().Value();
                        }
                        Confirmation += ::DescribeVmmsParameters(this, Action);
                    }
                    else if (Action == L"VmmsNumaProcessor" || Action == L"VmmsNumaMemory")
                    {
                        if (Action == L"VmmsNumaProcessor")
                        {
                            Data["MaximumCountPerNumaNode"] = Number(this->VmmsNumaProcessorsTextBox(), 1, 2048);
                            Data["MaximumCountPerNumaSocket"] = Number(this->VmmsNumaSocketsTextBox(), 1, 2048);
                        }
                        else Data["MemoryMiB"] = Number(this->VmmsNumaMemoryTextBox(), 32, 16777216);
                        Confirmation += ::DescribeVmmsParameters(this, Action);
                    }
                    else if (Action == L"VmmsCpuPolicy")
                    {
                        Data["Reserve"] = Number(this->VmmsCpuReserveTextBox(), 0, 100);
                        Data["Maximum"] = Number(this->VmmsCpuMaximumTextBox(), 0, 100);
                        Data["Weight"] = Number(this->VmmsCpuWeightTextBox(), 1, 10000);
                        Data["Nested"] = this->VmmsCpuNestedCheckBox().IsChecked().Value();
                        if (Data["Reserve"] > Data["Maximum"]) throw winrt::hresult_invalid_argument(L"CPU reserve exceeds maximum.");
                        Confirmation += ::DescribeVmmsParameters(this, Action);
                    }
                    else if (Action == L"VmmsGpuAdd" || Action == L"VmmsGpuRemove" || Action == L"VmmsGpuQuotas")
                    {
                        if (Action == L"VmmsGpuAdd") Data["GpuId"] = Selected(this->VmmsGpuSourceComboBox());
                        else Data["DeviceId"] = Selected(this->VmmsDevicesComboBox());
                        if (Action != L"VmmsGpuRemove")
                        {
                            Json Quotas = Json::object();
                            auto SetQuota = [&](char const* Key, winrt::TextBox const& Box)
                            {
                                if (!Box.Text().empty()) Quotas[Key] = std::to_string(Number(Box, 1, UINT64_MAX));
                            };
                            SetQuota("MinPartitionVRAM", this->VmmsGpuMinVRAMTextBox());
                            SetQuota("OptimalPartitionVRAM", this->VmmsGpuOptimalVRAMTextBox());
                            SetQuota("MaxPartitionVRAM", this->VmmsGpuMaxVRAMTextBox());
                            SetQuota("MinPartitionEncode", this->VmmsGpuMinEncodeTextBox());
                            SetQuota("OptimalPartitionEncode", this->VmmsGpuOptimalEncodeTextBox());
                            SetQuota("MaxPartitionEncode", this->VmmsGpuMaxEncodeTextBox());
                            SetQuota("MinPartitionDecode", this->VmmsGpuMinDecodeTextBox());
                            SetQuota("OptimalPartitionDecode", this->VmmsGpuOptimalDecodeTextBox());
                            SetQuota("MaxPartitionDecode", this->VmmsGpuMaxDecodeTextBox());
                            SetQuota("MinPartitionCompute", this->VmmsGpuMinComputeTextBox());
                            SetQuota("OptimalPartitionCompute", this->VmmsGpuOptimalComputeTextBox());
                            SetQuota("MaxPartitionCompute", this->VmmsGpuMaxComputeTextBox());
                            if (Action == L"VmmsGpuQuotas" && Quotas.empty())
                                throw winrt::hresult_invalid_argument(L"Specify at least one GPU quota to change.");
                            Data["Quotas"] = std::move(Quotas);
                        }
                        Confirmation += ::DescribeVmmsParameters(this, Action);
                    }
                    else if (Action == L"VmmsPhysicalDiskAttach" || Action == L"VmmsDdaAttach")
                    {
                        if (Action == L"VmmsPhysicalDiskAttach")
                        {
                            Data["DiskUniqueId"] = Selected(this->VmmsPhysicalDisksComboBox());
                            Data["ControllerType"] = Selected(this->VmmsControllerTypeComboBox());
                            Data["ControllerNumber"] = Number(this->VmmsControllerNumberTextBox(), 0, 3);
                            Data["ControllerLocation"] = Number(this->VmmsControllerLocationTextBox(), 0, 63);
                        }
                        else Data["LocationPath"] = Selected(this->VmmsAssignableDevicesComboBox());
                        Confirmation += ::DescribeVmmsParameters(this, Action);
                    }
                    else if (Action == L"VmmsDdaRemove")
                    {
                        Data["DeviceId"] = Selected(this->VmmsDevicesComboBox());
                        Confirmation += ::DescribeVmmsParameters(this, Action);
                    }
                    else if (Action == L"VmmsDiskAttach" || Action == L"VmmsDvdAdd" || Action == L"VmmsNicAdd" || Action == L"VmmsSecureBoot")
                    {
                        if (Action == L"VmmsNicAdd")
                            Data["Name"] = winrt::to_string(this->VmmsDeviceNameTextBox().Text());
                        else if (Action == L"VmmsSecureBoot")
                        {
                            Data["Enabled"] = this->VmmsSecureBootCheckBox().IsChecked().Value();
                            Data["Template"] = Selected(this->VmmsSecureBootTemplateComboBox());
                        }
                        else
                        {
                            Data["Path"] = winrt::to_string(this->VmmsDevicePathTextBox().Text());
                            Data["ControllerType"] = Selected(this->VmmsControllerTypeComboBox());
                            Data["ControllerNumber"] = Number(this->VmmsControllerNumberTextBox(), 0, 3);
                            Data["ControllerLocation"] = Number(this->VmmsControllerLocationTextBox(), 0, 63);
                            if (Action == L"VmmsDiskAttach" && Data["Path"].get<std::string>().empty())
                                throw winrt::hresult_invalid_argument(L"Choose a virtual disk file.");
                        }
                        Confirmation += ::DescribeVmmsParameters(this, Action);
                    }
                    else if (Action == L"VmmsDiskDetach" || Action == L"VmmsDiskQoS" ||
                        Action == L"VmmsDvdMount" || Action == L"VmmsDvdRemove" ||
                        Action == L"VmmsNicRemove" || Action == L"VmmsNicRename" || Action == L"VmmsNicConnect" ||
                        Action == L"VmmsNicDisconnect" || Action == L"VmmsNicMac" ||
                        Action == L"VmmsNicVlan" || Action == L"VmmsNicGuard" || Action == L"VmmsIntegration")
                    {
                        Data["DeviceId"] = Selected(this->VmmsDevicesComboBox());
                        if (Action == L"VmmsNicRename")
                        {
                            auto Name = this->VmmsDeviceNameTextBox().Text();
                            if (Name.empty()) throw winrt::hresult_invalid_argument(::GetSettingsString(L"NetworkAdapterNameLabel"));
                            Data["Name"] = winrt::to_string(Name);
                        }
                        else if (Action == L"VmmsDiskQoS")
                        {
                            Data["MinimumIOPS"] = Number(this->VmmsDiskMinIopsTextBox(), 0, UINT64_MAX);
                            Data["MaximumIOPS"] = Number(this->VmmsDiskMaxIopsTextBox(), 0, UINT64_MAX);
                        }
                        else if (Action == L"VmmsDvdMount")
                            Data["Path"] = winrt::to_string(this->VmmsDevicePathTextBox().Text());
                        else if (Action == L"VmmsNicConnect")
                            Data["SwitchId"] = Selected(this->VmmsDeviceSwitchComboBox());
                        else if (Action == L"VmmsNicMac")
                            Data["Mac"] = winrt::to_string(this->VmmsNicMacTextBox().Text());
                        else if (Action == L"VmmsNicVlan")
                            Data["Vlan"] = Number(this->VmmsNicVlanTextBox(), 0, 4094);
                        else if (Action == L"VmmsNicGuard")
                        {
                            Data["DhcpGuard"] = this->VmmsNicDhcpGuardCheckBox().IsChecked().Value();
                            Data["RouterGuard"] = this->VmmsNicRouterGuardCheckBox().IsChecked().Value();
                            Data["Spoofing"] = this->VmmsNicSpoofCheckBox().IsChecked().Value();
                        }
                        else if (Action == L"VmmsIntegration")
                            Data["Enabled"] = this->VmmsIntegrationEnabledCheckBox().IsChecked().Value();
                        Confirmation += L"\n" + std::wstring(winrt::unbox_value<winrt::hstring>(this->VmmsDevicesComboBox().SelectedItem().as<Item>().Content()).c_str());
                        Confirmation += ::DescribeVmmsParameters(this, Action);
                    }
                    else if (Action == L"VmmsSetMemory" || Action == L"VmmsStaticMemory")
                    {
                        Data["MemoryMiB"] = Number(this->VmmsMemoryTextBox(), 32, 16777216);
                        Confirmation += L"\n" + std::wstring(this->VmmsMemoryTextBox().Text().c_str()) + L" MiB";
                    }
                }
                Confirmation += L"\n\n" + std::wstring(::GetSettingsString(L"HostManagementConfirm").c_str());
                if ((co_await ::ShowModernMessageBoxAsync(this->m_WindowHandle, Confirmation.c_str(), L"NanaBox",
                    MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2)) != IDYES) co_return;
            }
            else if (Action == L"VmmsInspect") Data["Id"] = Selected(this->VmmsMachinesComboBox());
            else if (Action == L"HcsServiceProperties" || Action == L"HcsSystemProperties")
            {
                if (Action == L"HcsSystemProperties") Data["Id"] = Selected(this->HcsSystemsComboBox());
                Data["Query"] = Json::object();
                if (this->HcsQueryExpertCheckBox().IsChecked().Value())
                {
                    Data["Query"] = this->m_QueryEditor->Read();
                }
                else if (this->HcsQueryModeComboBox().SelectedIndex() > 0)
                    Data["Query"]["PropertyTypes"] = Json::array({Selected(this->HcsQueryModeComboBox())});
                if (!Data["Query"].is_object())
                    throw winrt::hresult_invalid_argument(L"Property query must be a JSON object.");
            }
            else if (Action != L"VmmsList" && Action != L"HcsInventory") throw winrt::hresult_invalid_argument();
            this->m_VmmsRunning = true;
            this->VmmsForm().IsEnabled(false);
            this->SetOperationResult(L"VmmsResultTextBox", ::GetSettingsString(L"DiskOperationRunning"));
            this->RunVmmsOperation(Action, Data.dump());
        }
        catch (...)
        {
            this->m_VmmsRunning = false;
            this->VmmsForm().IsEnabled(true);
            this->SetOperationResult(L"VmmsResultTextBox", winrt::to_hstring(Json{{"Success", false},
                {"Error", winrt::to_string(Mile::WinRT::ToHResultError().message())}}.dump(2)));
        }
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::RunVmmsOperation(winrt::hstring Action, std::string Arguments)
    {
        auto Lifetime = this->get_strong();
        winrt::apartment_context Foreground;
        using Json = nlohmann::json;
        using Item = winrt::Windows::UI::Xaml::Controls::ComboBoxItem;
        Json Result;
        try
        {
            co_await winrt::resume_background();
            Result = Json::parse(winrt::to_string(this->m_HostOperations->Manage(Action, winrt::to_hstring(Arguments))));
        }
        catch (...)
        {
            Result = {{"Success", false}, {"Error", winrt::to_string(Mile::WinRT::ToHResultError().message())}};
        }
        try
        {
            co_await Foreground;
            this->m_VmmsRunning = false;
            this->VmmsForm().IsEnabled(true);
            if (Action == L"HcsInventory" && Result.value("Success", true))
            {
                auto Box = this->HcsSystemsComboBox();
                Box.Items().Clear();
                for (auto const& Entry : Result.at("Items"))
                {
                    auto Id = Entry.at("Id").get<std::string>();
                    Item Value;
                    Value.Tag(winrt::box_value(winrt::to_hstring(Id)));
                    Value.Content(winrt::box_value(winrt::to_hstring(Id + " - " +
                        Entry.value("SystemType", std::string()) + " - " + Entry.value("State", std::string()))));
                    winrt::AutomationProperties::SetAutomationId(Value, winrt::hstring(
                        std::wstring(winrt::AutomationProperties::GetAutomationId(Box).c_str()) + L"_" + winrt::to_hstring(Id).c_str()));
                    Box.Items().Append(Value);
                }
                if (Box.Items().Size()) Box.SelectedIndex(0);
            }
            else if (std::wstring_view(Action.c_str()).starts_with(L"Vmms") && Result.value("Success", true))
            {
                auto Fill = [](winrt::ComboBox const& Box, Json const& Items, std::string const& Preferred)
                {
                    Box.Items().Clear();
                    int Selection = -1;
                    for (auto const& Entry : Items)
                    {
                        auto Id = Entry.at("Id").get<std::string>();
                        auto Name = Entry.at("Name").get<std::string>();
                        Item Value;
                        Value.Tag(winrt::box_value(winrt::to_hstring(Id)));
                        auto State = Entry.value("State", std::string());
                        Value.Content(winrt::box_value(winrt::to_hstring(Name + " (" + Id + ")" + (State.empty() ? "" : " - " + State))));
                        if (Id == Preferred) Selection = static_cast<int>(Box.Items().Size());
                        winrt::AutomationProperties::SetAutomationId(Value, winrt::hstring(
                            std::wstring(winrt::AutomationProperties::GetAutomationId(Box).c_str()) + L"_" + winrt::to_hstring(Id).c_str()));
                        Box.Items().Append(Value);
                    }
                    if (Selection >= 0) Box.SelectedIndex(Selection);
                    else if (Box.Items().Size()) Box.SelectedIndex(0);
                };
                std::string Preferred;
                if (Result.contains("SelectedId") && Result.at("SelectedId").is_string())
                    Preferred = Result.at("SelectedId").get<std::string>();
                else if (this->VmmsMachinesComboBox().SelectedItem())
                    Preferred = winrt::to_string(winrt::unbox_value<winrt::hstring>(
                        this->VmmsMachinesComboBox().SelectedItem().as<Item>().Tag()));
                Fill(this->VmmsMachinesComboBox(), Result.at("Items"), Preferred);
                if (Result.contains("Details") && Result.at("Details").is_object())
                {
                    auto const& Details = Result.at("Details");
                    Fill(this->VmmsCheckpointsComboBox(), Details.at("Checkpoints"), "");
                    ::NanaBox::UpdateVmmsCheckpointTree(this->VmmsCheckpointsComboBox(), Details.at("Checkpoints"));
                    auto Devices = Details.value("Devices", Json::array());
                    Fill(this->VmmsDevicesComboBox(), Devices, "");
                    Fill(this->VmmsDeviceSwitchComboBox(), Details.value("Switches", Json::array()), "");
                    auto Sources = Details.value("PartitionableGpus", Json::array());
                    for (auto& Source : Sources)
                        if (Source.at("Id") == "auto") Source["Name"] = winrt::to_string(::GetSettingsString(L"VmmsGpuAutomatic"));
                    Fill(this->VmmsGpuSourceComboBox(), Sources, "auto");
                    Fill(this->VmmsPhysicalDisksComboBox(), Details.value("PhysicalDisks", Json::array()), "");
                    Fill(this->VmmsAssignableDevicesComboBox(), Details.value("AssignableDevices", Json::array()), "");
                }
            }
            if (!Result.contains("Success")) Result["Success"] = true;
            Result["Operation"] = winrt::to_string(Action);
            this->SetOperationResult(L"VmmsResultTextBox", winrt::to_hstring(Result.dump(2)));
        }
        catch (...)
        {
            this->m_VmmsRunning = false;
            try
            {
                this->VmmsForm().IsEnabled(true);
                this->SetOperationResult(L"VmmsResultTextBox", Mile::WinRT::ToHResultError().message());
            }
            catch (...) {}
        }
    }

    void VirtualMachineSettingsPage::DiskManagerButtonClick(winrt::IInspectable const& Sender, winrt::RoutedEventArgs const&)
    {
        if (this->m_DiskOperationRunning) return;
        try
        {
            auto Action = winrt::unbox_value<winrt::hstring>(
                Sender.as<winrt::Windows::UI::Xaml::Controls::Button>().Tag());
            if (Action == L"Browse")
            {
                COMDLG_FILTERSPEC Types[] = {{L"Virtual disks (*.vhd;*.vhdx)", L"*.vhd;*.vhdx"}};
                LPWSTR Raw = nullptr;
                HRESULT Hr = ::ShowFileDialog(this->m_WindowHandle, FALSE, ARRAYSIZE(Types), Types,
                    nullptr, nullptr, nullptr, &Raw);
                auto Free = Mile::ScopeExitTaskHandler([&]() { ::CoTaskMemFree(Raw); });
                if (Hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return;
                winrt::check_hresult(Hr);
                if (Raw) this->DiskPathTextBox().Text(winrt::hstring(Raw));
                return;
            }
            auto Path = this->DiskPathTextBox().Text();
            auto Extension = ::PathFindExtensionW(Path.c_str());
            bool Vhd = ::_wcsicmp(Extension, L".vhd") == 0;
            if (Path.empty() || (!Vhd && ::_wcsicmp(Extension, L".vhdx") != 0))
                throw winrt::hresult_invalid_argument(L"Specify a VHD or VHDX file.");
            std::uint64_t Size = 0;
            if (Action == L"Create" || Action == L"Resize")
            {
                auto Value = winrt::to_string(this->DiskSizeTextBox().Text());
                std::uint64_t MiB = 0;
                auto Parsed = std::from_chars(Value.data(), Value.data() + Value.size(), MiB);
                std::uint64_t Limit = Vhd ? 2040ull * 1024 : 64ull * 1024 * 1024;
                if (Parsed.ec != std::errc() || Parsed.ptr != Value.data() + Value.size() || MiB < 3 || MiB > Limit)
                    throw winrt::hresult_invalid_argument(L"Invalid virtual disk capacity in MiB.");
                Size = MiB << 20;
            }
            this->m_DiskOperationRunning = true;
            this->SetOperationResult(L"DiskResultTextBox", ::GetSettingsString(L"DiskOperationRunning"));
            this->RunDiskManagerOperation(Action, Path, Size);
        }
        catch (...) { this->m_DiskOperationRunning = false; ::ShowSettingsError(this->m_WindowHandle); }
    }

    winrt::fire_and_forget VirtualMachineSettingsPage::RunDiskManagerOperation(
        winrt::hstring Action, winrt::hstring Path, std::uint64_t Size)
    {
        auto Lifetime = this->get_strong();
        winrt::apartment_context Foreground;
        std::string Result;
        try
        {
            co_await winrt::resume_background();
            auto Inspect = [&]() {
                VIRTUAL_STORAGE_TYPE Type{VIRTUAL_STORAGE_TYPE_DEVICE_UNKNOWN, VIRTUAL_STORAGE_TYPE_VENDOR_UNKNOWN};
                OPEN_VIRTUAL_DISK_PARAMETERS Open{};
                Open.Version = OPEN_VIRTUAL_DISK_VERSION_1;
                HANDLE Raw = INVALID_HANDLE_VALUE;
                winrt::check_hresult(HRESULT_FROM_WIN32(::OpenVirtualDisk(&Type, Path.c_str(),
                    VIRTUAL_DISK_ACCESS_GET_INFO, OPEN_VIRTUAL_DISK_FLAG_NONE, &Open, &Raw)));
                winrt::handle Disk(Raw);
                GET_VIRTUAL_DISK_INFO Info{};
                Info.Version = GET_VIRTUAL_DISK_INFO_SIZE;
                ULONG Bytes = sizeof(Info);
                winrt::check_hresult(HRESULT_FROM_WIN32(::GetVirtualDiskInformation(Disk.get(), &Bytes, &Info, nullptr)));
                return nlohmann::json{{"Path", winrt::to_string(Path)}, {"VirtualSize", Info.Size.VirtualSize},
                    {"PhysicalSize", Info.Size.PhysicalSize}, {"BlockSize", Info.Size.BlockSize}, {"SectorSize", Info.Size.SectorSize}};
            };
            if (Action == L"Create")
            {
                HANDLE Raw = INVALID_HANDLE_VALUE;
                winrt::check_hresult(HRESULT_FROM_WIN32(::SimpleCreateVirtualDisk(Path.c_str(), Size, &Raw)));
                ::CloseHandle(Raw);
            }
            else if (Action == L"Resize")
            {
                if (Size < Inspect().at("VirtualSize").get<std::uint64_t>())
                    throw winrt::hresult_invalid_argument(L"Use a larger capacity to expand the virtual disk.");
                winrt::check_hresult(HRESULT_FROM_WIN32(::SimpleResizeVirtualDisk(Path.c_str(), Size)));
            }
            else if (Action == L"Compact")
                winrt::check_hresult(HRESULT_FROM_WIN32(::SimpleCompactVirtualDisk(Path.c_str())));
            else if (Action != L"Inspect")
                throw winrt::hresult_invalid_argument();
            auto Data = Inspect();
            Data["Operation"] = winrt::to_string(Action);
            Data["Success"] = true;
            Result = Data.dump(2);
        }
        catch (...)
        {
            auto Error = Mile::WinRT::ToHResultError();
            Result = nlohmann::json{{"Success", false}, {"Error", winrt::to_string(Error.message())}}.dump(2);
        }
        try
        {
            co_await Foreground;
            this->m_DiskOperationRunning = false;
            this->SetOperationResult(L"DiskResultTextBox", winrt::to_hstring(Result));
        }
        catch (...) {}
    }

    void VirtualMachineSettingsPage::SerialPipeButtonClick(winrt::IInspectable const& Sender, winrt::RoutedEventArgs const&)
    {
        try
        {
            auto Action = winrt::unbox_value<winrt::hstring>(
                Sender.as<winrt::Windows::UI::Xaml::Controls::Button>().Tag());
            auto Input = (Action == L"1" || Action == L"Clear1" || Action == L"Check1") ? this->ComPort1TextBox() : this->ComPort2TextBox();
            if (Action == L"Clear1" || Action == L"Clear2") { Input.Text(L""); this->SerialPipeStatusTextBox().Text(L""); return; }
            if (Action == L"Check1" || Action == L"Check2")
            {
                auto Pipe = Input.Text();
                if (Pipe.empty()) { this->SerialPipeStatusTextBox().Text(::GetSettingsString(L"SerialNotConfigured")); return; }
                if (std::wstring_view(Pipe.c_str()).find(LR"(\\.\pipe\)") != 0)
                { this->SerialPipeStatusTextBox().Text(::GetSettingsString(L"SerialLocalPipeOnly")); return; }
                BOOL Ready = ::WaitNamedPipeW(Pipe.c_str(), 1);
                DWORD Error = Ready ? ERROR_SUCCESS : ::GetLastError();
                this->SerialPipeStatusTextBox().Text(Ready ? ::GetSettingsString(L"SerialPipeReady") :
                    winrt::hstring(std::wstring(::GetSettingsString(L"SerialPipeUnavailable").c_str()) +
                        L" (" + std::to_wstring(Error) + L")"));
                return;
            }
            GUID Id{};
            winrt::check_hresult(::CoCreateGuid(&Id));
            std::wstring Pipe = LR"(\\.\pipe\NanaBox-)";
            Pipe += ::FromGuid(Id).c_str();
            Input.Text(winrt::hstring(Pipe));
        }
        catch (...) { ::ShowSettingsError(this->m_WindowHandle); }
    }

    void VirtualMachineSettingsPage::AddGpuDeviceButtonClick(
        winrt::IInspectable const& Sender,
        winrt::RoutedEventArgs const& Arguments)
    {
        UNREFERENCED_PARAMETER(Sender);
        UNREFERENCED_PARAMETER(Arguments);

        try
        {
            this->AssignmentModeComboBox().SelectedIndex(static_cast<int>(NanaBox::GpuAssignmentMode::List));
            this->AddGpuDevice(std::string(), 65535);
        }
        catch (...)
        {
            ::ShowSettingsError(this->m_WindowHandle);
        }
    }

    void VirtualMachineSettingsPage::AddNetworkAdapter(
        NanaBox::NetworkAdapterConfiguration const& Configuration,
        _In_ bool Existing)
    {
        NetworkAdapterSettings Row;
        Row.EndpointId = Configuration.EndpointId;
        Row.Container = winrt::StackPanel();
        Row.Container.Spacing(4);
        Row.Container.Margin(winrt::ThicknessHelper::FromLengths(
            8, 0, 0, 8));
        Row.Name = ::AddSettingTextBox(Row.Container, L"NetworkAdapterNameLabel",
            L"NetworkAdapterNameHelp", winrt::to_hstring(Configuration.Name), false);
        Row.Name.MaxLength(128);
        Row.Name.PlaceholderText(::GetSettingsString(L"NetworkAdapterDefaultName"));
        Row.Connected = ::AddSettingCheckBox(
            Row.Container,
            L"NetworkAdapterConnectedLabel",
            L"NetworkAdapterConnectedHelp",
            Configuration.Connected,
            false);
        winrt::StackPanel Advanced;
        Advanced.Spacing(8);
        Row.NetworkId = ::AddSettingTextBox(
            Advanced, L"NetworkIdLabel", L"NetworkIdHelp",
            winrt::to_hstring(Configuration.NetworkId), this->m_MainWindow && Existing);
        Row.FirewallCreatorId = ::AddSettingTextBox(
            Advanced, L"FirewallCreatorLabel", L"FirewallCreatorHelp",
            winrt::to_hstring(Configuration.FirewallCreatorId), this->m_MainWindow && Existing);
        if (!(this->m_MainWindow && Existing))
        {
            Row.NetworkPicker = ::MakeHostPicker(Row.Container, Row.NetworkId, L"HostNetworkLabel", L"HostNetworkHelp");
            ::FillNetworkPicker(Row.NetworkPicker, this->m_HostNetworks, true, Row.NetworkId.Text());
        }
        auto const& Port = Configuration.PortSettings;
        Row.PortConfigured = Port.Configured;
        auto Heading = [&](wchar_t const* Key)
        {
            winrt::TextBlock Title;
            Title.Text(::GetSettingsString(Key)); Title.FontSize(16); Title.FontWeight({600});
            Title.Margin(winrt::ThicknessHelper::FromLengths(0, 16, 0, 4));
            Row.Container.Children().Append(Title);
        };
        Heading(L"NetworkMacAddressTitle");
        Row.InitialMacAddress = Configuration.MacAddress;
        Row.InitialMacAddressMode = NanaBox::UsesDynamicMacAddress(Configuration) ? "Dynamic" : "Static";
        Row.MacModeExplicit = !Configuration.MacAddressMode.empty() || !Existing;
        Row.MacAddressMode = winrt::Windows::UI::Xaml::Controls::Button();
        Row.MacAddressMode.HorizontalAlignment(winrt::HorizontalAlignment::Stretch);
        Row.MacAddressMode.Tag(winrt::box_value(winrt::to_hstring(Row.InitialMacAddressMode)));
        ::AddSettingRow(Row.Container, Row.MacAddressMode, L"NetworkAdapterMacModeLabel", L"NetworkAdapterMacModeHelp", true);
        Row.MacAddress = ::AddSettingTextBox(Row.Container, L"NetworkAdapterMacAddressLabel", L"NetworkMacAddressHelp",
            winrt::to_hstring(Configuration.MacAddress), false);
        Row.MacAddress.IsReadOnly(Row.InitialMacAddressMode == "Dynamic");
        Row.MacAddress.PlaceholderText(::GetSettingsString(Row.InitialMacAddressMode == "Dynamic" ? L"NetworkMacDynamicPlaceholder" : L"NetworkMacStaticPlaceholder"));
        winrt::Windows::UI::Xaml::Controls::MenuFlyout MacModes;
        for (auto const& [Value, Label] : {std::pair{L"Dynamic", L"NetworkMacModeDynamic"}, {L"Static", L"NetworkMacModeStatic"}})
        {
            winrt::Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem Item;
            Item.Text(::GetSettingsString(Label)); Item.Tag(winrt::box_value(winrt::hstring(Value)));
            Item.IsChecked(Row.InitialMacAddressMode == winrt::to_string(Value));
            winrt::AutomationProperties::SetAutomationId(Item, winrt::hstring(std::wstring(L"NetworkAdapterMacMode_") + Value));
            if (Item.IsChecked()) ::SetChoiceButtonContent(Row.MacAddressMode, Item.Text(), L"NetworkAdapterMacModeLabel");
            Item.Click([WeakButton = winrt::make_weak(Row.MacAddressMode), WeakInput = winrt::make_weak(Row.MacAddress),
                WeakMenu = winrt::make_weak(MacModes), Mode = winrt::hstring(Value), Text = Item.Text()](auto const&, auto const&)
            {
                if (auto Button = WeakButton.get()) { Button.Tag(winrt::box_value(Mode)); ::SetChoiceButtonContent(Button, Text, L"NetworkAdapterMacModeLabel"); }
                if (auto Input = WeakInput.get())
                {
                    Input.IsReadOnly(Mode == L"Dynamic");
                    Input.PlaceholderText(::GetSettingsString(Mode == L"Dynamic" ? L"NetworkMacDynamicPlaceholder" : L"NetworkMacStaticPlaceholder"));
                }
                if (auto Menu = WeakMenu.get()) for (auto const& Entry : Menu.Items())
                    if (auto Choice = Entry.try_as<winrt::Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem>())
                        Choice.IsChecked(winrt::unbox_value<winrt::hstring>(Choice.Tag()) == Mode);
            });
            MacModes.Items().Append(Item);
        }
        Row.MacAddressMode.Flyout(MacModes);
        Heading(L"NetworkPortSecurityTitle");
        Row.AllowMacSpoofing = ::AddSettingCheckBox(Row.Container, L"NetworkPortMacSpoofLabel", L"NetworkPortMacSpoofHelp", Port.AllowMacSpoofing, false);
        Row.AllowDhcpServer = ::AddSettingCheckBox(Row.Container, L"NetworkPortDhcpServerLabel", L"NetworkPortDhcpServerHelp", Port.AllowDhcpServer, false);
        Row.RouterGuard = ::AddSettingCheckBox(Row.Container, L"NetworkPortRouterGuardLabel", L"NetworkPortRouterGuardHelp", Port.RouterGuard, false);
        Heading(L"NetworkPortVlanTitle");
        Row.VlanEnabled = ::AddSettingCheckBox(Row.Container, L"NetworkPortVlanEnabledLabel", L"NetworkPortVlanHelp", Port.VlanId != 0, false);
        Row.VlanId = ::AddSettingTextBox(Row.Container, L"NetworkPortVlanIdLabel", L"NetworkPortVlanHelp", winrt::to_hstring(Port.VlanId ? Port.VlanId : 1), false);
        ::BindEnabled(Row.VlanEnabled, Row.VlanId);
        Heading(L"NetworkPortBandwidthTitle");
        Row.BandwidthEnabled = ::AddSettingCheckBox(Row.Container, L"NetworkPortBandwidthEnabledLabel", L"NetworkPortBandwidthHelp", Port.MinimumBandwidth || Port.MaximumBandwidth, false);
        Row.MinimumBandwidth = ::AddSettingTextBox(Row.Container, L"NetworkPortMinimumBandwidthLabel", L"NetworkPortBandwidthHelp", winrt::hstring(NanaBox::NetworkBandwidthText(Port.MinimumBandwidth)), false);
        Row.MaximumBandwidth = ::AddSettingTextBox(Row.Container, L"NetworkPortMaximumBandwidthLabel", L"NetworkPortBandwidthHelp", winrt::hstring(NanaBox::NetworkBandwidthText(Port.MaximumBandwidth)), false);
        ::BindEnabled(Row.BandwidthEnabled, Row.MinimumBandwidth);
        ::BindEnabled(Row.BandwidthEnabled, Row.MaximumBandwidth);
        Heading(L"NetworkPortAdvancedTitle");
        Row.PortMirroring = winrt::Windows::UI::Xaml::Controls::Button();
        Row.PortMirroring.HorizontalAlignment(winrt::HorizontalAlignment::Stretch);
        Row.PortMirroring.HorizontalContentAlignment(winrt::HorizontalAlignment::Left);
        Row.PortMirroring.Tag(winrt::box_value(winrt::to_hstring(Port.PortMirroring)));
        winrt::Windows::UI::Xaml::Controls::MenuFlyout Modes;
        for (auto const& [Value, Label] : {std::pair{L"None", L"NetworkPortMirrorNone"},
            {L"Source", L"NetworkPortMirrorSource"}, {L"Destination", L"NetworkPortMirrorDestination"}})
        {
            winrt::Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem Item;
            Item.Text(::GetSettingsString(Label)); Item.Tag(winrt::box_value(winrt::hstring(Value)));
            Item.IsChecked(Port.PortMirroring == winrt::to_string(Value));
            if (Item.IsChecked()) ::SetChoiceButtonContent(Row.PortMirroring, Item.Text(), L"NetworkPortMirroringLabel");
            Item.Click([WeakButton = winrt::make_weak(Row.PortMirroring), WeakMenu = winrt::make_weak(Modes), Mode = winrt::hstring(Value), Text = Item.Text()](auto const&, auto const&)
            {
                if (auto Button = WeakButton.get()) { Button.Tag(winrt::box_value(Mode)); ::SetChoiceButtonContent(Button, Text, L"NetworkPortMirroringLabel"); }
                if (auto Menu = WeakMenu.get()) for (auto const& Entry : Menu.Items())
                    if (auto Toggle = Entry.try_as<winrt::Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem>())
                        Toggle.IsChecked(winrt::unbox_value<winrt::hstring>(Toggle.Tag()) == Mode);
            });
            Modes.Items().Append(Item);
        }
        Row.PortMirroring.Flyout(Modes);
        ::AddSettingRow(Row.Container, Row.PortMirroring, L"NetworkPortMirroringLabel", L"NetworkPortMirroringHelp", true);
        ::SetChoiceButtonContent(Row.PortMirroring, ::GetSettingsString(Port.PortMirroring == "Source"
            ? L"NetworkPortMirrorSource" : Port.PortMirroring == "Destination" ? L"NetworkPortMirrorDestination" : L"NetworkPortMirrorNone"), L"NetworkPortMirroringLabel");
        Row.AllowTeaming = ::AddSettingCheckBox(Row.Container, L"NetworkPortTeamingLabel", L"NetworkPortTeamingHelp", Port.AllowTeaming, false);
        Heading(L"NetworkPortOffloadTitle");
        Row.VmqEnabled = ::AddSettingCheckBox(Row.Container, L"NetworkPortVmqLabel", L"NetworkPortOffloadHelp", Port.VmqEnabled, false);
        Row.IpsecEnabled = ::AddSettingCheckBox(Row.Container, L"NetworkPortIpsecLabel", L"NetworkPortOffloadHelp", Port.IpsecOffloadMaximumSecurityAssociation != 0, false);
        Row.IpsecSaLimit = ::AddSettingTextBox(Row.Container, L"NetworkPortIpsecSaLabel", L"NetworkPortIpsecSaHelp",
            winrt::to_hstring(Port.IpsecOffloadMaximumSecurityAssociation ? Port.IpsecOffloadMaximumSecurityAssociation : 512), false);
        ::BindEnabled(Row.IpsecEnabled, Row.IpsecSaLimit);
        Row.SuggestedSwitchId = ::AddSettingTextBox(
            Advanced,
            L"NetworkAdapterSuggestedSwitchIdLabel",
            L"NetworkAdapterSuggestedSwitchIdHelp",
            winrt::to_hstring(Configuration.SuggestedSwitchId),
            this->m_MainWindow && Existing);
        Row.SuggestedSwitchName = ::AddSettingTextBox(
            Advanced,
            L"NetworkAdapterSuggestedSwitchNameLabel",
            L"NetworkAdapterSuggestedSwitchNameHelp",
            winrt::to_hstring(Configuration.SuggestedSwitchName),
            this->m_MainWindow && Existing);
        Row.SuggestedSwitchSubnet = ::AddSettingTextBox(
            Advanced,
            L"NetworkAdapterSuggestedSwitchSubnetLabel",
            L"NetworkAdapterSuggestedSwitchSubnetHelp",
            winrt::to_hstring(Configuration.SuggestedSwitchSubnet),
            this->m_MainWindow && Existing);

        winrt::CheckBox Expert;
        Expert.Content(winrt::box_value(::GetSettingsString(L"AdapterExpert")));
        Row.HcsOptions=std::make_shared<::NanaBox::HcsNetworkAdapterOptionsView>(Configuration.HcsOptions,
            L"NetworkAdapterHcs"+winrt::to_hstring(this->m_NetworkAdapterSettings.size()));
        Advanced.Children().Append(Row.HcsOptions->Root);
        winrt::AutomationProperties::SetAutomationId(Expert, L"NetworkAdapterExpertCheckBox");
        Row.Container.Children().Append(Expert);
        Row.Container.Children().Append(Advanced);
        ::BindVisibility(Expert, Advanced);

        winrt::Windows::UI::Xaml::Controls::Button RemoveButton;
        winrt::AutomationProperties::SetAutomationId(RemoveButton, L"NetworkRemove");
        RemoveButton.Content(winrt::box_value(
            ::GetSettingsString(L"Remove")));
        RemoveButton.Visibility(winrt::Visibility::Visible);
        RemoveButton.Click([
            Weak = this->get_weak(),
            WeakContainer = winrt::make_weak(Row.Container)](
                winrt::IInspectable const& Sender,
                winrt::RoutedEventArgs const& Arguments)
        {
            UNREFERENCED_PARAMETER(Sender);
            UNREFERENCED_PARAMETER(Arguments);

            auto Instance = Weak.get();
            if (!Instance)
            {
                return;
            }
            try
            {
                auto Container = WeakContainer.get();
                if (!Container)
                {
                    return;
                }
                std::uint32_t Index = 0;
                if (!Instance->NetworkAdapterPanel().Children().IndexOf(
                    Container, Index))
                {
                    return;
                }
                Instance->NetworkAdapterPanel().Children().RemoveAt(Index);
                auto& Settings = Instance->m_NetworkAdapterSettings;
                Settings.erase(Settings.begin() + Index);
                Instance->m_SelectedNavigation = L"TabNetwork";
                Instance->RebuildNavigation();
            }
            catch (...)
            {
                ::ShowSettingsError(Instance->m_WindowHandle);
            }
        });
        Row.Container.Children().Append(RemoveButton);
        this->m_NetworkAdapterSettings.push_back(Row);
        try
        {
            this->NetworkAdapterPanel().Children().Append(Row.Container);
        }
        catch (...)
        {
            this->m_NetworkAdapterSettings.pop_back();
            throw;
        }
        Row.Name.TextChanged([Weak = this->get_weak()](auto const&, auto const&)
        {
            if (auto Page = Weak.get()) Page->RefreshNavigationLabels();
        });
        Row.MacAddress.LostFocus([Weak = this->get_weak()](auto const&, auto const&)
        {
            if (auto Page = Weak.get()) Page->RefreshNavigationLabels();
        });
        if (!this->m_PopulatingControls)
            this->m_SelectedNavigation = L"DeviceNetwork" + std::to_wstring(this->m_NetworkAdapterSettings.size() - 1);
        this->RebuildNavigation();
    }

    void VirtualMachineSettingsPage::AddNetworkAdapterButtonClick(
        winrt::IInspectable const& Sender,
        winrt::RoutedEventArgs const& Arguments)
    {
        UNREFERENCED_PARAMETER(Sender);
        UNREFERENCED_PARAMETER(Arguments);

        try
        {
            NanaBox::NetworkAdapterConfiguration Configuration;
            Configuration.Connected = true;
            this->AddNetworkAdapter(Configuration);
        }
        catch (...)
        {
            ::ShowSettingsError(this->m_WindowHandle);
        }
    }

    void VirtualMachineSettingsPage::BrowseScsiDevicePath(
        winrt::ComboBox const& Type,
        winrt::TextBox const& Path)
    {
        std::int32_t Index = Type.SelectedIndex();
        if (Index != 0 && Index != 1)
        {
            return;
        }
        COMDLG_FILTERSPEC FileType = {};
        FileType.pszName = Index == 0
            ? L"Virtual Hard Disk Files (*.vhd;*.vhdx)" : L"ISO (*.iso)";
        FileType.pszSpec = Index == 0 ? L"*.vhd;*.vhdx" : L"*.iso";
        LPWSTR RawFilePath = nullptr;
        HRESULT Result = ::ShowFileDialog(
            this->m_WindowHandle,
            FALSE,
            1,
            &FileType,
            ::GetSettingsString(Index == 0
                ? L"VirtualDiskPathTip" : L"VirtualImagePathTip").c_str(),
            nullptr,
            nullptr,
            &RawFilePath);
        if (HRESULT_FROM_WIN32(ERROR_CANCELLED) == Result)
        {
            return;
        }
        winrt::check_hresult(Result);
        auto FreeFilePath = Mile::ScopeExitTaskHandler([RawFilePath]()
        {
            ::CoTaskMemFree(RawFilePath);
        });
        std::wstring FilePath(RawFilePath);
        if (!FilePath.empty())
        {
            Path.Text(winrt::hstring(::GetRelativeFilePath(
                this->m_ConfigurationFilePath,
                FilePath)));
        }
    }

    void VirtualMachineSettingsPage::AddScsiController(NanaBox::ScsiControllerConfiguration const& Configuration)
    {
        if (this->m_ScsiControllerSettings.size() >= 4)
            throw winrt::hresult_invalid_argument(::GetSettingsString(L"ScsiControllerLimit"));
        NanaBox::ValidateScsiControllerId(Configuration.Id);
        ScsiControllerSettings Row;
        Row.Id = Configuration.Id;
        Row.Container = winrt::StackPanel();
        Row.Container.Spacing(12);
        Row.Name = ::AddSettingTextBox(Row.Container, L"ScsiControllerNameLabel", L"ScsiControllerNameHelp",
            winrt::to_hstring(Configuration.Name), false);
        winrt::TextBlock Note;
        Note.Text(::GetSettingsString(L"ScsiControllerDescription"));
        Note.TextWrapping(winrt::TextWrapping::Wrap);
        Row.Container.Children().Append(Note);
        winrt::Windows::UI::Xaml::Controls::Button AddDisk;
        AddDisk.Content(winrt::box_value(::GetSettingsString(L"AddScsiDeviceButton.Content")));
        winrt::AutomationProperties::SetAutomationId(AddDisk, L"ScsiControllerAddDevice");
        AddDisk.Click([Weak = this->get_weak(), Id = Row.Id](auto const&, auto const&)
        {
            if (auto Page = Weak.get()) try
            {
                NanaBox::ScsiDeviceConfiguration Device;
                Device.Type = NanaBox::ScsiDeviceType::VirtualDisk;
                Device.ControllerId = Id;
                Page->AddScsiDevice(Device);
            }
            catch (...) { ::ShowSettingsError(Page->m_WindowHandle); }
        });
        Row.Container.Children().Append(AddDisk);
        Row.Remove = winrt::Windows::UI::Xaml::Controls::Button();
        Row.Remove.Content(winrt::box_value(::GetSettingsString(L"ScsiControllerRemove")));
        winrt::AutomationProperties::SetAutomationId(Row.Remove, L"ScsiControllerRemove");
        Row.Remove.Click([Weak = this->get_weak(), Id = Row.Id](auto const&, auto const&)
        {
            if (auto Page = Weak.get()) try
            {
                if (Page->m_MainWindow || std::any_of(Page->m_ScsiDeviceSettings.begin(), Page->m_ScsiDeviceSettings.end(),
                    [&](auto const& Device) { return Device.ControllerId == Id; })) return;
                auto& Rows = Page->m_ScsiControllerSettings;
                auto Found = std::find_if(Rows.begin(), Rows.end(), [&](auto const& Item) { return Item.Id == Id; });
                if (Found == Rows.end()) return;
                Page->ScsiControllerPanel().Children().RemoveAt(static_cast<std::uint32_t>(Found - Rows.begin()));
                Rows.erase(Found);
                Page->RefreshScsiChoices();
                Page->m_SelectedNavigation = L"TabStorage";
                Page->RebuildNavigation();
            }
            catch (...) { ::ShowSettingsError(Page->m_WindowHandle); }
        });
        Row.Container.Children().Append(Row.Remove);
        Row.Name.LostFocus([Weak = this->get_weak()](auto const&, auto const&)
        {
            if (auto Page = Weak.get())
            {
                Page->RefreshScsiChoices();
                Page->RefreshNavigationLabels();
            }
        });
        this->m_ScsiControllerSettings.push_back(Row);
        try { this->ScsiControllerPanel().Children().Append(Row.Container); }
        catch (...) { this->m_ScsiControllerSettings.pop_back(); throw; }
        this->RefreshScsiChoices();
        if (!this->m_PopulatingControls)
            this->m_SelectedNavigation = L"ScsiController" + std::to_wstring(this->m_ScsiControllerSettings.size() - 1);
        this->RebuildNavigation();
    }

    void VirtualMachineSettingsPage::RefreshScsiChoices()
    {
        if (this->m_UpdatingScsiChoices) return;
        this->m_UpdatingScsiChoices = true;
        auto Restore = Mile::ScopeExitTaskHandler([&]() { this->m_UpdatingScsiChoices = false; });
        this->AddScsiControllerButton().IsEnabled(!this->m_MainWindow && this->m_ScsiControllerSettings.size() < 4);
        bool HasCapacity = false;
        for (auto const& Controller : this->m_ScsiControllerSettings)
        {
            auto Count = std::count_if(this->m_ScsiDeviceSettings.begin(), this->m_ScsiDeviceSettings.end(),
                [&](auto const& Device) { return Device.ControllerId == Controller.Id; });
            HasCapacity = HasCapacity || Count < 64;
            Controller.Remove.IsEnabled(!this->m_MainWindow && Count == 0);
        }
        this->AddScsiDeviceButton().IsEnabled(HasCapacity);
        for (auto const& Device : this->m_ScsiDeviceSettings)
        {
            // Update existing items in place. Rebuilding an open ComboBox's
            // collection can invalidate the old Windows XAML selection model.
            if (Device.Controller.IsDropDownOpen()) continue;
            for (std::uint32_t Index = Device.Controller.Items().Size(); Index > 0; --Index)
            {
                auto Item = Device.Controller.Items().GetAt(Index - 1).as<winrt::Windows::UI::Xaml::Controls::ComboBoxItem>();
                auto Id = winrt::to_string(winrt::unbox_value<winrt::hstring>(Item.Tag()));
                if (std::none_of(this->m_ScsiControllerSettings.begin(), this->m_ScsiControllerSettings.end(),
                    [&](auto const& Controller) { return Controller.Id == Id; })) Device.Controller.Items().RemoveAt(Index - 1);
            }
            for (std::size_t Index = 0; Index < this->m_ScsiControllerSettings.size(); ++Index)
            {
                auto const& Controller = this->m_ScsiControllerSettings[Index];
                winrt::Windows::UI::Xaml::Controls::ComboBoxItem Item{nullptr};
                for (auto const& Candidate : Device.Controller.Items())
                {
                    auto Choice = Candidate.as<winrt::Windows::UI::Xaml::Controls::ComboBoxItem>();
                    if (winrt::to_string(winrt::unbox_value<winrt::hstring>(Choice.Tag())) == Controller.Id) { Item = Choice; break; }
                }
                if (!Item)
                {
                    Item = winrt::Windows::UI::Xaml::Controls::ComboBoxItem();
                    Item.Tag(winrt::box_value(winrt::to_hstring(Controller.Id)));
                    Device.Controller.Items().Append(Item);
                }
                auto Label = std::wstring(::GetSettingsString(L"ScsiControllerTitle").c_str()) + L" " + std::to_wstring(Index);
                if (!Controller.Name.Text().empty()) Label += L" — " + std::wstring(Controller.Name.Text());
                Item.Content(winrt::box_value(winrt::hstring(Label)));
                if (Device.ControllerId == Controller.Id) Device.Controller.SelectedItem(Item);
            }
            this->UpdateScsiLocationChoices(Device.Container);
        }
    }

    void VirtualMachineSettingsPage::UpdateScsiLocationChoices(winrt::StackPanel const& Container)
    {
        auto Found = std::find_if(this->m_ScsiDeviceSettings.begin(), this->m_ScsiDeviceSettings.end(),
            [&](auto const& Row) { return Row.Container == Container; });
        if (Found == this->m_ScsiDeviceSettings.end()) return;
        for (std::uint32_t Slot = 0; Slot < 64; ++Slot)
        {
            bool Used = std::any_of(this->m_ScsiDeviceSettings.begin(), this->m_ScsiDeviceSettings.end(),
                [&](auto const& Other) { return Other.Container != Container && Other.ControllerId == Found->ControllerId && Other.Slot == Slot; });
            Found->Locations[Slot].IsEnabled(!Used);
            Found->Locations[Slot].IsChecked(Slot == Found->Slot);
        }
        Found->LocationValue.Text(winrt::to_hstring(Found->Slot));
        winrt::AutomationProperties::SetName(Found->Location,
            ::GetSettingsString(L"ScsiLocationLabel") + L" " + winrt::to_hstring(Found->Slot));
    }

    void VirtualMachineSettingsPage::ScsiAddressChanged(winrt::StackPanel const& Container, bool ControllerChanged,
        std::uint32_t RequestedSlot)
    {
        if (this->m_UpdatingScsiChoices) return;
        try
        {
            auto Found = std::find_if(this->m_ScsiDeviceSettings.begin(), this->m_ScsiDeviceSettings.end(),
                [&](auto const& Row) { return Row.Container == Container; });
            if (Found == this->m_ScsiDeviceSettings.end()) return;
            auto Selected = Found->Controller.SelectedItem().try_as<winrt::Windows::UI::Xaml::Controls::ComboBoxItem>();
            if (!Selected) return;
            auto Id = winrt::to_string(winrt::unbox_value<winrt::hstring>(Selected.Tag()));
            auto Slot = RequestedSlot == UINT32_MAX ? Found->Slot : RequestedSlot;
            auto Used = [&](std::uint32_t Candidate) { return std::any_of(this->m_ScsiDeviceSettings.begin(), this->m_ScsiDeviceSettings.end(),
                [&](auto const& Other) { return Other.Container != Container && Other.ControllerId == Id && Other.Slot == Candidate; }); };
            if (Used(Slot) && ControllerChanged)
            { Slot = 0; while (Slot < 64 && Used(Slot)) ++Slot; }
            if (Slot >= 64 || Used(Slot))
            {
                this->RefreshScsiChoices();
                throw winrt::hresult_invalid_argument(::GetSettingsString(L"ScsiControllerFull"));
            }
            Found->ControllerId = Id;
            Found->Slot = Slot;
            this->RefreshScsiChoices();
            // Let the selection event finish before moving its navigation node.
            this->Dispatcher().RunAsync(winrt::CoreDispatcherPriority::Low, [Weak = this->get_weak()]()
            { if (auto Page = Weak.get()) Page->RebuildNavigation(); });
        }
        catch (...) { this->m_UpdatingScsiChoices = false; ::ShowSettingsError(this->m_WindowHandle); }
    }

    void VirtualMachineSettingsPage::AddScsiDevice(
        NanaBox::ScsiDeviceConfiguration const& Configuration,
        _In_ bool Existing)
    {
        ScsiDeviceSettings Row;
        Row.Container = winrt::StackPanel();
        Row.Container.Spacing(4);
        Row.Container.Margin(winrt::ThicknessHelper::FromLengths(
            8, 0, 0, 8));
        Row.ControllerId = Configuration.ControllerId;
        Row.Slot = Configuration.Location;
        if (Row.ControllerId.empty())
        {
            if (this->m_ScsiControllerSettings.empty())
                throw winrt::hresult_invalid_argument(::GetSettingsString(L"ScsiControllerRequired"));
            Row.ControllerId = this->m_ScsiControllerSettings.front().Id;
        }
        if (Row.Slot == NanaBox::UnassignedScsiLocation)
        {
            Row.Slot = 0;
            while (Row.Slot < 64 && std::any_of(this->m_ScsiDeviceSettings.begin(), this->m_ScsiDeviceSettings.end(),
                [&](auto const& Other) { return Other.ControllerId == Row.ControllerId && Other.Slot == Row.Slot; })) ++Row.Slot;
            if (Row.Slot == 64) throw winrt::hresult_invalid_argument(::GetSettingsString(L"ScsiControllerFull"));
        }
        Row.Controller = winrt::ComboBox();
        Row.Controller.HorizontalAlignment(winrt::HorizontalAlignment::Stretch);
        ::AddSettingRow(Row.Container, Row.Controller, L"ScsiControllerLabel", L"ScsiControllerHelp", true);
        // Use the standard menu presenter for the finite set of addresses.
        // It provides visible disabled choices and a checked current address.
        Row.Location = winrt::Windows::UI::Xaml::Controls::Button();
        Row.Location.HorizontalAlignment(winrt::HorizontalAlignment::Left);
        Row.Location.HorizontalContentAlignment(winrt::HorizontalAlignment::Stretch);
        Row.Location.Width(160);
        winrt::Grid Value;
        Value.ColumnSpacing(8);
        Value.ColumnDefinitions().Append(winrt::ColumnDefinition());
        winrt::ColumnDefinition ArrowColumn;
        ArrowColumn.Width(winrt::GridLengthHelper::Auto());
        Value.ColumnDefinitions().Append(ArrowColumn);
        Row.LocationValue = winrt::TextBlock();
        Row.LocationValue.Text(winrt::to_hstring(Row.Slot));
        Row.LocationValue.VerticalAlignment(winrt::VerticalAlignment::Center);
        Value.Children().Append(Row.LocationValue);
        winrt::Windows::UI::Xaml::Controls::FontIcon Arrow;
        Arrow.FontFamily(winrt::Windows::UI::Xaml::Media::FontFamily(L"Segoe MDL2 Assets"));
        Arrow.Glyph(L"\xE70D");
        Arrow.FontSize(12);
        winrt::Grid::SetColumn(Arrow, 1);
        Value.Children().Append(Arrow);
        Row.Location.Content(Value);
        winrt::Windows::UI::Xaml::Controls::MenuFlyout Choices;
        winrt::Windows::UI::Xaml::Style PresenterStyle(
            winrt::xaml_typename<winrt::Windows::UI::Xaml::Controls::MenuFlyoutPresenter>());
        PresenterStyle.Setters().Append(winrt::Windows::UI::Xaml::Setter(
            winrt::FrameworkElement::MaxHeightProperty(), winrt::box_value(320.0)));
        PresenterStyle.Setters().Append(winrt::Windows::UI::Xaml::Setter(
            winrt::FrameworkElement::MinWidthProperty(), winrt::box_value(160.0)));
        Choices.MenuFlyoutPresenterStyle(PresenterStyle);
        for (std::uint32_t Slot = 0; Slot < 64; ++Slot)
        {
            winrt::Windows::UI::Xaml::Controls::ToggleMenuFlyoutItem Item;
            Item.Text(winrt::to_hstring(Slot));
            winrt::AutomationProperties::SetAutomationId(Item, winrt::hstring(L"ScsiLocation" + std::to_wstring(Slot)));
            Item.Click([Weak = this->get_weak(), Container = winrt::make_weak(Row.Container), Slot](auto const&, auto const&)
            {
                if (auto Page = Weak.get()) if (auto Target = Container.get())
                    Page->ScsiAddressChanged(Target, false, Slot);
            });
            Row.Locations.push_back(Item);
            Choices.Items().Append(Item);
        }
        Choices.Opening([Weak = this->get_weak(), Container = winrt::make_weak(Row.Container)](auto const&, auto const&)
        {
            if (auto Page = Weak.get()) if (auto Target = Container.get()) Page->UpdateScsiLocationChoices(Target);
        });
        Row.Location.Flyout(Choices);
        ::AddSettingRow(Row.Container, Row.Location, L"ScsiLocationLabel", L"ScsiLocationHelp", true);
        Row.Controller.IsEnabled(!(this->m_MainWindow && Existing));
        Row.Location.IsEnabled(!(this->m_MainWindow && Existing));
        Row.Type = winrt::ComboBox();
        Row.Type.MinWidth(120);
        Row.Type.HorizontalAlignment(winrt::HorizontalAlignment::Left);
        Row.Type.Items().Append(winrt::box_value(
            ::GetSettingsString(L"ChoiceVirtualDisk")));
        Row.Type.Items().Append(winrt::box_value(
            ::GetSettingsString(L"ChoiceVirtualImage")));
        Row.Type.Items().Append(winrt::box_value(
            ::GetSettingsString(L"ChoicePhysicalDevice")));
        Row.Type.SelectedIndex(
            static_cast<std::int32_t>(Configuration.Type) - 1);
        Row.Type.IsEnabled(!(this->m_MainWindow && Existing));
        ::AddSettingRow(
            Row.Container,
            Row.Type,
            L"ScsiDeviceTypeLabel",
            L"ScsiDeviceTypeHelp",
            true);
        Row.Path = winrt::TextBox();
        Row.Path.Text(winrt::to_hstring(Configuration.Path));
        Row.Path.MinWidth(0);
        Row.Path.HorizontalAlignment(winrt::HorizontalAlignment::Stretch);
        winrt::Grid PathRow = ::AddSettingRow(
            Row.Container,
            Row.Path,
            L"ScsiDevicePathLabel",
            L"ScsiDevicePathHelp",
            true);

        winrt::Windows::UI::Xaml::Controls::Button BrowseButton;
        winrt::AutomationProperties::SetAutomationId(BrowseButton, L"ScsiBrowse");
        BrowseButton.Content(winrt::box_value(L"..."));
        BrowseButton.Margin(winrt::ThicknessHelper::FromLengths(8, 0, 0, 0));
        BrowseButton.Visibility(
            Configuration.Type == NanaBox::ScsiDeviceType::PhysicalDevice
                ? winrt::Visibility::Collapsed : winrt::Visibility::Visible);
        winrt::AutomationProperties::SetName(
            BrowseButton,
            ::GetSettingsString(L"BrowseScsiDevicePath"));
        winrt::ColumnDefinition BrowseColumn;
        BrowseColumn.Width(winrt::GridLengthHelper::Auto());
        PathRow.ColumnDefinitions().Append(winrt::ColumnDefinition());
        PathRow.ColumnDefinitions().Append(BrowseColumn);
        winrt::Grid::SetColumnSpan(PathRow.Children().GetAt(0).as<winrt::FrameworkElement>(), 2);
        winrt::Grid::SetColumn(BrowseButton, 1);
        winrt::Grid::SetRow(BrowseButton, 1);
        PathRow.Children().Append(BrowseButton);
        Row.Type.SelectionChanged([
            WeakBrowse = winrt::make_weak(BrowseButton)](
                winrt::IInspectable const& Sender,
                winrt::SelectionChangedEventArgs const& Arguments)
        {
            UNREFERENCED_PARAMETER(Arguments);
            if (auto Button = WeakBrowse.get())
            {
                Button.Visibility(
                    Sender.as<winrt::ComboBox>().SelectedIndex() == 2
                        ? winrt::Visibility::Collapsed
                        : winrt::Visibility::Visible);
            }
        });
        BrowseButton.Click([
            Weak = this->get_weak(),
            WeakType = winrt::make_weak(Row.Type),
            WeakPath = winrt::make_weak(Row.Path)](
                winrt::IInspectable const& Sender,
                winrt::RoutedEventArgs const& Arguments)
        {
            UNREFERENCED_PARAMETER(Sender);
            UNREFERENCED_PARAMETER(Arguments);
            if (auto Instance = Weak.get())
            {
                try
                {
                    auto Type = WeakType.get();
                    auto Path = WeakPath.get();
                    if (Type && Path)
                    {
                        Instance->BrowseScsiDevicePath(Type, Path);
                    }
                }
                catch (...)
                {
                    ::ShowSettingsError(Instance->m_WindowHandle);
                }
            }
        });

        winrt::Windows::UI::Xaml::Controls::Button RemoveButton;
        winrt::AutomationProperties::SetAutomationId(RemoveButton, L"ScsiRemove");
        RemoveButton.Content(winrt::box_value(
            ::GetSettingsString(L"Remove")));
        RemoveButton.Visibility(!(this->m_MainWindow && Existing)
            ? winrt::Visibility::Visible
            : winrt::Visibility::Collapsed);
        RemoveButton.Click([
            Weak = this->get_weak(),
            WeakContainer = winrt::make_weak(Row.Container)](
                winrt::IInspectable const& Sender,
                winrt::RoutedEventArgs const& Arguments)
        {
            UNREFERENCED_PARAMETER(Sender);
            UNREFERENCED_PARAMETER(Arguments);

            auto Instance = Weak.get();
            if (!Instance)
            {
                return;
            }
            try
            {
                auto Container = WeakContainer.get();
                if (!Container)
                {
                    return;
                }
                std::uint32_t Index = 0;
                if (!Instance->ScsiDevicePanel().Children().IndexOf(
                    Container, Index))
                {
                    return;
                }
                Instance->ScsiDevicePanel().Children().RemoveAt(Index);
                auto& Settings = Instance->m_ScsiDeviceSettings;
                Settings.erase(Settings.begin() + Index);
                Instance->RefreshScsiChoices();
                Instance->m_SelectedNavigation = L"TabStorage";
                Instance->RebuildNavigation();
            }
            catch (...)
            {
                ::ShowSettingsError(Instance->m_WindowHandle);
            }
        });
        Row.Container.Children().Append(RemoveButton);
        this->m_ScsiDeviceSettings.push_back(Row);
        try
        {
            this->ScsiDevicePanel().Children().Append(Row.Container);
        }
        catch (...)
        {
            this->m_ScsiDeviceSettings.pop_back();
            throw;
        }
        this->RefreshScsiChoices();
        auto WeakContainer = winrt::make_weak(Row.Container);
        Row.Controller.SelectionChanged([Weak = this->get_weak(), WeakContainer](auto const&, auto const&)
        {
            if (auto Page = Weak.get()) if (auto Container = WeakContainer.get())
                Page->ScsiAddressChanged(Container, true);
        });
        Row.Path.LostFocus([Weak = this->get_weak()](auto const&, auto const&)
        {
            if (auto Page = Weak.get()) Page->RefreshNavigationLabels();
        });
        if (!this->m_PopulatingControls)
            this->m_SelectedNavigation = L"DeviceStorage" + std::to_wstring(this->m_ScsiDeviceSettings.size() - 1);
        this->RebuildNavigation();
    }

    void VirtualMachineSettingsPage::AddScsiDeviceButtonClick(
        winrt::IInspectable const& Sender,
        winrt::RoutedEventArgs const& Arguments)
    {
        UNREFERENCED_PARAMETER(Sender);
        UNREFERENCED_PARAMETER(Arguments);

        try
        {
            NanaBox::ScsiDeviceConfiguration Configuration;
            Configuration.Type = NanaBox::ScsiDeviceType::VirtualDisk;
            // Prefer the selected controller; otherwise choose one with capacity.
            for (auto const& Controller : this->m_ScsiControllerSettings)
            {
                auto Count = std::count_if(this->m_ScsiDeviceSettings.begin(), this->m_ScsiDeviceSettings.end(),
                    [&](auto const& Device) { return Device.ControllerId == Controller.Id; });
                if (Count >= 64) continue;
                if (Configuration.ControllerId.empty()) Configuration.ControllerId = Controller.Id;
                auto Parent = this->m_ActiveNavigationNode ? this->m_ActiveNavigationNode.Parent() : nullptr;
                if (std::any_of(this->m_NavigationEntries.begin(), this->m_NavigationEntries.end(),
                    [&](auto const& Entry) { return Entry.Device == Controller.Container &&
                        (Entry.Node == Parent || Entry.Node == this->m_ActiveNavigationNode); }))
                { Configuration.ControllerId = Controller.Id; break; }
            }
            if (Configuration.ControllerId.empty()) throw winrt::hresult_invalid_argument(::GetSettingsString(L"ScsiControllerFull"));
            this->AddScsiDevice(Configuration);
        }
        catch (...)
        {
            ::ShowSettingsError(this->m_WindowHandle);
        }
    }

    void VirtualMachineSettingsPage::AddPlan9Share(
        NanaBox::Plan9ShareConfiguration const& Configuration)
    {
        Plan9ShareSettings Row;
        Row.Container = winrt::StackPanel();
        Row.Container.Spacing(4);
        Row.Container.Margin(winrt::ThicknessHelper::FromLengths(
            8, 0, 0, 8));
        Row.Name = ::AddSettingTextBox(
            Row.Container,
            L"Plan9ShareNameLabel",
            L"Plan9ShareNameHelp",
            winrt::to_hstring(Configuration.Name),
            false);
        Row.Port = ::AddSettingTextBox(
            Row.Container,
            L"Plan9SharePortLabel",
            L"Plan9SharePortHelp",
            winrt::to_hstring(Configuration.Port),
            false);
        Row.Port.HorizontalAlignment(winrt::HorizontalAlignment::Left);
        Row.Port.Width(160);
        Row.Path = winrt::TextBox();
        Row.Path.Text(winrt::to_hstring(Configuration.Path));
        Row.Path.MinWidth(0);
        Row.Path.HorizontalAlignment(winrt::HorizontalAlignment::Stretch);
        // Parent() is unavailable until XAML attaches the visual tree. Keep
        // the row returned by the builder while configuring its columns.
        auto PathRow = ::AddSettingRow(Row.Container, Row.Path,
            L"Plan9SharePathLabel", L"Plan9SharePathHelp", true);
        winrt::Windows::UI::Xaml::Controls::Button Browse;
        winrt::Windows::UI::Xaml::Controls::FontIcon FolderIcon;
        FolderIcon.FontFamily(winrt::Windows::UI::Xaml::Media::FontFamily(L"Segoe MDL2 Assets"));
        FolderIcon.Glyph(L"\xE8B7");
        FolderIcon.FontSize(16);
        Browse.Content(FolderIcon);
        Browse.Width(36);
        Browse.Padding(winrt::ThicknessHelper::FromUniformLength(0));
        Browse.HorizontalContentAlignment(winrt::HorizontalAlignment::Center);
        Browse.VerticalAlignment(winrt::VerticalAlignment::Bottom);
        winrt::AutomationProperties::SetName(Browse, ::GetSettingsString(L"Plan9BrowseFolder"));
        winrt::ToolTipService::SetToolTip(Browse, winrt::box_value(::GetSettingsString(L"Plan9BrowseFolder")));
        winrt::AutomationProperties::SetAutomationId(Browse, L"Plan9Browse");
        Browse.Click([Weak = this->get_weak(), Target = winrt::make_weak(Row.Path)](
            winrt::IInspectable const&, winrt::RoutedEventArgs const&)
        {
            auto Instance = Weak.get();
            auto Path = Target.get();
            if (!Instance || !Path) return;
            try
            {
                winrt::com_ptr<IFileOpenDialog> Dialog;
                winrt::check_hresult(::CoCreateInstance(CLSID_FileOpenDialog, nullptr,
                    CLSCTX_INPROC_SERVER, IID_PPV_ARGS(Dialog.put())));
                DWORD Options = 0;
                winrt::check_hresult(Dialog->GetOptions(&Options));
                winrt::check_hresult(Dialog->SetOptions(Options | FOS_PICKFOLDERS |
                    FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | FOS_DONTADDTORECENT));
                winrt::check_hresult(Dialog->SetTitle(::GetSettingsString(L"Plan9BrowseFolder").c_str()));
                auto Result = Dialog->Show(Instance->m_WindowHandle);
                if (Result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return;
                winrt::check_hresult(Result);
                winrt::com_ptr<IShellItem> Item;
                winrt::check_hresult(Dialog->GetResult(Item.put()));
                LPWSTR Selected = nullptr;
                winrt::check_hresult(Item->GetDisplayName(SIGDN_FILESYSPATH, &Selected));
                auto Free = Mile::ScopeExitTaskHandler([&]() { ::CoTaskMemFree(Selected); });
                Path.Text(winrt::hstring(Selected));
            }
            catch (...) { ::ShowSettingsError(Instance->m_WindowHandle); }
        });
        winrt::ColumnDefinition PathColumn;
        winrt::ColumnDefinition BrowseColumn;
        BrowseColumn.Width(winrt::GridLengthHelper::Auto());
        PathRow.ColumnDefinitions().Append(PathColumn);
        PathRow.ColumnDefinitions().Append(BrowseColumn);
        PathRow.ColumnSpacing(8);
        winrt::Grid::SetColumnSpan(PathRow.Children().GetAt(0).as<winrt::FrameworkElement>(), 2);
        winrt::Grid::SetRow(Browse, 1);
        winrt::Grid::SetColumn(Browse, 1);
        PathRow.Children().Append(Browse);
        winrt::Grid Options;
        Options.ColumnSpacing(16);
        Options.RowSpacing(4);
        Options.ColumnDefinitions().Append(winrt::ColumnDefinition());
        Options.ColumnDefinitions().Append(winrt::ColumnDefinition());
        Row.Container.Children().Append(Options);
        Row.ReadOnly = ::AddSettingOption(Options, 0, L"Plan9ShareReadOnlyLabel",
            L"Plan9ShareReadOnlyHelp", Configuration.ReadOnly);
        Row.AutoMount = ::AddSettingOption(Options, 1, L"Plan9AutoMountLabel",
            L"Plan9AutoMountHelp", Configuration.AutoMount);
        Row.LinuxMetadata = ::AddSettingOption(Options, 2, L"Plan9LinuxMetadataLabel",
            L"Plan9LinuxMetadataHelp", Configuration.LinuxMetadata);
        Row.CaseSensitive = ::AddSettingOption(Options, 3, L"Plan9CaseSensitiveLabel",
            L"Plan9CaseSensitiveHelp", Configuration.CaseSensitive);
        Row.UseShareRootIdentity = ::AddSettingOption(Options, 4, L"Plan9UseShareRootIdentityLabel",
            L"Plan9UseShareRootIdentityHelp", Configuration.UseShareRootIdentity);
        Row.AllowOptions = ::AddSettingOption(Options, 5, L"Plan9AllowOptionsLabel",
            L"Plan9AllowOptionsHelp", Configuration.AllowOptions);
        Row.AllowSubPaths = ::AddSettingOption(Options, 6, L"Plan9AllowSubPathsLabel",
            L"Plan9AllowSubPathsHelp", Configuration.AllowSubPaths);
        Row.UnlimitedConnections = ::AddSettingOption(Options, 7, L"Plan9UnlimitedConnectionsLabel",
            L"Plan9UnlimitedConnectionsHelp", Configuration.UnlimitedConnections);
        Row.AllowedFiles = ::AddSettingTextBox(Row.Container, L"Plan9AllowedFilesLabel",
            L"Plan9AllowedFilesHelp", ::MakeSettingLines(Configuration.AllowedFiles), false);
        Row.AllowedFiles.AcceptsReturn(true);
        Row.AllowedFiles.MinHeight(64);

        winrt::Windows::UI::Xaml::Controls::Button RemoveButton;
        winrt::AutomationProperties::SetAutomationId(RemoveButton, L"Plan9Remove");
        RemoveButton.Content(winrt::box_value(
            ::GetSettingsString(L"Remove")));
        RemoveButton.Click([
            Weak = this->get_weak(),
            WeakContainer = winrt::make_weak(Row.Container)](
                winrt::IInspectable const& Sender,
                winrt::RoutedEventArgs const& Arguments)
        {
            UNREFERENCED_PARAMETER(Sender);
            UNREFERENCED_PARAMETER(Arguments);

            auto Instance = Weak.get();
            if (!Instance)
            {
                return;
            }
            try
            {
                auto Container = WeakContainer.get();
                if (!Container)
                {
                    return;
                }
                std::uint32_t Index = 0;
                if (!Instance->Plan9SharePanel().Children().IndexOf(
                    Container, Index))
                {
                    return;
                }
                Instance->Plan9SharePanel().Children().RemoveAt(Index);
                auto& Settings = Instance->m_Plan9ShareSettings;
                Settings.erase(Settings.begin() + Index);
                Instance->m_SelectedNavigation = L"TabShares";
                Instance->RebuildNavigation();
            }
            catch (...)
            {
                ::ShowSettingsError(Instance->m_WindowHandle);
            }
        });
        Row.Container.Children().Append(RemoveButton);
        this->m_Plan9ShareSettings.push_back(Row);
        try
        {
            this->Plan9SharePanel().Children().Append(Row.Container);
        }
        catch (...)
        {
            this->m_Plan9ShareSettings.pop_back();
            throw;
        }
        Row.Name.LostFocus([Weak = this->get_weak()](auto const&, auto const&)
        {
            if (auto Page = Weak.get()) Page->RefreshNavigationLabels();
        });
        if (!this->m_PopulatingControls)
            this->m_SelectedNavigation = L"DevicePlan9" + std::to_wstring(this->m_Plan9ShareSettings.size() - 1);
        this->RebuildNavigation();
    }

    void VirtualMachineSettingsPage::AddPlan9ShareButtonClick(
        winrt::IInspectable const& Sender,
        winrt::RoutedEventArgs const& Arguments)
    {
        UNREFERENCED_PARAMETER(Sender);
        UNREFERENCED_PARAMETER(Arguments);

        try
        {
            NanaBox::Plan9ShareConfiguration Configuration;
            Configuration.Port = 50001;
            this->AddPlan9Share(Configuration);
        }
        catch (...)
        {
            ::ShowSettingsError(this->m_WindowHandle);
        }
    }

    void VirtualMachineSettingsPage::AddVirtualSmbShare(
        NanaBox::VirtualSmbShareConfiguration const& Configuration, bool Existing)
    {
        VirtualSmbShareSettings Row;
        Row.Container = winrt::StackPanel();
        Row.Container.Spacing(4);
        Row.Container.Margin(winrt::ThicknessHelper::FromLengths(
            8, 0, 0, 8));
        Row.ReadOnly = ::AddSettingCheckBox(
            Row.Container,
            L"VirtualSmbShareReadOnlyLabel",
            L"VirtualSmbShareReadOnlyHelp",
            Configuration.ReadOnly,
            false);
        Row.AutoMount = ::AddSettingCheckBox(Row.Container, L"VirtualSmbAutoMountLabel",
            L"VirtualSmbAutoMountHelp", Configuration.AutoMount, false);
        Row.NoDirectmap = ::AddSettingCheckBox(Row.Container, L"VirtualSmbNoDirectmapLabel",
            L"VirtualSmbNoDirectmapHelp", Configuration.NoDirectmap, false);
        Row.Path = ::AddSettingTextBox(
            Row.Container,
            L"VirtualSmbSharePathLabel",
            L"VirtualSmbSharePathHelp",
            winrt::to_hstring(Configuration.Path),
            false);
        Row.Name = ::AddSettingTextBox(
            Row.Container,
            L"VirtualSmbShareNameLabel",
            L"VirtualSmbShareNameHelp",
            winrt::to_hstring(Configuration.Name),
            false);

        winrt::StackPanel Advanced;
        Advanced.Spacing(4);
        Advanced.Visibility(winrt::Visibility::Collapsed);
        winrt::CheckBox ShowOptions;
        ShowOptions.Content(winrt::box_value(::GetSettingsString(L"VirtualSmbShowOptions")));
        winrt::AutomationProperties::SetAutomationId(ShowOptions, L"VirtualSmbShowOptions");
        ShowOptions.IsChecked(!Configuration.Options.empty());
        Advanced.Visibility(Configuration.Options.empty()?winrt::Visibility::Collapsed:winrt::Visibility::Visible);
        ShowOptions.Checked([Weak = winrt::make_weak(Advanced)](auto const&, auto const&)
        {
            if (auto Panel = Weak.get()) Panel.Visibility(winrt::Visibility::Visible);
        });
        ShowOptions.Unchecked([Weak = winrt::make_weak(Advanced)](auto const&, auto const&)
        {
            if (auto Panel = Weak.get()) Panel.Visibility(winrt::Visibility::Collapsed);
        });
        Row.Container.Children().Append(ShowOptions);
        for (auto Key : ::NanaBox::VirtualSmbDirectoryOptions)
        {
            auto Prefix = L"VirtualSmbOption" + std::wstring(winrt::to_hstring(Key).c_str());
            winrt::ComboBox Choice;
            Choice.HorizontalAlignment(winrt::HorizontalAlignment::Stretch);
            for (auto const& [Id, Resource] : {std::pair{L"Default",L"VirtualSmbOptionDefault"},
                std::pair{L"Enabled",L"VirtualSmbOptionEnabled"},std::pair{L"Disabled",L"VirtualSmbOptionDisabled"}})
            {
                winrt::Windows::UI::Xaml::Controls::ComboBoxItem Item;
                Item.Content(winrt::box_value(::GetSettingsString(Resource)));
                winrt::AutomationProperties::SetAutomationId(Item, winrt::hstring(Prefix + Id));
                Choice.Items().Append(Item);
            }
            auto It = Configuration.Options.find(Key);
            Choice.SelectedIndex(It == Configuration.Options.end() ? 0 : It->second ? 1 : 2);
            ::AddSettingRow(Advanced, Choice, (Prefix + L"Label").c_str(), (Prefix + L"Help").c_str(), true);
            Row.Options.emplace(Key, Choice);
        }
        Row.Container.Children().Append(Advanced);
        Row.ReadOnly.IsEnabled(!Existing);
        Row.NoDirectmap.IsEnabled(!Existing);
        Row.Path.IsEnabled(!Existing);
        Row.Name.IsEnabled(!Existing);
        for (auto const& [Key, Control] : Row.Options) Control.IsEnabled(!Existing);

        winrt::Windows::UI::Xaml::Controls::Button RemoveButton;
        RemoveButton.IsEnabled(!Existing);
        winrt::AutomationProperties::SetAutomationId(RemoveButton, L"SmbRemove");
        RemoveButton.Content(winrt::box_value(
            ::GetSettingsString(L"Remove")));
        RemoveButton.Click([
            Weak = this->get_weak(),
            WeakContainer = winrt::make_weak(Row.Container)](
                winrt::IInspectable const& Sender,
                winrt::RoutedEventArgs const& Arguments)
        {
            UNREFERENCED_PARAMETER(Sender);
            UNREFERENCED_PARAMETER(Arguments);

            auto Instance = Weak.get();
            if (!Instance)
            {
                return;
            }
            try
            {
                auto Container = WeakContainer.get();
                if (!Container)
                {
                    return;
                }
                std::uint32_t Index = 0;
                if (!Instance->VirtualSmbSharePanel().Children().IndexOf(
                    Container, Index))
                {
                    return;
                }
                Instance->VirtualSmbSharePanel().Children().RemoveAt(Index);
                auto& Settings = Instance->m_VirtualSmbShareSettings;
                Settings.erase(Settings.begin() + Index);
                Instance->m_SelectedNavigation = L"TabShares";
                Instance->RebuildNavigation();
            }
            catch (...)
            {
                ::ShowSettingsError(Instance->m_WindowHandle);
            }
        });
        Row.Container.Children().Append(RemoveButton);
        this->m_VirtualSmbShareSettings.push_back(Row);
        try
        {
            this->VirtualSmbSharePanel().Children().Append(Row.Container);
        }
        catch (...)
        {
            this->m_VirtualSmbShareSettings.pop_back();
            throw;
        }
        Row.Name.LostFocus([Weak = this->get_weak()](auto const&, auto const&)
        {
            if (auto Page = Weak.get()) Page->RefreshNavigationLabels();
        });
        if (!this->m_PopulatingControls)
            this->m_SelectedNavigation = L"DeviceSmb" + std::to_wstring(this->m_VirtualSmbShareSettings.size() - 1);
        this->RebuildNavigation();
    }

    void VirtualMachineSettingsPage::AddVirtualSmbShareButtonClick(
        winrt::IInspectable const& Sender,
        winrt::RoutedEventArgs const& Arguments)
    {
        UNREFERENCED_PARAMETER(Sender);
        UNREFERENCED_PARAMETER(Arguments);

        try
        {
            NanaBox::VirtualSmbShareConfiguration Configuration;
            this->AddVirtualSmbShare(Configuration);
        }
        catch (...)
        {
            ::ShowSettingsError(this->m_WindowHandle);
        }
    }
}
