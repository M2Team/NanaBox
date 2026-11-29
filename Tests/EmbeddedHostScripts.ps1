# Read adjacent C++ raw literals as one script, as the C++ compiler does.
function Get-EmbeddedHostScripts([string]$Source) {
    $declarations = [regex]::Matches($Source, 'constexpr wchar_t (\w+Script)\[\] =\s*((?:LR"PS\([\s\S]*?\)PS"\s*)+);')
    foreach ($declaration in $declarations) {
        $parts = [regex]::Matches($declaration.Groups[2].Value, 'LR"PS\(([\s\S]*?)\)PS"')
        $body = ($parts | ForEach-Object { $_.Groups[1].Value }) -join ''
        [pscustomobject]@{ Name = $declaration.Groups[1].Value; Source = $body }
    }
    $networkPortScripts = [regex]::Matches($Source, 'LR"NBPORT\(([\s\S]*?)\)NBPORT"')
    foreach ($script in $networkPortScripts) {
        [pscustomobject]@{ Name = 'ConfigureOwnedEndpointPort'; Source = $script.Groups[1].Value }
    }
}
