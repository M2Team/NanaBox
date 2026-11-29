#pragma once

#include "NanaBox.Configuration.Specification.h"
#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <stdexcept>

namespace NanaBox
{
    inline std::string ScsiControllerKey(std::string Value)
    {
        if (Value.size() == 38 && Value.front() == '{' && Value.back() == '}')
        {
            auto Candidate = Value.substr(1, 36);
            bool Guid = true;
            for (std::size_t Index = 0; Index < Candidate.size(); ++Index)
                Guid = Guid && ((Index == 8 || Index == 13 || Index == 18 || Index == 23)
                    ? Candidate[Index] == '-' : std::isxdigit(static_cast<unsigned char>(Candidate[Index])) != 0);
            if (Guid) Value = std::move(Candidate);
        }
        std::transform(Value.begin(), Value.end(), Value.begin(),
            [](unsigned char Character) { return static_cast<char>(std::tolower(Character)); });
        return Value;
    }

    inline void ValidateScsiControllerId(std::string const& Id)
    {
        if (Id.empty() || Id.size() > 128 || Id == "." || Id == ".." ||
            std::any_of(Id.begin(), Id.end(), [](unsigned char Character)
                { return Character < 32 || Character == '/' || Character == '\\'; }))
            throw std::invalid_argument("Invalid SCSI controller identifier");
    }

    // Legacy disks receive their original sequential LUNs once. Afterwards the
    // address is explicit, so removing/reordering rows never renumbers disks.
    inline void NormalizeScsiTopology(VirtualMachineConfiguration& Configuration)
    {
        if (Configuration.ScsiControllers.size() > 4)
            throw std::invalid_argument("A virtual machine supports up to four SCSI controllers");
        std::map<std::string, std::string> Controllers;
        std::map<std::string, std::set<std::uint32_t>> Occupied;
        for (auto const& Controller : Configuration.ScsiControllers)
        {
            ValidateScsiControllerId(Controller.Id);
            auto Key = ScsiControllerKey(Controller.Id);
            if (!Controllers.emplace(Key, Controller.Id).second)
                throw std::invalid_argument("Duplicate SCSI controller identifier");
        }
        for (auto& Device : Configuration.ScsiDevices)
        {
            if (Device.ControllerId.empty())
            {
                if (Configuration.ScsiControllers.empty())
                    throw std::invalid_argument("A SCSI device requires a controller");
                Device.ControllerId = Configuration.ScsiControllers.front().Id;
            }
            auto Key = ScsiControllerKey(Device.ControllerId);
            auto Controller = Controllers.find(Key);
            if (Controller == Controllers.end())
                throw std::invalid_argument("SCSI device references a missing controller");
            Device.ControllerId = Controller->second;
            if (Device.Location != UnassignedScsiLocation)
            {
                if (Device.Location >= 64)
                    throw std::invalid_argument("SCSI location must be between 0 and 63");
                if (!Occupied[Key].insert(Device.Location).second)
                    throw std::invalid_argument("Multiple devices occupy the same SCSI location");
            }
        }
        for (auto& Device : Configuration.ScsiDevices)
        {
            if (Device.Location != UnassignedScsiLocation) continue;
            auto& Slots = Occupied[ScsiControllerKey(Device.ControllerId)];
            std::uint32_t Location = 0;
            while (Location < 64 && Slots.find(Location) != Slots.end()) ++Location;
            if (Location == 64) throw std::invalid_argument("The SCSI controller has no free locations");
            Device.Location = Location;
            Slots.insert(Location);
        }
    }

    inline std::uint32_t RequiredScsiConfigurationVersion(VirtualMachineConfiguration const& Configuration)
    {
        if (Configuration.ScsiControllers.empty() && Configuration.ScsiDevices.empty()) return 1;
        if (Configuration.ScsiControllers.size() != 1 || Configuration.ScsiControllers[0].Id != DefaultScsiControllerId) return 2;
        for (std::size_t Index = 0; Index < Configuration.ScsiDevices.size(); ++Index)
            if (Configuration.ScsiDevices[Index].ControllerId != DefaultScsiControllerId || Configuration.ScsiDevices[Index].Location != Index) return 2;
        return 1;
    }

    inline bool SameScsiAddress(ScsiDeviceConfiguration const& Left, ScsiDeviceConfiguration const& Right)
    {
        return Left.Location == Right.Location &&
            ScsiControllerKey(Left.ControllerId) == ScsiControllerKey(Right.ControllerId);
    }

    inline std::string ScsiAttachmentResourcePath(ScsiDeviceConfiguration const& Device)
    {
        ValidateScsiControllerId(Device.ControllerId);
        if (Device.Location >= 64) throw std::invalid_argument("A resolved SCSI location is required");
        return "VirtualMachine/Devices/Scsi/" + Device.ControllerId + "/Attachments/" + std::to_string(Device.Location);
    }
}
