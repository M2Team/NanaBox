#include "pch.h"
#include "RuntimePresence.h"
#include "QuickStartPage.h"
#if __has_include("QuickStartPage.g.cpp")
#include "QuickStartPage.g.cpp"
#endif

#include "Utils.h"

#include "NanaBoxResources.h"

#include <ShlObj.h>

#include "ConfigurationManager.h"
#include "WorkspaceHistory.h"
#include "WorkspaceCatalog.h"
#include "GuestFilesystemCatalogView.h"
#include "RuntimeService.h"
#include "HcsLayerView.h"
#include "HostCompute.h"
#include "GuestFilesystemSessionClient.h"
#include <winrt/Windows.UI.Xaml.Input.h>
#include <filesystem>
#include <shellapi.h>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <chrono>
#include <winrt/Windows.UI.Text.h>
#include <string_view>

namespace
{
    struct WelcomeString { wchar_t const* Key; wchar_t const* English; wchar_t const* Chinese; };
    constexpr WelcomeString WelcomeStrings[] = {
        {L"WorkspaceFolderShort", L"Folder", L"\u6587\u4ef6\u5939"},
        {L"WorkspaceRemoveShort", L"Remove", L"\u79fb\u9664"},
        {L"WorkspaceFolderCount", L"workspaces", L"\u4e2a\u5de5\u4f5c\u533a"},
        {L"WorkspaceConfigCount", L"configurations", L"\u4e2a\u865a\u62df\u673a\u914d\u7f6e"},
        {L"WorkspaceSelectMachine", L"Select a virtual machine", L"\u9009\u62e9\u4e00\u53f0\u865a\u62df\u673a"},
        {L"WorkspaceScanIncomplete", L"Some entries could not be scanned or the scan limit was reached. Choose a more specific workspace folder.", L"\u90e8\u5206\u9879\u76ee\u672a\u80fd\u626b\u63cf\u6216\u5df2\u8fbe\u5230\u626b\u63cf\u4e0a\u9650\uff0c\u8bf7\u9009\u62e9\u66f4\u5177\u4f53\u7684\u5de5\u4f5c\u533a\u76ee\u5f55\u3002"},
        {L"WorkspaceFolderUnavailable", L"The workspace folder is unavailable. Reconnect it or remove it from the library.", L"\u5de5\u4f5c\u533a\u76ee\u5f55\u4e0d\u53ef\u7528\u3002\u8bf7\u6062\u590d\u76ee\u5f55\u8fde\u63a5\uff0c\u6216\u5c06\u5176\u4ece\u7ba1\u7406\u5217\u8868\u79fb\u9664\u3002"},
        {L"WorkspaceFolderEmpty", L"This workspace has no .7b configurations. Add configurations to this folder, then refresh.", L"\u6b64\u5de5\u4f5c\u533a\u4e2d\u6ca1\u6709 .7b \u914d\u7f6e\u3002\u5c06\u914d\u7f6e\u653e\u5165\u76ee\u5f55\u540e\u5237\u65b0\u5373\u53ef\u3002"},
        {L"WorkspaceFolderTitle", L"Choose a folder containing virtual machine configurations", L"\u9009\u62e9\u5305\u542b\u865a\u62df\u673a\u914d\u7f6e\u7684\u5de5\u4f5c\u533a\u76ee\u5f55"},
        {L"WorkspaceFolderRemove", L"Remove this workspace from the library", L"\u4ece\u7ba1\u7406\u5217\u8868\u79fb\u9664\u6b64\u5de5\u4f5c\u533a"},
        {L"WorkspaceFolderAdd", L"Add workspace folder", L"\u6dfb\u52a0\u5de5\u4f5c\u533a\u76ee\u5f55"},
        {L"WorkspaceScopeChoose", L"Choose a workspace", L"\u9009\u62e9\u5de5\u4f5c\u533a"},
        {L"WorkspaceScopeRecent", L"All virtual machines", L"全部虚拟机"},
        {L"WorkspaceTitle", L"NanaBox \u2014 Virtual machines", L"NanaBox \u2014 \u865a\u62df\u673a"},
        {L"WorkspaceHeading", L"Your virtual machine library", L"\u865a\u62df\u673a\u7ba1\u7406"},
        {L"WorkspaceSubtitle", L"Pick up where you left off, or organize machines into a workspace.", L"\u7ee7\u7eed\u6700\u8fd1\u7684\u5de5\u4f5c\uff0c\u6216\u901a\u8fc7\u5de5\u4f5c\u533a\u76ee\u5f55\u7ec4\u7ec7\u865a\u62df\u673a\u3002"},
        {L"WorkspaceActions", L"Get started", L"\u5feb\u901f\u5f00\u59cb"},
        {L"WorkspaceHostNetwork", L"Host network manager", L"宿主网络管理"},
        {L"WorkspaceStarting", L"Starting", L"正在启动"},
        {L"WorkspaceRunning", L"Running", L"运行中"},
        {L"WorkspacePaused", L"Paused", L"已暂停"},
        {L"WorkspaceStopping", L"Stopping", L"正在停止"},
        {L"WorkspaceStopped", L"Stopped", L"已停止"},
        {L"WorkspaceStateUnknown", L"State unavailable", L"状态暂不可用"},
        {L"WorkspaceAutoAlways", L"Starts with Windows", L"随 Windows 启动"},
        {L"WorkspaceAutoResume", L"Resumes when previously running", L"恢复上次运行状态"},
        {L"WorkspaceRegistered", L"Service registered", L"已注册到服务"},
        {L"WorkspaceStop", L"Stop", L"停止"},
        {L"WorkspaceRuntimeUnavailable", L"Some registered virtual machines could not be refreshed. Their state remains unconfirmed.", L"部分已注册虚拟机暂时无法刷新，其状态尚未确认。"},
        {L"WorkspaceApplyConfiguration", L"Apply saved configuration", L"应用已保存的配置"},
        {L"WorkspaceGuestFiles", L"Guest files", L"客体文件"},
        {L"WorkspaceLayers", L"Container storage layers", L"容器存储层"},
        {L"WorkspaceTools", L"Virtual disk tools", L"\u865a\u62df\u78c1\u76d8\u5de5\u5177"},
        {L"WorkspaceOpen", L"Open and start", L"\u6253\u5f00\u5e76\u542f\u52a8"},
        {L"WorkspaceNew", L"Create virtual machine", L"\u521b\u5efa\u865a\u62df\u673a"},
        {L"WorkspaceAdd", L"Add existing virtual machine", L"\u6dfb\u52a0\u73b0\u6709\u865a\u62df\u673a"},
        {L"WorkspaceBrowseSettings", L"Open settings file", L"\u6253\u5f00\u865a\u62df\u673a\u8bbe\u7f6e"},
        {L"WorkspaceCreateDisk", L"Create virtual disk", L"\u521b\u5efa\u865a\u62df\u78c1\u76d8"},
        {L"WorkspaceResizeDisk", L"Resize virtual disk", L"\u8c03\u6574\u78c1\u76d8\u5bb9\u91cf"},
        {L"WorkspaceCompactDisk", L"Compact virtual disk", L"\u538b\u7f29\u865a\u62df\u78c1\u76d8"},
        {L"WorkspaceAbout", L"About NanaBox", L"\u5173\u4e8e NanaBox"},
        {L"WorkspaceRecent", L"Virtual machines", L"虚拟机"},
        {L"WorkspaceSearch", L"Search by name, OS or path", L"\u6309\u540d\u79f0\u3001\u7cfb\u7edf\u6216\u8def\u5f84\u641c\u7d22"},
        {L"WorkspaceRefresh", L"Refresh", L"\u5237\u65b0"},
        {L"WorkspaceClear", L"Clear history", L"\u6e05\u9664\u5386\u53f2\u8bb0\u5f55"},
        {L"WorkspaceStart", L"Start", L"\u542f\u52a8"},
        {L"WorkspaceSettings", L"Settings", L"\u8bbe\u7f6e"},
        {L"WorkspaceFolder", L"Open folder", L"\u6253\u5f00\u6240\u5728\u6587\u4ef6\u5939"},
        {L"WorkspaceRemove", L"Remove from history", L"\u79fb\u9664\u5386\u53f2\u8bb0\u5f55"},
        {L"WorkspaceEmpty", L"No recent virtual machines. Create a new virtual machine or add an existing configuration to get started.", L"\u6682\u65e0\u6700\u8fd1\u4f7f\u7528\u7684\u865a\u62df\u673a\u3002\u53ef\u4ee5\u521b\u5efa\u865a\u62df\u673a\uff0c\u6216\u6dfb\u52a0\u5df2\u6709\u7684\u865a\u62df\u673a\u914d\u7f6e\u3002"},
        {L"WorkspaceNoMatches", L"No virtual machines match your search.", L"\u6ca1\u6709\u7b26\u5408\u641c\u7d22\u6761\u4ef6\u7684\u865a\u62df\u673a\u3002"},
        {L"WorkspaceLoading", L"Loading virtual machines\u2026", L"\u6b63\u5728\u52a0\u8f7d\u865a\u62df\u673a\u2026"},
        {L"WorkspaceReady", L"Select a virtual machine to start it or change its settings.", L"\u9009\u62e9\u4e00\u53f0\u865a\u62df\u673a\uff0c\u5373\u53ef\u542f\u52a8\u6216\u4fee\u6539\u8bbe\u7f6e\u3002"},
        {L"WorkspaceMissing", L"Configuration file unavailable", L"\u914d\u7f6e\u6587\u4ef6\u4e0d\u53ef\u7528"},
        {L"WorkspaceInvalid", L"Configuration could not be read", L"\u65e0\u6cd5\u8bfb\u53d6\u914d\u7f6e"},
        {L"WorkspaceUnknown", L"Other operating system", L"\u5176\u4ed6\u64cd\u4f5c\u7cfb\u7edf"},
        {L"WorkspaceCpu", L"vCPU", L"\u4e2a\u865a\u62df\u5904\u7406\u5668"},
        {L"WorkspaceMemory", L"MiB memory", L"MiB \u5185\u5b58"},
        {L"WorkspaceClearConfirm", L"Clear the list of recent virtual machines? Your virtual machine files will be kept.", L"\u6e05\u9664\u6700\u8fd1\u4f7f\u7528\u7684\u865a\u62df\u673a\u5217\u8868\uff1f\u865a\u62df\u673a\u6587\u4ef6\u5c06\u4e88\u4ee5\u4fdd\u7559\u3002"},
        {L"WorkspaceRemoved", L"Removed from the list. The virtual machine files are unchanged.", L"\u5df2\u4ece\u5217\u8868\u79fb\u9664\uff0c\u865a\u62df\u673a\u6587\u4ef6\u672a\u53d7\u5f71\u54cd\u3002"},
        {L"WorkspaceCleared", L"Recent workspace history cleared.", L"\u5df2\u6e05\u9664\u6700\u8fd1\u7684\u5de5\u4f5c\u533a\u5386\u53f2\u8bb0\u5f55\u3002"},
        {L"WorkspaceFileType", L"NanaBox virtual machine configuration", L"NanaBox \u865a\u62df\u673a\u914d\u7f6e"},
        {L"WorkspaceCannotRead", L"The selected virtual machine configuration could not be read. Verify the file location and try again.", L"\u65e0\u6cd5\u8bfb\u53d6\u6240\u9009\u865a\u62df\u673a\u914d\u7f6e\uff0c\u8bf7\u68c0\u67e5\u6587\u4ef6\u4f4d\u7f6e\u540e\u91cd\u8bd5\u3002"},
        {L"WorkspaceHistoryError", L"The recent workspace list could not be updated.", L"\u65e0\u6cd5\u66f4\u65b0\u6700\u8fd1\u7684\u5de5\u4f5c\u533a\u5217\u8868\u3002"},
    };

    winrt::hstring WelcomeText(std::wstring_view Key)
    {
        bool Chinese = PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE;
        for (auto const& Entry : WelcomeStrings)
            if (Key == Entry.Key)
            {
                auto Fallback = Chinese ? Entry.Chinese : Entry.English;
                auto Resource = std::wstring(L"QuickStartPage/") + Entry.Key;
                auto Text = Mile::WinRT::GetLocalizedString(winrt::hstring(Resource), Fallback);
                return Text.empty() || std::wstring_view(Text.c_str()) == Resource ? winrt::hstring(Fallback) : Text;
            }
        return {};
    }

    struct WelcomeBinding { wchar_t const* Name; wchar_t const* Key; wchar_t const* Property; };
    constexpr WelcomeBinding WelcomeBindings[] = {
        {L"WorkspaceScopeBox", L"WorkspaceScopeChoose", L"Name"},
        {L"WorkspaceAddFolderButton", L"WorkspaceFolderAdd", L"Name"},
        {L"WorkspaceRemoveFolderButton", L"WorkspaceFolderRemove", L"Name"},
        {L"QuickStartCreateVirtualMachineButtonText", L"WorkspaceNew", L"Text"},
        {L"QuickStartCreateVirtualMachineButton", L"WorkspaceNew", L"Name"},
        {L"QuickStartLaunchVirtualMachineButtonText", L"WorkspaceOpen", L"Text"},
        {L"QuickStartLaunchVirtualMachineButton", L"WorkspaceOpen", L"Name"},
        {L"QuickStartAddWorkspaceButtonText", L"WorkspaceAdd", L"Text"},
        {L"QuickStartAddWorkspaceButton", L"WorkspaceAdd", L"Name"},
        {L"QuickStartVirtualMachineSettingsButtonText", L"WorkspaceBrowseSettings", L"Text"},
        {L"QuickStartVirtualMachineSettingsButton", L"WorkspaceBrowseSettings", L"Name"},
        {L"QuickStartHostNetworkButtonText", L"WorkspaceHostNetwork", L"Text"},
        {L"WorkspaceStopButtonText", L"WorkspaceStop", L"Text"},
        {L"WorkspaceStopButton", L"WorkspaceStop", L"Name"},
        {L"QuickStartGuestFilesButtonText", L"WorkspaceGuestFiles", L"Text"},
        {L"QuickStartGuestFilesButton", L"WorkspaceGuestFiles", L"Name"},
        {L"QuickStartLayersButtonText", L"WorkspaceLayers", L"Text"},
        {L"QuickStartLayersButton", L"WorkspaceLayers", L"Name"},
        {L"ToolsLabel", L"WorkspaceTools", L"Text"},
        {L"QuickStartCreateVirtualHardDiskButtonText", L"WorkspaceCreateDisk", L"Text"},
        {L"QuickStartCreateVirtualHardDiskButton", L"WorkspaceCreateDisk", L"Name"},
        {L"QuickStartResizeVirtualHardDiskButtonText", L"WorkspaceResizeDisk", L"Text"},
        {L"QuickStartResizeVirtualHardDiskButton", L"WorkspaceResizeDisk", L"Name"},
        {L"QuickStartCompactVirtualHardDiskButtonText", L"WorkspaceCompactDisk", L"Text"},
        {L"QuickStartCompactVirtualHardDiskButton", L"WorkspaceCompactDisk", L"Name"},
        {L"QuickStartAboutButtonText", L"WorkspaceAbout", L"Text"},
        {L"QuickStartAboutButton", L"WorkspaceAbout", L"Name"},
        {L"WorkspaceStartButtonText", L"WorkspaceStart", L"Text"},
        {L"WorkspaceStartButton", L"WorkspaceStart", L"Name"},
        {L"WorkspaceSettingsButtonText", L"WorkspaceSettings", L"Text"},
        {L"WorkspaceSettingsButton", L"WorkspaceSettings", L"Name"},
        {L"WorkspaceFolderButtonText", L"WorkspaceFolder", L"Text"},
        {L"WorkspaceFolderButton", L"WorkspaceFolder", L"Name"},
        {L"WorkspaceRemoveButtonText", L"WorkspaceRemove", L"Text"},
        {L"WorkspaceRemoveButton", L"WorkspaceRemove", L"Name"},
        {L"WorkspaceSearchBox", L"WorkspaceSearch", L"Placeholder"},
        {L"WelcomeHeading", L"WorkspaceHeading", L"Text"},
        {L"WelcomeSubtitle", L"WorkspaceSubtitle", L"Text"},
        {L"ActionsLabel", L"WorkspaceActions", L"Text"},
        {L"RecentLabel", L"WorkspaceRecent", L"Text"},
        {L"WorkspaceRefreshButton", L"WorkspaceRefresh", L"Name"},
        {L"WorkspaceClearButton", L"WorkspaceClear", L"Content"},
    };

    std::wstring Lowercase(std::wstring Text)
    {
        if (!Text.empty()) ::CharLowerBuffW(Text.data(), static_cast<DWORD>(Text.size()));
        return Text;
    }
}



namespace winrt::NanaBox
{
    using namespace ::NanaBox;
}

namespace winrt::NanaBox::implementation
{
    QuickStartPage::QuickStartPage(
        _In_ HWND WindowHandle,
        _Out_opt_ std::wstring* ConfigurationFilePath,
        std::wstring const& HistoryKey,
        std::function<void(std::wstring const&)> Launcher,
        std::function<std::string(std::string const&)> GuestFilesystemAction) :
        m_Launcher(std::move(Launcher)),
        m_GuestFilesystemAction(std::move(GuestFilesystemAction)),
        m_HistoryKey(HistoryKey.empty() ? ::NanaBox::WorkspaceHistory::DefaultKey : HistoryKey),
        m_WindowHandle(WindowHandle),
        m_ConfigurationFilePath(ConfigurationFilePath)
    {
        this->m_DefaultDesktopFilesystemBackend=HistoryKey.empty()&&!this->m_Launcher;
        ::SetWindowTextW(
            this->m_WindowHandle,
            ::WelcomeText(L"WorkspaceTitle").c_str());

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
                TRUE,
                reinterpret_cast<LPARAM>(ApplicationIconHandle));
            ::SendMessageW(
                this->m_WindowHandle,
                WM_SETICON,
                FALSE,
                reinterpret_cast<LPARAM>(ApplicationIconHandle));
        }
    }

    void QuickStartPage::InitializeComponent()
    {
        QuickStartPageT::InitializeComponent();
        using namespace winrt::Windows::UI::Xaml::Controls;
        using Automation = winrt::Windows::UI::Xaml::Automation::AutomationProperties;
        for (auto const& Binding : WelcomeBindings)
        {
            auto Control = this->FindName(Binding.Name);
            auto Text = ::WelcomeText(Binding.Key);
            std::wstring_view Property(Binding.Property);
            if (Property == L"Text")
            {
                if (auto Block = Control.try_as<TextBlock>()) Block.Text(Text);
            }
            else if (Property == L"Name")
            {
                if (auto Element = Control.try_as<winrt::Windows::UI::Xaml::DependencyObject>())
                {
                    Automation::SetName(Element, Text);
                    ToolTipService::SetToolTip(Element, winrt::box_value(Text));
                }
            }
            else if (Property == L"Content")
            {
                if (auto ButtonControl = Control.try_as<ContentControl>()) ButtonControl.Content(winrt::box_value(Text));
            }
            else if (Property == L"Placeholder")
            {
                if (auto Box = Control.try_as<TextBox>())
                {
                    Box.PlaceholderText(Text);
                    Automation::SetName(Box, Text);
                }
            }
        }
        this->SizeChanged([Weak = this->get_weak()](winrt::IInspectable const&, winrt::Windows::UI::Xaml::SizeChangedEventArgs const& Args)
        {
            if (auto Page = Weak.get())
            {
                auto Size = Args.NewSize();
                bool Compact = Size.Height < 620;
                auto Visibility = Compact ? winrt::Windows::UI::Xaml::Visibility::Collapsed
                    : winrt::Windows::UI::Xaml::Visibility::Visible;
                Page->WorkspaceSidebarColumn().Width(winrt::Windows::UI::Xaml::GridLengthHelper::FromPixels(
                    Size.Width < 720 ? 184 : 220));
                Page->WelcomeSidebar().Spacing(Compact ? 5 : 7);
                Page->WelcomeSidebar().Padding(Compact
                    ? winrt::Windows::UI::Xaml::ThicknessHelper::FromLengths(12, 10, 12, 10)
                    : winrt::Windows::UI::Xaml::ThicknessHelper::FromLengths(14, 16, 14, 16));
                Page->ActionsLabel().Visibility(Visibility);
                Page->ToolsLabel().Margin(winrt::Windows::UI::Xaml::ThicknessHelper::FromLengths(
                    4, Compact ? 8 : 22, 0, Compact ? 2 : 5));
                winrt::Windows::UI::Xaml::Controls::Button Actions[] = {
                    Page->QuickStartCreateVirtualMachineButton(), Page->QuickStartLaunchVirtualMachineButton(),
                    Page->QuickStartAddWorkspaceButton(), Page->QuickStartVirtualMachineSettingsButton(),
                    Page->QuickStartCreateVirtualHardDiskButton(), Page->QuickStartResizeVirtualHardDiskButton(),
                    Page->QuickStartCompactVirtualHardDiskButton(), Page->QuickStartAboutButton(), Page->QuickStartHostNetworkButton(),
                    Page->QuickStartGuestFilesButton(), Page->QuickStartLayersButton()
                };
                for (auto const& Action : Actions) Action.MinHeight(Compact ? 32 : 36);
                Page->WelcomeWordmark().Visibility(Visibility);
                Page->WelcomeSubtitle().Visibility(Visibility);
                Page->WorkspaceSelectedName().Visibility(Visibility);
                Page->WorkspaceSummaryText().Visibility(Visibility);
                Page->WelcomeHeader().Padding(Compact
                    ? winrt::Windows::UI::Xaml::ThicknessHelper::FromLengths(20, 12, 20, 12)
                    : winrt::Windows::UI::Xaml::ThicknessHelper::FromLengths(24, 20, 24, 18));
                Page->WelcomeHeading().FontSize(Compact ? 22 : 25);
                Page->WorkspaceFolderButtonText().Text(::WelcomeText(Size.Width < 780
                    ? L"WorkspaceFolderShort" : L"WorkspaceFolder"));
                Page->WorkspaceRemoveButtonText().Text(::WelcomeText(Size.Width < 780
                    ? L"WorkspaceRemoveShort" : L"WorkspaceRemove"));
            }
        });
        this->ReloadWorkspaceScopes();
        this->WorkspaceStatusText().Text(::WelcomeText(L"WorkspaceLoading"));
        this->WorkspaceEmptyText().Text(::WelcomeText(L"WorkspaceLoading"));
        this->UpdateWorkspaceActions();
        this->m_Timer = winrt::Windows::UI::Xaml::DispatcherTimer();
        this->m_Timer.Interval(std::chrono::milliseconds(750));
        this->m_Timer.Tick([Weak = this->get_weak()](winrt::IInspectable const&, winrt::IInspectable const&)
        {
            if (auto Page = Weak.get())
            {
                if (!::IsWindow(Page->m_WindowHandle))
                {
                    Page->m_Timer.Stop();
                    return;
                }
                if (Page->m_SettingsThread && ::WaitForSingleObject(Page->m_SettingsThread.get(), 0) == WAIT_OBJECT_0)
                {
                    Page->m_SettingsThread.close();
                    Page->RefreshWorkspaces(true);
                }
                else if (::IsWindowEnabled(Page->m_WindowHandle))
                    Page->RefreshWorkspaces(false);
            }
        });
        this->m_Timer.Start();
        this->RefreshWorkspaces(true);
    }

    QuickStartPage::~QuickStartPage()
    {
        try { if (this->m_Timer) this->m_Timer.Stop(); } catch (...) {}
    }

    winrt::fire_and_forget QuickStartPage::RefreshWorkspaces(bool Force)
    {
        if (this->m_Refreshing)
        {
            this->m_RefreshPending = this->m_RefreshPending || Force;
            co_return;
        }
        auto Lifetime = this->get_strong();
        winrt::apartment_context Foreground;
        std::vector<std::wstring> Paths, Folders;
        try
        {
            Paths = ::NanaBox::WorkspaceHistory::Read(this->m_HistoryKey);
            Folders = ::NanaBox::WorkspaceCatalog::Read(this->m_HistoryKey);
        }
        catch (...)
        {
            this->WorkspaceStatusText().Text(::WelcomeText(L"WorkspaceHistoryError"));
            co_return;
        }
        bool FoldersChanged = Folders != this->m_FolderPaths;
        if (FoldersChanged)
        {
            // Selecting a scope forces a file refresh. Rebuilding the same
            // ComboBox items inside SelectionChanged invalidates the popup's
            // item generator. External catalog changes wait for the next tick
            // when the dropdown is closed as well.
            if (this->WorkspaceScopeBox().IsDropDownOpen()) co_return;
            this->m_FolderPaths = Folders;
            this->ReloadWorkspaceScopes();
        }
        if (!Force && !FoldersChanged &&
            (!this->m_ActiveFolder.empty() || (Paths == this->m_HistoryPaths && (!this->m_DefaultDesktopFilesystemBackend || ::GetTickCount64() - this->m_LastManagedRefresh < 5000)))) co_return;
        auto Scope = this->m_ActiveFolder;
        auto HistoryPaths = Paths;
        bool DiscoverManaged = Scope.empty() && this->m_DefaultDesktopFilesystemBackend;
        if (DiscoverManaged) this->m_LastManagedRefresh = ::GetTickCount64();
        this->m_Refreshing = true;
        std::vector<Workspace> Records;
        bool Failed = false, ManagedUnavailable = false;
        auto CachedManaged = this->m_Workspaces;
        std::erase_if(CachedManaged, [](auto const& entry) { return !entry.Managed; });
        ::NanaBox::WorkspaceCatalog::Discovery Discovery;
        try
        {
            co_await winrt::resume_background();
            if (!Scope.empty())
            {
                Discovery = ::NanaBox::WorkspaceCatalog::Discover(Scope);
                Paths = Discovery.Paths;
            }
            for (auto const& Path : Paths)
            {
                Workspace Entry;
                Entry.Path = Path;
                Entry.Name = std::filesystem::path(Path).stem().wstring();
                if (Entry.Name.empty()) Entry.Name = Path;
                WIN32_FILE_ATTRIBUTE_DATA Attributes{};
                if (::GetFileAttributesExW(Path.c_str(), GetFileExInfoStandard, &Attributes) &&
                    !(Attributes.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                {
                    Entry.Exists = true;
                    try
                    {
                        ULARGE_INTEGER Size{};
                        Size.HighPart = Attributes.nFileSizeHigh;
                        Size.LowPart = Attributes.nFileSizeLow;
                        if (Size.QuadPart > 64ull * 1024 * 1024) throw winrt::hresult_invalid_argument();
                        auto Configuration = ::NanaBox::DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(Path));
                        if (!Configuration.Name.empty()) Entry.Name = winrt::to_hstring(Configuration.Name).c_str();
                        Entry.Guest = Configuration.GuestType == ::NanaBox::GuestType::Windows ? L"Windows" :
                            Configuration.GuestType == ::NanaBox::GuestType::Linux ? L"Linux" : L"";
                        Entry.Processors = Configuration.ProcessorCount;
                        Entry.Memory = Configuration.MemorySize;
                        Entry.Valid = true;
                    }
                    catch (...) {}
                }
                Records.push_back(std::move(Entry));
            }
            if (DiscoverManaged)
            {
                try
                {
                auto live = nlohmann::json::array();
                try { live = ::NanaBox::RuntimePresence::Discover(); } catch (...) { ManagedUnavailable = true; }
                for (auto const& runtime : live)
                {
                    auto path = winrt::to_hstring(runtime.at("ConfigurationPath").get<std::string>());
                    auto found = std::find_if(Records.begin(), Records.end(), [&](auto const& record)
                    { return ::NanaBox::WorkspaceHistory::SamePath(record.Path, path.c_str()); });
                    if (found == Records.end())
                    {
                        Workspace entry;
                        entry.Path = path.c_str();
                        entry.Name = winrt::to_hstring(runtime.at("Name").get<std::string>()).c_str();
                        entry.Exists = ::GetFileAttributesW(entry.Path.c_str()) != INVALID_FILE_ATTRIBUTES;
                        entry.RuntimeState = runtime.at("State").get<std::string>();
                        try
                        {
                            auto configuration = ::NanaBox::DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(entry.Path));
                            entry.Guest = configuration.GuestType == ::NanaBox::GuestType::Linux ? L"Linux" :
                                configuration.GuestType == ::NanaBox::GuestType::Windows ? L"Windows" : L"";
                            entry.Processors = configuration.ProcessorCount;
                            entry.Memory = configuration.MemorySize;
                            entry.Valid = true;
                        }
                        catch (...) {}
                        Records.insert(Records.begin(), std::move(entry));
                    }
                    else found->RuntimeState = runtime.at("State").get<std::string>();
                }
                auto inventory = ::NanaBox::DiscoverRuntimeServiceMachines();
                ManagedUnavailable = ManagedUnavailable || !inventory.at("UnavailableServices").empty();
                for (auto const& machine : inventory.at("Machines"))
                {
                    Workspace entry;
                    entry.Managed = true;
                    entry.ManagedId = machine.at("Id").get<std::string>();
                    entry.Path = winrt::to_hstring(machine.at("SnapshotPath").get<std::string>()).c_str();
                    entry.ServiceName = winrt::to_hstring(machine.at("ServiceName").get<std::string>()).c_str();
                    entry.ServiceRoot = winrt::to_hstring(machine.at("Root").get<std::string>()).c_str();
                    entry.Name = winrt::to_hstring(machine.at("Name").get<std::string>()).c_str();
                    entry.RuntimeState = machine.at("State").get<std::string>();
                    entry.StartPolicy = machine.at("Policy").value("StartAction", std::string("Nothing"));
                    auto source = winrt::to_hstring(machine.at("SourcePath").get<std::string>());
                    entry.SourcePath = source.c_str();
                    std::erase_if(Records, [&](auto const& record)
                    { return !record.Managed && (::NanaBox::WorkspaceHistory::SamePath(record.Path, source.c_str()) || ::NanaBox::WorkspaceHistory::SamePath(record.Path, entry.Path)); });
                    try
                    {
                        auto configuration = ::NanaBox::DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(entry.Path));
                        entry.Guest = configuration.GuestType == ::NanaBox::GuestType::Linux ? L"Linux" :
                            configuration.GuestType == ::NanaBox::GuestType::Windows ? L"Windows" : L"";
                        entry.Processors = configuration.ProcessorCount; entry.Memory = configuration.MemorySize;
                        entry.Exists = true; entry.Valid = true;
                    }
                    catch (...) {}
                    Records.insert(Records.begin(), std::move(entry));
                }
                }
                catch (...) { ManagedUnavailable = true; }
                if (ManagedUnavailable)
                    for (auto entry : CachedManaged)
                    {
                        bool present = std::any_of(Records.begin(), Records.end(), [&](auto const& current)
                        { return current.Managed && current.ManagedId == entry.ManagedId && current.ServiceName == entry.ServiceName && current.ServiceRoot == entry.ServiceRoot; });
                        if (!present) { entry.RuntimeState = "Unknown"; Records.push_back(std::move(entry)); }
                    }
            }
        }
        catch (...) { Failed = true; }
        try
        {
            co_await Foreground;
            if (!::IsWindow(this->m_WindowHandle)) co_return;
            this->m_Refreshing = false;
            if (Scope != this->m_ActiveFolder)
            {
                this->RefreshWorkspaces(true);
                co_return;
            }
            if (Failed)
            {
                this->m_HistoryPaths.clear();
                this->WorkspaceStatusText().Text(::WelcomeText(L"WorkspaceHistoryError"));
                co_return;
            }
            this->m_HistoryPaths = HistoryPaths;
            this->m_Workspaces = std::move(Records);
            this->RenderWorkspaces();
            if (Discovery.Unavailable) this->WorkspaceEmptyText().Text(::WelcomeText(L"WorkspaceFolderUnavailable"));
            auto Heading = Scope.empty() ? std::wstring(::WelcomeText(L"WorkspaceRecent").c_str()) :
                std::filesystem::path(Scope).filename().wstring();
            this->RecentLabel().Text(winrt::hstring(Heading.empty() ? Scope : Heading));
            auto Summary = std::to_wstring(this->m_Workspaces.size()) + L" " + ::WelcomeText(L"WorkspaceConfigCount").c_str() +
                L" · " + std::to_wstring(this->m_FolderPaths.size()) + L" " + ::WelcomeText(L"WorkspaceFolderCount").c_str();
            this->WorkspaceSummaryText().Text(winrt::hstring(Summary));
            this->WorkspaceStatusText().Text(::WelcomeText(Discovery.Unavailable ? L"WorkspaceFolderUnavailable" :
                Discovery.Incomplete ? L"WorkspaceScanIncomplete" : ManagedUnavailable ? L"WorkspaceRuntimeUnavailable" : L"WorkspaceReady"));
            if (this->m_RefreshPending)
            {
                this->m_RefreshPending = false;
                this->RefreshWorkspaces(true);
            }
        }
        catch (...) { /* The window may close while a refresh is in progress. */ }
    }

    void QuickStartPage::ReloadWorkspaceScopes()
    {
        using namespace winrt::Windows::UI::Xaml::Controls;
        this->m_RebuildingScopes = true;
        auto Reset = Mile::ScopeExitTaskHandler([&]() { this->m_RebuildingScopes = false; });
        auto Items = this->WorkspaceScopeBox().Items();
        Items.Clear();
        ComboBoxItem Recent;
        Recent.Content(winrt::box_value(::WelcomeText(L"WorkspaceScopeRecent")));
        Recent.Tag(winrt::box_value(winrt::hstring()));
        winrt::Windows::UI::Xaml::Automation::AutomationProperties::SetAutomationId(Recent, L"WorkspaceScopeRecent");
        Items.Append(Recent);
        int Selected = 0;
        for (auto const& Folder : this->m_FolderPaths)
        {
            ComboBoxItem Item;
            auto Name = std::filesystem::path(Folder).filename().wstring();
            Item.Content(winrt::box_value(winrt::hstring(Name.empty() ? Folder : Name)));
            Item.Tag(winrt::box_value(winrt::hstring(Folder)));
            winrt::Windows::UI::Xaml::Automation::AutomationProperties::SetAutomationId(Item,
                winrt::hstring(L"WorkspaceScopeFolder" + std::to_wstring(Items.Size() - 1)));
            ToolTipService::SetToolTip(Item, winrt::box_value(winrt::hstring(Folder)));
            if (::NanaBox::WorkspaceHistory::SamePath(Folder, this->m_ActiveFolder))
                Selected = static_cast<int>(Items.Size());
            Items.Append(Item);
        }
        if (!Selected) this->m_ActiveFolder.clear();
        this->WorkspaceScopeBox().SelectedIndex(Selected);
        this->WorkspaceRemoveFolderButton().IsEnabled(Selected != 0);
    }

    void QuickStartPage::WorkspaceScopeChanged(winrt::IInspectable const&,
        winrt::Windows::UI::Xaml::Controls::SelectionChangedEventArgs const&)
    {
        if (this->m_RebuildingScopes) return;
        auto Item = this->WorkspaceScopeBox().SelectedItem().try_as<winrt::Windows::UI::Xaml::Controls::ComboBoxItem>();
        if (!Item) return;
        this->m_ActiveFolder = winrt::unbox_value<winrt::hstring>(Item.Tag()).c_str();
        this->WorkspaceRemoveFolderButton().IsEnabled(!this->m_ActiveFolder.empty());
        this->WorkspaceSearchBox().Text(L"");
        this->RefreshWorkspaces(true);
    }

    void QuickStartPage::AddWorkspaceFolderButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        try
        {
            winrt::com_ptr<IFileOpenDialog> Dialog;
            winrt::check_hresult(::CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(Dialog.put())));
            FILEOPENDIALOGOPTIONS Options{};
            winrt::check_hresult(Dialog->GetOptions(&Options));
            winrt::check_hresult(Dialog->SetOptions(Options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_DONTADDTORECENT));
            winrt::check_hresult(Dialog->SetTitle(::WelcomeText(L"WorkspaceFolderTitle").c_str()));
            auto Status = Dialog->Show(this->m_WindowHandle);
            if (Status == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return;
            winrt::check_hresult(Status);
            winrt::com_ptr<IShellItem> Item;
            winrt::check_hresult(Dialog->GetResult(Item.put()));
            PWSTR Path = nullptr;
            winrt::check_hresult(Item->GetDisplayName(SIGDN_FILESYSPATH, &Path));
            auto Free = Mile::ScopeExitTaskHandler([&]() { ::CoTaskMemFree(Path); });
            ::NanaBox::WorkspaceCatalog::Add(Path, this->m_HistoryKey);
            this->m_ActiveFolder = ::NanaBox::WorkspaceCatalog::NormalizeFolder(Path);
            this->WorkspaceSearchBox().Text(L"");
            this->RefreshWorkspaces(true);
        }
        catch (...) { ::ShowErrorMessageDialog(this->m_WindowHandle, Mile::WinRT::ToHResultError()); }
    }

    void QuickStartPage::RemoveWorkspaceFolderButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        if (this->m_ActiveFolder.empty()) return;
        try
        {
            ::NanaBox::WorkspaceCatalog::Remove(this->m_ActiveFolder, this->m_HistoryKey);
            this->m_ActiveFolder.clear();
            this->RefreshWorkspaces(true);
        }
        catch (...) { ::ShowErrorMessageDialog(this->m_WindowHandle, Mile::WinRT::ToHResultError()); }
    }

    void QuickStartPage::WorkspaceDoubleTapped(winrt::IInspectable const&,
        winrt::Windows::UI::Xaml::Input::DoubleTappedRoutedEventArgs const&)
    {
        if (this->WorkspaceStartButton().IsEnabled())
            this->StartWorkspaceButtonClick(nullptr, nullptr);
    }

    std::wstring QuickStartPage::SelectedWorkspacePath()
    {
        auto List = this->WorkspaceList();
        if (!List) return {};
        auto Item = List.SelectedItem().try_as<winrt::Windows::UI::Xaml::Controls::ListViewItem>();
        return Item ? std::wstring(winrt::unbox_value<winrt::hstring>(Item.Tag()).c_str()) : std::wstring();
    }

    void QuickStartPage::RenderWorkspaces()
    {
        using namespace winrt::Windows::UI::Xaml::Controls;
        using Automation = winrt::Windows::UI::Xaml::Automation::AutomationProperties;
        if (!this->WorkspaceList() || !this->WorkspaceSearchBox() || !this->WorkspaceEmptyText()) return;
        auto Previous = this->SelectedWorkspacePath();
        auto Search = ::Lowercase(this->WorkspaceSearchBox().Text().c_str());
        auto List = this->WorkspaceList();
        List.Items().Clear();
        int SelectedIndex = -1;
        for (auto const& Entry : this->m_Workspaces)
        {
            if (!Search.empty() && ::Lowercase(Entry.Name).find(Search) == std::wstring::npos &&
                ::Lowercase(Entry.Path).find(Search) == std::wstring::npos &&
                ::Lowercase(Entry.Guest).find(Search) == std::wstring::npos) continue;
            auto Index = List.Items().Size();
            ListViewItem Item;
            Item.Tag(winrt::box_value(winrt::hstring(Entry.Path)));
            Automation::SetAutomationId(Item, winrt::hstring(L"RecentWorkspace" + std::to_wstring(Index)));
            Automation::SetName(Item, winrt::hstring(Entry.Name + L" — " + (Entry.Managed ? Entry.SourcePath : Entry.Path)));
            ToolTipService::SetToolTip(Item, winrt::box_value(winrt::hstring(Entry.Managed ? Entry.SourcePath : Entry.Path)));
            Grid Row;
            Row.ColumnSpacing(12);
            ColumnDefinition IconColumn;
            IconColumn.Width(winrt::Windows::UI::Xaml::GridLengthHelper::FromPixels(32));
            Row.ColumnDefinitions().Append(IconColumn);
            Row.ColumnDefinitions().Append(ColumnDefinition());
            FontIcon Icon;
            Icon.FontFamily(winrt::Windows::UI::Xaml::Media::FontFamily(L"Segoe MDL2 Assets"));
            Icon.Glyph(!Entry.Managed && Entry.RuntimeState.empty() ? L"\uE7F4" : Entry.RuntimeState == "Running" ? L"\uE768" :
                Entry.RuntimeState == "Paused" ? L"\uE769" : Entry.RuntimeState == "Stopped" ? L"\uE71A" : L"\uE9CE");
            Icon.VerticalAlignment(winrt::Windows::UI::Xaml::VerticalAlignment::Top);
            Icon.Margin(winrt::Windows::UI::Xaml::ThicknessHelper::FromLengths(0, 4, 0, 0));
            Row.Children().Append(Icon);
            StackPanel Info;
            Info.Spacing(4);
            Grid::SetColumn(Info, 1);
            TextBlock Title;
            Title.Text(winrt::hstring(Entry.Name));
            Title.FontSize(16);
            Title.FontWeight(winrt::Windows::UI::Text::FontWeights::SemiBold());
            Title.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
            Info.Children().Append(Title);
            TextBlock Meta;
            std::wstring Description;
            if (Entry.Valid)
            {
                Description = Entry.Guest.empty() ? std::wstring(::WelcomeText(L"WorkspaceUnknown").c_str()) : Entry.Guest;
                Description += L"  •  " + std::to_wstring(Entry.Processors) + L" " + ::WelcomeText(L"WorkspaceCpu").c_str();
                Description += L"  •  " + std::to_wstring(Entry.Memory) + L" " + ::WelcomeText(L"WorkspaceMemory").c_str();
            }
            else Description = ::WelcomeText(Entry.Exists ? L"WorkspaceInvalid" : L"WorkspaceMissing").c_str();
            if (Entry.Managed || !Entry.RuntimeState.empty())
            {
                auto key = Entry.RuntimeState == "Running" ? L"WorkspaceRunning" : Entry.RuntimeState == "Paused" ? L"WorkspacePaused" :
                    Entry.RuntimeState == "Starting" ? L"WorkspaceStarting" : Entry.RuntimeState == "Stopping" ? L"WorkspaceStopping" : Entry.RuntimeState == "Stopped" ? L"WorkspaceStopped" : L"WorkspaceStateUnknown";
                Description = std::wstring(::WelcomeText(key).c_str()) + L"  ·  " + Description;
                if (Entry.Managed) Description += L"  ·  " + std::wstring(::WelcomeText(Entry.StartPolicy == "Start" ? L"WorkspaceAutoAlways" :
                    Entry.StartPolicy == "StartIfRunning" ? L"WorkspaceAutoResume" : L"WorkspaceRegistered").c_str());
            }
            Meta.FontSize(13);
            Meta.Text(winrt::hstring(Description));
            Meta.TextWrapping(winrt::Windows::UI::Xaml::TextWrapping::Wrap);
            Info.Children().Append(Meta);
            TextBlock Location;
            Location.Text(winrt::hstring(Entry.Managed ? Entry.SourcePath : Entry.Path));
            Location.FontSize(12);
            Location.Opacity(0.7);
            Location.TextTrimming(winrt::Windows::UI::Xaml::TextTrimming::CharacterEllipsis);
            Info.Children().Append(Location);
            Row.Children().Append(Info);
            Item.Content(Row);
            List.Items().Append(Item);
            if (::NanaBox::WorkspaceHistory::SamePath(Entry.Path, Previous)) SelectedIndex = static_cast<int>(Index);
        }
        auto Count = List.Items().Size();
        List.SelectedIndex(Count ? (SelectedIndex >= 0 ? SelectedIndex : 0) : -1);
        this->WorkspaceEmptyText().Visibility(Count ? winrt::Windows::UI::Xaml::Visibility::Collapsed : winrt::Windows::UI::Xaml::Visibility::Visible);
        this->WorkspaceEmptyText().Text(::WelcomeText(this->m_Workspaces.empty() ? (this->m_ActiveFolder.empty() ? L"WorkspaceEmpty" : L"WorkspaceFolderEmpty") : L"WorkspaceNoMatches"));
        this->WorkspaceClearButton().IsEnabled(this->m_ActiveFolder.empty() && !this->m_HistoryPaths.empty());
        this->UpdateWorkspaceActions();
    }

    void QuickStartPage::UpdateWorkspaceActions()
    {
        if (!this->WorkspaceStartButton() || !this->WorkspaceSettingsButton() ||
            !this->WorkspaceFolderButton() || !this->WorkspaceRemoveButton()) return;
        auto Path = this->SelectedWorkspacePath();
        auto Found = std::find_if(this->m_Workspaces.begin(), this->m_Workspaces.end(),
            [&](auto const& Entry) { return ::NanaBox::WorkspaceHistory::SamePath(Entry.Path, Path); });
        bool Selected = !Path.empty() && Found != this->m_Workspaces.end();
        bool Valid = Selected && Found->Valid;
        bool Managed = Selected && Found->Managed;
        bool Stopped = Managed && Found->RuntimeState == "Stopped";
        this->WorkspaceApplyConfigurationMenu().Text(::WelcomeText(L"WorkspaceApplyConfiguration"));
        this->WorkspaceApplyConfigurationMenu().Visibility(Managed ? winrt::Windows::UI::Xaml::Visibility::Visible : winrt::Windows::UI::Xaml::Visibility::Collapsed);
        this->WorkspaceApplyConfigurationMenu().IsEnabled(Stopped && Valid);
        this->WorkspaceStartButton().IsEnabled(Valid && (Managed ? Stopped : Found->RuntimeState.empty() && this->m_ConfigurationFilePath != nullptr));
        this->WorkspaceStopButton().Visibility(Managed ? winrt::Windows::UI::Xaml::Visibility::Visible : winrt::Windows::UI::Xaml::Visibility::Collapsed);
        this->WorkspaceStopButton().IsEnabled(Managed && (Found->RuntimeState == "Running" || Found->RuntimeState == "Paused"));
        this->QuickStartCreateVirtualMachineButton().Style(
            winrt::Windows::UI::Xaml::Application::Current().Resources().Lookup(winrt::box_value(
                Valid && this->m_ConfigurationFilePath ? L"DefaultButtonStyle" : L"AccentButtonStyle"))
            .as<winrt::Windows::UI::Xaml::Style>());
        this->WorkspaceSettingsButton().IsEnabled(Valid && (!Managed || ::GetFileAttributesW(Found->SourcePath.c_str()) != INVALID_FILE_ATTRIBUTES));
        this->WorkspaceFolderButton().IsEnabled(Selected);
        this->WorkspaceRemoveButton().IsEnabled(Selected && !Managed && this->m_ActiveFolder.empty());
        this->WorkspaceRemoveButton().Visibility(Managed ? winrt::Windows::UI::Xaml::Visibility::Collapsed : winrt::Windows::UI::Xaml::Visibility::Visible);
        this->WorkspaceSelectedName().Text(Selected ? winrt::hstring(Found->Name) : ::WelcomeText(L"WorkspaceSelectMachine"));
        this->WorkspaceSelectedDetail().Text(Selected ? winrt::hstring(Found->Managed ? Found->SourcePath : Found->Path) : winrt::hstring());
    }

    std::wstring QuickStartPage::BrowseWorkspace()
    {
        auto Name = std::wstring(::WelcomeText(L"WorkspaceFileType").c_str()) + L" (*.7b)";
        COMDLG_FILTERSPEC Filter{ Name.c_str(), L"*.7b" };
        LPWSTR Path = nullptr;
        auto Result = ::ShowFileDialog(this->m_WindowHandle, FALSE, 1, &Filter,
            nullptr, nullptr, nullptr, &Path);
        if (Result == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return {};
        winrt::check_hresult(Result);
        if (!Path) throw winrt::hresult_error(E_UNEXPECTED);
        auto Cleanup = Mile::ScopeExitTaskHandler([Path]() { ::CoTaskMemFree(Path); });
        return ::GetAbsolutePath(Path);
    }

    void QuickStartPage::LaunchWorkspace(std::wstring const& Path)
    {
        if (!this->m_ConfigurationFilePath || Path.empty()) return;
        auto managed = std::find_if(this->m_Workspaces.begin(), this->m_Workspaces.end(),
            [&](auto const& entry) { return entry.Managed && ::NanaBox::WorkspaceHistory::SamePath(entry.Path, Path); });
        if (managed != this->m_Workspaces.end())
        {
            (void)::NanaBox::ExecuteRuntimeServiceAction({{"Action", "Start"}, {"Root", winrt::to_string(managed->ServiceRoot)},
                {"ServiceName", winrt::to_string(managed->ServiceName)}, {"Id", managed->ManagedId}});
            this->RefreshWorkspaces(true); return;
        }
        // Validate again in case the file was moved after refreshing the list.
        auto Configuration = ::NanaBox::DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(Path));
        UNREFERENCED_PARAMETER(Configuration);
        ::NanaBox::WorkspaceHistory::TryRemember(Path, this->m_HistoryKey);
        if (this->m_Launcher) this->m_Launcher(Path);
        else
        {
            auto Image = ::GetCurrentProcessModulePath();
            auto Command = ::QuoteCommandLineArgument(Image) + L" " + ::QuoteCommandLineArgument(Path);
            STARTUPINFOW Startup{}; Startup.cb = sizeof(Startup);
            PROCESS_INFORMATION Child{};
            winrt::check_bool(::CreateProcessW(Image.c_str(), Command.data(), nullptr, nullptr,
                FALSE, 0, nullptr, nullptr, &Startup, &Child));
            ::CloseHandle(Child.hThread); ::CloseHandle(Child.hProcess);
        }
        this->RefreshWorkspaces(true);
    }

    void QuickStartPage::OpenWorkspaceSettings(std::wstring const& SelectedPath)
    {
        auto found = std::find_if(this->m_Workspaces.begin(), this->m_Workspaces.end(), [&](auto const& entry)
            { return entry.Managed && ::NanaBox::WorkspaceHistory::SamePath(entry.Path, SelectedPath); });
        auto Path = found == this->m_Workspaces.end() ? SelectedPath : found->SourcePath;
        if (Path.empty()) return;
        auto Configuration = ::NanaBox::DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(Path));
        ::NanaBox::WorkspaceHistory::TryRemember(Path, this->m_HistoryKey);
        this->m_SettingsThread = ::ShowVirtualMachineSettingsWindow(this->m_WindowHandle, Path,
            winrt::to_hstring(Configuration.Name).c_str());
    }

    void QuickStartPage::WorkspaceSelectionChanged(winrt::IInspectable const&,
        winrt::Windows::UI::Xaml::Controls::SelectionChangedEventArgs const&)
    {
        this->UpdateWorkspaceActions();
    }

    void QuickStartPage::WorkspaceSearchChanged(winrt::IInspectable const&,
        winrt::Windows::UI::Xaml::Controls::TextChangedEventArgs const&)
    {
        this->RenderWorkspaces();
    }

    void QuickStartPage::RefreshWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        this->RefreshWorkspaces(true);
    }

    void QuickStartPage::AddWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        try
        {
            auto Path = this->BrowseWorkspace();
            if (Path.empty()) return;
            (void)::NanaBox::DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(Path));
            ::NanaBox::WorkspaceHistory::Remember(Path, this->m_HistoryKey);
            this->m_ActiveFolder.clear();
            this->ReloadWorkspaceScopes();
            this->WorkspaceSearchBox().Text(L"");
            this->RefreshWorkspaces(true);
        }
        catch (...) { ::ShowErrorMessageDialog(this->m_WindowHandle, Mile::WinRT::ToHResultError()); }
    }

    winrt::fire_and_forget QuickStartPage::StartWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        auto lifetime = this->get_strong(); auto path = this->SelectedWorkspacePath();
        auto found = std::find_if(this->m_Workspaces.begin(), this->m_Workspaces.end(),
            [&](auto const& entry) { return entry.Managed && ::NanaBox::WorkspaceHistory::SamePath(entry.Path, path); });
        if (found == this->m_Workspaces.end())
        {
            try { this->LaunchWorkspace(path); }
            catch (...) { ::ShowErrorMessageDialog(this->m_WindowHandle, Mile::WinRT::ToHResultError()); this->RefreshWorkspaces(true); }
            co_return;
        }
        auto entry = *found; auto ui = winrt::apartment_context(); winrt::hresult_error error(S_OK);
        this->WorkspaceStartButton().IsEnabled(false);
        try
        {
            co_await winrt::resume_background();
            (void)::NanaBox::ExecuteRuntimeServiceAction({{"Action", "Start"}, {"Root", winrt::to_string(entry.ServiceRoot)},
                {"ServiceName", winrt::to_string(entry.ServiceName)}, {"Id", entry.ManagedId}});
        }
        catch (...) { error = Mile::WinRT::ToHResultError(); }
        co_await ui;
        if (FAILED(error.code())) ::ShowErrorMessageDialog(this->m_WindowHandle, error);
        this->RefreshWorkspaces(true);
    }
    winrt::fire_and_forget QuickStartPage::RefreshWorkspaceConfigurationClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        auto lifetime = this->get_strong();
        auto path = this->SelectedWorkspacePath();
        auto found = std::find_if(this->m_Workspaces.begin(), this->m_Workspaces.end(),
            [&](auto const& entry) { return entry.Managed && ::NanaBox::WorkspaceHistory::SamePath(entry.Path, path); });
        if (found == this->m_Workspaces.end()) co_return;
        auto entry = *found;
        this->WorkspaceApplyConfigurationMenu().IsEnabled(false);
        auto ui = winrt::apartment_context(); winrt::hresult_error error(S_OK);
        try
        {
            co_await winrt::resume_background();
            (void)::NanaBox::ExecuteRuntimeServiceAction({{"Action", "RefreshConfiguration"}, {"Root", winrt::to_string(entry.ServiceRoot)},
                {"ServiceName", winrt::to_string(entry.ServiceName)}, {"Id", entry.ManagedId}});
        }
        catch (...) { error = Mile::WinRT::ToHResultError(); }
        co_await ui;
        if (FAILED(error.code())) ::ShowErrorMessageDialog(this->m_WindowHandle, error);
        this->RefreshWorkspaces(true);
    }
    winrt::fire_and_forget QuickStartPage::StopWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        auto lifetime = this->get_strong();
        auto path = this->SelectedWorkspacePath();
        auto found = std::find_if(this->m_Workspaces.begin(), this->m_Workspaces.end(),
            [&](auto const& entry) { return entry.Managed && ::NanaBox::WorkspaceHistory::SamePath(entry.Path, path); });
        if (found == this->m_Workspaces.end()) co_return;
        auto entry = *found;
        this->WorkspaceStopButton().IsEnabled(false);
        auto ui = winrt::apartment_context(); winrt::hresult_error error(S_OK);
        try
        {
            co_await winrt::resume_background();
            (void)::NanaBox::ExecuteRuntimeServiceAction({{"Action", "Stop"}, {"Root", winrt::to_string(entry.ServiceRoot)},
                {"ServiceName", winrt::to_string(entry.ServiceName)}, {"Id", entry.ManagedId}});
        }
        catch (...) { error = Mile::WinRT::ToHResultError(); }
        co_await ui;
        if (FAILED(error.code())) ::ShowErrorMessageDialog(this->m_WindowHandle, error);
        this->RefreshWorkspaces(true);
    }
    void QuickStartPage::WorkspaceSettingsButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        try { this->OpenWorkspaceSettings(this->SelectedWorkspacePath()); }
        catch (...) { ::ShowErrorMessageDialog(this->m_WindowHandle, Mile::WinRT::ToHResultError()); this->RefreshWorkspaces(true); }
    }

    void QuickStartPage::WorkspaceFolderButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        try
        {
            auto Path = this->SelectedWorkspacePath();
            auto managed = std::find_if(this->m_Workspaces.begin(), this->m_Workspaces.end(),
                [&](auto const& entry) { return entry.Managed && ::NanaBox::WorkspaceHistory::SamePath(entry.Path, Path); });
            if (managed != this->m_Workspaces.end()) Path = managed->SourcePath;
            if (Path.empty()) return;
            auto Folder = std::filesystem::path(Path).parent_path();
            SHELLEXECUTEINFOW Info{};
            Info.cbSize = sizeof(Info);
            Info.hwnd = this->m_WindowHandle;
            Info.fMask = SEE_MASK_FLAG_NO_UI;
            Info.lpVerb = L"open";
            Info.lpFile = Folder.c_str();
            Info.nShow = SW_SHOWNORMAL;
            winrt::check_bool(::ShellExecuteExW(&Info));
        }
        catch (...) { ::ShowErrorMessageDialog(this->m_WindowHandle, Mile::WinRT::ToHResultError()); }
    }

    void QuickStartPage::RemoveWorkspaceButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        try
        {
            auto Path = this->SelectedWorkspacePath();
            if (Path.empty()) return;
            ::NanaBox::WorkspaceHistory::Forget(Path, this->m_HistoryKey);
            this->RefreshWorkspaces(true);
        }
        catch (...) { ::ShowErrorMessageDialog(this->m_WindowHandle, Mile::WinRT::ToHResultError()); }
    }

    winrt::fire_and_forget QuickStartPage::ClearWorkspacesButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        auto Lifetime = this->get_strong();
        try
        {
            if ((co_await ::ShowModernMessageBoxAsync(this->m_WindowHandle, ::WelcomeText(L"WorkspaceClearConfirm").c_str(),
                L"NanaBox", MB_ICONQUESTION | MB_YESNO | MB_DEFBUTTON2)) != IDYES) co_return;
            ::NanaBox::WorkspaceHistory::Clear(this->m_HistoryKey);
            this->RefreshWorkspaces(true);
        }
        catch (...) { ::ShowErrorMessageDialog(this->m_WindowHandle, Mile::WinRT::ToHResultError()); }
    }


    void QuickStartPage::LaunchVirtualMachineButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        try { this->LaunchWorkspace(this->BrowseWorkspace()); }
        catch (...) { ::ShowErrorMessageDialog(this->m_WindowHandle, Mile::WinRT::ToHResultError()); }
    }

    void QuickStartPage::CreateVirtualMachineButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        this->m_SettingsThread = ::ShowVirtualMachineSettingsWindow(this->m_WindowHandle);
    }

    void QuickStartPage::VirtualMachineSettingsButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        try { this->OpenWorkspaceSettings(this->BrowseWorkspace()); }
        catch (...) { ::ShowErrorMessageDialog(this->m_WindowHandle, Mile::WinRT::ToHResultError()); }
    }

    void QuickStartPage::CreateVirtualHardDiskButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::ShowNewVirtualHardDiskDialog(this->m_WindowHandle);
    }

    void QuickStartPage::ResizeVirtualHardDiskButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::ShowResizeVirtualHardDiskDialog(this->m_WindowHandle);
    }

    void QuickStartPage::CompactVirtualHardDiskButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::ShowCompactVirtualHardDiskDialog(this->m_WindowHandle);
    }

    winrt::fire_and_forget QuickStartPage::GuestFilesButtonClick(winrt::IInspectable const&,winrt::RoutedEventArgs const&)
    {
        auto lifetime=this->get_strong();auto button=this->QuickStartGuestFilesButton();if(!button.IsEnabled())co_return;
        button.IsEnabled(false);auto enable=Mile::ScopeExitTaskHandler([button](){button.IsEnabled(true);});
        try
        {
            auto custom=this->m_GuestFilesystemAction;
            if(!custom&&!this->m_DefaultDesktopFilesystemBackend)
                throw winrt::hresult_not_implemented(L"This embedded workspace has no desktop guest-file backend.");
            auto execute=[custom](nlohmann::json const& request)
            {return custom ? nlohmann::json::parse(custom(request.dump())) : ::NanaBox::ExecuteGuestFilesystemSessionAction(request);};
            co_await ::NanaBox::ShowGuestFilesystemCatalog(lifetime.as<winrt::Windows::UI::Xaml::FrameworkElement>(),std::move(execute));
        }
        catch(...){::ShowErrorMessageDialog(this->m_WindowHandle,Mile::WinRT::ToHResultError());}
    }

    winrt::fire_and_forget QuickStartPage::LayersButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        auto lifetime = this->get_strong();
        auto button = this->QuickStartLayersButton();
        if (!button.IsEnabled()) co_return;
        button.IsEnabled(false);
        auto enable = Mile::ScopeExitTaskHandler([button]() { button.IsEnabled(true); });
        try
        {
            if (!this->m_DefaultDesktopFilesystemBackend)
                throw winrt::hresult_not_implemented(L"This embedded workspace has no host layer management backend.");
            auto execute = [](nlohmann::json const& request)
            {
                auto action = winrt::to_hstring(request.at("Action").get<std::string>());
                return nlohmann::json::parse(winrt::to_string(::NanaBox::RunHostManagement(action, winrt::to_hstring(request.dump()))));
            };
            co_await ::NanaBox::ShowHcsLayerManager(lifetime.as<winrt::Windows::UI::Xaml::FrameworkElement>(), this->m_WindowHandle, execute);
        }
        catch (...) { ::ShowErrorMessageDialog(this->m_WindowHandle, Mile::WinRT::ToHResultError()); }
    }
    void QuickStartPage::HostNetworkButtonClick(winrt::IInspectable const&, winrt::RoutedEventArgs const&)
    {
        this->m_SettingsThread = ::ShowVirtualMachineSettingsWindow(this->m_WindowHandle, {}, {}, nullptr, true);
    }

    void QuickStartPage::AboutButtonClick(
        winrt::IInspectable const& sender,
        winrt::RoutedEventArgs const& e)
    {
        UNREFERENCED_PARAMETER(sender);
        UNREFERENCED_PARAMETER(e);

        ::ShowAboutDialog(this->m_WindowHandle);
    }
}
