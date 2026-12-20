# Mounted model name lookup contract

This is a native loading diagnostic for a local user-supplied source. The
lookup tests name equality only. A unique match is a candidate for a resource
load. It establishes no character, joint, skinning, animation or loadout role.

## Scope and comparison

The operation visits the fixed shared library and every one of the 18
supported mounted level scopes once. Each scope needs at least one indexed
file below its root. A partial selection is unavailable. Lists are only
`.SKL` members accepted by `InspectSklContainer`. Models are only `.SKM`
members accepted by `InspectSkmContainer`. Both suffix checks fold ASCII
case. The other two families in existing inventories never take part in
matching. The adapter uses the validated record ranges internally without
changing either descriptor API or attaching token text to the descriptors.
Each list in the library can see only the library. Each local list can see
its own scope and the library. Another level is never a fallback. The
operation compares nonempty dot-free tokens from validated list records
with the final filename component of validated model members after removal
of the model extension. Comparison folds ASCII letters to uppercase only.
No substring, basename aliasing across extensions, numeric fallback or
first-match precedence is permitted. Tokens are never paths or read requests.
The marker containing a period is outside the comparison.

Every eligible occurrence is classified exactly once. One candidate in
the combined search space yields a unique match. Two or more candidates,
including a local and shared collision, are ambiguous. None is unmatched.
Repeated occurrences are counted separately. Blank records are not queries.
The transient lookup and member identities live only inside the compatibility
adapter. The operation retains no names or payloads on return.

## Output and suppression

The only success forms for `omega_tool model-name-coverage <source>` are
the following single JSON objects. Values below are synthetic examples.

```json
{"schema_version":1,"status":"complete","queries":128,"unique":64,"ambiguous":32,"unmatched":32}
{"schema_version":1,"status":"suppressed"}
```

The fixed minimum cohort is **32 contributing list members** across the
entire operation. A nonzero category must independently contain observations
from at least 32 distinct contributing list members, counted at most once
per category. If either
condition fails, suppress the entire result, including the denominator.
An empty category may report zero in a complete result. There are no
subtotals, owner strings, source identifiers, suffix-derived field labels,
per-record results, file paths, offsets, byte values, signatures or hashes.
The command accepts no level, member or lookup arguments. It never writes
a report to the source tree. Existing one-scope inventories stay separate.

## Bounds and failure

Use the frozen mounted service and existing tighten-only model inventory
limits independently per scope. One operation visits at most 19 fixed
scopes. The aggregate read ceiling is 512 MiB, with no more than 4,096
listed files, 4,096 model candidates, 65,536 visits, 2,048 archive indexes, 16,384 reads and
four nested archive levels in any scope. The stored lookup key is at most
29 ASCII bytes, and each validated list has at most 60 records. Retain
only one scope at a time plus the shared index. Charge temporary lookup
entries against the scope item and output ceilings. Use bounded ordered
lookup. No decoder or archive limit may be widened.

Success exits 0 with exactly one JSON line on stdout and empty stderr.
Failure writes nothing to stdout and exactly one ASCII line to stderr.
The line consists of `model-name-coverage [`, one of the following fixed
categories, `]` and a newline. No additional text is permitted.

| Category | Exit | Condition |
| --- | --- | --- |
| `invalid_args` | 64 | Missing, empty or extra arguments |
| `unsafe_root` | 1 | Source path rejected by the existing path checks |
| `mount_failed` | 2 | The source cannot be opened |
| `missing_scope` | 2 | A required scope has no indexed files below its root |
| `incomplete` | 2 | Enumeration, read, archive or descriptor failure |
| `limit_exceeded` | 2 | A traversal or resource cap interrupts the operation |
| `unavailable` | 2 | Allocation failure or other contained exception |

An inner walker that already reduces a failure to a truncation signal
returns `limit_exceeded`. Neither stream echoes arguments, paths, decoder
messages or offsets. Never publish partial counts.

## Required verification

Use generated fixtures for scope isolation, case folding, exact versus
partial names, duplicate ambiguity, record multiplicity, a cross-scope
collision, limits, absence and malformed data. Check that one list with
many records never satisfies the cohort rule. Test the boundary at 31 and
32 contributing lists, including a single small nonzero category. Exercise
the real CLI on a synthetic source, asserting exact output keys, suppression
and error privacy. Confirm the two local mount types agree privately.
Do not promote lexical matching to a statement about retail runtime behavior.
