#include "GuestFilesystemUsers.h"
#include <iostream>
#include <stdexcept>

namespace
{
    int Failures = 0;
    void Check(bool Value, char const* Name)
    {
        if (Value) return;
        ++Failures;
        std::cerr << "FAIL: " << Name << "\n";
    }

    bool Rejects(std::wstring const& Name)
    {
        try { (void)NanaBox::ResolveGuestFilesystemUser(Name); }
        catch (...) { return true; }
        return false;
    }

    std::wstring AccountNameForSid(wchar_t const* TextSid)
    {
        PSID Sid = nullptr;
        if (!ConvertStringSidToSidW(TextSid, &Sid)) throw std::runtime_error("Cannot build well-known SID fixture");
        struct SidOwner { PSID Value; ~SidOwner() { LocalFree(Value); } } Owner{Sid};
        DWORD NameLength = 0, DomainLength = 0;
        SID_NAME_USE Kind{};
        LookupAccountSidW(nullptr, Sid, nullptr, &NameLength, nullptr, &DomainLength, &Kind);
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || !NameLength || NameLength > 65536 || DomainLength > 65536)
            throw std::runtime_error("Cannot resolve well-known SID fixture");
        std::vector<wchar_t> Name(NameLength), Domain(DomainLength ? DomainLength : 1);
        if (!LookupAccountSidW(nullptr, Sid, Name.data(), &NameLength, Domain.data(), &DomainLength, &Kind))
            throw std::runtime_error("Cannot read well-known SID fixture name");
        std::wstring Qualified(Domain.data());
        if (!Qualified.empty()) Qualified += L'\\';
        Qualified += Name.data();
        return Qualified;
    }
}

int wmain()
{
    try
    {
        auto Current = NanaBox::CurrentGuestFilesystemUser();
        Check(!Current.Name.empty(), "current user has a display name");
        Check(NanaBox::IsGuestFilesystemAccountSid(Current.Sid), "current user is an eligible account SID");
        auto NamedCurrent = NanaBox::ResolveGuestFilesystemUserSid(Current.Sid);
        Check(!NamedCurrent.Name.empty(), "current SID resolves to a display name");
        Check(NamedCurrent.Sid == Current.Sid, "SID resolution preserves the current identity");
        auto Resolved = NanaBox::ResolveGuestFilesystemUser(NamedCurrent.Name);
        Check(Resolved.Sid == Current.Sid, "SID-to-name-to-SID round-trip preserves identity");

        auto Users = NanaBox::LocalGuestFilesystemUsers();
        for (size_t Index = 0; Index < Users.size(); ++Index)
        {
            Check(!Users[Index].Name.empty(), "enumerated account has a display name");
            Check(NanaBox::IsGuestFilesystemAccountSid(Users[Index].Sid), "enumerated account has eligible SID");
            if (Index) Check(_wcsicmp(Users[Index - 1].Name.c_str(), Users[Index].Name.c_str()) <= 0, "enumeration is sorted");
            for (size_t Previous = 0; Previous < Index; ++Previous)
                Check(Users[Previous].Sid != Users[Index].Sid, "enumeration contains no duplicate SID");
        }
        if (Users.empty()) std::cout << "SKIP: no enabled local SAM users are available.\n";
        bool CurrentFound = false;
        for (auto const& User : Users) if (User.Sid == Current.Sid) CurrentFound = true;
        wchar_t Computer[MAX_COMPUTERNAME_LENGTH + 1]{};
        DWORD ComputerLength = static_cast<DWORD>(std::size(Computer));
        if (!GetComputerNameW(Computer, &ComputerLength)) throw std::runtime_error("Cannot identify local machine for account test");
        std::wstring LocalPrefix(Computer, ComputerLength);
        LocalPrefix += L'\\';
        if (_wcsnicmp(Current.Name.c_str(), LocalPrefix.c_str(), LocalPrefix.size()) == 0)
            Check(CurrentFound, "current local user appears in the picker");

        for (auto Sid : {"S-1-1-0", "S-1-5-11", "S-1-5-32-545", "S-1-5-32-546", "S-1-5-32-544", "S-1-5-18", "S-1-5-19", "S-1-5-20"})
            try { (void)NanaBox::ResolveGuestFilesystemUserSid(Sid); Check(false, "broad or service SID rejected"); }
            catch (...) { Check(true, "broad or service SID rejected"); }
        try { (void)NanaBox::ResolveGuestFilesystemUserSid("S-1-5-21-1111111111-2222222222-3333333333-1234567890"); Check(false, "unresolved account SID rejected"); }
        catch (...) { Check(true, "unresolved account SID rejected"); }

        Check(Rejects(L""), "empty account name rejected");
        Check(Rejects(std::wstring(1025, L'x')), "oversized account name rejected");
        Check(Rejects(std::wstring(L"bad\0name", 8)), "embedded NUL account name rejected");
        Check(Rejects(L"NanaBox.TestAccount.That.Does.Not.Exist.6D6A55A3"), "unresolved account rejected");

        for (auto Sid : {L"S-1-1-0", L"S-1-5-11", L"S-1-5-32-545", L"S-1-5-32-546", L"S-1-5-32-544",
                         L"S-1-5-18", L"S-1-5-19", L"S-1-5-20"})
            Check(Rejects(AccountNameForSid(Sid)), "localized well-known group or service rejected");
    }
    catch (std::exception const& Error)
    {
        // Do not include account names, SIDs, or API error strings in output.
        std::cerr << "Unexpected account picker test failure: " << typeid(Error).name() << "\n";
        return 2;
    }
    if (Failures) return 1;
    std::cout << "GuestFilesystemUsers tests passed.\n";
    return 0;
}
