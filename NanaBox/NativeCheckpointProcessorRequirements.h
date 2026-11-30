// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointArtifactIdentity.h"
#include "CheckpointArtifactStore.h"
#include "CheckpointCatalog.h"
#include "ConfigurationManager.h"
#include "NativeCheckpointRequest.h"

namespace NanaBox
{
    inline nlohmann::json InspectNativeCheckpointProcessorRequirements(std::wstring const& configuration,std::string const& requested,
        std::uint64_t expectedRevision,bool savedMemory)
    {
        auto id=CanonicalNativeCheckpointId(requested);CheckpointArtifactStore::Guard guard;CheckpointCatalogStore store(::GetAbsolutePath(configuration));
        auto catalog=store.Read();if(!catalog.Exists||catalog.Value.at("Revision").get<std::uint64_t>()!=expectedRevision)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        nlohmann::json record;for(auto const& item:catalog.Value.at("Checkpoints"))if(CanonicalNativeCheckpointId(item.at("Id").get<std::string>())==id)record=item;
        if(record.is_null())throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_NOT_FOUND));auto snapshot=DeserializeConfiguration(record.at("Configuration").dump());
        auto value=savedMemory?snapshot.SaveStateFile:snapshot.RuntimeStateFile;if(value.empty())throw winrt::hresult_illegal_method_call(L"The selected checkpoint does not retain this runtime-state file.");
        auto path=CheckpointArtifacts::Canonical(value);auto ancestors=CheckpointArtifacts::PinAncestors(path);
        winrt::handle file(::CreateFileW(path.c_str(),GENERIC_READ|READ_CONTROL,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(file.get()==INVALID_HANDLE_VALUE)winrt::throw_last_error();CheckpointArtifacts::PrivateAcl(file.get());auto before=CheckpointArtifacts::Inspect(file.get());
        struct Library{HMODULE Value=nullptr;~Library(){if(Value)::FreeLibrary(Value);}} library;
        library.Value=::LoadLibraryExW(L"computecore.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);winrt::check_pointer(library.Value);
        using Query=HRESULT(WINAPI*)(PCWSTR,PCWSTR*);auto query=reinterpret_cast<Query>(::GetProcAddress(library.Value,"HcsGetProcessorCompatibilityFromSavedState"));
        if(!query)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_PROC_NOT_FOUND),L"This Windows build does not export saved-state processor requirements.");
        struct Document{PCWSTR Value=nullptr;~Document(){::LocalFree(const_cast<PWSTR>(Value));}} result;
        auto stable=CheckpointArtifacts::VolumePath(file.get());winrt::check_hresult(query(stable.c_str(),&result.Value));
        if(!result.Value)throw winrt::hresult_error(E_UNEXPECTED);auto length=::wcsnlen_s(result.Value,1024*1024+1);
        if(length>1024*1024)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW));
        auto requirements=nlohmann::json::parse(winrt::to_string(std::wstring_view(result.Value,length)));auto after=CheckpointArtifacts::Inspect(file.get());
        if(requirements.dump().size()>32768)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_MORE_DATA),L"Saved processor requirements exceed the management response bound.");
        if(before.Identity!=after.Identity||before.Creation!=after.Creation||before.Write!=after.Write||before.Change!=after.Change||before.Length!=after.Length||
            store.Read().Content!=catalog.Content)throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_REVISION_MISMATCH));
        // This API reports saved requirements. It does not certify the current
        // host compatible and does not resume, migrate or modify the guest.
        return {{"Version",1},{"Success",true},{"ReadOnly",true},{"Id",id},{"CatalogRevision",expectedRevision},
            {"StateKind",savedMemory?"SavedMemory":"RuntimeState"},{"HostCompatibilityTested",false},{"Requirements",std::move(requirements)}};
    }
}
