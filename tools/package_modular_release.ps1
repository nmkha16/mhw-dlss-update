<#
.SYNOPSIS
Builds a modular user-facing release ZIP for Monster Hunter: World DLSS/FSR/FG/DLSS5/Anti-Lag 2.

.DESCRIPTION
Packages the built binaries and staged vendor SDK DLLs into a modular folder layout
where each folder mirrors the Monster Hunter World game root so users only extract
the folders they need:
  1. Core Mod (Required)/
  2. NVIDIA DLSS & Frame Gen (NVIDIA GPUs)/
  3. AMD FSR 4 & FSR 3 FG (AMD, Intel, or NVIDIA + FSR3 FG)/
  4. Optional - dlssg_for_sm86 for RTX 20-30/
  5. Optional - MFG Unlocker for RTX 40/
  6. Optional - DLSS 5 Neural Rendering (NVIDIA)/
  README.txt

All third-party runtime DLLs are read from local staging/SDK folders and are never committed to git.
#>
param(
    [string]$Version = "0.41.2",
    [string]$BuildBinDir = "build\bin\Release",
    [string]$StagingDir = "local\staging\mhw_dlss",
    [string]$StreamlineSdkDir = "local\sdks\streamline-2.14.16",
    [string]$DlssgSm86Zip = "",
    [string]$MfgUnlockerDll = "",
    [string]$Dlss5Dll = "",
    [string]$OutDir = "local\release"
)

$ErrorActionPreference = "Stop"
$RepoRoot = Resolve-Path (Join-Path $PSScriptRoot "..")
Push-Location $RepoRoot

try {
    $pkgName = "MHW_DLSS_FSR_Mod_v$Version"
    $workDir = Join-Path $OutDir $pkgName
    $zipPath = Join-Path $OutDir "$pkgName.zip"

    if (Test-Path $workDir) { Remove-Item -Recurse -Force $workDir }
    if (Test-Path $zipPath) { Remove-Item -Force $zipPath }

    $coreDir   = Join-Path $workDir "1. Core Mod (Required)"
    $nvDir     = Join-Path $workDir "2. NVIDIA DLSS & Frame Gen (NVIDIA GPUs)"
    $fsrDir    = Join-Path $workDir "3. AMD FSR 4 & FSR 3 FG (AMD, Intel, or NVIDIA + FSR3 FG)"
    $sm86Dir   = Join-Path $workDir "4. Optional - dlssg_for_sm86 for RTX 20-30"
    $mfgDir    = Join-Path $workDir "5. Optional - MFG Unlocker for RTX 40"
    $dlss5Dir  = Join-Path $workDir "6. Optional - DLSS 5 Neural Rendering (NVIDIA)"

    New-Item -ItemType Directory -Force -Path (Join-Path $coreDir "mhw_dlss\licenses") | Out-Null
    New-Item -ItemType Directory -Force -Path (Join-Path $nvDir "mhw_dlss\licenses") | Out-Null
    New-Item -ItemType Directory -Force -Path (Join-Path $fsrDir "mhw_dlss\fsr") | Out-Null
    New-Item -ItemType Directory -Force -Path (Join-Path $fsrDir "mhw_dlss\licenses") | Out-Null

    # --- 1. Core Mod (Required) ---
    Copy-Item -Force (Join-Path $BuildBinDir "winmm.dll") (Join-Path $coreDir "winmm.dll")
    Copy-Item -Force (Join-Path $BuildBinDir "mhw_dlss.dll") (Join-Path $coreDir "mhw_dlss\mhw_dlss.dll")

    $defaultIni = @"
# Monster Hunter: World — DLSS / FSR / Frame Generation / DLSS 5 / Anti-Lag 2
# Press Insert in-game to open the settings overlay.

upscaler = dlss
dlss_mode = quality
dlss_scale = 77
dlss_model = transformer
dlss_preset = k
sharpness = 50

fg_provider = auto
frame_generation = 2x
frame_generation_plugin = auto
dynamic_target = display

reflex = boost
antilag2 = on
antilag2_max_fps = 0

dlss5 = off
dlss5_style = cinematic
dlss5_preset = 0
dlss5_passes = 1
dlss5_scale = 100
dlss5_skin = 1.00

overlay_key = insert
debug_log = off
language = en

runtime_dir = .
log_dir = logs
"@
    Set-Content -Path (Join-Path $coreDir "mhw_dlss\mhw_dlss.ini") -Value $defaultIni -Encoding UTF8

    foreach ($lic in @(
        @{ Src = "LICENSE"; Dst = "PROJECT-LICENSE.txt" },
        @{ Src = "THIRD_PARTY_NOTICES.md"; Dst = "THIRD_PARTY_NOTICES.md" },
        @{ Src = "third_party\imgui\LICENSE.txt"; Dst = "ImGui-MIT-LICENSE.txt" },
        @{ Src = "third_party\minhook\LICENSE.txt"; Dst = "MinHook-BSD2-LICENSE.txt" },
        @{ Src = "third_party\amd-antilag2\LICENSE.txt"; Dst = "AMD-AntiLag2-MIT-LICENSE.txt" }
    )) {
        if (Test-Path $lic.Src) {
            Copy-Item -Force $lic.Src (Join-Path $coreDir "mhw_dlss\licenses\$($lic.Dst)")
        }
    }

    # --- 2. NVIDIA DLSS & Frame Gen ---
    $nvDlls = @(
        "sl.interposer.dll",
        "sl.common.dll",
        "sl.reflex.dll",
        "sl.pcl.dll",
        "sl.dlss_g.dll",
        "nvngx_dlss.dll",
        "nvngx_dlssg.dll"
    )
    foreach ($dll in $nvDlls) {
        $src = Join-Path $StagingDir $dll
        if (-not (Test-Path $src)) { throw "Missing NVIDIA runtime DLL: $src" }
        Copy-Item -Force $src (Join-Path $nvDir "mhw_dlss\$dll")
    }
    foreach ($lic in @(
        @{ Src = (Join-Path $StreamlineSdkDir "license.txt"); Dst = "NVIDIA-Streamline-LICENSE.txt" },
        @{ Src = (Join-Path $StreamlineSdkDir "bin\x64\nvngx_dlss.license.txt"); Dst = "NVIDIA-DLSS-LICENSE.txt" },
        @{ Src = (Join-Path $StreamlineSdkDir "bin\x64\reflex.license.txt"); Dst = "NVIDIA-Reflex-LICENSE.txt" }
    )) {
        if (Test-Path $lic.Src) {
            Copy-Item -Force $lic.Src (Join-Path $nvDir "mhw_dlss\licenses\$($lic.Dst)")
        }
    }

    # --- 3. AMD FSR 4 & FSR 3 FG ---
    $fsrDlls = @(
        "amd_fidelityfx_loader_dx12.dll",
        "amd_fidelityfx_upscaler_dx12.dll",
        "amd_fidelityfx_framegeneration_dx12.dll"
    )
    foreach ($dll in $fsrDlls) {
        $src = Join-Path $StagingDir "fsr\$dll"
        if (-not (Test-Path $src)) { throw "Missing AMD FSR runtime DLL: $src" }
        Copy-Item -Force $src (Join-Path $fsrDir "mhw_dlss\fsr\$dll")
    }
    if (Test-Path "third_party\amd-antilag2\LICENSE.txt") {
        Copy-Item -Force "third_party\amd-antilag2\LICENSE.txt" (Join-Path $fsrDir "mhw_dlss\licenses\AMD-FidelityFX-MIT-LICENSE.txt")
    }

    # --- 4. Optional - dlssg_for_sm86 for RTX 20-30 ---
    if ($DlssgSm86Zip -and (Test-Path $DlssgSm86Zip)) {
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $sm86Out = Join-Path $sm86Dir "mhw_dlss\dlssg_sm86"
        New-Item -ItemType Directory -Force -Path $sm86Out | Out-Null
        $sm86Archive = [System.IO.Compression.ZipFile]::OpenRead((Resolve-Path $DlssgSm86Zip).Path)
        try {
            $sm86Files = @(
                "version.dll",
                "dlssg_sm86.ini",
                "dlssg_sm86/backend/sm86_backend.dll",
                "dlssg_sm86/kernels/fg_kernels.dll",
                "dlssg_sm86/runtime/nvngx_dlssg.dll",
                "LICENSE.md",
                "THIRD_PARTY_NOTICES.txt"
            )
            foreach ($entryName in $sm86Files) {
                $entry = $sm86Archive.GetEntry($entryName)
                if (-not $entry) {
                    if ($entryName -like "*.dll" -or $entryName -like "*.ini") {
                        throw "Missing required dlssg_for_sm86 entry: $entryName"
                    }
                    continue
                }
                $destPath = Join-Path $sm86Out ($entryName -replace "/", "\")
                New-Item -ItemType Directory -Force -Path (Split-Path -Parent $destPath) | Out-Null
                [System.IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $destPath, $true)
            }
        } finally {
            $sm86Archive.Dispose()
        }
    } else {
        Write-Warning "DlssgSm86Zip not provided or not found; skipping folder 4."
    }

    # --- 5. Optional - MFG Unlocker for RTX 40 ---
    if ($MfgUnlockerDll -and (Test-Path $MfgUnlockerDll)) {
        New-Item -ItemType Directory -Force -Path (Join-Path $mfgDir "mhw_dlss") | Out-Null
        Copy-Item -Force $MfgUnlockerDll (Join-Path $mfgDir "mhw_dlss\MFGUnlocker.dll")
    } else {
        Write-Warning "MFGUnlocker.dll not provided or not found; skipping folder 5."
    }

    # --- 6. Optional - DLSS 5 Neural Rendering ---
    if ($Dlss5Dll -and (Test-Path $Dlss5Dll)) {
        New-Item -ItemType Directory -Force -Path (Join-Path $dlss5Dir "mhw_dlss\dlss5") | Out-Null
        Copy-Item -Force $Dlss5Dll (Join-Path $dlss5Dir "mhw_dlss\dlss5\nvngx_dlssnr.dll")
    } else {
        Write-Warning "nvngx_dlssnr.dll not provided or not found; skipping folder 6."
    }

    # --- README.txt ---
    $readme = @"
Monster Hunter: World - DLSS / FSR 4 / Frame Generation / DLSS 5 / Anti-Lag 2 (v$Version)
========================================================================================
DirectX 12 only (enable DirectX 12 API in Monster Hunter: World Graphics settings).
This package uses NVIDIA DLSS, Streamline and Reflex, and AMD FidelityFX SDK 2.4.0 / Anti-Lag 2.
Third-party vendor DLLs are governed by their respective licenses in mhw_dlss\licenses\.

HOW TO INSTALL (Extract contents of each chosen folder into your Monster Hunter World folder)
---------------------------------------------------------------------------------------------
1. REQUIRED (Everyone):
   Open "1. Core Mod (Required)" and copy winmm.dll + the mhw_dlss folder into:
   ...\SteamLibrary\steamapps\common\Monster Hunter World\

2. NVIDIA GPU Users:
   Open "2. NVIDIA DLSS & Frame Gen (NVIDIA GPUs)" and copy its mhw_dlss folder into the game folder.
   - Optional (RTX 20 / 30 DLSS Frame Gen 2x-6x):
     Copy the contents of "4. Optional - dlssg_for_sm86 for RTX 20-30" into the game folder.
   - Optional (RTX 40 Multi-Frame Gen 2x-6x):
     Copy the contents of "5. Optional - MFG Unlocker for RTX 40" into the game folder.
     (Install ONLY ONE unlocker: dlssg_for_sm86 for RTX 20/30, or MFG Unlocker for RTX 40. RTX 50 needs neither.)
   - Optional (DLSS 5 Neural Rendering):
     Also copy the contents of "6. Optional - DLSS 5 Neural Rendering (NVIDIA)" into the game folder.
   - Optional (Use AMD FSR 3 FG alongside DLSS):
     Also copy the contents of "3. AMD FSR 4 & FSR 3 FG" into the game folder, then select
     FG Provider = "AMD FSR 3 / 4 FG (2x)" in the overlay and restart MHW.

3. AMD Radeon / Intel Arc Users (NO NVIDIA files needed!):
   Open "3. AMD FSR 4 & FSR 3 FG (AMD, Intel, or NVIDIA + FSR3 FG)" and copy its mhw_dlss folder
   into the game folder. (Skip folders 2, 4, 5, and 6.)
   - FSR 4 / FSR 3.1.6 upscaling, FSR 3/4 Frame Generation, and AMD Anti-Lag 2 (Radeon RX 5000+)
     are enabled automatically.

4. Stracker's Loader & ReShade Compatibility:
   - Works alongside Stracker's Loader (dinput8.dll).
   - For ReShade, install ReShade for DirectX 12 as d3d12.dll (recommended) or dxgi.dll in the
     game folder; winmm.dll automatically chain-loads ReShade.

CONTROLS
--------
- Press Insert in-game to open/close the mod menu.
- Languages tab: switch between English and Simplified Chinese (简体中文) live.
- Tools tab: Debug Log is Off by default; turn it On only when capturing logs for bug reports.

HOW TO UNINSTALL
----------------
Delete winmm.dll and the mhw_dlss\ folder from your Monster Hunter World directory.
"@
    Set-Content -Path (Join-Path $workDir "README.txt") -Value $readme -Encoding UTF8

    Compress-Archive -Path (Join-Path $workDir "*") -DestinationPath $zipPath -CompressionLevel Optimal
    Write-Host "Created modular release archive: $zipPath"
    Get-Item $zipPath | Select-Object FullName, @{Name='SizeMB';Expression={[math]::Round($_.Length / 1MB, 2)}}
} finally {
    Pop-Location
}
