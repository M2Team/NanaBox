# Run on the Windows Hyper-V host as administrator.
$ErrorActionPreference = 'Stop'
$services = @{
    '{00006b3d-facb-11e6-bd58-64006a7986d3}' = 'NanaBox Guest Network Service'
    '{00006b3e-facb-11e6-bd58-64006a7986d3}' = 'NanaBox DNS Tunnel'
    '{00006b3f-facb-11e6-bd58-64006a7986d3}' = 'NanaBox Bind Coordination'
    '{00006b40-facb-11e6-bd58-64006a7986d3}' = 'NanaBox Plan 9 Shares'
    '{00006b41-facb-11e6-bd58-64006a7986d3}' = 'NanaBox GuestTool'
    '{00006b42-facb-11e6-bd58-64006a7986d3}' = 'NanaBox Guest Filesystem'
    '{00006b43-facb-11e6-bd58-64006a7986d3}' = 'NanaBox Guest Filesystem Writes'
}
$missing = @()
foreach ($guid in $services.Keys) {
    $name = $services[$guid]
    $key = "HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Virtualization\GuestCommunicationServices\$guid"
    if (Test-Path -LiteralPath $key) {
        $existing = (Get-ItemProperty -LiteralPath $key -Name ElementName -ErrorAction SilentlyContinue).ElementName
        if ($existing -ne $name) { throw "The service GUID $guid is already registered by another application." }
    } else {
        $missing += @{ Key = $key; Name = $name }
    }
}
# Validate every service identity before making any registration changes.
foreach ($registration in $missing) {
    New-Item -Path $registration.Key -ErrorAction Stop | Out-Null
    New-ItemProperty -Path $registration.Key -Name ElementName -Value $registration.Name -PropertyType String -ErrorAction Stop | Out-Null
}
