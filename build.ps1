# Build xinput1_3.dll proxy with MSVC
$ErrorActionPreference = 'Stop'
$here = $PSScriptRoot
$src  = Join-Path $here 'src'
$dist = Join-Path $here 'dist'
New-Item -ItemType Directory -Force -Path $dist | Out-Null

$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
if (-not (Test-Path $vswhere)) { throw "vswhere not found: $vswhere" }
$inst = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $inst) { throw "MSVC toolchain not found via vswhere" }
$vcvars = Join-Path $inst 'VC\Auxiliary\Build\vcvars64.bat'
if (-not (Test-Path $vcvars)) { throw "vcvars64.bat not found: $vcvars" }

$bat = Join-Path $env:TEMP 'build_dualsense_xinput.bat'
@"
@echo off
call "$vcvars" >nul
cd /d "$src"
rc /nologo /fo "$src\version.res" "$src\version.rc"
if errorlevel 1 exit /b 1
cl /nologo /LD /O2 /EHsc /std:c++17 /W3 /D_USRDLL /D_WINDLL /D_UNICODE /DUNICODE ^
   dualsense_xinput.cpp ^
   version.res ^
   /link /DEF:xinput1_3.def /OUT:"$dist\xinput1_3.dll" ^
   setupapi.lib hid.lib
if errorlevel 1 exit /b 1
echo BUILD_OK
"@ | Set-Content -Path $bat -Encoding ASCII

& cmd.exe /c $bat
if ($LASTEXITCODE -ne 0) { throw "build failed ($LASTEXITCODE)" }
Get-ChildItem (Join-Path $dist 'xinput1_3.dll') | Format-List Name,Length,LastWriteTime
