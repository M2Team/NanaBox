#include "pch.h"
#include "CheckpointCatalog.h"
#include "CheckpointTree.h"
#include "RuntimeControl.h"
#include "Utils.h"
#include <Mile.Helpers.h>
#include <ShlObj.h>
#include <aclapi.h>
#include <sddl.h>
#include <filesystem>
#include <limits>
#pragma comment(lib, "advapi32.lib")

namespace
{
    namespace Fs = std::filesystem;
    using Json = nlohmann::json;
    constexpr std::uint64_t MaximumCatalogBytes = 64 * 1024 * 1024;
    struct Security
    {
        PSECURITY_DESCRIPTOR Value = nullptr;
        Security()
        {
            winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"O:BAG:BAD:P(A;OICI;GA;;;SY)(A;OICI;GA;;;BA)", SDDL_REVISION_1, &Value, nullptr));
        }
        ~Security() { ::LocalFree(Value); }
        SECURITY_ATTRIBUTES Attributes() const { return {sizeof(SECURITY_ATTRIBUTES), Value, FALSE}; }
    };

    void NoReparse(Fs::path const& Path)
    {
        for (auto Current = Path; !Current.empty();)
        {
            auto Attributes = ::GetFileAttributesW(Current.c_str());
            if (Attributes != INVALID_FILE_ATTRIBUTES && (Attributes & FILE_ATTRIBUTE_REPARSE_POINT))
                throw winrt::hresult_access_denied(L"Checkpoint metadata cannot traverse reparse points.");
            auto Parent = Current.parent_path();
            if (Parent == Current) break;
            Current = std::move(Parent);
        }
    }

    void Protect(HANDLE Handle)
    {
        Security Descriptor;
        PSID Owner = nullptr; PACL Acl = nullptr; BOOL Present = FALSE, Defaulted = FALSE;
        winrt::check_bool(::GetSecurityDescriptorOwner(Descriptor.Value, &Owner, &Defaulted));
        winrt::check_bool(::GetSecurityDescriptorDacl(Descriptor.Value, &Present, &Acl, &Defaulted));
        winrt::check_hresult(HRESULT_FROM_WIN32(::SetSecurityInfo(Handle, SE_FILE_OBJECT,
            OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
            Owner, nullptr, Acl, nullptr)));
    }

    bool TrustedSid(PSID Sid);
    void ValidateTrustedAcl(PSID Owner, PACL Acl);

    winrt::handle OpenProtectedDirectory(Fs::path const& Path)
    {
        NoReparse(Path);
        Security Descriptor; auto Attributes = Descriptor.Attributes();
        bool Created = ::CreateDirectoryW(Path.c_str(), &Attributes) != FALSE;
        if (!Created && ::GetLastError() != ERROR_ALREADY_EXISTS) winrt::throw_last_error();
        winrt::file_handle Directory(::CreateFileW(Path.c_str(),
            FILE_READ_ATTRIBUTES | READ_CONTROL | WRITE_DAC | WRITE_OWNER,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (!Directory) winrt::throw_last_error();
        BY_HANDLE_FILE_INFORMATION Info{};
        winrt::check_bool(::GetFileInformationByHandle(Directory.get(), &Info));
        if (!(Info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (Info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            throw winrt::hresult_access_denied();
        // Do not repair an untrusted pre-existing directory by propagating a
        // privileged ACL into its children. Those could contain attacker links.
        if (Created) Protect(Directory.get());
        else
        {
            PSECURITY_DESCRIPTOR Existing = nullptr; PSID Owner = nullptr; PACL Acl = nullptr;
            winrt::check_hresult(HRESULT_FROM_WIN32(::GetSecurityInfo(Directory.get(), SE_FILE_OBJECT,
                OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &Owner, nullptr, &Acl, nullptr, &Existing)));
            auto Free = Mile::ScopeExitTaskHandler([&]() { ::LocalFree(Existing); });
            ValidateTrustedAcl(Owner, Acl);
        }
        // Hold directory handles without DELETE sharing for the store lifetime.
        return winrt::handle(Directory.detach());
    }

    bool TrustedSid(PSID Sid)
    {
        return Sid && (::IsWellKnownSid(Sid, WinLocalSystemSid) || ::IsWellKnownSid(Sid, WinBuiltinAdministratorsSid));
    }

    void ValidateTrustedAcl(PSID Owner, PACL Acl)
    {
        if (!TrustedSid(Owner) || !Acl || !::IsValidAcl(Acl))
            throw winrt::hresult_access_denied(L"Checkpoint metadata has an untrusted owner or ACL.");
        for (DWORD Index = 0; Index < Acl->AceCount; ++Index)
        {
            void* Raw = nullptr; winrt::check_bool(::GetAce(Acl, Index, &Raw));
            auto Ace = static_cast<ACCESS_ALLOWED_ACE*>(Raw);
            if (Ace->Header.AceType != ACCESS_ALLOWED_ACE_TYPE || !TrustedSid(&Ace->SidStart))
                throw winrt::hresult_access_denied(L"Checkpoint metadata permits an untrusted principal.");
        }
    }

    void ValidateMetadataFile(std::wstring const& Path)
    {
        NoReparse(Path);
        WIN32_FILE_ATTRIBUTE_DATA Info{};
        winrt::check_bool(::GetFileAttributesExW(Path.c_str(), GetFileExInfoStandard, &Info));
        if ((Info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (static_cast<std::uint64_t>(Info.nFileSizeHigh) << 32 | Info.nFileSizeLow) > MaximumCatalogBytes)
            throw winrt::hresult_invalid_argument(L"Invalid checkpoint catalog file.");
        PSECURITY_DESCRIPTOR Descriptor = nullptr; PSID Owner = nullptr; PACL Acl = nullptr;
        winrt::check_hresult(HRESULT_FROM_WIN32(::GetNamedSecurityInfoW(const_cast<LPWSTR>(Path.c_str()),
            SE_FILE_OBJECT, OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
            &Owner, nullptr, &Acl, nullptr, &Descriptor)));
        auto Free = Mile::ScopeExitTaskHandler([&]() { ::LocalFree(Descriptor); });
        ValidateTrustedAcl(Owner, Acl);
    }

    void WriteProtectedMetadata(std::wstring const& Path, std::string const& Content, bool Exists)
    {
        if (Content.size() > MaximumCatalogBytes - 3) throw winrt::hresult_invalid_argument(L"Checkpoint metadata is too large.");
        GUID Id{}; winrt::check_hresult(::CoCreateGuid(&Id));
        auto Temporary = Path + L"." + std::wstring(::FromGuid(Id)) + L".tmp";
        Security Descriptor; auto Attributes = Descriptor.Attributes();
        winrt::file_handle File(::CreateFileW(Temporary.c_str(), GENERIC_WRITE, 0, &Attributes,
            CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (!File) winrt::throw_last_error();
        auto Cleanup = Mile::ScopeExitTaskHandler([&]() { File.close(); ::DeleteFileW(Temporary.c_str()); });
        auto Write = [&](char const* Data, DWORD Size)
        {
            DWORD Written = 0;
            winrt::check_bool(::WriteFile(File.get(), Data, Size, &Written, nullptr));
            if (Written != Size) winrt::throw_hresult(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT));
        };
        Write("\xEF\xBB\xBF", 3);
        Write(Content.data(), static_cast<DWORD>(Content.size()));
        winrt::check_bool(::FlushFileBuffers(File.get()));
        File.close();
        if (Exists)
        {
            ValidateMetadataFile(Path);
            winrt::check_bool(::ReplaceFileW(Path.c_str(), Temporary.c_str(), nullptr, 0, nullptr, nullptr));
        }
        else winrt::check_bool(::MoveFileExW(Temporary.c_str(), Path.c_str(), MOVEFILE_WRITE_THROUGH));
    }

    struct CatalogLock
    {
        winrt::handle Handle;
        explicit CatalogLock(std::wstring const& Name)
        {
            Security Descriptor; auto Attributes = Descriptor.Attributes();
            Handle.attach(::CreateMutexW(&Attributes, FALSE, Name.c_str()));
            winrt::check_pointer(Handle.get());
            auto Wait = ::WaitForSingleObject(Handle.get(), 30000);
            if (Wait != WAIT_OBJECT_0 && Wait != WAIT_ABANDONED)
                winrt::throw_hresult(HRESULT_FROM_WIN32(Wait == WAIT_TIMEOUT ? ERROR_TIMEOUT : ::GetLastError()));
        }
        ~CatalogLock() { ::ReleaseMutex(Handle.get()); }
    };
}

NanaBox::CheckpointCatalogStore::CheckpointCatalogStore(std::wstring const& ConfigurationPath)
    : m_ConfigurationPath(::GetAbsolutePath(ConfigurationPath))
{
    if (m_ConfigurationPath.empty()) throw winrt::hresult_invalid_argument();
    PWSTR ProgramData = nullptr;
    winrt::check_hresult(::SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &ProgramData));
    auto Free = Mile::ScopeExitTaskHandler([&]() { ::CoTaskMemFree(ProgramData); });
    auto Base = Fs::path(ProgramData) / L"NanaBox";
    m_Directories.push_back(OpenProtectedDirectory(Base));
    Base /= L"Checkpoints";
    m_Directories.push_back(OpenProtectedDirectory(Base));
    auto Key = NanaBox::RuntimeControlPipe(m_ConfigurationPath);
    Key = Key.substr(Key.find_last_of(L'.') + 1);
    m_MutexName = L"Global\\NanaBox.Checkpoints." + Key;
    Base /= Key;
    m_Directories.push_back(OpenProtectedDirectory(Base));
    m_Directory = Base.wstring();
    m_File = (Base / L"catalog.json").wstring();
    m_OperationFile = (Base / L"operation.json").wstring();
}

void NanaBox::CheckpointCatalogStore::Validate(Json const& Value) const
{
    if (!Value.is_object() || Value.value("Version", 0) != 1 ||
        !Value.contains("OwnerConfiguration") || !Value.at("OwnerConfiguration").is_string() ||
        ::_wcsicmp(winrt::to_hstring(Value.at("OwnerConfiguration").get<std::string>()).c_str(), m_ConfigurationPath.c_str()) != 0)
        throw winrt::hresult_access_denied(L"The checkpoint catalog belongs to another configuration.");
    auto const& Revision = Value.at("Revision");
    if (!Revision.is_number_integer() || (!Revision.is_number_unsigned() && Revision.get<std::int64_t>() < 0))
        throw winrt::hresult_invalid_argument(L"Invalid checkpoint catalog revision.");
    auto Entries = NanaBox::ParseCheckpointTreeEntries(Value.at("Checkpoints"));
    (void)NanaBox::BuildCheckpointTree(Entries, Value.value("CurrentParentId", std::string()));
}

NanaBox::CheckpointCatalogSnapshot NanaBox::CheckpointCatalogStore::ReadLocked() const
{
    CheckpointCatalogSnapshot Result;
    auto Attributes = ::GetFileAttributesW(m_File.c_str());
    if (Attributes == INVALID_FILE_ATTRIBUTES)
    {
        auto Error = ::GetLastError();
        if (Error != ERROR_FILE_NOT_FOUND) winrt::throw_hresult(HRESULT_FROM_WIN32(Error));
        Result.Value = {{"Version", 1}, {"OwnerConfiguration", winrt::to_string(m_ConfigurationPath)},
            {"Revision", 0}, {"CurrentParentId", ""}, {"Checkpoints", Json::array()}};
        return Result;
    }
    ValidateMetadataFile(m_File);
    Result.Content = ::ReadAllTextFromUtf8TextFile(m_File);
    Result.Value = Json::parse(Result.Content);
    Validate(Result.Value);
    Result.Exists = true;
    return Result;
}

NanaBox::CheckpointCatalogSnapshot NanaBox::CheckpointCatalogStore::Read() const
{
    CatalogLock Lock(m_MutexName);
    return ReadLocked();
}

NanaBox::CheckpointCatalogSnapshot NanaBox::CheckpointCatalogStore::Commit(
    CheckpointCatalogSnapshot const& Expected, Json Next) const
{
    CatalogLock Lock(m_MutexName);
    if (ReadOperationLocked().Exists)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"Recover the unfinished checkpoint operation first.");
    auto Current = ReadLocked();
    if (Current.Exists != Expected.Exists || Current.Content != Expected.Content || Current.Value != Expected.Value)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH), L"The checkpoint catalog changed. Refresh it before continuing.");
    auto Revision = Current.Value.at("Revision").get<std::uint64_t>();
    if (Revision == (std::numeric_limits<std::uint64_t>::max)())
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW));
    Next["Revision"] = Revision + 1;
    Validate(Next);
    auto Content = Next.dump(2);
    if (Content.size() > MaximumCatalogBytes - 3) throw winrt::hresult_invalid_argument(L"The checkpoint catalog is too large.");
    WriteProtectedMetadata(m_File, Content, Current.Exists);
    return ReadLocked();
}

namespace
{
    void RequireSnapshot(NanaBox::CheckpointCatalogSnapshot const& Current,
        NanaBox::CheckpointCatalogSnapshot const& Expected)
    {
        if (Current.Exists != Expected.Exists || Current.Content != Expected.Content || Current.Value != Expected.Value)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH),
                L"Checkpoint metadata changed. Refresh before continuing.");
    }

    std::uint64_t NextRevision(Json const& Value)
    {
        auto Revision = Value.at("Revision").get<std::uint64_t>();
        if (Revision == (std::numeric_limits<std::uint64_t>::max)())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_ARITHMETIC_OVERFLOW));
        return Revision + 1;
    }
}

void NanaBox::CheckpointCatalogStore::ValidateOperation(Json const& Value) const
{
    if (!Value.is_object() || Value.value("Version", 0) != 1 ||
        !Value.contains("OwnerConfiguration") || !Value.at("OwnerConfiguration").is_string() ||
        ::_wcsicmp(winrt::to_hstring(Value.at("OwnerConfiguration").get<std::string>()).c_str(), m_ConfigurationPath.c_str()) != 0)
        throw winrt::hresult_access_denied(L"The checkpoint operation belongs to another configuration.");
    for (auto Key : {"Revision", "BaseRevision"})
    {
        auto const& Number = Value.at(Key);
        if (!Number.is_number_integer() || (!Number.is_number_unsigned() && Number.get<std::int64_t>() < 0))
            throw winrt::hresult_invalid_argument(L"Invalid checkpoint operation revision.");
    }
    auto Id = Value.at("Id").get<std::string>();
    // Catalog IDs use the project's unbraced GUID representation. WinRT's
    // GUID parser accepts that representation without COM ProgID resolution.
    auto Parsed = winrt::guid(Id);
    if (Parsed == winrt::guid{}) throw winrt::hresult_invalid_argument();
    auto Kind = Value.at("Kind").get<std::string>();
    if (Kind != "Create" && Kind != "Restore" && Kind != "Delete" && Kind != "Consolidate" && Kind != "RemoveGraph")
        throw winrt::hresult_invalid_argument(L"Invalid checkpoint operation kind.");
    auto Phase = Value.at("Phase").get<std::string>();
    if (Phase.empty() || Phase.size() > 128 || Phase.find('\0') != std::string::npos || !Value.at("Payload").is_object())
        throw winrt::hresult_invalid_argument(L"Invalid checkpoint operation journal.");
}

NanaBox::CheckpointCatalogSnapshot NanaBox::CheckpointCatalogStore::ReadOperationLocked() const
{
    CheckpointCatalogSnapshot Result;
    auto Attributes = ::GetFileAttributesW(m_OperationFile.c_str());
    if (Attributes == INVALID_FILE_ATTRIBUTES)
    {
        if (::GetLastError() != ERROR_FILE_NOT_FOUND) winrt::throw_last_error();
        return Result;
    }
    ValidateMetadataFile(m_OperationFile);
    Result.Content = ::ReadAllTextFromUtf8TextFile(m_OperationFile);
    Result.Value = Json::parse(Result.Content);
    ValidateOperation(Result.Value);
    Result.Exists = true;
    return Result;
}

NanaBox::CheckpointCatalogSnapshot NanaBox::CheckpointCatalogStore::ReadOperation() const
{
    CatalogLock Lock(m_MutexName);
    return ReadOperationLocked();
}

NanaBox::CheckpointCatalogSnapshot NanaBox::CheckpointCatalogStore::BeginOperation(
    CheckpointCatalogSnapshot const& Catalog, std::string const& Kind, Json Payload) const
{
    CatalogLock Lock(m_MutexName);
    RequireSnapshot(ReadLocked(), Catalog);
    if (ReadOperationLocked().Exists)
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUSY), L"Recover the unfinished checkpoint operation first.");
    GUID Id{}; winrt::check_hresult(::CoCreateGuid(&Id));
    Json Value = {{"Version", 1}, {"OwnerConfiguration", winrt::to_string(m_ConfigurationPath)},
        {"Id", winrt::to_string(::FromGuid(Id))}, {"Kind", Kind}, {"Phase", "Prepared"},
        {"BaseRevision", Catalog.Value.at("Revision")}, {"Revision", 0}, {"Payload", std::move(Payload)}};
    ValidateOperation(Value);
    WriteProtectedMetadata(m_OperationFile, Value.dump(2), false);
    return ReadOperationLocked();
}

NanaBox::CheckpointCatalogSnapshot NanaBox::CheckpointCatalogStore::AdvanceOperation(
    CheckpointCatalogSnapshot const& Expected, std::string const& Phase, Json Payload) const
{
    CatalogLock Lock(m_MutexName);
    auto Current = ReadOperationLocked();
    RequireSnapshot(Current, Expected);
    if (!Current.Exists) throw winrt::hresult_invalid_argument(L"No checkpoint operation is pending.");
    auto Next = Current.Value;
    Next["Revision"] = NextRevision(Current.Value);
    Next["Phase"] = Phase;
    Next["Payload"] = std::move(Payload);
    ValidateOperation(Next);
    WriteProtectedMetadata(m_OperationFile, Next.dump(2), true);
    return ReadOperationLocked();
}

NanaBox::CheckpointCatalogSnapshot NanaBox::CheckpointCatalogStore::PublishOperation(
    CheckpointCatalogSnapshot const& Catalog, CheckpointCatalogSnapshot const& Operation, Json Next) const
{
    CatalogLock Lock(m_MutexName);
    auto Current = ReadLocked();
    RequireSnapshot(Current, Catalog);
    auto Pending = ReadOperationLocked();
    RequireSnapshot(Pending, Operation);
    if (!Pending.Exists || Pending.Value.at("BaseRevision") != Current.Value.at("Revision"))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    Next["Revision"] = NextRevision(Current.Value);
    Next["LastOperationId"] = Pending.Value.at("Id");
    Validate(Next);
    WriteProtectedMetadata(m_File, Next.dump(2), Current.Exists);
    // A crash here leaves the journal. LastOperationId makes recovery able to
    // distinguish a published operation from an interrupted pre-commit one.
    return ReadLocked();
}

void NanaBox::CheckpointCatalogStore::CompleteOperation(CheckpointCatalogSnapshot const& Expected) const
{
    CatalogLock Lock(m_MutexName);
    auto Pending = ReadOperationLocked();
    RequireSnapshot(Pending, Expected);
    auto Catalog = ReadLocked();
    if (!Pending.Exists || !Catalog.Exists ||
        Catalog.Value.value("LastOperationId", std::string()) != Pending.Value.at("Id").get<std::string>() ||
        Catalog.Value.at("Revision").get<std::uint64_t>() != NextRevision(Json{{"Revision", Pending.Value.at("BaseRevision")}}))
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_INVALID_STATE), L"The checkpoint operation has not been published.");
    ValidateMetadataFile(m_OperationFile);
    winrt::check_bool(::DeleteFileW(m_OperationFile.c_str()));
}
