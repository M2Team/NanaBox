#define NOMINMAX
#include "RuntimeStorageTrust.h"
#include <aclapi.h>
#include <objbase.h>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace
{
    int Checks = 0;
    int Failures = 0;
    void Check(bool Condition, char const* Name)
    {
        ++Checks;
        if (Condition) return;
        ++Failures;
        std::cerr << "FAIL: " << Name << "\n";
    }

    struct Handle
    {
        HANDLE Value = nullptr;
        ~Handle() { if (Value && Value != INVALID_HANDLE_VALUE) ::CloseHandle(Value); }
    };
    struct LocalMemory
    {
        void* Value = nullptr;
        ~LocalMemory() { if (Value) ::LocalFree(Value); }
    };

    std::wstring NewFixturePath()
    {
        wchar_t Temporary[MAX_PATH + 1]{};
        auto Length = ::GetTempPathW(ARRAYSIZE(Temporary), Temporary);
        if (!Length || Length >= ARRAYSIZE(Temporary)) throw std::runtime_error("Cannot locate test temporary directory");
        GUID Id{}; wchar_t Text[39]{};
        if (FAILED(::CoCreateGuid(&Id)) || !::StringFromGUID2(Id, Text, ARRAYSIZE(Text)))
            throw std::runtime_error("Cannot allocate unique storage fixture name");
        std::wstring Root(Temporary, Length);
        Root += L"NanaBox.RuntimeStorageTrustTest.";
        Root += Text;
        if (!::CreateDirectoryW(Root.c_str(), nullptr)) throw std::runtime_error("Cannot create private user fixture directory");
        return Root + L"\\untrusted.txt";
    }

    void EnsureUntrustedAndNonReparse(std::wstring const& Path)
    {
        NanaBox::RuntimeStorage::CheckNoReparse(Path);
        PSID Owner = nullptr; LocalMemory Security;
        auto Result = ::GetNamedSecurityInfoW(const_cast<wchar_t*>(Path.c_str()), SE_FILE_OBJECT,
            OWNER_SECURITY_INFORMATION, &Owner, nullptr, nullptr, nullptr,
            reinterpret_cast<PSECURITY_DESCRIPTOR*>(&Security.Value));
        if (Result != ERROR_SUCCESS || !Owner || !::IsValidSid(Owner))
            throw std::runtime_error("Cannot inspect user fixture owner");
        if (::IsWellKnownSid(Owner, WinLocalSystemSid) || ::IsWellKnownSid(Owner, WinBuiltinAdministratorsSid))
            throw std::runtime_error("Temporary fixture unexpectedly has a trusted owner");
    }

    template<class Action>
    bool IsAccessDenied(Action&& Operation)
    {
        try { Operation(); }
        catch (winrt::hresult_error const& Error) { return static_cast<HRESULT>(Error.code()) == E_ACCESSDENIED; }
        catch (...) { return false; }
        return false;
    }

    void TestUntrustedUserFixture()
    {
        auto Path = NewFixturePath();
        auto Root = std::filesystem::path(Path).parent_path();
        struct Cleanup { std::filesystem::path Root; ~Cleanup() { std::error_code Error; std::filesystem::remove_all(Root, Error); } } Remove{Root};
        Handle File{::CreateFileW(Path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr)};
        if (File.Value == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot create synthetic untrusted file");
        constexpr char Content[] = "synthetic-runtime-storage-test";
        DWORD Written = 0;
        if (!::WriteFile(File.Value, Content, static_cast<DWORD>(sizeof(Content) - 1), &Written, nullptr) ||
            Written != sizeof(Content) - 1) throw std::runtime_error("Cannot write synthetic untrusted file");
        auto RawFile = File.Value;
        if (!::CloseHandle(RawFile)) throw std::runtime_error("Cannot close synthetic untrusted file");
        File.Value = nullptr;
        EnsureUntrustedAndNonReparse(Path);
        Check(IsAccessDenied([&] { (void)NanaBox::RuntimeStorage::RequireProtectedStorage(Path); }),
            "untrusted user-owned file is rejected by protected storage validation");
        Check(IsAccessDenied([&] { (void)NanaBox::RuntimeStorage::ReadProtectedText(Path); }),
            "untrusted user-owned file is rejected by protected text reader");
    }
}

int wmain()
{
    try
    {
        TestUntrustedUserFixture();
        if (Failures)
        {
            std::cerr << Failures << " of " << Checks << " checks failed.\n";
            return 1;
        }
        std::cout << Checks << " RuntimeStorageTrust negative checks passed. Privileged positive/read-limit/BOM/growth/reparse/hardlink cases are pending an approved elevated fixture.\n";
        return 0;
    }
    catch (std::exception const& Error)
    {
        std::cerr << "Harness error: " << Error.what() << "\n";
        return 2;
    }
}
