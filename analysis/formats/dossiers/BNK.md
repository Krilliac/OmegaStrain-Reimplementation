# .bnk — Format Dossier

## 1. Identity

The suffix `.bnk` is observed as a top-level HOG member and now has a provisional bounded
structural candidate decoder (`DecodeBnkSoundBank`) in
`native/include/omega/retail/bnk_sound_bank_decoder.h` validating the 24-byte outer header,
12-byte inner header, 16-byte-aligned PS2 SPU2 ADPCM payload extent, and zero-only trailing
sector padding. The authoritative coverage matrix classifies it `structural_envelope_only`. No
verified retail voice mapping, patch semantics, or audio playback parity is claimed.

## 2. Occurrence evidence

| Scope | Count | Tracked source |
| --- | ---: | --- |
| Recursive HOG inventory | 77 | `analysis/formats/asset-fingerprints.json` |
| Top-level HOG inventory | 77 | `analysis/formats/hog-validation.json` |
| Whole-disc inventory | 0 | `analysis/manifests/disc-summary.json` |

## 3. Confirmed facts

- The tracked inventories establish 77 recursive and 77 direct top-level HOG
  occurrences, with 0 whole-disc files.
- Subtracting the direct count from the recursive count establishes 0 occurrences reached
  through nested HOG descent. This is a count relation only; it assigns no role.
- Provisional bounded native decoder `DecodeBnkSoundBank` → `BnkSoundBankIR` is declared in
  `native/include/omega/retail/bnk_sound_bank_decoder.h`, implemented in
  `native/src/retail/bnk_sound_bank_decoder.cpp` (registered in `omega_retail_formats`), and
  covered by `native/tests/bnk_sound_bank_decoder_tests.cpp` (`omega_bnk_sound_bank_decoder_tests`)
  and opt-in aggregate verifier `native/tests/bnk_sound_bank_disc_tests.cpp`
  (`bnk_sound_bank_disc_tests`) without claiming verified retail audio playback parity.
- `analysis/formats/DECODER-COVERAGE.md` classifies `.bnk` as `structural_envelope_only`.

## 4. Aggregate-only facts

The available public evidence carries occurrence totals and the derived nested count only. It does
not publish raw member names, per-container rows, or payload bytes for this suffix. The opt-in
disc verifier (`bnk_sound_bank_disc_tests`) emits only a single privacy-safe aggregate summary
line with a 32-item cohort suppression floor.

## 5. Hypotheses

- **H1 — soundbank patch and playback semantics.** The outer/inner headers and 16-byte-aligned
  payload framing validate structurally, but sample rate, ADSR/loop flags, patch table semantics,
  and voice routing remain unverified without behavioral evidence.

## 6. Missing observations

- No tracked consumer observation assigns verified retail sample-table, voice-routing, or audio
  playback semantics to the inner bank table or payload bytes.

## 7. Decoder/tooling status

**Classification: `structural_envelope_only`.**

On the native side, `DecodeBnkSoundBank` (`native/include/omega/retail/bnk_sound_bank_decoder.h`,
`native/src/retail/bnk_sound_bank_decoder.cpp`, registered in `omega_retail_formats`) provides a
bounded provisional structural candidate decoder validating outer/inner `.BNK` headers,
16-byte-aligned payload bounds, and zero-only trailing sector padding, with synthetic positive and
malformed tests in `native/tests/bnk_sound_bank_decoder_tests.cpp`
(`omega_bnk_sound_bank_decoder_tests`) and opt-in aggregate verification in
`native/tests/bnk_sound_bank_disc_tests.cpp` (`bnk_sound_bank_disc_tests`). No claim of verified
retail audio playback parity is made.

## 8. Codex work order

1. Preserve the established facts, aggregates, decoder classification, and nonclaims above.
2. Keep all owner-corpus verification aggregate-only with the 32-item cohort suppression floor.
3. Add no raw magic-value histogram, member identity, per-file row, or payload excerpt.
4. Promote beyond `structural_envelope_only` only after tracked behavioral evidence establishes
   canonical sample-table and voice playback semantics.
