# .gun — Format Dossier

## 1. Identity

The suffix `.gun` is observed as a nested HOG member and now has a provisional bounded structural
candidate decoder (`DecodeGunRig`) in `native/include/omega/retail/gun_rig_decoder.h` validating
`N * 32 + 16`-byte fixed-stride rig tables (unit quaternions, finite offsets, bounded parent and
terminal indices, and a zero trailer vector). The authoritative coverage matrix classifies it
`structural_envelope_only`. No verified retail ballistics, weapon attachment, or gameplay parity
is claimed.

## 2. Occurrence evidence

| Scope | Count | Tracked source |
| --- | ---: | --- |
| Recursive HOG inventory | 624 | `analysis/formats/asset-fingerprints.json` |
| Top-level HOG inventory | 0 | `analysis/formats/hog-validation.json` |
| Whole-disc inventory | 0 | `analysis/manifests/disc-summary.json` |

## 3. Confirmed facts

- The tracked inventories establish 624 recursive and 0 direct top-level HOG
  occurrences, with 0 whole-disc files.
- Subtracting the direct count from the recursive count establishes 624 occurrences reached
  through nested HOG descent. This is a count relation only; it assigns no role.
- Provisional bounded native decoder `DecodeGunRig` → `GunRigIR` is declared in
  `native/include/omega/retail/gun_rig_decoder.h`, implemented in
  `native/src/retail/gun_rig_decoder.cpp` (registered in `omega_retail_formats`), and covered by
  `native/tests/gun_sub_decoder_tests.cpp` (`omega_gun_sub_decoder_tests`) and opt-in aggregate
  verifier `native/tests/gun_sub_disc_tests.cpp` (`gun_sub_disc_tests`) without claiming verified
  retail ballistics or gameplay parity.
- `analysis/formats/DECODER-COVERAGE.md` classifies `.gun` as `structural_envelope_only`.

## 4. Aggregate-only facts

The available public evidence carries occurrence totals and the derived nested count only. It does
not publish raw member names, per-container rows, or payload bytes for this suffix. The opt-in
disc verifier (`gun_sub_disc_tests`) emits only a single privacy-safe aggregate summary line with
a 32-item cohort suppression floor.

## 5. Hypotheses

- **H1 — rig/attachment semantics.** The 32-byte joint records and 16-byte trailer validate as a
  bounded fixed-stride rig table, but retail ballistics, attachment sockets, and weapon-handling
  semantics remain unverified without behavioral evidence.

## 6. Missing observations

- No tracked consumer observation assigns verified retail ballistics, attachment, or gameplay
  semantics to the decoded joints or `terminal_index`.

## 7. Decoder/tooling status

**Classification: `structural_envelope_only`.**

On the native side, `DecodeGunRig` (`native/include/omega/retail/gun_rig_decoder.h`,
`native/src/retail/gun_rig_decoder.cpp`, registered in `omega_retail_formats`) provides a bounded
provisional structural candidate decoder validating `N * 32 + 16`-byte fixed-stride rig tables,
with synthetic positive and malformed tests in `native/tests/gun_sub_decoder_tests.cpp`
(`omega_gun_sub_decoder_tests`) and opt-in aggregate verification in
`native/tests/gun_sub_disc_tests.cpp` (`gun_sub_disc_tests`). No claim of verified retail
ballistics or gameplay parity is made.

## 8. Codex work order

1. Preserve the established facts, aggregates, decoder classification, and nonclaims above.
2. Keep all owner-corpus verification aggregate-only with the 32-item cohort suppression floor.
3. Add no raw magic-value histogram, member identity, per-file row, or payload excerpt.
4. Promote beyond `structural_envelope_only` only after tracked behavioral evidence establishes
   canonical semantic meaning for the decoded joint table.
