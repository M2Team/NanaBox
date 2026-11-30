// Copyright (c) NanaBox contributors. SPDX-License-Identifier: MIT
#pragma once
#include "CheckpointArtifactRegistry.h"
#include "CheckpointDiskConsolidation.h"
#include <wincrypt.h>
#include <functional>
#pragma comment(lib,"crypt32.lib")

namespace NanaBox
{
    // A VMMS object lives outside the native catalog. Discover its current and
    // snapshot disk paths through the official Hyper-V objects before mutation.
    // No binary VM configuration parser or guest path is used as authority.
    inline constexpr wchar_t CheckpointVmmsReferenceFunctions[]=LR"PS(
function Get-NanaBoxVmmsExposure($vm) {
    if (-not $vm) { throw 'VMMS did not return the selected virtual machine.' }
    $paths = [Collections.Generic.List[string]]::new()
    foreach ($disk in @(Get-VMHardDiskDrive -VM $vm -ErrorAction Stop)) {
        if ($disk.Path) { $paths.Add([IO.Path]::GetFullPath([string]$disk.Path)) }
    }
    foreach ($snapshot in @(Get-VMSnapshot -VM $vm -ErrorAction Stop)) {
        foreach ($disk in @(Get-VMHardDiskDrive -VMSnapshot $snapshot -ErrorAction Stop)) {
            if ($disk.Path) { $paths.Add([IO.Path]::GetFullPath([string]$disk.Path)) }
        }
    }
    if ($paths.Count -gt 65536) { throw 'VMMS disk reference inventory exceeds its bound.' }
    @($paths | Sort-Object -Unique)
}
function New-NanaBoxVmmsImportReport($a) {
    $path = [IO.Path]::GetFullPath([string]$a.Path)
    if ($a.Action -eq 'VmmsImportCopy') {
        $destination = [IO.Path]::GetFullPath([string]$a.Destination)
        Compare-VM -Path $path -Copy -GenerateNewId -VirtualMachinePath $destination -VhdDestinationPath $destination -SnapshotFilePath $destination -SmartPagingFilePath $destination -ErrorAction Stop
    } else { Compare-VM -Path $path -Register -ErrorAction Stop }
}
function Assert-NanaBoxVmmsExposure($actual, $expected) {
    $left = @($actual | ForEach-Object { [IO.Path]::GetFullPath([string]$_).ToUpperInvariant() } | Sort-Object -Unique)
    $right = @($expected | ForEach-Object { [IO.Path]::GetFullPath([string]$_).ToUpperInvariant() } | Sort-Object -Unique)
    if ($left.Count -ne $right.Count) { throw 'VMMS storage references changed. Refresh before retrying.' }
    for ($index=0; $index -lt $left.Count; ++$index) {
        if (-not [string]::Equals($left[$index],$right[$index],[StringComparison]::Ordinal)) { throw 'VMMS storage references changed. Refresh before retrying.' }
    }
}
)PS";
    inline std::wstring EncodeCheckpointVmmsPayload(nlohmann::json const& value)
    {
        auto text=value.dump();if(text.size()>1024*1024)throw winrt::hresult_invalid_argument();DWORD count=0;
        winrt::check_bool(::CryptBinaryToStringW(reinterpret_cast<BYTE const*>(text.data()),static_cast<DWORD>(text.size()),CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF,nullptr,&count));
        std::wstring result(count,L'\0');winrt::check_bool(::CryptBinaryToStringW(reinterpret_cast<BYTE const*>(text.data()),static_cast<DWORD>(text.size()),CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF,result.data(),&count));
        result.resize(count);if(!result.empty()&&result.back()==L'\0')result.pop_back();return result;
    }
    inline std::wstring BuildCheckpointVmmsExposureQuery(nlohmann::json const& request)
    {
        std::wstring script=L"$ErrorActionPreference='Stop';$ProgressPreference='SilentlyContinue';$WarningPreference='SilentlyContinue';[Console]::OutputEncoding=[Text.UTF8Encoding]::new($false);";
        script+=L"$a=ConvertFrom-Json ([Text.Encoding]::UTF8.GetString([Convert]::FromBase64String('"+EncodeCheckpointVmmsPayload(request)+L"')));Import-Module Hyper-V -ErrorAction Stop;";
        script+=CheckpointVmmsReferenceFunctions;
        script+=LR"PS(
$paths = [Collections.Generic.List[string]]::new()
$directories = [Collections.Generic.List[string]]::new()
function Add-ReferenceDirectories($vm) {
    foreach ($value in @($vm.Path,$vm.SnapshotFileLocation,$vm.SmartPagingFilePath)) {
        if ($value -and (Test-Path -LiteralPath $value -PathType Container)) { $directories.Add([IO.Path]::GetFullPath([string]$value)) }
    }
}
if ($a.Action -eq 'VmmsReferenceInventory') {
    foreach ($vm in @(Get-VM -ErrorAction Stop)) { Add-ReferenceDirectories $vm; foreach($path in @(Get-NanaBoxVmmsExposure $vm)) { $paths.Add($path) } }
} elseif ($a.Action -in @('VmmsImportCopy','VmmsImportRegister')) {
    # Query original source bindings, including when the eventual operation
    # copies them to a fresh destination. Missing future targets grant no proof.
    $report=Compare-VM -Path ([IO.Path]::GetFullPath([string]$a.Path)) -Register -ErrorAction Stop
    Add-ReferenceDirectories $report.VM
    foreach($path in @(Get-NanaBoxVmmsExposure $report.VM)) { $paths.Add($path) }
} else {
    $vm=Get-VM -Id ([guid]$a.Id) -ErrorAction Stop
    Add-ReferenceDirectories $vm
    foreach($path in @(Get-NanaBoxVmmsExposure $vm)) { $paths.Add($path) }
}
if ($paths.Count -gt 65536) { throw 'VMMS disk reference inventory exceeds its bound.' }
if ($directories.Count -gt 4096) { throw 'VMMS directory exposure inventory exceeds its bound.' }
@{Version=1;DiskPaths=@($paths | Sort-Object -Unique);DirectoryPaths=@($directories | Sort-Object -Unique)} | ConvertTo-Json -Depth 4 -Compress
)PS";
        return script;
    }
    inline bool CheckpointVmmsStorageAction(std::wstring_view action)
    {
        return action==L"VmmsImportRegister"||action==L"VmmsImportCopy"||action==L"VmmsExport"||action==L"VmmsMoveStorage"||
            action==L"VmmsCheckpointExport"||action==L"VmmsCheckpointRestore"||action==L"VmmsCheckpointCreate"||action==L"VmmsCheckpointRemove"||
            action==L"VmmsCheckpointRemoveTree"||action==L"VmmsCheckpointApply"||action==L"VmmsCheckpointDelete";
    }
    inline bool RegisterCheckpointExternalDiskWithInventory(std::wstring const& path,std::set<std::string> const& owned)
    {
        if(owned.empty())return false;std::set<std::string> visited;winrt::guid expected{};bool found=false;
        for(auto current=::GetAbsolutePath(path);;)
        {
            auto info=QueryCheckpointDisk(current);if((expected!=winrt::guid{}&&info.Identifier!=expected)||!visited.emplace(info.BackingIdentity).second||visited.size()>256)throw winrt::hresult_invalid_argument();
            found=found||owned.count(info.BackingIdentity)!=0;auto disk=CheckpointConsolidation::Open(current);
            auto type=CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_PROVIDER_SUBTYPE).ProviderSubtype;
            if(type==2||type==3)break;if(type!=4)throw winrt::hresult_not_implemented();
            expected=winrt::guid(CheckpointConsolidation::Information(disk.get(),GET_VIRTUAL_DISK_INFO_PARENT_IDENTIFIER).ParentIdentifier);
            if(expected==winrt::guid{})throw winrt::hresult_invalid_argument();current=CheckpointConsolidation::Parent(disk.get());
        }
        if(found)CheckpointArtifactRegistry().RegisterExternalDisk(path);return found;
    }
    inline std::set<std::string> CheckpointExternalOwnedIdentities(CheckpointArtifactStore::Guard const& guard)
    {
        CheckpointArtifactStore store;auto snapshot=store.Read(guard);std::set<std::string> result;
        for(auto const& artifact:CheckpointArtifactStore::Artifacts(snapshot.Value))if(artifact.State!=CheckpointArtifactState::Deleted)result.emplace(artifact.BackingIdentity);
        return result;
    }
    inline bool RegisterCheckpointExternalDiskIfOwned(std::wstring const& path)
    {
        CheckpointArtifactStore::Guard guard;auto owned=CheckpointExternalOwnedIdentities(guard);
        return RegisterCheckpointExternalDiskWithInventory(path,owned);
    }
    inline nlohmann::json PublishCheckpointVmmsExposure(nlohmann::json const& observation)
    {
        if(!observation.is_object()||observation.value("Version",0)!=1||!observation.at("DiskPaths").is_array()||observation.at("DiskPaths").size()>65536)throw winrt::hresult_invalid_argument();
        CheckpointArtifactStore::Guard guard;auto owned=CheckpointExternalOwnedIdentities(guard);
        nlohmann::json paths=nlohmann::json::array();std::set<std::wstring> unique;
        for(auto const& item:observation.at("DiskPaths"))
        {
            auto text=item.get<std::string>();if(text.empty()||text.size()>131072||text.find('\0')!=text.npos)throw winrt::hresult_invalid_argument();
            auto path=::GetAbsolutePath(winrt::to_hstring(text).c_str());if(!unique.emplace(path).second)continue;
            (void)RegisterCheckpointExternalDiskWithInventory(path,owned);paths.push_back(winrt::to_string(path));
        }
        if(observation.contains("DirectoryPaths"))
        {
            auto const& directories=observation.at("DirectoryPaths");if(!directories.is_array()||directories.size()>4096)throw winrt::hresult_invalid_argument();
            for(auto const& item:directories)
            {
                auto path=item.get<std::string>();if(path.empty()||path.size()>131072||path.find('\0')!=path.npos)throw winrt::hresult_invalid_argument();
                CheckpointArtifactRegistry().RegisterDirectoryExposure(::GetAbsolutePath(winrt::to_hstring(path).c_str()));
            }
        }
        return paths;
    }
}
