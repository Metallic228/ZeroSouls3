# Builds build\dinput8.dll (ZeroSouls) with the MSVC toolchain found via vswhere / VsDevCmd.
# Usage:  powershell -ExecutionPolicy Bypass -File scripts\build.ps1 [-Clean]
[CmdletBinding()]
param(
    [switch]$Clean
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$buildDir = Join-Path $root 'build'
$objDir = Join-Path $buildDir 'obj'

if ($Clean -and (Test-Path $buildDir)) {
    Remove-Item -Recurse -Force $buildDir
}
New-Item -ItemType Directory -Force -Path $objDir | Out-Null

function Find-VsDevCmd {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path $vswhere) {
        $install = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($install) {
            $candidate = Join-Path $install.Trim() 'Common7\Tools\VsDevCmd.bat'
            if (Test-Path $candidate) { return $candidate }
        }
    }
    $candidates = @(
        'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\VsDevCmd.bat',
        'C:\Program Files\Microsoft Visual Studio\18\Professional\Common7\Tools\VsDevCmd.bat',
        'C:\Program Files\Microsoft Visual Studio\18\Enterprise\Common7\Tools\VsDevCmd.bat',
        'C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat',
        'C:\Program Files\Microsoft Visual Studio\2022\Professional\Common7\Tools\VsDevCmd.bat',
        'C:\Program Files\Microsoft Visual Studio\2022\Enterprise\Common7\Tools\VsDevCmd.bat',
        'C:\Program Files (x86)\Microsoft Visual Studio\2019\Community\Common7\Tools\VsDevCmd.bat',
        'C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools\Common7\Tools\VsDevCmd.bat'
    )
    foreach ($candidate in $candidates) {
        if (Test-Path $candidate) { return $candidate }
    }
    throw 'VsDevCmd.bat was not found. Install the MSVC x64 build tools.'
}

$vsDevCmd = Find-VsDevCmd
$cmdFile = Join-Path $buildDir 'build.cmd'

$script = @"
@echo off
setlocal
call "$vsDevCmd" -arch=x64 -host_arch=x64 >nul
if errorlevel 1 exit /b 1
cd /d "$root"

echo [1/3] MinHook (C)
cl /nologo /c /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS /DWIN32_LEAN_AND_MEAN /DNOMINMAX /I "third_party\MinHook\include" /I "third_party\MinHook\src" /Fo"build\obj\\" third_party\MinHook\src\buffer.c third_party\MinHook\src\hook.c third_party\MinHook\src\trampoline.c third_party\MinHook\src\HDE\hde32.c third_party\MinHook\src\HDE\hde64.c
if errorlevel 1 exit /b 1

echo [2/3] ZeroSouls (C++)
cl /nologo /c /O2 /MT /std:c++20 /EHsc /utf-8 /W4 /D_CRT_SECURE_NO_WARNINGS /DWIN32_LEAN_AND_MEAN /DNOMINMAX /DUNICODE /D_UNICODE /I "third_party\MinHook\include" /Fo"build\obj\\" src\paths.cpp src\log.cpp src\game.cpp src\state.cpp src\hooks.cpp src\proxy.cpp src\dllmain.cpp
if errorlevel 1 exit /b 1

echo [3/3] Link
link /nologo /DLL /DEF:src\dinput8.def /OUT:build\dinput8.dll /IMPLIB:build\dinput8.lib /PDB:build\dinput8.pdb build\obj\*.obj version.lib user32.lib
if errorlevel 1 exit /b 1

dumpbin /nologo /exports build\dinput8.dll
"@

Set-Content -Path $cmdFile -Value $script -Encoding ASCII

& $cmdFile
if ($LASTEXITCODE -ne 0) {
    throw "Build failed with exit code $LASTEXITCODE"
}

$dll = Join-Path $buildDir 'dinput8.dll'
if (-not (Test-Path $dll)) {
    throw "Build finished but $dll is missing"
}
Write-Host "Built $dll ($((Get-Item $dll).Length) bytes)"
