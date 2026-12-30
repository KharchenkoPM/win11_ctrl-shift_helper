[CmdletBinding()]
param(
    [switch]$Autostart,
    [switch]$NoStart
)

$ErrorActionPreference = 'Stop'

function Get-InteractiveUserContext {
    $explorer = Get-Process explorer -ErrorAction SilentlyContinue |
        Sort-Object SessionId |
        Select-Object -First 1
    if ($null -ne $explorer) {
        $process = Get-CimInstance Win32_Process -Filter "ProcessId=$($explorer.Id)" -ErrorAction SilentlyContinue
        if ($null -ne $process) {
            $owner = Invoke-CimMethod -InputObject $process -MethodName GetOwner -ErrorAction SilentlyContinue
            if ($null -ne $owner -and $owner.ReturnValue -eq 0 -and $owner.User) {
                $userId = "$($owner.Domain)\$($owner.User)"
                $sid = (New-Object System.Security.Principal.NTAccount($owner.Domain, $owner.User)).Translate([System.Security.Principal.SecurityIdentifier]).Value
                $profile = Get-CimInstance Win32_UserProfile -Filter "SID='$sid'" -ErrorAction SilentlyContinue
                if ($null -ne $profile -and $profile.LocalPath) {
                    return [pscustomobject]@{
                        Sid = $sid
                        LocalAppData = Join-Path $profile.LocalPath 'AppData\Local'
                    }
                }
            }
        }
    }

    $identity = [System.Security.Principal.WindowsIdentity]::GetCurrent()
    return [pscustomobject]@{
        Sid = $identity.User.Value
        LocalAppData = [Environment]::GetFolderPath('LocalApplicationData')
    }
}

$applicationName = 'WinLayoutHotkeyHelper'
$legacyTaskNames = @($applicationName, 'CtrlShiftFastSwitcher')
$projectRoot = Split-Path -Parent $PSCommandPath
$sourceExecutable = Join-Path $projectRoot 'bin\WinLayoutHotkeyHelper.exe'
$sourceUninstaller = Join-Path $projectRoot 'uninstall.ps1'
$sourceReadme = Join-Path $projectRoot 'README.md'
$sourceLicense = Join-Path $projectRoot 'LICENSE'

if (-not (Test-Path -LiteralPath $sourceExecutable)) {
    throw "Native executable was not found: $sourceExecutable. Run .\build.ps1 first."
}
if (-not (Test-Path -LiteralPath $sourceUninstaller)) {
    throw "Uninstaller source was not found: $sourceUninstaller"
}

$interactiveUser = Get-InteractiveUserContext
$installDirectory = Join-Path $interactiveUser.LocalAppData $applicationName
$installedExecutable = Join-Path $installDirectory "$applicationName.exe"
$installedUninstaller = Join-Path $installDirectory 'uninstall.ps1'
$logFile = Join-Path $installDirectory "$applicationName.log"
$markerFile = Join-Path $installDirectory '.installation-marker'
$runRegistryPath = "Registry::HKEY_USERS\$($interactiveUser.Sid)\Software\Microsoft\Windows\CurrentVersion\Run"
$runCommand = '"' + $installedExecutable + '" --log "' + $logFile + '"'
$startupDirectory = Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs\Startup'
$legacyStartupLauncher = Join-Path $startupDirectory "$applicationName.vbs"
$legacyStartupShortcut = Join-Path $startupDirectory "$applicationName.lnk"

Get-Process -Name $applicationName -ErrorAction SilentlyContinue | ForEach-Object {
    if ($_.Path -eq $installedExecutable) {
        Stop-Process -Id $_.Id -Force
        # The executable stays locked until the process is gone.
        $_.WaitForExit(5000) | Out-Null
    }
}

# Migrate task-based development installs to the Startup-folder model. These
# exact task names belong to earlier versions of this utility only.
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

New-Item -ItemType Directory -Path $installDirectory -Force | Out-Null
Copy-Item -LiteralPath $sourceExecutable -Destination $installedExecutable -Force
Copy-Item -LiteralPath $sourceUninstaller -Destination $installedUninstaller -Force
if (Test-Path -LiteralPath $sourceReadme) {
    Copy-Item -LiteralPath $sourceReadme -Destination (Join-Path $installDirectory 'README.md') -Force
}
if (Test-Path -LiteralPath $sourceLicense) {
    Copy-Item -LiteralPath $sourceLicense -Destination (Join-Path $installDirectory 'LICENSE') -Force
}
Set-Content -LiteralPath $markerFile -Value 'WinLayoutHotkeyHelper 1.1.0' -Encoding ascii

$uninstallRegistryPath = "Registry::HKEY_USERS\$($interactiveUser.Sid)\Software\Microsoft\Windows\CurrentVersion\Uninstall\$applicationName"
$uninstallCommand = 'powershell.exe -NoProfile -ExecutionPolicy Bypass -File "' + $installedUninstaller + '"'
New-Item -Path $uninstallRegistryPath -Force | Out-Null
New-ItemProperty -Path $uninstallRegistryPath -Name 'DisplayName' -Value $applicationName -PropertyType String -Force | Out-Null
New-ItemProperty -Path $uninstallRegistryPath -Name 'DisplayVersion' -Value '1.1.0' -PropertyType String -Force | Out-Null
New-ItemProperty -Path $uninstallRegistryPath -Name 'Publisher' -Value 'KharchenkoPM' -PropertyType String -Force | Out-Null
New-ItemProperty -Path $uninstallRegistryPath -Name 'DisplayIcon' -Value $installedExecutable -PropertyType String -Force | Out-Null
New-ItemProperty -Path $uninstallRegistryPath -Name 'InstallLocation' -Value $installDirectory -PropertyType String -Force | Out-Null
New-ItemProperty -Path $uninstallRegistryPath -Name 'UninstallString' -Value $uninstallCommand -PropertyType String -Force | Out-Null
New-ItemProperty -Path $uninstallRegistryPath -Name 'QuietUninstallString' -Value ($uninstallCommand + ' -Quiet') -PropertyType String -Force | Out-Null
New-ItemProperty -Path $uninstallRegistryPath -Name 'NoModify' -Value 1 -PropertyType DWord -Force | Out-Null
New-ItemProperty -Path $uninstallRegistryPath -Name 'NoRepair' -Value 1 -PropertyType DWord -Force | Out-Null

if ($Autostart) {
    New-Item -Path $runRegistryPath -Force | Out-Null
    New-ItemProperty -Path $runRegistryPath -Name $applicationName -Value $runCommand -PropertyType String -Force | Out-Null
} else {
    Remove-ItemProperty -Path $runRegistryPath -Name $applicationName -ErrorAction SilentlyContinue
}

Remove-Item -LiteralPath $legacyStartupLauncher -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath $legacyStartupShortcut -Force -ErrorAction SilentlyContinue

if (-not $NoStart) {
    Start-Process `
        -FilePath $installedExecutable `
        -ArgumentList ('--log "{0}"' -f $logFile) `
        -WorkingDirectory $installDirectory `
        -WindowStyle Hidden
}

Write-Host "Installed to: $installDirectory"
Write-Host "Log file: $logFile"
if ($Autostart) {
    Write-Host "Autostart registry value: $runRegistryPath\$applicationName"
} else {
    Write-Host 'Autostart was not enabled. Re-run with -Autostart to enable it.'
}
