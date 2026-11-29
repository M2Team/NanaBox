#pragma once
#include "GuestFilesystemAccess.h"
#include "../GuestTool/WddmMapping.h"
#include <Mile.Json.h>
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <stdexcept>

namespace NanaBox
{
    inline bool IsGuestFilesystemAccountSid(std::string const& Sid)
    {
        // Windows account-domain and Entra user identifiers. Account existence
        // and SidTypeUser are checked again at trusted profile provisioning.
        if (Sid.rfind("S-1-5-21-", 0) != 0 && Sid.rfind("S-1-12-1-", 0) != 0) return false;
        size_t Position = 9;
        for (unsigned Part = 0; Part < 4; ++Part)
        {
            auto End = Sid.find('-', Position);
            if (Part == 3 ? End != std::string::npos : End == std::string::npos) return false;
            if (End == std::string::npos) End = Sid.size();
            if (End == Position || End - Position > 10 || (End - Position > 1 && Sid[Position] == '0')) return false;
            std::uint64_t Value = 0;
            for (auto Index = Position; Index < End; ++Index)
            {
                auto Ch = Sid[Index];
                if (Ch < '0' || Ch > '9') return false;
                Value = Value * 10 + static_cast<unsigned>(Ch - '0');
            }
            if (Value > 0xffffffffULL) return false;
            Position = End + 1;
        }
        return true;
    }

    inline void ValidateGuestFilesystemAccess(GuestFilesystemAccessConfiguration const& Value)
    {
        if (!Value.Alias.empty())
        {
            if (Value.Alias.size() > 200 || Value.Alias.find_first_of(",;\0", 0, 3) != std::string::npos)
                throw std::invalid_argument("Choose a guest filesystem alias of at most 200 UTF-8 bytes");
            auto Length = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, Value.Alias.data(), static_cast<int>(Value.Alias.size()), nullptr, 0);
            if (!Length) throw std::invalid_argument("Invalid guest filesystem alias encoding");
            std::wstring Alias(Length, L'\0');
            if (::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, Value.Alias.data(), static_cast<int>(Value.Alias.size()), Alias.data(), Length) != Length ||
                !Wddm::SafeComponent(Alias)) throw std::invalid_argument("Choose a valid guest filesystem alias");
        }
        if (Value.AuthorizedUserSids.size() > 64) throw std::invalid_argument("Too many guest filesystem users");
        for (auto const& Sid : Value.AuthorizedUserSids)
            if (!IsGuestFilesystemAccountSid(Sid)) throw std::invalid_argument("Choose an individual Windows account for guest file access");
        if (Value.Enabled && (Value.Alias.empty() || Value.AuthorizedUserSids.empty()))
            throw std::invalid_argument("Guest filesystem access requires an alias and explicit users");
    }

    inline GuestFilesystemAccessConfiguration ToGuestFilesystemAccess(nlohmann::json const& Input)
    {
        GuestFilesystemAccessConfiguration Result;
        if (!Input.is_object()) throw std::invalid_argument("Guest filesystem access settings must be an object");
        for (auto It = Input.begin(); It != Input.end(); ++It)
            if (It.key() != "Enabled" && It.key() != "ReadOnly" && It.key() != "Alias" && It.key() != "AuthorizedUserSids")
                throw std::invalid_argument("Unknown guest filesystem access setting");
        for (auto Key : {"Enabled", "ReadOnly"})
            if (Input.contains(Key) && !Input.at(Key).is_boolean()) throw std::invalid_argument("Guest filesystem permission flags must be boolean");
        Result.Enabled = Input.value("Enabled", false);
        Result.ReadOnly = Input.value("ReadOnly", true);
        if (Input.contains("Alias")) Result.Alias = Input.at("Alias").get<std::string>();
        if (Input.contains("AuthorizedUserSids"))
        {
            auto const& Users = Input.at("AuthorizedUserSids");
            if (!Users.is_array() || Users.size() > 64) throw std::invalid_argument("Invalid guest filesystem user selection");
            for (auto const& User : Users) Result.AuthorizedUserSids.push_back(User.get<std::string>());
            std::sort(Result.AuthorizedUserSids.begin(), Result.AuthorizedUserSids.end());
            Result.AuthorizedUserSids.erase(std::unique(Result.AuthorizedUserSids.begin(), Result.AuthorizedUserSids.end()), Result.AuthorizedUserSids.end());
        }
        ValidateGuestFilesystemAccess(Result);
        return Result;
    }

    inline nlohmann::json FromGuestFilesystemAccess(GuestFilesystemAccessConfiguration const& Value)
    {
        ValidateGuestFilesystemAccess(Value);
        auto Users = Value.AuthorizedUserSids;
        std::sort(Users.begin(), Users.end());
        Users.erase(std::unique(Users.begin(), Users.end()), Users.end());
        return {{"Enabled", Value.Enabled}, {"ReadOnly", Value.ReadOnly}, {"Alias", Value.Alias}, {"AuthorizedUserSids", Users}};
    }
}
