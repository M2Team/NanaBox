#include "pch.h"
#include "CheckpointConfirmation.h"
#include <memory>
#include <winrt/Windows.UI.Xaml.Automation.h>
#include <winrt/Windows.UI.Xaml.Controls.h>
#include <winrt/Windows.UI.Xaml.Controls.Primitives.h>
#include <winrt/Windows.UI.Xaml.Media.h>

winrt::Windows::Foundation::IAsyncOperation<bool> NanaBox::ConfirmCheckpointAction(
    winrt::Windows::UI::Xaml::FrameworkElement const& Anchor,
    winrt::hstring Description, winrt::hstring ActionText, bool Destructive)
{
    namespace Xaml = winrt::Windows::UI::Xaml;
    namespace Controls = Xaml::Controls;
    if (!Anchor || !Anchor.IsLoaded()) co_return false;
    auto Ui = winrt::apartment_context();
    struct Completion
    {
        winrt::handle Event{::CreateEventW(nullptr, TRUE, FALSE, nullptr)};
        bool Finished = false, Accepted = false;
        void Finish(bool Value)
        {
            if (Finished) return;
            Finished = true; Accepted = Value; ::SetEvent(Event.get());
        }
    };
    auto State = std::make_shared<Completion>();
    winrt::check_pointer(State->Event.get());
    Controls::Flyout Popup;
    Popup.Placement(Controls::Primitives::FlyoutPlacementMode::Bottom);
    Controls::StackPanel Panel;
    Panel.MinWidth(280); Panel.MaxWidth(400); Panel.Spacing(16);
    Controls::TextBlock Message;
    Message.Text(Description); Message.TextWrapping(Xaml::TextWrapping::Wrap);
    Message.MaxWidth(400); Message.FontSize(16);
    Controls::Button Confirm;
    Confirm.Content(winrt::box_value(ActionText)); Confirm.MinWidth(132);
    Confirm.HorizontalAlignment(Xaml::HorizontalAlignment::Right);
    Xaml::Automation::AutomationProperties::SetAutomationId(Confirm, L"CheckpointConfirmAction");
    Xaml::Automation::AutomationProperties::SetName(Confirm, ActionText);
    Xaml::Automation::AutomationProperties::SetHelpText(Confirm, Description);
    if (Destructive)
    {
        auto Color = Anchor.ActualTheme() == Xaml::ElementTheme::Dark
            ? winrt::Windows::UI::Color{255, 255, 153, 164}
            : winrt::Windows::UI::Color{255, 196, 43, 28};
        Confirm.Foreground(Xaml::Media::SolidColorBrush(Color));
    }
    else
    {
        auto Key = winrt::box_value(L"AccentButtonStyle");
        Xaml::FrameworkElement Element = Anchor;
        while (Element)
        {
            if (Element.Resources().HasKey(Key))
            {
                Confirm.Style(Element.Resources().Lookup(Key).as<Xaml::Style>());
                break;
            }
            Element = Xaml::Media::VisualTreeHelper::GetParent(Element).try_as<Xaml::FrameworkElement>();
        }
        if (!Element)
        {
            auto Resources = Xaml::Application::Current().Resources();
            if (Resources.HasKey(Key)) Confirm.Style(Resources.Lookup(Key).as<Xaml::Style>());
        }
    }
    Panel.Children().Append(Message); Panel.Children().Append(Confirm); Popup.Content(Panel);
    auto Closed = Popup.Closed(winrt::auto_revoke, [State](auto const&, auto const&) { State->Finish(false); });
    auto Unloaded = Anchor.Unloaded(winrt::auto_revoke, [State, WeakPopup = winrt::make_weak(Popup)](auto const&, auto const&)
    {
        State->Finish(false);
        if (auto Popup = WeakPopup.get()) Popup.Hide();
    });
    auto Clicked = Confirm.Click(winrt::auto_revoke, [State, WeakPopup = winrt::make_weak(Popup)](auto const&, auto const&)
    {
        State->Finish(true);
        if (auto Popup = WeakPopup.get()) Popup.Hide();
    });
    Popup.ShowAt(Anchor);
    co_await winrt::resume_on_signal(State->Event.get());
    co_await Ui;
    co_return Anchor.IsLoaded() && State->Accepted;
}
