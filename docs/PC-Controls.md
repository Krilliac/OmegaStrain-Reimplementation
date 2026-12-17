# PC controls for the native diagnostic viewer

OpenOmega's `--3d-sandbox` viewer displays mounted levels with diagnostic actors
and gameplay. These controls describe the current PC viewer.

## Default controls

| Action | Primary | Secondary |
| --- | --- | --- |
| Move forward | W | Up arrow |
| Move back | S | Down arrow |
| Move left | A | Left arrow |
| Move right | D | Right arrow |
| Fire | Left mouse | Controller right trigger* |
| Target / aim | Right mouse | Controller left trigger* |
| Follow / free camera | Tab | Controller North button |
| Jump | Space | Unbound |
| Sprint | Left Shift | Unbound |
| Crouch | Left Ctrl | Unbound |
| Reload | R | Unbound |
| Toggle cover | C | Unbound |
| Throw projectile | G | Unbound |
| Toggle mouse look | M | Unbound |
| Primary weapon slot | 1 | Unbound |
| Sidearm slot | 2 | Unbound |

Hold target and move the mouse to look around, or use M to capture mouse look.
Jump requires grounded follow mode. Sprint and crouch are held actions, and aim
overrides sprint. Free camera uses E/Q for vertical movement. J/L turn the view
and I/K change pitch. F also fires, and T or V also targets/aims.

Assigning a shortcut such as Q to another action takes precedence over its
original shortcut. Rebinding a primary removes its old profile binding, while an
unchanged secondary remains active. The profile stores the starred controller
trigger defaults, but the current SDL button path does not translate trigger
axes. Controller buttons require `--set=input.gamepad_enabled=true`.

## Change controls with F2

F2 opens the panel during offline `--3d-sandbox` DiagnosticPlay. It is unavailable
in menus, movies, retail previews, capture/replay runs and multiplayer sessions.
Gameplay pauses while the panel is open. The panel edits the 16 primary bindings
listed above. Secondary bindings are retained and can be edited in the file.

- Up/Down selects an action. Left/Right switches columns at the same row.
- Enter starts listening for a key or mouse button.
- Escape or F2 while listening cancels that capture and keeps the panel open.
- Delete clears the selected primary in the draft.
- F8 saves the draft and applies it immediately, keeping the panel open.
- F9 restores defaults in the draft. F8 is required to apply that reset.
- Escape or F2 while browsing closes the panel and discards unsaved changes.

A conflict message names the action that already uses the key or button.
Clear or rebind that existing slot first. Supported
captures are letters, digits, navigation/modifier keys and the five mouse buttons.
Function keys and unsupported inputs cannot become bindings. F12 still captures
a screenshot. A failed save preserves the active bindings and the editable draft.

Outside the panel, F8/F9 cycle mounted levels, brackets select a briefing level,
and F4 deploys it. F5 reloads a cooked package when one is active. F6/F7 save and
restore an in-memory diagnostic checkpoint. F3 toggles telemetry, F12 captures
a screenshot, and F10 quits. Backspace/Escape perform the viewer's back action.

## Keep a private profile

Set `OPENOMEGA_DATA_ROOT` locally to your owned ISO or extracted disc root. From
the repository root, create a dedicated profile outside the source tree and launch
the already-built Release executable. This example changes jump and sprint.

```powershell
$profileDir = Join-Path $env:LOCALAPPDATA ('OpenOmega/pc-profiles/' + [guid]::NewGuid())
New-Item -ItemType Directory -Path $profileDir | Out-Null
$profilePath = Join-Path $profileDir 'input_bindings.cfg'
[IO.File]::WriteAllLines($profilePath, @('jump.primary=key:Z', 'sprint.primary=mouse:Middle'))
& .\build\msvc\products\game\Release\openomega.exe `
  --developer-diagnostics --3d-sandbox --start-diagnostic-play `
  "--data-root=$env:OPENOMEGA_DATA_ROOT" --level=MINSK "--input-profile=$profilePath"
```

Profile keys and tokens are case-sensitive `action.primary=value` or
`action.secondary=value`, with no spaces around `=`. Omitted entries keep their
defaults. `none` clears a slot. F8 saves to the explicit `--input-profile` path.
Without that option, the viewer uses `input_bindings.cfg` beside its platform-local
configuration. Missing, invalid or conflicting profiles fall back to defaults.
Create the parent directory before saving and use a regular file path without
symlinks, junctions or `..` components.

If a legacy profile uses a new default key for another action, that assignment
wins and the affected new slot starts unbound. Once the file contains any of
the nine new actions, duplicate assignments must be resolved explicitly.
