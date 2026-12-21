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
| P-03 | M3 scene | Evidence-backed retail coordinate, winding, lighting and visibility rules | in-progress | Hardware PS2 GS rules measured across all 7 local PCSX2 `.gs.zst` capture cohorts (`640x448`, `TEX0.TFX=0 MODULATE` 1.0, `REPEAT`/`LINEAR` 0.995–1.0, reverse-Z 0.993–1.0, `AREF=64` on 7/7 cohorts, `~11%` >128 vertices on 3D actor/weapon screens, plus VU1 reverse-Z hyperbolic fog `F(Q)=186993.42*Q-680.42`, `R^2=0.99984`, `max_err=0.510` F-units across 21 `.gs.zst` captures) and wired dynamically from ISO (zero embedded assets): `vum_visual_geometry_decoder.{h,cpp}` preserves `[0..255/128]` (~1.992x) vertex modulation, resolves Pass-0 (first recognized) `ALPHA_1 (0x42)` `VumBlendHint` (`OpaqueCutout`/`AlphaBlend`/`Additive` incl. `0x48` `Cs*As+Cd`/`Subtractive`) matching single-pass `mat.name_indices[0]` base albedo (fixing `TORONTO1` ghosted `[2,11]` EMS ambulance/facades and pitch-black `[2,12,14]` asphalt/cobblestone streets), and extracts `gs_fog_enabled` (`6-qw GIFtag PRIM.FGE`); `level_render_bridge.{h,cpp}` adds `ResolveEffectiveVumBlendHint` promoting opaque/binary-cutout `AlphaBlend` textures (`alpha <= 5 || >= 250`) to depth-writing `OpaqueCutout` (fixing `BELARUS1` 108/108 `ABE=1` depth bleed and `TOKYO` floor bleed); `render_frame_packet.h`, `render_mesh_draw_list.{h,cpp}`, `mesh_textured.frag.{hlsl,dxil.h}`, and `sdl_gpu_host.cpp` add `208 B` `FragUniforms` (`b0, space3`) with `COLCLAMP=1` `saturate()`, VU1 reverse-Z hyperbolic fog curve, nearest-4 dynamic `RenderScenePointLight`, per-draw `fog_enabled`, `AlphaBlend`/`Additive`/`Subtractive` pipelines, `Clamp` samplers, and `SDL_GPU_CULLMODE_NONE`. `OmegaApp` splits VUM draws by `(blend_pass, fog_flag, texture_slot)`, preserves low-opacity PS2 CLUT alpha ramps (`visible > 0`, fixing `MINSK` volumetric streetlamp cones), keeps `0x64` fixed-alpha glass translucent (`gs_fixed_alpha < 128` -> `draw.color.alpha` via `FragUniforms.point_light_meta.w`), emits fog-attenuated 2-layer `[2,11]` view-space spherical reflection overlays (`spherical_reflection_uv = true`, rejecting 3-layer `[2,12,14]` `+0x68/-0x62` roads), uploads smooth per-vertex `.SKM` normals (slot 4 `TEXCOORD4` + world-space `WorldOriginAndYaw` on textured pipelines, position-welded fallback across VU1 sub-chunk seams), applies `OrientMountedZUpCamera` right-handed X orientation, calibrates `BuildPopRenderAtmosphere` (`fog_max_strength = 0.82F`, foreground floor), unifies project front-end/debrief/details/movie views under `ipca_ui_theme.h`, suppresses the green debug trigger slab on mounted levels, and passes `TORONTO1` P-05 (`6/6` checks PASS, `non_black_ratio=0.93993`, `bhattacharyya=0.94642`); Wave 32 decoded 3-layer `[2,12,14]` (`+0x68/-0x62`) mesh-UV additive/subtractive road micro-detail (`vum_visual_geometry_decoder.{h,cpp}`, `level_render_bridge.{h,cpp}`, `omega_app.cpp`), calibrated daylight/twilight `900m` sky domes (`far >= 1500m`), added right-shoulder `.COL` BVH camera spring-arm clamp + ceiling-duck + `< 3.4F` close-wall self-occlusion suppression, and verified all `18/18` canonical retail levels grounded & unobstructed in `1280x896` HD visual QA. Open: multi-level GS dumps beyond Carthage/front-end |
| P-04 | M3 scene | Shipping textured level wiring outside the diagnostic viewer | in-progress | Shared textured VUM+TDX level pipeline (`UploadLevelTextures`, `LevelTextureRollbackGuard`, `BuildLoadedLevelSandboxAssetsFromParts(..., visual_only)`, `level_scene_framing.h`) now wired into non-sandbox / non-canonical `OmegaApp::AdoptLevelContent` (`textured_level_scene_active()`, 1536-slot/256 MiB widened pools for mounted `terrain_cells`, 715+ texture / 768 draw budget, scene-bounds camera orbit/zoom, clean `.COL` fallback + 0-leak rollback, LIFO teardown), while keeping `RetailRequired` fail-closed, `26/9` legacy bindings, and empty-manifest `LevelContent` contracts intact. Independent review PASS. Verified Debug (0 warnings): `omega_textured_level_scene_tests` PASS (3.33 s, incl. 80-material batching, mipmaps, switch, rollback, `RetailRequired` check), `#130` (10.48 s), `#131` (8.36 s), `#132` (14.88 s), `#134` (72.66 s), `#135` (21.14 s). Shipping `RetailRequired` boot authorization remains gated on M2 Gap B (`08-Retail-Front-End-Presentation-Scope.md`) |
| P-05 | M3 scene | PCSX2 frame parity for level scenes | in-progress | Extended `tools/gs_dump_inspect.py` with additive `clamp`/`tex1`/`zbuf`/`fogcol`/`colclamp`/vertex-`f` decoding and bounded `ctypes-libzstd` streaming with full tail-drain + truncated-stream rejection; added stdlib-only privacy-safe `tools/compare_pcsx2_frame_parity.py` (GS register/winding/overbright summary + `launch_openomega_smoke.py` JSON + pure-Python PNG filter 0..4 luminance/histogram comparator + ancestor symlink/reparse guards; 13/13 unit tests PASS). Audited all 7 local PCSX2 `.gs.zst` cohorts (`640x448`, `MODULATE 1.0`, `REPEAT`/`LINEAR`, `AREF=64` 7/7); live scratch comparisons of `TORONTO1` (`openomega.exe --mode native-level --fixed-capture-step` against owner ISO) vs Carthage PCSX2 GS dump & reference capture PASS across Waves 16/20/21 (`all_checks_passed: true`, 6/6 checks: `640x448`, `624` textures, `624 -> 635 -> 642` split blend/fog environment meshes, `vertex_lit=true`, `bhattacharyya` `0.50788 -> 0.83282 -> 0.854 -> 0.94642` (`non_black_ratio=0.93993`) across Waves 16/20/21/32, plus full `18/18` retail-level `1280x896` HD visual QA audit (12 remaining levels + `TORONTO1`/`TORONTO2`/`ITALY`). Independent review PASS. Open: matched camera-pose pixel-aligned frame comparisons across additional retail levels (existing local `.p2s` savestates target PCSX2 v2.0.2 and need recapture on matching PCSX2) |
| P-06 | M4 actors | SKM mesh and SKA animation decode to replace the placeholder player proxy | in-progress | Structural descriptors (`SkaContainerDescriptor`, `SkmContainerDescriptor`, `omega_tool asset-metadata-verify-tree` 7 families, `model_structure_disc_tests` 19 scopes) PLUS full clean-room native decode & live animated multi-texture modular ISO actor rendering landed (zero retail assets embedded): `skm_visual_mesh_decoder.{h,cpp}` walks PS2 VIF1 streams across the 38-slot VU1 vertex cache with reverse-order 4-float-padded multi-bone blend weights (verified 13,174/13,174 retail chunks), real UVs, unit normals, and ADC-bit triangle strips -> `asset::ModelIR`; `skel_animation_decoder.{h,cpp}` decodes `.SKEL` 21-bone acyclic skeletons, `.BON` proportion scales, `.SKL` manifests, and `.SKA` (`w08=88/56/92`) unit-quaternion clips -> `CookedAnimationClipIR` (round-tripping to glTF 2.0 `.glb` in `omega_skm_ska_skel_decoder_tests`). `GameDataService::LoadSkinnedActorBundle` dynamically assembles up to `32` `.SKM` parts with real `part_uvs`, `part_ranges`, up to `24` deduplicated per-part `.TDX` `part_textures`, `.BON` bind translation scaling, up to `8` `.SKA` clips preserving semantic `sref.stem` names with kinematic frame-0 upright FK posture gating (`height >= 4.4`, `pelvis_z >= 2.5`), shared full-body headed agent selection (`joint 14` head + torso/arms/feet check), AND modular `(body, head)` composition (`PackAgentVariant`/`UnpackAgentBodyVariant`/`UnpackAgentHeadVariant`, matching `skel_filename` so neck `9->14` seams align cleanly, live `CreateAgent` `Q`/`E` body + `R`/`F`/`H` head controls, persisted in `"OOSLOT02"`, rendered live in CreateAgent & gameplay); `OmegaApp` evaluates CPU linear-blend skinning (positions AND smooth artist-authored `.SKM` `part_normals` with `1e-4` position-welded fallback across VU1 seams, uploaded to slot 4 `TEXCOORD4` with `WorldOriginAndYaw` world-space lighting and `TexturedMeshLighting::Directional` without double-lighting) with post-skinning AABB grounding at native `5.26` unit scale, right-handed `+Y`-forward `MakeIsoActorYawScaleTransform` facing, per-part multi-texture draw submission with RAII GPU rollback, CreateAgent `BODY X/12 // HEAD Y/12` modular pill (`dest={348,56,264,20}`, 0-leak teardown), and procedural fallback on synthetic scenes. Opt-in disc tests (ISO == folder, exit 0): `SUMMARY model_decode_disc_tests: scopes=19 skm_decoded=3649 skm_tris=575503 skl_decoded=1259 skel_decoded=suppressed bon_decoded=154 ska_decoded=212 ska_frames=5778 errors=0`; `SUMMARY actor_bundle_disc_tests: levels=18 loaded=18 parts=252 verts=40248 tris=49068 clips=144 textured=suppressed errors=0` (plus modular variant assertions). Independent review PASS & `1280x896` HD visual before/after verified across all `18/18` retail levels (silky-smooth `.SKM` shading on `0:0` arctic hood & `1:2` olive coat + knit beanie, Wave 32 slot-sorted `WeaponMeshArchetype` `.GUN` firearm selection with `GunBacked` contiguity/aspect filtering rejecting non-firearm props, dynamic 3D Primary/Sidearm/Gadget hand-weapon swap + 5-archetype HUD weapon silhouettes, and bounded per-variant staggered NPC `.SKA` pose buckets with isolated `Downed` clips). Open: PCSX2 frame-accurate skeletal pose parity |
| P-07 | M4 actors | Shipping actor, audio and input-profile composition (non-diagnostic) | in-progress | Composed heap-owned `NonSandboxTacticalRuntime` (`TacticalGameplaySession` + `TacticalMissionWorld` with `.COL` `SpatialBvh` collision, `.POP` `NpcAi` patrols & `INL:` cover boxes, BVH-occluded hitscan combat + NPC return fire with flak-jacket `player_armor` absorption & dynamic `danger_level`, `stealth_cover`, 3-phase `MissionGraphRuntime` DAG, `F6`/`F7` checkpoints, mounted `IndexLevelAudio`/`LoadIndexedLevelAudio` short-clip `.VAG` + footsteps + UI clicks + procedural fallback cues on `AudioMixStream` with mandatory detach before teardown/switch, and upgraded `InputBindingProfile` bindings including `P` Pause Menu) into non-sandbox `textured_level_scene_active()` outside `--3d-sandbox` with third-person over-the-shoulder follow camera, single-blit `alpha_blend = true` authentic *Omega Strain* HUD (circular Tactical Radar, glowing Crescent cluster with weapon silhouette, Blue Armor + Crimson Health bars, Danger glow & Flashlight icon, transient top-left objective callout, context-sensitive reticle & `T` target-lock projection), additive muzzle flash + 8-slot tracer beams, and hand-attached contiguous `.GUN`-matched 3D ISO weapons, preserving empty-manifest `26/9` and `RetailRequired` contracts. Independent review PASS. Verified Debug (0 warnings): `omega_sdl_gpu_mesh_smoke` Case 12, `omega_mission_checkpoint_golden_tests` (0.05 s), `omega_tactical_gameplay_session_tests` (0.05 s), `omega_textured_level_scene_tests` (15.57 s), `omega_3d_sandbox_app_tests` (48.86 s). Shipping `RetailRequired` boot remains gated on M2 Gap B |
| P-08 | M4 actors | Retail actor, camera, AI, combat and audio behavior parity | in-progress | Extended `DecodePopGameObjects` (`pop_game_objects_decoder.{h,cpp}`) to decode 12 additional ISO `.POP` sections under strict `DecodeLimits` (`GOB:`, `ACL:`, `PLR:`, `ENV:`, `DIR:`, `PNT:`, `INV:`, `WPN:`, `CAM:` orthonormal 3x3 basis, `INL:` with `param1`/`param2`/`aabb_min`/`aabb_max`, `SND:`, `SKY:` alongside `NPC:`/`NOD:`/`BOX:`, `DECODER-COVERAGE.md` contract `20/20` OK); opt-in `pop_objects_disc_tests` (exits 77 unset, `<32` cohort suppression) passes identically on ISO and extracted folder: `SUMMARY pop_objects_disc_tests: levels=18 gobs=3631 acls=3514 npcs=376 nav_nodes=14371 players=788 envs=65 dirs=43 pnts=2358 invs=202 wpns=suppressed cams=63 inls=5351 snds=523 skies=45 errors=0`. Added bounded clean-room nested `OBJECTS.HOG` loader `GameDataService::LoadLevelObjectsBundle` (`game_data_service.{h,cpp}`) decoding `.VUM` + `.TDX` under cumulative `DecodeLimits`. Promoted `.GUN` (`624/624`, `ComputeGunRigBarrelSpan` -> `LoadLevelWeaponCurves`), `.SUB` (`42/42`, `875` timed cues), and `.BNK` (`77/77`, `2,020,623` ADPCM blocks, `DecodeVagAdpcmBlocks` + `ExtractBnkSoundBankClips` -> `LoadLevelSoundBankCues`) to clean-room decoders (`gun_sub_disc_tests` & `bnk_sound_bank_disc_tests` `errors=0`, ISO == folder). Wired dynamically into `OmegaApp` (over-the-shoulder follow camera, nearest-4 `.POP` `PNT:` point lighting, `ENV:`/`DIR:`/`SKY:` twilight sky dome, interactive `F11` `CAM:` preset cycling, spatialized stereo-panned `SND:` emitters + 7-slot `.BNK` combat/UI PCM16 cues ahead of `.VAG`/procedural fallback, live ISO `.SKM`+`.SKA` player & per-`PopNpcSpawn::model` NPC variants + downed clips in both non-sandbox and `--3d-sandbox`, `.GUN`-matched + Union-Find contiguous 3D hand weapons, `.GUN`-derived cadence/magazine/spread/effective-range specs, additive muzzle flash + 8-slot tracers, dynamic `.SUB` subtitles) and `TacticalMissionWorld` (`PLR:` `.COL` floor-snapped spawn, `WPN:` bounded ammo scaling, `NOD:` linked + `[2m,24m)` spatial waypoint NPC patrols linking `209/284` retail NPCs across 18 levels, `INL:` chest-high `PopCoverBox` player cover snap + NPC cover claiming, crouched hide (`z_scale=0.68F`, 50% hit mitigation), peek-and-2-shot burst-fire cycle (`z_scale=1.0F`, attached hand weapons, exact `firing_npc_muzzle_pos` return-fire flash & tracer beams), and flank release `dot > 0.65`, `INV:` world pickups with `+35` armor refill + `.BNK` audio cue + `"SUPPLY ACQUIRED"` caption + banner pulse, stage-aware HUD (`STAGE 1/4: BREACH` / `NEUTRALIZE` / `INTEL RELAY` / `EXTRACT` + `BONUS` badge + edge-clamped projected 3D objective diamond `[36..604]x[58..304]`), NPC awareness, return fire, armor absorption & danger meter; Wave 32 fixed Z-up `PLR:` yaw extraction (`atan2(basis[3], basis[4])` preserving Y-up tests), multi-candidate walkable `.COL` floor validation with `NOD:`/`INV:` fallback for empty-`PLR:` levels (`TORONTO3`), `+18m` roof-peeling rescue (`YEMEN2`), `0.55F` crate/table step-off (`ITALY`/`MYANMAR`), multi-height shoulder-width `ResolveSafeSpawnYaw`, human-scale `kMissionPlayerColliderRadius = 1.6F` with `StepCharacterSubstepped` anti-tunnelling and realistic muzzle/torso/LOS heights, deterministic per-NPC cover-phase staggering, and right-shoulder BVH camera spring-arm clamping); Pass 3 retail Carthage probe neutralized lobby Guard #20 & cold-verified quicksave (`defeats=9`, `living=15`); Pass 4 verified the `TORONTO1` mall lobby (`INL[77]`, `(-530.36, -159.37, 2.42)`) is bounded south by the Underground Mall escalator and north by the padlocked double glass doors (`GLASS_MallDoor.vum` `GOB[79..80]`, `y=-157.04`), audited `ACL:` PVS invariants across all 18 levels, and wired clean-room `LoadLevelObjectsBundle` + `GOB:` placement (`pop_level_objects.h`, `<=24` unique meshes / `<=64` instances, LIFO RAII rollback, world-bounds frustum culling under the `768` draw budget) + fail-open `ACL:` PVS zone filtering (`PopPvsQueryScratch`) into `OmegaApp`. Pass 5 decoded `ACL:` & `PopGameObjectLink::ref_id` across all 18/18 retail levels (`INL::param2` indexes `acl_entries[0..size-1]`, `ACL:` & `9,056/9,056` `GOB::links` reference `(INL::id, INL::param1)`, `74/74` `GOB::attached_links` reference `(GOB::level_id, GOB::object_id)`), verified all 3 `TORONTO1` `GLASS_MallDoor` exits (`GOB[75..80]`) share `2.00m` leaves with `0.48m` center mullions, `0.30m` sill, and padlock `.COL` blocking `kMissionPlayerColliderRadius=1.6F` while descending the south Underground Mall escalator (`pass5-mall-a..c`, `(-452.64, -253.93, -23.91)`), and polished `OBJECTS.HOG` integration (`bad_alloc` guards, per-submesh material/blend/fog/`gs_fixed_alpha` bucketing & texture lookup, valid-only `all_have_colors`, deferred `level_objects_loaded_count`, zero-alloc `QueryVisibleZonesInto`, LIFO slot-safe rollback, `RemainingObjectDrawBudget`, `AlphaBlend` props sorted before `Additive` muzzle flash / `AlphaBlend` contact shadows, end-to-end `TestNonSandboxObjectsHogPlacementCullingAndBlendOrder`, live `TORONTO1` `INFO level_objects: loaded=137 unique_meshes=18 textures=43 placed=64 pvs_complete=yes`). Independent review PASS; Release `omega_core_tests`, `omega_pop_game_objects_decoder_tests`, `pop_objects_disc_tests`, `omega_textured_level_scene_tests`, and headless `openomega` `TORONTO1` `native-level`/`native-play` smokes PASS. Pass 6 consolidated a duplicate sibling launch (`9d43d112` archived), implemented clean-room destructible `GLASS_MallDoor` padlock / openable double-door interaction with full `active_bvh_` backing `collision_bvh()` (`tactical_mission_world.h`: paired `GLASS_MallDoor.vum` barriers with `IsPortalClearForPlayer` clearance check for `kMissionPlayerColliderRadius=1.6F`, `half_span = clamp(best_dist - 0.15F, 0.5F * best_dist, 4.90F)` + `max_abs_du <= half_span + 0.65F` + elevated thin horizontal door-hardware cap exemption clearing all `127`/`125`/`127` doorway triangles across all 3 `TORONTO1` exits while preserving walkable floor and pillars, non-door wall occlusion check `IsSegmentOccludedByNonDoorWall` + `consumed_by_door` no-double-hit guard, OOM-safe `active_bvh_` rebuild so grenades/splash/ground-follow/headroom/camera/rifle-anchor/ambient-audio all pass through opened doors, and backward-compatible `0x4F444F4F` `opened_door_mask` snapshot trailer with stale-mask reset and fail-closed validation), added active-zone & interactive-door prioritized `SelectPlacedLevelObjects` (`pop_level_objects.h`, restoring defensive `acl_idx` guard) and opened-door visual suppression + draw-budget-safe `level_objects_pvs_culled_count` (`omega_app.cpp`), and extended `omega_textured_level_scene_tests.cpp` (Additive/Subtractive deferred blend order, active muzzle flash/contact shadow ordering, draw-budget saturation PVS count, mid-upload tight-pool LIFO rollback, wall-pierce rejection, unoccluded no-double-hit, physical `1.6F` doorway passage, `RestoreCheckpoint` re-lock/re-open/invalid-mask rejection, and malformed trailer rejection). Verified live `TORONTO1` progression from cold save `pass3-street-f`: shot open `GLASS_MallDoor` padlock `id=9615` (`pass6-door-a`, `door_mask=4`, `127` doorway triangles cleared), walked onto Calle Street (`(-519.48, -137.61, 2.44)`), cold-reloaded with `door_mask=4` preserved (`pass6-calle-b`), advanced east to `(-488.78, -136.36, 2.44)` and neutralized Guard #19 (`pass6-calle-c` + `pass6-calle-c-cold`, `defeats=10`, `living=14`, objective diamond on Guard #18 at `171m`, visually verified in `1280x896` screenshots), plus live headless `TORONTO1` `INFO level_objects: loaded=137 unique_meshes=21 textures=16 placed=64 pvs_complete=yes`. Independent review PASS (`0` BLOCKING); Release `omega_core_tests`, `omega_pop_game_objects_decoder_tests`, `pop_objects_disc_tests`, `omega_textured_level_scene_tests`, `TORONTO1` `native-level`/`native-play` smokes, and all repo gates PASS. Open: continuing `TORONTO1` Calle Street progression toward Guard #18 / remaining hostiles and Triggers `4`/`3` (plus any further `GOB:` interactive doors/locks encountered), exact retail movement/weapon-stat curves, and live PCSX2 VAG event-to-cue mapping |
| P-09 | M5 mission | Wire `InventoryLoadout` into shipping gameplay outside `--3d-sandbox` | done | Wired zero-heap `omega::gameplay::InventoryLoadout` (primary/sidearm/gadget equip, slot switching, fire/dry-fire, reload, consumable healing) via `TacticalGameplaySession` and `NonSandboxTacticalRuntime` into non-sandbox `textured_level_scene_active()` play in `OmegaApp`, driven by `InputBindingProfile` actions and verified in `omega_tactical_gameplay_session_tests` (0.10 s) and `omega_textured_level_scene_tests` (21.52 s); empty-manifest and `RetailRequired` fail-closed contracts preserved |
| P-10 | M5 mission | Retail mission script behavior and checkpoint golden parity | in-progress | Built ISO-driven `TacticalMissionWorld::InitializeFromPop` constructing deterministic multi-stage `MissionGraphRuntime` DAGs (up to 4 primary stages + non-blocking `OptionalBonus` supply objective from `.POP` `INV:`/`INL:`/`CAM:`/`NOD:` spatial anchors, with 3-stage default fallback), `PLR:` spawns, `NOD:`-linked `NPC:` patrols with `INL:` cover-peeking/burst states, `INV:` pickups, checkpointed mission telemetry (`fire_cooldown_seconds`, `shots_hit`, `npcs_neutralized`, `total_damage_taken`), and strong-exception-safe checkpoint capture/restore (`pickups`/`npcs`/`triggers` copy-staged before session mutation); added translucent `640x448` `alpha_blend=true` IPCA After-Action Debriefing overlay (`pc_debrief_view.h`, live-composited over 3D with `S`/`A`/`B`/`C` rank medallion, objectives/bonus/accuracy/neutralized/damage telemetry, `ENTER` next / `R` replay / `ESC` briefing, 0-leak GPU teardown); opt-in `mission_checkpoint_disc_tests` (exits 77 unset, `<32` cohort suppression) verifies 10-frame warmup -> checkpoint -> 20-frame hash -> diverge -> restore -> 20-frame bit-exact replay across all 18 mounted retail levels identically on ISO and folder: `SUMMARY mission_checkpoint_disc_tests: levels=18 collision_tris=1239980 pop_npcs=284 pop_pickups=202 nav_linked_npcs=209 replay_matches=18 mismatches=0 errors=0`. Independent review PASS & `1280x896` HD visual QA verified. Open: retail `.SO` mission script bytecode semantics (passive descriptor only; never executed) and live PCSX2 gameplay checkpoint golden traces |
| P-11 | M6 campaign | Shipping multi-level campaign flow and save/progression equivalence | in-progress | Wired transactional 4-stage `SwitchNonSandboxTexturedLevel` into `OmegaApp::DeployBriefingTarget` and IPCA-styled translucent `P` Pause & 18-Level Mission Select (`pc_pause_menu_view.h` + `ipca_ui_theme.h`, composited over live 3D draws with `alpha_blend = true`, unlocking `PcMovieBrowser` for 54 `.PSS` movies in `ZMEDIA/ZMOVIES.HOG` during live play) plus seamless `CreateAgent` full-screen 3D spotlight Save→Deploy (`TryCreateAndDeployAgentFromCreateScreen`, zero dark cutout box, non-overlapping `(Q/E)`/`(A/D)` legends), `LoadAgent` Direct Boot (`BootTexturedLevelSceneIfNeeded`), and fail-closed `CompleteCurrentNonSandboxMission` persisting `MissionProgressStatus::Completed`, unioned `checkpoint_mask`, and minimum nonzero `best_time_milliseconds` via `CampaignProgressStore` and refreshing `BriefingRoomSession`; added native PC 8-slot save system (`PcSaveSlotStore` `"OOSLOT02"` backwards-compatible with `"OOSLOT01"` + `"OOTAC01"` `player_armor`/`danger_level` tail + IEEE CRC32 over `SaveDatabase` persisting `agent_variant_index`, read-only `.ps2` card metadata import in `omega_pc_save_slot_store_tests`, cross-restart `F6`/`F7` disk quicksave in Slot 0, lazy translucent `F8`/`Shift+F8` `PcSaveSlotsPanel` Save/Load/Delete/Agent-Style UI, and `LoadAgent` PC slot display + clean-room runtime `AdaptPs2TextForPc` rewording `MEMORY CARD slot 1` -> `PC SAVE slot 1` in `omega_ps2_to_pc_text_adapter_tests` & `omega_textured_level_scene_tests`); Wave 32 extended `PcPauseMenuView` with a translucent 2-column IPCA Live Tactical Mission Dossier (`PcPauseMissionDossier`: active stage `STAGE X/4`, objective progress + `BONUS`, live accuracy/neutralized/elapsed/armor/health, active `.GUN` weapon curve profile, `BODY X/12 // HEAD Y/12`, Co-Op status, clean-room labels for all 18 canonical levels, WCAG high-contrast parity, and zero-overhead-when-unset `OPENOMEGA_PREVIEW_IPCA_VIEW=pause` seam verified in `1280x896` HD). Exact retail campaign progression table and PS2 save-payload byte equivalence remain optional/external; Wave 33 added live bidirectional `UiThemeStyle` (`CustomIpca` / `"custom-ipca"` default vs `VanillaDisc` / `"vanilla-disc"`) across `runtime_settings.{h,cpp}`, Windows Direct2D launcher `FocusTarget::UiStyle` card, `F2` Page 4 Row 7 `"UI STYLE"`, `Home` hotkey (`SDL_SCANCODE_HOME`), `Tab`/`Home` in `P` Pause Menu (`[TAB] UI: VANILLA` / `UI: CUSTOM`), dynamic decoded retail Front-End screen activation without `OPENOMEGA_ENABLE_RETAIL_FRONT_END` (preserving `RetailRequired` fail-closed boundary), and CPU-cached `.FNT` glyph rasterization (`vanilla_fnt_text_renderer.h`, 0 extra GPU slots) + classic PS2 themes in `enhanced_tactical_hud_view.h`, `pc_pause_menu_view.h`, and `pc_debrief_view.h`, verified in `1280x896` HD; Wave 34 overhauled `VanillaDisc` UI geometry to match 2004 PS2 reference layouts (`enhanced_tactical_hud_view.h`: pure sky-blue radar + radar-right crimson Danger crescent + mirrored `(` weapon crescent + flush metallic-framed Armor/Life bars + green 4-arc target lock + clean `y < 60` viewport with bottom-center `.FNT` callouts; `pc_pause_menu_view.h`: midnight black-teal IPCA PDA with left aurora streaks, narrow `[ ... ]`-bracketed sidebar + `PAUSED` rule, open `Current Objectives`/`Parameters` + `Solo Par` strip; `pc_debrief_view.h`: PS2 `Mission Summary` / `Mission Statistics` table + IPCA agency ranks without arcade `S/A/B/C` box; `vanilla_fnt_text_renderer.h` + `omega_app.{h,cpp}`: lazy wireframe-globe `Command Center` on `FrontEndMode::BriefingRoom` and `OPENOMEGA_PREVIEW_IPCA_VIEW=briefing`, keeping `CustomIpca`/`high_contrast`/`RetailRequired` untouched), verified in `1280x896` HD; Wave 35 replaced remaining custom procedural `VanillaDisc` panels (Command Center, In-Game Arcade HUD, In-Game Pause PDA, and Mission Summary) with genuine disc-decoded `.GUI`/`.IE`/`.TDX`/`.FNT`/`.STRINGS` compositions (`frontend_document_decoder.{h,cpp}` opt-in extended widget/track decode preserving default strict rejections, `game_data_service.{h,cpp}` `RetailUiScreenKey`/`LoadRetailUiScreen`/`LoadRetailArcadeHudBundle`, `retail_front_end_frame.{h,cpp}` `ComposeRetail{CommandCenter,InGamePause,MissionSummary,ArcadeHud}Frame` + CPU 3D `.SKM` `RasterizeHudWeaponPreview3D` + straight-alpha Porter-Duff compositor + root-space decorator chaining + `t=5` timeline bracket evaluation, and `disc_composed_rgba8` pass-throughs in HUD/Pause/Debrief views with clean `CustomIpca` live toggle), verified in `1280x896` HD & `disc_ui_screens=5/5` |
| P-12 | M7 online | Multiplayer UI/lobby flow and a lawful replacement protocol | in-progress | Wired previously orphaned `MpMenu` + `MpLobbyController` + `MpSessionRunner` (`OOMP0001`/`OOCOOP01` local/LAN UDP replacement protocol) into `OmegaApp` via lazy-allocated 640x448 `PcMpLobbyPanel` (`pc_mp_lobby_view.h`, WCAG AAA high-contrast aware, 0 startup GPU overhead, `Shift+F2` toggle keeping `F10` quit & plain `F2` controls intact, neutral `LobbyMenu`/`LobbyTextEdit` SDL input with zero multiplayer headers in `omega_sdl_backend`), added `MpSessionRunner::SetReady(bool, now_ms)`, standalone `OODISC01` CRC-32 LAN/loopback discovery codec (`mp_discovery.h`, `omega_mp_discovery_tests`, 0.05 s) + opt-in `MpUdpTransport::SendBroadcast` (preserving `IsValidSendTarget()` rejecting `255.255.255.255`) + host probe responder & `DiscoverLanServers`, live `ServerList` refresh/join flow, LAN-capable client bind (`IsLoopback() ? Loopback : Any`), and `InMatch` `OOPOSE01`/`OOCOOP01` co-op handoff into BOTH `--3d-sandbox` (`sandbox->mp_session`) and non-sandbox `textured_level_scene_active()` (`NonSandboxTacticalRuntime::mp_session`); Wave 32 fixed non-sandbox outbound peer yaw (`atan2(aim[0], aim[1])`), wired smooth `.SKM` vertex normals (`TEXCOORD4`) + `WorldOriginAndYaw` + allied cyan tint + contact shadows onto non-sandbox & `--3d-sandbox` remote peer draws (with position-welded smooth fallback normals on unmounted sandbox), and added glowing cyan `kind=4U` allied teammate blips with reserved cap headroom to `EnhancedTacticalHudView`'s circular Tactical Radar. Independent review PASS. Verified Debug (0 warnings): all `omega_mp_*` tests (`omega_mp_lobby_app_tests` 4.20 s) and `omega_textured_level_scene_tests` (21.31 s). Original PS Rewired / DNAS capture documentation remains blocked on lawful packet captures |
| P-13 | M8 ship | Accessibility, clean-machine release verification | in-progress | Added bounded `AccessibilitySettings` (`accessibility.ui_scale_percent` 100–200, `high_contrast_hud`, `toggle_aim`, `toggle_crouch`, `toggle_sprint`, `audio_cue_captions`) in `omega_runtime` + atomic symlink-safe `SaveRuntimeAccessibilitySettingsAtomically` + zero-heap `SubtitleQueue` (`omega_subtitle_queue_tests`, 0.04 s), `OmegaApp` (Q16 clamped HUD scaling, WCAG AAA high-contrast palettes for HUD/`PcControlsView`/`LevelDetailsView`, edge-latched toggles with focus/modal/switch/death reset, zero-startup-overhead lazy 448×16 bottom-center prioritized timed caption strip releasing its GPU texture immediately on TTL expiry/toggle-off, interactive `PcControlsView` Page 3/3 live editing & persistence; defaults bit-exact), `openomega_launcher` (`LauncherPreferences` non-default persistence + interactive Direct2D/DirectWrite High Contrast / Captions / Toggle Aim / HUD Scale controls within the 6 allowed Win32 DLLs), `docs/PC-Controls.md`, and `README.md`. Synced `.github/workflows/native-ci.yml` clean-VM consumer to the 11-entry ZIP allowlist + current `LaunchUsage()`, extended `cmake/openomega_windows_package_contract.cmake` (`TIMEOUT 630`), and added cross-platform (`--zip` & `--install-tree`) `tools/verify_clean_machine_release.py` (+ 12/12 unit tests). Independent review PASS. Verified Debug (0 warnings, all tests PASS), Release static-CRT build (0 warnings), Release `openomega_windows_portable_package_contract` PASS (4.14 s), and `verify_clean_machine_release.py --with-gpu-smoke` PASS (`entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`, 6/6 isolated stripped-PATH cases PASS). External clean-machine host / hosted CI push verification remains pending until merge (re-verified Wave 33/34 Release static-CRT `0` warnings, `6.37s` portable contract, `6/6` clean-machine `--zip` & `--install-tree --with-gpu-smoke`) |
| P-14 | M8 ship | PC controls parity: full key and controller remapping ([PC-Controls.md](PC-Controls.md)) | done | Expanded `NeutralKeyCode` by 33 non-Fn PC keys (84 total: right modifiers, nav cluster, punctuation, numpad) with bijective `SDL_SCANCODE_*` mapping and unique display tokens; added `InputTuningProfile` (`gamepad.deadzone_percent` 0–50, `gamepad.look_sensitivity_percent` 25–400, `gamepad.invert_y`, `gamepad.swap_sticks`, `mouse.sensitivity_percent` 25–400, `mouse.invert_y`) with default-omission `.cfg` persistence, fail-closed `InvalidSetting` validation, and live `SdlInputService::SetInputTuning`; completed `InteractiveControlsEditor` slot/rebind/clear/conflict helpers; added Page 2 UI (`[`/`]`/RB/button) exposing all 22 `LogicalInputAction` entries while preserving Page 1 hitboxes; wired F2 controls modal into non-sandbox `textured_level_scene_active()` and updated `docs/PC-Controls.md`. Independent review PASS. Verified Debug (0 warnings): `omega_input_bindings_tests` (0.15 s), `omega_briefing_controls_panel_tests` (0.27 s), `omega_front_end_tests` (0.42 s), `omega_sdl_input_tests` (0.17 s), `omega_textured_level_scene_tests` (3.89 s), `#131` (8.28 s), `#130` (10.73 s), `#132` (14.96 s), `#134` (50.00 s), `#135` (14.82 s) all PASS |

## 2026-12-20 follow-up after #123

**P-06 remains open.** The earlier “arctic” label describes a white hooded
silhouette in native captures. It does not identify a retail starting outfit.
The [first Create Agent preview](https://www.youtube.com/watch?v=5nS2hSF63Ts&t=1470s)
and [second recording](https://www.youtube.com/watch?v=W-uDkGzMHIk&t=206s)
show uncovered heads, dark shirts and trousers. The latter shows Body Shape
and Skin Tone in the Body submenu. The [training view](https://www.youtube.com/watch?v=W-uDkGzMHIk&t=419s)
also has an uncovered head. These recordings are visual references only.

**Starting outfit correction.** The native app initializes
`active_agent_variant_index_` to zero. With no explicit stem, the resolver
now looks up the two front-end presets for zero-based `0:0` and `1:0`.
The original no-card views and both native captures agree on dark sleeves,
an uncovered head, a waist belt and straps around gray-brown trousers.
The first preset still shows a patchy hairline. This comparison does not
establish identical face, hair, shading or unlock behavior.

The resolver reads the loose preset manifest and matching skeleton, meshes
and textures only from the mounted front-end scope. Gameplay clips come
from the normal level and shared scopes. Incomplete assemblies retry the
old lookup with fresh indexes. Named actors and bodies 2–11 retain their
prior routing. Existing saves contain numbers only. The affected numbers
resolve through the new mapping on load without modifying the slot.

**Head selection for creation bodies.** Each observed preset references a
head material with 20 alternatives including the original, distinguished
by the first two digits of a three-digit suffix. The native 12-position
control leaves the original at zero. Higher settings advance in ascending
order from that material, wrapping and skipping the original. The prefix
and final digit stay fixed. This ordering is inferred, with no claim of
matching the original menu order. Both sets of 12 selected texture files
were distinct and had consistent dimensions within each preset. This is a
read-only metadata and payload comparison, separate from decoded rendering.
The opt-in actor check requires the same model, UVs, normals and part ranges,
with a single changed material on the same part throughout each rotation.
Separate shared-model checks still require distinct geometry.

With `OPENOMEGA_AGENT_VARIANT` cleared and a temporary profile, the
Enhanced PC MINSK frame (fixed step, 1280×896, frame 5 of 6) matched explicit
`0:0` byte for byte. MINSK normal play and TORONTO1 fixed step also showed
the corrected clothing. The opt-in actor check loaded 18 levels with 324
bound part observations and 144 clips. Synthetic checks cover two different
rigs, conflicting shared names, missing-part fallback and explicit lookups.

**Earlier shared selection.** Before this correction the loader tried
eligible shared full-body models in stable tier order for head zero. Eligibility checks assembly and
coverage, without establishing starter availability. A fresh MINSK fixed-step
capture (Enhanced PC, 1280×896, frame 5 of 6) with no override was byte-identical
to an explicit `0:0` run. Each had a separate temporary profile and only the
ISO as the mounted data source. `1:0` changed the silhouette and `1:2` changed
the head and coat. Neither established a matching recruit. No PCSX2 save was
needed to reproduce this. The shared lookup selected a winter coat before
the front-end manifests were considered.

**P-05 and P-13.** Frame comparisons now reject a flat reference and can
enforce an explicit histogram minimum. This measures brightness distribution
only. The existing portable ZIP passed six clean-machine checks including
both confirmed headless runs. That archive predates this branch. The enhanced
radar change is a PC readability adjustment. For MINSK, TORONTO1 and TRAINING,
respectively, 2853, 2712 and 1131 pixels changed in paired fixed-step captures.
All differences fell within 108 pixels of (148, 748). Normal play screenshots
were also inspected for MINSK and TORONTO1. Real-time simulation varied.

### Material checks for P-06

The opt-in `actor_bundle_disc_tests` run against the ISO found 252 bound
part observations across 18 levels. All 252 had a triangle with nonzero UV
area. For 54, the full UV span was at most one texel on both axes. Counts
include repeated parts across levels. These CPU-side observations cannot
establish which material was sampled at an individual screen pixel.

The D3D12 mesh smoke confirmed both varied and constant UVs in Debug and
Release. The synthetic pose test exposed a separate mismatch between single
texture uploads and range lookup. After unifying their slot numbering, the
three fixed-step Release views above matched the post-radar baseline from
`1d5c670` pixel for pixel. The native outfit mismatch is still open.

### Actor material checks on 2026-12-20

In the sandbox, a synthetic actor with no material used the HUD atlas at
its own mesh UVs. Initial and refreshed ISO part draws now select the flat
tint pipeline for invalid bindings. The synthetic draw test checks both a
missing texture and a real resident handle after a pose update. The
procedural actor palette and neutral environment sampling remain separate.

The coat in the normal MINSK `0:0` view **does** receive texture samples.
For a local D3D12 diagnostic only, classify each actor texel in memory
before upload. Preserve alpha. Mark RGB channel spreads over five magenta.
For the remaining texels mark minima below 140 red, 140–224 green and
225–255 blue. Use Enhanced PC fixed-step frame 5 of 6 at 1280×896. In
the half-open rectangle [630,665) × [453,494), all 1,435 pixels at `0:0`
were green-dominant (green over each other channel by more than 100).
All 1,435 at `4:0` were magenta-dominant (both red and blue over green by
more than 100). Removing the probe restored both frames pixel for pixel.
This does not prove a specific garment, texture lookup or coordinate scale.

For all 12 body settings at heads zero and one, measure each bound part
using its indexed vertices. The larger of U span times width and V span
times height was at most two texels for 94 of 149 observations at head
zero and 83 of 139 at head one. Repeated parts count each time. All 12
head-one captures agreed with requested and loaded indices. The rear
views of `8:1` and `9:1` were byte-identical. This cannot establish that
the front views match. These samples predate the starting outfit correction.

**UV scale hypothesis.** With the same fixed-step settings, temporarily
multiplying the decoded actor U and V by 16 at mesh evaluation made a belt
and folds visible on `0:0`, camouflage visible on `6:1` and denim detail
visible on `10:1`. The coat remained white. Feet on `10:1` changed from
white to skin-colored. Neither the appropriate scale across all parts nor
the starter mapping follows from these images. The trial was reversed.

### SKM texture coordinates

**Inferred, 2026-12-20.** The provisional decoder uses 256 fixed-point
steps per repeat. This applies to SKM meshes only. It leaves positions,
normals, sampler addressing, level geometry and save selections unchanged.
The normalized coordinate scale has not been verified against the original
vertex processor or a matched original draw.

* Run `model_decode_disc_tests` with the owner's mounted data. Among 3,649
  meshes in 19 scopes, the maximum indexed U or V ended at exactly 256
  unbiased steps for 1,469 meshes and exactly 4,096 for zero. For 2,607
  meshes the larger axis span was within 1/16 of one repeat at 256 steps.
  The test reports original endpoints and normalized spans separately.
* At Enhanced PC fixed step 5 of 6, 1280×896 MINSK, the fully bound
  `0:0` coat now has a waist band aligned with both side attachments.
  At x=[632,657), mean 8-bit grayscale in four-row strips beginning at
  y=432,448,466 changed from 159,151,146 to 167,19,150. A previous
  independent upload-stage color probe confirmed that the lower back
  sampled an actual material. The `0:0`, `6:1`, and `10:1` frames matched
  the earlier actor-only UV experiment byte for byte. This confirms the
  native effect. The skin-colored feet on `10:1` still need comparison.
* The default `actor_bundle_disc_tests` observations across 18 levels had
  252 bound parts. The count spanning at most one texel on each axis
  fell from 54 to zero. These counts include repeats. In an in-memory
  comparison, all 54 weapon previews retained their geometry and selection.
  At that stage neither run bound weapons to textures, so that check could not establish
  weapon material fidelity. Synthetic tests cover a textured multipart atlas.

### Offline starting mission

Discovery sorts complete mounted levels by code. That put BELARUS1 first
on a full mount. New agents now get a native choice between TRAINING and
the first campaign stage (TORONTO1) when both exist. Training has initial
focus. Opening or cancelling the choice keeps the draft and writes no
slot. Partial mounts prefer the available start before falling back to
their first complete level. An explicit selection that disappears fails
without redirecting. The two debrief input paths share the training exit.
Other debrief transitions and level browsing retain their current order.

The [off-line walkthrough](https://gamefaqs.gamespot.com/ps2/914829-syphon-filter-the-omega-strain/faqs/49608)
describes a Command Center after creation. [The PCSX2 reproduction steps](https://github.com/PCSX2/pcsx2/issues/8871)
distinguish training from the first campaign mission. This compact selector
is an OpenOmega policy, not a claim about original menu ordering or unlocks.

On a clean temporary database, selecting the correct level was insufficient.
The following frame rejected the standalone PC slot as a profile-backed
campaign and returned to Title. Successful creation and slot launches now
keep standalone play active only in the mounted diagnostic scene without
adopting a profile or character. The ownership requirements for campaign
writes are unchanged. Two mounted tests each cancelled without saving,
deployed, reopened the saved checkpoint in a second process, and saved
again. On each route, five controlled frames advanced the mission clock
from 0 to 160 ms after both deployment and reload. Each pair of resulting
screenshots matched byte for byte. The tutorial and the rest of the
campaign progression remain open.

### Mounted follow view and movement

Training originally faced concrete. The three forward rays reached only
4.17 to 4.33 units. A clear alternative reached the probe limit of 14
on all three rays but its 3.05-unit camera arm missed the 3.6 cutoff.
Keep normal candidates first. A shorter arm needs a clear lens, room to
show the actor, floor support ahead and at least eight units on all three
rays. Preserve the spawn position. These are native camera heuristics.

Movement used world axes even after the view turned. Project local input
onto the horizontal heading and its right vector after applying yaw.
Normalize diagonal input before rotation. In mounted play J/L turn and
the save panel retains L for Load. The hallway regression uses a raised
collision surface for the camera and a visual wall for the sightline.

### Mounted objective marker

In the custom and high-contrast HUD, project the upper 24% of the current
skinned pose through the local player's submitted transform. If the marker
would cover the head or shoulders, raise it before hashing the HUD. This
preserves the horizontal bearing but makes height approximate during the
overlap. Edge arrows retain the clamped projection. At the bottom move the
distance above the diamond to clear the radar and weapon panel. Refresh the
HUD after the follow camera for the final simulation step. The vanilla
layout still omits the floating marker.

Isolated Training runs checked standing, walking, turning, crouching and
a controller replay after loading. Standard-color captures at four points
matched pixel for pixel across 100%, 125%, 150% and 200% UI scale. The
full-screen HUD uses fixed 640 by 448 coordinates. A separate 200% run
checked high contrast. Training and TORONTO1 each matched their own
reloaded opening frame. This checks presentation only. The generated
objective stages and tutorial behavior remain provisional.

### Mounted look controls

The Toronto baseline held vertical aim at zero across keyboard, stick and
mouse motion. The native follow camera now orbits with the shot direction
before checking collision. The neutral view keeps the original framing.
I/K and vertical stick input advance on fixed steps. Target drag and M
capture accumulate relative travel until a step runs and apply it once.
The horizontal heading drives movement, spatial audio and arcing throws.
The local pitch limit of 0.60 radians in either direction is an OpenOmega
setting. Camera offset, automatic target selection and spread still affect
where a shot lands. The save and network formats have not changed.

Isolated mounted tests exercised both pitch limits in Training. Toronto
looked above and below level on keyboard input, responded to the right
stick and steered during target drag. A windowed SDL test toggled relative
mode, aimed and fired via virtual controller triggers and opened Pause
with mouse capture released. The displayed weapon pose remains a separate
issue. The available animation set included a backward jog in the aim
slot and an interaction in the standing slot.

### Mounted player animation selection

The anonymous gameplay loader reserves space for idle, movement, crouch,
rifle aim, downed, sidearm aim, reload and crouched aim within the existing
eight-clip budget. It records decoded indices only after validation and
uses the existing upright check and fallback. The original passes fill
unused slots. Named actors and the creation preview bypass reservations,
including when the preview has to retry the shared catalog.

Initial and live player presentation use the role indices. More specific
combined movement and crouch aim clips take precedence. Reload uses the
existing stance-aware selector. Missing roles retain the generic fallback.
These are native selection heuristics. The limited set does not cover
every movement, weapon or reload combination.

A Toronto deployment on a disposable profile selected a standing idle,
shouldered rifle, two-handed pistol, crouched idle, crouched rifle,
rifle reload and forward walk. Releasing aim and stopping both selected
the standing idle. The same 18 captures matched byte for byte after the
review fixes. Frozen-camera inspection then exposed a support-hand offset.

### Mounted lower-body animation

An independent leg clock fills the missing eight leg tracks in the
observed rifle, sidearm and reload poses. It requires a matching 21-joint
hierarchy, a recognized 13-track action and a complete lower-body source.
The hip transforms account for the different root rotations. The action
retains its root and upper-body transforms. On release, the player resumes
the full-body clip at the current stride time.

The eight base roles above remain available. Only an anonymous gameplay
player can reserve a ninth decoded clip for a crouched stride. It passes
the same size, decoder and active-joint checks. Named actors and creation
previews keep their prior limit. Missing walking sources fall back to
stationary crouch or idle when available.

Toronto side views showed fixed legs before the change despite continuous
forward movement. The new sequence shows steps with the rifle raised,
crouched aim, continued crouched walking after releasing aim, and stationary
crouch after stopping. In four sampled frames of walking aim, the signed
forward separation of the ankle joints changed from a constant 0.286
to a range of -2.074 to 0.470 in model space. Crouched aim also exchanged
the lead foot. In a second run the legs continued during pistol aim and
reload in Training. The overlay left the 13 upper local transforms
unchanged in the sampled poses. This changes visual pose selection only.
Foot placement on slopes remains open.

### Directional movement

The mounted player can load up to seven extra 21-track clips after the
base action set. Named actors and Create Agent retain their previous
limits. For upright reverse, left, right and running and for crouched
reverse, left and right, choose the cycle from accepted planar travel
relative to player facing. Measure before snapping to cover. A blocked
step returns to idle and suppresses the step cue. Diagonal hysteresis
reduces switching near walls. Carry normalized phase between clips and
cap playback at 2.5 cycles per second. The cadence and thresholds are
estimates. Exact foot locking at full speed remains open.

The Toronto replay previously used the forward walk for both strafes
and reverse. The new samples used three distinct directional cycles.
At 3.424 and 3.664 seconds the agent slid left along the obstacle with
forward held and the legs switched from run to left strafe. At 1.648
seconds in Training the rightward movement input was still held
and the legs had returned to idle at contact. The upper pose retained
its 13 local transforms. The first directional pass shifted the torso
because a moving boot changed the center of the skinned bounds.

For players with the directional bank and an animated root inside the
horizontal bounds, use the root to center the body and weapon together.
Keep the vertical floor at the lowest skinned vertex. Across all 16
Toronto samples, grip ranges on X and Y went from 0.463 and 0.502 model
units to zero at the recorded precision. The height range stayed at
0.472. Position, upper action and mission time matched the original
trace. This covers steady rifle aim. Extreme poses can fall back to the
bounds center.

### Matching lateral gaits

The mounted upright pair provides a walking left strafe and a running
right strafe. Using those clips by direction alone changed the player's
height when reversing direction at the same speed. Select the walking
clip in either direction at low speed, enter the running clip at 10
units per second and leave it below 8. These thresholds are inferred.
Keep the authored crouched clips and the previous fallback for incomplete
pairs. The runtime samples the opposite leg and reflects X for the missing
direction. A direction change blends both orientations independently,
including when the index stays the same. This does not modify clip data.

In Toronto, ten matched positions per direction covered 1.626 cycles of
walking aim. The absolute difference between mean head heights fell from
0.35808 to 0.00493 game units. All 28 sample times and positions matched
the earlier replay. Standing, stopping and settled leftward views were
byte-identical. A second replay covered 26 samples of reversals, speed
changes, crouch and release. In a separate pose evaluation, both player
presets at two speeds retained all 13 upper transforms and reflected
ankle positions within 0.000001 model units at 121 times per direction.
The previous 20-sample wall contact trace also matched byte for byte.
This does not prove exact retail cadence or foot placement on slopes.

### Close-range rifle and shot effects

During the Toronto replay the original pose put ten sampled points near
the muzzle up to 1.267 world units beyond the first surface along the
barrel. The old visual tracer also extended to 25.4 units through the
ambulance. Damage already used collision. A synthetic target took damage
in the open and was unharmed behind the test wall.

The mounted mission now returns the actual shot segment for presentation.
Spread, stance height, weapon range, first wall and NPC hit all contribute
to the displayed path. The effect retains its distance cap in open space.
The forward component of the tracer endpoint at the ambulance was 1.791
units after the change. The unspread reference ray hit at 1.798.

The primary rifle uses its measured tip and four short collision rays.
The nearest usable wall normal defines a plane in the player's horizontal
frame. Rotate the validated spine subtree around its base to clear that
plane. The torso and weapon turn together while the hips and legs keep
their animation. The previously uploaded pose supplies the turn side to
prevent a near-head-on sign flip. Release is limited to ten radians per
second when the wall recedes. None of this changes the damage ray.

The earlier shoulder rotation cleared the ambulance but put the crouched
muzzle 0.337 units below the player's foot plane. The road was lower there
so the tip still cleared the ground by 0.492. An upward alternative made
the stock pass through the head and was rejected. With the sideways turn,
the crouched muzzle stays 2.302 units above the foot plane at the curb.
Fourteen matched views away from contact, including withdrawal and a
stationary crouch, were byte-identical to the previous build.

In the perpendicular approach the first crouch frame switched the wall
probe to three units above the feet while the animated muzzle was still
above 4.48. The collision triangle leaned inward. The old selected vertex
cleared that plane, but another point on the rim crossed it. Compute a
center and enclosing radius for the terminal section at upload. Project
the clearance perpendicular to the wall and allow for its tilt from the
probe height to the last displayed tip. A sudden change beyond that span
can still require additional clearance.

The head-on replay sampled ten muzzle vertices at twenty times. The
minimum gap along the barrel on the first lowering frame went from
-0.0128 to +0.3328 units. The corresponding forward gap to the wall
plane went from -0.0040 to +0.0917. The ground check now starts two
units above the feet to include the raised curb. This recovered all 66
misses in the baseline and all 70 in the new run. A second camera gave
identical trace data. A separate curb replay preserved the recorded shot
and fourteen images away from contact.

This is an inferred presentation adjustment. The barrel may turn away
from the gameplay shot ray. A single local plane and a capped turn cannot
guarantee clearance at corners, on steep surfaces or during every blend.
NPCs, remote peers and sandbox shots retain their own presentation paths.

### Mounted draw capacity

The Toronto replay exhausted all 768 mesh commands on the previous
build. The first eight NPCs were complete, the ninth had only 9 of 11
parts, and both sampled shots lost their tracer and muzzle-flash draws.

The renderer now keeps the complete environment list for each camera
update. When estimated demand can exceed capacity, it checks each
batch's upload-time bounds against the current clip volume. Missing or
invalid bounds keep the draw. The local player and peers precede NPCs.
NPCs compete by view and distance under pressure, up to the existing
mission limit of 24. Each actor must fit with its weapon before its
first part is emitted. Later passes retain room for active throwables,
tracers and the flash. NPC and peer shadows follow submitted actors.

Before the actor visibility pass, six Toronto samples submitted 24
complete NPCs within 687 to 710 commands. Per frame, 335 to 357 of 654 source environment batches
were submitted. Matching mesh handles and camera matrices confirmed all
omitted batches were outside the view according to the bounds test.
Both shots submitted one flash and one tracer. Tracer pixels were visible
in the gameplay captures. All twelve Training images matched the baseline
byte for byte. These are submission counts, not an assertion that every
character or flash is visible from every camera. A fully occupied scene
can still lack room for additional objects.

### Mounted actor visibility

When a frame could exceed capacity, the renderer checks the full
normalized pose, held mesh and enabled contact shadow independently
against the camera. A group stays eligible if any member might be
visible. Invalid bounds retain the group. Pose bounds follow successful
uploads and include corrected hand positions. The renderer still
reserves room for live effects and admits complete actors only.

At the wall-facing Toronto shot, the draw count fell from 768 to 751
and shadow submissions rose from 3 to 19. Restoring all six omitted
NPCs (77 body meshes and six weapons) changed zero RGB pixels, both
with scene geometry and against the sky alone. At the right-facing
shot, 492 draws fell to 192. Restoring all 24 NPCs (252 body meshes,
24 weapons and 24 shadows) changed zero pixels in both comparisons.
The local player changed over 130,000 pixels in each positive control.

The forward shot used 453 commands instead of 710. Training retained
the same 168 to 170 commands. All 48 capture pairs at 1280 by 896
matched byte for byte against the previous build, including 24 gameplay
frames. All eight shots submitted a tracer and a flash. These samples
measure command counts and image equality, not frame times.

### Training route and foreground NPCs

A new standalone agent used 49 keyboard input segments through Training,
without editing the player position or mission state. The first zone
changed BREACH to NEUTRALIZE. Reaching the supply item raised reserve
ammo from 120 to 135, completed the bonus and left 100 health. These
stages come from the native graph built from provisional placements.
The route does not establish original tutorial scripting.

At the obstacle-course doorway an NPC helmet filled the follow view.
Textured body and weapon draws now fade together between the camera
and the visible player. A matched replay kept the same position, aim,
health, stage and nearby wall distances at all 50 gameplay samples.
Only one sampled frame differed. Ten body draws used alpha blending
there, leaving the player visible. Untextured parts stay opaque, and
the vertical and eye-plane boundaries can still change abruptly.

### Restoring mounted mission progress

A fresh Training agent completed BREACH and collected one supply item.
Saving inside the original trigger hid a disk-load problem because the
next game tick could activate the same trigger again. Saving outside
the zone reproduced the loss. The checkpoint bits went from 17 to 16
and the player returned to BREACH with the bonus and ammo intact.

Version 2 of the OOTAC01 tactical payload introduced the mounted view.
It carries the aim direction independently of spawn yaw, the
mission graph snapshot including its topology fingerprint, and trigger
identities and flags. The destination world validates the graph before
publication. The in-session checkpoint also carries the saved look
direction. Sandbox records retain their separate format.

For version 1 slots, the loader replays saved checkpoint bits against
a reset copy of the destination graph. The current mounted bonus has
no prerequisites and is replayed first. Legacy slots cannot recover an
unstored view or exact node timings. The same older Training slot now
restores NEUTRALIZE and bonus 1/1 outside the trigger. Saving again,
turning, moving, restoring via F7 and reopening in a separate process
retained the new view, stage and ammo. Nine malformed test records left
the live state unchanged. A mismatched Training graph also left an
active Toronto scene intact before a valid cross-level load succeeded.

### Resuming a mounted encounter

Saving mid-fight in Training and comparing F7 to reopening the PC slot at
25,536 ms exposed differences in three of nine enemies. One faced the
opposite direction, one was 6.144 world units away from its expected
position, and the closest guard had lost 0.514 seconds of weapon cooldown.

Mounted version 3 adds 66 bytes per NPC for ID, velocity, grounding, facing,
patrol direction, last sighting and awareness timer, weapon timing, cover
and burst state. Patrol endpoints and weapon parameters come from the
destination level. Ordered IDs and record counts must match the mounted
world. Older records use spawn defaults for missing NPC fields. The
in-memory copy still includes player cover. A disk load clears player cover.

A new save made after opening a version 2 Training slot matched the F7
replay for all nine NPCs at 25,536, 25,680 and 25,840 ms. The comparison
covered the recorded position, facing, patrol direction, velocity, AI,
health, weapon and cover fields. The original encounter took five hits
and changed the waypoint from 22 m to 118 m with eight survivors.

### Offline Training completion

The native Training run continued from the isolated Intel Relay slot.
The player reached the elevated extraction area with movement and jump
inputs. No trigger was relocated. The debrief showed four objectives,
one bonus, nine guards, 45 hits from 50 shots and rank A (80/100).

A fresh process loaded the completed quicksave at 79,776 ms with mask 31
and the same ammunition, armor, health and counters. Next Mission opened
TORONTO1 with the same agent name. This checks PC slot continuity, not
a campaign profile write. The slot does not confirm an owner.

Standalone debriefs now identify the offline agent, omit campaign totals
and give medal names separate lines. A subsequent Release build included
the final disc composer and both damage displays. All 19 selected tests
and six installation checks passed, including the GPU smoke test. The
install-tree run did not validate an archive checksum. All 18 mounted
checkpoint replays matched and the UI check counted 17 of 17 screens.

### Damage display and save continuity

The damage counter adds armor and health lost, including points lost
before a refill. Both debrief presentations show cumulative points.
Enhanced and the fallback panel explain the units in place of a bar
that implied the player had 100 minus damage points remaining.

A completed Training save showed 88 PTS in Enhanced and VanillaDisc.
Matched 1280 by 896 captures changed only in the damage card or line.
Next Mission opened TORONTO1. A separate process loaded its offline
quicksave and moved toward Breach. The stage remained active and the
distance decreased from 124.72 to 118.52 world units.

The Training completion confirms the debrief path. The extraction
route still needs a collision check. In one stationary replay near
the stairs the player stayed grounded but descended from 53.271 to
50.899 over 1.744 seconds. The local collision query returned no
triangles and a 70-unit downward ray found no floor. The session
fallback retained vertical velocity while marking the player grounded.
This run does not establish a supported walkway to extraction.

### Training recovery after a fall

A longer idle replay lost 60.14 units of height in 44.224 seconds while
reporting ground contact. A survey around the old stairs route found
a gap in both the collision data and the displayed terrain. The mounted
tree and independent level load both contained 7,058 triangles. The
earlier completion crossed this gap and cannot verify normal traversal.

Empty local queries now preserve gravity in a mounted level. A jump
requires contact, the query includes downward travel, and a bound on
fall speed prevents extreme saved velocities skipping the floor.
Standalone sessions with no geometry keep their flat movement model.

When the entire player has fallen below the collision bounds, a level
with a supported start can return the player there. This is a native
recovery policy. The camera uses the level start direction. Both a
legacy airborne save and a replay of the jump sequence returned to
supported ground. A new quicksave reloaded in a separate process with
mask 23, 100 health, 20 armor and 5/110 ammunition. The player could
move again. The subsequent west passage run reached the native trigger
on supported ground.

### Guard range across floors

On the first Carthage street the marker at a doorway read 6 m while
the guard was 17.95 units above the agent. The horizontal separation
was 5.88 units. The Enhanced HUD now shows 19 m, the rounded straight
line between their collider centers. The marker includes an up or down
arrow at a vertical separation of six units or more. This threshold
keeps small steps and ordinary jumps from adding a direction cue.
The existing screen-edge chevron still shows bearing. This is a PC
navigation aid and does not estimate walking distance or visibility.

Guard selection, the radar, zone distances and VanillaDisc retain
their existing behavior. Nine matched street captures preserved all
logged gameplay samples. The same-floor and VanillaDisc control frames
were pixel-identical. A change of target at the same rounded 54 m
cleared the elevation cue. A new process restored 22 living guards,
ten hits from ten shots, 92 armor and 20/120 ammunition.

### Mounted mission labels and guard fire

The first three campaign codes resolve directly in the mounted front-end
localization table. The first code names a mission in Carthage. The
pause screen, mission rows, briefing labels and debrief now prefer
printable mounted titles when available. Existing identifiers are still
used for selection and save records. Standalone views keep fallback
labels. Long names use the actual space before the status tag and can
replace the redundant sector and code text in the debrief.

An isolated first campaign run reached the second stage with 24 live
guards and reloaded the slot. A clear shot from a nearby guard took
eight armor points. The obstruction check used a separate synthetic
fixture. A low wall allowed vision over the top while intercepting the
muzzle ray. The ray now stops the tracer at the wall and blocks damage
without requiring an explicit cover action. A second guard can still
hit without changing the first guard’s displayed shot.

### Training extraction on landing

Replaying the saved fall with lateral input exposed a second defect.
The agent received credit for extraction while descending at 28.24
units per second above a gap. Both local trigger checks now require
ground contact for extraction. Infiltration and other local objectives
keep their existing rules. Shared objective imports and restoration of
completed missions use their existing paths.

A cover snap can cross a ledge after physics. When a snap moves a
grounded player, the controller checks support again at the destination
with a fresh collision query. Tests cover empty space, a floor one unit
below the snap, entering the zone during a jump, landing and replay.

A continuous sequence of walking and jumping from the Intel Relay slot
went west through the lower passage and past the sandbags. At 77,920 ms
the player was inside the zone and airborne with three objectives.
At 77,968 ms the player landed with 1.600 units of floor clearance at
the collider center. The mask advanced from 23 to 31 and the debrief
showed rank A, four objectives and one bonus. A fresh process reopened
the completed slot and started TORONTO1 with the same agent.

The landing is about 28 units below the marker and within the existing
32-unit vertical allowance. No trigger, map surface or mission target
moved. This verifies a path through the native level. The intended
console route and objective geometry remain unverified.

### Spacing between guards in the lower yard

Two pursuing guards converged against a barrier. Their centers started
13.86 world units apart. In the earlier Training run the distance fell
below 0.05. The guard controller collided with the environment but
ignored the other guard.

Uncovered grounded guards now check their proposed horizontal movement
against living grounded neighbours in roster order. Their required
spacing is twice the 1.6-unit movement radius. Existing overlaps can
clear over multiple steps at walking speed. A guard assigned to cover
keeps its existing cover movement. The correction runs through the same
terrain controller and requires nearby floor support, headroom and a
clear path. A second check rejects a wall slide or neighbour correction
that would create or deepen another overlap. The calculation stores
nothing new in a checkpoint. A confined group can still stop if no
safe step is available.

In 51 paired samples from the approach and turn, minimum spacing rose
from 0.045 to 3.200 units. A separate seven-sample replay of the
previously overlapping save also maintained at least 3.200 units. The
nearest guard in that replay changed, as did target selection. Across
all 58 pairs the player inputs, position, ammo, armor, health and the
other seven guard traces matched. One pre-contact airborne sample was
identical on both builds. From the side, the two guards could be
targeted and defeated separately with five hits each.

The revised build passed 18 selected Release tests, six isolated
installation checks including GPU smoke and checkpoint replay on all
18 mounted levels. These are native movement checks only. Console
crowd handling and full mission completion remain unverified.

### Incoming rifle fire

The mission step identifies the first firing guard alongside the existing
simulation muzzle. That index travels with the incoming tracer until the
first validated draw list. The renderer projects the tip of that guard's
submitted primary rifle and checks both the path to the tip and the path
onward to the original endpoint. A wall, missing tip, sidearm or omitted
draw leaves the simulation position in place. The index is transient and
does not change the save format. Multiple guard shots in a single step
still produce one representative incoming tracer.

The first visible hallway tracer and flash started within 0.001 pixel of
the projected tip. One frame later the guard had moved, leaving a 2.40
pixel gap in the matched capture, down from 53.25. The beam stayed fixed
in world space as the guard kept moving. When both sides fired, the
player retained the shared flash. Seventy paired samples across four
Training sequences matched on all recorded gameplay fields.

Moving aim now selects a named upright stride with complete joint tracks.
The tests reject a crouch, a backward jog and incomplete or duplicate
tracks. The Release checks covered 18 selected tests, six isolated install
checks with GPU smoke and checkpoint replay on all 18 mounted levels.

### Mounted guard poses

A Training guard played a backward combat jog while aiming in place,
then switched to a casual walk while its shot was still visible. All
three Training model variants had selected an interaction for idle and
a jog for aiming. These were the first matching words in the catalog.

The loader now prefers distinct validated gameplay actions before
filling duplicate roles. Named actors stay within eight clips. Only
the player gets the player role table and additional strides. The
generic selector also recognizes firing and shoulder poses so that
a pistol shot can win over a rifle combat clip for a sidearm.

When a guard steps forward while maintaining aim, it uses a separate
moving aim bucket. On the recognized 21-joint hierarchy, the walking
clip drives the legs and the selected combat clip drives the upper
body. Other rigs fall back to walking. The existing four GPU pose slots
per model still apply, so overflow can share poses. Cover, reload and
downed poses retain their respective handling.

The matched hallway run kept all 20 recorded gameplay samples unchanged.
At 1280 by 896 the rifle tip moved from row 499 to row 404 in the first
firing capture. The walking layer changed the moving frames and left
the stationary control frame pixel-identical. The observed walking clip
had complete tracks for the 21-joint rig. Other skeletons and sparse
animation sets still need separate coverage. These checks do not
establish console animation timing.

### Guard pursuit and close-camera fire

In the Training replay a guard with clear sight, no cover assignment
and a last-seen target stayed about 79 units away for 6.144 seconds.
It was already chasing. The previous movement rule told it to hold aim
even where its weapon could never fire.

An uncovered guard now keeps the initial alert pause, then pursues the
last-seen position if outside weapon range. Within 28 units it can
stop for suppressive fire. Between shots it closes to the 24-unit
direct-hit range. Inside that range it holds its position. These checks
use 3D distance. Cover orders retain priority. The existing line of
sight, weapon timing and damage rules still decide whether a shot hits.
This is a native gameplay decision. Original console timings remain
unverified.

The follow camera already hides the local weapon when forced against
a wall. Each mounted tracer now records its shooter. The shared flash
records its owner separately because a guard can fire while the player's
flash is active. When the camera hides the weapon, the renderer also
omits the player's flash sprite and tracer mesh. Light on the surrounding
scene, incoming fire, hit feedback and the shot simulation remain active.

Three paired Training encounters matched on player position, aim, ammo,
hits, target health and selection across 53 samples. The hallway frame
with two simultaneous shots kept the incoming beam only. Five player
shots each at the window and in the hall no longer drew detached beams
or flash sprites. The 16 open-camera frames remained pixel-identical.
All 18 mounted levels matched checkpoint replay, with 17 disc UI screens
checked and no image dump requested.

In the repeated 6.144-second test the guard paused at 27.86 units, then
closed to 23.64 during cooldown. The player kept 76 armor until the
guard was in direct-hit range and ended with 52. The same inputs and
checkpoint previously left the guard at 79.47 units. The revised build
passed 18 selected Release tests and six isolated installation checks,
including GPU smoke.

### Target indicators and cover

In Training the nearest living guard was 44.55 units away and cover
intersected the line to the guard after 1.67 units. The old indicator
showed a lock through the wall. Turning away from another guard and
pressing target again could select that guard behind the player.

The mounted runtime now checks the first reachable guard along the
assisted shot direction each step while target is held. The indicator
uses the muzzle, camera convergence when available, weapon range and
collision checks shared with firing. It also requires a guard within
45 units in 3D and a clear follow-camera view of the torso when the
camera supplies a sight point. The check runs after the world advances.
It does not steer the shot or predict spread, recoil or guard movement.

Three pairs of local Training replays matched on all recorded simulation
fields except the lock index across 44 samples. Seven wall samples and
ten turning samples changed selection. Eight pairs changed pixels, all
within the lock display. The centered sequence of five shots, defeat,
quickload and reacquisition matched pixel for pixel across 16 samples.
Walking around the barrier exposed the recovered sixth guard at 21.88
units. Five hits cleared the lock and moved the objective to the next
guard. Seven guards remained in the isolated save.

Release passed 17 selected tests and six isolated install checks including
GPU smoke. After extra coverage for invalid aim, camera obstruction,
weapon range and read-only selection, the three focused suites passed
again. These checks cover native behavior only. Console targeting rules
and full mission completion remain unverified.

### Stairway camera clearance

At a lower mall landing a side wall reduced the shoulder-to-eye arm
to 1.11 units. The player was correctly suppressed at that distance
but stayed hidden through most of a turn. Free look now tries a compact
view 3.6 units behind and 1.85 units to the left of the player when
a side wall would otherwise hide the actor. The alternate view must
clear both physics and visual geometry. Aiming, the pre-shot sight
calculation, cover peeking and spawn evaluation retain their old paths.

At the same ten input samples on the landing, projected player visibility
rose from one to nine. The fully blocked and open control angles were
unchanged. A follow-up smoothing pass (`ResolveSmoothedOppositeShoulder` in
`mounted_camera_geometry.h` plus `opposite_shoulder_blend` on
`NonSandboxTacticalRuntime`) adds arm hysteresis (`+0.65` units) and bounded
per-tick blending (`dt * 8.0`) while revalidating physical collision,
render-only visual geometry, `[base_eye, candidate]` segment clearance, and
6-axis `0.55`-unit near-plane clearance on every tick. Zero-step render calls
(`MountedFollowCamera`) evaluate read-only at the stored blend without
advancing state, and aiming, cover peeking, pre-shot sight calculation
(`for_sight=true`), checkpoint restore, fall recovery, and spawn selection
bypass or reset the blend unchanged. After fixing two blocking review items
(zero-step read-only monotonicity and return-segment clearance) plus a
test-pillar triangle slope, independent read-only review returned PASS and
Release verified `omega_mounted_camera_tests`, `omega_textured_level_scene_tests`,
seven additional Release runtime/gameplay/GPU tests, and 18/18 mounted
checkpoint replays (`mission_checkpoint_disc_tests`, `17/17` disc UI screens,
`0` errors). No claim of matching original camera timing is made.

The dark opening beside the mall storefront is separate. Disabling alpha
cutout, disabling foreground fading and submitting all environment batches
did not cover the sampled region. With the sky removed, the clear color
was visible. Correcting the diagnostic's horizontal projection for the
mounted view confirmed rays through that region missed both geometry
indices. Direct read-only inspection of `TORONTO1/DATA.POP` and `DATA.HOG`
established that all `374/374` `TER:` cells complete their VIF walks with zero
unknown commands or early stops, `INL:` maps 1:1 to `TER:` (`p1=ordinal`,
`p2=zone`), and the `26/27/5/6` `+FLT_MAX/-FLT_MAX` sentinel batches in cells
`68`, `101`, `212`, and `232` hold only zero-area 3-vertex dummy padding.
Those four mall cells genuinely terminate at `y = -131.02` with no southern
`TER:` neighbor, while `DATA.POP` `GOB:` (`364` placed instances) and
`OBJECTS.HOG` (`60` archives, including `GLASS_PathMall.vum`, `Door_pmallA/B`,
and `GLASS_PathMallFrontA/B/C/E`) are not yet decoded or rendered and
per-zone `p2` visibility culling is not yet implemented. No geometry was
invented.

Pass 2 (2026-12-21, read-only ISO audit across all 18 retail levels, zero
embedded assets) fully specified all three binary grammars with zero remaining
bytes:
- `OBJECTS.HOG`: `551/551` nested `.hog` archives across 18 levels (`1,592`
  `.vum`, `1,592` `.col`, `2,466` `.tdx`; `TORONTO1` = `60` nested `.hog` ->
  `165` `.vum`, `392` `.tdx`).
- `DATA.POP` `GOB:`: `18/18` levels, `3,631/3,631` records, `0` bytes
  remaining using a strict zero-scan parser (`u32 kind` in `1..6`, `u32 lid`,
  `u32 oid`, null-term ASCII `name1` 4-byte aligned, optional `name2` on
  scripted elevators, `0xFFFFFF00` separator with optional 4-byte zero pad,
  `float[12]` transform, `u32 link_count` + `(lid, ref)` pairs, `u32 extra_count`
  + `(lid, oid)` pairs, `kind in {2,3}` `u32 anim_flags` in `0..3` with
  2-float speed pair + `u32 kf_count` + `kf_count * 28` bytes (`pos[3]` +
  `quat[4]`), and `kind==3` `u32 attached_count` + `(lid, oid)` pairs).
- `DATA.POP` `ACL:`: `18/18` levels, `3,514` entries, `0` bytes remaining
  (`u32 word_count` = `2 * pair_count`, followed by `word_count` `u32` words
  encoding `(lid, visible_p2)` PVS pairs keyed 1:1 to `INL: p2` zone IDs,
  supplying the underground-vs-street culling table for `TORONTO1` `A69`).

Pass 2 also relinked scratch probes against `dfbc2b1`, climbed Carthage
(`TORONTO1`) from `mall-fire-six-b-20261221-040352` (`z = -48.58`) up both
mall escalator flights to the street-level glass doors
(`esc-up-two-20261221-0431`, `(-531.09, -202.56, -1.00)`, `floor 1`, clear
`block = -1` sightline to surface Guard `#20` as it crossed the doorway,
40/40 hits, 8 defeated, 16 living, 100 HP, 44 armor, 20/90 ammo), cold-load
verified `esc-up-two-20261221-0431` in `esc-street-verified-20261221-0433`
(`elapsed 69840 ms`, `floor 1`, `savedmask 1`, `block = 46.29` as `#20`
patrolled past the doorframe), and verified `dfbc2b1` Release
(`openomega.exe` `7,504,384` B, `#203 openomega_windows_portable_package_contract`
`5.89 s`, `verify_clean_machine_release.py --install-tree ... --with-gpu-smoke`
`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`, plus 19 additional Release
unit/GPU tests passing `8/8` in `6.06 s` and `11/11` + `2` skipped in `4.49 s`).

### Short patrols and lower floors

In Carthage, five guards on eight-unit routes each reversed direction
600 times in 600 simulation steps. Each endpoint used a four-unit arrival
radius. Both endpoints could count as reached near the midpoint.

Routine patrols now limit arrival to one eighth of the horizontal leg,
up to the prior four-unit radius. Near the route the patrol speed allows
at least a second to travel between the arrival areas. This is a native
timing choice. Pursuit and cover movement retain their existing speeds.

With the same checkpoint and 600 steps of 16 ms, those five guards each
reversed ten times. A separate storefront check matched 17 fixed-camera
samples by mission time and player position. The guard covered a span
of 5.664 units along the patrol axis, up from 0.384. The camera sometimes
suppressed the local actor at close range during the stairway descent.
A dark gap beside the storefront needs further visual investigation.

Guards in a level with collision now retain gravity through empty local
queries. Players and guards share the bounded fall speed and extended
downward query. An ordinary live guard with a verified patrol start can
recover when its entire collider passes below the world. Previously
repaired starts retain their earlier recovery checks. Synthetic tests
cover short and long patrol replay, a lower landing, a fast restored fall
and recovery without healing. The mounted patrol sample did not show
suspended guards.

### Keeping patrols on the level

The first floor search starts three units above the authored NPC position.
Two Training guards started below the deck and fell while still counting
toward NEUTRALIZE. An empty local collision query then marked them grounded
without cancelling the downward velocity. A synthetic buried-start case
reproduced the missed floor before the change.

The ordinary floor search still wins. Only a miss on a short patrol can
use a higher deck. The new start needs headroom, walkable support around
the collider and a midpoint on the same level as the endpoint. If the
patrol starts just off a ledge, a supported point up to a quarter of the
way along the route, capped at four units, can replace the start. This
fallback needs an independently grounded endpoint at the authored height.

The mounted world remembers which starts it repaired. A living guard on
one of those routes can recover to its supported start during play or
checkpoint restoration if the entire collider is below that floor and
there is no walkable landing below. This resets movement and releases
stale cover. It preserves health, weapon timers, alert state and the
remaining objective count. The save format is unchanged.

A local idle replay of 1,800 steps at 16 ms each after startup compared
57 guards. The two affected guards per level stayed over supported floors.
The other 51 guards had matching sampled positions and movement state.
The values below are guard centre heights in local world coordinates.

| Level | Guard IDs | Before at final step | After at final step |
| --- | --- | --- | --- |
| Training | 5, 6 | -693.63, -544.45 | 25.28, 25.32 |
| MINSK | 11, 12 | -1705.25, -784.47 | -13.26, -6.65 |
| TORONTO1 | 21, 24 | -407.22, -509.77 | 2.44, 6.49 |

Isolated Training slots with tactical payload versions 1, 2 and 3
recovered guards 5 and 6. One five-hit replay switched to guard 6 at
80 m with eight survivors. All nine guards matched between F7 and
reopening at three equal mission timestamps. The earlier 118 m result
below describes the route before patrol recovery. Full mission completion
and navigation on other levels remain unverified.

### Tracking a guard in the enhanced HUD

The Training waypoint covered a guard's head when the player panned past
a crate. A fixed-distance horizontal sweep recorded a 305-pixel vertical
change at 1280 by 896 between adjacent turns. The position of the player
and the 22.3-unit target remained constant.

The objective query now supplies the top of the selected guard's standing
or crouched hit volume. The enhanced HUD projects that height with the same
camera, leaves space for the distance label, and releases the player
clearance gradually as the target passes a shoulder. The edge chevron
retains its original anchor and bearing even if the label moves. At a steep
upward tilt the label fades to the lower edge when the guard leaves view.
Trigger positions and the classic HUD keep their previous layout.

The horizontal sweep's maximum vertical movement while turning fell to
48 pixels, including the screen edges. This measures one PC replay. The
nominal hit volume does not track individual animated vertices.

A finer tilt on the same guard exposed a 431-pixel switch between the
raised marker and its lower cue. The enhanced HUD now fades out the
diamond and distance, then fades them in at the other anchor. A complete
transition takes 128 ms of mission time. The direction chevron stays
solid while the distance briefly fades from view. The transition can
reverse and it settles at a single position even if the camera stops.
A new target or a mission clock rewind starts at the current anchor.
The timing is a native presentation choice.

A local replay matched the gameplay traces across 33 fine and 22 coarse
tilt samples. The reticle and the tips of the arrows were unchanged.
All 27 horizontal-pan images and nine classic HUD images matched the
earlier build byte for byte.

### Nearest guards on crowded radar

A MINSK walk had 24 living guards and 16 radar slots. The original list
showed a guard 371.5 units away while missing the nearest guard at 71.9.
That guard was still absent when it passed 9.1 units from the player.

Mounted play reserves space for co-op peers and selects the nearest living
guards in three dimensions, matching the objective distance calculation
used for target selection. Earlier spawns win ties. Retained guards draw
in their previous order, preserving the first bearing of each group.
Uncollected pickups fill remaining slots.

The enhanced display insets each numbered badge after grouping. The orange
objective diamond tries two positions farther inward on the same bearing
if the usual location conflicts with a marker. The directional wedge stays
fixed. If all three positions are busy the diamond keeps its normal radius.
The classic display keeps its existing marker layout.

### Shots at close cover

A six-unit hit sphere could reach through a wall. In the opposite case,
the muzzle could lie inside the sphere and the exit point could fall
behind the wall, shielding an exposed guard. The shared hit resolver now
uses the point of closest approach when the muzzle is inside a forward
target. Mounted play also checks the line from the muzzle to the selected
hit volume centre. If the level blocks that segment, the resolver skips the guard
and considers the next candidate. Review also identified an oblique wall
case in the shared triangle-based resolver used by the sandbox. Both
the impact point and the target centre must have a clear line of sight.

In the controlled shot test, a wall at x=4 protected the targets at x=9
and x=11. The exposed target at x=3 took 22 damage. With the wall removed
all three took 22 damage. A second test put a hidden guard at x=8 and a
visible one at x=3. Only the visible guard took damage. The mounted check
does not model hits on individual exposed limbs.

### Manual aimed fire

Seven unlocked Training shots from the same PC checkpoint produced five
hits with the six-unit sphere. One shot aimed at the crate beside the
guard reduced health from 100 to 77. The extended shot line passed 3.82
units from the torso centre. The corresponding pre-fire frames matched
pixel for pixel after the change. The centred shot still took 23 HP.
All six other shots missed, including the crate shot.

Offline follow-camera shots with a valid forward sight point and no
target action use an upright capsule. Its radius is the movement collider
radius of 1.6. Its height is the actor reference height of 5.26, scaled by
0.68 while hiding in cover. Peeking restores standing height. The shot
intersects a sphere on the capsule axis at the height of entry into its
cylinder, clamped to the rounded ends. The cover test checks the actual
shot segment in three dimensions before exempting an exposed upper-cap
hit from cover mitigation. These are native approximations. The original
console hit volumes and aim tolerance remain unverified.

Target lock, hip fire and shots without a valid sight point retain the
broader sphere. A separate offset shot retained its previous result with
lock, aim plus lock and hip fire. The shared resolver measures the lateral
offset directly to avoid losing precision when subtracting squared ranges.
A local deterministic sweep compared 12,000 unobstructed standing-guard
shots against the minimum distance from the ray segment to the capsule
axis. Four borderline cases differed before that precision change and
none differed afterward.

### Mounted rifle fire

The simulation still chooses the shot endpoint. The player rifle now
uses the posed weapon's tip for the flash, point light and start of
the tracer. A pending beam follows its shot through compaction. Once a
camera update succeeds the origin stays fixed. Missing geometry, a
slot change, a hit behind the barrel or intervening cover retains the
original shot segment. NPC beams do not acquire the player's origin.

The mounted unit cube now spans the segment exactly. Its previous scale
assumed the sandbox projectile's 0.45 half-extent and extended the beam
by 5.56 percent of the shot length at each end. The mounted beam width
of 0.04 units and flash scale of 0.39 are presentation choices based on
local captures. Original effect dimensions remain unverified.

At 1280 by 896 the two Toronto shots and the clear Training shot had
flash offsets of about 105 to 115 pixels before the change. The flash,
point light and tracer start now project within 0.001 pixels of the
rifle tip on those shots. In the second Training shot the direct path
from the tip encountered cover after 0.145 of 0.617 units. The original
origin remained in use. All four endpoints matched the simulation
within 0.001 projected pixels, with identical visual segment endpoints
across builds. All 20 non-firing images matched byte for byte.

### Mounted single-player free aim

When the player holds aim in the follow camera, the center ray supplies
a sight point on the nearest level surface or at the camera query limit.
The muzzle direction is computed after movement, using the active stance.
Spread, weapon range, nearer cover, NPC intersection and damage still use
the player ray. Behind-player or degenerate sight points keep the input
direction. Hip fire, preset cameras and live multiplayer keep their earlier
directions. Target indication does not steer the shot to an NPC.

In the Training replay, the two camera-center rays and the player rays to
those targets reached the same walls without intervening cover. The old
unspread rays from the player were over a world unit to one side. At 1280
by 896, projecting both builds' wall contacts with the same pre-kick
camera reduced the gaps from 136.3 and 186.4 pixels to 4.2 and 3.6.
The captured frames include recoil. Their gaps went from 150.2 and
187.9 pixels to 29.2 and 32.0. Two crouched frames measured 14.8 and 19.0.

Toronto reached the 25.4-unit visual cap before the wall. Its visible
endpoints projected closer to center at trigger time, but about three
pixels farther away in the firing frames. These endpoints cannot establish
actual impact locations. All 20 non-firing captures matched byte for byte.
The two Training shots with V reproduced the right-button endpoints and
all twelve images matched. The hip-fire control retained the original
shot endpoints. These are native checks, not console parity evidence.

### Standing aim visibility

In Training the agent's right sleeve covered the aiming point at the
side wall. At 1.648 seconds in the replay, hiding the 15 body parts
changed all thirteen pixels within two pixels of the center at 1280
by 896. The same test kept the weapon and environment visible and
removed the HUD on both measurement passes.

After the torso turns, swivel the upper arm and forearm around the
shoulder-to-wrist axis toward gravity. Limit that motion to 0.58 radians
and blend it with standing rifle aim. Only the mounted local player
with the validated arm hierarchy and supported primary weapon opts in.
The wrist keeps its original transform, including the weapon orientation.

The closest body pixel in the failing frame moved from zero to 34 pixels
away. All 16 Training and 16 Toronto samples kept the center clear. The
paired camera and wrist transforms matched and the images without the
body were pixel-identical. The muzzle and ground trace also matched
across the twenty wall-contact samples. The hand still comes within
four pixels of the center at the far wall. This check covers the center
of the reticle, and does not certify visibility across its entire width.

### Rifle support hand

Three auxiliary viewpoints of the same submitted pose showed lateral
misalignment when standing and a gap below the fore-end when crouched.
For eligible wrist-local primary meshes, intersect the fore-end once
at upload. Use the underside and lateral center to guide the support
palm in the trigger wrist's coordinates. This is an inferred contact
point for the known 21-joint arm chains. Keep the weapon attachment,
trigger hand and original root normalization intact. Reject unreachable
poses and fade the correction across animation transitions.

At 0.32 seconds in both rifle poses for both starting presets in Training
and Toronto, all eight trigger-wrist matrices matched the uncorrected
evaluation exactly. The mean position of strongly weighted support-hand
vertices reached the inferred cross section within 0.001 local units.
The four Toronto pistol views matched the prior screenshots byte for
byte. This does not establish finger contact or prevent all clipping.
Shared vertices use weighted pose corrections after skinning.

### Crouched support wrist and stance label

Side views of the crouched rifle showed the fingers pointing along the
barrel despite the palm reaching its target. Both measured 21-joint
player rigs end at the wrists. A crouched rifle pose now turns the
support hand across the fore-end, preserving finger spacing. The elbow
solver compensates for the arc of the palm and retains a partial shift
when the full correction would overextend the arm. The trigger hand
continues to drive the weapon.

The local evaluation sampled 41 blend weights from each of five clips
into crouched aim, for both starting presets in Toronto and Training.
All 820 samples preserved the trigger-wrist transform. Four temporary
losses of an already active elbow solution in an intermediate build
were absent in the final sweep. The largest step in the magnitude of
the wrist correction fell from 1.81 to 0.45 radians. This does not
measure every animation time or guarantee continuous finger contact.

At 640 by 448 the stance label now sits beside the weapon cluster at
x=404 instead of over the hands at x=320. It stays below the reload
bar and above the objective and caption areas. Smaller surfaces keep
the previous centered placement.

### Native callsign entry

Accepting Name previously left the editor unchanged. The native overlay
uses the current menu texture and an independent draft. A rejected
composition keeps the last published draft. Keyboard, primary gamepad
and mouse entry consume the modal input frame, including confirmation
and cancellation. Keyboard input follows physical US key positions.
The accepted character set is narrower than the existing 24-byte
printable ASCII save field. No on-disc text, profile name or slot format
changes. This is a native input design, without a console keyboard claim.

A confirmed name supplies the initial PC slot label and the agent name.
The callsign follows successful deployment, slot loads, later checkpoint
writes and the command center. A profile or character confirmation clears
the slot override. Empty drafts preserve generated labels. Slot allocation
and the existing slot-zero quicksave policy are unchanged.

Seven targeted Release checks passed. In a separate mounted walkthrough
with a temporary database, one process edited the name with controller,
keyboard and mouse, then deployed with F4. A second process reopened the
slot, checked the callsign, loaded the checkpoint and wrote a differently
labeled checkpoint with the same agent name. Additional captures exercised
both legend modes and high contrast at the character limit.

### Create Agent shoulder actions

Default LB and RB previously advanced body and head globally even when
the active row was Gender or Name. Use the remapped press edges for the
published selection. Apply an edit when the current row remains published
or after an animated frame is accepted. A rejected update retains the
previous choice. LB reverses the native Randomize sequence. That is an
OpenOmega convention. The original sequence has not been established.

A virtual controller exercised five synthetic rows, held and simultaneous
inputs, navigation, activation, a remapped shoulder, refused publication,
recovery and Back. The checks ran with both legend settings. A separate
mounted walkthrough used seven captures in each mode and checked that
the selected pair matched the loaded turntable model after each action.
No save was made. The detailed appearance submenus and name editor were still open at this stage.

### Controller focus in Create Agent

The unadapted preview highlighted a label but submitted several unbound
bracket and shoulder groups near Randomize. The bound Gender group was
projected outside the left edge. For a nonempty controller selection,
draw marker leaves in a bracket group relative to its own visible, enabled
button. Place the group at the same GUI rectangle center as the text,
preserving horizontal binding scale and child animation. Do not synthesize
a second marker for a child that has its own widget claim. Standalone
legend graphics and other screens keep the existing transform path.
An empty selection still allows the original diagnostic visual walk.

At animation ticks 5 and 30, the local 640 by 448 compositor rendered
all five focus choices in both modes. In the list area the differences
between modes stayed on the selected row, clear of the left edge.
In 1280 by 896 captures of both starting presets, controller corrections
stayed inside the Gender and Randomize area. Four keyboard captures
matched the earlier build byte for byte. These results concern focus
indicators only. Original submenu behavior and precise opacity are open.

### Create Agent framing

The original no-save views show standing figures roughly 70 to 73 percent
of the screen height. The earlier native preview was about 53 percent and
compressed horizontally. The new preview fits the evaluated pose to a
640 by 448 menu canvas, with an axis at x=448, top clearance below the
selector and a lower limit of y=404. A single focal length keeps the axes
at the same scale. The grab region now extends to y=408, exclusive, to
include the feet. The initial angle faces slightly toward screen right.

For each displayed vertex, the vertical extremes occur at its nearest
and farthest depths during yaw. The horizontal limit is the tangent to
the outermost swept circle. Compute the fit on upload and retain it for
the life of that fixed pose. A future animated preview would need bounds
over time. The fit does not reproduce the small height difference between
the two original figures or establish exact console camera parameters.

Local 1280 by 896 comparisons used matching frames 5, 150, 295 and 440
for both presets. The opening views now span about 71 percent vertically.
The eight angle pairs, two alternate faces and ten shared models changed
only in the preview region. Fixed-step MINSK, TRAINING and TORONTO1
gameplay captures were byte-identical before and after. The rotation
test covers 360 angles for each of three synthetic poses.

### Hair transparency on creation presets

A hard 0.5 alpha cutoff exposed isolated patches of scalp. A rear
orthographic probe of the first bind pose found the hair surface in
front of the scalp for all 4,936 overlapping samples in the measured
crown area. Of those, 1,167 sampled alpha from 64 through 127 after
expansion. These are nearest samples in a diagnostic projection. They
do not establish the original game's sampler or blending policy.

Mark a dedicated hair texture only after validating the complete creation
manifest, matching the mesh and material family and excluding shared
slots or multiple declarations. Preserve that choice during pose changes.
Use straight alpha on that group after the depth-writing surfaces, with
the ordinary cutout policy on the face, clothing and unmatched materials.
The turntable backdrop keeps its separate override. In the initial and
updated sandbox and normal gameplay, defer blended actor groups until
after opaque actors and props and order them far to near by projected
actor origin. Individual transparent triangles and separately submitted
environment and effect passes are not depth sorted together.

The synthetic scene places the hair first in the input and an NPC behind
the player. It checks the resulting player and turntable draw order and
resource release. The mounted comparison checks that changing the face
keeps the same dedicated hair slot and texture for both bodies. At
1280×896, frame 5 of 6 with fixed steps, changed pixels stayed within
the head region in MINSK, TORONTO1 and TRAINING. Both creation previews
also changed only in the head region. Color and lighting remain uncalibrated.

### Handheld placement

The earlier preview transform rotated each long axis to +Y, recentered
the mesh and assumed a pivot 18% from the rear. On the starting bodies,
the rigid right hand instead extends along local +X from the animated
wrist. Preserve the original positions and normals for standalone meshes
with an exact rig name and compatible bounds. Scale the local basis by
the actor's native height divided by its largest bind extent, leaving
the animated translation alone. The sandbox already cancels its extra
world scale. Scale ratios outside 0.5 through 2 use unity. Other item
orientations keep the old preview transform.

In a local bind-pose check, 52 of 54 selected slots across 18 levels met
the bounds and rig criteria. For each eligible slot, average the nearest
item-vertex distance over hand vertices with at least 95% weight on the
right wrist, in wrist coordinates. The average across slots fell from
0.1762 to 0.0920 on the first starting body and from 0.1669 to 0.0762
on the second. All eligible comparisons improved. Repeated slots count
separately. This is a proximity heuristic. It cannot prove exact finger
contact, pose accuracy or original rig semantics.

In 1280×896 enhanced PC fixed-step comparisons at frame 5 of 6, changes
were confined to the right-hand region in MINSK and TRAINING (1,008
pixels each) and TORONTO1 (1,363 pixels). Normal gameplay showed the
grip between the fingers on both starting bodies. The first body's
patchy hair was still visible at this stage.

### Held item material lookup

Some manifests have a different name from the mesh and rig they bind.
The earlier reader skipped those material references. The new fallback
applies only after slot selection, only to an untextured standalone mesh
with an exact rig match. Matching declarations must agree on one texture
stem. The loader checks that exact name under the existing level and shared
precedence, decode limits and opacity rules. It skips conflicting declarations
and does not guess from similar names. Already bound models and multipart
rendering retain their previous behavior.

The opt-in `actor_bundle_disc_tests` check now requires all three previews
on each mounted level to have textures and a UV array matching the vertex
count. In a local in-memory comparison across 18 levels, the number bound
rose from 0 of 54 to 54 of 54. Model identity, slot order, geometry,
classification, normals and UVs stayed identical. Each new material yielded
a grayscale range of at least 10 among opaque nearest-sampled vertex UVs.
Repeated appearances count separately.

Enhanced PC fixed-step screenshots at 1280×896, frame 5 of 6, changed 618
pixels in MINSK, 426 in TORONTO1 and 618 in TRAINING. Changes were confined
to the held item in each frame. At this stage the MINSK normal-play view still showed the
grip displaced from the hand. The comparison does not establish the source
game's exact filtering, placement or material choice for ambiguous names.

### Create Agent PC controls

PC-adapted creation screens suppress the controller icons and animated
brackets that overlapped keyboard captions and the Randomize row. The
original prompt mode remains available. Horizontal input rotates without
changing the selected row. The existing local preview input upgrade runs
before the first SDL pump. The base table is unchanged. SDL event checks
exercise E on the first frame, body and head changes, row selection and
F4 deployment into the next free slot of a synthetic save database.
Accepting the Gender row now switches the two native creation presets.
It preserves the numeric head choice within each preset's own material
group. Other models have no recorded preset association, so this action
starts at the first preset. This is a native input convention.

In four 1280×896 Release captures the actor region was unchanged. With
`graphics.pc_adapted_text=false` the before and after controller frames
matched pixel for pixel. The original controller layout has its prior
limitations, including the shoulder icons over the second row.

### Create Agent pose and transparency

The turntable now requests the unique front-end idle for a creation preset.
It rotates the model in the first frame of that pose. It does not advance
the skeletal animation. Missing, ambiguous or undecodable idle data uses
the prior clip selection. Ordinary gameplay still requests gameplay clips.
Synthetic tests distinguish clips of the same name by duration.

The preview uses a 0.50 cutout threshold on actor draws. Its precomposited
backdrop explicitly disables this threshold. On both presets, a 1280×896
frame-five comparison with the preceding build confined all changes to the
character area. The first face now looks clean-shaven and the arms rest
beside the body. Switching the first two face choices changed no pixels
from row 300 downward. Exact lighting and animation parity remain open.

### New Agent appearance isolation

After successful navigation from the title into Create Agent, begin with
the native default selection. A refused screen change leaves the previous
selection intact. Repainting the editor preserves edits, Back restores the
selection held before entry, and successful deployment keeps the chosen
appearance. That navigation change alone preserved the previous default and save format.
The Debug `omega_app_retail_presentation_smoke` and
`omega_textured_level_scene_tests` checks cover these transitions.

An isolated MINSK catalog check examined the training-labelled shared
model and nine complete-height body assemblies without qualifying heads.
The former wore a vest and pale trousers. The nine assemblies produced
five distinct rear frames. None established the no-card Create Agent
outfit. Temporary diagnostic indices are unrelated to saved selection
numbers. The diagnostic routing was removed before the normal build.

### Automatic appearance selection

**Original disc check, 2026-12-20.** PCSX2 v2.7.485 booted the mounted disc
with a separate data directory, both card slots disabled and no save state.
Choosing Yes at the missing-card prompt continued offline. Load Agent was
disabled. New Agent opened on the first gender preset, with an uncovered
head, dark long-sleeved shirt, belt and strapped gray-brown trousers. The
second preset showed similar clothes. On that preset, Body offered Body Shape
and Skin Tone, while Head offered Face, Face Shape, Hairstyle, Hair Color,
Eye Color and Makeup. No clothing selector was visible in those menus. This
observation does not establish later unlocks or the content mapping. Both
the private memory-card and save-state directories were empty after exit.

**Native control check.** Nine isolated MINSK captures kept camera, yaw,
position and simulation steps fixed within each sequence. Changing the
zero-based pair from `0:2` to `0:3` changed 12,258 RGB pixels at rows 430
and below in 1280×896 output. The coat and sleeves changed visibly. A menu
selection number therefore cannot certify independent geometry. The initial
white outfit was still present at this stage, before front-end resolution.

**Shoulder correction.** At the same camera and fixed step, the earlier
`0:2` to `0:3` comparison had 7,203 pixels at rows 430 and below with an
absolute change over 30 in any 8-bit color channel. The revised comparison
had 40. Scaling can still vary with the assembled head. Rear views alone
cannot establish identical faces. A temporary 180-degree model rotation
showed the `1:0` to `1:1` and `1:1` to `1:2` differences confined to
the face. The temporary rotation is absent from normal builds. Repeated
head bindings caused by retained seams were removed in `12ccb3e`. The front
diagnostic and the pixel counts above describe that build.

**Numeric head compatibility.** The original selector used mesh names,
including blended seams, to order saved choices. The current selector uses
that order relative to each body's original head and keeps the first
occurrence of each distinct binding. Additional materials use repeat
positions first and then extend the list. Positions that repeated a choice
or wrapped around the list can change. A candidate that fails assembly can
still fall back to another head. No save file conversion is needed.

The synthetic catalog places two new materials before a distinct face and
checks both a body whose rotation crosses the end of the list and a body
without its own head. The separate app restart test compares the saved
selection and live triangle count. That count alone cannot identify a face.
Both Debug tests passed. Nine Release fixed-step MINSK captures matched
their requested and loaded selections. Seven matched the previous frames
pixel for pixel, including all three head-zero samples. Only `0:2` and
`0:3` changed relative to `12ccb3e`. In the current pair, 627 pixels met
the same row and channel thresholds. The coat and sleeves remained visually
consistent with a slight shift in silhouette. The different pair of heads
limits comparison with the intermediate measurement.

Twelve fixed-step MINSK captures at head zero produced 12 different frames.
Selection `11:0` had a visible gap from boots to torso with approximately 48%
of vertical extent uncovered in a 64-band measurement. Its texture bindings
were present. The automatic selector now skips full-body candidates with at
least five consecutive empty bands out of 16 in the standing mesh. This is
a diagnostic heuristic for major gaps. It cannot detect every seam, a single
missing limb or a mismatched garment. Explicit named lookups remain unchanged.

Both `native-level` and `native-play` showed a complete alternative model
at `11:0` after the change. This is fallback selection, not a repair of the
original model. The `0:0` fixed-step PNG remained byte-identical. The opt-in
actor test independently checks the 12 head-zero choices on one mounted level
by merging triangle height intervals. The normal default-bundle check still
runs on every available level.

## Failures

| Date | Item | What failed | Status |
| --- | --- | --- | --- |
| 2026-12-20 | Directional movement | Forward-only cycle for reverse and lateral travel. The first build hit C2678 on a const span. Low RAM stopped a rebuild and a later cmd invocation exceeded the input limit. | Made the local span assignable, waited for headroom, shortened PATH for the process and built serially. Release and isolated install passed. Review requested transition coverage. Added and passed phase, blocked and missing-direction cases. |
| 2026-12-20 | Strafe framing | A moving foot changes the model bounds and shifts the rendered shoulder and grip despite a steady aim pose. | Centered on the root horizontally and preserved the floor. Confirmed on 16 samples. |
| 2026-12-20 | Close-range aiming | A diagonal camera shows the muzzle going into the ambulance during the wall slide. | Fixed the sampled rifle intersection and truncated the visual shot at the resolved impact. Other poses and edge cases remain open. |
| 2026-12-20 | Shoulder check | Review caught an incorrect parent for joint 13. The first build fixed the tracer but reproduced the full barrel overlap. | Shared the player hierarchy check and tested the accepted and rejected shoulder paths. Re-review passed. |
| 2026-12-20 | Crouch near a curb | A second replay placed the lowered barrel by the knee and pavement. Ten barrel rays clear the collision mesh, but the tip is partly obscured in the diagonal view. | Replaced downward pitch with horizontal torso rotation. Verified tip heights relative to the feet and local ground. No general knee collision solver is implied. |
| 2026-12-20 | Raised rifle trial | Pitching upward cleared the floor but put the stock through the agent’s head. | Rejected after checking gameplay and diagonal views. |
| 2026-12-20 | Head-on crouch transition | At a forced perpendicular heading the first crouch frame had a minimum barrel margin of -0.0128 units. Seven of twenty frames lacked ten valid walkable-ground samples. | Resolved on the recorded approach. Rim and tilt handling kept all sampled gaps nonnegative. Probing from above the curb yielded all 200 ground measurements. |
| 2026-12-20 | Standing rifle sightline | Training body pixels obscured the center near the side wall. A memory stop prevented the first build. | Rebuilt serially after memory recovered. The baseline check reproduced the overlap and the revised build passed at unchanged camera and wrist transforms. |
| 2026-12-20 | Curb comparison baseline | A strict comparison against the older pre-strafe trace differed at touch and slide. | Both differences matched the immediate pre-elbow wrist, bore, scale and floor readings at those positions. Shot records and eight crouched views stayed identical. |
| 2026-12-20 | Local capture report | An encoding mismatch dropped draw counts from the comparison caption. | Resolved by loading the template as UTF-8 and checking each caption. |
| 2026-12-21 | Target lock | Training showed red brackets through a solid wall. Reacquisition could even select a guard behind the camera. | Resolved in the mounted PC runtime. A shared shot trace and a camera visibility check replaced the sticky nearest-guard selection. Matched replays verified release and reacquisition. |
| 2026-12-21 | Stairway view | The player vanished against a diagonal side wall. Free RAM below 2 GB stopped the first final build attempt. Follow-up smoothing review flagged two blocking items (zero-step render evaluation advancing blend non-monotonically; omitted `[base_eye, blended]` segment check on return ramp) and one sloping test-pillar triangle in `mounted_camera_tests.cpp`. | Verified a clear opposite shoulder and retained suppression at the blocked angle, then added clearance-revalidated hysteresis and per-tick smoothing. Resolved all review findings with dedicated regression tests; independent read-only review returned PASS, Release `omega_mounted_camera_tests`, `omega_textured_level_scene_tests`, 7 core/GPU suites, and `mission_checkpoint_disc_tests` (18/18 replays, 17/17 disc UI) passed. |
| 2026-12-21 | Storefront | A dark gap persisted in the lower mall. Initial sample rays used the wrong horizontal orientation. | Diagnosed (ready for Pass 3 clean-room decoder/renderer implementation). Pass 1 verified 374/374 `TER:` VIF walks complete cleanly, cells 68/101/212/232 end at `y=-131.02` with no south `TER:` neighbor. Pass 2 fully specified all three binary grammars across all 18/18 retail levels with 0 bytes remaining: `OBJECTS.HOG` (`551/551` nested `.hog`, `1,592` `.vum`, `1,592` `.col`, `2,466` `.tdx`), `GOB:` (`3,631/3,631` records zero-scan), and `ACL:` (`3,514` PVS entries = `u32 word_count` + `(lid, visible_p2)` pairs keyed to `INL: p2`). |
| 2026-12-21 | Patrol turns | Guards reversed on every step. A diagnostic reused a local variable name and the first test observer was in sight range. | Renamed the local and moved the observer out of range. Ten failing assertions passed after the movement correction. Confirmed the result in the mounted mall. |
| 2026-12-21 | Patrol verification | The lower route search used a height limit that excluded the mall. The first install folder already existed. | Expanded the diagnostic range, replayed both flights on foot and ran the six installation checks in a fresh folder. |
| 2026-12-21 | Guard range | A guard upstairs appeared only 6 m away. The first build treated the numeric roster ID as optional. | Corrected the ID check. Rebuilt the app and verified projected range, high contrast and unchanged controls. |
| 2026-12-21 | Street traversal | The local route search could not reach the upstairs guard directly from the doorway. | Open. The side street provided access to another guard. A search limit does not prove the upstairs target is unreachable. |
| 2026-12-21 | Campaign labels | Internal codes appeared as names. Several long names clipped during the first display pass. | Looked up titles in the mounted table. Checked the revised pause, list and debrief captures. |
| 2026-12-21 | Guard fire | The first fixture used the wrong position type. The corrected fixture reproduced armor damage through a low wall. | Tested blocked and clear shots, including two shooters on the same step. |
| 2026-12-21 | Campaign route | A Training-only height cutoff rejected the first campaign start in the local route probe. | Revised the diagnostic relative to the current start and replayed the approach through movement inputs. |
| 2026-12-21 | Training extraction | An unsupported fall completed the mission. The initial check missed a snap over a lower floor. Walk-only search stopped at a barrier. | Rechecked controller contact after moved cover snaps and required grounded extraction. Replayed both the failed shortcut and the lower passage with jumps. |
| 2026-12-21 | Mounted fall | Seven checkpoint checks and four flat-session checks failed on the old controller. Initial review found false jump contact and possible tunneling on extreme falls. The first recovery faced a wall. | Validated contact and bounded fall speed. Rechecked saved falls at -125 and -1000. Used the refined spawn and camera direction. Verified a fresh reload and movement. |
| 2026-12-21 | Training survey | The opaque-only visual sample contained zero faces. | Rechecked all material types against the collision grid and confirmed the gap. No surfaces were added. |
| 2026-12-21 | Debrief damage | One Training slot showed 88 HP in Enhanced and 88% in VanillaDisc. The first local comparison used the wrong next-mission frame index. | Corrected both labels and checked the 128-point case. Regenerated the comparison with the captured frame and verified all seven views. |
| 2026-12-21 | Release rebuild | Missing Ninja dependency records triggered recompilation. LNK1104 reported the content service object missing during the first library link. | Built the library serially after the object finished, then linked the remaining targets with two jobs. The dependency audit found 1,117 object records and zero foreign dependencies. The original record loss remains unexplained. |
| 2026-12-21 | Training stairs | Empty local collision results coincided with a grounded agent descending at 1.36 units per second while idle. | Idle drift fixed. The former route relied on false ground contact. A later run reached the zone through the west passage. |
| 2026-12-21 | Offline debrief | The time was presented as a new campaign record and medals overlapped. Review found the Vanilla compositor still supplied a fallback time. | Corrected both presentations. The mounted slot was reopened in a separate process. |
| 2026-12-21 | Extraction verification | The walk-only search stopped at the stairs. The old probe rejected a completed mission’s frozen timer. A redundant 626-step rebuild was stopped. MSVC initially treated an object as source. | Used normal jumps, checked the frozen timer on reload and passed the renderer object directly to the linker. The subsequent Release rebuild verified the final Vanilla change. |
| 2026-12-21 | Yard overlap | Stationary overlap failed on a floor and in the empty diagnostic scene. The first correction moved a middle guard into a previously clear neighbour. | Resolved. A final swept contact check fixed the three-guard regression. Wall, ledge, long-step, separate-deck, defeated-guard and checkpoint tests also passed. |
| 2026-12-21 | Shoulder occlusion | The player can obscure the projected guard in the narrow yard. Lock brackets appear over the player’s shoulder. | Open. Compare the guard projection with the visible local player mesh while preserving the aiming direction. |
| 2026-12-21 | Shared guard model | The idle two-guard probe did not trigger moving aim. The second guard remained about 80 units away. | Resolved with one alerting shot. Two same-model guards used distinct walking and stationary aim slots on consecutive frames. |
| 2026-12-21 | Incoming fire checks | The first comparison sampled a moving rifle 32 ms after the beam appeared. MSVC also rejected the scout fixture point type. | Captured every frame at emission, then verified the frozen world origin. Passed an explicit coordinate array to the patrol setup. |
| 2026-12-21 | Guard shot origin | The guard holds the rifle up but the incoming tracer can still start below the barrel. | Resolved. The rendered regression failed before the fix. The first visible flash and beam now match the posed muzzle within 0.001 pixel in the hallway. |
| 2026-12-21 | Pose diagnostics | Memory preflight deferred the first probe. | Resolved. The probe and builds ran serially after memory recovered. |
| 2026-12-21 | Guard firing pose | In the hallway the guard lowers its weapon while a just-fired tracer still extends toward the player. | Resolved for the Training rifle guard. Three new assertions failed before the fix. The first candidate lacked a stride for moving aim. Review caught it and the revised implementation separates moving and stationary aim. |
| 2026-12-21 | Engagement verification | MSVC rejected a test coordinate type (C2664) and a moved camera flag fell out of scope (C2065). Listing CTest cases in a read-only shell could not open its temporary log. | Resolved. Initialized the array explicitly, shared the camera flag across draw passes, and ran CTest with writable build logs. |
| 2026-12-21 | Training window | At the opening opposite the sixth guard the muzzle flash appears without a visible weapon. | Resolved. The new close-camera draw-list regression failed on the original renderer. With shooter tracking, the camera hides the local effects and keeps incoming shots. |
| 2026-12-21 | Distant pursuit | An uncovered Training guard held aim at about 79 units with clear sight and idle weapon timers beyond the 28-unit weapon range. | Resolved. Four pursuit checks failed before the fix. A first attempt to close immediately to 24 units broke the existing 26-unit suppressive-fire case. Closing during cooldown passes both suites. |
| 2026-12-20 | Guard tilt | The bottom cue switched abruptly. The first fade could leave two labels when the camera stopped. | A timed single marker fades through the fixed arrow. The held-camera replay settled at both anchors. |
| 2026-12-20 | Training patrols | In a fresh native Training run two guards fell below the collision surface while remaining alive. After 1,800 steps guard 5 was at Z -693.63 and guard 6 at -544.45. Both were marked grounded despite negative vertical velocity. | Fixed on three measured levels. A buried-start regression failed before the repair and passed afterward. Verified Training save versions 1 through 3. |
| 2026-12-20 | Guard waypoint | The distance label obscured the target during a pan. The first fix introduced a 269-pixel change at the left edge and the next placed the diamond over the reticle at steep pitch. | Separated the edge cue from the label and limited the gradual release to lateral movement. The original install folder was occupied, so verification used a fresh directory. |
| 2026-12-20 | Unlocked aimed fire | In Training a shot aimed at the crate beside the guard took 23 HP. The projected tracer line passed 3.82 units from the torso centre. | Fixed for manual follow-camera aim. Four regression assertions reproduced the old issue. Seven angles now yield one centred hit. The duplicate variable in the original measurement probe was fixed before capture. |
| 2026-12-20 | Aimed cover damage | Review and a failing low-cover test caught a head threshold above the new crouched hit area. | Fixed the threshold and height check. Exposed and covered shots deal 22 and 11 damage in the test. A shot above the guard misses. |
| 2026-12-20 | Long-range grazing shots | Four of 12,000 comparisons disagreed near the edge of the hit area. | Resolved with a direct perpendicular offset and a two-target regression at 300 units. |
| 2026-12-20 | Crowded radar | Spawn order excluded the nearest guard. The objective diamond also obscured a numbered badge on the MINSK corner. | Fixed selection and added alternate diamond positions. A completely crowded bearing can still overlap. |
| 2026-12-20 | Near-wall shot | With a wall at x=4 a target at x=9 took 22 damage while one at x=3 took none. Without the wall both took 22. | Fixed. Six controlled shots, the two-guard case and three Release test suites passed. |
| 2026-12-20 | NPC checkpoint continuity | Three guards diverged between F7 and a restart from the same Training checkpoint. | Fixed in mounted v3. Nine NPCs matched at all three replay times. |
| 2026-12-20 | Mounted checkpoint progress | Loading a standalone slot discarded the objective mask. Saving away from the first trigger exposed a Stage 2 to Stage 1 regression. | Fixed for current and legacy mounted graphs. Verified an old save, a new save and a cross-level load. |
| 2026-12-20 | Mounted checkpoint view | F7 kept the intervening look direction. Restarting used the spawn angle. | New checkpoints restore saved yaw and pitch independently of spawn yaw. Older slots never stored the direction. |
| 2026-12-20 | Training camera | An NPC crossed the camera and hid the player at the doorway. | Improved in the matched replay using a foreground fade. The remaining 49 gameplay samples matched byte for byte. |
| 2026-12-20 | Local Training diagnostic | The first capture rejected its stop command after all frames. Low memory delayed the rebuild. | Corrected the command delimiter, waited for memory and rebuilt serially. The replay exited cleanly and verified the slot record. |
| 2026-12-20 | Crouched support wrist | The crouched hand pointed along the rifle. First attempts could drop the wrist turn or elbow shift during transitions. | Improved with independent wrist blending and bounded partial reach. The fingers are rigid and close-ups can still show gaps. |
| 2026-12-20 | Stance text | The CROUCH label covered the hands during aimed fire. | Moved CROUCH and COVER to the right on the standard HUD. Added checks for the center and both corner clusters. |
| 2026-12-20 | Mounted V shortcut | The mounted input upgrade omitted the V binding available in the sandbox. Both replayed shots behaved like hip fire. | Resolved by adding the non-conflicting binding. Both trigger states and endpoints matched aimed fire. |
| 2026-12-20 | Firing-frame threshold | The two standing Training captures still exceeded the local 20-pixel check after recoil. | Measured separately at trigger time and in the firing frame. Pre-kick wall contacts are within five pixels. The post-kick threshold remains unmet. |
| 2026-12-20 | Close-range reticle | Training wall contacts projected 150 and 188 pixels from the fixed aiming dot. The visible tracer length is capped, so distant tracer endpoints alone cannot establish impacts. | Improved for aimed single-player follow shots. The later firing frames retain camera recoil. |
| 2026-12-20 | Mounted shot verification | The local capture check expected both Training shots to change. Only the first differed. | Resolved. A second instrumented replay measured an intervening collision for the other shot and verified the fallback origin, light and beam endpoints. |
| 2026-12-20 | Mounted tracer extent | A unit cube stretched as a smaller projectile overshot each end by 5.56 percent. | Resolved. Measured both cube face centers and retained the sandbox transform. |
| 2026-12-20 | Shot build preflight | Low free memory stopped compilation before it started. | Resolved after RAM recovered. Rebuilt serially with the normal preflight. |
| 2026-12-20 | Mounted muzzle placement | In two rotation samples the flash origin projected about 105 and 115 pixels from the uploaded rifle tip at 1280 by 896. | Resolved for the sampled clear rifle shots. A separate Training replay verified fallback across cover. |
| 2026-12-20 | Camera rotation check | The local budget check expected at least one submitted NPC in each view. The right-facing shot submitted zero. | Investigated separately. Replaying every missing body, weapon and shadow changed zero pixels, including against an empty sky. The positive control changed over 130,000 pixels. |
| 2026-12-20 | Toronto mesh capacity | Six samples reached the 768-command limit with 654 environment commands. Only nine of eleven parts of the ninth NPC were submitted. Two shots had active tracer and flash state but neither mesh appeared in the list. | Resolved on the recorded Toronto and Training routes. All NPCs submitted complete and both shots retained their effects. |
| 2026-12-20 | Light scene draw order | Unconditional environment culling broke 18 scene checks, including small scenes without a visible batch. | Restricted culling to capacity pressure. Original checks and a new saturated-shot test passed. |
| 2026-12-20 | Test inventory | A sandboxed CTest listing could not write its temporary log. | Read the generated test catalog and ran the suite with log access. |
| 2026-12-20 | Strafe height | Ten matched positions per direction over 1.63 cycles gave a mean head height of 3.959 to the right and 4.317 to the left. Head-to-root height was stable. | Resolved for the sampled walk. Matched the gait by speed and checked reflection, reversal, crouch and fallback on the mounted and synthetic rigs. |
| 2026-12-20 | Obstruction turn continuity | Review found a direction flip around the centerline, then a snap when the retained turn ended. | Kept the last uploaded side and bounded the return rate. Added sign-crossing and exit tests. Re-review passed. |
| 2026-12-20 | Close-quarters aim alignment | The rendered barrel turns aside while the simulated shot continues along the aiming direction. | Open. Verify the intended firing behavior before changing shot selection. |
| 2026-12-20 | Walking aim | Upper-only clips left legs fixed. Review found a torso could inherit a replaced hip and a missing optional stride could discard the crouched stance. | Added a full parent check, stationary fallback, separate stride clock and regression cases for both review findings. The reviewer rechecked and passed. |
| 2026-12-20 | Support arm | Review found abrupt correction loss between poses. A measurement build used an obsolete scratch header. The dependency gate caught a content-service include in the solver. | Blend both clip endpoints and test mixed elbow weights. Recompiled the measurement against the current header and verified eight pose samples. Use the runtime pose interface for skinning types. |
| 2026-12-20 | Mounted look | Vertical input was unused. Target zoom worked without mouse steering. | Wired pitch and local mouse look. Verified pitch, tracer elevation, zero-step accumulation and focus release. |
| 2026-12-20 | Standing and aim clips | Stationary targeting looked sideways with the rifle lowered. The first matching combat clip was a backward jog. | Corrected player role reservations and checked 13 Toronto gameplay views, including aim release. |
| 2026-12-20 | Pose coverage | Initial review caught moving aim and specific reloads being overridden. A synthetic archive borrowed temporary filenames and lost its role clips. | Added competing-action tests and stable fixture names. The reviewer rechecked selection and the corrected content suite passed. |
| 2026-12-20 | Mounted waypoint | The marker covered the agent at spawn and while walking. Its label crossed the radar after turning. An initial test command had a malformed filter. The dependency gate rejected a spatial mesh include, so the pose bounds now use a local pair of points. | Added pose clearance, lower-edge label placement and same-frame projection. Nine Release checks passed. Corrected the filter and reran all three affected suites with the turn and visibility assertions. |
| 2026-12-20 | Training opening | Facing a wall, W moved backward relative to the view. The first short-arm trial hid the actor. Four hallway checks failed with a visual-only fixture and unbound turning. | Shared the actor visibility limit, added physical camera clearance to the fixture and wired J/L in mounted play. |
| 2026-12-20 | New agent destination | Alphabetical start, title fallback after valid load, and a review finding that keyboard Next used a different order from mouse Next. | Added starting choice, guarded standalone simulation and one training exit rule. Rechecked both routes across process restarts. |
| 2026-12-20 | Agent name | Name had no action. First overlay kept inactive footer prompts visible. The temporary restart harness used an invalid database key limit. The dependency gate caught SDL importing the editor. Moved only input events into the SDL interface. | Added modal entry, replaced hints while open and verified clicks. Retested the restart with the supported campaign key limit. Seven Release tests passed. |
| 2026-12-20 | Create Agent shoulder actions | The old mapping failed 14 checks in a stateful virtual-pad sequence starting with RB on Gender. Subsequent assertions inherited the wrong selection. | Route remapped edges through the focused control. Six Release checks passed, including both gameplay suites. Expanded controller and menu smoke checks passed again. |
| 2026-12-20 | Creation controller focus | Unbound markers overlapped Randomize and active markers fell off-screen. | Use the selected button center and skip unused templates. Six Release checks passed, with the three compositor checks repeated after adding invalid-coordinate and hidden-child coverage. |
| 2026-12-20 | Create Agent framing | Fixed framing undersized the actor. Comparing different animation frames initially included changes across the backdrop. | Fit the rotated pose and compare matching frame numbers from the earlier install. All 20 pairs stayed inside the drag region. |
| 2026-12-20 | Hair transparency | Hard cutout exposed scalp. Review caught that a later opaque actor could overwrite blended hair even after reordering the model's own groups. | Defer hair across the live actor and prop interval. The ordering helper matched stable reference order on 87,381 synthetic sequences. Targeted recheck passed. |
| 2026-12-20 | Grip alignment | Preview centering moved the grip across the wrist. The first distance probe assumed a common axis and the initial captures used variable timing. | Repeated with the runtime eligibility check and fixed steps. Preserved wrist coordinates for 52 eligible slots. Six targeted Release checks passed. |
| 2026-12-20 | Held item texture | Two synthetic assertions failed. One fixture was below the ten-record minimum and used disallowed dotted part names. Corrected it and verified both declarations independently and together. The old resolver missed 54 unambiguous mounted references. | Resolve exact agreed bindings after selection. All six targeted Release checks passed after correction. The comparison reports 54 textured previews with no slot or geometry changes. |
| 2026-12-20 | Creation preset toggle | A synthetic character-flow test failed because the Gender row had no handler. | Added a two-preset cycle and SDL Enter checks for both directions. |
| 2026-12-20 | Startup bindings | Two empty-manifest checks failed because adding four keyboard bindings at startup changed the 26-binding, 9-action base table. | Removed the startup additions. The original assertions and all nine Release checks passed, including SDL F4 deployment and slot metadata. |
| 2026-12-20 | Creation legends | The PC menu drew shoulder icons behind captions and advertised E for Save. The first icon cleanup left the animated brackets over Randomize. | Filter the bracket and button art in PC creation only. Bind and show F4 for deployment, with E reserved for body selection. |
| 2026-12-20 | Legend checks | The first layout probe used the wrong MSVC runtime. Review found the new test outside an unbraced group condition. | Matched the Release static runtime and braced both PC-label checks. |
| 2026-12-20 | Preview diagnostic | MSVC rejected the initial temporary environment lookup with C4996. Overlapping patch context rejected the first correction. | Combined the hunks and used a checked lookup for the trial. Removed diagnostic switches before the production build. |
| 2026-12-20 | Preview layers | A gameplay pose produced a leaning preview. Disabling alpha cutout made transparent regions look like a beard. A scene-wide threshold removed much of the menu, and the neutral bind pose spread both arms. | Use the front-end idle and exempt the opaque backdrop from actor cutout. Verified both preset screenshots. |
| 2026-12-20 | Face rotation | The previous selector routed all alternate heads to the shared outfit catalog. Initial test build stopped before compilation at 1.2 GiB free RAM. | After memory recovered, Debug core and mounted actor tests passed. All 24 choices across the two creation presets kept their respective model, UVs, normals and range bindings while changing only the selected face material. |
| 2026-12-20 | Front-end preset | The first lookup assumed a loose skeleton and still selected the white coat. | Kept the loose manifest requirement and accepted its matching archived rig. Both presets rendered in Release. Debug core, textured-scene and actor checks passed. |
| 2026-12-20 | New Agent selection | Two synthetic navigation assertions failed. A previous selection entered New Agent unchanged and an abandoned edit persisted after Back. | Save the previous selection only when navigation succeeds, restore it on cancellation and clear the snapshot on deployment. The same navigation and deployment tests passed. |
| 2026-12-20 | SKM scale | Two dedicated decoder assertions failed with the previous divisor. The first core-only run did not include that test. Review flagged that endpoint frequency alone could not verify retail units. | Ran the dedicated test, compared real bound renders and separated raw endpoint counts from normalized spans. The scale remains an inference. |
| 2026-12-20 | UV trial | After the diagnostic source change was reversed, preflight stopped the normal Release rebuild at 1.8 GiB free RAM. | Waited for RAM recovery, rebuilt with the normal scale and verified the fixed-step default frame against the earlier build. |
| 2026-12-20 | Sandbox actor fallback | The untextured pose draw assertion failed with the HUD atlas bound. The textured control passed. | Both draw paths now leave an unresolved actor material unbound. The standard Debug sandbox suite passed with the new checks and the existing procedural palette tests. |
| 2026-12-20 | Release install check | For `b9787ac`, passing the CMake install prefix to the clean-machine verifier found no executable and ran zero checks. | Passed the versioned directory containing the executable to `--install-tree`. All six cases passed, including GPU smoke. This checks an unpacked install, without verifying a ZIP digest. |
| 2026-12-20 | Numeric head order | Inserting a material before a distinct face broke five checks on `12ccb3e`. An additional wraparound test initially compared texture indices local to two different actors. | Preserved the first occurrence of each original choice. The wraparound check now compares the resolved synthetic texture. Debug core passed and the mounted actor check loaded 18 of 18 levels. |
| 2026-12-20 | Neck seam | Three synthetic checks failed when one shoulder vertex followed the head. The first weighting experiment removed a doubled sleeve but collapsed the observed 1:0, 1:1 and 1:2 images. Review also found a risk of reclassifying one-piece models as headless. | The revised rule preserves catalog signatures and keeps the original grouping unless a separate head meets the height gate. Reviewed, Debug core and ISO bundle checks passed after memory recovered from a preflight stop. A rear-only comparison was inconclusive under the hood. With the revised binding key and a temporary front view, 1:0, 1:1 and 1:2 differ within the face only. The diagnostic rotation was removed. |
| 2026-12-20 | Original-disc verification | Short button presses did not reliably advance the missing-card screen. A stale window binding failed after restarting the emulator. | Rebound to the live window, used temporary controller toggles, chose offline play, verified both previews and exited without a save. |
| 2026-12-20 | Selection diagnostics | Two new assertions failed before the diagnostic fields were added. A disconnected automatic choice also passed the old full-body checks. | Debug scene and ISO tests passed. Both Release capture modes confirmed selection `11:0` and visual review showed a complete fallback. All 635 Python tests passed. |
| 2026-12-20 | Agent slot integrity | Seven synthetic assertions failed on the prior build. A full catalog overwrote slot zero, a rejected same-level checkpoint changed the appearance, an unavailable appearance was silently ignored and a rejected cold launch retained a scene. | Initial fix passed the textured scene suite. Slot selection now precedes deployment. Checkpoints are validated against the destination before publishing the scene. |
| 2026-12-20 | Loaded appearance | Review caught stale geometry after same-scene creation and a summary-only switch publishing before binding. RAM preflight stopped the expanded regression build before compilation. | Follow-up changes track the selection on the live mesh and stage the destination first. Review passed. The expanded textured scene suite passed in Debug and Release with a corrupt catalog, consecutive deployments on the same level, and a menu round trip. Eight related Debug tests also passed. |
| 2026-12-20 | Test environment | The restricted Python run could not create worktree fixtures and reported 67 errors, one failure and one skip. | Resolved by running with worktree access. All 631 tests passed. |
| 2026-12-20 | Material range lookup | The synthetic pose replacement lost slot zero when only a standalone texture existed. | Reproduced one failing assertion before the fix. The sandbox, mesh and textured scene tests passed afterward. |
| 2026-12-20 | Material coverage | Review found the first check rejected a valid constant UV material. The combined test filter also omitted the separately named disc test. | UV span and area are measurements only. Added positive and negative controls, ran the disc test directly and obtained a review pass. |
| 2026-12-20 | Build and review | Long PATH exceeded cmd limits. Review caught a missing test forwarder and absent CI execution for the texture smoke. | Resolved with a process-local PATH, restored helper, explicit Windows GPU step and contract assertion. Independent follow-up review passed. |
| 2026-12-20 | GPU readback | The 4×4 probe retained a preceding headless fence. | Reproduced before the wait. Four Debug GPU smokes passed after it. No pixel corruption inferred. |
| 2026-12-20 | Input | Focus loss followed by queued key and pointer events restored held controls and masked the next key edge. | Reproduced in default mode. Release and Debug input tests passed with same-pump suppression. |
| 2026-12-20 | Radar | Crowded rim markers overlapped. First iteration left adjacent count badges touching. | Fixed with spacing and highest-alert color in enhanced mode. Verified by synthetic tests and repeated captures. |
| 2026-12-20 | Automation | Missing requested summaries, inherited opt-in, empty package smoke results and flat reference images could go undetected. An initial environment test checked after its mock ended. | Fixed the test scope and added negative coverage. All 631 Python tests passed. |
| 2026-12-20 | P-06 | Initial browser verification was blocked. The native white outfit differs from both Create Agent recordings. | Video verified in Zen. The front-end preset correction resolved the starting coat mismatch. |
| 2026-12-17 | P-01 | Codex turn stopped on the OpenAI usage limit before the disc comparison ran | handed to Claude session; open |
| 2026-12-17 | suite | Debug `omega_app_preview_options_smoke` fails 5 checks (title Options navigation, Enter/Escape/F2), alone and under load; `omega_core_tests` passes with the P-01 diff | diagnosed: not a code regression. The test's visible SDL window takes real OS mouse motion, which hover-selects button 0 (`omega_app.cpp` hover on idle frames, since c956fe0). Passes with a still cursor, fails 5/5 checks with the cursor nudged. Fixed on branch `fix/options-smoke-os-pointer-events` (`2e321b5`), reviewed PASS and merged into `ag/native-compat-parity` (`f05fb7d`), plus `CheckBoundaryAfterMovie` (`--preview`) guarded against armed-skip OS clicks; `#130` 2/2 PASS (10.68 s / 10.58 s) and `#131` 2/2 PASS (8.52 s / 8.51 s) |
| 2026-12-17 | suite | Full Debug run at -j 8 with ~2.3 GB free RAM: 9 tests timed out (all pass alone); #130 timed out once alone at 15 s (12.0 s before the fix, 12.5 s after) | resolved: `#130` measured solo 15.13 s TIMEOUT / 15.08 s TIMEOUT / 13.70 s PASS (16 sequential `OmegaApp` startups), `#134` measured solo 51.66 s–53.78 s vs 60 s, `#138` measured solo 3.20 s vs 5 s; 7 non-serial `-j 8` timeouts diagnosed as NTFS `FlushFileBuffers` lockstep contention (`#29` 0.28 s solo, `#128` 0.12 s solo). Added `RESOURCE_LOCK fs_persistence` on 12 persistence/FS-heavy tests, `RUN_SERIAL TRUE` on 4 SDL/app tests (`omega_sdl_audio_tests`, `omega_sdl_audio_mix_stream_tests`, `omega_sdl_input_tests`, `openomega_process_contract`), and raised measured timeouts (`#130/#131` 15->45 s, `#134/#135` 60->120 s, `#138` 5->15 s). Full Debug CTest `-j 8`: 100% tests passed out of 181 (180 passed, 0 failed, 0 timeouts, 1 opt-in disc test skipped) in 156.52 s |
| 2026-12-17 | P-02 | Initial P-02 Debug `omega_3d_sandbox_app_tests` hit `STATUS_STACK_OVERFLOW` (`0xC00000FD`) inside `TestWave18AtmosphereBriefingAndCombatFeel` -> `BuildSandbox3DScenePresentation` on 1 MiB Windows stack (passed on 8 MiB scratch copy, which also surfaced 2 synthetic-fixture ordering errors in the new two-level ISO test) | fixed: outlined `IndexLevelAudioForInspector` and `AdoptLevelAudioIndex` in `omega_app.cpp` and corrected two-level synthetic ISO clips/order in `CheckAudioPreviewAcrossLevelSwitch`; re-verified PASS at default 1 MiB stack (53.78 s) |
| 2026-12-17 | P-06 | Initial P-06 build hit MSVC C3535/C2398 on mixed-type initializer list in `ska_container_descriptor_tests.cpp:153`; independent review flagged BLOCKING complementary-suppression gap in `model_structure_disc_tests.cpp` (`containers=` total allowed subtracting printed counts to recover `<32` `skas=suppressed`) | fixed: explicit `std::array<std::size_t, 2>` and complementary suppression (`containers=suppressed` whenever any family cohort is suppressed); reviewer PASS and re-verified on unset, ISO, and folder |
| 2026-12-17 | P-04 | Initial `omega_textured_level_scene_tests` crashed (`0xC0000005`) due to overlapping `app` and `retail_app` SDL lifetimes; independent review flagged BLOCKING missing `DeveloperDiagnostics` gate on pool widening/`TryAdoptTexturedLevelScene`; synthetic cell 55 landed on `(0,0,0)` VUM sentinel (`79/80` cells) | fixed: scoped `app` before `retail_app`, gated all 3 non-sandbox textured entry points on `DeveloperDiagnostics`, shifted synthetic grid origin to `(-22,-22)`; reviewer PASS and `#136` PASS (3.33 s) + `#134` PASS (72.66 s) |
| 2026-12-17 | P-14 | Independent review flagged BLOCKING unsigned `>= 0U` tautology (`-Werror=type-limits`) in `sdl_input_service.cpp:95`; initial `omega_sdl_input_tests` failed 2 test-side checks (`RightShoulder` moved to `OtherPage`, empty binding table in new fixture) | fixed: added `static_assert(kMinGamepadDeadzonePercent == 0U)` and dropped tautological check; updated `sdl_input_service_tests.cpp`; reviewer PASS and all 10/10 targets PASS |
| 2026-12-17 | P-13 | Initial Debug build hit 2 `LevelDetailsData` designator typos in `omega_textured_level_scene_tests.cpp`; independent review flagged BLOCKING `--modes` vs repeatable `--mode` flag mismatch in `tools/verify_clean_machine_release.py`; straight-ahead shot in new caption test hit NPC 0 (`SFX:HIT` instead of `SFX:FIRE`) | fixed: corrected field names, switched to repeatable `--mode` with parser-backed unit test, tested both `SFX:HIT` and turned-away `SFX:FIRE`; reviewer PASS, 9/9 Debug PASS, Release portable contract + clean-machine `--with-gpu-smoke` PASS |
| 2026-12-17 | P-07/P-09/P-11 | Initial Wave 7 build hit duplicate `InputBindingCounts` in `omega_textured_level_scene_tests.cpp`; review flagged 3 BLOCKING items (OOM GPU leaks after upload, `Space -> Jump` silently dropped, mounted test expecting old `26/9`) + non-clamped `SelectNextBriefingScene` in test; `omega_app_capture_smoke` hit `TIMEOUT 20` (19.92–20.09 s, passed direct 38.38 s) | fixed: pre-allocated strings before GPU upload with rollback guards, erased `Space -> kDebugFireAction` before tactical bindings, failed closed on `!resolved_slot`, updated test assertions and `SelectPreviousBriefingScene()`, raised `omega_app_capture_smoke` `TIMEOUT 20 -> 60`; reviewer PASS and all 6/6 targets PASS |
| 2026-12-17 | P-12 | Initial Wave 8 build hit 2 identifier typos in `omega_app.cpp`, 1 test accessor typo, and `C4244` in `sdl_input_service_tests.cpp`; independent review flagged BLOCKING hardcoded loopback client bind breaking LAN `DirectConnect` + modifier chord guard; initial `omega_mp_lobby_app_tests` passed `sandbox_3d=true` under `RetailRequired` | fixed: moved `TickPcMpLobby` after `elapsed`, fixed `C4244` and test accessor/`sandbox_3d=false`, switched `Connect` bind to `IsLoopback() ? Loopback : Any`, blocked Ctrl/Alt/Gui chords in `LobbyTextEdit`; reviewer PASS and all 8/8 targets PASS |
| 2026-12-17 | P-13 / CI | Full Python tooling sweep (`unittest discover -s tools/tests`, 613 tests) caught `test_ci_timeout_contract.py` expecting 5 `run_launcher_case` calls (570 s max < 600 s timeout) after P-13 added 3 isolated accessibility/input-profile cases (8 calls, 600 s max) | fixed: raised `openomega_windows_portable_package_contract` `TIMEOUT 600 -> 630` (preserving 30 s headroom below the 1800 s CI watchdog) and synced `test_ci_timeout_contract.py` to 8/600/630; 613/613 tooling tests PASS |
| 2026-12-17 | Hardening | Initial `omega_asset_metadata_verify_tree_tests` (#102) failed on synthetic `SKM` and `SKL` generators (`qwords < kMinimumQwordCount=4`, `records < kMinimumRecordCount=10`) | fixed: updated synthetic `SKM`/`SKL` builders in `native/tests/asset_metadata_verify_tree_tests.cpp`; `#102` PASS (0.05 s) |
| 2026-12-17 | P-03 / P-05 | Local PCSX2 `.01.p2s` and `.resume.p2s` savestates were created with PCSX2 v2.0.2 and rejected by current PCSX2-Omega build; initial `omega_sdl_gpu_mesh_smoke` (#133) failed teardown check (`MeshPoolIsEmpty` assumes `slot_capacity == 1`, test used 5); reviewer flagged 2 BLOCKING Python items (ctypes zstd tail-drain/truncation loop in `gs_dump_inspect.py` and missing `--out` symlink/reparse guard in `compare_pcsx2_frame_parity.py`) | resolved: extracted hardware GS evidence from existing local PCSX2 `.gs.zst` captures (3 Carthage gameplay + 2 front-end); fixed `#133` explicit 5-slot teardown check (PASS 2.81 s); fixed zstd tail-drain/truncation + `--out` ancestor guards with unit tests (`13/13` OK); reviewer PASS |
| 2026-12-18 | P-03 / P-05 / P-08 / P-10 | Initial Wave 16 `mission_checkpoint_disc_tests` reported `nav_linked_npcs=0` (only 29 of 14,441 retail `NOD:` nodes carry inline adjacency links); live `TORONTO1` vs Carthage PCSX2 comparison exposed provisional `sqrt(v)*0.92+0.14` brightness washout (`luma_mean=60.214` vs GS `12.855`, `bhattacharyya=0.50788`) | fixed: added spatial `[2m,24m)` distinct `NOD:` waypoint fallback (`nav_linked_npcs: 0 -> 209/284` across 18 levels) and calibrated `LiftDiagnosticVertexLightingColor` to hardware linear `[0..255/128]` PS2 GS pass-through (`luma_mean: 60.214 -> 33.469`, `bhattacharyya: 0.50788 -> 0.83282`, 6/6 checks PASS); reviewer PASS |
| 2026-12-18 | Wave 17 SDK | Initial Wave 17 review/build flagged `WriteF32`/`ReadF32` typos in `cooked_asset_container.cpp`, leaf-only symlink check in `compat_diff_commands.cpp`, `.name` vs `.key` in `omega_textured_level_scene_tests.cpp`, `kSandboxReloadCookedAction` vs `kSandboxReloadCookedPackageAction` in `omega_app.cpp`, `maximum_file_bytes` / `string_view` `+` in `compat_diff_commands.cpp`, and missing `using` declarations in `interchange_exporters_tests.cpp` | fixed: resolved all compile and reviewer findings (including full ancestor `symlink_status` + Windows `FILE_ATTRIBUTE_REPARSE_POINT` + `..` rejection with tests and aligned `CookedUiLayoutIR` cache bounds); reviewer PASS and all 11 targets (0 warnings) + 10/10 CTests PASS |
| 2026-12-18 | Wave 19 | Initial Wave 19A review flagged undeclared test helpers & missing `TER:` preamble in `omega_textured_level_scene_tests.cpp`; Wave 19B build hit `C4244` narrowing in `skm_ska_skel_decoder_tests.cpp`, synthetic `w08=56` `w10` mismatch, and 10 empty-name retail `SND:` emitters failing `pop_objects_disc_tests` | fixed: updated synthetic fixtures to `WriteMountedLevel`/`TER:` preamble, added `uint8_t` casts, set `w10=0` for `w08=56`, allowed empty `PopSoundEmitter::name`; reviewer PASS (`#248`, `#253`), all 10 targets + `model_decode_disc_tests` (`errors=0`) + `pop_objects_disc_tests` (`errors=0`) PASS |
| 2026-12-18 | Wave 20 | Initial Wave 20 Part B review/build flagged 4 compile errors (`DiagnosticScenePresentation` forward decl, `model.mesh.uvs`, `OwnedRgba8Texture::rgba8_pixels`, `.cutout_fade` order) + missing RAII GPU rollback guard in `InitializeNonSandboxTacticalRuntime`, synthetic VUM grouped middle-span size (`128 -> 256`), and teardown menu-texture residency assertion; rebuild briefly paused on host `fleet-preflight.ps1` `[STOP]` (`0.5G–1.6G` free RAM under unrelated `29.8G` Python process) | resolved: fixed all 4 compile items, added `IsoActorGpuRollback`, corrected VUM fixture & teardown assertion; once RAM recovered (`[GO]` `9.1G` free), rebuilt with 0 warnings and verified `omega_textured_level_scene_tests` (10.18 s) + `actor_bundle_disc_tests` (18/18 levels, 0 errors) + live `TORONTO1` P-05 (`bhattacharyya=0.854`) PASS |
| 2026-12-18 | Wave 21 | Initial Wave 21 Part B review/build flagged duplicate `OmegaAppTestAccess::ActiveClearColor` in `omega_textured_level_scene_tests.cpp`, and `omega_render_mesh_draw_list_tests` (`#115`) failed zeroed-tail check because `RenderMeshDrawCommand::fog_enabled` defaults to `true` while `memset` zeroes inactive slots to `0x00` | fixed: removed duplicate test helper and updated inactive-slot comparison to `kZeroInactiveCommand` (`fog_enabled=false`) while keeping byte-zero and default-active checks intact; reviewer PASS (`#284`, `#289`, `#293`) and all 8 targets + 7 CTests + `actor_bundle_disc_tests` + `TORONTO1` P-05 PASS |
| 2026-12-18 | Wave 22 | Full final-verification sweep caught (1) `verify_clean_machine_release.py --zip --with-gpu-smoke` timing out once immediately after the Release build (`32.25 s` vs 30 s per-case timeout) and (2) `tools/tests/test_decoder_coverage_contract.py` (`622/623`) flagging unsynced Wave 19 native decoder boundaries for `.bon`, `.skel`, `.ska`, `.skl`, `.skm` | resolved: (1) re-ran `--zip --with-gpu-smoke` alone -> PASS in `2.25 s` (`entries_verified: 11`, `sha256_verified: true`, `gpu_smoke_ok: true`, 6/6 cases) alongside `--install-tree --with-gpu-smoke` PASS in `1.79 s`; (2) synced `analysis/formats/DECODER-COVERAGE.md`, `analysis/formats/dossiers/{catalog.json,INDEX.md,BON.md,SKEL.md}`, and `tools/tests/test_format_dossier_contract.py` (`.bon`/`.skel` -> `structural_envelope_only`, `.ska`/`.skl`/`.skm` -> `passive_descriptor_only` mixed with provisional decoders); full Python suite `Ran 623 tests in 10.240s` OK |
| 2026-12-18 | Wave 23 | Visual screenshot audit exposed tiny curled dark `.SKM` actors (reverse-order padded weights, `kMaxActorParts=8`, pre-skinning AABB, `1.8F` scale, single boot `.TDX`), `BELARUS1` 108/108 `ABE=1` zero-depth white needle streak, neon-green debug trigger slab, and `MEMORY CARD slot 1` PS2 phrasing; Wave 23 review/build caught `clip.name` typo (`#308`), duplicate `MakeTranslucent32Tdx8x8` + synthetic `.SKM` VIF fixture + sandbox `L`/`DEL` keys (`#313`), 2 `omega_app.cpp` compile typos (`#317`), synthetic `.ps2` backup-block/`.` bounds in `#99`, skipped `ReduceFrontEnd` when `PcSaveSlotsPanel` consumed input (`#322`), and `active_checkpoint_mask` desync on Slot 2 load (`#324`) | resolved (`4fbd5c7`): fixed all visual defects, review items, and runtime bugs; reviewer PASS (`#310`, `#315`), all 11 Debug targets (0 warnings), 9/9 CTests + 2/2 Skipped, both disc tests (`parts: 130 -> 219`, `clips: 72 -> 144`, `errors=0`), live `TORONTO1` P-05 6/6 PASS, Python 623/623 OK, and visual before/after screenshots verified `PC SAVE slot 1` + full-size multi-textured actors + zero Z-bleed/green slab |
| 2026-12-18 | Wave 24 | Wave 23 visual QA revealed kneeling archive-first `.SKA` idle clip, 180-deg reversed actor yaw (`-Y` vs `+Y`), and initial Pass A shared `.SKL` selecting a headless modular body; Wave 24 build caught `std::optional<uint32_t>` parent cast at `game_data_service.cpp:5166` (`#336`) | resolved (`eb8c7c9`): added kinematic frame-0 upright FK gate (`height >= 4.4`, `pelvis_z >= 2.5`), `MakeIsoActorYawScaleTransform` (`+Y` forward) at all 6 ISO actor sites, mounted follow-camera polish, and geometric `is_headed_full_body` check (`joint 14` head + torso/arms/feet) skipping headless modular bodies; reviewer PASS (`#334`, `#343`), `actor_bundle_disc_tests` (`parts=252 verts=40248 tris=49068 clips=144 errors=0`), `TORONTO1` P-05 6/6 PASS (`non_black_ratio=0.93962`), full Debug CTest 198/198 PASS, and visual QA confirmed upright forward-facing headed agent across `TORONTO1`/`TOKYO`/`MINSK`/`BELARUS1` |
| 2026-12-18 | Wave 25 | Wave 25 Part B review caught `asset::Float2IR` typo and unconditional shadow release if draw-list refresh failed (`#357`); initial `#144` test asserted live 3D draws while `F2` modal was still open (`#361`); visual QA of `MINSK-enhanced-pc.png` exposed flipped-winding normal ground tint, Narkowicz ACES sRGB dark-toe crush, additive specular/rim glow on contact shadow quads, and `Subtractive` road decals inflated by HDR boost | resolved (`8b45988`): fixed `std::array<float, 2>` UVs, gated shadow GPU release on `draw_list_refreshed`, moved draw assertion after `ESC`, added two-sided `shading_normal` flip, `albedo_gate` + pure-black `{0,0,0,alpha}` contact shadow disc, toe-safe Extended Reinhard Filmic curve, and gated HDR/filmic off `Additive`/`Subtractive` passes (`KeyLightAndFlags.w > 1.5f`); reviewer PASS (`#354`, `#359`), all 11 Debug targets (0 warnings), `omega_sdl_gpu_mesh_smoke` Case 10 PASS (`2.86 s`), `omega_textured_level_scene_tests` PASS (`11.89 s`), `omega_launcher_config_tests` PASS (`0.06 s`), Python 623/623 OK, and side-by-side `PS2 Classic` vs `Enhanced PC` screenshots verified across `TORONTO1`/`TOKYO`/`MINSK`/`BELARUS1` |
| 2026-12-18 | Wave 26 | Initial Wave 26 `#144` test used uniform box glyphs for all non-space characters (`#385`), and visual QA of Wave 26 `retail-frontend-title.png` caught `"Navigate (Arrows)"` touching `"Accept (ENTER)"` + right-edge clipping | resolved (`ce91d9c`): varied synthetic test glyph rows per char (`#386`) and tightened standalone PC key legend labels to `Nav (Keys)`, `OK (ENTER)`, `Use (ENTER)`, `Back (ESC)`, `Save (E)`, `Edit (Q/E)`, `Turn (A/D)` with zero overlap/clipping verified visually across `Title`/`CreateAgent`/`LoadAgent`; reviewer PASS (`#380`, `#383`), full Debug 198/198, Release + portable clean-machine (`--zip` & `--install-tree --with-gpu-smoke`) PASS, `actor_bundle_disc_tests` (`parts=252 verts=40248 tris=49068 clips=144 errors=0`), and Python 623/623 PASS |
| 2026-12-18 | Wave 27 | 4-implementer max-swarm static review caught `DecodeErrorCode::{Truncated,Malformed}` + greedy C++ `\x` hex escapes in Track A (`#412`) and 3 compile errors + `RefreshDiagnosticActorDrawList` wiping non-sandbox HUD strip in Track D (`#414`); initial build caught `SubtitlePriority::Dialogue` (`#418`), `.SUB` HOGs living under `GAMEDATA/FRONTEND` & `ZMEDIA` + 6 real `.SUB` grammar features (UTF-8 BOM, `%` directives, 3-line preamble, 3-digit seconds, inline quoted body, blank-separated multi-line cues, `#420`/`#423`/`#425`), debrief `ENTER` masked by `ReduceFrontEnd`, procedural rifle bumping synthetic 5-mesh sandbox count (`#420`), and visual QA caught untextured `fill_pipeline` sky dome rendering flat white in `MINSK` + rear-facing `CreateAgent` turntable yaw (`#429`) | resolved (`d397383`): all 4 tracks reviewed PASS (`#409`, `#414`, `#416`), all fixes landed (`#413`, `#415`, `#419`, `#421`, `#422`, `#426`, `#430`); `gun_sub_disc_tests` (ISO == folder): `scopes=21 gun_decoded=624 sub_decoded=42 sub_cues=875 errors=0`; `actor_bundle_disc_tests` 18/18 & `mission_checkpoint_disc_tests` 18/18 bit-exact WITH NPC return-fire weapon state; `omega_sdl_gpu_mesh_smoke` Case 11 (`1280x896` HD capture), `omega_screenshot_capture_tests`, `omega_mission_checkpoint_golden_tests`, `omega_tactical_gameplay_session_tests`, `omega_textured_level_scene_tests`, `omega_3d_sandbox_app_tests`, Debug 200/200, Release + portable clean-machine, Python 623/623 all PASS; visual QA verified front-facing 3D `CreateAgent` turntable (yellow goggles/harness on blue spotlight) and `1280x896` HD Enhanced PC (`Broulet Square` signage, twilight `MINSK` sky dome, directional shadows, hand weapon) |
| 2026-12-18 | Wave 28 | 4-implementer max-swarm static review caught 7 BLOCKING items in Track D (`RenderSourceRectQ16`/`RenderTargetRectQ16` mismatch, `mission_graph()` vs objective accessors, `CampaignProgressStore::Load` unwrap, `best_time_milliseconds`, `PlayPcMovie` RetailPreview guard blocking Pause Menu playback, `RefreshDiagnosticActorDrawList` stationary FX gate, and `TestWave28` synthetic `DATA.POP` fixture, `#452`); initial build caught 3 `SwitchSandboxLevel` 1-arg calls (`#457`), `muzzle_flash`/`tracer` GPU allocations bumping `PS2 Classic` exact slot assertions across `#142`/`#144` (`#459`), 1/77 retail `.BNK` with `inner_table_bytes == 4 < 12` (`#461`), and `TestWave27` 3-frame FX decay window (`#463`); visual QA of `1280x896` HD screenshots caught non-sandbox live play stuck on 400m orbital overview camera + sparse/transparent weapon `.SKM` card (`#468`/`#469`), and delta review caught `LevelSceneBounds` member names + `TestNonSandboxPopPointLightsNearestFourAndCamPresetCycling` `z=0` settle offset (`#473`) | resolved (`3243757`): all 4 tracks + visual QA polishes reviewed PASS (`#447`, `#449`, `#455`, `#467`, `#471`, `#475`); all fixes landed (`#454`, `#458`, `#460`, `#462`, `#464`, `#470`, `#474`); `bnk_sound_bank_disc_tests` (UNSET exit 77, ISO == folder): `scopes=21 bnk_decoded=77 adpcm_blocks=2020623 errors=0`; `pop_objects_disc_tests` (`inls=5351`), `actor_bundle_disc_tests` (18/18), and `mission_checkpoint_disc_tests` (18/18 bit-exact with `INL:` cover boxes) all PASS; Debug 202/202, Release + clean-machine, Python 623/623 PASS; visual QA verified non-sandbox over-the-shoulder follow camera and 5-sub-rect Enhanced Tactical HUD at `1280x896` HD |
| 2026-12-18 | Wave 29 | Static review caught 3 BLOCKING items in Track D (`.textured_lighting` arg on `RenderMeshUploadView`, `F3` 3-state toggle affecting `--3d-sandbox`, and `ProjectWorldPointToHud640x448` double-flipping sandbox camera, `#492`) and 1 BLOCKING pixel regression in Track B `pc_controls_view.h` (header gradient & `"OPENOMEGA // IPCA INPUT"` touching disabled `kMovies` box `[216..411) x [12..32)`, `#496`); initial build hit missing `pc_controls_detail` helper symbols referenced by sibling headers (`#501`) and 5 WCAG high-contrast `(0,0)` / `(100,15)` pixel assertions across `pc_pause_menu_view.h`/`pc_controls_view.h`/`pc_mp_lobby_view.h` (`#503`); live screenshot QA spotted missing lower-left stroke on `'8'` in `ipca_ui_theme.h` (`#508`) and `CreateAgent` backdrop quad `alpha_cutout_threshold = 0.25F` discarding dark-blue scanline/icon/spotlight glow pixels (`#511`) | resolved (`7776a48`): all 4 tracks reviewed PASS (`#488`, `#496`, `#499`, `#507`, `#510`, `#514`), all fixes landed (`#495`, `#498`, `#502`, `#504`, `#509`, `#512`); Debug build (0 warnings), 13/13 targeted CTests incl. `sdl_gpu_mesh_smoke` Case 12 true GPU alpha-blending (`#505`) + 6/6 polish re-run (`#516`), and both opt-in disc tests (`mission_checkpoint_disc_tests` 18/18 with armor/danger & `actor_bundle_disc_tests` 18/18, ISO == folder, `errors=0`) all PASS; live `1280x896` HD visual QA verified authentic *Omega Strain* circular Radar & Crescent Armor/Health/Danger/Flashlight HUD, solid `.GUN`-matched rifle, closed `'8'` glyph, seamless `CreateAgent` 3D spotlight + `(Q/E)`/`(A/D)` legends, and IPCA translucent menus |
| 2026-12-18 | Wave 30 | Pass 1 review & verification caught 6 BLOCKING items: (1) `ApplyTacticalWorldSnapshotBlob` not resetting NPC cover/burst and stale live armor/telemetry fields on legacy/zero-telemetry loads (`omega_app.cpp:4669-4811`), (2) `DecodePs2AdpcmBlocks` failing `test_decoder_coverage_contract.py` suffix policy, (3) duplicate `OMEGA_DEBUG_BREAK_SUBSYSTEM_ENTRY` in `vag_adpcm_decoder.cpp` failing `test_subsystem_entry_break_policy.py`, (4) same-tick NPC cover re-claim after flank release in `tactical_mission_world.h`, (5) `TryConfigurePopMissionGraph` Stage 3 selecting `<6m` behind-spawn `INV:` anchor, and (6) stale linear depth-fog expectation in `sdl_gpu_mesh_smoke.cpp:1477`; live `1280x896` HD visual QA then caught (7) `TORONTO1` ghosted `[2,11]` EMS ambulance/facades and pitch-black `[2,12,14]` asphalt/cobblestone streets caused by `ScanMiddlePayloadAlphaBlendHint` overwriting Pass 0 with the last multipass `ALPHA_1` write (`0x68`/`0x62`), and (8) `MINSK` solid white-to-black lamppost cone caused by `TryExpandTextureForSandbox` `visible >= 64U` clobbering `0..40` translucent PS2 CLUT alpha to `255U`; initial visual-polish build hit 2 typos in `omega_app.cpp:27849,27905` (`shared_cells` & `optional != nullptr`) | resolved (`5a2d590`): all 6 Pass 1 BLOCKING + 4 NON-BLOCKING hardening items and both visual-polish root causes fixed and reviewed PASS (`#21`, `#29`); `ScanMiddlePayloadAlphaBlendHint` returns Pass-0 `ALPHA_1` immediately + maps `0x48` to `Additive`; `TryExpandTextureForSandbox` lowers `visible` to `> 0U`; opt-in `OPENOMEGA_PREVIEW_IPCA_VIEW` preview seam verified 0-leak & 0-overhead when unset (`omega_app_capture_smoke` `159,748 B` PASS); `1280x896` v2 HD visual QA verified solid EMS ambulance + textured asphalt/cobblestone streets (`TORONTO1` `non_black_ratio` `0.805 -> 0.989`), soft translucent volumetric lamppost cones (`MINSK`), modular `1:2` olive body + beanie head live in CreateAgent & `MINSK`, translucent `alpha_blend=true` IPCA Debriefing overlay over 3D `TORONTO1`, and unified IPCA Title/Briefing/Level Details/Movies screens; full Debug CTest `202/202` GREEN (`194` passed + `8` opt-in disc tests skipped; `#153 omega_core_tests` timed out once at `30.01s` under `-j 8` contention and passed solo in `7.36s`), all `6/6` opt-in retail disc tests (`ISO == folder`, `errors=0`, `mismatches=0`), Release build (`0` warnings) + portable contract + clean-machine `--zip`/`--install-tree` `--with-gpu-smoke` (`6/6` each), and Python `623/623` OK |
| 2026-12-18 | Wave 31 | Pass 1 review & verification caught 2 BLOCKING items: (1) `C7559` designated initializer on `ipca_ui::Rgba8Surface` in `omega_app.cpp:27824-27829` and (2) 3-layer `[2,12,14]` `+0x68/-0x62` roads misclassified as 2-layer `[2,11]` additive reflections (`vum_visual_geometry_decoder.cpp:236-243`, `level_render_bridge.cpp:316`); Pass 2 `/W4 /WX` build caught 6 `std::optional<std::uint8_t>` `C4244` literals in `level_render_bridge_tests.cpp` / `vum_visual_geometry_decoder_tests.cpp` and 1 `int16_t` cast at `omega_textured_level_scene_tests.cpp:822`; initial CTest caught 2 synthetic test-fixture bugs (compact Q0 `first_ref` overwrite at `528U` in `vum_visual_geometry_decoder_tests.cpp` and 2-pair `GUNSKL.SKL` `< kMinimumRecordCount=10` in `game_data_service_tests.cpp`); multi-level `1280x896` HD visual QA caught (3) CreateAgent `BODY/HEAD` pill `y=38` clipping bottom of `(Q/E) (A/D)` hint row and (4) off-screen bottom-right clamped objective diamond at `y=356` touching the weapon/ammo HUD crescent rim on `TORONTO2` | resolved: all BLOCKING, NON-BLOCKING (fog on reflection overlays, base vertex/index headroom reservation, far-plane clamp), `/W4 /WX`, test-fixture, and visual QA findings fixed and reviewed PASS (`#51`, `#73`); shifted CreateAgent pill to `dest.y=56` and tightened objective diamond vertical clamp to `y in [58, 304]` with zero-overlap re-verified visually in `1280x896` v2 HD captures; raised `omega_core_tests` CTest `TIMEOUT 30 -> 90` (`8.27s` under full `-j 8` load); full Debug CTest `202/202` GREEN in one shot (`0` failures, `0` timeouts, `0` retries), `6/6` opt-in disc tests (`ISO == folder`, `errors=0`, `mismatches=0`), Release build (`0` warnings) + portable contract + clean-machine `--zip`/`--install-tree` `--with-gpu-smoke` (`6/6` each), `TORONTO1` P-05 `6/6` (`non_black_ratio=0.98935`), and Python `623/623` OK |
| 2026-12-18 | Wave 32 | Pass 1 independent review (`#17`) flagged 3 BLOCKING items (`kMissionPlayerColliderRadius=1.6F` wall-tunnelling without substepping in `tactical_mission_world.h`, `C4244` + wrong campaign stage semantics in `RefreshPcPauseMenuPanel`, and `.alive`/`.hitpoints` typo in `omega_textured_level_scene_tests.cpp:876`) + 5 NON-BLOCKING items; initial Debug build caught 7 compile errors across 4/54 TUs (`C2587` local `kMaxMemberReadBytes`, `C3615` `constexpr`, `multiplayer_net::RemotePeerPoseSnapshot` namespace, `rt.session` telemetry fields, `NormalizePackedAgentVariant`, private `CurrentRenderAtmosphere`, `std::optional` `== nullptr`); initial targeted CTest caught 4 failures (`#101` knee-height `z=1.6F` hitscan clipping floor at `40m`, `#153` non-canonical level codes / `>30` single-chunk verts / `<10` `.SKL` records, `#144` duplicate `DATA.HOG` stem + `MakeVerticalWallCol` AABB pad + overlapping `preview_app` SDL lifetime, `#145` `<50ms` interpolation break & per-part `.SKM` handles); v1 `1280x896` HD visual QA across all 12 remaining levels + `TORONTO1`/`TORONTO2`/`ITALY` exposed (1) weapon prop regression from broad `expand_stem_keys` / relaxed `GunBacked` aspect `1.15F`, (2) tight `<3.4F` spring-arm white backpack occlusion on `ITALY`/`KYRGSTAN`/`UKRAINE`/`CHECHNYA`/`BELARUS2`/`TORONTO2`, (3) `ZURICH` dead-end exhaust-fan flip, and (4) `TORONTO3` empty-`PLR:` (`PLR: count=0`) skipping `NOD:`/`INV:` `.COL` floor fallback; final gate caught `#24 omega_launch_quoting_tests` `-j 8` timeout (passed solo `18.32s`) and `check_native_dependencies.py` rejecting `../apps/openomega/` includes in `tactical_menu_image_tests.cpp:3-4` | resolved: all review items (`#23`, `#59`, `#66` PASS), compile errors, hitscan muzzle/torso/LOS heights, synthetic test fixtures, visual regressions (strict `.GUN` stem + restored `GunBacked` `24v/24t/1.80F`/contiguity + scope-neutral `.GUN`-first sorting, right-shoulder BVH spring-arm + ceiling duck + `<3.4F` close-wall self-occlusion suppression, multi-height shoulder-width `ResolveSafeSpawnYaw`, and empty-`PLR:` `FindBestAnchorFloorSpawn` grounding `TORONTO3` inside its mall atrium), and `target_include_directories` (`CMakeLists.txt:996`) fixed and re-verified; `18/18` canonical retail levels verified grounded with clean firearms + live translucent IPCA Pause Mission Dossier in `1280x896` HD; full Debug CTest `202/202` GREEN (`194/194` passed incl. `#24` solo `18.32s` + `8` opt-in private skipped, `0` failed), `6/6` opt-in disc tests (`12/12` ISO == folder, `errors=0`, `mismatches=0`), `TORONTO1` P-05 `6/6` (`bhattacharyya=0.94642`, `non_black_ratio=0.93993`), Release static-CRT (`0` warnings) + portable contract (`4.69s`) + clean-machine `--zip` & `--install-tree` `--with-gpu-smoke` (`6/6` each), Python `623/623` OK, and all repo gates (`check_public_tree.py`, `check_native_dependencies.py`, `check_evidence_ledger.py`, `check_dco.py`) PASS |
| 2026-12-18 | Wave 33 | `impl-app` worker hit third-party quota `429` after `#81` (switched to `gemini-4-carbon-high`); Pass 1 static review (`#83`) flagged 1 BLOCKING item (`SDL_SCANCODE_TAB -> kSandboxToggleCameraAction` missing from non-sandbox `UpgradeInputBindingsForTexturedLevelScene` in `omega_app.cpp:20291-20295`) + 1 NON-BLOCKING item (`!events.window_focus_lost` on Front-End `Home` toggle at `L13566`); Phase A Debug build (`#88`) caught 3 `C3861` `ReadFileText` errors in `omega_textured_level_scene_tests.cpp:9499,9521,9532` (7/7 other targeted Debug CTests passed); initial `1280x896` HD Capture `wave33_pause_vanilla_disc_toronto1.png` exposed single-tap bilinear `.FNT` downsampling stepping over thin `'I'` vertical stems at `7px-9px`; rebuilt `#144 omega_textured_level_scene_tests` (`#93`) failed 6 checks across 3 spots: stale `PcControlsRowCountForPage(3U) == 7U` (`:3004`), `ClosePcControls()` leaving `enhanced_hud` released for 1 frame (`omega_app.cpp:25365`), and `MakeSyntheticVanillaFontTitleBundle()` omitting identity 3x4 `.transform_values` (`:9318`) + raw `.commands().data()` pointer check across re-compositions (`:9609-9623`) | resolved (`dc58cf5`): switched worker to `gemini-4-carbon-high`; fixed all `#83`/`#85` review findings, `ReadFileText` helper (`#90`), multi-tap subpixel `.FNT` box supersampling with alpha-weighted RGB in `vanilla_fnt_text_renderer.h` (`#91`), `ClosePcControls()` trailing `RefreshEnhancedTacticalHud()` (`omega_app.cpp:25365`), Page 4 `8U` count, and identity `.transform_values` + `&ActiveFrontEndDrawList` check (`#95`); independent reviewer PASS (`#86`, `#97`); `1280x896` HD captures verified crisp `.FNT` typography (`wave33_pause_vanilla_disc_toronto1.png`, `wave33_hud_vanilla_disc_toronto1.png`) and authentic decoded disc Title activation (`wave33_title_vanilla_disc.png` vs `wave33_title_custom_ipca.png`); Debug build (`0` errors, `0` warnings) + full Debug CTest `202/202` (`194` passed + `8` opt-in private skipped in `205.17s`, `0` retries), Release static-CRT (`0` warnings) + portable contract (`4.32s`) + clean-machine `--zip` & `--install-tree --with-gpu-smoke` (`6/6` each), opt-in disc tests (`actor_bundle_disc_tests` & `mission_checkpoint_disc_tests`, ISO == folder, `errors=0`, `mismatches=0`), `TORONTO1` P-05 (`6/6`, `bhattacharyya=0.94642`, `non_black_ratio=0.93993`), Python `623/623`, and all repo policy gates PASS |
| 2026-12-18 | Wave 34 | Phase A Debug `#144 omega_textured_level_scene_tests` (`#105`) failed 2 `BriefingRoom` checks (`omega_textured_level_scene_tests.cpp:9667-9691`) because `app_fe` was constructed with `native_persistence == nullptr` and 0 confirmed profile/character slots, causing `ReduceFrontEnd` (`front_end.h:563-567`) to reset `FrontEndMode::BriefingRoom` back to `FrontEndMode::Title` before `RefreshVanillaCommandCenterPanel()` ran | resolved: bootstrapped `ScopedTempDir` `NativePersistence` + `CreateFirstProfile`/`SetActiveProfile`/`CreateFirstCharacter`/`SetActiveCharacter` right before the `BriefingRoom` assertions in `omega_textured_level_scene_tests.cpp:9618-9723` (`#107`, 0 production edits); independent reviewer PASS (`#103`, `#109`); all 4 `1280x896` HD PS2 captures verified A+ against PSXDataCenter & official NTSC-U PS2 manual references (`wave34_hud_vanilla_ps2_toronto1.png`, `wave34_pause_pda_vanilla_ps2_toronto1.png`, `wave34_debrief_summary_vanilla_ps2_toronto1.png`, `wave34_command_center_vanilla_ps2.png`); Debug build (`0` errors, `0` warnings) + targeted (`#2`, `#138`, `#139`, `#142`, `#144` `27.66s`) + full Debug CTest `202/202` (`194` passed + `8` opt-in private skipped in `203.14s`, `0` retries), Release static-CRT (`0` warnings) + portable contract (`6.37s`) + clean-machine `--zip` & `--install-tree --with-gpu-smoke` (`6/6` each), opt-in disc tests (`actor_bundle_disc_tests` & `mission_checkpoint_disc_tests`, ISO == folder, `errors=0`, `mismatches=0`), `TORONTO1` P-05 (`6/6`, `bhattacharyya=0.94642`), Python `623/623` (`14.244s`), and all repo policy gates (`check_native_dependencies.py`, `check_public_tree.py`, `check_evidence_ledger.py`, `check_dco.py`) PASS |
| 2026-12-19 | Wave 35 | Initial `1280x896` HD disc-UI captures exposed root-chained `GuiInterfaceDecorator` transforms shifting Pause/Summary/Command Center bindings (`buttonx`, `buttontrianglea`, `textbackground`), an opaque white missing-texture fallback behind HUD armor/health bars, bottom `tickerbar` overlapping the HUD corners, `...` ellipses on Pause/Summary labels, `--debrief-preview` seeding after Summary composition, `ApplyGraphicsSettingsLive`/`ToggleUiThemeLive` clearing PS2-Classic HUD toggle state, `animation_tick=0U` hiding `t=5` active bracket keyframes on Pause/Summary, and `-j 4` Debug CTest contention timeouts on 9 tests (`#73`, `#107`, `#109`, `#137`, `#140`, `#144`, `#153`, `#181`, `#187`) under unrelated host RAM pressure | resolved: kept `parent_world` root-relative across `EmitWidgetSubtreeBoundVisuals`, added missing-texture fallback + translucent dark-teal drop-shadow fallback with native HUD bar gradients & adjusted ammo rect without `tickerbar` overlap, spaced Command Center clockwise arrows, seeded debrief preview stats before Summary composition, formatted `mm:ss` durations & widened/shortened Pause/Summary labels with zero ellipses, preserved `ps2_classic_enhanced_hud_enabled` on live UI toggles, evaluated Pause/Summary at `animation_tick=5U` (`select_config_select` hidden, Summary `select` binding reset), re-verified all 5 `1280x896` HD PNGs cleanly (`Command Center`, `In-Game HUD`, `Pause PDA`, `Mission Summary`, and `CustomIpca` toggle); Debug build (`0` errors, `0` warnings) + full Debug CTest (`194/194` non-private passed: `185` on `-j 4` + `9/9` `-j 1` rerun in `121.96s`, `8` opt-in private skipped, `0` failures), Release static-CRT (`0` warnings) + portable contract (`6.38s`) + clean-machine `--zip` & `--install-tree --with-gpu-smoke` (`6/6` each), opt-in disc tests (`actor_bundle_disc_tests` & `mission_checkpoint_disc_tests`, ISO == folder, `disc_ui_screens=5/5`, `errors=0`, `mismatches=0`), Python `623/623` (`14.937s`), and all repo policy gates (`check_native_dependencies.py`, `check_public_tree.py`, `check_evidence_ledger.py`, `check_dco.py`) PASS |
| 2026-12-19 | Wave 36 | Phase 3a build hit `C3861` (`enqueue_ns_cue` at `omega_app.cpp:15766,15768`) and static review (`#17`) flagged empty-failed tab fallback to `summary_lines` (`retail_front_end_frame.cpp:2726-2729`), duplicate `BEST`/metric-blend in Pause Dossier & Debrief, NPC crossfade `phase_offset` mismatch, and tight unmounted Command Center stats width; Phase 3b hit `LNK2019` (`omega_tactical_menu_image_tests` missing `FormatBindingDisplayToken`); Phase 3c `#100` caught `kAimKeys` overlapping `stance_keys` (`actor_pose_blend.h`); v1 `1280x896` HD captures caught Command Center/Summary stats overlaps, `AGENTOPN.HOG` text bleed-through behind `PcSaveSlotsPanel`, clipped Pause Dossier stats in 2-line `Parameters`, white-suit `#FFFFFF` self-blowout from flashlight point light at `8.0F`/`outer_radius=28.0F`, dropped cyan ally blip in 24-NPC `MINSK` preview, and collapsed frame-0 `dangermeter` (`IARCADEN.IE` `VERTEX` track `t=0..22.0`); Phase 4a `#179` caught Y-Z swap axis in synthetic fixture; Phase 5 `#107 omega_sdk_external_consumer_contract` caught `omega/gameplay/actor_pose_blend.h` including non-SDK `cooked_asset_container.h` and initial move to `native/apps/openomega/` failed `check_native_dependencies.py`; Claude models returned `429` (`~100h` reset) despite reporting `100%`, routed all swarm workers to Gemini (`~9%` remaining, resets `2026-12-19T21:52:09Z`) | resolved: fixed all compile/link/review/visual defects (moved `actor_pose_blend.h` to `native/include/omega/content/actor_pose_blend.h`, `omega_tactical_menu_image_tests -> omega_app_core`, flashlight offset `15.5F`/`inner=2.5F`/`outer=15.0F` preserving `color_rgb.z=1.05F`, `AgentMenu` PDA chrome without baked retail strings, `dangermeter` `VERTEX` track evaluation, `straight_reticle` scaling, `Debrief` `01`/`02` tab toggle & `CampaignAgencyRankInfo`, `CombatAudioCooldownGate`, transient `RecoilKickState`); reviewer **PASS** (`0 BLOCKING`, 32 files + 10/10 v2 `1280x896` HD PNGs; 1 non-blocking Wave 37 note: `hud_dynamic` preview frame-2 clears `rt.player_aiming=false`); Debug build (`0` errors, `0` warnings) + full Debug CTest (`202/202`: `194/194` non-private PASS incl. solo `#24` `22.35s`, `#112` `1.66s`, `#107` `18.13s`, `#100` `0.13s`, `#144` `57.19s` + `8/8` opt-in retail disc tests PASS identically on ISO & Extracted Folder, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings, `7,063,552` B) + `#203 openomega_windows_portable_package_contract` (`6.66s`) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`22.812s`), and `check_native_dependencies.py` (`614` files), `check_public_tree.py` (`866` blobs), `check_evidence_ledger.py`: all OK |
| 2026-12-19 | Wave 37 | Phase 37.3a `#144` (`omega_textured_level_scene_tests.cpp:10420,10435`) rejected `SetNonSandboxNpcInCover(app, 1U, true)` because `YEMEN1` synthetic fixture had `0` `INL:` cover boxes (`cover_box_index = -1` fails `IsValidNpcEntry`); progressed `5/18` save HD captures (`w37_{cc,pause,debrief}_progressed.png`) exposed unhydrated `active_profile_id_`/`active_character_id_` during `DeveloperDiagnostics` direct-play/preview boot; Phase 37.3d Debug rebuild hit `C2512` on `{}` default member initializers for `CampaignReadOwner` (`omega_app.h:2200-2201`) and `#144` caught Wave 32 shared 3-NPC `YEMEN1` fixture (`L9225-9227`) altered by appending NPC 4 (`uid=0x4104`) | resolved: isolated 4-NPC `YEMEN1` scene inside `wave37_yemen1_root` (leaving Wave 32 3-NPC fixture untouched), added strictly read-only `DeveloperDiagnostics`-gated `ResolveCampaignReadOwner` (never mutates `active_profile_id_` / `ActiveProfileIsConfirmed` and stays fail-closed under `RetailRequired`), removed `{}` on `CampaignReadOwner`, flipped 4 NPC/peer `local_z_unscale` matrix sites (`#49` `NON-BLOCKING-1`), wired `has_target_lock_screen_pos`/`target_lockswitch`, crisp `straight_reticle`, 18-bit `completed_mission_mask` emerald ring nodes, `ReloadAnimDurationForStance`, `SelectNpcHeldWeaponSlotIndex`, and `hud_gadget` preview; reviewer **PASS** (`0 BLOCKING`, `0 NON-BLOCKING`, 9 files + 5/5 `1280x896` HD PNGs incl. `w37_cc_progressed_v2.png` showing `R3 FIELD AGENT`, `05/18 CLEARED`, `BEST 18:28`, `SCORE 462`, 5 emerald ring nodes, and `w37_hud_gadget.png` off-center green `target_lockswitch` at `(410,196)`); Debug build (`0` errors, `0` warnings) + full Debug CTest (`202/202`: `194/194` non-private PASS incl. `#144` `35.00s`, `#107` `7.41s`, `#112` `0.04s`, `#100` `0.06s`, solo `#135` `4.08s` & `#24` `19.64s` + `8/8` opt-in retail disc tests PASS identically on ISO & Extracted Folder, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings, `7,071,232` B) + `#203` (`5.14s`) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`11.373s`), and `check_native_dependencies.py` (`614` files), `check_public_tree.py` (`869` blobs), `check_evidence_ledger.py`, `check_dco.py`: all OK |
| 2026-12-19 | Wave 38 | Initial `RefreshCaptionStrip` (`omega_app.cpp:27094`) omitted `state.enhanced_hud->draw_list`, hiding the entire `VanillaDisc`/`CustomIpca` HUD whenever a caption displayed; Wave 38 Debug `#144` (`omega_textured_level_scene_tests.cpp:10835-10839`) caught `tex_before_captions` sampled after `Run(1)` (0 simulation steps before `rt.hud_texture_handle` uploaded on `step_one()`) | resolved: `RefreshCaptionStrip` now composes `enhanced_hud->draw_list` underneath with `alpha_blend=true` and safe bottom-center caption bounds (`Q16 left=15360..right=50176`, clearing Radar & Weapon), `world_result.objective_advanced` pushes `SubtitlePriority::Objective` `"STAGE N/M: <LABEL>"` preempting `.SUB` cues with monotonic `next_subtitle_index` checkpoint restore resync, fixed test-only `tex_with_caption` pre-disable leak check + `hud_captions` preview; reviewer **PASS** (`0 BLOCKING`, `w38_hud_captions.png` `1280x896` verified); Debug build (`0` errors, `0` warnings) + single-shot `-j 2` full Debug CTest (`202/202`: `194/194` passed `266.90s`, `0` retries + `8/8` opt-in retail disc tests PASS on ISO & Extracted Folder, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings, `7,073,280` B) + `#203` (`6.98s`) + clean-machine `--zip`/`--install-tree --with-gpu-smoke` (`6/6` each), live `TORONTO1` P-05 parity (`6/6` checks PASS, `all_checks_passed=true`, `bhattacharyya=0.85102`, `non_black_ratio=0.93993`, `luma_mean=26.284` vs GS `13.893`), Python `623/623` (`13.813s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-19 | Wave 39 | Phase 39a static review (`#79`) and Debug `#144` (`#80`) caught `PcMovieBrowser` (`pc_movie_view.h:91,318`) hardcoding `IpcaPalette::Make(false)` with no WCAG `high_contrast` parameter (`hc == CustomIpca`) and `#144` `tex_modals_base` sampled before `step_one()` uploaded `rt.hud_texture_handle`; Step 1 retry (`#87`) caught `CloseMpLobby` (`omega_app.cpp:27236`) and `CloseSaveSlotsPanel` (`L28064`) omitting `RefreshEnhancedTacticalHud()` on modal close (`resident_slots == tex_modals_base - 1`) plus Wave 36 `L10066` `tex_baseline` sampled prior to `RefreshEnhancedHudDirect(app)` | resolved: fixed `#69` `NON-BLOCKING-1` (`ReleaseEnhancedTacticalHud()` refreshes `caption_overlay_draw_list`), disabled `vanilla_style` on Debrief & HUD under `high_contrast_hud`, added `high_contrast = false` + `IpcaPalette::Make(high_contrast)` to `RasterizePcMovies` (wired from `RefreshPcControls` & `RefreshIpcaPreviewPanel`), added `RefreshEnhancedTacticalHud()` to `CloseMpLobby` & `CloseSaveSlotsPanel`, refreshed all open HUD/modals/captions in `ApplyAccessibilitySettingsLive`, and added `TestWave39ThreeWayThemeAndAccessibilityParity` + `PcMovieBrowser` 3-way unit checks; reviewer **PASS** (`0 BLOCKING`, `0 NON-BLOCKING`, 4 files + 5/5 `1280x896` HD PNGs incl. `w39_hud_hc_scaled150.png`, `w39_hud_custom_ipca.png`, `w39_{pause,debrief,movies}_hc.png`); Debug build (`0` errors, `0` warnings) + single-shot `-j 2` full Debug CTest (`202/202`: `194/194` passed `256.05s`, `0` retries + `8/8` opt-in retail disc tests PASS on ISO & Extracted Folder, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings, `7,073,280` B) + `#203` (`6.95s`) + clean-machine `--zip`/`--install-tree --with-gpu-smoke` (`6/6` each), Python `623/623` (`31.174s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-19 | Wave 40 | Initial `#142` (`omega_3d_sandbox_app_tests.cpp:13455`) stayed in `FrontEndMode::Title` (`CurrentFrontEndMeshDrawList()` returning `kEmpty`), and `#144` (`omega_textured_level_scene_tests.cpp:11289`) filtered peer weapon draws with `< 2.0F` around `(kPeerX, kPeerY)` while synthetic `.SKA` `hand_grip_transform` animation displaced Sidearm (`wpn_mesh1`, `rgb=(196,244,255)`) by `(-3.8533, +1.4799)` to `origin.x=-17.8533` | resolved: encoded active `LoadoutSlot` in upper-nibble `OOPOSE01` pose flags (`kSandboxPoseFlagWeaponSlotMask=0x30U`, `kSandboxPoseFlagValidMask=0x3FU`, `PackSandboxPoseWeaponSlotFlag`/`UnpackSandboxPoseWeaponSlot`, rejecting unknown bits `~0x3FU` and reserved `0x30U` with `InvalidFlags` while preserving `0x00U -> Primary` backwards compatibility), wired symmetric outbound packing (`omega_app.cpp:15825-15826,22825-22826`) and inbound `PoseFlagsToLoadoutSlot(peer_pose.flags)` binding (`L18863,23922`) across non-sandbox and `--3d-sandbox` co-op, and verified unit + live loopback UDP E2E suites (`mp_sandbox_sync_tests.cpp`, `TestWave40CoopPeerWeaponSlotSync`, `TestWave40SandboxCoopWeaponSlotSync`) with `resident_slots == 0U` teardown leak checks; reviewer **PASS** (`0 BLOCKING`, `0 NON-BLOCKING` across all 6 files); Debug build (`0` errors, `0` warnings) + full Debug CTest (`202/202`: targeted `#144` `35.27s`, single-shot `-j 2` `194/194` passed `225.07s` + `8/8` opt-in retail disc tests PASS identically on ISO `22.70s` & Extracted Folder `28.12s`, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings) + `#203` (`4.22s`) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`12.777s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-19 | Wave 41 | `TestWave41` Part B (`omega_textured_level_scene_tests.cpp:11509-11514`) exposed a pre-existing Wave 38 caption bug: completing `OptionalBonus` (`kMissionSupplyBonusObjectiveId` on `INV:` pickup 0) set `world_result.objective_advanced = true` without increasing `completed_objective_count()`, yet `omega_app.cpp:15220-15243` pushed a `SubtitlePriority::Objective` (`3U`) `"STAGE N/M: <LABEL>"` caption that clobbered `"SUPPLY ACQUIRED"` (`Action` `1U`) and prematurely consumed `.SUB` cues; initial Part A test also needed `wave30_full_parity_root` modular `HERO.SKL`/`AGENT_A/B.SKL` assets + spawn-in `Infiltrate` caption expiry (`3300U` ms) | resolved: captured `prev_required_objectives = rt.mission_world->completed_objective_count()` right before `StepWorld(...)` (`omega_app.cpp:15110-15111`) and gated `stage_transition_advanced` + `SubtitlePriority::Objective` `"STAGE N/M"` push (`L15221-15249`) on `completed_objective_count() > prev_required_objectives` (preserving `tactical_mission_world.h`, `MissionCheckpoint`, and `#101`/`#171` contracts), added `TestWave41CreateAgentVariantPersistenceAndPickupCaptionParity` (cross-lifetime `OOSLOT02` modular `(body=1, head=3)` persistence + swapped GPU actor triangle check, live `INV:` `"SUPPLY ACQUIRED"` + audio + dual overlay `commands().size() >= 2U`, and `0`-leak teardown), and captured + visually audited 3 `1280x896` WCAG High-Contrast modal PNGs (`w41_{controls,saveslots,mplobby}_hc.png`); reviewer **PASS** (`0 BLOCKING`, `0 NON-BLOCKING`); Debug build (`0` errors, `0` warnings) + full Debug CTest (`202/202`: targeted `#101` `0.07s` & `#144` `37.41s`, `-j 2` `193/194` `231.75s` + solo `-j 1` `#142` `56.71s` -> `194/194` non-private PASS + `8/8` opt-in retail disc tests PASS identically on ISO `33.15s` & Extracted Folder `46.49s`, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings, `54s`) + `#203` (`4.32s`) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`10.822s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-19 | Wave 42 | None (`#144` targeted + single-shot `-j 2` full Debug CTest passed `0` retries) | resolved: added `OmegaAppTestAccess::NonSandboxMpCoopEventsReceived` (`omega_textured_level_scene_tests.cpp:1009-1015`) and `TestWave42CoopCombatEventAudioAndCooldownParity` (`L11531-11733,11787`) verifying live loopback UDP `OOCOOP01` `WeaponShot` x3 burst rate-limiting (`CombatAudioCooldownGate` `Fire` `0.045F` -> `+1` enqueue across `+3` events), independent `NpcDamaged` (`Hit` channel `+2` immediate), `Fire` cooldown recovery after `4` steps (`~68ms > 45ms` -> `>= +3` cues), and `0`-leak teardown (`resident_slots == 0U`); reviewer **PASS** (`0 BLOCKING`, `0 NON-BLOCKING`); Debug build (`0` errors, `0` warnings, `15s`) + full Debug CTest (`202/202`: targeted `#144` `37.19s`, single-shot `-j 2` `194/194` passed `230.90s`, `0` retries + `8/8` opt-in retail disc tests PASS identically on ISO `33.14s` & Extracted Folder `38.74s`, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings, `36s`) + `#203` (`5.25s`) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`9.944s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-19 | Wave 43 | Reviewer audit (`#128`, `#131`) confirmed `TestWave43` deterministic under `UiThemeStyle::VanillaDisc` (`enhanced_tactical_hud_view.h:886`) while identifying 1 non-blocking production polish gap: `OmegaApp::RestoreNonSandboxCheckpoint()` (`omega_app.cpp:25578-25615`) did not reset transient recoil/reload/tracer/muzzle/hit-marker state or invoke `RefreshEnhancedTacticalHud()` directly under `!vanilla_mode` (`CustomIpca`), tracked immediately to Wave 44 | resolved: added `OmegaAppTestAccess::SetNonSandboxArmorAndDanger` (`omega_textured_level_scene_tests.cpp:879-895`) and `TestWave43CheckpointArmorDangerAndGadgetLoadoutRestoreParity` (`L11752-11878,11933`) verifying live `F6` capture / `F7` restore recovers exact `LoadoutSlot::Gadget`, `player_armor == 42U`, `danger_level == 0.64F`, byte-for-byte `EnhancedHudPixels` (`VanillaDisc`) after firing Primary & changing armor/danger, and `0`-leak teardown (`resident_slots == 0U`); reviewer **PASS** (`0 BLOCKING`, `1 NON-BLOCKING` -> Wave 44); Debug build (`0` errors, `0` warnings, `17s`) + full Debug CTest (`202/202`: targeted `#144` `39.06s`, single-shot `-j 2` `194/194` passed `239.54s`, `0` retries + `8/8` opt-in retail disc tests PASS identically on ISO `36.23s` & Extracted Folder `42.17s`, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings, `29s`) + `#203` (`6.36s`) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`12.440s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-19 | Wave 44 | Closed Wave 43 `NON-BLOCKING-1` directly (`omega_app.cpp:25578-25621` left transient recoil/reload/tracer/muzzle/hit-marker timers unreset across `RestoreNonSandboxCheckpoint()` and omitted camera-synchronized `RefreshEnhancedTacticalHud()`, breaking zero-decay `CustomIpca` HUD restore under projected objective diamond) | resolved: updated `OmegaApp::RestoreNonSandboxCheckpoint()` (`omega_app.cpp:25607-25621`) to clear `rt.recoil_kick_state`, `rt.player_reload_anim_remaining_seconds`, `rt.tracer_count`, `muzzle_flash_remaining_seconds_`, and `hit_marker_remaining_seconds_` plus call `RefreshEnhancedTacticalHud()`, wired `checkpoint_restored_this_frame` in `RunLoop` (`L15896,15911,16195-16196`) to re-rasterize `EnhancedTacticalHud` immediately after `RefreshDiagnosticActorDrawList` updates the zero-recoil camera, and added `OmegaAppTestAccess::NonSandboxActiveTracerCount` (`omega_textured_level_scene_tests.cpp:1198-1204`) + `TestWave44CheckpointRestoreClearsTransientRecoilTracersAndRefreshesHud` (`L11888-11991,12047`) verifying zero-decay `F7` restore under `UiThemeStyle::CustomIpca` clears active reload/tracer/recoil state and auto-restores byte-for-byte `EnhancedHudPixels` with `0` GPU leaks; reviewer **PASS** (`0 BLOCKING`, `0 NON-BLOCKING`); Debug build (`0` errors, `0` warnings, `23s`) + full Debug CTest (`202/202`: targeted `#144` `39.18s`, single-shot `-j 2` `194/194` passed `236.03s`, `0` retries + `8/8` opt-in retail disc tests PASS identically on ISO `37.38s` & Extracted Folder `44.33s`, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings, `1m3s`) + `#203` (`3.96s`) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`12.066s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-19 | Wave 45 | Initial `#144` (`TestWave45` `L12095-12096`) and reviewer (`BLOCKING-1`, `#141`) caught a real pre-existing bug in `FinalizeNonSandboxCheckpointRestore` (`omega_app.cpp:25605-25606`): pushing `"PC SAVE SLOT LOADED"` at `SubtitlePriority::Action` (`1U`) did not clear discarded post-checkpoint `Alert` (`2U`, `"HOSTILE ALERTED"`) / `Objective` (`3U`) cues from `telemetry_and_panel_state_->subtitle_queue`; Release build attempt 1 also hit transient `LNK1104` on `virtual_file_system.cpp.obj` (`33s`) before succeeding cleanly on retry (`10m16s`) | resolved: extracted shared `OmegaApp::FinalizeNonSandboxCheckpointRestore` (`omega_app.h:2317-2319`, `omega_app.cpp:25581-25610,25634-25635,28702-28703`) across `RestoreNonSandboxCheckpoint()` (`F7`) and `LoadFromPcSlot()` resetting `recoil_kick_state`, `player_reload_anim_remaining_seconds`, `tracer_count`, `muzzle_flash_remaining_seconds_`, and `hit_marker_remaining_seconds_`, rewinding `next_subtitle_index`, clearing discarded post-restore `subtitle_queue` entries, and refreshing `NonSandboxHudStrip`, `DiagnosticActorDrawList` -> `EnhancedTacticalHud`, and `RefreshCaptionStrip()` immediately after `"CHECKPOINT LOADED"` / `"PC SAVE SLOT LOADED"`, plus added `TestWave45LoadFromPcSlotClearsTransientCombatVfxAndRefreshesHud` (`omega_textured_level_scene_tests.cpp:11993-12102,12159`); reviewer **PASS** (`0 BLOCKING`, `0 NON-BLOCKING`, `#143`); Debug build (`0` errors, `0` warnings, `18s`) + full Debug CTest (`202/202`: targeted `#144` `40.00s`, single-shot `-j 2` `194/194` passed `247.10s`, `0` retries + `8/8` opt-in retail disc tests PASS identically on ISO `35.49s` & Extracted Folder `45.52s`, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings, `10m16s`) + `#203` (`3.88s`) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`10.376s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-19 | Wave 46 | None (strictly test-only E2E modal coverage; single-shot GREEN across all 9 gates with `0` retries) | resolved: added `TestWave46InteractiveSaveSlotsModalLoadAndPauseVfxFreezeParity` (`native/tests/omega_textured_level_scene_tests.cpp:12104-12241,12299`) on isolated `wave46_modal_vfx_root` (`DeveloperDiagnostics`, `CustomIpca`, `audio_cue_captions=true`), verifying live `F8 -> DOWN -> RETURN -> F8` Slot 2 save, live fire+reload transient VFX mutation, `6`-frame exact `PcSaveSlotsPanel` simulation freeze (`player_reload_anim_remaining_seconds`, `tracer_count`, `recoil_kick_state.pitch_radians` unchanged), in-modal `DOWN -> L` Slot 2 load keeping `save_slots_panel_open() == true` while immediately clearing transient VFX and updating `CaptionStripLastLine` to `"PC SAVE SLOT LOADED"` without `AdvanceSubtitlesAndRefresh`, zero-step `F8` close auto-restoring `EnhancedHudPixels == baseline_hud_px` without manual refresh, and `0`-leak teardown (`!HasCaptionStripTexture && resident_slots == 0U`); reviewer **PASS** (`0 BLOCKING`, `0 NON-BLOCKING`, `#148`); Debug build (`0` errors, `0` warnings, `17s`) + full Debug CTest (`202/202`: targeted `#144` `50.27s`, single-shot `-j 2` `194/194` passed `237.36s`, `0` retries + `8/8` opt-in retail disc tests PASS identically on ISO `33.83s` & Extracted Folder `44.15s`, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings, `29s`) + `#203` (`3.80s`) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`9.982s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-19 | Wave 47 | Discovered 3 non-sandbox level-swap sites (`TryReloadCookedNonSandboxPackage` `omega_app.cpp:20546`, `SwitchNonSandboxTexturedLevel` `L20891`, `BootTexturedLevelSceneIfNeeded` `L33132`) released `prior_presentation` (`ReleaseCaptionStrip()`) without zeroing `OmegaApp::muzzle_flash_remaining_seconds_` / `hit_marker_remaining_seconds_` or clearing `telemetry_and_panel_state_->subtitle_queue`, allowing prior-run hit markers / muzzle flash and stale `"HOSTILE ALERTED"` captions to bleed across debrief `R`-replay or level switch (single-shot GREEN across all 9 gates with `0` retries) | resolved: declared & extracted transactional helper `OmegaApp::CommitSwappedNonSandboxPresentation` (`omega_app.h:2320-2321`, `omega_app.cpp:20551-20563`) reused across all 3 post-Stage-1-3 swap sites to zero `muzzle_flash_remaining_seconds_` & `hit_marker_remaining_seconds_`, clear `subtitle_queue`, release `prior_presentation`, and attach new realtime audio; added `NonSandboxMuzzleFlashRemainingSeconds` / `NonSandboxHitMarkerRemainingSeconds` (`omega_textured_level_scene_tests.cpp:1206-1217`) + `TestWave47DebriefTabCycleAndReplayTransientStateResetParity` (`L12255-12382,12441`) verifying debrief `]` / `[` / `TAB` (`kSandboxToggleCameraAction`) tab toggles, `R`-replay zeroing live `muzzle_flash`/`hit_marker`/`recoil`/`subtitle_queue`, frame-1 replay staying free of stale `"HOSTILE ALERTED"` with live 3D draws, and `0`-leak teardown (`!HasCaptionStripTexture && resident_slots == 0U`); reviewer **PASS** (`0 BLOCKING`, `0 NON-BLOCKING`, `#153`); Debug build (`0` errors, `0` warnings, `45s`) + full Debug CTest (`202/202`: targeted `#144` `43.23s`, single-shot `-j 2` `194/194` passed `236.54s`, `0` retries + `8/8` opt-in retail disc tests PASS identically on ISO `33.95s` & Extracted Folder `40.11s`, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings, `1m23s`) + `#203` (`4.20s`) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`10.926s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-19 | Wave 48 | Discovered ordering gap in `HandlePcPauseMenuInput` `MissionSelect` confirm (`omega_app.cpp:32274-32276`): `ClosePauseMenu()` refreshed `EnhancedTacticalHud` on `prior_presentation` before `SwitchNonSandboxTexturedLevel` replaced `diagnostic_scene_presentation_`, leaving `candidate->enhanced_hud == nullptr` and unrefreshed HUD strip until a later frame (single-shot GREEN across all 9 gates with `0` retries) | resolved: updated `HandlePcPauseMenuInput` (`omega_app.cpp:32275-32281`) to call `RefreshNonSandboxHudStrip(*diagnostic_scene_presentation_)` and `RefreshEnhancedTacticalHud()` immediately after `SwitchNonSandboxTexturedLevel(target_code).has_value()` succeeds (matching Debrief `R`-replay), and added `TestWave48InteractivePauseMenuFreezeAndRestartResetParity` (`omega_textured_level_scene_tests.cpp:12384-12520,12580`) verifying all 5 live VFX timers (`muzzle_flash`, `hit_marker`, `reload`, `tracers`, `recoil`) freeze identically across 6 frames under `P` `PcPauseMenu`, `DOWN -> RETURN -> RETURN` restart clears all 5 timers + stale `subtitle_queue` and auto-refreshes `EnhancedHudPixels == baseline_hud_px` with zero post-confirm sim steps and no manual refresh, frame-1 restarted mission stays free of `"HOSTILE ALERTED"` / `hit_marker` with live 3D draws, and `0`-leak teardown (`!HasCaptionStripTexture && resident_slots == 0U`); reviewer **PASS** (`0 BLOCKING`, `0 NON-BLOCKING`, `#158`); Debug build (`0` errors, `0` warnings, `25s`) + full Debug CTest (`202/202`: targeted `#144` `40.61s`, single-shot `-j 2` `194/194` passed `244.88s`, `0` retries + `8/8` opt-in retail disc tests PASS identically on ISO `36.47s` & Extracted Folder `44.07s`, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings, `55s`) + `#203` (`3.81s`) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`11.330s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-19 | Wave 49 | Discovered state-order leak in `HandlePcPauseMenuInput` `PcPauseMenuOption::ReturnToTitle` (`omega_app.cpp:32234-32247`): `ClosePauseMenu()` ran while `front_end_state_.mode` was still `DiagnosticPlay`, causing `RefreshEnhancedTacticalHud()` to allocate/leave Enhanced HUD active over Title (especially under `CustomIpca`), alongside unpurged `muzzle_flash_remaining_seconds_` / `hit_marker_remaining_seconds_` and `subtitle_queue` / `caption_strip` (single-shot GREEN across all 9 gates with `0` retries) | resolved: updated `PcPauseMenuOption::ReturnToTitle` (`omega_app.cpp:32234-32247`) to set `front_end_state_.mode = FrontEndMode::Title`, zero `muzzle_flash_remaining_seconds_` and `hit_marker_remaining_seconds_`, clear `subtitle_queue`, and call `ReleaseCaptionStrip()` ahead of `ClosePauseMenu()`, keeping `EnsureRetailFrontEndPreviewActive()` intact under `VanillaDisc`; added `OmegaAppTestAccess::CurrentFrontEndMode` (`omega_textured_level_scene_tests.cpp:1065-1069`) + `TestWave49PauseReturnToTitleClearsHudAndCaptionsParity` (`L12527-12624,12685`) verifying live combat VFX/caption seeding, `P -> UP x2 -> RETURN` transition to `Title`, zero-step HUD/caption/timer clear, Title frame-1 non-resurfacing, and `0`-leak teardown (`!HasCaptionStripTexture && resident_slots == 0U`); reviewer **PASS** (`0 BLOCKING`, `0 NON-BLOCKING`, `#163`); Debug build (`0` errors, `0` warnings, `25s`) + full Debug CTest (`202/202`: targeted `#144` `43.90s`, single-shot `-j 2` `194/194` passed `235.83s`, `0` retries + `8/8` opt-in retail disc tests PASS identically on ISO `34.30s` & Extracted Folder `43.60s`, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings, `51s`) + `#203` (`3.96s`) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`10.046s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-19 | Wave 50 | Unified remaining gameplay-to-front-end exit leaks (`ReduceFrontEnd`/`ESC` `omega_app.cpp:14141-14157` & single-level Debrief `ENTER` `L15991-16008` alongside Wave 49 `ReturnToTitle`) and throwaway `640x448` Tactical HUD upload inside `ClosePauseMenu()` when switching straight from Pause into `SaveLoad`/`ControlsGraphics`/`Movies`/`Multiplayer`/`ReturnToTitle`/`Quit` (single-shot GREEN across all 9 gates with `0` retries) | resolved: declared & defined `OmegaApp::ResetTransientGameplayUiOnFrontEndExit()` (`omega_app.h:2322`, `omega_app.cpp:31604-31612`) zeroing `muzzle_flash_remaining_seconds_` / `hit_marker_remaining_seconds_`, clearing `subtitle_queue`, and releasing `caption_strip` ahead of `ReleaseEnhancedTacticalHud()` across all 3 exit transitions; updated `ClosePauseMenu(bool refresh_hud = true)` (`omega_app.h:2334`, `omega_app.cpp:31614-31637,32234-32263`) to pass `false` on submenu/exit transitions while preserving rollback safety (`true`) on `Resume`, `P`/`ESC`, focus loss, and `MissionSelect`; added `TestWave50DebriefExitAndPauseSubmenuCleanupParity` (`omega_textured_level_scene_tests.cpp:12626-12796,12858`) verifying single-level Debrief `RETURN` exit, `Pause -> SaveLoad` (`!enhanced_hud_active()`), Debrief `ESCAPE` exit, and `0`-leak teardown (`!HasCaptionStripTexture && resident_slots == 0U`); reviewer **PASS** (`0 BLOCKING`, `0 NON-BLOCKING`, `#169`); Debug build (`0` errors, `0` warnings, `46s`) + full Debug CTest (`202/202`: targeted `#144` `42.80s`, single-shot `-j 2` `194/194` passed `230.96s`, `0` retries + `8/8` opt-in retail disc tests PASS identically on ISO `35.54s` & Extracted Folder `45.79s`, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings, `1m45s`) + `#203` (`4.20s`) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`12.169s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-19 | Wave 51 | Initial Debug build hit `C2181` from misplaced `mp_remote_peer_pose_slots` reset loop (`omega_app.cpp:28788-28805`, `#178`); reviewer audit (`#179`) caught `BLOCKING-1` (omitted `squad_mate_count`/`squad_mates` in `RefreshEnhancedTacticalHud` FNV-1a dirty hash) and `BLOCKING-2` (`"SQUAD" "HOSTILE DOWN"` at `Action` masked by `Alert` cues); `#144` TestWave51 hit 2 test-fixture timing/position issues (`#182`, `#184`: spawn-in `STAGE 2/3` `Objective` caption & `extract_point {0,10,0}` radius `18.0F`) | resolved: added `.GUN` `reload_duration_seconds` (`game_data_service.h:292`, `.cpp:8119-8150`), `CombatAudioCueKind::{Throw,Detonate}` preserving `kCombatAudioClipSlotCount=7U` (`combat_audio_cues.h`), `TacticalMissionWorld::{ApplyRemoteNpcDamage,SyncSharedObjectiveMask}` keeping `MissionCheckpoint`/`StepWorld` bit-exact (`tactical_mission_world.h:1014-1150`), `EnhancedHudSquadMate` top-right strip & `PcPauseMissionDossier` live peer HP/DOWN telemetry (`enhanced_tactical_hud_view.h`, `pc_pause_menu_view.h`, bit-exact 0-peer baselines), full non-sandbox `OOCOOP01` drain/publish + bounded 3-slot non-owning-texture remote peer `.SKA` pose evaluation (`omega_app.{h,cpp}`), fixed `#178`/`#179` (`Alert` `"HOSTILE DOWN"`, FNV-1a squad hash) & `#182`/`#184` (`AdvanceSubtitlesAndRefresh(3500U)`, `.mask=0x4U`, player `{0,-24,0}`), and verified `TestWave51CoopNpcDamageObjectiveSyncAndSquadHudParity` (`OPENOMEGA_TEST_W51_HUD_PNG` clean-room seam, `w51_coop_squad_hud.png` `1147481` bytes visually verified crisp `P2 82%` pill with 0 overlap) + Part 2 `YEMEN1` multi-clip peer `.SKA`; reviewer **PASS** (`0 BLOCKING`, `0 NON-BLOCKING`, `#181`); Debug build (`0` errors, `0` warnings, `13s`) + targeted solo (`#144` `43.18s`, `#153` `8.96s`, `#2` `5.60s`, `#101` `0.05s`, `#100` `0.04s`, `#142` `51.26s`) + full Debug CTest (`202/202`: `194/194` non-private + `8` skipped, `221.18s`, `0` retries + `8/8` opt-in retail disc tests PASS identically on ISO `31.32s` & Extracted Folder `38.93s`, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings, `4m1s`) + `#203` (`3.62s`) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`9.749s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-19 | Wave 52 | Initial Debug build hit `C2039` (`ProjectileHandle::valid` missing, `#193`); `#153` `RunWave52MovieSubtitleTests` checked unbracketed `speaker_tag` vs `DecodeSubScript`'s `[TOKEN]` (`#195`); `#144` minimal `RetailPs2` 2-VUM `MINSK` test uploaded lazy `pickup_mesh_handle` on `G` (`#197`); reviewer (`#198`) caught `BLOCKING-1` (`LoadMovieSubtitlesForStem` left stale `subtitle_queue`/`caption_strip` active over movie frames) plus 2 `NON-BLOCKING` items (local visual throwable Euler vs BVH `PositionOf`, double-bracket `[[SPEAKER]]`) | resolved: added `GameDataService::LoadMovieSubtitles` with strict traversal rejection (`game_data_service.h:539-545`, `.cpp:7875-8100`, `game_data_service_tests.cpp:4665-4767,5995`), `BallisticProjectilePool` throwables + `SpawnRemoteThrowable` + `StepThrowables` + `spawned_handle` keeping `MissionCheckpoint`/`StepWorld` bit-exact (`tactical_mission_world.h:326-351,1186-1430,1605`, `mission_checkpoint_golden_tests.cpp:3075-3198`), wired non-sandbox `G` throwables, `ThrowableToss` UDP sync, BVH-tracked 3D throwable draws (gated cleanly off minimal `RetailPs2`), movie `.SUB` captions with stale-caption clear & bracket stripping, dynamic NPC `WeaponStanceFromArchetypeId`, and `TestWave52NonSandboxThrowablesCoopTossAndMovieSubtitlesParity` (`omega_app.{h,cpp}`, `omega_textured_level_scene_tests.cpp:13429-13678,13742`); reviewer **PASS** (`0 BLOCKING`, `0 NON-BLOCKING`, `#200`); Debug build (`0` errors, `0` warnings) + targeted solo (`#153` `11.05s`, `#101` `0.06s`, `#144` `55.42s`) + full Debug CTest (`202/202`: `194/194` non-private + `8` skipped, `251.05s`, `0` retries + `8/8` opt-in retail disc tests PASS identically on ISO `34.58s` & Extracted Folder `43.04s`, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings) + `#203` (`3.84s`) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`10.701s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-19 | Wave 53 | Reviewer (`#209`) caught `BLOCKING-1` in `OmegaApp::ApplyPlayerAgentVariantLive` (both non-sandbox `omega_app.cpp:29208-29254` and `--3d-sandbox` `L29286-29306`): releasing `mp_remote_peer_pose_slots` *after* rebuilding `mesh_draw_list` left dangling `RenderMeshHandle`s; initial Debug build hit `C4267` narrowing in `OpenPcControlsPageForTest` (`omega_textured_level_scene_tests.cpp:1395`, `#215`); initial `#144` `TestWave53` placed player `z=0.0F` straddling `F000.COL` floor plane (`kMissionPlayerColliderRadius=1.6F`, `#217`) | resolved: extended `RetailUiScreenKey` & `RouteForUi` with 8 verified `NTSC.HOG` archives (`Briefing`/`Dossiers`/`EquipSetup`/`EquipModify`/`OptionsAdvanced`/`Medals`/`Ranks`/`Stats`, preserving `LoadFrontEndScreen` `allow_extended_ui_records=false`, `game_data_service.{h,cpp}`, `game_data_service_tests.cpp:4769-5060`), added zero-heap SDK-safe `ComputeSpatialAudioMix` & `SelectSpatialEmitterClipIndex` (`combat_audio_cues.h:171-292`, `tactical_gameplay_session_tests.cpp:889-962`), added `ComposeRetailSubViewFrame` with `suppress_static_gui_text` & 12-row bounds (`retail_front_end_frame.{h,cpp}`, `retail_front_end_frame_tests.cpp:2501-2687`), unified `TrimSubSpeakerBrackets` across all 4 `.SUB` push sites, wired `.COL` BVH wall-occluded `.POP SND:` ambient emitters, `OptionsAdvanced` (`GAMEOPT2.HOG` with `OptionsMenu` fallback) in `PcControlsPanel` pages 2/3, non-owning-texture `--3d-sandbox` peer `.SKA` pose evaluation, and transactional `old_peer_slots` move-aside/rollback/commit fix (`omega_app.{h,cpp}`, `#211`); verified `TestWave53SpatialSndOcclusionSubBracketsAndDiscUiParity` (`OPENOMEGA_TEST_W53_CONTROLS_PNG` clean-room seam, `w53_controls_page3.png` `1147481` B visually audited: crisp `PAGE 4/4` `VANILLA DISC` with zero PS2 bleed-through); reviewer **PASS** (`0 BLOCKING`, `0 NON-BLOCKING`, `#213`); Debug build (`0` errors, `0` warnings) + targeted solo (`#153` `8.36s`, `#100` `0.05s`, `#179` `4.05s` + `--frames`/`--backdrops`/`--pc-labels`, `#142` `51.65s`, `#144` `47.61s`) + full Debug CTest (`202/202`: `194/194` non-private + `8` skipped, `241.43s`, `0` retries + `8/8` opt-in retail disc tests PASS identically on ISO `33.94s` & Extracted Folder `42.30s`, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings) + `#203` (`3.72s`) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`12.269s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-19 | Wave 54 | Initial Debug build hit `C2039`/`C2065` (`MissionProgressEntry` -> `MissionProgressRecord` at `omega_textured_level_scene_tests.cpp:14123`, `#229`); live retail disc Gate 4 caught `#171 mission_checkpoint_disc_tests` reporting `disc_ui_screens=9/17` identically on ISO & Extracted Folder (`#231`): `4` extended GUI screens (`JOINMIS`/`BRIEFING`/`MEDALS`/`RANKS`) hit 7 additional `Container` GUI widget factories under `allow_extended_ui_records=true`, and `4` screens (`GAMEOPT`/`SHELL`/`GAMEOPT2`/`STATS`) hit `.TDX` textures outside strict canonical `flags=5|7` indexed-4/8 (`indexed8 flg=1`, `indexed4 flg=1`, `32x32 Packed32 flg=4`); visual audit of `w54_pause_agency_tab.png` also caught `EvaluateAgencyMedals` omitting `completed_missions` clamp to `total_campaign_missions` (`FIELD VETERAN` beside `02/02 CLEARED`) | resolved: added 6 clean-room Agency Medals (`campaign_progress.{h,cpp}:671-762`, clamped `completed` to `total_campaign_missions` when `> 0U`, `campaign_progress_tests.cpp:631-641`), `PauseDossierTab` safe stepping/labels (`debrief_objectives.h:169-213`, `tactical_gameplay_session_tests.cpp:964-994`), 4-tab `PcPauseMenuView` with bit-exact Tab `0` & `disc_composed_rgba8` pass-through (`pc_pause_menu_view.h`, `tactical_menu_image_tests.cpp:1250-1357`), app wiring for `[` / `]` / `LEFT` / `RIGHT` tab cycling, `.GUN` `weapon_reload_ms`, medals, & lazy `ComposeRetailSubViewFrame` disc sub-views (`omega_app.{h,cpp}`, `omega_textured_level_scene_tests.cpp:14050-14279`), admitted 7 extended `Container` GUI factories strictly under `allow_extended_ui_records=true` (`frontend_document_decoder.cpp:27-33,419-425`), added `LoadRetailUiScreen`-only `DecodeTdxScopedFrontEnd` -> `DecodeExtendedFrontEndTdxViaStorage` (`<= 256`-color lossless `Indexed8` pack with `> 256` fail-soft skip & overflow-safe budget, `game_data_service.cpp:698-835,2300-2350,2546-2597`, `game_data_service_tests.cpp:5062-5341`, leaving `LoadFrontEndScreen` & `frontend_tdx_decoder.{h,cpp}` untouched), and extended `#171 mission_checkpoint_disc_tests` (`mission_checkpoint_disc_tests.cpp:354-388`) to verify all `17/17` disc UI screens; visually re-audited `w54_pause_agency_tab.png` (`1147481` B: `02/02 CLEARED`, `MEDALS: 2/6 [FIRST DEPLOY, CAMPAIGN CLEAR]`, zero `FIELD VETERAN`, zero overlap); reviewer **PASS** (`0 BLOCKING`, `0 NON-BLOCKING`, `#227`, `#235`); Debug build (`0` errors, `0` warnings) + targeted solo (`#98` `0.07s`, `#153` `8.71s`, `#157` `0.04s`, `#42` `0.03s`, `#100` `0.45s`, `#2` `5.06s`, `#144` `48.36s`) + full Debug CTest (`202/202`: `194/194` non-private + `8` skipped, `233.38s`, `0` retries + `8/8` opt-in retail disc tests PASS identically on ISO `37.13s` & Extracted Folder `42.62s`, **`disc_ui_screens=17/17`**, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings) + `#203` (`4.10s`) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`9.822s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-19 | Wave 55 | Reviewer (`#245`) caught `BLOCKING-1` in `TestWave55` synthetic `make_fnt` (`omega_textured_level_scene_tests.cpp:14445-14466`: glyph stride `18U` vs `kFntV3GlyphRecordBytes=16U`); initial Debug build hit missing `retail_front_end_frame.h` include + `MakeHog` initializer-list conversion (`#251`); initial `#144` `TestWave55` Part A had `AGENT_A` patrol flip `-Y` and fire `Alert` `"HOSTILE ALERTED"` preempting `Action` `"GRENADE BOUNCE"` (`#253`) | resolved: unified `BuildVanillaDiscPanelStyle` across all 5 `VanillaDisc` modals (`OptionsMenu`, `OptionsAdvanced`, `AgentMenu`, `ShellModal`, `MpJoinLobby`) to compose via `ComposeRetailSubViewFrame(..., {.adapt_ps2_text_for_pc = true, .suppress_static_gui_text = true})` including `AgentMenu` chrome without baked PS2 text bleed-through (`omega_app.cpp:26584-26625`, keeping `OptionsAdvanced -> OptionsMenu` fallback), added `agency_medals_line` to `RetailMissionSummaryFrameParams` & `PcDebriefSummary` (bit-exact when empty; mixed into Debrief FNV-1a dirty hash, `retail_front_end_frame.{h,cpp}`, `pc_debrief_view.h`, `omega_app.cpp:31114-31329`, `retail_front_end_frame_tests.cpp:2500-2532`, `tactical_menu_image_tests.cpp:1089-1126`), wired non-sandbox throwable bounce audio cue & `"SFX" "GRENADE BOUNCE"` caption + `throwable_bounce_cues` (`omega_app.h:1756`, `omega_app.cpp:15399-15405`), synced `docs/PC-Controls.md:664-741` with verified Wave 36–54 controls, fixed `#245`/`#251`/`#253` (`kGlyphStride=16U`, `#include`, `AGENT_A` abeam geometry), and visually audited `w55_debrief_medals.png` (`1147481` B: `R8 DIRECTOR`, `RATING 50 / 100`, `02/02 CLEARED BEST 05:05 SCORE 4000`, `MEDALS: 2/6 [FIRST DEPLOY, CAMPAIGN CLEAR]`, clear of `RATING` and footer bar; minor future polish: tighten `rw-20` horizontal padding for 3–6 medal lists); reviewer **PASS** (`0 BLOCKING`, `0 NON-BLOCKING`, `#249`); Debug build (`0` errors, `0` warnings) + targeted solo (`#179` `3.99s` + `--frames`/`--backdrops`/`--pc-labels`, `#2` `5.65s`, `#144` `50.93s`) + full Debug CTest (`202/202`: `194/194` non-private + `8` skipped, `236.42s`, `0` retries + `8/8` opt-in retail disc tests PASS identically on ISO `41.36s` & Extracted Folder `47.31s`, `disc_ui_screens=17/17`, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings) + `#203` (`4.01s`) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`12.055s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-19 | Wave 56 | Reviewer (`#18`) caught 3 `BLOCKING` items (`SeedNonSandboxSixMedalSessionStatsForTest` using nonexistent `rt.session.shots_hit`/`health.current_hp`, `OP_CTRL:` vs `"[OP_CTRL] "` format check in `omega_3d_sandbox_app_tests.cpp`, and missing `in_game_base.has_value()`/`callsign` in Command Center FNV-1a dirty hashes); second review (`#22`) caught manual `completed_mask` bit mutation failing `MissionGraphRuntime::RestoreCheckpoint`; initial Debug builds hit `C2882` (`settings.content` -> `app.config_->GetString("content.opening_movie_member")`, `#28`) and `OwnedRgba8Frame` type typo at `mission_checkpoint_disc_tests.cpp:86` (`#32`); initial Gate 3 hit `#179` gold assertion vs `128/255` GS RGB font atlas scale and `#142` missing `SCUS_972.64` boot placeholder (`#36`); visual QA of `w56_debrief_6medals.png` caught single-line 4-medal truncation (`#39`) and real-disc `1280x896` QA of `cmdcentr_hub_1280x896.png` caught `agency_medals_line` colliding with 3-line `SCORE 36000` plus `ComposeRetailSubViewFrame` `footer_prompt` crossing the retail D-pad icons (`#43`) | resolved: added `CommandCenterSubViewTab` (`debrief_objectives.h`), extended Agency Medal clamping/6-medal tests (`campaign_progress_tests.cpp`), synced `README.md` with verified Wave 36–55 features; added zero-heap `NpcReloadCycleSpec`/`AdvanceNpcVisualReloadCycle` (`combat_audio_cues.h`, `tactical_gameplay_session_tests.cpp`) keeping `TacticalWorldSnapshot`/`CaptureCheckpoint`/`RestoreCheckpoint`/`StepWorld` bit-exact; polished `pc_debrief_view.h` `rw - 20.0F`/`kRw - 10.0F` margins plus `SplitMedalsLineTwoRows` 2-row medal wrap (`w56_debrief_6medals.png` verified zero truncation/overlap); added `agency_medals_line` & `sub_view_tab_hint` to `RetailCommandCenterFrameParams`, `VanillaCommandCenterViewData`, and `TacticalMenuImageModel` (bit-exact when empty; `retail_front_end_frame.{h,cpp}`, `vanilla_fnt_text_renderer.h`, `tactical_menu_image.{h,cpp}`); wired Command Center 4-tab sub-views (`A`/`D`/`Left`/`Right`/`Tab` keeping `[`/`]` zone cycling untouched, lazy-cached `dossiers_screen`/`ranks_screen`, FNV-1a dirty hashes incl. `in_game_base`/`callsign`, reset on exit), `--3d-sandbox` `.POP SND:` BVH-occluded emitters & post-`AdoptLevelContent` startup movie `.SUB` loading (fixing silent no-op on every opening movie launch), per-NPC visual reload pose bucket (isolated from Downed `b==4U`), and env-gated `OPENOMEGA_TEST_W56_DEBRIEF_PNG` + `OPENOMEGA_DISC_UI_DUMP_DIR` (`omega_app.{h,cpp}`, `omega_textured_level_scene_tests.cpp`, `omega_3d_sandbox_app_tests.cpp`, `mission_checkpoint_disc_tests.cpp`); moved `ComposeRetailCommandCenterFrame` `agency_medals_line` to lower-left `gui {-298,-124,160,46}` (`screen x=22..182,y=348..394`), trimmed `campaign_stats_line` width `160->144`, lifted `ComposeRetailSubViewFrame` `footer_prompt` `+24.0F` to `gui top=-144.0F` (`screen y=368..392`), and widened `kSafeWidth=576.0F` (`#45`); visually verified all `17` `1280x896` HD PNGs via `read_file` (`w56_debrief_6medals.png` + `16/16` real-disc UI renders: zero D-pad/SCORE/Marker-11 overlap, zero baked PS2 text bleed-through); reviewer **PASS** (`0 BLOCKING`, `#26`/`#42`/`#47`); Debug build (`0` errors, `0` warnings, `1298` dep records) + targeted solo (`#98`/`#100`/`#101`/`#2`/`#179`+`--frames`/`--backdrops`/`--pc-labels`/`#142`/`#144`/`#153`) + full Debug CTest (`202/202`: `194/194` non-private + `8` skipped, `245.51s`, `0` retries + `8/8` opt-in retail disc tests byte-identical on ISO & Extracted Folder, **`disc_ui_screens=17/17`**, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings) + `#203` (`4.01s`) + fresh Release `TORONTO1` P-05 (`6/6` checks PASS, `non_black_ratio=0.93993`, `bhattacharyya=0.94638` vs `0.94642` Wave 38, zero regression) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`12.478s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-19 | Wave 57 | Initial Debug `#144` run failed `TestWave57` Part 2 (`omega_textured_level_scene_tests.cpp:15279-15284`, `#63`): reused Part 1 `app` lacked `NativePersistence` / confirmed profile+character / `Title` bundle so `ReduceFrontEnd` immediately exited `BriefingRoom` | resolved: added clean-room `kAgencyRankTierCount=8U` / `GetAgencyRankLadderEntry` / `FormatAgencyRankLadderRow` (`campaign_progress.{h,cpp}`, `campaign_progress_tests.cpp`), bumped `#144` `omega_textured_level_scene_tests` CTest `TIMEOUT 60 -> 120` (`CMakeLists.txt:4570`), synced `docs/PC-Controls.md` with Wave 55–57 controls, added shared zero-heap `kThrowableBounceAudioGain=0.32F` / `ShouldEmitThrowableBounceCue` (`combat_audio_cues.h`, `tactical_gameplay_session_tests.cpp`), widened `ComposeRetailMissionSummaryFrame` `"select"` prompt & 2-row `SpacesAndExplicitNewlines` `agency_medals_line` (bit-exact when empty), added `FormatCompactCommandCenterMedalsText` (`ALL EARNED` / `VIEW: MEDALS TAB`) inside `{-298,-124,182,50}` (`retail_front_end_frame.{cpp}` + `retail_front_end_frame_tests.cpp`), widened `ComposeRetailSubViewFrame` `kSafeWidth=592.0F`, cached & wired `EquipModify` (`EQMODIFY.HOG`) toggle on `R` in Pause `Loadout`, wired `R` toggle `MEDALS`<->`RANKS` (`R1..R8` ladder) in Command Center `Medals`, closed `--3d-sandbox` throwable bounce cue parity (`throwable_bounce_cues` + `[SFX] GRENADE BOUNCE`), extended `OPENOMEGA_DISC_UI_DUMP_DIR` to `17` real-disc `1280x896` PNGs (`pause_eqmodify_1280x896.png` + populated `cmdcentr_ranks_1280x896.png` + distinct `OPERATION ALPHA` Hub titles), and isolated Part 2 `app_cc` with `NativePersistence` + confirmed profile/character (`#65`); visually inspected 6 refreshed `1280x896` HD PNGs via `read_file` (zero `...` truncation, zero overlap across Hub/Medals/Ranks/Pause/EQMODIFY/Summary); reviewer **PASS** (`0 BLOCKING`, `#61`/`#67`); Debug build (`0` errors, `0` warnings, `1298` dep records) + solo (`#98`/`#100`/`#101`/`#2`/`#179`+`--frames`/`--backdrops`/`--pc-labels`/`#142`/`#144` `52.23s`/`#153` `7.75s`) + full Debug CTest (`202/202`: `194/194` non-private + `8` skipped, `223.98s`, `0` retries + `8/8` opt-in retail disc tests byte-identical on ISO & Extracted Folder, **`disc_ui_screens=17/17`**, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings) + `#203` (`3.90s`) + fresh Release `TORONTO1` P-05 (`6/6` checks PASS, `non_black_ratio=0.93993`, `bhattacharyya=0.94638` vs `0.94642` Wave 38) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`9.642s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-19 | Wave 58 | Reviewer (`#78`) caught `BLOCKING` `C2039`/`C2653` (`sb.mission_graph->mission_status()` / `MissionStatus` -> `Outcome()` / `MissionOutcome` at `omega_app.cpp:33757-33760`); initial Debug build caught duplicate `NonSandboxActiveLoadoutSlot` (`C2535` at `omega_textured_level_scene_tests.cpp:1561`) and 9 unwrapped `std::optional<std::uint8_t>{0U/1U/2U}` sites triggering `C4244` `/W4 /WX` (`#83`); initial `#144` `TestWave58` Part 2 uncovered pre-existing synthetic font-fixture bug in `MakeSyntheticVanillaFontTitleBundle()` (`omega_textured_level_scene_tests.cpp:10087-10097`, `#87`): `Indexed8` atlas only had 2 palette entries (failing `ValidateRetailFrontEndTexture` so all glyphs drew as identical untextured white boxes) and `kGlyphCount=64` omitted `|` and `a..z` | resolved: hardened 6 near-ceiling CTest `TIMEOUT`s (`#2` `10->30`, `#24` `30->60`, `#109` `5->15`, `#142/#143` `120->180`, `#144` `120->180`, `#179/#180/#181` `10->30` in `CMakeLists.txt`, `test_ci_timeout_contract.py` `4/4 OK`), lifted `ComposeRetailMissionSummaryFrame` 3-row `agency_medals_line` inside the dark-blue inner box (`top=-44/-62/-80`, `height=52.0F`, `bottom<=356`, empty bit-exact; `retail_front_end_frame.cpp`, `retail_front_end_frame_tests.cpp`), added zero-heap `kLoadoutPreviewSlotCount`/`StepLoadoutPreviewSlot`/`LoadoutPreviewSlotLabel` (`combat_audio_cues.h`, `tactical_gameplay_session_tests.cpp`), wired read-only `Q`/`E` weapon-slot preview (`loadout_preview_slot`, never mutating live `active_slot`) into Pause `Loadout` `EQSETUP`/`EQMODIFY`, enriched Command Center `BRIEFING.HOG` (per-sector `status`/`best_score`/`best_time`/`checkpoints`) & `DOSSIERS.HOG` (career totals + FNV-1a dirty hashes), closed `--3d-sandbox` Pause Dossier (`dossier.available`) & NPC visual reload pose cycle (`npc_visual_reload_states` outside `SandboxCheckpoint`), and fixed `#80`/`#85`/`#89` (256-entry `Indexed8` palette + 94 uniquely encoded printable-ASCII glyphs in `MakeSyntheticVanillaFontTitleBundle()`); visually inspected refreshed `summary_debrief_1280x896.png` & `cmdcentr_hub_1280x896.png` via `read_file` (`GHOST]` cleanly padded inside inner box); reviewer **PASS** (`0 BLOCKING`, `#82`/`#91`); Debug build (`0` errors, `0` warnings, `1298` dep records) + solo (`#100`/`#179`+`--frames`/`--backdrops`/`--pc-labels`/`#2`/`#24`/`#109`/`#142`/`#144` `52.94s`/`#153` `7.90s`) + full Debug CTest (`202/202`: `194/194` non-private + `8` skipped, `222.29s`, `0` retries + `8/8` opt-in retail disc tests byte-identical on ISO & Extracted Folder, **`disc_ui_screens=17/17`**, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings) + `#203` (`3.52s`) + fresh Release `TORONTO1` P-05 (`6/6` checks PASS, `non_black_ratio=0.93993`, `bhattacharyya=0.94638` vs `0.94642` Wave 38) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`9.656s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-20 | Wave 59 | Baseline `1280x896` real-disc visual QA caught `VanillaDisc` bottom footer text overlapping retail PS2 controller glyphs (`y >= 396`) across `PcMovieBrowser` (`ShellModal`), `PcSaveSlotsPanel` (`AgentMenu`), and `PcMpLobbyPanel` (`MpJoinLobby`); reviewer (`#19`) caught 2 `BLOCKING` items (`omega_3d_sandbox_app_tests.cpp:14796-14803` silent no-op `if (SeedSandboxCameraForwardSpatialEmitterForTest)` guard and incomplete `RefreshPcPauseMenuPanel` FNV-1a dirty hash at `omega_app.cpp:34757-34816`) plus 2 `NON-BLOCKING` items (`Briefing` `selected_row` clamp `3U->1U` and mid-reload sandbox slot swap); initial Debug builds hit 1 `C4244` narrowing (`omega_app.cpp:16847` `std::uint8_t{1U}`, `#24`) and 1 `C2039` typo (`QueueLocalCoopEvent`, `#27`), and initial `#144` solo run caught missing `RefreshIpcaPreviewDirectForTest` after clearing preview mode (`L15941`, `#30`) | resolved: synced `docs/PC-Controls.md`, `README.md`, and `docs/03-Milestones.md` (`E-XXXX` evidence ledger intact); brought `CustomIpca`/WCAG & unmounted `VanillaDisc` Pause `3:LOADOUT` to parity with `[PREVIEW]` badge, full `EQMODIFY` `.GUN` ballistics (`BARREL`/`SPREAD`/`RELOAD`/`CURVE SOURCE`), and Tab 2 `Q/E`/`R` footer hints (`pc_pause_menu_view.h`, shared `FormatGunBarrelLengthLabel`/`ComputeGunSpreadDegrees` in `combat_audio_cues.h`); wired live `CustomIpca`/WCAG & unmounted `VanillaDisc` Command Center 4-tab sub-views (`BRIEFING` per-sector stats, `MEDALS`, `R` `RANKS` `R1..R8`, `DOSSIER` totals; `tactical_menu_image.{h,cpp}`, `vanilla_fnt_text_renderer.h`, `omega_app.{h,cpp}`) while preserving `SameTextureResidency` 0-new-texture guard (`#135` `14.63s`); lifted `VanillaDisc` footers cleanly clear of `y >= 396` PS2 glyphs + shrink-fit/badge-clamp/button-centering across `pc_movie_view.h`, `pc_save_slots_view.h`, and `pc_mp_lobby_view.h`; added `"movie_browser"` alias and sub-state `OPENOMEGA_PREVIEW_IPCA_VIEW` tokens (`pause_loadout`/`pause_eqmodify`/`briefing_sub`/`briefing_medals`/`briefing_ranks`/`briefing_dossier`); upgraded `--3d-sandbox` `SandboxIsoNpcVariant` to 4 pose slots (`extra_pose_gpus[3]`, isolated `Downed` slot, `StepActorPoseBlend`, reload-exit `npc_skin_dirty` fix), sidecar `.GUN` curves + `RecoilKickState` + NPC/Co-Op muzzle flash strictly outside `SandboxCheckpoint`/`ComputeSandboxSceneId`, player `.SKA` `SelectActorClipIndex` (with crouched/standing reload & moving-aim preference in `actor_pose_blend.h`), and camera-forward smooth-overhead (`std::hypot(horiz, |dz|*0.5F)`, bit-exact at `dz==0`) spatial audio; fixed all review/build/test items (`#21`/`#26`/`#29`/`#32`); directly visually inspected 13 baseline (`TORONTO1`/`MINSK`/`TOKYO` + 10 UI) and 8 refreshed `1280x896` PNGs via `read_file` (confirming zero `VanillaDisc` PS2 glyph overlaps and crisp `CustomIpca`/WCAG `EQMODIFY`/`BRIEFING`/`RANKS`/`DOSSIER`); reviewer **PASS** (`0 BLOCKING`, `#22`/`#33`); Debug build (`0` errors, `0` warnings, `1298` dep records, `0` foreign) + solo (`#2` `9.38s`, `#100` `0.06s`, `#101` `0.05s`, `#135` `14.63s`, `#142` `55.76s`, `#144` `58.92s`) + full Debug CTest (`202/202`: `194/194` non-private + `8` skipped, `239.13s`, `0` retries + `8/8` opt-in retail disc tests byte-identical on ISO `36.32s` & Extracted Folder `41.62s`, **`disc_ui_screens=17/17`**, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings) + `#203` (`4.18s`) + live Release `TORONTO1` P-05 (`6/6` checks PASS, `non_black_ratio=0.93993`, `bhattacharyya=0.79103..0.96877`) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`12.932s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-20 | Wave 60 | Full audit of all 54 Codex PRs (`#1`–`#118`) and local `codex/*` branches confirmed `0` dropped commits and surfaced 4 non-sandbox parity gaps from Codex (`01a8fac`, `98a85f7`, `6150e06`, `c956fe0`/`940b7ea`); reviewer (`#48`) caught 2 `BLOCKING` items (`RefreshEnhancedTacticalHud()` omitting `!tactical_runtime->checkpoint_prompt_open` at `omega_app.cpp:35991-35995`, hiding the `R3` prompt behind Enhanced HUD, and silent no-op `if` guard on opaque `cutout_fade` check at `omega_textured_level_scene_tests.cpp:16220-16224`) plus 1 `NON-BLOCKING` item (duplicate `PlayNonSandboxUiSwitchAudio()` on `NextMission` fallthrough at `omega_app.cpp:32252`); initial `#144` solo run (`#53`) caught `TestWave60` injecting Pause Click #1 on `OpenPauseMenu()`'s intentional `RequestControlReset()` frame without a `step_zero()` settle frame (`L16324-16327`) | resolved: wired Codex `MountedCameraGeometry::ShortenArm` + `IsCutout(slot)` foreground `cutout_fade{fade_center, 4.0F}` (off on `F11` `.POP CAM:`/opaque/co-op) into non-sandbox `BuildTexturedLevelScenePresentation`/`BuildNonSandboxThirdPersonFollowCamera`/`ApplyTexturedLevelSceneCameraTo` (`omega_app.{h,cpp}`); wired Codex `KeepMountedGroundContact` per substep into `TacticalMissionWorld::StepCharacterSubstepped` (`tactical_mission_world.h`, NPC stepping untouched; `TestWave60DownhillGroundContactRetentionJumpDropAndCheckpointReplay` in `mission_checkpoint_golden_tests.cpp`); extended Codex unbound controller `R3` paused checkpoint prompt (`ControlsInputMode::Checkpoint`, `South` Save / `West` Load via `RestoreNonSandboxCheckpoint` / `East` Cancel / focus-loss cancel, Enhanced HUD hidden while open) to non-sandbox play (`omega_app.{h,cpp}`); added pure half-open `PcPauseMenuHitAt`, `PcSaveSlotsHitAt`, and `PcDebriefHitAt` (zero rasterizer changes, `CustomIpca`/WCAG & `VanillaDisc`/`disc_composed` aware, `TestWave60MouseHitAtParity` in `tactical_menu_image_tests.cpp`) and wired letterbox-aware `modal_mouse_input` click routing preserving `--fixed-capture-step` & `2e321b5` OS pointer isolation; synced `docs/PC-Controls.md` & `README.md`; fixed all review/test items (`#50`/`#55`); directly visually inspected 4 Wave 60 `1280x896` 3D PNGs via `read_file` (`TORONTO1`/`MINSK`/`TOKYO` + non-sandbox `TORONTO1` ambulance street follow-cam: zero camera clipping/artifacts); reviewer **PASS** (`0 BLOCKING`, `#51`/`#56`); Debug build (`0` errors, `0` warnings, `1298` dep records, `0` foreign) + solo (`#2` `9.89s`, `#101` `0.11s`, `#139` `9.51s`, `#135` `16.25s`, `#142` `64.22s`, `#144` `66.49s`) + full Debug CTest (`202/202`: `194/194` non-private + `8` skipped, `260.39s`, `0` retries + `8/8` opt-in retail disc tests byte-identical on ISO `38.26s` & Extracted Folder `44.69s`, **`disc_ui_screens=17/17`**, `errors=0`, `mismatches=0`, **`replay_matches=18`**), Release static-CRT (`0` errors, `0` warnings) + `#203` (`4.28s`) + live Release `TORONTO1` P-05 (`6/6` checks PASS, `non_black_ratio=0.93993`, `bhattacharyya=0.79103..0.96877`) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`11.211s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-20 | Wave 61 | Initial Debug build hit 1 `C2535` duplicate `NonSandboxAudioAttached` helper (`omega_textured_level_scene_tests.cpp:1967-1972`, `#73`); initial `#144` solo run (`#78`) caught `TestWave61` tapping `SDL_SCANCODE_RETURN` before `F1` checks (exiting `DiagnosticPlay` to `Title` via `ReduceFrontEnd` before `F1` ran); multi-level `1280x896` non-sandbox visual QA (`MINSK`/`BELARUS1`/`YEMEN2`/`TOKYO`) noted overhead `PNT:` highlight clipping on white arctic suit (`BELARUS1`/`TOKYO`) for future shader/lighting follow-up | resolved: added physical unmodified `SDL_SCANCODE_F1` `level_details_toggle_pressed` edge (`sdl_input_service.{h,cpp}`) avoiding `kFrontEndPrimaryAction` (`Enter`/`South`) collision; wired Codex P-02 `F1` `LevelDetailsView` + `F5` indexed `LevelAudioPreview` (`max_clips=32`, single scratch slot with atomic detach/unload/load/re-attach, `F3` LOCAL/SHARED toggle, `Escape`/`F1` close masking `ReduceFrontEnd`, Enhanced HUD & caption hiding, `0`-leak `details_texture` teardown) and `MountedCameraGeometry::FarPlane` into non-sandbox play (`omega_app.{h,cpp}`, `TestWave61NonSandboxLevelDetailsAndIndexedAudioPreviewParity` in `omega_textured_level_scene_tests.cpp`); widened `kKnownFrontEndButtonIdentifiers` to 3 published routes (`newagent`/`loadagent`/`options`, preserving inline `char[]` pointer borrowing) and de-duplicated literals in `omega_app.cpp` (`front_end_screen_survey.h`, `front_end_screen_survey_tests.cpp`, `docs/08-Retail-Front-End-Presentation-Scope.md`); made Pause Tab `0` 4-tab header strip (`1:OBJ..4:AGENCY`) always visible aligned 1:1 with `PcPauseMenuHitAt` in `CustomIpca`/WCAG and unmounted `VanillaDisc` (`pc_pause_menu_view.h`, `TestWave61PauseTab0HeaderBar` in `tactical_menu_image_tests.cpp`); synced `docs/PC-Controls.md` & `README.md`; fixed `#73`/`#78` (`#74`/`#80`); directly visually inspected 4 multi-level non-sandbox 3D PNGs (`MINSK`/`BELARUS1`/`YEMEN2`/`TOKYO`) and 2 refreshed Pause Tab `0` `1280x896` PNGs (`CustomIpca` + WCAG) via `read_file`; reviewer **PASS** (`0 BLOCKING`, `#71`/`#77`/`#81`); Debug build (`0` errors, `0` warnings, `1298` dep records, `0` foreign) + solo (`#172` `0.26s`, `#173` `0.08s`, `#2` `11.60s`, `#150` `0.17s`, `#135` `16.87s`, `#142` `66.71s`, `#144` `64.70s`) + full Debug CTest (`202/202`: `194/194` non-private + `8` skipped, `262.62s`, `0` retries + `8/8` opt-in retail disc tests byte-identical on ISO `38.63s` & Extracted Folder `44.28s`, **`disc_ui_screens=17/17`**, `errors=0`, `mismatches=0`, `replay_matches=18`), Release static-CRT (`0` errors, `0` warnings) + `#203` (`4.07s`) + live Release `TORONTO1` P-05 (`6/6` checks PASS, `non_black_ratio=0.93993`, `bhattacharyya=0.79103..0.96877`) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`11.321s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-20 | Wave 62 | Wave 61 multi-level `1280x896` QA exposed 3 visual defects (`BELARUS1`/`TOKYO` `#FFFFFF` white arctic suit `PNT:` blowout, `BELARUS1` `1.6m` knee-deep `.SKM` NPC floor sink + crouched-clip X/Y stretch/double-squash, and `YEMEN2` flat unlit yellow `INV:` pickup cubes); reviewer (`#94`) caught 3 `BLOCKING` compile items (`RefreshLevelDetails` -> `ShowLevelDetails` with `audio_preview.dirty = true` at `omega_app.cpp:29032-29037`, `floor_hit->point.z` -> `probe_z - floor_hit->distance` at `L20059-20074`, duplicate `CaptureNonSandboxWorldSnapshotForTest` at `omega_textured_level_scene_tests.cpp:2010-2020`) + 1 `NON-BLOCKING` (`noexcept` zero-alloc `IsCrouchAnimationClipName`); Gate 3 solo runs (`#99`) caught full-mag `reload_pressed` in `TestWave62SandboxBindPoseCrouchGuardAndHudParity` (`omega_3d_sandbox_app_tests.cpp:14982-14984`) and pre-existing `z = 0.0F` player spawn in `TestWave52` (`omega_textured_level_scene_tests.cpp:14103-14104,14228-14229`, exposed once `SnapNpcFloorZ` properly lifted `AGENT_A` above `F000.COL`) | resolved: added directional half-Lambert `pt_ndotl`, stacked-light shoulder compression (`point_accum / (1 + 0.85 * point_accum)`), and toned actor `point_scale` strictly on `input.VertexOnly <= 0.5f` (`shaders/openomega/mesh_textured.frag.hlsl`, DXIL regenerated via signed Windows SDK `10.0.26100.0\x64\dxc.exe` -> `mesh_textured.frag.dxil.h`, `12112` B; `VertexOnly > 0.5f` & `point_light_count == 0` bit-exact); added `SnapNpcFloorZ` (Z-up `.COL` `normal.z > 0.5F` -> `floor_z + 1.6F`, Y-up untouched) in `tactical_mission_world.h` (`TestWave62PopNpcZUpFloorSnapGroundingAndCheckpointParity` in `mission_checkpoint_golden_tests.cpp`), bind-pose `norm_scale` + `active_clip_is_crouch` double-squash guard in `omega_app.{h,cpp}`; replaced flat pickup cube with beveled olive/slate/amber `BuildTacticalSupplyCaseMesh()` reusing `sky_dome_texture` under `EnhancedPc` (`0` extra GPU slots, `.COL` floor-grounded visual Z without mutating `MissionPickupState::position`); added smooth non-sandbox `aim_camera_blend` FOV zoom (`0.92 -> 0.72` / `0.58` `Marksman`, outside `TacticalWorldSnapshot`), HUD `crouching`/`reloading`/`reload_progress`/`reticle_spread_px` across `CustomIpca`/WCAG & `disc_composed_rgba8` (`VanillaDisc`, mixed into FNV-1a dirty hash), and `LevelDetailsData` `vanilla_style`/`vanilla_font`/`non_sandbox_mode` parity (`enhanced_tactical_hud_view.h`, `level_details_view.h`, `tactical_menu_image_tests.cpp`, `omega_textured_level_scene_tests.cpp`, `omega_3d_sandbox_app_tests.cpp`); synced `docs/PC-Controls.md` & `README.md`; fixed `#94`/`#99` (`#96`/`#101`); directly visually inspected 8 refreshed `1280x896` PNGs via `read_file` (`BELARUS1`/`TOKYO` smooth shaded folds `pure_white_ratio=0.00000` on `TOKYO`, `BELARUS1` NPC boots flush on floor, `YEMEN2-enhanced_pc` beveled grounded olive-slate-amber supply cases, `MINSK`/`TORONTO1` clean); reviewer **PASS** (`0 BLOCKING`, `#97`/`#102`); Debug build (`0` errors, `0` warnings, `1298` dep records, `0` foreign) + solo (`#135` `2.66s`, `#2` `10.75s`, `#101` `0.05s`, `#140` `14.49s`, `#142` `59.74s`, `#144` `66.01s`) + full Debug CTest (`202/202`: `194/194` non-private + `8` skipped, `275.93s`, `0` retries + `8/8` opt-in retail disc tests byte-identical on ISO `53.47s` & Extracted Folder `63.90s`, **`disc_ui_screens=17/17`**, `errors=0`, `mismatches=0`, **`replay_matches=18`**), Release static-CRT (`0` errors, `0` warnings) + `#203` (`5.68s`) + live Release `TORONTO1` P-05 (`6/6` checks PASS, bit-exact `non_black_ratio=0.93993`, `bhattacharyya=0.79141..0.96880`) + clean-machine `--zip` (`6/6`, `entries_verified=11`, `sha256_verified=true`, `gpu_smoke_ok=true`) & `--install-tree` (`6/6`, `entries_verified=10`, `gpu_smoke_ok=true`), Python `623/623` (`16.908s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-20 | Wave 63 | Baseline `1280x896` visual QA across 35 PNGs (`10` retail levels x 2 presets + `15` UI previews) exposed 5 real visual defects: `MYANMAR` `EnhancedPc` `sky_dome_mesh` drawing after `AlphaBlend` foliage (erasing outer feathery leaves into solid black diamond quads), `UKRAINE`/`MYANMAR` `EnhancedPc` bright daytime sky blowout on night missions (`UKRAINE` `mean_luma=115.97` vs `41.78` retail via white `1x1` sky dome running through `EnhancedLighting`/Reinhard + fog-only `daylight_t`), `TORONTO2` low overhead ceiling beam cutting off operative head, fast-capture frame-0 HUD race (`ITALY`/`MYANMAR`/`TORONTO3`/`CHECHNYA`), and `PcControlsView` `VanillaDisc` bottom footer overlapping retail PS2 D-pad/Triangle glyphs (`y >= 396`) + `CustomIpca` `"ACTIONS AND EQUIPMENT"` touching `[PAGE 1/4]` + non-sandbox `level_details` preview leaving `preview_count=0U` (plus `BELARUS2` visual-only `.VUM` blades around spawn logged for Wave 64); initial Debug builds hit missing `pc_debrief_view.h`/`pc_pause_menu_view.h` includes (`#23`), 3 test-file compile typos (`#27`), `main()` stack overflow in `omega_render_mesh_draw_list_tests` (`#32`), 23 sandbox `6/9` mixer clip-count checks (`#32`), `ClearNonSandboxDebriefForTest` omitting `RefreshEnhancedTacticalHud()` (`#32`), and Wave 32 single rear-wall spawn test triggered when `init_arm < 4.0F` (`#49`); reviewer (`#26`) caught `BLOCKING-1` stationary-mouse Debrief hover wipe in `HandleNonSandboxDebriefMouseHover` + `NON-BLOCKING-1` previewed modal focus-loss hover clear | resolved: reordered `sky_dome_mesh` (`RenderMeshDrawCommand::unlit_sky = true`, `sizeof == 160U` `static_assert`, packed into `FragUniforms.CameraWorldPosAndRim.w`, `mesh_textured.frag.hlsl` + signed Windows SDK `10.0.26100.0\x64\dxc.exe` regenerated `mesh_textured.frag.dxil.h` `12,212` B; `unlit_sky == false` bit-exact) to emit between `OpaqueCutout` and `AlphaBlend`/`Additive`/`Subtractive` in both non-sandbox and `--3d-sandbox` (`MYANMAR` feathery foliage restored `63.34 -> 39.43`); anchored `EnsureSkyDomeMesh` to `scene_clear_color` (`UKRAINE` night sky `115.97 -> 63.86`); moved `BuildNonSandboxThirdPersonFollowCamera` overhead normal-gated ceiling-beam duck (`eye.z >= feet_z + 3.4F`, proportional `target.z`) after `ShortenArm` (`TORONTO2` clean head/stairwell framing); initialized `RefreshEnhancedTacticalHud()` on scene adopt (`ITALY` frame-0 HUD fixed); added radial `.COL` + `INL:` cover-box spawn clearance in `tactical_mission_world.h` (strictly preserving `TacticalWorldSnapshot`/`18/18` replay) and `init_chest < 6U` visual-pocket `camera_geometry` guard in `omega_app.cpp`; lifted `PcControlsView` `VanillaDisc` footer clear of `y >= 396`, widened `"ACTIONS AND EQUIPMENT"` gap, removed Page 4 duplicate `[ESC] DISCARD`, shifted `LevelDetailsView` `CLIP X/Y` to `x=140F`, added zero-regression mouse hover highlights across `PcPauseMenuView`/`PcSaveSlotsView`/`PcDebriefView`/`LevelDetailsView` (default `{}`/`None` bit-exact, FNV-1a dirty-hashed, `2e321b5` OS pointer isolation preserved), added `controls_page2..4` preview tokens & populated non-sandbox `level_details` audio preview, added `CreateAgent` held-yaw + `LB`/`RB` cycling & `BriefingRoom` `LB`/`RB` + 4-tab mouse hit-testing; closed Track C parity via `CombatAudioCueKind::WeaponSwitch`, `ComputeFootstepCadence`, `ComputeRecoilRecoveryRate` (`combat_audio_cues.h`), `OOPOSE01` v1 `kSandboxPoseFlagAiming` (`0x40`) / `kSandboxPoseFlagReloading` (`0x80`) keeping 60B wire & `0x30U` `InvalidFlags`, non-sandbox crouch/cover camera drop & cover-peek shoulder shift + recoil around `view_target`, `--3d-sandbox` weapon-switch/reload/dry-fire parity keeping exact `6/9` clip budget, and synced `docs/03-Milestones.md` (Wave 12–63), `docs/PC-Controls.md`, and `README.md`; fixed all review/build/test items (`#24`/`#28`/`#34`/`#35`/`#41`/`#42`/`#53`); directly visually inspected 35 baseline + 24 after1 + 7 after2 `1280x896` PNGs via `read_file`; reviewer **PASS** (`0 BLOCKING`, `#29`/`#36`/`#46`/`#54`); Debug build (`0` errors, `0` warnings, `0` foreign deps) + solo (`9/9` PASS) + full Debug CTest (`202/202`: `194/194` non-private PASS + `8` skipped, `282.16s`, `0` retries + `8/8` opt-in retail disc tests byte-identical `diff=0` on ISO `42.34s` & Extracted Folder `52.44s`, **`disc_ui_screens=17/17`**, **`replay_matches=18`**, `errors=0`, `mismatches=0`), Release static-CRT (`0` errors, `0` warnings, `180.97s`) + `#203` (`5.46s`) + live Release `TORONTO1` P-05 (`6/6` PASS, `non_black_ratio=0.93993`, `bhattacharyya=0.95629`) + clean-machine `--zip` (`6/6`, `11` entries, `sha256_verified=true`, `gpu_smoke_ok=true`, `2.12s`) & `--install-tree` (`6/6`, `10` entries, `gpu_smoke_ok=true`, `1.71s`), Python `623/623` (`14.665s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-20 | Wave 64 | Completed `18/18` retail level `1280x896` QA (`w64_baseline` 16/16: `KYRGSTAN`/`LORELEI`/`ZURICH`/`MNTNEGR1`/`TRAINING` + post-Wave-63 `TORONTO1`/`MINSK`/`TOKYO`); `BELARUS2` yaw escaped diagonal blade (`16.05 -> 20.51` retail / `32.37 -> 36.18` enhanced) while remaining outer `.VUM` blades (`PLR:[0]` passed `2.5m` pinhole check before `NOD:` escape) plus `KYRGSTAN`/`TRAINING`/`MNTNEGR1` spawn-yaw/chair-prop queued together for Wave 65; initial Debug builds hit `m.label` on `PcPauseMissionEntry` (`#75`), `VanillaGlyphUvRect` designator order & `RasterizePcMovies` signature (`#79`), missing `omega::app::` qualification (`#84`), and `WriteMountedLevel` arg count (`#87`); targeted solo runs (`#91`) caught a real double-sided arch-roof snap in `SnapNpcFloorZ`, `PcMpLobbyHitAt` `Row3` probe at `(100,280)`, a real non-sandbox `!initialized_from_pop` floor-tunneling bug (`spawn_position[2] = 0.0F` missing `+kMissionPlayerColliderRadius`), a pre-existing dead `W16-2b` v70 POP fixture exposed by removing all 10 silent-noop `if` test guards, and `MakeEnhancedPc` 3-texture teardown delta (`environment` + `HUD` + `sky_dome`); Gate 5 temporarily paused on host RAM `[STOP]` (`1.5G` free under unrelated `python.exe 44392` `32.5G`) before resuming cleanly at `[CAUTION]` (`3.1G` free, `-j 1`) | resolved: added `CombatAudioCueKind::{Jump,Land}` (`kCombatAudioCueCount=14U`) + `ComputeLandingAudioGain` (`combat_audio_cues.h`), `EvaluateMissionParRating`/`FormatMissionParDelta` (`campaign_progress.{h,cpp}`, zero `OOCAMP01` schema change), transient `TacticalWorldStepResult::{player_jumped,player_landed,player_landing_speed,npc_re_alerted}` + `NonSandboxThrowableStepResult::{last_bounce_pos,alerted_npc}` + `SnapNpcFloorZ` upward ceiling-cap probe & `RaycastWalkableZFloorDown` + `2.2m` CQB cover break (`tactical_mission_world.h`, `TacticalWorldSnapshot`/`18/18` replay bit-exact); extended `PcDebriefHitAt` with shared `ComputeVanillaDebriefFooterSpans` (`.FNT` + gamepad widths 1:1), added `PcMovie` `VanillaDisc` hover fill preserving `(24,104+row*28)`, `PcMpLobby` `ServerRow0..3` hit+hover, `enhanced_tactical_hud_view.h` `disc_composed_rgba8` `target_locked` + `[R] RELOAD`/`EMPTY` cue (`std::copy` bit-exact otherwise); wired `CreateAgent` pill click & mouse-drag turntable, non-sandbox `LoadAgent` 8-slot paging (`load_agent_slot_page_ 0..2`), `BriefingRoom` `CommandCenterHitAt`, `PcMovieBrowser` stationary hover fix, `PcMpLobby` keyboard/focus-loss hover clear + `ServerRow0..3`, non-sandbox `Jump`/`Land` & throwable bounce pan + `--3d-sandbox` crouch-toggle cue (exact `6/9` mixer clip budget), `ReleaseDiagnosticScenePresentation` `CloseSaveSlotsPanel(false)`/`ClosePauseMenu(false)`, FNV-1a dirty-hash fixes (`weapon_label`, Debrief objective contents + `0xFFU` delimiters), `!initialized_from_pop` floor ground (`omega_app.cpp:21566-21591`), waist+chest+`!init_col_arm_blocked` `.VUM` escape (`mounted_camera_geometry.h` intentionally untouched to keep `mounted_camera_tests` fail-closed caps); replaced all 10 silent-noop `if` test guards with explicit `Check(...)` (`6` in `omega_textured_level_scene_tests.cpp` + `4` in `omega_3d_sandbox_app_tests.cpp`); synced `analysis/formats/DECODER-COVERAGE.md` §4, `docs/03-Milestones.md`, `docs/PC-Controls.md`, and `README.md`; fixed all build/test items (`#76`/`#80`/`#85`/`#89`/`#92`/`#94`/`#96`); directly visually inspected 16 `w64_baseline` + 3 `w64_after` `1280x896` PNGs via `read_file`; reviewer **PASS** (`0 BLOCKING`, `0 NON-BLOCKING`, `#77`/`#98`); Debug build (`0` errors, `0` warnings, `0` foreign deps) + solo (`10/10` PASS) + full Debug CTest (`202/202`: `194/194` non-private PASS + `8` skipped, `296.17s`, `0` retries + `8/8` opt-in retail disc tests byte-identical `diff=0` on ISO `42.91s` & Extracted Folder `50.08s`, **`disc_ui_screens=17/17`**, **`replay_matches=18`**, `errors=0`, `mismatches=0`), Release static-CRT `-j 1` (`0` errors, `0` warnings, `278.48s`) + `#203` (`4.93s`) + live Release `TORONTO1` P-05 (`6/6` PASS, `non_black_ratio=0.93993`, `bhattacharyya=0.95629`, `8.84s`) + clean-machine `--zip` (`6/6`, `11` entries, `sha256_verified=true`, `gpu_smoke_ok=true`, `2.78s`) & `--install-tree` (`6/6`, `10` entries, `gpu_smoke_ok=true`, `1.77s`), Python `623/623` (`15.182s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-20 | Wave 65 | Debug build iterations caught `command.primary`/`cancel` on `RetailFrontEndNavInput` (`#115`, fixed with `command.accept || command.back`), `Snapshot`/`RestoreSnapshot` on `TacticalMissionWorld` (`#121`, fixed with `CaptureCheckpoint`/`RestoreCheckpoint`), two real bugs exposed by `TestWave65` (`#125`/`#127`: `mounted_ground.h` `0.15*r` drop cap below `0.352m` substep drop on `~29 deg` ramp -> raised to `0.28F`; `tactical_mission_world.h:4452` second cover-arrival path omitting `result.npc_entered_cover = true`), and `TestWave65` fixture alignment (`#125`/`#131`/`#135`/`#139`: per-cell `F00i.COL` + `SKY:/PNT:/DIR:/ENV:` markers + `NativePersistence` + `MTRL` metadata + canonical `TORONTO1` path + 2-cell VUM activation + `VanillaDisc` Row 5 probe + `cover_cycle_seconds=1.60F` + idle `25ms` tick & `ClearSubtitlesForTest`); `w65_after` visual QA (`9/9` `1280x896` PNGs) confirmed `BELARUS2` outer `.VUM` canopy pocket (`mean_luma=18.04` retail / `39.86` enhanced) and `TRAINING` concrete alcove doorway yaw (`mean_luma=26.80` retail / `51.03` enhanced) remain open for Wave 66 | resolved: added unified spawn/frustum polish (`omega_app.cpp:21365-21775`: `BELARUS2` full-span lens cone + `>=3/16` yaws, `MNTNEGR1` 4 diameter chords + `0.85m`/`1.35m` nudge, `KYRGSTAN`/`TRAINING` 24-yaw + `NOD:` open-sightline pass), `TacticalBriefingHover` / `VanillaCommandCenterHover` / `RasterizeCreateAgentVariantPillRgba8(..., hover_half)` + FNV-1a dirty hashes + `2e321b5` OS pointer isolation, transient `npc_entered_cover`/`npc_flanked_out_of_cover`/`npc_suppressed` + peek suppression ducking to Hide + non-sandbox audio/caption cues (`tactical_mission_world.h`, snapshots untouched), `mounted_ground.h` `min_normal=0.85F`/`drop=min(r*0.28F, travel*0.62F)`, `!impl_` -> `ForeignService` in `game_data_service.cpp` (`L6600, L7957`), `tools/launch_openomega_smoke.py` `native-play` mode + `--preset`/`--ui-style`/`--hires` (keeping `native-level`/P-05 bit-exact), and synced `README.md`, `docs/03-Milestones.md`, `docs/PC-Controls.md`; direct visual QA of `9/9` `1280x896` PNGs confirmed **`KYRGSTAN` huge win** (`28.73->24.79` retail / `60.96->46.68` enhanced, open courtyard), **`MNTNEGR1` huge win** (`59.16->61.60` retail / `86.49->88.14` enhanced, clear of dining chair), and `TORONTO1` spotless (`57.88->57.87`); reviewer **PASS** (`0 BLOCKING`, `0 NON-BLOCKING`, `#120`/`#130`); Debug build (`0` errors, `0` warnings, `0` foreign deps) + solo (`9/9` PASS) + full Debug CTest (`202/202`: `194/194` non-private PASS + `8` skipped, `307.13s`, `0` failures) + `8/8` opt-in retail disc tests byte-identical `diff=0` on ISO (`38.87s`) & Extracted Folder (`45.76s`, `disc_ui_screens=17/17`, `replay_matches=18`, `errors=0`, `mismatches=0`), Release static-CRT `-j 2` (`0` errors, `0` warnings, `0` foreign deps, `158.94s`) + `#203` (`5.28s`) + live Release `TORONTO1` P-05 (`6/6` PASS, `non_black_ratio=0.93993`, `bhattacharyya=0.95629`, `luma_mean=26.104`, `luma_stddev=27.202`, `8.88s`), clean-machine `--zip` (`6/6`, `11` entries, `sha256_verified=true`, `gpu_smoke_ok=true`, `2.14s`) & `--install-tree` (`6/6`, `10` entries, `gpu_smoke_ok=true`, `1.92s`), Python `624/624` (`15.614s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-20 | Wave 65b | First Debug build (`#153`) caught 1 test-file line (`native/tests/omega_textured_level_scene_tests.cpp:18390`, `px.r`/`g`/`b` -> `px.red`/`green`/`blue` on `RenderClearColorRgba8`, fixed in `#155`); `@reviewer` noted 1 optional non-blocking item (`ReadbackBlitsForTesting` omitting `WaitAndReleaseHeadlessFence()` before `PrepareOverlayAlpha`) | resolved: added zero-popup headless offscreen mode (`SdlGpuPresentationMode::HeadlessOffscreen`, `--headless` / `OPENOMEGA_HEADLESS=1` via exact `"1"` `SDL_getenv` match, hidden `1280x720` `SDL_WINDOW_HIDDEN` window never shown/raised, skipped `SDL_ClaimWindowForGPUDevice` for Windows+Vulkan parity, persistent `R8G8B8A8_UNORM` `headless_color_texture` + bounded-1 `headless_in_flight_fence` lifecycle across `~Impl`/`WaitForIdle`/`RenderFrame`/`ReadbackFrameRgba8`/`CaptureScaledFrameRgba8`, `SetRelativeMouseMode`/`RelativeMouseMode` forced `false`), structured single-line diagnostic JSON output (`--diagnostic-summary` / `OPENOMEGA_DIAGNOSTIC_SUMMARY=1` gated on `DeveloperDiagnostics`, `OmegaApp::BuildDiagnosticSummaryJson` emitting 19 finite/escaped host-path-free fields incl. `screenshots_written`, `screenshot_width`/`height`, `player_pos`, `player_yaw`, `camera_eye`/`target`, `gpu_frame_submissions`, `gpu_mesh_draws`), defaulted `OPENOMEGA_HEADLESS=1` across `CMakeLists.txt` (`set_openomega_synthetic_profile_environment` + 13 `OMEGA_RUN_GPU_SMOKE_TEST` tests preserving `SDL_AUDIO_DRIVER=dummy`), `cmake/omega_sdk6_cook_and_boot_contract.cmake`, `cmake/OmegaVisualStudio.cmake`, and `tools/launch_openomega_smoke.py` (with `--windowed` opt-out, `--diagnostic-summary`, and bounded optional `diagnostic` JSON parsing); synced `LaunchUsage()` across `launch_options_tests.cpp`, `openomega_process_contract.cmake`, `openomega_windows_package_contract.cmake`, `docs/PC-Controls.md`, and `README.md`; reviewer **PASS** (`0 BLOCKING`, `1` optional `NON-BLOCKING`, `#151`); Debug build (`0` errors, `0` warnings, `0` foreign deps, `34.06s`) + 11 named solo suites PASS (`omega_sdl_gpu_texture_smoke` `0.91s`, `omega_sdl_gpu_mesh_smoke` `2.45s`, `omega_app_capture_smoke` `16.06s`, `omega_app_opening_movie_smoke` `9.96s`, `omega_app_retail_presentation_smoke` `11.71s`, `omega_app_preview_options_smoke` `10.60s`, `omega_3d_sandbox_app_tests` `67.06s`, `omega_textured_level_scene_tests` `78.34s`, `openomega_process_contract` `1.54s`, `openomega_capture_cli_smoke` `0.60s`, `openomega_capture_replay_cli_smoke` `0.52s`) + live `--headless --diagnostic-summary` `TORONTO1` CLI proof (`exit=0`, `1280x896` BMP `4,587,574` B in isolated `LOCALAPPDATA`, valid JSON `"headless":true,"screenshots_written":1,"gpu_frame_submissions":6,"gpu_mesh_draws":4608`, zero host paths) + full headless Debug CTest (`202/202`: `194/194` non-private PASS incl. `launch_options_tests` + `8` skipped, `278.39s`, `0` popups) + `8/8` disc tests byte-identical `diff=0` on ISO (`45.38s`) & Extracted Folder (`61.16s`, `disc_ui_screens=17/17`, `replay_matches=18`, `errors=0`, `mismatches=0`), Release static-CRT `-j 2` (`0` errors, `0` warnings, `0` foreign deps, `184.49s`) + `#203` (`4.80s`) + live headless Release `TORONTO1` P-05 (`6/6` PASS, `non_black_ratio=0.93993`, `bhattacharyya=0.95629`, `luma_mean=26.104`, `luma_stddev=27.202`, `8.92s`), clean-machine `--zip` (`6/6`, `11` entries, `sha256_verified=true`, `gpu_smoke_ok=true`, `2.14s`) & `--install-tree` (`6/6`, `10` entries, `gpu_smoke_ok=true`, `1.67s`), Python `625/625` (`14.036s`), and policy gates (`check_native_dependencies.py` `614` files, `check_public_tree.py` `869` blobs, `check_evidence_ledger.py`, `check_dco.py`) all OK |
| 2026-12-21 | Pass 6 | Pass 5 auto-start spawned duplicate sibling Pass 6 (`9d43d112`, archived idle) whose initial draft had 1 compile error (`RenderMeshPoolConfig::max_meshes` -> `slot_capacity`), narrow `half_span=2.74F` + horizontal Z cap leaving `22`/`16`/`22` blocking doorway triangles across `TORONTO1` exits, stale `opened_door_mask` on legacy load, and raw-slot test indexing; first independent review (`90189679`) flagged 3 `BLOCKING` items (`+0.50F` wall-pierce + double-hit in `ResolvePlayerShot`, incomplete BVH filtering across projectiles/splash/ground-follow/camera/audio, and vacuous `prio_plan`/missing `RestoreCheckpoint` & visual-suppression/budget tests); second review flagged 1 `BLOCKING` test item (`PadVisibleLevelObjectsAheadOfHiddenForTest` copying already-opened `instances.front()` door instead of visible non-door `9001U`) | resolved: consolidated duplicate Pass 6 cleanly (`9d43d112` archived), widened `half_span = clamp(best_dist - 0.15F, 0.5F * best_dist, 4.90F)` + `max_abs_du <= half_span + 0.65F` + thin horizontal hardware cap exemption (`kept_in_passage = 0/0/0` across all 3 `TORONTO1` exits), added `IsSegmentOccludedByNonDoorWall` + `consumed_by_door` guard, rebuilt OOM-safe `active_bvh_` backing `collision_bvh()` for full physics/grenade/splash/camera/audio parity, reset `decoded.opened_door_mask = 0U` on legacy load, restored defensive `acl_idx` guard in `pop_level_objects.h`, and expanded `omega_textured_level_scene_tests.cpp` with non-vacuous budget saturation (`>= 700` opaque draws, `>= 764` total), unoccluded no-double-hit, wall-piercing rejection, physical `1.6F` walk-through, `RestoreCheckpoint` re-lock/re-open/invalid-mask rejection, and malformed trailer checks; final independent reviewer **PASS** (`0` BLOCKING); Release `build.ps1 -j 4` (`0` errors, `0` warnings, `1120` dep records, `0` foreign deps), `omega_core_tests`, `omega_pop_game_objects_decoder_tests`, `pop_objects_disc_tests` (`levels=18 errors=0`), `omega_textured_level_scene_tests`, `TORONTO1` `native-level`/`native-play` smokes + live `openomega.exe` (`placed=64 pvs_complete=yes`), live `TORONTO1` `GLASS_MallDoor` padlock breach + Calle Street advance + Guard #19 neutralization (`pass6-door-a`, `pass6-calle-b`, `pass6-calle-c`, `pass6-calle-c-cold`, `defeats=10`, `living=14`, `door_mask=4`), and all repo gates PASS |
| 2026-12-21 | Pass 7 | Independent reviewer (`7e87ffbe`) caught `BLOCKING` comment inaccuracy inherited from Pass 6 handoff note (`omega_textured_level_scene_tests.cpp:20605-20607`): 2D XY entry is `~3.39m`, but `ManualAimSphereCentre` clamps `z=4.45` down to `upper_cap_centre_z=4.11` (`dz=-0.34m`), so the actual `ResolveHitscan` 3D sphere entry is `3.95 - sqrt(1.60^2 - 1.50^2 - 0.34^2) ~= 3.51m`; live `TORONTO1` route probes from `pass6-calle-c` hit the `FIELD LAB UNIT` tent ramp/duct east at `(-394.44, -92.47)` (`pass7-calle-f`) and the north quarantine barrier wall/duct at `y=-57.57` (`pass7-calle-h`/`i`) while revealing a `57.18m`-open west bypass from `pass7-calle-g` (`(-565.37, -96.84)`); also cataloged retail `DATA.POP` door/gate `.vum` names across all 18 levels (`TORONTO1`: `Door_Irongate`/`_destro`, `DOOR_SubGate`, `DOOR_SubVent`, `Door_DeconA/B`, `Door_EQroom`, `Door_Glass_A/B`, `Door_SCAN_unit`, `Door_SubOfficeLeft/Right`, `Door_pmallA/B`) | resolved: extracted stdlib-only `native/apps/openomega/pop_door_names.h` (`EqualsAsciiIgnoreCase`, `IsInteractiveGlassMallDoorName`) shared by `pop_level_objects.h` and `tactical_mission_world.h` (eliminating duplicate `IsGlassMallDoorGobName` without pulling `omega_runtime` into `omega_mission_checkpoint_golden_tests`, `mission_checkpoint_disc_tests`, or `omega_tactical_gameplay_session_tests`), updated defensive `acl_index` guard comment at `pop_level_objects.h:208`, and corrected `omega_textured_level_scene_tests.cpp:20605-20609` comment with full `3.39m` XY / `3.51m` 3D sphere-entry derivation; Release `build.ps1 -j 4` (`0` errors, `0` warnings, `1120` dep records, `0` foreign deps), `omega_core_tests`, `omega_pop_game_objects_decoder_tests`, `pop_objects_disc_tests` (`levels=18 errors=0`), `omega_mission_checkpoint_golden_tests`, `omega_tactical_gameplay_session_tests`, `mission_checkpoint_disc_tests` (`levels=18 replay_matches=18 mismatches=0 errors=0 disc_ui_screens=17/17`), `omega_textured_level_scene_tests`, `TORONTO1` `native-level` (`ok: true`, `198076` B) & `native-play` (`ok: true`, `274013` B) smokes + direct headless `openomega.exe` (`loaded=137 unique_meshes=21 textures=16 placed=64 pvs_complete=yes`), cold-verified `TORONTO1` saves `pass7-calle-e` (`(-454.65, -96.36, 2.42)`, `ammo=30/65`), `pass7-calle-f` (`(-394.44, -92.47, 3.23)`), `pass7-calle-g` (`(-565.37, -96.84, 2.44)`, `floor=1`, objective switched to Guard #21 `144.06m` north, `57.18m` open west), `pass7-calle-h` (`(-567.27, -57.57, 3.23)`), `pass7-calle-i` (`(-587.11, -57.57, 1.60)`, `101.67m` to Guard #23) with `1280x896` screenshots inspected, and all repo gates PASS (`check_public_tree.py`, `check_native_dependencies.py`, `check_ledger_format.py`, `test_decoder_coverage_contract.py` `20/20`, `check_dco.py 55e7795..HEAD`); final independent reviewer **PASS** (`0` BLOCKING) |
| 2026-12-21 | Pass 8 | Live `TORONTO1` progression from cold-verified `pass7-calle-g` (`(-565.37, -96.84, 2.44)`) reached the **`TRIAGE COMMAND`** double steel doors at `(-616.02, -57.64, 2.71)` (`pass8-north-b`) and probed east to the corrugated tent blower/duct (`pass8-east-c`: peaked east at `(-594.50, -58.03, 1.60)`, ended facing north at `(-594.62, -57.57, 1.60)`; `pass8-east-duct`: `C1` only tapped crouch for 1 frame at `(-603.87, -57.57, 2.36)` before releasing `LCTRL`, so `W15` hit the duct standing at `(-594.51, -58.08, 1.60)` — held crouch `CW15` under the duct remains untested for Pass 9) and west corner (`pass8-triage-test`: `F2` shot `shots 55->56`/`ammo 30->29` did not open doors, `E2` followed while the beam decayed, `J18 W10` hit corner `(-620.13, -57.57, 2.43)`); `DATA.POP` analysis confirmed the wall sits at `y=-55.97` (`-57.57` + `1.60m` collider radius) across `x=-620.1..-567.3` with zero `GOB:` doors/gates in `y in [-75,-35]` (west block `-660..-540` holds only `Crate_Weapon_Dark` `(-631.29, -38.61, 4.76)` and `Crate_Weapon_Lid_Dark` `id=9482` `(-632.28, -38.61, 6.47)`), while `NOD:` waypoints jump from `N5073/N5074` (`-575.5/-567.5, -59.97, 2.09`) to `N5693..N5698` (`-612.79, -46.72, 1.28` .. `-573.09, -16.02, 1.28`) toward `Door_SCAN_unit.vum` (`id 9659`, `(-631.70, 27.92, 4.84)`) and Guard #23 (`(-627.97, 35.48, -1.52)`), with zero street-level `NOD:` corridor across `x=-545..-345, y in [20,85]` (rooftop `N5245` `z=31.15` & subway `N5445..N5456` `z=-51.82` queued for Pass 9 alongside `TORONTO_DOWNTOWN_*.COL` at `y=-55.97`); initial Pass 8 independent review (`918c6903`) flagged `F2` vs `E2` and `C1` single-frame crouch inaccuracies in this row | resolved: marked `EqualsAsciiIgnoreCase` / `IsInteractiveGlassMallDoorName` `constexpr` with four compile-time `static_assert`s in stdlib-only `native/apps/openomega/pop_door_names.h`, fixed both blocking and non-blocking ledger wording items (`F2`, `C1` tap / `CW15` pending, west-block qualifier + lid offset, `x=-545..-345`, `pass8-north-b` settled `floor=0`, `pass8-east-c` peak vs end); Release `build.ps1 -j 4` (`0` errors, `0` warnings, `1120` dep records, `0` foreign deps; binaries rebuilt `openomega.exe`, `omega_textured_level_scene_tests.exe`, `omega_mission_checkpoint_golden_tests.exe`, `omega_tactical_gameplay_session_tests.exe`, `mission_checkpoint_disc_tests.exe`), `omega_core_tests`, `omega_pop_game_objects_decoder_tests`, `pop_objects_disc_tests` (`levels=18 errors=0`), `omega_mission_checkpoint_golden_tests`, `omega_tactical_gameplay_session_tests`, `mission_checkpoint_disc_tests` (`levels=18 replay_matches=18 mismatches=0 errors=0 disc_ui_screens=17/17`), `omega_textured_level_scene_tests`, `TORONTO1` `native-level` (`ok: true`, `198076` B, `luma_stddev=24.0152`) & `native-play` (`ok: true`, `274013` B, `luma_stddev=21.3739`) smokes all PASS (`exit=0`); cold-verified saves `pass8-west-a` (`(-616.02, -97.05, 2.43)`, `floor=1`, `ammo=30/65`, `door_mask=4`, `defeats=10`, `living=14`, `41.01m` north to `TRIAGE COMMAND`) and `pass8-north-b` (`(-616.02, -57.64, 2.71)`, `floor=0` settled, `93.98m` to Guard #23) with `1280x896` PNGs inspected; repo gates PASS (`check_public_tree.py`, `check_native_dependencies.py`, `check_ledger_format.py`, `test_decoder_coverage_contract.py` `20/20`, `check_dco.py 55e7795..HEAD`) |
| 2026-12-21 | Pass 9 | Held-crouch test (`pass9-cw-duct`, `L18 W8 CW25 end` from `pass8-north-b`) confirmed `CROUCH` badge visible in `pass9-cw-duct/8.png` (`debriefprobe.cpp:253-277` and `stagepath.cpp:130-141` both hold simultaneous key chars) yet still stopped at `(-594.50, -57.95, 1.60)` (`floor=1`, `dist=99.29m` to Guard #23) because `kMissionPlayerColliderRadius = 1.6F` (`tactical_mission_world.h:61,1231`) is a fixed sphere whose collision height does not shrink when crouching; wide south-east detours (`pass9-around-duct` hit hose at `(-602.03, -66.90, 1.59)`; `pass9-east-wide` cleared duct at `y=-81.85`, reached `(-563.85, -79.01, 2.43)` in `pass9-east-wide/11.png` with open street continuing east, and returned north to the solid south tent face at `(-563.81, -57.57, 2.78)` in `pass9-east-wide/13.png`); decoded all `376` `TORONTO1/DATA.HOG` `COL` blocks (`col_spatial_mesh_decoder.cpp:478-481` `+4/+6/+8` `uint16` indices) and proved `TORONTO_DOWNTOWN_A104.COL` (`tc=1169`, `vc=852`) has an open cutout in `y=-55.97` (surrounding wall tris west/top `ti=49,60,62,67,72,73,79` and east `ti=36,38,41`, `x=[-618.62,-607.24]`, `z=[1.26,9.68]`) backed by interior floor (`ti=40,55,59,61`, `y=[-55.97,-28.03]`, `z=[1.24,1.28]`) and plugged at `y=-56.04` by two door leaves (`ti=795,844`: `x=[-618.35,-613.35]`, `ti=770,778`: `x=[-612.97,-607.66]`, `z=[1.51,9.36]`, `w10=0x8010`) plus 16 frame/mullion tris (`ti=766,767,769,771,779,780,783..785,787,793,794,796,843,849,855`, `w10=0x8004`, center mullion `x=[-613.35,-612.97]`) with zero `GOB:` entry in `TORONTO1/DATA.POP`; floor-constrained 2D BFS (`x=[-660,40]`, `y=[-180,140]`, `2m` grid, `0.8m` wall dilation, `z in [1.8,4.5]`) proved `vis_p` (`3674` cells: `9615_door` `3.2m`, `east_street` `0.0m`, `far_east (-380,-100)` `8.5m`, `triage_in` `8.1m`) and `vis_in` (`1079` cells: `scan (-632,28)` `0.0m`, `g23` `5.0m`, `g21` `17.0m`) have `intersect=0` (`9612_door` `168.7m`, `deconA` `186.6m`, `9605_door` `382.4m`), `0` non-subway sloped tris descending below `z=-2` (`max>-20`) or rising from `z<5` above `z=7.5` (`0.25<|nz|<0.96`) in `x=[-660,-340], y=[-180,-56]` (note `TORONTO_DOWNTOWN_A13.COL` has the Pass 7 `FIELD LAB UNIT` tent ramp at `z=[1.4..6.3]`), all `11` east/north subway-ramp `COL`s lie outside `vis_p`, and `TORONTO_SUBWAY_*.COL` (`82` non-empty / `92` total, `28` above `z=-20`) lie outside `vis_p` (east `x=[102.6,289.8], y=[149.7,387.8]`; west `x=[-778.9,-695.2], y=[60.8,231.7]`); tent duct `A104.COL` (`x=[-593.31,-588.98], y=[-56.65,-55.23], z=[1.28,5.45]`) plugs the `4.0m` east wall opening (`x=[-593.16,-589.16]`); `TORONTO1/DATA.POP` also lists unwired `Door_DeconA/B`, `Door_EQroom`, `Door_Glass_A/B`, `Door_Irongate`, `Door_pmallA/B`, `Door_SCAN_unit` (`id=9659`, `(-631.7,27.92,4.84)`), `DOOR_SubGate`, `DOOR_SubVent`, `Door_SubOfficeLeft/Right`, `POWER_Supply` (`id=9446`, `(-618.37,-1.47,2.84)`), `SCAN_unit` (`id=9417`, `(-631.7,27.92,4.84)`), and `SWITCH_Code_Entry`; initial Pass 9 independent review (`6cd41152`) flagged `ti=768` and `SUBWAY` count/all-vertex bounds in this row | open (diagnosed, ready for Pass 10 clean-room fix; docs-only commit, no C++ changes in Pass 9, `pass8-north-b` remains primary resume save); Pass 10 to inspect `far_east (-380,-100)` edge & `A104.VUM`/framed-portal detection, implement clean-room `TRIAGE COMMAND` door/portal seam (`I_Door` `"Open door"` or validated framed-portal interaction) and crouch clearance / unwired `pop_door_names.h` doors as encountered; repo gates PASS (`check_public_tree.py` `880` blobs, `check_native_dependencies.py` `625` files, `check_ledger_format.py` `206` records, `test_decoder_coverage_contract.py` `20/20`, `check_dco.py 55e7795..HEAD` `72` commits) |
| 2026-12-21 | Pass 10 | Verified `far_east (-380,-100)` (`TORONTO1/DATA.POP` `364` `GOB:` records confirm `GLASS_PathMallFront*`/`GLASS_MallDoor.vum` exist only at `9615`/`9612`/`9605`; `A08`/`A13`/`A23`/`A41`/`A105`/`A140`/`B03`/`B08`/`B20.COL` form solid street/tent walls, `A41` connects north to `FIELD LAB UNIT` `A136`, zero hidden portal to `9612`/`9605`) and `TORONTO1/OBJECTS.HOG` bounds prove `Door_SCAN_unit.vum` (`mn=[1.75,-2.81,0.91]`, `mx=[2.11,0.01,3.70]` at `(-631.70,27.92,4.84)`) is a small hatch attached to `SCAN_unit.vum`, not a room portal; `A104.COL` duct (`z=[1.28,5.45]`) rests flush on `z=1.28` floor; inspected `TORONTO_DOWNTOWN_A104.VUM` (`202` visual batches, `30` `MTRL`) & `TORONTO_DOWNTOWN_A116.VUM` and scanned all `18` retail levels: thin vertical non-`Darktrim01`/non-`M_FloorTile` submeshes strictly enclosed by coplanar `Darktrim01` frames match **exactly 5** framed double doors across all `18` levels (all `5` in `TORONTO1`: `A104` `M_Triage08`, `A116` `M_Triage08`, `A133` `M_Triage01`, `A136` `M_Triage13`, `A41` `M_Triage13`, `0` false positives); implemented clean-room `DetectFramedCellPortals` (`native/apps/openomega/pop_door_names.h`, `kFramedCellPortalIdFlag = 0x8000'0000U`, zero hardcoded coords/levels/textures), `RegisterFramedCellPortals` with double-sided walkable `.COL` validation & slab exemption, `TryInteractNearestDoor` with wall-occlusion guard & gunfire non-opening (`native/apps/openomega/tactical_mission_world.h`), `TacticalStepInput::interact_pressed` (`native/apps/openomega/tactical_gameplay_session.h`), `kTacticalInteractAction = 57U` bound to `SDL_SCANCODE_U` (`native/apps/openomega/omega_app.h`, `omega_app.cpp`, `docs/PC-Controls.md:24`), portal submesh split & opened-portal draw skip (`omega_app.cpp`), and camera raycast exclusion for `portal_id != 0U` (`native/apps/openomega/mounted_camera_geometry.h`); added unit suite `TestFramedCellPortalsAndInteractDoor` (`native/tests/omega_textured_level_scene_tests.cpp`); verified Release builds via `build.ps1 -j 4` (`0` errors, `0` warnings, `foreign deps: 0`), `omega_core_tests`, `omega_pop_game_objects_decoder_tests`, `omega_mission_checkpoint_golden_tests`, `omega_tactical_gameplay_session_tests`, `omega_textured_level_scene_tests`, `omega_mounted_camera_tests`, `omega_input_bindings_tests`, `omega_3d_sandbox_app_tests` (from `D:\OpenOmega-compat` CWD), `pop_objects_disc_tests` (`errors=0`), `mission_checkpoint_disc_tests` (`mismatches=0 errors=0`), `tools/launch_openomega_smoke.py` `native-level` & `native-play` (`ok: true`), plus live `TORONTO1` milestone `pass10-triage-a` (`U1 W20 W20 Q1` from `pass8-north-b`: opened `id=2147483650` preserving frame/mullion, walked inside to `(-616.11, -32.99, 3.00)`, `floor=1`, `door_mask=20`, `doors=8`, `ammo=30/65`, `69.69m` to Guard #23) and cold reload `pass10-triage-a-cold` (`OO_COLD=1`, exit `0`, `1280x896` PNGs `5..8.png` visually inspected) | verified (`reviewer` `47fd66de` `VERDICT: PASS` with `0` BLOCKING and `3` non-blocking notes logged for Pass 11 awareness); primary resume save is cold-verified **`pass10-triage-a`** (`(-616.11, -32.99, 3.00)`, `floor=1`, `door_mask=20`); Pass 11 to continue inside the quarantine tent from `pass10-triage-a` (sidestep desk/partition to engage Guard #23 at `(-627.97, 35.48, -1.52)`, inspect `POWER_Supply id=9446`, `Door_SCAN_unit id=9659` / `SCAN_unit id=9417`, `2147483651` north `TRIAGE COMMAND` door, Guards #21/#22, and Trigger 3) |
| 2026-12-21 | Pass 11 | Resumed `TORONTO1` from `pass10-triage-a` via `debriefprobe.exe` (`variant 3,100,0`, `D:\OmegaStrain-Reimplementation\private\extracted-disc`): mapped `A104`/`A07`/`A117`/`A31`/`A116` `.COL` tent corridor (`pass11_tent_map.txt`), decoded `364` `TORONTO1/DATA.POP` `GOB:` records (`POWER_Supply.vum` `id=9446` & `POWER_Destro.vum` `id=9418` at `(-618.37,-1.47,2.84)`, `SCAN_unit.vum` `id=9417` & `Door_SCAN_unit.vum` `id=9659` at `(-631.70,27.92,4.84)`), and audited `.COL` geometry around `POWER_Supply` (`0` tris in `±2m` cube; `2` horizontal floor tris in `±3m`/`±4m` by AABB-overlap and exact intersection: `TORONTO_DOWNTOWN_A07.COL` `ti=12,13` at `z=0.83`), `SCAN_unit` (`0` tris in `±2m` cube; `5` vertical wall tris in `±3m` by AABB-overlap: `2` in `TORONTO_DOWNTOWN_A116.COL` + `3` in `TORONTO_DOWNTOWN_A117.COL`, `3` exact), remaining `Door_*` (`Door_DeconA/B`, `Door_EQroom`, `Door_Glass_A/B`, `Door_Irongate`, `Door_pmallA/B`: `.COL` wall/jamb tris beside doorway openings), and `Trigger 3` (`(-633.15,35.65,26.70)` reachable from street `z=2.43` via `vertical_limit = std::max(trigger.radius, 32.0F)` at `tactical_mission_world.h:5528`), confirming zero blocking C++ seams; executed `pass11-probe-a/b/c/d` and `pass11-triage-exit2` (`S8 A20 W25 S7 D48 W40 A35 W12 A12 W8 U1 W10 Q1`): collected tent bonus pickup (`bonus=1`, `picked=1`, `mask=17`, `ammo=30/80`, `armor=71`), traversed `A104`/`A31`/`A117`/`A116` (`W40` leg at `x=-569.01`), opened north `TRIAGE COMMAND` door `id=2147483651` (`(-613.00, 32.03, 5.43)`) via `U` (`door_mask=52`, preserving frame & center mullion), exited onto `A116` street (`(-613.93, 42.63, 2.43)`, `floor=1`), and saved `QUICKSAVE` (`saves=1`); cold-verified `pass11-triage-exit2-cold` (`OO_COLD=1` `W1 end`, exit `0`, loaded `QUICKSAVE` to `(-613.93, 43.91, 2.43)`, `floor=1`, `door_mask=52`, `bonus=1`, `ammo=30/80`, `armor=71`) and ran initial `A116` probe `pass11-a116-a` (`TF15 TF15 W15 TF15 TF15 R10 Q1` to `(-613.92, 61.20, 2.43)`, facing north with `aim=(-2.98e-08,1,-3.73e-08)`, `lock=-1`, `shots 55->56->56->56->57->57`; turning `L` East toward `#21` ESE/`#22` ENE or `J` West toward `#23` SSW `z=-1.52`/`#24` NW `z=6.49` and pulsing `F` semi-auto is inferred for Pass 12); visually inspected `1280x896` PNGs (`pass11-probe-a/7..8.png`, `pass11-probe-b/8..10.png`, `pass11-probe-c/9..10.png`, `pass11-probe-d/12..14.png`, `pass11-triage-exit2/8,16,18.png`, `pass11-triage-exit2-cold/5..6.png`); verified existing Release binaries `omega_3d_sandbox_app_tests.exe` (`D:\OpenOmega-compat` CWD, exit `0`, `all checks passed`), `omega_textured_level_scene_tests.exe` (exit `0` per `task-221`), `omega_mounted_camera_tests.exe` (exit `0`, `mounted camera tests passed`), and all 5 repo gates (`check_public_tree.py`, `check_native_dependencies.py`, `check_ledger_format.py`, `tools/tests/test_decoder_coverage_contract.py`, `check_dco.py 55e7795..HEAD`) | verified (docs-only Pass 11 commit); primary resume save is cold-verified **`pass11-triage-exit2`** (`(-613.93, 42.63, 2.43)`, `floor=1`, `door_mask=52`, `bonus=1`, `ammo=30/80`, `armor=71`); Pass 12 to clear `A116` Guards `#21`/`#22`/`#23`/`#24` (yaw `L`/`J` + pulsed `TF` fire), continue east across `TORONTO1` toward remaining guards and `Trigger 3`/`4`, and fold in Pass 10's 3 non-blocking notes (`tactical_mission_world.h:6062-6063` clamp guard, `omega_app.cpp:7699-7724`, `mounted_camera_tests.cpp` `portal_id != 0U` test) on next C++ edit |
| 2026-12-21 | Pass 12 | Resumed `TORONTO1` from `pass11-triage-exit2` via `debriefprobe.exe` (launched with `variant 3,100,0`, `D:\OmegaStrain-Reimplementation\private\extracted-disc`): `pass12-a116-p1` (`L5 L5 L5 L5 L5 TF2 T2 TF2 T2 TF2 T2 TF2 Q1`, frames `5..18` captured in `13.2s`; omitted trailing `end` caused `pass10_probe.py` to wait out its `480s` poll loop before exiting `0` at `481s`) measured yaw rate `L5 ~= 23.2-25.8 deg` (`aim` `(0,1)` -> `(0.394,0.919)` -> `(0.755,0.656)` -> `(0.952,0.306)` -> `(0.990,-0.139)` -> `(0.831,-0.556)`), with `7.png`/`8.png` confirming Guard `#22` (grey, NE) and Guard `#21` (orange hazmat, ENE); executed `pass12-a116-kill1` (`L8 TF2 T6 TF2 T6 TF2 T6 TF2 T6 TF2 L8 TF2 T6 TF2 T6 TF2 T6 TF2 T6 TF2 Q1 end`, exit `0`, `~44.3s`) scoring **10/10 `TargetLock` hits** (`hit 50->60`, `shots 55->65`, `ammo 30/80 -> 20/80`, `defeats 10->12`, `living 14->12`, `hp=100`, `armor=71`, `bonus=1`, `door_mask=52`): neutralized Guard `#22` (`id 22`, `lock=21`, 5 hits at rounds `7,9,11,13,15` clearing to `lock=-1` on fatal `event 15`, final pos `(-597.17, 64.79, 1.60)`) and Guard `#21` (`id 21`, `lock=20`, 5 hits at rounds `17,19,21,23,25` clearing to `lock=-1` on fatal `event 25`, final pos `(-590.22, 45.67, 1.60)`), saving `QUICKSAVE` at `(-613.91, 42.64, 2.43)`, `aim=(0.985, 0.175)`; cold-verified `pass12-a116-kill1-cold` (`OO_COLD=1` `W1 end`, exit `0`, `~12.7s`, `trace.log` prints `fresh process loaded QUICKSAVE and active name verified` at `(-613.91, 42.64, 2.43)`, `living=12`, `defeats=12`, `hit=60`, `shots=65`, `ammo=20/80`, `armor=71`, `bonus=1`, `door_mask=52`, stepped forward to `(-612.65, 42.87, 2.43)`); probed Guard `#24` (`(-633.15, 84.74, 6.49)`) from `pass12-a116-kill1` via `pass12-a116-kill2` (`J16 W25 J7 TF2 T6 ... Q1 end`, exit `0`, `~43.2s`, fired from `(-612.53, 73.33, 2.43)` into phone booth with `aim=(-0.552, 0.834)`, shots ending at `(-622.49..-621.94, 90.005, 4.16..4.66)`) and `pass12-a116-kill3` (`J16 W25 J13 I2 TF2 T6 ... Q1 end`, exit `0`, `~44.6s`, `(-612.53, 73.33, 2.43)`, `aim=(-0.868, 0.464, 0.179)`, `lateral=0.334m` toward Guard `#24`, `lock=-1`, `hit 60->60`, `shots 65->71`, `ammo 20->14`; reported separately without assuming one shared collider: probe `muzzle -> torso` ray returned `block=19.31` at `dist=23.79` landing at `(-629.26, 82.59, 7.47)` (`4.48m` short of Guard `#24`), `SelectTargetLock` returned `-1` (`TracePlayerShot` + `IsSegmentOccludedByBvh(*camera_eye, torso)`), `kill3` shots `10/12/14` stopped at `(-629.15..-629.67, 83.22..83.96, 7.77..7.87)` (`len=17.60..18.12m`), Guard `#24`'s own shot stopped `2.65m` further at `(-633.15, 84.74, 7.94) -> (-631.58, 83.87, 7.67)`, and manual `shot 16` (`(-614.764, 74.817, 5.269) -> (-633.889, 86.373, 9.160)`, `len=22.68m`) crossed Guard `#24`'s XY at `z=8.902` (`2.42m` above feet / `0.82m` above `torso.z=8.087`)); visually inspected `1280x896` PNGs (`pass11-triage-exit2/18.png`, `pass12-a116-p1/7,8,11,18.png`, `pass12-a116-kill1/15,25.png`, `pass12-a116-kill1-cold/5,6.png`, `pass12-a116-kill2/9,19.png`, `pass12-a116-kill3/16,20.png`) | verified (docs-only Pass 12 commit); primary resume save is cold-verified **`pass12-a116-kill1`** (`(-613.91, 42.64, 2.43)`, `living=12`, `defeats=12`, `hit=60`, `shots=65`, `ammo=20/80`, `hp=100`, `armor=71`, `bonus=1`, `door_mask=52`); Pass 13 to audit `.COL` geometry between `(-629.26, 82.59, 7.47)` and `(-631.58, 83.87, 7.67)` (single thick wall vs separate `TS>` pillar/parapet faces) and `SelectTargetLock`/manual-aim height against Guard `#24` (`(-633.15, 84.74, 6.49)`), neutralize `#24` and `#23` (`(-627.62, 35.65, -1.52)`), continue east across `TORONTO1` toward remaining guards (`#17`/`#18`, `#15`/`#16`, `#2`/`#8`/`#9`/`#10`/`#12`/`#13`) and `Trigger 3`/`4`, and fold in Pass 10's 3 non-blocking notes (`tactical_mission_world.h:6062-6063` clamp guard, `omega_app.cpp:7699-7724`, `mounted_camera_tests.cpp` `portal_id != 0U` test) on next C++ edit |
| 2026-12-21 | Pass 13 | Audited `TORONTO_DOWNTOWN_A116.COL` geometry via `TORONTO1/DATA.HOG` (`258` non-empty `.COL` cells; `185` tris overlapping `[-636..-626, 78..90, 3..12]`: `157` in `A116` + `28` in `A118`): confirmed a concrete trash bin/pillar (`x=[-632.07,-629.19]`, `y=[81.40,84.29]`, `z=[4.87,8.08]`, upper rim `x=[-632.22,-629.05]`, `y=[81.26,84.43]`, `z=[7.79,8.42]`, `pass13-g24-a/9.png`) separated `pass12-a116-kill3` (`(-612.53, 73.33, 2.43)`) from Guard `#24` (`(-633.15, 84.74, 6.49)`, `PlayerMuzzle` `(-612.525, 73.334, 4.832)` -> torso `(-633.147, 84.739, 8.087)` hitting front `tri#1924` at `t=19.31` `(-629.262, 82.590, 7.474)` and back `tri#2042` at `(-631.576, 83.870, 7.670)` stopping Guard `#24`'s shot at `t=1.81`), and `kill3` manual `shot 16` cleared `.COL` (`0` hits) while `SelectTargetLock` (`T` held -> `manual_aim=false`) discarded hits whose `shot_origin -> torso` segment hit `tri#1924` (`tactical_mission_world.h:4552-4554`); flanked north to `(-612.06, 83.56, 2.45)` where `block=-1` (`pass13-g24-a` `51s`, `pass13-g24-b` `50s`, `J16 W33 J18 I2 T2 (TF2 T6) x5 Q1 end`), scoring **5/5 `TargetLock` (`lock=23`) hits** to eliminate Guard `#24` (`hit 60->65`, `shots 65->70`, `ammo 20->15`, `defeats 12->13`, `living 12->11`, `armor 71->55`); descended the `TS` subway stairs (`pass13-g23-a` `56s` hit stairwell wall at `(-629.41, 53.51, 0.59)`, `block=4.32`; `pass13-g23-b` `66s` walked west to `(-634.81, 47.32, -1.52)` on the lower landing and scored **5/5 `TargetLock` (`lock=22`) hits** to eliminate Guard `#23`, `hit 65->70`, `shots 70->75`, `ammo 15->10`, `defeats 13->14`, `living 11->10`, `armor=39`); reloaded `R1` to `ammo=30/60` and climbed back to `(-609.35, 54.08, 2.43)` in `pass13-east-a` (`123s`, snagged on tent/barrier at `(-602.59, 5.62, 2.88)`), and mapped the `TORONTO1` `.COL` street grid east to `x=-244` (`pass13-east-b` `138s` turned at `y=10.74` where `x=-602.59` stayed blocked; must return north to `y=20.77` before heading east via `(-599.4, 20.77) -> (-569.0, 6.05) -> (-569.0, -43.23) -> (-616.1, -43.23) -> (-616.1, -116.0) -> (-404.0, -116.0) -> (-404.0, -6.0) -> (-370.2, -18.1)`); cold-verified `pass13-east-a-cold` (`OO_COLD=1` `W1 end`, exit `0`, `13s`, `fresh process loaded QUICKSAVE and active name verified` at `(-602.59, 5.62, 2.88)`, `living=10`, `defeats=14`, `hit=70`, `shots=75`, `ammo=30/60`, `armor=39`, `bonus=1`, `door_mask=52`); verified Release `omega_3d_sandbox_app_tests.exe` (`D:\OpenOmega-compat` CWD, `exit 0`, `all checks passed`); visually inspected `1280x896` PNGs (`pass13-g24-a/9.png`, `pass13-g24-b/19.png`, `pass13-g23-a/11,18.png`, `pass13-g23-b/23.png`, `pass13-east-a/6,10.png`, `pass13-east-a-cold/5.png`) | verified (docs-only Pass 13 commit); primary resume save is cold-verified **`pass13-east-a`** (`(-602.59, 5.62, 2.88)`, `living=10`, `defeats=14`, `hit=70`, `shots=75`, `ammo=30/60`, `hp=100`, `armor=39`, `bonus=1`, `door_mask=52`); Pass 14 to step north from `pass13-east-a` to `y=20.77`, follow `(-599.4, 6.05) -> (-569.0, -43.23) -> (-616.1, -116.0) -> (-404.0, -116.0)`, breach/open `door 2147483649` (`(-401.11, -90.80)`) and `door 2147483653` (`(-382.00, -0.17)`), neutralize Guard `#18` (`(-370.23, -18.14, 2.50)`) and remaining east guards (`#17`, `#15`/`#16`, `#2`/`#8`/`#9`, `#10`/`#12`/`#13`) plus `Trigger 3`/`4`, and fold in Pass 10's 3 non-blocking notes (`tactical_mission_world.h:6062-6063` clamp guard, `omega_app.cpp:7699-7724`, `mounted_camera_tests.cpp` `portal_id != 0U` test) on next C++ edit |
| 2026-12-21 | Pass 14 | Resumed `TORONTO1` from cold-verified `pass13-east-a` (`(-602.59, 5.62, 2.88)`, `aim=(0.997, -0.077)`, `living=10`, `defeats=14`, `hit=70`, `shots=75`, `ammo=30/60`, `hp=100`, `armor=39`, `bonus=1`, `door_mask=52`) via `pass10_probe.py` (all commands terminated with `end`): mapped tent interior via `pass11_tent_map.txt` (exact column alignment: gap at `x=-580..-568` along `y=4..-28`, open `door 2147483650` at `(-613.00, -56.04)`) and `.COL` south boulevard (`y=-108..-128` clear to `x=-404`); `pass14-route-a` (`69s`, `J19 W12 D6 S9 D17 S42 A31 S58 Q1 end`) navigated through `(-603.58, 21.59) -> (-572.79, -45.28)` before grazing the partition at `(-580.42, -50.96)` (`aim=(-0.062, 0.998)`); `pass14-route-b` (`88s`, `W7 A25 S56 L19 W99 W60 Q1 end`) cleared the partition, exited south through open `door 2147483650` (`(-613.23, -44.04) -> (-610.69, -114.32)`), and sprinted east along the avenue beside Restaurant La Tourelle to `(-405.48, -135.21, 2.42)` (`aim=(0.993, -0.122)`); `pass14-door1` (`49s`, `J19 D1 W30 U1 W3 U1 W68 Q1 end`) snagged on the streetlight pole at `(-404.87, -128.01)`; `pass14-door1b` (`44s`, `D3 W12 A2 W14 U1 W3 U1 W70 Q1 end`) sidestepped east of the pole, centered into the Field Lab Unit entrance at `(-404.17, -94.20, 2.92)`, opened **`door 2147483649`** (`(-401.11, -90.80, 6.40)`, `open 0->1`, `hp 1->0`, **`door_mask 52->60`**) on the first `U1`, and walked north through the Field Lab Unit tunnel to `(-405.75, 0.83, 3.78)`; `pass14-door2` (`45s`, `D15 U1 D3 U1 D9 L35 T2 (TF2 T6)x5 TF2 Q1 end`) opened **`door 2147483653`** (`(-382.00, -0.17, 6.13)`, `open 0->1`, `hp 1->0`, **`door_mask 60->188`**), exited east to `(-370.60, 1.40, 2.50)`, turned south (`aim=(-0.037, -0.999)`), and scored **5/5 `TargetLock` (`lock=17`) hits** to eliminate **Guard `#18`** (`(-370.23, -15.39, 2.50)`, `hit 70->75`, `shots 75->81`, `ammo 30->24/60`, `defeats 14->15`, `living 10->9`, `armor 39->15`, 6th shot fired after `lock=-1`); `pass14-g17` (`31s`, `J25 T2 (TF2 T6)x5 TF2 Q1 end`) turned northeast (`aim=(0.773, 0.635)`) and scored **5/5 `TargetLock` (`lock=16`) hits** to eliminate charging **Guard `#17`** (`(-350.67, 14.53, 2.50)`, `hit 75->80`, `shots 81->87`, `ammo 24->18/60`, `defeats 15->16`, `living 9->8`, `armor 15->7`, `hp=100`, `bonus=1`, 6th shot fired after `lock=-1`); cold-verified **`pass14-g17-cold`** (`OO_COLD=1` `W1 end`, exit `0`, `13s`, `fresh process loaded QUICKSAVE and active name verified`, stepped to `(-369.60, 2.21, 2.50)`, `living=8`, `defeats=16`, `hit=80`, `shots=87`, `ammo=18/60`, `hp=100`, `armor=7`, `bonus=1`, `door_mask=188`); verified Release `omega_3d_sandbox_app_tests.exe` (`D:\OpenOmega-compat` CWD, `exit 0`, `all checks passed`); visually inspected `1280x896` PNGs (`pass14-route-a/14.png`, `pass14-route-b/10,12.png`, `pass14-door1/8.png`, `pass14-door1b/10,14.png`, `pass14-door2/9,13,21.png`, `pass14-g17/10,16.png`, `pass14-g17-cold/5.png`; noted Field Lab Unit wall-rack vertical bars look suspended in `pass14-door1b/14.png` — unverified against retail, no C++ change made); mapped east `.COL` floor heights showing stairs at `(-340, 20)` (`z=2.3`) leading up to the `z=6.0` elevated deck (`x=-328..-292, y=-28..-100`) where Guards `#16` (`(-294.77, -70.37, 7.63)`) and `#15` (`(-299.16, -97.24, 7.63)`) patrol | verified (docs-only Pass 14 commit); primary resume save is cold-verified **`pass14-g17`** (`(-370.59, 1.39, 2.50)`, `aim=(0.773, 0.635)`, `living=8`, `defeats=16`, `hit=80`, `shots=87`, `ammo=18/60`, `hp=100`, `armor=7`, `bonus=1`, `door_mask=188`); Pass 15 to reload `R1` (`ammo 30/48`) first, watch low `armor=7`, neutralize remaining 8 guards (`#16`/`#15` via the `(-340, 20)` terrace stairs onto the `z=6.0` deck; `#9`/`#2`/`#8` east along `y=32..44` past `door 9612` (`(-318.97, 54.20)`); `#10`/`#12`/`#13` further east) and `Trigger 3`/`4`, and fold in Pass 10's 3 non-blocking notes (`tactical_mission_world.h:6062-6063` clamp guard, `omega_app.cpp:7699-7724`, `mounted_camera_tests.cpp` `portal_id != 0U` test) on next C++ edit |
| 2026-12-21 | Pass 15 | Resumed `TORONTO1` from cold-verified `pass14-g17` (`(-370.59, 1.39, 2.50)`, `aim=(0.773, 0.635)`, `living=8`, `defeats=16`, `hit=80`, `shots=87`, `ammo=18/60`, `hp=100`, `armor=7`, `bonus=1`, `door_mask=188`) via `pass10_probe.py` (all commands terminated with `end`): `pass15-terrace-a` (`25s`, `exit 0`, `R1 L2 W18 W12 L10 W12 Q1 end`) reloaded `R1` (`ammo 18/60 -> 30/48`) and climbed the stone terrace stairs onto the elevated deck at `(-326.84, 17.97, 7.04)` (`aim=(0.955, -0.298)`, `hp=100`, `armor=7`, `door_mask=188`); `pass15-g16-a` (`24s`, `exit 0`, `L11 T2 (TF2 T6)x4 TF2 Q1 end`) turned south (`aim=(0.318, -0.948)`) toward charging Guard `#16` (`(-298.67, -40.69, 7.63)`, `dist=65.08`, `block=-1`, `lock=-1`, `shots 87->92`, `ammo 30->25/48`, `hit=80`); `pass15-g16-b` (`28s`, `exit 0`, `J1 W12 T2 (TF2 T6)x5 TF2 Q1 end`) advanced to `(-320.92, 4.49, 7.05)` (`aim=(0.402, -0.916)`) and scored **5/5 hits** (`event 8 lock=15`, `event 9,10 lock=-1`, re-acquired `lock=15` at `event 11..16`, fatal `event 17` clearing `lock=-1`; 6th shot fired at `event 19` after `lock=-1`) to eliminate **Guard `#16`** (`(-308.99, -20.74, 7.63)`, `hit 80->85`, `shots 92->98`, `ammo 25->19/48`, `defeats 16->17`, `living 8->7`, `hp=100`, `armor=7`); `pass15-g15-a` (`33s`, `exit 0`, `W30 L2 W22 T2 (TF2 T6)x5 TF2 Q1 end`) entered the elevated lobby to `(-298.12, -41.92, 7.63)` (`aim=(0.231, -0.973)`); Guard `#15` (`(-298.64, -69.60, 7.63)`, `dist=27.69`, `block=-1`) sat `lateral=6.90` right of crosshair (`lock=-1`, `shots 98->104`, `ammo 19->13/48`, `hit=85`); `pass15-g15-b` (`37s`, `exit 0`, `L3 T2 (TF2 T6)x4 TF2 L30 W40 Q1 end`) turned right (`aim=(0.008, -1.000)`), scored **5/5 `TargetLock` (`lock=14`) hits** (`event 7` locked, hits `event 8,10,12,14,16`, fatal `event 16` clearing `lock=-1`) to eliminate **Guard `#15`** (`(-298.57, -65.76, 7.63)`, `hit 85->90`, `shots 104->109`, `ammo 13->8/48`, `defeats 17->18`, `living 7->6`, `hp=100`, `armor=7`), and exited north onto the terrace at `(-320.05, -3.32, 7.06)` (`aim=(-0.552, 0.834)`); `pass15-east-a` (`38s`, `exit 0`, `R1 W28 L7 W12 L18 W52 L7 Q1 end`) reloaded `R1` (`ammo 8/48 -> 30/26`), descended the west stairs to `(-338.78, 24.96, 2.50)`, moved north to `(-338.12, 39.66, 2.46)`, and sprinted east along `y=39.39` (south of closed `door 9612` at `(-318.97, 54.20)`) to `(-277.72, 39.39, 2.50)` (`aim=(0.806, -0.593)`, `living=6`, `defeats=18`, `hit=90`, `shots=109`, `ammo=30/26`, `hp=100`, `armor=7`, `bonus=1`, `door_mask=188`); `pass15-east-b` (`24s`, `exit 0`, `D10 J7 T2 (TF2 T6)x4 TF2 Q1 end`) sidestepped to `(-284.92, 29.60, 2.52)` (`aim=(0.999, -0.049)`), where 5 shots stopped at `x=-263.85` (`shots 109->114`, `ammo 30->25/26`, `lock=-1`, `hit=90`) alerting Guards `#9` (`(-262.22, 27.60, 3.81)`) and `#2` (`(-262.25, 24.40, 3.81)`); `pass15-tent-south` (`25s`, `exit 0`, `D10 L6 W20 J12 W16 Q1 end` from `pass15-east-a`) flanked south to `(-274.26, 7.03, 2.50)` and east to `(-259.12, 5.29, 2.55)` into the narrow south gap outside the octagonal tent; `TORONTO1/DATA.HOG` `.COL` audit (`87332` tris across `376` buffers via `pass15_col_map.py`, `pass15_col_map_east.py`, `pass15_east_tent_audit.py`) identified the blocking west tent wall `TORONTO_DOWNTOWN_A75.COL` `ti=376,379` (`x=[-263.85,-263.85]`, `y=[12.24,28.24]`, `z=[2.21,14.20..14.21]`, `w10=0x8008`) and proved 2m `z=3.2..4.5` BFS from `(-278, 40)` reaches both `#9` and `#2` (`visited=737`, `g9_vis=True`, `g2_vis=True`, `g8_vis=False`) via the north corridor `y=48..54` east to `x=-244` then south into the tent; cold-verified **`pass15-east-a-cold`** (`OO_COLD=1` `W1 end`, `exit 0`, `14s`, `fresh process loaded QUICKSAVE and active name verified`, stepped to `(-277.72, 38.63, 2.50)`, `living=6`, `defeats=18`, `hit=90`, `shots=109`, `ammo=30/26`, `hp=100`, `armor=7`, `bonus=1`, `door_mask=188`); verified Release `omega_3d_sandbox_app_tests.exe` (`D:\OpenOmega-compat` CWD, `exit 0`, `all checks passed`); visually inspected `1280x896` PNGs (`pass15-terrace-a/9,12.png`, `pass15-g16-a/10,16.png`, `pass15-g16-b/10,18.png`, `pass15-g15-a/10,21.png`, `pass15-g15-b/16,19.png`, `pass15-east-a/11,13.png`, `pass15-east-b/7,18.png`, `pass15-tent-south/9,11.png`, `pass15-east-a-cold/5.png`) | verified (docs-only Pass 15 commit); primary resume save is cold-verified **`pass15-east-a`** (`(-277.72, 39.39, 2.50)`, `aim=(0.806, -0.593)`, `living=6`, `defeats=18`, `hit=90`, `shots=109`, `ammo=30/26`, `hp=100`, `armor=7`, `bonus=1`, `door_mask=188`); Pass 16 to watch low `armor=7`, move north from `(-277.72, 39.39)` to `y=50..54`, sprint east to `x=-244` and south into the octagonal tent opening to neutralize Guards `#9` (`(-255.71, 25.06, 3.81)` at `pass15-east-a-cold` `enemy 6`), `#2` (`(-248.41, 22.38, 3.80)` at `enemy 6`), audit `x=-240..-190, y=-40..80` for passage to Guard `#8` (`(-199.38, 6.71, 3.79)` at `enemy 6`), then clear Guards `#10`/`#12`/`#13` and `Trigger 3`/`4` (folding in Pass 10 non-blocking notes `tactical_mission_world.h:6062-6063`, `omega_app.cpp:7699-7724`, and `mounted_camera_tests.cpp` `portal_id != 0U` test on next C++ edit) |
| 2026-12-21 | Pass 16 | Resumed `TORONTO1` from cold-verified `pass15-east-a` (`(-277.72, 39.39, 2.50)`, `aim=(0.806, -0.593)`, `living=6`, `defeats=18`, `hit=90`, `shots=109`, `ammo=30/26`, `hp=100`, `armor=7`, `bonus=1`, `door_mask=188`) via `pass10_probe.py` (all commands terminated with `end`): `pass16-tent-a` (`38s`, `exit 0`, `J26 W11 L18 W28 L18 W20 L6 Q1 end`) routed north via `(-278.50, 51.76, 3.45)` and east along `y=51.76..54.72` to `(-244.16, 54.72, 3.80)`, then south into the octagonal tent opening to `(-242.18, 30.49, 3.79)` (`aim=(-0.443, -0.897)`, `hp=100`, `armor=7`), spotting Guards `#2` (`(-250.40, 15.85, 3.80)`, `dist=16.81`, `block=-1`, `lateral=0.90`) and `#9` (`(-258.30, 24.67, 3.81)`, `dist=17.16`, `block=-1`, `lateral=11.89`); `pass16-g2-g9` (`29s`, `exit 0`, `L1 T2 TF2 T6 TF2 T6 TF2 T6 TF2 T6 TF2 L8 T2 TF2 T6 TF2 T6 TF2 T6 TF2 T6 TF2 Q1 end`) scored **10/10 perfect `TargetLock` hits** (zero wasted rounds): eliminated **Guard `#2`** (`lock=1`, `event 7` locked, hits `event 8,10,12,14,16`, fatal `event 16` clearing `lock=-1`, `hit 90->95`, `shots 109->114`, `defeats 18->19`, `living 6->5`) and **Guard `#9`** (`lock=8`, `event 18` locked, hits `event 19,21,23,25,27`, fatal `event 27` clearing `lock=-1`, `hit 95->100`, `shots 114->119`, `defeats 19->20`, `living 5->4`), ending at `(-242.18, 30.48, 3.79)` (`aim=(-0.940, -0.340)`, `ammo=20/26`, `hp=67`, `armor=0`); `pass16-east-g8-a` (`20s`, `exit 0`, `R1 L22 W27 L18 Q1 end`) reloaded `R1` (`ammo 20/26 -> 30/16`) and moved north to `(-243.12, 63.75, 3.80)` (`aim=(0.998, 0.069)`); `pass16-east-g8-b` (`19s`, `exit 0`, `L2 W38 L16 Q1 end`) sprinted east to `(-197.34, 59.72, 3.76)` (`aim=(0.065, -0.998)`), spotting alerted Guard `#8` (`(-214.15, 19.46, 3.79)`, `dist=43.64`, `block=-1`, `lateral=19.38`, `ai=3`); `pass16-g8-kill` (`20s`, `exit 0`, `W12 L7 T2 TF2 T6 TF2 T6 TF2 T6 TF2 T6 TF2 Q1 end`) advanced south to `(-196.38, 45.03, 3.76)` (`aim=(-0.497, -0.868)`) and scored **5/5 `TargetLock` (`lock=7`) hits** (`event 8` locked, hits `event 9,11,13,15,17`, fatal `event 17` clearing `lock=-1`) to eliminate **Guard `#8`** (`(-207.59, 19.41, 3.79)`, `hit 100->105`, `shots 119->124`, `defeats 20->21`, `living 4->3`, `ammo=25/16`, `hp=67`, `armor=0`, zero damage taken); `pass16-east-south` (`33s`, `exit 0`, `R1 J6 W52 J18 W84 J18 Q1 end`) reloaded `R1` (`ammo 25/16 -> 30/11`), ran south down the east tent bay to `(-198.00, -6.16, 3.79)`, **collected a supply pickup (`picked 1->2`, `hp 67->82`, `armor 0->35`, `reserve 11->26`, `56` total rounds)**, stopped at south wall `TORONTO_DOWNTOWN_A46.COL` `ti=5,7` (`y=-7.76`, `x=[-207.76,-191.77]`), and slid east to `(-185.42, 1.52, 3.79)`; `pass16-exit-tent` (`41s`, `exit 0`, `J18 W14 L18 W51 J18 W32 J1 W16 J18 W8 L18 W36 Q1 end`) returned through the tent bay to `(-214.16, 59.41, 3.79)`; `pass16-to-blvd` (`42s`, `exit 0`, `L18 W3 J19 W32 J18 W8 L18 W38 J18 W68 J18 Q1 end`) exited the quarantine tent complex west via `(-253.76, 61.97) -> (-253.65, 51.76) -> (-300.34, 50.25, 2.51)` onto the open street and south onto the `z=7.06` terrace at `(-298.27, -16.61, 7.06)`; `pass16-blvd-east` (`47s`, `exit 0`, `J18 W54 L18 W6 L18 W62 J18 W99 Q1 end`) walked north to `(-298.27, 49.95, 2.51)`, east to `(-290.59, 50.26, 2.48)`, south at street level to `(-287.99, -14.30, 2.54)`, and east to `(-265.75, -19.13, 2.55)` (`aim=(1.000, -0.004)`, `living=3`, `defeats=21`, `hit=105`, `shots=124`, `ammo=30/26`, `hp=82`, `armor=35`, `bonus=1`, `picked=2`, `door_mask=188`); `pass16-blvd-g10` (`32s`, `exit 0`, `L18 W7 J18 W99 Q1 end`) stepped to `(-266.02, -22.21, 2.55)`, stopped by `TORONTO_DOWNTOWN_A99.COL` `ti=0,1,2,4` (`y=-23.81..-23.80`, `z=0.86..5.47`) and `TORONTO_DOWNTOWN_A45.COL` `ti=74,75` (`x=-264.15`); `TORONTO1/DATA.HOG` leak-free `.COL` BFS (`step=2, rad=1.45` — correcting an initial `step=3, rad=1.0` leak across `y=-7.76` — via `pass16_east_audit.py`, `pass16_east_g10_g12_g13.py`, `pass16-lowwall-route.log`) at `z=2.8..4.5` proved `BFS(-266, -20)` (`visited=30379`) reaches all three remaining guards (`#10` `(-58, 104)` `dist=0.0`, `#12` `(-22, 32)` `dist=0.0` base / elevated `z=20.35` via `TORONTO_DOWNTOWN_A16/A56/A58.COL`, `#13` `(-12, 158)` `dist=0.0`) via `(-266,-20)->(-270,-20)->(-270,-16)->(-282,-16)->(-282,12)->(-294,12)->(-294,-22)->(-290,-22)->(-290,-26)->(-86,-26)->(-86,28)->(-58,28)` (`#10` at `(-58,104)`, `#12` base at `(-22,32)`, `#13` via `(-74,28)->(-74,134)->(-70,148)->(-12,148)->(-12,158)`); cold-verified **`pass16-blvd-east-cold`** (`OO_COLD=1` `W1 end`, `exit 0`, `14s`, `fresh process loaded QUICKSAVE and active name verified`, stepped to `(-265.75, -19.17, 2.55)`, `living=3`, `defeats=21`, `hit=105`, `shots=124`, `ammo=30/26`, `hp=82`, `armor=35`, `bonus=1`, `picked=2`, `door_mask=188`); verified Release `omega_3d_sandbox_app_tests.exe` (`D:\OpenOmega-compat` CWD, `exit 0`, `all checks passed`); visually inspected `20` `1280x896` PNGs (`pass16-tent-a/9,11,13.png`, `pass16-g2-g9/8,16,27.png`, `pass16-east-g8-a/10.png`, `pass16-east-g8-b/9.png`, `pass16-g8-kill/9,17.png`, `pass16-east-south/8,12.png`, `pass16-exit-tent/18.png`, `pass16-to-blvd/9,13,17.png`, `pass16-blvd-east/11,14.png`, `pass16-blvd-g10/10.png`, `pass16-blvd-east-cold/5.png`) | verified (docs-only Pass 16 commit); primary resume save is cold-verified **`pass16-blvd-east`** (`(-265.75, -19.13, 2.55)`, `aim=(1.000, -0.004)`, `living=3`, `defeats=21`, `hit=105`, `shots=124`, `ammo=30/26`, `hp=82`, `armor=35`, `bonus=1`, `picked=2`, `door_mask=188`); Pass 17 to follow `pass16-lowwall-route.log` west/north/south around `A99`/`A45` to `(-290, -26)`, sprint east to `(-86, -26)`, clear Guards `#10` (`(-59.36, 110.02, 2.50)`), `#12` (`(-21.95, 31.80, 20.35)` via `A16/A56/A58` ramp audit), `#13` (`(-11.13, 159.09, 2.42)`), and investigate remaining closed doors (`9605`, `9612`, `2147483652`) and Stage 3/4 / Trigger 3/4 (folding in Pass 10 non-blocking notes `tactical_mission_world.h:6062-6063`, `omega_app.cpp:7699-7724`, and `mounted_camera_tests.cpp` `portal_id != 0U` test on next C++ edit) |
| 2026-12-21 | Pass 17 | Resumed `TORONTO1` from cold-verified `pass16-blvd-east` (`(-265.75, -19.13, 2.55)`, `aim=(1.000, -0.004)`, `living=3`, `defeats=21`, `hit=105`, `shots=124`, `ammo=30/26`, `hp=82`, `armor=35`, `bonus=1`, `picked=2`, `door_mask=188`) via `pass10_probe.py` (all commands terminated with `end`; `omega_app.cpp:15985` `kSandboxLookRateRadiansPerStep=0.045F` = `+-2.5783 deg` per `16 ms` sim step / `+-5.1566 deg` per nominal 2-step tick; observed `5.1566-5.3178 deg/tick` when a turn included a 3-step hitch tick; host-loop durations from `trace.log`): `pass17-escape-a` (`36.0s` host-loop, `exit 0`, `J36 W4 L18 W3 J18 W10 L18 W23 J18 W10 J18 W28 Q1 end`) exited the `A99`/`A45` pocket to `(-281.84, -22.20, 2.55)` (`aim=(0.231, -0.973)`, `living=3`, `defeats=21`, `hit=105`, `shots=124`, `ammo=30/26`, `hp=82`, `armor=35`, `bonus=1`, `picked=2`, `door_mask=188`); `pass17-east-a` (`36.6s`, `exit 0`, `L36 W5 J18 W10 J17 W10 J15 W99 Q1 end`) hit the `y=-22` red phone booth at `(-278.02, -22.13, 2.55)` (`sight[0]=1.60`); `pass17-out-west` (`29.9s`, `exit 0`, `L37 W29 J17 W19 J18 W36 Q1 end`) cleared north to `(-281.77, 15.55, 2.56)`, walked west up the `TORONTO_DOWNTOWN_B09.COL` ramp (raw `DATA.HOG`: `z=0.86..5.06` across `x=-282..-290` at `y=15.5`, max vertex `z=5.41`) onto the `z=7.06` terrace at `(-304.19, 15.86, 7.06)`, and moved south to `(-302.15, -14.50, 7.06)`; `pass17-drop` (`31.1s`, `exit 0`, `L17 W6 J17 W16 J16 W99 Q1 end`) reached the `C59.COL` upper deck (`z=6.03+1.6=7.63`) at `(-287.10, -39.88, 7.63)`; `pass17-south-east` (`31.1s`, `exit 0`, `L17 W40 J17 W99 Q1 end`) moved to `(-289.73, -91.03, 7.63)` -> `(-287.12, -84.29, 7.63)` (HUD displays up-arrow `290M` toward elevated Guard `#12` `(-21.95, 31.80, 20.35)`); **`.COL` floor-existence & underground-transition audit** (`pass17_audit.py`, `pass17_audit2.py` [caught odd-`xmin` grid-parity bug vs even start], `pass17_g10_g12_check.py`, `pass17_wide_audit.py`, `pass17_shortcut.py`, `pass17_toronto1_true_floor_map.py`, `pass17_underground_bridge.py`, `pass17_g12_stairs.py`, `pass17_west_and_g12_3d.py`): proved Pass 16's wall-only BFS (`pass16-lowwall-route.log`) and `pass17_wide_audit.py` routed across an **open-air void at `x=-184..-80` above the `z=-51.82` underground level** (`pass17-true-floor-map.log`: `mid-150,-28: [-51.82, -35.81]`, `mid-150,28: []`, `mid-150,64: []`), and wall-only `pass17-shortcut.log` (`vis=526`) showed `pass16-exit-tent`/`pass16-east-south` walled off from East surface; binned `1901` transition tris (`23` `.COL`s) and `999` underground floor tris (`z=-54..-48`, `x=[-383.6,-8.4], y=[-138.2,97.5]`) in `pass17-underground-bridge.log` (bbox inventory only — **no 3D walkable BFS or live underground traversal proved yet**): candidate West-side descent `.COL`s `B04.COL` (`x=[-332.2,-305.6], y=[94.6,130.3], z=[-26.0,0.8]`) / `A17.COL` (`z=[-24.3,16.8]`) -> `A125.COL` landing (`z=[-25.5,-9.5]` full cluster) -> `B24.COL` (`x=[-281.6,-254.9], y=[91.9,127.5], z=[-52.4,-25.5]`) / `A113.COL` (`z=[-50.6,-9.5]`); candidate East-side ascent `.COL`s `B25.COL` (`x=[-54.6,-27.9], y=[-168.2,-132.6], z=[-52.4,-25.5]`) / `A115.COL` (`z=[-50.6,-9.5]`) -> `A71.COL` landing (`z=[-25.5,-9.5]` full cluster) -> `B21.COL` (`x=[-3.9,22.7], y=[-171.0,-135.4], z=[-26.1,0.8]`) / `A107.COL` (`z=[-24.3,16.8]`); intermediate underground `.COL`s `A97/A79/A96/A134/A70/A69/A102/A128` await 3D floor-aware connectivity verification (`A66` is disjoint in X from `A96`/`A134`); `pass17-wide-audit.log` (wall-only BFS from `(-292,-30)`, `step=2, rad=1.45, z=2.8..4.5`, crossing the `x=-184..-80` void) found East District paths from `(-70,148)` to Guard `#13` (`(-12,158)`), Guard `#10` (`(-60,110)` via `(-40,148)->(-40,164)->(74,164)->(74,106)->(70,106)->(70,94)->(66,94)->(66,80)->(56,80)->(56,78)->(50,78)->(50,48)->(28,48)->(28,64)->(22,64)->(22,66)->(-20,66)->(-20,110)->(-40,110)->(-40,116)->(-60,116)->(-60,110)`), and **nearest reachable** (`BLOCKED` centers, `dist=2.0`) for `Door 2147483652` (`near=(-54,-20)`, center `(-56,-20)`) and `Door 9605` (`near=(10,-92)`, center `(10,-94)`); unwalled 3D floor BFS (`pass17-west-g12-3d.log`, `max_up=2.0, max_down=2.5, NO walls`) shows **Guard `#12` (`(-21.95, 31.80, 20.35)`)** on a `630`-node rooftop component (`z=16.0..25.0`, `x=[-62,-22], y=[20,120]`, incl. `A11/A16/A22/A44/A56/A58` from `pass17-audit.log` and `C28` at `z=18.01` from `pass17-g12-stairs.log`, plus two ladder rungs `(-42,110,16.0/17.0)`); direct ground LOS is blocked from `12` street spots (`pass17-pocket-g12.log`, hitting `A16/A58/A73/B23/A90`), and **`TORONTO_DOWNTOWN_A44.COL` contains 11 horizontal z-levels** (`8.01..18.01`, `1.00m` spacing, `x=[-42.4,-41.8], y=[108.7,110.7]`, `0.54m` total depth narrower than horizontal `kMissionPlayerColliderRadius=1.6F`, `1.13m` rise above `A91.COL` top `z=6.88`) inside Guard `#10`'s courtyard (`pass17-g12-stairs.log` text grep printed `POP NPC count=0` on binary `DATA.POP`, distinct from live `trace.log` `stage NEUTRALIZE`); confirmed `tactical_mission_world.h:3635-3910` (`TryConfigurePopMissionGraph`) gates Stage 3 (`Interact` `INTEL RELAY`) and Stage 4 (`ReachZone` `EXTRACT`) behind `Stage 2 (NEUTRALIZE)` (`EliminateGroup`, `living==0`); cold-verified **`pass17-escape-a-cold`** (`OO_COLD=1` `W1 end`, `exit 0`, `10.3s` host-loop, `fresh process loaded QUICKSAVE and active name verified`, stepped `(-281.84, -22.20, 2.55)` -> `(-281.54, -22.20, 2.55)`, `living=3`, `defeats=21`, `hit=105`, `shots=124`, `ammo=30/26`, `hp=82`, `armor=35`, `bonus=1`, `picked=2`, `door_mask=188`); verified Release `omega_3d_sandbox_app_tests.exe` (`D:\OpenOmega-compat` CWD, `exit 0`, `omega_3d_sandbox_app_tests: all checks passed`); visually inspected `6` `1280x896` PNGs (`pass17-escape-a/17.png`, `pass17-east-a/13.png`, `pass17-out-west/11.png`, `pass17-drop/11.png`, `pass17-south-east/9.png`, `pass17-escape-a-cold/5.png`) | verified (docs-only Pass 17 commit); primary resume save is cold-verified **`pass17-escape-a`** (`(-281.84, -22.20, 2.55)`, `aim=(0.231, -0.973)`, `living=3`, `defeats=21`, `hit=105`, `shots=124`, `ammo=30/26`, `hp=82`, `armor=35`, `bonus=1`, `picked=2`, `door_mask=188`); Pass 18 to run a true 3D floor+wall-aware BFS across candidate West->Underground->East `.COL`s (`B04/A17->A125->B24/A113`, underground `A97/A79/A96/A134/A70/A69/A102/A128`, `B25/A115->A71->B21/A107`), navigate live from `pass17-escape-a` to East District (`z=0.82`), clear Guards `#13`, `#10`, and `#12` (auditing/implementing clean-room geometry-driven ladder climbing if `A44`'s `0.54m`-deep `1.00m`-spaced vertical rungs block live ascent, folding in Pass 10 notes `tactical_mission_world.h:6062-6063`, `omega_app.cpp:7699-7724`, `mounted_camera_tests.cpp` `portal_id != 0U` test), then inspect closed doors (`9605`, `9612`, `2147483652`) and Stage 3/4 / Trigger 3/4 |
| 2026-12-21 | Pass 18 | **True 3D floor+wall BFS & live `TORONTO1` West->Underground->East traversal (`Door 9612` & `Door 9605` opened; `door_mask` `188 -> 191`, `7/8` doors open):** built `pass18_bfs3d.py` (`rad=1.6`, `walkable_normal_dot=0.5`, even parity `step=2`, `29135` tris, `22176` floored cells) and `pass18_diagnose_blockers.py` (`pass18-bfs3d.log`, `pass18-diagnose-blockers.log`, `pass18-waypoints.log`): `FLOOR_ONLY_JUMP` (`visited=22767`) reached all surface/underground targets (`Door9612`, `WestStairTop_B04`, `WestLanding_A125`, `Underground_West/Mid/East`, `EastLanding_A71`, `EastStairTop_B21`, `Door9605`, `Door2147`, `EastDistrict_Core`, `Guard13`, `Guard10`, `LadderA44_Base`); `STRICT_R16` (`visited=2714`, walls=ON) stopped right at `Door 9612` (`(-318, 54, 0.90)` on `A45.COL`, blocked only by `TORONTO_DOWNTOWN_A95.COL` shutter lip `z=0.94..1.24`), and `min_wall_path` confirmed zero static wall blockers through the West escalators (`B04/A17` center `x=-312` -> `A125` landing `y=140..146, z=-25.51` -> `B24/A113` center `x=-275`), Underground Mall (`z=-51.82`), and East escalators (`B25/A115` center `x=-48` -> `A71` landing `y=-182..-188, z=-25.51` -> `B21/A107` center `x=+2`) to `Door 9605` (`(9.44, -94.87, 5.35)` / `A101.COL`) and **Guard `#10`** (`0` wall hits beyond `Door 9605`). Also measured exact live `TORONTO1` `debriefprobe.exe` kinematics (`pass18-to-door9612/trace.log`): `40.00 m/s` horizontal (`0.6400 m/step`, `1.2800 m` nominal 2-step tick; `~0.94 m/tick` ascending East stair 1) and `+-2.5783 deg/step` (`+-5.1566 deg` nominal 2-step tick, `5.30 deg/tick` on `34ms` hitch ticks). **Live `TORONTO1` progression from cold-verified `pass17-escape-a`** (all `pass10_probe.py` runs ended with `end`, `exit 0`, active profile verified; `data_root=D:\OmegaStrain-Reimplementation\private\extracted-disc`): `pass18-to-door9612` (`J32 W29 L7 W4 J24 W13 L17 W14 J17 W6 L18 W6 J19 W4 L19 W2 J18 W11 L17 W13 Q1 end`) -> `(-320.39, 52.92, 2.50)`, `aim=(-0.017, 1.000)`, directly facing chained glass double doors `Door 9612`; `pass18-open-9612` (`S3 L3 F2 J2 W20 Q1 end`) shot out `Door 9612`'s padlock (`open 1, hp 0, door_mask=190, shots=125`) and entered Carthage Underground Mall to `(-318.40, 75.25, 2.42)`; `pass18-ug-west` (`L5 W10 J6 W43 L17 W29 L18 W51 Q1 end`) descended `A17` -> `A125` (`(-315.54, 141.73, -23.91)` -> `(-277.84, 143.91, -23.91)`) -> `A113` to underground mall floor `(-279.82, 77.70, -50.22)`; `pass18-ug-east` (`J18 W15 L1 W53 L17 W80 W72 J17 W95 W15 Q1 end`) crossed to `(-174.44, -125.16, -50.22)`; `pass18-ug-to-9605` (`J18 W5 L17 W97 L17 W51 J17 W38 J17 W65 Q1 end`) crossed the `y=-116..-122` lane to `(-47.56, -116.52, -50.22)` and ascended partway up East stair 1 (`(-46.68, -164.64, -26.21)`) before sliding back to `(-45.57, -113.59, -50.22)`; `pass18-east-ascent` (`J17 W2 J18 W67 J17 W39 J17 W80 Q1 end`) ascended East stair 1 -> `A71` landing (`(-45.23, -179.84, -23.91)` -> `(4.62, -177.43, -23.91)`) -> East stair 2 to East District `(-2.90, -97.25, 2.66)` (`floor 0` ledge); `pass18-open-9605` (`L18 W8 J17 F2 W12 Q1 end`) stepped to `(8.27, -96.35, 2.42)` facing chained `Door 9605` (`shots=126`); `pass18-break-9605` (`S2 L3 F3 J3 W14 Q1 end`) broke `Door 9605`'s padlock (`open 1, hp 0, door_mask=191, shots=127`) and stepped onto the East District street `(8.45, -80.35, 2.31)`; cold-verified **`pass18-east-cold`** (`OO_COLD=1`, `W1 end`, `exit 0`, `fresh process loaded QUICKSAVE and active name verified`, stepped `(8.45, -80.35, 1.60)` -> `(8.46, -79.07, 1.60)`, `aim=(0.011, 1.000)`, `floor 1`, `living=3`, `defeats=21`, `hit=105`, `shots=127`, `ammo=27/26`, `hp=82`, `armor=35`, `bonus=1`, `picked=2`, `mask=17`, `door_mask=191`, `stage NEUTRALIZE`, `complete 1`); logged remaining living guards `#10` (`(-54.11, 105.62, 2.50)`, `dist=195.0m`), `#12` (`(-21.95, 31.80, 20.35)`, `dist=116.4m`), `#13` (`(-11.13, 159.09, 2.42)`, `dist=239.0m`), only closed door `2147483652` (`(-55.99, -19.90, 5.45)`), and untriggered `Trigger 4` (`(-69.81, 129.22, 2.50)`) / `Trigger 3` (`(-633.15, 35.65, 26.70)`). **Pass 18 `.COL` ladder inspection (`A91` + `A44` + `C28` + `A22`):** confirmed `A91.COL` provides stepped access (`0.90 -> 3.5..3.81 -> 4.58..4.89 -> 5.76..6.88`, jumpable with `jump_speed=14, g=30 => 3.27m`) right to the base of `A44.COL`'s 11 horizontal rungs (`8.01..18.01`, `1.00m` pitch, `x=[-42.38,-41.84], y=[108.66,110.66]`, `0.54m` deep, `0.14m` vertical faces) reaching `C28.COL` (`z=18.01`) -> `A22.COL` (`z=18.02`) -> Guard `#12`. **Code & tests (Pass 10 non-blocking items):** guarded `std::clamp` in `native/apps/openomega/tactical_mission_world.h:6062-6066` so `probe_lo <= probe_hi` holds before clamping (midpoint fallback when `head_max_z - sill_min_z < 1.5F`), and added `PortalBatchesExcluded()` in `native/tests/mounted_camera_tests.cpp` verifying non-zero `portal_id` batches are excluded from `MountedCameraGeometry::Build` (and portal-only sets return empty geometry). Built Release `omega_mounted_camera_tests` + `omega_3d_sandbox_app_tests` via `build.ps1 -j 4` (`exit 0`, `0 error(s), 0 warning(s), foreign deps: 0`, `pass18-build.log`); ran both with `D:\OpenOmega-compat` CWD (`CAMERA_RC=0`, `mounted camera tests passed`; `SANDBOX_RC=0`, `omega_3d_sandbox_app_tests: all checks passed`; `pass18-camera-tests.log`, `pass18-sandbox-tests.log`). Visually inspected `10` `1280x896` PNGs (`pass18-to-door9612/26.png`, `pass18-open-9612/8.png`, `pass18-open-9612/10.png`, `pass18-ug-west/9.png`, `pass18-ug-west/13.png`, `pass18-east-ascent/11.png`, `pass18-east-ascent/14.png`, `pass18-open-9605/11.png`, `pass18-break-9605/11.png`, `pass18-east-cold/5.png`) | verified (Pass 18 commit pending final DCO gate); primary resume save is cold-verified **`pass18-break-9605`** (`(8.45, -80.35, 1.60)` settled in `pass18-east-cold`, `aim=(0.011, 1.000)`, `living=3`, `defeats=21`, `hit=105`, `shots=127`, `ammo=27/26`, `hp=82`, `armor=35`, `bonus=1`, `picked=2`, `door_mask=191`); Pass 19 to clear Guards `#10`, `#13`, and `#12` (inspect/implement clean-room geometry-driven ladder climbing seam for `A44` rung stacks with zero hardcoded coords/levels if blocked, plus inspect `omega_app.cpp:7699-7724`), open remaining closed `Door 2147483652` (`(-55.99, -19.90)`), and verify Stage 3/4 / Trigger 4 (`(-69.81, 129.22)`) and Trigger 3 (`(-633.15, 35.65)`) |
