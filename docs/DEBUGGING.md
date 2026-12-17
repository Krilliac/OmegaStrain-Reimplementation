# Debugging OpenOmega on Windows

This guide covers the native OpenOmega executable and its independently written
libraries. PCSX2 remains a separate research reference and is not part of any
native launch or debugging workflow described here. Keep owner-supplied data,
configuration, captures, and dumps outside version control.

## What this productization slice provides

The current Visual Studio integration provides:

- a `vs2022-x64` configure preset that generates a Visual Studio 2022 x64
  solution in `build/vs2022-x64`;
- one Visual Studio project for every buildable CMake target, organized into
  Products, Engine, Compatibility, Platform, Tests, and Developer Utilities
  solution folders;
- `openomega_launcher` as the default startup project on supported Windows builds,
  with `openomega` and then `omega_tool` as fallbacks;
- stable product locations at
  `build/<preset>/products/game/<Config>/openomega_launcher.exe`,
  `build/<preset>/products/game/<Config>/openomega.exe`, and
  `build/<preset>/products/sdk/<Config>/omega_tool.exe`, with linker PDBs beside
  the executables when the selected configuration emits them;
- checked-in normal-play and Visual Studio launchers; and
- debugger commands on buildable library projects that select a representative
  executable host.

The library projects also set a Debug-only
`OPENOMEGA_DEBUG_BREAK_SUBSYSTEM=<name>` environment variable. Instrumented
project libraries consume the exact, case-sensitive name at their first genuine
entry. When a debugger is attached, that entry raises one process-wide break and
then execution can be resumed or stepped normally. The hook is compiled out of
non-Debug, non-Windows, and non-MSVC builds; an absent, empty, malformed, or
unknown value is a no-op.

The following are useful workflows, but are **not yet project-integrated
features**: wait-for-debugger startup, persistent capture files and automatic
first-divergence breaks, automatic crash-dump capture, checked-in PIX or
RenderDoc launch presets, dedicated performance presets, and debug-only failure
injection. The sections below distinguish the external workflows available now
from those forthcoming project hooks.

## Configure, build, and open Visual Studio

From a normal PowerShell prompt at the repository root:

```powershell
cmake --preset vs2022-x64
cmake --build --preset vs2022-launcher-debug
cmake --open build/vs2022-x64
```

`Open-OpenOmega-VS.cmd` performs the configure and open steps. It intentionally
does not build. For a complete Debug solution build, use:

```powershell
cmake --build --preset vs2022-debug
```

For a symbolized optimized build, use:

```powershell
cmake --build --preset vs2022-relwithdebinfo --target openomega
```

The Visual Studio generator has its own binary directory. Do not point it at
`build/msvc`, which belongs to Ninja Multi-Config.

## Normal play

After building, double-click `Play-OpenOmega.cmd` or run it from PowerShell:

```powershell
.\Play-OpenOmega.cmd
```

The shortcut never builds implicitly. If the requested binary is absent, it
prints the exact build commands and expected locations. The native prelauncher
selects and validates owner data, atomically records its project-owned settings,
and starts the adjacent game. Keyboard and mouse are always enabled; gamepad
discovery is an explicit default-off choice.

The Debug Visual Studio product is directly available at:

```text
build/vs2022-x64/products/game/Debug/openomega.exe
build/vs2022-x64/products/game/Debug/openomega_launcher.exe
```

## Debug the launcher

Use `openomega_launcher` as the startup project to debug prelaunch rendering,
native dialogs, configuration persistence, or child creation. Visual Studio does
not automatically follow the spawned game process. Set `openomega` as startup or
attach to `openomega.exe` when the desired breakpoint is inside the game.

## Debug the game

1. Open `build/vs2022-x64/OmegaStrainReimplementation.sln` or run
   `Open-OpenOmega-VS.cmd`.
2. Select the `Debug` solution configuration.
3. Set `openomega` as the startup project.
4. Set breakpoints and press F5.

The generated project uses the repository root as its working directory. It
does not embed or discover an owner data path. Supply any private data-root or
configuration argument only in your local debugger settings, and never commit
that value.

## Deterministic scenarios

The existing bounded frame path is the best repeatable debugger scenario that
does not require proprietary content:

```powershell
.\build\vs2022-x64\products\game\Debug\openomega.exe `
  --frames=120 --capture-run --replay-capture --developer-diagnostics
```

This records a bounded in-memory run, creates a fresh replay session in the same
process, and checks final scheduler, simulation, front-end, and diagnostic state.
It does not write a reusable capture file.

For owner-supplied content, pass paths locally:

```powershell
.\build\vs2022-x64\products\game\Debug\openomega.exe `
  --data-root=<owner-data-root> --level=MINSK --probe-only
```

Remove `--probe-only` and add `--frames=<count>` to exercise bounded rendering.
Do not put the real path in CMake, a checked-in `.vcxproj.user` file, screenshots,
issue text, or logs intended for publication.

## Capture mounted native levels

For interactive input setup, see [PC controls](PC-Controls.md). F2 opens the
binding editor during offline play in the diagnostic viewer. F11 cycles through
level information, clean scenery and normal diagnostics on a mounted level.

Build the Release executable with the `msvc` preset before capturing. From the
repository root, set `OPENOMEGA_DATA_ROOT` locally to your owned ISO file for an
ISO run, or to the extracted disc directory containing `GAMEDATA` for a directory
run. The same command accepts either source. Choose an output folder outside the
checkout and keep its contents private.

```powershell
$captureRoot = Join-Path $env:LOCALAPPDATA 'OpenOmega/private-captures'
$captureDir = Join-Path $captureRoot ([guid]::NewGuid().ToString())
python -B tools/launch_openomega_smoke.py `
  --exe build/msvc/products/game/Release/openomega.exe `
  --out-dir $captureDir --mode native-level `
  --data-root $env:OPENOMEGA_DATA_ROOT --level MINSK --level TORONTO1 `
  --frames 48 --screenshot-frame 40 --min-distinct-colors 128
if ($LASTEXITCODE -ne 0) { throw 'Native level capture failed' }
```

Each level runs in isolated temporary application data with dummy audio. The
harness checks the requested level identity, positive matching terrain/spatial
counts, loaded geometry and textures, 48 rendered frames, and pixel variation
below the HUD. Successful captures produce `native-level-MINSK.png` and
`native-level-TORONTO1.png` alongside a JSON summary on stdout. Existing capture
files are preserved, so use a new output folder for every run.

The 128-color threshold in this example catches a specific obstructed
`TORONTO1` view at frame 40. A less colorful scene can legitimately fail it.
The default threshold is two colors. The metric saturates at 256.

For repeatable comparisons of a moving scene, add `--fixed-capture-step`
to the capture command. Use the same frame count, screenshot index and
simulation settings for both sources. The flag is opt-in. Normal interactive
play and captures without it continue to use elapsed wall time.

The native executable accepts the flag for finite, offline
`--developer-diagnostics --3d-sandbox --start-diagnostic-play` launches
with `--frames=N` and `--screenshot-frame=M` where 1 ≤ M ≤ N.
The Python harness accepts it only with `--mode native-level`. Each rendered
frame advances the configured simulation clock once. The harness validates
rendered, planned, executed and input counts against N before publishing a PNG.
Successful runs include `scene.timing`. Audio callback counts and the number
of samples supplied still depend on the audio device. Do not compare those
fields as simulation state. Fixed captures drain live input and use neutral
controls. Closing the window or pressing Quit still stops the run. Other
actions, including F12, cannot change the scene or add screenshots. The
requested screenshot frame remains the sole source of the image.

Each successful native capture records `world_distinct_colors` and
`world_luma_stddev` below the strip. Its `scene` object includes the terrain,
collision, texture and NPC counters. With the current executable, `renderer`
identifies the active geometry path. `displayed_cells` counts distinct source
positions contributing meshes to the published scene. `spatial_cells` counts
nonempty collision cells. `shared_cells` counts the intersection by source
position. The ready line prints shared/spatial, while the coverage line gives
the renderer and raw published count. A partial intersection is common when
the visual and collision layers occupy different source positions. These
counts say nothing about visibility from one camera or missing textures.

The optional `scene.visual` counters describe decoding and preparation before
GPU publication. Older logs without a coverage line yield only a capped
`legacy_cell_numerator`. The published count and overlap remain unknown.

The optional `scene.materials` section records distinct requested texture
indices, GPU-resident textures, total visual mesh count and the number using
neutral fallback shading.

For a mounted visual scene, `scene.mips` reports residency of optional lower
texture images. `textures` counts slots with at least one lower image.
`levels` excludes the bases. `bytes` counts only the extra RGBA8 texels in
those resident images. Staging alignment and GPU allocator overhead are
outside that measurement. `omitted` counts valid candidates left unused by
the upload budget or a failed upload. Older logs may omit the whole section.

For each matched material, the diagnostic viewer first expands plane zero.
It then considers consecutive planes in the same block, stopping at the first
invalid size, unsupported plane or expansion limit. The decoded width and
height must both halve exactly. Indexed images can switch transfer encoding
at a smaller size, so comparing raw transfer rectangles alone is insufficient.
This is an interpretation of the supplied images for PC display. No levels
are synthesized. A visible base keeps the original alpha cutouts and stops
before a wholly invisible lower plane. For an entirely sub-threshold base,
the existing opaque fallback extends to its lower levels.

The base images take priority within each mounted level's upload budget.
Each full or partial chain uses one texture handle. Dynamic in-place updates
are restricted to single-level textures. Direct3D 12 requests 4× anisotropic
filtering for textures with lower levels and falls back to linear mip
filtering if the optional sampler is unavailable. Run
`omega_sdl_gpu_mesh_smoke` on Direct3D 12 to exercise color readback at
several scales. Check its printed driver and skip messages.

The optional `scene.audio` section records examined,
eligible and bound clips, truncation and read failure status. A truncated
audio search can still supply usable cues. See [level details](PC-Controls.md#read-level-details).

### Inspect decoded menu geometry

Use the [menu preview](PC-Controls.md#navigate-the-decoded-menu-preview) with
`OPENOMEGA_FRONTEND_TRACE=1` in the launch environment. Remove the variable
afterward to stop per-frame logging. The `frontend-trace` line separates
text, geometry and rejected triangles. The `alt_plane` count is included in
`ie_tris`. It measures triangles from nodes that would otherwise collapse
to a single horizontal line under the default projection.

The renderer decides once per visual node after applying the current
animation and parent transforms. Only when every transformed Z is identical
and Y varies does it project with Y as the vertical axis. Mixed geometry
keeps its original projection. The ordinary index, finite value, triangle
area and sample budget checks still apply. Compare actual frames as well as
the counts because submitted triangles may be transparent or covered.

The `backdrop` value counts triangles moved behind the primary screen.
The preview considers just the first group of separate geometry after the
root. It must come from a direct child container in another scope and have
no child widgets. To distinguish a canvas from an empty frame, triangles
with vertex alpha of at least 0.99 at every corner must cover the centers of
all 25 cells in a five-by-five grid. The test measures projected geometry.
Texture transparency and gaps between samples can still affect the result.
Later controls keep their order. This heuristic is specific to the preview.

On Load Agent, `pc_labels` counts substitutions from the projected startup
profile list. These are distinct from `str_ok` and `str_miss`. The trace
reports counts only. Empty names, invalid bytes, disabled controls and
unresolved nonempty references cannot supply a PC label. Compare the glyph
count and the image as well, since a missing font can prevent display.

Use `ctest -R "^omega_app_(retail_presentation|preview_options)_smoke$"`
with the active build directory and configuration to check both the
presentation boundary and the PC controls route. The Options check uses
synthetic menus and native SDL events. It does not write a bindings file.

### Compare serial and parallel menu rendering

The interactive preview advances its animation according to elapsed time.
One animation tick uses the configured simulation step duration. The preview
keeps its own fractional remainder, independent of simulation progress.
It limits a single elapsed interval to the configured maximum frame delta.
It can skip drawing a duplicate texture between ticks or draw the latest
tick after a slow frame. Navigation can still change the image immediately.

An explicit `--screenshot-frame` run samples one tick per rendered preview
frame for repeatable comparisons. Recorded runs also keep frame-indexed
sampling. Taking an F12 screenshot during ordinary play leaves the live
clock alone. Neither timing policy establishes the original console rate.

Capture the same menu frame twice, once with `--set=jobs.worker_count=1`
and once at the default worker count. For the constrained queue check, pass
`--set=jobs.worker_count=2 --set=jobs.max_pending_jobs=1`. Use a new private
output directory for each launch. Compare the BMPs and the elapsed time
between the native loop's entering and ending messages. Keep frame counts,
screen, animation ticks and trace options identical across launches.

The decoded preview can split an eligible frame into 28 bands of 16 rows.
Each band draws in the original order. The renderer joins submitted work
before handing the texture to the GPU. Small frames, tight sample budgets
and large triangle lists keep single-threaded rasterization. The planner
reserves enough capacity to clear and retry the frame serially if a band
fails. Run `omega_frontend_cpu_raster_tests` to check pixel equality, dispatch
order, row ownership, error handling and the serial limits.

### Count model containers without exporting data

Use the same data root as the capture command. The two commands below read
the selected level and the shared library independently.

```powershell
$tool = '.\build\msvc\products\sdk\Release\omega_tool.exe'
& $tool level-model-inventory $env:OPENOMEGA_DATA_ROOT MINSK
& $tool common-model-inventory $env:OPENOMEGA_DATA_ROOT
```

Both commands accept a local ISO or extracted directory and return aggregate
JSON. Each candidate contributes to one format count or to `failed`. The
archive count includes successful indexes, `archive_failures` and
`archive_skipped`. Check `truncated` before treating a count as complete.
An unavailable level or shared subtree returns an error. A subtree containing
indexed files and no candidate models returns zero counts. Empty directories
have no entries in the virtual filesystem.

These commands inspect the existing structural descriptors. They neither
identify character roles nor validate animation playback. Keep owner-derived
reports with the local captures.

To check names across the shared library and every supported level together,
run the following in the same shell.

```powershell
& $tool model-name-coverage $env:OPENOMEGA_DATA_ROOT
```

The [name lookup contract](Model-Name-Coverage.md) specifies the two JSON
results. A complete result counts eligible occurrences, including repeated
names. A unique match means exactly one candidate filename stem was found in
the allowed scopes. A match in both scopes is ambiguous. No other level can
supply a candidate. Only the entire source is inspected. Small cohorts return
`suppressed` with no counts. Failure returns a fixed category on stderr.
These comparisons cannot establish model roles or skeletal relationships.

To check the fixed stream command subset across those same mounted scopes,
run the following in the same shell.

```powershell
& $tool model-stream-coverage $env:OPENOMEGA_DATA_ROOT
```

The [stream check contract](Model-Stream-Coverage.md) specifies the exact JSON
forms. Complete results count members, chunks and successful walks starting
at the first byte, after one word and after one block, plus first-byte walks
with count agreement. Small matching, nonmatching or direct-only cohorts
suppress the entire result. Failure returns a fixed category on stderr.
These bounded length checks establish no geometry or runtime behavior.

To check equal-length inline arrays within complete first-byte stream walks,
run the following in the same shell.

```powershell
& $tool model-array-coverage $env:OPENOMEGA_DATA_ROOT
```

The [array check contract](Model-Array-Coverage.md) specifies the exact JSON
forms and predicates. Complete results count members, chunks and chunks with
equal-length pairs, their plus-two relation, unique level-reader shape pairs,
those pairs' plus-two relation and simultaneous nonzero area. Small observed
combinations of predicate outcomes suppress the entire report, including denominators.
The command accepts only one source argument, writes no files and returns
fixed failure categories on stderr. These raw-array checks establish no
coordinate roles, topology, skinning, pose, transform or character identity.

The viewer captures above verify mounted diagnostic rendering. The earlier
`--probe-only` command verifies headless loading. Original mission behavior, camera
framing, character presentation and HUD fidelity require separate reference
comparison. Inspect every capture for obstruction and placement errors. Keep
owner-derived captures local and exclude them from commits, issues and CI uploads.

## Debug a library project

Build the complete Debug solution once before pressing F5 on a library project.
The generated library project launches either `openomega` or a small
representative test executable through `VS_DEBUGGER_COMMAND`. A debugger command
does not create a reverse build dependency, and adding one would form a cycle
because the host already links the library.

Game-hosted library projects run a one-frame capture/replay scenario. Test-hosted
libraries run their representative test with no arguments. In the Debug solution,
pressing F5 on an instrumented project stops once at that library's mapped entry
while the representative host is executing it. Resume or step from there as
usual. RelWithDebInfo and Release still launch the representative host, but do
not install the automatic entry break.

| Startup library project | First mapped project entry |
| --- | --- |
| `omega_core` | `HogIndex::Open` |
| `omega_persistence` | `SaveDatabaseErrorCodeName` |
| `omega_profiles` | `ProfileId::Parse` |
| `omega_ps2_compat` | `InspectPs2MemoryCardImage` |
| `omega_frontend` | `GuiToCanonicalRaster` |
| `omega_media` | `InspectMpegProgramStream` |
| `omega_simulation` | `SimulationWorld::Create` |
| `omega_gameplay` | `PlanDebugLocomotionStep` |
| `omega_retail_formats` | `DecodeVagAdpcm` |
| `omega_content` | `GameDataService::Open` |
| `omega_runtime` | `InputTraceRecorder::Create` |
| `omega_app_core` | `MakeFrontEndStartupModel` |
| `omega_native_persistence` | `NativePersistence::Bootstrap` |
| `omega_app_host` | `OmegaApp::Create` |
| `omega_sdl_backend` | `SdlPlatformService::Create` |

Header-only interface targets, including `omega_assets`, have neither object code
nor a runnable Visual Studio project and therefore cannot provide an entry
breakpoint. Third-party SDL targets are not instrumented.

## Tests and Test Explorer

The canonical complete Debug test command is:

```powershell
ctest --preset vs2022-debug
```

CTest remains authoritative even if the installed Visual Studio CMake tooling
also presents tests in Test Explorer. Every native test executable is a separate
Visual Studio project, so a focused test can also be built and run directly:

```powershell
cmake --build build/vs2022-x64 --config Debug `
  --target omega_diagnostic_mission_lifecycle_tests --parallel 1
.\build\vs2022-x64\Debug\omega_diagnostic_mission_lifecycle_tests.exe
```

Use the executable path reported by the build if a future target-specific output
rule relocates a test. Direct F5 execution does not inherit environment values
registered only on a CTest test; SDL audio tests, for example, may require
`SDL_AUDIO_DRIVER=dummy` in the local debugger environment.

## Attach to an existing game

Attaching is available now through Visual Studio's **Debug > Attach to Process**:

1. Start the interactive Debug game.
2. Attach the Native debugger to `openomega.exe`.
3. Confirm that symbols load from the PDB beside the executable.

Do not use a very small `--frames` limit when attaching manually because the
process may exit before attachment completes. There is no checked-in
`--wait-for-debugger` option yet. When implemented, it should be Debug-only,
bounded or explicitly cancellable, and visibly report that the process is
waiting rather than silently hanging.

## Capture/replay divergence

The available `--capture-run --replay-capture --developer-diagnostics` path compares a fresh
in-process replay against the captured aggregate state and returns failure on mismatch.
Set breakpoints on the replay comparison diagnostics in
`native/apps/openomega/main.cpp` to inspect a current mismatch.

A persistent capture artifact, frame-by-frame binary search, and an automatic
break on the first divergent owner state are forthcoming. Until those exist,
do not describe the current in-memory replay as a general replay debugger or a
stable file format.

## Crashes and dumps

OpenOmega does not yet install an automatic dump handler. Available external
workflows are:

- break on thrown/unhandled C++ exceptions in Visual Studio and use
  **Debug > Save Dump As** while stopped; or
- if Sysinternals ProcDump is installed, launch under it with a private dump
  directory, for example:

  ```powershell
  procdump -ma -e -x D:\OpenOmegaDumps `
    .\build\vs2022-x64\products\game\Debug\openomega.exe
  ```

For a WinDbg first pass, use `!analyze -v`, `.ecxr`, `kb`, and `~*kb`. Full dumps
may contain owner data, paths, decoded assets, profile data, and other sensitive
process memory. Never commit or upload them to public issue trackers.

## Tracepoints and data breakpoints

Visual Studio tracepoints work without project code changes: create a normal
breakpoint, add an action/log message, and enable **Continue execution**. Prefer
tracepoints for high-frequency scheduler, input, and render transitions where a
stop would perturb timing. Conditional breakpoints and data breakpoints are also
available after the relevant object has a stable address.

These are debugger facilities, not deterministic telemetry. Important behavioral
claims still require a bounded test, capture/replay check, or sanitized aggregate
evidence.

## Natvis

`debugger/OpenOmega.natvis` contains conservative views for current front-end,
scheduler, entity, input, mission-lifecycle, capture-session, profile, and
character types. It references only fields that exist in the current source.

The Visual Studio CMake integration attaches this file to the generated
`openomega` project and places it in the **Debugger Visualizers** source group,
so Visual Studio loads it automatically when debugging the game. If a direct
test or an unusual attach session does not pick it up, load the file manually
through Visual Studio's debugger Natvis support. Keep Raw View available when
diagnosing a suspected visualizer error; Natvis changes display only and must
never be treated as runtime validation.

## PIX and RenderDoc

No checked-in GPU-capture preset exists yet. PIX and RenderDoc may be pointed at
the stable Debug or RelWithDebInfo `openomega.exe` as external launch targets.
Use a bounded `--frames` scenario and a repository-root working directory.

The Windows host currently exercises SDL GPU with Direct3D 12 in its validated
hardware path. A capture tool can alter timing, validation behavior, and device
selection, so reproduce any finding without the capture layer before treating it
as a runtime defect. Never capture or publish owner-supplied assets.

## Performance profiling

Use `RelWithDebInfo` for CPU or GPU profiling unless the issue depends on Debug
instrumentation. Fix the frame count, input path, level, window state, and data
root between comparisons. Visual Studio Performance Profiler and external GPU
profilers can launch the stable product executable now, but the repository does
not yet define benchmark scenes, budgets, baselines, or a dedicated performance
preset.

## Debug-only failure injection

There is no general failure-injection switch in the runtime. Current failure
coverage comes from focused tests and synthetic fixtures. A future injection
facility must:

- compile only into Debug builds;
- require an explicit named fault point;
- default off and fail closed on unknown names;
- remain deterministic and bounded; and
- never change Release or normal-player behavior.

Do not overload configuration keys, owner data, or the reserved subsystem-break
environment variable as an undocumented fault-injection mechanism.
