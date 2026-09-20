[CmdletBinding()]
param(
    [switch]$Quiet
)

$ErrorActionPreference = 'Stop'

$applicationName = 'WinLayoutHotkeyHelper'
$legacyTaskNames = @($applicationName, 'CtrlShiftFastSwitcher')
$installDirectory = Split-Path -Parent $PSCommandPath
$expectedDirectory = Join-Path ([Environment]::GetFolderPath('LocalApplicationData')) $applicationName
$markerFile = Join-Path $installDirectory '.installation-marker'
$runRegistryPath = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$legacyStartupLauncher = Join-Path ([Environment]::GetFolderPath('Startup')) "$applicationName.vbs"
$legacyStartupShortcut = Join-Path ([Environment]::GetFolderPath('Startup')) "$applicationName.lnk"

if ([IO.Path]::GetFullPath($installDirectory).TrimEnd('\') -ne [IO.Path]::GetFullPath($expectedDirectory).TrimEnd('\')) {
    throw "Refusing to remove an unexpected directory: $installDirectory"
}
if (-not (Test-Path -LiteralPath $markerFile)) {
    throw "Installation marker is missing: $markerFile"
}

foreach ($taskName in $legacyTaskNames) {
    $task = Get-ScheduledTask -TaskName $taskName -ErrorAction SilentlyContinue
    if ($null -eq $task) {
        continue
    }
    if ($task.State -eq 'Running') {
        Stop-ScheduledTask -TaskName $taskName
    }
    Unregister-ScheduledTask -TaskName $taskName -Confirm:$false
}

Remove-ItemProperty -Path $runRegistryPath -Name $applicationName -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $legacyStartupLauncher -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $legacyStartupShortcut -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\$applicationName" -Recurse -Force -ErrorAction SilentlyContinue

$cleanupScript = Join-Path ([IO.Path]::GetTempPath()) ("$applicationName-cleanup-" + [guid]::NewGuid().ToString('N') + '.cmd')
$cleanup = @"
@echo off
timeout /t 1 /nobreak >nul
rmdir /s /q "$installDirectory"
del "%~f0"
"@
Set-Content -LiteralPath $cleanupScript -Value $cleanup -Encoding ascii
Start-Process -FilePath $env:ComSpec -ArgumentList @('/c', $cleanupScript) -WindowStyle Hidden

if (-not $Quiet) {
    Write-Host "Uninstallation started. The directory will be removed after this process exits: $installDirectory"
}
