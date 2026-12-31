# Builds the plugin into out\ArkServerPerformance. See README.md for what you need first.
param([string]$AsaApi = (Join-Path $PSScriptRoot 'extern\AsaApi'), [string]$Vcpkg = 'C:\vcpkg')
$ErrorActionPreference = 'Stop'
if (-not (Test-Path (Join-Path $AsaApi 'out_lib\AsaApi.lib'))) { throw "$AsaApi\out_lib\AsaApi.lib is missing, see README.md" }
if (-not (Test-Path (Join-Path $Vcpkg 'scripts\buildsystems\msbuild\vcpkg.props'))) { throw "vcpkg not found in $Vcpkg, set it with -Vcpkg" }
# MSBuild needs full paths
$AsaApi = (Resolve-Path $AsaApi).Path.TrimEnd('\')
$Vcpkg = (Resolve-Path $Vcpkg).Path.TrimEnd('\')
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { throw 'Visual Studio is not installed.' }
# The project uses the VS 2022 toolset
$vs = & $vswhere -version '[17.0,18.0)' -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Visual Studio 2022 with the C++ x64 tools was not found.' }
# MSBuild needs one trailing backslash. In a quoted path it has to be doubled
$root = if ($Vcpkg -match ' ') { "$Vcpkg\\" } else { "$Vcpkg\" }
& (Join-Path $vs 'MSBuild\Current\Bin\MSBuild.exe') (Join-Path $PSScriptRoot 'ArkServerPerformance.sln') /p:Configuration=Release /p:Platform=x64 "/p:AsaApiDir=$AsaApi" "/p:VcpkgRoot=$root" `
    "/p:ForceImportBeforeCppTargets=$Vcpkg\scripts\buildsystems\msbuild\vcpkg.props" "/p:ForceImportAfterCppTargets=$Vcpkg\scripts\buildsystems\msbuild\vcpkg.targets" /m /v:minimal /nologo
if ($LASTEXITCODE -ne 0) { throw "The build failed (MSBuild exit code $LASTEXITCODE)." }
$to = Join-Path $PSScriptRoot 'out\ArkServerPerformance'
New-Item -ItemType Directory -Force -Path $to | Out-Null
Copy-Item (Join-Path $PSScriptRoot 'out\ArkServerPerformance.dll'), (Join-Path $PSScriptRoot 'configs\config.json'), (Join-Path $PSScriptRoot 'configs\PluginInfo.json'), (Join-Path $PSScriptRoot 'LICENSE'), (Join-Path $PSScriptRoot 'THIRD-PARTY-NOTICES.txt') $to -Force
Write-Host "Built: $to"
