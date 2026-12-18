# Retail parity ledger

Working ledger for the persistent parity goal (started 2026-12-17). Sources: the "Remaining
gaps" lines in [03-Milestones.md](03-Milestones.md) and the Codex goal thread of 2026-12-17.
Scope: the runtime loads and handles the owner's disc data. It never ships, recreates or copies
retail assets (see [01-Clean-Room-Method.md](01-Clean-Room-Method.md)).

Status values: `open`, `in-progress`, `done` (with commit), `blocked` (with reason).
Every failure (build, test, review BLOCKING item, refused step) gets a row under Failures.

## Gaps

| ID | Milestone | Gap | Status | Evidence / commit |
| --- | --- | --- | --- | --- |
| P-01 | M4 audio | Indexed level audio: directory-only index plus single-clip decode (`IndexLevelAudio`, `LoadIndexedLevelAudio`) | done | Committed on `codex/native-compat` (commit message "Index level audio by directory and decode one selected clip"). Two reviews (production PASS; test BLOCKING fixed). Opt-in disc test `level_audio_index_disc_tests` (Debug, 2026-12-17): ISO and folder each `levels=18 total_clips=2398 mismatches=0 errors=0`; 17 levels match the eager catalog clip for clip; BELARUS2 eager hits the level-wide 72 MiB input budget by design, all 194 indexed clips decode and the 144-clip eager prefix matches exactly. `omega_core_tests` passes |
| P-02 | M4 audio | Native range reader and viewer integration of indexed audio | done | `IndexLevelAudio`/`LoadIndexedLevelAudio` already read ranges via `VfsReadContext`/`ReadRange`; offline level inspector (`omega_app.cpp`, `level_audio_preview.h`, `level_details_view.h`) now lists up to 512 clips from `IndexLevelAudio` without eager decode and decodes only the selected clip on demand via `LoadIndexedLevelAudio` using a single scratch slot (`DetachRealtimeMixStream` -> `UnloadClip` -> `LoadClip` -> `AttachRealtimeMixStream`) while keeping short-clip (`<= 0.45 s`) and busy-stream limits and rebuilding on level switch. Independent review PASS. Debug build (`omega_3d_sandbox_app_tests`, `openomega`) 0 warnings; `omega_3d_sandbox_app_tests` PASS (53.78 s, default 1 MiB stack); `omega_3d_sandbox_app_tests_material_limits` PASS (14.57 s); `check_public_tree.py` (813 blobs) and `check_native_dependencies.py` (562 files) OK |
| P-03 | M3 scene | Evidence-backed retail coordinate, winding, lighting and visibility rules | open | |
| P-04 | M3 scene | Shipping textured level wiring outside the diagnostic viewer | open | |
| P-05 | M3 scene | PCSX2 frame parity for level scenes | open | |
| P-06 | M4 actors | SKM mesh and SKA animation decode to replace the placeholder player proxy | open | 2,759 containers recognized structurally; no playback |
| P-07 | M4 actors | Shipping actor, audio and input-profile composition (non-diagnostic) | open | |
| P-08 | M4 actors | Retail actor, camera, AI, combat and audio behavior parity | open | |
| P-09 | M5 mission | Wire `InventoryLoadout` into shipping gameplay outside `--3d-sandbox` | open | |
| P-10 | M5 mission | Retail mission script behavior and checkpoint golden parity | open | |
| P-11 | M6 campaign | Shipping multi-level campaign flow and save/progression equivalence | open | |
| P-12 | M7 online | Multiplayer UI/lobby flow and a lawful replacement protocol | open | |
| P-13 | M8 ship | Accessibility, clean-machine release verification | open | |
| P-14 | M8 ship | PC controls parity: full key and controller remapping ([PC-Controls.md](PC-Controls.md)) | open | |

## Failures

| Date | Item | What failed | Status |
| --- | --- | --- | --- |
| 2026-12-17 | P-01 | Codex turn stopped on the OpenAI usage limit before the disc comparison ran | handed to Claude session; open |
| 2026-12-17 | suite | Debug `omega_app_preview_options_smoke` fails 5 checks (title Options navigation, Enter/Escape/F2), alone and under load; `omega_core_tests` passes with the P-01 diff | diagnosed: not a code regression. The test's visible SDL window takes real OS mouse motion, which hover-selects button 0 (`omega_app.cpp` hover on idle frames, since c956fe0). Passes with a still cursor, fails 5/5 checks with the cursor nudged. Fixed on branch `fix/options-smoke-os-pointer-events` (`2e321b5`), reviewed PASS and merged into `ag/native-compat-parity` (`f05fb7d`), plus `CheckBoundaryAfterMovie` (`--preview`) guarded against armed-skip OS clicks; `#130` 2/2 PASS (10.68 s / 10.58 s) and `#131` 2/2 PASS (8.52 s / 8.51 s) |
| 2026-12-17 | suite | Full Debug run at -j 8 with ~2.3 GB free RAM: 9 tests timed out (all pass alone); #130 timed out once alone at 15 s (12.0 s before the fix, 12.5 s after) | resolved: `#130` measured solo 15.13 s TIMEOUT / 15.08 s TIMEOUT / 13.70 s PASS (16 sequential `OmegaApp` startups), `#134` measured solo 51.66 s–53.78 s vs 60 s, `#138` measured solo 3.20 s vs 5 s; 7 non-serial `-j 8` timeouts diagnosed as NTFS `FlushFileBuffers` lockstep contention (`#29` 0.28 s solo, `#128` 0.12 s solo). Added `RESOURCE_LOCK fs_persistence` on 12 persistence/FS-heavy tests, `RUN_SERIAL TRUE` on 4 SDL/app tests (`omega_sdl_audio_tests`, `omega_sdl_audio_mix_stream_tests`, `omega_sdl_input_tests`, `openomega_process_contract`), and raised measured timeouts (`#130/#131` 15->45 s, `#134/#135` 60->120 s, `#138` 5->15 s). Full Debug CTest `-j 8`: 100% tests passed out of 181 (180 passed, 0 failed, 0 timeouts, 1 opt-in disc test skipped) in 156.52 s |
| 2026-12-17 | P-02 | Initial P-02 Debug `omega_3d_sandbox_app_tests` hit `STATUS_STACK_OVERFLOW` (`0xC00000FD`) inside `TestWave18AtmosphereBriefingAndCombatFeel` -> `BuildSandbox3DScenePresentation` on 1 MiB Windows stack (passed on 8 MiB scratch copy, which also surfaced 2 synthetic-fixture ordering errors in the new two-level ISO test) | fixed: outlined `IndexLevelAudioForInspector` and `AdoptLevelAudioIndex` in `omega_app.cpp` and corrected two-level synthetic ISO clips/order in `CheckAudioPreviewAcrossLevelSwitch`; re-verified PASS at default 1 MiB stack (53.78 s) |
