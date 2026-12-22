<# :
@echo off
setlocal
title Monster Hunter: World - DLSS 4 / FSR 4 Auto-Installer
set "MHW_DROP_ARG=%~1"
set "MHW_SCRIPT_DIR=%~dp0"
powershell.exe -NoProfile -ExecutionPolicy Bypass -STA -Command "& ([ScriptBlock]::Create((Get-Content -LiteralPath '%~f0' -Raw)))"
set RC=%ERRORLEVEL%
if not defined MHW_NO_PAUSE (
  echo.
  pause
)
exit /b %RC%
#>
# Monster Hunter: World DLSS 4 / FSR 4 / Frame Generation / DLSS 5 Auto-Installer
# Usage: Drag MHW_DLSS_FSR_Mod_v*.zip onto Install_MHW_DLSS_FSR4.bat (or double-click it).
# Keep this file pure ASCII so Windows PowerShell 5.1 reads it cleanly in any system locale.

$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.IO.Compression.FileSystem
Add-Type -AssemblyName System.Windows.Forms

function Write-Info($msg) { Write-Host "  $msg" }
function Write-Ok($msg)   { Write-Host "  [OK]   $msg" -ForegroundColor Green }
function Write-Skip($msg) { Write-Host "  [SKIP] $msg" -ForegroundColor DarkGray }
function Write-Warn($msg) { Write-Host "  [!]    $msg" -ForegroundColor Yellow }
function Fail($msg)       { Write-Host ''; Write-Host "  [ERROR] $msg" -ForegroundColor Red; exit 1 }

Write-Host ''
Write-Host '  ============================================================' -ForegroundColor Cyan
Write-Host '   Monster Hunter: World - DLSS 4 / FSR 4 Auto-Installer' -ForegroundColor Cyan
Write-Host '  ============================================================' -ForegroundColor Cyan
Write-Host ''

# --- 0. Ensure game is not currently running ---
if (-not $env:MHW_TEST_GAME) {
    $running = Get-Process -Name 'MonsterHunterWorld' -ErrorAction SilentlyContinue
    if ($running) {
        Fail 'Monster Hunter: World is currently running. Please close the game first and try again.'
    }
}

# --- 1. Locate release ZIP ---
$zipPath = ''
if ($env:MHW_DROP_ARG -and (Test-Path -LiteralPath $env:MHW_DROP_ARG)) {
    if ($env:MHW_DROP_ARG -like '*.zip') {
        $zipPath = (Resolve-Path -LiteralPath $env:MHW_DROP_ARG).Path
    } else {
        Fail "Dropped file is not a .zip archive: $($env:MHW_DROP_ARG)"
    }
}

if (-not $zipPath -and $env:MHW_SCRIPT_DIR) {
    $found = Get-ChildItem -LiteralPath $env:MHW_SCRIPT_DIR -Filter 'MHW_DLSS_FSR_Mod*.zip' -File -ErrorAction SilentlyContinue |
             Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if ($found) { $zipPath = $found.FullName }
}

if (-not $zipPath) {
    Write-Info 'Select the MHW_DLSS_FSR_Mod_v*.zip release archive...'
    $ofd = New-Object System.Windows.Forms.OpenFileDialog
    $ofd.Title = 'Select MHW_DLSS_FSR_Mod_v*.zip'
    $ofd.Filter = 'MHW Mod Release (*.zip)|*.zip|All Files (*.*)|*.*'
    if ($env:MHW_SCRIPT_DIR -and (Test-Path -LiteralPath $env:MHW_SCRIPT_DIR)) {
        $ofd.InitialDirectory = $env:MHW_SCRIPT_DIR.TrimEnd('\')
    }
    if ($ofd.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) {
        Fail 'No release archive selected. Installation cancelled.'
    }
    $zipPath = $ofd.FileName
}
Write-Ok "Archive: $zipPath"

# --- 2. Locate Monster Hunter World game folder ---
function Test-MhwDir($dir) {
    return ($dir -and (Test-Path -LiteralPath (Join-Path $dir 'MonsterHunterWorld.exe')))
}

function Find-MhwGameDir {
    if ($env:MHW_TEST_GAME) {
        if (Test-MhwDir $env:MHW_TEST_GAME) { return (Resolve-Path -LiteralPath $env:MHW_TEST_GAME).Path }
        Fail "Test game path does not contain MonsterHunterWorld.exe: $($env:MHW_TEST_GAME)"
    }

    $cands = New-Object System.Collections.Generic.List[string]
    if ($env:MHW_SCRIPT_DIR) {
        $sdir = $env:MHW_SCRIPT_DIR.TrimEnd('\')
        $cands.Add($sdir)
        $parent = Split-Path -Parent $sdir
        if ($parent) { $cands.Add($parent) }
    }

    # Steam Uninstall registry for Monster Hunter: World (AppID 582010)
    foreach ($reg in @(
        'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 582010',
        'HKLM:\SOFTWARE\WOW6432Node\Microsoft\Windows\CurrentVersion\Uninstall\Steam App 582010'
    )) {
        try {
            $loc = (Get-ItemProperty -LiteralPath $reg -ErrorAction Stop).InstallLocation
            if ($loc) { $cands.Add($loc) }
        } catch {}
    }

    # Steam root + all libraryfolders.vdf libraries
    $steamRoots = New-Object System.Collections.Generic.List[string]
    foreach ($reg in @(
        'HKCU:\Software\Valve\Steam',
        'HKLM:\SOFTWARE\WOW6432Node\Valve\Steam',
        'HKLM:\SOFTWARE\Valve\Steam'
    )) {
        try {
            $props = Get-ItemProperty -LiteralPath $reg -ErrorAction Stop
            if ($props.SteamPath)   { $steamRoots.Add(($props.SteamPath -replace '/', '\')) }
            if ($props.InstallPath) { $steamRoots.Add(($props.InstallPath -replace '/', '\')) }
        } catch {}
    }
    $defaultSteam = Join-Path ${env:ProgramFiles(x86)} 'Steam'
    if ($defaultSteam) { $steamRoots.Add($defaultSteam) }

    foreach ($root in ($steamRoots | Select-Object -Unique)) {
        if (-not $root) { continue }
        $cands.Add((Join-Path $root 'steamapps\common\Monster Hunter World'))
        $vdf = Join-Path $root 'steamapps\libraryfolders.vdf'
        if (Test-Path -LiteralPath $vdf) {
            try {
                $content = Get-Content -LiteralPath $vdf -Raw -ErrorAction Stop
                foreach ($m in [regex]::Matches($content, '"path"\s+"([^"]+)"')) {
                    $lib = $m.Groups[1].Value -replace '\\\\', '\'
                    $cands.Add((Join-Path $lib 'steamapps\common\Monster Hunter World'))
                }
            } catch {}
        }
    }

    foreach ($c in ($cands | Select-Object -Unique)) {
        if (Test-MhwDir $c) { return (Resolve-Path -LiteralPath $c).Path }
    }
    return ''
}

$gameDir = Find-MhwGameDir
if (-not $gameDir) {
    Write-Warn 'Could not auto-detect Monster Hunter: World.'
    Write-Info 'Please select your Monster Hunter World folder (containing MonsterHunterWorld.exe)...'
    $fbd = New-Object System.Windows.Forms.FolderBrowserDialog
    $fbd.Description = 'Select your Monster Hunter World folder (containing MonsterHunterWorld.exe)'
    $fbd.ShowNewFolderButton = $false
    while ($true) {
        if ($fbd.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) {
            Fail 'No game folder selected. Installation cancelled.'
        }
        if (Test-MhwDir $fbd.SelectedPath) {
            $gameDir = $fbd.SelectedPath
            break
        }
        [System.Windows.Forms.MessageBox]::Show(
            "MonsterHunterWorld.exe was not found in:`n$($fbd.SelectedPath)`n`nPlease select the folder that contains MonsterHunterWorld.exe.",
            'MHW Auto-Installer',
            [System.Windows.Forms.MessageBoxButtons]::OK,
            [System.Windows.Forms.MessageBoxIcon]::Warning
        ) | Out-Null
    }
}
Write-Ok "Game Folder: $gameDir"

# --- 3. Detect GPU and choose vendor components ---
function Detect-GpuName {
    if ($env:MHW_TEST_GPU) { return $env:MHW_TEST_GPU }
    $names = @()
    try {
        $names = @(Get-CimInstance -ClassName Win32_VideoController -ErrorAction Stop | Select-Object -ExpandProperty Name)
    } catch {
        try {
            $names = @(Get-WmiObject -Class Win32_VideoController -ErrorAction Stop | Select-Object -ExpandProperty Name)
        } catch {}
    }
    $real = @($names | Where-Object {
        $_ -and ($_ -notmatch 'Microsoft Basic|Virtual|Parsec|Indirect|RDP|Citrix|VMware|Meta|LuminonCore')
    })
    if (-not $real) { $real = $names }
    # Prefer discrete NVIDIA or AMD Radeon or Intel Arc over generic iGPU
    $nv  = $real | Where-Object { $_ -match 'NVIDIA|GeForce|RTX|GTX|Quadro' } | Select-Object -First 1
    if ($nv) { return $nv }
    $amd = $real | Where-Object { $_ -match 'AMD|Radeon' -and $_ -notmatch 'Radeon\(TM\) Graphics$' } | Select-Object -First 1
    if ($amd) { return $amd }
    $arc = $real | Where-Object { $_ -match 'Intel.*Arc' } | Select-Object -First 1
    if ($arc) { return $arc }
    $anyAmd = $real | Where-Object { $_ -match 'AMD|Radeon' } | Select-Object -First 1
    if ($anyAmd) { return $anyAmd }
    return ($real | Select-Object -First 1)
}

$gpuName = Detect-GpuName
if (-not $gpuName) { $gpuName = 'Unknown GPU' }

$isNvidia  = ($gpuName -match 'NVIDIA|GeForce|RTX|GTX|Quadro|TITAN')
$isRtx50   = $isNvidia -and ($gpuName -match 'RTX\s*50\d\d')
$isRtx40   = $isNvidia -and (-not $isRtx50) -and ($gpuName -match 'RTX\s*40\d\d|RTX\s*[456]000\s*Ada|\bL40\b')
$isRtx2030 = $isNvidia -and (-not $isRtx50) -and (-not $isRtx40) -and ($gpuName -match 'RTX\s*[23]0\d\d|RTX\s*A\d+|Quadro\s*RTX|TITAN\s*RTX')

Write-Ok "Detected GPU: $gpuName"

# --- 4. Inspect archive prefixes and extract selected folders ---
$zip = $null
try {
    $zip = [System.IO.Compression.ZipFile]::OpenRead($zipPath)

    $pCore = '1. Core Mod (Required)/'
    $hasCore = $zip.Entries | Where-Object { ($_.FullName -replace '\\', '/') -like "*${pCore}mhw_dlss/mhw_dlss.dll" } | Select-Object -First 1
    if (-not $hasCore) {
        Fail 'This zip does not look like a valid MHW_DLSS_FSR_Mod release archive (missing 1. Core Mod (Required)/mhw_dlss/mhw_dlss.dll).'
    }
    $rootPrefix = ''
    $normCheck = $hasCore.FullName -replace '\\', '/'
    $idx = $normCheck.IndexOf($pCore)
    if ($idx -gt 0) { $rootPrefix = $normCheck.Substring(0, $idx) }

    # Helper: find a top-level modular folder prefix inside the ZIP by a marker file inside it
    function Find-ZipFolderPrefix($markerSuffix) {
        $match = $zip.Entries | Where-Object {
            $n = $_.FullName -replace '\\', '/'
            $n.StartsWith($rootPrefix, [System.StringComparison]::OrdinalIgnoreCase) -and
            $n.EndsWith($markerSuffix, [System.StringComparison]::OrdinalIgnoreCase)
        } | Select-Object -First 1
        if (-not $match) { return '' }
        $rel = ($match.FullName -replace '\\', '/').Substring($rootPrefix.Length)
        $slash = $rel.IndexOf('/')
        if ($slash -lt 0) { return '' }
        return $rel.Substring(0, $slash + 1)
    }

    $pNv    = Find-ZipFolderPrefix 'mhw_dlss/sl.interposer.dll'
    $pFsr   = Find-ZipFolderPrefix 'mhw_dlss/fsr/amd_fidelityfx_loader_dx12.dll'
    $pSm86  = Find-ZipFolderPrefix 'mhw_dlss/dlssg_sm86/version.dll'
    $pMfg   = Find-ZipFolderPrefix 'mhw_dlss/MFGUnlocker.dll'
    $pDlss5 = Find-ZipFolderPrefix 'mhw_dlss/dlss5/nvngx_dlssnr.dll'

    $selectedPrefixes = New-Object System.Collections.Generic.List[string]
    $selectedPrefixes.Add($pCore)

    $existingSm86 = (Test-Path -LiteralPath (Join-Path $gameDir 'mhw_dlss\dlssg_sm86\dlssg_sm86\backend\sm86_backend.dll')) -or
                    (Test-Path -LiteralPath (Join-Path $gameDir 'mhw_dlss\dlssg_sm86\backend\sm86_backend.dll')) -or
                    (Test-Path -LiteralPath (Join-Path $gameDir 'dlssg_sm86\backend\sm86_backend.dll'))
    $existingMfg  = Test-Path -LiteralPath (Join-Path $gameDir 'mhw_dlss\MFGUnlocker.dll')

    Write-Host ''
    Write-Info 'Planned installation:'
    Write-Ok   '1. Core Mod (winmm.dll, mhw_dlss.dll, default config & licenses)'
    if ($isNvidia) {
        if ($pNv) {
            $selectedPrefixes.Add($pNv)
            Write-Ok '2. NVIDIA DLSS 4 & Frame Generation (Streamline 2.14.16 + DLSS 310.9.16)'
        }
        if ($pFsr) {
            $selectedPrefixes.Add($pFsr)
            Write-Ok '3. AMD FSR 4 / 3.1.6 & FSR 3 FG (for DLSS + FSR 3 FG / live FSR switching)'
        }
        if ($isRtx50) {
            Write-Skip '4. Frame Gen Unlocker (not needed on RTX 50-series; native MFG is used)'
        } elseif ($isRtx2030) {
            if ($pSm86) {
                $selectedPrefixes.Add($pSm86)
                Write-Ok '4. dlssg_for_sm86 (auto-selected for RTX 20 / 30-series)'
                if ($existingMfg) {
                    Write-Warn 'Existing mhw_dlss\MFGUnlocker.dll detected; winmm.dll will prefer dlssg_for_sm86 on RTX 20/30 (you can delete MFGUnlocker.dll)'
                }
            } elseif ($existingSm86) {
                Write-Skip '4. MFG Unlocker (dlssg_for_sm86 already installed for RTX 20/30)'
            } elseif ($pMfg) {
                $selectedPrefixes.Add($pMfg)
                Write-Ok '4. MFG Unlocker (fallback for RTX 20 / 30-series; dlssg_for_sm86 not in archive)'
            }
        } elseif ($isRtx40) {
            if ($pMfg) {
                $selectedPrefixes.Add($pMfg)
                Write-Ok '4. MFG Unlocker (auto-selected for RTX 40-series)'
                if ($existingSm86) {
                    Write-Warn 'Existing dlssg_for_sm86 detected; winmm.dll will prefer MFG Unlocker on RTX 40 (you can delete mhw_dlss\dlssg_sm86)'
                }
            } else {
                Write-Skip '4. MFG Unlocker (not included in this archive)'
            }
        } else {
            Write-Skip '4. Frame Gen Unlocker (RTX 20 / 30 / 40-series only)'
        }
        if ($pDlss5) {
            $selectedPrefixes.Add($pDlss5)
            Write-Ok '5. DLSS 5 Neural Rendering (nvngx_dlssnr.dll)'
        }
    } else {
        if ($pFsr) { $selectedPrefixes.Add($pFsr) }
        Write-Skip '2. NVIDIA DLSS & Frame Gen (non-NVIDIA GPU)'
        Write-Ok   '3. AMD FSR 4 / 3.1.6 & FSR 3/4 Frame Generation + Anti-Lag 2'
        Write-Skip '4. Frame Gen Unlocker (NVIDIA RTX 20/30/40 only)'
        Write-Skip '5. DLSS 5 Neural Rendering (NVIDIA only)'
    }
    Write-Host ''

    # Backup pre-existing non-mod winmm.dll if present
    $existingWinmm = Join-Path $gameDir 'winmm.dll'
    $existingMod   = Join-Path $gameDir 'mhw_dlss\mhw_dlss.dll'
    if ((Test-Path -LiteralPath $existingWinmm) -and (-not (Test-Path -LiteralPath $existingMod))) {
        $stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
        $backupDir = Join-Path $gameDir "_mhw_dlss_backup\$stamp"
        New-Item -ItemType Directory -Force -Path $backupDir | Out-Null
        Copy-Item -LiteralPath $existingWinmm -Destination (Join-Path $backupDir 'winmm.dll') -Force
        Write-Warn "Backed up pre-existing winmm.dll to _mhw_dlss_backup\$stamp\winmm.dll"
    }

    $copied = 0
    foreach ($prefix in $selectedPrefixes) {
        $fullPrefix = $rootPrefix + $prefix
        foreach ($entry in $zip.Entries) {
            $norm = $entry.FullName -replace '\\', '/'
            if (-not $norm.StartsWith($fullPrefix, [System.StringComparison]::OrdinalIgnoreCase)) { continue }
            if ($norm.EndsWith('/')) { continue }

            $rel = $norm.Substring($fullPrefix.Length) -replace '/', '\'
            $dest = Join-Path $gameDir $rel

            # Preserve existing mhw_dlss.ini and dlssg_sm86.ini on upgrade
            if (($rel -ieq 'mhw_dlss\mhw_dlss.ini' -or $rel -ieq 'mhw_dlss\dlssg_sm86\dlssg_sm86.ini') -and (Test-Path -LiteralPath $dest)) {
                Write-Info "Preserved existing $rel"
                continue
            }

            $destDir = Split-Path -Parent $dest
            if ($destDir -and (-not (Test-Path -LiteralPath $destDir))) {
                New-Item -ItemType Directory -Force -Path $destDir | Out-Null
            }

            $inStream = $entry.Open()
            try {
                $outStream = [System.IO.File]::Open($dest, [System.IO.FileMode]::Create, [System.IO.FileAccess]::Write)
                try {
                    $inStream.CopyTo($outStream)
                } finally {
                    $outStream.Dispose()
                }
            } finally {
                $inStream.Dispose()
            }
            $copied++
        }
    }

    Write-Ok "Installed $copied files into $gameDir"
    Write-Host ''
    Write-Host '  Installation complete!' -ForegroundColor Green
    Write-Info '1. Enable DirectX 12 API in Monster Hunter: World (Options > Display).'
    Write-Info '2. Press Insert in-game to open the mod overlay.'
    Write-Info '3. To uninstall later, delete winmm.dll and the mhw_dlss folder.'
} finally {
    if ($zip) { $zip.Dispose() }
}
