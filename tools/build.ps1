# Build the plugin and deploy it into the MO2 mod folder.
#   powershell -ExecutionPolicy Bypass -File tools\build.ps1 [-Configuration Release] [-Toolset v143]
param(
    [string]$Configuration = 'Release',
    [string]$Toolset = ''
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$msbuild = & $vswhere -latest -prerelease -products * -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
if (-not $msbuild) { throw 'MSBuild not found. Install Visual Studio with Desktop development with C++.' }
$msbArgs = @("$root\FNVIsometric.sln", "/m", "/p:Configuration=$Configuration", "/p:Platform=Win32")
if ($Toolset) { $msbArgs += "/p:PlatformToolset=$Toolset" }
& $msbuild @msbArgs
if ($LASTEXITCODE -ne 0) { throw "Build failed ($LASTEXITCODE)" }
