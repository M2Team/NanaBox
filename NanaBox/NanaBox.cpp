/*
 * PROJECT:    NanaBox
 * FILE:       NanaBox.cpp
 * PURPOSE:    Implementation for NanaBox
 *
 * LICENSE:    The MIT License
 *
 * MAINTAINER: MouriNaruto (Kenji.Mouri@outlook.com)
 */

#include <Windows.h>

#include <ShlObj.h>

#include "pch.h"
#include <winrt/Windows.UI.Xaml.Automation.h>

#include "App.h"
#include "MainWindow.h"
#include "MirroredNetworking.h"
#include "NetworkReconciliation.h"
#include "NanaBox.Configuration.Parser.h"
#include "ScsiTopology.h"
#include "ScsiReconciliation.h"
#include "RuntimeControl.h"
#include "RuntimeService.h"
#include "HeadlessGuestQuery.h"
#include "GuestFilesystemHost.h"
#include "GuestFilesystemDesktopLaunch.h"
#include "GuestFilesystemInventoryRpc.h"
#include "GuestFilesystemHostRegistration.h"
#include "GuestFilesystemMaintenanceRpc.h"
#include "PowerTransition.h"
#include "Plan9Reconciliation.h"
#include "CheckpointTree.h"
#include "CheckpointPolicy.h"
#include "CheckpointDisk.h"
#include "CheckpointCatalog.h"
#include "NativeCheckpointListing.h"
#include "KeyboardText.h"
#include "../GuestTool/WddmMapping.h"
#include "QuickStartPage.h"
#include "WorkspaceHistory.h"
#include "WorkspaceCatalog.h"
#include "ExitConfirmationPage.h"
#include "AboutPage.h"
#include "MessagePage.h"
#include "NewVirtualHardDiskPage.h"
#include "ResizeVirtualHardDiskPage.h"
#include "VirtualMachineSettingsPage.h"
#include "SettingsHostMock.h"
#include <shellapi.h>
#include <filesystem>
#include <cstdio>
#include <commctrl.h>
#pragma comment(lib, "comctl32.lib")
#include <virtdisk.h>
#include <aclapi.h>
#pragma comment(lib, "virtdisk.lib")

#include <Mile.Project.Version.h>

#include "Utils.h"
#include "NanaBoxResources.h"

#include <Mile.Helpers.h>
#include <Mile.Xaml.h>

namespace
{
    const std::wstring_view g_AppUserModelID =
        L"M2Team.NanaBox"
        L"_" MILE_PROJECT_DOT_VERSION_STRING
        L"_" MILE_PROJECT_BUILD_DATE_STRING;

    WTL::CAppModule g_Module;
}

void PrerequisiteCheck()
{
    try
    {
        NanaBox::HcsGetServiceProperties();
    }
    catch (winrt::hresult_error const& ex)
    {
        winrt::hstring InstructionText;
        winrt::hstring ContentText;

        if (ex.code() == HCS_E_ACCESS_DENIED)
        {
            InstructionText = Mile::WinRT::GetLocalizedString(
                L"Messages/AccessDeniedInstructionText");
            ContentText = Mile::WinRT::GetLocalizedString(
                L"Messages/AccessDeniedContentText");
        }
        else if (ex.code() == HCS_E_SERVICE_NOT_AVAILABLE)
        {
            InstructionText = Mile::WinRT::GetLocalizedString(
                L"Messages/HyperVNotAvailableInstructionText");
            ContentText = Mile::WinRT::GetLocalizedString(
                L"Messages/HyperVNotAvailableContentText");
        }
        else
        {
            InstructionText = ex.message();
        }

        ::ShowMessageDialog(
            nullptr,
            InstructionText,
            ContentText);

        ::ExitProcess(ex.code());
    }

    return;
}

int WINAPI wWinMain(
    _In_ HINSTANCE hInstance,
    _In_opt_ HINSTANCE hPrevInstance,
    _In_ LPWSTR lpCmdLine,
    _In_ int nShowCmd)
{
    UNREFERENCED_PARAMETER(hPrevInstance);
    UNREFERENCED_PARAMETER(lpCmdLine);
    // Apply the same loader policy to service/worker and test entry points.
    if (!::SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32)) return static_cast<int>(::GetLastError());
    bool RunSelfTest=false,RunDiskSelfTest=false;

    {
        int Count = 0;
        auto Arguments = ::CommandLineToArgvW(::GetCommandLineW(), &Count);
        if (!Arguments) return static_cast<int>(::GetLastError());
        auto Free = Mile::ScopeExitTaskHandler([&]() { ::LocalFree(Arguments); });
        if(Count>1&&0==::_wcsicmp(Arguments[1],L"--query-guest"))
        {
            if(Count!=5)
            {
                std::fprintf(stderr,"%s\n",nlohmann::json{{"Version",1},{"Success",false},{"HResult",static_cast<std::uint32_t>(E_INVALIDARG)},
                    {"Error","Use --query-guest <absolute worker configuration> <lifecycle|system|heartbeat> <absolute report.json>"}}.dump().c_str());
                return ERROR_INVALID_PARAMETER;
            }
            return NanaBox::RunHeadlessGuestQuery(Arguments[2],winrt::to_string(Arguments[3]),Arguments[4]);
        }
        if(Count>1&&0==::_wcsicmp(Arguments[1],L"--guest-files-install-support"))
        {
            if(Count!=2)return ERROR_INVALID_PARAMETER;
            try
            {
                winrt::init_apartment(winrt::apartment_type::multi_threaded);
                auto uninitialize=Mile::ScopeExitTaskHandler([](){winrt::uninit_apartment();});
                ::NanaBox::EnsureGuestFilesystemHostRegistration();return ERROR_SUCCESS;
            }
            catch(...){return static_cast<int>(Mile::WinRT::ToHResultError().code());}
        }
        if(Count>1&&(0==::_wcsicmp(Arguments[1],L"--guest-files-repair-support")||0==::_wcsicmp(Arguments[1],L"--guest-files-uninstall-support")))
        {
            if(Count!=2)return ERROR_INVALID_PARAMETER;
            try
            {
                winrt::init_apartment(winrt::apartment_type::multi_threaded);
                auto uninitialize=Mile::ScopeExitTaskHandler([](){winrt::uninit_apartment();});
                auto action=0==::_wcsicmp(Arguments[1],L"--guest-files-repair-support")?::NanaBox::GuestFilesystemHostMaintenanceAction::Repair:
                    ::NanaBox::GuestFilesystemHostMaintenanceAction::Uninstall;
                auto result=::NanaBox::GuestFilesystemMaintenanceRpc::Request(action);auto text=result.dump(2)+"\n";
                DWORD written=0;auto output=::GetStdHandle(STD_OUTPUT_HANDLE);
                if(output&&output!=INVALID_HANDLE_VALUE)(void)::WriteFile(output,text.data(),static_cast<DWORD>(text.size()),&written,nullptr);
                return result.value("Success",false)?ERROR_SUCCESS:ERROR_BUSY;
            }
            catch(...){return static_cast<int>(Mile::WinRT::ToHResultError().code());}
        }
        if(Count>1&&0==::_wcsicmp(Arguments[1],L"--self-test"))
        {if(Count!=2)return ERROR_INVALID_PARAMETER;RunSelfTest=true;}
        if(Count>1&&0==::_wcsicmp(Arguments[1],L"--disk-self-test"))
        {if(Count!=2)return ERROR_INVALID_PARAMETER;RunDiskSelfTest=true;}
        if (Count > 1 && 0 == ::wcscmp(Arguments[1], L"--guest-broker-host"))
            return NanaBox::RunGuestFilesystemHost(Count,Arguments);
        if (Count > 1 && 0 == ::wcscmp(Arguments[1], L"--guest-files-desktop-start"))
        {
            if (Count != 5) return ERROR_INVALID_PARAMETER;
            try
            {
                NanaBox::GuestFilesystemHosted::StartBootstrapFromDesktop(Arguments[2],Arguments[3],Arguments[4]);
                return ERROR_SUCCESS;
            }
            catch (NanaBox::GuestFilesystemHosted::Failure const& Failure) { return static_cast<int>(Failure.Code); }
            catch (std::bad_alloc const&) { return ERROR_NOT_ENOUGH_MEMORY; }
            catch (...) { return ERROR_INVALID_PARAMETER; }
        }
        if (Count > 1 && 0 == ::_wcsicmp(Arguments[1], L"--self-test-checkpoint-storage"))
        {
            if (Count != 3) return ERROR_INVALID_PARAMETER;
            auto Root = std::filesystem::path(::GetAbsolutePath(Arguments[2]));
            constexpr wchar_t TestDirectoryPrefix[] = L"NanaBox-CheckpointStorageTest-";
            auto RootName = Root.filename().wstring();
            if (Root == Root.root_path() || RootName.size() <= ARRAYSIZE(TestDirectoryPrefix) - 1 ||
                ::_wcsnicmp(RootName.c_str(), TestDirectoryPrefix, ARRAYSIZE(TestDirectoryPrefix) - 1))
                return ERROR_INVALID_PARAMETER;
            std::error_code FsError;
            if (std::filesystem::exists(Root, FsError))
            {
                if (FsError || !std::filesystem::is_directory(Root, FsError) || FsError ||
                    std::filesystem::directory_iterator(Root) != std::filesystem::directory_iterator())
                    return ERROR_ALREADY_EXISTS;
                auto Attributes = ::GetFileAttributesW(Root.c_str());
                if (Attributes == INVALID_FILE_ATTRIBUTES || (Attributes & FILE_ATTRIBUTE_REPARSE_POINT))
                    return ERROR_ACCESS_DENIED;
            }
            else if (FsError || !std::filesystem::create_directories(Root, FsError) || FsError)
                return ERROR_CANNOT_MAKE;

            std::vector<std::wstring> CatalogDirectories;
            int Result = 0;
            std::string Stage = "Initialize";
            try
            {
                auto Require = [](bool Condition, char const* Message)
                {
                    if (!Condition) throw std::runtime_error(Message);
                };
                auto Rejects = [](auto&& Action)
                {
                    try { Action(); }
                    catch (...) { return true; }
                    return false;
                };
                constexpr std::uint64_t DiskSize = 64ull * 1024 * 1024;
                auto CreateEmptyDisk = [&](std::wstring const& Path, ULONG DeviceId)
                {
                    VIRTUAL_STORAGE_TYPE Type{};
                    Type.DeviceId = DeviceId;
                    Type.VendorId = VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT;
                    CREATE_VIRTUAL_DISK_PARAMETERS Parameters{};
                    Parameters.Version = CREATE_VIRTUAL_DISK_VERSION_2;
                    Parameters.Version2.MaximumSize = DiskSize;
                    Parameters.Version2.SectorSizeInBytes = 512;
                    HANDLE Raw = nullptr;
                    auto Error = ::CreateVirtualDisk(&Type, Path.c_str(), VIRTUAL_DISK_ACCESS_NONE,
                        nullptr, CREATE_VIRTUAL_DISK_FLAG_NONE, 0, &Parameters, nullptr, &Raw);
                    winrt::check_hresult(HRESULT_FROM_WIN32(Error));
                    winrt::handle Disk(Raw);
                };
                auto SameDiskInfo = [](NanaBox::CheckpointDiskInformation const& Left,
                    NanaBox::CheckpointDiskInformation const& Right)
                {
                    return Left.Identifier == Right.Identifier && Left.BackingIdentity == Right.BackingIdentity &&
                        Left.VirtualSize == Right.VirtualSize &&
                        Left.SectorSize == Right.SectorSize && Left.StorageType == Right.StorageType;
                };
                auto ReadParentId = [](std::wstring const& Path)
                {
                    VIRTUAL_STORAGE_TYPE Type{};
                    Type.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_UNKNOWN;
                    Type.VendorId = VIRTUAL_STORAGE_TYPE_VENDOR_UNKNOWN;
                    OPEN_VIRTUAL_DISK_PARAMETERS Parameters{};
                    Parameters.Version = OPEN_VIRTUAL_DISK_VERSION_1;
                    HANDLE Raw = nullptr;
                    auto Error = ::OpenVirtualDisk(&Type, Path.c_str(), VIRTUAL_DISK_ACCESS_GET_INFO,
                        OPEN_VIRTUAL_DISK_FLAG_NONE, &Parameters, &Raw);
                    winrt::check_hresult(HRESULT_FROM_WIN32(Error));
                    winrt::handle Disk(Raw);
                    GET_VIRTUAL_DISK_INFO Information{};
                    Information.Version = GET_VIRTUAL_DISK_INFO_PARENT_IDENTIFIER;
                    ULONG Size = sizeof(Information);
                    winrt::check_hresult(HRESULT_FROM_WIN32(::GetVirtualDiskInformation(
                        Disk.get(), &Size, &Information, nullptr)));
                    return winrt::guid(Information.ParentIdentifier);
                };
                auto VerifyFormat = [&](std::wstring const& Extension, ULONG DeviceId, bool TestMerge)
                {
                    auto ParentPath = (Root / (L"parent" + Extension)).wstring();
                    auto ChildPath = (Root / (L"child" + Extension)).wstring();
                    Stage = std::string("Create empty ") +
                        (DeviceId == VIRTUAL_STORAGE_TYPE_DEVICE_VHD ? "VHD" : "VHDX") + " parent";
                    CreateEmptyDisk(ParentPath, DeviceId);
                    Stage = "Query empty parent metadata";
                    auto ParentBefore = NanaBox::QueryCheckpointDisk(ParentPath);
                    Require(ParentBefore.VirtualSize == DiskSize && ParentBefore.SectorSize == 512 &&
                        ParentBefore.StorageType == DeviceId, "empty parent metadata mismatch");

                    Stage = "Create differencing child";
                    auto Child = NanaBox::CreateCheckpointDiskChild(ParentPath, ChildPath);
                    Stage = "Verify child and parent metadata";
                    auto ChildParent = NanaBox::QueryCheckpointDisk(ChildPath);
                    Require(!Child.BackingIdentity.empty() &&
                        Child.BackingIdentity != ParentBefore.BackingIdentity &&
                        (DeviceId != VIRTUAL_STORAGE_TYPE_DEVICE_VHD || Child.Identifier != ParentBefore.Identifier) &&
                        Child.VirtualSize == ParentBefore.VirtualSize && Child.SectorSize == ParentBefore.SectorSize &&
                        Child.StorageType == ParentBefore.StorageType && SameDiskInfo(Child, ChildParent),
                        "child metadata mismatch");
                    Require(ReadParentId(ChildPath) == ParentBefore.Identifier, "child parent identifier mismatch");
                    auto ParentAfterCreate = NanaBox::QueryCheckpointDisk(ParentPath);
                    Require(SameDiskInfo(ParentBefore, ParentAfterCreate), "child creation modified parent metadata");

                    Require(Rejects([&] { (void)NanaBox::CreateCheckpointDiskChild(ParentPath, ChildPath); }),
                        "existing child was overwritten");
                    Require(Rejects([&] { (void)NanaBox::CreateCheckpointDiskChild(ParentPath, ParentPath); }),
                        "self-child path was accepted");
                    Require(SameDiskInfo(Child, NanaBox::QueryCheckpointDisk(ChildPath)) &&
                        SameDiskInfo(ParentBefore, NanaBox::QueryCheckpointDisk(ParentPath)),
                        "rejected child creation changed a disk");

                    if (TestMerge)
                    {
                        Stage = "Reject wrong expected merge identifier";
                        auto WrongExpectedChild = Child;
                        WrongExpectedChild.Identifier = winrt::guid("11111111-2222-4333-8444-555555555555");
                        Require(Rejects([&]
                        {
                            (void)NanaBox::MergeDetachedCheckpointChildIntoParent(
                                ChildPath, ParentPath, WrongExpectedChild, ParentBefore);
                        }), "merge accepted an incorrect expected child identifier");
                        Require(SameDiskInfo(Child, NanaBox::QueryCheckpointDisk(ChildPath)) &&
                            SameDiskInfo(ParentBefore, NanaBox::QueryCheckpointDisk(ParentPath)),
                            "rejected merge changed a disk");

                        Stage = "Reject wrong expected child backing identity";
                        auto WrongExpectedBacking = Child;
                        WrongExpectedBacking.BackingIdentity += "-wrong";
                        Require(Rejects([&]
                        {
                            (void)NanaBox::MergeDetachedCheckpointChildIntoParent(
                                ChildPath, ParentPath, WrongExpectedBacking, ParentBefore);
                        }), "merge accepted an incorrect expected child backing identity");
                        Require(SameDiskInfo(Child, NanaBox::QueryCheckpointDisk(ChildPath)) &&
                            SameDiskInfo(ParentBefore, NanaBox::QueryCheckpointDisk(ParentPath)),
                            "wrong backing identity rejection changed a disk");

                        Stage = "Reject a different expected parent path";
                        auto AlternateParentPath = (Root / L"alternate-parent.vhdx").wstring();
                        CreateEmptyDisk(AlternateParentPath, DeviceId);
                        auto AlternateParent = NanaBox::QueryCheckpointDisk(AlternateParentPath);
                        Require(AlternateParent.BackingIdentity != ParentBefore.BackingIdentity &&
                            Rejects([&]
                            {
                                (void)NanaBox::MergeDetachedCheckpointChildIntoParent(
                                    ChildPath, AlternateParentPath, Child, ParentBefore);
                            }), "merge accepted an incorrect parent path");
                        Require(SameDiskInfo(Child, NanaBox::QueryCheckpointDisk(ChildPath)) &&
                            SameDiskInfo(ParentBefore, NanaBox::QueryCheckpointDisk(ParentPath)) &&
                            SameDiskInfo(AlternateParent, NanaBox::QueryCheckpointDisk(AlternateParentPath)),
                            "wrong parent path rejection changed a disk");

                        Stage = "Merge isolated sole child";
                        auto Progress = [](std::uint64_t, std::uint64_t) {};
                        auto Merge = NanaBox::MergeDetachedCheckpointChildIntoParent(
                            ChildPath, ParentPath, Child, ParentBefore, Progress);
                        Require(Merge == NanaBox::CheckpointDiskMergeResult::Complete,
                            "exclusive single-child merge did not complete");
                        Require(std::filesystem::exists(ChildPath), "merge helper deleted its source file");
                        auto ParentAfterMerge = NanaBox::QueryCheckpointDisk(ParentPath);
                        Require(ParentAfterMerge.Identifier == ParentBefore.Identifier &&
                            ParentAfterMerge.BackingIdentity == ParentBefore.BackingIdentity &&
                            ParentAfterMerge.VirtualSize == ParentBefore.VirtualSize &&
                            ParentAfterMerge.SectorSize == ParentBefore.SectorSize,
                            "merge changed the parent identity or virtual geometry");
                    }
                };

                VerifyFormat(L".vhd", VIRTUAL_STORAGE_TYPE_DEVICE_VHD, false);
                VerifyFormat(L".vhdx", VIRTUAL_STORAGE_TYPE_DEVICE_VHDX, true);

                auto CheckTrustedAcl = [&](std::wstring const& Path)
                {
                    Stage = "Verify protected catalog ACL";
                    PSID Owner = nullptr; PACL Acl = nullptr; PSECURITY_DESCRIPTOR Descriptor = nullptr;
                    auto Error = ::GetNamedSecurityInfoW(const_cast<LPWSTR>(Path.c_str()), SE_FILE_OBJECT,
                        OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION,
                        &Owner, nullptr, &Acl, nullptr, &Descriptor);
                    winrt::check_hresult(HRESULT_FROM_WIN32(Error));
                    auto Free = Mile::ScopeExitTaskHandler([&]() { ::LocalFree(Descriptor); });
                    Require(Owner && (::IsWellKnownSid(Owner, WinLocalSystemSid) ||
                        ::IsWellKnownSid(Owner, WinBuiltinAdministratorsSid)) && Acl && ::IsValidAcl(Acl),
                        "checkpoint metadata owner or ACL is not trusted");
                    for (DWORD Index = 0; Index < Acl->AceCount; ++Index)
                    {
                        void* Raw = nullptr;
                        winrt::check_bool(::GetAce(Acl, Index, &Raw));
                        auto Ace = static_cast<ACCESS_ALLOWED_ACE*>(Raw);
                        Require(Ace->Header.AceType == ACCESS_ALLOWED_ACE_TYPE &&
                            (::IsWellKnownSid(&Ace->SidStart, WinLocalSystemSid) ||
                                ::IsWellKnownSid(&Ace->SidStart, WinBuiltinAdministratorsSid)),
                            "checkpoint metadata ACL grants an untrusted principal");
                    }
                };

                {
                    Stage = "Create and read initial catalog";
                    auto ConfigurationPath = (Root / L"catalog-owner-a.7b").wstring();
                    NanaBox::CheckpointCatalogStore Store(ConfigurationPath);
                    CatalogDirectories.push_back(Store.Directory());
                    auto Initial = Store.Read();
                    Require(!Initial.Exists && Initial.Value.at("Revision") == 0 &&
                        Initial.Value.at("Checkpoints").is_array() && Initial.Value.at("Checkpoints").empty(),
                        "catalog initial snapshot is invalid");

                    auto Next = Initial.Value;
                    Next["Checkpoints"] = nlohmann::json::array();
                    Stage = "Commit initial catalog and verify ACL/CAS";
                    auto Committed = Store.Commit(Initial, Next);
                    Require(Committed.Exists && Committed.Value.at("Revision") == 1 &&
                        Committed.Value.at("OwnerConfiguration") == winrt::to_string(
                            winrt::hstring(::GetAbsolutePath(ConfigurationPath))),
                        "catalog initial commit or owner binding failed");
                    auto CatalogDirectory = Store.Directory();
                    CheckTrustedAcl(CatalogDirectory);
                    CheckTrustedAcl((std::filesystem::path(CatalogDirectory) / L"catalog.json").wstring());
                    Require(Rejects([&] { (void)Store.Commit(Initial, Next); }), "stale catalog CAS was accepted");

                    Stage = "Begin operation and enforce single owner";
                    auto Operation = Store.BeginOperation(Committed, "Create", {{"Test", true}});
                    Require(Operation.Exists && Operation.Value.at("Phase") == "Prepared" &&
                        Operation.Value.at("BaseRevision") == Committed.Value.at("Revision"),
                        "operation journal was not initialized correctly");
                    Stage = "Project an actual BeginOperation journal";
                    auto PendingCatalog = Committed.Value;
                    PendingCatalog["PendingOperation"] = Operation.Value;
                    auto PendingPage = NanaBox::BuildNativeCheckpointManagementPage(PendingCatalog, 0);
                    Require(PendingPage.at("Catalog").at("PendingOperation").at("BaseRevision") ==
                        Operation.Value.at("BaseRevision") &&
                        PendingPage.at("Catalog").at("PendingOperation").at("Phase") == "Prepared" &&
                        !PendingPage.at("Catalog").at("PendingOperation").contains("Payload") &&
                        PendingPage.at("Catalog").at("Checkpoints").empty(),
                        "an actual BeginOperation journal was not projected safely");
                    CheckTrustedAcl((std::filesystem::path(CatalogDirectory) / L"operation.json").wstring());
                    Require(Rejects([&] { (void)Store.BeginOperation(Committed, "Delete", {{"Other", true}}); }),
                        "a second operation owner was accepted");
                    Require(Rejects([&] { (void)Store.Commit(Committed, Next); }),
                        "catalog commit bypassed an active operation");

                    Stage = "Advance journal with CAS";
                    auto Advanced = Store.AdvanceOperation(Operation, "DiskCreated", {{"ChildPath", "synthetic"}});
                    Require(Advanced.Value.at("Revision") == Operation.Value.at("Revision").get<std::uint64_t>() + 1 &&
                        Advanced.Value.at("Phase") == "DiskCreated", "operation advance failed");
                    Require(Rejects([&] { (void)Store.AdvanceOperation(Operation, "Stale", nlohmann::json::object()); }),
                        "stale operation journal CAS was accepted");

                    auto NewCatalog = Committed.Value;
                    auto CheckpointId = "66666666-7777-4888-8999-aaaaaaaaaaaa";
                    NewCatalog["Checkpoints"] = nlohmann::json::array({
                        {{"Id", CheckpointId}, {"ParentId", ""}, {"Name", "isolated-test"},
                            {"CreatedUtc", "2026-01-01T00:00:00Z"}, {"Mode", "Standard"}}});
                    NewCatalog["CurrentParentId"] = CheckpointId;
                    Stage = "Require publish before completion";
                    Require(Rejects([&] { Store.CompleteOperation(Advanced); }),
                        "unpublished operation was completed");
                    Stage = "Publish catalog and complete journal";
                    auto Published = Store.PublishOperation(Committed, Advanced, NewCatalog);
                    Require(Published.Value.at("LastOperationId") == Advanced.Value.at("Id") &&
                        Published.Value.at("Revision") == 2, "published catalog is not linked to operation");
                    Store.CompleteOperation(Advanced);
                    Require(!Store.ReadOperation().Exists, "completed operation journal remains present");

                    Stage = "Reject cross-configuration operation";
                    auto OtherConfiguration = (Root / L"catalog-owner-b.7b").wstring();
                    NanaBox::CheckpointCatalogStore Other(OtherConfiguration);
                    CatalogDirectories.push_back(Other.Directory());
                    auto OtherSnapshot = Other.Read();
                    Require(!OtherSnapshot.Exists && !Other.ReadOperation().Exists &&
                        Rejects([&] { (void)Other.AdvanceOperation(Advanced, "CrossConfig", nlohmann::json::object()); }) &&
                        !Other.ReadOperation().Exists,
                        "operation from another configuration was accepted");
                    Require(Other.Directory() != Store.Directory(), "configuration catalogs share a directory");
                    CheckTrustedAcl(Other.Directory());
                }
            }
            catch (...)
            {
                auto Error = Mile::WinRT::ToHResultError();
                std::fprintf(stderr, "Checkpoint storage self-test failed during %s: 0x%08X %s\n",
                    Stage.c_str(), static_cast<unsigned>(Error.code()), winrt::to_string(Error.message()).c_str());
                Result = 1;
            }

            auto DeleteCatalogDirectory = [&](std::wstring const& Directory)
            {
                if (Directory.empty()) return true;
                PWSTR ProgramData = nullptr;
                if (FAILED(::SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &ProgramData))) return false;
                auto Free = Mile::ScopeExitTaskHandler([&]() { ::CoTaskMemFree(ProgramData); });
                auto Prefix = (std::filesystem::path(ProgramData) / L"NanaBox" / L"Checkpoints").wstring();
                Prefix += L"\\";
                if (Directory.size() <= Prefix.size() || ::_wcsnicmp(Directory.c_str(), Prefix.c_str(), Prefix.size())) return false;
                auto CatalogFile = (std::filesystem::path(Directory) / L"catalog.json").wstring();
                auto OperationFile = (std::filesystem::path(Directory) / L"operation.json").wstring();
                if (::GetFileAttributesW(CatalogFile.c_str()) != INVALID_FILE_ATTRIBUTES && !::DeleteFileW(CatalogFile.c_str())) return false;
                if (::GetFileAttributesW(OperationFile.c_str()) != INVALID_FILE_ATTRIBUTES && !::DeleteFileW(OperationFile.c_str())) return false;
                return ::RemoveDirectoryW(Directory.c_str()) != FALSE || ::GetLastError() == ERROR_PATH_NOT_FOUND;
            };
            for (auto const& Directory : CatalogDirectories)
                if (!DeleteCatalogDirectory(Directory)) Result = 1;
            if (Result == 0)
            {
                std::error_code CleanupError;
                std::filesystem::remove_all(Root, CleanupError);
                if (CleanupError) Result = 1;
            }
            return Result;
        }
        if (Count > 1 && 0 == ::_wcsicmp(Arguments[1], L"--runtime-worker"))
        {
            if (Count < 3 || Count > 5) return ERROR_INVALID_PARAMETER;
            return NanaBox::RunRuntimeWorker(Arguments[2], Count >= 4 ? Arguments[3] : L"", Count >= 5 ? Arguments[4] : L"");
        }
        if (Count > 1 && 0 == ::_wcsicmp(Arguments[1], L"--runtime-service"))
        {
            if (Count != 4) return ERROR_INVALID_PARAMETER;
            return NanaBox::RunRuntimeService(Arguments[2], Arguments[3]);
        }
        if (Count > 1 && (0 == ::_wcsicmp(Arguments[1], L"--guest-files-discover") ||
            0 == ::_wcsicmp(Arguments[1], L"--guest-files-list")))
        {
            if (Count != 4) return ERROR_INVALID_PARAMETER;
            try
            {
                bool All=0 == ::_wcsicmp(Arguments[1], L"--guest-files-list");
                auto Text=::ReadAllTextFromUtf8TextFile(Arguments[2]);
                if(Text.size()>65536)throw winrt::hresult_invalid_argument();
                auto Request=nlohmann::json::parse(Text);
                if(!Request.is_object())throw winrt::hresult_invalid_argument();
                for(auto const& Item:Request.items())
                    if(Item.key()!="ServiceName"&&(All||Item.key()!="Offset"))throw winrt::hresult_invalid_argument();
                auto Service=winrt::to_hstring(Request.value("ServiceName",std::string("NanaBox.Runtime")));
                auto Offset=Request.value("Offset",nlohmann::json(0));
                if(!(Offset.is_number_unsigned()||Offset.is_number_integer())||
                    (Offset.is_number_integer()&&Offset.get<std::int64_t>()<0)||Offset.get<std::uint64_t>()>UINT32_MAX)
                    throw winrt::hresult_invalid_argument();
                auto Response=All?NanaBox::GuestFilesystemInventoryRpc::RequestAll(Service.c_str()):
                    NanaBox::GuestFilesystemInventoryRpc::RequestPage(Service.c_str(),Offset.get<std::uint32_t>());
                ::WriteAllTextToUtf8TextFile(Arguments[3],Response.dump(2));return ERROR_SUCCESS;
            }
            catch(...)
            {
                auto Error=Mile::WinRT::ToHResultError();
                try{::WriteAllTextToUtf8TextFile(Arguments[3],nlohmann::json{{"Success",false},
                    {"HResult",static_cast<std::uint32_t>(Error.code())},{"Message",winrt::to_string(Error.message())}}.dump(2));}catch(...){}
                return static_cast<int>(Error.code());
            }
        }
        if (Count > 1 && 0 == ::_wcsicmp(Arguments[1], L"--runtime-service-action"))
        {
            if (Count != 4) return ERROR_INVALID_PARAMETER;
            try
            {
                auto Request = nlohmann::json::parse(::ReadAllTextFromUtf8TextFile(Arguments[2]));
                auto Response = NanaBox::ExecuteRuntimeServiceAction(Request);
                ::WriteAllTextToUtf8TextFile(Arguments[3], Response.dump(2));
                return 0;
            }
            catch (...)
            {
                auto Error = Mile::WinRT::ToHResultError();
                try { ::WriteAllTextToUtf8TextFile(Arguments[3], nlohmann::json{{"Success", false},
                    {"HResult", static_cast<std::uint32_t>(Error.code())}, {"Message", winrt::to_string(Error.message())}}.dump(2)); } catch (...) {}
                return static_cast<int>(Error.code());
            }
        }
        if (Count > 1 && 0 == ::_wcsicmp(Arguments[1], L"--runtime-control"))
        {
            if (Count != 4 && Count != 5) return ERROR_INVALID_PARAMETER;
            try
            {
                auto Response = NanaBox::RequestRuntimeControl(Arguments[2],
                    {{"Version", 1}, {"Command", winrt::to_string(Arguments[3])}},
                    0 == ::_wcsicmp(Arguments[3], L"Save") ? 600000 : 30000);
                auto Text = Response.dump(2);
                if (Count == 5) ::WriteAllTextToUtf8TextFile(Arguments[4], Text);
                else std::fprintf(stdout, "%s\n", Text.c_str());
                return Response.at("Success").get<bool>() ? 0 : 1;
            }
            catch (...)
            {
                auto Error = Mile::WinRT::ToHResultError();
                std::fprintf(stderr, "Runtime control failed: 0x%08X %s\n", static_cast<unsigned>(Error.code()), winrt::to_string(Error.message()).c_str());
                return static_cast<int>(Error.code());
            }
        }
        if (Count > 1 && 0 == ::_wcsicmp(Arguments[1], L"--test-capture-window"))
        {
            if (Count != 4) return ERROR_INVALID_PARAMETER;
            std::wstring CaptureStage = L"Validate window";
            try
            {
                std::size_t Used = 0;
                auto Value = std::stoull(Arguments[2], &Used, 10);
                if (Arguments[2][Used] || !Value || Value > UINTPTR_MAX)
                    return ERROR_INVALID_PARAMETER;
                auto Window = reinterpret_cast<HWND>(static_cast<UINT_PTR>(Value));
                if (!::IsWindow(Window)) return ERROR_INVALID_WINDOW_HANDLE;
                DWORD ProcessId = 0;
                ::GetWindowThreadProcessId(Window, &ProcessId);
                winrt::handle Process(::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, ProcessId));
                winrt::check_pointer(Process.get());
                wchar_t Image[32768]{};
                DWORD Length = ARRAYSIZE(Image);
                winrt::check_bool(::QueryFullProcessImageNameW(Process.get(), 0, Image, &Length));
                auto Filename = std::filesystem::path(Image).filename().wstring();
                if (0 != ::_wcsicmp(Filename.c_str(), L"NanaBox.exe")) return ERROR_ACCESS_DENIED;
                winrt::init_apartment(winrt::apartment_type::multi_threaded);
                winrt::handle Deadline(::CreateWaitableTimerW(nullptr, TRUE, nullptr));
                winrt::check_pointer(Deadline.get());
                LARGE_INTEGER Due{};
                Due.QuadPart = -150000000LL;
                winrt::check_bool(::SetWaitableTimer(Deadline.get(), &Due, 0, nullptr, nullptr, FALSE));
                auto Stream = NanaBox::CaptureVirtualMachine(Window, nullptr, Deadline.get(), {}, {}, &CaptureStage);
                if (!Stream) return ERROR_TIMEOUT;
                if (!Stream.Size() || Stream.Size() > 64ull * 1024 * 1024) return ERROR_INVALID_DATA;
                winrt::Windows::Storage::Streams::Buffer Buffer(static_cast<UINT32>(Stream.Size()));
                auto Bytes = Stream.GetInputStreamAt(0).ReadAsync(Buffer, Buffer.Capacity(),
                    winrt::Windows::Storage::Streams::InputStreamOptions::None).get();
                winrt::handle File(::CreateFileW(Arguments[3], GENERIC_WRITE, FILE_SHARE_READ,
                    nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
                winrt::check_bool(File.get() != INVALID_HANDLE_VALUE);
                DWORD Written = 0;
                winrt::check_bool(::WriteFile(File.get(), Bytes.data(), Bytes.Length(), &Written, nullptr));
                if (Written != Bytes.Length()) return ERROR_WRITE_FAULT;
                return 0;
            }
            catch (...)
            {
                auto Error = Mile::WinRT::ToHResultError();
                std::fprintf(stderr, "Window capture failed at %s: 0x%08X %s\n",
                    winrt::to_string(CaptureStage).c_str(), static_cast<unsigned>(Error.code()),
                    winrt::to_string(Error.message()).c_str());
                return 1;
            }
        }
    }

    if (RunSelfTest)
    {
        try
        {
            // Optional self-test-only breadcrumbs for diagnosing failures in a
            // test block. Normal startup never reads this variable or writes a
            // log. The existing JSON failure report remains unchanged.
            auto SelfTestPhase = [](char const* Phase) noexcept
            {
                try
                {
                    wchar_t ConfiguredPath[32768]{};
                    auto Length = ::GetEnvironmentVariableW(L"NANABOX_SELF_TEST_LOG",
                        ConfiguredPath, ARRAYSIZE(ConfiguredPath));
                    if (!Length || Length >= ARRAYSIZE(ConfiguredPath) || !Phase) return;
                    std::wstring LogPath(ConfiguredPath, Length);
                    LogPath += L".phases.log";
                    auto File = ::CreateFileW(LogPath.c_str(), FILE_APPEND_DATA,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                    if (File == INVALID_HANDLE_VALUE) return;
                    char Line[128] = "phase=";
                    std::size_t Position = 6;
                    while (Phase[Position - 6] && Position < ARRAYSIZE(Line) - 3)
                    {
                        Line[Position] = Phase[Position - 6];
                        ++Position;
                    }
                    Line[Position++] = '\r';
                    Line[Position++] = '\n';
                    DWORD Written = 0;
                    ::WriteFile(File, Line, static_cast<DWORD>(Position), &Written, nullptr);
                    ::FlushFileBuffers(File);
                    ::CloseHandle(File);
                }
                catch (...) {}
            };
            SelfTestPhase("begin");
            {
                SelfTestPhase("command-line-text");
                std::wstring Application, Path;
                std::map<std::wstring, std::wstring> Options;
                const std::vector<std::wstring> Prefixes{L"-", L"/", L"--"};
                const std::vector<std::wstring> Separators{L"=", L":"};
                auto Parse = [&](std::wstring const& Command)
                {
                    ::SplitCommandLineEx(Command, Prefixes, Separators, Application, Options, Path);
                };
                std::wstring File = L"C:\\Virtual Machines\\\u4e2d\u6587 configuration.7b";
                Parse(L"\"C:\\Program Files\\NanaBox.exe\" " + ::QuoteCommandLineArgument(File));
                if (Application != L"C:\\Program Files\\NanaBox.exe" || Path != File || !Options.empty()) return 68;
                Parse(L"NanaBox.exe --CheckHost \"C:\\Virtual Machines\\test.7b\"");
                if (Path != L"C:\\Virtual Machines\\test.7b" || !Options.contains(L"CheckHost")) return 68;
                Parse(L"NanaBox.exe -- \"-local config.7b\"");
                if (Path != L"-local config.7b" || !Options.empty()) return 68;
                Parse(L"NanaBox.exe C:\\Virtual Machines\\test.7b");
                if (Path != L"C:\\Virtual Machines\\test.7b") return 68;
                for (std::wstring const& Value : {std::wstring(L""), std::wstring(L"a b\\"),
                    std::wstring(L"a\\\"b"), File})
                {
                    auto Command = L"NanaBox.exe " + ::QuoteCommandLineArgument(Value);
                    int ArgumentNumber = 0;
                    auto Parsed = ::CommandLineToArgvW(Command.c_str(), &ArgumentNumber);
                    if (!Parsed) return 68;
                    auto FreeParsed = Mile::ScopeExitTaskHandler([Parsed]() { ::LocalFree(Parsed); });
                    if (ArgumentNumber != 2 || Value != Parsed[1]) return 68;
                }
            }
            {
                SelfTestPhase("keyboard-text");
                auto Batches = NanaBox::EncodeKeyboardText(L"aA\r\n\t");
                if (Batches.size() != 1 || Batches[0].size() != 10 ||
                    Batches[0][0].ScanCode != 0x1e || Batches[0][2].ScanCode != 0x2a ||
                    Batches[0][6].ScanCode != 0x1c || Batches[0][8].ScanCode != 0x0f) return 51;
                for (auto const& Batch : NanaBox::EncodeKeyboardText(std::wstring(4096, L'A')))
                {
                    if (Batch.size() > 20 || Batch.size() % 4) return 51;
                    for (size_t I = 0; I < Batch.size(); I += 4)
                        if (Batch[I].ScanCode != 0x2a || Batch[I].KeyUp ||
                            Batch[I+1].ScanCode != 0x1e || Batch[I+1].KeyUp ||
                            Batch[I+2].ScanCode != 0x1e || !Batch[I+2].KeyUp ||
                            Batch[I+3].ScanCode != 0x2a || !Batch[I+3].KeyUp) return 51;
                }
                bool Rejected = false;
                try { NanaBox::EncodeKeyboardText(L"a\u4e2d"); }
                catch (std::invalid_argument const&) { Rejected = true; }
                if (!Rejected) return 51;
                if (!NanaBox::ValidClipboardKeyboardLayout("Host") ||
                    !NanaBox::ValidClipboardKeyboardLayout("0000040C") ||
                    NanaBox::ValidClipboardKeyboardLayout("123") ||
                    NanaBox::ValidClipboardKeyboardLayout("00000XYZ")) return 51;
                auto Map = [](wchar_t Ch) -> std::optional<NanaBox::KeyboardTextStroke>
                {
                    if (Ch == L'\u00e9') return NanaBox::KeyboardTextStroke{0x03};
                    if (Ch == L'\u20ac') return NanaBox::KeyboardTextStroke{0x12, false, false, true};
                    return {};
                };
                auto Localized = NanaBox::EncodeKeyboardTextWithLayout(L"\u00e9\u20ac\r\n", Map);
                if (Localized.size() != 1 || Localized[0].size() != 8 ||
                    Localized[0][0].ScanCode != 0x03 || Localized[0][2].ScanCode != 0x38 ||
                    !Localized[0][2].Extended || Localized[0][2].KeyUp ||
                    !Localized[0][5].Extended || !Localized[0][5].KeyUp ||
                    Localized[0][6].ScanCode != 0x1c) return 51;
                Rejected = false;
                try { NanaBox::EncodeKeyboardTextWithLayout(L"\u00e9\u4e2d", Map); }
                catch (std::invalid_argument const&) { Rejected = true; }
                if (!Rejected) return 51;
                auto Unicode = NanaBox::EncodeKeyboardText(L"\u4e2d\U0001f600", "00000409", true);
                if (Unicode.size() != 2 || Unicode[0].size() != 16 || Unicode[1].size() != 18) return 51;
                constexpr std::uint8_t First[] = {0x1d,0x2a,0x16,0x16,0x2a,0x1d,
                    0x05,0x05,0x12,0x12,0x03,0x03,0x20,0x20,0x1c,0x1c};
                for (std::size_t I = 0; I < std::size(First); ++I)
                    if (Unicode[0][I].ScanCode != First[I]) return 51;
                if (!Unicode[0][4].KeyUp || !Unicode[0][5].KeyUp || !Unicode[1].back().KeyUp ||
                    Unicode[1][6].ScanCode != 0x02 || Unicode[1][8].ScanCode != 0x21 ||
                    Unicode[1][10].ScanCode != 0x07 || Unicode[1][12].ScanCode != 0x0b ||
                    Unicode[1][14].ScanCode != 0x0b) return 51;
                Rejected = false;
                try { NanaBox::EncodeKeyboardText(std::wstring(1, static_cast<wchar_t>(0xd800)), "00000409", true); }
                catch (std::invalid_argument const&) { Rejected = true; }
                if (!Rejected) return 51;
            }
            {
                SelfTestPhase("wddm-mapping");
                auto M = NanaBox::Wddm::MakeMapping(L"gpu.inf_amd64_123", {L"sub\\x.dll", L"y.dll"}, true, true);
                if (!M || M->Source != L"gpu.inf_amd64_123\\sub\\x.dll" ||
                    M->Destination != L"y.dll" || M->Directory != L"SysWOW64" || !M->WhenNewer) return 52;
                auto Default = NanaBox::Wddm::MakeMapping(L"gpu", {L"a/b.dll"}, false, false);
                if (!Default || Default->Destination != L"b.dll" || Default->Directory != L"System32" ||
                    Default->WhenNewer) return 52;
                for (auto Bad : {L"..\\a.dll", L"C:\\a.dll", L"a.dll:stream", L"CON.dll", L"x\\", L"/a.dll"})
                    if (NanaBox::Wddm::MakeMapping(L"gpu", {Bad}, false, false)) return 52;
                if (NanaBox::Wddm::MakeMapping(L"gpu", {L"a.dll", L"..\\x.dll"}, false, false)) return 52;
            }
            SelfTestPhase("runtime-service");
            if (!NanaBox::RuntimeServiceSelfTest()) return 74;
            SelfTestPhase("runtime-control");
            if (!NanaBox::RuntimeControlSelfTest()) return 73;
            SelfTestPhase("guest-tools");
            if (!NanaBox::GuestToolsSelfTest()) return 33;
            SelfTestPhase("host-management");
            if (!NanaBox::HostManagementSelfTest()) return 36;
            SelfTestPhase("configuration-roundtrip");
            NanaBox::VirtualMachineConfiguration Config;
            Config.Name = "SelfTest";
            Config.GuestType = NanaBox::GuestType::Windows;
            Config.ProcessorCount = 2;
            Config.MemorySize = 2048;
            SelfTestPhase("scsi-topology");
            {
                auto Storage = Config;
                Storage.ScsiDevices = {
                    {NanaBox::ScsiDeviceType::VirtualImage, "first.iso"},
                    {NanaBox::ScsiDeviceType::VirtualImage, "second.iso"},
                    {NanaBox::ScsiDeviceType::VirtualImage, "third.iso"}};
                auto Legacy = nlohmann::json::parse(NanaBox::SerializeConfiguration(Storage));
                Legacy["NanaBox"].erase("ScsiControllers");
                for (auto& Device : Legacy["NanaBox"]["ScsiDevices"])
                { Device.erase("ControllerId"); Device.erase("Location"); }
                Storage = NanaBox::DeserializeConfiguration(Legacy.dump());
                if (Storage.Version != 1) return 72;
                for (std::uint32_t Index = 0; Index < 3; ++Index)
                    if (Storage.ScsiDevices[Index].Location != Index ||
                        Storage.ScsiDevices[Index].ControllerId != NanaBox::DefaultScsiControllerId) return 72;
                Storage.ScsiDevices.erase(Storage.ScsiDevices.begin());
                std::reverse(Storage.ScsiDevices.begin(), Storage.ScsiDevices.end());
                auto RoundTrip = NanaBox::DeserializeConfiguration(NanaBox::SerializeConfiguration(Storage));
                if (RoundTrip.Version != 2 || RoundTrip.ScsiDevices[0].Location != 2 || RoundTrip.ScsiDevices[1].Location != 1) return 72;
                auto Future = nlohmann::json::parse(NanaBox::SerializeConfiguration(RoundTrip));
                Future["NanaBox"]["Version"] = 6;
                bool FutureRejected = false;
                try { (void)NanaBox::DeserializeConfiguration(Future.dump()); } catch (...) { FutureRejected = true; }
                if (!FutureRejected) return 72;
                Storage.ScsiControllers.push_back({"second-controller", "Secondary"});
                Storage.ScsiDevices.push_back({NanaBox::ScsiDeviceType::VirtualImage, "", "second-controller", 0});
                auto Hcs = nlohmann::json::parse(NanaBox::MakeHcsConfiguration(Storage));
                auto const& Controllers = Hcs.at("VirtualMachine").at("Devices").at("Scsi");
                if (!Controllers.at(NanaBox::DefaultScsiControllerId).at("Attachments").contains("2") ||
                    !Controllers.at("second-controller").at("Attachments").contains("0") ||
                    Controllers.at(NanaBox::DefaultScsiControllerId).at("Attachments").contains("0")) return 72;
                if (NanaBox::ScsiAttachmentResourcePath(Storage.ScsiDevices.back()) !=
                    "VirtualMachine/Devices/Scsi/second-controller/Attachments/0") return 72;
                auto Reject = [](auto Invalid)
                { try { NanaBox::NormalizeScsiTopology(Invalid); } catch (std::invalid_argument const&) { return true; } return false; };
                auto Invalid = Storage;
                Invalid.ScsiDevices.push_back(Storage.ScsiDevices.back());
                if (!Reject(Invalid)) return 72;
                Invalid = Storage; Invalid.ScsiDevices[0].ControllerId = "missing";
                if (!Reject(Invalid)) return 72;
                Invalid = Storage; Invalid.ScsiDevices[0].Location = 64;
                if (!Reject(Invalid)) return 72;
                Invalid = Storage; Invalid.ScsiControllers.push_back({"SECOND-CONTROLLER", ""});
                if (!Reject(Invalid)) return 72;
                Invalid = Storage; Invalid.ScsiControllers = {{"01234567-89ab-cdef-0123-456789abcdef", ""},
                    {"{01234567-89AB-CDEF-0123-456789ABCDEF}", ""}};
                if (!Reject(Invalid)) return 72;
                Invalid = Storage; Invalid.ScsiControllers = {{"a", ""}, {"b", ""}, {"c", ""}, {"d", ""}, {"e", ""}};
                if (!Reject(Invalid)) return 72;
                Invalid = Storage; Invalid.ScsiControllers[0].Id = "bad/path";
                if (!Reject(Invalid)) return 72;
                {
                    wchar_t Temporary[MAX_PATH]{};
                    if (!::GetTempPathW(MAX_PATH, Temporary)) return 72;
                    GUID Id{}; winrt::check_hresult(::CoCreateGuid(&Id));
                    auto First = std::wstring(Temporary) + L"NanaBox-Scsi-" + ::FromGuid(Id).c_str();
                    auto Alias = First + L"-link";
                    auto Cleanup = Mile::ScopeExitTaskHandler([&]() { ::DeleteFileW(Alias.c_str()); ::DeleteFileW(First.c_str()); });
                    winrt::handle File(::CreateFileW(First.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, nullptr));
                    if (File.get() == INVALID_HANDLE_VALUE) return 72;
                    winrt::check_bool(::CreateHardLinkW(Alias.c_str(), First.c_str(), nullptr));
                    NanaBox::ScsiDeviceConfiguration Original{NanaBox::ScsiDeviceType::VirtualDisk, winrt::to_string(First)};
                    auto Linked = Original; Linked.Path = winrt::to_string(Alias);
                    if (NanaBox::GetScsiBackingIdentity(Original) != NanaBox::GetScsiBackingIdentity(Linked)) return 72;
                }
                auto Same = [](auto const& Left, auto const& Right)
                    { return Left.Type == Right.Type && ::_stricmp(Left.Path.c_str(), Right.Path.c_str()) == 0; };
                auto Current = Config;
                Current.ScsiDevices = {{NanaBox::ScsiDeviceType::VirtualDisk, "A.vhdx", NanaBox::DefaultScsiControllerId, 0}};
                auto Desired = Current;
                Desired.ScsiDevices[0].Path = "B.vhdx";
                Desired.ScsiDevices.push_back({NanaBox::ScsiDeviceType::VirtualDisk, "A.vhdx", NanaBox::DefaultScsiControllerId, 1});
                unsigned Added = 0, Updated = 0, Failed = 0;
                bool Blocked = false;
                auto Add = [&](auto const&) { ++Added; };
                auto FailUpdate = [&](auto const&) { ++Updated; throw std::runtime_error("Injected storage failure"); };
                auto Report = [&](char const*, auto const&) { ++Failed; };
                try { NanaBox::ReconcileScsiDevices(Current, Desired, Same, Add, FailUpdate, Report); }
                catch (std::invalid_argument const&) { Blocked = true; }
                if (!Blocked || Added || Updated || Failed) return 72;
                Desired.ScsiDevices.pop_back();
                auto Actual = NanaBox::ReconcileScsiDevices(Current, Desired, Same, Add, FailUpdate, Report);
                if (Added || Updated != 1 || Failed != 1 || Actual[0].Path != "A.vhdx") return 72;
                Desired = Current;
                Desired.ScsiDevices.push_back({NanaBox::ScsiDeviceType::VirtualDisk, "B.vhdx", NanaBox::DefaultScsiControllerId, 3});
                Actual = NanaBox::ReconcileScsiDevices(Current, Desired, Same, Add, FailUpdate, Report);
                if (Added != 1 || Updated != 1 || Actual.size() != 2 || Actual[1].Location != 3) return 72;
                Desired.ScsiControllers[0].Id = "nanabox scsi controller";
                for (auto& Device : Desired.ScsiDevices) Device.ControllerId = Desired.ScsiControllers[0].Id;
                bool ExactController = false;
                auto AliasActual = NanaBox::ReconcileScsiDevices(Current, Desired, Same,
                    [&](auto const& Device) { ExactController = Device.ControllerId == NanaBox::DefaultScsiControllerId; }, FailUpdate, Report);
                if (!ExactController || AliasActual[1].ControllerId != NanaBox::DefaultScsiControllerId) return 72;
                Desired.ScsiDevices.clear();
                if (NanaBox::CanApplyLiveScsi(Current, Desired, Same)) return 72;
                Desired = Current;
                Desired.ScsiDevices.push_back({NanaBox::ScsiDeviceType::VirtualDisk, "a.vhdx", NanaBox::DefaultScsiControllerId, 1});
                if (NanaBox::CanApplyLiveScsi(Current, Desired, Same)) return 72;
                auto Empty = Config; Empty.ScsiControllers.clear();
                NanaBox::NormalizeScsiTopology(Empty);
                auto Full = Config;
                Full.ScsiDevices.assign(65, {NanaBox::ScsiDeviceType::VirtualImage, ""});
                if (!Reject(Full)) return 72;
                auto Saved = nlohmann::json::parse(NanaBox::SerializeConfiguration(Storage));
                auto& Devices = Saved.at("NanaBox").at("ScsiDevices");
                Devices[0]["Location"] = -1;
                bool Rejected = false;
                try { (void)NanaBox::DeserializeConfiguration(Saved.dump()); } catch (...) { Rejected = true; }
                if (!Rejected) return 72;
            }
            SelfTestPhase("keyboard-config-roundtrip");
            {
                auto InputConfig = Config;
                InputConfig.Keyboard.ClipboardWindowsUnicode = true;
                auto RoundTrip = NanaBox::DeserializeConfiguration(NanaBox::SerializeConfiguration(InputConfig));
                if (!RoundTrip.Keyboard.ClipboardWindowsUnicode) return 54;
                InputConfig.GuestType = NanaBox::GuestType::Linux;
                bool Rejected = false;
                try { NanaBox::MakeHcsConfiguration(InputConfig); }
                catch (std::invalid_argument const&) { Rejected = true; }
                if (!Rejected) return 54;
                Rejected = false;
                try { NanaBox::DeserializeConfiguration(NanaBox::SerializeConfiguration(InputConfig)); }
                catch (std::invalid_argument const&) { Rejected = true; }
                if (!Rejected) return 54;
            }
            auto DefaultResources = NanaBox::DeserializeConfiguration(NanaBox::SerializeConfiguration(Config));
            if (!DefaultResources.AllowMemoryOvercommit || DefaultResources.EnableDeferredCommit ||
                DefaultResources.ProcessorLimit || DefaultResources.ProcessorWeight ||
                DefaultResources.StorageIopsMaximum || DefaultResources.StorageBandwidthMaximum) return 29;
            SelfTestPhase("extended-hcs-settings");
            {
                auto Extended = Config;
                Extended.HcsSchemaMinor = 5;
                Extended.AdditionalHcsSettings = R"({"Chipset":{"UseUtc":true},"ComputeTopology":{"Memory":{"EnableColdDiscardHint":true}}})";
                auto RoundTrip = NanaBox::DeserializeConfiguration(NanaBox::SerializeConfiguration(Extended));
                auto Hcs = nlohmann::json::parse(NanaBox::MakeHcsConfiguration(RoundTrip));
                if (Hcs["SchemaVersion"]["Minor"] != 5 ||
                    Hcs["VirtualMachine"]["Chipset"]["UseUtc"] != true ||
                    Hcs["VirtualMachine"]["ComputeTopology"]["Memory"]["EnableColdDiscardHint"] != true ||
                    Hcs["VirtualMachine"]["ComputeTopology"]["Memory"]["SizeInMB"] != Config.MemorySize) return 34;
                for (auto const* Invalid : {
                    R"({"ComputeTopology":{"Memory":{"SizeInMB":4096}}})",
                    R"({"computetopology":{"Memory":{"EnableColdDiscardHint":true}}})",
                    R"({"Devices":{"NetworkAdapters":{"new":{}}}})",
                    R"({"GuestState":{"GuestStateFilePath":"other.vmgs"}})",
                    R"({"Chipset":{"UseUtc":true,"useutc":false}})", "[]"})
                {
                    Extended.AdditionalHcsSettings = Invalid;
                    bool Rejected = false;
                    try { (void)NanaBox::MakeHcsConfiguration(Extended); }
                    catch (...) { Rejected = true; }
                    if (!Rejected) return 35;
                }
                auto CheckpointConfig = Config;
                CheckpointConfig.HasCheckpointSettings = true;
                CheckpointConfig.CheckpointSettings.Enabled = false;
                CheckpointConfig.CheckpointSettings.Mode = NanaBox::CheckpointMode::Standard;
                CheckpointConfig.CheckpointSettings.FallbackToStandard = false;
                CheckpointConfig.CheckpointSettings.Automatic = true;
                CheckpointConfig.CheckpointSettings.Location = "C:\\synthetic-checkpoints";
                auto CheckpointJson = nlohmann::json::parse(NanaBox::SerializeConfiguration(CheckpointConfig));
                if (CheckpointJson.at("NanaBox").at("Version") != 5 ||
                    CheckpointJson.at("NanaBox").at("CheckpointSettings").at("Enabled") != false ||
                    CheckpointJson.at("NanaBox").at("CheckpointSettings").at("Mode") != "Standard" ||
                    CheckpointJson.at("NanaBox").at("CheckpointSettings").at("FallbackToStandard") != false ||
                    CheckpointJson.at("NanaBox").at("CheckpointSettings").at("Automatic") != true ||
                    CheckpointJson.at("NanaBox").at("CheckpointSettings").at("Location") != "C:\\synthetic-checkpoints") return 34;
                auto CheckpointRoundTrip = NanaBox::DeserializeConfiguration(CheckpointJson.dump());
                if (!CheckpointRoundTrip.HasCheckpointSettings || CheckpointRoundTrip.Version != 5 ||
                    CheckpointRoundTrip.CheckpointSettings.Enabled ||
                    CheckpointRoundTrip.CheckpointSettings.Mode != NanaBox::CheckpointMode::Standard ||
                    CheckpointRoundTrip.CheckpointSettings.FallbackToStandard ||
                    !CheckpointRoundTrip.CheckpointSettings.Automatic ||
                    CheckpointRoundTrip.CheckpointSettings.Location != "C:\\synthetic-checkpoints") return 34;
                auto CheckpointHcs = nlohmann::json::parse(NanaBox::MakeHcsConfiguration(CheckpointRoundTrip));
                if (CheckpointHcs.contains("CheckpointSettings") ||
                    CheckpointHcs.at("SchemaVersion").at("Minor") != 1) return 34;
            }
            SelfTestPhase("hcs-boot-configuration");
            {
                SelfTestPhase("uefi-default-configuration");
                auto DefaultBoot = nlohmann::json::parse(NanaBox::MakeHcsConfiguration(Config));
                if (!DefaultBoot.at("VirtualMachine").at("Chipset").contains("Uefi")) return 99;

                SelfTestPhase("linux-direct-boot-configuration");
                auto Direct = Config;
                Direct.GuestType = NanaBox::GuestType::Linux;
                Direct.HcsSchemaMinor = 1;
                Direct.SecureBoot = false;
                Direct.AdditionalHcsSettings = R"({"Chipset":{"LinuxKernelDirect":{"KernelFilePath":"C:\\kernel"}}})";
                auto DirectHcs = nlohmann::json::parse(NanaBox::MakeHcsConfiguration(Direct));
                auto const& DirectChipset = DirectHcs.at("VirtualMachine").at("Chipset");
                if (DirectHcs.at("SchemaVersion").at("Minor") < 2 || DirectChipset.contains("Uefi") ||
                    DirectChipset.at("LinuxKernelDirect").at("KernelFilePath") != "C:\\kernel") return 99;

                auto RejectDirect = [](NanaBox::VirtualMachineConfiguration const& Candidate)
                {
                    try { (void)NanaBox::MakeHcsConfiguration(Candidate); }
                    catch (std::invalid_argument const&) { return true; }
                    return false;
                };
                auto InvalidDirect = Direct;
                InvalidDirect.AdditionalHcsSettings = R"({"Chipset":{"Uefi":{},"LinuxKernelDirect":{"KernelFilePath":"C:\\kernel"}}})";
                if (!RejectDirect(InvalidDirect)) return 99;
                InvalidDirect = Direct;
                InvalidDirect.AdditionalHcsSettings = R"({"Chipset":{"LinuxKernelDirect":{"KernelFilePath":""}}})";
                if (!RejectDirect(InvalidDirect)) return 99;
                InvalidDirect = Direct;
                InvalidDirect.GuestType = NanaBox::GuestType::Windows;
                if (!RejectDirect(InvalidDirect)) return 99;
                InvalidDirect = Direct;
                InvalidDirect.SecureBoot = true;
                if (!RejectDirect(InvalidDirect)) return 99;
                InvalidDirect = Direct;
                InvalidDirect.AdditionalHcsSettings = R"({"Chipset":{"LinuxKernelDirect":{}}})";
                if (!RejectDirect(InvalidDirect)) return 99;
            }
            SelfTestPhase("plan9-share-validation");
            {
                SelfTestPhase("plan9-share-model");
                auto Shared = Config;
                NanaBox::Plan9ShareConfiguration Share;
                Share.Name = "Projects";
                Share.Path = "C:\\Projects";
                Share.ReadOnly = true;
                Share.LinuxMetadata = true;
                Share.AllowedFiles = {"file.txt"};
                Shared.Plan9Shares.push_back(Share);
                NanaBox::VirtualSmbShareConfiguration Smb;
                Smb.Name = "ReadOnlySmb";
                Smb.Path = Share.Path;
                Smb.ReadOnly = true;
                Smb.AutoMount = false;
                Smb.NoDirectmap = true;
                Smb.Options = {{"NonCacheIo",true},{"NoOplocks",true},{"SupportCloudFiles",false},
                    {"NoLocks",true},{"PseudoDirnotify",true}};
                Shared.VirtualSmbShares.push_back(Smb);
                auto RoundTrip = NanaBox::DeserializeConfiguration(NanaBox::SerializeConfiguration(Shared));
                auto Hcs = nlohmann::json::parse(NanaBox::MakeHcsConfiguration(RoundTrip));
                auto const& Device = Hcs["VirtualMachine"]["Devices"]["Plan9"]["Shares"][0];
                auto const& VirtualSmb = Hcs["VirtualMachine"]["Devices"]["VirtualSmb"];
                if (VirtualSmb["DirectFileMappingInMB"] != 2048 ||
                    VirtualSmb["Shares"][0]["Name"] != "ReadOnlySmb" ||
                    VirtualSmb["Shares"][0]["Options"]["ReadOnly"] != true ||
                    VirtualSmb["Shares"][0]["Options"]["NoDirectmap"] != true ||
                    VirtualSmb["Shares"][0].contains("AutoMount") ||
                    RoundTrip.VirtualSmbShares[0].AutoMount ||
                    !RoundTrip.VirtualSmbShares[0].NoDirectmap ||
                    RoundTrip.VirtualSmbShares[0].Options != Smb.Options) return 53;
                auto const& SmbOptions = VirtualSmb["Shares"][0]["Options"];
                if (SmbOptions.value("CacheIo",false) || SmbOptions.value("PseudoOplocks",false) ||
                    SmbOptions.value("SupportCloudFiles",true) || !SmbOptions.value("NonCacheIo",false) ||
                    !SmbOptions.value("NoOplocks",false) || !SmbOptions.value("NoLocks",false) ||
                    !SmbOptions.value("PseudoDirnotify",false)) return 53;
                for (auto const& Key : {"CacheIo","PseudoOplocks","ForceLevelIIOplocks","NoDirnotify","InvalidOption","ReadOnly"})
                {
                    auto Invalid = Shared;
                    Invalid.VirtualSmbShares[0].Options[Key] = true;
                    bool Rejected = false;
                    try { (void)NanaBox::MakeHcsConfiguration(Invalid); } catch (...) { Rejected = true; }
                    if (!Rejected) return 53;
                }
                auto DuplicateSmb = Shared;
                Smb.Name = "readonlysmb";
                DuplicateSmb.VirtualSmbShares.push_back(Smb);
                bool SmbRejected = false;
                try { NanaBox::ValidatePlan9Shares(DuplicateSmb); } catch (...) { SmbRejected = true; }
                if (!SmbRejected) return 53;
                DuplicateSmb.VirtualSmbShares[1].Name = "NanaBox.GpuExtra.0123456789abcdef";
                SmbRejected = false;
                try { NanaBox::ValidatePlan9Shares(DuplicateSmb); } catch (...) { SmbRejected = true; }
                if (!SmbRejected) return 53;
                for (auto const& Bad : {"CON.txt", "AUX", "LPT1.log", "share.", "bad*name", "bad?name", "bad|name", "bad;name"})
                {
                    auto InvalidSmb = Shared;
                    InvalidSmb.VirtualSmbShares[0].Name = Bad;
                    SmbRejected = false;
                    try { NanaBox::ValidatePlan9Shares(InvalidSmb); } catch (...) { SmbRejected = true; }
                    if (!SmbRejected) return 53;
                }
                auto Guest = NanaBox::MakePlan9GuestManifest(RoundTrip, Hcs);
                if (Hcs["SchemaVersion"]["Minor"] != 2 || Device["Flags"] != 133 ||
                    Device["AccessName"] != "Projects" || Device["AllowedFiles"][0] != "file.txt" ||
                    Guest.size() != 1 || Guest[0]["Name"] != "Projects" || Guest[0]["Port"] != 50001 ||
                    Guest[0]["ReadOnly"] != true || Guest[0]["AutoMount"] != true || Guest[0].contains("Path"))
                    return 40;
                for (auto const& Bad : {"..", "a/b", "a,b", "Projects:"})
                {
                    Shared.Plan9Shares[0].Name = Bad;
                    bool Rejected = false;
                    try { NanaBox::ValidatePlan9Shares(Shared); } catch (...) { Rejected = true; }
                    if (!Rejected) return 41;
                }
                Shared.Plan9Shares[0].Name = "Projects";
                Shared.Plan9Shares.push_back(Shared.Plan9Shares[0]);
                Shared.Plan9Shares[1].Name = "projects";
                bool Rejected = false;
                try { NanaBox::ValidatePlan9Shares(Shared); } catch (...) { Rejected = true; }
                if (!Rejected) return 42;
            }
            SelfTestPhase("plan9-share-reconciliation");
            {
                NanaBox::Plan9ShareConfiguration Old, New, Added;
                Old.Name = "Old"; Old.Path = "C:\\Old";
                New = Old; New.Path = "C:\\New";
                Added.Name = "Added"; Added.Path = "C:\\Added";
                auto Equal = [](auto const& A, auto const& B)
                { return NanaBox::MakeHcsPlan9Share(A) == NanaBox::MakeHcsPlan9Share(B); };
                auto Remove = NanaBox::MakeHcsPlan9Modification(Old, false);
                auto Add = NanaBox::MakeHcsPlan9Modification(New, true);
                if (Remove["RequestType"] != "Remove" || Remove["Settings"].contains("Path") ||
                    Add["ResourcePath"] != "VirtualMachine/Devices/Plan9/Shares" ||
                    Add["RequestType"] != "Add" || !Add["Settings"].contains("Path")) return 43;
                for (unsigned Mode = 0; Mode < 4; ++Mode)
                {
                    unsigned Prepares = 0, Removes = 0, Adds = 0, Reports = 0;
                    auto Actual = NanaBox::ReconcilePlan9Shares(
                        std::vector<NanaBox::Plan9ShareConfiguration>{Old},
                        std::vector<NanaBox::Plan9ShareConfiguration>{New, Added},
                        NanaBox::EqualPlan9ShareName, Equal,
                        [&](auto const&) { ++Prepares; if (Mode == 1) throw std::runtime_error("busy"); },
                        [&](auto const&) { ++Removes; if (Mode == 2) throw std::runtime_error("remove"); },
                        [&](auto const& Share)
                        { ++Adds; if (Mode == 3 && Share.Path == New.Path) throw std::runtime_error("add"); },
                        [&](auto const&, char const*) { ++Reports; });
                    if (Actual.size() != 2 || Actual[1].Name != Added.Name ||
                        Actual[0].Path != (Mode ? Old.Path : New.Path) ||
                        Prepares != 1 || Removes != (Mode == 1 ? 0u : 1u) ||
                        Adds != (Mode == 3 ? 3u : (Mode ? 1u : 2u)) || Reports != (Mode ? 1u : 0u)) return 44;
                }
            }
            SelfTestPhase("smb-share-reconciliation");
            {
                SelfTestPhase("smb-share-model");
                NanaBox::VirtualSmbShareConfiguration Old, Changed, Added, Removed;
                Old.Name = "Projects"; Old.Path = "C:\\Projects";
                Changed = Old; Changed.AutoMount = false;
                Added.Name = "Extra"; Added.Path = "C:\\Extra";
                Removed.Name = "Retained"; Removed.Path = "C:\\Retained";
                auto Same = [](auto const& A, auto const& B)
                { return NanaBox::MakeHcsVirtualSmbShare(A) == NanaBox::MakeHcsVirtualSmbShare(B); };
                auto Request = NanaBox::MakeHcsVirtualSmbAddition(Added);
                if (Request.at("ResourcePath") != "VirtualMachine/Devices/VirtualSmb/Shares" ||
                    Request.at("RequestType") != "Add" || Request["Settings"].contains("AutoMount")) return 53;
                for (unsigned Mode = 0; Mode < 3; ++Mode)
                {
                    auto New = Changed;
                    if (Mode == 2) New.ReadOnly = true;
                    unsigned Adds = 0, Reports = 0;
                    auto Actual = NanaBox::ReconcileVirtualSmbAdditions(
                        std::vector<NanaBox::VirtualSmbShareConfiguration>{Old, Removed},
                        std::vector<NanaBox::VirtualSmbShareConfiguration>{New, Added},
                        NanaBox::EqualVirtualSmbShareName, Same,
                        [&](auto const&) { ++Adds; if (Mode == 1) throw std::runtime_error("add failed"); },
                        [&](auto const&, char const*) { ++Reports; });
                    if (Actual.size() != (Mode == 1 ? 2u : 3u) || Adds != 1 ||
                        Reports != (Mode ? 2u : 1u) || Actual[0].AutoMount != (Mode == 2) ||
                        Actual[0].ReadOnly || Actual[1].Name != Removed.Name) return 53;
                }
                unsigned Adds = 0, Limits = 0;
                auto Actual = NanaBox::ReconcileVirtualSmbAdditions(
                    std::vector<NanaBox::VirtualSmbShareConfiguration>{Old, Removed},
                    std::vector<NanaBox::VirtualSmbShareConfiguration>{Changed, Added},
                    NanaBox::EqualVirtualSmbShareName, Same,
                    [&](auto const&) { ++Adds; },
                    [&](auto const&, char const* Action) { if (std::string_view(Action) == "Limit") ++Limits; },
                    2);
                if (Actual.size() != 2 || Adds || Limits != 1 || Actual[0].AutoMount) return 53;
            }
            SelfTestPhase("extended-configuration-model");
            Config.ProcessorLimit = 75000;
            Config.ProcessorWeight = 250;
            Config.EnableDeferredCommit = true;
            Config.StorageIopsMaximum = 1000;
            Config.StorageBandwidthMaximum = 10485760;
            NanaBox::NetworkAdapterConfiguration Adapter;
            Adapter.Connected = true;
            Adapter.NetworkId = "85c8668e-36fe-447f-aae0-ba159a0142a7";
            Adapter.FirewallCreatorId = "06b34f94-82ae-4ad9-9f35-3a2a7da8508c";
            Config.NetworkAdapters.push_back(Adapter);
            Config.Gpu.AssignmentMode = NanaBox::GpuAssignmentMode::List;
            Config.Gpu.SelectedDevices["test-device"] = 65535;
            Config.VideoMonitor.EnableDpiScalingValueOverride = true;
            Config.VideoMonitor.OverriddenDpiScalingValue = 175;
            Config.VideoMonitor.EnableContentResizing = false;
            Config.VideoMonitor.ShowFullScreenModeConnectionBar = false;
            auto Loaded = NanaBox::DeserializeConfiguration(NanaBox::SerializeConfiguration(Config));
            if (Loaded.ProcessorLimit != 75000 || Loaded.ProcessorWeight != 250 ||
                !Loaded.AllowMemoryOvercommit || !Loaded.EnableDeferredCommit ||
                Loaded.StorageIopsMaximum != 1000 || Loaded.StorageBandwidthMaximum != 10485760) return 30;
            auto Hcs = nlohmann::json::parse(NanaBox::MakeHcsConfiguration(Loaded));
            auto const& Vm = Hcs.at("VirtualMachine");
            if (Vm.at("ComputeTopology").at("Processor").at("Limit") != 75000 ||
                Vm.at("ComputeTopology").at("Processor").at("Weight") != 250 ||
                Vm.at("ComputeTopology").at("Memory").at("EnableDeferredCommit") != true ||
                Vm.at("StorageQoS").at("IopsMaximum") != 1000 ||
                Vm.at("StorageQoS").at("BandwidthMaximum") != 10485760) return 31;
            SelfTestPhase("configuration-invalid-inputs");
            for (auto const& Invalid : {nlohmann::json{{"ProcessorLimit", 100001}},
                nlohmann::json{{"ProcessorWeight", -1}}, nlohmann::json{{"StorageIopsMaximum", 1.5}},
                nlohmann::json{{"AllowMemoryOvercommit", "true"}},
                nlohmann::json{{"AllowMemoryOvercommit", false}, {"EnableDeferredCommit", true}}})
            {
                auto Bad = nlohmann::json::parse(NanaBox::SerializeConfiguration(Config));
                Bad["NanaBox"].update(Invalid);
                bool Rejected = false;
                try { NanaBox::DeserializeConfiguration(Bad.dump()); }
                catch (...) { Rejected = true; }
                if (!Rejected) return 32;
            }
            if (!Loaded.VideoMonitor.EnableDpiScalingValueOverride || Loaded.VideoMonitor.OverriddenDpiScalingValue != 175 ||
                Loaded.VideoMonitor.EnableContentResizing || Loaded.VideoMonitor.ShowFullScreenModeConnectionBar ||
                NanaBox::EffectiveDisplayScale(Loaded.VideoMonitor, 150, false) != 175) return 26;
            Loaded.VideoMonitor.DisableBasicSessionDpiScaling = true;
            if (NanaBox::EffectiveDisplayScale(Loaded.VideoMonitor, 150, true) != 100) return 27;
            if (Loaded.NetworkAdapters.size() != 1 ||
                Loaded.NetworkAdapters[0].NetworkId != Adapter.NetworkId ||
                Loaded.NetworkAdapters[0].FirewallCreatorId != Adapter.FirewallCreatorId ||
                Loaded.Gpu.SelectedDevices.at("test-device") != 65535) return 1;
            auto Request = NanaBox::MakeHcsGpuModification(Loaded.Gpu);
            if (Request["Settings"]["AssignmentMode"] != "List" ||
                Request["Settings"]["AssignmentRequest"]["test-device"] != 65535) return 2;
            Loaded.Gpu.AssignmentMode = NanaBox::GpuAssignmentMode::Mirror;
            if (NanaBox::MakeHcsGpuModification(Loaded.Gpu)["Settings"]["AssignmentMode"] != "Mirror") return 3;
            wchar_t Temp[MAX_PATH + 1]{};
            DWORD Length = ::GetTempPathW(ARRAYSIZE(Temp), Temp);
            if (!Length || Length >= ARRAYSIZE(Temp)) return 5;
            GUID Id{};
            winrt::check_hresult(::CoCreateGuid(&Id));
            std::wstring File = std::wstring(Temp) + ::FromGuid(Id).c_str() + L".7b";
            auto Cleanup = Mile::ScopeExitTaskHandler([&]() { ::DeleteFileW(File.c_str()); });
            std::string Original = NanaBox::SerializeConfiguration(Config);
            SelfTestPhase("configuration-file-persistence");
            ::WriteAllTextToUtf8TextFile(File, Original);
            auto Expected = ::ReadAllTextFromUtf8TextFile(File);
            Config.Name = "Updated";
            auto Updated = NanaBox::SerializeConfiguration(Config);
            ::WriteAllTextToUtf8TextFile(File, Updated, &Expected);
            bool Conflict = false;
            try { ::WriteAllTextToUtf8TextFile(File, Original, &Expected); }
            catch (winrt::hresult_error const& Error)
            {
                Conflict = Error.code() == HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH);
            }
            if (!Conflict || NanaBox::DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(File)).Name != "Updated") return 6;
            // A reader that disallows deletion must leave the previous file intact.
            winrt::file_handle Reader(::CreateFileW(File.c_str(), GENERIC_READ, FILE_SHARE_READ,
                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr));
            if (!Reader) return 7;
            bool Rejected = false;
            try { ::WriteAllTextToUtf8TextFile(File, Original); }
            catch (winrt::hresult_error const&) { Rejected = true; }
            Reader.close();
            if (!Rejected || NanaBox::DeserializeConfiguration(::ReadAllTextFromUtf8TextFile(File)).Name != "Updated") return 8;
            // Exercise the production reconciliation algorithm without modifying the host.
            auto Before = Adapter;
            Before.EndpointId = "a";
            auto Renamed = Before;
            Renamed.Name = "LAN1 - Local network";
            unsigned RenameDeviceChanges = 0;
            auto RenamedResult = NanaBox::ReconcileNetworkAdapters(
                std::vector{Before}, std::vector{Renamed},
                [&](auto&) { ++RenameDeviceChanges; }, [&](auto&) { ++RenameDeviceChanges; },
                [](auto const&, char const*) {});
            auto NameConfig = Config;
            NameConfig.NetworkAdapters = {Renamed};
            auto RoundTripName = NanaBox::DeserializeConfiguration(
                NanaBox::SerializeConfiguration(NameConfig)).NetworkAdapters.at(0);
            if (RenameDeviceChanges || RenamedResult.size() != 1 ||
                RenamedResult[0].Name != Renamed.Name || RoundTripName.Name != Renamed.Name ||
                RenamedResult[0].EndpointId != Before.EndpointId ||
                RenamedResult[0].MacAddress != Before.MacAddress ||
                RenamedResult[0].Connected != Before.Connected) return 96;
            auto After = Before;
            After.MacAddress = "00-15-5D-12-34-56";
            unsigned Adds = 0, Errors = 0;
            auto Report = [&](auto const&, char const*) { ++Errors; };
            auto Add = [&](auto& Value) { ++Adds; Value.Connected = true; };
            auto FailedRemoval = [&](auto&) { throw std::runtime_error("HCS removal failed"); };
            auto Result = NanaBox::ReconcileNetworkAdapters(
                std::vector{Before}, std::vector{After}, FailedRemoval, Add, Report);
            if (Adds || Errors != 1 || Result.size() != 1 ||
                !Result[0].Connected || Result[0].MacAddress != Before.MacAddress) return 19;
            auto FailedCleanup = [&](auto& Value) { Value.Connected = false; throw std::runtime_error("HCN deletion failed"); };
            Result = NanaBox::ReconcileNetworkAdapters(
                std::vector{Before}, std::vector{After}, FailedCleanup, Add, Report);
            if (Adds || Errors != 2 || Result.size() != 1 || Result[0].Connected) return 20;
            auto Remove = [](auto& Value) { Value.Connected = false; };
            Result = NanaBox::ReconcileNetworkAdapters(
                std::vector{Before}, std::vector{After}, Remove, Add, Report);
            if (Adds != 1 || Errors != 2 || Result.size() != 1 ||
                !Result[0].Connected || Result[0].MacAddress != After.MacAddress) return 21;
            auto FailedAdd = [](auto&) { throw std::runtime_error("HCS attachment failed"); };
            Result = NanaBox::ReconcileNetworkAdapters(
                std::vector{Before}, std::vector{After}, Remove, FailedAdd, Report);
            if (Errors != 3 || Result.size() != 1 || Result[0].Connected) return 22;
            auto DifferentNetwork = Before;
            DifferentNetwork.NetworkId = "different";
            if (NanaBox::SameNetworkAdapter(Before, DifferentNetwork)) return 23;
            {
                SelfTestPhase("network-port-settings");
                NanaBox::NetworkPortConfiguration Port;
                Port.Configured = true; Port.AllowMacSpoofing = true; Port.AllowDhcpServer = false;
                Port.RouterGuard = true; Port.VlanId = 4094; Port.MinimumBandwidth = 1000000;
                Port.MaximumBandwidth = 2000000; Port.PortMirroring = "Destination";
                Port.AllowTeaming = true; Port.VmqEnabled = false; Port.IpsecOffloadMaximumSecurityAssociation = 4096;
                if (!NanaBox::SameNetworkPortSettings(Port, NanaBox::ToNetworkPortSettings(NanaBox::FromNetworkPortSettings(Port)))) return 75;
                for (auto Bits : {0ULL, 1ULL, 999999ULL, 1000000ULL, 1234567ULL, static_cast<unsigned long long>(INT64_MAX)})
                    if (NanaBox::ParseNetworkBandwidth(NanaBox::NetworkBandwidthText(Bits)) != Bits) return 75;
                for (auto const& Text : {L"-1", L"1e3", L"1.0000001", L"9223372036855", L"9223372036854.775808", L""})
                {
                    bool Invalid = false; try { (void)NanaBox::ParseNetworkBandwidth(Text); } catch (...) { Invalid = true; }
                    if (!Invalid) return 75;
                }
                for (auto const& Bad : {nlohmann::json{{"AllowMacSpoofing", "true"}}, nlohmann::json{{"VlanId", -1}},
                    nlohmann::json{{"VlanId", 4294967296ULL}}, nlohmann::json{{"MinimumBandwidth", -1}},
                    nlohmann::json{{"MinimumBandwidth", 2}, {"MaximumBandwidth", 1}}, nlohmann::json{{"PortMirroring", "invalid"}},
                    nlohmann::json{{"IpsecOffloadMaximumSecurityAssociation", 4097}}, nlohmann::json{{"UnknownPolicy", true}}})
                {
                    bool Invalid = false; try { (void)NanaBox::ToNetworkPortSettings(Bad); } catch (...) { Invalid = true; }
                    if (!Invalid) return 75;
                }
                auto Secured = Before; Secured.PortSettings = Port;
                if (NanaBox::SameNetworkAdapter(Before, Secured)) return 75;
                auto SecuredConfig = Config; SecuredConfig.Version = 1; SecuredConfig.NetworkAdapters = {Secured};
                auto Reloaded = NanaBox::DeserializeConfiguration(NanaBox::SerializeConfiguration(SecuredConfig));
                if (Reloaded.Version != 3 || !NanaBox::SameNetworkPortSettings(Port, Reloaded.NetworkAdapters.at(0).PortSettings)) return 75;
                if (NanaBox::FromNetworkAdapterConfiguration(Before).contains("PortSettings")) return 75;
            }
            {
                auto Invalid = [](auto&& Action)
                {
                    try { Action(); }
                    catch (...) { return true; }
                    return false;
                };
                SelfTestPhase("network-mac-configuration");
                auto Dynamic = Before;
                Dynamic.MacAddressMode = "Dynamic";
                Dynamic.MacAddress = "00-15-5D-12-34-56";
                if (!NanaBox::UsesDynamicMacAddress(Dynamic) ||
                    !NanaBox::RequestedEndpointMacAddress(Dynamic).empty() ||
                    NanaBox::RequestedEndpointMacAddress(Dynamic, true) != "00-15-5D-12-34-56") return 97;

                auto Static = Before;
                Static.MacAddressMode = "Static";
                Static.MacAddress = "00:15:5d:12:34:56";
                if (NanaBox::UsesDynamicMacAddress(Static) ||
                    NanaBox::RequestedEndpointMacAddress(Static) != "00-15-5D-12-34-56" ||
                    NanaBox::NormalizeNetworkMacAddress("00155d123456") != "00-15-5D-12-34-56" ||
                    NanaBox::NormalizeNetworkMacAddress("00-15-5d-12-34-56") != "00-15-5D-12-34-56") return 97;

                auto LegacyFixed = Before;
                LegacyFixed.MacAddressMode.clear();
                LegacyFixed.MacAddress = "00:15:5d:12:34:56";
                auto LegacyDynamic = LegacyFixed;
                LegacyDynamic.MacAddress.clear();
                if (NanaBox::UsesDynamicMacAddress(LegacyFixed) ||
                    NanaBox::RequestedEndpointMacAddress(LegacyFixed) != LegacyFixed.MacAddress ||
                    !NanaBox::RequestedEndpointMacAddress(LegacyDynamic).empty() ||
                    !NanaBox::UsesDynamicMacAddress(LegacyDynamic)) return 97;

                auto BadMode = Before;
                BadMode.MacAddressMode = "Automatic";
                if (!Invalid([&] { NanaBox::ValidateNetworkMacConfiguration(BadMode); })) return 97;
                auto JsonAdapter = NanaBox::FromNetworkAdapterConfiguration(Before);
                JsonAdapter["MacAddressMode"] = 7;
                if (!Invalid([&] { (void)NanaBox::ToNetworkAdapterConfiguration(JsonAdapter); })) return 97;
                JsonAdapter["MacAddressMode"] = "";
                if (!Invalid([&] { (void)NanaBox::ToNetworkAdapterConfiguration(JsonAdapter); })) return 97;

                for (auto const& BadMac : {std::string("01-00-5E-00-00-01"), std::string("00-00-00-00-00-00"),
                    std::string("GG-15-5D-12-34-56"), std::string("00-15:5D-12-34-56")})
                {
                    auto Bad = Static;
                    Bad.MacAddress = BadMac;
                    if (!Invalid([&] { NanaBox::ValidateNetworkMacConfiguration(Bad); }) ||
                        !Invalid([&] { (void)NanaBox::RequestedEndpointMacAddress(Bad); })) return 97;
                }

                for (std::uint32_t Version : {1u, 2u, 3u})
                {
                    auto LegacyConfig = Config;
                    LegacyConfig.Version = Version;
                    LegacyConfig.NetworkAdapters = {LegacyDynamic};
                    auto Text = NanaBox::SerializeConfiguration(LegacyConfig);
                    auto Serialized = nlohmann::json::parse(Text);
                    if (Serialized["NanaBox"]["Version"] != Version ||
                        NanaBox::DeserializeConfiguration(Text).Version != Version) return 97;
                }
                auto MacConfig = Config;
                MacConfig.Version = 1;
                MacConfig.NetworkAdapters = {Static};
                auto MacText = NanaBox::SerializeConfiguration(MacConfig);
                auto MacJson = nlohmann::json::parse(MacText);
                auto MacRoundTrip = NanaBox::DeserializeConfiguration(MacText);
                if (MacJson["NanaBox"]["Version"] != 4 || MacRoundTrip.Version != 4 ||
                    MacRoundTrip.NetworkAdapters.size() != 1 ||
                    MacRoundTrip.NetworkAdapters[0].MacAddressMode != "Static" ||
                    NanaBox::RequestedEndpointMacAddress(MacRoundTrip.NetworkAdapters[0]) != "00-15-5D-12-34-56") return 97;
                MacJson["NanaBox"]["Version"] = 6;
                if (!Invalid([&] { (void)NanaBox::DeserializeConfiguration(MacJson.dump()); })) return 97;

                auto ActualDynamic = Before;
                ActualDynamic.EndpointId = "dynamic-mac-self-test";
                ActualDynamic.MacAddressMode = "Dynamic";
                ActualDynamic.MacAddress = "00-15-5D-11-22-33";
                auto DesiredDynamic = ActualDynamic;
                DesiredDynamic.MacAddress = "00-15-5D-44-55-66";
                unsigned DeviceChanges = 0;
                auto DynamicResult = NanaBox::ReconcileNetworkAdapters(
                    std::vector{ActualDynamic}, std::vector{DesiredDynamic},
                    [&](auto&) { ++DeviceChanges; }, [&](auto&) { ++DeviceChanges; },
                    [](auto const&, char const*) {});
                if (!NanaBox::SameNetworkAdapter(ActualDynamic, DesiredDynamic) || DeviceChanges ||
                    DynamicResult.size() != 1 || DynamicResult[0].MacAddress != ActualDynamic.MacAddress) return 97;
            }

            {
                auto Invalid = [](auto&& Action)
                {
                    try { Action(); }
                    catch (...) { return true; }
                    return false;
                };
                using NanaBox::CheckpointTreeEntry;
                auto Entry = [](std::string Id, std::string ParentId, std::string Name,
                    std::string Created, std::string Mode = "Standard")
                {
                    return CheckpointTreeEntry{std::move(Id), std::move(ParentId),
                        std::move(Name), std::move(Created), std::move(Mode)};
                };
                constexpr auto A = "aaaaaaaa-aaaa-4aaa-8aaa-aaaaaaaaaaaa";
                constexpr auto B = "bbbbbbbb-bbbb-4bbb-8bbb-bbbbbbbbbbbb";
                constexpr auto C = "cccccccc-cccc-4ccc-8ccc-cccccccccccc";
                constexpr auto D = "dddddddd-dddd-4ddd-8ddd-dddddddddddd";
                constexpr auto E = "eeeeeeee-eeee-4eee-8eee-eeeeeeeeeeee";
                constexpr auto F = "ffffffff-ffff-4fff-8fff-ffffffffffff";
                auto Tree = NanaBox::BuildCheckpointTree({
                    Entry(A, "", "root-a", "2026-01-01"),
                    Entry(B, A, "branch-a1", "2026-01-02"),
                    Entry(C, A, "branch-a2", "2026-01-03"),
                    Entry(D, B, "leaf-a1", "2026-01-04"),
                    Entry(E, "", "root-b", "2026-01-05", "Production"),
                    Entry(F, E, "leaf-b", "2026-01-06")}, D);
                if (Tree.Entries.size() != 6 || Tree.Roots.size() != 2 ||
                    Tree.Children.at(A).size() != 2 || Tree.Children.at(B).size() != 1 ||
                    Tree.Children.at(E).size() != 1 || Tree.CurrentParentId != D ||
                    Tree.Entries.at(E).Mode != "Production") return 98;

                auto Normalized = NanaBox::BuildCheckpointTree({
                    Entry("{BBBBBBBB-BBBB-4BBB-8BBB-BBBBBBBBBBBB}",
                        "{AAAAAAAA-AAAA-4AAA-8AAA-AAAAAAAAAAAA}", "child", "1"),
                    Entry("AAAAAAAA-AAAA-4AAA-8AAA-AAAAAAAAAAAA", "", "root", "0")},
                    "{BBBBBBBB-BBBB-4BBB-8BBB-BBBBBBBBBBBB}");
                if (!Normalized.Entries.count(B) || !Normalized.Entries.at(B).ParentId.size() ||
                    Normalized.Entries.at(B).ParentId != A || Normalized.CurrentParentId != B) return 98;

                auto RejectTree = [&](std::vector<CheckpointTreeEntry> Entries)
                {
                    return Invalid([&] { (void)NanaBox::BuildCheckpointTree(Entries); });
                };
                if (!RejectTree({Entry(A, "", "one", "1"),
                        Entry("{AAAAAAAA-AAAA-4AAA-8AAA-AAAAAAAAAAAA}", "", "duplicate", "2")}) ||
                    !RejectTree({Entry(A, A, "self", "1")}) ||
                    !RejectTree({Entry(A, B, "dangling", "1")}) ||
                    !RejectTree({Entry(A, B, "cycle-a", "1"), Entry(B, A, "cycle-b", "2")}) ||
                    !Invalid([&] { (void)NanaBox::BuildCheckpointTree({Entry(A, "", "root", "1")}, B); })) return 98;

                auto SingleRemoval = NanaBox::PlanCheckpointRemoval(Tree, B, false);
                auto SingleTree = NanaBox::BuildCheckpointTree(SingleRemoval.Remaining, SingleRemoval.CurrentParentId);
                if (SingleRemoval.Removed.size() != 1 || SingleRemoval.Removed[0] != B ||
                    SingleTree.Entries.size() != 5 || SingleTree.Entries.at(D).ParentId != A ||
                    SingleRemoval.CurrentParentId != D || SingleTree.Entries.count(C) != 1 ||
                    SingleTree.Entries.count(E) != 1 || SingleTree.Entries.count(F) != 1) return 98;
                auto SubtreeRemoval = NanaBox::PlanCheckpointRemoval(Tree, B, true);
                auto Subtree = NanaBox::BuildCheckpointTree(SubtreeRemoval.Remaining, SubtreeRemoval.CurrentParentId);
                if (SubtreeRemoval.Removed.size() != 2 || Subtree.Entries.size() != 4 ||
                    Subtree.Entries.count(B) || Subtree.Entries.count(D) ||
                    Subtree.Entries.count(C) != 1 || Subtree.Entries.count(E) != 1 ||
                    Subtree.Entries.count(F) != 1 || SubtreeRemoval.CurrentParentId != A) return 98;
                auto RemoveCurrentSingle = NanaBox::PlanCheckpointRemoval(Tree, D, false);
                if (RemoveCurrentSingle.CurrentParentId != B ||
                    NanaBox::BuildCheckpointTree(RemoveCurrentSingle.Remaining, RemoveCurrentSingle.CurrentParentId)
                        .Entries.size() != 5 ||
                    !Invalid([&] { (void)NanaBox::PlanCheckpointRemoval(Tree, "not-present", false); })) return 98;

                auto Parsed = NanaBox::ParseCheckpointTreeEntries(nlohmann::json::array({
                    {{"Id", A}, {"ParentId", ""}, {"Name", "root"}, {"CreatedUtc", "now"}, {"Mode", "Standard"}},
                    {{"Id", B}, {"ParentId", A}, {"Name", "child"}, {"CreatedUtc", "later"}, {"Mode", "Production"}}}));
                if (Parsed.size() != 2 || Parsed[1].Mode != "Production" ||
                    !Invalid([&] { (void)NanaBox::ParseCheckpointTreeEntries(nlohmann::json::object()); }) ||
                    !Invalid([&] { (void)NanaBox::ParseCheckpointTreeEntries(nlohmann::json::array({{{"Id", 7}}})); }) ||
                    !Invalid([&] { (void)NanaBox::ParseCheckpointTreeEntries(nlohmann::json::array({
                        {{"Id", A}, {"Mode", "Automatic"}}})); }) ||
                    !Invalid([&] { (void)NanaBox::ParseCheckpointTreeEntries(nlohmann::json::array({
                        {{"Id", A}, {"ParentId", 3}}})); })) return 98;

                SelfTestPhase("checkpoint-policy-and-tree");
                using NanaBox::CheckpointMode;
                using NanaBox::CheckpointPolicy;
                using NanaBox::CheckpointCaptureCapabilities;
                auto StoppedStandard = CheckpointPolicy{};
                StoppedStandard.Mode = CheckpointMode::Standard;
                auto Plan = NanaBox::PlanCheckpointCapture(StoppedStandard, false, {});
                if (Plan.ActualMode != CheckpointMode::Standard || Plan.CaptureMemory || Plan.QuiesceGuest) return 98;
                auto StoppedProduction = CheckpointPolicy{};
                StoppedProduction.Mode = CheckpointMode::Production;
                Plan = NanaBox::PlanCheckpointCapture(StoppedProduction, false, {});
                if (Plan.ActualMode != CheckpointMode::Production || Plan.CaptureMemory || Plan.QuiesceGuest) return 98;

                auto RunningStandard = StoppedStandard;
                if (!Invalid([&] { (void)NanaBox::PlanCheckpointCapture(RunningStandard, true, {}); })) return 98;
                Plan = NanaBox::PlanCheckpointCapture(RunningStandard, true, {true, false});
                if (Plan.ActualMode != CheckpointMode::Standard || !Plan.CaptureMemory || Plan.QuiesceGuest) return 98;

                Plan = NanaBox::PlanCheckpointCapture(StoppedProduction, true, {false, true});
                if (Plan.ActualMode != CheckpointMode::Production || Plan.CaptureMemory || !Plan.QuiesceGuest) return 98;
                auto Fallback = StoppedProduction;
                Fallback.FallbackToStandard = true;
                Plan = NanaBox::PlanCheckpointCapture(Fallback, true, {true, false});
                if (Plan.RequestedMode != CheckpointMode::Production || Plan.ActualMode != CheckpointMode::Standard ||
                    !Plan.FellBackToStandard || !Plan.CaptureMemory || Plan.QuiesceGuest) return 98;
                Fallback.FallbackToStandard = false;
                if (!Invalid([&] { (void)NanaBox::PlanCheckpointCapture(Fallback, true, {true, false}); }) ||
                    !Invalid([&] { (void)NanaBox::PlanCheckpointCapture(Fallback, true, {false, false}); })) return 98;
                auto Disabled = RunningStandard;
                Disabled.Enabled = false;
                if (!Invalid([&] { (void)NanaBox::PlanCheckpointCapture(Disabled, false, {}); })) return 98;

                if (!Invalid([&] { (void)NanaBox::ParseCheckpointPolicy(nlohmann::json::array()); }) ||
                    !Invalid([&] { (void)NanaBox::ParseCheckpointPolicy({{"Mode", 1}}); }) ||
                    !Invalid([&] { (void)NanaBox::ParseCheckpointPolicy({{"Mode", "Unknown"}}); }) ||
                    !Invalid([&] { (void)NanaBox::ParseCheckpointPolicy({{"Enabled", "yes"}}); })) return 98;
            }

            SelfTestPhase("network-identity-and-stop-model");
            if (!NanaBox::IsEndpointOwnedBy(LR"({"Owner":"SelfTest"})", "SelfTest") ||
                NanaBox::IsEndpointOwnedBy(LR"({"Owner":"Another"})", "SelfTest") ||
                NanaBox::IsEndpointOwnedBy(LR"({})", "SelfTest")) return 24;
            std::vector Duplicate{Before, Before};
            bool RejectedDuplicate = false;
            auto EndpointKey = winrt::to_string(::FromGuid(winrt::guid("85c8668e-36fe-447f-aae0-ba159a0142a7")));
            for (auto& Value : Duplicate) Value.EndpointId = EndpointKey;
            try { NanaBox::NormalizeNetworkAdapterIds(Duplicate); }
            catch (winrt::hresult_error const&) { RejectedDuplicate = true; }
            if (!RejectedDuplicate) return 25;
            SelfTestPhase("power-stop-state-machine");
            for (bool Pending : {false, true})
            for (bool Restarting : {false, true})
            for (bool Restart : {false, true})
            for (bool Fail : {false, true})
            {
                bool P = Pending, R = Restarting, Caught = false;
                unsigned Calls = 0;
                try
                {
                    NanaBox::RequestVmStop(Restart, P, R, [&]()
                    {
                        ++Calls;
                        if (Fail) throw std::runtime_error("Injected stop failure");
                    });
                }
                catch (std::runtime_error const&) { Caught = true; }
                if (Calls != 1 || Caught != Fail || P != (Fail ? Pending : true) ||
                    R != (Fail ? Restarting : Restart)) return 28;
            }
            SelfTestPhase("power-save-transaction");
            // Fault injection covers every forward operation in the save transaction.
            for (auto InitiallyPaused : {false, true})
            for (int Fail = 0; Fail <= 7; ++Fail)
            {
                bool Paused = InitiallyPaused, Gpu = true, Network = true;
                bool Saved = false, Published = false, Terminated = false;
                int Step = 0, RecoveryFailures = 0;
                auto Inject = [&]() { if (++Step == Fail) throw std::runtime_error("Injected power failure"); };
                NanaBox::SaveStateOperations Ops;
                Ops.ResumeVm = [&]() { Inject(); Paused = false; };
                Ops.PauseVm = [&]() { Inject(); Paused = true; };
                Ops.DetachNetwork = [&]() { Inject(); Network = false; };
                Ops.RestoreNetwork = [&]() { Network = true; };
                Ops.DisableGpu = [&]() { Inject(); Gpu = false; };
                Ops.RestoreGpu = [&]() { Gpu = true; };
                Ops.Save = [&]() { Inject(); Saved = true; };
                Ops.Publish = [&]() { Inject(); Published = true; };
                Ops.Unpublish = [&]() { Published = false; };
                Ops.RemoveSave = [&]() { Saved = false; };
                Ops.Terminate = [&]() { Inject(); Terminated = true; };
                Ops.RollbackError = [&](char const*) { ++RecoveryFailures; };
                try { NanaBox::SaveStateTransaction(InitiallyPaused, true, true, Ops); }
                catch (std::runtime_error const&)
                {
                    if (Paused != InitiallyPaused || !Gpu || !Network || Saved || Published ||
                        Terminated || RecoveryFailures) return 26;
                    continue;
                }
                if (!Paused || Gpu || Network || !Saved || !Published || !Terminated) return 27;
            }
            {
                SelfTestPhase("workspace-catalog");
                namespace Catalog = NanaBox::WorkspaceCatalog;
                namespace History = NanaBox::WorkspaceHistory;
                GUID WorkspaceId{};
                winrt::check_hresult(::CoCreateGuid(&WorkspaceId));
                auto Token = std::wstring(::FromGuid(WorkspaceId).c_str());
                auto WorkspaceTemp = std::filesystem::temp_directory_path();
                while (WorkspaceTemp != WorkspaceTemp.root_path() && WorkspaceTemp.filename().empty()) WorkspaceTemp = WorkspaceTemp.parent_path();
                auto Root = WorkspaceTemp / (L"NanaBox-WorkspaceTest-" + Token);
                if (Root.parent_path() != WorkspaceTemp || !std::filesystem::create_directory(Root))
                    throw winrt::hresult_error(E_FAIL, L"Cannot create an isolated workspace test directory.");
                auto Key = L"Software\\NanaBox\\WorkspaceHistoryTests\\" + Token;
                auto WorkspaceCleanup = Mile::ScopeExitTaskHandler([&]()
                {
                    ::RegDeleteTreeW(HKEY_CURRENT_USER, Key.c_str());
                    std::error_code Error;
                    std::filesystem::remove_all(Root, Error);
                });
                auto Nested = Root / L"Nested";
                std::filesystem::create_directory(Nested);
                auto First = Root / L"First.7b", Second = Nested / L"Second.7B";
                ::WriteAllTextToUtf8TextFile(First.wstring(), "{}");
                ::WriteAllTextToUtf8TextFile(Second.wstring(), "{}");
                ::WriteAllTextToUtf8TextFile((Root / L"Ignored.txt").wstring(), "not a VM configuration");
                auto Require = [](bool Value, wchar_t const* Message)
                {
                    if (!Value) throw winrt::hresult_error(E_FAIL, Message);
                };
                auto Found = Catalog::Discover(Root.wstring());
                Require(Found.Paths.size() == 2 && !Found.Unavailable && !Found.Incomplete,
                    L"Workspace discovery did not find nested configurations.");
                auto Limited = Catalog::Discover(Root.wstring(), 1);
                Require(Limited.Paths.size() == 1 && Limited.Incomplete,
                    L"Workspace file limits were not reported.");
                auto Bounded = Catalog::Discover(Root.wstring(), 500, 1);
                Require(Bounded.Incomplete, L"Workspace scan limits were not reported.");
                Require(Catalog::Discover((Root / L"Missing").wstring()).Unavailable,
                    L"An unavailable workspace was reported as empty.");
                Catalog::Add(Root.wstring(), Key);
                Catalog::Add((Root / L".").wstring(), Key);
                Require(Catalog::Read(Key).size() == 1, L"Workspace registration did not deduplicate paths.");
                History::Remember(First.wstring(), Key);
                History::Clear(Key);
                Require(Catalog::Read(Key).size() == 1 && History::Read(Key).empty(),
                    L"Clearing recent history removed a registered workspace.");
                bool FolderRejected = false;
                try { Catalog::Add(First.wstring(), Key); } catch (...) { FolderRejected = true; }
                Require(FolderRejected, L"A configuration file was accepted as a workspace directory.");
                Catalog::Remove(Catalog::NormalizeFolder(Root.wstring()), Key);
                Require(Catalog::Read(Key).empty() && std::filesystem::exists(First) && std::filesystem::exists(Second),
                    L"Workspace removal changed its configuration files.");
            }
            SelfTestPhase("complete");
            return 0;
        }
        catch (...)
        {
            try
            {
                auto Error = Mile::WinRT::ToHResultError();
                auto Report = nlohmann::json{{"HRESULT", static_cast<std::int32_t>(Error.code())},
                    {"Message", winrt::to_string(Error.message())}}.dump(2);
                wchar_t Path[32768]{};
                auto Length = ::GetEnvironmentVariableW(L"NANABOX_SELF_TEST_LOG", Path, ARRAYSIZE(Path));
                if (Length && Length < ARRAYSIZE(Path))
                    ::WriteAllTextToUtf8TextFile(Path, Report);
                ::OutputDebugStringW(Error.message().c_str());
            }
            catch (...) {}
            return 4;
        }
    }

    if (RunDiskSelfTest)
    {
        try
        {
            wchar_t Temp[MAX_PATH + 1]{};
            DWORD Length = ::GetTempPathW(ARRAYSIZE(Temp), Temp);
            if (!Length || Length >= ARRAYSIZE(Temp)) return 10;
            GUID Id{};
            winrt::check_hresult(::CoCreateGuid(&Id));
            std::wstring Path = Temp;
            Path += ::FromGuid(Id).c_str();
            Path += L".vhdx";
            auto Cleanup = Mile::ScopeExitTaskHandler([&]() { ::DeleteFileW(Path.c_str()); });
            HANDLE Disk = INVALID_HANDLE_VALUE;
            if (::SimpleCreateVirtualDisk(Path.c_str(), 32ull << 20, &Disk) != ERROR_SUCCESS) return 11;
            ::CloseHandle(Disk);
            if (::SimpleResizeVirtualDisk(Path.c_str(), 64ull << 20) != ERROR_SUCCESS) return 12;
            if (::SimpleCompactVirtualDisk(Path.c_str()) != ERROR_SUCCESS) return 13;
            VIRTUAL_STORAGE_TYPE Type{VIRTUAL_STORAGE_TYPE_DEVICE_VHDX, VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT};
            OPEN_VIRTUAL_DISK_PARAMETERS Open{};
            Open.Version = OPEN_VIRTUAL_DISK_VERSION_1;
            if (::OpenVirtualDisk(&Type, Path.c_str(), VIRTUAL_DISK_ACCESS_GET_INFO,
                OPEN_VIRTUAL_DISK_FLAG_NONE, &Open, &Disk) != ERROR_SUCCESS) return 14;
            auto Close = Mile::ScopeExitTaskHandler([&]() { ::CloseHandle(Disk); });
            GET_VIRTUAL_DISK_INFO Info{};
            Info.Version = GET_VIRTUAL_DISK_INFO_SIZE;
            ULONG Size = sizeof(Info);
            if (::GetVirtualDiskInformation(Disk, &Size, &Info, nullptr) != ERROR_SUCCESS) return 15;
            return Info.Size.VirtualSize == (64ull << 20) ? 0 : 16;
        }
        catch (...) { return 17; }
    }


    winrt::init_apartment(winrt::apartment_type::single_threaded);

    winrt::check_hresult(::SetCurrentProcessExplicitAppUserModelID(
        g_AppUserModelID.data()));

    ::SetProcessShutdownParameters(0x3FF, 0);

    winrt::com_ptr<winrt::NanaBox::implementation::App> App =
        winrt::make_self<winrt::NanaBox::implementation::App>();
    auto ExitHandler = Mile::ScopeExitTaskHandler([&]()
    {
        App->Close();
    });

    // The configuration editor also works on computers without Hyper-V.
    int ArgumentCount = 0;
    auto Arguments = ::CommandLineToArgvW(::GetCommandLineW(), &ArgumentCount);
    if (Arguments)
    {
        auto FreeArguments = Mile::ScopeExitTaskHandler([&]() { ::LocalFree(Arguments); });
        if (ArgumentCount >= 2 && 0 == ::_wcsicmp(Arguments[1], L"--query-vm"))
        {
            if (ArgumentCount != 4) return ERROR_INVALID_PARAMETER;
            try
            {
                auto Vm = winrt::make_self<NanaBox::ComputeSystem>(winrt::hstring(Arguments[2]));
                auto Properties = nlohmann::json::parse(winrt::to_string(Vm->GetProperties()));
                std::string Content = Properties.dump(2);
                ::WriteAllTextToUtf8TextFile(::GetAbsolutePath(Arguments[3]), Content);
                return 0;
            }
            catch (...) { return 18; }
        }
        if (ArgumentCount == 4 && 0 == ::_wcsicmp(Arguments[1], L"--test-dialog"))
        {
            try
            {
                std::wstring Kind = Arguments[2];
                std::wstring Path = ::GetAbsolutePath(Arguments[3]);
                std::string Log;
                bool Failed = false;
                HWND WindowHandle = ::CreateXamlWindow(nullptr, 0, WS_OVERLAPPEDWINDOW);
                if (!WindowHandle) return -1;
                auto CloseWindow = Mile::ScopeExitTaskHandler([&]()
                {
                    if (::IsWindow(WindowHandle)) ::DestroyWindow(WindowHandle);
                });
                auto Record = [&](std::wstring const& Value)
                {
                    try
                    {
                        Log += winrt::to_string(winrt::hstring(Value)) + "\n";
                        ::WriteAllTextToUtf8TextFile(Path, Log);
                    }
                    catch (...)
                    {
                        Failed = true;
                        ::PostMessageW(WindowHandle, WM_CLOSE, 0, 0);
                    }
                };
                ::WriteAllTextToUtf8TextFile(Path, Log);
                if (Kind == L"exit")
                {
                    auto Page = winrt::make<winrt::NanaBox::implementation::ExitConfirmationPage>(WindowHandle);
                    ::ShowXamlDialog(WindowHandle, 480, 320, winrt::get_abi(Page), nullptr);
                    Record(std::to_wstring(static_cast<int>(Page.Status())));
                }
                else
                {
                    winrt::Windows::UI::Xaml::Controls::Page Page = nullptr;
                    if (Kind == L"about")
                        Page = winrt::make<winrt::NanaBox::implementation::AboutPage>(WindowHandle, Record);
                    else if (Kind == L"message")
                        Page = winrt::make<winrt::NanaBox::implementation::MessagePage>(
                            WindowHandle, winrt::hstring(L"Test instruction"), winrt::hstring(L"Test content"));
                    else if (Kind == L"disk-create")
                        Page = winrt::make<winrt::NanaBox::implementation::NewVirtualHardDiskPage>(WindowHandle);
                    else if (Kind == L"disk-resize")
                        Page = winrt::make<winrt::NanaBox::implementation::ResizeVirtualHardDiskPage>(WindowHandle);
                    else return ERROR_INVALID_PARAMETER;
                    ::ShowXamlDialog(WindowHandle, 480,
                        Kind == L"disk-create" || Kind == L"disk-resize" ? 400 : 360,
                        winrt::get_abi(Page), nullptr);
                }
                return Failed ? -1 : 0;
            }
            catch (...) { return -1; }
        }
        if (ArgumentCount >= 2 && 0 == ::_wcsicmp(Arguments[1], L"--test-quickstart"))
        {
            try
            {
                std::wstring ConfigurationFilePath;
                HWND WindowHandle = ::CreateXamlWindow(nullptr, 0, WS_OVERLAPPEDWINDOW);
                if (!WindowHandle) return -1;
                auto CloseWindow = Mile::ScopeExitTaskHandler([&]()
                {
                    if (::IsWindow(WindowHandle)) ::DestroyWindow(WindowHandle);
                });
                if (ArgumentCount != 2 && ArgumentCount != 4) return ERROR_INVALID_PARAMETER;
                std::wstring TestKey = L"Software\\NanaBox\\WorkspaceHistoryTests\\";
                TestKey += ArgumentCount == 4 ? Arguments[2] : L"Default";
                auto Page = winrt::make<winrt::NanaBox::implementation::QuickStartPage>(
                    WindowHandle, &ConfigurationFilePath, TestKey,
                    [&ConfigurationFilePath](std::wstring const& Path) { ConfigurationFilePath = Path; });
                if (FAILED(::SetXamlWindowContent(WindowHandle, winrt::get_abi(Page))))
                    return -1;
                ::SetWindowTextW(WindowHandle, L"NanaBox Quick Start Test");
                auto Result = ::ShowXamlWindow(WindowHandle, 940, 680, nullptr);
                if (ArgumentCount == 4 && !ConfigurationFilePath.empty())
                    ::WriteAllTextToUtf8TextFile(::GetAbsolutePath(Arguments[3]), winrt::to_string(winrt::hstring(ConfigurationFilePath)));
                return Result;
            }
            catch (...) { return -1; }
        }
        if (ArgumentCount == 3 && 0 == ::_wcsicmp(Arguments[1], L"--test-modern-dialog"))
        {
            try
            {
                using namespace winrt::Windows::UI::Xaml;
                using namespace winrt::Windows::UI::Xaml::Controls;
                struct Audit { std::wstring Path; std::string Content; };
                auto State = std::make_shared<Audit>();
                State->Path = ::GetAbsolutePath(Arguments[2]);
                ::WriteAllTextToUtf8TextFile(State->Path, "");
                HWND Window = ::CreateXamlWindow(nullptr, 0, WS_OVERLAPPEDWINDOW);
                if (!Window) return -1;
                Page Page;
                StackPanel Panel; Panel.Spacing(16); Panel.Padding(ThicknessHelper::FromUniformLength(24));
                TextBlock Heading; Heading.Text(L"Modern dialog test"); Heading.FontSize(22);
                Panel.Children().Append(Heading);
                Button Confirm; Confirm.Content(winrt::box_value(L"Test confirmation"));
                winrt::Windows::UI::Xaml::Automation::AutomationProperties::SetAutomationId(Confirm, L"TestModernConfirmation");
                Confirm.Click([Window, State](auto const&, auto const&) -> winrt::fire_and_forget
                {
                    try
                    {
                        auto Result = co_await ::ShowModernMessageBoxAsync(Window, L"Only Continue commits this test action. Enter and Escape must cancel.", L"Test confirmation", MB_YESNO | MB_ICONWARNING);
                        State->Content += std::to_string(Result) + "\n";
                        ::WriteAllTextToUtf8TextFile(State->Path, State->Content);
                    }
                    catch (...) { ::ShowErrorMessageDialog(Window, Mile::WinRT::ToHResultError()); }
                });
                Panel.Children().Append(Confirm);
                Button Error; Error.Content(winrt::box_value(L"Test error message"));
                winrt::Windows::UI::Xaml::Automation::AutomationProperties::SetAutomationId(Error, L"TestModernError");
                Error.Click([Window](auto const&, auto const&)
                { ::ShowErrorMessageDialog(Window, winrt::hresult_error(E_FAIL, L"A deliberate UI test error. No host resources were changed.")); });
                Panel.Children().Append(Error);
                Page.Content(Panel);
                winrt::check_hresult(::SetXamlWindowContent(Window, winrt::get_abi(Page)));
                ::SetWindowTextW(Window, L"NanaBox UI Test - ContentDialog");
                return ::ShowXamlWindow(Window, 720, 480, nullptr);
            }
            catch (...) { return -1; }
        }
        // Exercise the real XAML toolbar without creating a VM or RDP connection.
        if (ArgumentCount >= 2 && 0 == ::_wcsicmp(Arguments[1], L"--test-toolbar"))
        {
            if (ArgumentCount != 3) return ERROR_INVALID_PARAMETER;
            try
            {
                struct CommandLog
                {
                    std::wstring Path;
                    std::string Content;
                    bool Failed = false;
                } Log{::GetAbsolutePath(Arguments[2]), {}};
                ::WriteAllTextToUtf8TextFile(Log.Path, Log.Content);
                HWND WindowHandle = ::CreateXamlWindow(nullptr, 0, WS_OVERLAPPEDWINDOW);
                if (!WindowHandle) return -1;
                auto CloseWindow = Mile::ScopeExitTaskHandler([&]()
                {
                    if (::IsWindow(WindowHandle)) ::DestroyWindow(WindowHandle);
                });
                if (!::SetWindowSubclass(WindowHandle,
                    [](HWND Window, UINT Message, WPARAM WParam, LPARAM LParam,
                        UINT_PTR, DWORD_PTR Reference) -> LRESULT
                    {
                        if (Message == WM_COMMAND && HIWORD(WParam) == BN_CLICKED &&
                            LOWORD(WParam) >= NanaBox::MainWindowCommands::EnterBasicSession &&
                            LOWORD(WParam) <= 0x1023)
                        {
                            auto& State = *reinterpret_cast<CommandLog*>(Reference);
                            try
                            {
                                State.Content += std::to_string(LOWORD(WParam)) + "\n";
                                ::WriteAllTextToUtf8TextFile(State.Path, State.Content);
                            }
                            catch (...)
                            {
                                State.Failed = true;
                                ::PostMessageW(Window, WM_CLOSE, 0, 0);
                            }
                            return 0;
                        }
                        return ::DefSubclassProc(Window, Message, WParam, LParam);
                    }, 1, reinterpret_cast<DWORD_PTR>(&Log))) return -1;
                auto Page = winrt::make<winrt::NanaBox::implementation::MainWindowControl>(
                    WindowHandle, false);
                if (FAILED(::SetXamlWindowContent(WindowHandle, winrt::get_abi(Page))))
                    return -1;
                auto Toolbar = winrt::get_self<winrt::NanaBox::implementation::MainWindowControl>(Page);
                NanaBox::NetworkAdapterConfiguration First, Second;
                First.Name = "LAN1 - Test network"; First.Connected = true;
                Second.Name = "LAN2 - Test network"; Second.Connected = false;
                Toolbar->SetNetworkAdapters({First, Second}, true,
                    [WindowHandle](size_t Index, bool Connected)
                    { ::PostMessageW(WindowHandle, WM_COMMAND, MAKEWPARAM(0x1020 + Index * 2 + (Connected ? 1 : 0), BN_CLICKED), 0); });
                ::SetWindowTextW(WindowHandle, L"NanaBox Toolbar Test");
                auto Result = ::ShowXamlWindow(WindowHandle, 1000, 220, nullptr);
                return Log.Failed ? -1 : Result;
            }
            catch (...) { return -1; }
        }
        if ((ArgumentCount == 2 || ArgumentCount == 3) && 0 == ::_wcsicmp(Arguments[1], L"--host-network-manager-test"))
        {
            try
            {
                HWND Window = ::CreateXamlWindow(nullptr, 0, WS_OVERLAPPEDWINDOW);
                if (!Window) return -1;
                auto Operations = 0 == ::_wcsicmp(Arguments[1], L"--host-network-manager-test")
                    ? NanaBox::MakeSettingsHostMock() : std::shared_ptr<NanaBox::SettingsHostOperations>{};
                if (ArgumentCount == 3)
                {
                    auto Prefix = ::GetAbsolutePath(Arguments[2]);
                    Operations->ReportTestResult = [Prefix](std::wstring const& Id, winrt::hstring const& Value)
                    { ::WriteAllTextToUtf8TextFile(Prefix + L".test-" + Id + L".txt", winrt::to_string(Value)); };
                }
                auto Page = winrt::make<winrt::NanaBox::implementation::VirtualMachineSettingsPage>(
                    Window, std::wstring{}, std::wstring{}, nullptr,
                    std::function<std::string(std::string const&)>{}, Operations, true);
                winrt::check_hresult(::SetXamlWindowContent(Window, winrt::get_abi(Page)));
                ::SetWindowTextW(Window, L"NanaBox UI Test - Host network manager");
                return ::ShowXamlWindow(Window, 1040, 740, nullptr);
            }
            catch (...) { return -1; }
        }
        if (ArgumentCount >= 2 && (0 == ::_wcsicmp(Arguments[1], L"--edit-config") ||
            0 == ::_wcsicmp(Arguments[1], L"--edit-config-test") ||
            0 == ::_wcsicmp(Arguments[1], L"--edit-config-integration-test")))
        {
            if (ArgumentCount != 3) return ERROR_INVALID_PARAMETER;
            try
            {
                std::wstring Path = ::GetAbsolutePath(Arguments[2]);
                HWND WindowHandle = ::CreateXamlWindow(nullptr, 0, WS_OVERLAPPEDWINDOW);
                if (!WindowHandle) return -1;
                std::function<std::string(std::string const&)> GuestQuery;
                std::shared_ptr<NanaBox::SettingsHostOperations> HostOperations;
                if (0 == ::_wcsicmp(Arguments[1], L"--edit-config-test"))
                {
                    HostOperations = NanaBox::MakeSettingsHostMock(Path);
                    GuestQuery = [](std::string const& Resource)
                    {
                        if (Resource == "Diagnostics")
                            throw winrt::hresult_error(E_FAIL, L"Injected guest query failure");
                        nlohmann::json Data = {{"ProtocolVersion", 1}};
                        if (Resource == "Heartbeat") Data["Alive"] = true;
                        else if (Resource == "GuestInformation") Data["HostName"] = "mock-guest";
                        else if(Resource=="GuestLifecycle")Data={{"ReadOnly",true},{"Supported",true},{"InitProcess","init"},
                            {"SuggestedServiceBackend","manual"},{"TransportConnectionTested",false},{"ShutdownConfirmed",false},{"ShutdownCommandExecuted",false}};
                        else throw winrt::hresult_invalid_argument();
                        return nlohmann::json{{"Success", true}, {"ResourceType", Resource}, {"Data", Data}}.dump(2);
                    };
                }
                if (0 == ::_wcsicmp(Arguments[1], L"--edit-config-test") ||
                    0 == ::_wcsicmp(Arguments[1], L"--edit-config-integration-test"))
                {
                    if (!HostOperations) HostOperations = std::make_shared<NanaBox::SettingsHostOperations>();
                    HostOperations->ReportTestResult = [Path](std::wstring const& Id, winrt::hstring const& Value)
                    {
                        try { ::WriteAllTextToUtf8TextFile(Path + L"." + Id + L".result", winrt::to_string(Value)); }
                        catch (...) {}
                    };
                }
                auto Page = winrt::make<winrt::NanaBox::implementation::VirtualMachineSettingsPage>(
                    WindowHandle, Path, std::wstring(), nullptr, std::move(GuestQuery), std::move(HostOperations));
                if (FAILED(::SetXamlWindowContent(WindowHandle, winrt::get_abi(Page))))
                {
                    ::DestroyWindow(WindowHandle);
                    return -1;
                }
                return ::ShowXamlWindow(WindowHandle, 900, 700, nullptr);
            }
            catch (...)
            {
                ::ShowErrorMessageDialog(Mile::WinRT::ToHResultError());
                return -1;
            }
        }
    }

    std::wstring ApplicationName;
    std::map<std::wstring, std::wstring> OptionsAndParameters;
    std::wstring UnresolvedCommandLine;

    ::SplitCommandLineEx(
        std::wstring(::GetCommandLineW()),
        std::vector<std::wstring>{ L"-", L"/", L"--" },
        std::vector<std::wstring>{ L"=", L":" },
        ApplicationName,
        OptionsAndParameters,
        UnresolvedCommandLine);

    for (auto const& Option : OptionsAndParameters)
        if (0 == ::_wcsicmp(Option.first.c_str(), L"AcquireSponsorEdition"))
            return ERROR_NOT_SUPPORTED;

    bool PackagedMode = Mile::WinRT::IsPackagedMode();
    std::wstring TargetBinaryPath;

    if (PackagedMode)
    {
        try
        {
            std::wstring AppBinaryPath;
            {
                std::wstring RawPath = ::GetCurrentProcessModulePath();
                std::wcsrchr(&RawPath[0], L'\\')[0] = L'\0';
                RawPath.resize(std::wcslen(RawPath.c_str()));
                AppBinaryPath = RawPath;
            }

            std::wstring TempBinaryPath;
            {
                std::wstring RawPath = ::GetLocalStateFolderPath();
                GUID TempFolderGuid;
                winrt::check_hresult(::CoCreateGuid(&TempFolderGuid));
                RawPath.append(L"\\");
                RawPath.append(::FromGuid(TempFolderGuid));
                TempBinaryPath = RawPath;
            }

            winrt::check_bool(::CreateDirectoryW(
                TempBinaryPath.c_str(),
                nullptr));

            winrt::check_bool(::CopyFileW(
                (AppBinaryPath + L"\\NanaBox.exe").c_str(),
                (TempBinaryPath + L"\\NanaBox.exe").c_str(),
                FALSE));

            winrt::check_bool(::CopyFileW(
                (AppBinaryPath + L"\\resources.pri").c_str(),
                (TempBinaryPath + L"\\resources.pri").c_str(),
                FALSE));

            winrt::check_bool(::CopyFileW(
                (AppBinaryPath + L"\\Mile.Xaml.Styles.SunValley.xbf").c_str(),
                (TempBinaryPath + L"\\Mile.Xaml.Styles.SunValley.xbf").c_str(),
                FALSE));

            TargetBinaryPath = TempBinaryPath;
        }
        catch (...)
        {
            winrt::hresult_error Exception = Mile::WinRT::ToHResultError();
            ::ShowErrorMessageDialog(Exception);
            ::ExitProcess(Exception.code());
        }
    }

    if (!::MileIsCurrentProcessElevated() || PackagedMode)
    {
        try
        {
            if (PackagedMode && !TargetBinaryPath.empty())
            {
                ApplicationName = TargetBinaryPath + L"\\NanaBox.exe";
            }
            else
            {
                ApplicationName = ::GetCurrentProcessModulePath();
            }

            SHELLEXECUTEINFOW Information = {};
            Information.cbSize = sizeof(SHELLEXECUTEINFOW);
            Information.fMask = SEE_MASK_NOCLOSEPROCESS;
            Information.lpVerb = L"runas";
            Information.nShow = nShowCmd;
            Information.lpFile = ApplicationName.c_str();
            auto Parameters = UnresolvedCommandLine.empty() ? std::wstring() :
                ::QuoteCommandLineArgument(::GetAbsolutePath(UnresolvedCommandLine));
            Information.lpParameters = Parameters.empty() ? nullptr : Parameters.c_str();
            winrt::check_bool(::ShellExecuteExW(&Information));
            ::WaitForSingleObjectEx(Information.hProcess, INFINITE, FALSE);
            ::CloseHandle(Information.hProcess);

            if (PackagedMode && !TargetBinaryPath.empty())
            {
                ::SimpleRemoveDirectory(TargetBinaryPath.c_str());
            }
        }
        catch (...)
        {
            winrt::hresult_error Exception = Mile::WinRT::ToHResultError();

            if (Exception.code() != ::HRESULT_FROM_WIN32(ERROR_CANCELLED))
            {
                ::ShowErrorMessageDialog(Exception);
            }

            if (PackagedMode && !TargetBinaryPath.empty())
            {
                ::SimpleRemoveDirectory(TargetBinaryPath.c_str());
            }

            ::ExitProcess(Exception.code());
        }

        ::ExitProcess(0);
    }

    ::PrerequisiteCheck();

    std::wstring ConfigurationFilePath;

    if (!UnresolvedCommandLine.empty())
    {
        try { ConfigurationFilePath = ::GetAbsolutePath(UnresolvedCommandLine); }
        catch (...)
        {
            auto Error = Mile::WinRT::ToHResultError();
            ::ShowErrorMessageDialog(Error);
            return Error.code();
        }
    }
    else
    {
        HWND WindowHandle = ::CreateXamlWindow(
            nullptr,
            0,
            WS_OVERLAPPEDWINDOW);
        if (!WindowHandle)
        {
            return -1;
        }

        winrt::NanaBox::QuickStartPage Window =
            winrt::make<winrt::NanaBox::implementation::QuickStartPage>(
                WindowHandle,
                &ConfigurationFilePath);
        if (FAILED(::SetXamlWindowContent(
            WindowHandle,
            winrt::get_abi(Window))))
        {
            ::DestroyWindow(WindowHandle);
            return -1;
        }

        ::ShowXamlWindow(WindowHandle, 940, 680, nullptr);
        if (ConfigurationFilePath.empty())
        {
            return 0;
        }
    }

    {
        auto CurrentPath = std::filesystem::path(ConfigurationFilePath).parent_path();
        if (!::SetCurrentDirectoryW(CurrentPath.c_str()))
        {
            auto Error = winrt::hresult_error(HRESULT_FROM_WIN32(::GetLastError()));
            ::ShowErrorMessageDialog(Error);
            return Error.code();
        }
    }

    WTL::CMessageLoop MessageLoop;

    ::SystemAtlAxWinInit();

    g_Module.Init(nullptr, hInstance);
    g_Module.AddMessageLoop(&MessageLoop);

    NanaBox::MainWindow MainWindow(ConfigurationFilePath);
    if (!MainWindow.Create(
        nullptr,
        MainWindow.rcDefault,
        L"NanaBox",
        WS_OVERLAPPEDWINDOW))
    {
        return -1;
    }

    ::NanaBox::WorkspaceHistory::TryRemember(ConfigurationFilePath);
    MainWindow.ShowWindow(nShowCmd);
    MainWindow.UpdateWindow();

    int Result = MessageLoop.Run();

    g_Module.RemoveMessageLoop();
    g_Module.Term();

    return Result;
}
