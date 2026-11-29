# Technical reference

Start with the [quick start](../README.md) to run the examples.

## Reference trace contract

The whitespace-delimited format starts with
`IFF VERSION COMPLETE DROPPED ENVIRONMENT EVENT_COUNT`. Version 1 supports only
`cpu-reference-v1`. Each event line contains
`ID KIND ALLOCATION GENERATION OPERATION STATE DEPENDENCY_COUNT [DEPENDENCIES...]`.
Identifiers and counters are unsigned decimal; state/signature names are nonempty
whitespace-free strings. Supported kinds are `allocate`, `schedule`, `retire`,
`reuse`, `consume`, and `assertion`. Assertions use zero allocation, generation,
and operation fields, with the signature in STATE. Other event kinds require
nonzero allocation/generation; schedule/consume also require a unique operation.

Events execute in file order. Dependencies must point to earlier, unique events;
this fixture format does not infer ordering across processes. Allocation generation
advances exactly once on reuse. Retirement deliberately permits an outstanding
read, and reuse models the planted allocator bug. Consumers retain the scheduled
identity, so a later physical generation produces a `stale-generation` witness.
Several readers may legally share one immutable state. The first observed failure
sets the signature; malformed lifecycle events anywhere make the trial invalid.
Missing reads at the end, incomplete capture, or dropped records are inconclusive.
The full-model semantic descriptor and engine environment manifest are deferred.

## Reduction

`inf-failure reduce INPUT OUTPUT [SIGNATURE] [--ledger FILE]` runs ordinary
delta debugging (ddmin, Zeller and Hildebrandt) over the events of one trace.
This is an established technique, included as a baseline; it knows nothing
about dependencies or allocation lifetimes.

1. Baseline: the unmodified input is replayed once. Unless it is `SAME_FAILURE`
   for the target (default `stale-generation`), nothing is reduced, OUTPUT is not
   written, the baseline verdict is printed, and the exit code is that verdict's.
2. Search: candidates are subsets of the current events in their original file
   order, with original event IDs (no renumbering). Each round splits the current
   events into n contiguous parts and tests each part, then (for n > 2) each
   complement; the first passing candidate is adopted (n resets to 2 after a part,
   becomes max(n - 1, 2) after a complement). With no progress n doubles, up to the
   number of events; the search ends when single-event parts and complements all
   fail. Results are not cached, so an identical candidate can be run again.
3. Validation: the selected candidate is replayed three more times as separate
   validation trials. OUTPUT is written only if all three are `SAME_FAILURE`.

A candidate is accepted only when the runner returns `SAME_FAILURE` with exactly
the target signature. `NO_MATCH`, `DIFFERENT_FAILURE`, `INVALID`, and `INCONCLUSIVE`
are rejections and are still recorded. A candidate that drops an event another
event depends on is `INVALID`. Every trial uses a fresh runner call; the CPU
reference runner keeps no state between calls. The search is deterministic.

The result is 1-minimal relative to single-event deletion: removing any one
remaining event does not give `SAME_FAILURE`. It is not guaranteed to be the
smallest reproducer. Events that can only be removed together, such as a read
schedule and its consume, can survive when the search never tests them as one
part. The shared readers in `fixtures/long.iff` start after the stale consume for
this reason, and the test suite counts generated traces that keep unrelated events.
The fixture's interleaving was also picked so that plain ddmin ends at the five
witness events. It shows that the workflow runs end to end; it is not a measure of
how far ddmin reduces traces in general.

On success the command prints one line, for example
`SAME_FAILURE signature=stale-generation events=158->5 trials=1663 validation=3/3`,
where `trials` counts baseline, search, and validation trials.

## Trial ledger

`--ledger FILE` writes every trial to a new file (an existing file is never
overwritten), including when the baseline is rejected. Ledgers stay local and are
not part of bundles. The format is whitespace-delimited text, one line each:

```text
IFL 1 TARGET INPUT_EVENT_COUNT
SEQ PHASE VERDICT ACCEPTED SIGNATURE_COUNT [SIGNATURE] KEPT_COUNT [EVENT_IDS...]
```

SEQ starts at 1 and increases by one per trial. PHASE is `baseline` (always the
first row), `search`, or `validation` (the last rows). VERDICT is one of the five
verdict names. ACCEPTED is `1` only for `SAME_FAILURE` with the target signature.
SIGNATURE_COUNT is `0` when no failure was observed, otherwise `1` followed by the
observed signature. EVENT_IDS are the candidate's event IDs in file order.

## Reproducer bundle

`inf-failure bundle TRACE DIR [SIGNATURE] [--origin synthetic|redacted|unredacted]`
refuses if DIR exists. It replays TRACE from fresh state and, unless the result is
`SAME_FAILURE` for the target, creates nothing and exits with that verdict's code.
It then runs three fresh validation trials, which must all match, and creates DIR:

| File | Contents |
|---|---|
| `case.iff` | The trace in canonical IFF serialization. |
| `MANIFEST` | Case description, described below. |
| `REPRODUCE.md` | Checksum and verify commands with the expected output. |
| `SHA256SUMS` | `sha256sum` format for the three files above. |

`MANIFEST` is text with exactly these lines in this order, each `key value` with a
single space and a whitespace-free value, ending with a newline:

```text
IFB 1
tool-version 0.1.0
environment cpu-reference-v1
replay-mode external-replay-cpu-reference-harness
target-signature stale-generation
expected-verdict SAME_FAILURE
expected-witness 8,24,25,48,54
event-count 5
origin synthetic
validation 3/3
```

`replay-mode` says the case is replayed externally, from fresh state, on the CPU
reference harness; it is not an engine replay. `expected-witness` lists event IDs
separated by commas. `origin` is `unspecified` unless `--origin` is given.
`validation` is fresh validation successes/trials at export time.

`SHA256SUMS` has one line per file, `DIGEST  NAME` (lowercase hex, two spaces),
so `sha256sum -c SHA256SUMS` or `shasum -a 256 -c SHA256SUMS` can check it without
inf-failure.

`inf-failure verify DIR` checks that `SHA256SUMS` lists exactly `MANIFEST`,
`REPRODUCE.md`, and `case.iff`, with no absolute paths, directory separators, or
duplicates, and that each digest matches. It parses `MANIFEST` strictly, checks the
event count, replays `case.iff` from fresh state against `target-signature`, and
requires the manifest's witness. It prints one line in the `replay` style and uses
the same exit codes. Checksum, listing, manifest, or witness problems are
`INVALID` (3). Files in DIR that `SHA256SUMS` does not list are ignored.
A passing verify is evidence that the signature reproduces on the CPU reference
harness, not proof of an identical root cause.

## Relationship to existing work

Failure reduction and concurrency replay are established fields. Relevant work
includes [LEAN](https://2012.splashcon.org/details/splash-2012-OOPSLA-Research-Papers/48/LEAN-simplifying-concurrency-bug-reproduction-via-replay-supported-execution-reducti),
[DEMi](https://github.com/NetSys/demi),
[GRIEF](https://arxiv.org/abs/2605.11202), and the
[PyTorch AOTInductor minifier](https://docs.pytorch.org/docs/main/user_guide/torch_compiler/torch.compiler_aot_inductor_minifier.html).
The project does not claim global novelty. Its proposed inference-specific
mechanisms require implementation and comparison with prior approaches.
