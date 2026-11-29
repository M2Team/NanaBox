#include "Utils.h"

#include <Mile.Helpers.h>
#include <Mile.Xaml.h>

#include <initguid.h>
#include <virtdisk.h>
#pragma comment(lib,"virtdisk.lib")

#include <Shlwapi.h>
#include <shellapi.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <atomic>
#include <memory>
#include <set>
#include <deque>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Core.h>
#pragma comment(lib, "Shlwapi.lib")

#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")

#include <CommCtrl.h>
#pragma comment(lib, "comctl32.lib")

#include <sddl.h>

#include <winrt/Windows.UI.Xaml.Controls.h>

#include "MessagePage.h"
#include "AboutPage.h"
#include "NewVirtualHardDiskPage.h"
#include "ResizeVirtualHardDiskPage.h"
#include "VirtualMachineSettingsPage.h"

namespace winrt
{
    using Windows::UI::Xaml::HorizontalAlignment;
    using Windows::UI::Xaml::ThicknessHelper;
    using Windows::UI::Xaml::VerticalAlignment;
    using NanaBox::ProgressRing;
}

void SplitCommandLineEx(
    std::wstring const& CommandLine,
    std::vector<std::wstring> const& OptionPrefixes,
    std::vector<std::wstring> const& OptionParameterSeparators,
    std::wstring& ApplicationName,
    std::map<std::wstring, std::wstring>& OptionsAndParameters,
    std::wstring& UnresolvedCommandLine)
{
    ApplicationName.clear();
    OptionsAndParameters.clear();
    UnresolvedCommandLine.clear();
    int Count = 0;
    auto Arguments = ::CommandLineToArgvW(CommandLine.c_str(), &Count);
    if (!Arguments) winrt::throw_last_error();
    auto FreeArguments = Mile::ScopeExitTaskHandler([Arguments]() { ::LocalFree(Arguments); });
    if (Count <= 0) return;
    ApplicationName = Arguments[0];

    bool PathStarted = false;
    for (int Index = 1; Index < Count; ++Index)
    {
        std::wstring Argument = Arguments[Index];
        if (!PathStarted && Argument == L"--")
        {
            PathStarted = true;
            continue;
        }
        std::size_t PrefixLength = 0;
        if (!PathStarted)
            for (auto const& Prefix : OptionPrefixes)
                if (!Prefix.empty() && Prefix.size() <= Argument.size() &&
                    _wcsnicmp(Argument.c_str(), Prefix.c_str(), Prefix.size()) == 0)
                    PrefixLength = (std::max)(PrefixLength, Prefix.size());

        if (PrefixLength != 0)
        {
            auto Option = Argument.substr(PrefixLength);
            std::size_t SeparatorPosition = std::wstring::npos;
            std::size_t SeparatorLength = 0;
            for (auto const& Separator : OptionParameterSeparators)
            {
                if (Separator.empty()) continue;
                auto Position = Option.find(Separator);
                if (Position < SeparatorPosition)
                {
                    SeparatorPosition = Position;
                    SeparatorLength = Separator.size();
                }
            }
            if (SeparatorPosition == std::wstring::npos)
                OptionsAndParameters[Option] = L"";
            else OptionsAndParameters[Option.substr(0, SeparatorPosition)] =
                Option.substr(SeparatorPosition + SeparatorLength);
        }
        else
        {
            PathStarted = true;
            if (!UnresolvedCommandLine.empty()) UnresolvedCommandLine += L" ";
            UnresolvedCommandLine += Argument;
        }
    }
}

std::wstring QuoteCommandLineArgument(std::wstring const& Argument)
{
    std::wstring Result = L"\"";
    std::size_t Backslashes = 0;
    for (wchar_t Character : Argument)
    {
        if (Character == L'\\')
        {
            ++Backslashes;
            continue;
        }
        if (Character == L'"') Result.append(Backslashes * 2 + 1, L'\\');
        else Result.append(Backslashes, L'\\');
        Backslashes = 0;
        Result += Character;
    }
    Result.append(Backslashes * 2, L'\\');
    Result += L'"';
    return Result;
}

winrt::hstring FromGuid(
    winrt::guid const& Value)
{
    return winrt::hstring(Mile::FormatWideString(
        L"%08x-%04hx-%04hx-%02hhx%02hhx-%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx",
        Value.Data1,
        Value.Data2,
        Value.Data3,
        Value.Data4[0],
        Value.Data4[1],
        Value.Data4[2],
        Value.Data4[3],
        Value.Data4[4],
        Value.Data4[5],
        Value.Data4[6],
        Value.Data4[7]));
}

std::string ReadAllTextFromUtf8TextFile(
    std::wstring const& Path)
{
    winrt::file_handle FileHandle;

    FileHandle.attach(::MileCreateFile(
        Path.c_str(),
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_SEQUENTIAL_SCAN,
        nullptr));
    if (!FileHandle)
    {
        winrt::throw_last_error();
    }

    std::size_t FileSize = 0;
    winrt::check_bool(::MileGetFileSizeByHandle(
        FileHandle.get(),
        &FileSize));

    if (FileSize > MAXDWORD) throw winrt::hresult_invalid_argument(L"Configuration file is too large.");
    std::string Content(FileSize, '\0');

    DWORD NumberOfBytesRead = 0;

    winrt::check_bool(::MileReadFile(
        FileHandle.get(),
        const_cast<char*>(Content.c_str()),
        static_cast<DWORD>(FileSize),
        &NumberOfBytesRead));
    if (NumberOfBytesRead != FileSize) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_HANDLE_EOF));

    if (!(FileSize > 3 &&
        Content[0] == '\xEF' &&
        Content[1] == '\xBB' &&
        Content[2] == '\xBF'))
    {
        throw winrt::hresult_invalid_argument(
            L"UTF-8 with BOM is required.");
    }

    return Content;
}

void WriteAllTextToUtf8TextFile(
    std::wstring const& Path,
    std::string const& Content,
    std::string const* ExpectedContent)
{
    // Serialize configuration replacement across NanaBox instances in this session.
    winrt::handle Mutex(::CreateMutexW(nullptr, FALSE, L"Local\\NanaBox.ConfigurationWrite"));
    winrt::check_pointer(Mutex.get());
    DWORD Wait = ::WaitForSingleObject(Mutex.get(), 30000);
    if (Wait != WAIT_OBJECT_0 && Wait != WAIT_ABANDONED)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(Wait == WAIT_TIMEOUT ? ERROR_TIMEOUT : ::GetLastError()));
    auto Unlock = Mile::ScopeExitTaskHandler([&]() { ::ReleaseMutex(Mutex.get()); });

    auto Target = ::GetAbsolutePath(Path);
    if (ExpectedContent && ::ReadAllTextFromUtf8TextFile(Target) != *ExpectedContent)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
            L"The configuration file was changed by another editor. Reload it before saving.");
    if (Content.size() > MAXDWORD - 3)
        throw winrt::hresult_invalid_argument(L"Configuration file is too large.");

    GUID Id{};
    winrt::check_hresult(::CoCreateGuid(&Id));
    std::wstring Temporary = Target + L"." + ::FromGuid(Id).c_str() + L".tmp";
    auto Cleanup = Mile::ScopeExitTaskHandler([&]() { ::DeleteFileW(Temporary.c_str()); });
    winrt::file_handle File(::CreateFileW(Temporary.c_str(), GENERIC_WRITE, 0,
        nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
    if (!File) winrt::throw_last_error();

    auto Write = [&](char const* Buffer, DWORD Length)
    {
        DWORD Written = 0;
        winrt::check_bool(::WriteFile(File.get(), Buffer, Length, &Written, nullptr));
        if (Written != Length) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT));
    };
    Write("\xEF\xBB\xBF", 3);
    Write(Content.data(), static_cast<DWORD>(Content.size()));
    winrt::check_bool(::FlushFileBuffers(File.get()));
    File.close();

    // ReplaceFile preserves the existing file's security descriptor. The temporary
    // file lives beside the destination, so replacement never crosses volumes.
    DWORD Attributes = ::GetFileAttributesW(Target.c_str());
    if (Attributes != INVALID_FILE_ATTRIBUTES)
    {
        winrt::check_bool(::ReplaceFileW(Target.c_str(), Temporary.c_str(),
            nullptr, 0, nullptr, nullptr));
    }
    else
    {
        DWORD Error = ::GetLastError();
        if (Error != ERROR_FILE_NOT_FOUND) winrt::throw_hresult(HRESULT_FROM_WIN32(Error));
        winrt::check_bool(::MoveFileExW(Temporary.c_str(), Target.c_str(), MOVEFILE_WRITE_THROUGH));
    }
}

std::wstring GetAbsolutePath(
    std::wstring const& FileName)
{
    if (FileName.empty()) return {};
    DWORD Required = ::GetFullPathNameW(FileName.c_str(), 0, nullptr, nullptr);
    if (!Required) winrt::throw_last_error();
    std::wstring Path(Required, L'\0');
    DWORD Written = ::GetFullPathNameW(FileName.c_str(), Required, Path.data(), nullptr);
    if (!Written) winrt::throw_last_error();
    if (Written >= Required)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER));
    Path.resize(Written);
    return Path;
}

std::string GetAbsoluteUtf8Path(
    std::string const& FileName)
{
    return Mile::ToString(
        CP_UTF8,
        ::GetAbsolutePath(Mile::ToWideString(CP_UTF8, FileName)));
}

HRESULT ShowFileDialog(
    _In_opt_ HWND ParentWindowHandle,
    _In_ BOOL SaveMode,
    _In_ UINT FileTypeCount,
    _In_reads_(FileTypeCount) COMDLG_FILTERSPEC const* FileTypes,
    _In_opt_ LPCWSTR Title,
    _In_opt_ LPCWSTR DefaultExtension,
    _In_opt_ LPCWSTR DefaultFileName,
    _Outptr_result_nullonfailure_ LPWSTR* FilePath)
{
    if (!FilePath)
    {
        return E_POINTER;
    }
    *FilePath = nullptr;
    if (!FileTypeCount || !FileTypes)
    {
        return E_INVALIDARG;
    }

    HRESULT Result = S_OK;
    IFileDialog* FileDialog = nullptr;
    IShellItem* ShellItem = nullptr;

    do
    {
        Result = ::CoCreateInstance(
            SaveMode ? CLSID_FileSaveDialog : CLSID_FileOpenDialog,
            nullptr,
            CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&FileDialog));
        if (FAILED(Result))
        {
            break;
        }

        DWORD Options = 0;
        Result = FileDialog->GetOptions(&Options);
        if (FAILED(Result))
        {
            break;
        }
        Options |= FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | FOS_DONTADDTORECENT;
        if (SaveMode)
        {
            Options |= FOS_OVERWRITEPROMPT;
        }
        Result = FileDialog->SetOptions(Options);
        if (FAILED(Result))
        {
            break;
        }

        Result = FileDialog->SetFileTypes(FileTypeCount, FileTypes);
        if (FAILED(Result))
        {
            break;
        }
        Result = FileDialog->SetFileTypeIndex(1);
        if (FAILED(Result))
        {
            break;
        }
        if (Title)
        {
            Result = FileDialog->SetTitle(Title);
            if (FAILED(Result))
            {
                break;
            }
        }
        if (DefaultExtension)
        {
            Result = FileDialog->SetDefaultExtension(DefaultExtension);
            if (FAILED(Result))
            {
                break;
            }
        }
        if (DefaultFileName)
        {
            Result = FileDialog->SetFileName(DefaultFileName);
            if (FAILED(Result))
            {
                break;
            }
        }

        Result = FileDialog->Show(ParentWindowHandle);
        if (FAILED(Result))
        {
            break;
        }
        Result = FileDialog->GetResult(&ShellItem);
        if (FAILED(Result))
        {
            break;
        }
        Result = ShellItem->GetDisplayName(SIGDN_FILESYSPATH, FilePath);
    } while (false);

    if (ShellItem)
    {
        ShellItem->Release();
    }
    if (FileDialog)
    {
        FileDialog->Release();
    }
    return Result;
}

void SetForegroundWindowSimple(
    _In_ HWND WindowHandle)
{
    DWORD ForegroundThreadId = ::GetWindowThreadProcessId(
        ::GetForegroundWindow(),
        nullptr);
    DWORD CurrentThreadId = ::GetCurrentThreadId();
    ::AttachThreadInput(ForegroundThreadId, CurrentThreadId, TRUE);
    ::SetWindowPos(
        WindowHandle,
        HWND_TOPMOST,
        0,
        0,
        0,
        0,
        SWP_NOSIZE | SWP_NOMOVE);
    ::SetWindowPos(
        WindowHandle,
        HWND_NOTOPMOST,
        0,
        0,
        0,
        0,
        SWP_SHOWWINDOW | SWP_NOSIZE | SWP_NOMOVE);
    ::SetForegroundWindow(WindowHandle);
    ::SetFocus(WindowHandle);
    ::SetActiveWindow(WindowHandle);
    ::AttachThreadInput(ForegroundThreadId, CurrentThreadId, FALSE);
}

HWND CreateXamlWindow(
    _In_opt_ HWND ParentWindowHandle,
    _In_ DWORD ExtendedWindowStyle,
    _In_ DWORD WindowStyle)
{
    HWND WindowHandle = ::CreateWindowExW(
        ExtendedWindowStyle,
        L"Mile.Xaml.ContentWindow",
        nullptr,
        WindowStyle,
        CW_USEDEFAULT,
        0,
        CW_USEDEFAULT,
        0,
        ParentWindowHandle,
        nullptr,
        nullptr,
        nullptr);
    if (!WindowHandle)
    {
        return nullptr;
    }
    if (!::SetWindowSubclass(
        WindowHandle,
        [](
            _In_ HWND hWnd,
            _In_ UINT uMsg,
            _In_ WPARAM wParam,
            _In_ LPARAM lParam,
            _In_ UINT_PTR uIdSubclass,
            _In_ DWORD_PTR dwRefData) -> LRESULT
    {
        UNREFERENCED_PARAMETER(uIdSubclass);
        UNREFERENCED_PARAMETER(dwRefData);

        switch (uMsg)
        {
        case WM_CLOSE:
        case WM_NCDESTROY:
        {
            HWND ParentWindow = ::GetWindow(hWnd, GW_OWNER);
            if (ParentWindow && ::IsWindow(ParentWindow) && !::IsWindowEnabled(ParentWindow))
            {
                ::EnableWindow(ParentWindow, TRUE);
                // Activation is best effort; attaching input queues across the two UI
                // threads while a modal window is closing can block both threads.
                ::SetForegroundWindow(ParentWindow);
            }
            break;
        }
        default:
            break;
        }

        return ::DefSubclassProc(
            hWnd,
            uMsg,
            wParam,
            lParam);
    },
        0,
        0))
    {
        ::DestroyWindow(WindowHandle);
        return nullptr;
    }
    return WindowHandle;
}

HWND CreateXamlDialog(
    _In_opt_ HWND ParentWindowHandle)
{
    return ::CreateXamlWindow(
        ParentWindowHandle,
        WS_EX_STATICEDGE | WS_EX_DLGMODALFRAME,
        WS_CAPTION | WS_SYSMENU);
}

int ShowXamlWindow(
    _In_opt_ HWND WindowHandle,
    _In_ int Width,
    _In_ int Height,
    _In_ HWND ParentWindowHandle)
{
    if (!WindowHandle)
    {
        return -1;
    }

    UINT DpiValue = ::GetDpiForWindow(WindowHandle);

    int ScaledWidth = ::MulDiv(Width, DpiValue, USER_DEFAULT_SCREEN_DPI);
    int ScaledHeight = ::MulDiv(Height, DpiValue, USER_DEFAULT_SCREEN_DPI);

    MONITORINFO MonitorInfo = {};
    MonitorInfo.cbSize = sizeof(MONITORINFO);
    HMONITOR Monitor = ::MonitorFromWindow(
        ParentWindowHandle ? ParentWindowHandle : WindowHandle,
        MONITOR_DEFAULTTONEAREST);
    bool HaveWorkArea = Monitor && ::GetMonitorInfoW(Monitor, &MonitorInfo);
    RECT ParentRect = HaveWorkArea ? MonitorInfo.rcWork : RECT{};
    if (ParentWindowHandle)
        ::GetWindowRect(ParentWindowHandle, &ParentRect);

    if (HaveWorkArea)
    {
        ScaledWidth = (std::min)(ScaledWidth, static_cast<int>(MonitorInfo.rcWork.right - MonitorInfo.rcWork.left));
        ScaledHeight = (std::min)(ScaledHeight, static_cast<int>(MonitorInfo.rcWork.bottom - MonitorInfo.rcWork.top));
    }
    int X = ParentRect.left + ((ParentRect.right - ParentRect.left - ScaledWidth) / 2);
    int Y = ParentRect.top + ((ParentRect.bottom - ParentRect.top - ScaledHeight) / 2);
    if (HaveWorkArea)
    {
        X = std::clamp(X, static_cast<int>(MonitorInfo.rcWork.left),
            static_cast<int>(MonitorInfo.rcWork.right) - ScaledWidth);
        Y = std::clamp(Y, static_cast<int>(MonitorInfo.rcWork.top),
            static_cast<int>(MonitorInfo.rcWork.bottom) - ScaledHeight);
    }

    ::SetWindowPos(
        WindowHandle,
        nullptr,
        X,
        Y,
        ScaledWidth,
        ScaledHeight,
        SWP_NOZORDER | SWP_NOACTIVATE);

    ::ShowWindow(WindowHandle, SW_SHOW);
    ::UpdateWindow(WindowHandle);

    return ::MileXamlContentWindowDefaultMessageLoop();
}

static int MeasureXamlDialogHeight(HWND WindowHandle, double Width, int Height, LPVOID Content)
{
    // Measure dialogs at their actual client width instead of stretching short
    // messages across a fixed-height empty canvas. The requested height remains
    // an upper bound for long or scrollable content.
    try
    {
        winrt::Windows::Foundation::IInspectable Object{nullptr};
        winrt::copy_from_abi(Object, Content);
        if (auto Element = Object.try_as<winrt::Windows::UI::Xaml::FrameworkElement>())
        {
            RECT Client{}, Outer{};
            ::GetClientRect(WindowHandle, &Client);
            ::GetWindowRect(WindowHandle, &Outer);
            double Scale = static_cast<double>(::GetDpiForWindow(WindowHandle)) / USER_DEFAULT_SCREEN_DPI;
            if (Scale <= 0) Scale = 1;
            double FrameWidth = (Outer.right - Outer.left - Client.right + Client.left) / Scale;
            double FrameHeight = (Outer.bottom - Outer.top - Client.bottom + Client.top) / Scale;
            Element.Measure({static_cast<float>((std::max)(1.0, Width - FrameWidth)),
                std::numeric_limits<float>::infinity()});
            double Desired = Element.DesiredSize().Height + FrameHeight;
            if (std::isfinite(Desired) && Desired > 0)
                Height = (std::min)(Height, (std::max)(140, static_cast<int>(std::ceil(Desired))));
        }
    }
    catch (...) { /* Keep the requested size if a custom content type cannot be measured. */ }
    return Height;
}

int ShowXamlDialog(
    _In_opt_ HWND WindowHandle,
    _In_ int Width,
    _In_ int Height,
    _In_ LPVOID Content,
    _In_ HWND ParentWindowHandle)
{
    if (!WindowHandle)
    {
        return -1;
    }

    ::MileAllowNonClientDefaultDrawingForWindow(WindowHandle, FALSE);

    HMENU MenuHandle = ::GetSystemMenu(WindowHandle, FALSE);
    if (MenuHandle)
    {
        ::RemoveMenu(MenuHandle, 0, MF_SEPARATOR);
        ::RemoveMenu(MenuHandle, SC_RESTORE, MF_BYCOMMAND);
        ::RemoveMenu(MenuHandle, SC_SIZE, MF_BYCOMMAND);
        ::RemoveMenu(MenuHandle, SC_MINIMIZE, MF_BYCOMMAND);
        ::RemoveMenu(MenuHandle, SC_MAXIMIZE, MF_BYCOMMAND);
    }

    if (ParentWindowHandle)
    {
        ::EnableWindow(ParentWindowHandle, FALSE);
    }

    if (FAILED(::SetXamlWindowContent(
        WindowHandle,
        Content)))
    {
        ::DestroyWindow(WindowHandle);
        return -1;
    }

    Height = ::MeasureXamlDialogHeight(WindowHandle, Width, Height, Content);

    int Result = ::ShowXamlWindow(
        WindowHandle,
        Width,
        Height,
        ParentWindowHandle);

    return Result;
}

void FitXamlDialogHeight(HWND WindowHandle, LPVOID Content, int MaximumHeight)
{
    RECT Bounds{};
    if (!::IsWindow(WindowHandle) || !::GetWindowRect(WindowHandle, &Bounds)) return;
    double Scale = static_cast<double>(::GetDpiForWindow(WindowHandle)) / USER_DEFAULT_SCREEN_DPI;
    if (Scale <= 0) Scale = 1;
    int Height = static_cast<int>(std::ceil(::MeasureXamlDialogHeight(
        WindowHandle, (Bounds.right - Bounds.left) / Scale, MaximumHeight, Content) * Scale));
    // Validation can reveal extra content. Grow once as needed; do not shrink
    // or recenter the form while the user is correcting an input.
    if (Height <= Bounds.bottom - Bounds.top) return;
    int Top = Bounds.top;
    MONITORINFO Monitor{sizeof(MONITORINFO)};
    if (::GetMonitorInfoW(::MonitorFromWindow(WindowHandle, MONITOR_DEFAULTTONEAREST), &Monitor))
    {
        Height = (std::min)(Height, static_cast<int>(Monitor.rcWork.bottom - Monitor.rcWork.top));
        Top = std::clamp(Top, static_cast<int>(Monitor.rcWork.top),
            static_cast<int>(Monitor.rcWork.bottom) - Height);
    }
    ::SetWindowPos(WindowHandle, nullptr, Bounds.left, Top, Bounds.right - Bounds.left,
        Height, SWP_NOZORDER | SWP_NOACTIVATE);
}


namespace
{
    thread_local std::map<HWND, winrt::weak_ref<winrt::Windows::UI::Xaml::FrameworkElement>> XamlRoots;
    struct PendingXamlMessage { HWND Owner; std::wstring Text, Title; };
    thread_local std::set<HWND> ActiveXamlDialogs;
    thread_local std::map<HWND, winrt::weak_ref<winrt::Windows::UI::Xaml::Controls::ContentDialog>> ActiveDialogControls;
    thread_local std::deque<PendingXamlMessage> PendingXamlMessages;

    LRESULT CALLBACK XamlRootLifetime(HWND Window, UINT Message, WPARAM WParam, LPARAM LParam,
        UINT_PTR Id, DWORD_PTR)
    {
        if (Message == WM_CLOSE || Message == WM_NCDESTROY)
            if (auto Found = ActiveDialogControls.find(Window); Found != ActiveDialogControls.end())
                if (auto Dialog = Found->second.get()) try { Dialog.Hide(); } catch (...) {}
        if (Message == WM_NCDESTROY)
        {
            XamlRoots.erase(Window);
            ::RemoveWindowSubclass(Window, XamlRootLifetime, Id);
        }
        return ::DefSubclassProc(Window, Message, WParam, LParam);
    }
}

HRESULT SetXamlWindowContent(HWND WindowHandle, LPVOID Content) noexcept
{
    try
    {
        auto Status = ::MileXamlSetXamlContentForContentWindow(WindowHandle, Content);
        if (FAILED(Status)) return Status;
        winrt::Windows::Foundation::IInspectable Object{nullptr};
        winrt::copy_from_abi(Object, Content);
        if (auto Element = Object.try_as<winrt::Windows::UI::Xaml::FrameworkElement>())
        {
            XamlRoots[WindowHandle] = winrt::make_weak(Element);
            if (!::SetWindowSubclass(WindowHandle, XamlRootLifetime, 0x4e424344, 0))
            {
                XamlRoots.erase(WindowHandle);
                auto Error = ::GetLastError();
                return Error ? HRESULT_FROM_WIN32(Error) : E_FAIL;
            }
        }
        return Status;
    }
    catch (...) { return winrt::to_hresult(); }
}

winrt::Windows::Foundation::IAsyncOperation<int> ShowModernMessageBoxAsync(
    HWND ParentWindowHandle, winrt::hstring Text, winrt::hstring Title, UINT Flags)
{
    using namespace winrt::Windows::UI::Xaml;
    using namespace winrt::Windows::UI::Xaml::Controls;
    auto Found = XamlRoots.find(ParentWindowHandle);
    auto Root = Found == XamlRoots.end() ? FrameworkElement{nullptr} : Found->second.get();
    if (!Root || !Root.XamlRoot())
        throw winrt::hresult_illegal_method_call(L"A loaded XAML owner is required for this dialog.");

    if (!ActiveXamlDialogs.empty())
    {
        if ((Flags & MB_TYPEMASK) == MB_YESNO) co_return IDNO;
        bool Duplicate = std::any_of(PendingXamlMessages.begin(), PendingXamlMessages.end(),
            [&](auto const& Item) { return Item.Owner == ParentWindowHandle && Item.Text == Text && Item.Title == Title; });
        if (!Duplicate && PendingXamlMessages.size() < 16)
            PendingXamlMessages.push_back({ParentWindowHandle, Text.c_str(), Title.c_str()});
        co_return IDOK;
    }
    ActiveXamlDialogs.insert(ParentWindowHandle);
    auto EndModal = Mile::ScopeExitTaskHandler([&]() { ActiveXamlDialogs.erase(ParentWindowHandle); ActiveDialogControls.erase(ParentWindowHandle); });
    co_await winrt::resume_foreground(Root.Dispatcher());
    if (!::IsWindow(ParentWindowHandle)) co_return IDNO;
    ContentDialog Dialog;
    ActiveDialogControls[ParentWindowHandle] = winrt::make_weak(Dialog);
    Dialog.XamlRoot(Root.XamlRoot());
    Dialog.Title(winrt::box_value(winrt::hstring(Title)));
    TextBlock Body;
    Body.Text(Text);
    Body.TextWrapping(TextWrapping::Wrap);
    Body.IsTextSelectionEnabled(true);
    ScrollViewer Scroll;
    Scroll.Content(Body);
    Scroll.MaxHeight(360);
    Scroll.HorizontalScrollBarVisibility(ScrollBarVisibility::Disabled);
    Scroll.VerticalScrollBarVisibility(ScrollBarVisibility::Auto);
    Dialog.Content(Scroll);
    const bool Confirm = (Flags & MB_TYPEMASK) == MB_YESNO;
    const bool Chinese = PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE;
    Dialog.CloseButtonText(Confirm ? (Chinese ? L"取消" : L"Cancel") : (Chinese ? L"关闭" : L"Close"));
    Dialog.DefaultButton(ContentDialogButton::Close);
    if (Confirm)
    {
        Dialog.PrimaryButtonText(Chinese ? L"继续" : L"Continue");
        if ((Flags & MB_ICONMASK) == MB_ICONWARNING)
        {
            auto Style = Application::Current().Resources().TryLookup(winrt::box_value(L"NanaBoxDangerButtonStyle")).try_as<winrt::Windows::UI::Xaml::Style>();
            if (Style) Dialog.PrimaryButtonStyle(Style);
        }
    }
    winrt::Windows::UI::Xaml::Automation::AutomationProperties::SetAutomationId(Dialog, L"ModernConfirmationDialog");
    auto Choice = co_await Dialog.ShowAsync();
    int Result = Confirm ? (Choice == ContentDialogResult::Primary ? IDYES : IDNO) : IDOK;
    auto Current = XamlRoots.find(ParentWindowHandle);
    if (!::IsWindow(ParentWindowHandle) || Current == XamlRoots.end() || Current->second.get() != Root)
        Result = IDNO;
    ActiveXamlDialogs.erase(ParentWindowHandle);
    while (!PendingXamlMessages.empty())
    {
        auto Pending = std::move(PendingXamlMessages.front());
        PendingXamlMessages.pop_front();
        if (::IsWindow(Pending.Owner))
            co_await ::ShowModernMessageBoxAsync(Pending.Owner, winrt::hstring(Pending.Text), winrt::hstring(Pending.Title), MB_OK);
    }
    auto Owner = XamlRoots.find(ParentWindowHandle);
    if (!::IsWindow(ParentWindowHandle) || Owner == XamlRoots.end() || Owner->second.get() != Root) Result = IDNO;
    co_return Result;
}

namespace
{
    winrt::fire_and_forget PresentModernMessage(HWND Owner, winrt::hstring Instruction, winrt::hstring Content)
    {
        try { co_await ::ShowModernMessageBoxAsync(Owner, Content, Instruction, MB_OK); }
        catch (...)
        {
            auto Error = Mile::WinRT::ToHResultError();
            ::OutputDebugStringW(Error.message().c_str());
            ::ShowMessageDialog(nullptr, Instruction, Content);
        }
    }

}

void ShowMessageDialog(
    _In_opt_ HWND ParentWindowHandle,
    _In_ winrt::hstring const& InstructionText,
    _In_ winrt::hstring const& ContentText)
{
    auto Owner = XamlRoots.find(ParentWindowHandle);
    if (Owner != XamlRoots.end() && Owner->second.get())
    {
        PresentModernMessage(ParentWindowHandle, InstructionText, ContentText);
        return;
    }
    winrt::handle Thread = winrt::handle(Mile::CreateThread([ParentWindowHandle, InstructionText, ContentText]()
    {
        winrt::check_hresult(::MileXamlThreadInitialize());

        HWND WindowHandle = ::CreateXamlDialog(ParentWindowHandle);
        if (!WindowHandle)
        {
            return;
        }

        using InstanceType = winrt::NanaBox::MessagePage;
        using ImplementationType = winrt::NanaBox::implementation::MessagePage;
        InstanceType Window = winrt::make<ImplementationType>(
            WindowHandle,
            InstructionText,
            ContentText);
        ::ShowXamlDialog(
            WindowHandle,
            480,
            320,
            winrt::get_abi(Window),
            ParentWindowHandle);

        // Do not call MileXamlThreadUninitialize instead, because it will cause
        // second time uninitialization in some Windows releases, which will
        // lead to a crash.
        {
            ::SendMessageW(WindowHandle, WM_CLOSE, 0, 0);
            ::TerminateThread(::GetCurrentThread(), 0);
        }
    }));
    // The dialog thread sends synchronous messages to its owner when
    // disabling, re-enabling and activating the owner window.
    if (!Thread)
    {
        return;
    }
    HANDLE ThreadHandle = Thread.get();
    bool RepostQuit = false;
    int QuitCode = 0;
    for (;;)
    {
        DWORD Result = ::MsgWaitForMultipleObjectsEx(
            1,
            &ThreadHandle,
            INFINITE,
            QS_ALLINPUT,
            MWMO_INPUTAVAILABLE);
        if (Result != WAIT_OBJECT_0 + 1)
        {
            break;
        }
        MSG Message;
        while (::PeekMessageW(&Message, nullptr, 0, 0, PM_REMOVE))
        {
            if (Message.message == WM_QUIT)
            {
                RepostQuit = true;
                QuitCode = static_cast<int>(Message.wParam);
            }
            else
            {
                ::TranslateMessage(&Message);
                ::DispatchMessageW(&Message);
            }
        }
    }
    if (RepostQuit)
    {
        ::PostQuitMessage(QuitCode);
    }
}

void ShowErrorMessageDialog(
    _In_opt_ HWND ParentWindowHandle,
    _In_ winrt::hresult_error const& Exception)
{
    ::ShowMessageDialog(
        ParentWindowHandle,
        Mile::WinRT::GetLocalizedString(
            L"Messages/ErrorInstructionText"),
        winrt::hstring(Mile::FormatWideString(
            L"[0x%08lX] - %s",
            static_cast<HRESULT>(Exception.code()),
            Exception.message().c_str())));
}

void ShowErrorMessageDialog(
    _In_ winrt::hresult_error const& Exception)
{
    ::ShowErrorMessageDialog(nullptr, Exception);
}

void SimpleRemoveDirectory(
    _In_ LPCWSTR RootPath)
{
    HANDLE RootHandle = ::MileCreateFile(
        RootPath,
        SYNCHRONIZE |
        FILE_LIST_DIRECTORY |
        DELETE |
        FILE_READ_ATTRIBUTES |
        FILE_WRITE_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr,
        OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
        nullptr);
    if (RootHandle != INVALID_HANDLE_VALUE)
    {
        Mile::EnumerateFileByHandle(
            RootHandle,
            [&](
                _In_ PMILE_FILE_ENUMERATE_INFORMATION Information) -> BOOL
        {
            if (::MileIsDotsName(Information->FileName))
            {
                return TRUE;
            }

            std::wstring CurrentPath = Mile::FormatWideString(
                L"%s\\%s",
                RootPath,
                Information->FileName);

            if (Information->FileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            {
                ::SimpleRemoveDirectory(CurrentPath.c_str());
                return TRUE;
            }

            ::MileDeleteFileIgnoreReadonlyAttribute(CurrentPath.c_str());

            return TRUE;
        });

        ::MileDeleteFileIgnoreReadonlyAttributeByHandle(RootHandle);

        ::CloseHandle(RootHandle);
    }
}

std::wstring GetLocalStateFolderPath()
{
    static std::wstring CachedResult = ([]() -> std::wstring
    {
        std::wstring FolderPath;
        {
            LPWSTR RawFolderPath = nullptr;
            // KF_FLAG_FORCE_APP_DATA_REDIRECTION, when engaged, causes
            // SHGetKnownFolderPath to return the new AppModel paths
            // (Packages/xxx/RoamingState, etc.) for standard path requests.
            // Using this flag allows us to avoid
            // Windows.Storage.ApplicationData completely.
            winrt::check_hresult(::SHGetKnownFolderPath(
                FOLDERID_LocalAppData,
                KF_FLAG_FORCE_APP_DATA_REDIRECTION,
                nullptr,
                &RawFolderPath));
            FolderPath = std::wstring(RawFolderPath);
            if (!Mile::WinRT::IsPackagedMode())
            {
                FolderPath += L"\\M2-Team\\NanaBox";
            }
            ::CoTaskMemFree(RawFolderPath);
        }

        // Create the directory if it doesn't exist.
        ::MileCreateDirectory(FolderPath.c_str());

        return FolderPath;
    }());

    return CachedResult;
}

std::wstring GetCurrentProcessModulePath()
{
    // 32767 is the maximum path length without the terminating null character.
    std::wstring Path(32767, L'\0');
    Path.resize(::GetModuleFileNameW(
        nullptr, &Path[0], static_cast<DWORD>(Path.size())));
    return Path;
}

DWORD SimpleCreateVirtualDisk(
    _In_ PCWSTR Path,
    _In_ UINT64 Size,
    _Out_ PHANDLE Handle)
{
    VIRTUAL_STORAGE_TYPE StorageType;
    StorageType.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_UNKNOWN;
    StorageType.VendorId = VIRTUAL_STORAGE_TYPE_VENDOR_UNKNOWN;

    CREATE_VIRTUAL_DISK_PARAMETERS Parameters;
    std::memset(&Parameters, 0, sizeof(CREATE_VIRTUAL_DISK_PARAMETERS));
    Parameters.Version = CREATE_VIRTUAL_DISK_VERSION_2;
    Parameters.Version2.MaximumSize = Size;
    Parameters.Version2.BlockSizeInBytes =
        (0 == ::_wcsicmp(::PathFindExtensionW(Path), L".vhdx"))
        ? 0x100000 // 1 MiB for VHDX
        : 0x80000; // 512 KiB for VHD

    return ::CreateVirtualDisk(
        &StorageType,
        Path,
        VIRTUAL_DISK_ACCESS_NONE,
        nullptr,
        CREATE_VIRTUAL_DISK_FLAG_NONE,
        0,
        &Parameters,
        nullptr,
        Handle);
}

DWORD SimpleResizeVirtualDisk(
    _In_ PCWSTR Path,
    _In_ UINT64 Size)
{
    HANDLE DiskHandle = INVALID_HANDLE_VALUE;

    VIRTUAL_STORAGE_TYPE StorageType;
    StorageType.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_UNKNOWN;
    StorageType.VendorId = VIRTUAL_STORAGE_TYPE_VENDOR_UNKNOWN;

    DWORD Error = ::OpenVirtualDisk(
        &StorageType,
        Path,
        VIRTUAL_DISK_ACCESS_ALL,
        OPEN_VIRTUAL_DISK_FLAG_NONE,
        nullptr,
        &DiskHandle);
    if (ERROR_SUCCESS == Error)
    {
        RESIZE_VIRTUAL_DISK_PARAMETERS Parameters;
        std::memset(&Parameters, 0, sizeof(RESIZE_VIRTUAL_DISK_PARAMETERS));
        Parameters.Version = RESIZE_VIRTUAL_DISK_VERSION_1;
        Parameters.Version1.NewSize = Size;

        Error = ::ResizeVirtualDisk(
            DiskHandle,
            RESIZE_VIRTUAL_DISK_FLAG_NONE,
            &Parameters,
            nullptr);

        ::CloseHandle(DiskHandle);
    }
    return Error;
}

DWORD SimpleCompactVirtualDisk(
    _In_ PCWSTR Path)
{
    HANDLE DiskHandle = INVALID_HANDLE_VALUE;

    VIRTUAL_STORAGE_TYPE StorageType;
    StorageType.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_UNKNOWN;
    StorageType.VendorId = VIRTUAL_STORAGE_TYPE_VENDOR_UNKNOWN;

    DWORD Error = ::OpenVirtualDisk(
        &StorageType,
        Path,
        VIRTUAL_DISK_ACCESS_ALL,
        OPEN_VIRTUAL_DISK_FLAG_NONE,
        nullptr,
        &DiskHandle);
    if (ERROR_SUCCESS == Error)
    {
        Error = ::CompactVirtualDisk(
            DiskHandle,
            COMPACT_VIRTUAL_DISK_FLAG_NONE,
            nullptr,
            nullptr);

        ::CloseHandle(DiskHandle);
    }
    return Error;
}

winrt::handle ShowAboutDialog(
    _In_ HWND ParentWindowHandle)
{
    return winrt::handle(Mile::CreateThread([=]()
    {
        winrt::check_hresult(::MileXamlThreadInitialize());

        HWND WindowHandle = ::CreateXamlDialog(ParentWindowHandle);
        if (!WindowHandle)
        {
            return;
        }

        using InstanceType = winrt::NanaBox::AboutPage;
        using ImplementationType = winrt::NanaBox::implementation::AboutPage;
        InstanceType Window = winrt::make<ImplementationType>(WindowHandle);
        ::ShowXamlDialog(
            WindowHandle,
            480,
            320,
            winrt::get_abi(Window),
            ParentWindowHandle);

        // Do not call MileXamlThreadUninitialize instead, because it will cause
        // second time uninitialization in some Windows releases, which will
        // lead to a crash.
        {
            ::SendMessageW(WindowHandle, WM_CLOSE, 0, 0);
            ::TerminateThread(::GetCurrentThread(), 0);
        }
    }));
}

winrt::handle ShowVirtualMachineSettingsWindow(
    _In_ HWND ParentWindowHandle,
    std::wstring const& ConfigurationFilePath,
    std::wstring const& Name,
    _In_opt_ NanaBox::MainWindow* MainWindow, bool HostOnly)
{
    return winrt::handle(Mile::CreateThread([=]()
    {
        winrt::check_hresult(::MileXamlThreadInitialize());

        HWND WindowHandle = ::CreateXamlWindow(
            ParentWindowHandle,
            0,
            WS_OVERLAPPEDWINDOW);
        if (!WindowHandle)
        {
            return;
        }

        using InstanceType = winrt::NanaBox::VirtualMachineSettingsPage;
        using ImplementationType =
            winrt::NanaBox::implementation::VirtualMachineSettingsPage;
        InstanceType Window = winrt::make<ImplementationType>(
            WindowHandle,
            ConfigurationFilePath,
            Name,
            MainWindow, std::function<std::string(std::string const&)>{},
            std::shared_ptr<NanaBox::SettingsHostOperations>{}, HostOnly);
        if (ParentWindowHandle)
        {
            ::EnableWindow(ParentWindowHandle, FALSE);
        }
        if (FAILED(::SetXamlWindowContent(
            WindowHandle,
            winrt::get_abi(Window))))
        {
            ::DestroyWindow(WindowHandle);
            return;
        }
        ::ShowXamlWindow(
            WindowHandle,
            1040,
            740,
            ParentWindowHandle);

        // Do not call MileXamlThreadUninitialize instead, because it will cause
        // second time uninitialization in some Windows releases, which will
        // lead to a crash.
        {
            ::SendMessageW(WindowHandle, WM_CLOSE, 0, 0);
            ::TerminateThread(::GetCurrentThread(), 0);
        }
    }));
}

winrt::handle ShowNewVirtualHardDiskDialog(
    _In_ HWND ParentWindowHandle)
{
    return winrt::handle(Mile::CreateThread([=]()
    {
        winrt::check_hresult(::MileXamlThreadInitialize());

        HWND WindowHandle = ::CreateXamlDialog(ParentWindowHandle);
        if (!WindowHandle)
        {
            return;
        }

        using InstanceType =
            winrt::NanaBox::NewVirtualHardDiskPage;
        using ImplementationType =
            winrt::NanaBox::implementation::NewVirtualHardDiskPage;
        InstanceType Window = winrt::make<ImplementationType>(WindowHandle);
        ::ShowXamlDialog(
            WindowHandle,
            480,
            400,
            winrt::get_abi(Window),
            ParentWindowHandle);

        // Do not call MileXamlThreadUninitialize instead, because it will cause
        // second time uninitialization in some Windows releases, which will
        // lead to a crash.
        {
            ::SendMessageW(WindowHandle, WM_CLOSE, 0, 0);
            ::TerminateThread(::GetCurrentThread(), 0);
        }
    }));
}

winrt::handle ShowCompactVirtualHardDiskDialog(
    _In_ HWND ParentWindowHandle)
{
    return winrt::handle(Mile::CreateThread([=]()
    {
        try
        {
            COMDLG_FILTERSPEC SupportedFileTypes[] =
            {
                {
                    L"Virtual Hard Disk Files (*.vhd;*.vhdx)",
                    L"*.vhd;*.vhdx"
                }
            };
            LPWSTR RawFilePath = nullptr;
            winrt::check_hresult(::ShowFileDialog(
                ParentWindowHandle,
                FALSE,
                ARRAYSIZE(SupportedFileTypes),
                SupportedFileTypes,
                Mile::WinRT::GetLocalizedString(
                    L"CompactVirtualHardDiskWizard/PathTip").c_str(),
                nullptr,
                nullptr,
                &RawFilePath));
            auto FreeFilePath = Mile::ScopeExitTaskHandler([RawFilePath]()
            {
                ::CoTaskMemFree(RawFilePath);
            });
            std::wstring FilePath(RawFilePath);
            if (FilePath.empty())
            {
                return;
            }

            winrt::hstring SuccessInstructionText =
                Mile::WinRT::GetLocalizedString(
                    L"CompactVirtualHardDiskWizard/SuccessInstructionText");
            winrt::hstring SuccessContentText =
                Mile::WinRT::GetLocalizedString(
                    L"CompactVirtualHardDiskWizard/SuccessContextText");

            try
            {
                HWND WaitingHandle = ::ShowOperationWaitingWindow(
                    ParentWindowHandle);

                DWORD Error = ::SimpleCompactVirtualDisk(FilePath.c_str());

                if (ERROR_SUCCESS == Error)
                {
                    ::ShowMessageDialog(
                        ParentWindowHandle,
                        SuccessInstructionText.c_str(),
                        Mile::FormatWideString(
                            SuccessContentText.c_str(),
                            FilePath.c_str()).c_str());
                }
                else
                {
                    ::ShowErrorMessageDialog(
                        ParentWindowHandle,
                        winrt::hresult_error(HRESULT_FROM_WIN32(Error)));
                }

                ::SendMessageW(WaitingHandle, WM_CLOSE, 0, 0);
            }
            catch (...)
            {

            }
        }
        catch (...)
        {

        }
    }));
}

winrt::handle ShowResizeVirtualHardDiskDialog(
    _In_ HWND ParentWindowHandle)
{
    return winrt::handle(Mile::CreateThread([=]()
    {
        winrt::check_hresult(::MileXamlThreadInitialize());

        HWND WindowHandle = ::CreateXamlDialog(ParentWindowHandle);
        if (!WindowHandle)
        {
            return;
        }

        using InstanceType =
            winrt::NanaBox::ResizeVirtualHardDiskPage;
        using ImplementationType =
            winrt::NanaBox::implementation::ResizeVirtualHardDiskPage;
        InstanceType Window = winrt::make<ImplementationType>(WindowHandle);
        ::ShowXamlDialog(
            WindowHandle,
            480,
            400,
            winrt::get_abi(Window),
            ParentWindowHandle);

        // Do not call MileXamlThreadUninitialize instead, because it will cause
        // second time uninitialization in some Windows releases, which will
        // lead to a crash.
        {
            ::SendMessageW(WindowHandle, WM_CLOSE, 0, 0);
            ::TerminateThread(::GetCurrentThread(), 0);
        }
    }));
}

BOOL LaunchDocumentation()
{
    SHELLEXECUTEINFOW ExecInfo = {};
    ExecInfo.cbSize = sizeof(SHELLEXECUTEINFOW);
    ExecInfo.lpVerb = L"open";
    ExecInfo.lpFile =
        L"https://github.com/M2Team/NanaBox/"
        L"blob/main/Documents/ConfigurationReference.md";
    ExecInfo.nShow = SW_SHOWNORMAL;
    return ::ShellExecuteExW(&ExecInfo);
}

std::string GetCurrentProcessUserStringSid()
{
    static std::string CachedResult = ([]() -> std::string
    {
        std::string Result;

        HANDLE CurrentProcessToken = nullptr;
        if (::OpenProcessToken(
            ::GetCurrentProcess(),
            TOKEN_ALL_ACCESS,
            &CurrentProcessToken))
        {
            DWORD Length = 0;
            ::GetTokenInformation(
                CurrentProcessToken,
                TOKEN_INFORMATION_CLASS::TokenUser,
                nullptr,
                0,
                &Length);
            if (ERROR_INSUFFICIENT_BUFFER == ::GetLastError())
            {
                PTOKEN_USER Information = reinterpret_cast<PTOKEN_USER>(
                    ::MileAllocateMemory(Length));
                if (Information)
                {
                    if (::GetTokenInformation(
                        CurrentProcessToken,
                        TOKEN_INFORMATION_CLASS::TokenUser,
                        Information,
                        Length,
                        &Length))
                    {
                        LPWSTR StringSid = nullptr;
                        if (::ConvertSidToStringSidW(
                            Information->User.Sid,
                            &StringSid))
                        {
                            Result = Mile::ToString(
                                CP_UTF8,
                                std::wstring(StringSid));
                            ::LocalFree(StringSid);
                        }
                    }

                    ::MileFreeMemory(Information);
                }
            }

            ::CloseHandle(CurrentProcessToken);
        }

        return Result;
    }());

    return CachedResult;
}

HWND ShowOperationWaitingWindow(
    _In_ HWND ParentWindowHandle)
{
    HWND Result = nullptr;

    HANDLE ReturnEvent = ::CreateEventExW(
        nullptr,
        nullptr,
        0,
        EVENT_ALL_ACCESS);
    if (!ReturnEvent)
    {
        return nullptr;
    }

    ::CloseHandle(Mile::CreateThread([=, &Result]()
    {
        winrt::check_hresult(::MileXamlThreadInitialize());

        HWND WindowHandle = ::CreateXamlWindow(
            ParentWindowHandle,
            0,
            WS_POPUP);
        if (!WindowHandle)
        {
            return;
        }
        Result = WindowHandle;

        ::SetEvent(ReturnEvent);

        DWM_WINDOW_CORNER_PREFERENCE Preference = DWMWCP_ROUNDSMALL;
        ::DwmSetWindowAttribute(
            WindowHandle,
            DWMWA_WINDOW_CORNER_PREFERENCE,
            &Preference,
            sizeof(DWM_WINDOW_CORNER_PREFERENCE));

        winrt::ProgressRing Content = winrt::ProgressRing();
        Content.Margin(winrt::ThicknessHelper::FromUniformLength(12));
        Content.HorizontalAlignment(winrt::HorizontalAlignment::Stretch);
        Content.VerticalAlignment(winrt::VerticalAlignment::Stretch);
        // Content.IsActive(true);

        ::ShowXamlDialog(
            WindowHandle,
            72,
            72,
            winrt::get_abi(Content),
            ParentWindowHandle);

        // Do not call MileXamlThreadUninitialize instead, because it will cause
        // second time uninitialization in some Windows releases, which will
        // lead to a crash.
        {
            ::SendMessageW(WindowHandle, WM_CLOSE, 0, 0);
            ::TerminateThread(::GetCurrentThread(), 0);
        }
    }));

    ::WaitForSingleObjectEx(ReturnEvent, INFINITE, FALSE);

    return Result;
}
