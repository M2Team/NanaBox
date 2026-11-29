#pragma once

#include "NanaBox.Configuration.Specification.h"
#include <Mile.Json.h>
#include <limits>
#include <stdexcept>
#include <set>

namespace NanaBox
{
    inline void ValidateNetworkPortSettings(NetworkPortConfiguration const& Value)
    {
        if (Value.VlanId > 4094) throw std::invalid_argument("VLAN ID must be between 0 and 4094");
        if (Value.MinimumBandwidth > INT64_MAX || Value.MaximumBandwidth > INT64_MAX ||
            (Value.MaximumBandwidth && Value.MinimumBandwidth > Value.MaximumBandwidth))
            throw std::invalid_argument("Invalid minimum or maximum network bandwidth");
        if (Value.PortMirroring != "None" && Value.PortMirroring != "Source" && Value.PortMirroring != "Destination")
            throw std::invalid_argument("Invalid port mirroring mode");
        if (Value.IpsecOffloadMaximumSecurityAssociation > 4096)
            throw std::invalid_argument("IPsec offload supports zero (disabled) or 1 through 4096 security associations");
    }

    inline bool SameNetworkPortSettings(NetworkPortConfiguration const& A, NetworkPortConfiguration const& B)
    {
        if (A.Configured != B.Configured) return false;
        if (!A.Configured) return true;
        return A.AllowMacSpoofing == B.AllowMacSpoofing && A.AllowDhcpServer == B.AllowDhcpServer &&
            A.RouterGuard == B.RouterGuard && A.VlanId == B.VlanId &&
            A.MinimumBandwidth == B.MinimumBandwidth && A.MaximumBandwidth == B.MaximumBandwidth &&
            A.PortMirroring == B.PortMirroring && A.AllowTeaming == B.AllowTeaming &&
            A.VmqEnabled == B.VmqEnabled && A.IpsecOffloadMaximumSecurityAssociation == B.IpsecOffloadMaximumSecurityAssociation;
    }

    inline nlohmann::json FromNetworkPortSettings(NetworkPortConfiguration const& Value)
    {
        ValidateNetworkPortSettings(Value);
        return {{"AllowMacSpoofing", Value.AllowMacSpoofing}, {"AllowDhcpServer", Value.AllowDhcpServer},
            {"RouterGuard", Value.RouterGuard}, {"VlanId", Value.VlanId},
            {"MinimumBandwidth", Value.MinimumBandwidth}, {"MaximumBandwidth", Value.MaximumBandwidth},
            {"PortMirroring", Value.PortMirroring}, {"AllowTeaming", Value.AllowTeaming},
            {"VmqEnabled", Value.VmqEnabled}, {"IpsecOffloadMaximumSecurityAssociation", Value.IpsecOffloadMaximumSecurityAssociation}};
    }

    inline NetworkPortConfiguration ToNetworkPortSettings(nlohmann::json const& Json)
    {
        if (!Json.is_object()) throw std::invalid_argument("Network PortSettings must be an object");
        NetworkPortConfiguration Result; Result.Configured = true;
        auto Known = FromNetworkPortSettings(Result);
        for (auto const& [Key, Value] : Json.items())
        {
            if (!Known.contains(Key)) throw std::invalid_argument("Unknown network PortSettings property: " + Key);
            if (Known.at(Key).is_boolean() && !Value.is_boolean()) throw std::invalid_argument("A network permission must be Boolean");
            if (Known.at(Key).is_number_integer() && (!Value.is_number_integer() ||
                (Value.is_number_integer() && !Value.is_number_unsigned() && Value.get<std::int64_t>() < 0)))
                throw std::invalid_argument("A network limit must be a nonnegative integer");
            if (Known.at(Key).is_string() && !Value.is_string()) throw std::invalid_argument("A network mode must be a string");
        }
        auto Number = [&](char const* Key, std::uint64_t Default, std::uint64_t Maximum)
        {
            auto Value = Json.value(Key, Default);
            if (Value > Maximum) throw std::invalid_argument("Network setting exceeds its limit: " + std::string(Key));
            return Value;
        };
        Result.AllowMacSpoofing = Json.value("AllowMacSpoofing", false);
        Result.AllowDhcpServer = Json.value("AllowDhcpServer", true);
        Result.RouterGuard = Json.value("RouterGuard", false);
        Result.VlanId = static_cast<std::uint32_t>(Number("VlanId", 0, 4094));
        Result.MinimumBandwidth = Number("MinimumBandwidth", 0, INT64_MAX);
        Result.MaximumBandwidth = Number("MaximumBandwidth", 0, INT64_MAX);
        Result.PortMirroring = Json.value("PortMirroring", "None");
        Result.AllowTeaming = Json.value("AllowTeaming", false);
        Result.VmqEnabled = Json.value("VmqEnabled", true);
        Result.IpsecOffloadMaximumSecurityAssociation = static_cast<std::uint32_t>(Number("IpsecOffloadMaximumSecurityAssociation", 512, 4096));
        ValidateNetworkPortSettings(Result);
        return Result;
    }
    inline std::wstring NetworkBandwidthText(std::uint64_t Bits)
    {
        auto Result = std::to_wstring(Bits / 1000000);
        auto Fraction = Bits % 1000000;
        if (Fraction)
        {
            auto Tail = std::to_wstring(Fraction + 1000000).substr(1);
            while (Tail.back() == L'0') Tail.pop_back();
            Result += L"." + Tail;
        }
        return Result;
    }

    inline std::uint64_t ParseNetworkBandwidth(std::wstring const& Text)
    {
        if (Text.empty()) throw std::invalid_argument("A bandwidth value is required");
        std::uint64_t Whole = 0, Fraction = 0, Scale = 1;
        bool Decimal = false, Digit = false;
        for (auto Ch : Text)
        {
            if (Ch == L'.' && !Decimal && Digit) { Decimal = true; continue; }
            if (Ch < L'0' || Ch > L'9') throw std::invalid_argument("Enter bandwidth in Mbps using digits and an optional decimal point");
            Digit = true;
            auto N = static_cast<std::uint64_t>(Ch - L'0');
            if (Decimal)
            {
                if (Scale >= 1000000) throw std::invalid_argument("Bandwidth supports up to six decimal places");
                Fraction = Fraction * 10 + N; Scale *= 10;
            }
            else
            {
                if (Whole > (static_cast<std::uint64_t>(INT64_MAX) / 1000000 - N) / 10)
                    throw std::invalid_argument("Bandwidth is too large");
                Whole = Whole * 10 + N;
            }
        }
        auto Bits = Whole * 1000000 + Fraction * (1000000 / Scale);
        if (Bits > INT64_MAX) throw std::invalid_argument("Bandwidth is too large");
        return Bits;
    }

}
