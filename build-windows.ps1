# Builds dist\Q6-Control.exe. Needs Visual Studio with C++ and Qt 6 for MSVC.
param([string]$Qt = $env:Q6_QT)
$ErrorActionPreference = 'Stop'
if (-not $Qt) {
    $Qt = Get-ChildItem 'C:\Qt\6.*\msvc*_64' -Directory -ErrorAction SilentlyContinue |
        Sort-Object { [version]$_.Parent.Name } | Select-Object -Last 1 -ExpandProperty FullName
}
$root = $PSScriptRoot
function Invoke-Step { & $args[0] @($args | Select-Object -Skip 1); if ($LASTEXITCODE) { throw "$($args[0]) failed ($LASTEXITCODE)" } }
if (-not $Qt -or -not (Test-Path "$Qt\bin\windeployqt.exe")) { throw "Qt 6 for MSVC was not found. Pass -Qt or set Q6_QT." }
$cmake = Get-ChildItem "$env:ProgramFiles\Microsoft Visual Studio\*\*\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" |
    Select-Object -First 1 -ExpandProperty FullName
if (-not $cmake) { $cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source }
if (-not $cmake) { throw 'CMake was not found. Install the CMake component of Visual Studio.' }
Invoke-Step $cmake -S $root -B "$root\build" -A x64 "-DCMAKE_PREFIX_PATH=$Qt"
Invoke-Step $cmake --build "$root\build" --config Release --parallel
New-Item -ItemType Directory -Force "$root\dist" | Out-Null
Copy-Item "$root\build\Release\Q6-Control.exe" "$root\dist" -Force
Invoke-Step "$Qt\bin\windeployqt.exe" --release --no-translations --no-opengl-sw --no-system-d3d-compiler --no-compiler-runtime "$root\dist\Q6-Control.exe"
Copy-Item "$Qt\plugins\platforms\qoffscreen.dll" "$root\dist\platforms" -Force   # for --check and the tests
Write-Host "Done: $root\dist\Q6-Control.exe"
