# .skel — occurrence-only archive-member dossier

## 1. Identity

The suffix `.skel` is observed as a HOG member and now has a provisional bounded structural decoder
(`DecodeSkelSkeleton`) in `native/include/omega/retail/skel_animation_decoder.h`. The authoritative
coverage matrix therefore classifies it `structural_envelope_only` without claiming verified retail
playback parity. Suffix spelling and population size alone do not establish retail behavior.

## 2. Occurrence evidence

| Scope | Count | Tracked source |
| --- | ---: | --- |
| Recursive HOG inventory | 4 | `analysis/formats/asset-fingerprints.json` |
| Top-level HOG inventory | 4 | `analysis/formats/hog-validation.json` |
| Whole-disc inventory | 0 | `analysis/manifests/disc-summary.json` |

## 3. Confirmed facts

- The tracked inventories establish 4 recursive and 4 direct top-level HOG
  occurrences, with 0 whole-disc files.
- Subtracting the direct count from the recursive count establishes 0 occurrences reached
  through nested HOG descent. This is a count relation only; it assigns no role.
- `analysis/formats/DECODER-COVERAGE.md` classifies `.skel` as
  `structural_envelope_only`: provisional bounded `DecodeSkelSkeleton` (`native/include/omega/retail/skel_animation_decoder.h`,
  `native/src/retail/skel_animation_decoder.cpp`, tested by `native/tests/skm_ska_skel_decoder_tests.cpp`)
  validates bounded acyclic bone-hierarchy records without claiming verified retail playback parity.
## 4. Aggregate-only facts

The available public evidence carries occurrence totals and the derived nested count only. It does
not publish a size fingerprint, header value, field position, per-container row, or payload byte for
this suffix. The current hardened size-only member collector does not allowlist this suffix. Expanding a frozen public schema requires a separate reviewed change; do not silently add it.

## 5. Hypotheses

- **H1 — one structural family.** Members may share a grammar, or the suffix may group unrelated
  payloads. A size-only result can test uniformity but cannot by itself prove a parser grammar.
- **H2 — runtime role.** A consumer may use the members in one or more flows. A tracked static or
  behavioral consumer observation is required; the suffix name is not evidence.

## 6. Missing observations

- No sanitized owner-corpus size result is tracked for this suffix.
- No evidence-backed header, field, envelope, or malformed boundary is established.
- No tracked consumer observation assigns lookup, menu, render, audio, gameplay, or other semantics.

## 7. Decoder/tooling status

**Classification: `structural_envelope_only`.**

Provisional bounded decoder `DecodeSkelSkeleton` (`native/include/omega/retail/skel_animation_decoder.h`,
`native/src/retail/skel_animation_decoder.cpp`, registered in `omega_retail_formats`, tested by
`native/tests/skm_ska_skel_decoder_tests.cpp`) parses bounded acyclic bone hierarchies with finite
offsets and rejects cyclic, out-of-range, or truncated payloads. No claim of verified retail playback
parity is made.

## 8. Codex work order

1. Keep this suffix outside the frozen collector allowlist unless a separate evidence plan justifies a schema revision.
2. Preserve size GCD as a divisor of observed sizes, never an address-alignment claim.
3. Add no raw magic-value histogram, member identity, per-file row, or payload excerpt.
4. Consider a native boundary only after tracked structure defines valid and malformed cases; then
   follow `docs/native-scaffolds/README.md`.
