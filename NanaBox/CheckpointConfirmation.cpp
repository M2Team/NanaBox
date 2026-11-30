#include "pch.h"
#include "CheckpointConfirmation.h"
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Media.h>

winrt::Windows::Foundation::IAsyncOperation<bool> NanaBox::ConfirmCheckpointAction(
    winrt::Windows::UI::Xaml::FrameworkElement const& Anchor,
    winrt::hstring Description, winrt::hstring ActionText, bool Destructive)
{
    namespace Xaml = winrt::Windows::UI::Xaml;
    namespace Controls = Xaml::Controls;
    if (!Anchor || !Anchor.IsLoaded() || !Anchor.XamlRoot()) co_return false;
    auto Root = Anchor.XamlRoot();
    Controls::ContentDialog Dialog;
    Dialog.XamlRoot(Root);
    Dialog.Title(winrt::box_value(ActionText));
    Controls::TextBlock Message;
    Message.Text(Description);
    Message.TextWrapping(Xaml::TextWrapping::Wrap);
    Message.IsTextSelectionEnabled(true);
    Controls::ScrollViewer Scroll;
    Scroll.MaxHeight(360);
    Scroll.HorizontalScrollBarVisibility(Controls::ScrollBarVisibility::Disabled);
    Scroll.VerticalScrollBarVisibility(Controls::ScrollBarVisibility::Auto);
    Scroll.Content(Message);
    Dialog.Content(Scroll);
    Dialog.PrimaryButtonText(ActionText);
    auto Chinese = PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_CHINESE;
    Dialog.CloseButtonText(Chinese ? L"取消" : L"Cancel");
    // Enter must not approve deletion, rollback, power-off or permission grants.
    Dialog.DefaultButton(Controls::ContentDialogButton::Close);
    Xaml::Automation::AutomationProperties::SetAutomationId(Dialog, L"CheckpointConfirmationDialog");
    Xaml::Automation::AutomationProperties::SetName(Dialog, ActionText);
    Xaml::Automation::AutomationProperties::SetHelpText(Dialog, Description);
    if (Destructive)
    {
        auto Style = Xaml::Application::Current().Resources().TryLookup(
            winrt::box_value(L"NanaBoxDangerButtonStyle")).try_as<Xaml::Style>();
        if (Style) Dialog.PrimaryButtonStyle(Style);
    }
    bool OwnerUnloaded = false;
    auto Unloaded = Anchor.Unloaded(winrt::auto_revoke,
        [&OwnerUnloaded, WeakDialog = winrt::make_weak(Dialog)](auto const&, auto const&)
        {
            OwnerUnloaded = true;
            if (auto Current = WeakDialog.get()) Current.Hide();
        });
    auto Choice = co_await Dialog.ShowAsync();
    co_return !OwnerUnloaded && Anchor.IsLoaded() && Anchor.XamlRoot() == Root &&
        Choice == Controls::ContentDialogResult::Primary;
}
