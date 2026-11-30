$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$source = Join-Path $root 'NanaBox'
[xml]$xaml = [IO.File]::ReadAllText((Join-Path $source 'VirtualMachineSettingsPage.xaml'))
[xml]$en = [IO.File]::ReadAllText((Join-Path $source 'Strings\en\VirtualMachineSettingsPage.resw'))
[xml]$zh = [IO.File]::ReadAllText((Join-Path $source 'Strings\zh-Hans\VirtualMachineSettingsPage.resw'))
$english = @($en.SelectNodes('/root/data') | ForEach-Object { $_.GetAttribute('name') })
$chinese = @($zh.SelectNodes('/root/data') | ForEach-Object { $_.GetAttribute('name') })
$header = [IO.File]::ReadAllText((Join-Path $source 'SettingsText.h'))
$strings = $header.Substring(0,$header.IndexOf('inline constexpr Binding'))
$fallback = @([regex]::Matches($strings,'\{L"([^"]+)",\s*L"') | ForEach-Object { $_.Groups[1].Value })
foreach ($set in @(@{Name='English';Keys=$english},@{Name='Chinese';Keys=$chinese},@{Name='Fallback';Keys=$fallback})) {
    if (@($set.Keys | Group-Object | Where-Object Count -gt 1).Count) { throw "Duplicate $($set.Name) resource key" }
}
if (Compare-Object $english $chinese) { throw 'English and Chinese resource keys differ' }
if (Compare-Object $english $fallback) { throw 'Compiled fallback resource keys differ from RESW' }
$manager = New-Object System.Xml.XmlNamespaceManager($xaml.NameTable)
$manager.AddNamespace('x','http://schemas.microsoft.com/winfx/2006/xaml')
$names = @($xaml.SelectNodes('//*[@x:Name]',$manager) | ForEach-Object { $_.GetAttribute('Name','http://schemas.microsoft.com/winfx/2006/xaml') })
if (@($names | Group-Object | Where-Object Count -gt 1).Count) { throw 'Duplicate XAML element name' }
$bindingTable = $header.Substring($header.IndexOf('inline constexpr Binding'))
$bindings = [regex]::Matches($bindingTable,'\{L"([^"]+)",\s*L"(Text|Header|Content|AutomationProperties\.Name|AutomationProperties\.HelpText|ToolTipService\.ToolTip)",\s*L"([^"]+)"\},')
foreach ($binding in $bindings) {
    if ($binding.Groups[1].Value -cnotin $names) { throw "Missing XAML element: $($binding.Groups[1].Value)" }
    if ($binding.Groups[3].Value -cnotin $fallback) { throw "Missing resource: $($binding.Groups[3].Value)" }
}
$cpp = [IO.File]::ReadAllText((Join-Path $source 'VirtualMachineSettingsPage.cpp'))
foreach ($match in [regex]::Matches($cpp,'GetSettingsString\(L"([^"]+)"\)')) {
    if ($match.Groups[1].Value -cnotin $fallback) { throw "Untranslated setting: $($match.Groups[1].Value)" }
}
foreach ($node in $xaml.SelectNodes('//*[@Text or @Content or @Header]')) {
    foreach ($property in @('Text','Content','Header')) {
        if ($node.GetAttribute($property) -match '^\[[^\]]+\]$') { throw "Unresolved UI placeholder: $($node.GetAttribute($property))" }
    }
}
foreach ($node in $xaml.SelectNodes('//*[@Text or @Content or @Header]')) {
    foreach ($property in @('Text','Content','Header')) {
        if ($node.GetAttribute($property) -match '\bJSON\b') { throw "Serialization format exposed in settings: $($node.GetAttribute($property))" }
    }
}
Write-Host "Validated $($english.Count) bilingual resource keys and $($bindings.Count) XAML bindings."

# The welcome library uses the same compiled fallback strategy as settings.
# Validate it here so both GUI entry points are covered by the existing CI check.
[xml]$welcomeXaml = [IO.File]::ReadAllText((Join-Path $source 'QuickStartPage.xaml'))
[xml]$welcomeEn = [IO.File]::ReadAllText((Join-Path $source 'Strings\en\QuickStartPage.resw'))
[xml]$welcomeZh = [IO.File]::ReadAllText((Join-Path $source 'Strings\zh-Hans\QuickStartPage.resw'))
$welcomeCpp = [IO.File]::ReadAllText((Join-Path $source 'QuickStartPage.cpp'))
$welcomeEnglish = @($welcomeEn.SelectNodes('/root/data') | ForEach-Object { $_.GetAttribute('name') })
$welcomeChinese = @($welcomeZh.SelectNodes('/root/data') | ForEach-Object { $_.GetAttribute('name') })
$welcomeStrings = $welcomeCpp.Substring(0,$welcomeCpp.IndexOf('struct WelcomeBinding'))
$welcomeFallback = @([regex]::Matches($welcomeStrings,'\{L"([^"]+)",\s*L"') | ForEach-Object { $_.Groups[1].Value })
foreach ($keys in @($welcomeEnglish,$welcomeChinese,$welcomeFallback)) {
    if (@($keys | Group-Object | Where-Object Count -gt 1).Count) { throw 'Duplicate welcome resource key' }
}
if (Compare-Object $welcomeEnglish $welcomeChinese) { throw 'Welcome translations have different resource keys' }
if (Compare-Object $welcomeEnglish $welcomeFallback) { throw 'Welcome fallback keys differ from RESW' }
$welcomeManager = New-Object System.Xml.XmlNamespaceManager($welcomeXaml.NameTable)
$welcomeManager.AddNamespace('x','http://schemas.microsoft.com/winfx/2006/xaml')
$welcomeNames = @($welcomeXaml.SelectNodes('//*[@x:Name]',$welcomeManager) | ForEach-Object {
    $_.GetAttribute('Name','http://schemas.microsoft.com/winfx/2006/xaml')
})
if (@($welcomeNames | Group-Object | Where-Object Count -gt 1).Count) { throw 'Duplicate welcome XAML element name' }
$welcomeBindings = [regex]::Matches($welcomeCpp,'\{L"([^"]+)",\s*L"([^"]+)",\s*L"(Text|Name|Content|Placeholder)"\}')
foreach ($binding in $welcomeBindings) {
    if ($binding.Groups[1].Value -cnotin $welcomeNames) { throw "Missing welcome element: $($binding.Groups[1].Value)" }
    if ($binding.Groups[2].Value -cnotin $welcomeFallback) { throw "Missing welcome resource: $($binding.Groups[2].Value)" }
}
foreach ($match in [regex]::Matches($welcomeCpp,'WelcomeText\(L"([^"]+)"\)')) {
    if ($match.Groups[1].Value -cnotin $welcomeFallback) { throw "Untranslated welcome text: $($match.Groups[1].Value)" }
}
Write-Host "Validated $($welcomeEnglish.Count) bilingual welcome keys and $($welcomeBindings.Count) XAML bindings."
