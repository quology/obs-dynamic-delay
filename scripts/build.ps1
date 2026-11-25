[CmdletBinding()]
param(
    [string]$ObsRoot,
    [string]$Dependencies,
    [string]$BuildDirectory,
    [string]$PackageDirectory,
    [string]$InnoCompiler,
    [switch]$NoPackage
)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$Project = Split-Path -Parent $PSScriptRoot
if (!$Dependencies) { $Dependencies = Join-Path $Project '.deps' }
if (!$BuildDirectory) { $BuildDirectory = Join-Path $Project 'build' }
if (!$PackageDirectory) { $PackageDirectory = Join-Path $Project 'dist' }
$Dependencies = [System.IO.Path]::GetFullPath($Dependencies)
$BuildDirectory = [System.IO.Path]::GetFullPath($BuildDirectory)
$PackageDirectory = [System.IO.Path]::GetFullPath($PackageDirectory)
$Version = '33.0.3'
$Commit = 'f2aa9ce69caa7239ef26660b5889de4f53d9880e'
$DepsVersion = '2026-10-23'
New-Item -ItemType Directory -Force $Dependencies | Out-Null

function Invoke-Checked([string]$Program, [string[]]$Arguments) {
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Program exited with $LASTEXITCODE" }
}

function Expand-Dependency([string]$Name, [string]$Url, [string]$ExpectedHash) {
    $Folder = Join-Path $Dependencies $Name
    $Stamp = Join-Path $Folder '.archive-sha256'
    $Zip = Join-Path $Dependencies "$Name.zip"
    if ((Test-Path -LiteralPath $Stamp) -and (Get-Content $Stamp -Raw).Trim() -eq $ExpectedHash) {
        return $Folder
    }
    if (!(Test-Path -LiteralPath $Zip)) {
        Invoke-WebRequest -Uri $Url -OutFile $Zip
    }
    $ActualHash = (Get-FileHash -LiteralPath $Zip -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($ActualHash -ne $ExpectedHash) { throw "SHA256 mismatch for $Zip" }
    New-Item -ItemType Directory -Force $Folder | Out-Null
    Invoke-Checked 'tar.exe' @('-xf', $Zip, '-C', $Folder) | Out-Host
    Set-Content -LiteralPath $Stamp -Value $ExpectedHash
    return $Folder
}

$Source = Join-Path $Dependencies 'obs-studio'
if (!(Test-Path -LiteralPath (Join-Path $Source '.git'))) {
    Invoke-Checked 'git' @('clone', '--filter=blob:none', '--depth', '1', '--branch', $Version, '--sparse',
        'https://github.com/obsproject/obs-studio.git', $Source)
}
if ((& git -C $Source rev-parse HEAD) -ne $Commit) { throw "OBS sources must be checked out to $Commit." }
Invoke-Checked 'git' @('-C', $Source, 'sparse-checkout', 'set', 'libobs', 'frontend/api', 'deps/w32-pthreads')
$DepsBase = "https://github.com/obsproject/obs-deps/releases/download/$DepsVersion"
$CoreName = "windows-deps-$DepsVersion-x64"
$QtName = "windows-deps-qt6-$DepsVersion-x64"
$Core = Expand-Dependency $CoreName "$DepsBase/$CoreName.zip" '7508972a867a0ef68c26cd8bdba61fd999edd0a92fa9eb9585774de9bf51bfbe'
$Qt = Expand-Dependency $QtName "$DepsBase/$QtName.zip" '78cd7a138464bb6edcdd3b85fcd63a5a7c69e369629963f3bc395bab74fb3f47'

if (!$ObsRoot) {
    $Installed = Join-Path $env:ProgramFiles 'obs-studio'
    if ((Test-Path "$Installed/bin/64bit/obs64.exe") -and
        (Get-Item "$Installed/bin/64bit/obs64.exe").VersionInfo.ProductVersion -eq $Version) {
        $ObsRoot = $Installed
    } else {
        $Release = "OBS-Studio-$Version-Windows-x64"
        $ReleaseUrl = "https://github.com/obsproject/obs-studio/releases/download/$Version"
        $ObsRoot = Expand-Dependency $Release "$ReleaseUrl/$Release.zip" '18a68c325adbda6f6082d5281021a8d1e35a6432842800618e8690b71925c107'
    }
}
$ObsExecutable = Join-Path $ObsRoot 'bin/64bit/obs64.exe'
if (!(Test-Path $ObsExecutable) -or (Get-Item $ObsExecutable).VersionInfo.ProductVersion -ne $Version) {
    throw "An OBS $Version Windows x64 installation or portable distribution is required."
}
Invoke-Checked 'cmake' @('-S', $Project, '-B', $BuildDirectory, '-G', 'Ninja',
    '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_TESTING=ON', "-DOBS_SOURCE=$Source",
    "-DOBS_BIN=$ObsRoot/bin/64bit", "-DOBS_DEPS=$Core", "-DOBS_QT=$Qt")
Invoke-Checked 'cmake' @('--build', $BuildDirectory, '--parallel')
Invoke-Checked 'ctest' @('--test-dir', $BuildDirectory, '--output-on-failure')

if (!$NoPackage) {
    & (Join-Path $PSScriptRoot 'package.ps1') -BuildDirectory $BuildDirectory -OutputDirectory $PackageDirectory -InnoCompiler $InnoCompiler
}
