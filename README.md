# WinLayoutHotkeyHelper

`WinLayoutHotkeyHelper` is a small native Win32 utility for reliable Windows
input-language switching. It tracks the modifier-only shortcut itself and
requests the layout change directly, instead of relying on Windows'
inconsistent handling of that shortcut.

The application has no network code, records no ordinary keystrokes, uses no
third-party runtime, and builds into a single native `.exe`.

## Why this exists

Some Windows 11 users report that the built-in modifier-only input-language
shortcuts, especially `Ctrl+Shift` and `Alt+Shift`, may fail during fast typing:
the layout does not change, or briefly changes and returns to the previous one.
The reports point to timing around modifier-key release rather than to lost
physical key events. `Win+Space` often remains reliable in the same setup.

Microsoft has not published a dedicated KB article that confirms a root cause
or a permanent fix. This helper is a local workaround: it watches the selected
shortcut on a dedicated high-priority thread, cancels the built-in toggle and
switches the layout itself. Application shortcuts such as `Ctrl+Shift+V` and
`Ctrl+Shift+Esc` keep working.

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
absent, it falls back to the legacy `Hotkey` value. If both are absent, the
setting was never changed and the Windows default, `Left Alt+Shift`, is used.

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

The uninstaller removes the `Run` entry, removes legacy helper tasks from
earlier versions, clears the installed-apps entry, and deletes only the exact
installation directory after the uninstaller exits.

## Runtime behavior

1. Detect the configured `Ctrl+Shift` or `Left Alt+Shift` shortcut at startup.
2. Watch for the selected modifier pair. No key is ever blocked.
3. When the pair is pressed, send an unassigned key (`0xE8`) so that Windows
   drops its own pending toggle.
4. When one of the two modifiers is released and no other key, mouse button or
   wheel was used in between, post `WM_INPUTLANGCHANGEREQUEST` with the next
   installed layout to the window that has keyboard focus.
5. Fall back to the native `Win+Space` mechanism if the request cannot be
   posted.

The keyboard hook runs on its own high-priority thread and does nothing but
track the shortcut. Window queries and logging happen on another thread,
so a loaded system does not make the hook miss the Windows time limit. The hook
is reinstalled every 10 seconds because Windows removes a timed-out hook
without notifying the application.

The helper is single-instance. Runtime logs are written to
`WinLayoutHotkeyHelper.log` in the installation directory.

## Limitations

- Windows cycles all installed layouts. Remove unused layouts in Windows if
  only two should be used.
- The layout changes when the shortcut is released. A letter pressed while both
  modifiers are still held makes it an application shortcut, and the layout
  stays as it was.
- A standard-user helper receives no keys while an elevated (administrator)
  window has focus; the built-in Windows behavior applies there.

## License

This project is licensed under the [MIT License](LICENSE).
