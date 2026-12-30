[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Release'
)

$ErrorActionPreference = 'Stop'

$projectRoot = Split-Path -Parent $PSCommandPath
$sourceFile = Join-Path $projectRoot 'src\main.cpp'
$outputDirectory = Join-Path $projectRoot 'bin'
$executable = Join-Path $outputDirectory 'WinLayoutHotkeyHelper.exe'
$objectFile = Join-Path $outputDirectory 'WinLayoutHotkeyHelper.obj'

if (-not (Test-Path -LiteralPath $sourceFile)) {
    throw "Source file not found: $sourceFile"
}

$vsDevCmdCandidates = @(
    "$env:ProgramFiles\Microsoft Visual Studio\18\Community\Common7\Tools\VsDevCmd.bat",
    "$env:ProgramFiles\Microsoft Visual Studio\2022\Community\Common7\Tools\VsDevCmd.bat",
    "${env:ProgramFiles(x86)}\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat"
)
$vsDevCmd = $vsDevCmdCandidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
if (-not $vsDevCmd) {
    throw 'Visual Studio C++ Build Tools were not found. Install the Desktop development with C++ workload.'
}

New-Item -ItemType Directory -Path $outputDirectory -Force | Out-Null

if ($Configuration -eq 'Debug') {
    $compileOptions = '/std:c++20 /EHsc /W4 /permissive- /Zi /Od /MDd /D_DEBUG'
} else {
    $compileOptions = '/std:c++20 /EHsc /W4 /permissive- /O2 /MT /DNDEBUG'
}

$command = @"
call "$vsDevCmd" -arch=x64 -host_arch=x64 >nul && cl.exe /nologo $compileOptions /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /Fo"$objectFile" /Fe"$executable" "$sourceFile" user32.lib shell32.lib advapi32.lib imm32.lib /link /SUBSYSTEM:WINDOWS
"@

cmd.exe /d /s /c $command
if ($LASTEXITCODE -ne 0) {
    throw "C++ build failed with exit code $LASTEXITCODE"
}

Write-Host "Built: $executable"
