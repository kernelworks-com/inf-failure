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

`inf-failure reduce INPUT OUTPUT [SIGNATURE] [--ledger FILE] [--strategy ddmin|dependency]`
reduces the events of one trace. Two search strategies share the same baseline,
acceptance rule, ledger, and validation:

- `ddmin` (the default): ordinary delta debugging (ddmin, Zeller and Hildebrandt)
  over events. It knows nothing about dependencies or allocation lifetimes and is
  kept unchanged as the baseline.
- `dependency`: dependency-aware deletion. It groups events that the trace itself
  ties together and removes them together, in the spirit of hierarchical and
  grouped delta debugging. This is an established idea, not a new one.

1. Baseline: the unmodified input is replayed once. Unless it is `SAME_FAILURE`
   for the target (default `stale-generation`), nothing is reduced, OUTPUT is not
   written, the baseline verdict is printed, and the exit code is that verdict's.
2. Search, with the chosen strategy (below). Candidates are subsequences of the
   input in original file order, with original event IDs (no renumbering).
3. Validation: the selected candidate is replayed three more times as separate
   validation trials. OUTPUT is written only if all three are `SAME_FAILURE`.

A candidate is accepted only when the runner returns `SAME_FAILURE` with exactly
the target signature. `NO_MATCH`, `DIFFERENT_FAILURE`, `INVALID`, and `INCONCLUSIVE`
are rejections and are still recorded. A candidate that drops an event another
event depends on is `INVALID`. Every executed trial uses a fresh runner call; the
CPU reference runner keeps no state between calls. Both searches are deterministic.

### ddmin search

Each round splits the current events into n contiguous parts and tests each part,
then (for n > 2) each complement; the first passing candidate is adopted (n resets
to 2 after a part, becomes max(n - 1, 2) after a complement). With no progress n
doubles, up to the number of events; the search ends when single-event parts and
complements all fail. Results are not cached, so an identical candidate can be run
again.

### Dependency-aware search

Removal rules. The search derives an implication "if event X is removed, event Y
must be removed too" from the trace alone, never from the failure witness:

1. Dependencies: an event goes when any event it lists as a dependency goes.
2. Operation pairing: the `schedule` and `consume` with the same operation ID go
   together, in both directions.
3. Allocation: removing the `allocate` of an allocation removes every event of
   that allocation.
4. Reuse chain: removing the `reuse` that starts generation g of an allocation
   removes every event of that allocation with generation g and the `reuse` that
   starts generation g + 1, so the rest of the chain follows. Removing the `retire`
   of generation g removes the `reuse` that starts generation g + 1.

The closure of a set of events is that set plus everything these rules reach,
transitively. A candidate is *closed* when no kept event is reached from a removed
one. Rules 3 and 4 follow the reference harness's lifecycle checks: an event of an
allocation needs its `allocate`, generation g needs its `reuse`, and a `reuse`
needs the `retire` before it. Consumes of an older generation that run after a
reuse (the stale read) are not removed with that reuse; they belong to their own
generation. Rule 2 covers both an orphaned `consume` (`INVALID`) and an orphaned
`schedule` (an outstanding read, `INCONCLUSIVE`). Assertions are tied to other
events only by their own dependencies.

For an input that replays without `INVALID` or `INCONCLUSIVE`, a subsequence is
closed exactly when the reference harness replays it as neither `INVALID` nor
`INCONCLUSIVE`: each rule is required by the harness, and together they cover every
lifecycle check. The test suite checks this on every single-event deletion and on
pseudo-random subsequences of each fixture and of 150 generated traces. A runner
other than the reference runner may have different rules; for it the closure is
an assumption, not a fact.

Search. Events whose removal implies each other (for example a schedule/consume
pair, or a cycle through dependencies) form one group. ddmin, with the same n
schedule as above, runs over the groups in order of their first event. "Keep part
P" is the current events minus the closure of all other parts, and "remove part P"
is the current events minus the closure of P, so every candidate is closed by
construction and coupled events are removed together. A final single-event pass
then tries deleting each remaining event alone, repeating until nothing changes.

Pre-check. Before a candidate reaches the runner it is rejected without running if
it is empty, not closed (this happens only in the single-event pass), or identical
to a candidate already executed in this search (whose rejection is reused; an
accepted candidate becomes the current events, so it is never proposed again).
Pre-rejected candidates are not trials: they do not appear in the ledger and are
not counted in `trials`; the summary line reports their number separately.

### Result

The result is 1-minimal relative to single-event deletion: removing any one
remaining event does not give `SAME_FAILURE` from the reference harness. For the
dependency strategy this holds because, there, a non-closed deletion is always
`INVALID` or `INCONCLUSIVE`, an empty trace is `NO_MATCH`, and a repeated candidate
gets the same verdict; with another runner it holds only among closed deletions.
Neither strategy is guaranteed to find the smallest reproducer, and neither is
guaranteed to return a result no larger than the other's.

Plain ddmin can keep unrelated events that can only be removed together, such as a
read schedule and its consume, when the search never tests them as one part. The
shared readers in `fixtures/long.iff` start after the stale consume for this
reason, and its interleaving was picked so that plain ddmin ends at the five
witness events. `fixtures/interleaved.iff` (148 events) uses the same witness and
later assertion, but lays out the witness chain, eight reuse chains, and five
shared-reader allocations with a fixed round-robin rule (one step of every chain
per round), so the readers' schedules and consumes straddle the witness. No seed
or layout was tuned for either strategy.

Measured on the synthetic CPU reference traces with Apple Clang 17 on macOS arm64
(trial counts include the baseline and three validation trials):

| Trace | Strategy | Events | Executed trials | Pre-rejected |
|---|---|---|---|---|
| `long.iff` | ddmin | 158 -> 5 | 1663 | - |
| `long.iff` | dependency | 158 -> 5 | 17 | 9 |
| `interleaved.iff` | ddmin | 148 -> 30 | 1500 | - |
| `interleaved.iff` | dependency | 148 -> 5 | 25 | 23 |

The trial counts are not like for like: ddmin runs a repeated candidate again,
while the dependency strategy skips candidates it has already run and counts them
as pre-rejected.

Over the 150 generated traces of the test suite, ddmin reduced 56 of 116 fixed-size
plants to the plant alone and dependency-aware deletion 116 of 116; the dependency
result was smaller in 84 traces, equal in 66, and larger in none. These are small
synthetic traces built from the same event kinds the rules describe, so they do
not predict results on other traces or on a real engine.

Limits. The rules are specific to the IFF version 1 event kinds and to what the
reference harness checks. A closed candidate can still be `NO_MATCH` or a
`DIFFERENT_FAILURE` (for example, removing the whole witness allocation leaves the
later assertion); only the runner decides. Reusing a rejection for a repeated
candidate assumes the runner answers the same way for the same candidate.
Dependencies that a trace does not record cannot be grouped.

On success the command prints one line. With the default strategy (or
`--strategy ddmin`) it is, for example,
`SAME_FAILURE signature=stale-generation events=158->5 trials=1663 validation=3/3`.
With `--strategy dependency` it is
`SAME_FAILURE signature=stale-generation strategy=dependency events=158->5 trials=17 prerejected=9 validation=3/3`.
`trials` counts executed baseline, search, and validation trials and equals the
number of ledger rows; `prerejected` counts candidates the pre-check rejected
without running.

## Trial ledger

`--ledger FILE` writes every executed trial to a new file (an existing file is never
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

## External runner reduction

```text
inf-failure reduce-external INPUT OUTPUT SIGNATURE [--ledger FILE] [--timeout SECONDS] -- COMMAND [ARGS...]
```

reduces a plain text file with a runner command that you supply, instead of the CPU
reference harness. For example:

```sh
inf-failure reduce-external steps.txt reduced.txt my-signature --ledger trials.ifl -- ./my-runner.sh --verbose
```

Input. Each line of INPUT is one removable unit, except blank lines (empty or only
whitespace) and lines whose first character is `#`, which are always kept and are
not units. A unit's ID is its 1-based line number in INPUT, counting every line,
kept ones included. An INPUT without units is `INVALID` (exit code 3) and nothing
is written. A line includes its terminator, so `\r\n` endings and a missing final
newline are preserved.

Candidates. A candidate is INPUT with some units removed: the kept lines and the
remaining units in their original order, each byte for byte as in INPUT. For every
trial the candidate is written to a new file created with `mkstemp` in `$TMPDIR`
(or `/tmp`), which is removed when the trial ends. If inf-failure itself is killed
during a trial, that file can remain.

Runner. Every trial starts `COMMAND [ARGS...] CANDIDATE_FILE` as a new process. No
shell is involved: each argument is passed exactly as given, and COMMAND is looked
up in `PATH` unless it contains a `/`. The candidate path is always the last
argument. The runner inherits the environment, plus `INF_FAILURE_TARGET=SIGNATURE`
(replacing any inherited value). Its standard input is `/dev/null`, and its standard
output and error are discarded (sent to `/dev/null`) so that inf-failure's own
output stays one line; a runner that needs logs must write them to a file itself.
The runner's exit code is the verdict:

| Runner result | Verdict | Signature recorded |
|---|---|---|
| exit 0 | `SAME_FAILURE` | SIGNATURE |
| exit 1 | `NO_MATCH` | none |
| exit 2 | `DIFFERENT_FAILURE` | `unreported` |
| exit 3 | `INVALID` | none |
| exit 4 | `INCONCLUSIVE` | none |
| any other exit code, killed by a signal, could not be started, or timed out | `INCONCLUSIVE` | none |

A runner cannot report which other failure it saw; a different failure is recorded
as `unreported`.

Timeout. `--timeout SECONDS` is a positive integer (default 300, at most
2147483647). Each runner is started in its own process group. When the time runs
out, that process group is sent `SIGKILL`, the runner is reaped, and the trial is
`INCONCLUSIVE`. Processes that the runner moved out of its process group are not
killed. Because the runner has its own process group, a terminal interrupt
(Ctrl-C) stops inf-failure but is not delivered to a runner that is still running.

Search. The flow is that of `reduce`, with ordinary ddmin over units only (the
library `reduce` with `Strategy::ddmin`; `--strategy` is not accepted). The
unmodified INPUT is the baseline: unless it is `SAME_FAILURE`, its verdict is
printed, OUTPUT is not written, and the exit code is that verdict's. Then ddmin
runs, and the selected candidate is run three more times as validation trials.
OUTPUT, the selected candidate's text, is written only if all three are
`SAME_FAILURE`. OUTPUT and the ledger are never overwritten: an existing file makes
the command `INVALID` before any trial. On success it prints one line, for example
`SAME_FAILURE signature=my-signature events=8->2 trials=31 validation=3/3 runner=external`,
where `events` counts units. `--ledger` writes the unchanged `IFL 1` format
(above): INPUT_EVENT_COUNT is the number of units and the IDs are line numbers.

Limits.

- inf-failure runs whatever command it is given, with your permissions.
- It cannot check that the runner starts every trial from fresh state; that is the
  runner's contract. A runner that keeps state between trials, or answers the same
  candidate differently, can make the search keep or drop the wrong lines; the
  validation trials check only the final result.
- Only ddmin is available. The dependency strategy needs the IFF event kinds.
- `bundle` and `verify` cover only CPU reference cases; there is no bundle for an
  external case.
- Tested only with small shell-script runners in the test suite. No support for any
  inference engine is claimed.
- Linux and macOS only (POSIX process functions); Windows is not supported.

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
