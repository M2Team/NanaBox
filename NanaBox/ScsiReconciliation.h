#pragma once

#include "ScsiTopology.h"

namespace NanaBox
{
    // Validate the entire storage edit before the first HCS call. In
    // particular, reusing a vacated address must not disguise a disk move.
    template<typename SameBacking>
    bool CanApplyLiveScsi(VirtualMachineConfiguration const& Current,
        VirtualMachineConfiguration const& Desired, SameBacking const& Same)
    {
        if (Current.ScsiControllers.size() != Desired.ScsiControllers.size()) return false;
        for (auto const& Controller : Current.ScsiControllers)
            if (std::none_of(Desired.ScsiControllers.begin(), Desired.ScsiControllers.end(),
                [&](auto const& Item) { return ScsiControllerKey(Item.Id) == ScsiControllerKey(Controller.Id); })) return false;
        for (auto const& Previous : Current.ScsiDevices)
        {
            auto Replacement = std::find_if(Desired.ScsiDevices.begin(), Desired.ScsiDevices.end(),
                [&](auto const& Item) { return SameScsiAddress(Item, Previous); });
            if (Replacement == Desired.ScsiDevices.end() || Replacement->Type != Previous.Type) return false;
            for (auto const& Next : Desired.ScsiDevices)
                if (!SameScsiAddress(Next, Previous) && !Previous.Path.empty() && Same(Previous, Next))
                {
                    // Reusing the same read-only ISO is valid if the original
                    // drive remains mounted there. Writable disks are unique.
                    if (Previous.Type != ScsiDeviceType::VirtualImage || !Same(Previous, *Replacement)) return false;
                }
        }
        for (std::size_t Index = 0; Index < Desired.ScsiDevices.size(); ++Index)
        {
            auto const& Device = Desired.ScsiDevices[Index];
            if (Device.Path.empty() || Device.Type == ScsiDeviceType::VirtualImage) continue;
            for (std::size_t Other = Index + 1; Other < Desired.ScsiDevices.size(); ++Other)
                if (Same(Device, Desired.ScsiDevices[Other])) return false;
        }
        return true;
    }

    template<typename SameBacking, typename AddDevice, typename UpdateDevice, typename ReportFailure>
    std::vector<ScsiDeviceConfiguration> ReconcileScsiDevices(VirtualMachineConfiguration const& Current,
        VirtualMachineConfiguration const& Desired, SameBacking const& Same, AddDevice const& Add,
        UpdateDevice const& Update, ReportFailure const& Report)
    {
        if (!CanApplyLiveScsi(Current, Desired, Same))
            throw std::invalid_argument("Changing SCSI controllers, removing devices or moving attached devices requires shutting down the VM");
        auto Actual = Current.ScsiDevices;
        Actual.reserve(Actual.size() + Desired.ScsiDevices.size());
        for (auto Device : Desired.ScsiDevices)
        {
            // Modifications address the controller spelling used when HCS
            // created it, even if an imported file uses a GUID/case alias.
            for (auto const& Controller : Current.ScsiControllers)
                if (ScsiControllerKey(Controller.Id) == ScsiControllerKey(Device.ControllerId))
                { Device.ControllerId = Controller.Id; break; }
            auto Previous = std::find_if(Actual.begin(), Actual.end(),
                [&](auto const& Item) { return SameScsiAddress(Item, Device); });
            if (Previous != Actual.end())
            {
                if (Previous->Path == Device.Path) continue;
                try { Update(Device); Previous->Path = Device.Path; }
                catch (...) { Report("Update", Device); }
            }
            else
            {
                try { Add(Device); Actual.push_back(Device); }
                catch (...) { Report("Add", Device); }
            }
        }
        return Actual;
    }
}
