param(
    [string]$GameBin64 = "",
    [ValidateSet("all", "autoloot", "loader")]
    [string]$Mod = "all",
    [switch]$SkipTests,
    [switch]$Reconfigure
)

$ErrorActionPreference = "Stop"

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vsPath = & $vswhere -latest -products * -property installationPath
if (-not $vsPath) {
    throw "Visual Studio Build Tools not found."
}

$vcvars = Join-Path $vsPath "VC\Auxiliary\Build\vcvars64.bat"
$cmake = Join-Path $vsPath "Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
if (-not (Test-Path $cmake)) {
    $cmake = (Get-Command cmake -ErrorAction Stop).Source
}

$root = $PSScriptRoot
$buildDir = Join-Path $root "build"
$distDir = Join-Path $root "dist"

$modDefs = [ordered]@{
    autoloot = @{
        Label     = "Nax-AutoLoot"
        Targets   = @("NaxAutoLoot", "nax_autoloot_tests")
        Binary    = "NaxAutoLoot.asi"
        Ini       = "NaxAutoLoot.ini"
        TestExe   = "nax_autoloot_tests.exe"
        AobScript = "tests\verify_binary_aobs.py"
    }
    loader = @{
        Label     = "winmm-loader"
        Targets   = @("winmm")
        Binary    = "winmm.dll"
        Ini       = $null
        TestExe   = $null
        AobScript = $null
    }
}

$selectedMods = if ($Mod -eq "all") { @($modDefs.Keys) } else { @($Mod) }

$cacheFile = Join-Path $buildDir "CMakeCache.txt"
$cmakeLists = Join-Path $root "CMakeLists.txt"
$needConfigure = $Reconfigure -or (-not (Test-Path $cacheFile)) -or ((Get-Item $cmakeLists).LastWriteTimeUtc -gt (Get-Item $cacheFile).LastWriteTimeUtc)

$buildTargetArgs = ""
if ($Mod -ne "all") {
    $targets = @()
    foreach ($m in $selectedMods) {
        $targets += $modDefs[$m].Targets
    }
    $buildTargetArgs = " --target " + ($targets -join " ")
}

$steps = @("`"$vcvars`" >nul")
if ($needConfigure) {
    $steps += "`"$cmake`" -S `"$root`" -B `"$buildDir`" -G `"NMake Makefiles`" -DCMAKE_BUILD_TYPE=Release"
}
$steps += "`"$cmake`" --build `"$buildDir`"$buildTargetArgs"
$cmd = $steps -join " && "
cmd.exe /c $cmd
if ($LASTEXITCODE -ne 0) {
    throw "CMake build failed with exit code $LASTEXITCODE."
}

New-Item -ItemType Directory -Force -Path $distDir | Out-Null
foreach ($m in $selectedMods) {
    $bin = $modDefs[$m].Binary
    Copy-Item (Join-Path $buildDir $bin) (Join-Path $distDir $bin) -Force
    if ($modDefs[$m].ContainsKey("ExtraBinaries")) {
        foreach ($eb in $modDefs[$m].ExtraBinaries) {
            Copy-Item (Join-Path $buildDir $eb) (Join-Path $distDir $eb) -Force
        }
    }
}
Copy-Item (Join-Path $root "LICENSE") (Join-Path $distDir "LICENSE") -Force
Copy-Item (Join-Path $root "THIRD-PARTY-NOTICES.txt") (Join-Path $distDir "THIRD-PARTY-NOTICES.txt") -Force
Copy-Item (Join-Path $root "README.md") (Join-Path $distDir "README.md") -Force

foreach ($m in $selectedMods) {
    $ini = $modDefs[$m].Ini
    $exe = $modDefs[$m].TestExe
    if ($ini -and $exe) {
        & (Join-Path $buildDir $exe) --write-default-ini (Join-Path $distDir $ini)
        if ($LASTEXITCODE -ne 0) {
            throw "Failed to generate default $ini."
        }
    }
    if ($m -eq "autoloot" -and $exe) {
        $langDir = Join-Path $distDir "NaxAutoLoot_lang"
        New-Item -ItemType Directory -Force -Path $langDir | Out-Null
        & (Join-Path $buildDir $exe) --write-lang-template (Join-Path $langDir "en.ini.template")
        if ($LASTEXITCODE -ne 0) {
            throw "Failed to generate language template."
        }
    }
}

if (-not $SkipTests) {
    foreach ($m in $selectedMods) {
        $exe = $modDefs[$m].TestExe
        if ($exe) {
            Write-Host "--- Running native C++ unit tests ($($modDefs[$m].Label)) ---"
            & (Join-Path $buildDir $exe)
            if ($LASTEXITCODE -ne 0) {
                throw "$($modDefs[$m].Label) native unit tests failed."
            }
        }
    }

    $pyCmd = if (Get-Command py -ErrorAction SilentlyContinue) { "py" } else { "python" }
    Write-Host "--- Running deterministic static and binary invariant checks ($Mod) ---"
    & $pyCmd (Join-Path $root "tests\verify_invariants.py") --mod $Mod
    if ($LASTEXITCODE -ne 0) {
        throw "Deterministic invariant verification failed."
    }

    if ($GameBin64 -and (Test-Path (Join-Path $GameBin64 "CrimsonDesert.exe"))) {
        foreach ($m in $selectedMods) {
            $script = $modDefs[$m].AobScript
            if ($script) {
                Write-Host "--- Running offline binary AOB and runtime verification ($($modDefs[$m].Label)) ---"
                & $pyCmd (Join-Path $root $script) (Join-Path $GameBin64 "CrimsonDesert.exe")
                if ($LASTEXITCODE -ne 0) {
                    throw "$($modDefs[$m].Label) offline binary verification failed."
                }
            }
        }
    }
}

if ($GameBin64) {
    if (-not (Test-Path $GameBin64)) {
        throw "Game bin64 directory does not exist: $GameBin64"
    }

    function Install-BinarySafe([string]$src, [string]$dst) {
        $old = "$dst.old_running"
        if (Test-Path $old) {
            Remove-Item $old -Force -ErrorAction SilentlyContinue
        }
        try {
            Copy-Item $src $dst -Force -ErrorAction Stop
        } catch {
            if (Test-Path $dst) {
                Move-Item $dst $old -Force
                Copy-Item $src $dst -Force
                Write-Host "Replaced running binary $(Split-Path -Leaf $dst) (renamed previous copy to $(Split-Path -Leaf $old))"
            } else {
                throw
            }
        }
    }

    $installed = @()
    foreach ($m in $selectedMods) {
        $bin = $modDefs[$m].Binary
        $ini = $modDefs[$m].Ini
        if ($m -eq "loader") {
            if (-not (Test-Path (Join-Path $GameBin64 $bin))) {
                Install-BinarySafe (Join-Path $distDir $bin) (Join-Path $GameBin64 $bin)
                $installed += $bin
            }
        } else {
            Install-BinarySafe (Join-Path $distDir $bin) (Join-Path $GameBin64 $bin)
            $installed += $bin
            if ($modDefs[$m].ContainsKey("ExtraBinaries")) {
                foreach ($eb in $modDefs[$m].ExtraBinaries) {
                    Install-BinarySafe (Join-Path $distDir $eb) (Join-Path $GameBin64 $eb)
                    $installed += $eb
                }
            }
            if ($ini -and (-not (Test-Path (Join-Path $GameBin64 $ini)))) {
                Copy-Item (Join-Path $distDir $ini) (Join-Path $GameBin64 $ini) -Force
            }
        }
    }
    Write-Host "Installed $($installed -join ', ') to $GameBin64"
}

Write-Host "Build complete ($Mod). Artifacts staged in $distDir"
