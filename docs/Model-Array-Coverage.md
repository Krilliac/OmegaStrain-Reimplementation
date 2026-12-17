# Mounted model array check

The question is whether more than one UNPACK supplies equally long
arrays in a validated chunk. Two arrays can agree in length without
describing the same vertices. A strip with one vertex per entry and
no restarts would have two fewer triangles than entries. We test that
arithmetic without assuming the table counts triangles.

## Fixed source and reader

Use the same 19 frozen mounted scopes, archive walk, ASCII extension
test, deterministic ordering and validated model members as the
[stream check](Model-Stream-Coverage.md). Count mounted occurrences.
Every validated member contributes once and every descriptor-bounded
chunk contributes once. Exclude table and trailing padding.

Read from the first byte only, using the stream check's exact command
subset, lengths, count normalization, cycle handling and interrupt mask.
Require complete consumption and at least two UNPACKs. A trial that
does not pass contributes to the denominator only. Never recover a
prefix or consume data from a neighboring chunk. The other two start
positions remain exclusive to the earlier command.

For each complete UNPACK retain the range of its inline data without
word padding, component width, number of components, element count and
unsigned flag. Retain only offsets relative to this chunk in a bounded
in-memory descriptor. Do not execute commands, apply register state or
retain any span after processing the chunk.

## Counts and ordering

Each predicate contributes zero or one per chunk. In every case use
at least three elements. Evaluate lengths before choosing any array.

1. `paired` requires two distinct UNPACK commands with equal element
   counts. Equal shapes are allowed.
2. `plus_two` requires such a pair with element count equal to the
   descriptor's secondary count plus two. Other pairs are immaterial.
3. `level_pair` requires exactly one possible combination of a
   three-component 16-bit UNPACK and a two-component 16-bit UNPACK
   with an equal element count. Consider all eligible lengths and
   either command order. Multiple combinations are ambiguous and
   contribute zero to this and the remaining predicates. These shapes
   are drawn from the existing level reader. No role is assigned.
4. `level_plus_two` requires that unique combination's own length to
   equal the secondary count plus two.
5. `nondegenerate` requires the unique combination and at least one
   consecutive triple of rows with nonzero area in both arrays at the
   same indices. This test is independent of `level_plus_two`.

For the area test, unpack each lane as a little-endian 16-bit integer.
Use the unsigned interpretation when bit 6 of the command's second byte
is set. Otherwise use two's complement. Keep the rows in command data
order. Compare the cross product of the two differences from the first
row to zero in three dimensions and the signed determinant to zero in
two dimensions. Use signed 64-bit products and differences. This test
addresses only the raw arrays. It cannot prove vertex or texture
coordinates, topology, skinning, a pose, a transform or a character.

## Output and suppression

The only invocation is `omega_tool model-array-coverage <source>`.
A successful command exits 0, writes no stderr and prints exactly one
newline-terminated JSON object on stdout. The two possible shapes are
shown with synthetic counts.

```json
{"schema_version":1,"status":"complete","members":64,"chunks":128,"paired":96,"plus_two":64,"level_pair":64,"level_plus_two":32,"nondegenerate":64}
{"schema_version":1,"status":"suppressed"}
```

Require at least 32 contributing member occurrences. For disclosure
only, keep the set of distinct five-predicate outcomes observed within
a member. Count that member at most once per observed outcome, including
the all-false outcome. If any observed outcome is supported by fewer
than 32 members, suppress the whole report including denominators.
This covers nonempty matching and nonmatching cohorts, intersections
and differences. Never print the internal outcome counts.

On failure write nothing to stdout. Write exactly
`model-array-coverage [CODE]` followed by one newline to stderr.
Use the [name comparison](Model-Name-Coverage.md) categories, exit codes
and source checks. Malformed descriptors and impossible internal ranges
are `incomplete`. Unsupported or truncated command streams are nonmatches.
No reports, partial results, individual identities, raw values, payloads,
paths, member names, signatures, offsets, histograms, raw-field labels or
per-source subdivisions may be emitted. The command writes no files.

## Limits and verification

Keep the stream check's full tighten-only limits, including the 512 MiB
aggregate read cap, 4,096 listed files, 4,096 candidates, 65,536 visits,
2,048 archive indexes, 16,384 reads, four archive levels, 16 MiB of paths,
64 MiB of logical output and 1,048,576 items per scope. At most 61 chunks
per member, 880 bytes per chunk, 220 command words and 110 UNPACKs per
walk. Use at most 256 elements per array, at most 110 squared pair
comparisons per chunk and 32 outcome counters. Use unsigned 64-bit
report totals. New scratch is fixed, below 32 KiB per active walk.
No per-member heap storage beyond existing traversal and decoding.

Before using an owner source, test generated examples for complete and
partial consumption, padding, maxima, zero count, sign and unsigned
boundaries, equal and mismatched counts, the plus-two relation, order,
ambiguity, noncollinearity, large products, different valid triples,
cohorts of 31 and 32, repeated chunks and a small intersection. Use
generated directory and ISO inputs for exact success and suppression,
deterministic typed failures, privacy and source immutability. Preserve
the two earlier command outputs. Keep all owner measurements local.
