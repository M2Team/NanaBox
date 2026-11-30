// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointArtifactFile.h"
#include "HcsNamespaceApi.h"
#include "HostComputeCpuGroups.h"
#include "RuntimeStorageTrust.h"
#include <ShlObj.h>
#include <sddl.h>

namespace NanaBox
{
class HcsNamespaceProfiles
{
    using Json = nlohmann::json;
    struct Security
    {
        PSECURITY_DESCRIPTOR Value = nullptr;
        Security()
        {
            winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"O:BAG:SYD:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)", SDDL_REVISION_1, &Value, nullptr));
        }
        ~Security()
        {
            ::LocalFree(Value);
        }
        SECURITY_ATTRIBUTES Attributes()
        {
            return {sizeof(SECURITY_ATTRIBUTES), Value, FALSE};
        }
    };
    class Guard
    {
        winrt::handle Mutex;
        bool Held = false;
        static bool Trusted(PSID value)
        {
            return value &&
                   (::IsWellKnownSid(value, WinLocalSystemSid) || ::IsWellKnownSid(value, WinBuiltinAdministratorsSid));
        }

      public:
        Guard()
        {
            HostCpuGroups::RequireAdministrator();
            PSECURITY_DESCRIPTOR descriptor = nullptr;
            winrt::check_bool(::ConvertStringSecurityDescriptorToSecurityDescriptorW(
                L"O:BAG:SYD:P(A;;GA;;;SY)(A;;GA;;;BA)", SDDL_REVISION_1, &descriptor, nullptr));
            struct Free
            {
                PSECURITY_DESCRIPTOR Value;
                ~Free()
                {
                    ::LocalFree(Value);
                }
            } free{descriptor};
            SECURITY_ATTRIBUTES attributes{sizeof(attributes), descriptor, FALSE};
            Mutex.attach(::CreateMutexW(&attributes, FALSE, L"Global\\NanaBox.HcsNamespace.Profiles.v1"));
            winrt::check_bool(bool(Mutex));
            PSID owner = nullptr;
            PACL acl = nullptr;
            PSECURITY_DESCRIPTOR actual = nullptr;
            winrt::check_win32(::GetSecurityInfo(Mutex.get(), SE_KERNEL_OBJECT,
                                                 OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner,
                                                 nullptr, &acl, nullptr, &actual));
            Free actualOwner{actual};
            if (!Trusted(owner) || !acl || !::IsValidAcl(acl) || acl->AceCount != 2)
                throw winrt::hresult_access_denied();
            bool system = false, administrators = false;
            for (DWORD index = 0; index < acl->AceCount; ++index)
            {
                void *raw = nullptr;
                winrt::check_bool(::GetAce(acl, index, &raw));
                auto header = static_cast<ACE_HEADER *>(raw);
                auto allowed = static_cast<ACCESS_ALLOWED_ACE *>(raw);
                if (header->AceType != ACCESS_ALLOWED_ACE_TYPE || header->AceFlags || !Trusted(&allowed->SidStart) ||
                    (allowed->Mask != GENERIC_ALL && allowed->Mask != MUTEX_ALL_ACCESS))
                    throw winrt::hresult_access_denied();
                system = system || ::IsWellKnownSid(&allowed->SidStart, WinLocalSystemSid);
                administrators = administrators || ::IsWellKnownSid(&allowed->SidStart, WinBuiltinAdministratorsSid);
            }
            if (!system || !administrators)
                throw winrt::hresult_access_denied();
            auto wait = ::WaitForSingleObject(Mutex.get(), 5000);
            if (wait == WAIT_TIMEOUT)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
            if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED)
                winrt::throw_last_error();
            Held = true;
        }
        ~Guard()
        {
            if (Held)
                ::ReleaseMutex(Mutex.get());
        }
        Guard(Guard const &) = delete;
        Guard &operator=(Guard const &) = delete;
    };
    std::filesystem::path Root, File;
    static void Name(std::string const &name)
    {
        if (name.empty() || name.size() > 128)
            throw winrt::hresult_invalid_argument(L"Choose a namespace label of at most 128 UTF-8 bytes.");
        for (unsigned char ch : name)
            if (ch < 32 || ch == 127)
                throw winrt::hresult_invalid_argument();
        (void)winrt::to_hstring(name);
    }
    static std::uint64_t Revision(Json const &value)
    {
        if (!value.is_number_integer() || (!value.is_number_unsigned() && value.get<std::int64_t>() < 0))
            throw winrt::hresult_invalid_argument();
        return value.get<std::uint64_t>();
    }
    static void Validate(Json const &value)
    {
        if (!value.is_object() || value.size() != 3 || value.at("Version") != 1 || !value.at("Profiles").is_array() ||
            value.at("Profiles").size() > 256)
            throw winrt::hresult_invalid_argument(L"Unsupported namespace profile registry.");
        (void)Revision(value.at("Revision"));
        std::set<std::string> ids;
        for (auto const &profile : value.at("Profiles"))
        {
            if (!profile.is_object() || profile.size() != 2)
                throw winrt::hresult_invalid_argument();
            auto id = profile.at("Id").get<std::string>();
            if (CanonicalNativeCheckpointId(id) != id || !ids.emplace(id).second)
                throw winrt::hresult_invalid_argument();
            Name(profile.at("Name").get<std::string>());
        }
    }
    Json Read()
    {
        auto attributes = ::GetFileAttributesW(File.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES)
        {
            auto error = ::GetLastError();
            if (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND)
                return {{"Version", 1}, {"Revision", 0}, {"Profiles", Json::array()}};
            winrt::throw_hresult(HRESULT_FROM_WIN32(error));
        }
        auto parents = CheckpointArtifacts::PinAncestors(File);
        auto directory = RuntimeStorage::RequireProtectedStorage(Root);
        auto value = Json::parse(RuntimeStorage::ReadProtectedText(File, 128 * 1024));
        Validate(value);
        return value;
    }
    void Publish(Json const &value)
    {
        Validate(value);
        auto ancestors = CheckpointArtifacts::PinAncestors(Root);
        Security security;
        auto attributes = security.Attributes();
        if (!::CreateDirectoryW(Root.c_str(), &attributes) && ::GetLastError() != ERROR_ALREADY_EXISTS)
            winrt::throw_last_error();
        auto directory = RuntimeStorage::RequireProtectedStorage(Root);
        auto temporary =
            Root / (L"profiles.tmp." + std::wstring(winrt::to_hstring(HcsNamespaceIdentity::NewKernelId())));
        auto text = value.dump(2) + "\n";
        {
            winrt::handle output(::CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, &attributes, CREATE_NEW,
                                               FILE_ATTRIBUTE_NORMAL, nullptr));
            if (output.get() == INVALID_HANDLE_VALUE)
                winrt::throw_last_error();
            DWORD offset = 0;
            while (offset < text.size())
            {
                DWORD written = 0;
                winrt::check_bool(::WriteFile(output.get(), text.data() + offset,
                                              static_cast<DWORD>(text.size() - offset), &written, nullptr));
                if (!written)
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_WRITE_FAULT));
                offset += written;
            }
            winrt::check_bool(::FlushFileBuffers(output.get()));
        }
        winrt::check_bool(
            ::MoveFileExW(temporary.c_str(), File.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH));
        if (Read() != value)
            throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
    }

  public:
    HcsNamespaceProfiles()
    {
        PWSTR raw = nullptr;
        winrt::check_hresult(::SHGetKnownFolderPath(FOLDERID_ProgramData, KF_FLAG_DEFAULT, nullptr, &raw));
        struct Free
        {
            PWSTR Value;
            ~Free()
            {
                ::CoTaskMemFree(Value);
            }
        } free{raw};
        Root = std::filesystem::path(raw) / L"NanaBox.HcsNamespaces";
        File = Root / L"profiles.json";
    }
    Json Execute(Json const &request)
    {
        if (!request.is_object() || request.dump().size() > 65536)
            throw winrt::hresult_invalid_argument();
        auto action = request.at("Action").get<std::string>();
        Guard guard;
        bool list = action == "HcsNamespaceProfiles", create = action == "HcsNamespaceCreateProfile",
             rename = action == "HcsNamespaceRenameProfile", forget = action == "HcsNamespaceForgetProfile";
        if (!list && !create && !rename && !forget)
            throw winrt::hresult_invalid_argument();
        for (auto const &[key, item] : request.items())
            if (key != "Action" && !(key == "ExpectedRevision" && !list) && !(key == "Id" && (rename || forget)) &&
                !(key == "Name" && (create || rename)))
                throw winrt::hresult_invalid_argument();
        auto value = Read();
        if (!list)
        {
            auto expected = Revision(request.at("ExpectedRevision"));
            if (expected != Revision(value.at("Revision")) || expected == UINT64_MAX)
                throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
            if (create)
            {
                auto name = request.at("Name").get<std::string>();
                Name(name);
                if (value.at("Profiles").size() >= 256)
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TOO_MANY_NAMES));
                value["Profiles"].push_back({{"Id", HcsNamespaceIdentity::NewKernelId()}, {"Name", name}});
            }
            else
            {
                auto id = CanonicalNativeCheckpointId(request.at("Id").get<std::string>());
                auto &profiles = value.at("Profiles");
                auto found = std::find_if(profiles.begin(), profiles.end(),
                                          [&](Json const &item) { return item.at("Id") == id; });
                if (found == profiles.end())
                    throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));
                if (rename)
                {
                    auto name = request.at("Name").get<std::string>();
                    Name(name);
                    (*found)["Name"] = name;
                }
                else
                    profiles.erase(found);
            }
            value["Revision"] = expected + 1;
            Publish(value);
        }
        value["Success"] = true;
        value["ReadOnly"] = list;
        try
        {
            value["HcsCapabilities"] = HcsNamespaceApi::Instance().Capabilities();
        }
        catch (winrt::hresult_error const &error)
        {
            value["HcsCapabilities"] = {{"ScopedWorkflowExportsPresent", false},
                                        {"HostOperationVerified", false},
                                        {"HResult", static_cast<std::uint32_t>(error.code())}};
        }
        value["HcsNamespaceObjectCreated"] = false;
        value["VirtualMachinesModified"] = false;
        return value;
    }
};
} // namespace NanaBox
