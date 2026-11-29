#pragma once

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.Xaml.h>

namespace NanaBox
{
    winrt::Windows::Foundation::IAsyncOperation<bool> ConfirmCheckpointAction(
        winrt::Windows::UI::Xaml::FrameworkElement const& Anchor,
        winrt::hstring Description, winrt::hstring ActionText, bool Destructive = false);
}
