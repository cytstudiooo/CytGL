# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
<#
.SYNOPSIS
    Record the demo pages on the PC and encode them as animated GIFs.

.DESCRIPTION
    Three steps, all of them already existing pieces of the project:

      1. build the host test suite (the real framework + the real App/ pages, with
         the panel replaced by a memory array) and the `anim_frames` recorder;
      2. run `anim_frames` once per scene, which writes every frame of that scene
         as a PPM into build/host/gifs/<scene>/;
      3. run `tools/ppm2gif.py` on each frame directory, writing one GIF.

    Nothing here needs a board, a debugger or a camera, and nothing in `src/` or
    `examples/` knows that GIFs exist: the recorder is a host program and the
    encoder is a Python script. Both are documented in the README, section 9.

    The frames are large (a 240-frame scene is ~40 MB of PPM) and useless once the
    GIF exists, so they are deleted unless -KeepFrames is passed.

.EXAMPLE
    tools/make_gifs.ps1
    Record every scene and write the GIFs next to the other documentation images.

.EXAMPLE
    tools/make_gifs.ps1 -Scenes bullet,clock -Scale 2 -KeepFrames
    Only two scenes, upscaled 2x with NEAREST, and keep the frames for inspection.

.EXAMPLE
    tools/make_gifs.ps1 -Scenes trans -Colors 96 -DelayCs 4
    A smaller palette, and override the delay the recorder recommended.
#>
[CmdletBinding()]
param(
    # Where the host (PC) build lives. Created if missing.
    [string]$BuildDir = "build/host",

    # Where the GIFs go. The default is the demo documentation's image folder, which
    # is where the other PC-rendered frames already live.
    [string]$OutDir = "examples/STM32G431CBU6_CytStudio_Demo/docs/images/gifs",

    # Which scenes to record: menu, trans, clock, flip, smash, bullet, overlay, or "all".
    [string[]]$Scenes = @("menu", "trans", "clock", "flip", "smash", "bullet", "overlay"),

    # Palette size handed to ppm2gif.py.
    [int]$Colors = 128,

    # Palette dithering: none (default, smallest), fs or ordered.
    [ValidateSet("none", "fs", "ordered")]
    [string]$Dither = "none",

    # Integer NEAREST upscale of the GIF (1 = native 320x172).
    [double]$Scale = 1,

    # Override the per-frame delay in 1/100 s. 0 = use what the recorder recommends.
    [int]$DelayCs = 0,

    # Keep the PPM frames after encoding them.
    [switch]$KeepFrames,

    # Skip the CMake configure/build step (the recorder is already built).
    [switch]$NoBuild
)

$ErrorActionPreference = "Stop"

# Resolve everything against the repository root, so the script works from anywhere.
$repo = Split-Path -Parent $PSScriptRoot
$buildPath = Join-Path $repo $BuildDir
$outPath = Join-Path $repo $OutDir
$framesRoot = Join-Path $buildPath "gifs"

Write-Host "CytGL GIF pipeline"
Write-Host "  repo      : $repo"
Write-Host "  build dir : $buildPath"
Write-Host "  gif out   : $outPath"

# ---------------------------------------------------------------------------
# 1. Build the recorder
# ---------------------------------------------------------------------------
if (-not $NoBuild) {
    if (-not (Test-Path (Join-Path $buildPath "CMakeCache.txt"))) {
        Write-Host "`n[1/3] configuring $BuildDir ..."
        # Ninja when it is there (it is what the rest of this project's scripting
        # assumes), otherwise let CMake pick the default generator of the platform.
        $generator = if (Get-Command ninja -ErrorAction SilentlyContinue) { @("-G", "Ninja") } else { @() }
        cmake -B $buildPath -DCYTGL_BUILD_TESTS=ON -DCYTGL_BUILD_EXT=ON @generator | Out-Host
        if ($LASTEXITCODE -ne 0) { throw "cmake configure failed" }
    }
    Write-Host "`n[1/3] building the frame recorder ..."
    cmake --build $buildPath --target anim_frames | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "build failed" }
} else {
    Write-Host "`n[1/3] build skipped (-NoBuild)"
}

$recorder = Join-Path $buildPath "anim_frames.exe"
if (-not (Test-Path $recorder)) { $recorder = Join-Path $buildPath "anim_frames" }
if (-not (Test-Path $recorder)) { throw "anim_frames was not built into $buildPath" }

$python = (Get-Command python -ErrorAction SilentlyContinue)
if ($null -eq $python) { throw "python is not on PATH (tools/ppm2gif.py needs it, with Pillow)" }
$encoder = Join-Path $repo "tools/ppm2gif.py"
if (-not (Test-Path $encoder)) { throw "missing $encoder" }

New-Item -ItemType Directory -Force -Path $outPath | Out-Null

# ---------------------------------------------------------------------------
# 2 + 3. Record and encode
# ---------------------------------------------------------------------------
$wanted = @()
foreach ($scene in $Scenes) {
    if ($scene -eq "all") {
        $wanted += @("menu", "trans", "clock", "flip", "smash", "bullet", "overlay")
    } else {
        $wanted += $scene
    }
}

$results = @()
foreach ($scene in $wanted) {
    $frameDir = Join-Path $framesRoot $scene
    if (Test-Path $frameDir) { Remove-Item -Recurse -Force $frameDir }
    New-Item -ItemType Directory -Force -Path $frameDir | Out-Null

    Write-Host "`n[2/3] recording scene `"$scene`" ..."
    # The recorder is run from the build directory, which is also where the tests
    # run: all of its relative paths then mean the same thing they mean under ctest.
    $log = Join-Path $frameDir "recorder.log"
    Push-Location $buildPath
    try {
        & $recorder $scene $frameDir 2>&1 | Tee-Object -FilePath $log | Select-String -Pattern '^==|^===|^\s+round:' | ForEach-Object { $_.Line }
    } finally {
        Pop-Location
    }
    if ($LASTEXITCODE -ne 0) { throw "anim_frames $scene failed (see $log)" }

    $count = (Get-ChildItem $frameDir -Filter *.ppm).Count
    if ($count -eq 0) { throw "scene $scene produced no frames (see $log)" }

    Write-Host "[3/3] encoding $count frames -> $scene.gif"
    $gif = Join-Path $outPath "$scene.gif"
    # NOT `$args`: that is PowerShell's own automatic variable.
    $encodeArgs = @($encoder, $frameDir, "-o", $gif, "--colors", $Colors, "--dither", $Dither)
    if ($Scale -ne 1) { $encodeArgs += @("--scale", $Scale) }
    if ($DelayCs -gt 0) { $encodeArgs += @("--delay-cs", $DelayCs) }
    & $python.Source @encodeArgs | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "ppm2gif.py failed for scene $scene" }

    $results += [pscustomobject]@{
        Scene  = $scene
        Frames = $count
        Size   = [math]::Round((Get-Item $gif).Length / 1KB, 0)
    }

    if (-not $KeepFrames) { Remove-Item -Recurse -Force $frameDir }
}

Write-Host "`nGIFs in $outPath :"
$results | Format-Table -AutoSize | Out-Host
Write-Host ("total: {0} KiB" -f (($results | Measure-Object -Property Size -Sum).Sum))
