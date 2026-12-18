# .sub — Format Dossier

## 1. Identity

The suffix `.sub` is observed as a top-level HOG member and now has a provisional bounded
structural candidate decoder (`DecodeSubScript`) in
`native/include/omega/retail/sub_script_decoder.h` validating sector-padded timed subtitle scripts
(`#` comment lines, `<start_ts> <end_ts> [tag1] [tag2]` cue headers with `M:SS:FF` timestamps,
0..4 CP1252-sanitized ASCII body lines, and zero-only trailing sector padding). The authoritative
coverage matrix classifies it `structural_envelope_only`. No verified retail audio synchronization
or localization parity is claimed.

## 2. Occurrence evidence

| Scope | Count | Tracked source |
| --- | ---: | --- |
| Recursive HOG inventory | 42 | `analysis/formats/asset-fingerprints.json` |
| Top-level HOG inventory | 42 | `analysis/formats/hog-validation.json` |
| Whole-disc inventory | 0 | `analysis/manifests/disc-summary.json` |

## 3. Confirmed facts

- The tracked inventories establish 42 recursive and 42 direct top-level HOG
  occurrences, with 0 whole-disc files.
- Subtracting the direct count from the recursive count establishes 0 occurrences reached
  through nested HOG descent. This is a count relation only; it assigns no role.
- Provisional bounded native decoder `DecodeSubScript` → `SubScriptIR` is declared in
  `native/include/omega/retail/sub_script_decoder.h`, implemented in
  `native/src/retail/sub_script_decoder.cpp` (registered in `omega_retail_formats`), and covered by
  `native/tests/gun_sub_decoder_tests.cpp` (`omega_gun_sub_decoder_tests`) and opt-in aggregate
  verifier `native/tests/gun_sub_disc_tests.cpp` (`gun_sub_disc_tests`) without claiming verified
  retail audio synchronization or localization parity.
- `analysis/formats/DECODER-COVERAGE.md` classifies `.sub` as `structural_envelope_only`.

## 4. Aggregate-only facts

The available public evidence carries occurrence totals and the derived nested count only. It does
not publish raw member names, subtitle text strings, per-container rows, or payload bytes for this
suffix. The opt-in disc verifier (`gun_sub_disc_tests`) emits only a single privacy-safe aggregate
summary line with a 32-item cohort suppression floor.

## 5. Hypotheses

- **H1 — presentation timing and speaker routing.** The decoded timestamps and optional speaker
  tags validate structurally, but exact retail cutscene/voice synchronization, speaker display
  formatting, and localization rules remain unverified without behavioral evidence.

## 6. Missing observations

- No tracked consumer observation assigns verified retail audio-clock synchronization, speaker
  routing, or localization rules to the decoded cue fields.

## 7. Decoder/tooling status

**Classification: `structural_envelope_only`.**

On the native side, `DecodeSubScript` (`native/include/omega/retail/sub_script_decoder.h`,
`native/src/retail/sub_script_decoder.cpp`, registered in `omega_retail_formats`) provides a
bounded provisional structural candidate decoder validating sector-padded timed subtitle scripts,
with synthetic positive and malformed tests in `native/tests/gun_sub_decoder_tests.cpp`
(`omega_gun_sub_decoder_tests`) and opt-in aggregate verification in
`native/tests/gun_sub_disc_tests.cpp` (`gun_sub_disc_tests`). No claim of verified retail audio
synchronization or localization parity is made.

## 8. Codex work order

1. Preserve the established facts, aggregates, decoder classification, and nonclaims above.
2. Keep all owner-corpus verification aggregate-only with the 32-item cohort suppression floor.
3. Add no subtitle text excerpts, member identities, per-file rows, or payload excerpts.
4. Promote beyond `structural_envelope_only` only after tracked behavioral evidence establishes
   canonical timing and localization semantics.
