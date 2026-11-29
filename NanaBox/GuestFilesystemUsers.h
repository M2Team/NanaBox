#pragma once
#include "GuestFilesystemAccessSettings.h"
#include <lm.h>
#include <sddl.h>
#include <stdexcept>
#include <iterator>
#pragma comment(lib, "netapi32.lib")
#pragma comment(lib, "advapi32.lib")

namespace NanaBox
{
    struct GuestFilesystemUserChoice
    {
        std::wstring Name;
        std::string Sid;
    };

    inline GuestFilesystemUserChoice ResolveGuestFilesystemUser(std::wstring const& Name)
    {
        if (Name.empty() || Name.size() > 1024 || Name.find(L'\0') != std::wstring::npos)
            throw std::invalid_argument("Choose an existing Windows user");
        DWORD SidBytes = 0, DomainLength = 0; SID_NAME_USE Kind{};
        ::LookupAccountNameW(nullptr, Name.c_str(), nullptr, &SidBytes, nullptr, &DomainLength, &Kind);
        if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || !SidBytes || SidBytes > SECURITY_MAX_SID_SIZE || DomainLength > 65536)
            throw std::runtime_error("The Windows user cannot be resolved");
        std::vector<BYTE> Sid(SidBytes);
        std::vector<wchar_t> Domain(DomainLength ? DomainLength : 1);
        if (!::LookupAccountNameW(nullptr, Name.c_str(), Sid.data(), &SidBytes, Domain.data(), &DomainLength, &Kind) ||
            Kind != SidTypeUser || !::IsValidSid(Sid.data()))
            throw std::runtime_error("Select an individual Windows user rather than a group or service");
        struct Text { LPWSTR Value = nullptr; ~Text() { ::LocalFree(Value); } } String;
        if (!::ConvertSidToStringSidW(Sid.data(), &String.Value)) throw std::runtime_error("Cannot encode the Windows user identity");
        std::wstring WideSid(String.Value);
        std::string CanonicalSid;
        for (auto Ch : WideSid) CanonicalSid += static_cast<char>(Ch);
        if (!IsGuestFilesystemAccountSid(CanonicalSid)) throw std::runtime_error("This Windows account type cannot receive guest file access");
        return {Name, CanonicalSid};
    }

    inline GuestFilesystemUserChoice ResolveGuestFilesystemUserSid(std::string const& Identity)
    {
        if (!IsGuestFilesystemAccountSid(Identity)) throw std::invalid_argument("Invalid Windows account identity");
        struct LocalSid { PSID Value = nullptr; ~LocalSid() { ::LocalFree(Value); } } Sid;
        std::wstring Text(Identity.begin(), Identity.end());
        if (!::ConvertStringSidToSidW(Text.c_str(), &Sid.Value)) throw std::invalid_argument("Invalid Windows account identity");
        DWORD NameLength = 0, DomainLength = 0; SID_NAME_USE Kind{};
        ::LookupAccountSidW(nullptr, Sid.Value, nullptr, &NameLength, nullptr, &DomainLength, &Kind);
        if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || !NameLength || NameLength > 65536 || DomainLength > 65536)
            throw std::runtime_error("The Windows account cannot be resolved");
        std::vector<wchar_t> Name(NameLength), Domain(DomainLength ? DomainLength : 1);
        if (!::LookupAccountSidW(nullptr, Sid.Value, Name.data(), &NameLength, Domain.data(), &DomainLength, &Kind) || Kind != SidTypeUser)
            throw std::runtime_error("Select an individual Windows user");
        std::wstring Qualified = Domain.data();
        if (!Qualified.empty()) Qualified += L'\\';
        Qualified += Name.data();
        return {Qualified, Identity};
    }

    inline GuestFilesystemUserChoice CurrentGuestFilesystemUser()
    {
        struct Token { HANDLE Value = nullptr; ~Token() { if (Value) ::CloseHandle(Value); } } Token;
        if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &Token.Value)) throw std::runtime_error("Cannot identify the current Windows user");
        DWORD Bytes = 0;
        ::GetTokenInformation(Token.Value, TokenUser, nullptr, 0, &Bytes);
        if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || Bytes < sizeof(TOKEN_USER) || Bytes > 65536)
            throw std::runtime_error("Cannot identify the current Windows user");
        std::vector<BYTE> Data(Bytes);
        if (!::GetTokenInformation(Token.Value, TokenUser, Data.data(), Bytes, &Bytes)) throw std::runtime_error("Cannot identify the current Windows user");
        auto Sid = reinterpret_cast<TOKEN_USER*>(Data.data())->User.Sid;
        DWORD NameLength = 0, DomainLength = 0; SID_NAME_USE Kind{};
        ::LookupAccountSidW(nullptr, Sid, nullptr, &NameLength, nullptr, &DomainLength, &Kind);
        if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || !NameLength || NameLength > 65536 || DomainLength > 65536)
            throw std::runtime_error("Cannot resolve the current Windows user");
        std::vector<wchar_t> Name(NameLength), Domain(DomainLength ? DomainLength : 1);
        if (!::LookupAccountSidW(nullptr, Sid, Name.data(), &NameLength, Domain.data(), &DomainLength, &Kind) || Kind != SidTypeUser)
            throw std::runtime_error("A Windows user session is required");
        std::wstring Qualified = Domain.data();
        if (!Qualified.empty()) Qualified += L'\\';
        Qualified += Name.data();
        auto Result = ResolveGuestFilesystemUser(Qualified);
        struct Text { PSID Value = nullptr; ~Text() { ::LocalFree(Value); } } Resolved;
        std::wstring WideSid(Result.Sid.begin(), Result.Sid.end());
        if (!::ConvertStringSidToSidW(WideSid.c_str(), &Resolved.Value) || !::EqualSid(Sid, Resolved.Value))
            throw std::runtime_error("The Windows account identity changed during selection");
        return Result;
    }

    inline std::vector<GuestFilesystemUserChoice> LocalGuestFilesystemUsers()
    {
        wchar_t Computer[MAX_COMPUTERNAME_LENGTH + 1]{}; DWORD Length = static_cast<DWORD>(std::size(Computer));
        if (!::GetComputerNameW(Computer, &Length)) throw std::runtime_error("Cannot identify local Windows accounts");
        std::vector<GuestFilesystemUserChoice> Result;
        DWORD Resume = 0;
        for (unsigned Page = 0; Page < 64; ++Page)
        {
            struct Buffer { LPBYTE Value = nullptr; ~Buffer() { if (Value) ::NetApiBufferFree(Value); } } Buffer;
            DWORD Read = 0, Total = 0, Before = Resume;
            auto Error = ::NetUserEnum(nullptr, 1, FILTER_NORMAL_ACCOUNT, &Buffer.Value, 64 * 1024, &Read, &Total, &Resume);
            if (Error != NERR_Success && Error != ERROR_MORE_DATA) throw std::runtime_error("Cannot list local Windows accounts");
            if (Read > 4096 || Result.size() + Read > 4096 || (Read && !Buffer.Value)) throw std::runtime_error("The local Windows account list exceeds its limit");
            auto Users = reinterpret_cast<USER_INFO_1 const*>(Buffer.Value);
            for (DWORD Index = 0; Index < Read; ++Index)
            {
                if (Users[Index].usri1_flags & UF_ACCOUNTDISABLE) continue;
                Result.push_back(ResolveGuestFilesystemUser(std::wstring(Computer) + L"\\" + Users[Index].usri1_name));
            }
            if (Error == NERR_Success)
            {
                std::sort(Result.begin(), Result.end(), [](auto const& A, auto const& B) { return ::_wcsicmp(A.Name.c_str(), B.Name.c_str()) < 0; });
                return Result;
            }
            if (Resume == Before) throw std::runtime_error("The Windows account list did not advance");
        }
        throw std::runtime_error("The Windows account list exceeds its page limit");
    }
}
