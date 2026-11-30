// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "HcsLayerCatalog.h"
#include "CheckpointArtifactFile.h"
#include "HostComputeCpuGroups.h"
#include <ShlObj.h>

namespace NanaBox::HcsLayers
{
// One local administrative store. It never enrolls arbitrary existing layer
// directories. Layer paths are derived exclusively from catalog-owned IDs.
class Store
{
    using Json = nlohmann::json;
    std::filesystem::path Root;
    std::vector<winrt::handle> Ancestors;
    winrt::handle RootPin, Lock;
    static void CreateDirectory(std::filesystem::path const& path)
    {
        CheckpointArtifacts::CreationSecurity security;
        if (!::CreateDirectoryW(path.c_str(), &security.Attributes) && ::GetLastError() != ERROR_ALREADY_EXISTS)
            winrt::throw_last_error();
        auto pin = RuntimeStorage::RequireProtectedStorage(path);
        FILE_STANDARD_INFO info{};
        winrt::check_bool(::GetFileInformationByHandleEx(pin.get(), FileStandardInfo, &info, sizeof(info)));
        if (!info.Directory) throw winrt::hresult_access_denied();
    }
    static std::string DirectoryIdentity(HANDLE handle)
    {
        FILE_ID_INFO identity{}; FILE_STANDARD_INFO info{}; FILE_ATTRIBUTE_TAG_INFO attributes{};
        winrt::check_bool(::GetFileInformationByHandleEx(handle, FileIdInfo, &identity, sizeof(identity)));
        winrt::check_bool(::GetFileInformationByHandleEx(handle, FileStandardInfo, &info, sizeof(info)));
        winrt::check_bool(::GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &attributes, sizeof(attributes)));
        if (!info.Directory || info.DeletePending || (attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            throw winrt::hresult_access_denied();
        constexpr char hex[] = "0123456789abcdef";
        auto result = std::to_string(identity.VolumeSerialNumber) + ":";
        for (auto byte : identity.FileId.Identifier) { result += hex[byte >> 4]; result += hex[byte & 15]; }
        return result;
    }
public:
    Store()
    {
        HostCpuGroups::RequireAdministrator();
        PWSTR raw = nullptr;
        winrt::check_hresult(::SHGetKnownFolderPath(FOLDERID_ProgramData, KF_FLAG_DEFAULT, nullptr, &raw));
        struct Free { PWSTR Value; ~Free() { ::CoTaskMemFree(Value); } } free{raw};
        Root = std::filesystem::path(raw) / L"NanaBox.HcsLayers";
        (void)CheckpointArtifacts::Canonical(winrt::to_string(Root.wstring()));
        Ancestors = CheckpointArtifacts::PinAncestors(Root);
        CreateDirectory(Root);
        RootPin = RuntimeStorage::RequireProtectedStorage(Root);
        CheckpointArtifacts::CreationSecurity security;
        auto lockPath = Root / L"catalog.lock";
        Lock.attach(::CreateFileW(lockPath.c_str(), GENERIC_READ | GENERIC_WRITE | READ_CONTROL,
            0, &security.Attributes, OPEN_ALWAYS, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
        if (Lock.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
        CheckpointArtifacts::PrivateAcl(Lock.get());
        (void)CheckpointArtifacts::Inspect(Lock.get());
    }
    Catalog Read()
    {
        auto path = Root / L"catalog.json";
        auto attributes = ::GetFileAttributesW(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES)
        {
            auto error = ::GetLastError();
            if (error == ERROR_FILE_NOT_FOUND) return Catalog();
            winrt::throw_hresult(HRESULT_FROM_WIN32(error));
        }
        return Catalog(Json::parse(RuntimeStorage::ReadProtectedText(path, 4 * 1024 * 1024)));
    }
    void WriteMetadata(std::filesystem::path const& destination, Json const& value)
    {
        if (destination.parent_path() != Root || destination.filename().empty())
            throw winrt::hresult_invalid_argument();
        auto temporary = Root / (L"catalog.tmp." + std::wstring(winrt::to_hstring(HcsNamespaceIdentity::NewKernelId())));
        auto text = value.dump(2) + "\n";
        if (text.size() > 4 * 1024 * 1024) throw winrt::hresult_invalid_argument();
        CheckpointArtifacts::CreationSecurity security;
        {
            winrt::handle file(::CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, &security.Attributes,
                CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr));
            if (file.get() == INVALID_HANDLE_VALUE) winrt::throw_last_error();
            DWORD offset = 0;
            while (offset < text.size())
            {
                DWORD written = 0;
                winrt::check_bool(::WriteFile(file.get(), text.data() + offset,
                    static_cast<DWORD>(text.size() - offset), &written, nullptr));
                if (!written) throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT));
                offset += written;
            }
            winrt::check_bool(::FlushFileBuffers(file.get()));
        }
        winrt::check_bool(::MoveFileExW(temporary.c_str(), destination.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH));
    }
    void Publish(Catalog const& catalog)
    {
        Catalog::Validate(catalog.Snapshot());
        WriteMetadata(Root / L"catalog.json", catalog.Snapshot());
        if (Read().Snapshot() != catalog.Snapshot())
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }
    std::filesystem::path LayerPath(std::string const& id) const
    {
        if (CanonicalNativeCheckpointId(id) != id) throw winrt::hresult_invalid_argument();
        return Root / std::wstring(winrt::to_hstring(id));
    }
    void ValidateExternalFolder(std::filesystem::path const& folder) const
    {
        auto a = Root.wstring(), b = folder.wstring();
        while (b.size() > 3 && b.back() == L'\\') b.pop_back();
        if (!::_wcsicmp(a.c_str(), b.c_str()) || CheckpointArtifacts::Below(a, b) ||
            CheckpointArtifacts::Below(b, a))
            throw winrt::hresult_invalid_argument(L"Source and export folders cannot overlap the managed layer store.");
    }
    // Persist this witness before any HCS operation. A later operation must
    // verify the same directory, not merely a matching administrative pathname.
    Json CreateOwnedDirectory(std::string const& id)
    {
        auto path = LayerPath(id);
        CheckpointArtifacts::CreationSecurity security;
        winrt::check_bool(::CreateDirectoryW(path.c_str(), &security.Attributes));
        auto pin = RuntimeStorage::RequireProtectedStorage(path);
        Json witness{{"Version", 1}, {"LayerId", id}, {"DirectoryIdentity", DirectoryIdentity(pin.get())}};
        WriteMetadata(Root / (std::wstring(winrt::to_hstring(id)) + L".identity.json"), witness);
        return witness;
    }
    Json ReadWitness(std::string const& id)
    {
        (void)LayerPath(id);
        auto path = Root / (std::wstring(winrt::to_hstring(id)) + L".identity.json");
        auto witness = Json::parse(RuntimeStorage::ReadProtectedText(path, 4096));
        if (witness.at("LayerId") != id) throw winrt::hresult_access_denied();
        return witness;
    }
    winrt::handle PinOwnedDirectory(Json const& witness)
    {
        if (witness.size() != 3 || witness.at("Version") != 1) throw winrt::hresult_invalid_argument();
        auto path = LayerPath(witness.at("LayerId").get<std::string>());
        auto pin = RuntimeStorage::RequireProtectedStorage(path);
        if (DirectoryIdentity(pin.get()) != witness.at("DirectoryIdentity").get<std::string>()) throw winrt::hresult_access_denied();
        return pin;
    }
};
} // namespace NanaBox::HcsLayers
