[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$BuildDirectory,
    [Parameter(Mandatory)][string]$OutputDirectory,
    [string]$InnoCompiler
)
$ErrorActionPreference = 'Stop'
$Project = Split-Path -Parent $PSScriptRoot
$Name = 'obs-dynamic-delay'
$BuildDirectory = [System.IO.Path]::GetFullPath($BuildDirectory)
$OutputDirectory = [System.IO.Path]::GetFullPath($OutputDirectory)
$Cache = Get-Content -LiteralPath (Join-Path $BuildDirectory 'CMakeCache.txt') -Raw
$VersionMatch = [regex]::Match($Cache, '(?m)^CMAKE_PROJECT_VERSION:STATIC=([0-9]+\.[0-9]+\.[0-9]+)\r?$')
if (!$VersionMatch.Success) { throw 'Configure a CMake build with a three-part project version before packaging.' }
$Version = $VersionMatch.Groups[1].Value
$Stage = Join-Path $BuildDirectory 'package'
New-Item -ItemType Directory -Force $Stage,$OutputDirectory | Out-Null
& cmake --install $BuildDirectory --prefix $Stage
if ($LASTEXITCODE) { throw "Staging failed." }
$Plugin = Join-Path $Stage $Name
Copy-Item -LiteralPath (Join-Path $Project 'README.md'),(Join-Path $Project 'THIRD-PARTY.md'),(Join-Path $Project 'CHANGELOG.md') -Destination $Plugin
Copy-Item -LiteralPath (Join-Path $Project 'docs') -Destination $Plugin -Recurse -Force
$Zip = Join-Path $OutputDirectory "$Name-$Version-Windows-x64.zip"
Compress-Archive -LiteralPath $Plugin -DestinationPath $Zip -Force
Copy-Item -LiteralPath (Join-Path $Plugin "$Name.dll") -Destination $OutputDirectory -Force

$SourcePaths = @('.github','.gitignore','AGENTS.md','CMakeLists.txt','CONTRIBUTING.md','LICENSE','README.md','THIRD-PARTY.md','CHANGELOG.md',
    'cmake','data','docs','installer','scripts','src','tests','vendor')
$SourceZip = Join-Path $OutputDirectory "$Name-$Version-Source.zip"
& tar.exe -a -cf $SourceZip '--exclude=__pycache__' '--exclude=*.pyc' -C $Project @SourcePaths
if ($LASTEXITCODE) { throw "Source archive failed." }

if (!$InnoCompiler) {
    $Command = Get-Command ISCC.exe -ErrorAction SilentlyContinue
    if ($Command) { $InnoCompiler = $Command.Source }
    else {
        foreach ($Candidate in @("${env:ProgramFiles(x86)}/Inno Setup 6/ISCC.exe",
            "${env:ProgramFiles(x86)}/Inno Setup 7/ISCC.exe", "$env:ProgramFiles/Inno Setup 7/ISCC.exe")) {
            if (Test-Path -LiteralPath $Candidate) { $InnoCompiler = $Candidate; break }
        }
    }
}
if (!$InnoCompiler) { throw 'Provide -InnoCompiler with the path to ISCC.exe.' }
& $InnoCompiler "/DPluginDir=$Plugin" "/DArtifactDir=$OutputDirectory" "/DPluginVersion=$Version" (Join-Path $Project 'installer/dynamic-delay.iss')
if ($LASTEXITCODE) { throw "Installer build failed." }
$Artifacts = @("$Name.dll", "$Name-$Version-Windows-x64.zip", "$Name-$Version-Windows-x64-Setup.exe", "$Name-$Version-Source.zip")
$Artifacts | ForEach-Object {
    $Hash = Get-FileHash (Join-Path $OutputDirectory $_) -Algorithm SHA256
    "$($Hash.Hash.ToLowerInvariant())  $_"
} | Set-Content (Join-Path $OutputDirectory 'SHA256SUMS.txt') -Encoding ascii
