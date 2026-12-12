param(
    [Parameter(Position = 0, Mandatory = $true)][ValidateSet('new', 'build', 'diff', 'merge', 'rm', 'list')][string]$Cmd,
    [Parameter(Position = 1)][string]$Worker,
    [switch]$Release,
    [switch]$Fast,
    [string]$NoRegression = ''
)

$ErrorActionPreference = 'Stop'
$Main = if ($env:WT_MAIN) { $env:WT_MAIN } else { Split-Path -Parent $PSScriptRoot }
$ParentDir = Split-Path -Parent $Main
$Root = if ($env:WT_ROOT) { $env:WT_ROOT } else { [IO.Path]::Combine($ParentDir, 'wt') }

function MGit { & git.exe -C $Main @args; if ($LASTEXITCODE -ne 0) { throw "git $args failed ($LASTEXITCODE)" } }

if ($Cmd -ne 'list') {
    if (-not $Worker -or $Worker -notmatch '^[A-Za-z0-9_-]+$') { throw 'worker name required: letters, digits, _ or -' }
}
$SiblingUE4SS = [IO.Path]::Combine($ParentDir, 'RE-UE4SS')
$UE4SS = if ($env:WT_UE4SS) { $env:WT_UE4SS }
         elseif ($env:NOLA_RE_UE4SS_DIR) { $env:NOLA_RE_UE4SS_DIR }
         elseif (Test-Path "$SiblingUE4SS\CMakeLists.txt") { $SiblingUE4SS }
         else { $null }
$Cache = if ($env:WT_CACHE) { $env:WT_CACHE } else { [IO.Path]::Combine($ParentDir, 'ue4ss_cache') }
if ($Cmd -in 'new', 'build' -and -not ($UE4SS -and (Test-Path "$UE4SS\CMakeLists.txt"))) {
    throw 'RE-UE4SS checkout not found: set WT_UE4SS or NOLA_RE_UE4SS_DIR, or clone it beside the repo'
}

function Find-VsInfo {
    $vsw = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vsw)) { $vsw = "${env:ProgramFiles}\Microsoft Visual Studio\Installer\vswhere.exe" }
    $vsPath = $null
    $vsVer = $null
    if (Test-Path $vsw) {
        $raw = & $vsw -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -format json 2>$null
        if ($raw) {
            try {
                $items = ($raw -join "`n") | ConvertFrom-Json
                $item = if ($items -is [System.Array] -and $items.Count -gt 0) { $items[0] } else { $items }
                if ($item -and $item.installationPath -and (Test-Path "$($item.installationPath)\VC\Auxiliary\Build\vcvars64.bat")) {
                    $vsPath = [string]$item.installationPath
                    $vsVer = [string]$item.installationVersion
                }
            } catch { }
        }
    }
    if (-not $vsPath) {
        foreach ($cand in @(
            "${env:ProgramFiles}\Microsoft Visual Studio\18\Community",
            "${env:ProgramFiles}\Microsoft Visual Studio\18\Professional",
            "${env:ProgramFiles}\Microsoft Visual Studio\18\Enterprise",
            "${env:ProgramFiles}\Microsoft Visual Studio\18\BuildTools",
            "${env:ProgramFiles}\Microsoft Visual Studio\2022\Community",
            "${env:ProgramFiles}\Microsoft Visual Studio\2022\Professional",
            "${env:ProgramFiles}\Microsoft Visual Studio\2022\Enterprise",
            "${env:ProgramFiles}\Microsoft Visual Studio\2022\BuildTools",
            "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\BuildTools"
        )) {
            if (Test-Path "$cand\VC\Auxiliary\Build\vcvars64.bat") { $vsPath = $cand; break }
        }
    }
    $gen = 'Visual Studio 17 2022'
    if ($vsVer -and $vsVer -match '^(\d+)\.') {
        switch ([int]$Matches[1]) {
            { $_ -ge 18 } { $gen = 'Visual Studio 18 2026' }
            17 { $gen = 'Visual Studio 17 2022' }
            16 { $gen = 'Visual Studio 16 2019' }
        }
    } elseif ($vsPath -and $vsPath -match '\\18\\') {
        $gen = 'Visual Studio 18 2026'
    }
    $cmake = $null
    if ($vsPath) {
        $bundled = "$vsPath\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
        if (Test-Path $bundled) { $cmake = $bundled }
    }
    if (-not $cmake) {
        $cmd = Get-Command cmake.exe -ErrorAction SilentlyContinue
        if ($cmd) { $cmake = $cmd.Source }
    }
    @{ Root = $vsPath; Version = $vsVer; Generator = $gen; CMake = $cmake }
}

$VsInfo = Find-VsInfo
$VsRoot = $VsInfo.Root
$VsGen = $VsInfo.Generator
$CmakeExe = $VsInfo.CMake
$RustcCmd = Get-Command rustc.exe -ErrorAction SilentlyContinue
$Rustc = if ($RustcCmd) { $RustcCmd.Source }
         elseif (Test-Path "$env:USERPROFILE\.cargo\bin\rustc.exe") { "$env:USERPROFILE\.cargo\bin\rustc.exe" }
         else { "$env:USERPROFILE\.rustup\toolchains\stable-x86_64-pc-windows-msvc\bin\rustc.exe" }
$ToolsDir = $PSScriptRoot
$SccacheCmd = Get-Command sccache.exe -ErrorAction SilentlyContinue
$Sccache = if ($env:WT_SCCACHE) { $env:WT_SCCACHE }
           elseif ($SccacheCmd) { $SccacheCmd.Source }
           else { $null }
$SccacheDir = if ($env:WT_SCCACHE_DIR) { $env:WT_SCCACHE_DIR } else { [IO.Path]::Combine($ParentDir, 'sccache') }
$LldCmd = Get-Command lld-link.exe -ErrorAction SilentlyContinue
$VsLld = if ($VsRoot) { "$VsRoot\VC\Tools\Llvm\x64\bin\lld-link.exe" } else { $null }
$FastLinker = if ($env:WT_FAST_LINKER) { $env:WT_FAST_LINKER }
              elseif ($LldCmd) { $LldCmd.Source }
              elseif ($VsLld -and (Test-Path $VsLld)) { $VsLld }
              else { $null }
$FastLink = if ($env:WT_FAST_LINK) { $env:WT_FAST_LINK } else { '/DEBUG:GHASH;/OPT:NOREF;/OPT:NOICF;/INCREMENTAL:NO' }

function Get-Sha([string]$text) {
    $sha = [Security.Cryptography.SHA256]::Create()
    ([BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::UTF8.GetBytes($text))) -replace '-', '').ToLower()
}

function Get-TopLines([string]$cppbuild) {
    (Get-Content "$cppbuild\CMakeLists.txt") | Where-Object { $_ -notmatch 'S2_SRC' }
}

function Get-CacheInfo([string]$cppbuild) {
    try {
        if (-not $VsRoot -or -not $CmakeExe) { return $null }
        $ugit = @('-c', 'safe.directory=*', '-C', $UE4SS)
        $head = (& git.exe @ugit rev-parse HEAD).Trim()
        $subs = (& git.exe @ugit submodule status --recursive) -join "`n"
        $dirty = (& git.exe @ugit status --porcelain --ignore-submodules=none) -join "`n"
        $diff = (& git.exe @ugit diff HEAD) -join "`n"
        $cl = (Get-Content "$VsRoot\VC\Auxiliary\Build\Microsoft.VCToolsVersion.default.txt" -Raw).Trim()
        $sdk = (Get-ChildItem 'C:\Program Files (x86)\Windows Kits\10\Include' -Directory | Sort-Object Name | Select-Object -Last 1).Name
        $cm = (& $CmakeExe --version | Select-Object -First 1)
        $rc = (& $Rustc --version)
        $top = (Get-TopLines $cppbuild) -join "`n"
        $gen = "gen=$VsGen;arch=x64;config=Game__Shipping__Win64;target=UE4SS;script=1"
        $lines = @("ue4ss=$head", "submodules=$(Get-Sha $subs)", "dirty=$(Get-Sha ($dirty + $diff))", "msvc=$cl", "sdk=$sdk", "cmake=$cm", "rustc=$rc", "toplevel=$(Get-Sha $top)", $gen)
        @{ Key = (Get-Sha ($lines -join "`n")).Substring(0, 16); Lines = $lines; Top = $top }
    } catch { $null }
}

function Ensure-Cache($info) {
    $kd = Join-Path $Cache $info.Key
    if (Test-Path "$kd\ok") { return $true }
    $lock = "$kd.lock"
    New-Item -ItemType Directory -Force $Cache | Out-Null
    $deadline = (Get-Date).AddMinutes(45)
    while ($true) {
        try { New-Item -ItemType Directory $lock -ErrorAction Stop | Out-Null; break } catch { }
        if (Test-Path "$kd\ok") { return $true }
        $holder = Get-Content "$lock\pid" -ErrorAction SilentlyContinue
        if ($holder -and -not (Get-Process -Id ([int]$holder) -ErrorAction SilentlyContinue)) { Remove-Item -Recurse -Force $lock -ErrorAction SilentlyContinue; continue }
        if ((Get-Date) -gt $deadline) { return $false }
        Start-Sleep -Seconds 5
    }
    try {
        Set-Content "$lock\pid" $PID
        if (Test-Path "$kd\ok") { return $true }
        New-Item -ItemType Directory -Force "$kd\src" | Out-Null
        Set-Content "$kd\src\CMakeLists.txt" $info.Top
        Add-Content "$kd\src\CMakeLists.txt" ''
        Set-Content "$kd\inputs.txt" $info.Lines
        $env:MSBUILDDISABLENODEREUSE = '1'
        for ($try = 1; $try -le 2; $try++) {
            & cmd.exe /c "python `"$ToolsDir\build.py`" --cache-ue4ss `"$kd`" --re-ue4ss `"$UE4SS`" > `"$kd\cache_build_$try.log`" 2>&1"
            if ($LASTEXITCODE -eq 0) { break }
        }
        if ($LASTEXITCODE -ne 0) { return $false }
        if (-not (Test-Path "$kd\Output\Game__Shipping__Win64\lib\UE4SS.lib")) { return $false }
        Set-Content "$kd\ok" (Get-Date).ToString('s')
        return $true
    } finally { Remove-Item -Recurse -Force $lock -ErrorAction SilentlyContinue }
}

# Worktrees keep sccache base directories unshared: a shared SCCACHE_BASEDIRS makes ninja record
# other worktrees' headers in OutFast\.ninja_deps, which then serves stale struct layouts. Assigning
# '' deletes the variable ($env: reads back $null), so every comparison goes through the string form.
function Sync-SccacheBaseDirs([string]$SccacheExe, [string]$StateDir, [scriptblock]$Stop) {
    Remove-Item Env:SCCACHE_BASEDIRS -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force $StateDir | Out-Null
    $bdFile = Join-Path $StateDir 'basedirs.txt'
    # Get-Content -Raw returns $null for a 0-byte file, so stringify before Trim().
    $bdOld = if (Test-Path $bdFile) { "$(Get-Content $bdFile -Raw)".Trim() } else { '' }
    $bdNew = "$env:SCCACHE_BASEDIRS"
    if ($bdOld -ne $bdNew) {
        if ($Stop) { & $Stop $SccacheExe } else { & cmd.exe /c "`"$SccacheExe`" --stop-server >nul 2>&1" }
        Set-Content $bdFile $bdNew
    }
}

# A `.ninja_deps` written while base dirs were shared must go once; the sentinel marks a build
# directory whose deps log was written locally (created on the first build, so build two keeps it).
function Initialize-LocalNinjaDeps([string]$BuildDir) {
    $mark = Join-Path $BuildDir '.deps_local'
    if (Test-Path $mark) { return }
    $deps = Join-Path $BuildDir '.ninja_deps'
    if (Test-Path $deps) { Remove-Item $deps -Force }
    New-Item -ItemType Directory -Force $BuildDir | Out-Null
    Set-Content $mark (Get-Date).ToString('s')
}

function Get-CachedArgs([string]$kd) {
    $a = @()
    Get-ChildItem "$kd\Output\_deps" -Directory -Filter '*-src' -ErrorAction SilentlyContinue | ForEach-Object {
        $n = $_.Name.Substring(0, $_.Name.Length - 4).ToUpper()
        $a += "-DFETCHCONTENT_SOURCE_DIR_$n=$($_.FullName.Replace([string][char]92, '/'))"
    }
    $a -join ' '
}
$Branch = "w/$Worker"
$Dir = if ($Worker) { [IO.Path]::Combine($Root, $Worker) } else { '' }

switch ($Cmd) {
    'list' {
        MGit worktree list
    }
    'new' {
        if (Test-Path $Dir) { throw "$Dir already exists" }
        New-Item -ItemType Directory -Force $Root | Out-Null
        $exists = & git.exe -C $Main branch --list $Branch
        if ($exists) { MGit worktree add $Dir $Branch } else { MGit worktree add -b $Branch $Dir main }
        Write-Output "branch $Branch"
        Write-Output "worktree $Dir"
        Write-Output "base $(& git.exe -C $Dir rev-parse --short HEAD)"
    }
    'build' {
        if (-not (Test-Path "$Dir\cppbuild\CMakeLists.txt")) { throw "no worktree at $Dir" }
        $marks = & git -C $Dir grep -n -E '^(<<<<<<< |>>>>>>> )' -- src data tools tests
        if ($marks) { throw "merge conflict markers left in the tree:`n$($marks -join "`n")" }
        $log = "$Dir\cppbuild\build_wt.log"
        $env:MSBUILDDISABLENODEREUSE = '1'
        $sw = [Diagnostics.Stopwatch]::StartNew()
        if ($Fast) {
            if ($Release) { throw '-Fast is a dev-only build; build the release with -Release (or tools\build_rel.ps1)' }
            $log = "$Dir\cppbuild\build_fast.log"
            $info = Get-CacheInfo "$Dir\cppbuild"
            if (-not $info -or -not (Ensure-Cache $info)) { throw 'UE4SS cache not available; -Fast links against the cached UE4SS libs' }
            $kd = Join-Path $Cache $info.Key
            $env:NOLA_CMAKE_ARGS = Get-CachedArgs $kd
            if ($Sccache -and (Test-Path $Sccache)) {
                $env:NOLA_SCCACHE = $Sccache.Replace([string][char]92, '/')
                $env:NOLA_SCCACHE_DIR = $SccacheDir
                Sync-SccacheBaseDirs $Sccache $SccacheDir $null
            } else {
                Remove-Item Env:NOLA_SCCACHE -ErrorAction SilentlyContinue
                Remove-Item Env:NOLA_SCCACHE_DIR -ErrorAction SilentlyContinue
                Remove-Item Env:SCCACHE_BASEDIRS -ErrorAction SilentlyContinue
            }
            Initialize-LocalNinjaDeps "$Dir\cppbuild\OutFast"
            if ($FastLinker -and (Test-Path $FastLinker)) {
                $env:NOLA_LINKER = $FastLinker.Replace([string][char]92, '/')
                $env:NOLA_FAST_LINK = $FastLink
            } else {
                Remove-Item Env:NOLA_LINKER -ErrorAction SilentlyContinue
                Remove-Item Env:NOLA_FAST_LINK -ErrorAction SilentlyContinue
            }
            & cmd.exe /c "python `"$ToolsDir\build.py`" --fast `"$Dir\cppbuild`" `"$($kd.Replace([string][char]92, '/'))`" --re-ue4ss `"$UE4SS`" > `"$log`" 2>&1"
            $rc = $LASTEXITCODE
            $sw.Stop()
            if ($rc -ne 0) {
                Get-Content $log | Select-String -Pattern ' error |error [A-Z]+[0-9]+|fatal|FAILED' | Select-Object -First 30 | ForEach-Object { $_.Line }
                throw "fast build failed ($rc), log $log"
            }
            $dll = "$Dir\cppbuild\OutFast\NolaNative\NolaNative.dll"
            $f = Get-Item $dll
            $linkerNote = if ($FastLinker -and (Test-Path $FastLinker)) { "$([IO.Path]::GetFileName($FastLinker)) $FastLink" } else { 'link.exe' }
            $cacheToolNote = if ($Sccache -and (Test-Path $Sccache)) { 'sccache' } else { 'pch' }
            Write-Output "branch $Branch $(& git.exe -C $Dir rev-parse --short HEAD)"
            Write-Output "dll $dll"
            Write-Output "md5 $((Get-FileHash $dll -Algorithm MD5).Hash.ToLower())"
            Write-Output "size $($f.Length) built $($f.LastWriteTime.ToString('s')) in $([int]$sw.Elapsed.TotalSeconds)s"
            Write-Output "log $log"
            Write-Output "fast dev build (Ninja, /Z7, $cacheToolNote, $linkerNote), cache $($info.Key)"
            break
        }
        $cacheNote = 'cache off'
        $useCache = $false
        $marker = "$Dir\cppbuild\Output\ue4ss_cache_key.txt"
        $libs = "$Dir\cppbuild\Output\Game__Shipping__Win64\lib\UE4SS.lib"
        if (-not $env:WT_NOCACHE) {
            $info = Get-CacheInfo "$Dir\cppbuild"
            if ($info) {
                $have = if (Test-Path $marker) { "$(Get-Content $marker -Raw)".Trim() } else { '' }
                if ($have -eq $info.Key) { $useCache = $true }
                elseif (-not $have -and -not (Test-Path $libs)) { $useCache = Ensure-Cache $info }
                if ($useCache) {
                    $kd = Join-Path $Cache $info.Key
                    $env:NOLA_CMAKE_ARGS = Get-CachedArgs $kd
                    $cacheNote = "cache hit $($info.Key)"
                } else { $cacheNote = "cache skipped $($info.Key)" }
            }
        }
        if ($env:NOLA_CMAKE_ARGS) { $env:NOLA_CMAKE_ARGS = $env:NOLA_CMAKE_ARGS.Trim() }
        $ltoArg = if ($Release) { ' --cmake-arg -DNOLA_LTO=ON' } else { '' }
        if ($useCache) {
            New-Item -ItemType Directory -Force "$Dir\cppbuild\Output" | Out-Null
            Set-Content $marker $info.Key
            & cmd.exe /c "python `"$ToolsDir\build.py`" --cached `"$Dir\cppbuild`" `"$kd`" --re-ue4ss `"$UE4SS`"$ltoArg > `"$log`" 2>&1"
        } else {
            & cmd.exe /c "python `"$ToolsDir\build.py`" --cppbuild-dir `"$Dir\cppbuild`" --re-ue4ss `"$UE4SS`"$ltoArg > `"$log`" 2>&1"
        }
        $rc = $LASTEXITCODE
        $sw.Stop()
        if ($rc -ne 0) {
            Get-Content $log | Select-String -Pattern ' error |error [A-Z]+[0-9]+|fatal' | Select-Object -First 30 | ForEach-Object { $_.Line }
            throw "build failed ($rc), log $log"
        }
        $dll = "$Dir\cppbuild\Output\NolaNative\Game__Shipping__Win64\NolaNative.dll"
        if ($Release) {
            New-Item -ItemType Directory -Force "$Dir\cppbuild\Release" | Out-Null
            Copy-Item $dll "$Dir\cppbuild\Release\NolaNative.dll" -Force
            Copy-Item ([IO.Path]::ChangeExtension($dll, '.pdb')) "$Dir\cppbuild\Release\NolaNative.pdb" -Force -ErrorAction SilentlyContinue
            $dll = "$Dir\cppbuild\Release\NolaNative.dll"
            Write-Output 'release build copied to cppbuild\Release\NolaNative.dll'
        }
        $f = Get-Item $dll
        Write-Output "branch $Branch $(& git.exe -C $Dir rev-parse --short HEAD)"
        Write-Output "dll $dll"
        Write-Output "md5 $((Get-FileHash $dll -Algorithm MD5).Hash.ToLower())"
        Write-Output "size $($f.Length) built $($f.LastWriteTime.ToString('s')) in $([int]$sw.Elapsed.TotalSeconds)s"
        Write-Output "log $log"
        Write-Output $cacheNote
    }
    'diff' {
        if (Test-Path $Dir) {
            $base = & git.exe -C $Dir merge-base main HEAD
            & git.exe -C $Dir diff $base
            $st = & git.exe -C $Dir status --short
            if ($st) { Write-Output '--- worktree status:'; $st }
        } else {
            MGit diff "main...$Branch"
        }
    }
    'merge' {
        $cur = & git.exe -C $Main rev-parse --abbrev-ref HEAD
        if ($cur -ne 'main') { throw "main tree is on $cur, not main" }
        if (Test-Path $Dir) {
            $st = & git.exe -C $Dir status --short
            if ($st) { Write-Output $st; throw "worktree $Dir has uncommitted changes; commit them on $Branch first" }
        }
        if ($NoRegression) { Write-Output "REGRESSION GATE SKIPPED: $NoRegression" }
        elseif (Test-Path "$Dir\tools\run_tests.ps1") {
            $rlog = "$Dir\regression_gate.log"
            & powershell -NoProfile -ExecutionPolicy Bypass -File "$Dir\tools\run_tests.ps1" --changed main *> $rlog
            $rc = $LASTEXITCODE
            Get-Content $rlog | Select-String 'new failures|^NEW|FAIL ' | Select-Object -Last 12 | ForEach-Object { Write-Output $_.Line }
            & git.exe -C $Dir checkout -- tests 2>$null
            if ($rc -eq 1) { throw "REGRESSION GATE: new test failures vs tests\baseline.tsv (log $rlog). Fix them, or merge with -NoRegression '<why>'" }
            if ($rc -ne 0) { throw "REGRESSION GATE: test runner exit $rc (log $rlog)" }
            Remove-Item $rlog -ErrorAction SilentlyContinue
        } else { throw "REGRESSION GATE: no tools\run_tests.ps1 in $Dir" }
        & git.exe -C $Main merge --no-ff --no-edit $Branch
        if ($LASTEXITCODE -ne 0) {
            $u = & git.exe -C $Main diff --name-only --diff-filter=U
            Write-Output 'MERGE CONFLICT, merge left in progress in the main tree. Conflicted files:'
            $u | ForEach-Object { Write-Output "  $_" }
            Write-Output "resolve and commit, or: git -C $Main merge --abort"
            exit 1
        }
        Write-Output "merged $Branch into main: $(& git.exe -C $Main rev-parse --short HEAD)"
    }
    'rm' {
        if (-not (Test-Path $Dir)) { throw "no worktree at $Dir" }
        $st = & git.exe -C $Dir status --short
        if ($st) { Write-Output $st; throw "worktree $Dir has uncommitted changes" }
        & git.exe -C $Main worktree remove --force $Dir
        for ($i = 0; (Test-Path $Dir) -and $i -lt 10; $i++) {
            Start-Sleep -Seconds 3
            try { Remove-Item -Recurse -Force $Dir -Confirm:$false -ErrorAction Stop } catch { }
        }
        if (Test-Path $Dir) { throw "$Dir still locked; close the process holding it and run rm again" }
        MGit worktree prune
        Write-Output "removed $Dir (branch $Branch kept)"
    }
}
