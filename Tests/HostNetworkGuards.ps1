$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'EmbeddedHostScripts.ps1')
$source = [IO.File]::ReadAllText((Join-Path (Split-Path $PSScriptRoot -Parent) 'NanaBox\HostCompute.cpp'))
$wanted = @('NormalizeHostIPAddress','HostInterface','AssertHostNicSafe','HasPhysicalHostConfiguration','SelectPhysicalUplinks')
$loaded = @()
foreach ($embedded in Get-EmbeddedHostScripts $source) {
    $tokens=$null; $errors=$null
    $ast=[Management.Automation.Language.Parser]::ParseInput($embedded.Source,[ref]$tokens,[ref]$errors)
    if ($errors.Count) { throw "Invalid production script: $($embedded.Name)" }
    foreach ($definition in $ast.FindAll({param($node) $node -is [Management.Automation.Language.FunctionDefinitionAst]},$true)) {
        if ($definition.Name -in $wanted) {
            . ([scriptblock]::Create($definition.Extent.Text))
            $loaded += $definition.Name
        }
    }
}
if (@($wanted | Where-Object { $_ -notin $loaded }).Count) { throw 'Production guard function missing' }

# Only read-only guard functions are loaded. All host queries below use synthetic data.
$script:Interfaces=@()
$script:Physical=@()
$script:Routes=@()
$script:Addresses=@()
$script:Connections=@()
$script:Switches=@()
$script:StaticDns=$false
$script:RouteFailure=$false
$script:SetAvailable=$true
function Get-NetAdapter {
    [CmdletBinding()]param([switch]$Physical,[switch]$IncludeHidden)
    if ($Physical) { return $script:Physical }
    return $script:Interfaces
}
function Get-NetRoute {
    [CmdletBinding()]param([uint32]$InterfaceIndex)
    if ($script:RouteFailure) { throw 'Injected route query failure' }
    if ($PSBoundParameters.ContainsKey('InterfaceIndex')) { return @($script:Routes | Where-Object InterfaceIndex -eq $InterfaceIndex) }
    return $script:Routes
}
function Get-NetIPAddress {
    [CmdletBinding()]param([uint32]$InterfaceIndex)
    if ($PSBoundParameters.ContainsKey('InterfaceIndex')) { return @($script:Addresses | Where-Object InterfaceIndex -eq $InterfaceIndex) }
    return $script:Addresses
}
function Get-NetTCPConnection {
    [CmdletBinding()]param([string]$State)
    return $script:Connections
}
function Get-ItemProperty {
    [CmdletBinding()]param([string]$LiteralPath,[string]$Name)
    if ($LiteralPath -like '*RDP-Tcp') { return [pscustomobject]@{PortNumber=3389} }
    return [pscustomobject]@{NameServer=$(if($script:StaticDns){'192.0.2.53'}else{''})}
}
function Test-Path { [CmdletBinding()]param([string]$LiteralPath); return $script:StaticDns }
function Get-VMSwitch { return $script:Switches }
function Get-Command {
    [CmdletBinding()]param([string]$Name)
    if ($Name -ne 'New-VMSwitch') { throw "Unexpected command query: $Name" }
    $parameters=@{}
    if ($script:SetAvailable) { $parameters.EnableEmbeddedTeaming=$true }
    return [pscustomobject]@{Parameters=$parameters}
}
$script:Checks=0
function Check([string]$Name,[scriptblock]$Operation,[bool]$MustThrow=$false) {
    $threw=$false
    try { & $Operation | Out-Null } catch { $threw=$true }
    if ($threw -ne $MustThrow) { throw "Guard regression: $Name (expected throw=$MustThrow; actual=$threw)" }
    $script:Checks++
}
function Equal($Actual,$Expected) { if ($Actual -ne $Expected) { throw "Expected $Expected; received $Actual" } }

Check 'IPv6 scope normalization' { Equal (NormalizeHostIPAddress 'fe80::1%42') 'fe80::1' }
Check 'IPv4 mapped normalization' { Equal (NormalizeHostIPAddress '::ffff:192.0.2.1') '192.0.2.1' }
$nic=[pscustomobject]@{MacAddress='020000000001'}
$interface=[pscustomobject]@{ifIndex=42;MacAddress='02-00-00-00-00-01';InterfaceDescription='Hyper-V Virtual Ethernet Adapter'}
Check 'Unknown interface fails closed' { AssertHostNicSafe $nic } $true
$script:Interfaces=@($interface)
Check 'Unused host adapter allowed' { AssertHostNicSafe $nic }
foreach ($prefix in @('0.0.0.0/0','::/0')) {
    $script:Routes=@([pscustomobject]@{InterfaceIndex=42;DestinationPrefix=$prefix})
    Check "Default route $prefix protected" { AssertHostNicSafe $nic } $true
}
$script:Routes=@()
$script:RouteFailure=$true
Check 'Failed route query fails closed' { AssertHostNicSafe $nic } $true
$script:RouteFailure=$false
foreach ($pair in @(@('192.0.2.1','192.0.2.1'),@('fe80::1','fe80::1%42'),@('192.0.2.1','::ffff:192.0.2.1'))) {
    $script:Addresses=@([pscustomobject]@{InterfaceIndex=42;IPAddress=$pair[0]})
    $script:Connections=@([pscustomobject]@{LocalAddress=$pair[1];LocalPort=3389})
    Check "RDP address $($pair[1]) protected" { AssertHostNicSafe $nic } $true
}
$script:Addresses=@(); $script:Connections=@()
$physical=[pscustomobject]@{ifIndex=42;InterfaceGuid=[guid]'11111111-1111-1111-1111-111111111111'}
Check 'Empty physical configuration' { Equal (HasPhysicalHostConfiguration $physical) $false }
$script:Addresses=@([pscustomobject]@{InterfaceIndex=42;IPAddress='fe80::1%42'})
Check 'Link-local alone is not host configuration' { Equal (HasPhysicalHostConfiguration $physical) $false }
$script:Addresses=@([pscustomobject]@{InterfaceIndex=42;IPAddress='192.0.2.1'})
Check 'Host address protected' { Equal (HasPhysicalHostConfiguration $physical) $true }
$script:Addresses=@()
foreach ($route in @([pscustomobject]@{InterfaceIndex=42;Protocol='NetMgmt';DestinationPrefix='192.0.2.0/24'},[pscustomobject]@{InterfaceIndex=42;Protocol='Dhcp';DestinationPrefix='0.0.0.0/0'})) {
    $script:Routes=@($route)
    Check 'Host route protected' { Equal (HasPhysicalHostConfiguration $physical) $true }
}
$script:Routes=@(); $script:StaticDns=$true
Check 'Static DNS without addresses protected' { Equal (HasPhysicalHostConfiguration $physical) $true }
$script:StaticDns=$false
$script:Physical=@(1..9 | ForEach-Object {
    [pscustomobject]@{InterfaceGuid=[guid]('00000000-0000-0000-0000-'+$_.ToString('000000000000'));Name="Test Ethernet $_";InterfaceDescription=$(if($_ -eq 1){'Test Ethernet Adapter'}else{"Test Ethernet Adapter #$_"});DriverVersion='1.0';PhysicalMediaType='802.3'}
})
Check 'One uplink accepted' { SelectPhysicalUplinks @{Adapters=@([string]$script:Physical[0].InterfaceGuid)} $null }
$eight=@($script:Physical[0..7] | ForEach-Object {[string]$_.InterfaceGuid})
Check 'Eight matching uplinks accepted' { SelectPhysicalUplinks @{Adapters=$eight} $null }
Check 'Nine uplinks rejected' { SelectPhysicalUplinks @{Adapters=@($script:Physical | ForEach-Object {[string]$_.InterfaceGuid})} $null } $true
Check 'Duplicate uplinks rejected' { SelectPhysicalUplinks @{Adapters=@($eight[0],$eight[0])} $null } $true
$script:Physical[1].PhysicalMediaType='Native 802.11'
Check 'Wireless team rejected' { SelectPhysicalUplinks @{Adapters=$eight[0..1]} $null } $true
$script:Physical[1].PhysicalMediaType='802.3'; $script:Physical[1].DriverVersion='2.0'
Check 'Mismatched driver rejected' { SelectPhysicalUplinks @{Adapters=$eight[0..1]} $null } $true
$script:Physical[1].DriverVersion='1.0'; $script:SetAvailable=$false
Check 'Absent SET interface rejected' { SelectPhysicalUplinks @{Adapters=$eight[0..1]} $null } $true
$script:SetAvailable=$true
$script:Switches=@([pscustomobject]@{Id=[guid]'22222222-2222-2222-2222-222222222222';SwitchType='External';NetAdapterInterfaceDescriptions=@($script:Physical[0].InterfaceDescription)})
Check 'Another switch retains its uplink' { SelectPhysicalUplinks @{Adapters=$eight[0..1]} $null } $true
Check 'Existing switch can retain its own uplinks' { SelectPhysicalUplinks @{Adapters=$eight[0..1]} $script:Switches[0] }
Write-Host "Verified $script:Checks host network guard scenarios without host operations."
