# Builds and runs the tests that don't need ARK. See tests\Tests.cpp.
param([string]$AsaApi = (Join-Path $PSScriptRoot 'extern\AsaApi'))
$ErrorActionPreference = 'Stop'
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -version '[17.0,18.0)' -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw 'Visual Studio 2022 with the C++ x64 tools was not found.' }
$out = Join-Path $PSScriptRoot 'out\tests'
New-Item -ItemType Directory -Force -Path $out, "$out\include" | Out-Null
# Only this one header of AsaApi, so that the stand-in for the rest is used
Copy-Item (Join-Path $AsaApi 'AsaApi\Core\Public\json.hpp') "$out\include" -Force
@"
@call "$vs\VC\Auxiliary\Build\vcvars64.bat" >nul
@cl /nologo /std:c++20 /EHsc /O2 /W4 /DNOMINMAX /DPROJECT_NAME=\"ArkServerPerformance\" /I"$PSScriptRoot\tests\stub" /I"$PSScriptRoot\src" /external:W0 /external:I"$out\include" /Fo"$out\\" /Fe"$out\Tests.exe" "$PSScriptRoot\tests\Tests.cpp" "$PSScriptRoot\src\Config.cpp"
"@ | Set-Content -Encoding Default "$out\build.cmd"
cmd /c "$out\build.cmd"
if ($LASTEXITCODE -ne 0) { throw "The build failed ($LASTEXITCODE)." }
& "$out\Tests.exe" (Join-Path $PSScriptRoot 'configs\config.json')
if ($LASTEXITCODE -ne 0) { throw 'A test failed.' }
