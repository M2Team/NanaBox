#requires -Version 7.0
[CmdletBinding()]
param()
$ErrorActionPreference='Stop'
$scripts=@(
    (Join-Path $PSScriptRoot '..\GuestTool\RegisterGuestFilesystemMount.ps1'),
    (Join-Path $PSScriptRoot '..\GuestTool\RegisterGuestFilesystemNamespace.ps1')
)
$parsed=@{}
foreach($path in $scripts){
    $tokens=$null;$errors=$null
    $ast=[Management.Automation.Language.Parser]::ParseFile($path,[ref]$tokens,[ref]$errors)
    if($errors.Count){throw "PowerShell parse failed: $($errors[0].Message)"}
    $parsed[[IO.Path]::GetFileName($path)]=[IO.File]::ReadAllText($path)
}
$Checks=0;$Failures=0
function Check([object[]]$Arguments){
    $Condition=[bool]$Arguments[0];$Label=[string]$Arguments[1]
    $script:Checks++
    if(-not $Condition){$script:Failures++;Write-Error "FAIL: $Label" -ErrorAction Continue}
}
function Contains([string]$Text,[string]$Pattern){return [regex]::IsMatch($Text,$Pattern,[Text.RegularExpressions.RegexOptions]::Singleline)}
function Before([string]$Text,[string]$First,[string]$Second){$a=$Text.IndexOf($First,[StringComparison]::Ordinal);$b=$Text.IndexOf($Second,[StringComparison]::Ordinal);return $a-ge 0-and $b-gt $a}

$mount=$parsed['RegisterGuestFilesystemMount.ps1']
$namespace=$parsed['RegisterGuestFilesystemNamespace.ps1']
Check((Contains $mount '#requires -Version 7\.0\s*#requires -RunAsAdministrator'),'mount script requires PowerShell 7 and administrator token')
Check((Contains $mount 'if \(\$ManagedId -eq \[guid\]::Empty -or \$ProfileId -eq \[guid\]::Empty\)'),'empty managed/profile identifiers fail before filesystem work')
Check((Contains $mount 'if \(\$ServiceName -notmatch .*?-or \$ServiceName\.Length -gt 128\)'),'service name is restricted to NanaBox runtime names')
Check((Contains $mount '\^S-1-\(5-21\|12-1\)-'),'only individual account SID authorities are accepted')
Check((Before $mount 'Assert-ProtectedExecutable $FrontendExecutable' '$before = Read-ApprovedEntry') -and
      (Before $mount 'Assert-ProtectedExecutable $HostExecutable' '$before = Read-ApprovedEntry'),'both native executables are authenticated before protected catalog reads/child launch')
Check((Contains $mount '\$process\.Start\(\).*?\$process\.WaitForExit\(30000\).*?\$process\.Kill\(\).*?\$process\.WaitForExit\(5000\)'),'child timeout kills only the owned process and confirms exit')
Check((Contains $mount '\$start\.UseShellExecute = \$false.*?\$start\.CreateNoWindow = \$true.*?\$start\.WorkingDirectory = \[IO\.Path\]::GetDirectoryName\(\$Image\)'),'child uses no window, protected working directory, and explicit argv')
Check((Contains $mount '\$before = Read-ApprovedEntry.*?--hosted-register.*?\$after = Read-ApprovedEntry.*?\$before\.Revision -ne \$after\.Revision'),'registration is followed by a protected approval reread and revision comparison')
Check((Contains $mount 'Assert-ProtectedFile \$namespaceScript.*?FileShare\]::Read'),'namespace helper is ACL-pinned and opened without write/delete sharing')
Check((Contains $mount 'RetireProfile -ManagedId \$ManagedId -ProfileId \$ProfileId -UserSid \$UserSid'),'namespace rollback names the exact profile being retired')
Check((Contains $mount 'if \(\$Action -eq ''Retire''\).*?ContainsKey\(''ProfileId''\).*?--hosted-retire'),'retirement requires an explicit profile identity')
Check((Contains $mount 'Mounted=\$false'),'script result explicitly distinguishes registration from mounted state')

Check((Contains $namespace '#requires -Version 7\.0\s*#requires -RunAsAdministrator'),'namespace script requires PowerShell 7 and administrator token')
Check((Contains $namespace 'MutexAcl\]::Create\(\$false, .Global\\NanaBox\.GuestFilesystem\.Namespace\.Registry., \[ref\]\$created, \$mutexSecurity\).*?WaitOne\(30000\)'),'publish/retire uses a bounded global mutex')
Check((Contains $namespace 'catch \[Threading\.AbandonedMutexException\] \{ \$lockHeld = \$true \}'),'abandoned mutex ownership is recovered before protected operations')
Check((Contains $namespace 'if \(-not \$lockHeld\) \{ throw .*?no changes were made'),'mutex timeout fails closed before protected operations')
Check((Before $namespace 'if ([guid]$existing.Profile -ne $ProfileId)' 'Remove-Item -LiteralPath $key'),'retire compares the existing profile identity before removing its mapping')
Check((Contains $namespace 'Require-Owned \$mapping.*?Require-Owned \$key.*?\$existing = Get-ItemProperty -LiteralPath \$key.*?\[guid\]\$existing\.Profile -ne \$ProfileId'),'retire confirms mapping ownership and exact profile identity')
Check((Contains $namespace 'if \(\$old\.Profile -cne \$profileText\).*?Retire the previous namespace mapping'),'publish refuses to overwrite a mapping owned by another profile')
Check((Contains $namespace 'NanaBox\.GuestFiles\.Bootstrap.*?RunAs -cne'),'namespace publication binds to an owned ordinary-user bootstrap record')
Check((Contains $namespace 'New-ItemProperty -LiteralPath \$key -Name Instance.*?New-ItemProperty -LiteralPath \$key -Name Profile'),'mapping publishes instance identity before profile identity')
Check((Contains $namespace 'finally\s*\{\s*if \(\$lockHeld\) \{ \$namespaceLock\.ReleaseMutex\(\) \}\s*\$namespaceLock\.Dispose\(\)'),'mutex is released and disposed in finally')
Check(-not(Contains $namespace 'New-ItemProperty -LiteralPath \$key -Name (?:Root|ServiceName|Command|Executable)'),'per-profile namespace mapping does not store caller-selected paths or commands')

Write-Output "GuestFilesystemMountScripts AST checks=$Checks failures=$Failures (no installer, registry, MPR, or VM operation was executed)."
if($Failures){exit 1}
