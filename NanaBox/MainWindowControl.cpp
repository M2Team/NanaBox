#include "pch.h"
#include "MainWindowControl.h"
#if __has_include("MainWindowControl.g.cpp")
#include "MainWindowControl.g.cpp"
#endif

#include <ShObjIdl_core.h>
#include <winrt/Windows.UI.Xaml.Automation.h>

namespace winrt
{
    using Windows::UI::Xaml::Controls::AppBarToggleButton;
}

namespace winrt::NanaBox::implementation
{
    MainWindowControl::MainWindowControl(
        _In_ HWND WindowHandle, bool EnableStore) :
        m_WindowHandle(WindowHandle)
    {
        UNREFERENCED_PARAMETER(EnableStore);
    }

    void MainWindowControl::InitializeComponent()
    {
        MainWindowControlT::InitializeComponent();
        this->m_TogglesReady = true;


    }

    void MainWindowControl::SetNetworkAdapters(
        std::vector<::NanaBox::NetworkAdapterConfiguration> const& Adapters,
        bool Enabled, std::function<void(size_t, bool)> ChangeConnection)
    {
        using namespace winrt::Windows::UI::Xaml::Controls;
        auto Items = this->NetworkFlyout().Items();
        Items.Clear();
        this->NetworkMenuButton().IsEnabled(Enabled && !Adapters.empty());
        for (size_t Index = 0; Index < Adapters.size(); ++Index)
        {
            auto const& Adapter = Adapters[Index];
            MenuFlyoutSubItem Device;
            auto Name = Adapter.Name.empty()
                ? Mile::WinRT::GetLocalizedString(L"MainWindow/NetworkAdapter") + L" " + winrt::to_hstring(Index + 1)
                : winrt::to_hstring(Adapter.Name);
            Device.Text(Name);
            winrt::Windows::UI::Xaml::Automation::AutomationProperties::SetAutomationId(
                Device, L"NetworkAdapter" + winrt::to_hstring(Index));
            for (bool Connected : {true, false})
            {
                ToggleMenuFlyoutItem Action;
                Action.Text(Mile::WinRT::GetLocalizedString(Connected
                    ? L"MainWindow/ConnectAdapter" : L"MainWindow/DisconnectAdapter"));
                Action.IsChecked(Adapter.Connected == Connected);
                Action.IsEnabled(Enabled && Adapter.Connected != Connected);
                winrt::Windows::UI::Xaml::Automation::AutomationProperties::SetAutomationId(
                    Action, (Connected ? L"ConnectAdapter" : L"DisconnectAdapter") + winrt::to_hstring(Index));
                Action.Click([ChangeConnection, Index, Connected](auto const&, auto const&)
                {
                    if (ChangeConnection) ChangeConnection(Index, Connected);
                });
                Device.Items().Append(Action);
            }
            Items.Append(Device);
        }
    }

    void MainWindowControl::SetToggleState(winrt::Windows::UI::Xaml::Controls::AppBarToggleButton const& Button, bool Checked)
    {
        const bool Previous = this->m_SynchronizingToggle;
        this->m_SynchronizingToggle = true;
        auto Restore = Mile::ScopeExitTaskHandler([&]() { this->m_SynchronizingToggle = Previous; });
        Button.IsChecked(Checked);
    }

    void MainWindowControl::EnhancedSessionButtonChanged(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(e);
        if (!this->m_TogglesReady || this->m_SynchronizingToggle) return;

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            (winrt::unbox_value<bool>(
                sender.as<winrt::AppBarToggleButton>().IsChecked())
                ? MAKEWPARAM(
                    NanaBox::MainWindowCommands::EnterEnhancedSession,
                    BN_CLICKED)
                : MAKEWPARAM(
                    NanaBox::MainWindowCommands::EnterBasicSession,
                    BN_CLICKED)),
            0);
    }

    void MainWindowControl::FullScreenButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            MAKEWPARAM(
                NanaBox::MainWindowCommands::EnterFullScreen,
                BN_CLICKED),
            0);
    }

    void MainWindowControl::PauseVirtualMachineButtonChanged(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(e);
        if (!this->m_TogglesReady || this->m_SynchronizingToggle) return;

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            (winrt::unbox_value<bool>(
                sender.as<winrt::AppBarToggleButton>().IsChecked())
                ? MAKEWPARAM(
                    NanaBox::MainWindowCommands::PauseVirtualMachine,
                    BN_CLICKED)
                : MAKEWPARAM(
                    NanaBox::MainWindowCommands::ResumeVirtualMachine,
                    BN_CLICKED)),
            0);
    }

    void MainWindowControl::PowerActionClick(winrt::IInspectable const& Sender, winrt::RoutedEventArgs const&)
    {
        auto Action = winrt::unbox_value<winrt::hstring>(
            Sender.as<winrt::Windows::UI::Xaml::Controls::MenuFlyoutItem>().Tag());
        unsigned Command = NanaBox::MainWindowCommands::ShutdownVirtualMachine;
        if (Action == L"PowerOff") Command = NanaBox::MainWindowCommands::PowerOffVirtualMachine;
        else if (Action == L"Restart") Command = NanaBox::MainWindowCommands::RestartVirtualMachine;
        else if (Action == L"ForceRestart") Command = NanaBox::MainWindowCommands::ForceRestartVirtualMachine;
        ::PostMessageW(this->m_WindowHandle, WM_COMMAND, MAKEWPARAM(Command, BN_CLICKED), 0);
    }

    void MainWindowControl::NativeCheckpointsClick(winrt::IInspectable const&,winrt::RoutedEventArgs const&)
    {::PostMessageW(this->m_WindowHandle,WM_COMMAND,MAKEWPARAM(NanaBox::MainWindowCommands::NativeCheckpoints,BN_CLICKED),0);}

    void MainWindowControl::RestartVirtualMachineButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            MAKEWPARAM(
                NanaBox::MainWindowCommands::RestartVirtualMachine,
                BN_CLICKED),
            0);
    }

    void MainWindowControl::VirtualMachineSettingsButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            MAKEWPARAM(
                NanaBox::MainWindowCommands::VirtualMachineSettings,
                BN_CLICKED),
            0);
    }

    void MainWindowControl::RedirectKeyboardNavigationButtonChanged(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(e);
        if (!this->m_TogglesReady || this->m_SynchronizingToggle) return;

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            (winrt::unbox_value<bool>(
                sender.as<winrt::AppBarToggleButton>().IsChecked())
                ? MAKEWPARAM(
                    NanaBox::MainWindowCommands::RedirectKeyboardNavigation,
                    BN_CLICKED)
                : MAKEWPARAM(
                    NanaBox::MainWindowCommands::ReleaseKeyboardNavigation,
                    BN_CLICKED)),
            0);
    }

    void MainWindowControl::RestoreVirtualMachineWindowSizeButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            MAKEWPARAM(
                NanaBox::MainWindowCommands::RestoreVirtualMachineWindowSize,
                BN_CLICKED),
            0);
    }

    void MainWindowControl::TypeClipboardTextButtonClick(
        winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        ::PostMessageW(this->m_WindowHandle, WM_COMMAND,
            MAKEWPARAM(NanaBox::MainWindowCommands::TypeClipboardText, BN_CLICKED), 0);
    }

    void MainWindowControl::CopyScreenshotButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            MAKEWPARAM(
                NanaBox::MainWindowCommands::CopyScreenshot,
                BN_CLICKED),
            0);
    }

    void MainWindowControl::RecordVideoButtonChanged(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);
        if (!this->m_TogglesReady || this->m_SynchronizingToggle) return;

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            MAKEWPARAM(
                NanaBox::MainWindowCommands::ToggleRecording,
                BN_CLICKED),
            0);
    }

    void MainWindowControl::CreateVirtualHardDiskButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            MAKEWPARAM(
                NanaBox::MainWindowCommands::CreateVirtualHardDisk,
                BN_CLICKED),
            0);
    }

    void MainWindowControl::ResizeVirtualHardDiskButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            MAKEWPARAM(
                NanaBox::MainWindowCommands::ResizeVirtualHardDisk,
                BN_CLICKED),
            0);
    }

    void MainWindowControl::CompactVirtualHardDiskButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            MAKEWPARAM(
                NanaBox::MainWindowCommands::CompactVirtualHardDisk,
                BN_CLICKED),
            0);
    }

    void MainWindowControl::AboutButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::PostMessageW(
            this->m_WindowHandle,
            WM_COMMAND,
            MAKEWPARAM(
                NanaBox::MainWindowCommands::About,
                BN_CLICKED),
            0);
    }

}
