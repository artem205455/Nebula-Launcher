# Read-only verification of the embedded Nebula/Stein runtime on Windows 11.
#
# This script was prepared without a Windows 11 machine available, so it has not
# been executed yet. It never edits the installation or the game folder: it
# checks what the launcher wrote, copies logs and listings into -EvidenceDir,
# and exits non-zero on any FAIL. HUD, ClickGUI and the recovery dialogs stay
# manual checks; this script does not claim to prove them.
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][string]$InstallDir,
    [Parameter(Mandatory = $true)][string]$GameDir,
    [Parameter(Mandatory = $true)][string]$EvidenceDir
)

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem

$results = New-Object System.Collections.Generic.List[object]
$failures = 0

function Add-Check {
    param([string]$Name, [bool]$Passed, [string]$Detail)
    $result = 'FAIL'
    if ($Passed) { $result = 'PASS' }
    $results.Add([pscustomobject]@{ check = $Name; result = $result; detail = $Detail })
    if (-not $Passed) { $script:failures = $script:failures + 1 }
    Write-Host ("{0,-34} {1}  {2}" -f $Name, $result, $Detail)
}

function Read-JsonFile {
    param([string]$Path)
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $null }
    try {
        return (Get-Content -LiteralPath $Path -Raw -Encoding UTF8 | ConvertFrom-Json)
    } catch {
        return $null
    }
}

function Get-Sha256Hex {
    param([string]$Path)
    return (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
}

if (-not (Test-Path -LiteralPath $InstallDir -PathType Container)) {
    throw "InstallDir not found: $InstallDir"
}
if (-not (Test-Path -LiteralPath $GameDir -PathType Container)) {
    throw "GameDir not found: $GameDir"
}
New-Item -ItemType Directory -Force -Path $EvidenceDir | Out-Null
$InstallDir = (Resolve-Path -LiteralPath $InstallDir).Path.TrimEnd('\')
$GameDir = (Resolve-Path -LiteralPath $GameDir).Path.TrimEnd('\')

# 1. The launcher installation and its own digests.
$launcherFiles = @(
    'Nebula.exe', 'NebulaUpdater.exe', 'manifest.json', 'SHA256SUMS',
    'Nebula.Security.dll', 'Nebula.Network.dll', 'Nebula.Storage.dll',
    'Nebula.Auth.dll', 'Nebula.Skins.dll', 'Nebula.Minecraft.dll',
    'Nebula.Core.dll', 'Nebula.UI.dll', 'platforms\qwindows.dll'
)
$missing = @()
foreach ($relative in $launcherFiles) {
    if (-not (Test-Path -LiteralPath (Join-Path $InstallDir $relative) -PathType Leaf)) {
        $missing += $relative
    }
}
$detail = 'all launcher files exist'
if ($missing.Count -gt 0) { $detail = 'missing: ' + ($missing -join ', ') }
Add-Check 'launcher-files' ($missing.Count -eq 0) $detail

$sumsPath = Join-Path $InstallDir 'SHA256SUMS'
$sumProblems = @()
$sumCount = 0
if (Test-Path -LiteralPath $sumsPath -PathType Leaf) {
    foreach ($line in (Get-Content -LiteralPath $sumsPath)) {
        if ([string]::IsNullOrWhiteSpace($line)) { continue }
        if ($line -match '^([0-9a-fA-F]{64})\s+\*?(.+)$') {
            $expected = $Matches[1].ToLowerInvariant()
            $relative = $Matches[2].Trim()
            $path = Join-Path $InstallDir $relative
            if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
                $sumProblems += ($relative + ' missing')
                continue
            }
            $actual = Get-Sha256Hex $path
            if ($actual -ne $expected) { $sumProblems += ($relative + ' digest mismatch') }
            $sumCount = $sumCount + 1
        } else {
            $sumProblems += ('unparsed line: ' + $line)
        }
    }
} else {
    $sumProblems += 'SHA256SUMS missing'
}
if ($sumProblems.Count -eq 0 -and $sumCount -eq 0) {
    $sumProblems += 'SHA256SUMS names no file'
}
$sumDetail = 'all ' + $sumCount + ' files match'
if ($sumProblems.Count -gt 0) { $sumDetail = $sumProblems -join '; ' }
Add-Check 'launcher-sha256sums' ($sumProblems.Count -eq 0) $sumDetail

# 2. The Stein Loader profile and the Java 25 runtime.
$profilePath = Join-Path $GameDir 'versions\1.8.9-SteinLoader\1.8.9-SteinLoader.json'
$profile = Read-JsonFile $profilePath
$profileOk = $false
$profileDetail = 'profile json missing or unreadable'
if ($null -ne $profile) {
    $profileDetail = 'id=' + [string]$profile.id + ' mainClass=' + [string]$profile.mainClass
    $profileOk = (([string]$profile.id -eq '1.8.9-SteinLoader') -and
        ([string]$profile.mainClass -eq 'dev.xavier.stein.bridge.launch.Main'))
}
Add-Check 'stein-profile' $profileOk $profileDetail

$runtimeDir = Join-Path $GameDir 'versions\1.8.9-SteinLoader\runtime'
$javaFound = @(Get-ChildItem -LiteralPath $runtimeDir -Recurse -Filter 'java.exe' -File `
    -ErrorAction SilentlyContinue | Where-Object { $_.Directory.Name -eq 'bin' } | Select-Object -First 1)
$javaOk = $false
$javaDetail = 'java.exe not found under ' + $runtimeDir
if ($javaFound.Count -gt 0) {
    $javaPath = $javaFound[0].FullName
    $versionText = (& $javaPath -version 2>&1 | Out-String)
    $javaDetail = ($versionText -replace '\s+', ' ').Trim()
    $javaOk = ($versionText -match 'version "25\.')
}
Add-Check 'java-25-runtime' $javaOk $javaDetail

# 3. The embedded client inside the runtime, never in mods/.
$clientJar = Join-Path $GameDir 'versions\1.8.9-SteinLoader\nebula\NebulaClient.jar'
$jarOk = $false
$jarDetail = 'NebulaClient.jar missing'
$entryProblems = @()
$requiredEntries = @(
    'steinmod.json',
    'com/nebula/client/Nebula.class',
    'dev/xavier/stein/loader/Boot.class',
    'dev/xavier/stein/loader/Boot$Result.class'
)
if (Test-Path -LiteralPath $clientJar -PathType Leaf) {
    $zip = $null
    try {
        $zip = [System.IO.Compression.ZipFile]::OpenRead($clientJar)
        $names = @($zip.Entries | ForEach-Object { $_.FullName })
        foreach ($requiredEntry in $requiredEntries) {
            if ($names -notcontains $requiredEntry) {
                $entryProblems += ('missing ' + $requiredEntry)
            }
        }
        $gameClasses = @($names | Where-Object {
            $_ -like 'net/minecraft/*' -or $_ -like 'net/minecraftforge/*'
        })
        if ($gameClasses.Count -gt 0) {
            $entryProblems += ('bundles ' + $gameClasses.Count + ' game classes')
        }
        $steinmodEntry = $zip.GetEntry('steinmod.json')
        if ($null -ne $steinmodEntry) {
            $reader = New-Object System.IO.StreamReader($steinmodEntry.Open())
            try {
                $steinmod = $reader.ReadToEnd() | ConvertFrom-Json
            } finally {
                $reader.Dispose()
            }
            if (([string]$steinmod.id -ne 'nebula') -or
                ([string]$steinmod.entry -ne 'com.nebula.client.Nebula')) {
                $entryProblems += 'steinmod.json names another id or entry'
            }
        }
    } catch {
        $entryProblems += ('zip error: ' + $_.Exception.Message)
    } finally {
        if ($null -ne $zip) { $zip.Dispose() }
    }
    if ($entryProblems.Count -eq 0) {
        $jarOk = $true
        $jarDetail = 'entries valid, no game classes'
    } else {
        $jarDetail = $entryProblems -join '; '
    }
}
Add-Check 'embedded-client-jar' $jarOk $jarDetail

$bootDir = Join-Path $GameDir 'versions\1.8.9-SteinLoader\nebula\boot\dev\xavier\stein\loader'
$bootMissing = @()
foreach ($name in @('Boot.class', 'Boot$Result.class')) {
    if (-not (Test-Path -LiteralPath (Join-Path $bootDir $name) -PathType Leaf)) {
        $bootMissing += $name
    }
}
$bootDetail = 'Boot.class and Boot$Result.class exist'
if ($bootMissing.Count -gt 0) { $bootDetail = 'missing ' + ($bootMissing -join ', ') }
Add-Check 'embedded-boot-classes' ($bootMissing.Count -eq 0) $bootDetail

$record = Read-JsonFile (Join-Path $GameDir '.nebula\client.json')
$recordOk = $false
$recordDetail = 'client.json missing or unreadable'
if (($null -ne $record) -and (Test-Path -LiteralPath $clientJar -PathType Leaf)) {
    $relative = ([string]$record.jar).Replace('\', '/')
    $expectedRelative = 'versions/1.8.9-SteinLoader/nebula/NebulaClient.jar'
    $jarHash = Get-Sha256Hex $clientJar
    $recordedHash = ([string]$record.jarSha256).ToLowerInvariant()
    $recordOk = (($relative -eq $expectedRelative) -and ($recordedHash -eq $jarHash))
    $recordDetail = 'jar=' + $relative + ' jarSha256 matches=' + ($recordedHash -eq $jarHash)
}
Add-Check 'client-record' $recordOk $recordDetail

$modsDir = Join-Path $GameDir 'mods'
$modFiles = @()
if (Test-Path -LiteralPath $modsDir -PathType Container) {
    $modFiles = @(Get-ChildItem -LiteralPath $modsDir -File | Sort-Object Name)
}
$modNames = @($modFiles | ForEach-Object { $_.Name })
$separate = @()
foreach ($modName in $modNames) {
    $lower = $modName.ToLowerInvariant()
    $folded = ($lower -replace '[-_ ]', '')
    $isClient = ($folded -like 'nebulaclient*') -and
        ($lower.EndsWith('.jar') -or $lower.EndsWith('.steinmod'))
    $isStein = (($folded -like 'steinloader*') -or ($folded -like 'steinbridge*') -or
        ($folded -like 'steingfx*')) -and $lower.EndsWith('.jar')
    if ($isClient -or $isStein) { $separate += $modName }
}
$modsDetail = 'mods/ has no separate Nebula or Stein file (' + $modNames.Count + ' other file(s))'
if ($separate.Count -gt 0) { $modsDetail = 'separate files: ' + ($separate -join ', ') }
Add-Check 'mods-no-separate-runtime' ($separate.Count -eq 0) $modsDetail

# 4. The launcher's records and the OpenGL launch line.
$launcherData = Join-Path $env:LOCALAPPDATA 'Nebula'
$settingsPath = Join-Path $launcherData 'launcher.json'
$settings = Read-JsonFile $settingsPath
$settingsOk = $false
$settingsDetail = 'launcher.json missing or unreadable'
if ($null -ne $settings) {
    $savedGameDir = ([string]$settings.gameDir).TrimEnd('\')
    $savedJava = [string]$settings.javaPath
    $javaExists = Test-Path -LiteralPath $savedJava -PathType Leaf
    $settingsOk = ($savedGameDir -eq $GameDir) -and $javaExists
    $settingsDetail = 'gameDir=' + $savedGameDir + ' javaPath exists=' + $javaExists
}
Add-Check 'launcher-settings' $settingsOk $settingsDetail

$settingsText = ''
if (Test-Path -LiteralPath $settingsPath -PathType Leaf) {
    $settingsText = Get-Content -LiteralPath $settingsPath -Raw -Encoding UTF8
}
$tokenLeak = ($settingsText -match '(?i)"(access|accessToken|refresh|refreshToken|password|token)"\s*:')
$tokenDetail = 'launcher.json holds no token field'
if ($tokenLeak) { $tokenDetail = 'launcher.json holds a token field' }
Add-Check 'launcher-json-no-token' (-not $tokenLeak) $tokenDetail

$logPath = Join-Path $launcherData 'logs\launcher.log'
$logOk = $false
$logDetail = 'launcher.log missing'
if (Test-Path -LiteralPath $logPath -PathType Leaf) {
    $logText = Get-Content -LiteralPath $logPath -Raw -Encoding UTF8
    $hasLaunch = $logText.Contains('launch:')
    $hasOpenGL = $logText.Contains('-Dsteinbridge.gfx.api=opengl')
    $hasVulkan = $logText.Contains('-Dsteinbridge.gfx.api=vulkan')
    $logOk = $hasLaunch -and $hasOpenGL -and (-not $hasVulkan)
    $logDetail = 'launch line=' + $hasLaunch + ' opengl=' + $hasOpenGL + ' vulkan=' + $hasVulkan
}
Add-Check 'launcher-log-opengl' $logOk $logDetail

# 5. Evidence: copy what was checked, never a vault file or a token.
$copyList = @(
    @{ Source = $logPath; Name = 'launcher.log' },
    @{ Source = (Join-Path $GameDir 'logs\latest.log'); Name = 'latest.log' },
    @{ Source = $profilePath; Name = '1.8.9-SteinLoader.json' },
    @{ Source = (Join-Path $GameDir '.nebula\client.json'); Name = 'client.json' },
    @{ Source = $settingsPath; Name = 'launcher.json' },
    @{ Source = (Join-Path $InstallDir 'manifest.json'); Name = 'manifest.json' },
    @{ Source = $sumsPath; Name = 'SHA256SUMS' }
)
foreach ($entry in $copyList) {
    if (Test-Path -LiteralPath $entry.Source -PathType Leaf) {
        Copy-Item -LiteralPath $entry.Source -Destination (Join-Path $EvidenceDir $entry.Name) -Force
    }
}
Set-Content -LiteralPath (Join-Path $EvidenceDir 'mods.txt') -Value $modNames -Encoding UTF8
$summary = [pscustomobject]@{
    generatedAt = (Get-Date).ToString('o')
    installDir = $InstallDir
    gameDir = $GameDir
    failures = $failures
    manualGuiChecks = 'PENDING - HUD, ClickGUI, repair, rollback and uninstall dialogs are manual'
    checks = $results
}
$summary | ConvertTo-Json -Depth 5 |
    Set-Content -LiteralPath (Join-Path $EvidenceDir 'verify-results.json') -Encoding UTF8

Write-Host ''
Write-Host ('Nebula embedded-runtime verification: {0} passed, {1} failed' -f
    ($results.Count - $failures), $failures)
Write-Host 'Manual checks stay PENDING until done on the Windows desktop.'
if ($failures -eq 0) { exit 0 } else { exit 1 }
