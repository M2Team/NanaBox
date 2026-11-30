#pragma once

#include "QuickStartPage.g.h"

#include <Windows.h>

#include <string>
#include <functional>
#include <vector>
#include <cstdint>
#include <winrt/Windows.UI.Xaml.Input.h>

namespace winrt
{
    using Windows::Foundation::IInspectable;
    using Windows::UI::Xaml::RoutedEventArgs;
}

namespace winrt::NanaBox::implementation
{
    struct QuickStartPage : QuickStartPageT<QuickStartPage>
    {
    public:

        QuickStartPage(
            _In_ HWND WindowHandle = nullptr,
            _Out_opt_ std::wstring* ConfigurationFilePath = nullptr,
            std::wstring const& HistoryKey = {},
            std::function<void(std::wstring const&)> Launcher = {},
            std::function<std::string(std::string const&)> GuestFilesystemAction = {});

        ~QuickStartPage();

        void InitializeComponent();
        void WorkspaceScopeChanged(winrt::IInspectable const&, winrt::Windows::UI::Xaml::Controls::SelectionChangedEventArgs const&);
        void AddWorkspaceFolderButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void RemoveWorkspaceFolderButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void WorkspaceDoubleTapped(winrt::IInspectable const&, winrt::Windows::UI::Xaml::Input::DoubleTappedRoutedEventArgs const&);
        void WorkspaceSelectionChanged(winrt::IInspectable const&, winrt::Windows::UI::Xaml::Controls::SelectionChangedEventArgs const&);
        void WorkspaceSearchChanged(winrt::IInspectable const&, winrt::Windows::UI::Xaml::Controls::TextChangedEventArgs const&);
        void RefreshWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void AddWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget StartWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget RefreshWorkspaceConfigurationClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget StopWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void WorkspaceSettingsButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void WorkspaceFolderButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void RemoveWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget ClearWorkspacesButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);

        void LaunchVirtualMachineButtonClick(
            winrt::IInspectable const& sender,
            winrt::RoutedEventArgs const& e);

        void CreateVirtualMachineButtonClick(
            winrt::IInspectable const& sender,
            winrt::RoutedEventArgs const& e);

        void VirtualMachineSettingsButtonClick(
            winrt::IInspectable const& sender,
            winrt::RoutedEventArgs const& e);

        void CreateVirtualHardDiskButtonClick(
            winrt::IInspectable const& sender,
            winrt::RoutedEventArgs const& e);

        void ResizeVirtualHardDiskButtonClick(
            winrt::IInspectable const& sender,
            winrt::RoutedEventArgs const& e);

        void CompactVirtualHardDiskButtonClick(
            winrt::IInspectable const& sender,
            winrt::RoutedEventArgs const& e);

        winrt::fire_and_forget LayersButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        void HostNetworkButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);
        winrt::fire_and_forget GuestFilesButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&);

        void AboutButtonClick(
            winrt::IInspectable const& sender,
            winrt::RoutedEventArgs const& e);

    private:

        struct Workspace
        {
            std::wstring Path, Name, Guest, ServiceName, ServiceRoot, SourcePath;
            std::string ManagedId, RuntimeState, StartPolicy;
            bool Managed = false;
            std::uint32_t Processors = 0;
            std::uint64_t Memory = 0;
            bool Exists = false, Valid = false;
        };
        std::function<void(std::wstring const&)> m_Launcher;
        std::function<std::string(std::string const&)> m_GuestFilesystemAction;
        bool m_DefaultDesktopFilesystemBackend = false;
        std::wstring m_HistoryKey;
        std::vector<std::wstring> m_HistoryPaths, m_FolderPaths;
        std::wstring m_ActiveFolder;
        bool m_RebuildingScopes = false;
        void ReloadWorkspaceScopes();
        std::vector<Workspace> m_Workspaces;
        winrt::Windows::UI::Xaml::DispatcherTimer m_Timer{nullptr};
        winrt::handle m_SettingsThread;
        bool m_Refreshing = false, m_RefreshPending = false;
        ULONGLONG m_LastManagedRefresh = 0;
        winrt::fire_and_forget RefreshWorkspaces(bool Force);
        void RenderWorkspaces();
        void UpdateWorkspaceActions();
        std::wstring SelectedWorkspacePath();
        std::wstring BrowseWorkspace();
        void LaunchWorkspace(std::wstring const& Path);
        void OpenWorkspaceSettings(std::wstring const& Path);

        HWND m_WindowHandle;
        std::wstring* m_ConfigurationFilePath;
    };
}

namespace winrt::NanaBox::factory_implementation
{
    struct QuickStartPage :
        QuickStartPageT<QuickStartPage, implementation::QuickStartPage>
    {
    };
}
