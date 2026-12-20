# Mounted model stream check

This compatibility check asks whether the existing level geometry reader's
VIF command subset can walk an entire model chunk. It neither executes the
stream nor builds geometry. A matching length or count does not establish
a draw call, attribute assignment, vertex layout, weighting or transform.
A negative result only excludes this particular framing and command subset.

## Fixed experiment

Use the same frozen 19 scopes and iteration order as
[the name comparison](Model-Name-Coverage.md). Each scope must have a
listed file below its root. Index the same archives. Inspect only members
whose final extension is `.SKM`, folded in ASCII, and require validation
by `InspectSkmContainer`. Visit a member once per mounted occurrence.
Each chunk is one trial. Exclude header and tail padding. Count all
members and all chunks. The lookup uses no filenames as identifiers.

For each descriptor-bounded chunk, run three independent forward-only
length checks. Start at the first byte, after one 4-byte word and after
one 16-byte block. These are fixed comparisons, with no search for a
successful alignment. No command may borrow bytes from another chunk.
Use the following subset from `vum_visual_geometry_decoder.cpp`.

- Read four bytes per command. Ignore the interrupt bit of the last byte.
  Accept immediate commands 00 through 07, 10, 11, 13, 14, 15 and 17
  (hexadecimal). For 01, byte 0 gives the cycle length and byte 1 the
  write length. Map either zero to 256 and reject a write length
  greater than the cycle length.
- Command 20 consumes four extra bytes. Commands 30 and 31 consume 16.
- For commands 60 through 7F, the component count is one plus bits 2
  and 3, interpreted as a two-bit integer. The bottom two bits select
  four, two, one or unsupported bytes per component, respectively.
  The third command byte supplies the element count, with zero meaning
  256. Round the product up to a multiple of four for the inline data.
- Other commands, unsupported widths and overruns end that particular
  trial as a nonmatch. Accept only exact end-of-chunk consumption with
  at least two complete UNPACK operations. Do not inspect attribute
  values. Only for a successful first-byte trial, also count whether
  at least two UNPACKs each carry exactly the descriptor's secondary
  count as their element count. Count that chunk once at most.

The four separately accumulated totals record successes for the first-byte,
one-word, one-block and first-byte-with-count-agreement trials in
that order. A single chunk can contribute to several totals.

## Disclosure and interface

The sole invocation is `omega_tool model-stream-coverage <source>`.
Success exits 0, with empty stderr and one newline-terminated JSON object
on stdout. The two exact forms below use synthetic numbers.

```json
{"schema_version":1,"status":"complete","members":64,"chunks":128,"direct":64,"after_word":0,"after_block":64,"count_agreement":32}
{"schema_version":1,"status":"suppressed"}
```

Require at least 32 distinct contributing member occurrences overall.
For each of the four totals, require **both** the matching cohort and
the nonmatching cohort to be empty or supported by at least 32 different
member occurrences each. One member can contribute to each side if its
chunks differ. Repeated chunks in a member count once for that cohort.
If any condition fails, suppress the entire result, including the
denominators. Count agreement is a subset of direct matches. Apply the
same rule to the difference between those totals, counting contributors
to direct matches without count agreement. Store counters only.

No raw fields, histograms, samples, signatures, byte values, paths,
identities, names, labels derived from file suffixes, offsets, per-file
results, archive or scope summaries, or cross-tabulations are permitted
in the output. No files are written. Never report partial counts.

Failure has empty stdout and one stderr line `model-stream-coverage [CODE]`
with a trailing newline. Use exactly the exit values, error codes,
root checks and conditions in the name comparison. A malformed descriptor
is `incomplete`. A nonmatching trial is an observation, never a source
error. No source, scope, member, flag or filter arguments beyond the one
nonempty source path are accepted.

## Resource limits and tests

Keep all tighten-only mounted inventory, path, decoder, read, output,
archive and listing limits from the name comparison. Across the 19 scopes,
read at most 512 MiB. No scope may exceed 4,096 listed files, 4,096
candidates, 65,536 visits, 2,048 archive indexes, 16,384 reads, four
archive nesting levels, 16 MiB of paths, 64 MiB of logical output or
1,048,576 items. Contributions use constant scratch with no retained
payloads or per-member storage. At most 61 chunks per member, 55 blocks
per chunk and three walks of at most 220 commands per chunk are possible.
All measured totals use unsigned 64-bit arithmetic.

Exercise generated fixtures for all three start positions, complete
versus partial walks, count agreement, zero count, unsupported and
truncated commands, interrupt masking, cycle normalization and fill rejection,
each inline length, UNPACK padding, nested archives, absent scopes and all failure classes
that can be produced deterministically. Verify cohorts at 31 and 32
members including a repeated-chunk case, a small complement and a small
direct-only difference. Assert exact stream contents on generated folder
and ISO inputs. Only after the synthetic checks pass may the two local
sources be compared privately.
