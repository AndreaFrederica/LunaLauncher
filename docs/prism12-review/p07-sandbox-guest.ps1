# SPDX-License-Identifier: GPL-3.0-only
# Windows PowerShell 5.1, guest only. The host must never invoke this file.
param([Parameter(Mandatory=$true)][guid]$Session)
$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest
if ($PSCommandPath -ine 'C:\P07In\guest.ps1' -or
    -not [Security.Principal.WindowsIdentity]::GetCurrent().IsSystem -or
    -not [Environment]::Is64BitProcess -or
    -not (Test-Path -LiteralPath 'C:\P07Out' -PathType Container)) { throw 'Guest only' }
$job = Get-Content -LiteralPath 'C:\P07In\job.json' -Raw | ConvertFrom-Json
if ($job.session -cne $Session.ToString() -or $job.mode -notin 'shell','compact','nsis' -or
    (Get-FileHash -LiteralPath $PSCommandPath).Hash -ine $job.guestScript) { throw 'Invalid guest job' }
$work = 'C:\P07-' + $Session.ToString()
$report = [ordered]@{session=$job.session; mode=$job.mode; identity='Sandbox SYSTEM / HKCU';
    startedUtc=[DateTime]::UtcNow.ToString('o'); complete=$false; error=''; protocol=[ordered]@{};
    brand=[ordered]@{}; observations=[ordered]@{}; processes=@()}
$protocols = @('modrinth','curseforge','lunalauncher')
$product = 'Software\LunaLauncher'
$arp = 'Software\Microsoft\Windows\CurrentVersion\Uninstall\LunaLauncher'
$classes = 'Software\Classes'
$cu = [Microsoft.Win32.Registry]::CurrentUser
$nsis = $job.mode -eq 'nsis'
$installer = "$work\installer.exe"
$utf8 = New-Object System.Text.UTF8Encoding($false)

function Read-Value([string]$Path, [string]$Name = '') {
    $key = $cu.OpenSubKey($Path)
    if ($null -eq $key) { return $null }
    try {
        if ($key.GetValueNames() -notcontains $Name) { return $null }
        if ($key.GetValueKind($Name) -ne [Microsoft.Win32.RegistryValueKind]::String) { return '<not REG_SZ>' }
        return $key.GetValue($Name)
    } finally { $key.Dispose() }
}
function Has-Key([string]$Path) {
    $key = $cu.OpenSubKey($Path)
    if ($null -eq $key) { return $false }
    $key.Dispose(); return $true
}
function Set-Fixture([string]$Path, [string]$Name, [string]$Value) {
    $key = $cu.OpenSubKey($Path,$true)
    if ($null -eq $key) { throw "Missing fixture key: $Path" }
    try { $key.SetValue($Name,$Value,[Microsoft.Win32.RegistryValueKind]::String) } finally { $key.Dispose() }
}
function Handler([string]$Scheme) { Read-Value "$classes\$Scheme\shell\open\command" }
function Has-Protocol([string]$Scheme) {
    $value = Read-Value "$classes\$Scheme" 'URL Protocol'
    return ($null -ne $value -and $value -ceq '')
}
function Run-File([string]$File, [string]$Arguments, [string]$Step) {
    if (-not $File.StartsWith($work+'\',[StringComparison]::OrdinalIgnoreCase) -or
        -not (Test-Path -LiteralPath $File -PathType Leaf)) { throw "Missing local executable: $Step" }
    $stderr = "$work\$Step.err"
    $p = Start-Process -FilePath $File -ArgumentList $Arguments -WorkingDirectory $work -WindowStyle Hidden -PassThru -RedirectStandardError $stderr
    $null = $p.Handle
    if (-not $p.WaitForExit(180000)) { throw "Timed out: $Step" }
    $report.processes += [ordered]@{step=$Step; exitCode=$p.ExitCode}
    if ($p.ExitCode -ne 0) {
        $detail = [IO.File]::ReadAllText($stderr)
        throw "$Step exited $($p.ExitCode): $($detail.Substring(0,[Math]::Min(500,$detail.Length)))"
    }
}
function Install-Case([string]$Dir, [string]$CaseName) {
    if ($nsis) {
        # NSIS requires the unquoted /D=... argument last, including spaces.
        $params = '/S /NoShortcuts /D=' + $Dir
    } else {
        $params = '--install --no-launch --no-add-to-path --install-dir "' + $Dir + '"'
        if ($job.mode -eq 'shell') { $params += ' --payload "' + $work + '\payload.zip"' }
    }
    Run-File $installer $params "$CaseName.install"
    $exe = "$Dir\lunalauncher.exe"
    if (-not (Test-Path -LiteralPath $exe -PathType Leaf)) { throw "Missing installed launcher: $CaseName" }
    $hash = (Get-FileHash -LiteralPath $exe).Hash.ToLowerInvariant()
    if ($CaseName -eq 'owned') {
        $info = (Get-Item -LiteralPath $exe).VersionInfo
        $report.observations.launcherHash = $hash
        $report.observations.product = $info.ProductName
        $report.observations.peVersion = $info.ProductVersion
        $report.brand.product = $info.ProductName -ceq 'Luna Launcher'
        $report.brand.description = $info.FileDescription -ceq 'Luna Launcher'
        $report.brand.peVersion = $info.ProductVersion -ceq ($job.expectedVersion + '.0')
        if ($job.mode -eq 'shell') { $report.brand.payloadIdentity = $hash -eq $job.hashes.'lunalauncher.exe' }
        if ($job.PSObject.Properties.Name -contains 'referenceLauncher') { $report.brand.reference = $hash -eq $job.referenceLauncher }
        if ($job.PSObject.Properties.Name -contains 'manifestNeo') {
            $report.brand.neoMatchesManifest = (Test-Path -LiteralPath "$Dir\luna-neo-ui.exe") -eq $job.manifestNeo
        }
    } else { $report.brand["$CaseName.sameBinary"] = $hash -eq $report.observations.launcherHash }
    if ($CaseName -eq 'portable') { return }
    $command = '"' + $exe + '" "%1"'
    $report.protocol["$CaseName.installDir"] = (Read-Value $product 'InstallDir') -ieq $Dir
    foreach ($scheme in $protocols) {
        $report.protocol["$CaseName.$scheme.urlProtocol"] = Has-Protocol $scheme
        $report.protocol["$CaseName.$scheme.command"] = (Handler $scheme) -ceq $command
    }
    $report.observations["$CaseName.command"] = Handler 'modrinth'
    $report.observations["$CaseName.expected"] = $command
    if ($CaseName -eq 'owned') {
        $version = Read-Value $arp 'DisplayVersion'
        $report.observations.displayVersion = $version
        $report.brand.displayVersion = $version -match ('^' + [regex]::Escape($job.expectedVersion) + '(?:[-+.]|$)')
        $report.brand.displayName = (Read-Value $arp 'DisplayName') -ceq 'Luna Launcher'
        $report.brand.publisher = (Read-Value $arp 'Publisher') -ceq 'Luna Launcher Contributors'
        $report.brand.icon = (Read-Value $arp 'DisplayIcon') -ieq $exe
        $report.brand.location = (Read-Value $arp 'InstallLocation') -ieq $Dir
        $quiet = if ($nsis) { '"' + $Dir + '\uninstall.exe" /S _?=' + $Dir }
                 else { '"' + $Dir + '\luna-installer-shell.exe" --uninstall "' + $Dir + '"' }
        $report.brand.quietUninstall = (Read-Value $arp 'QuietUninstallString') -ceq $quiet
        if (-not $nsis) {
            $report.brand.installedShell = (Get-FileHash -LiteralPath "$Dir\luna-installer-shell.exe").Hash -ieq $job.hashes.'installer.exe'
            $report.brand.config = Test-Path -LiteralPath "$Dir\.luna-install.json"
        }
    }
}
function Uninstall-Case([string]$Dir, [string]$CaseName) {
    # Never execute a registry-provided command. Use the known installed file and exact arguments.
    if ($nsis) { $tool = "$Dir\uninstall.exe"; $params = '/S _?=' + $Dir }
    else { $tool = "$Dir\luna-installer-shell.exe"; $params = '--uninstall "' + $Dir + '"' }
    $data = "$Dir\UserData"
    [void][IO.Directory]::CreateDirectory($data)
    [IO.File]::WriteAllText("$data\keep.txt",$job.session)
    Run-File $tool $params "$CaseName.uninstall"
    $until = [DateTime]::UtcNow.AddSeconds(40)
    do {
        $pending = (Test-Path -LiteralPath "$Dir\lunalauncher.exe") -or
                   (-not $nsis -and ((Test-Path -LiteralPath $tool) -or (Test-Path -LiteralPath "$Dir\.luna-install.json")))
        if ($pending) { Start-Sleep -Milliseconds 250 }
    } while ($pending -and [DateTime]::UtcNow -lt $until)
    $report.protocol["$CaseName.removedFiles"] = -not $pending
    $report.protocol["$CaseName.preservedUserData"] = (Test-Path -LiteralPath "$data\keep.txt") -and
        ([IO.File]::ReadAllText("$data\keep.txt") -ceq $job.session)
}
try {
    if (Test-Path -LiteralPath $work) { throw 'Non-fresh directory' }
    [void][IO.Directory]::CreateDirectory($work)
    foreach ($name in $job.hashes.PSObject.Properties.Name) {
        if ($name -notin 'installer.exe','lunalauncher.exe') { throw 'Unexpected input' }
        Copy-Item -LiteralPath "C:\P07In\$name" -Destination "$work\$name"
        if ((Get-FileHash -LiteralPath "$work\$name").Hash -ine $job.hashes.$name) { throw 'Guest input hash mismatch' }
    }
    foreach ($path in @($product,$arp,"$classes\modrinth","$classes\curseforge","$classes\lunalauncher")) {
        if (Has-Key $path) { throw "Non-fresh guest HKCU: $path" }
    }
    if ($job.mode -eq 'shell') {
        # The external ZIP is a one-file fixture, not a newly built SFX or a runnable distribution.
        Compress-Archive -LiteralPath "$work\lunalauncher.exe" -DestinationPath "$work\payload.zip" -CompressionLevel NoCompression
    }
    $first = "$work\Luna 测试 (1)"
    Install-Case $first 'owned'
    if (-not $nsis) {
        $cfg = Get-ChildItem -LiteralPath "$env:APPDATA\LunaLauncher" -Recurse -File -Filter installer.json |
            Where-Object { (Get-Content -Raw -Encoding UTF8 -LiteralPath $_.FullName | ConvertFrom-Json).install_dir -ieq $first } |
            Select-Object -First 1
        if ($null -eq $cfg) { throw 'Cannot locate saved guest installer configuration' }
        $cfgPath = $cfg.FullName
    }
    Uninstall-Case $first 'owned'
    $report.observations.afterOwned = Handler 'modrinth'
    $report.protocol.ownedRemoved = -not (Has-Key "$classes\modrinth")
    $report.protocol.productRemoved = -not (Has-Key $product) -and -not (Has-Key $arp)
    foreach ($scheme in 'curseforge','lunalauncher') {
        $left = Has-Key "$classes\$scheme"
        $report.observations["owned.$scheme.remaining"] = $left
        if (-not $nsis) { $report.protocol["owned.$scheme.removed"] = -not $left }
    }
    if (-not $nsis) {
        $portable = "$work\Portable Luna"
        [void][IO.Directory]::CreateDirectory((Split-Path -Parent $cfgPath))
        $seed = @{install_dir=$portable; portable_mode=$true; start_menu_shortcuts=$false} | ConvertTo-Json
        [IO.File]::WriteAllText($cfgPath,$seed,$utf8)
        Install-Case $portable 'portable'
        $report.protocol.portableMarker = Test-Path -LiteralPath "$portable\portable.txt"
        $report.protocol.portableNotRegistered = -not (Has-Key $product) -and -not (Has-Key $arp) -and
            -not (Has-Key "$classes\modrinth") -and -not (Has-Key "$classes\curseforge") -and -not (Has-Key "$classes\lunalauncher")
        Uninstall-Case $portable 'portable'
    }
    $second = "$work\Luna takeover"
    Install-Case $second 'takeover'
    $foreign = '"C:\Other Launcher\other.exe" "%1"'
    Set-Fixture "$classes\modrinth\shell\open\command" '' $foreign
    Uninstall-Case $second 'takeover'
    $report.observations.afterTakeover = Handler 'modrinth'
    $report.protocol.foreignPreserved = (Has-Protocol 'modrinth') -and (Handler 'modrinth') -ceq $foreign
    $third = "$work\Luna changed args"
    Install-Case $third 'arguments'
    $changed = '"' + $third + '\lunalauncher.exe" --other "%1"'
    Set-Fixture "$classes\modrinth\shell\open\command" '' $changed
    Uninstall-Case $third 'arguments'
    $report.observations.afterArguments = Handler 'modrinth'
    $report.protocol.changedArgsPreserved = (Has-Protocol 'modrinth') -and (Handler 'modrinth') -ceq $changed
    $fourth = "$work\Luna different owner"
    Install-Case $fourth 'owner'
    $expected = Handler 'modrinth'
    Set-Fixture $product 'InstallDir' "$work\Other install"
    Uninstall-Case $fourth 'owner'
    $report.observations.afterOwner = Handler 'modrinth'
    $report.protocol.otherOwnerPreserved = (Has-Protocol 'modrinth') -and (Handler 'modrinth') -ceq $expected
    $report.observations.otherOwnerProductRetained = (Read-Value $product 'InstallDir') -ieq "$work\Other install"
    if (-not $nsis) { $report.protocol.otherOwnerProductRetained = $report.observations.otherOwnerProductRetained }
    $report.complete = $true
} catch {
    $report.error = "line $($_.InvocationInfo.ScriptLineNumber): $($_.Exception.Message)"
} finally {
    $report.finishedUtc = [DateTime]::UtcNow.ToString('o')
    [IO.File]::WriteAllText('C:\P07Out\result.json',($report | ConvertTo-Json -Depth 8),$utf8)
    [IO.File]::WriteAllText('C:\P07Out\done',$job.session,$utf8)
}
