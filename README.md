# WinLayoutHotkeyHelper

`WinLayoutHotkeyHelper` is a small native Win32 utility for reliable Windows
input-language switching. It reacts when the second modifier key is pressed,
instead of relying on Windows' inconsistent modifier-release handling during
fast typing.

The application has no network code, records no ordinary keystrokes, uses no
third-party runtime, and builds into a single native `.exe`.

## Why this exists

Some Windows 11 users report that the built-in modifier-only input-language
shortcuts, especially `Ctrl+Shift` and `Alt+Shift`, may fail during fast typing:
the layout does not change, or briefly changes and returns to the previous one.
The reports point to timing around modifier-key release rather than to lost
physical key events. `Win+Space` often remains reliable in the same setup.

Microsoft has not published a dedicated KB article that confirms a root cause
or a permanent fix. This helper is a local workaround: it handles the selected
shortcut when the second modifier is pressed, before Windows processes the
release sequence.

- [Microsoft Q&A: Ctrl+Shift changes language once in 2–5 tries](https://learn.microsoft.com/en-us/answers/questions/4068319/ctrl-shift-changes-language-once-in-2-5-tries)
- [Microsoft Tech Community: language switch hotkeys do not always work or work slowly](https://techcommunity.microsoft.com/discussions/windows11/windows-11-language-switch-hot-keys-dont-always-work-or-work-slowly-/4105408)

## Quick start

Open PowerShell in the cloned repository and run:

```powershell
powershell -ExecutionPolicy Bypass -File .\build.ps1
powershell -ExecutionPolicy Bypass -File .\install.ps1 -Autostart
```

The first command builds the native executable. The second command installs it
for the current user, starts it immediately, and adds it to autostart. No
administrator privileges are required.

## System shortcut detection

On every startup, the helper reads the input-language shortcut selected in
Windows from `HKCU\Keyboard Layout\Toggle\Language Hotkey`. If that value is
absent, it falls back to the legacy `Hotkey` value.

| Value | Windows shortcut detected | Helper behavior |
| --- | --- | --- |
| `1` | `Left Alt+Shift` | Installs an `Alt+Shift` hook. Right Alt is excluded to avoid AltGr conflicts. |
| `2` | `Ctrl+Shift` | Installs a `Ctrl+Shift` hook. |
| `3` | Disabled | Does not install a hook. |
| `4` | Grave accent | Does not install a hook. |

The helper never changes the Windows setting. Restart it after changing the
system shortcut in Windows Settings.

## Build

Requirements:

- Windows 10 or Windows 11;
- Visual Studio Community or Build Tools with the **Desktop development with
  C++** workload.

Build a Release executable:

```powershell
.\build.ps1
```

The output file is `bin\WinLayoutHotkeyHelper.exe`.

## Install

Build first, then install for the current user:

```powershell
.\install.ps1
```

The installer copies the application to:

```text
%LOCALAPPDATA%\WinLayoutHotkeyHelper
```

It also creates a Windows installed-apps entry with an uninstaller.

Enable autostart at user logon and launch the helper immediately:

```powershell
.\install.ps1 -Autostart
```

Autostart uses the standard per-user `Run` registry key. Explorer launches the
native `.exe` directly at logon; no VBS launcher, Windows service, or Task
Scheduler task is used. This keeps the helper in the interactive desktop
session where global keyboard input is available.

## Uninstall

Use **Installed apps** in Windows Settings, or run:

```powershell
& "$env:LOCALAPPDATA\WinLayoutHotkeyHelper\uninstall.ps1"
```

earlier versions, clears the installed-apps entry, and deletes only the exact
installation directory after the uninstaller exits.
The uninstaller removes the `Run` entry, removes legacy helper tasks from
earlier versions, clears the installed-apps entry, and deletes only the exact
installation directory after the uninstaller exits.
earlier versions, clears the installed-apps entry, and deletes only the exact
installation directory after the uninstaller exits.

## Runtime behavior

1. Detect the configured `Ctrl+Shift` or `Left Alt+Shift` shortcut at startup.
2. Wait for the selected modifier pair.
3. On the second key-down event, request the next installed layout for the
   foreground window through `WM_INPUTLANGCHANGEREQUEST`.
4. Prevent the second modifier from reaching the Windows built-in handler, so
   a second switch is not triggered on key release.
5. Fall back to the native `Win+Space` mechanism if the foreground window
   rejects the direct layout-change request.

The helper is single-instance. Runtime logs are written to
`WinLayoutHotkeyHelper.log` in the installation directory.

## Limitations

- Windows cycles all installed layouts. Remove unused layouts in Windows if
  only two should be used.
- While the helper is active, the selected bare system shortcut is reserved.
  It can conflict with application shortcuts such as `Ctrl+Shift+C`.
- A standard-user helper may need the `Win+Space` fallback for elevated
  foreground applications.

## License

This project is licensed under the [MIT License](LICENSE).
