# ADR 0013: Cooked asset container (`OOCOOK01`) and Wave 3 SDK/engine boundaries

- Status: Accepted
- Date: 2026-12-16
- Supersedes: None (extends [ADR 0004](0004-compatibility-first-engine-sdk.md) and [07-Engine-and-SDK-Roadmap.md](../07-Engine-and-SDK-Roadmap.md))
- Evidence: `E-0134`, `E-0135`

## Context

`07-Engine-and-SDK-Roadmap.md` (§Decision checkpoints) requires an explicit ADR before stabilizing
a new public subsystem, cooked format, persistence schema, network replacement protocol, or
reusable-engine link boundary. Waves 1–3 (`E-0131`..`E-0135`) introduced five foundational
project-owned boundaries that must remain strictly clean-room, bounded, and isolated from
unproven retail parity claims:

1. SDK-1 unified import facade (`omega::content::ImportAssetBytes` / `AssetImporter`),
2. SDK-2/3 versioned cooked asset container (`OOCOOK01`, `omega::asset::CookedAssetContainer`),
3. M7 clean-room replacement multiplayer wire codec and lobby state machine (`OOMP0001`,
   `omega::multiplayer`),
4. M6 durable native campaign progression (`OOCAMP01`, `omega::profiles::CampaignProgressStore`),
5. M10 / SDK-8 retail-independent engine proof and mechanical link-graph contract
   (`omega_engine_proof_sample` + `omega_engine_proof_link_contract`).

This ADR records the exact callers, ownership, borrowed dependencies, thread affinity, teardown
order, reload boundary, compatibility impact, and executable regressions for each boundary.

## Decisions

### 1. SDK-1 Unified Importer Boundary (`AssetImporter`)

- **Location:** `native/include/omega/content/asset_importer.h`,
  `native/src/content/asset_importer.cpp` (`omega_content`).
- **Contract:** Single bounded entry point `ImportAssetBytes(AssetFamily, span<const byte>, DecodeLimits)`
  returning `std::expected<ImportedAsset, AssetImportError>`. Dispatches the eight eligible
  canonical semantic decoders (`.col` -> `SpatialMeshIR`, `.pop` -> `LevelManifestIR`, `.tdx` ->
  `TextureStorageIR`, `.vum` -> `MaterialCatalogIR`, `.vag` -> `MonoPcm16IR`, `.fnt` ->
  `FntV3IR`, `.gui` -> `FrontendWidgetDocumentIR`, `.ie` -> `FrontendVisualDocumentIR`) into
  fully owned `std::variant` values. Structural envelopes (`.lpd`, `.par`, `.skas`, `.vpk`) and
  passive descriptors (`.ska`, `.skl`, `.skm`, `.so`, `.tbl`) fail closed as
  `InspectionOnlyNotCookable`; unproven/unknown families (`.pf`, `.tm2`, `.pss`, etc.) fail closed
  as `UnsupportedFamily`.
- **Callers:** Native asset compilers (`omega_assetc`), offline inspection tools (`omega_tool`),
  and test harnesses.
- **Sole owner:** Caller owns the returned `ImportedAsset` value; the importer holds no global
  mutable state.
- **Borrowed dependencies:** Input byte span borrowed only for the duration of the call; private
  implementation calls stateless `omega_retail_formats` decoders.
- **Thread affinity:** Stateless, reentrant, callable from any ordinary or worker thread; never
  suitable for an audio callback.
- **Teardown order:** Value-only; no persistent resources to tear down.
- **Reload boundary:** Safe across frame-boundary reloads; no raw pointers, retail spans, or
  vtables cross the boundary.
- **Compatibility impact:** Consolidates retail-to-canonical dispatch behind one typed boundary
  without leaking retail parser structs or private paths; asserts no retail runtime parity.
- **Executable regression:** `omega_asset_importer_tests`.

### 2. SDK-2/3 Cooked Asset Container (`OOCOOK01`)

- **Location:** `native/include/omega/asset/cooked_asset_container.h`,
  `native/src/asset/cooked_asset_container.cpp` (compiled into `omega_core`; public headers under
  `native/include/omega/asset/`).
- **Contract:** Deterministic, self-contained binary container with magic `OOCOOK01` (v1),
  per-chunk typed records (`SpatialMeshIR`, `MaterialCatalogIR`, `TextureStorageIR`,
  `MonoPcm16IR`, `ModelIR`), FIPS 180-4 SHA-256 payload digest verification, pre-validation
  remaining-byte bounds before every `reserve()`, full `ValidateModelIR` parity on decode,
  sibling-temp atomic file writes (`WriteCookedPackageAtomic`), and symlink/reparse rejection.
- **Callers:** Asset compilers, runtime cooked loaders, interchange exporters, and tests.
- **Sole owner:** Caller owns in-memory `CookedAssetPackage` / decoded IR values and output file
  lifecycle; container codecs own no background threads or file locks beyond a single call.
- **Borrowed dependencies:** Input spans or filesystem paths borrowed only for the duration of
  encode/decode/read/write.
- **Thread affinity:** Pure in-memory encode/decode is reentrant on any worker or main thread;
  file I/O entry points belong on worker/tool threads, never on the audio callback or render loop.
- **Teardown order:** Stateless value codecs; atomic temp files are removed on error before return.
- **Reload boundary:** Immutable versioned binary artifact designed as the frame-boundary reload
  unit for future cooked `AssetService` generations.
- **Compatibility impact:** Strictly project-owned native container format. Owner-derived cooked
  caches remain private, gitignored, and rebuildable; never redistributed. Asserts no retail
  archive or format compatibility.
- **Executable regression:** `omega_cooked_asset_container_tests` (plus SDK-7 companion
  `omega_interchange_exporters_tests` for GLB/WAV/PNG export).

### 3. M7 Clean-Room Replacement Multiplayer Protocol & Lobby Session (`OOMP0001`)

- **Location:** `native/include/omega/multiplayer/mp_protocol.h`,
  `native/include/omega/multiplayer/mp_session.h`,
  `native/src/multiplayer/mp_protocol.cpp`,
  `native/src/multiplayer/mp_session.cpp` (`omega_multiplayer`, static library).
- **Contract:** Project-owned versioned binary wire framing (`OOMP0001`, v1) with IEEE 802.3
  CRC-32 integrity protection, strict length/enum/UTF-8 validation, and a deterministic,
  transactional `MpLobbySession` state machine with bounded roster capacity, replay-safe sequence
  window preflight, and explicit state transitions.
- **Callers:** Unit tests and future network-service composition (deliberately NOT wired into
  `openomega` yet; enforced by `tools/check_native_dependencies.py`).
- **Sole owner:** Caller owns each `MpLobbySession` value and any future transport socket;
  `omega_multiplayer` performs zero socket I/O and owns zero threads.
- **Borrowed dependencies:** Wire packet spans borrowed only during `Decode` calls.
- **Thread affinity:** Pure codec functions are reentrant on any thread; `MpLobbySession` belongs
  to one externally serialized game/session thread (network I/O threads will enqueue validated
  frames into bounded queues once transport integration is approved).
- **Teardown order:** Plain owned value; no OS handles to release.
- **Reload boundary:** Value-copyable/non-polymorphic; does not cross hot-reload boundaries while
  a live transport session is open.
- **Compatibility impact:** Project-owned local/community replacement protocol only. Makes zero
  claims about original PS Rewired, DNAS, Sony network services, or retail packet compatibility.
- **Executable regressions:** `omega_mp_menu_tests`, `omega_mp_protocol_session_tests`.

### 4. M6 Durable Native Campaign Progression (`OOCAMP01`)

- **Location:** `native/include/omega/profiles/campaign_progress.h`,
  `native/src/profiles/campaign_progress.cpp` (`omega_profiles`).
- **Contract:** `CampaignProgressStore` writes versioned binary `OOCAMP01` (v1) records at the
  exact 103-byte key `profiles/<32-hex-profile-id>/characters/<32-hex-char-id>/campaign_progress`
  (requiring `SaveDatabaseLimits::max_key_bytes >= 103`, recommended `128`, well under
  `kHardMaxKeyBytes = 255`). Stores up to 64 canonicalized `MissionProgressRecord` entries
  (`mission_slot < 64`, status `{Locked, Unlocked, Completed}`, `best_score`,
  `best_time_milliseconds`, `checkpoint_mask`) with parent profile/character existence validation,
  optimistic-concurrency revision checks (`MustBeAbsent` / `ExactRevision`), and fail-closed
  rejection of truncated, trailing-byte, bad-magic, unknown-version, duplicate/unsorted-slot,
  out-of-bounds-slot, or invalid-status payloads.
- **Callers:** `omega_profiles` tests, `omega_engine_proof_sample`, and future `NativePersistence`
  campaign integration.
- **Sole owner:** `SaveDatabase` owns durable storage and OS file locking; `CampaignProgressStore`
  borrows `SaveDatabase&` and retains no cached mutable state.
- **Borrowed dependencies:** Non-owning reference to an externally owned `omega::persistence::SaveDatabase`
  plus transient `CharacterCatalog` / `ProfileCatalog` validation over that same database.
- **Thread affinity:** Externally serialized on the single owning persistence/game thread.
- **Teardown order:** Destroy `CampaignProgressStore` before destroying `SaveDatabase`.
- **Reload boundary:** Non-hot-reloadable; persists across process restarts via `SaveDatabase`'s
  two-slot checksummed atomic commit boundary.
- **Compatibility impact:** Strictly OpenOmega native save state. Models no retail save slot,
  PS2 memory card layout, campaign progression table, or checksum scheme.
- **Executable regression:** `omega_campaign_progress_tests`.

### 5. M10 / SDK-8 Retail-Independent Engine Proof & Link-Graph Contract

- **Location:** `native/tests/engine_proof_sample.cpp`,
  `cmake/omega_engine_proof_contract.cmake`.
- **Contract:** `omega_engine_proof_sample` links **only** promoted retail-independent engine
  targets: `omega_assets`, `omega_simulation`, `omega_gameplay`, `omega_persistence`, and
  `omega_profiles`. At runtime it executes a complete project-authored micro-scenario
  (`SpatialMeshIR` -> `SimulationWorld` + `CharacterController` + `InventoryLoadout` + `NpcAi` +
  `ResolveHitscan` / `ApplyDamageToHealth` + `MissionTrigger` + `ObjectiveTracker` -> durable
  `SaveDatabase` + `CampaignProgressStore` save and reopen). `omega_engine_proof_link_contract`
  walks the full transitive CMake link graph and scans source `#include` directives to fail closed
  if any retail, content, archive/core, frontend, runtime, launcher, SDL, or `openomega` app target
  appears.
- **Callers:** CTest and CI regression pipelines.
- **Sole owner:** Self-contained standalone executable; creates and cleans up an isolated
  temporary directory for its persistence round-trip.
- **Borrowed dependencies:** None outside the 5 allowlisted engine targets.
- **Thread affinity:** Single-threaded deterministic execution.
- **Teardown order:** Destroys `CampaignProgressStore`, closes `SaveDatabase`, and removes its
  temp directory before exit.
- **Reload boundary:** N/A (standalone verification binary).
- **Compatibility impact:** Proves title-independent engine composition with zero owner data and
  zero retail adapters; does not yet freeze external ABI stability (SDK-8 API freeze awaits
  external consumer validation).
- **Executable regressions:** `omega_engine_proof_sample`, `omega_engine_proof_link_contract`.

## Deliberate non-claims

None of the five boundaries above claims retail visual, audio, gameplay, AI, combat, weapon,
campaign, save-file, multiplayer-protocol, or PCSX2 behavioral parity. Every binary format
(`OOCOOK01`, `OOMP0001`, `OOCAMP01`) is an OpenOmega project-owned format.
