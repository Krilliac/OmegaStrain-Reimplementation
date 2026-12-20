# Session handoff

## Objective

Build a clean-room, pure-native reimplementation of *Syphon Filter: The Omega Strain* for
modern host CPUs. Use metadata and observable behavioral tests to derive contracts, then write
the implementation independently. PCSX2 and PS2-code analysis are offline reference tools, not
shipping dependencies or execution mechanisms.

Compatibility remains the immediate objective. Evidence-backed work should also preserve the
boundaries accepted in [`ADR 0004`](adr/0004-compatibility-first-engine-sdk.md) so the runtime can
evolve into the independently designed OpenOmega engine and SDK without speculative rewrites.

## Verified game identity

| Field | Value |
| --- | --- |
| Region/build | NTSC-U retail |
| Boot executable | `SCUS_972.64` |
| PCSX2 serial | `SCUS-97264` |
| Game CRC | `D5605611` |
| ELF size | 4,071,592 bytes |
| ELF entry point | `0x00100008` |
| ISO size | 3,457,744,896 bytes |
| ISO SHA-256 | `A60A4B41FEA808335BAA3B887A377BB98063F6F169CA498EFEE49397FBA96130` |

## Completed setup

1. Pulled current official PCSX2 `master` at
   `86d76bbf590566d9ea74d381eeff3acd9856503a`.
2. Installed the official 2026-07-09 Windows dependency snapshot and current patches database.
3. Built `Release AVX2` through VS2022/MSBuild with zero warnings and zero errors.
4. Recovered the owner's existing USA BIOS, ISO, and two `SCUS-97264` save states from private
   storage into the ignored `private/` tree.
5. Initialized a separate PCSX2 data root under `runtime/data/PCSX2` and selected
   `scph39001.bin`.
6. Booted the game successfully through the newly compiled emulator. The log confirms BIOS
   v1.60, `SCUS_972.64`, CRC `D5605611`, D3D12, VM initialization, and the entry point.
7. Extracted the ISO9660 filesystem: 448 files, 36 directories, 3,455,648,408 bytes.
8. Generated deterministic disc and ELF metadata under `analysis/`.
9. Reverse-engineered the common HOG directory structure and validated all 273 top-level
   archives: 32,351 entries, zero structural failures. A safe parser/extractor now lives at
   `tools/hog.py`.
10. Built a pure-native HOG/VFS layer that validates all 6,677 nested spans, resolves all 5,351
    POP terrain references across 18 level manifests, semantically decodes all 7,036 COL spatial
    meshes, all 15,248 TDX storage assets, and all 7,036 VUM material catalogs with zero errors.
11. Added owner-supplied data-root validation and native named-level startup. A headless MINSK
    probe loads 299 canonical manifest cells and matching owned spatial meshes; the SDL_GPU/D3D12
    path renders a deterministic synthetic canonical-COL wireframe contact sheet for 120 frames
    and exits without a lingering process. Meshes occupy source-order tiles, with each mesh
    projected along its two largest coordinate extents. This clean-room diagnostic is not world
    placement or reconstructed geometry and makes no VUM, TDX, or other retail semantic claim.
12. Routed every manifest cell through `GameDataService` into owned neutral spatial meshes under a
    shared level-operation budget. Native verification covers all 18 levels and 5,351 cells with
    zero errors: 20,203 canonical nodes, 93,356 leaves, 889,640 vertices, 1,239,980 triangles and
    references, and 2,137 normalized empty meshes. Headless startup independently reports matching
    manifest/spatial cardinality for all 18 levels.
13. Corrected the TDX counted extent to `64 + block_count * block_stride` and added an owned
    storage-plane adapter. It preserves source-order blocks, transfer planes, palette channel
    bytes, and packed sample families without claiming display-ready pixels. Aggregate verification
    covers 15,248 textures, 15,442 blocks, 17,960 primary planes, 285,521,272 owned primary bytes,
    and 4,112 duplicate-proven implicit zero bytes with zero errors.
14. Added an owned VUM material catalog plus a separate retail-only passive render-payload
    descriptor. Aggregate verification covers 7,036 catalogs, 38,793 names, 38,899 materials,
    42,631 dense name references, 91,460 Q/P pairs, 38,023 normalized T targets, 134,122
    middle-to-final references, and 365,840 ordered Q/P final references with zero errors. Payload
    bytes, topology, vertex attributes, usage-code meaning, and material binding remain unassigned.
15. Split SDL input from the GPU host into the app-owned, non-hot-reloadable `SdlInputService`. Its
    `PumpEvents` owns the process-global event pump and always accepts keyboard/mouse input, while
    gamepad discovery is disabled by default. The exact runtime setting
    `input.gamepad_enabled=true` opts into at most one primary `SDL_Gamepad`; only then are controller
    button events accepted, disconnect state reset, and the next available device promoted. No
    gamepad is required. `SdlGpuHost` now
    owns video/render resources only. Deterministic headless virtual-gamepad coverage exercises
    attach, button edges, disconnect reconciliation, and promotion. The single-primary rule is
    synthetic shell policy, not inferred retail behavior.
16. Added a fixed-output retail-only SKA descriptor for the proven 112-byte-prefix counted-word
    envelope. Native aggregate verification accepts all 213 owner-supplied spans with zero errors:
    158 exact, 55 zero-padded, and 2,180,832 logical bytes. It retains no payload and assigns no
    actor, skeleton, timing, channel, transform, compression, or animation semantics; SKAS remains
    a separate two-candidate text-evidence family.
17. Added a privacy-safe bounded POP post-terrain scanner. It accepts all 18 owner-supplied POPs
    with zero errors and finds the same 19 aligned literal-tag candidates exactly once per file and
    in one shared order: 342 aggregate hits. These are candidate markers only; section headers,
    counts, extents, placement, visibility, and all other field semantics remain unassigned.
18. Added a bounded, aggregate-only TDX display-layout hypothesis scorer. Across 15,248 spans, the
    direct four-bit family favors low-nibble-first coherence on 1,765 planes versus 139, with 110
    ties; the direct eight-bit family favors the bit-3/bit-4 palette permutation on 145 planes
    versus 7, with 10 ties. These content-dependent scores are candidate selection only and do not
    confirm nibble order, palette order, channel meaning, swizzle, or display-ready pixels.
19. Added a bounded POP layout hypothesis scorer. Across all 18 POPs, five marker-relative `+4`
    word/fixed-stride tuples fit every occurrence: `INL:`/36, `PNT:`/88, `DIR:`/44, `ENV:`/76,
    and `INV:`/84 bytes. Nonzero instances establish the candidate strides; one zero `PNT:` and two
    zero `INV:` instances have the predicted empty extent but add no stride evidence. These
    arithmetic fits do not yet confirm markers, counts, records, section boundaries, placement,
    visibility, or field meanings.
20. Completed the first bounded privacy-safe VUM consumer trace. One selected runtime copy produced
    one complete 120-frame pair; strict validation accepted both validated reports, and the repeat
    was byte-identical. Each report contains two EE-read aggregate rows, two anonymous-site rows,
    and zero VIF1 chunk rows. The post-run containment audit found no retained runtime copy,
    executable surface, reparse point, owner-input copy, or emulator/build process. An independently
    guarded second ranked trial reproduced those aggregates exactly: one capture with four accepted
    aggregate rows, split evenly between EE-read and anonymous-site rows, zero VIF1 rows, and zero
    aggregate-count deltas. Both accepted trials are header-only: their EE-read rows remain confined
    to the already-opaque header-vector block, and no accepted row reaches counts, records, metadata,
    payload, VIF, or tail data. This repeated observation does not exclude copied buffers or activity
    outside the bounded observation window and assigns no geometry, topology, vertex, material,
    packet, draw, placement, visibility, or gameplay semantics.
21. Added all-or-error `LevelContentIR` startup composition. `GameDataService` now traverses each
    common/nested archive and manifest-referenced cell once while decoding its unique COL and VUM
    members under one shared operation budget. The C-only headless probe accepts all 18 levels and
    all 5,351 manifest cells with zero errors. Parallel spatial/material positions preserve source
    order and cardinality only; they assert no binding, placement, visibility, or render semantics.
22. Bounded the former level-TDX topology question to its actual common-archive scope. The
    aggregate scanner accepts all 18 runtime levels, 5,351 manifest cell occurrences, and 5,413
    scanned DATA.HOG-graph directory occurrences with zero errors and finds zero normalized
    `.TDX`-suffixed members. This extension-bounded negative result does not exclude another
    representation or establish ownership or a texture-to-cell/material/mesh binding.
23. Measured two explicit sibling texture-container classes separately. The direct-only scanner
    accepts both roles for all 18 runtime levels: 36 exact containers and 5,801 direct TDX members
    with zero errors, collisions, malformed textures, nested traversal, or non-TDX entries. The
    generic classes contribute 5,765 and 36 occurrences. This establishes containment, not retail
    ownership, necessity, priority, or any texture-to-material/cell/mesh/render relationship.
24. Added the public-safe native `LevelTextureStore` and all-level verifier. It accepts 18/18 levels,
    36 explicit sources, and 5,801 level-inventory texture occurrences with zero errors, loading
    5,913 blocks, 7,603 planes, 615,232 palette entries, 27,101,352 plane bytes, 2,460,928 palette
    bytes, and 29,562,280 owned bytes. Independent Open input/items/logical-output/depth/scratch
    maxima are `3,076,944 / 1,460 / 111,014 / 0 / 71,467`; Load maxima are
    `3,139,344 / 5,169 / 333,232 / 0 / 65,595`. Each maximum is fieldwise and is not asserted to
    co-occur with the others. Internal defaults are 4 MiB input, 512 KiB logical output, 128 KiB
    scratch, 8,192 items, 4 KiB strings, and depth one. The measured byte/item fields are separately
    next-binary-rounded above the larger Open/Load maximum; depth one is the smallest nonzero
    headroom above measured depth zero. They are not runtime configuration or `--set` keys.
    Named-level startup now retains the locator inventory after manifest, content, and debug-image
    success; the 18/18 aggregate probe remains valid across all 5,351 cells. Startup performs no
    texture `Load`, material binding, display expansion, GPU upload, or rendering.
25. Added a retail-only passive POP post-terrain hypothesis descriptor and privacy-safe fixed-schema
    native verifier. The descriptor fail-closed checks only the established ordered aligned-literal
    envelope and five arithmetic extent hypotheses, retains no input span or payload, and does not
    enter canonical asset IR. The owned-corpus verifier discovers and accepts all 18 `.POP`
    candidates with zero rejections or errors. Independent accepted-only
    input/items/logical-output/string/scratch maxima are `919360 / 1 / 168 / 26 / 80036`; no maximum
    tuple is asserted to co-occur. This confirms native conformity to the published hypothesis family
    only, not section boundaries, counts, records, payload meaning, placement, visibility, rendering,
    or gameplay.
26. Added and reran the bounded full-normalized-member-name lexical-coherence experiment over
    manifest-scoped VUM names and the two explicit direct TDX locator classes. It scans 18/18 levels
    with zero errors, and its cell/catalog/name/material/reference and container/locator totals match
    the native validation populations exactly. All 34,267 VUM name occurrences and 37,893 dense
    references lack terminal `.TDX`; no name enters the eligible exact lookup branch, all 34,589
    material records have an ineligible reference, and all 5,801 class-qualified locators remain
    unreached. The experiment compares complete normalized strings only and excludes basename, stem,
    extension addition/removal, suffix substitution, nested-container, fuzzy, and other alias
    hypotheses. This narrow negative result establishes no retail lookup, texture-name role, material
    binding, class priority, or runtime integration.
27. Added the separate exact-first one-terminal-extension candidate family without changing the
    E-0041 default output or direct `.TDX` locator universe. After complete normalization, it removes
    at most one syntactic extension from the final component independently on both sides, preserves
    directories and original class-qualified locators, and performs no basename, substring, fuzzy,
    or repeated-extension search. Two byte-identical passes scan 18/18 levels with zero errors. All
    34,267 VUM names and 37,893 dense references classify as extension-elided unique-primary
    candidates; all 34,589 material records inherit a unique extension-elided candidate. Of 5,801
    original locator occurrences, 5,690 are reached only through extension elision and 111 remain
    unreached. This offline lexical result does not observe a retail alias rule or material
    consumption, assign texture-name or binding semantics, establish class priority, or justify
    runtime integration.
28. Added and verified the bounded native `AssetService` v0. `OmegaApp` owns it optionally only when
    startup has a `LevelTextureStore`; a fixed reusable slot pool issues generation handles, requires
    explicit `Ready`/`Failed` release, and enforces bounded in-flight and resident-logical accounting.
    Accepted `JobService` callables retain a shared implementation through final return, while service
    teardown stops acceptance, waits only its accepted work, expires handles, and runs before the job
    pool and content dependencies. A clean MSVC build produced zero warnings and errors, focused and
    full 18/18 CTest runs passed, and 100 repeated lifecycle-test runs passed. Two verifier passes are
    byte-identical schema version 1 and accept 18 levels, 36 sources, and 5,801 occurrences with zero
    errors. Requests, `Ready` states, `Get` calls, releases, stale-handle rejections, and zero-residual
    checks also each total 5,801. Storage totals are 5,913 blocks, 7,603 planes, 615,232 palette
    entries, 27,101,352 plane bytes, 2,460,928 palette bytes, and 29,562,280 owned bytes; maximum
    active/in-flight/resident-logical usage is `1 / 1 / 333,232`. The verifier service limits are
    `1 / 1 / 524,288`; runtime defaults are `64 / 64 / 64 MiB` with a hard 8,192-slot maximum. These
    are synthetic project bounds, not retail limits or user settings. The service performs no VUM
    name/material lookup, alias resolution, binding, pixel expansion, GPU upload, placement,
    visibility, or rendering. Its aggregate exposes no identities or private data, and the unchanged
    E-0038 verifier was revalidated.
29. Added and verified the portable bounded `RenderTexturePool` foundation. The SDL-free pool
    preallocates fixed metadata slots, accepts only exact overflow-checked tightly packed
    project-owned RGBA8 extents, and supports transactional `Reserve`/`Publish`/`Rollback` around
    future backend creation and upload. Unique nonzero process-local pool identities and 64-bit slot
    generations reject default, foreign, stale, and released handles; explicit release refunds
    logical resident bytes, while a maximum generation retires instead of wrapping. Defaults are 64
    slots and 64 MiB logical RGBA8 with a hard 8,192-slot maximum. At E-0044,
    `RenderFramePacket` contained a default-invalid fixed-width diagnostic handle and remained
    trivially copyable and standard layout. A clean MSVC build had zero warnings or errors, the
    focused test passed, 100 repeated focused runs passed, and full 19/19 CTest passed. At that
    milestone this was metadata/lifecycle policy only: it created no GPU resource, `SdlGpuHost`
    and `OmegaApp` did not consume the handle, and the existing one-off debug upload remained
    unchanged. No GPU upload, blit, residency, `AssetService`, TDX, VUM, material, binding, or
    display semantic was established.
30. E-0045 superseded item 29's host non-consumption and unchanged one-off-upload state. At that
    milestone, `SdlGpuHost` owned a fixed parallel SDL texture table. Project-owned RGBA8 upload was
    an RAII transaction across pool `Reserve`, backend texture/transfer creation, copy-command
    submission, and `Publish`; every failure rolled back portable residency and released acquired
    backend state. Release waited for GPU idle. Frame packets carried the handle resolved for
    blitting, and aggregate host snapshots exposed no identities. `OmegaApp` uploaded the existing
    project-generated diagnostic image, stored only its generation handle, and released it
    explicitly before host fallback teardown. The swapchain path submitted, rather than illegally
    canceled, a command buffer during unwinding after successful acquisition. Host defaults remain
    64 slots and 64 MiB logical RGBA8 with the hard 8,192-slot maximum.
    A clean MSVC build completed with zero warnings and errors; default full CTest passed 19/19. One
    initial and 20 repeated public zero-file GPU smokes all passed on `direct3d12` (21 total), and
    the public `openomega` two-frame smoke also passed. Every GPU smoke uses capacity one and a
    256-byte budget: one successful clear-only submission; opaque A upload at 8x8/256 bytes and
    blit; release and stale-handle rejection before GPU access; opaque B upload at 4x8/128 bytes in
    the same slot with a new generation and blit; release; and checked idle. Exact totals are two
    uploads, 384 cumulative logical bytes, two releases, two blits, one clear-only submission, one
    rejection, zero unavailable-swapchain submissions, and final capacity one/free one with zero
    reserved, resident, retired, or charged bytes. The smoke proves command submission and idle, not
    framebuffer identity or readback.
    No `TextureStorageIR`/`AssetService` data, TDX plane/palette, channel, alpha, nibble, palette,
    swizzle, mip, display expansion, VUM/material/alias/binding, scene placement/visibility, retail
    rendering, gameplay, measured GPU bytes, streaming/eviction, async upload, or fence design is
    established. The GPU executable always builds with tests plus the SDL backend, while CTest
    registration remains opt-in through `OMEGA_RUN_GPU_SMOKE_TEST` for headless safety.
31. E-0046 supersedes item 30's historical single-handle frame boundary. `RenderFramePacket` now
    owns a fixed `RenderDrawList` with a maximum of 16 commands and normalized Q16 target extent
    65,536. Each command contains a generation handle and normalized destination rectangle.
    Construction rejects overflow, default handles, and zero, inverted, or out-of-range rectangles
    while preserving source order and duplicates. The draw list and packet remain trivially copyable
    and standard layout; commands do not own or pin generations, so any future asynchronous queue
    needs explicit residency pins.
    Before acquiring a GPU command buffer, `SdlGpuHost` resolves every active handle and backend
    slot into fixed storage. The first invalid, stale, foreign, released, or inconsistent handle
    rejects the complete list before a prefix can reach the GPU. Empty lists retain clear-only
    rendering. With an available swapchain, nonempty lists first perform one full-target clear and
    then issue all full-source opaque nearest-filtered aspect-contained blits in source order with
    `LOAD` target semantics; later overlapping commands overwrite earlier ones. Aggregate snapshots
    count successfully submitted blit draws without exposing resource identities.
    A clean MSVC build completed with zero warnings and errors. The focused test passed once and
    through 100 additional repetitions, and the default suite passed 20/20. One initial plus 20
    repeated direct GPU smokes all passed on `direct3d12`. Each used capacity two and a 384-byte
    logical budget and ended at exactly three uploads, 640 cumulative logical bytes, three releases,
    two successful blit frames, four successful blit draws, one clear-only submission, one
    stale-list rejection, zero unavailable-swapchain submissions, and zero residual residency. The
    opt-in GPU test passed as the 21st CTest; registration was restored to off and the default
    listing returned to 20 tests. The public two-frame `openomega` smoke passed with deterministic
    dummy audio.
    This proves bounded command ownership, ordered submission, checked idle, and atomic
    resident-handle prevalidation only. It does not guarantee all-or-none behavior for arbitrary
    backend failures, framebuffer readback, or pixel identity. It establishes no retail draw order,
    target coordinates, filtering, clear color, compositing, placement, visibility, camera,
    material, texture, mesh, or gameplay semantics; no `TextureStorageIR`/`AssetService` bridge
    or display expansion; and no measured GPU-byte accounting, streaming, eviction, asynchronous
    upload, or fence design.
32. E-0047 supersedes item 31's historical full-source, contained, nearest-filter policy. Each
    `RenderTextureBlitCommand` now owns a half-open normalized Q16 source crop, a normalized target
    rectangle, and explicit project-owned `Contain`/`Stretch` fit and `Nearest`/`Linear` filter
    values. Allocation-free creation rejects capacity overflow first, then validates each command
    in source order with fixed handle, source, target, fit, and filter priority. The maximum remains
    16 commands; order and duplicates are preserved; the inactive tail is zeroed; only a const
    prefix is exposed; and the command, list, plan, and frame-packet values remain trivially
    copyable and standard layout.
    The pure source phase maps normalized crops into mip-zero texel rectangles by flooring
    left/top and ceiling right/bottom with overflow-safe 64-bit arithmetic. The pure planning phase
    retains that mapped crop exactly, maps the target by the same half-open rule, and either fills
    it for `Stretch` or uses the cropped aspect ratio with deterministic round-half-up sizing and
    centering for `Contain`. Invalid source extents, mapped crops, target extents, target
    rectangles, and fit values fail with deterministic priority.
    `SdlGpuHost` runs three complete-list fail-closed passes: it first resolves the complete
    handle/backend-slot set into fixed arrays. It then maps every source crop and filter before
    acquiring GPU work. After acquiring the command buffer and swapchain, the third pass uses the
    nonzero swapchain extent to plan the complete target set before recording one full-target clear
    and the source-order
    `LOAD` blits. A later stale handle therefore cannot
    validate or render a prefix, and a later planning failure cannot record a visible prefix. The
    post-acquisition path uses only fixed arrays and pre-reserved error storage. Empty lists remain
    clear-only, and the existing submit-on-unwind behavior is retained.
    A clean MSVC build compiled seven translation units with zero warnings and errors. The focused
    portable executable passed once plus 100 repeated runs, and the default suite passed 20/20.
    One initial plus 20 repeated public zero-file GPU smokes all passed on `direct3d12`; each ended
    at exactly three uploads, 640 cumulative logical bytes, three releases, two submitted blit
    frames, four successful draws, one clear-only submission, one stale-list rejection, zero
    unavailable submissions, all slots free, and zero reserved, resident, retired, or charged state.
    The opt-in GPU configuration passed 21/21 CTests. Registration was then restored to OFF, and the
    default listing returned to 20 tests. A public two-frame D3D12 `openomega` smoke passed with
    dummy audio. Publication CI is tracked separately from these local validation claims.
    This proves bounded project-owned crop/fit/filter validation, deterministic planning, checked
    SDL submission, and cleanup, not framebuffer identity, readback, or filter-pixel correctness;
    arbitrary backend-failure atomicity; asynchronous lifetime pins or fences; measured GPU memory,
    streaming, or eviction; `TextureStorageIR`/`AssetService` consumption or binding; TDX plane,
    palette, channel, alpha, nibble, swizzle, mip, or display expansion; or VUM, material, alias,
    cell, mesh, placement, visibility, camera, retail rendering, or gameplay semantics.
33. E-0048 adds `RenderClearColorRgba8` as an owned `RenderFramePacket` value. A generic color
    defaults to `{0, 0, 0, 0}`; `kDefaultRenderClearColor` and the packet member default are
    `{4, 5, 10, 255}`. Every unsigned-byte combination is valid. Before command-buffer acquisition,
    `SdlGpuHost` converts each channel to SDL by `byte / 255.0` and reuses the result for clear-only
    frames and the full-target clear before any blits. The host pulse and list-dependent fixed
    colors are removed, and `OmegaApp` explicitly assigns the named default.
    The final regenerated MSVC build completed with zero warnings and errors. The focused portable
    executable passed once plus 100 repeated runs, and default CTest passed 20/20. One initial plus
    20 repeated public zero-file GPU smokes passed on `direct3d12`; each retained exactly three
    uploads/640 cumulative logical bytes, three releases, two blit frames/four successful draws,
    one clear-only submission, one stale rejection, zero unavailable submissions, and zero residual
    residency. The opt-in configuration passed 21/21 CTests, was restored to OFF, and listed 20
    default tests. A public two-frame D3D12 `openomega` smoke passed with dummy audio. Publication
    CI is tracked separately from these local validation claims.
    Existing counters, complete-list handle/source/filter preflight, target planning,
    submit-on-unwind, and fail-closed ordering remain unchanged. This project-owned in-process
    value establishes no ABI, persistence, serialization, wire, plugin, or retail contract; no
    framebuffer identity, pixel correctness, readback, color-space, alpha, or blending semantics;
    and no `TextureStorageIR`/`AssetService`, material, cell, mesh, or retail asset-to-draw bridge.
34. E-0049 adds a private friend-only `SdlGpuHostTestAccess` seam for a synchronous synthetic
    clear readback. For an empty packet, the host validates 2D color-target support and four-byte
    texels for `R8G8B8A8_UNORM`, maps the packet clear before command acquisition, creates a
    temporary 2x2 target plus 16-byte download buffer, and records the clear through the same
    `RecordClearPass` used by production rendering. It then downloads, disarms the command guard
    into submit-and-fence acquisition, waits, maps, explicitly decodes four RGBA8 values, and uses
    guards for unmap, fence, transfer-buffer, and texture cleanup. No production counter or
    portable texture residency changes.
    The public zero-file smoke reads back `{0, 255, 0, 255}` and `{255, 0, 255, 0}` exactly from all
    four pixels and proves snapshot invariance after each probe. A nonempty synthetic draw list is
    rejected before any SDL/GPU work with exact error
    `clear readback requires an empty draw list`, again without snapshot mutation.
    A clean incremental MSVC build issued four compile requests with zero warnings or errors. One
    initial plus 20 repeated public zero-file `direct3d12` GPU smokes passed; every run preserved
    the established three uploads/640 cumulative logical bytes, three releases, two blit frames/
    four draws, one clear-only submission, one stale rejection, zero unavailable submissions, and
    zero residual residency. Default CTest passed 20/20. The opt-in configuration passed 21/21,
    was restored to OFF, and listed 20 default tests. A public two-frame D3D12 `openomega` smoke
    passed with dummy audio. Publication CI is tracked separately from these local claims.
    This confirms only those synthetic endpoint values in a temporary offscreen target on the
    observed D3D12 path. The friend seam is not a stable public readback API and exposes no SDL
    handle. E-0049 establishes no swapchain/on-screen/presentation, sRGB/HDR, color-space, or
    intermediate-value rounding guarantee and no guarantee for untested values; no alpha
    interpretation, blending, or composition semantics beyond the exact tested 0/255 alpha bytes;
    no blit/filter or cross-backend pixel guarantee; arbitrary backend-failure atomicity; production
    asynchronous queue, residency-pin,
    or fence contract; stable ABI, serialization, persistence, wire/plugin, measured GPU-memory,
    streaming/eviction, display-expansion, asset-binding, retail-rendering, or gameplay semantic.
35. E-0050 adds a private friend-only `ReadbackBlitsForTesting` seam for one synchronous synthetic
    blit readback without changing the public renderer API. An empty draw list returns exact error
    `blit readback requires a nonempty draw list` before SDL or resource work and leaves the full
    snapshot unchanged. For a nonempty list, the seam resolves every generation and backend slot,
    maps all source crops and filters, and plans every fixed 4x4 destination before allocating a
    temporary `R8G8B8A8_UNORM` color target, 64-byte download buffer, or command buffer.
    Production rendering and the probe share `TryMapTextureFilter` plus one source-order
    `RecordTextureBlits` path whose SDL blits retain `LOAD`, no flip, the mapped filter, and no
    cycling. The probe first calls the existing shared clear recorder, records all blits, downloads,
    takes the command buffer into fence-producing submission, waits, maps, explicitly decodes all
    sixteen row-major RGBA8 pixels, and releases every temporary resource through guards.
    The public zero-file fixture uploads opaque `R G / B W` endpoint texels, clears to opaque black,
    applies a top-row Contain+Nearest blit followed by a bottom-left Stretch+Nearest overwrite, and
    reads back exactly `KKKK/RRBG/RRBG/KKKK`. Successful readback preserves the full host snapshot;
    releasing the probe restores empty residency before the existing production flow.
    The corrected MSVC build completed with zero warnings or errors. Default CTest passed 20/20.
    One initial plus 20 repeated public zero-file `direct3d12` smokes passed, each ending at exactly
    four uploads/656 cumulative logical bytes, four releases, two production blit frames/four draws,
    one clear-only submission, one stale rejection, zero unavailable submissions, and zero residual
    residency. The opt-in configuration passed 21/21, was restored to OFF, and listed 20 default
    tests. A public two-frame D3D12 `openomega` smoke passed with dummy audio. Publication CI is
    tracked separately from these local claims.
    This confirms only the opaque endpoint bytes, two exact source/destination plans, source order,
    and load preservation in the fixed 4x4 target on the observed D3D12 path. It establishes no
    general Nearest/Linear, crop, aspect, rounding, sample-center, edge/border, Contain/Stretch,
    flip/cycle/mip/layer, alpha interpretation, blending, sRGB/HDR/color-space, presentation,
    swapchain, cross-backend, asynchronous-lifetime, public ABI/readback, asset-binding,
    retail-rendering, or gameplay guarantee.
36. E-0051 changes no production/runtime code or public interface. The added smoke fixture uses the
    existing private fixed-4x4 readback with two simultaneously resident synthetic textures. A's
    Q16 first-texel crop maps exact `{32, 192, 224, 255}` across the target; B's later first-texel
    crop maps exact `{224, 80, 32, 255}` into center pixels `[1,1,3,3)`. Two source-order
    Stretch+Nearest `LOAD`
    blits therefore read back `AAAA/ABBA/ABBA/AAAA` on the observed D3D12 path. The complete host
    snapshot stays unchanged, and the production packet is reset before the existing A/B flow.
    This closes only E-0050's same-handle fixture gap by confirming that these two commands select
    their respective simultaneously resident generation/backend texture.
    The one-file MSVC build completed with zero warnings or errors. Default CTest passed 20/20. One
    initial plus 20 repeated `direct3d12` smokes passed with unchanged exact totals of four uploads/
    656 cumulative logical bytes, four releases, two production blit frames/four draws, one
    clear-only submission, one stale rejection, zero unavailable submissions, and zero residual
    residency. The opt-in configuration passed 21/21, was restored to OFF, and listed 20 default
    tests. A public two-frame D3D12 `openomega` smoke passed with dummy audio. Publication CI is
    tracked separately from these local claims.
    This proves only the two tested handles, first-texel crops, colors, commands, and fixed 4x4
    result. It establishes no arbitrary multi-texture list, slot/generation, crop/target,
    Stretch/Nearest, interpolation, sample-center, edge/border, aspect/rounding, Linear/Contain,
    alpha/blending/color-space, swapchain/presentation, asynchronous lifetime, cross-backend,
    public readback, asset-binding, retail-rendering, or gameplay guarantee.
37. E-0052 adds bounded in-process post-binding logical snapshot capture through the move-only
    `InputTraceRecorder` and immutable `InputTrace`. Creation validates a synthetic capacity from
    1 through 65,536 frames and a nonoverflowing contiguous `uint64_t` range before a nonempty,
    strictly ascending, unique schema of at most 64 logical actions, then, after E-0117's packed-
    pointer extension, pre-sizes private 40-byte records.
    At the hard maximum, 65,536 40-byte record elements plus the fixed 64-slot `uint32_t` schema
    backing contain exactly 2,621,696 bytes of element payload. This does not measure excess vector
    capacity, allocator/object overhead, or process RSS. Allocation-free `Append` observes but never
    retains or mutates its const snapshot, stores only held/pressed/released masks and
    accepted/rejected counts, and preserves both caller and recorder on every ordered failure.
    Allocation-free expected `Finish` permits an open empty recording and makes the source inert.
    Frame/action queries are owned values; only the schema view borrows storage. Recorder use is
    game-thread exclusive. Published immutable trace reads are reentrant on any thread when no read
    races move or destruction.
    The final MSVC build completed with zero warnings or errors. The focused public zero-file test
    passed once plus 100 repeated runs; default CTest passed 21/21. The opt-in Direct3D12
    configuration passed 22/22, was restored to `OFF`, and left 21 tests in the default list.
    Publication CI remains separate.
    This is only a bounded logical capture/storage/query foundation. It adds no input injection,
    playback, scheduler timing/pacing, quit/run-control, simulation/gameplay state, replay
    execution, host event/device capture, serialization, file/wire/stable ABI, concurrent recorder
    use, or retail limit/timing claim.
38. E-0053 adds bounded in-process scheduler-elapsed capture through the move-only
    `SchedulerElapsedTraceRecorder` and immutable `SchedulerElapsedTrace`. Creation validates a
    synthetic capacity from 1 through 65,536 frames and a nonoverflowing contiguous `uint64_t`
    range before allocation, then pre-sizes one private `int64_t` record per slot. At the hard
    maximum, the 65,536 record elements contain exactly 524,288 bytes (512 KiB) of element payload.
    This excludes excess vector capacity, allocator/object overhead, and process RSS.
    Allocation-free atomic `Append` preserves the exact caller-supplied signed nanoseconds,
    including negative, zero, minimum, and maximum values. Failures have recorder-state, capacity,
    then frame-discontinuity priority. Allocation-free expected `Finish` permits an open empty
    recording and makes the source inert. `FrameAt` returns an owned value. Recorder use is
    game-thread exclusive. Published immutable trace reads are reentrant on any thread when no read
    races move or destruction. A paired `FrameScheduler` test produces identical per-frame plans,
    accumulator state, planned-step totals, and dropped-time totals from direct and trace-retrieved
    elapsed values under the tested configuration.
    The final MSVC build of the signed-nanosecond implementation completed with zero warnings or
    errors. The focused `omega_scheduler_elapsed_trace_tests` executable passed once plus 100/100
    repeated runs; default CTest passed 22/22. The opt-in Direct3D12 configuration passed 23/23,
    was restored to `OFF`, and left 22 tests in the default list. The static native dependency gate
    passed 133 files, and all 204 tooling tests passed. Publication CI remains separate.
    This is only bounded elapsed-value capture/storage/query infrastructure. It adds no clock
    source or timestamp-accuracy claim, `FramePlan` capture or checkpoint restoration, input
    alignment beyond caller indices, quit/run-control, simulation/gameplay, injection, replay, app
    wiring, CLI, persistence, file/wire/stable ABI, retail tick claim, or cross-configuration
    determinism.
39. E-0054 adds the SDL-free `omega_runtime` `RunCaptureSession` coordinator. One shared
    configuration validates capacity from 1 through 65,536 and a contiguous leaf range that may
    end exactly at `UINT64_MAX`. `Create` constructs input backing before elapsed backing and
    publishes a session only after both succeed. At the hard maximum, the paired input records,
    fixed action-schema backing, and elapsed records contain exactly 3,145,984 bytes of element
    payload, excluding excess vector capacity, allocator/object overhead, and process RSS.
    The exclusive game-thread phase machine accepts input followed by elapsed or terminal input.
    Elapsed capture uses the retained pending input index. A terminal owns that index plus
    independent host-quit and logical-quit flags and requires at least one true reason. Errors
    preserve an explicit operation stage, fixed session category, and exact optional leaf code.
    Phase validation has priority, and every failure before a transition preserves coordinator and
    caller state. An open empty session may finish; a pending unpaired input rejects finish without
    consumption. Once valid leaf finalization begins, the session is consumed even if a leaf fails.
    Session and immutable pair are move-only, use nothrow moves, and leave sources inert. The pair
    lends trace references and returns an owned optional terminal value. Published pair reads are
    reentrant on any thread when no read races pair move or destruction.
    The final MSVC build completed with zero warnings or errors. The focused
    `omega_run_capture_session_tests` executable passed once plus 100/100 repeated runs; default
    CTest passed 23/23. The opt-in Direct3D12 configuration passed 24/24, was restored to `OFF`, and
    left 23 tests in the default list. The static native dependency gate passed 136 files, and all
    204 tooling tests passed. Publication CI remains separate.
    This adds no `OmegaApp` wiring, clock measurement, scheduler/`RunResult`/checkpoint capture,
    host quit detection beyond caller flags, CLI, simulation/render/audio work,
    persistence/file/wire/stable ABI, injection/playback/replay, external-failure recovery or
    rollback, concurrent session use, tracker-wide exhaustion guarantee, or retail limit, timing,
    or determinism claim. The separately published `InputTracker::next_frame_index()` accessor is
    future app-integration support, not coordinator behavior. E-0055 must preflight a requested
    capture length `N` with `N`, not `N - 1`, before tracker-index wrap.
40. E-0055 adds an owned `FrameSchedulerState` and finite `OmegaApp` capture. `Snapshot` copies
    validated configuration, accumulated remainder, lifetime planned-step total, and lifetime
    dropped time. It has no restore or delta operation. Finite planning rejects a negative limit
    before a limit above 65,536. Zero frames use a capacity-one empty session at any next input
    index. Positive `N` requires `N <= UINT64_MAX - next_frame_index`, using `N` rather than
    `N - 1` so the following tracker index remains representable.
    Move-only `RunCaptureOutcome` owns the requested limit, partial `RunResult`, completion,
    scheduler states before and after, optional failure text, and an optional trace pair.
    `OmegaApp::Run` and `RunWithCapture` share `RunLoop`, preserving ordinary `Run` behavior.
    Capture allocates all backing before logging, clock sampling, or mutation. Zero-frame capture
    enters no loop and performs no event, clock, scheduler mutation, simulation, rendering, audio,
    job, or logging work.
    Active capture taps `InputTracker::EndFrame` before `AppendInput`. It then preserves host and
    logical quit as independent terminal flags, or appends the exact raw elapsed value before
    passing it to the unchanged `FrameScheduler::BeginFrame` call. Only planning and session
    creation failures return outer `unexpected`. After loop entry, operational and capture
    failures return nontransactional partial outcomes and attempt to publish best-effort traces.
    The CLI and `main` are unchanged and continue to call ordinary `Run`.
    The clean MSVC build completed with zero warnings or errors. `omega_core_tests` passed.
    `omega_run_capture_tests` passed once plus 100/100 repeated runs; default CTest passed 24/24.
    With Direct3D12 and dummy audio, `omega_app_capture_smoke` passed once plus 20/20 repeated
    runs. Its unowned-draw fixture forced a real render error and retained one paired input/elapsed
    sample, zero rendered frames, owned failure text, and the scheduler boundary. The next capture
    resumed successfully. The public zero-file `openomega.exe --frames=2` path also succeeded with
    two rendered and input frames and equal planned and executed steps. GPU CTest passed 26/26.
    Registration was restored to `OFF` with 24 default tests. The dependency gate passed 140 files,
    all 204 tooling tests passed, and Python compile-all passed. Publication CI remains separate.
    This adds no capture CLI, replay, input/playback injection, restore, persistence,
    serialization, wire format,
    stable ABI, simulation checkpoint, RNG state, fake services, rollback, ordinary `Run` tracker
    exhaustion guarantee, or retail timing or determinism claim.
41. E-0056 adds the explicit finite-capture command after E-0055's app API milestone. The exact
    once-only `--capture-run` flag requires an explicit `--frames=N` from 1 through the shared
    synthetic maximum of 65,536. Without the flag, ordinary zero and above-65,536 frame values
    retain their parser behavior. Capture cannot compose with probe mode, and help remains
    standalone. Only this flag routes `main` through `RunWithCapture`; ordinary paths still call
    `Run`.
    Captured output retains the ordinary `RunResult` counters and adds aggregate trace presence and
    frame counts, optional terminal metadata, and selected absolute before/after scheduler counters
    derived from snapshots. It does not print complete snapshots or deltas. The tested
    `IsCompleteRunCaptureOutcome` policy fails closed unless a positive request reaches the frame
    limit with no failure, quit, or terminal and with exact result/trace counts and capacities,
    matching origins, and planned/executed-step agreement. The portable process contract verifies
    exact zero-frame and invalid-capture process behavior before host-loop entry. The opt-in GPU
    smoke runs the successful two-frame command through a CMake wrapper that checks the child
    exit code before validating its run, aggregate trace, and scheduler summaries.
    The clean incremental MSVC build completed with zero warnings or errors. `omega_core_tests`
    passed. `omega_run_capture_tests` passed once plus 100/100 repeated runs; default CTest passed
    25/25. Direct3D12 plus dummy audio passed GPU CTest 28/28, including the capture CLI smoke.
    Registration was restored to `OFF` with 25 default tests. The dependency gate passed 140 files,
    all 204 tooling tests passed, and Python compile-all passed. Publication CI remains separate.
    This adds no capture files, persistence, serialization, wire format, stable ABI, per-frame
    printing, replay, injection/playback, restore, delta interpretation, checkpoint, RNG state,
    rollback, interactive or zero-frame capture command, probe composition, ordinary-above-65,536
    execution claim, or retail timing or determinism semantics.
42. E-0057 adds the SDL-free `omega_runtime` `RunCaptureReplaySession`. The concrete move-only
    session owns a moved `RunCaptureTracePair` and advances one exclusive game-thread cursor. The
    pair is validated before ownership transfer; invalid leaf state, capacity/origin alignment,
    normal-versus-terminal counts, or terminal reason/index leaves the caller's pair unchanged. Each
    successful `Next` publishes a `RunCaptureReplayFrame` with an exact owned immutable
    `InputSnapshot`, retaining the recorded frame index, schema, held/pressed/released masks, and
    accepted/rejected event counts. A normal frame owns the exact signed elapsed value. A terminal
    frame instead owns the independent host-quit and logical-quit flags, so the same frame never
    exposes elapsed and terminal data.
    `InputSnapshot` reconstruction allocation or defensive trace-read failure leaves the cursor
    unchanged. Exhausted and moved-from sessions produce distinct complete and invalid-state
    errors.
    `RunCaptureOutcome::TakeTracePair` is rvalue-only. It transfers the optional pair and normalizes
    the entire source outcome to the same inert state used after move construction, including when
    no pair exists.
    This milestone is only bounded in-process replay data access. It adds no SDL, `OmegaApp`, or CLI
    replay path; input injection, `InputTracker` mutation, or synthetic physical events; scheduler
    creation, feeding, pacing, clocking, or state restoration; simulation checkpointing, RNG
    restoration, or world mutation; rendering, audio, or job work; persistence, serialization,
    file/wire/stable ABI, or cross-process contract; seek, rewind, looping, rollback, or retail
    timing or determinism claim.
43. E-0058 adds the portable `omega_app_core` `RunReplaySession`. This move-only, non-hot-reloadable
    app value owns a lower replay session plus a fresh scheduler created from caller-supplied
    synthetic timing configuration and a fresh empty simulation world with the scheduler's fixed
    step. Creation validates scheduler configuration, entity capacity, and fresh-world construction
    before transferring the capture pair; expected failure preserves the pair for correction and
    retry. After publication, the session is exclusive to one game thread.
    Each successfully published elapsed frame advances the scheduler and executes every planned
    world step. Separate session observers return owned scheduler and simulation snapshots.
    Terminal consumption completes without changing either subsystem. A lower replay failure is
    transactional and retryable. The defensive representation branch is unreachable under the
    current 65,536-frame, 64-step-per-frame, and one-second-step bounds. If those bounds expand and
    the branch is reached, consumed replay/scheduler work and earlier world steps make the session
    permanently failed.
    This starts from fresh synthetic state under caller configuration. It does not restore captured
    scheduler or world state, inject reconstructed input into simulation, reconstruct captured
    gameplay, synthesize host events, restore entities or RNG, pace from a host clock, integrate an
    existing `OmegaApp` or CLI path, render, mix audio, dispatch jobs, persist data, define a stable
    ABI, seek, rewind, loop, roll back, or claim retail timing or determinism.
44. E-0059 adds the exact once-only `--replay-capture` flag. It composes only with
    `--capture-run` and an explicit `--frames=N` from 1 through 65,536. The canonical one-process
    command is `openomega --frames=N --capture-run --replay-capture`; the two boolean flags are
    accepted in either token order. Ordinary runs and capture-only commands remain on their prior
    paths with unchanged output and behavior.
    `main` completes the existing finite capture first and fails closed unless
    `IsCompleteRunCaptureOutcome` accepts it. That gate excludes failures, quit, terminal input,
    partial counts, capacity or origin disagreement, and planned/executed-step disagreement. The
    captured scheduler must also have started with zero remainder, planned steps, and dropped time.
    Only after those preconditions pass does rvalue extraction transfer the pair and normalize the
    outcome. The fresh replay session uses the captured starting scheduler configuration and a new
    empty world. Main-thread replay makes no calls into or reads from the captured `OmegaApp`; the
    host remains alive, so its audio callback may continue independently.
    Replay runs synchronously on the main thread and fails immediately on creation, frame-shape,
    counter-overflow, replay, completion, aggregate, or final-state disagreement. It compares
    replayed-frame, planned-step, clamped-frame, and dropped-frame aggregates with the capture,
    requires the final scheduler state to equal the captured final scheduler state, and requires a
    zero-entity fresh world whose completed steps and simulated time match the capture. Success
    alone prints one fixed `OpenOmega fresh replay:` aggregate line with replayed frames, planned
    and completed steps, clamped and dropped frames, and `completion=complete`.
    This adds no terminal or incomplete CLI replay, input injection, world input consumption,
    gameplay reconstruction, captured scheduler/world checkpoint, entity or RNG restoration,
    persistence, file/wire/stable ABI, or cross-process format. `RunReplaySession` owns no pacing or
    host clock and performs no rendering, audio, or job work. The command adds no seek, rewind,
    loop, rollback, or retail timing or determinism claim.
45. E-0060 adds the first project-owned simulation component and input-consuming replay path.
    `SimulationWorld` directly owns a preallocated `ComponentStore<Position3>` after its entity
    registry. Zero configured position capacity resolves to the world entity capacity at creation;
    no steady-state operation allocates. Positioned creation preflights identity then component
    capacity, destruction erases the exact-generation component before registry reuse, and queries
    return owned copies only. An optional `EntityTranslation` participates in the same fixed-step
    transaction as the simulation clock. Clock representation, target liveness, position presence,
    and signed X/Y/Z addition are checked in that fixed priority before any write. The no-argument
    step remains a neutral wrapper and retains its prior results.
    The new SDL-free `omega_gameplay` target maps a validated `-1/0/1` lateral/longitudinal command
    to exactly one signed synthetic project unit on X/Z. `OmegaApp` creates one positioned debug
    actor and maps W/S/A/D plus gamepad D-pad held state to actions 2 through 5; opposing inputs
    cancel, and one frame command is reused for each scheduler-planned step. Terminal frames still
    stop before scheduler or world mutation.
    `RunReplaySessionConfig::enable_debug_locomotion` is opt-in and defaults false. When enabled, a
    fresh replay owns its own positioned actor, reconstructs the same held command, and exposes only
    an owned optional final position. The CLI enables this path only when the captured schema has
    all four synthetic actions. It keeps the E-0059 output line byte-compatible, validates fresh
    ownership and state without reading the still-live app, and relies on the real-host smoke for
    exact host-versus-replay position comparison. No position checkpoint is added to the capture.
    Every identifier, binding, coordinate, axis, unit, speed, diagonal rule, and capacity is a
    project diagnostic choice. E-0060 claims no retail player, input map, analog behavior, transform,
    collision, gravity, camera, rendering, animation, weapons, AI, mission, or determinism semantics.
46. E-0061 starts with an unwired portable diagnostic-menu value in `omega_app_core`.
    `DiagnosticMenuState` is trivially copyable and its constexpr/noexcept reducer toggles only from
    an already-routed press edge. Action 6 is reserved but has no keyboard or gamepad binding yet.
    `BuildProjectDiagnosticMenuImage` returns an independent owned 128x72 opaque RGBA8 image built
    only from integer rectangles and project-authored 3x5 `DEV` glyph masks. Its 36,864 bytes use
    exactly four colors; complete FNV-1a-64 is `0xdaf00c60d17f05b5`.
    The standalone test freezes state transitions, dimensions, ownership, determinism, opacity,
    color populations, representative geometry, and the complete digest in normal and
    runtime-disabled builds. No `OmegaApp`, SDL, input tracker, GPU upload, draw list, render packet,
    capture, replay, file, decoded asset, or private input consumes this value yet. It establishes
    no retail menu art, text, palette, layout, controls, navigation, selection, activation, pause,
    timing, asset provenance, or UI behavior.
47. E-0062 connects the project diagnostic menu to the native host without making it modal.
    Keyboard F1 and gamepad Start bind to logical action 6. Each input snapshot is appended to an
    active capture first; host/logical terminal checks run next; only a nonterminal frame can pass
    the action-6 press edge through `UpdateDiagnosticMenu`. Movement, scheduling, simulation, and
    rendering continue on that same frame regardless of visibility.
    `OmegaApp::Create` builds and uploads the 128x72 menu image once. It retains one fixed hidden
    draw list containing only the optional base diagnostic command and one fixed visible draw list
    containing the base command followed by the menu command. The menu command uses Q16 source
    `{0,0,65536,65536}`, exact destination `{2048,2048,26624,15872}`, `Stretch` fit, and `Nearest`
    filtering. Frame publication selects between those lists without rebuilding either list or
    uploading the card again. Teardown clears both lists, then releases the menu and base textures
    independently with the existing host-owned fallback.
    Capture/replay preserves action 6 as ordinary input-row state, including on a terminal row, but
    neither the trace nor `RunReplaySession` owns diagnostic-menu visibility. Terminal input leaves
    host menu state unchanged, and the `OpenOmega fresh replay:` success line remains unchanged.
    These bindings, dimensions, rectangles, ordering, and visibility rules are project diagnostics;
    they establish no retail menu, pause, navigation, selection, activation, layout, timing,
    rendering, persistence, or replay behavior.
    Local validation completed with a clean zero-warning MSVC build, focused portable and real-host
    passes, 20/20 repeated real-host runs, 29/29 default CTest, 33/33 opt-in GPU CTest, and 20/20
    unchanged capture/replay CLI repetitions. Runtime-off validation built and ran the exact
    portable menu target and registered 26 tests. The native dependency gate checked 152 files,
    all 209 tooling tests passed, Python compile-all passed, and the public-tree gate checked 239
    indexed text blobs. The exact E-0062 main tree subsequently passed the Windows x86-64 native,
    Linux x86-64 native, and public-tree safety publication-CI jobs.
48. E-0063 replaces the host's visibility bit with a portable two-mode, three-row state machine.
    Default construction remains the safe `DiagnosticPlay`/`StartDiagnosticPlay` value, while
    `InitialDiagnosticMenuState()` explicitly starts `OmegaApp` in `MainMenu` on that first row.
    Invalid mode or row values reset to that startup state before any edge is consumed. The reducer
    remains constexpr/noexcept and observes only press edges from existing actions 2/3/6: W/S plus
    gamepad D-pad Up/Down and F1 plus gamepad Start. Primary has priority, opens main-menu row zero
    from play, enters play from the first row, and is inert on both reserved rows. Previous and next
    clamp at the boundaries; simultaneous navigation edges are neutral.
    Capture publication and host/logical terminal handling still precede the reducer. Normal menu
    frames remain nonmodal: the same actions 2/3 continue as held locomotion input, and scheduling,
    simulation, audio, rendering, capture, and fresh replay are not suppressed. Terminal rows may
    retain the action edges without changing menu, scheduler, world, or renderer state.
    `RunReplaySession` reconstructs the ordinary actions and still consumes 2/3 only for synthetic
    locomotion; it owns no menu mode, row, or transition.
    Startup performs no additional texture upload. It reuses the one 128x72 card texture and owns
    one immutable hidden/base list plus three immutable base/card/amber-marker lists. The full card
    uses source `{0,0,65536,65536}` and target `{2048,2048,26624,15872}`. The marker reuses crop
    `{18432,9103,59392,14563}` at row targets `{3584,7424,4352,9344}`,
    `{3584,10304,4352,12224}`, and `{3584,13184,4352,15104}`; every card and marker command uses
    `Stretch` and `Nearest`. Frames only select a prebuilt list, with no per-frame menu upload, list
    construction, or allocation.
    Every mode, row, binding reuse, clamp, priority, crop, and target is synthetic project behavior.
    E-0063 establishes no retail title/menu sequence, art, text, control map, wrapping, selection,
    activation, pause, transition timing, persistence, replay UI state, private-input result, or
    PCSX2 equivalence. E-0063 local validation used project-generated zero-file fixtures only and
    no private inputs. A clean incremental MSVC build completed with zero warnings and errors. The
    focused portable executable passed directly plus 20/20 repetitions, and the real
    `direct3d12` host smoke passed directly plus 20/20 repetitions. Default CTest passed 29/29 both
    before and after restoring GPU registration; the opt-in GPU configuration passed 33/33. The
    unchanged capture/replay CLI smoke passed 20/20. Runtime-off validation built and ran the exact
    portable menu target directly and through CTest, with 26 tests registered. The native
    dependency gate checked 152 files, all 209 tooling tests passed, Python compile-all passed, and
    the public-tree gate checked 239 indexed text blobs. Publication CI remains separate and is not
    claimed here.
49. E-0064 makes the existing generated 128x72 card readable and narrows modal behavior to the
    simulation boundary. Project-authored 3x5 masks draw `OPEN OMEGA`, the fixed
    `W/S SELECT` / `F1 START` / `ESC QUIT` legend, `START DIAGNOSTIC`, and the two
    `RESERVED SLOT` labels without a font, file, decoded asset, or private input. Startup still owns
    one menu texture upload, one hidden/base list, and three immutable base/card/amber-marker lists.
    Existing source/target rectangles, `Stretch`/`Nearest` choices, list selection, teardown order,
    and the no-additional-upload/no-per-frame-menu-allocation contract remain unchanged.
    On a nonterminal live frame, `OmegaApp` captures the input row, applies the menu reducer, samples
    actual elapsed time, and appends that actual value to capture. A fully valid resulting
    `DiagnosticPlay` state feeds the measured elapsed value into `FrameScheduler`; `MainMenu` and
    invalid state feed zero, skip locomotion planning, and therefore execute no world steps. The
    transition into the menu freezes immediately on that frame, and the transition into diagnostic
    play resumes immediately on that frame. The live clock baseline advances on every modal frame,
    preventing accumulated menu time from becoming catch-up simulation. Input pumping and capture,
    render publication, audio operation/health checks, and job-service ownership remain active.
    Replay can opt into identical behavior through caller-owned
    `RunReplaySessionConfig::initial_diagnostic_menu_state`. Each reconstructed nonterminal row
    reduces that state before the same elapsed gate; the session exposes its current owned state.
    The optional value defaults absent, which preserves legacy nonmodal replay for existing callers.
    The finite capture/replay route supplies `InitialDiagnosticMenuState()` internally but retains
    its exact CLI syntax and output surface. No action or binding, input/trace schema, captured menu
    checkpoint, scheduler/world checkpoint, serialization, or CLI contract changes. Captures keep
    raw elapsed values and never infer or embed the replay's initial menu state. This remains
    synthetic developer UI, not a retail pause, title/menu, timing, persistence, or equivalence
    claim. The final incremental MSVC build was warning-free. Portable diagnostic and replay tests
    each passed directly plus 20/20 repetitions; the Direct3D12 host smoke passed directly plus
    20/20 repetitions; default CTest passed 29/29 before and after the opt-in 33/33 GPU matrix; and
    capture/replay CLI passed 20/20 repetitions plus one 20-frame run. Runtime-off built and ran the
    exact portable target, its focused CTest passed, and 26 tests were registered. The dependency
    gate checked 152 native files, all 209 tooling tests passed, Python compile-all passed, and the
    public-tree gate checked 239 indexed text blobs. Publication CI remains separate and unclaimed.
50. E-0065 turns the synthetic second main-menu row into a complete project-owned Controls submenu.
    `DiagnosticMenuMode::Controls` is byte value 2 and `DiagnosticMenuRow::ShowControls` preserves
    row byte 1. Explicit startup remains `MainMenu` / `StartDiagnosticPlay`; the safe default remains
    `DiagnosticPlay` / `StartDiagnosticPlay`; any invalid mode or row fails closed to startup before
    edge processing. Primary retains priority over navigation. From MainMenu, row zero enters
    DiagnosticPlay, row one enters Controls without changing the row, and reserved row two is inert.
    Primary from any valid DiagnosticPlay row returns to main row zero, while primary from any valid
    Controls row returns to main row one. Previous/next applies only in MainMenu, clamps at rows zero
    and two, consumes press edges only, and is neutral when both edges arrive together.
    `DiagnosticMenuAllowsSimulation` remains true only for a fully valid DiagnosticPlay state, so
    MainMenu, Controls, and invalid representations gate scheduler/world work.
    The main card now draws `CONTROLS` on row one. `BuildProjectDiagnosticControlsImage` independently
    returns another owned 128x72 opaque RGBA8 card with `CONTROLS`, `W FORWARD`, `S REVERSE`,
    `A LEFT`, `D RIGHT`, `F1 RETURN`, and `ESC QUIT`. The main card's exact
    background/cyan/slate/amber populations are 3,739/1,491/3,506/480 and its FNV-1a-64 is
    `0x5303b94979cd74d6`. The Controls card's populations are 2,104/1,326/5,373/413 and its FNV-1a-64
    is `0xa68873cc7444bdf6`. Both are integer-only project images with no font, file, decoded asset, or
    retail input.
    Startup uploads the two cards once and retains a separate controls texture and immutable controls
    draw list. That list contains the optional base diagnostic command followed by the controls card;
    the three MainMenu lists retain the optional base, main card, and row marker. The public zero-file
    fixture therefore owns exactly two uploads and 73,728 resident logical bytes, renders Controls as
    one blit, MainMenu as two, and DiagnosticPlay as clear-only. Destruction clears the controls,
    visible, and hidden lists before releasing controls, menu, and optional base handles; startup
    failure still falls back to authoritative host cleanup.
    Live and opt-in replay reduce each nonterminal row before gating elapsed, so entering Controls
    freezes on the same frame, large modal elapsed is discarded from scheduling, returning to
    DiagnosticPlay advances only that frame's elapsed, and no modal catch-up occurs. Held primary
    levels do not repeat. Terminal resolution remains before the reducer and therefore preserves the
    Controls state even when a primary edge is captured. Null replay menu ownership remains legacy
    nonmodal. No action/binding, input or elapsed trace schema, captured menu state or checkpoint,
    persistence, serialization, CLI, file, wire, or stable-ABI contract changes.
    E-0065 validation used only public project-generated zero-file fixtures. The final MSVC build was
    clean. Diagnostic and replay tests passed directly plus 20/20 repetitions; the Direct3D12 host
    passed directly plus 20/20; default CTest passed 29/29, opt-in GPU CTest passed 33/33, and restored
    default passed 29/29. One 20-frame capture/replay and 20/20 short repetitions passed. Runtime-off
    focused direct and CTest checks passed with 26 registrations. The dependency gate checked 152
    native files, all 209 tooling tests passed, Python compile-all passed, and the public-tree gate
    checked 239 indexed text blobs. Three initial validation-only `SimulationState` C2676 comparisons
    were changed to a fieldwise helper. A direct configure outside `vcvars` also
    contaminated generated cache state; the exact MSVC linker, archiver, and flags were restored
    without a source change. No private data, disc image, retail executable, emulator, or PCSX2 input
    was used. This proves only synthetic developer presentation and gating, not retail menu art,
    controls, pause, timing, persistence, private-input behavior, or emulator equivalence.
    Publication CI remains separate and unclaimed for E-0065.
51. E-0066 adds `BuildTextureStorageTopologyDebugImage`, a portable metadata-only adapter from an
    already-canonical `TextureStorageIR` to one fully owned `runtime::DebugImage`. It borrows the IR
    only for the call, is reentrant on any worker thread, performs no I/O or shared-state mutation,
    and is not wired to `OmegaApp`, `AssetService`, GPU upload, or the retail TDX decoder. A strict
    typed fail order validates top-level dimensions, sample encoding, block presence/count, each
    source-order block's plane presence/count, plane dimensions/encoding/exact byte size, optional
    palette dimensions/cardinality, cumulative budgets, and final image dimensions/bytes/allocation.
    The independent defaults cap blocks, planes, palette entries, and output bytes; a block can emit
    at most 64 plane markers.
    Each source-order block occupies one 32x32 tile in rows of at most eight columns. The image uses
    only opaque background `{8,12,24,255}`, slate `{28,38,58,255}`, cyan `{112,220,255,255}`, and
    amber `{255,196,64,255}`. Cyan 2x2 masks `0x1`, `0x9`, `0x7`, and `0xf` identify the four
    validated sample/transfer enum values; optional palette presence draws an amber plus. Once
    validation succeeds, only block order, sample and transfer encodings, and palette presence affect
    pixels. Payload/palette bytes and dimensions cannot become display pixels. The canonical
    three-block fixture is 96x32 RGBA8 (12,288 bytes), has exact background/slate/cyan/amber
    populations 2,667/372/23/10, and FNV-1a-64 `0xb56c8db088c5a9fe`.
    MSVC configure, focused-target, and full builds were clean with zero warnings or errors. The
    focused executable passed directly plus 20/20 repetitions, focused CTest passed, and default
    CTest passed 30/30. Runtime-off direct and focused checks passed with 27 registrations. The
    dependency gate checked 155 native files, all 209 tooling tests passed, and Python compile-all
    passed, and the final staged-tree public gate checked 242 indexed text blobs. No private data,
    D-drive content, disc image, retail executable, emulator,
    or PCSX2 input was used. Publication CI remains separate and unclaimed. This contact sheet proves
    no retail pixel/display expansion, channel/alpha/nibble/palette/swizzle meaning, material or
    geometry relationship, or app/GPU behavior.
52. E-0067 adds no production API or retail binding. Instead, the public synthetic
    `omega_asset_service_tests` fixture now proves that the existing asynchronous runtime ownership
    chain composes with E-0066. Two direct-24 TDX members with distinct payload seeds load through
    `LevelTextureStore`, `JobService`, and `AssetService`; their ready immutable storage views each
    produce one owned 32x32 RGBA8 topology image with 4,096 bytes. The images are pixel-identical
    despite different canonical plane bytes. Releasing both asset handles restores the exact empty
    two-slot snapshot, and both images remain intact afterward, proving that no image retains a slot
    or storage view. This is test-only integration. No source is selected at startup, and no image is
    connected to `OmegaApp`, a GPU upload, a draw list, a material, or geometry. It establishes no
    retail display, channel, alpha, nibble, palette, swizzle, placement, or visibility behavior.
53. E-0068 promotes project row two to a complete zero-file `ASSET TOPOLOGY` diagnostic screen.
    `DiagnosticMenuMode::AssetTopology` is byte 3 and `DiagnosticMenuRow::ShowAssetTopology` remains
    byte 2. Primary enters from main row two and returns every valid topology row to main row two;
    invalid mode/row state still fails closed, primary keeps priority, and existing clamped,
    simultaneous-neutral navigation is unchanged. Simulation remains enabled only in a valid
    `DiagnosticPlay` state, so live and opt-in replay discard topology elapsed without later
    catch-up, while capture retains raw elapsed and terminal handling precedes reduction.
    The main card now labels row two `ASSET TOPOLOGY` and has exact background/cyan/slate/amber
    populations 3,739/1,481/3,516/480 with FNV-1a-64 `0xf37b700c33071a92`.
    A no-input builder creates the exact E-0066 public three-block fixture and returns the same owned
    96x32/12,288-byte topology raster, populations 2,667/372/23/10, and FNV-1a-64
    `0xb56c8db088c5a9fe`. Fixture and adapter allocation failures use the existing typed allocation
    category. Construction happens before SDL/platform/audio/GPU creation. The host then uploads the
    image after menu and controls, retaining one optional-base-plus-topology `Contain`/`Nearest`
    list. Zero-file startup owns exactly three uploads, three resident textures, and 86,016 logical
    bytes. Lists clear before reverse-order topology/controls/menu/optional-base release.
    The real Direct3D12 test reads sixteen exact topology texels and exercises entry, held/released
    primary, terminal precedence, return, and no-catch-up behavior. No arbitrary retail source,
    per-frame image work, AssetService/LevelTextureStore API, action/binding, trace/checkpoint,
    persistence, CLI, file/wire/stable-ABI schema, material, geometry, or display interpretation is
    added.
54. E-0069 adds three conventional physical aliases to the existing project primary action without
    changing any logical action identifier. Keyboard Return, keypad Enter, and gamepad South join
    F1 and gamepad Start, yielding exactly 15 physical bindings over the same six sorted actions.
    `InputTracker` retains first-down/last-up aggregation: pressing another alias while action 6 is
    held emits no repeat edge, releasing a non-final alias emits no release, and only the last up
    transition releases the logical action. The host consumes the same `WasPressed(6)` value, so
    reducer priority, invalid-state handling, terminal precedence, modal gating, capture action
    rows, and replay behavior are unchanged.
    The zero-file cards advertise the keyboard aliases as `F1/ENTER` and `F1/ENTER RETURN` without
    choosing a platform-specific name for gamepad South. The 128x72 main image has exact
    background/cyan/slate/amber populations 3,725/1,495/3,516/480 and FNV-1a-64
    `0x0a1373c69c8bcce2`; the Controls image has 2,104/1,381/5,318/413 and FNV-1a-64
    `0xd57a5b0500696505`. Topology pixels, texture/draw ownership, three-upload and 86,016-byte
    residency, failure order, and reverse teardown are unchanged. This is project frontend
    usability only and establishes no retail confirmation mapping or controller-label semantics.
55. E-0070 adds keyboard Up and Down as physical aliases for the existing project actions 2 and 3.
    W and D-pad Up remain on action 2; S and D-pad Down remain on action 3. The host therefore owns
    exactly 17 physical bindings over the unchanged six sorted actions. A real SDL sequence freezes
    the modal owners while Down navigates, S cannot repeat that held action, releasing Down cannot
    release it while S remains held, and releasing S last emits the single logical release. Up then
    navigates toward row zero and retains the existing upper clamp.
    The cards advertise `W/S/UP/DOWN`, `W/UP FORWARD`, and `S/DOWN REVERSE`. The 128x72 main image
    has exact background/cyan/slate/amber populations 3,702/1,518/3,516/480 and FNV-1a-64
    `0x9a4662f8f943521d`; the Controls image has 2,104/1,452/5,247/413 and FNV-1a-64
    `0xcfa7cc57696aae0a`. Input and trace schemas, physical-provenance omission, reducer priority,
    terminal precedence, modal gating, topology pixels, three-texture 86,016-byte residency,
    failure order, and reverse teardown remain unchanged. Up/Down also alias the intentionally
    shared synthetic forward/reverse diagnostic actions; no retail input or movement meaning is
    claimed.
56. E-0071 classifies the content composition root before `OmegaApp` creates any owner or service.
    `ClassifyContentStartupState` is a nonallocating `noexcept` borrow that accepts exactly three
    shapes: all five optionals empty (`NoContent`), only `game_data` engaged (`DataMounted`), or all
    five `game_data`, `level_texture_store`, `level_manifest`, `level_content`, and `debug_image`
    engaged (`LevelContent`). Every other shape returns typed `InconsistentOwnership`.
    `OmegaApp::Create` copies that one-byte stage, rejects inconsistent input with exact text
    `content startup state: inconsistent-ownership`, and only then moves the valid content state
    once into its owner. Rejection precedes config/content allocation, logging, jobs, scheduling,
    input, simulation, the topology fixture, and all SDL/audio/GPU work.
    The project main card adds `CONTENT` plus `NONE`, `DATA`, or `LEVEL`; invalid stage bytes render
    `NONE`. The three exact background/cyan/slate/amber populations are
    3,593/1,627/3,516/480, 3,600/1,620/3,516/480, and 3,594/1,626/3,516/480, with respective
    FNV-1a-64 values `0x8e8e3f7fff4f971a`, `0x517ad52bbf1fbe61`, and
    `0x08405186aa105db1`. Controls and topology remain `0xcfa7cc57696aae0a` and
    `0xb56c8db088c5a9fe`. This synthetic owner-health label uses no private input and establishes no
    retail startup stage, UI, content availability meaning, or emulator-equivalence behavior.
57. E-0072 adds a pure borrowed adapter between `ContentStartupError` and process diagnostics.
    `DescribeContentStartupError` is nonallocating, reentrant, and `noexcept`. It accepts exactly
    `InvalidOptions`/`DebugImage` with neither nested error, `GameData` with only
    `game_data_error`, and `LevelTextures` with only `level_texture_error`; a nonempty outer message
    is mandatory. Unknown outer or nested codes and every missing, unexpected, or both-nested
    representation return typed `InconsistentRepresentation`. Valid diagnostics retain the existing
    category and message bytes and borrow the outer message storage. The nested code-name functions
    retain their stable `unknown` fallback independently. Invalid representations emit only the
    fixed sanitized line
    `content startup [inconsistent-error]: content startup error representation is inconsistent`.
    An integration case uses a CMake-created empty root to freeze the existing pre-SDL, nonzero,
    empty-stdout missing-`SYSTEM.CNF` diagnostic. `StartContent` ownership/order and all menu,
    DiagnosticPlay, resource, retry, picker, fallback, persistence, schema, capture/replay, and
    retail-data behavior remain unchanged. The slice is synthetic-only. Focused/full MSVC,
    `omega_core_tests`, process-contract, 30/34/30 CTest, runtime-off with 27 registrations,
    157-file dependency, 209-tooling-test, and Python compile-all validation passed. Publication is
    not yet claimed.
58. E-0073 adds one project-generated no-level `DiagnosticPlay` placeholder while retaining the
    complete level-content image path. `BuildProjectDiagnosticNoLevelImage` returns an independent
    opaque 128x72 RGBA8 allocation without file I/O, platform work, an asset request, or retail
    input. The existing frame and `OPEN OMEGA` header surround `DIAGNOSTIC PLAY`, `NO LEVEL IMAGE`,
    `F1/ENTER MENU`, and `ESC QUIT`. Its exact background/cyan/slate/amber populations are
    3,327/1,285/4,124/480 and its FNV-1a-64 is `0x37f823d27a4cb3ce`.
    After the E-0071 classifier accepts an owner aggregate, an existing owner `debug_image` wins;
    otherwise the app builds the placeholder and sends it through the unchanged diagnostic upload
    and draw path. Zero-file order is placeholder, menu, controls, topology. The four distinct
    resident textures own exactly 122,880 logical bytes. The hidden list is now one full-source,
    full-target `Contain`/`Nearest` base blit; MainMenu lists contain base/card/marker, and Controls
    and AssetTopology contain base/card. Teardown still clears every list before reverse topology,
    controls, menu, diagnostic release. These residency totals describe no-level startup only.
    START DIAGNOSTIC remains available in `NoContent` and `DataMounted`; simulation, locomotion,
    elapsed, return, terminal priority, reducer, capture, and replay contracts do not change. This
    proves only a synthetic missing-level presentation contract, not typed allocation recovery,
    full-framebuffer identity, retail UI or level selection, private-input behavior, DataMounted
    hardware coverage, or emulator equivalence. Focused/full MSVC, direct and 20/20 repeated
    diagnostic/replay/D3D12 host checks, 30/34/30 default/GPU/restored CTest, 20-frame and 20/20
    short capture-replay, runtime-off with 27 registrations, the 157-file dependency gate, all 209
    tooling tests, and Python compile-all passed. Publication remains unclaimed.
59. E-0074 introduces one typed content launch profile at the composition root without changing the
    launch parser or `StartContent`. `content.data_root` and optional `content.level_code` are known
    strict keys in the effective store produced by an explicitly selected `--config` file plus
    source-order `--set` overrides. The resolver validates that configured tuple first, even when a
    direct CLI content pair will win. A direct root plus optional level then replaces the configured
    tuple atomically, so a root-only CLI selection cannot inherit a configured level. No content
    keys and no direct root resolve to no profile and retain zero-file startup. At E-0074,
    configured levels required a nonempty representable native path and accepted 1 to 32 ASCII
    alphanumeric bytes normalized uppercase. E-0129 supersedes that level rule: configured and
    direct levels must name one of the eighteen decoded table entries, matched without ASCII case
    sensitivity and normalized to the table's uppercase spelling. Fixed, non-echoing errors use
    `missing-data-root`, `invalid-data-root`, `invalid-level-code`, or defensive `invalid-options`;
    main presents them as
    `content launch profile [category]: message` after runtime-setting validation and before the
    existing E-0072 startup diagnostic. Only `/openomega.cfg` is newly ignored because it may hold a
    private path. This slice performs no ambient/default discovery, persistence, picker, path
    existence check, asset decode, or retail inference. For the original E-0074 slice,
    focused/full MSVC, direct core and process checks, 30/34/30 default/GPU/restored CTest,
    runtime-off direct/focused checks with 27 registrations, the 157-file dependency gate, all 209
    tooling tests, and Python compile-all passed. E-0129 initially deferred project MSVC/CMake/CTest
    in favor of supplemental cross-compiler checks; this integration has since passed serialized
    MSVC builds and focused CTest for the table, core, and process contracts. Full local and hosted
    validation remains pending. Publication remains unclaimed.

60. E-0075 adds narrow per-user default-profile discovery at the composition root. A compile-time
    host classifier performs no I/O, and a separate pure lexical resolver accepts only captured
    absolute roots. It maps Windows `LOCALAPPDATA` to `OpenOmega/openomega.cfg`, macOS `HOME` to
    `Library/Application Support/OpenOmega/openomega.cfg`, and `XDG_CONFIG_HOME` to
    `openomega/openomega.cfg` with an absolute-`HOME` `.config/openomega/openomega.cfg` fallback.
    Main captures only those relevant variables after successful parsing and help handling, and
    only when explicit `--config` is absent; Windows uses the wide environment representation.
    Explicit config therefore bypasses all default discovery and inspection. A missing default is
    silent, a regular file uses the existing bounded loader, and `symlink_status(error_code)`
    rejects a reported final-entry symlink, dangling symlink, directory, or other non-regular type
    without following it. The slice intentionally does not claim rejection of parent symlinks or
    every Windows reparse-point shape. File values still precede source-order `--set`, E-0074
    validation, and atomic direct CLI content selection. Discovery is lexical: it does not
    normalize, canonicalize, absolutize, expand tokens, write, create directories, migrate, print
    a success path, choose a level, or inspect owner content. Serialized local validation passed:
    focused and full MSVC builds completed cleanly; direct `omega_core_tests` and the exact process
    contract passed; default, opt-in GPU, and restored CTest passed 30/30, 34/34, and 30/30;
    runtime-off direct and focused checks passed with 27 registrations; the dependency gate checked
    160 native files; all 209 tooling tests and Python compile-all passed; and the staged public-tree
    gate checked 247 indexed text blobs. On Windows, the non-missing inspection-error oracle was
    explicitly skipped because MSVC maps the available
    invalid and overlong candidates to not-found. Commit, DCO, publication, and exact-main
    validation remain unclaimed.

61. E-0076 adds an app-private, stateless startup-failure presentation boundary before SDL
    initialization. Only failures from default-profile capture or runtime-config load,
    runtime-settings resolution, E-0074 content-profile resolution, and E-0072 content startup are
    projected. Existing stderr bytes and exit codes remain unchanged; main flushes stderr before a
    best-effort, parentless `SDL_ShowSimpleMessageBox` call using the fixed title
    `OpenOmega startup error`. The adapter performs no SDL initialization or shutdown, owns no
    global state, and retains no borrowed text; suppression reads SDL's cached environment view.
    Its owned 640-byte result holds the fixed message plus bounded 48-byte category and 384-byte
    detail projections built with bounded local stack storage. Printable ASCII is preserved,
    whitespace collapses and trims, other bytes become `?`, overflow receives `...`, and empty
    fields receive fixed fallbacks. Unknown stages fail closed to the label `startup`. Only exact
    `OPENOMEGA_DISABLE_STARTUP_DIALOG=1` suppresses presentation; invalid policy enum values are
    also suppressed. CMake injects suppression into the synthetic process and capture contracts,
    and the dedicated unit source calls the presentation function only under suppressed or invalid
    policy while checking that SDL remains uninitialized. A later hardening step presents
    app-creation failures, including SDL/GPU/audio setup, using fixed code `application-startup` and
    fixed detail `Application components could not be initialized.`; raw component text remains
    stderr-only. Parse/help, loop, capture, and replay errors remain console-only. The E-0076
    baseline validation passed:
    focused and full MSVC builds; the direct dialog unit and exact process contract; CTest 31/35/31;
    runtime-off direct and focused `omega_core_tests` with 27 registrations and no dialog target;
    the 163-file dependency gate; all 209 tooling tests; Python compile-all; and the staged
    public-tree gate checked 250 indexed text blobs. Interactive manual smoke, commit, DCO,
    publication, and exact-main validation remain unclaimed.
    Implementation
    used only public project source and generated literals; no private or owner files, D-drive
    content, disc image, executable, emulator, or PCSX2 input was used.

62. E-0077 adds `BuildFirstLevelTextureTopologyPreview`, a blocking, non-hot-reloadable startup
    adapter for exclusive game/main-thread use. It requires the concrete `AssetService` aggregate
    snapshot to be empty, requires at least one canonical texture, selects only
    `LevelTextureStore::HandleAt(0)`, requests once, waits for that service, borrows the immutable
    ready view only while building the existing metadata-only topology image, and always attempts
    `Release` for every accepted handle before return. Request rejection verifies transactional
    rollback. Accepted-path precedence is release failure, then residual public snapshot mismatch,
    then an earlier Get or
    image error, then success. The final snapshot is always captured; after successful `Release`,
    comparison covers capacity, free, active, retired, queued, loading, ready, failed, in-flight,
    and resident-byte fields; the hidden generation may
    advance and is intentionally outside the aggregate contract. Eight fixed diagnostics expose no
    paths, names, locators, hashes, offsets, payloads, or nested text, while optional enums retain
    only the applicable texture-store, asset-service, and topology-image categories.
    `OmegaApp::Create` uses this adapter only for the complete `LevelContent` shape and still does so
    before SDL/GPU initialization. The existing upload order and base-plus-card Contain/Nearest draw
    list are unchanged. A generated one-texture fixture yields an independently owned 32x32/4096
    byte image with FNV-1a-64 `0x666d00371feff88d`; with its 2x2 base and two 128x72 cards the host
    owns four textures and 77,840 logical bytes. `NoContent` and `DataMounted` continue to use the
    synthetic 96x32 topology and 122,880-byte presentation. Source and generated contracts cover
    repeat cleanup, bounded image failure, empty inventory, malformed and foreign first handles,
    preoccupied service, queue rollback, GPU probes, and fallback residency. Serialized local
    validation passed: focused and full MSVC builds; direct asset and D3D12 app smokes; focused asset
    CTest; default/GPU/restored CTest at 31/35/31; 20/20 repeated D3D12 app smokes; runtime-off
    direct/focused asset checks with 27 registrations; the 165-file dependency gate; all 209 tooling
    tests; and Python compile-all. The staged public-tree gate checked 252 indexed text blobs. The
    merged commit carries its matching DCO sign-off; PR #38 published E-0077 as exact `main` commit
    `2a9182e560a504125a5b8278a7202fcad7220c44`, and exact-main run `29710089254` passed all three
    jobs. Implementation used only public source and generated fixtures; no private or owner files,
    D-drive content, disc image,
    executable, emulator, or PCSX2 input was used. No display-texel, channel, alpha, palette,
    nibble, swizzle, mip, UV, material, cell, placement, visibility, geometry, retail rendering,
    gameplay, streaming, eviction, GPU-pinning, asynchronous-upload, or emulator-equivalence claim
    is made.

63. E-0078 adds `BuildPacked24TransferDebugImage`, a stateless, reentrant worker-thread utility that
    borrows canonical storage only for one call and returns an independently owned `DebugImage`.
    Its strict eligibility shape is nonzero matching top-level/plane rectangles, known `Packed24`
    sample and transfer-element enums, exactly one block, exactly one plane, no palette, and exactly
    three source slots per rectangle element. Unknown enum values are invalid; other known values
    are unsupported. Validation priority then checks independent source and output overflow,
    source cardinality, the 48 MiB source limit, the 64 MiB output limit including `size_t`, and
    allocation. Sixteen fixed name/message pairs expose no dimensions, payload, offsets, source
    identity, or exception text. Consecutive source triples become output slots zero through two;
    output slot three is the synthetic constant `0xff`.
    Directly constructed public 16x16 fixtures map 768 bytes to 1,024 bytes with hashes
    `0x4abb645f50f5a325` (seed `0x21`) and `0x36590f25eee3ab25` (seed `0x61`). The standalone test is
    registered against `omega_runtime`, including runtime-off builds, and freezes all diagnostics,
    priority, no-allocation overflow oracles, exact/one-below budgets, source-slot mapping, repeat
    ownership, and survival after source mutation/destruction. Serialized local validation passed
    focused/full MSVC, the direct unit plus 100/100 repeated runs, focused and 32/36/32 CTest,
    runtime-off direct/focused checks with 28 registrations, the 168-file dependency gate, all 209
    tooling tests, and Python compile-all. The staged public-tree gate checked 255 indexed text
    blobs. The merged commit carries its matching DCO sign-off; PR #39 published E-0078 as exact
    `main` commit `47378588471d9271a43dfaeb56f3138c01137e1f`, and exact-main run `29710670162`
    passed all three jobs. E-0078 changes no app, GPU, renderer, AssetService,
    E-0077 adapter, or existing test. It assigns no channel names, display-ready correctness, row
    origin/order, swizzle, color space, alpha semantics, premultiplication, block/plane purpose,
    Packed32/indexed expansion, palette/nibble policy, material/UV/geometry binding, gameplay, or
    emulator equivalence. Only public source and generated fixtures were used; no private or owner
    files, D-drive content, disc image, executable, emulator, or PCSX2 input was accessed.

64. E-0079 is the first locally validated Windows portable-package contract. It permits only an
    MSVC x64 `Release` build and fixes the archive name as
    `OpenOmega-0.1.0-windows-x86_64.zip`. The ZIP must contain
    exactly one `OpenOmega-0.1.0-windows-x86_64/` directory with `openomega.exe`,
    `launch-openomega.cmd`, `README-WINDOWS.md`, `LICENSE`, `NOTICE`, `TRADEMARKS.md`,
    `THIRD_PARTY_NOTICES.md`, and `LICENSES/SDL3.txt`, with no second wrapper directory or extra
    entry. The packaged executable uses the static MSVC runtime. The five-line command launcher
    changes to its package directory, forwards all arguments, and returns the executable's exit code;
    the contract requires exact `OpenOmega native shell: rendered_frames=0` stdout with empty stderr
    and an invalid-option forwarding oracle from an unrelated working directory. A sibling
    `.zip.sha256` file names and hashes the exact
    archive. The output is an unsigned preview and excludes proprietary inputs and assets, PCSX2,
    user profiles, PDBs, and developer tools. Serialized local validation generated the package and
    matching sidecar, passed the focused package contract, and observed one canonical root with
    exactly two directories and eight files. The launcher is exactly 96 ASCII bytes with five CRLF
    endings and no BOM; both its zero-frame success and invalid-option forwarding oracles passed.
    The executable is x64 PE32+ with the Windows console subsystem. The local MSVC 19.38 binary
    imports exactly 11 allowed direct OS DLLs; the contract additionally permits only the Windows
    OS synchronization API-set `API-MS-WIN-CORE-SYNCH-L1-2-0` observed under hosted VS 18/MSVC
    19.51/Windows SDK 26100, while rejecting SDL, MSVC, UCRT, debug-runtime, every other API-set, and every other
    unapproved import. It contains no source/build path prefix after deterministic `Release` path
    mapping and the enforced narrow/wide byte scan. Full MSVC CTest
    passed 32/32 `Debug`, 32/32 `RelWithDebInfo`, and 33/33 `Release`; the 168-file dependency gate,
    all 209 tooling tests, and Python compile-all passed. The staged public-tree gate checked 258
    indexed text blobs. DCO passed, PR #40 merged the slice as exact `main` commit `ff8376b`, and
    exact-main run `29713390065` passed all four jobs and retained the named Windows archive
    artifact. General clean-machine behavior remains unclaimed. Validation used only public source
    and generated output; no private or owner files, D-drive
    content, disc image, executable,
    emulator, or PCSX2 input was accessed.

65. E-0080 defines a main-push-only consumer boundary for the exact retained E-0079 artifact. A
    separate fresh GitHub-hosted `windows-2022` job depends on `windows-portable-package` and
    downloads the same workflow run's named `OpenOmega-0.1.0-windows-x86_64` artifact. It has no
    source checkout or toolchain-setup step and invokes no compiler, CMake, CTest, or producer build
    tree. The consumer requires exactly the ZIP and `.zip.sha256` sidecar as regular non-reparse
    files, parses the BOM-free ASCII lowercase digest, two spaces, exact filename, and single-CRLF
    sidecar syntax, recomputes the archive SHA-256, and extracts exactly the
    frozen two-directory/eight-file package tree into an isolated directory. It replaces `PATH` with
    the minimal Windows system directories; redirects `LOCALAPPDATA`, `APPDATA`, `USERPROFILE`,
    `TEMP`, and `TMP` into an isolated synthetic profile; disables the startup dialog; and invokes
    the absolute packaged launcher through the absolute system command processor from an unrelated
    working directory. The two required cases are exact zero-frame stdout, empty stderr, and exit
    zero, followed by exact invalid-sentinel stderr, empty stdout, and exit one. SHA-256 manifests of
    the downloaded artifact, extracted package, unrelated working directory, and synthetic profile
    must remain byte-for-byte identical after each launch. Local emulation of the exact
    PowerShell body extracted from the workflow YAML passed against both the freshly regenerated
    local package and retained E-0079 main artifact. Full Release CTest passed 33/33, the 168-file
    dependency gate and all 209 tooling tests passed, Python compile-all passed, and the staged
    public-tree gate checked 258 indexed text blobs. PR #41 merged E-0080 as exact `main` commit
    `4868e1118bcd32c6713a7f4be57dd243d40996ed`. Exact-main push run `29714679947` completed all
    five jobs successfully. Consumer job `88266108572` downloaded retained artifact ID
    `8450186290`; GitHub verified that artifact envelope's SHA-256 as
    `aea3f4869d17874305bf6027bce370d884ddcaed35e3e9d7a4bc2217aa6baac2`, while the strict
    sidecar/recompute check verified the retained inner package ZIP SHA-256 as
    `c06ce722572c5edbb0c34ce6b3fc985bcadd4e24ebda0cc07dff59df65ccfe5d`. The job emitted
    `fresh-VM portable consumer: OK (artifact, checksum, tree, launch, immutability)`. This hosted
    result covers only same-run artifact transfer, integrity, extraction, package-relative launch,
    exact process behavior, and non-mutation on that runner image. Because its zero-frame path
    returns before application/platform creation, E-0080 does not validate a window, menu
    interaction, GPU, audio, owner data, a physical or arbitrary clean machine, another Windows
    version, another Windows Server release, or another runner image. Both digests identify retained
    E-0080 artifact `8450186290`; they are not hashes for every later package build.

66. E-0081 locally smoke-validates a separately identified current portable package's generated
    no-content main menu on the tested Windows host. The package sidecar matched its ZIP, all eight
    extracted regular files matched their ZIP members, and the absolute extracted launcher started
    without arguments from an unrelated empty working directory under an isolated profile. No owner
    data, level, or configuration argument was supplied. The exact `OpenOmega - native runtime`
    title appeared, and a temporary operator-visible screenshot showed only the project-generated
    no-content OPEN OMEGA diagnostic menu. Its ignored PNG was deleted after display and is not
    retained or committed. Native Escape closed the visible
    run, and a second same-package exit oracle returned zero. Direct process evidence contained two
    stdout lines, exactly three INFO-only stderr records, and zero warning, error, or fatal stderr
    records. The unrelated working directory remained empty. GPU drivers wrote only shader-cache
    files inside the isolated profile, so profile immutability is intentionally unclaimed. No
    proprietary input, retail asset, retail executable, emulator, PCSX2 input, or D-drive filesystem
    input was accessed. This is not a pixel-golden test or evidence of retail-menu fidelity, owner-data
    behavior, controller or audio coverage, another host, another Windows release, or PCSX2
    equivalence.

67. A private aggregate-only ReSymbol cross-check pinned the explicit `Ps2EeR5900LeCoreV1`
    decoder profile. Because the frozen ELF was unavailable, it used the available private 32 MiB
    EE memory and reproduced 38/38 already-public loader control-transfer sites: 33 calls and five
    branches, with zero mismatch or error classes. No private path, hash, byte, address, symbol,
    disassembly, input copy, or ReSymbol output is committed. This is a bounded decoder-consistency
    result, not a semantic, decompilation, or retail-behavior claim.

68. E-0082 connects the strict E-0078 Packed24 projection to complete `LevelContent` startup without
    weakening the mandatory E-0077 topology path. `BuildFirstLevelTextureDiagnosticPreview` performs
    the topology and transfer attempts inside the existing canonical-handle `AssetService`
    transaction, returns independently owned images, and exposes a typed optional transfer rejection.
    All Packed24 diagnostic failures are intentionally nonfatal: startup keeps topology-only output
    and logs one fixed identity-free INFO category. The public synthetic Packed24 fixture produces a
    frozen 32x32 topology image and a 16x16/1,024-byte transfer image. App-state inspection pins five
    resident uploads totaling 78,864 bytes and an exact three-command
    base-plus-split-topology-plus-transfer draw list; a GPU probe checks the first four source triples
    and their synthetic `0xff` fourth slots. Teardown releases transfer before topology. A synthetic
    Packed32 fixture remains topology-only with four resident uploads totaling 77,840 bytes and
    exactly one fixed `unsupported-sample-encoding` INFO record containing no fixture identity. One
    helper-level output-limit rejection preserves topology and restores aggregate `AssetService`
    state, while source inspection shows one Request/Release transaction. A test-only exact
    77,840-byte renderer-pool budget rejects the optional fifth reservation before GPU allocation;
    startup retains four textures, the full-width topology draw list, exact pool-state preservation, and one
    fixed identity-free `upload-failed` INFO record. Serialized local
    validation passed focused/full MSVC builds; direct asset-service and Direct3D12 app smokes;
    default/GPU-opt-in/restored CTest at 32/36/32; dependency 168; tooling 209; Python compile-all;
    and the public-tree gate over 258 indexed text blobs. Diff and DCO checks passed. PR, head,
    publication, and exact-main validation remain unclaimed. The checks do not prove a cumulative
    exact request count, every rejection category, full-image GPU fidelity, backend-specific
    fifth-upload failures, release failure, allocation injection, or valid-transfer failure
    rollback. The GPU integration test ran only in the local opt-in suite; default hosted CI
    compiles but does not run it. No
    channel, alpha, row-order, swizzle, color-space, material, geometry, retail-rendering, gameplay,
    or emulator-equivalence semantics are assigned. Only public source and generated fixtures were
    used; no private or owner file, proprietary input, D-drive content, disc image, retail executable,
    emulator, or PCSX2 input was accessed.

69. E-0083 pivots save ownership to an OpenOmega-native persistence foundation instead of PS2 RAM,
    a memory-card device, or emulator savestates. The independent `omega_persistence` target exposes
    one movable, noncopyable `SaveDatabase` intended for sole composition-root ownership and
    externally serialized persistence/game-thread use. Its public surface is platform-neutral and
    the dependency gate permits only self-includes; bidirectional cross-layer and PCSX2 edges fail
    closed. An operating-system-held lock rejects a second live owner as `busy`. Two complete
    checksummed little-endian A/B snapshots hold canonical sorted key/value records with explicit
    schema versions and revisions. A commit validates one optimistic batch against a private copy,
    writes and flushes a private same-directory temporary, atomically replaces the inactive slot,
    synchronizes the directory entry, and then performs only non-allocating in-memory publication.
    Strict configurable and hard record/key/value/logical/file limits guard every decoded extent and
    allocation. Synthetic tests cover fresh and interrupted genesis, put/update/delete,
    deterministic prefix listing, malformed keys/conditions, preconditions, revision ABA rejection,
    atomic rejection, limits, moves, exclusive ownership, anchored/no-follow namespace handling,
    hard-link containment, missing-established-slot rejection, torn-newest fallback, post-recovery
    commit, both-slot corruption, integrity-checked future versions, and fail-closed transient I/O.
    The focused Debug and Release tests each passed 20 consecutive runs; a strict Linux compile and
    direct filesystem test also passed.
    the complete runtime-disabled Debug build was warning-free and its 29/29 CTest suite passed.
    Full runtime-enabled Debug and Release builds were warning-free; their 33/33 and 34/34 CTest
    suites passed, including the Release portable-package contract. The 171-file dependency scan,
    all 212 tooling tests, Python compile-all, and the staged public-tree gate over 262 indexed text
    blobs passed. App/profile/menu integration,
    typed game schemas, and PS2 import/export codecs are intentionally not claimed by this slice.
    Only public source and generated fixtures were used; no private or owner file, proprietary input,
    D-drive content, disc image, save, memory-card image, savestate, executable, emulator, or PCSX2
    input was accessed.

70. E-0084 adds the first typed native schema and composes persistence into startup. The bottom-level
    `omega_profiles` catalog borrows one stable `SaveDatabase`, accepts exact 128-bit lowercase-hex
    identifiers, and stores one bounded versioned metadata marker per explicit profile. Display names
    must be control-free UTF-8 from 1 through 64 bytes; caller-supplied UTC-millisecond timestamps are
    bounded, creation time is immutable, modification time cannot move backwards, and successful
    database generations are exposed only as opaque optimistic-concurrency tokens. Listing is
    deterministic by identifier, ignores unrelated records, and never creates or selects a default.
    The pure native-save path resolver accepts only absolute already-captured platform roots for
    Windows, macOS, and XDG hosts. App-owned `NativePersistence` heap-owns the database and catalog at
    stable addresses, validates the catalog before platform creation, and moves into `OmegaApp` with
    catalog-before-database destruction. Probe-only startup never touches persistence; zero-frame
    startup bootstraps it and reports the profile count. Synthetic unit, process, package, and
    fresh-runner contracts cover creation, validation, optimistic updates, reopen, exact genesis,
    path failure, probe non-mutation, and future schema rejection. Static validation passed; C++
    compilation, publication CI, exact-main validation, profile menu actions, active-profile policy,
    and owner data remain unclaimed. No private or owner file, proprietary input, D-drive content,
    disc image, memory-card image, save, executable, emulator, or PCSX2 input was accessed.
71. E-0087 adds the first strict Indexed8 TDX display-candidate projection without changing the
    canonical decoder or wiring pixels into startup. One nonzero Indexed8 texture, one block, one
    matching nonzero `Packed8` plane, exact index cardinality, and one internally exact 256-entry
    palette are required. The caller must provide all four unresolved policies: identity versus
    bit-3/4 CLUT permutation, one of six mappings of source slots zero through two, opaque versus
    unchanged versus doubled-clamped source-slot-three alpha, and linear top-down versus bottom-up
    whole-row order. Unknown policies and every broader shape fail closed. Caller source/output
    budgets may tighten but cannot raise the synthetic 16 MiB-plus-1,024-byte and 64 MiB hard maxima.
    Generated tests cover all 256 indices, two distinguishing palettes, every exposed candidate,
    exact and one-below budgets, hard-limit rejection, malformed shapes, deterministic independent
    ownership, and source nonmutation. Serialized local validation passes focused Debug and Release
    builds with zero warnings, direct units in both configurations, 100/100 repeated Debug runs, the
    full 34/34 Debug CTest suite, formatting, diff, the 174-file dependency gate, all 212 tooling
    tests, Python compile-all, and the staged public-tree gate over 265 indexed text blobs.
    Publication and exact-main validation remain pending. This diagnostic makes no retail
    channel, alpha, row-origin,
    swizzle, palette, texture-role, material, menu, GPU, rendering, gameplay, or emulator-equivalence
    claim. Only public project source and generated fixtures were used; no private or owner input,
    proprietary data, D-drive content, disc image, retail executable, emulator, or PCSX2 input was
    accessed.

71. E-0086 adds `measure_frontend_hog_topology.py`, a bounded aggregate-only scanner for one
    supplied HOG or a recursively discovered directory of HOGs. It follows only normalized `.hog`
    members and emits a fixed public vocabulary: approved extension/category counts, archive depth,
    exact versus zero-padded nested extent families, fixed member-size buckets, and sibling
    same-basename extension-pair totals. All unapproved suffixes collapse into `other`; paths,
    member names, hashes, offsets, payload bytes, raw suffixes, identifiers, per-archive rows, and
    exception text remain absent. Configurable limits sit below hard ceilings for filesystem and
    archive counts, filesystem and archive depth, root/nested/file-directory/name extents, and
    cumulative parser work. Exact and zero-padded nested fixtures plus malformed offset, name,
    collision, depth, size, deterministic-output, and identity-containment tests are synthetic.
    No owner input, proprietary byte, executable, emulator, PCSX2 input, or D-drive content was
    accessed, and no front-end role, lookup, layout, state, binding, rendering, audio, or behavior
    is inferred.

72. E-0085 adds the independent `omega_ps2_compat` standard-container leaf. It strictly recognizes
    fixed 8 MiB PS2 cards with either 512-byte logical pages or 528-byte raw pages, validates the
    versioned superblock and fixed geometry, and canonicalizes raw ECC/spare data. A bounded reader
    follows IFC/FAT chains for one explicitly selected top-level directory and returns its immediate
    regular files as ordered owned opaque bytes while rejecting loops, cluster reuse among the
    traversed root, selected-directory, and selected-file chains, nested live directories, malformed
    entries, ambiguity, and configured limits. A deterministic exporter
    constructs a new logical or raw card with fresh superblock, allocation tables, directory entries,
    cluster chains, and ECC; it never patches an existing card. Synthetic fixtures cover envelope,
    filesystem, error, capacity, determinism, and logical/raw round-trip contracts. No owner save,
    retail payload, private input, PCSX2 session, emulator state, or D-drive input was used, and no
    Omega Strain payload semantics are claimed. Adversarial hardening accepts both standard unused
    IFC padding encodings while rejecting active metadata in erase block zero and backup blocks before
    the allocation extent, validates root and selected-directory backlinks, emits root-parent mode
    `0xA426`, and maps allocation failures to typed results. Warning-free focused Debug and Release
    builds, their direct tests and focused CTest 3/3, plus the full Debug build and CTest 40/40 passed.

73. E-0089 replaces the earlier diagnostic-menu shell with a bounded native front end. Startup
    snapshots the already-open native profile catalog once, rejects more than 1,024 summaries,
    preserves strict `ProfileId` order, and projects at most three valid UTF-8 display names into
    fixed 24-cell project-font labels without creating or selecting a profile. `OmegaApp` owns one
    immutable diagnostic base plus Main, Profiles, Controls, and AssetTopology cards and draw lists;
    frame updates perform no catalog access, upload, or allocation. Four main rows use primary-first
    reduction, all card screens return to their originating row, invalid states normalize to the
    initial Main row, and only DiagnosticPlay advances the scheduler and simulation. Capture/replay
    retains its fixed schema while renaming the in-process state field to `front_end`. Synthetic
    reducer, raster-hash, persistence-boundary, SDL/GPU, capture, replay, process, and package
    coverage is present; final serialized C++ validation is recorded in E-0089's ledger entry. This
    is project-owned bootstrap UI and makes no retail menu, art, font, input, timing, save-policy,
    behavior, or emulator-equivalence claim. No private or owner input was accessed.
74. E-0090 adds the stateless reentrant `DecodeVagAdpcm` retail adapter and canonical owned
    `MonoPcm16IR`. It strictly accepts the path-free aggregate envelope established across all 8,665
    VAG entries: a 48-byte big-endian `VAGp` header, versions `0`/`4`/`0x20`, reserved zero, 22,050
    Hz, 16-byte-aligned frame data, and either an exact end or 16-2,032 zero tail bytes. Standard
    predictor identifiers zero through four, shifts zero through twelve, low-then-high signed
    nibbles, cross-frame history, rounded prediction, and per-sample PCM16 clamp are decoded with
    checked integer arithmetic. Every source frame retains its raw flag byte and exact sample offset,
    but the adapter never stops, repeats, loops, resamples, mixes, selects, streams, or plays audio.
    Fixed 4 MiB ADPCM and 32 MiB logical-output ceilings compose with `DecodeLimits`; allocation and
    representation failures remain typed. Complete independent synthetic golden vectors cover all
    five predictors plus shifts, nibble order/sign, both clamps, cross-frame history, markers,
    malformed and unsupported inputs, tail shape, exact/one-below budgets, hard limits, ownership,
    and determinism. No owner audio, proprietary input, D-drive content, executable byte, emulator
    capture, or retail asset is present in the implementation or tests. Runtime selection, SDL
    upload, playback/mixing policy, title-specific flag meaning, and retail comparison remain open.
75. E-0091 adds a stateless reentrant LPD counted-envelope decoder and fully owned canonical IR.
    The fixed 22-word little-endian header supplies exactly 21 source-track entry counts; every
    counted four-byte entry is retained in source order as opaque bytes. Checked preflight debits the
    complete physical input, one root plus 21 tracks plus all entries, and the root plus entry bytes
    before allocation. Scratch and nesting are unused. Exact inputs and zero-only tails through the
    aggregate-proven fixed 1,932-byte maximum canonicalize identically. The observed 8-byte corpus
    minimum is not enforced as an invented minimum or alignment rule. The fixed 4,096-byte
    physical-input maximum derives 1,002-entry, 1,024-item, and
    `sizeof(LpdEnvelopeIR) + 4,008`-byte output ceilings that callers cannot raise. All 21 final-sized
    vectors are constructed inside the typed allocation-error boundary. Truncated headers and
    payloads, a wrong first word, hostile counts, the first nonzero tail byte, the first byte beyond
    the tail ceiling, exact/one-below caller budgets, and first/later output allocation failures have
    synthetic coverage. The adapter is not composed into content, startup, audio, animation, or
    playback and assigns no track, scalar, timing, interpolation, pose, or VAG relationship. Only
    tracked aggregate evidence and project-generated fixtures were used; no private or owner file,
    proprietary input, D-drive content, disc image, retail executable, emulator, or PCSX2 runtime
    input was accessed. The focused MSVC Debug target then built with zero warnings or errors, its
    direct executable returned zero, and focused CTest passed 1/1. One initial test-only MSVC C3535
    failure from a mixed-type braced range was corrected with an explicit fixed `size_t` case array
    before the clean rerun. The focused MSVC Release target also built with zero warnings or errors,
    its direct executable returned zero, and focused CTest passed 1/1. Post-rebase static validation
    passed the 200-file dependency gate, all 246 tooling tests, the 303-blob public-tree gate, and DCO
    for the one signed commit. The runtime-OFF full MSVC Debug integration tree built with zero
    warnings or errors and full Debug CTest passed 37/37. Rebase and signed commit are complete;
    publication and exact-main validation remain pending.
76. E-0093 adds the stateless reentrant `DecodeSkasTextEnvelope` retail adapter and canonical owned
    `SkasTextEnvelopeIR`. It accepts only the aggregate-proven 5,132-5,156-byte physical span,
    5,129-5,155-byte printable-ASCII/CRLF logical text, one-through-three-byte zero tail, exactly 72
    final-CRLF-terminated lines, five empty lines, and 67 lines containing exactly one colon. The
    result retains exact text, source-order opaque line ranges and terminator lengths, and only
    structural counts; it never splits or interprets labels and values or assigns a relationship to
    SKA. Its format-scoped default raises only the shared string budget to the fixed 5,155-byte
    ceiling; explicitly supplied caller input, string, root-plus-72-item, and exact owned-output
    budgets only tighten fixed ceilings. The flat decoder uses zero dynamic scratch and no nesting
    edge. Generated adversarial tests cover envelope boundaries, character and line-ending failures,
    every structural count, exact budgets, ownership, determinism, and both owning-allocation
    failures. Post-rebase focused MSVC Debug and Release targets built with zero warnings or errors;
    both direct executables returned zero and focused CTest passed 1/1 in each configuration. The
    runtime-OFF full MSVC Debug integration tree built with zero warnings or errors and full Debug
    CTest passed 39/39. Static validation passed Microsoft formatting, the 208-file dependency gate,
    all 246 tooling tests, Python compile-all, JSON/JSONL parsing, the 313-blob public-tree gate, and
    diff checks. Rebase, one signed commit, and DCO are complete; publication and exact-main
    validation remain pending. No private or owner input, proprietary byte, path, filename, D-drive
    content, disc image, executable, save, savestate, emulator state, or PCSX2 input was accessed or
    embedded. Semantic interpretation and runtime consumption remain open.
77. E-0094 adds a stateless reentrant passive VPK wrapper-envelope decoder over the tracked
    aggregate evidence only. It strictly accepts raw prefix bytes `b" KPV"`, the independent
    little-endian word 2,048 at `0x08`, physical spans from 1,320,960 through 9,005,056 bytes, and
    independent 2,048-byte physical alignment. Its trivially copyable fixed descriptor retains the
    source-order opaque bytes at `0x04..0x07` and `0x0c..0x0f`, physical byte count, and derived
    aligned-block count. The observed word and alignment remain separate facts whose equal values
    prove no header-size, block-size, or alignment-declaration relationship. One fixed item and
    `sizeof(VpkWrapperEnvelopeDescriptor)` logical bytes are charged after the complete input;
    caller limits may only tighten the fixed ceilings. Scratch, strings, and nesting are zero. The
    borrowed remainder and payload are uninspected and never retained. Generated fixtures cover
    size and alignment boundaries, raw-signature direction, every signature byte, the observed
    word, opaque-field preservation, payload independence, ownership, determinism, typed path-free
    errors, exact and one-below caller budgets, unraiseable hard limits, and zero-resource budgets.
    No codec, ADPCM, rate, channels, audio or music role, seek table, streaming, playback, storage
    geometry, runtime, or emulator semantics are assigned. Only tracked aggregate evidence and
    project-generated fixtures were used; no private or owner file, proprietary input, D-drive
    content, disc image, executable, save, memory-card image, savestate, emulator, or PCSX2 runtime
    input was accessed. Post-rebase static validation passed Microsoft 4-space Allman formatting,
    the 211-file dependency gate, all 246 tooling tests, Python compile-all, JSON and JSONL parsing,
    diff checks, and the public-tree gate over 317 staged indexed text blobs. The focused MSVC Debug
    and Release targets built with zero warnings or errors; both direct executables returned zero,
    and focused CTest passed 1/1 in each configuration. The runtime-OFF full MSVC Debug integration
    tree built with zero warnings or errors, and full Debug CTest passed 40/40. Rebase, one signed
    commit, and DCO are complete; publication, owner-corpus validation, runtime integration, and
    exact-main validation remain deliberately unclaimed.
78. E-0096 adds explicit session-only active-profile selection to the synthetic native Profiles
    screen without moving persistence ownership. `NativePersistence` remains the sole
    `SaveDatabase`, `ProfileCatalog`, and sorted-summary owner. Before SDL startup,
    `MakeFrontEndStartupModel` copies the first three displayed fixed labels and their immutable
    `ProfileId` values into one owned fixed model. The pure `ReduceFrontEnd` function consumes only
    state, logical press edges, and a bounded visible-slot count, then returns owned state plus a
    typed First/Second/Third `SetActiveProfile` command. Previous/next clamp within displayed slots;
    primary wins over simultaneous navigation and publishes the pre-navigation slot. Empty-profile
    or stale out-of-range selection publishes no command, empty navigation is inert, and primary
    retains the established return-to-Main transition. `OmegaApp` revalidates a command against the
    immutable model on its game thread and copies the ID into an optional app-session value. It
    performs no catalog or
    database read/write, creates no profile or default, and defines no persistent active-profile
    policy. The one Profiles texture, one base list, and three marker lists are all built at startup;
    frame-time state only selects fixed draw data and performs no enumeration, allocation,
    rasterization, upload, or I/O. Teardown clears the marker lists before releasing their existing
    texture. Capture bytes remain unchanged: production supplies replay the same bounded startup
    count, replay derives and publishes the same typed command from captured input, and terminal
    frames complete before reduction and cannot select a profile. Synthetic tests cover copied-ID
    lifetime, invalid states and slots, counts zero through
    three plus adversarial counts, every edge combination, primary priority, exact marker lists,
    app-thread selection, unchanged catalog population, capture/replay parity, and terminal
    precedence. The exhaustive reducer checks cover 3,145,728 mode/row/count/edge combinations and
    245,760 valid-mode/row plus byte-slot/count/edge combinations. After rebasing onto exact `main`
    commit `2c5689dbb9d3f670f12cf5b6364f96beb9b748f6`, the `openomega` executable and three focused MSVC
    Debug test targets built with zero warnings or errors. Focused CTest passed 2/2, and the direct
    SDL/GPU app smoke passed with dummy audio. The runtime capture/replay CLI smoke was not rerun in
    this integration-only pass. The previously verified two changed Profiles rasters were
    independently rechecked from exact 36,864-byte RGBA dumps
    using a separate Python FNV-1a implementation, SHA-256, and four-color histograms; the temporary
    dumps and test instrumentation were removed. Static validation passed the 211-file
    native-dependency gate, all 251 tooling tests,
    ledger JSONL parsing, diff checks, and the public-tree gate over 321 indexed text blobs. No
    private or owner data, D-drive content, proprietary input, disc image, proprietary executable,
    save, memory-card image, savestate, emulator, PCSX2 runtime, or runtime network input was
    accessed. No full integration build, Release build, push, or retail-fidelity validation is
    claimed.
79. E-0101 records three bounded passive FNT, GUI, and IE project-defined prefix hypotheses
    introduced by the merged native front-end structural slice. They retain only narrow neutral
    scalars and byte ranges, own no input payload, use fixed project security ceilings, and are
    exercised only with generated fixtures. No tracked evidence records the retail provenance of
    their exact constants. They remain offline scaffolding and establish no font, widget, hierarchy,
    layout, rendering, consumer relationship, retail behavior, or PCSX2 parity.
    E-0102 records the merged native opening-movie media path: bounded MPEG-PS/H.262 inspection and
    Windows decode, a project-defined provisional 48 kHz stereo PSS PCM compatibility hypothesis,
    allocation-free interval deinterleave,
    a fixed SDL audio ring, device-demand presentation clock, stable GPU texture updates, modal skip
    and fail-open transition, and containment before resource release. It remains one narrow Windows
    compatibility path, not a general mixer, full PSS grammar, perceptual-sync proof, frame-exact
    retail timing claim, or non-Windows end-to-end playback claim. Proprietary inputs and private
    validation artifacts remain outside version control.
80. E-0103 originally added a separate project-owned cancel edge to the native front end. Keyboard
    Backspace and gamepad East publish logical action 7; Escape and gamepad Back remain global quit
    controls. Cancel is inert on Main and returns Profiles, DiagnosticPlay, Controls, and
    AssetTopology to their matching Main rows without publishing a profile command. It has priority
    over simultaneous primary and navigation edges. Live capture and replay route the same action,
    while terminal input continues to resolve before front-end reduction. The host binding table is
    19 physical bindings over seven logical actions at that slice. Exhaustive generated reducer
    coverage,
    focused replay tests, and the direct SDL/GPU capture smoke exercise the slice. This is
    project-authored shell policy and establishes no retail control, menu-graph, timing, or fidelity
    claim; private and proprietary inputs were not used.
81. E-0104 adds a friend-private generated `OpeningMoviePlayback` seam and an opt-in
    `omega_app_opening_movie_smoke` without widening the production creation API. Supplying both an
    external path and injected playback fails categorically before SDL startup. Generated scenarios
    cover natural EOS into Main, a fresh next-frame Down edge selecting Profiles, and primary skip at
    zero, two, and five player advances. Mid/late cases feed one 256-frame silent stereo PCM block
    through the actual SDL audio service; the presentation run-loop scenarios traverse the real app,
    SDL event, GPU host, boot, scheduler-gating, and front-end paths. Assertions cover zero
    simulation, exact playback and
    texture release, cleared draw/audio state, and categorical redaction of a hostile path-bearing
    player error. No owner stream or private input was used. The smoke bypasses production stream
    parsing, H.262/PSS decode, and Media Foundation lifetime, and therefore proves no real decoder
    teardown, finite-source PCM or hardware-backlog drain, perceptual synchronization, retail timing,
    or repeated owner-run stability.
82. E-0105 corrects the passive SKA descriptor's extent-classification boundary without widening
    the confirmed corpus or assigning payload meaning. After the existing caller-budget, complete
    112-byte header, version-3, observed-word/range/pair, computed-logical-range, and 16-byte
    physical-length gates pass, `InspectSkaContainer` returns `Exact`, `ZeroPaddedTail`,
    `NonzeroTail`, or `ExceedsInput` as a successful fixed descriptor. With caller budgets
    satisfied, only an input shorter than the fixed header remains `Truncated`; a nonzero tail and
    a computed extent beyond the supplied input are neutral classification results rather than
    malformed or truncated failures. Generated fixtures exercise all four relations, determinism,
    every short-header prefix, aligned short spans, backing-address independence, opaque bytes,
    source lifetime, and limit boundaries. The tracked owner corpus remains 213 candidates:
    158 exact, 55 zero-padded, no observed nonzero-tail or exceeds-input case, and 2,180,832
    aggregate logical bytes. No new owner-corpus run or private input was used, and no animation,
    skeleton, timing, channel, transform, compression, payload, runtime, or retail-behavior
    semantics are established.
83. E-0106 adds the first explicit profile-creation action to the project-owned native shell without
    introducing an automatic default. In the exact empty Profiles state, an enabled Primary edge
    publishes `CreateFirstProfile`, stays in Profiles, and asks `OmegaApp` to create fixed
    project-owned ID `00000000000000000000000000000001` with display name `PROFILE 1`.
    Production samples `system_clock` at that command boundary and supplies bounded UTC
    milliseconds; a friend-only one-shot timestamp seam makes generated validation deterministic.
    `ProfileCatalog::Create` performs the transactional `MustBeAbsent` write. Every allocation,
    catalog check, model projection, rasterization, texture upload, and draw-list creation occurs
    before that durable mutation: empty and one-profile presentations are both preloaded, and
    success is followed only by a no-throw whole-presentation swap plus fixed model state. The
    active profile remains unset; only a later released-and-pressed Primary edge publishes the
    ordinary First-slot selection. Fresh replay receives the original total and visible counts,
    models the successful logical zero-to-one transition once, and touches no persistence, profile
    identifier, clock, renderer, or GPU resource. Reopening native persistence observes the created
    record, while a four-slot texture-pool fixture rejects startup during alternate-presentation
    preflight and leaves the catalog empty. Serialized full MSVC Debug and Release builds completed
    with zero warnings or errors; Debug CTest passed 63/63 and Release CTest passed 64/64 including
    the package contract; direct Debug and Release `omega_app_capture_smoke`, focused front-end and
    replay tests, and ten isolated Release `openomega --frames=2` runs passed. This confirms only
    project-owned native profile-shell behavior. It assigns no retail or PS2 profile, save,
    campaign, checkpoint, memory-card, savestate, emulator,
    or behavioral-parity semantics, and no proprietary or owner input was used.
84. E-0107 makes the existing synthetic diagnostic actor visible without introducing a retail
    actor or scene model. `PlanProjectDiagnosticActorMarkerDestination` is a total
    `constexpr`/`noexcept` map from an owned `Position3` copy to one half-open normalized-Q16
    rectangle. It uses center 32,768, a fixed 2,048 by 2,048 marker, and a 1,024 step; X increases
    right, Z increases up, Y is ignored, and X/Z clamp independently to `[-31, 31]` before multiply
    or Z reversal. The origin rectangle is `{31744,31744,33792,33792}`. Startup creates one mandatory
    generated 1x1 opaque RGBA8 `{255,64,224,255}` marker texture after the topology texture and
    before the optional transfer texture. It adds exactly one pool slot and four logical resident
    bytes. `OmegaApp` owns the marker handle and a fixed CPU base-plus-marker draw list, refreshes
    only that draw-list value from the post-simulation position before packet construction, and
    returns it only for `DiagnosticPlay`; no frame-time GPU resource mutation occurs. Missing
    position or draw-list construction fails the run operationally. Teardown clears the list before
    releasing its texture. `RunReplaySession` exposes the same destination as a derived optional
    observer over its existing position, retaining no marker state and changing no trace byte or
    schema. Capture/replay comparison therefore stays in normalized Q16 rather than physical pixels.
    This is project-authored diagnostic policy only. It assigns no retail actor/player, coordinate
    axes or units, camera, transform, level placement, collision, visibility, animation, or
    framebuffer semantics and claims no owner-corpus, PCSX2, physical-pixel, or behavioral
    equivalence. The implementation and generated fixtures use no proprietary or owner input.
    Tooling 340/340, Python compile-all, the 261-file native-dependency gate, the 438-blob staged
    public-tree gate, the 107-record ledger gate, diff checks, and independent static reviews passed.
    Local serialized C++ build/test was not attempted because the RAM preflight reported critical
    kernel-pool pressure; publication CI and exact-main results remain unclaimed.
85. E-0108 introduces one pure project-owned profile-gated startup policy without adding an
    automatic create or select path. `PlanProjectFrontEndStartupState` is
    `constexpr`/`noexcept`: a bounded internally consistent nonempty snapshot, or exact empty
    snapshot with `can_create_first_profile`, returns `Profiles / Profiles / First`. A malformed or
    out-of-bounds pair, including zero profiles without that capability, returns the established
    `Main / StartDiagnostic / First` state. Planning performs no command publication, allocation,
    persistence, identity, GPU, or platform work. `OmegaApp` and production fresh replay supply
    their already-owned counts and explicit capability to the same planner. Creation remains the
    E-0106 explicit action and selection remains the separate E-0096 explicit action.
    Generated acceptance fixtures compose natural movie completion and Primary skip with
    `movie -> Profiles -> explicit create -> release -> explicit select -> Main`. The skip press is
    swallowed and must be released before a distinct create press; every front-end frame remains
    modal. A generated bounded playback failure also fails open to Profiles without profile or
    durable-catalog mutation. No GPU resource is added. Tested `NoContent` no-opening-movie totals
    remain 8 slots / 233,476 logical bytes for an empty catalog and 6 / 159,748 for a nonempty
    catalog. The generated `NoContent` 2x2 movie fixture coexists at 9 / 233,492 and transition
    releases exactly one slot / 16 bytes. Tooling passed 340/340, Python compile-all passed, the
    native-dependency gate checked 261 files, the staged public-tree gate checked 438 indexed text
    blobs, the ledger gates checked 108 unique records, diff checks passed, and independent static
    audits found no blocker. Local C++ compilation and execution were not attempted because the host
    remains under critical kernel-pool pressure; publication CI and exact-main validation remain
    pending and unclaimed. This is native shell composition only, not retail
    startup, menu, profile, save, active-profile persistence, campaign, checkpoint, PS2,
    memory-card, savestate, emulator, proprietary-input, or behavioral-parity evidence. No private
    or proprietary input was accessed for this slice.
86. E-0109 adds one project-owned durable active-profile confirmation boundary without making it an
    automatic startup selection. `NativePersistence` owns canonical key `profiles/active`, record
    schema 1, and an exact 32-byte value: ASCII `OOACTPRF`, little-endian payload version 1, zero
    flags, a zero reserved word, and the raw 16-byte `ProfileId`. Production app storage uses a
    1,025-record ceiling, sufficient for the bounded 1,024-profile startup model plus this pointer
    when no other record consumes capacity; it is not an enforced namespace reservation. Bootstrap
    rejects malformed length/magic/scalars, unsupported record or payload versions, and a stale ID
    absent from the validated catalog through the typed `persisted-active-profile` category. The
    existing Profiles Primary command is the explicit confirmation edge. It revalidates the profile
    and atomically commits the pointer before the projected front-end state or app-session active ID
    is published. A same-ID reconfirm checks the current pointer/revision and performs no write.
    Missing-profile, conflict, capacity, storage, and allocation failures retain the prior Profiles
    state, exact database totals, session value, and GPU snapshot. Reopen validates and exposes the
    durable pointer, but the next app still begins `Profiles / Profiles / First` with session active
    unset until a new explicit Primary edge. Generated acceptance fixes one 41-byte profile value at
    generation 1 and two records / 73 logical value bytes after the 32-byte pointer commit at
    generation 2; same-ID reconfirm preserves those totals. Capture/replay schema is unchanged,
    replay remains persistence-free, and no GPU resource is added. A non-installed test-only writer
    prepares that deterministic state for the direct process and Windows portable-package
    contracts. Each launches the real shell twice at zero frames, requires one profile and empty
    stderr, and proves that native-save bytes plus adjacent test/package trees are unchanged. The
    package's exact install/archive allowlists exclude the helper and save state. Static validation
    passed all 340 tooling tests, Python compile-all, the 262-file native dependency gate, both
    109-record ledger gates, the 439-blob staged public-tree gate, diff checks, and independent
    core/package reviews. Local C++ compilation/execution and publication CI remain pending.
    This establishes only project-owned native confirmation policy. It assigns no retail or PS2
    save, menu, profile, campaign, checkpoint, memory-card, guest-RAM, savestate, emulator,
    proprietary-input, owner-corpus, or behavioral-parity semantics, and no owner input was used.
87. E-0111 reconciles the project diagnostic checkpoint with the confirmed-profile gate. Production
    startup calls `ProfileCatalog::ListBounded` with the shared 1,024-profile front-end maximum;
    direct markers spend budget before parse, while checkpoint and non-marker child records do not.
    The app database ceiling is now 2,049 records, enough for 1,024 profile markers, one independent
    diagnostic marker per profile, and `profiles/active` when unrelated records have not consumed
    capacity. `FrontEndCapabilities` has three independent booleans: creation support, diagnostic
    start support, and the optional active-profile requirement. Closed support or an unresolved
    required confirmation leaves Main/Start Diagnostic inert and publishes no command. Production
    derives authorization from `ActiveProfileIsConfirmed()` against the bounded model, publishes
    typed `StartDiagnosticCampaign`, applies `PrepareDiagnosticCampaignStart`, then publishes
    DiagnosticPlay and simulates. A support-open composition without the requirement is the explicit
    synthetic persistence-free path. Replay uses an identity-free confirmation mirror and may
    publish the typed command, but never reads or writes persistence.

    The canonical schema-1 record is
    `profiles/<id>/campaigns/diagnostic/checkpoint`. Its exact 32 bytes are ASCII `OODIAGCP`,
    little-endian payload version 1, zero flags and reserved word, and the raw 16-byte `ProfileId`.
    Preparation requires the same confirmed durable ID and observed active-pointer revision,
    revalidates profile existence, and treats an exact marker as a no-write success. Bootstrap
    rejects malformed keys/values, mismatches, and orphan markers through one sanitized category.
    Generated reducer, replay, live capture, and opening-movie fixtures cover inert, success,
    rollback, idempotence, and bounded-startup cases. Successful storage reaches generation 3,
    three records, and 105 logical bytes. Static validation covers 361 tooling tests and 111 ledger
    records. No local C++ build or executable test was attempted under the host RAM STOP condition;
    remote compilation/execution and exact-main validation remain pending. No private, owner,
    proprietary, D-drive, emulator, or PCSX2 input was accessed. This is not a retail/PS2 campaign,
    save, checkpoint, gameplay, continuation, world-state, memory-card, emulator, or parity claim.
88. E-0112 completes one project-owned native bootstrap from profile confirmation through character
    creation/selection and a BriefingRoom/mission-selection surface into DiagnosticPlay.
    `CharacterCatalog` owns profile-scoped metadata beneath
    `profiles/<profile-id>/characters/<character-id>/metadata`; every operation validates the parent
    profile and bounded listing spends its marker budget before parsing. Production profile
    confirmation prepares a bounded Characters model and GPU card before publishing the selected
    profile. Exact empty state permits one fixed `DIAGNOSTIC CHARACTER` creation without implicit
    selection. A later Primary confirms the chosen character with the schema-1 48-byte `OOACTCHR`
    pointer and opens BriefingRoom. Profile switching atomically updates `profiles/active` and
    invalidates
    `profiles/active-character`, including an absence precondition that rejects an interfering raw
    pointer rather than leaving cross-profile state.

    Mission activation from BriefingRoom requires both per-launch confirmations, revalidates both
    pointer revisions and catalog records, and writes or reuses the schema-1 48-byte `OOGAMECP`
    marker at the canonical character-owned diagnostic-session key before DiagnosticPlay state
    publication or simulation. Cancel returns BriefingRoom to Characters, while the DiagnosticPlay
    menu edge returns to BriefingRoom. Reopen validates
    all four identities/records but activates neither session value automatically. Generated tests
    cover catalog boundaries, pure creation/selection/briefing reduction, interference, corruption,
    profile switching, durable reopen, and idempotent session preparation. A separate owner-only
    manual run
    traversed create, select, start, close, reopen, reselect, and restart into the existing MINSK
    diagnostic topology and actor marker; proprietary inputs and observations remained outside Git.
    Keyboard/mouse operation requires no controller: W/A/S/D and arrows navigate/move;
    Return, keypad Enter, and F1 select; Space/left mouse select or fire; Escape/Backspace cancel;
    T/held right mouse target in play, with right mouse acting as menu back; and F10 quits. The 26
    physical bindings cover nine logical actions; `--set=input.gamepad_enabled=true` explicitly
    opts into gamepad aliases, which are disabled by default. The
    briefing card selects only the startup-bound diagnostic content. This is not retail character
    customization, appearance, loadout, combat, campaign, mission catalog, scene, checkpoint,
    world-state, save, or behavioral parity.

89. E-0113 adds one bounded project-passive coverage command for the existing FNT, GUI, and IE
    prefix/envelope descriptors. `omega_tool frontend-envelope-coverage-verify-tree <root>` performs
    identity-guarded traversal, a complete discovery read with SHA-256 per 64 KiB HOG chunk, and
    parser reads through one verified 64 KiB cache. The retained 32-byte digest payload is capped at
    exactly 8 MiB; top-level sizes and chunk-rounded nested spans bound parser raw reads while
    admitting padded nested archives. Links/reparse points, identity changes, and parser-consumed
    chunk mismatches fail closed; loose candidates are ignored, and nested `.hog` members are
    followed case-insensitively to depth 32. Its deterministic schema-version-1 JSON retains only
    per-family candidate, acceptance, and
    typed-rejection totals; it is distinct from E-0110 topology schema version 3, where `.fnt`
    remains `other`. Infrastructure failures discard partial observations and emit a zero report
    plus one fixed path-free category. Generated fixtures exercise digest answers and budgets, cache
    reuse, nested exact/padded HOGs, typed rejection counts, privacy equivalence, unsafe entries, and
    replacement/mutation races. The unkeyed digests are consistency pins, not source authentication,
    provenance, or an atomic filesystem snapshot. No owner-corpus run is recorded. This is not retail
    validity, semantic decoding, font/widget/layout/binding/rendering evidence, a retail menu
    reconstruction, or PCSX2 parity.
90. E-0114 adds the explicit `--opening-movie-member=NAME` launch route without selecting or
    guessing an automatic intro. The option is mutually exclusive with `--opening-movie`, and both
    selectors remain isolated from probe, capture, and replay. `GameDataService::Open` optionally
    indexes and mounts fixed `ZMEDIA/ZMOVIES.HOG` without loading its multi-gigabyte payload;
    `LoadOpeningMovieSource` routes one explicit normalized member through a one-component
    `SourceLocator`, preflights its indexed range, and reads only that payload under the existing
    512 MiB ceiling. The returned `OpeningMovieSource` owns no path or member identity, is
    move-constructible but not copyable or move-assignable, and is consumed by the existing player.
    Missing, malformed, oversized, unreadable, and decoder-rejected sources leave the native app on
    the persistence-derived Profiles surface and emit only fixed categories. Generated fixtures
    cover mixed-case exact lookup, missing member, absent/malformed archive, a sparse 512 MiB plus
    one byte member rejected before payload allocation, path/owned-source parser rejection parity,
    and owned-source creation failure with no movie resource or durable profile mutation. No
    private input, owner data, member name, path, archive payload, emulator, or PCSX2 runtime was
    accessed. Automatic launch-member selection remains blocked on private owner-side observation.

## Disc observations

- The root contains `SYSTEM.CNF`, `SCUS_972.64`, `OVL_DNAS.BIN`, `SFO_GAME.INI`, and PS2
  networking/USB IRX modules.
- `GAMEDATA/` is organized by level (`BELARUS1`, `BELARUS2`, `CHECHNYA`, `ITALY`,
  `KYRGSTAN`, `LORELEI`, `MINSK`, and others).
- Repeated level payloads include `DATA.HOG`, `DATA.POP`, `OBJECTS.HOG`, `SCRIPTS.HOG`,
  `TEX.HOG`, `MAPVUM.HOG`, `SND.HOG`, and `SNDVAG.HOG`.
- Static analysis confirms attached `-lMINSK` syntax and the MINSK table entry. The independent
  `-x` startup mode changes splash and one construction path; it does not select the level.
- The ISO contains 28,672 bytes after the ISO9660 physical end. Preserve the original image
  for LBA and tail analysis; the extracted tree is not a bit-perfect substitute.
- HOG files begin with five little-endian 32-bit words, followed by `count + 1` payload
  offsets, a NUL-delimited ASCII filename table, alignment padding, and concatenated payloads.
  The first word varies and its checksum/tag semantics remain unknown.
- `MINSK/SCRIPTS.HOG` contains six modules: `INIT.SO`, `MUSIC.SO`, `OBJECTIVES.SO`,
  `PRAGUE.SO`, `UTILS.SO`, and `VOICE.SO`.

## Next focused pass

1. Preserve the merged E-0112 profile -> character -> BriefingRoom/mission selector -> session
   route while replacing only independently evidenced pieces of the current diagnostic
   topology/marker view with native level, actor, camera, and control behavior.
   Keep the project schemas explicit, transactional, and independent of PS2 save representation;
   do not infer retail customization, mission, world, or save behavior from the bootstrap itself.
2. Run E-0113's fixed-schema coverage command privately only when owner-input access is explicitly
   authorized. Review and retain only the aggregate; acceptance measures the current project-defined
   descriptor boundary and cannot promote an opaque payload/root to a semantic IR. Require a
   falsifiable deeper grammar plus independent consumer evidence before adding UI/font fields.
3. Treat E-0099 as runnable-tool and configuration-initialization readiness only. Before any new
   observation, prepare a fresh neutral-menu savestate under the enforced modes and run the private
   producer's synthetic contract and security checks outside every OpenOmega worktree. Then collect
   the first ten-run `omega-frontend-trace-v1` matrix with private sites and inputs, accept only
   validator-approved canonical output, and keep all parts, configuration, and raw observations
   private. Use the accepted deterministic VUM trace only as a separate structural baseline. Collect
   additional bounded pairs through controlled comparisons that change one research condition at a
   time, require strict validation and byte-identical repeats, and compare only sanitized relative
   ranges and counts. Keep sites anonymous and bounds private. Promote no relationship without
   cross-capture stability plus independent corroboration, and infer no geometry, topology, vertex,
   material, packet, draw, placement, visibility, or gameplay semantics from the current header-only
   aggregate rows or the absence of VIF1 chunks. A zero VIF1 count does not rule out copied buffers
   or consumption outside the bounded observation window.
4. Use E-0041's ineligible partition only to prioritize controlled observations of retail name
   lookup and MTRL-record consumption. Test one-pass extension removal, basename/stem/suffix, or
   other alias behavior as separate bounded experiments because E-0041 excludes them. Do not connect
   `MaterialCatalogIR` to `LevelTextureStore` until lookup behavior and material consumption are
   independently observed and corroborated.
   E-0042 now supplies the separate offline one-pass extension experiment; its positive lexical
   candidates still do not observe lookup, extension elision, or MTRL consumption. Keep basename,
   stem, substring, repeated-extension, suffix-family, and other alias hypotheses separate.
   E-0043's `AssetService` accepts only an already-issued `LevelTextureHandle`; it does not change
   this research boundary or consume either lexical experiment.
   E-0047 now applies explicit source-crop, fit, and filter policy to a frame-packet draw list that
   still references only the existing project-generated diagnostic texture. It does not connect an
   asset, decoded texture storage, catalog name, material record, locator, cell, or mesh to a draw
   command.
5. Validate the TDX scorer's favored direct-family nibble and palette candidates through an
   independent behavioral oracle; separately resolve transfer-`0x00` swizzle and channel expansion
   before producing display-ready pixels or GPU uploads.
6. Continue POP beyond the now-native guarded hypothesis envelope only through independent evidence.
   Test record-internal invariants and controlled behavioral consumption before promoting any literal
   to a boundary or any observed word/stride to count or record semantics; independently connect
   consumed fields to placement or visibility behavior. Passive-descriptor acceptance is a
   conformity check, not semantic corroboration.
7. Capture PS Rewired network behavior separately before designing any replacement service.
8. Run the synthetically verified size-only HOG-member collector privately for `.gui/.fnt/.ie`,
   review only its fixed-schema aggregate, and keep the semantic GUI-envelope gate closed unless a
   separate falsifiable grammar plus consumer evidence emerges.

## Installed research tools

- PCSX2 source/debug build under `third_party/pcsx2`.
- IDA 9.1 with MIPS processor support (private local installation).
- Ghidra 12.1.2 (private local installation).
- radare2 (private local installation).

## Safety rules

- Never commit anything under `private/`, `runtime/`, `third_party/`, or `downloads/`.
- Publish no firmware, executable, archive, asset, save-state, or decrypted proprietary data.
- Keep claims tied to hashes, logs, captures, and reproducible scripts.

## Front-end asset reconnaissance (branch `claude/frontend-asset-decoding`, 2026-07-20)

Historical E-0095 outcomes (Python and documentation only; no C++ decoder existed in that slice).
E-0101 later supersedes only the implementation-status statements with three narrow passive
project-defined hypotheses; it does not establish their retail provenance or add semantic front-end
IR.

- **`.gui`/`.ie` topology vocabulary (schema_version 3).**
  `tools/measure_frontend_hog_topology.py` now gives both suffixes neutral frozen public aggregate
  categories and includes `.gui+.ie` in the fixed sibling-pair key set; `.fnt` stays in `other`.
  Labels and pair counts assert no menu role, layout, lookup, timing, render, or binding semantics.
  Output remains fixed-schema aggregate, deterministic, and path-free; caller `ScanLimits` may only
  tighten fixed hard ceilings. Synthetic schema-version-3 coverage verifies nested pairing,
  cross-archive isolation, deterministic output, and the fixed path-free failure document. No
  owner-corpus topology result is tracked or claimed.
- **Front-end evidence audit** — `analysis/formats/FRONTEND-EVIDENCE-AUDIT.md`. A four-tier table
  (confirmed / aggregate-only / hypothesis / missing) for `.gui`/`.fnt`/`.ie` and front-end
  containers, derived only from tracked files. Key confirmed facts: these are HOG member suffixes,
  not standalone disc files; recursive occurrence counts 77/3/79 and top-level 21/3/23; no format
  handler, ledger entry, or loader trace assigns them any semantics.
- **Decoder-coverage matrix** — `analysis/formats/DECODER-COVERAGE.md`. Every observed format family
  classified (canonical decoder / structural envelope only / passive descriptor only / aggregate
  scanner only / unknown) with a tracked-source citation, CMake/test registration cross-checked, and
  a ranked privacy-safe next-evidence queue. `.PF`, `.TM2`, and `.tbl` are kept explicitly unknown.

Remaining limitations (deliberately unclaimed):

- **Semantic GUI-envelope tool not built.** At E-0095 the tracked tree recorded only existence and
  occurrence counts, so `measure_frontend_gui_envelopes.py` was intentionally not written. E-0097
  later added a size-only collector, and E-0101 added three generated-fixture-tested passive prefix
  hypotheses. Their exact constants lack tracked retail provenance, their opaque payload/root regions
  remain unparsed, no owner-corpus result is tracked, and the semantic Lane C gate remains **NO**
  without a falsifiable deeper grammar plus consumer evidence.
- No native semantic `GuiEnvelopeIR` or font/UI decoder; no retail menu role, lookup, field meaning,
  layout, state, timing, rendering, or audio semantics for `.gui`/`.fnt`/`.ie`; no owner-corpus,
  behavioral-oracle, runtime, packaged-host, or PCSX2-equivalence validation.
- The AI brief's hot-file list cites three headers that do not exist in the tree
  (`native/include/omega/asset/decode_result.h`, `decode_test_hooks.h`,
  `native/include/omega/retail/tdx_decoder.h`); the real contracts live in
  `native/include/omega/asset/decode.h` and `tdx_texture_storage_decoder.h`. Worth correcting the
  brief before the next pass.

## Format-dossier and size-fingerprint integration (E-0097, 2026-07-20)

- `analysis/formats/dossiers/catalog.json` deterministically covers all 47 suffixes in the three
  tracked inventories. It mirrors the authoritative 31-family decoder matrix and keeps 16
  whole-disc-only families in a separate disposition with no invented decoder or system status.
- `tools/measure_member_structural_fingerprint.py` and its generated tests implement the frozen
  size-only contract documented in `analysis/formats/MEMBER-STRUCTURAL-FINGERPRINT.md`: default
  `.gui/.fnt/.ie`, optional allowlisted `.bnk/.gun`, no target payload reads, identity-free output,
  fixed local error vocabulary, and bounded traversal, distinct-size, arithmetic, and output state.
- The collector implementation and tests prove no owner-corpus result. Size GCD is a divisor of
  sizes, not an address-alignment claim, and size regularity alone does not justify an accept/reject
  parser or native descriptor.
- The 47 dossiers retain tracked evidence and explicit nonclaims. The contract test freezes family
  coverage, authoritative status partitions, required evidence sections, resolving links,
  Windows-safe names, tracked catalog sources, and banned privacy constructs.
- Claude provenance is retained through PR #64 commits
  `38b7c0fc856f3c8de0277ce077da3198668ddfc7` and
  `2421adfbe2c710a8fb64d85046075b461e2b8690`; the useful scaffold checklist was consolidated into
  `docs/native-scaffolds/README.md`, while thirteen uncompiled, premature C++ declarations were
  removed.

Still unclaimed: an owner-corpus collector run or output; new format/header/alignment evidence;
native GUI/FNT/IE/BNK/GUN descriptors; retail consumer semantics; runtime integration; or PCSX2
behavioral parity.

## Passive SO module descriptor (E-0098, 2026-07-20)

- `InspectSoModule` now validates the already tracked custom little-endian SO framing through exact
  EOF and returns a move-only owned descriptor with section ranges, counts, neutral record summaries,
  and structural regularity results. It retains no LP string, code-cell value, or opaque payload.
- The fixed 512 KiB input ceiling is a synthetic decoder safety policy, not a wire-format or
  owner-corpus maximum. Caller input, item, output, and string budgets may only tighten it; dynamic
  scratch and nesting are zero.
- Generated tests cover exact and malformed framing, every truncation boundary, hostile counts,
  exact/one-below resource limits, unaligned input, deterministic ownership and moves, zero-length
  absent LP values, all four owned allocation failures, and typed path-free errors.
- The descriptor is offline evidence scaffolding only. It is not canonical script IR, is not
  composed into content, simulation, or `ScriptService`, and never interprets, translates,
  recompiles, dispatches, or executes retail script cells.

Still unclaimed: a private metadata-only native owner-corpus acceptance run, retail opcode/type/event
semantics, runtime consumption, or behavioral parity.

## Native spatial scene application integration (E-0114, 2026-07-21)

- `OmegaApp` builds the bounded project-owned global-coordinate diagnostic `SceneIR` once when
  canonical `LevelContentIR` is present. One aggregate projection preserves decoded inter-cell
  offsets and scale along its selected aggregate axes without assigning retail axis or placement
  meaning; the app transactionally
  uploads its complete mesh set and retains fixed generation-safe mesh and draw-list values for the
  app lifetime.
- Profiles, Characters, BriefingRoom, Controls, AssetTopology, opening-movie, keyboard/mouse, and
  opt-in gamepad behavior are unchanged. Only `DiagnosticPlay` publishes mesh commands. The opaque
  diagnostic base is withheld on that path so the mesh is visible, while the existing actor,
  target, and fire texture cues remain overlays.
- Generated-fixture app coverage proves the real profile -> character -> BriefingRoom -> mission
  activation path submits one indexed triangle only after activation, suppresses it again on return,
  rejects non-finite geometry with a fixed path-free startup error, and explicitly restores zero
  mesh residency before host teardown.

Still unclaimed: retail world placement, camera, visibility, materials, lighting, collision use,
draw order, owner-corpus geometry publication, or PCSX2/native visual parity.

## Project scene camera transform separation (E-0115, 2026-07-21)

- E-0115 supersedes only E-0114's single-camera-matrix and camera-times-instance wording.
  `SceneCameraIR` owns separate identity-default `world_to_view` and `view_to_clip` matrices; they are
  OpenOmega value semantics and do not name or import a retail transform convention.
- The public, reentrant, allocation-free `ComposeObjectToClip` function computes
  `view_to_clip * world_to_view * local_to_world`. It returns a typed `NonFiniteInput` or
  `NonFiniteResult` error, range-checks double accumulators before narrowing to float, and leaves all
  inputs unchanged.
- `OmegaApp` uses that contract before allocating or uploading scene presentation resources and
  preserves its fixed path-free rejection text. Current diagnostic scene builders keep both camera
  stages identity, so existing mesh command order, renderer submission, and pixels are unchanged.
- Project-generated fixtures prove identity defaults, full non-commuting three-stage order, a
  nonidentity homogeneous fourth row, input immutability, non-finite values in every input stage,
  finite-input overflow at both multiplication stages, and rejection before any mesh upload.

Still unclaimed: retail matrix storage or direction, coordinate axes or handedness, view or projection
parameters, camera controls, captured transform import, owner-corpus values, or PCSX2/native parity.

## Simulation-driven indexed diagnostic actor (E-0116, 2026-07-21)

- E-0116 supersedes only the E-0114 wording that kept the actor marker as a texture overlay when a
  nonempty indexed diagnostic scene is resident. Empty scenes retain the full E-0107 texture
  fallback; target and fire cues remain ordered texture overlays in either path.
- `BuildProjectDiagnosticActorMesh` returns one independently owned synthetic triangle with three
  finite positions, three indices, and 48 logical bytes through a non-allocating fixed error channel.
  It publishes no retail geometry, scale, coordinate, material, animation, or asset claim.
- A nonempty scene may own at most 63 environment mesh resources and 63 environment commands because
  the actor reserves the final slot in each 64-entry boundary. Startup composes every transform before
  mutation, uploads environment meshes then actor, retains the scene camera and immutable environment
  draw list, and attempts to release an uploaded prefix in reverse order on any later failure while
  the host remains the final cleanup authority. Tested actor budget failures leave zero residency.
- After all scheduled fixed steps, `OmegaApp` maps the final synthetic X/Z position to a bounded
  project transform, composes it through the retained camera, copies the complete environment command
  prefix byte-for-byte, and appends the actor last in opaque magenta. Publication of the texture
  fallback, scene overlay, and combined mesh list is atomic; movement performs no mesh upload,
  release, asset mutation, or gamepad work.
- Generated tests cover exact 63-plus-actor capacity, actor-stage slot/position/index/logical-byte
  failures with complete rollback, nonidentity camera composition, multi-command prefix stability,
  invalid retained handle/count/camera rejection before rendering, zero-step stability, keyboard and
  mouse movement/target/fire behavior, production actor-first reverse teardown, and zero residual
  residency. The serialized full MSVC Debug build is warning-free; CTest passes 74/74; direct app
  capture and Direct3D12 mesh smoke pass; tooling passes 361/361; Python compile-all, the 290-file
  native dependency gate, both 116-record ledger gates, and the staged 471-blob public-tree gate
  pass. Hosted validation remains pending.

Still unclaimed: retail actor geometry or identity, placement, coordinate axes or units, camera or
projection parameters, materials, animation, collision, owner-corpus results, PCSX2 equivalence, or
visual parity.

## Absolute pointer diagnostic cues (E-0117, 2026-07-21)

- E-0117 adds one optional project-owned absolute pointer sample outside the bounded digital-control
  event stream. SDL motion and button events contribute their finite window-relative `x`/`y`
  coordinates only after the event window resolves and reports positive current logical dimensions.
  Each axis is clamped to the logical window and rounded into inclusive Q16 `[0,65536]`; no physical
  pixel, DPI scale, private coordinate, or device identity is retained.
- The latest valid sample in queue order wins and persists across frames. A non-finite coordinate,
  unknown window, or unusable logical size leaves the previous position and digital accepted/rejected
  counts unchanged. Window focus loss resets held controls and also makes the pointer unavailable.
  Mouse-button coordinates are sampled as well as motion, so LMB/RMB can position their cue without
  requiring an earlier motion event.
- `InputSnapshot` owns the optional position. The bounded in-process `InputTrace` packs that state
  into each frame record, distinguishing unavailable from `{0,0}` and the inclusive maximum, and
  fresh replay reconstructs the exact optional value. Pointer updates neither consume nor bypass the
  independent digital-event budget.
- `OmegaApp` passes the current optional sample to pure target/fire cue planners. The two target bars
  and one fire square follow the clamped pointer center; an unavailable sample uses exact target
  center. LMB remains select/fire, RMB remains target/back, W/A/S/D and arrows remain movement/menu
  navigation, and F10 remains quit. Keyboard/mouse is the complete default path. The SDL gamepad
  subsystem is not initialized unless `--set=input.gamepad_enabled=true` explicitly opts in.
- Project-generated fixtures cover unavailable/edge/persistent/replaced/cleared state, atomic invalid
  samples, digital-budget independence, logical-window resize and clamping, button-only positioning,
  focus clearing, exact trace packing/replay, and deterministic in-bounds cue planning. The serialized
  full MSVC Debug build completed with zero warnings or errors; CTest passed 74/74; the direct real-host
  capture smoke, clean Release app build, isolated owned-input two-frame capture/fresh replay smoke,
  361/361 tooling tests, Python compile-all, the 290-file native dependency gate, both 117-record ledger
  gates, and diff checks passed. Hosted CI, exact-main, retail-fidelity, and visual-parity validation
  remain pending and unclaimed for this dependent slice.

Still unclaimed: retail mouse sensitivity or acceleration, crosshair or cursor artwork, camera or
weapon behavior, projectile, raycast, damage, collision, coordinate-axis parity, owner-corpus values,
PCSX2 equivalence, or visual parity. No proprietary input, captured value, private address, or private
path is recorded by E-0117.

## Diagnostic proximity objective (E-0118, 2026-07-22)

- E-0118 adds an allocation-free `omega_gameplay` reducer over an inclusive signed X/Z volume and an
  owned two-boolean state. It rejects reversed bounds without mutation, ignores Y, classifies each
  observation as outside, entered, inside, or exited, and latches objective completion on the first
  in-volume observation.
- The fixed project zone is X `[3,5]`, Z `[-1,1]`, reachable from the origin with keyboard movement.
  `OmegaApp` evaluates it after every successful fixed simulation step, so a multi-step frame cannot
  skip activation even when its final position has already exited. Menus, zero-step frames, and
  terminal or failed steps do not advance it. State remains launch-local across BriefingRoom returns
  and is not stored in native persistence.
- One project-generated rectangle reuses the existing diagnostic marker texture while the objective
  is armed and disappears after completion. It adds no mesh allocation and leaves actor, target, and
  fire ordering deterministic. Fresh replay enables the same reducer only with diagnostic locomotion
  and exposes an optional owned final state for comparison.
- Project-generated core, replay, and real-host fixtures cover invalid bounds, inclusive faces and
  corners, signed extremes, entry/inside/exit/reentry, monotonic latching, multi-step crossing,
  menu/zero-step/terminal nonmutation, move lifecycle, presentation removal, and replay equality.
  A serialized full MSVC Debug build completed with zero warnings or errors; CTest passed 75/75,
  focused reducer/replay/marker tests passed 3/3, and the direct real-host app-capture smoke passed.
  Hosted CI, exact-main validation, and retail comparison remain pending.

Still unclaimed: retail trigger coordinates, objectives, missions, checkpoints, persistence,
collision response, camera, weapons, damage, AI, owner-corpus values, PCSX2 equivalence, or visual
parity. No proprietary input, captured value, private address, or private path is recorded by E-0118.

## Diagnostic pointer target and fire resolution (E-0119, 2026-07-22)

- E-0119 adds an allocation-free `omega_gameplay` reducer over one inclusive normalized Q16 target.
  It validates the target and optional pointer before forming a successor, acquires only while the
  target action is held with an available in-bounds pointer, treats each enabled fire press as one
  attempt, and monotonically latches completion only for an acquired attempt. Disabled or completed
  state is inert and clears transient acquisition; missing-pointer, untargeted, and outside-target
  attempts miss.
- The fixed project target is `{left 47104, top 30720, right 51200, bottom 34816}`. Proximity
  completion at frame start is the enable input, so a crossing and aimed shot in one multi-step frame
  cannot hit. `OmegaApp` evaluates once per normal input frame, uses both the pre-reduction play
  context and post-reduction simulation gate, and publishes only after every scheduled step succeeds.
  Successful zero-step play frames can accept an edge. The launch-local state survives BriefingRoom
  round trips and is never written to native persistence.
- The completed proximity marker is replaced in that rendered frame by the target marker, which
  reuses the existing texture and disappears on hit. Fallback texture order is base, actor,
  objective-or-target, two targeting bars, then fire. Indexed presentation retains environment and
  actor meshes plus objective-or-target, two bars, and fire overlays. No texture, mesh, input-schema,
  gamepad, or persistence resource was added.
- Fresh replay optionally owns the same state, follows the identical frame-start and menu gates,
  transfers it on move, clears it from inert sources, and exposes an owned copy. Production fresh
  replay enables the reducer from the captured logical fire/target schema and compares its exact
  final state with the live app. One real-host test reconstructs six contiguous exact SDL capture
  frames through the public capture APIs and proves the live crossing, releases, miss, hit, and final
  completion replay identically.
- A serialized full MSVC Debug build completed with zero warnings or errors; CTest passed 76/76;
  focused reducer/replay/marker tests passed 3/3; direct Direct3D12 app-capture and opening-movie
  smokes passed; the isolated production capture/replay CLI smoke passed; tooling passed 361/361;
  Python compile-all passed; the native dependency gate passed 296 files; both ledger gates passed
  119 records; and the staged public-tree gate passed 477 indexed text blobs. Hosted CI, exact-main
  validation, owner-input comparison, retail fidelity, and visual parity remain pending.

This is project-authored normalized 2D diagnostic behavior, not a retail targeting, camera, aim,
weapon, projectile, raycast, damage, health, combat, or AI implementation. Only tracked clean-room
source and project-generated fixtures informed and validated E-0119. A separate private research
inventory supplied no target/fire value or behavior to this slice. No private or owner file,
proprietary byte, captured value, raw address, private path, disc image, executable, save,
memory-card image, savestate, emulator state, or PCSX2 observation is recorded by E-0119.

## Diagnostic mission lifecycle (E-0120, 2026-07-22)

- E-0120 adds an allocation-free, platform-free reducer with the project states `Ready`, `Active`,
  `Succeeded`, and `Failed`. `Deploy` is accepted from every non-active state, requests one gameplay
  reset, and enters `Active`; `Complete` and `Abort` are accepted only while active, latch their
  terminal state, and request an immediate BriefingRoom transition. Invalid states, events, and
  transitions fail before a successor is formed.
- `OmegaApp` applies an accepted BriefingRoom deployment only after the existing profile/character
  and diagnostic-session preparation succeeds. It resets the positioned actor to `{0,0,0}`, clears
  the launch-local proximity and target reducers plus transient target/fire inputs, and then
  publishes `Active`. This supersedes only E-0118/E-0119's open-ended BriefingRoom-retention wording:
  returning to BriefingRoom itself preserves the terminal values, while the next keyboard-select or
  menu-LMB deployment resets them. The deployment edge remains menu context and cannot become a
  same-frame fire attempt.
- A target transition from incomplete to complete emits `Complete`, publishes `Succeeded`, and
  returns the character-enabled route to BriefingRoom in the same rendered frame. An explicit direct
  Primary or Cancel edge from active DiagnosticPlay emits `Abort`, publishes `Failed`, and returns to
  BriefingRoom. Fire and target aliases remain gameplay-only while in DiagnosticPlay.
- `RunReplaySession` optionally owns the same mission state only with its locomotion, target/fire,
  modal-front-end, and diagnostic-start prerequisites. It applies the same deployment reset,
  completion/abort precedence, BriefingRoom publication, move/inert ownership, and fixed failure
  categories. Production fresh replay compares exact final mission, proximity, target, actor-position,
  and front-end values with the live app without adding fields to the capture format.
- The implementation and project-generated reducer, simulation-reset, replay, and real-host fixtures
  are present. A serialized MSVC Debug build of `openomega` plus the focused lifecycle, replay, core,
  and capture targets completed without warnings or errors; focused CTest passed 3/3 and the direct
  real-host app-capture smoke passed. Hosted gates remain pending. Keyboard/mouse remains the complete
  default path, gamepad initialization remains explicit
  opt-in, and no persistence record, asset load, mesh/texture allocation, upload, release, or residency
  policy changes.

This is only a project-owned diagnostic deployment loop. It establishes no retail mission, death,
health, timer, debrief, checkpoint, spawn, campaign, inventory, reward, owner-corpus observation, or
PCSX2 parity. No proprietary input, captured value, private address, or private path is recorded by
E-0120.

## Indexed4 display-candidate projection (E-0121, 2026-07-22)

- E-0121 records the strict Indexed4 TDX display-candidate projection without changing the canonical
  decoder or wiring pixels into startup. `BuildTdxIndexed4CandidateDebugImage` accepts only a direct
  Indexed4/Packed4 shape: one nonzero `Indexed4` texture rectangle, exactly one block, exactly one
  nonzero `Packed4` plane whose rectangle exactly equals the texture rectangle, exactly one present
  palette whose nonzero rectangle exactly covers its owned entries, exactly 16 four-source-slot
  entries, and a packed plane of exactly `(width * height + 1) / 2` bytes.
- The caller must supply all five unresolved policy axes through a non-default-constructible policy:
  two nibble orders, source-order palette lookup only, one of the six mappings of source slots zero
  through two, opaque versus unchanged versus doubled-clamped source-slot-three alpha, and linear
  top-down versus bottom-up whole-row order, for 72 explicit combinations. The slot-zero-through-two
  permutation never affects output slot three.
- When the texel count is odd, exactly one nibble of the final packed byte is never read (the high
  nibble under low-nibble-first and the low nibble under high-nibble-first) and cannot change any
  output byte. Output is an independently owned `width * height * 4`-byte four-slot image that
  survives source mutation and destruction; the borrowed storage is never mutated and repeated
  calls are byte-identical yet separately allocated.
- Twenty-five fixed typed diagnostics carry fixed category text without paths or input-derived
  runtime values. Validation priority is fixed and asserted. Caller budgets may tighten but cannot
  raise the synthetic 8 MiB packed-source-plus-exact-64-byte-palette and 64 MiB output hard maxima,
  and `std::bad_alloc`/`std::length_error` are contained as `allocation-failed`. The utility is
  stateless, reentrant, CPU-only, and performs no I/O, platform, GPU, service, or shared-state work.

The original implementation head `101e2fc` passed the public-tree, Linux, Windows, and Windows
portable-package hosted jobs; the conditional fresh-VM consumer was skipped. A pre-final-restack
warning-free focused MSVC Debug build and direct/CTest execution also passed. On the exact final
base, static validation passed 121 ledger records, 303 native-dependency files, 488 public-tree text
blobs, Python compile-all, 383/383 tooling tests, diff checks, and DCO for both restacked commits. A
fresh serialized MSVC Debug configure/build of the focused target passed with zero compiler warnings
or errors, and both direct and CTest execution passed. Fresh hosted publication and exact-merged-main
validation remain pending.

The projection makes no retail nibble, palette, channel, alpha, row-origin, swizzle, mip, material,
menu, rendering, gameplay, corpus-result, or PCSX2-equivalence claim. Only tracked clean-room source
and project-generated fixtures were used; no private or owner file, proprietary input, D-drive
content, disc image, executable, emulator, or PCSX2 runtime input was accessed.

## Retail root-visual reconnaissance layer (E-0126, 2026-07-22)

- `ComposeRetailRootVisualLayer` is a stateless, synchronous adapter over a borrowed validated
  Title, CreateAgent, or LoadAgent `FrontEndScreenBundle`. It resolves only the visible parentless
  Container root's binding and renders only that visual resource's own static geometry.
- It uses the established binding-times-visual transform, interface-element projection, exact-scope
  optional texture lookup, sampler, screen-space kernel, and ordered CPU raster. It rejects root
  text, actions, animation, invalid geometry, any covered-pixel overlap, incomplete 640-by-448
  coverage, and non-opaque output through typed identity-free failures.
- The owned result is explicitly tagged `RootVisualOwnGeometryOnly`; it carries no retail
  presentation capability. Widget descendants, visual descendants, text interleave, action
  lifecycle, and animation application are deliberately omitted rather than assigned guessed
  behavior.
- Generated tests cover all three supported routes, textured and untextured success, transforms,
  exact texture scope and alpha modes, descendant omission, deterministic owned output, malformed
  geometry, overlap, coverage, opacity, and every exposed limit class. Focused serialized MSVC
  Debug compilation completed without warnings or errors, and both focused CTest targets passed.
- A separate private owner-data smoke produced `IncompleteCoverage` for each of the three configured
  routes. It emitted no frame and no tracked path, member name, hash, payload, or private value. This
  is narrow negative evidence that the root visual alone is insufficient, not a reason to infer
  source-order/DFS traversal or claim a retail menu screenshot.

## Retail presentation-requirement census (E-0127, 2026-07-22)

- `InspectRetailPresentationRequirements` is a stateless, synchronous inspection over a borrowed,
  capability-bearing Title, CreateAgent, or LoadAgent `FrontEndScreenBundle`. It walks the retained
  widget and visual structures only to produce owned anonymous aggregate counts for visual
  geometry, text, unresolved widgets, and unresolved bindings, plus an explicit set of unresolved
  presentation requirements.
- Candidate counts are not an ordered sequence and traversal order is never promoted to draw or
  layer order. The output contains no source view, path, name, string, hash, payload value, pixel,
  rectangle, frame, or retail-presentation capability.
- A separate visual-geometry diagnostic classifies projected coverage only under the
  project-owned canonical scan-conversion kernel. Per-candidate and union results may become
  indeterminate when visibility, binding, transform, projection, geometry, depth, texture, or
  animation facts are unresolved. Even complete project-raster coverage is not retail GS coverage
  and cannot establish opacity, text interleave, ordering, or presentation completeness.
- Caller-tightenable node, depth, candidate, position, animation-track, lookup, identity-work,
  visit, triangle, covered-sample, scratch, and output limits remain beneath fixed hard ceilings.
  Limit and allocation failures are terminal and publish no partial census.
- Generated fixtures exercise all three admitted screen routes, ownership and privacy,
  disjoint/overlapping candidates, nested transforms and parent visibility, text/actions/all
  retained animation families, unresolved bindings, invalid/non-finite geometry, incomplete union,
  and every exposed limit class. Independent review found one boundary-test gap; the corrected tests
  now admit each exact work budget, reject one below it, and reject every hard ceiling plus one.
  Serialized focused MSVC Debug targets completed with zero warnings or errors, focused CTest passed
  3/3, full CTest passed 110/110, tooling passed 395/395, Python compile-all passed, the native
  dependency gate passed 389 files, and both ledger gates passed 127 records. Hosted CI and
  owner-input validation remain pending and unclaimed.

This census establishes no grounded layer order, retail text encoding or layout, text/geometry
interleave, action lifecycle, animation selection or application, retail frame, menu, visual
parity, or PCSX2 equivalence. It is a blocker inventory for further evidence work, not authority to
compose or publish a retail presentation.

## Private PCSX2 producer readiness (E-0099, 2026-07-20)

- A separately maintained local branch based on official PCSX2
  `86d76bbf590566d9ea74d381eeff3acd9856503a` composes the bounded VUM producer
  `13df8ef7cf5dd6e29ba6b7b757c6f5a0cc6521d3`, front-end producer
  `78ea3c8dae99b4e18857046f9042d0601331198a`, and coordinated lifecycle
  `d17a521ca03e4de1f063f704142540da5aaaa343`.
- The combined source prepares both producers before arming, commits them without intervening guest
  execution, aborts both on failure, accepts only the initial configured savestate load, and fails
  closed on a second load or confirmed VM reset. Independent read-only source/API audits approved
  the exact combined tree.
- An isolated one-job Ninja Multi-Config/MSVC RelWithDebInfo `PCSX2` core target completed with exit
  0 and compiled both Omega producer translation units. A separate true Release `pcsx2-qt` target
  completed with exit 0. The resulting executable has SHA-256
  `2D3EAC421BDD1E6C09C8454F574D4AF32AD41F4E51BF87AA254CDAFB93BEA870`; import inspection confirms
  `kddockwidgets-qt6.dll` and release Qt dependencies with no debug-CRT chain, and linked-image
  inspection confirms the producer environment keys and namespaces are embedded.
- From an isolated external data root, `-version` reports `v2.7.485-3-gd17a521ca` before its
  intentional exit 1, while `-datapath -testconfig` exits 0. These checks establish runnable-tool
  and configuration-initialization readiness only; they do not arm or run either producer.
- The custom source, build tree, executable, configuration, and all prospective BIOS, disc,
  savestate, private site, fragment, capture, and report data remain outside OpenOmega version
  control. No BIOS, disc, savestate, private observer site, owner input, producer capture, or public
  report was accessed, generated, or validated in E-0099.

## Front-end phase/draw evidence contract and wire mirror (E-0128, 2026-07-23)

- The corrected evidence contract is `OMEGAFRPHASE0002`. The detailed normalized trace is an
  explicitly selected ignored private output, while the separate default public report contains
  only fixed terminal/completeness/policy categories and eight bounded aggregate counts. Invocation
  forests, sites, event/submission/draw chronology, memberships, frame sequences, capture values,
  and digests never enter the public report.
- The private wire now carries an anonymous site table, `invocation.site`, one fixed lifecycle lane,
  dense global event/submission/final-draw chronology, immutable submission-time invocation context,
  contiguous primitive ranges, exact submitted/skipped draw dispositions, total submission-to-draw
  memberships, terminal failure accounting, commit/abort state, and discovered-versus-retained
  counts. Validation rejects lifecycle crossings/orphans, stack violations, temporal gaps, draws
  before submissions or invocation entry, membership gaps/double claims, and silent complete-capture
  loss.
- A separately selected private site-map binding must match the fragment's runtime-configuration and
  site-map consistency values, and the selected site map itself is hashed and joined before either
  reducer can run. A separately selected private capture-domain manifest requires phase, scene, and
  front-end artifacts to carry one equal capture value; equal dense draw ordinals alone never
  authorize a join. All digests are consistency/deduplication aids only.
- Every input/table/nesting/work/scratch/output capacity is caller-tightenable below an immutable
  ceiling. Path-based repeats must be distinct stored copies, are stream-compared, and only the
  consistency-checked immutable reference snapshot is parsed. Private output is opt-in, is restricted
  to repository-known ignored private roots, and exact exclusive writes never overwrite or unlink a
  failed pathname.
- E-0128 adds a standalone test-only C++ encoder that independently constructs the generated v2
  model as owned bytes and compares it with the exact 495-byte tracked fixture. It has no OpenOmega
  library dependency, exported header, shipping edge, decoder, canonical-IR type, runtime consumer,
  or owner-data integration. A shared ASCII synthetic-contract file makes the magic, header/table
  metadata, fixture size, and all twenty immutable hard limits mechanically comparable from the C++
  and Python tests. CMake registration is present; local C++ compilation and execution remain
  pending until the host preflight permits a serialized build.
- Build-independent validation passed the 55-test focused phase suite, all 450 tooling tests, Python
  compile-all, the 390-file native-dependency gate, both 128-record ledger gates, the 595-blob
  staged public-tree gate, DCO for all 54 branch commits, privacy scans, and diff checks. The required
  preflight remained `STOP` at 4.67 GiB of kernel pool, so no local C++ build was attempted.
- The mirror is an independent implementation check over project-generated bytes, not a producer or
  independent retail evidence. The scene/front-end artifacts and PCSX2 phase producer must still
  implement the shared capture domain and immutable submission context. No `OMEGAFRPHASE0002`
  PCSX2 producer, owner capture, runtime consumer, named phase, grounded layer/text/animation order,
  retail semantic, frame parity, visual parity, or PCSX2 equivalence is claimed.

## Canonical level diagnostic view camera (E-0130, 2026-07-26)

- ADR 0007's `BuildCanonicalLevelScene`/`BuildCanonicalLevelRenderPages` preserve decoded per-cell
  geometry and `SourceCellOrdinal` identity exactly, but both leave every cell and the scene camera
  at the fixed project identity value. `OmegaApp` therefore still builds its only wired scene through
  `BuildGlobalSpatialDiagnosticScene`, which discards per-cell identity by concatenating every
  renderable cell into one flat mesh. The canonical per-cell path had no framing adapter that could
  make its union visible in the established project clip volume without repeating that flattening,
  so it remained unusable for any future per-cell render submission.
- `BuildCanonicalLevelDiagnosticViewCamera` closes that specific gap. It is a stateless, reentrant
  adapter over an unmodified `CanonicalLevelScene`: it validates every cell in source order (a
  noncanonical source ordinal, non-identity canonical placeholder transform, non-finite coordinate,
  incomplete triangle, or out-of-range triangle reference is rejected before any output is
  produced), bounds all inspected positions and triangle indices, measures the position union of
  only the cells that have both positions and complete triangles, and publishes a `SceneCameraIR`
  pair plus the framed cell/position counts and the selected decoded axis order. It reads canonical
  geometry only to frame it; it copies, discards, or reorders no position, triangle index, or ordinal.
- Axis selection reuses the accepted ADR 0005 rule verbatim: the two largest union extents lead, with
  equal extents broken in X, then Y, then Z order, and the remaining axis becomes depth.
  `world_to_view` centres the two leading axes on the union and rebases the remaining axis on its
  minimum; `view_to_clip` applies one uniform scale that fits the larger leading extent into the
  established ten-percent-inset clip span and maps the remaining axis into the same inset depth
  range, falling back to the fixed diagnostic-depth constant when that axis has zero extent. An
  unframed scene (no cell with both positions and complete triangles) publishes the identity camera
  with zero counts rather than inventing an extent. Every intermediate translation and scale is
  checked for finiteness and float representability before publication. The final float matrices
  are composed through the same runtime transform path used downstream, and both fused and
  separately rounded endpoint projections must preserve the intended bounds within a fixed
  clip-space error budget; a precision-losing fit is rejected instead of clipping geometry.
- Generated fixtures cover an empty scene, a triangle-free-only scene, one hand-verified triangle
  (asserting the exact composed `world_to_view`/`view_to_clip` values and the resulting clip-space
  projection of all three vertices), the X-then-Y-then-Z tie-break, a nonzero depth extent, a
  rejected noncanonical source ordinal, non-identity cell transform, non-finite coordinate even in a
  triangle-free cell, incomplete triangle, out-of-range triangle reference, exact and one-below
  triangle-index budgets, tighten-only limit enforcement, an adjacent-float nonzero-origin fit that
  loses its midpoint after matrix composition, and both a non-representable planar scale and a
  non-representable depth scale from a subnormal extent.
- This slice adds no `OmegaApp`, host, or GPU consumer; no page-selection or paging policy; and no
  retail camera, projection, axis meaning, handedness, up direction, field of view, depth range,
  placement, visibility, or world-space claim. It was built entirely from tracked clean-room source
  and project-generated fixtures; no owner or private input was accessed. The 408-file native-
  dependency gate and the 621-blob public-tree gate passed. Local C++ compilation and CTest execution
  remain pending: the machine was under a preflight RAM `CAUTION`/`STOP` for the whole session, so no
  MSVC/CMake/CTest build was attempted, matching the E-0128 precedent for source-reviewed-only work.

Still unclaimed: application wiring, canonical render-page consumption, GPU submission, retail
camera/placement/visibility, or PCSX2 equivalence. The strongest remaining blocker to actually wiring
loaded canonical geometry into a rendered frame is not this camera — it is the missing project-owned
page-selection policy over `CanonicalLevelRenderPages` that ADR 0007 already names as future work, and
which needs no additional owner-side observation to design.

## Developer canonical level viewer, asset-recon vertical slice, provisional decoders, and bounded gameplay core (E-0131, E-0132, 2026-12-16)

- **Canonical level viewer (`E-0131`):** Closes the ADR 0007 / E-0130 page-selection and app-wiring gap
  behind the explicit developer-only CLI flag `--canonical-level-view` (requiring
  `--developer-diagnostics`, failing closed under `RetailRequired`, `--probe-only`, `--capture-run`, or
  missing loaded level content). `omega::runtime::CanonicalLevelViewerModel` composes
  `BuildCanonicalLevelScene`, `BuildCanonicalLevelDiagnosticViewCamera`, and
  `BuildCanonicalLevelRenderPages` across every source-order page of at most 63 meshes without silent
  truncation, carries path-free accounting (`total_source_cells == renderable_cells + non_renderable_cells`),
  and provides bounded diagnostic orbit/pan/zoom/wireframe camera control whose clip depth stays within
  `[0.1, 0.9]`. `OmegaApp` uses transactional page switching (128-slot mesh pool capacity so a target
  page uploads completely before releasing the prior page, rolling back with zero leaks on failure) and
  non-colliding `DiagnosticPlay`-only hotkeys. Verified with synthetic 67-cell (65 renderable + 2 empty
  -> 2 pages: 63 + 2) GPU tests, transactional tight-pool rollback, offscreen `CaptureFrameRgba8`
  readback, `RetailRequired`/menu isolation, and zero-resident teardown.
- **Asset-reconnaissance vertical slice & front-end artifact-set preflight (`E-0131`):** Adds
  `omega::content::RunAssetReconnaissance` / `RunAssetReconnaissanceOnDirectory` registering all 18
  tracked format families (excluding `.pss`/`.pf`/`.tm2` from suffix-wide canonical decoding), all 12
  terminal outcomes, nested HOG traversal, directory cycle detection, post-loop iterator error checks,
  independent `enumerated_nodes == SumOutcomeCounts() + directories_traversed + skipped_by_limit`
  reconciliation, identity-free public JSON reports, opt-in private record sinks, and bounded observer
  drop accounting. Adds `tools/validate_frontend_artifact_set.py` (with 71 tests) for independent
  phase-v2/scene-v1/frontend-trace-v1 preflight validation without inventing an unsupported join.
- **Bounded texture name lookup, provisional retail decoders, free-fly camera, and native simulation
  core (`E-0132`):** Adds caller-policy-explicit lexical texture name lookup to `LevelTextureStore`,
  provisional `omega::retail` `DecodeVumVisualGeometry` and `DecodePopGameObjects` adapters (synced into
  `analysis/formats/DECODER-COVERAGE.md`), pure retail navigation reducer tests, bounded project
  `FreeFlyCamera`, and the project-owned `omega_gameplay` simulation core (`character_controller`,
  `objective_tracker`, `mission_data`, `mission_trigger`, `npc_ai`, `combat`), with `_GAMEPLAY_EDGES`
  extended strictly to `omega_assets` while still rejecting `omega_retail_formats`, `omega_content`, and
  `omega_archive`.
- **Still unclaimed:** Retail camera, placement, visibility, lighting, material/texture binding, retail
  gameplay/AI/combat/objective parity, live production app wiring of `FreeFlyCamera` or the new
  `omega_gameplay` modules, and PCSX2 equivalence remain unclaimed and pending future integration.

## Wave 3 Full-Port Vertical Slices: Depth/Textured 3D GPU, `--3d-sandbox`, Mission Ring, AudioMixer, SDK-1/2/3/7, M6/M7/M8/M10, and Tooling (E-0133, E-0134, E-0135, 2026-12-16)

- **3D GPU Depth Buffer, Textured UV Pipeline & `--3d-sandbox` (`E-0133`):**
  - `SdlGpuHost` now creates a fail-soft 3D depth-stencil target (`D32_FLOAT` -> `D24_UNORM_S8_UINT` ->
    `D16_UNORM`, resize-before-release, stencil load/store ops restricted to stencil formats, `cull_mode = NONE`
    preserved pending winding evidence) and an in-house HLSL/DXIL textured mesh pipeline (`shaders/openomega/`,
    `native/apps/openomega/sdl_shaders/`, portable `tools/compile_shaders.ps1`) with optional per-vertex UVs and
    `RenderMeshDrawCommand::texture`. Verified on live Direct3D12 hardware with near-first/far-second depth
    occlusion and 4-quadrant UV checker readback (`omega_sdl_gpu_mesh_smoke`).
  - `OmegaApp` extracts transactional `AdoptLevelContent(...)`, adds `LogService::WouldWrite`, and wires the
    developer-only `--3d-sandbox` mode (requiring `--developer-diagnostics`, mutually exclusive with
    `RetailRequired`, `--probe-only`, `--capture-run`, and `--canonical-level-view`) composing Z-up
    `ThirdPersonFollow`/`FreeFly` cameras with `CharacterController`, `MissionTrigger`, `ObjectiveTracker`,
    `NpcAi`, and `Combat`, verified live in `omega_3d_sandbox_app_tests` and `openomega.exe`.
  - Adds constrained observed-form `retail_mission_ring` + `analysis/formats/MISSION-RING.md` +
    `tools/measure_mission_ring_state.py`, zero-allocation-on-mix bounded `omega::runtime::AudioMixer` / VAG
    clip bank, and policy-explicit provisional `omega::content::LevelRenderBridge`.
- **SDK-1/2/3/7 Asset Pipeline, `omega_tool` CLIs & RE/Bridge Tooling (`E-0134`):**
  - Adds SDK-1 `AssetImporter` (`ImportAssetBytes` across all 8 canonical semantic decoders while classifying
    envelope/passive families as `InspectionOnlyNotCookable`), SDK-2/3 deterministic `OOCOOK01`
    `CookedAssetContainer` (FIPS 180-4 SHA-256, `ValidateModelIR` parity, pre-validation reserve bounds,
    sibling-temp atomic writes across `SpatialMeshIR`, `MaterialCatalogIR`, `TextureStorageIR`, `MonoPcm16IR`,
    and `ModelIR`), and SDK-7 self-contained GLB/WAV/PNG interchange exporters and validators.
  - Adds verified native/launcher defect fixes, `omega_tool` `asset-recon-tree` / `vum-visual-inspect-file` /
    `pop-objects-inspect-file` CLIs + process contract, clean-room hardened `tools/gs_dump_inspect.py`,
    `tools/analyze_vum_strip_topology.py`, `tools/analyze_vum_batch_pair_alignment.py`, and turnkey
    `tools/pcsx2_resymbol_bridge.py` (`preflight`, `probe-rsp`, `print-launch-plan`).
- **M5/M6/M7/M8/M10 Engine Capabilities & Proof (`E-0135`):**
  - Adds zero-heap fixed-capacity `omega::gameplay::InventoryLoadout`, durable versioned `OOCAMP01`
    `omega::profiles::CampaignProgressStore` over `SaveDatabase`, clean-room M7 `OOMP0001` multiplayer binary
    codec (IEEE 802.3 CRC-32) + transactional `MpLobbySession` (`native/src/multiplayer/` gated in
    `tools/check_native_dependencies.py`), M8 `InputBindingProfile` remapper, and the **M10 retail-independent
    engine proof** (`omega_engine_proof_sample` + `omega_engine_proof_link_contract` verifying link graph
    `{omega_assets, omega_simulation, omega_gameplay, omega_persistence, omega_profiles}` with zero retail,
    content, archive, frontend, SDL, or app-host edges).
- **Independent adversarial review & verification:** All 5 blocking and 6 important findings from the Wave 3
  adversarial review were resolved and re-verified on `ag/omega-integration-20261216`: MSVC Debug `/W4 /WX`
  (569 objects, 0 errors/warnings), 141/141 CTests, 6/6 native GPU smokes, 566/566 Python tests, and all 6
  repository gates pass. Retail visual/audio/gameplay/save/multiplayer/PCSX2 parity remains unclaimed.

## Wave 4 End-to-End Integration: `omega_assetc`, Textured/Cooked `--3d-sandbox`, `CookedAssetCache`, `MpLobbyController`, `AnimationClip`/`SpatialBvh`, ADR 0013 & Release Package Proof (E-0136, E-0137, 2026-12-16)

- **SDK-3/SDK-6/M9 End-to-End Cooked Asset & Sandbox Wiring (`E-0136`):**
  - Adds standalone platform-neutral `omega_assetc` (`cook-tree`, single-read TOCTOU-free `verify-package`,
    staged `export-package` to `.glb`/`.wav`, ancestor-chain symlink/junction checks, `check_native_dependencies.py`
    rule blocking SDL/`openomega`/`omega_retail_formats`, and `omega_assetc_process_contract` CTest).
  - Adds `omega::runtime::CookedAssetCache` (immutable generation snapshots, atomic frame-boundary hot-reload
    with fail-closed rollback, `RetireOldGenerations()`) and `CookedDependencyGraph` (iterative Kahn's algorithm
    with cycle/missing-dep detection).
  - Wires textured UV 3D GPU rendering, `InventoryLoadout` ammo/reload/slot-swap, `DefaultInputBindingProfile`
    action mapping, zero-allocation `AudioMixer` cues (with oversized cooked-clip procedural fallback), and
    retail-free `--cooked-package=PATH` (`OOCOOK01`) boot directly into `OmegaApp --3d-sandbox` via
    `omega_runtime::cooked_sandbox_loader`, syncing `LaunchUsage()` across all process and Windows portable
    package contracts.
- **M4 Animation/BVH, M7 Lobby Controller, PNG Hardening & SDK-0 Docs (`E-0137`):**
  - Adds deterministic `AnimationClip` SLERP/pose-blend evaluation (verified end-to-end through `EvaluatePose`,
    `ComposeSkinningMatrices`, and `SkinVertexPosition`), iterative `SpatialBvh` AABB/raycast broadphase
    (100% agreement vs brute-force over a 1,152-triangle terrain mesh + double-precision wide-triangle math),
    strict PNG validation (consecutive `IDAT`, `CINFO <= 7`, scanline filter bytes `0..4`), transport-agnostic
    `MpLobbyController` bridging `MpMenu` to `MpLobbySession` over a fault-injecting 4-player `SimulatedPacketBus`,
    unmocked binary GS-dump ↔ `measure_mission_ring_state` integration tests, and **ADR 0013** plus synced
    `02-Runtime-Architecture.md`, `03-Milestones.md`, and `07-Engine-and-SDK-Roadmap.md`.
- **Wave 4 review & full Debug + Release verification:** All 3 blocking, 6 important, and 9 nit findings from
  the Wave 4 independent adversarial review were fixed and re-verified on `ag/omega-integration-20261216`:
  MSVC Debug `/W4 /WX` (580 objects, 0 errors/warnings), 146/146 Debug CTests, 6/6 Direct3D12 native GPU
  smokes, MSVC Release x64 shipping+SDK build (0 errors/warnings) + 4/4 Release process/portable-package
  contracts (`openomega_windows_portable_package_contract`, `openomega_process_contract`,
  `omega_assetc_process_contract`, `omega_tool_asset_recon_process_contract`), 569/569 Python tests, and all
  6 repository gates pass. Retail parity remains unclaimed.

## Wave 5 Live Visual Fixes, BVH, Skinned Humanoid, Real UDP Transport, Lock-Free Audio & SDK-6 `OOSCENE1` Authoring (E-0138, E-0139, 2026-12-16)

- **3D Visual Polish, `SpatialBvh`, HUD, Transactional `F5` Hot-Reload & Skinned Actors (`E-0138`):**
  - Suppresses the legacy 2D magenta actor overlay in `--canonical-level-view` and `--3d-sandbox` (preserving
    legacy 2D `DiagnosticPlay`), replaces planar UVs with face-normal box-projected UVs across vertical walls,
    wires `SpatialBvh` collision broadphase + raycast floor spawn + close-wall-safe follow camera pullback,
    renders an in-place updated project-authored 2D HUD strip (`AMMO`, `SLOT`, `CAM`, `OBJ`, `HP`, `NPC`),
    adds single-read transactional `F5` `CookedAssetCache` hot-reload with GPU rollback, and adds fail-soft
    `CampaignProgressStore` objective persistence.
  - Adds reusable `BuildBoxProjectedMeshGeometry`, frustum-cull visibility accounting, and pure RGBA8 HUD
    rendering to `CanonicalLevelViewer`; adds the rigged 11-joint project-authored `AnimatedActorMesh`
    (`Idle`/`Walk` SLERP skinning + pose blending); and adds multi-cell `BuildLevelVisualPreviewBatch` to
    `LevelRenderBridge`.
- **M7 Real UDP Transport, Stealth/Cover/Ballistics, Lock-Free SPSC Audio & SDK-6 Authoring (`E-0139`):**
  - Adds `omega_multiplayer_net` (`MpUdpTransport`, platform-neutral public header enforced in
    `tools/check_native_dependencies.py`, 1,200-byte ceiling, peer-slot reclamation on rejected `Hello`s, live
    `127.0.0.1` loopback tests driving `MpLobbyController`), `omega::gameplay::stealth_cover` (auditory
    detection, directional cover snapping/occlusion, zero-heap 64-slot `BallisticProjectilePool` with swept
    `SpatialBvh` bounces & LOS-occluded splash), lock-free SPSC `AudioMixStream` (20,000-command concurrent
    stress + zero-allocation proof), SDK-6 `OOSCENE1` `ProjectSceneSource` + `omega_assetc cook-scene` +
    original `samples/sdk6/training_courtyard.ooscene` sample, and `tools/launch_openomega_smoke.py`.
- **Wave 5 verification:** All 2 blocking and 5 important review findings fixed and re-verified on
  `ag/omega-integration-20261216`: MSVC Debug `/W4 /WX` (0 errors/warnings), 151/151 Debug CTests, 6/6
  Direct3D12 native GPU smokes, MSVC Release x64 build (0 errors/warnings) + 4/4 Release process/portable
  package contracts, live Release `openomega.exe` visual smoke (`menu`, `sandbox`, `cooked-sandbox` booting
  cooked `training_courtyard.ooscene` 3/3 OK), 575/575 Python tests, and all 6 repo gates pass. Retail parity
  remains unclaimed.

## Wave 6 Skinned Humanoids, Stealth/Ballistics, Real-Time SDL Audio Mix, `MissionGraph`, `omega_mp_node` & Textured GLB (E-0140, E-0141, 2026-12-16)

- **Skinned Humanoids, Stealth Noise/Ballistics, Shaded Viewer HUD, Real-Time Audio Mix & `MissionGraph` (`E-0140`):**
  - Replaces static actor boxes in `OmegaApp --3d-sandbox` with rigged 11-joint `AnimatedActorMesh` player
    and NPC humanoids animated with `Idle`/`Walk` SLERP blending and directional Lambertian 3D shading via
    a 448x32 combined HUD/palette atlas (zero extra GPU texture slots; selects first living NPC so
    neutralizing NPC 0 never freezes living NPC 1), wires `stealth_cover` auditory detection (`SpatialBvh`
    acoustic occlusion) and `'G'`-key arcing throwables in zero-heap `BallisticProjectilePool` (live flight,
    surface bounce, LOS-occluded splash), and upgrades `--canonical-level-view` to Lambertian-shaded
    box-projected UV meshes with an in-place 448x16 HUD banner and `EvaluatePageFrustumVisibility` logging.
  - Wires lock-free SPSC `AudioMixStream` real-time pull playback into `SdlAudioService`
    (`AttachRealtimeMixStream` / `DetachRealtimeMixStream`, resume-before-publish rollback safety,
    pause-before-clear detach, and opening-movie coexistence), adds zero-heap M5/SDK-6
    `MissionGraphRuntime` objective DAG and validated checkpoint capture/restore (rejecting cycles,
    `!required -> required` soft-lock dependencies, and tampered snapshots), and binds expected action
    vectors as locals in `frontend_document_decoder_tests.cpp` to clear GCC `-Wdangling-pointer`.
- **Standalone M7 `omega_mp_node` CLI, SDK-7 Textured GLB Export & Second SDK-6 Sample (`E-0141`):**
  - Adds standalone platform-neutral `omega_mp_node` CLI (`host` / `join` over real OS `127.0.0.1` UDP via
    `MpUdpTransport` + `MpLobbyController`, dedicated `tools/check_native_dependencies.py` rule, hardened
    `ParseStrictU32` and top-level `catch (...)`, and 5-contract multi-process live loopback CTest), adds
    SDK-7 textured UV + embedded PNG glTF 2.0 `.glb` export and bounded validator (`interchange_exporters`,
    rejecting `byteStride` on `INDICES`, non-array resource fields, and out-of-range samplers) plus
    `omega_tool export-ooscene-glb` and `vum-visual-export-glb` CLIs (with `..` rejection and pre-rename
    path verification), adds a second original multi-level SDK-6 scene
    `samples/sdk6/dockyard_infiltration.ooscene` + `omega_sdk6_cook_and_boot_contract`, and synchronizes
    `docs/02-Runtime-Architecture.md`, `docs/03-Milestones.md`, and `docs/07-Engine-and-SDK-Roadmap.md`.
- **Wave 6 verification:** Independent adversarial review closed all 3 blocking, 5 important, and 5 nit
  findings with final `PASS`. Verified on `ag/omega-integration-20261216`: MSVC Debug `/W4 /WX` (0
  errors/warnings), 155/155 Debug CTests, 7/7 Direct3D12 native GPU smoke executables, MSVC Release x64
  shipping+SDK build (0 errors/warnings) + 6/6 Release process/portable package contracts
  (`OpenOmega-0.1.0-windows-x86_64.zip`, 2,369,451 bytes), live Release `openomega.exe` visual smoke
  (`menu`, `sandbox`, `training_courtyard.ooscene`, and `dockyard_infiltration.ooscene`, 4/4 OK), 577/577
  Python tests, and all 6 repository gates pass. Retail parity remains unclaimed.

## Wave 7 Live AudioMixStream, MissionGraph Checkpoints, `OOPOSE01` UDP Replication, `OOSCENE1` v2, Cooked Animation & `omega_assetc` Inspect (E-0142, E-0143, 2026-12-16)

- **Live Hardware Audio, `MissionGraph` `F6`/`F7` Checkpoints, `OOPOSE01` UDP Replication & `--mp-host`/`--mp-join` (`E-0142`):**
  - Wires lock-free SPSC `AudioMixStream` live into `OmegaApp --3d-sandbox` via
    `SdlAudioService::AttachRealtimeMixStream` (pushing real-time gunfire, reload, throwable toss/detonation,
    and objective PCM cues with UAF-safe detach on teardown/re-adoption/reload/rollback), replaces the flat
    sandbox objective tracker with multi-phase `MissionGraphRuntime` + transactional `F6`/`F7` checkpoints
    (stopping active voices and restoring player/NPC animation state cleanly), adds a subtle dark-navy 3D
    atmospheric clear color, and deduplicates `MissionOutcome` / `kMaxMissionObjectives` in `mission_graph.h`.
  - Adds the platform-neutral `OOPOSE01` binary actor-pose codec (`omega_multiplayer`, CRC-32, shortest-arc
    `±pi` yaw interpolation, zero-heap `SandboxPeerPoseHistory`) and live OS `127.0.0.1` UDP `MpSessionRunner`
    (`omega_multiplayer_net`, verified with 1 host + 2 clients plus authenticated cross-slot anti-spoof proofs),
    adds strict `--mp-host[=PORT]` and `--mp-join=HOST:PORT` launch options and contracts, and removes the
    unused `Near()` helper in `animated_actor_mesh_tests.cpp` to clear Linux GCC `-Werror=unused-function`.
- **Cooked Animation Chunks, `OOSCENE1` `cover`/`objective`/`patrol`, `research_facility.ooscene`, `omega_assetc inspect-package` & M10 Expansion (`E-0143`):**
  - Adds `CookedAnimationClipIR` (`CookedChunkKind::AnimationClip = 6`) to `OOCOOK01` `CookedAssetContainer`
    and `CookedAssetCache` (with pre-reserve DoS guards, double-precision unit-quaternion and monotonic
    keyframe checks, and transactional hot-reload rollback), extends `OOSCENE1` `ProjectSceneSource`
    backward-compatibly with `cover`, `objective`, and `patrol` directives plus a third original multi-wing
    scene `samples/sdk6/research_facility.ooscene` (3 scenes verified in `omega_sdk6_cook_and_boot_contract`,
    floor/wall seams verified flush in live D3D12 renders), adds `omega_assetc inspect-package` (explicit
    `AnimationClip` accounting) and `cook-scene --export-glb` (validated textured GLB export + Windows
    case-folded collision guard), expands M10 `omega_engine_proof_sample` across `SpatialBvh`,
    `ModelIR`/`SkeletonIR`/`PoseIR`/`ClipIR`, `MissionGraphRuntime`, and `stealth_cover` (zero retail/SDL
    links), and syncs `docs/02-Runtime-Architecture.md`, `docs/03-Milestones.md`, and
    `docs/07-Engine-and-SDK-Roadmap.md`.
- **Wave 7 verification:** Independent adversarial review returned `PASS` (0 blocking; 1 important and all 5
  nits resolved cleanly). Verified on `ag/omega-integration-20261216`: MSVC Debug `/W4 /WX` (1,024 objects,
  0 errors/warnings), 157/157 Debug CTests, 7/7 Direct3D12 native GPU smoke executables, MSVC Release x64
  shipping+SDK build (0 errors/warnings) + 6/6 Release process/portable package contracts
  (`OpenOmega-0.1.0-windows-x86_64.zip`, 2,386,080 bytes), live Release `openomega.exe` visual smoke across
  all 5 modes/scenes (`menu`, `sandbox`, `training_courtyard.ooscene`, `dockyard_infiltration.ooscene`, and
  `research_facility.ooscene`, 5/5 OK), 577/577 Python tests, and all 6 repository gates pass. Retail parity
  remains unclaimed.

## Wave 8 Live Co-op UDP Multiplayer in `openomega.exe`, Live `InputBindingProfile`, Round-Trip GLB Import & `CookedSceneManifestIR` (E-0144, E-0145, 2026-12-16)

- **Live Co-op UDP Multiplayer in `openomega.exe` & Live Remappable Input (`E-0144`):**
  - Links `omega_multiplayer_net` into `omega_app_core` (`_APP_CORE_EDGES` updated in
    `tools/check_native_dependencies.py`; inbox `WS2_32.dll` allowlisted in
    `cmake/openomega_windows_package_contract.cmake`), forwards `--mp-host` / `--mp-join` from `main.cpp`
    into `OmegaApp::Create`, owns `MpSessionRunner` inside `Sandbox3DState` (clean `Stop()` on teardown,
    re-adoption, reload), publishes local `SandboxActorPoseFrame` on each tick, and renders up to 3
    connected remote co-op peers live in Direct3D 12 as Band-4 Emerald-Green Lambertian-shaded 11-joint
    rigged humanoids via a `448x64` combined HUD/actor atlas (caching unchanged remote peer skin uploads,
    separating Band-3 slate neutralized NPCs from living amber/crimson NPCs, and displaying `MP H:<n>` /
    `MP C:<n>` in the HUD).
  - Adds `--sync-ticks` live multi-process `OOPOSE01` pose replication to `omega_mp_node` (6/6 contracts
    including live 3-process 1 Host + 2 Clients UDP pose sync, rejecting `--ticks` + `--sync-ticks`
    conflict, and aligning standing Z height to `0.9m`), clears the final Linux GCC `-Werror=narrowing`
    `std::byte` ternaries in `omega_app.cpp`, wires `InputBindingProfile` live into `SdlInputService`
    (zero-allocation remapped keyboard/mouse/gamepad routing, `F12` reservation, and `pending_control_reset`
    on mid-session rebind), and adds bounded `<= 8 KiB` single-read/atomic-write `InputBindingProfile` file
    persistence.
- **Round-Trip GLB Importer, `CookedSceneManifestIR` & `omega_tool inspect-ooscene` (`E-0145`):**
  - Adds bounded `ImportSpatialMeshFromGlb` (pre-reserve DoS guards, pretty-printed whitespace-tolerant
    `"version": "2.0"` support, bit-exact flat and textured GLB round-trip parity) in `interchange_exporters`,
    adds `CookedChunkKind::SceneManifest = 7` (`CookedSceneManifestIR` carrying spawn, triggers, covers,
    Kahn-validated objective DAGs, patrols, and waypoints) across `OOCOOK01`, `OOSCENE1`, `CookedAssetCache`,
    `CookedSandboxScene`, and `omega_assetc` (explicit `scene_manifest` counts & wire-byte accounting),
    adds `omega_tool inspect-ooscene`, and syncs `docs/02-Runtime-Architecture.md`, `docs/03-Milestones.md`,
    and `docs/07-Engine-and-SDK-Roadmap.md`.
- **Wave 8 verification:** Independent adversarial review returned `PASS` (0 blocking; 2 important and all 4
  nits resolved cleanly). Verified on `ag/omega-integration-20261216`: MSVC Debug `/W4 /WX` (1,026 objects,
  0 errors/warnings), 157/157 Debug CTests, 7/7 Direct3D12 native GPU smoke executables (including live
  loopback UDP co-op host+client), MSVC Release x64 shipping+SDK build (0 errors/warnings) + 6/6 Release
  process/portable package contracts (`OpenOmega-0.1.0-windows-x86_64.zip`, 2,439,939 bytes), live Release
  2-process `openomega.exe --mp-host` + `omega_mp_node.exe join` D3D12 capture visually confirming `MP H:1`
  and mid-stride emerald co-op partner standing flush on the floor, 577/577 Python tests, and all 6
  repository gates pass. Retail parity remains unclaimed.

## Wave 9 Data-Driven Manifest Boot, Tactical Cover, Closed-Loop `.glb` Cooking, Cooked-Animation Bridge & Resilient Co-op Retry (E-0146, E-0147, 2026-12-16)

- **Live `CookedSceneManifestIR` Sandbox Boot, Tactical Cover, Input Auto-Load & Resilient Co-op (`E-0146`):**
  - Wires `CookedSceneManifestIR` directly into `OmegaApp --3d-sandbox`: boots authored BVH floor-snapped
    spawns, multi-phase `MissionGraphRuntime` DAGs (with deferred trigger latching so early entry never
    soft-locks downstream phases, plus `Survive -> Neutralize` and optional-`Neutralize` handling), up to 4
    floor-snapped multi-waypoint patrolling 11-joint rigged NPCs, 8 triggers, and authored low/high
    `CoverSegment`s with floor-isolated `'C'`-key `EvaluateCoverSnap()`, realistic eye/crouch
    `IsFireBlockedByCover()` occlusion, `CVR` HUD badge, and `F6`/`F7` checkpoint persistence.
  - Hardens `ComputeClippedSandboxFollowEye` with a dual torso+target BVH ray probe so spawns near perimeter
    walls (e.g. `research_facility.ooscene`) pull cleanly inside the room without wall clipping.
  - Adds `--input-profile=PATH` and `--mp-name=NAME` CLI options forwarded through `main.cpp` into
    `OmegaApp::Create*` (auto-loading platform-local/explicit `input_bindings.cfg` fail-soft into
    `SdlInputService`, applying custom host/client multiplayer names with deterministic FNV-1a nonces), and
    adds bounded client `Hello` retry/backoff to `MpSessionRunner` so host and client processes connect
    reliably in any startup order.
- **Closed-Loop `.glb` Cooking, Cooked-Animation Runtime Bridge, M6 `CampaignSummary` & Docs Sync (`E-0147`):**
  - Adds `omega_assetc cook-glb` and `.glb` source discovery in `cook-tree` (completing the closed DCC loop
    `.ooscene -> .glb -> omega_tool validate-glb -> omega_assetc cook-glb -> OOCOOK01 -> openomega.exe`),
    adds `omega_tool validate-glb`, adds bidirectional `ConvertCookedAnimationClipToRuntime` /
    `ConvertRuntimeAnimationClipToCooked` plus `BuildDiagnosticCrouchClip` / `BuildDiagnosticAimClip`
    (verified with bit-identical `OOCOOK01 -> SkinnedMeshFrame` round-trips), adds data-driven
    `CampaignSummary` / `IsMissionUnlocked` / `FormatCampaignBriefLine` in `omega_profiles`, and syncs
    `docs/02-Runtime-Architecture.md`, `docs/03-Milestones.md`, and `docs/07-Engine-and-SDK-Roadmap.md`.
- **Wave 9 verification:** Independent adversarial review closed all 2 blocking, 3 important, and 4 nit
  findings with final `PASS (0 blocking, 0 important, 0 nit)`. Verified on `ag/omega-integration-20261216`:
  MSVC Debug `/W4 /WX` (1,026 objects, 0 errors/warnings), 157/157 Debug CTests, 7/7 Direct3D12 native GPU
  smoke executables, MSVC Release x64 shipping+SDK build (0 errors/warnings) + 6/6 Release process/portable
  package contracts (`OpenOmega-0.1.0-windows-x86_64.zip`, 2,459,775 bytes), live Release `openomega.exe`
  visual smoke across 6 modes/scenes (`menu`, `sandbox`, `training_courtyard`, `dockyard_infiltration`,
  `research_facility`, and `cook-glb` closed loop, 6/6 OK), 577/577 Python tests, and all 6 repository gates
  pass (with PR #122 CI confirmed green across Public-tree, Linux x86-64, Windows x86-64, and Windows
  portable package). Retail parity remains unclaimed.

## Wave 10 Live Tactical Animation Blending, M7 Co-op Event Replication, Briefing/Controls UI, Multi-Primitive Textured GLB Import, M10 External SDK Package & M8 Telemetry/Recovery (E-0148, E-0149, 2026-12-16)

- **Live Tactical Animation Blending, M7 `OOCOOP01` Co-op Event Sync & M6/M8 Briefing/Controls UI (`E-0148`):**
  - Adds `EvaluateAnimatedActorPose` and multi-layer `EvaluateTacticalActorMesh` (`Idle`/`Walk` -> `Crouch` ->
    `Aim`) in `animated_actor_mesh`, wired live into `OmegaApp --3d-sandbox` (cover crouch blend, fire aim
    blend, `F6`/`F7` blend preservation, remote co-op peer stance skinning, and optional `OOCOOK01`
    `CookedAnimationClipIR` overrides with transactional `F5` hot-reload and skeleton-mismatch fallback).
  - Adds the clean-room platform-neutral `OOCOOP01` v1 binary event protocol (`WeaponShot`, `ThrowableToss`,
    `NpcDamaged`, `ObjectiveCompleted`, `CheckpointSynced`, IEEE 802.3 CRC-32, `<= 916` B batches, zero-heap
    `CoopEventJournal` deduplication) and wires `InMatch`-gated live UDP relay, anti-spoofing/disconnected-slot
    replay defense, slot-reuse journal reset, per-peer overflow fairness, and shared objective/checkpoint mask
    convergence into `MpSessionRunner` (`omega_mp_coop_events_tests`, `omega_mp_session_runner_tests`).
  - Adds `BriefingRoomSession` (`CampaignSummary` + prerequisite-gated clean-room scene selector),
    `InteractiveControlsEditor` (conflict-free binding cycling + atomic `input_bindings.cfg` persistence), and
    additive 128x72 Briefing Summary and Interactive Controls cards in `omega_app_core`
    (`omega_briefing_controls_panel_tests`, `omega_front_end_tests`).
- **Multi-Primitive Textured GLB Import, M10 `OpenOmegaSDK` CMake Package & M8 Telemetry/Crash Recovery (`E-0149`):**
  - Extends `interchange_exporters` to merge multi-mesh/multi-primitive `.glb` files, adds pure C++23
    stored-block RGBA8 PNG decoding with aliased-slice deduplication and `ImportTexturedModelFromGlb`, and
    wires textured GLB cooking (`SpatialMesh` + `MaterialCatalog` + `TextureStorage` chunks) into
    `omega_assetc cook-glb` and `cook-tree` (`omega_interchange_exporters_tests`,
    `omega_assetc_process_contract`).
  - Adds `OpenOmegaSDK` CMake install/export rules (`COMPONENT OpenOmegaSDK EXCLUDE_FROM_ALL`, exporting only
    the 5 promoted `OpenOmega::` M10 targets and a verified self-contained header-only allowlist excluding
    `omega_core`-backed and retail headers while keeping the Windows portable package untouched) plus
    out-of-tree `samples/sdk8_external_consumer/` and `omega_sdk_external_consumer_contract` verified in both
    Debug and Release.
  - Adds zero-heap rolling `FrameTimeTracker`, C++23 `noreplace` atomic `CrashRecoverySentinel` (zero-residual
    clean shutdown + `ApplySafeModeDefaults`), and path-sanitized launcher recovery helpers
    (`omega_frame_time_tracker_tests`, `omega_crash_recovery_sentinel_tests`, `omega_launcher_config_tests`).
- **Wave 10 verification:** Two independent read-only adversarial reviews caught and closed all 4 blocking,
  4 important, and 6 nit findings. Verified on `ag/omega-integration-20261216`: MSVC Debug `/W4 /WX` (1,034
  objects, 0 errors/warnings), **162/162 Debug CTests**, **7/7 Direct3D12 native GPU smokes**, GCC 16.1.0
  `-std=c++23 -O2 -Wall -Wextra -Wpedantic -Werror` syntax check (**18/18 files pass**), MSVC Release x64
  shipping+SDK build (1,038 objects, 0 errors/warnings) + **7/7 Release contracts** (including both
  `openomega_windows_portable_package_contract` and Release `omega_sdk_external_consumer_contract`), live
  Release `openomega.exe` D3D12 visual smokes across 5 modes/scenes (`menu`, `sandbox`, `training_courtyard`,
  textured `cook-glb` closed loop, and `research_facility`, **5/5 OK**), **577/577 Python tests**, and all 6
  repository gates pass (with PR #122 CI confirmed **4/4 GREEN** across Public-tree, Linux x86-64, Windows
  x86-64, and Windows portable package). Retail parity remains unclaimed.

## Wave 11 Live Co-op Event Replication, `F3` Telemetry HUD, Live Briefing/Controls & Crash-Recovery Wiring (E-0150, 2026-12-16)

- **Live `OOCOOP01` Co-op Combat/Throwable/Objective Sync, `F3` Telemetry HUD & Live Controls/Briefing (`E-0150`):**
  - Wires live `OOCOOP01` co-op event emission (`WeaponShot`, `ThrowableToss`, `NpcDamaged`,
    `ObjectiveCompleted`, `CheckpointSynced`) and draining/application + fixed-point shared
    `MissionGraphRuntime` objective convergence into `OmegaApp --3d-sandbox`, with strict `owner_id == 1U`
    gating so remote throwable visual proxies never mutate local gameplay stats, trigger stealth noise, or
    echo `ObjectiveCompleted` back over UDP.
  - Wires `FrameTimeTracker` live into `OmegaApp::RunLoop` with `F3` HUD telemetry toggles in both
    `--3d-sandbox` and `--canonical-level-view` formatted strictly within the 448-pixel HUD banner width (with
    cached zero-allocation canonical-viewer rasterization), and wires live `BriefingRoomSession` +
    transactional `InteractiveControlsEditor` (live `SdlInputService` rebind + host-path-free atomic
    `input_bindings.cfg` save) while heap-boxing `AppTelemetryAndPanelState` and `OpeningMovieAudioScratchBuffer`
    to preserve Debug stack headroom across `omega_app_capture_smoke` and `omega_app_opening_movie_smoke`.
  - Adds `--coop-events` fail-closed 3-process `OOCOOP01` replication to `omega_mp_node` (`9/9` contracts
    including host fail-closed verification when a peer omits `--coop-events`).
  - Wires `CrashRecoverySentinel` live into `openomega/main.cpp` (strictly read-only `--frames=0` inspection
    preserving zero-residual portable-package genesis; live `BeginCrashRecoverySession` safe-mode activation +
    RAII `MarkCleanShutdown` cleanup on exit) and `openomega_launcher/launcher_window.cpp` via typed
    `LauncherCrashRecoveryStatus` (zero prose parsing).
- **Wave 11 verification:** Independent adversarial review caught and closed all 3 blocking, 3 important,
  and 3 nit findings plus the Debug stack-overflow regression caught by `omega_app_capture_smoke`. Verified on
  `ag/omega-integration-20261216`: MSVC Debug `/W4 /WX` (1,038 objects, 0 errors/warnings), **162/162 Debug
  CTests**, **7/7 Direct3D12 native GPU smokes**, GCC 16.1.0 `-std=c++23 -O2 -Wall -Wextra -Wpedantic -Werror`
  syntax check (3/3 pass), MSVC Release x64 shipping+SDK build (1,038 objects, 0 errors/warnings) + **7/7
  Release contracts** (`openomega_windows_portable_package_contract`, Release
  `omega_sdk_external_consumer_contract`, `omega_mp_node_process_contract` 9/9, `openomega_process_contract`
  with headless cross-platform crash-recovery checks), live 2-process Release `openomega.exe --mp-host` +
  `omega_mp_node.exe join --coop-events` D3D12 visual capture visually confirming `MP H:1`, emerald co-op ally,
  and live mid-air remotely tossed orange projectile, live Release crash-recovery safe-mode activation +
  zero-residual sentinel deletion verified, **577/577 Python tests**, and all 6 repository gates pass. Retail
  parity remains unclaimed.

## Wave 12 End-to-End ISO9660 Game Asset Loading, Inspection, Cooking & Live Runtime Streaming (E-0151, 2026-12-16)

- **VFS ISO/HOG Enumeration & Streaming, `GameDataService` ISO Loaders, ISO Recon/CLI & Live `OmegaApp` ISO Asset Loading (`E-0151`):**
  - Adds frozen `VirtualFileSystem::ListFileEntries`, `ListFiles`, and `ReadRange` uniformly across directory,
    ISO9660, HOG, and ISO-backed `MountedHogMount` layers with segment-boundary prefix matching, top-mount
    override deduplication, ISO/HOG identity revalidation, post-read mutation buffer zeroing, and OOM containment.
  - Adds five thread-safe `GameDataService` ISO/directory loaders: `ListAvailableLevels`,
    `ListOpeningMovieMembers` (non-materializing over ISO-backed `ZMEDIA/ZMOVIES.HOG`), provisional
    `LoadLevelGameObjects` (gated by `PopTerrainIndex::Parse`), provisional `LoadLevelVisualGeometry` (under
    shared `LevelDecodeBudget`), and canonical `LoadLevelAudioClips` (direct-`.VAG` preflight ceiling,
    `maximum_nesting_depth` + HOG-directory `maximum_items` accounting, `TEX`/`MAPTEX`/`NPCTEX.HOG` skip, and
    `ReadRange`-backed `HogIndex` truncation probing past `max_clips`).
  - Adds `RunAssetReconnaissanceOnVfs` and `RunAssetReconnaissanceOnIso` with depth/node-bounded
    `VfsTreeSource`, integrity-failure classification, and reconciled node-limit truncation; adds
    `omega_tool asset-recon-iso <iso> [--private-jsonl <path>]` (same-file collision guard + atomic JSONL commit)
    and identity-free `omega_tool iso-list-levels <iso>` (allowlist-filtered strictly to tracked public
    `RetailLevelCodes()`).
  - Adds `omega_assetc cook-level <data-root-or-iso> --level <CODE> --output <pkg.oocook> [--max-textures N] [--max-audio N]`
    producing deterministic, synthetic-key `OOCOOK01` packages (`SpatialMesh`, `MaterialCatalog`,
    `TextureStorage`, `MonoPcm16`) with fail-closed `.TDX` validation and directory-descendant overwrite
    protection.
  - Wires fail-soft live ISO/cooked `.TDX` texture expansion (`ExpandTextureStorageToRgba8` under explicit
    caller-named `DiagnosticProjectionPolicy` for `Packed24`/`Indexed8`/`Indexed4` with tight-pool checker
    fallback), shared-budget zero-leak `AudioMixer` + `AudioMixStream` `.VAG` loading, and provisional VUM/POP
    diagnostics into `OmegaApp --3d-sandbox` (including `F5` live reload).
- **Wave 12 verification:** Two independent adversarial reviews caught and closed all 6 blocking, 8 important,
  and 7 nit findings. Verified on `ag/omega-integration-20261216`: MSVC Debug `/W4 /WX` full build (0
  errors/warnings), **162/162 Debug CTests**, **7/7 Direct3D12 native GPU smokes** (including synthetic ISO9660
  `Packed24` + `Indexed8` `.TDX`, `.VAG` audio, VUM/POP diagnostics, tight-pool fallback, and cooked `F5` reload
  in `omega_3d_sandbox_app_tests`), GCC 16.1.0 `-std=c++23 -O2 -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers`
  syntax checks (11/11 modified C++ units pass), MSVC Release x64 build (0 errors/warnings) + **9/9 Release
  shipping/integration/package contracts**, live Release CLI (`iso-list-levels`, `asset-recon-iso`, `cook-level`)
  + live Release `openomega.exe` Direct3D12 visual capture confirming identical 32x32 teal/gold synthetic ISO
  `.TDX` rendering via both direct `--data-root=<iso> --level=MINSK` and `--cooked-package=<oocook>`, **577/577
  Python tests**, and all 7 repository gates pass. Retail parity remains unclaimed.

## Wave 13 PS2 GS `PSMCT32` TDX Unswizzling, All-Cell Batching, Multi-Texture ISO Streaming & VUM Diagnostics (E-0152, 2026-12-16)

- **PS2 GS `PSMCT32` TDX Unswizzling, Reconciled Diagnostic VUM Loader & Full-Level Multi-Texture Streaming (`E-0152`):**
  - Extends `DiagnosticProjectionPolicy` and `LevelRenderBridge::ExpandTextureStorageToRgba8` to support
    `Packed32+Packed32`, `Indexed8+Packed32` (`PSMT8` via `PSMCT32`), and `Indexed4+Packed32` (`PSMT4` via
    `PSMCT32`) using bounded GS page scratch (`<= min(4 MiB, max_output_bytes)`), strict half-zero header
    checks, and explicit caller-named swizzle/channel/alpha policies (`omega_level_render_bridge_tests`).
  - Adds provisional `GameDataService::LoadLevelVisualGeometryDiagnostic` returning exact cell accounting
    (`decoded + unsupported_variant + malformed + limit_skipped == total_manifest_cells`, classifying corrupt
    `Overflow` under `malformed_cells` while failing closed on container corruption; `omega_core_tests`).
  - Wires up to 8 real ISO/cooked `.TDX` textures per level into `OmegaApp --3d-sandbox` (pre-uploading the
    mandatory `448x64` HUD texture before optional level textures so tight GPU byte budgets fail soft cleanly
    and `F5` multi-texture reloads leak zero slots), batches static terrain cells in world space when
    non-empty cell count exceeds 40 (preserving 1:1 uploads for `<= 40` cells while rendering all non-empty
    cells of large multi-cell levels with zero dropped geometry), and performs linear `O(1-cell)` per-cell
    VUM bridge validation (`omega_3d_sandbox_app_tests`).
- **Wave 13 verification:** Independent adversarial review caught and closed all 3 blocking, 2 important,
  and 5 nit findings. Verified on `ag/omega-integration-20261216`: MSVC Debug `/W4 /WX` full build (0
  errors/warnings), **162/162 Debug CTests**, **7/7 Direct3D12 native GPU smokes**, GCC 16.1.0 `-std=c++23 -O2
  -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers` syntax checks (6/6 modified C++ units
  pass), MSVC Release x64 shipping+SDK build (0 errors/warnings) + **9/9 Release shipping/integration/package
  contracts**, **577/577 Python tests**, and all 7 repository gates pass. Retail parity remains unclaimed.

## Wave 14 Provisional VUM Visual Geometry, Material-Matched 36-Texture Rendering & Raw-ISO Audio Cue Gating (E-0153, 2026-12-16)

- **Provisional VUM Visual Decoder, Material-to-Texture Bridge, Dialogue Audio Gate & Material-Batched World Rendering (`E-0153`):**
  - Extends `DecodeVumVisualGeometryBatches` and `DecodeVumVisualGeometry` (provisional/experimental) with
    leading 16-byte DMA-END sentinel skipping (`{0x70000000, 0, 0, 0}`), deferred `MSCL` (`0x4C43534D`) batch
    flushes, exact empty-AABB sentinel skipping (`+FLT_MAX`/`-FLT_MAX` while still failing closed on NaN/Inf or
    non-sentinel out-of-range anchors), `STMOD`/`STROW`/`USN` tracking for unsigned `V3-16` fixed-point
    positions (header origin + `STROW 0x47000000` or AABB-min fallback with degenerate strip-stitch filtering),
    unsigned `V2-16` UVs, PS2 GS `V3-8` color blocks, orphan pre-anchor attribute clearing, peak scratch
    accounting for resident `T`-span tables, and provisional `T`-record `Q/P` span `material_index` recovery
    (preserving span boundaries with `std::nullopt` on out-of-range indices; `omega_vum_visual_geometry_decoder_tests`).
  - Updates `LevelRenderBridge::BuildLevelRenderMeshes` and `BuildLevelVisualPreviewBatch` to resolve
    provisional `VumVisualMeshIR::material_index` -> `MaterialCatalogIR::materials[idx].name_indices[0]` ->
    `LevelTextureStore` with `O(M+T)` per-call lookup caching while keeping `FindHandleByNameCandidate`
    authoritative (`omega_level_render_bridge_tests`), and widens `GameDataService::LoadLevelVisualGeometryDiagnostic`
    whole-level cumulative item budget to 8M only when caller leaves `decode_limits.maximum_items` at default
    (`omega_core_tests`).
  - Updates `OmegaApp --3d-sandbox` to gate raw-ISO `.VAG` trigger cues at `<= 0.45s` (blocking multi-second
    dialogue lines from weapon/objective triggers), replace plain sine fallbacks with crisp synthesized gunshot,
    chime, and detonation SFX, raise live ISO texture residency to 36 textures (capping cooked-package hot-reload
    residency at 28 for double-buffered `F5` headroom within the 64-slot pool), prefer `>= 32x32` non-flat
    fallback textures, and render frequency-ranked material-matched `VUM` visual batches with real per-vertex UVs
    alongside canonical `.COL` `SpatialBvh` collision (`omega_3d_sandbox_app_tests`).
- **Wave 14 verification:** Independent adversarial review caught and closed 1 blocking, 4 important, and 5 nit
  findings. Verified on `ag/omega-integration-20261216`: MSVC Debug `/W4 /WX` full build (0 errors/warnings),
  **162/162 Debug CTests**, **7/7 Direct3D12 native GPU smokes**, GCC 16.1.0 `-std=c++23 -O2 -Wall -Wextra
  -Wpedantic -Werror` syntax checks clean on modified decoder, bridge, and `GameDataService` units, MSVC Release
  x64 shipping+SDK build (0 errors/warnings) + **10/10 Release integration/package contracts**, **577/577 Python
  tests**, and all 7 repository gates pass. Retail parity remains unclaimed.

## Wave 15 512-Draw / 480-Texture 1:1 VUM Residency, Slot-3 Per-Vertex Lighting & Grounded Jump (E-0154, 2026-12-17)

- **512-Draw Render Capacity, Slot-3 Vertex-Color Pipeline, 480-Texture 1:1 VUM Lighting & Grounded Jump (`E-0154`):**
  - Raises `kMaximumRenderMeshDrawsPerFrame` from `64` to `512` (keeping `RenderMeshDrawList` trivially
    copyable and standard layout while pinning `kMaximumCanonicalLevelMeshesPerPage` at `63`;
    `omega_render_mesh_draw_list_tests`, `omega_canonical_level_render_pages_tests`).
  - Adds optional `std::span<const asset::Float3IR> vertex_colors{}` to `RenderMeshUploadView` with finite
    and length validation plus overflow-safe logical-byte accounting (`0` extra bytes when empty;
    `omega_render_mesh_pool_tests`), propagates `VumVisualMeshIR::colors` through `LevelRenderBridge`
    (`BuildLevelRenderMeshes` and `BuildLevelVisualPreviewBatch`; `omega_level_render_bridge_tests`), adds a
    slot-3 `float3 VertexColor : TEXCOORD3` vertex buffer and recompiled DXIL `mesh_textured.{vert,frag}`
    shaders (`albedo.rgb * input.VertexColor * lambert`, default `{1,1,1}` when omitted) to `SdlGpuHost` with
    pre-reserved `Impl` scratch buffers (`omega_sdl_gpu_mesh_smoke`, `omega_sdl_gpu_texture_smoke`).
  - Adds opt-in grounded jump physics (`CharacterInput::jump_requested`, `CharacterControllerParams::jump_speed`
    default `0.0F` with finite/non-negative validation, `dt > 0` launch guard, and mid-air double-jump
    rejection) to `CharacterController` (`omega_character_controller_tests`).
  - Updates `OmegaApp --3d-sandbox` to widen live ISO texture residency to `480` textures (default sandbox
    pools `1024` meshes and `576` textures / `128 MiB`, preserving caller-tightened configs and keeping `.COL`
    direct upload threshold at `40`), pipe provisional PS2 GS `VUM` per-vertex lighting colors through a
    CRT-gamma ambient lift (`clamp(sqrt(c)*0.92 + 0.14, 0, 1.25)`) into slot-3 `vertex_colors` only for batches
    that actually carry vertex colors, bind Spacebar -> Jump (`kSandboxJumpAction = 36`) and `F` / Left Click
    -> Fire strictly inside `--3d-sandbox` (preserving non-sandbox 26-binding / 9-action Spacebar-fire contracts
    and gating cover snap-in on `grounded`), and heap-box large `RenderMeshDrawList` / `RenderFramePacket`
    scratch in `OmegaApp` and GPU smoke harnesses to keep MSVC Debug stack frames well within Windows thread
    limits (`omega_3d_sandbox_app_tests`, `omega_app_capture_smoke`, `omega_canonical_level_viewer_app_tests`,
    `omega_app_retail_presentation_smoke`).
- **Wave 15 verification:** Independent adversarial review caught and closed 2 blocking, 3 important, and 4 nit
  findings (including Debug stack-frame reduction verified via `dumpbin /UNWINDINFO`). Verified on
  `ag/omega-integration-20261216`: MSVC Debug `/W4 /WX` full build (0 errors/warnings), **162/162 Debug
  CTests**, **7/7 Direct3D12 native GPU smokes**, GCC 16.1.0 `-std=c++23 -O2 -Wall -Wextra -Wpedantic -Werror
  -Wno-missing-field-initializers` syntax checks (7/7 modified portable C++ units pass), MSVC Release x64
  shipping+SDK build (0 errors/warnings) + **10/10 Release integration/package contracts**, **577/577 Python
  tests**, and all 7 repository gates pass. Retail parity remains unclaimed.

## Wave 16 VUM Sub-Strip Splits, PS2 GS Alpha Cutout, Smooth Mouse-Look & POP Multi-NPC Patrols (E-0155, 2026-12-17)

- **VUM Strip-Break Sub-Strip Decoding, PS2 GS Alpha-Cutout Shader, Smooth Mouse-Look & POP Multi-NPC Patrols (`E-0155`):**
  - Extends provisional `DecodeVumVisualGeometryBatches` / `DecodeVumVisualGeometry` (`vum_visual_geometry_decoder.{h,cpp}`) to decode self-consistent 6-quadword `V4-32` header strip-break topology slots (12 `uint32_t` slot words at bytes `32..79` congruent to `2 mod 3` with terminal sentinel `2`, contiguous strictly monotonic active prefix mapped to vertex start `(slot - 2) / 3` with every sub-strip having `>= 3` vertices, matching `0x8000 | vertex_count` marker at byte `80`, and anchor scanning capped to quadwords `0..1`), emitting detached sub-strips independently with local strip-parity winding and exact `DescribeBatch`/`FlushBatch` retained-budget accounting while failing closed to single-strip on any malformed header (`omega_vum_visual_geometry_decoder_tests`).
  - Adds alpha-cutout discard (`clip(albedo.a - 0.25f)`) to `shaders/openomega/mesh_textured.frag.hlsl` (regenerating `native/apps/openomega/sdl_shaders/mesh_textured.frag.dxil.h` byte-identically via `tools/compile_shaders.ps1`) with near-first color and depth discard D3D12 pixel-readback proofs (`omega_sdl_gpu_mesh_smoke`), and switches `TryExpandTextureForSandbox` in `OmegaApp` to `DiagnosticAlphaScale::Ps2GsDoubleClamped` with a defensive all-zero-alpha safety net (lifting alpha to `255` only when no texel has `alpha >= 64`).
  - Adds fail-soft `SetRelativeMouseMode` / `RelativeMouseMode` to `SdlGpuHost` (auto-released on shutdown) and finite clamped `xrel`/`yrel`, physical `right_mouse_held`, and `window_focus_lost` tracking to `SdlInputService` without triggering `keyboard_or_mouse_pressed` on mouse motion (`omega_sdl_input_tests`, `omega_app_opening_movie_smoke`).
  - Wires smooth third-person/FreeFly mouse-look (RMB drag or sandbox-only `M`-key `kSandboxMouseLookToggleAction = 37`, preserving the 26-binding / 9-action non-sandbox contract, zero-deadzone elevation-matched `follow_pitch_offset` bounds `[atan2(h,d) - 1.25, atan2(h,d) - 0.08]`, same-frame delta suppression on focus-loss/Escape/`M`-toggle-on, `Tab` Follow->FreeFly `world_to_view` continuity, pitched BVH wall-clipping, and `F6`/`F7` checkpoint round-trip) and widens `Sandbox3DState` to up to `24` NPCs (`464` 1:1 live ISO textures within the `512`-draw cap) populated from bounded provisional `.POP` NPC spawns and `.POP` nav-node patrol routes (priority `manifest > POP > 1 synthetic fallback`, two-stage `.COL` `SpatialBvh` walkable-floor snapping, fail-closed finite chest-height BVH LOS checks, explicit nav-link chains plus greedy unlinked corridor fallback; `omega_3d_sandbox_app_tests`, `omega_app_capture_smoke`).
- **Wave 16 verification:** Independent adversarial review caught and closed 1 blocking (upward pitch deadzone mismatch), 2 important (same-frame focus-loss/cancel/`M`-toggle delta leaks and fail-open non-finite LOS), and 5 nit findings, then issued `PASS`. Verified on `ag/omega-integration-20261216`: MSVC Debug `/W4 /WX` full build (0 errors/warnings) + `dumpbin /UNWINDINFO` Debug stack-frame check, **162/162 Debug CTests**, **7/7 Direct3D12 native GPU smokes**, GCC 16.1.0 `-std=c++23 -O2 -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers` syntax checks (**8/8** modified C++ units pass), byte-identical DXIL regeneration, MSVC Release x64 shipping+SDK build (0 errors/warnings) + **10/10 Release integration/package contracts**, **577/577 Python tests**, and all **7/7** repository gates pass. Retail parity remains unclaimed.

## Wave 17 Multi-Level POP Tag Generalization, Live F8/F9 Level Switcher, Locomotion Audio & Stance Polish (E-0156, 2026-12-17)

- **Multi-Level POP Record Tag Generalization, Live Transactional Level Switcher, Procedural Locomotion Audio & Stance/HUD Polish (`E-0156`):**
  - Generalizes provisional `DecodePopGameObjects` (`pop_game_objects_decoder.{h,cpp}`) from hardcoded class `12` to fail-closed per-section leading-word record tag resolution (`ResolveNpcSectionRecordTag` / `ResolveNavSectionRecordTag` validating offset-0 record headers for tags in `1..64` and falling back to `12` on invalid or out-of-range offset-0 bytes; `omega_pop_game_objects_decoder_tests`).
  - Adds transactional zero-leak live multi-level switching to `OmegaApp --3d-sandbox` (`SwitchSandbox3DLevel` and overflow-safe `CycleSandbox3DLevel` wired to sandbox-only `F8`/`F9` hotkeys `kSandboxNextLevelAction = 38` / `kSandboxPrevLevelAction = 39`, raising default sandbox `RenderTexturePoolConfig` to `1024` slots / `256 MiB` without overriding caller-tightened configs, pre-staging CPU level content, return code, and fallback debug image before double-buffered GPU upload and allocation-free Stage 4 commit, and preserving the 26-binding / 9-action non-sandbox contract).
  - Adds deterministic 48 kHz procedural Jump (`4320` samples), Land (`5280` samples), and Footstep (`2880` samples) audio cues loaded into both `AudioMixer` (`5/16` clips) and `AudioMixStream` (`8/16` clips), gated strictly on `ThirdPersonFollow && player_health.alive` with stride-accumulated alternating L/R footsteps (`footstep_distance_accum` clamped to `<= stride * 0.5F` on overshoot).
  - Adds sandbox-only `LShift` Sprint (`1.35x`) and `LCtrl` Crouch (`0.55x`) scaling via local `CharacterControllerParams` + matching BVH cull radius, smooth stance/sprint/airborne follow-camera offsets consistent across all follow-camera call sites with zero-deadzone crouched pitch clamping, `Tab` Follow->FreeFly continuity (`<= 1e-4F`), `F6`/`F7` checkpoint round-trip, and uppercase `<= 73`-char `LVL <CODE>` / `CRH` / `RUN` / `AIR` / `MLK` HUD badges inside the single-blit overlay (`omega_3d_sandbox_app_tests`, `omega_app_capture_smoke`), plus raises `omega_3d_sandbox_app_tests` CTest `TIMEOUT` from `20` to `60` (`CMakeLists.txt`).
- **Wave 17 verification:** Independent adversarial review caught and closed 2 blocking (FreeFly/dead locomotion audio/jump leakage and Stage 4 pre-transfer heap allocations in `SwitchSandbox3DLevel`), 2 important (`TIMEOUT 20` vs 28.6 s Debug runtime and boundary test coverage), and 4 nit findings, then issued `PASS`. Verified on `ag/omega-integration-20261216`: MSVC Debug `/W4 /WX` full build (0 errors/warnings) + `dumpbin /UNWINDINFO` Debug stack-frame audit, **162/162 Debug CTests**, **7/7 Direct3D12 native GPU smokes**, GCC 16.1.0 `-std=c++23 -O2 -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers` syntax checks (**4/4** modified C++ units pass), MSVC Release x64 shipping+SDK build (0 errors/warnings) + **10/10 Release integration/package contracts**, **577/577 Python tests** (including `test_ci_timeout_contract`), and all **7/7** repository gates pass. Retail parity remains unclaimed.

## Wave 18 Atmospheric Depth Fog, 32-Slot Briefing Level Picker & Tactical Combat Feel (E-0157, 2026-12-17)

- **Atmospheric Depth Fog, 32-Slot Mounted-Level Briefing Picker & Combat Feel (`E-0157`):**
  - Adds deterministic project-authored night-sky depth-readability fog to `shaders/openomega/mesh_textured.frag.hlsl` after `clip(albedo.a - 0.25f)` using Direct3D 12 `SV_Position.w` (`clip_w` directly, `fog_start = 95.0`, `fog_end = 360.0`, `max_fog = 0.65`, dark-navy `(0.047, 0.063, 0.094)` matching clear color `(12, 16, 24)`), preserving exact `fog_factor == 0.0` for ortho/near draws (`clip_w < 95`), regenerates `native/apps/openomega/sdl_shaders/mesh_textured.frag.dxil.h` (`5,104` bytes via DXC `ps_6_0`), and adds a 3-pass live Direct3D 12 analytical pixel-readback proof (`near_rgb=(153,153,153)`, `far_rgb=(75,77,82)`) in `omega_sdl_gpu_mesh_smoke`.
  - Raises `kMaxBriefingScenes` from `16` to `32` (within `kCampaignProgressMaxMissions = 64`) and adds `BuildMountedLevelBriefingScenes(std::span<const std::string>)` in `briefing_controls_panel.{h,cpp}` enforcing every `SetScenes` invariant (ASCII alphanumeric/`_`/`-`, Windows reserved device-stem rejection, case-insensitive deduplication, contiguous `mission_slot` `0..N-1`, unlocked `prereq_count = 0`, deterministic 32-entry cap; `omega_briefing_controls_panel_tests`).
  - Updates `OmegaApp --3d-sandbox` with: (1) a sleek low-profile objective floor-pad beacon placed flush on the walkable floor via downward `SpatialBvh` raycast (`ZoneTrigger::visual_floor_z`, leaving trigger proximity physics unchanged); (2) tactical over-the-shoulder aim (`V` key `kSandboxAimAction = 42` plus `kDebugTargetAction`, trailing `Sandbox3DInput::aim_held`, overriding sprint, unified `ComputeClippedSandboxFollowRig` with BVH right-shoulder lateral probe + shifted-target backward wall-clip pull across all 4 camera call sites keeping `<= 2` deg yaw alignment and `<= 1e-4F` `Tab` FreeFly continuity even when wall-clipped, `F6`/`F7` checkpoint persistence, and `AIM` HUD badge `<= 73` chars); (3) 4-slot decaying hitscan weapon tracers (reusing `projectile_mesh_handle` within the 8-slot dynamic budget with hitscan-aligned origin and point-blank forward guard) plus a 48 kHz procedural hit-confirm audio cue loaded into `AudioMixer` (`6/16`) and `AudioMixStream` (`9/16`) with guarded counters; (4) a distinct Band-2 crimson raised-weapon alert/chasing NPC mesh (`npc_alert_mesh_handle`) lazily uploaded with ~15 Hz throttled chasing leg cycles (static when standing still) and zero-leak cleanup on un-alert/neutralize/restore/switch/teardown; and (5) automatic mounted-level `BriefingRoomSession` population, `DeploySelectedBriefingLevel()` (zero-reload no-op when already active, fail-closed on inactive/cooked/locked/unmatched), and sandbox-only `[`/`]`/`F4` live briefing navigation/deploy hotkeys (logging `FormatSelectedSceneHudLine()`) while preserving the exact 26-binding / 9-action non-sandbox contract (`omega_3d_sandbox_app_tests`, `omega_app_capture_smoke`).
- **Wave 18 verification:** Cross-model independent adversarial review caught and closed 1 blocking (lateral-aim BVH wall-clip yaw whip fixed via unified `ComputeClippedSandboxFollowRig` shoulder-probe + shifted-target back-clip rig), 2 important (live `[`/`]`/`F4` briefing hotkeys in `RunLoop` and downward-BVH floor-pad height), and 4 nit findings plus follow-up throttled 15 Hz alert-NPC leg-cycle animation and briefing-selection log output, issuing `PASS`. Verified on `ag/omega-integration-20261216`: MSVC Debug `/W4 /WX` full build (0 errors/warnings) + `dumpbin /UNWINDINFO` Debug stack-frame audit (`openomega.exe` `272.1 KB` max), **162/162 Debug CTests**, **7/7 Direct3D12 native GPU smokes**, GCC 16.1.0 `-std=c++23 -O2 -Wall -Wextra -Wpedantic -Werror -Wno-missing-field-initializers` syntax checks (**5/5** modified C++ units pass), MSVC Release x64 shipping+SDK build (0 errors/warnings) + **10/10 Release integration/package/windows contracts**, **577/577 Python tests**, and all **7/7** repository gates pass. Retail parity remains unclaimed.

## Wave 19 mounted-level diagnostics (E-0158, 2026-12-17)

The native viewer could start with its camera pressed against the player despite
a successful level load. The automatic diagnostic start now checks whether the
vertical field at the target fits a player diameter. When it cannot, the viewer
checks up to 64 positions at two heights. It considers floor support, headroom,
camera clearance and forward visibility. If every alternative fails, the original
settled position and normal camera clipping remain in effect. Cooked scene starts
and the live camera clipper are unchanged.

The [native capture procedure](DEBUGGING.md#capture-mounted-native-levels) checks
the requested mounted level and rejects a fallback arena or a uniform scene
beneath a nonblank HUD. Local Release checks covered all 18 disc levels. At
frame 40 of 48 only the TORONTO1 view changed below the HUD in this comparison.
The same TORONTO1 and MINSK captures matched between ISO and extracted-directory
runs. Keep all images outside the repository. Automatic diagnostic starts, the
proxy character and the diagnostic HUD are separate from original mission fidelity.

## Wave 20 native PC input (E-0159, 2026-12-17)

Open [PC controls](PC-Controls.md) for the default keys and profile example.
During offline 3D diagnostic play, press F2, select an action using the arrow
keys and press Enter to bind a key or mouse button. F8 saves and applies the
draft. Binding conflicts and failed saves leave the active controls intact.
Secondary bindings remain available through the profile file.

MSVC Debug and Release builds passed 171 and 172 CTests respectively. Local
Direct3D 12 launches on the owner's disc still passed all 18 level checks.
An isolated SDL event run on the native app exercised conflict feedback,
saving a new Jump key and returning to the mounted view. User settings and
captures remain outside version control.

The viewer still uses diagnostic actor proxies and a project-authored HUD.
The level checks do not prove mission placement, full visual coverage or
controller-axis support. Those require separate runtime evidence.

## Wave 21 mounted inspection and PC controls (E-0160 through E-0162, 2026-12-17)

Use the [PC controls guide](PC-Controls.md) and
[mounted capture procedure](DEBUGGING.md#capture-mounted-native-levels) to
reproduce this pass. Source images, saves, controller profiles and screenshots
stay on the owner's machine. The normal launch boundary is unchanged.

| Area | Verified in the native viewer | Remaining work |
| --- | --- | --- |
| Input | F2 edits both slots of 16 actions. SDL virtual devices exercised both sticks, triggers and a saved secondary Jump binding. | Check real devices, hot-plug behavior and feel. Analog input remains outside multiplayer and capture/replay. |
| Character | The diagnostic skeleton aims along its actual local forward axis. Body regions use existing skin weights and the same atlas allocation. | Mounted character mesh, skin and animation playback remain unverified. The visible proxy is project-authored. |
| Camera and HUD | F11 shows source counts, then clean scenery, then resumes the previous camera. Inspection freezes the diagnostic scene. The mounted start check also tests visual triangles. | Some foliage still obscures the player. Automatic starts and the diagnostic HUD are independent of mission placement and original UI behavior. |
| Progress | Known mounted level codes use stable slots 32–49, separate from standalone slot 0. Synthetic tests verified the active level wins over a briefing preview. | Mission scripts, objective placement, AI, progression and save compatibility with the original game remain open. |
| Loading | The viewer distinguishes published and spatial cells from their source-order intersection. The capture harness distinguishes current and legacy logs. | Check texture assignments, lighting and placement against the supplied material. A successful load alone cannot establish visual coverage. |

The owner's 18 ISO launches and 18 extracted-directory launches all loaded
visual geometry. Each pair agreed on scene counters. The 48-frame runs sampled
frame 40. In the final comparison, 17 image pairs were byte-identical. One
pair differed in a small animated proxy region. Two additional runs per source
for that level matched. A second comparison used F11 and F8 to cycle all 18
levels in one session per source. All 18 scenery-only pairs were byte-identical.
Both sessions wrapped back to the starting level and returned to diagnostics.

The captures also exposed an obstructed camera that
passed the color threshold. Inspect the actual frames alongside the counters.

The synthetic coverage regression uses equal-sized visual and collision sets
with different members. The old clamp would report full coverage. The new
check correctly finds one shared position out of two. Legacy logs expose
only their capped numerator.

## Wave 22 mounted compatibility (E-0163 through E-0165, 2026-12-17)

Open [level details](PC-Controls.md#read-level-details) with F11 then F1.
F3 changes the model scope inside the panel. The [inventory commands](DEBUGGING.md#count-model-containers-without-exporting-data)
provide the same structural counts without opening a window.

The visual renderer keeps the world-space asset coordinates and UVs intact.
The camera's right vector now matches the orientation seen on multiple
storefronts in the mounted data. Synthetic, cooked and canonical views retain
their previous convention. The inline mesh list accepts 768 commands, leaving
room for the visual batches and diagnostic entities. The 720-material case
and a scene swap with one extra material run under their own serial GPU test.
Run both tests with `ctest --test-dir build/msvc -C Release -R omega_3d_sandbox_app_tests`.
Running the binary directly without arguments exercises both groups.

| Owner-local check | Result | Remaining boundary |
| --- | --- | --- |
| Texture residency | 5,584 level-local slots requested and loaded over 18 levels. No mesh required fallback in these runs. | Matching a material index cannot establish exact lighting or filtering. |
| Source agreement | All 18 scene summaries and clean F11 images matched. Four animated frame pairs differed. | Fixed rendered-frame numbers do not synchronize simulation clocks. |
| Model containers | Both sources yielded 2,363 level-local and 2,759 shared candidates. No archive was skipped in these reports. | Descriptor recognition does not verify skeletal playback. The proxy remains visible in diagnostics. |
| Short cues | Eight levels supplied 13 eligible bound cues. | Duration alone cannot establish a cue's intended event. |
| Input | Mounted follow and free cameras, mouse look, shoulder aim, inspection movement and panel switching exercised. | A physical controller remains unverified. |

The normal presentation gate is unchanged. Gameplay progression, sourced
character animation, authored mission starts and complete front-end rendering
remain open. All captures and model reports remain outside the repository.

## Wave 23 repeatable mounted captures (E-0166, 2026-12-17)

The previous comparison found four different animated pairs at the same render
index. The [native screenshot harness](DEBUGGING.md#capture-mounted-native-levels)
now accepts `--fixed-capture-step` for offline mounted captures. Both sources
ran for 48 steps per level, with screenshots at frame 40. The 18 matched pairs
produced identical PNGs. Ordinary interactive timing is unchanged. The
comparison covers the sampled input-free views only. It does not synchronize
live input, device callbacks, movies or network activity.

## Wave 24 native pointer navigation (E-0167, 2026-12-17)

[Mouse and keyboard controls](PC-Controls.md#navigate-the-decoded-menu-preview)
now use the visible button list from the current screen. A direct click can
switch rows and open a destination in one frame. Selection changes only
after the corresponding image publishes. Empty space, letterboxing and
invalid press coordinates leave the existing screen and selection alone.

The owner-local sequence covered hover, margin click, both title routes,
subpage selection, two returns and a row with no destination. The ISO and
directory produced identical images for the initial frame and all eight
actions. The developer opt-in is unchanged. Partially rendered backgrounds,
the missing character view and profile persistence remain separate work.

## Wave 25 mounted audio coverage (E-0168, 2026-12-17)

The [level details panel](PC-Controls.md#read-level-details) counts the last
successful search. The two earlier search sizes remain the first choices.
An extra search through 128 entries covers short sounds appearing later in
directory order. A later error preserves the earlier usable clips and counts.

Across all 18 owner-local level pairs, coverage increased from 13 bound clips
in eight levels to 32 in sixteen levels. LORELEI and YEMEN2 supplied no clips
within the duration limit. Reads succeeded on both sources. The fixed-time
images still match those from Wave 23. These results demonstrate local data
handling and mixer bindings. The intended sound for each action and audible
output through a physical device are unverified.

## Wave 26 decoded menu planes (E-0169, 2026-12-17)

The previous title preview submitted 12 of 270 visual triangles. The other
258 collapsed to zero area. The [projection check](DEBUGGING.md#inspect-decoded-menu-geometry)
restored those triangles without changing the default plane for unrelated
geometry. All three screens now show disc-backed scenery, panels and button
icons. Source comparisons matched at frame 12 and across the eight input
actions. Layer ordering, missing dynamic text, the character display and
subpage actions remain open.

A virtual SDL gamepad on a mounted level exercised the free camera toggle,
movement and yaw. Detaching it while moving produced no further drift in
the following 60-frame interval. Physical controller testing remains open.

## Wave 27 parallel menu drawing (E-0170, 2026-12-17)

[Compare serial and parallel rendering](DEBUGGING.md#compare-serial-and-parallel-menu-rendering)
using the same screen and input sequence. The reference run used 40 rendered
frames per launch, sampled at frame 35. All four images for each screen
matched exactly. Local loop throughput changed as follows.

| Screen | One worker | Default pool, two runs |
| --- | ---: | ---: |
| Title | 4.8 FPS | 41.8 and 37.8 FPS |
| Create Agent | 13.6 FPS | 76.2 and 69.5 FPS |
| Load Agent | 10.4 FPS | 77.4 and 73.2 FPS |

These Windows observations include native drawing and presentation on one
machine with 24 logical processors. They do not measure gameplay or input
latency. The preview animation still advances once per rendered frame.

## Wave 28 inspection camera bookmarks (E-0171, 2026-12-17)

Use [F6 and F7 in the level information strip](PC-Controls.md#save-an-inspection-view)
to save and recall a mounted-level view. The private viewer record contains
the level code, position, yaw, pitch and format checks. It is independent of
a selected profile. It never restores a gameplay session or writes to the
mounted game data.

The local check saved a moved camera, moved again, restored the view, and
tried a different level without a saved view. After reopening the viewer,
the same level restored the same pixels. A new process mounting the directory
also read the ISO-created bookmark and produced an identical frame without
changing any of the local database files.

## Wave 29 mounted level selection (E-0172, 2026-12-17)

Use [the bracket keys and F4](PC-Controls.md#choose-a-mounted-level)
to choose a destination. The information strip and details panel share a
single opaque browser with separate current and selected entries. The first
page accommodates all 18 owner-local levels. The viewer reuses the panel
texture when selection changes and releases it on cancellation or deployment.

An eleven-frame interaction sequence matched across both source types.
TORONTO2 started on a narrow elevated surface after F4 and on a direct
launch. The initial placement came from the same automatic floor search.
This is an inspection and diagnostic path, with authored mission starts
still unverified.

## Wave 30 supported starts in mounted scenes (E-0173, 2026-12-17)

The [automatic start check](PC-Controls.md#inspect-a-mounted-level-with-f11)
uses loaded provisional navigation points as candidates for a diagnostic
viewer start. It rejects unsuitable surfaces and takes a short trial walk
on copied controller state before evaluating camera sightlines. This does
not establish any mission's intended starting point.

The owner-local checks compared the previous viewer with the new one on
18 levels. Each trial walked straight forward for 15 steps at 60 Hz. The
minimum planar displacement increased from 2.031 to 5.987 units out of six.
The number reporting ground contact on the last step increased from 13 to
16. ITALY and MYANMAR still ended the short test off the floor. All 18
source pairs matched on movement, scene counters and the sampled image.
Five changed positions and three changed headings affected seven images.

## Wave 31 shallow downhill movement (E-0174, 2026-12-17)

The [mounted walk](PC-Controls.md#default-controls) checks for a shallow floor
directly under the player when a normal movement step would lose contact.
The correction is capped at the smaller of 7.5 percent of the radius and
30 percent of the horizontal distance travelled. It does not change the
general character controller or arm jumping during an actual fall.

On both mounted sources the 18-level, 90-tick movement test produced the same
sampled states. Four levels had previously lost contact on 23 walking or
stopping ticks in total. The new pass lost none before the jump. A separate
check requested a jump on the very next tick after the 15-step walk. All
18 mounted starts launched and landed. These results cover the sampled
paths only.

## Wave 32 PC input in the level browser (E-0175, 2026-12-17)

Use [mouse, keys or controller](PC-Controls.md#choose-a-mounted-level)
to select and load a destination. The mouse uses the same display rectangle
as the rendered panel. A click in the gap between columns is inert. A
successful click clears pending controls so it cannot also fire a weapon.

The owner-local SDL event run exercised hover, gap click, cancellation,
a direct click on a different row and Enter to return. The virtual pad
test entered inspection, moved the selection, cancelled, loaded a level,
returned to clean scenery and resumed simulation. Both sequences matched
across ISO and directory mounts. Physical gamepad testing remains open.

## Wave 33 mounted mixer verification (2026-12-17)

A private input check fired once per level, then sampled 29 more idle steps.
Both sources mixed 432,000 stereo frames over the 18 trials, with nonzero
output on each level and matching deterministic counters. Sixteen levels had
bound short clips. LORELEI and YEMEN2 used project fallback cues. The real-time
stream processed commands in all trials with a dummy device. These counters
do not establish physical audibility or identify an intended game event.

## Wave 34 interactive menu timing (E-0176, 2026-12-17)

The old preview tied animation progress to the number of rendered frames.
The [interactive clock](DEBUGGING.md#compare-serial-and-parallel-menu-rendering)
now uses elapsed time. This is a project setting and does not assert a
recovered source rate. Explicit screenshot runs keep their earlier sampling
behavior. The nine images from the mounted navigation sequence remained
identical after the change. F12 captures taken between animation ticks
also matched across both sources and worker counts.

## W35 · Shared menu background and title visibility

The shared background previously covered the primary artwork on all three
decoded screens. The preview now moves a leading childless container from
a separate scope behind the primary group when strongly modulated triangles
cover the centers of all 25 grid cells. The compositor counts the moved
triangles once and resets its per-frame diagnostics even on a failed frame.
The default presentation gate, projection, ordinal depth assignment and
control and text ordering remain intact.

The ISO and directory each produced 191 compositions on each screen with a
consistent 108-triangle background. All nine pairs from the mouse sequence
matched, as did frames 12 and 80 on all three screens. The title's upper
left 380 by 240 region previously had no pixels with any channel above 32.
It now has 37,142 at frame 12 and 46,312 at frame 80. The split-time test
still produced four updates in both four and eight renders at equal elapsed
time. The layer policy is a measured approximation. The character view
and runtime data fields remain open. See E-0177 and DEBUGGING.md.

## W36 · Native profiles in the Load Agent preview

The opt-in viewer can present up to three projected PC profile names at
startup. It keeps the display separate from profile confirmation. The
button order ignores hidden subtrees and disabled buttons. Only a blank
button caption in Load Agent can receive the corresponding label. Long
centered names use at most a quarter of the canvas width to clear the
moving selector. Empty, invalid and missing entries leave their rows blank.

The PC and static label counts are separate. In both mounted trials four
synthetic profile records produced three tagged labels and five empty rows.
Hover, keyboard navigation, clicking an occupied row, moving to an empty row
and returning to the title left both save database files unchanged. The
nine paired captures matched. The separate no-profile sequence remained
unchanged across all nine images. See E-0178. This checks a read-only PC
profile projection. It does not establish PS2 save compatibility.

For the compositor tests, select all three CTest names with
`-R "^omega_retail_front_end_(frame|backdrop|pc_label)_tests$"`.
Running the frame executable with no arguments also executes every group.
The combined Debug test approached its ten-second timeout, so each group
now gets a separate run with the original timeout.

## W37 · Options and PC input

The enabled Options control in the mounted title now opens the existing
native key bindings panel. A failed publication cannot open the editor.
The title stays selected and paused. Escape and F2 close the panel without
sending the closing input to navigation. The editor saves independently
of whether an offline sandbox is loaded.

Tests cover disabled and hidden controls, other identifiers, subpages,
pause and resume. The local owner check opened Options by mouse, replaced
the secondary Move Forward key in an isolated profile, saved it with F8,
then relaunched on the opposite mount using the same file. The active
binding and the file agreed in both directions. A separate virtual gamepad
trial reached the panel but did not move through it. See E-0179.

## W38 · Controller support in the PC editor

With controller input enabled, the primary device can now browse and close
the editor, switch slots and save. The first command in a pump wins. A
physical release rearms a button, and removing a controller clears its held
buttons. The capture phase still treats these buttons as possible bindings.
See [PC controls](PC-Controls.md#change-pc-controls) for the layout.

A virtual controller opened the panel from the mounted title, navigated
between columns, assigned West as secondary Jump and saved. It then cleared
that slot in the draft and closed without saving again. The active binding
remained West, and title navigation resumed. Seven image pairs matched
between data sources. The keyboard-only sequence stayed identical in ten
comparisons with the previous build. Hardware testing remains open. See
E-0180.

## W39 · Mouse operation in PC controls

The editor and hit test share the action rectangles and the four controls
for slot, clear, save and close. Hovering over a different row leaves the
selection in place. A click on an action name selects it. Clicking its key
starts listening. Capture still receives raw mouse buttons. The first
press or keyboard or controller command in a pump wins. Focus loss disarms
a pending click. A failed save keeps the active bindings and draft.

In a resized window the native click sequence rejected the letterbox and
column gap, changed the secondary Jump binding, wrote a private test file
and discarded a subsequent clear. All 19 images agreed between the two
mounts. See E-0181 and [PC controls](PC-Controls.md#change-pc-controls).

## W40 · Mounted texture detail and rendering coverage

The existing single-image upload left 1,677 smaller images unused on
750 texture slots across 18 levels. All projected images halved both parent
dimensions, including 463 transitions where the raw transfer rectangles
did not halve. Compared with a two-by-two box average of the previous
level, the mean absolute RGB channel error was 1.21 on a 0–255 scale.
A horizontally shifted control gave 14.60. This supports the new PC
interpretation without establishing original hardware sampling rules.

The GPU now receives the validated prefix from the selected block under
the existing per-texture and global budgets. A partial chain is valid.
The renderer prioritizes every base image in the load, retries an
unsuccessful chain upload with just the base and keeps dynamic updates
single-level. See E-0182, the F1 **MIPS** counter and the optional
`scene.mips` summary in [DEBUGGING.md](DEBUGGING.md).

In the local owner checks, the 5,351 cells yielded 148,386 visual batches
and 19,432 empty markers. The 484 cells without visual meshes had no
geometry headers in their short payloads. Both source types preserved
5,964,575 positions and UVs and 4,258,221 triangles through 5,585 GPU
environment draws, using 5,584 base slots. The reported byte total sums
image sizes across separate runs. Peak GPU memory use was not measured.

At each mounted start, the local comparison held the camera and geometry
fixed. It compared the center sample for each filter with the average of
16 subpixel offsets using the base image. Among the 755,943 pixels where
the tested filters differed, mean absolute RGB channel error fell from
1.112 for base-only and 1.111 for trilinear to 0.626 for 4× anisotropic
sampling. All 14 affected views favored the latter. Four were unchanged.
This measures these camera views against a local reference. No external
images or owner data are checked in.

## W41 · Local model name candidates

Use `omega_tool model-name-coverage <source>` for the fixed whole-source
comparison described in [Model-Name-Coverage.md](Model-Name-Coverage.md).
The command counts occurrences of eligible list records. An exact match
to one validated model filename is a candidate. It cannot establish a
character, joint, transform or animation relationship. The viewer still
uses its diagnostic actor. See E-0183.

Both local mount types produced the same result in Debug and Release.
The SDK withholds all counts when the sample is too small and never
reports individual names. Enumeration over the entry limit yields a
distinct failure even if none of the files are models. The older inventory
API keeps its existing read error for that case.

## W42 · Open saved inspection views from the browser

Press F11 for level information and F6 to save the camera. Open the
browser with a bracket or shoulder button. Click **VIEW** on a row or
select it and use F7 or the controller's west button. The same-level
path keeps the active scene. A switch to a different level requires
that level's mounted geometry before the old scene can be released.
Normal level loading does not apply saved views.

A missing, unreadable or future-version record leaves the browser open
and the simulation paused. E-0184 covers controller and keyboard routing,
a changed record while the browser is open and cross-process checks
using both local source types. The three trials produced 21 captures.
All seven frames in the two controller trials matched in opposite mount
directions. No physical gamepad was tested. See [PC controls](PC-Controls.md)
for the distinction between a persistent view and a session checkpoint.

## W43 · Command lengths inside model chunks

See [the fixed stream checks](Model-Stream-Coverage.md) and E-0185.
The SDK now checks a complete command sequence from the start of each
validated model chunk and repeats the check after skipping one word or
one block. The test requires two complete UNPACKs. It never interprets
the attributes or executes the commands. A partial read fails that trial.

The first-byte check passed for every chunk observed across the mounted
scopes. Both later starts passed for fewer chunks. Agreement between the
secondary count and at least two UNPACK lengths was uncommon. The table
count is therefore unsuitable as a general shared array length. The
underlying format descriptor remains passive. Vertex fields, skinning,
transforms, timing and even the association with particular characters
remain unverified. The private aggregate results stay outside this tree.

## W44 · Bounded model arrays

The shared model stream reader accepts a complete command walk and
keeps validated byte ranges for the duration of the check. The new
`model-array-coverage` diagnostic compares lengths and reads raw rows
only when the shape pair is unique. It tests a common nonzero area
using signed 64-bit arithmetic. See E-0186 and
[the fixed array check](Model-Array-Coverage.md).

Synthetic data verifies the reader. The complete local corpus returned
the suppression result on both source types in Debug and Release.
Keep the cohort rule intact. This result supplies no counts or evidence
for choosing a vertex layout, skeleton, pose or actor. The level renderer
continues to use its existing geometry path.

## W45 · Fixed capture input isolation

A live menu action could leave diagnostic play during a fixed-step
comparison. The resulting frames no longer advanced the simulation.
The fixed screenshot mode now drains the normal event queue while
feeding neutral controls to the simulation. It still honors Quit and
window close. Interactive play, recorded input and replay retain their
previous paths. See E-0187 and [debugging](DEBUGGING.md).

The original intermittent failure did not record the triggering input.
A separate injected-input test reproduced the same four frames with
zero steps, then passed with four steps after isolation.

## W46 · Native PC checkpoints during offline play

With the gameplay HUD visible, use F6 to save. After a restart, open the
same mounted level and use F7. The explicit diagnostic launch has a guest
slot. A confirmed character uses a different slot. F7 prefers the current
session copy when one exists. A session-only status means the disk record
could not be replaced. F11 inspection bookmarks remain independent.
See [PC controls](PC-Controls.md#resume-offline-play-on-pc) and
[the record format](04-Native-Persistence.md#mounted-pc-diagnostic-checkpoints).

A four-process check used both mount directions. The player moved and
fired once before each save. All 36 session restores and 36 cold restores
matched the dynamic payload and the rendered pixels below the status row
area. The full frames also matched between the two source directions,
including the save and load messages. These checks concern native
diagnostic state. They do not establish PS2 save compatibility, character
presentation or mission parity. No local records or images are committed.

The new nested application test also exposed excessive Debug stack usage.
The host now replaces draw commands in place after validation. The scene
fingerprint uses bounded heap buffers. See E-0188 and E-0189.

## W47 · Avoid repeated audio decodes

The mounted viewer calls `GameDataService::LoadLevelAudioCues`. A
directory probe must still find another clip before the search widens.
The next window continues at the same cursor, keeping the prefix charges
for decoded inputs, output bytes and items. Only lookahead directory
charges are replaced when the main traversal visits the same entries.

`mounted_audio_decoded` counts successful decoder calls. The existing
examined and eligible counters track the most recent complete window.
If a later window fails, the decoded count may be larger. Only eligible
clips from the earlier successful window remain available for binding.
The general catalog API still honors the caller's requested cap.

Both mount types retained the same samples and metadata as the prior
catalog implementation. The measured reduction concerns decoder calls,
not elapsed loading time. Digital mixing used a dummy output device and
does not identify the original event associated with a sound. See E-0190.

## W48 · Controller access to PC checkpoints

In offline mounted play, click the right stick to pause and display
the checkpoint choices. Press the bottom button to save, the left
button to load or the right button to cancel. The HUD offers this
shortcut only when a primary controller is available and no binding
uses its right-stick click. F6 and F7 still work.

The opening press and the choice occupy separate input frames. The
prompt drains gameplay input until the choice frame finishes. A loss
of focus, a primary disconnect or conflicting save and load requests
cancels the operation. A new character cannot inherit an open prompt.
The mounted checkpoint handler still owns storage, validation and
session fallback. Inspection and the browser keep their own controls.

The SDL and app tests use virtual controllers. Local trials exercised
both mount directions with fresh processes and separate PC data
directories. Physical controller behavior remains unverified. See
E-0191 and [PC controls](PC-Controls.md#resume-offline-play-on-pc).

## W49 and W50 · Follow camera visibility

The original camera traced against physical collision. A separate
visual index now considers uploaded world triangles after the starting
heading has been chosen. A filtered ray uses the hit's barycentric
weights to sample the base alpha plane with repeat addressing and
bilinear filtering. A rejected hit leaves the remaining ray intact.
This is an approximation of the renderer's filtered coverage.

The optional index accepts up to 524,288 faces, 1,024 resident slots
and 16 MiB of copied alpha. Invalid or over-budget input falls back to
physical camera clipping. The visual pass never extends a shortened
camera or moves it inside the four-unit close range.

For close cutouts in offline follow mode, textured draws carry a focus
and radius. The vertex shader derives signed depth relative to the
focus. The fragment shader uses ordered coverage on the foreground
side, leaving surviving color and normal depth tests intact. The
ordinary draw uses radius zero. See E-0192 and E-0193.

Run `omega_spatial_bvh_tests`, `omega_mounted_camera_tests`,
`omega_render_mesh_draw_list_tests` and `omega_sdl_gpu_mesh_smoke`.
The GPU case must report a Direct3D 12 foreground cutout fade pass.
The local motion checks compared rendered frames with and without the
diagnostic player. The resulting pixel count measures screen coverage.
It depends on camera distance and cannot establish retail camera
behavior or visibility on untested routes.

## W51 · Empty mounted layers

The previous alpha fallback promoted an empty layer to opaque black.
When all projected RGBA bytes in the mounted base and its lower images
are zero, the viewer now preserves them. The draw remains present and
the existing cutout shader discards its fragments. The starting camera
also skips those batches when testing sight lines. An unbound texture
slot still uses the opaque fallback.

The generated scene in `omega_3d_sandbox_app_tests` verifies this case
against an opaque black material, a colored image with zero alpha and a
mixed cutout. Two source meshes share one uploaded batch. See E-0194.

## W52 · Explicit PC owner selection

The native diagnostic title now identifies its three actions and shows
the profile list when several owners are available. The selection cursor
uses a solid part of the header. Both Create Agent and Load Agent wait
for a fresh confirmation on the profile list before changing owners.
Single-owner input sequences are unchanged. Older multi-owner input
traces that confirmed the first owner on entry require an extra press
and release. The trace format is unchanged. See E-0195.

## W53 · PC agents on the decoded title

For the offline mounted viewer, follow [Play with PC agents](PC-Controls.md#play-with-pc-agents).
The separate `OPENOMEGA_ENABLE_PC_AGENTS=1` opt-in enables a PC route
through Load Agent. New Agent remains a preview. Direct diagnostic play
keeps its guest slot. See E-0196.

The menu holds value snapshots and projects up to three labels into
empty caption cells. Each label needs a visible glyph. The confirmation
page opens on Back. Play rechecks the visible catalogs and IDs before
using the native profile, character and campaign commands. Subsequent
launches reset the level with the strict mounted switch. Individual
catalog operations can persist independently of a later failure.

Run `omega_front_end_tests`, `omega_retail_front_end_frame_tests` and
`omega_3d_sandbox_app_tests`. The private interactive check used
synthetic PC names and both mounted sources. It compared the world
below the status strip after fresh-process checkpoint restores and
verified a different owner started without that checkpoint.

## W54 · Windows movie browser

The mounted offline title now offers [Movies from Options](PC-Controls.md#play-a-movie-from-the-disc).
This route keeps the PC editor open behind an explicitly chosen movie.
It uses the existing source resolver, player, texture validation, audio
clock and modal skip handling. Successful completion, skip and interruption
return to the same selected row. The command-line opening movie route
remains independent. No automatic intro, unlock order or scene assignment
is inferred from the catalog. See E-0197.

Run `omega_front_end_tests`, `omega_sdl_input_tests`,
`omega_app_opening_movie_smoke`, `omega_app_preview_options_smoke`
and `omega_app_retail_presentation_smoke`. The generated movie test
checks resource release, pending edits and timeout reporting. Successful
in-app selections were exercised separately on the two local sources.
Generated fixtures alone do not establish media compatibility.

## W55 · Continue a PC checkpoint

In [PC agents](PC-Controls.md#play-with-pc-agents), Continue uses the
selected character's disk record for the current level. Back stays first,
and Play keeps its original position. The menu retains a bounded level
label only. Entering the confirmation page and selecting Continue each
validate the stored record against the scene. Resetting after another
player also requires validation against the fresh scene. See E-0198.

`omega_front_end_tests` checks optional row validation.
`omega_3d_sandbox_app_tests` compares disk and in-memory values and
checks preview isolation. `omega_retail_front_end_pc_label_tests` checks
that removing extra letter spacing can preserve a distinguishing digit
without widening the selected button. An overlong PC label still uses
the original ellipsis if the full string cannot fit.

## W56 · Walking room at automatic starts

The mounted viewer probes a copy of the settled player for 120 steps
at 60 Hz. Each step must stay grounded. Every 15 steps, forward travel
must reach 90 percent of the expected cumulative distance. A replacement
heading must also meet that threshold over the last 15 steps alone.
The original search was limited to 24 headings and 1,048,576 candidate
triangle visits passed to the controller. It leaves the player position,
triggers and patrols in place. See E-0199.

Run `omega_3d_sandbox_app_tests`. The private walk comparison checks
ground contact, visibility and position every five steps. MINSK and
CHECHNYA initially retained their directions and fell short of the full
distance threshold. These tests do not establish authored starts.

## W57 · Distant scenery and inspection cameras

The fixed 400-unit far plane clipped mounted scenery and could leave an
elevated view empty. The initial and subsequent camera matrices now use
the diagonal of the visual BVH bounds expanded to include the eye. The
range reserves a one-percent margin and steps from 400 to 800, 1,600,
3,200 or 6,400 units. The original minimum remains for a small scene or
an unavailable visual index. Movement, collision, the near plane and the
save fingerprint are unchanged. See E-0200.

Run `omega_spatial_bvh_tests`, `omega_mounted_camera_tests` and
`omega_3d_sandbox_app_tests`. The local GPU checks compare covered
pixels at fixed poses by rendering with two clear colors. Matching
coverage does not imply equal depth precision or identical shading.
The chosen limits are specific to the PC viewer.

## W58 · Narrow routes between starting directions

The PC viewer now tries the 24 midpoints between the W56 headings if
none of the original directions works. Both passes share the same
triangle budget. A usable first-pass view wins even when its camera
arm is shorter than preferred. See E-0201.

Run `omega_3d_sandbox_app_tests`. For a mounted comparison, hold forward
for 120 steps at 60 Hz. Only CHECHNYA changed direction. Its travel
increased from 36.2 to 47.9 units. MINSK still stops early. Neither level
changed starting coordinates. Check both Continue and F7 with earlier
PC saves to verify the saved camera overrides the initial direction.

## W59 · A nearby floor for isolated automatic starts

The offline mounted viewer can test a lower floor when all 48 headings
fail and collision work remains. It considers the nearest eight eligible
navigation points within 32 player radii, at least four radii below the
original position. Source order breaks ties. Each trial settles the
player once, checks camera and actor clearance and tests a full walk
in the default direction. The trials share the W56 triangle budget.
Explicit scenes, cooked packages and multiplayer skip this step.

The original and lower starts have separate scene fingerprints. Patrols
are established before checking lower floors. The default zone moves
with the new start. Restoring the earlier layout restores its zone and
uses the matching fingerprint on subsequent saves. See E-0202 and
[mounted checkpoints](04-Native-Persistence.md#mounted-pc-diagnostic-checkpoints).

Run `omega_mounted_start_tests`, `omega_sandbox_checkpoint_tests` and
`omega_3d_sandbox_app_tests`. For the mounted test use a temporary PC
profile. Confirm that Continue and F7 agree across both sources, that a
second F7 keeps the same layout, and that an earlier build can load a
rooftop save written again after reaching the zone. The automatic start
is a PC viewer choice. It does not identify a scripted mission entrance.

## W60 · Vertex lighting on mounted scenery

Mapped visual batches that carry a color stream now use
`TexturedMeshLighting::VertexOnly`. The host retains this choice with
the resident mesh and passes it to both frame submission and readback.
The textured shader skips its directional multiplier for those draws
only. The viewer retains its existing vertex tint curve. Other draws
keep the diagnostic light. See E-0203.

After editing either shader run `powershell -NoProfile -File tools/compile_shaders.ps1`.
Verify both generated headers and run `omega_sdl_gpu_mesh_smoke` on
Direct3D 12. Its mixed pass checks an exact RGB tint, the neighboring
directionally lit draw and reuse of a released mesh slot. Check the
driver output for a skip before claiming GPU coverage.

The local comparison sampled four headings in each of 18 levels. Two
distinct clear colors identified the covered pixels in each scenery
pass. A full frame then checked the actor and HUD composite. The disc
image and directory produced identical results in the 216 captures.
These checks measure PC shading and coverage. A retail lighting match
would require independently aligned reference frames.

## W61 · Color at cutout boundaries

Linear sampling can mix an opaque surface with black RGB in fully
transparent padding. Before upload, the mounted texture path fills a
single ring of that padding in the base and each retained lower image.
It averages the distinct neighboring texels with alpha at least 64,
using their alpha values as weights. Coordinates wrap as they do in
the GPU sampler. It never changes alpha or an existing nonzero color.
Empty layers and unusable-alpha recovery keep their earlier behavior.
See E-0204.

Run `omega_mounted_camera_tests` and `omega_sdl_gpu_mesh_smoke`.
For the mounted comparison, reproduce the W60 camera poses and check
that both clear-color passes give identical coverage before and after.
Compare changed samples to a separate filtered-alpha readback. Only
partially covered texels should affect the frame. Include close views
of fine cutouts, since a full-frame average can hide a thin fringe.

## W62 · Preview mounted short audio

Open the offline inspector with F11 and F1. Select with left or right,
then press F5 or controller West. The three buttons also accept the
configured Fire pointer. Level changes, leaving the panel and switching
model scope take precedence over playback. See E-0205.

`LoadLevelAudioPreviews` shares the 8, 32 and 128 candidate windows and
failure rollback of `LoadLevelAudioCues`. The original method retains
its eight-clip contract. The preview path keeps up to 32 eligible clips.
The first two successful gameplay bindings share their real-time handles.
Additional short clips enter only the real-time bank before attachment.
Storage for clip handles can grow to 39 slots. The live stream still
allows 16 simultaneous voices and one million samples.

Run `omega_core_tests` for ordered PCM and rollback checks, and
`omega_3d_sandbox_app_tests` for selection, busy output, input precedence
and simulation isolation. For mounted checks, compare the selected PCM
with a separately loaded catalog in source order. Stop the SDL callback
before consuming a stream directly. Test actual callback output separately.
The local checks used SDL's dummy device. They do not establish speaker
output or the intended role of a sound.

## W63 · Reopening level model inventories

On a successful switch the viewer carries scalar model counts with
the ordered level list. An entry is reusable only when the active code
matches that list position. A failed lookup can resolve to index zero,
so checking the index alone would be insufficient. Truncated scans,
failed candidates and skipped or failed archives remain local to one
visit. The shared library has its own existing cache. No paths, model
payloads or GPU handles are added to the retained inventory. See E-0206.

Run `omega_3d_sandbox_app_tests` for the two-level switch, fallback
ordinal, retry, empty inventory, capacity and fresh-scene checks.
For a mounted timing comparison, load a level, open the strip with F11
and time the frame that opens F1. Visit other levels and repeat.
Exclude the level switch itself and compare the panel pixels against
the first visit. The first scan still reads the model containers.
