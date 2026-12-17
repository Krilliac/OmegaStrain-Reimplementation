# OpenOmega engine and SDK roadmap

This document is the long-horizon implementation plan accepted by
[`ADR 0004`](adr/0004-compatibility-first-engine-sdk.md). It complements the compatibility milestones
in [`03-Milestones.md`](03-Milestones.md); it does not postpone reusable design until compatibility is
complete or expand the clean-room boundary.

## Target product shape

- **Runtime:** will load supported owner data or project-owned cooked content and run the game.
- **Engine:** will own platform-neutral promoted semantic data and runtime subsystem contracts.
- **SDK:** will import, inspect, validate, cook, debug, author, and package content through those
  contracts.
- **Compatibility modules:** understand retail containers, formats, save interchange, and any
  optional original-format export. They are engine leaves, not the engine's storage model.

The evidence ledger, format dossiers, and decoder coverage matrix remain authoritative for current
format status. This roadmap defines promotion rules and future exits rather than duplicating that
changing inventory.

## Target data flow

```text
private behavioral research
        |
        v
public-safe evidence -> bounded retail adapters --+
                                                   |
project-owned source -> native source importers ----+-> promoted semantic IR
                                                        |
                                                        v
                                            deterministic asset compiler
                                                        |
                                                        v
                                           versioned cooked data/cache
                                                        |
                                                        v
                                             AssetService and runtime

promoted semantic or source-preserving compatibility values -> optional tool-only exporters
```

Owner-derived cooked caches are rebuildable private outputs. They remain ignored and never become
release payloads. The runtime will consume promoted semantic or cooked values rather than teaching
every engine subsystem about every retail layout.

## Capability maturity

Every asset or behavior family is tracked independently through these levels:

0. **Recorded:** aggregate evidence or an explicitly labeled falsifiable hypothesis exists.
1. **Inspected:** a bounded native descriptor/envelope validates its declared structural boundary;
   the evidence state remains explicit.
2. **Semantic:** an importer publishes owned semantic IR supported by independent evidence.
3. **Composed:** content services resolve dependencies without leaking retail representations.
4. **Integrated:** runtime systems consume the promoted semantic value through explicit ownership and thread
   contracts.
5. **Matched:** named behavioral comparisons and regressions justify the compatibility claim.
6. **Authorable:** project-owned source can validate, cook, reload, and run through the same engine
   contract.
A family may stop at any level. In particular, an inspected passive descriptor or source-preserving
owned value is not promoted semantic IR, and a semantic value is not automatically safe to serialize
as a stable SDK format.

**Exportable** is an optional, independent facet rather than a sequential maturity level. An exporter
earns that facet only through its own lawful, bounded, synthetic round-trip and target-acceptance
evidence. Exportability may be established whenever its contract is ready; it neither implies runtime
maturity nor gates authoring or the reusable-engine proof.

## Cross-cutting invariants

- Retail parsing stays in stateless or explicitly owned compatibility leaves.
- Every published value owns its data. Existing source-preserving compatibility values may retain
  structural text, raw flags, observed fields, or locators without becoming stable engine IR.
- Promoted semantic/cooked values express only evidenced semantics; provenance, source locators, and
  round-trip state remain separate from them.
- The composition root owns lifecycle-heavy services; components remain world-owned plain state.
- Worker threads read/decode, the game thread publishes and mutates simulation, the render thread owns
  GPU work, and the audio callback never performs file I/O or blocking decode.
- Cross-thread boundaries use immutable packets, bounded queues, or generation handles.
- Public APIs name thread affinity, ownership, failure, bounds, and reload behavior.
- Editor and command-line tools depend on engine/SDK contracts; shipping engine targets never depend
  on editor code.
- New abstractions require a second real consumer or a test proving title-independent use.
- Every promotion cites synthetic tests, corpus-safe evidence where applicable, and a behavioral
  oracle before claiming parity.

## Staged work

### SDK-0: Documentation and evidence baseline

- Keep the decoder matrix, dossiers, evidence ledger, ADRs, architecture, and milestones consistent.
- Track structure, semantic promotion, runtime integration, and behavioral parity as separate facts.
- Record rejected hypotheses so tools and APIs do not silently revive them.

Exit: source and documentation agree, and every promoted capability names its evidence and tests.

### SDK-1: Unified importer boundary

- Converge eligible semantic decoders behind a bounded typed import contract while leaving
  source-preserving structural values explicitly classified.
- Keep passive descriptors available to inspection tools but ineligible for runtime cooking.
- Preserve typed failures and resource budgets without exposing private identities or bytes.

Exit: eligible semantic decoders can be invoked deterministically through one import surface while
retail-specific and source-preserving types remain below it.

### SDK-2: Semantic IR v1

- Version scene, render mesh, collision, material, texture, skeleton, animation, audio, UI, and
  mission values incrementally as their semantics become proven.
- Define dependency references, migrations, and deterministic serialization only for stable values.
- Keep source-preserving round-trip data outside promoted runtime IR; wrap or migrate existing
  compatibility `*IR` values rather than treating their current names as stability promises.

Exit: project-generated semantic fixtures serialize, migrate, and round-trip deterministically.

### SDK-3: Native asset compiler and cache

- Add a deterministic asset compiler (working name `omega_assetc`).
- Build a dependency graph and versioned cooked chunks with atomic publication and bounded reads.
- Keep owner-derived outputs in an ignored, reproducible cache.
- Move `AssetService` toward immutable cooked generations without making it retail-format-aware.

Exit: a project-generated scene boots solely from native cooked assets.

### SDK-4: Read-only Workbench and diagnostics

- Provide asset, dependency, semantic-IR, scene, texture-policy, audio, and structural-diff views.
- Keep editor state above importers and renderer resources behind render-service contracts.
- Make every report safe for the public/private boundary by construction.

Exit: every semantic family and approved passive descriptor can be inspected without mutation or
private-data leakage.

### SDK-5: Evidence-gated vertical slices

- Scene: placement, visibility, cameras, material/texture binding, and render geometry.
- Actors: skeleton hierarchy, skinning, animation timing, collision, and controllers.
- Missions: independently rewritten objectives, triggers, AI, inventory, and checkpoints.
- Front end: UI/font semantics only after consumer and behavioral evidence.
- Media: title selection, timing, subtitles, mixing, and lifecycle policy.

Each slice follows evidence -> importer -> semantic IR -> compiler -> runtime/tool -> regression.

Exit: at least one complete level and mission loop use stable semantic/cooked contracts rather than
diagnostic projections.

### SDK-6: Authoring and mod SDK

- Define project-owned source formats and validators.
- Add standard interchange/DCC import where it preserves the engine contract.
- Add scene/prefab/UI/mission authoring and frame-boundary hot reload through immutable generations.
- Publish documentation and completely project-authored examples.

Exit: a contributor can author, cook, package, and play a project-authored sample without retail data.

### SDK-7: Optional exporters

- Prefer native project/cooked export, then standard interchange such as glTF, PNG, and WAV.
- Isolate original-format writers/repackers in optional compatibility tooling.
- Require synthetic exact round-trips and independent target acceptance before claiming compatibility.
- Never emit or translate executable retail instruction payloads.

Exit: each advertised exporter has a bounded contract and an automated acceptance test.

SDK-7 is independent and optional. It does not gate SDK-8.

### SDK-8: Reusable-engine proof

- Freeze an initial public API/version policy only after real external use.
- Supply a sample project, packaging contract, extension points, reference documentation, and CI.
- Demonstrate that title compatibility is an adapter/composition layer rather than a core dependency.

Exit: a non-Omega, project-owned demo uses the same engine and toolchain successfully without owner
data. Its link graph is checked against an allowlist of deliberately promoted engine/SDK targets and
contains no retail/compatibility adapter or Omega title-composition/app-host target.

## Decision checkpoints

Create or amend an ADR before stabilizing a new public subsystem, cooked format, plugin boundary,
scripting/mission language, editor persistence format, network replacement protocol, or original-
format exporter. Each decision must state callers, sole owner, borrowed dependencies, thread
affinity, teardown order, reload boundary, compatibility impact, and the regression that proves it.

## Current staged status (`E-0131`..`E-0157`)

Formalized in [`ADR 0013`](adr/0013-cooked-asset-container-and-sdk-boundaries.md). Every row below
reflects verified clean-room builds and tests only; retail parity remains unclaimed.

| Stage | Status | Verified deliverables & regressions | Remaining exit gaps |
| --- | --- | --- | --- |
| **SDK-0** | Active / synced | `E-0131`..`E-0157` ledger records, ADR 0009 + ADR 0013, Wave 18 atmospheric depth fog, 32-slot Briefing level picker + `[`/`]`/`F4` deploy, and OTS aim/tracer/alert-NPC combat feel architecture & milestones synced (`_APP_CORE_EDGES` multiplayer boundary + lower-layer isolation enforced); public-tree, dependency, ledger, and DCO gates green | Ongoing sync as later slices land |
| **SDK-1** | Core + multi-primitive textured GLB importer landed (`E-0134`, `E-0145`, `E-0147`, `E-0149`) | `omega::content::ImportAssetBytes` (`asset_importer.{h,cpp}`, `omega_asset_importer_tests`) dispatching all 8 semantic decoders and rejecting envelope/passive/unknown families, plus multi-mesh/multi-primitive + textured glTF 2.0 `.glb` importers (`ImportSpatialMeshFromGlb`, `ImportTexturedModelFromGlb`, `omega_interchange_exporters_tests`) wired into `omega_assetc cook-glb` and `cook-tree` | Skeletal/skinning glTF DCC source import alongside `OOSCENE1` and retail adapters |
| **SDK-2** | v1 container + animation & scene-manifest chunks landed (`E-0134`, `E-0143`, `E-0145`, `E-0147`) | Versioned deterministic `OOCOOK01` serialization (`cooked_asset_container.{h,cpp}`, `omega_cooked_asset_container_tests`) for `SpatialMeshIR`, `MaterialCatalogIR`, `TextureStorageIR`, `MonoPcm16IR`, `ModelIR`, binary `CookedAnimationClipIR` (`AnimationClip=6`, with runtime bridge in `omega_animation_clip_tests`), and `CookedSceneManifestIR` (`SceneManifest=7`) | UI binary chunk coverage + v1->v2 migration tests |
| **SDK-3** | CLI + inspect + textured GLB & ISO level cook + cache landed (`E-0134`, `E-0138`, `E-0139`, `E-0143`, `E-0145`, `E-0147`, `E-0149`, `E-0151`) | Standalone `omega_assetc` (`cook-tree` with `.glb`, `cook-level` directly from `.iso` or data-root emitting synthetic-key `SpatialMesh` + `MaterialCatalog` + `TextureStorage` + `MonoPcm16`, `cook-scene [--export-glb]`, textured `cook-glb`, `verify-package`, `inspect-package`, `export-package`; `omega_assetc_process_contract`), `CookedAssetCache` (`AnimationClip` & `SceneManifest` lookup + rollback), `CookedSandboxScene::scene_manifest`, + transactional `F5` hot-reload of scene, textures & animation clips in `--3d-sandbox --cooked-package` | Shipping non-diagnostic cooked-generation `AssetService` boot |
| **SDK-4** | CLI + ISO recon + viewer + live telemetry & visual smoke landed (`E-0131`, `E-0134`, `E-0139`..`E-0157`) | `AssetReconnaissance` (`RunAssetReconnaissanceOnDirectory`, `RunAssetReconnaissanceOnVfs`, `RunAssetReconnaissanceOnIso`), `LoadLevelVisualGeometryDiagnostic`, `omega_tool` inspection, validation & GLB export CLIs (`asset-recon-iso`, `iso-list-levels`, `inspect-ooscene`, `validate-glb`, `export-ooscene-glb`, `vum-visual-export-glb`; `omega_tool_asset_recon_process_contract`), `omega_assetc inspect-package`, shaded `--canonical-level-view` with 448x16 2D HUD, live `F3` `FrameTimeTracker` telemetry overlay, dark-navy clear color & frustum visibility logging (`omega_canonical_level_viewer_app_tests`, `omega_frame_time_tracker_tests`), `tools/pcsx2_resymbol_bridge.py`, `tools/launch_openomega_smoke.py` | Interactive read-only Workbench GUI and structural-diff views |
| **SDK-5** | Live ISO streaming, transactional multi-level & Briefing deploy, depth-fog/alpha-cutout/vertex-lit sub-strip VUM rendering, OTS aim & combat feel, smooth mouse-look, multi-level POP NPC patrols, locomotion & hit-confirm audio, grounded jump, co-op events, tactical blending, telemetry & recovery landed (`E-0133`, `E-0135`, `E-0138`..`E-0157`) | 512-draw depth + textured + slot-3 `VertexColor` + `clip(albedo.a - 0.25f)` alpha-cutout + view-space night-sky depth-fog (`[95, 360]`) 3D GPU host, VFS ISO9660/HOG enumeration & `ReadRange`, `GameDataService` ISO level/media loaders, per-section-tag provisional `DecodePopGameObjects`, provisional `VUM` visual geometry decoder (`MSCL`, `USN=1`, `T`-record `material_index`, PS2 GS `V3-8` colors, 6-quadword `V4-32` header strip-break sub-strip splitting) + `LevelRenderBridge` PS2 GS `PSMCT32` (`Indexed8`/`Indexed4` + `Packed32`) & `Packed32` diagnostic expansion + cached material-to-texture binding & per-vertex color propagation, opt-in grounded jump physics in `CharacterController`, 32-slot `BriefingRoomSession` + `BuildMountedLevelBriefingScenes`, `--3d-sandbox` (live ISO/cooked multi-texture `.TDX` streaming up to 464 live ISO / 28 cooked textures with 1024-slot double-buffered transactional `F8`/`F9` & `[`/`]`/`F4` Briefing-deploy multi-level ISO switching, `Ps2GsDoubleClamped` alpha cutouts + all-zero-alpha safety net, pre-allocated HUD & zero-leak `F5` reload + CRT-lifted vertex-lit material-batched `VUM` world rendering with real UVs alongside `.COL` `SpatialBvh` collision & all-cell static fallback + Spacebar grounded jump, `LShift` sprint / `LCtrl` crouch camera offsets, `V`/RMB over-the-shoulder tactical aim with BVH shoulder-probe wall-clipping, `F`/LMB fire with 4-slot decaying hitscan weapon tracers & procedural hit-confirm audio + smooth RMB/`M`-toggle third-person/FreeFly mouse-look with zero-deadzone pitch clamping & pitched BVH wall-clip + floor-snapped objective beacon pads + short-cue-gated `<= 0.45s` `.VAG` audio blocking multi-second dialogue lines with synthesized gunshot/hit-confirm/chime/detonation/jump/land/footstep SFX into `AudioMixer`/`AudioMixStream`, manifest-driven spawn/multi-phase `MissionGraphRuntime` DAG/up to 24 floor-snapped patrolling NPCs (priority manifest > provisional `.POP` NPC spawns + `.POP` nav-node chains > synthetic fallback)/`'C'` grounded tactical cover snap & occlusion, Lambertian-shaded 11-joint player with live crouch/aim clip blending & cooked clip overrides, distinct raised-weapon ~15 Hz throttled alert/chasing NPC + neutralized/Emerald co-op humanoids mirroring stances, live `MpSessionRunner` UDP `--mp-host`/`--mp-join`/`--mp-name` with `Hello` retry & live `OOCOOP01` `WeaponShot`/`ThrowableToss`/`NpcDamaged`/`ObjectiveCompleted`/`CheckpointSynced` replication, live `AudioMixStream` -> `SdlAudioService` cues, `F3` telemetry HUD, `F5` reload, `F6`/`F7` checkpoints, `F8`/`F9` level switch, `[`/`]`/`F4` briefing select/deploy, `stealth_cover`, `SpatialBvh`, 448x64 HUD/palette atlas with `LVL`/`CRH`/`RUN`/`AIR`/`MLK`/`AIM` badges, `input_bindings.cfg` / `--input-profile` auto-load, live `BriefingRoomSession` + `DeploySelectedBriefingLevel()`, live `InteractiveControlsEditor`, live `CrashRecoverySentinel` safe-mode lifecycle in `openomega` & `openomega_launcher`; `omega_3d_sandbox_app_tests`, `omega_sdl_gpu_mesh_smoke`, `omega_pop_game_objects_decoder_tests`, `omega_mp_coop_events_tests`, `omega_mp_session_runner_tests`, `omega_briefing_controls_panel_tests`, `omega_crash_recovery_sentinel_tests`, `omega_character_controller_tests`), live `SdlInputService` remapping & relative mouse delta tracking (`omega_sdl_input_tests`, `omega_input_bindings_tests`), `omega_mp_node --sync-ticks --coop-events` (`omega_mp_node_process_contract` 9/9) | Shipping non-diagnostic runtime composition and evidence-backed retail behavioral parity |
| **SDK-6** | Authoring loop + live manifest & textured GLB playback landed (`E-0139`..`E-0149`) | `OOSCENE1` (`ProjectSceneSource` with `cover`, `objective`, `patrol` emitting `CookedSceneManifestIR` played live in `--3d-sandbox`), `omega_assetc cook-scene [--export-glb]` & textured `cook-glb`, `omega_tool inspect-ooscene` & `validate-glb`, `MissionGraphRuntime` objective DAG & checkpoints (`omega_mission_graph_tests`), three original scenes (`training_courtyard.ooscene`, `dockyard_infiltration.ooscene`, `research_facility.ooscene`), `omega_sdk6_cook_and_boot_contract` | Richer prefab/UI authoring formats and skeletal DCC import |
| **SDK-7** | Textured glTF 2.0 + WAV/PNG + multi-primitive GLB landed (`E-0134`, `E-0141`, `E-0143`, `E-0145`, `E-0147`, `E-0149`, optional) | Self-contained textured glTF 2.0 `.glb` (`ExportTexturedMeshToGlb`, `ValidateTexturedGlbContainer`), multi-primitive & textured `.glb` importers (`ImportSpatialMeshFromGlb`, `ImportTexturedModelFromGlb`), WAV, and PNG exporters + validators (`omega_interchange_exporters_tests`), `omega_tool` `validate-glb` / `export-ooscene-glb` / `vum-visual-export-glb`, plus `omega_assetc cook-scene --export-glb` & textured `cook-glb` | Skeletal/skinning/animation glTF extensions and optional original-format writers if justified |
| **SDK-8** | External-consumer `OpenOmegaSDK` CMake package verified (`E-0135`, `E-0143`, `E-0149`) | `omega_engine_proof_sample` + `omega_engine_proof_link_contract` + `OpenOmegaSDK` CMake install/export (`COMPONENT OpenOmegaSDK EXCLUDE_FROM_ALL`) + out-of-tree `samples/sdk8_external_consumer/` + `omega_sdk_external_consumer_contract` (Debug & Release) verifying `{OpenOmega::omega_assets, omega_simulation, omega_gameplay, omega_persistence, omega_profiles}` and self-contained header-only allowlist with zero retail/core/SDL edges | Public API/ABI stability freeze after external adoption |
