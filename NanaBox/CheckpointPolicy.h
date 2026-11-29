#pragma once

#include <Mile.Json.h>
#include <stdexcept>
#include <string>

namespace NanaBox
{
    enum class CheckpointMode { Standard, Production };

    inline std::string CheckpointModeName(CheckpointMode Mode)
    {
        switch (Mode)
        {
        case CheckpointMode::Standard: return "Standard";
        case CheckpointMode::Production: return "Production";
        default: throw std::invalid_argument("Invalid checkpoint mode");
        }
    }

    inline CheckpointMode ParseCheckpointMode(std::string const& Value)
    {
        if (Value == "Standard") return CheckpointMode::Standard;
        if (Value == "Production") return CheckpointMode::Production;
        throw std::invalid_argument("Checkpoint mode must be Standard or Production");
    }

    struct CheckpointPolicy
    {
        bool Enabled = true;
        CheckpointMode Mode = CheckpointMode::Production;
        bool FallbackToStandard = true;
        bool Automatic = false;
        std::string Location;
    };

    inline nlohmann::json SerializeCheckpointPolicy(CheckpointPolicy const& Policy)
    {
        if (Policy.Location.size() > 32767 || Policy.Location.find('\0') != std::string::npos)
            throw std::invalid_argument("Invalid checkpoint storage location");
        return {{"Enabled", Policy.Enabled}, {"Mode", CheckpointModeName(Policy.Mode)},
            {"FallbackToStandard", Policy.FallbackToStandard}, {"Automatic", Policy.Automatic},
            {"Location", Policy.Location}};
    }

    inline CheckpointPolicy ParseCheckpointPolicy(nlohmann::json const& Value)
    {
        if (!Value.is_object()) throw std::invalid_argument("Checkpoint settings must be an object");
        CheckpointPolicy Result;
        auto Known = SerializeCheckpointPolicy(Result);
        for (auto const& [Key, Item] : Value.items())
        {
            if (!Known.contains(Key)) throw std::invalid_argument("Unknown checkpoint setting: " + Key);
            if ((Known.at(Key).is_boolean() && !Item.is_boolean()) ||
                (Known.at(Key).is_string() && !Item.is_string()))
                throw std::invalid_argument("Invalid checkpoint setting type: " + Key);
        }
        Result.Enabled = Value.value("Enabled", true);
        Result.Mode = ParseCheckpointMode(Value.value("Mode", std::string("Production")));
        Result.FallbackToStandard = Value.value("FallbackToStandard", true);
        Result.Automatic = Value.value("Automatic", false);
        Result.Location = Value.value("Location", std::string());
        (void)SerializeCheckpointPolicy(Result);
        return Result;
    }

    struct CheckpointCaptureCapabilities
    {
        bool SavedState = false;
        bool ProductionQuiescing = false;
    };

    struct CheckpointCapturePlan
    {
        CheckpointMode RequestedMode = CheckpointMode::Standard;
        CheckpointMode ActualMode = CheckpointMode::Standard;
        bool CaptureMemory = false;
        bool QuiesceGuest = false;
        bool FellBackToStandard = false;
    };

    // Capability discovery precedes capture. A later quiesce failure may only
    // fall back after the backend confirms that guest quiescing was undone.
    inline CheckpointCapturePlan PlanCheckpointCapture(CheckpointPolicy const& Policy,
        bool VmRunning, CheckpointCaptureCapabilities const& Capabilities)
    {
        (void)SerializeCheckpointPolicy(Policy);
        if (!Policy.Enabled) throw std::invalid_argument("Checkpoints are disabled for this virtual machine");
        CheckpointCapturePlan Result;
        Result.RequestedMode = Result.ActualMode = Policy.Mode;
        // With a stopped VM, neither mode captures RAM or needs guest services.
        if (!VmRunning) return Result;
        if (Policy.Mode == CheckpointMode::Production && Capabilities.ProductionQuiescing)
        {
            Result.QuiesceGuest = true;
            return Result;
        }
        if (Policy.Mode == CheckpointMode::Production)
        {
            if (!Policy.FallbackToStandard)
                throw std::invalid_argument("The guest does not support production checkpoint quiescing");
            Result.ActualMode = CheckpointMode::Standard;
            Result.FellBackToStandard = true;
        }
        if (!Capabilities.SavedState)
            throw std::invalid_argument("This virtual machine cannot capture its running state");
        Result.CaptureMemory = true;
        return Result;
    }
}
