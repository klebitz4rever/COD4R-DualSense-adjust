# Build the COD4R DualSense patch.
#   dist\xinput1_3.dll        shipping patch (bridge + XInput passthrough, ViGEm embedded)
#   dist\dualsense_ds4.ini    configuration
#   build\COD4R-DualSenseHost.exe optional selftest/diagnostic host
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$build = Join-Path $root 'build'
$dist = Join-Path $root 'dist'
New-Item -ItemType Directory -Force -Path $build, $dist | Out-Null

function Find-VcVars {
    $candidates = @(
        'D:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat',
        'C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat',
        'C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat',
        'C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat',
        'C:\Program Files (x86)\Microsoft Visual Studio\2019\Community\VC\Auxiliary\Build\vcvars64.bat'
    )
    foreach ($c in $candidates) { if (Test-Path $c) { return $c } }
    $vswhere = 'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path $vswhere) {
        $p = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($p) {
            $vc = Join-Path $p 'VC\Auxiliary\Build\vcvars64.bat'
            if (Test-Path $vc) { return $vc }
        }
    }
    throw 'vcvars64.bat not found'
}

$vcvars = Find-VcVars
Write-Host "Using $vcvars"

# Resource payload (ViGEmClient) must sit next to the .rc file.
Copy-Item (Join-Path $root 'third_party\vigemclient.dll') `
          (Join-Path $root 'resources\vigemclient.dll') -Force

$srcDir = Join-Path $root 'src'
$coreSources = @('host_core.cpp', 'dualsense.cpp', 'vigem_host.cpp', 'health.cpp') |
    ForEach-Object { '"' + (Join-Path $srcDir $_) + '"' }
$coreList = $coreSources -join ' '

# 1) shipping DLL
$dllCmd = "call `"$vcvars`" >nul 2>&1 && cd /d `"$build`" && " +
          "rc /nologo /fo proxy.res `"$root\resources\proxy.rc`" && " +
          "cl /nologo /LD /std:c++17 /EHsc /MD /O2 /W3 /utf-8 " +
          "$coreList `"$srcDir\xinput_proxy.cpp`" " +
          "/Fe:xinput1_3.dll /link /DEF:`"$srcDir\xinput1_3.def`" proxy.res " +
          "setupapi.lib hid.lib ole32.lib"
Write-Host '--- building xinput1_3.dll ---'
cmd /c $dllCmd
if ($LASTEXITCODE -ne 0) { throw "DLL build failed ($LASTEXITCODE)" }

# 2) optional selftest host
$exeCmd = "call `"$vcvars`" >nul 2>&1 && cd /d `"$build`" && " +
          "cl /nologo /std:c++17 /EHsc /MD /O2 /W3 /utf-8 " +
          "$coreList `"$srcDir\main.cpp`" " +
          "/Fe:COD4R-DualSenseHost.exe /link setupapi.lib hid.lib ole32.lib"
Write-Host '--- building COD4R-DualSenseHost.exe ---'
cmd /c $exeCmd
if ($LASTEXITCODE -ne 0) { throw "EXE build failed ($LASTEXITCODE)" }

Copy-Item (Join-Path $build 'xinput1_3.dll') (Join-Path $dist 'xinput1_3.dll') -Force
Copy-Item (Join-Path $root 'config\dualsense_ds4.ini') (Join-Path $dist 'dualsense_ds4.ini') -Force

Write-Host ''
Write-Host 'Build OK:'
Get-ChildItem $dist | Select-Object Name, Length | Format-Table -AutoSize | Out-String | Write-Host
