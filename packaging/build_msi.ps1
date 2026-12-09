<#
.SYNOPSIS
    Builds the installer of GeoLabeller Slim, the C++ GeoLabeller:
    out\package\GeoLabeller-Slim-<version>-win64.msi

.DESCRIPTION
    Three steps, each of which can be looked at by itself:

      1. the Release build (cmake -build -preset release);
      2. the application laid out in out\package\stage, as an install has
         it (cmake -install: GeoLabeller.exe, share\, docs\, licenses\);
      3. that folder packaged by WiX from packaging\GeoLabeller.wxs, and
         the package validated.

    Needs what the build needs (see ..\README.md: VCPKG_ROOT set), and WiX
    5 as a dotnet tool, which is installed if it is missing.

    This does not install anything and does not run the application.

.PARAMETER Manufacturer
    The publisher Windows shows, and the registry key the install's notes
    are kept under.

.PARAMETER AboutUrl
    The link Add/Remove Programs shows. None when left out.

.PARAMETER LicenseRtf
    A licence, as RTF, for the installer to ask to be accepted. Left out,
    ..\LICENSE.txt is made into one.

.PARAMETER SkipBuild
    Package what out\build already holds.

.PARAMETER PythonDir
    The Python app's repository, whose VERSION this build's version must
    equal: the two installers carry one number. ..\python by default.

.PARAMETER AllowVersionMismatch
    Package a build whose version is not the Python app's (one that has
    not caught up with a newer Python release yet), saying so.

    It is a product of its own, installed beside the Python app: both
    installers go on every release page (Ryan, 2026-12-08). The name is
    also in src\core\version.h and packaging\GeoLabeller.wxs.
#>
param(
    [string]$Manufacturer = "RCT Scientific Processing",
    [string]$AboutUrl = "",
    [string]$LicenseRtf = "",
    [switch]$SkipBuild,
    [string]$PythonDir = "",
    [switch]$AllowVersionMismatch
)

$ProductName = "GeoLabeller Slim"
$ProductFile = "GeoLabeller-Slim"       # the MSI's name: <this>-<version>-win64.msi

$ErrorActionPreference = "Stop"
$Packaging = $PSScriptRoot
$Root = Split-Path -Parent $Packaging
$BuildDir = Join-Path $Root "out\build"
$PackageDir = Join-Path $Root "out\package"
$Stage = Join-Path $PackageDir "stage"

function Assert-LastExit([string]$what) {
    if ($LASTEXITCODE -ne 0) { throw "$what (exit code $LASTEXITCODE)" }
}

# The version is the CMake project's: project(GeoLabeller VERSION x.y.z ...).
$cmakeLists = Get-Content (Join-Path $Root "CMakeLists.txt") -Raw
if ($cmakeLists -notmatch 'project\(\s*GeoLabeller\s+VERSION\s+(\d+\.\d+\.\d+)') {
    throw "Could not read the version from CMakeLists.txt."
}
$Version = $Matches[1]
Write-Host "$ProductName $Version" -ForegroundColor Cyan

# It is numbered as the Python release it matches, so the two installers
# carry one number. The Python app's VERSION file says which.
if (-not $PythonDir) { $PythonDir = Join-Path (Split-Path -Parent $Root) "python" }
$pythonVersionFile = Join-Path $PythonDir "VERSION"
if (Test-Path $pythonVersionFile) {
    $pythonVersion = (Get-Content $pythonVersionFile -Raw).Trim() -replace '^v', ''
    if ($pythonVersion -ne $Version) {
        $said = "This is $Version but the Python app is $pythonVersion " +
                "($pythonVersionFile). Bring this up to that release and " +
                "set project(GeoLabeller VERSION ...) in CMakeLists.txt to match."
        if (-not $AllowVersionMismatch) {
            throw "$said Or pass -AllowVersionMismatch to package it as it is."
        }
        Write-Host "WARNING: $said Packaged anyway (-AllowVersionMismatch)." -ForegroundColor Yellow
    } else {
        Write-Host "  The same version as the Python app ($pythonVersionFile)" -ForegroundColor Green
    }
} else {
    Write-Host "WARNING: $pythonVersionFile not found: the version is not checked against the Python app's." -ForegroundColor Yellow
}

# WiX is pinned to 5: version 6 and later ask for the Open Source
# Maintenance Fee EULA to be accepted, which is a licensing decision and
# not a build detail. The Python app's build pins it for the same reason.
function Initialize-WixToolset {
    $wixVersion = "5.0.2"
    $wixExe = Join-Path $env:USERPROFILE ".dotnet\tools\wix.exe"
    if (-not (Test-Path $wixExe)) {
        $onPath = Get-Command wix -ErrorAction SilentlyContinue
        if ($onPath) {
            $wixExe = $onPath.Source
        } else {
            Write-Host "Installing WiX $wixVersion..." -ForegroundColor Yellow
            & dotnet tool install --global wix --version $wixVersion | Out-Host
            Assert-LastExit "Could not install WiX (is the .NET SDK installed?)"
        }
    }
    $installed = (& $wixExe --version 2>&1) -join ""
    if ($installed -notmatch '^5\.') {
        Write-Host "  WARNING: WiX $installed is not the pinned 5.x; the UI extension may not match." -ForegroundColor Yellow
    }
    $extensions = (& $wixExe extension list -g 2>&1) -join "`n"
    if ($extensions -notmatch "WixToolset\.UI\.wixext") {
        Write-Host "Adding the WiX UI extension..." -ForegroundColor Yellow
        & $wixExe extension add -g "WixToolset.UI.wixext/$wixVersion" | Out-Host
        Assert-LastExit "Could not add the WiX UI extension"
    }
    return $wixExe
}

# A plain-text licence as the RTF the installer's licence page shows: the
# Python app's build (build/build_windows.ps1, New-LicenseRtf) does the
# same with its LICENSE. Lines run together into paragraphs; a blank line
# ends one; a line indented ten spaces or more is centred on its own.
function New-LicenseRtf([string]$SourcePath, [string]$OutPath) {
    if (-not (Test-Path $SourcePath)) {
        throw "No licence at $SourcePath - the installer needs licence text."
    }
    $escaped = (Get-Content $SourcePath -Raw) `
        -replace '\\', '\\' -replace '\{', '\{' -replace '\}', '\}'
    $paragraphs = New-Object System.Collections.Generic.List[string]
    $running = ""
    foreach ($line in ($escaped -split "`r?`n")) {
        $words = $line.Trim()
        if ($words -and $line -notmatch '^ {10,}') {
            $running = if ($running) { "$running $words" } else { $words }
            continue
        }
        if ($running) { $paragraphs.Add("$running\par"); $running = "" }
        if ($words) { $paragraphs.Add("\pard\qc $words\par\pard") }
        else { $paragraphs.Add("\par") }
    }
    if ($running) { $paragraphs.Add("$running\par") }
    $body = $paragraphs -join "`r`n"
    $rtf = "{\rtf1\ansi\ansicpg1252\deff0{\fonttbl{\f0\fswiss\fcharset0 Tahoma;}}`r`n" +
           "\viewkind4\uc1\pard\f0\fs18 $body`r`n}"
    Set-Content -Path $OutPath -Value $rtf -Encoding ascii
    return $OutPath
}

Push-Location $Root
try {
    if (-not $SkipBuild) {
        if (-not $env:VCPKG_ROOT) { throw "VCPKG_ROOT is not set (see README.md)." }
        Write-Host "Building (Release)..." -ForegroundColor Yellow
        & cmake --preset windows | Out-Host
        Assert-LastExit "cmake configure failed"
        & cmake --build --preset release --target geolabeller | Out-Host
        Assert-LastExit "the build failed"
    }

    Write-Host "Laying the application out..." -ForegroundColor Yellow
    if (Test-Path $Stage) { Remove-Item -Recurse -Force $Stage }
    New-Item -ItemType Directory -Force -Path $Stage | Out-Null
    & cmake --install $BuildDir --config Release --prefix $Stage | Out-Null
    Assert-LastExit "cmake --install failed"
    foreach ($needed in @("GeoLabeller.exe", "vcruntime140.dll", "msvcp140.dll",
                          "share\proj\proj.db", "share\gdal",
                          "docs\RELEASE_NOTES.md", "docs\GeoLabeller-HowTo.pdf",
                          "docs\LICENSE.txt",
                          "licenses\THIRD-PARTY-NOTICES.txt")) {
        if (-not (Test-Path (Join-Path $Stage $needed))) {
            throw "The layout is missing $needed."
        }
    }

    Write-Host "Building the MSI..." -ForegroundColor Yellow
    $wixExe = Initialize-WixToolset
    $msi = Join-Path $PackageDir "$ProductFile-$Version-win64.msi"
    # Each -d is quoted whole: the publisher's name has spaces in it.
    $defines = @(
        "-d", "Version=$Version",
        "-d", "PayloadDir=$Stage",
        "-d", "Manufacturer=$Manufacturer",
        "-d", "IconFile=$(Join-Path $Packaging 'geolabel_icon.ico')"
    )
    if ($AboutUrl) { $defines += @("-d", "AboutUrl=$AboutUrl") }
    if ($LicenseRtf) {
        $defines += @("-d", "LicenseRtf=$((Resolve-Path $LicenseRtf).Path)")
    } else {
        # Its licence is asked to be accepted: LICENSE.txt, as RTF.
        $rtf = New-LicenseRtf (Join-Path $Root "LICENSE.txt") (Join-Path $PackageDir "License.rtf")
        $defines += @("-d", "LicenseRtf=$rtf")
    }
    & $wixExe build -arch x64 -ext WixToolset.UI.wixext @defines `
        -o $msi (Join-Path $Packaging "GeoLabeller.wxs")
    Assert-LastExit "wix build failed"

    # `wix build` does not run ICE validation. ICE57 is suppressed for the
    # reason written against the shortcut components in GeoLabeller.wxs.
    Write-Host "Validating the MSI..." -ForegroundColor Yellow
    & $wixExe msi validate -sice ICE57 $msi
    Assert-LastExit "the built MSI failed validation"

    $files = (Get-ChildItem -Recurse -File $Stage).Count
    $size = [math]::Round((Get-Item $msi).Length / 1MB, 1)
    Write-Host "Built $msi ($size MB, $files files)" -ForegroundColor Green
} finally {
    Pop-Location
}
