# PC controls for the native diagnostic viewer

OpenOmega's mounted native level viewer (`--developer-diagnostics` non-sandbox
level play and `--3d-sandbox`) displays mounted levels with tactical actors,
overlays, and gameplay. These controls describe the current PC viewer.

## Default controls

| Action | Primary | Secondary |
| --- | --- | --- |
| Move forward | W | Up arrow |
| Move back | S | Down arrow |
| Move left | A | Left arrow |
| Move right | D | Right arrow |
| Fire | Left mouse | Controller right trigger |
| Target / aim | Right mouse | Controller left trigger |
| Follow / free camera | Tab | Controller North button |
| Jump | Space | Unbound |
| Sprint | Left Shift | Unbound |
| Crouch | Left Ctrl | Unbound |
| Reload | R | Unbound |
| Toggle cover | C | Unbound |
| Throw projectile | G | Unbound |
| Interact / Open door | U | Unbound |
| Toggle mouse look | M | Unbound |
| Primary weapon slot | 1 | Unbound |
| Sidearm slot | 2 | Unbound |
| Gadget slot | 3 | Unbound |
| Pause menu | P | Unbound |
| Graphics preset toggle | Insert | Unbound |
| UI style toggle | Home | Unbound |

In mounted tactical play, W/S move along the current heading and A/D
strafe. J/L turn left and right. I/K look up and down. The right stick
controls both axes. Looking up or down keeps movement horizontal. In the
save panel, L loads the selected slot.

In offline follow view, hold the target action (right mouse by default)
and move the mouse to aim. Press M to steer without holding target, then
press M again to release. Opening a menu or losing focus releases capture.
Press M to resume it. The left trigger aims without capturing the mouse
and the right trigger fires. The vertical angle changes gunfire and
flashlight direction. Throwables keep their existing arc.

In mounted single-player follow view, hold V to aim without target lock.
While aiming, the camera center selects a point on the level. Shots travel
from the player toward that point, so nearby cover can still block them.
Manual aimed fire uses a narrower hit area that follows the guard's
standing or crouched height. A shot over low cover can hit an exposed
head. Weapon spread and recoil still apply. Holding the target action
keeps the broader hit area, even when V is held. Hip fire, preset camera
views and live multiplayer also keep the broader hit area.

Hold target to show red brackets and a health bar on the first guard
in the assisted line of fire. The guard must be within 45 units and
within weapon reach. In follow view, cover can block the muzzle or the
camera's view of the guard. Turn away or release target to clear the
brackets. They do not steer your aim or guarantee a hit. The orange
objective diamond can still point to a guard behind cover.

In the sandbox, hold target and move the mouse to look around, or use M to capture mouse look.
Jump requires grounded follow mode. Sprint and crouch are held actions, and aim
overrides sprint. Free camera uses E/Q for vertical movement. J/L turn the view
and I/K change pitch. F also fires, and T or V also targets/aims.

Assigning a shortcut such as Q to another action takes precedence over its
original shortcut. Changing one slot leaves the other active.

While a mounted player walks downhill, the viewer checks for shallow ground
just under the player's center. This keeps small downhill gaps from briefly
disabling Jump. The correction requires prior ground contact and horizontal
movement. It does not apply on jump input or over an unsupported edge.

## Use a controller

Add `--set=input.gamepad_enabled=true` at startup to enable the first available
SDL gamepad. Controller discovery is off by default. In offline 3D play the left
stick moves and the right stick turns and tilts the camera. Each stick has a
20% radial dead zone. Movement speed scales with deflection. A directional key
takes priority over left-stick movement, and a turn or pitch key takes priority
over that right-stick axis. The triggers engage at about 55% and release at 40%.
Both camera modes use screen-relative left and right.

Opening the controls panel, changing profiles, losing focus or disconnecting
clears gameplay input from the sticks and triggers. Release a held trigger
before assigning or pressing it again. Capture/replay and multiplayer sessions
do not consume the new analog controls.

For mounted offline play, click the **left stick** to cycle inspection
views. With the information strip visible, press a **shoulder button**
to open the level browser. Shoulders move the selection. Use the south
face button to load or the east face button to cancel. Remapped gameplay
actions can take priority over these shortcuts. While the browser is open,
the **west face button** is reserved for opening the selected saved view.
Release it before using its gameplay binding again.

During offline mounted play, click the **right stick** (R3) to pause
and open the [PC checkpoint choices](#resume-offline-play-on-pc).
If you assigned that click to a gameplay action, your binding takes
priority. You can still save and load with F6 and F7.

## Change PC controls

Select **Options** from the decoded title preview, or press F2 during offline
DiagnosticPlay (both `--3d-sandbox` and non-sandbox mounted level scenes). Both
open the same PC controls panel. F2 alone does nothing on the title. The editor
stays unavailable during movies, capture/replay runs, fixed-step runs and
multiplayer sessions. Gameplay or title animation pauses while the panel is
open. All 22 actions have two slots across Pages 1 and 2 (16 movement, combat
and equipment actions on Page 1; 6 menu and system actions on Page 2: Confirm,
Cancel/Back, Next Page, Prev Page, Wireframe and Pause/Quit). Page 3
(**Tuning & Accessibility**) exposes all 6 input tuning controls on the left
column and all 6 accessibility toggles/steppers on the right column, and Page 4
(**Graphics & Rendering**) exposes 8 full-width rendering and presentation
controls (Rendering Preset, Internal Resolution Scale, Enhanced Lighting, Actor
Contact Shadows, Anisotropic Filtering, Filmic Tonemap, PC-Adapted Menu Text,
and **UI Style**: `CUSTOM IPCA` vs `VANILLA DISC`).

With a mouse, click an action name to select it. Click **Primary** or
**Secondary** at the top to switch slots, or click **PAGE 1/4 [ ]** to cycle
pages. Click the binding beside an action on Pages 1–2 to start listening, then
press the new key or mouse button. On Pages 3–4, click any row (or press Enter) to
step or toggle that setting, or click **Clear** / press Delete to reset that
row to its default.
The editor uses the **physical left button** for these clicks even if you
remapped Fire. Moving the pointer highlights the item under it and leaves
the selected action in place.

- **Clear** removes the selected binding from the draft.
- **Save** writes and applies your changes.
- **Close** discards any changes made since the last save.

While listening, mouse buttons are binding inputs. Use Escape or F2 to
cancel. The Save and Clear buttons are hidden until listening ends.

With a keyboard, use these shortcuts.

- Up/Down selects a row. Left/Right switches columns at the same row on Pages 1 and 3.
- `[` or `]` cycles through Pages 1, 2, 3 and 4.
- Tab switches between primary and secondary slots on Pages 1–2.
- Enter listens for a key, mouse button or an enabled controller button or trigger
  on Pages 1–2, or steps/toggles the selected setting on Pages 3–4.
  While listening, Tab and Delete are bindable keys. Stick motion is ignored.
- Escape or F2 while listening cancels that capture and keeps the panel open.
- Delete while browsing clears the selected binding slot on Pages 1–2, or resets the selected setting to default on Pages 3–4.
- F8 saves the draft (`input_bindings.cfg` and, when accessibility or graphics/UI style changed, `openomega.cfg`) and applies it immediately, keeping the panel open.
- F9 restores default bindings, tuning, accessibility and graphics/UI style in the draft. F8 is required to apply that reset.
- Escape or F2 while browsing closes the panel and discards unsaved changes.

With controller input enabled, the D-pad moves between actions and columns.
Use the face buttons according to their position on the controller.

| While browsing | Action |
| --- | --- |
| North (top) | Switch between primary and secondary |
| South (bottom) | Start listening for a new binding |
| West (left) | Clear the current slot in the draft |
| East (right) | Close and discard unsaved changes |
| Right shoulder (RB) | Cycle through Pages 1–4 (Bindings, Menu/System, Tuning & Accessibility, Graphics & UI Style) |
| Start | Save and apply the draft |

When the panel is listening, release the button that started capture before
pressing the control to bind. The D-pad and face buttons can now be bound,
including East. Use Escape or F2 to cancel capture without changing a slot.

A conflict message names the action that already uses the key or button.
Clear or rebind that existing slot first. For example, to keep Space for Jump
and add a controller shortcut, select Jump, press Tab to select Secondary,
press Enter, press the controller's west face button, then press F8.
Supported keyboard and mouse inputs include letters, digits, navigation and
editing keys (Arrows, Home, End, Insert, Delete, Page Up, Page Down, Space,
Enter, Backspace, Tab), modifiers (Left/Right Shift, Left/Right Ctrl,
Left/Right Alt, Caps Lock), punctuation (`-`, `=`, `[`, `]`, `\`, `;`, `'`,
`,`, `.`, `/`, `` ` ``), Numpad keys (`0`–`9`, `.`, `+`, `-`, `*`, `/`), and
five mouse buttons.
Function keys and unsupported inputs cannot become bindings. F12 still captures
a screenshot. A failed save preserves the active bindings and the editable draft.

### Optional analog and mouse tuning (`input_bindings.cfg`)

The `input_bindings.cfg` file (loaded from the default profile path or
`--input-profile`) accepts six optional tuning keys alongside action bindings.
Default values are omitted when saving. Invalid or out-of-range values reject
the file fail-closed without changing active bindings.

| Key | Allowed values | Default | Effect |
| --- | --- | --- | --- |
| `gamepad.deadzone_percent` | `0`–`50` | `20` | Radial stick deadzone percentage |
| `gamepad.look_sensitivity_percent` | `25`–`400` | `100` | Look-stick scale percentage |
| `gamepad.invert_y` | `true` / `false` | `false` | Inverts look-stick vertical axis |
| `gamepad.swap_sticks` | `true` / `false` | `false` | Swaps movement and look sticks |
| `mouse.sensitivity_percent` | `25`–`400` | `100` | Relative mouse look scale percentage |
| `mouse.invert_y` | `true` / `false` | `false` | Inverts vertical mouse look delta |

Outside the panel, F8 opens `PcSaveSlotsPanel` during non-sandbox mounted play
(in `--3d-sandbox`, F8/F9 cycle mounted levels immediately and Shift+F8 opens
`PcSaveSlotsPanel`), brackets select a briefing level, and F4 deploys it. F5
reloads a cooked package when one is active. F6/F7 save and restore a checkpoint
during play or a camera view during inspection. F3 toggles telemetry, F12
captures a screenshot, and F10 quits. Backspace/Escape perform the viewer's back
action.

## Choose a mounted level

During offline diagnostic play, press **[** or **]** to select a destination.
The HUD shows the active level, the proposed destination and the F4 shortcut
for four seconds. Press **F4** to load the selection. In `--3d-sandbox`, F8 and
F9 still switch levels immediately (in non-sandbox mounted play, F8 opens
`PcSaveSlotsPanel` and F9 switches levels).

To see the whole list, press **F11** once to open the information strip,
then press either bracket key. This also works from the details panel. The
browser pauses the scene and its inspection camera. The border marks the
selection and the green indicator marks the loaded level. The list shows
18 entries per page in viewer order.

| Key | While the level browser is open |
| --- | --- |
| `[` or `]` | Move to the previous or next entry, stopping at the ends |
| Mouse | Hover to select. Click **VIEW** to open a bookmark or click elsewhere on the row to load the level. Both use the mouse button assigned to Fire |
| Enter or F4 | Load the selection and return to the information strip |
| F7 | Go to the selected level's saved inspection view |
| F1, Escape or Backspace | Cancel and reselect the loaded level |
| F11 | Cancel and switch to clean scenery |

The gap between columns and the margins around the list ignore clicks.
Opening the browser releases captured mouse look. Press M after leaving
the browser to capture the mouse again.

If loading fails, the current level stays active. Choose another entry or
retry. The list describes mounted data. Its order and availability do not
represent campaign progression.

## Inspect a mounted level with F11

During offline mounted play, F11 cycles through three views.

1. **Level information** hides the diagnostic characters, markers and projectiles.
   The strip shows the level code, visual (VIS) or collision (COL) geometry,
   the number of source cells contributing to the scene, and the texture count.
   TEST OBJ identifies the built-in diagnostic objectives. MANIFEST OBJ indicates
   that a project scene manifest supplied an accepted objective graph.
   Press **F1** on this strip to open the details panel. The panel pauses
   camera movement and hides the world until you return. With the strip
   visible, **F6** saves your view and **F7** returns to it.
2. **Scenery** hides the strip too. F12 captures the unobstructed view.
3. **Diagnostics** resumes the player and the original follow or free camera.

Both inspection views pause the diagnostic simulation. Use WASD, E/Q and
mouse look or the controller to move the separate inspection camera. Tab
is inactive during inspection. F8/F9 retain the view mode while starting
the next level at its own camera position. Switching levels replaces the
current scene. F11 has no effect in a standalone arena or cooked scene.

On automatic starts in mounted visual levels, the viewer checks for nearby
floor support and surrounding structure. If the original position is on a
narrow surface or unusually exposed, it checks nearby navigation points
against collision, headroom, nearby actors and camera clearance. The viewer
keeps the original position if no suitable alternative settles on the floor.

On levels with navigation data, the viewer first checks a quarter-second
walk and camera visibility at up to eight headings. With a visual camera
index, it then tests two seconds of forward travel on a copy of the player.
If the route stalls or loses ground contact, it checks other directions
in 15-degree steps, favoring smaller turns with room behind the player.
If every direction fails, it tests halfway between those headings for a
narrow opening.

When no heading works, an offline viewer starting on a high surface can
try up to eight nearby points on a lower floor. It checks for a clear
camera, room around the player and a supported route past the green
marker. Patrols keep their original positions. If the checks fail,
the earlier start stays in effect. Explicit scene placements stay fixed.

For example, a new offline visit to Minsk can start on the street.
Continue or F7 with a compatible rooftop save returns you to the roof
with your saved view and zone progress. F6 after a restore keeps that
layout. Starting fresh and pressing F6 replaces the save in that slot.

The mounted viewer adjusts how far you can see based on the visual map
bounds. When you fly outside those bounds, the range can increase in
steps up to 6,400 units. Flying farther can still put the map out of view.
The adjustment leaves the field of view and the near clipping plane alone.

On Direct3D 12 the viewer uses the mounted vertex tint to shade textured
level surfaces. The extra directional light remains on the diagnostic
actors and fallback materials. Fog, transparent cutouts and the foreground
fade still apply. The tint curve is a PC display choice. Its brightness
has not been calibrated against a PS2 capture.

The viewer reduces dark fringes around cutouts such as leaves and
vehicle treads. Before filtering, it fills transparent black pixels
along the edge with nearby surface color. This changes only the
in-memory image. Alpha, camera visibility and the source files stay
unchanged.

The mounted briefing selection is a preview. When persistence is available,
diagnostic scores and checkpoint masks for recognized levels follow the active
level's stable slot. Existing standalone progress stays at slot 0. Unknown level
codes and fallback arenas for failed mounts cannot overwrite mounted progress.

### Visibility in follow mode

Some visible surfaces are missing from the collision mesh. The follow
camera first respects physical walls, then checks the sight lines to
the focus point and the player's body. If scenery blocks both, the camera
can move closer along the same line. The checks use the base texture's
transparency. Fine detail can differ from the filtered image on screen.

When foliage touches the player, moving closer can make the obstruction
worse. In offline mounted follow mode, the PC renderer fades nearby
foreground cutout materials within two player radii. The effect also
applies to other cutout materials such as grates. It leaves solid
materials, free flight and inspection alone. Some partial obstructions
remain visible. Neither adjustment changes the player's collision mesh.

### Resume offline play on PC

With an enabled controller and PC storage, click **R3** while playing.
Wait for **PAUSED | PC CHECKPOINT**. Press a face button to choose.

| Position on the controller | Action |
| --- | --- |
| South (bottom) | Save the current state |
| West (left) | Load this level's checkpoint |
| East (right) | Cancel and return to play |

The prompt takes a new press, even when you held a face button while
opening it. Release the button before using its normal gameplay binding
again. R3, Escape and Backspace also cancel. Losing focus, unplugging
the controller or changing the active character dismisses the prompt.
The shortcut leaves inspection views and the level browser alone.

With a keyboard, use F6 and F7 in play or in the prompt.

1. In a mounted level with the ammo and health display visible, press **F6**.
   Wait for **PC CHECKPOINT SAVED** before closing the viewer.
2. Open the same level again. The ISO and an equivalent extracted folder
   share the same checkpoint when they use the same PC data directory.
3. Press **F7**. **PC CHECKPOINT LOADED** confirms the restore. If the
   level is still open, F7 uses the current session copy first and shows
   **SESSION CHECKPOINT LOADED**.

There is one PC slot per recognized level and confirmed profile/character
pair. A direct diagnostic launch without an active profile has its own
guest slot. The checkpoint includes the mission graph, player, camera,
inventory, triggers and NPCs. NPCs retain their patrol direction, awareness,
weapon timing and use of cover. The player resumes outside cover on a disk
load. Active projectiles, tracers, sounds, held inputs and diagnostic
counters do not resume.

**NO PC CHECKPOINT** means this slot is empty. **CHECKPOINT INCOMPATIBLE**
or **CHECKPOINT UNAVAILABLE** leaves the scene in place. **SAVED IN SESSION
ONLY** means F7 can still use the session copy until you change levels or
exit. A damaged, newer or incompatible disk record is preserved. To try
another scene revision without overwriting the old save, launch it with a
separate [PC data directory](04-Native-Persistence.md#native-directory-and-startup-contract).

Only local offline play on mounted geometry writes these records. The
standalone arena, cooked packages and multiplayer retain session checkpoints.
Fixed-step screenshots ignore live save and load commands.

### Save an inspection view

Press **F11** in an offline mounted level to show its information strip.
Move to the desired angle and press **F6**. Wait for **VIEW SAVED**.
After moving away or restarting the viewer, open that level again, show
the strip and press **F7**. **VIEW LOADED** confirms the camera moved to
the saved position and orientation.

Each recognized level has one bookmark in the local PC database. A new
save replaces that level's previous view. Bookmarks are shared between
the local folder and ISO for the same level in the same data directory.
They require no character profile. **NO VIEW** means that level has no
bookmark. **VIEW UNAVAILABLE** or **VIEW SAVE FAILED** means the viewer
could not read or save the record. An invalid record or an unsupported
version is preserved.

You can also open a saved view from another mounted level. With the
information strip visible, press either bracket key to open the level
browser. A green **VIEW** badge marks a saved camera. Click the badge,
or select its row and press **F7** or the controller's **west face button**.
The viewer checks the bookmark again before switching and keeps the
simulation paused. **NO SAVED VIEW** or **VIEW UNAVAILABLE** keeps the
current scene and camera in place. Regular level loading still uses Enter,
F4 or the south face button. It never applies a bookmark.

F6 only saves a view from the strip. Both bookmark keys are inactive on
the details panel and in clean scenery. A bookmarked view contains no
player, mission or inventory state. Saving a view leaves the gameplay
checkpoint untouched.

### Read level details

Use **F11**, then **F1**, in an offline mounted scene.

| Key | While the panel is open |
| --- | --- |
| F1 | Return to the inspection strip |
| F3 | Switch the model counts between this level and the shared library |
| Left / Right or the directional pad | Select the previous or next listed clip |
| F5 or controller West | Decode and play the selected clip once |
| F8 / F9 | Change levels and keep the selected model scope |
| F11 | Close the panel and show clean scenery |
| F12 | Save a private screenshot |

The visual counts show submitted geometry, the nonempty collision set and the
overlap between their source positions. Requested textures are distinct resolved
materials. Resident textures reached the GPU. A missing material or an upload
that exceeded the GPU budget uses neutral shading without borrowing another
surface's image. Fallback counts refer to source meshes, before batching.

**MIPS** counts smaller texture images loaded from the same material for
sampling at a distance. It excludes the base textures. An amber count means
some valid smaller images could not be uploaded. The viewer prioritizes
base textures when the available memory is tight.

An empty layer can still have a resident texture and a draw call. When
every channel in the mounted material and its loaded lower images is
zero, the layer stays transparent so it cannot obscure detail behind
it. Opaque black remains visible. If an image has color but no usable
alpha, the viewer keeps its fallback that makes the color visible.

The audio section counts the last successful search. The viewer tries eight
clips first, then up to 32 and finally up to 128. The search widens only
when more entries exist and fewer than two clips qualify. Each wider search
continues from the next clip. The viewer decodes each candidate at most once.
If a later read fails, the panel keeps the last successful counts and the
viewer can still use the short clips from that search. Short clips last at
most 0.45 seconds.

**EXAMINED** counts the files in the last successful search window.
**ELIGIBLE** counts short clips in that window. **BOUND** counts up to two
used for diagnostic gameplay. The length check cannot identify a sound's
intended use. A limited search may leave other suitable sounds unexamined.

**CLIP** shows the current selection and how many sounds the level lists.
The list comes from a separate directory-only pass over the level's sound
files, in the same order as the search above, for up to 512 clips. It
includes long clips and clips beyond the search windows, and it works even
when the search above failed. A listing capped at 512 clips shows **SCAN
LIMITED**, and a listing that fails shows **READ FAILED**. Listing reads no sound data. The viewer reads
and decodes a clip only when you press Play, so a damaged clip fails only
when selected. Use the left and right movement controls or click **PREV**
and **NEXT**. To listen, press **F5**, press the controller's west face
button, or click **F5 PLAY** with the mouse button assigned to Fire. These
controls leave the player, camera and mission paused.

The viewer keeps one decoded preview clip at a time and replaces it when you
play a different clip. Playing the same clip again reuses it. A first play of a
new clip briefly pauses the audio device while the clip is swapped in. Previews
never interrupt a gameplay sound.

**SENT** means the audio stream accepted the request. **BUSY** means
another sound or command is still active. Wait for it to finish and
press Play again. **NO OUTPUT** means the stream is unavailable.
**TOO LONG** means the clip lasts more than 0.45 seconds, so it is not
played. **BAD CLIP** means the clip could not be read or decoded.
**NO ROOM** means the live mixer's sample budget or clip bank could not
hold it.
**NO CLIPS** means the level lists no sounds (or the list could not be
built) and leaves Play inactive.
Previews never substitute a generated effect for an absent clip. Leaving
the page resets the selection. Changing level rebuilds the list from the new
level and drops any decoded preview clip.

The model section shows successful structural inspections of SKM, SKL, SKA
and SKAS files. The scope label applies only to those counts. A skipped archive
hit an inspection budget, while an archive error means reading or parsing
failed. An unavailable index has no counts. Character skinning and animation
playback require additional interpretation of those formats.

The first visit to the details page inspects local model files on
demand. When you return to a level on the same mount, the viewer
can reuse complete counts for the first 32 entries in the level list.
Failed or partial local scans are retried on a return visit. Starting
the viewer again clears the counts. Reopen the viewer after changing
files in an extracted directory.

## Navigate the decoded menu preview

To open the experimental preview, set `OPENOMEGA_DATA_ROOT` to your local ISO
or disc directory, then run this from the checkout in PowerShell.

```powershell
$prior = $env:OPENOMEGA_ENABLE_RETAIL_FRONT_END
try {
    $env:OPENOMEGA_ENABLE_RETAIL_FRONT_END = '1'
    & .\build\msvc\products\game\Release\openomega.exe `
        --developer-diagnostics "--data-root=$env:OPENOMEGA_DATA_ROOT"
} finally {
    $env:OPENOMEGA_ENABLE_RETAIL_FRONT_END = $prior
}
```

Move the mouse over an enabled button to highlight it. Click with the mouse
button assigned to Fire (left by default) to select that row and follow its
route. Empty space and the margins around the image ignore clicks. Use the
arrow keys to move, Enter to accept and Backspace to return. A stationary
cursor leaves keyboard selection alone. F10 exits.

The preview opens New Agent and Load Agent from the title. **Options** opens
the native [PC controls editor](#change-pc-controls). Save with F8. Escape
returns to the selected title row. The navigation keys follow the same
bindings as movement. For example, replacing the secondary Move Forward key
also replaces the Up arrow shortcut for moving to the previous row.

For a controller, include `--set=input.gamepad_enabled=true` on the preview
command line. Move with the D-pad, press South to enter Options and East to
return to the title while browsing.

In this preview the agent subpages show the decoded layout. For playable
PC profiles, use [the separate offline launch](#play-with-pc-agents).
The preview draws the leading
shared background behind the animated title artwork, interface panels and
control icons. It estimates the layer order from canvas coverage. Character
display and some dynamic labels remain incomplete. Recorded runs retain logical
navigation without event-specific mouse positioning.

Load Agent can display the first three native profiles from the startup
catalog. A `PC` prefix and a number distinguish these names from disc labels.
Only empty button captions can receive a name. Long names end with three
dots. The remaining rows stay empty. These rows are read-only. Highlighting
or accepting one leaves the active profile and the saved data unchanged.
Private screenshots of this page may show your PC profile names.

## Play a movie from the disc

On Windows, use the [decoded menu preview](#navigate-the-decoded-menu-preview)
or [PC agents](#play-with-pc-agents). Open **Options** on the title, then
click **Movies**, press **F3** or press the left shoulder button on an
enabled gamepad. Finish any key capture first. The in-game F2 editor
keeps its existing shortcuts.

| Action | Keyboard | Gamepad | Mouse |
| --- | --- | --- | --- |
| Select a movie | Up or Down | D-pad Up or Down | Click a row |
| Change page | Left or Right, Page Up or Page Down | D-pad Left or Right, or shoulders | Previous or Next |
| Play the selection | Enter | South | Play |
| Skip after playback starts | Space or Enter | Release South and press it again | Click |
| Return to controls from the list | Escape or Backspace | East | Back |

The browser reads the mounted movie directory and shows eight entries
at a time. It lists up to 512 nonempty `.PSS` candidates within the
512 MiB source limit. **Limited** indicates that more candidates exist.
It shows local display names and approximate sizes, so keep screenshots
private. Only Play reads the selected movie data and checks whether
the decoder can use it. If playback fails, choose another row.

Playback returns to the same page and keeps unsaved control edits.
Closing the list returns to the editor, where **F8** applies those edits.
Playback uses the existing Windows video decoder and SDL audio output.
The order follows the archive listing and has no campaign significance.

## Play with PC agents

Use this launch to choose a PC profile and character from **Load Agent**
on the decoded title. Set `OPENOMEGA_DATA_ROOT` to your ISO or extracted
disc folder. Choose the level with `--level`. Leave out
`--start-diagnostic-play` so the title opens first.

```powershell
$priorMenu = $env:OPENOMEGA_ENABLE_RETAIL_FRONT_END
$priorAgents = $env:OPENOMEGA_ENABLE_PC_AGENTS
try {
    $env:OPENOMEGA_ENABLE_RETAIL_FRONT_END = '1'
    $env:OPENOMEGA_ENABLE_PC_AGENTS = '1'
    & .\build\msvc\products\game\Release\openomega.exe `
        --developer-diagnostics --3d-sandbox --level=TORONTO1 `
        "--data-root=$env:OPENOMEGA_DATA_ROOT"
} finally {
    $env:OPENOMEGA_ENABLE_PC_AGENTS = $priorAgents
    $env:OPENOMEGA_ENABLE_RETAIL_FRONT_END = $priorMenu
}
```

1. Choose **Load Agent**, including on the first launch. **New Agent**
   still shows a layout preview.
2. Choose a **PC** profile and then an **AGENT**. Each list shows up to
   three entries. An empty list offers **PC CREATE AGENT**.
3. The next page starts on **BACK**. Use the arrow keys and Enter, or
   click a row. Backspace steps back.
   - **CREATE AND PLAY** creates the missing first entries.
   - **PLAY** starts the displayed character at the viewer's initial
     position for this level.
   - **CONTINUE** restores the named level immediately. This row appears
     only when the selected character has a compatible disk checkpoint
     for the level you launched. If it is missing, check the profile,
     character and `--level` selection. A guest or session-only save
     cannot supply this row.
4. During play, press **F6** to save and **F7** to load. Select the same
   character and level before loading after a restart. With
   `--set=input.gamepad_enabled=true`, use the D-pad and South to select,
   East to go back and [R3 for checkpoints](#resume-offline-play-on-pc).

This route requires an interactive offline session with a mounted 3D
level and PC storage. The memory card heading comes from the disc menu.
All writes use the local PC catalog and checkpoint store. Browsing and
canceling leave them alone. On confirmation, the viewer checks the
displayed catalogs again. Continue also checks the saved record again.
If you see **ERROR - BACK**, return and check
the list. Restart to refresh an outdated profile list. Creating and
confirming records are separate operations. A completed step can survive
a later failure. The viewer uses a diagnostic figure and supplies names
for the first records. Appearance editing and PS2 saves are unsupported.

## Choose a local agent in the native diagnostic menu

Start the mounted diagnostic viewer without `--start-diagnostic-play`
and with the decoded preview disabled. The title offers **Create Agent**,
**Load Agent** and **Quit**. Move with the arrow keys and confirm with
Enter. Escape returns to the previous menu.

With multiple PC profiles, choose an owner before choosing a character.
The list shows up to three profiles. Highlighting a row or leaving this
list does not change the saved owner. A single owner keeps the direct
route. The creation path supports the first character for an empty owner.

After selecting a character, press Enter again to deploy. F6 and F7
then use the checkpoint for this character and level. Direct
diagnostic play without a character still uses its separate guest slot.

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

## Accessibility options (`openomega.cfg` or `--set`)

Six optional project-owned accessibility keys are accepted in `openomega.cfg`,
the native launcher config, and `--set=KEY=VALUE` CLI overrides. All default
values leave HUD geometry, palettes, and hold-style input behavior unchanged
and are omitted when saving `openomega.cfg`. Invalid or out-of-range values
fail closed without echoing raw input.

| Key | Allowed values | Default | Effect |
| --- | --- | --- | --- |
| `accessibility.ui_scale_percent` | `100`–`200` | `100` | Scales top HUD overlay strip height without clipping past viewport bounds |
| `accessibility.high_contrast_hud` | `true` / `false` | `false` | High-contrast palette (black background, white text, yellow accents) for the HUD strip, PC controls panel, and level details overlay |
| `accessibility.toggle_aim` | `true` / `false` | `false` | Toggles aim on key/button press instead of requiring a continuous hold |
| `accessibility.toggle_crouch` | `true` / `false` | `false` | Toggles crouch on key/button press instead of requiring a continuous hold |
| `accessibility.toggle_sprint` | `true` / `false` | `false` | Toggles sprint on key/button press instead of requiring a continuous hold |
| `accessibility.audio_cue_captions` | `true` / `false` | `false` | Shows short HUD badges (`SFX:FIRE`, `SFX:HIT`, `SFX:ALERT`, `SFX:CLIP`) and a timed bottom-center 448×16 caption strip prioritized by urgency (`Objective` > `Alert` > `Action`) for weapon fire, reload, target hit, hostile alert, checkpoint save/load, and objective updates |

Active toggle latches reset cleanly on window focus loss, opening the F2
controls or level details overlay, switching camera/inspection views, or player
incapacitation. When `accessibility.audio_cue_captions` is `false` (default) or
all active cues expire, the bottom caption strip releases its GPU texture.

## Switch UI style (`graphics.ui_style`: Custom IPCA vs Vanilla Disc)

In `--developer-diagnostics` mode, OpenOmega supports live bidirectional
switching between the modern project-authored **Custom IPCA** vector UI
(`custom-ipca`, default) and the **Vanilla Disc** 2004 PS2 presentation style
(`vanilla-disc`) across the Front-End menus, tactical HUD, Pause Menu & Mission
Dossier, and Mission Debrief. Normal `RetailRequired` launches remain
unconditionally fail-closed regardless of `graphics.ui_style`.

| Surface / Config | Control | Behavior |
| --- | --- | --- |
| `openomega.cfg` or `--set` | `graphics.ui_style=custom-ipca` or `vanilla-disc` | Selects startup UI theme (`custom-ipca` default, omitted when saving default; invalid values fail closed without echoing raw input) |
| Windows Launcher (`openomega_launcher.exe`) | **UI STYLE** button (`IPCA` / `DISC`) | Toggles between `CUSTOM IPCA` and `VANILLA DISC` and persists to `openomega.cfg` |
| PC Controls Page 4 (`GRAPHICS & RENDERING`) | Row 8 **UI STYLE** (`Enter`/click, `Delete` reset, `F8` save) | Toggles `CUSTOM IPCA` / `VANILLA DISC`, applies live on `F8`, and persists to `openomega.cfg` |
| Front-End, Gameplay & Pause Menu | **Home** | Instantly switches between Custom IPCA and Vanilla Disc live and persists best-effort when a config path is active |
| Pause Menu (Main screen) | **Tab** (or **Home**) | Toggles `UI: CUSTOM` / `UI: VANILLA` live in place while keeping the Pause Menu open |

When `vanilla-disc` is active with mounted game data, the Front-End activates
the decoded disc menu preview (`Title` / `CreateAgent` / `LoadAgent`), and the
in-game tactical HUD, Pause Menu, and Mission Debrief adopt the classic PS2
cobalt-phosphor palette and rasterize text from the mounted disc `.FNT` glyph
atlas on CPU (falling back cleanly to built-in glyphs when unmounted, and
honoring `accessibility.high_contrast_hud=true` whenever WCAG high-contrast mode
is enabled). Pressing **Insert** to toggle `PS2 Classic` and `Enhanced PC`
rendering presets preserves the active `graphics.ui_style`.

## Pause Menu, Save Slots, Co-Op LAN, Command Center, Debrief & Tactical Updates (Waves 36–65)

In `--developer-diagnostics` mounted level play (both non-sandbox mounted level
scenes and `--3d-sandbox`), the following overlays, progression views, and
combat controls are active (all `RetailRequired` launches remain strictly
fail-closed):

### Pause Menu & 4-Tab Mission Dossier (`P`)

Press **P** during mounted play (non-sandbox level scenes and `--3d-sandbox`) to
pause simulation and open the Pause Menu with the 4-Tab Mission Dossier.

- **Main options** (**Up**/**Down** or **W**/**S** to select, **Enter** to
  activate, **Esc** or **P** to resume): **Resume** (`RESUME MISSION`),
  **Mission Select** (`MISSION SELECT` sector browser), **Save / Load** (`F8`),
  **Controls & Graphics** (`F2` Page 4), **Movies** (disc movie browser),
  **Co-Op LAN** (`Shift+F2`), **Return to Title**, and **Quit**.
- **4-Tab Dossier**: The 4-tab bar (**`1:OBJ`**, **`2:BRIEF`**,
  **`3:LOADOUT`**, **`4:AGENCY`**) is always visible across all tabs (including
  Tab `0` `1:OBJ`) in both `CustomIpca`/WCAG and unmounted `VanillaDisc`. Press
  **`[` / `]`**, **Left / Right** (**A / D**), or click any tab directly to
  switch:
  - **`3:LOADOUT`**: displays active weapon `.GUN` reload duration alongside
    RPM, damage, and range. Press **Q** / **E** while on **`3:LOADOUT`** to
    cycle a read-only weapon-slot preview (`PRIMARY` / `SIDEARM` / `GADGET`,
    badged `[PREVIEW]` when inspecting a non-equipped slot; never mutates live
    `active_slot` and resets automatically on tab exit or `MissionSelect`).
    Press **R** on the Pause main screen while on **`3:LOADOUT`** to toggle
    `EQSETUP` loadout overview <-> `EQMODIFY` `.GUN` ballistics telemetry
    (barrel length class, spread in degrees, reload duration, range, and curve
    source `RETAIL .GUN` vs `DEFAULT`) in **both** `VanillaDisc` and
    `CustomIpca` / WCAG styles.
  - **`4:AGENCY`**: displays persistent Agency Rank, campaign progress/best
    time, clean-room Agency Medals, and live Co-Op peer vitals.
- **Live UI switch & mouse clicks**: Press **Tab** or **Home** on the Pause
  Menu main screen to toggle `Custom IPCA` <-> `Vanilla Disc` in place. Mouse
  clicks directly activate Pause menu options, Mission Select rows, and all 4
  Dossier tabs.

### Command Center 4-Tab Sub-Views (`BriefingRoom`)

When a profile and operative are confirmed on the `BriefingRoom` / Command
Center screen (in **both** `VanillaDisc` and `CustomIpca` / WCAG styles):

- **`A` / `D`**, **Left / Right**, or **Tab**: cycle **`1:HUB`**,
  **`2:BRIEFING`**, **`3:MEDALS`**, and **`4:DOSSIER`** sub-views (`CMDCENTR`,
  `BRIEFING`, `MEDALS` / `RANKS`, and `DOSSIERS` under `VanillaDisc`, and
  structured matching sub-view cards under `CustomIpca` / WCAG), resetting to
  **`1:HUB`** when deploying or leaving `BriefingRoom`:
  - **`2:BRIEFING`**: displays selected-sector mission briefing and per-sector
    progress telemetry (`STATUS`, `CHECKPOINTS`, `BEST SCORE`, `BEST TIME`).
  - **`3:MEDALS`**: displays earned clean-room **Agency Medals** (`0/6`–`6/6`);
    press **R** while on **`3:MEDALS`** to toggle to the 8-tier **Agency Rank
    Ladder** (`RANKS`, `R1`–`R8` with `[CURRENT]` tier highlight).
  - **`4:DOSSIER`**: displays persistent operative career totals (`CALLSIGN`,
    `UNIFORM VARIANT`, `OBJECTIVES`, `CHECKPOINTS`, `TOTAL SCORE`, `PLAY TIME`,
    `MEDALS EARNED`).
- **`[` / `]`** (or gamepad **LB / RB**): cycle target mission sectors while
  preserving the active sub-view tab; **Enter** or **F4** deploys; **Home**
  toggles `Custom IPCA` <-> `Vanilla Disc` live. In interactive sessions, click
  any of the 4 Command Center tabs, sector prev/next arrows, Deploy/Return
  buttons, `RANKS` toggle on `3:MEDALS`, or `VanillaDisc` Hub rows directly
  with the mouse.

### PC Save Slots (`F8`) & Quick Checkpoints (`F6` / `F7`)

- Press **F8** during non-sandbox mounted play (or **Shift+F8** in
  `--3d-sandbox`, where **F8** cycles levels) to open `PcSaveSlotsPanel`
  (mouse clicks select `Slot 1–8` rows and step the top-right `AGENT` badge):
  - **Up / Down** (or **W / S**): select slot
  - **Enter**: save to selected slot
  - **L** (or **F7**): load selected slot
  - **Delete**: clear selected slot
  - **A / D** or **H**: step player body / head variant (`1–12`)
  - **Home**: toggle `Custom IPCA` <-> `Vanilla Disc` live
  - **F8** or **Esc**: close panel
- **F6** / **F7** remain active during play for direct quicksave / quickload of
  the current level checkpoint. With an enabled controller, clicking an unbound
  **R3** (right stick) opens the paused checkpoint prompt (**South** Save /
  **West** Load / **East** Cancel) in **both** non-sandbox mounted play and
  `--3d-sandbox`, routing to the active level's quick checkpoint with HUD and
  caption confirmation and cancelling cleanly on window focus loss or
  controller disconnect.

Mounted mission saves use tactical format version 3. Version 2 keeps the
objectives and look direction. Version 1 recovers objectives from checkpoint
bits and has no saved view. Both older versions load with default patrol
direction, awareness timers, weapon timing and NPC cover because those
fields were never saved. Older builds cannot read version 3. Use a separate
PC data directory to keep your previous save playable on an older build.

### Co-Op LAN Lobby (`Shift+F2`) & Live Squad Telemetry

- Press **Shift+F2** (or select **Co-Op LAN** in the Pause Menu) to toggle the
  Co-Op LAN Lobby using OpenOmega's clean-room UDP replacement protocols
  (`OOMP0001` lobby/session, `OOCOOP01` replicated gameplay events, `OODISC01`
  LAN discovery):
  - **Up / Down**: navigate rows; **Enter**: confirm / host / connect; **R**:
    toggle ready; **F5**: start match (host); **Delete**: leave session;
    **Shift+F2** or **Esc**: close lobby.
- During live co-op matches, the HUD renders a top-right squad status strip
  (`P<N> <HP>%` / `DOWN`) and the Pause Dossier **4:AGENCY** tab reports live
  peer health and downed state.

### Post-Mission Debrief

When a mounted mission ends, the Debrief overlay (`CustomIpca` / WCAG and
`VanillaDisc` `SUMMARY.HOG`) reports completion stats, persistent **Agency
Rank** (`R1`–`R8`), and earned clean-room **Agency Medals** (`0/6`–`6/6`):

- **`[` / `]`**, **Left / Right**, or **Tab**: toggle between **`01 COMPLETED`**
  and **`02 FAILED`** objective tabs.
- **Enter** (or **F4**): advance to the next mounted mission (or return to the
  briefing hub when a single level is mounted).
- **R**: replay the current mission.
- **Esc** (or **Backspace**): return to the briefing hub / front-end.
- **Mouse clicks**: click the **Next**, **Replay**, or **Briefing** action
  buttons or the summary/objectives tabs directly in `PcDebrief`.

### `CreateAgent` Customization, Sandbox Audio/Subtitles & Live Tactical Features

- **Modular agent appearance (`CreateAgent`) & non-sandbox `LoadAgent` paging**:
  In the decoded Create Agent preview, **W/S** or **Up/Down** select a row.
  Press **Enter** on **Gender** to switch between BODY 1 and BODY 2 while
  keeping the HEAD number. From a shared model, the first press returns
  to BODY 1. Hold **A/D** or **Left/Right** to rotate without moving the selection.
  **Q/E** step the body, **H** advances the head and **F4** starts deployment.
  These keys work before the first level loads. Click either half of the
  top-right BODY / HEAD control to advance its value, or drag the character
  with the left mouse button to rotate. The drag area includes the boots
  and ends above the footer. The preview keeps the same zoom through
  each turn. With tactical bindings installed, **R** and **F** also
  advance the head.
  The default gamepad controls follow the highlighted row in both
  display modes. D-pad Up/Down selects a row. D-pad Left/Right rotates
  the preview. **LB** steps backward and **RB** steps forward on Body
  or Head, keeping the other selection. On Gender either button switches
  presets. On Randomize, RB takes the next pair in the native sequence
  and LB reverses that step. Name ignores both shoulders. Simultaneous
  shoulder presses cancel. Navigation, activation and direct appearance
  shortcuts take priority. Remapped buttons follow the active profile.
  Select **Name** and press **Enter** or the south button to edit a
  callsign. Type with the keyboard, click a key, or move with the D-pad
  and press south to insert. **SP** inserts a space. **Backspace** or
  west deletes the last character. **Enter** or **Start** applies the
  draft. **Esc** or east cancels it. Mouse buttons for Erase, Cancel
  and Apply are also available. The editor accepts up to 24 uppercase
  ASCII letters, digits, spaces, periods, hyphens and underscores using
  physical key positions. Leading and trailing spaces are trimmed.
  Applying the name returns to creation. On a full mount, press **F4**
  or the unbound west face button to choose **Training** (initial focus)
  or **First Mission**. Use Up/Down, then Enter, south or F4 to deploy.
  Clicking an unselected row highlights it. Clicking the highlighted row
  deploys it. Esc, east or Back to Agent returns to the draft without
  writing a slot. If only one starting level is available it launches
  directly. A partial mount without either uses its first complete level.
  The training debrief's Next Mission leads to the campaign opening when
  available. Explicit level launches and saved destinations stay independent.
  With native persistence, deployment creates a slot with the callsign as
  its initial label and agent name. Later checkpoints may have their own labels.
  An empty name keeps the generated slot label and existing profile
  fallback. Editing an agent never renames a profile.
  On non-sandbox `LoadAgent`, press **Left / Right** or gamepad **LB / RB** to page
  across all 8 PC save slots (`1–3`, `4–6`, `7–8`).
  Entering New Agent from the title screen starts with the same body and
  head selection as a fresh launch. Back discards the edits and restores
  the previous selection. Deploy keeps the chosen appearance.
  With native persistence enabled, Create Agent uses the first free slot.
  If all eight are full, free a slot before deploying. A full or unreadable
  catalog blocks creation and logs a warning. Explicit save commands still
  use the slot you select.
  BODY and HEAD are selection numbers. For BODY 1 and BODY 2, HEAD 1
  uses the mounted creation preset. Higher HEAD values cycle face textures
  while retaining that preset’s clothes, hair and mesh. If an alternate
  texture fails to decode or has incompatible dimensions, the original
  face stays in place. Existing saves use the same mapping on reload.
  Other bodies and mounts without a compatible creation preset use the
  level and shared catalog, where changing HEAD can also change clothing.
  These controls do not represent the original game's Body Shape and Skin
  Tone options. In the shared catalog, the selector keeps shared shoulder
  pieces on the body when a separate head is available. The first position
  for each distinct head in the original rotation stays in place. A position
  that repeated a head or wrapped around the list can now show a different
  material. Saved numbers and the save format are unchanged.
- **Arcing throwables (`G`) & bounce cues**: Pressing **G** in live mounted play
  and `--3d-sandbox` launches an arcing throwable with `.COL` wall-bounce
  distraction noise, non-detonating bounce audio cues and `"SFX"` /
  `"GRENADE BOUNCE"` accessibility captions, `1.25s` fuse detonation
  cues/splash damage, and `OOCOOP01` co-op replication; mid-flight throwables
  clear cleanly on **F7** checkpoint restore.
- **Per-NPC pose buckets, visual reload cycles & `--3d-sandbox` `.GUN` parity**:
  Both non-sandbox mounted level play and `--3d-sandbox` drive 4-slot per-NPC
  `.SKA` pose buckets (`PatrolA`, `PatrolB`, `CrouchCover`, `PeekAim`,
  `Downed`, `Reloading`) with smooth pose crossfades and per-NPC visual reload
  pose cycles (kept strictly visual outside `TacticalWorldSnapshot` /
  `SandboxCheckpoint` so checkpoints remain bit-exact). `--3d-sandbox` also
  loads sidecar `.GUN` weapon curves (recoil kick, reload animation duration,
  NPC/co-op muzzle flashes, and Pause `EQMODIFY` telemetry) alongside stance-
  and crouch-aware player `.SKA` blending without mutating checkpoint state.
- **Spatial `.SND` occlusion & movie `.SUB` captions**: Both non-sandbox mounted
  play and `--3d-sandbox` evaluate `.COL` BVH wall occlusion on `.POP SND:`
  ambient emitters using active camera horizontal forward and smooth overhead
  stereo panning, and render trimmed archive-backed `.SUB` subtitle captions
  during opening movies (including post-`AdoptLevelContent` startup movies) and
  `PcMovieBrowser` playback when captions are active.
- **Non-sandbox follow-camera visual occlusion, downhill ground contact & full
  PC mouse UI parity**: Non-sandbox mounted play shares `--3d-sandbox`'s
  visual-BVH follow-camera occlusion (`MountedCameraGeometry`, including
  `MountedCameraGeometry::FarPlane` dynamic far-plane bounds) with foreground
  cutout dither-fading (`cutout_fade`), shallow downhill ground-contact
  retention (`KeepMountedGroundContact`), and unbound controller **R3** paused
  checkpoint prompts. Full PC mouse click support spans `PcPauseMenu` (menu
  options, Mission Select rows, always-visible 4 dossier tabs), `PcSaveSlots`
  (`Slot 1–8` rows and the `AGENT` badge), and `PcDebrief`
  (`Next`/`Replay`/`Briefing` buttons and summary/objectives tabs), alongside
  mouse-clickable `PcControls`, `PcMovieBrowser`, `PcMpLobby`, `LevelBrowser`,
  `LevelDetails`, and `RetailFrontEndFrame`.
- **Non-sandbox `F1` Level Details & `F5` Indexed Audio Preview**: Press **F1**
  during non-sandbox mounted play to toggle `LevelDetailsView` (offline
  asset/model inventory and up to 512 indexed `.VAG` short-clip audio entries,
  supporting both `CustomIpca` and `VanillaDisc` themes with non-sandbox
  mode-accurate `F1`/`ESC`, `F3`, and `F5` key hints). While open, simulation
  pauses and the Enhanced HUD hides; use **`<`** / **`>`** (or **Left / Right**)
  and **PLAY (`F5`)** to preview indexed clips, **F3** to toggle **LOCAL /
  SHARED** model counts, and **Esc** or **F1** to close and resume play. Title
  button routing and `omega_tool` screen surveys share the single allowlist
  `kKnownFrontEndButtonIdentifiers` (`newagent`, `loadagent`, `options`).
- **Aim FOV zoom, dynamic HUD/reticle feedback & 3D actor/prop polish**:
  Non-sandbox mounted play applies smooth **Aim** FOV zoom (`0.92 -> 0.72 rad`,
  tightening to `0.58 rad` on `Marksman` weapons) with dynamic `.GUN`/recoil
  reticle expansion. The Enhanced Tactical HUD surfaces live `CROUCH`/`COVER`
  stance badges and a reload progress indicator, with matching `VanillaDisc`
  reticle and hit-marker parity. Mounted 3D actors and props use directional
  `PNT:` half-Lambert shading with highlight headroom, `.POP NPC:` Z-up
  floor-snap grounding plus bind-pose `.SKM` normalization, and beveled
  directionally-lit IPCA tactical supply cases.
- **Interactive mouse hover highlights & Controls page preview tokens (Waves 63–65)**:
  Interactive pointer hover highlights are active across `PcPauseMenu`,
  `PcSaveSlots`, `PcDebrief` (with gamepad and `.FNT`-accurate footer hitboxes),
  `LevelDetails` audio controls, `PcMovieBrowser` (including `VanillaDisc` row
  hover), `PcMpLobby` (including clickable/hoverable discovered server rows
  `ServerRow0`–`ServerRow3`), `BriefingRoom` Command Center (tabs, action
  buttons, sector arrows, and `VanillaDisc` Hub rows), `CreateAgent` `BODY`/`HEAD`
  pill halves, and `PcControls` (including `VanillaDisc` keycap hover and a
  lifted `VanillaDisc` bottom footer clear of PS2 glyph icons), clearing cleanly
  on keyboard navigation or focus loss and staying inert during
  `--fixed-capture-step` and OS-pointer-isolated smokes.
  `OPENOMEGA_PREVIEW_IPCA_VIEW` also accepts `controls_page2` / `controls-p2`,
  `controls_page3` / `controls-p3`, and `controls_page4` / `controls-p4`
  alongside `controls` (Page 1).
- **Non-sandbox & `--3d-sandbox` combat, camera, audio, HUD & co-op pose parity (Waves 63–65)**:
  Both modes share stance-aware crouch/walk/sprint footstep cadence and gain,
  dedicated weapon-switch audio cues (triggered only on actual slot changes),
  jump/landing audio cues (with impact-speed-scaled landing gain in non-sandbox)
  and crouch-toggle audio cues, spatialized throwable bounce panning, dry-fire
  and reload mixer audio parity, and crouch/aim-scaled recoil recovery rates
  with `view_target`-centered camera kick. Non-sandbox follow cameras add
  crouch/cover height drop, cover-peek lateral shoulder shift, low-ceiling
  head-sightline beam ducking, and unified spawn/frustum polish (full-span
  lens-cone pocket escape, open-sightline framing, and straddled thin-prop
  nudge), while downhill stair-ramp ground contact stays grounded smoothly,
  peeking NPCs duck cleanly under non-lethal suppression with tactical cues,
  the Enhanced HUD adds `VanillaDisc` target-lock parity and a compact
  `[R] RELOAD` empty-magazine cue, and `OOPOSE01` co-op pose frames replicate
  remote peer aiming and reloading animations across both modes.
- **Zero-popup headless mode & structured diagnostic JSON (Wave 65b)**:
  Pass `--headless` (or set `OPENOMEGA_HEADLESS=1`) to run `openomega.exe`
  against an offscreen `1280x720` RGBA8 GPU render target on a hidden window
  with zero popup, taskbar button, or focus steal while keeping `640x448` /
  `1280x896` screenshot readback intact. Pass `--diagnostic-summary` under
  `--developer-diagnostics` (or set `OPENOMEGA_DIAGNOSTIC_SUMMARY=1`) to emit a
  single-line path-free JSON telemetry summary (`OpenOmega diagnostic summary:
  {...}`). `tools/launch_openomega_smoke.py` defaults to `OPENOMEGA_HEADLESS=1`
  (pass `--windowed` to show a visible window, and `--diagnostic-summary` to
  parse and attach the JSON summary). A missing requested summary fails the
  smoke run. The harness clears inherited diagnostic opt-in for other runs.
  The portable package GPU check requires both menu and sandbox runs to report
  `headless=true`.
  For a reproducible appearance check, add `--agent-variant 1:2` to
  `tools/launch_openomega_smoke.py` with either `--mode native-level` or
  `--mode native-play`. Use zero-based body and head numbers from 0 to 11.
  The menu displays them as 1 to 12. The option overrides the child process's
  `OPENOMEGA_AGENT_VARIANT` and requests diagnostics automatically. Without
  this option the child continues to inherit the environment setting.
  The harness saves the PNG only if `selected_agent_variant` and
  `loaded_agent_variant` both match the requested pair. A missing player mesh
  or unavailable upload metadata produces `null` for the loaded pair. These
  fields identify the selection used for upload. Automatic fallback can show
  different clothing or reuse a model for several selections.
- **Radar** — In mounted missions the 16 slots go to co-op teammates first,
  then the nearest living enemies, then pickups. Distance includes elevation.
  On the enhanced radar, a number at the rim counts distant enemies with
  nearby bearings. Its color shows the highest alert level in that group.
  The objective diamond can move inward to leave a contact visible. Follow
  the outer arrow for direction. The classic radar keeps separate markers.
- **Focus changes** — Losing window focus clears held controls. Later key
  or mouse events in that same event batch cannot restore a held action.
  Fresh presses work on the next input pump.
- **Cleaned `VanillaDisc` modals & `17/17` disc UI coverage**: Decoded
  `NTSC.HOG` and HUD disc chrome with `.FNT` glyph rendering covers all 17
  verified retail UI screens (`CommandCenter`, `InGameBaseShell`,
  `InGamePauseMenu`, `MissionSummary`, `IARCADEN` HUD, and 12 modal/sub-view
  routes including `GAMEOPT`, `GAMEOPT2`, `AGENTOPN`, `SHELL`, `JOINMIS`,
  `BRIEFING`, `EQSETUP`, `EQMODIFY`, `STATS`, `MEDALS`, `RANKS`, and
  `DOSSIERS`), suppressing baked PS2 static text on repurposed PC overlays
  while preserving strict `LoadFrontEndScreen` validation and `RetailRequired`
  fail-closed behavior.
