<#
.SYNOPSIS
  Kirito installer for Windows (PowerShell).

.DESCRIPTION
  Installs the `ki` interpreter and the `kpm` package manager, and creates the package directory
  %USERPROFILE%\.kirito\packages (which `ki` puts on its import path, so packages installed by
  `kpm` are importable directly). The install directory is added to your user PATH. An existing installation
  is replaced only by files that were downloaded completely, match the release's checksums and run.

  Run:
    irm https://raw.githubusercontent.com/kiritolang/kiritolang.github.io/main/tools/scripts/install.ps1 | iex

  Or with options:
    & ([scriptblock]::Create((irm <url>))) -BinDir "C:\Tools\Kirito" -Ref main

.PARAMETER BinDir   Where to install ki.exe / kpm.cmd (default: %LOCALAPPDATA%\Programs\Kirito).
.PARAMETER Ref      Git branch or tag to fetch kpm.ki / build from (default: main).
.PARAMETER FromSource  Build ki from source instead of downloading a release binary.
#>
param(
    [string]$BinDir = (Join-Path $env:LOCALAPPDATA "Programs\Kirito"),
    [string]$Ref = "main",
    [switch]$FromSource
)

$ErrorActionPreference = "Stop"
$Repo = "kiritolang/kiritolang.github.io"
$KiritoHome = Join-Path $env:USERPROFILE ".kirito"

function Say($m)  { Write-Host "==> $m" -ForegroundColor Cyan }
function Warn($m) { Write-Host "warning: $m" -ForegroundColor Yellow }

New-Item -ItemType Directory -Force -Path $BinDir, (Join-Path $KiritoHome "packages") | Out-Null
$BinDir = (Resolve-Path -LiteralPath $BinDir).Path
# Everything is prepared next to its destination and moved into place only when it is complete and verified. The
# install directory and %USERPROFILE%\.kirito may be on different volumes, where a move is a copy over the old file
# (a failed copy would leave a truncated kpm.ki where a working one was), so each file is staged on its own volume.
$Stage = Join-Path $BinDir (".kirito-install-" + [guid]::NewGuid().ToString("N"))
$KpmStage = Join-Path $KiritoHome (".kirito-install-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $Stage, $KpmStage | Out-Null
$StagedKi = Join-Path $Stage "ki.exe"
$StagedKpm = Join-Path $KpmStage "kpm.ki"

function Build-FromSource {
    Say "building ki from source ($Repo@$Ref)"
    foreach ($t in @("git", "cmake")) {
        if (-not (Get-Command $t -ErrorAction SilentlyContinue)) { throw "$t is required to build from source" }
    }
    git clone --quiet --depth 1 --branch $Ref "https://github.com/$Repo" "$Stage\src"
    if ($LASTEXITCODE -ne 0) { throw "cannot fetch '$Ref' of $Repo (is it a branch or tag?)" }
    # TLS (OpenSSL) is needed for kpm to fetch from GitHub. A from-source build may lack it; if so,
    # kpm won't work until you rebuild with -DKIRITO_ENABLE_TLS=ON and OpenSSL available.
    cmake -S "$Stage\src" -B "$Stage\build" -DCMAKE_BUILD_TYPE=Release
    if ($LASTEXITCODE -ne 0) { throw "cannot configure the build (cmake's error is above; is a C++20 compiler installed?)" }
    cmake --build "$Stage\build" --config Release --target ki
    if ($LASTEXITCODE -ne 0) { throw "the build of ki failed (the error is above)" }
    $exe = Get-ChildItem -Path "$Stage\build" -Recurse -Filter ki.exe | Select-Object -First 1
    if (-not $exe) { throw "build did not produce ki.exe" }
    Copy-Item -LiteralPath $exe.FullName -Destination $StagedKi
}

# Returns $false if the binary cannot be fetched. One that was fetched but is not what the release lists is
# never installed.
function Get-Release {
    $asset = if ([System.Environment]::Is64BitOperatingSystem) { "ki-windows-x64.exe" } else { "ki-windows-x86.exe" }
    $release = "https://github.com/$Repo/releases/latest/download"
    Say "downloading $asset"
    try {
        Invoke-WebRequest -UseBasicParsing -Uri "$release/$asset" -OutFile $StagedKi
    } catch {
        Warn "release download failed ($_)"
        return $false
    }
    $sums = Join-Path $Stage "SHA256SUMS"
    Invoke-WebRequest -UseBasicParsing -Uri "$release/SHA256SUMS" -OutFile $sums
    $line = Get-Content -LiteralPath $sums | Where-Object { ($_ -split '\s+\*?', 2)[1] -eq $asset } | Select-Object -First 1
    if (-not $line) { throw "the release's SHA256SUMS does not list $asset" }
    $want = ($line -split '\s+')[0]
    if ((Get-FileHash -LiteralPath $StagedKi -Algorithm SHA256).Hash -ne $want) {
        throw "$asset does not match the release's checksum; nothing was installed"
    }
    return $true
}

try {
    if ($FromSource) {
        Build-FromSource
    } elseif (-not (Get-Release)) {
        Warn "building from source instead"
        Build-FromSource
    }
    & $StagedKi --version | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "the new ki does not run on this system; nothing was installed" }

    Invoke-WebRequest -UseBasicParsing -Uri "https://raw.githubusercontent.com/$Repo/$Ref/kpm/kpm.ki" -OutFile $StagedKpm
    & $StagedKi $StagedKpm help | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "the downloaded kpm does not run; nothing was installed" }

    Say "installing ki and kpm"
    # Windows can neither overwrite nor delete a running ki.exe, but it can rename it. The old file is removed
    # by the next installation.
    $ki = Join-Path $BinDir "ki.exe"
    Get-ChildItem -LiteralPath $BinDir -Filter "ki.exe.old-*" | Remove-Item -Force -ErrorAction SilentlyContinue
    if (Test-Path -LiteralPath $ki) { Move-Item -LiteralPath $ki -Destination "$ki.old-$([guid]::NewGuid().ToString('N'))" }
    Move-Item -LiteralPath $StagedKi -Destination $ki
    Move-Item -LiteralPath $StagedKpm -Destination (Join-Path $KiritoHome "kpm.ki") -Force
    Get-ChildItem -LiteralPath $BinDir -Filter "ki.exe.old-*" | Remove-Item -Force -ErrorAction SilentlyContinue
} finally {
    Remove-Item -LiteralPath $Stage, $KpmStage -Recurse -Force -ErrorAction SilentlyContinue
}

# KPM_SELF lets `kpm update-kpm` overwrite this kpm.ki; KPM_KI_PATH lets `kpm update-ki` replace
# ki.exe (Windows can't overwrite a running exe in place, so kpm moves the old one aside first).
$cmd = "@echo off`r`nsetlocal`r`nset `"KPM_SELF=%USERPROFILE%\.kirito\kpm.ki`"`r`nset `"KPM_KI_PATH=%~dp0ki.exe`"`r`n`"%~dp0ki.exe`" `"%USERPROFILE%\.kirito\kpm.ki`" %*`r`n"
Set-Content -Path (Join-Path $BinDir "kpm.cmd") -Value $cmd -Encoding ascii

# Add the install directory to the user PATH (persisted), if not already present.
$userPath = [Environment]::GetEnvironmentVariable("Path", "User")
if (-not $userPath) { $userPath = "" }
if (($userPath -split ';') -notcontains $BinDir) {
    [Environment]::SetEnvironmentVariable("Path", ($userPath.TrimEnd(';') + ";" + $BinDir), "User")
    Warn "added $BinDir to your user PATH — open a new terminal for it to take effect"
}
$env:Path = "$env:Path;$BinDir"

Say "Kirito installed:"
Write-Host "    ki  -> $(Join-Path $BinDir 'ki.exe')"
Write-Host "    kpm -> $(Join-Path $BinDir 'kpm.cmd')   (packages: $(Join-Path $KiritoHome 'packages'))"
Write-Host "Try:  ki --help      |      kpm help"
