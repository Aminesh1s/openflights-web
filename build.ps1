# build.ps1 - Build the OpenFlights web server on Windows (MSYS2 / MinGW g++).
# Usage:  .\build.ps1          (build)
#         .\build.ps1 -Run     (build, then start the server on http://localhost:8080)
param([switch]$Run)
$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot

$sources = Get-ChildItem src\*.cpp | ForEach-Object { $_.FullName }
Write-Host "Compiling $($sources.Count) files..."
& g++ -std=c++17 -O2 -Wall -Wextra -o openflights.exe @sources -lws2_32 -static
if ($LASTEXITCODE -ne 0) { throw "Build failed" }
Write-Host "Built openflights.exe"

if ($Run) { & .\openflights.exe }
