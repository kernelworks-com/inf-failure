# inf-failure

**Replay a recorded failure and check whether the same failure signature returns.**

inf-failure is a local C++ tool for developing reproducible inference failure
cases. It distinguishes a matching failure from a different failure, invalid
input, and incomplete evidence—so an unrelated crash does not count as a successful
reproduction.

**Available today:** an experimental CPU reference replayer with synthetic cache
lifetime fixtures, a reducer (ordinary ddmin over events, or dependency-aware
deletion with `--strategy dependency`) with a trial ledger, and checksummed
reproducer bundles that a fresh process can verify.
Real serving-engine adapters are future work. This version does not replay
arbitrary production logs.

## Try a failing case

You need a C++20 compiler and CMake 3.20+. No GPU or model download is required.
See [build help](docs/BUILDING.md) if your tools are missing or compilation fails.

```sh
git clone https://github.com/kernelworks-com/inf-failure.git
cd inf-failure
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 2
./build/inf-failure replay fixtures/stale.iff
```

Already in the repository? Start at the `cmake` command. Expected output:

```text
SAME_FAILURE signature=stale-generation witness=1,2,3,4,5, detail=observed reference invariant violation
```

In this fixture, a reader expects the original state, but its allocation has been
retired and reused before the read finishes. The witness lists the event IDs that
show that sequence. `SAME_FAILURE` exits with code **0**: the requested failure was
successfully reproduced.

Compare it with safe sharing:

```sh
./build/inf-failure replay fixtures/benign.iff
```

```text
NO_MATCH signature= witness= detail=reference replay completed
```

This command exits with code **1** because the target failure was absent. That is
the expected result for this fixture, not a tool crash.

## Reduce a longer case and export it

`fixtures/long.iff` hides the same stale read among 158 legal events and a later,
different assertion. Reduce it, bundle the result, and verify the bundle:

```sh
./build/inf-failure reduce fixtures/long.iff build/reduced.iff --ledger build/ledger.ifl
./build/inf-failure bundle build/reduced.iff build/case --origin synthetic
./build/inf-failure verify build/case
```

```text
SAME_FAILURE signature=stale-generation events=158->5 trials=1663 validation=3/3
SAME_FAILURE signature=stale-generation witness=8,24,25,48,54, detail=bundle exported; validation=3/3
SAME_FAILURE signature=stale-generation witness=8,24,25,48,54, detail=observed reference invariant violation
```

Only candidates that still give `SAME_FAILURE` for the target are accepted; every
executed trial, including rejected ones, is in the ledger. The result is 1-minimal relative
to single-event deletion, not necessarily the smallest case. This fixture is laid out
so that plain ddmin reaches the five witness events; when unrelated read pairs are
mixed through the failure it stops earlier and keeps them. `--strategy dependency`
removes events that the trace ties together (dependencies, read pairs, allocation
lifecycles) as one group; on `fixtures/interleaved.iff` it kept 5 of 148 events
where ddmin kept 30 (synthetic traces, measured on one machine; see the
[reference](docs/REFERENCE.md#reduction)). `build/case` holds the
trace, a manifest, instructions, and `SHA256SUMS`; any edit makes `verify` report
`INVALID`. Ledgers are local files and are not included in bundles.

## Use the CLI

```sh
# Replay a file; the default target is stale-generation.
./build/inf-failure replay fixtures/stale.iff

# Check for a specific signature.
./build/inf-failure replay fixtures/stale.iff scheduler-assert

# Write a fresh synthetic fixture to a new file.
./build/inf-failure fixture stale build/my-case.iff
./build/inf-failure replay build/my-case.iff

# Reduce, export, and verify (the default target is stale-generation).
./build/inf-failure reduce INPUT OUTPUT [SIGNATURE] [--ledger FILE] [--strategy ddmin|dependency]
./build/inf-failure bundle TRACE DIR [SIGNATURE] [--origin synthetic|redacted|unredacted]
./build/inf-failure verify DIR
./build/inf-failure --version
```

`inf-failure reduce-external` reduces a plain line file with a runner command you
supply (Linux and macOS; see the [reference](docs/REFERENCE.md#external-runner-reduction)).

The fixture command accepts `stale`, `benign`, `long`, or `interleaved`. No command overwrites an
existing file or directory. Each replay starts from fresh reference state. If a
trace does not first replay `SAME_FAILURE`, `reduce` and `bundle` write nothing and
exit with that verdict's code.

| Verdict | Meaning | Exit code |
|---|---|---|
| `SAME_FAILURE` | The observed signature matches the target. | 0 |
| `NO_MATCH` | Replay completed without that failure. | 1 |
| `DIFFERENT_FAILURE` | A different failure was observed first. | 2 |
| `INVALID` | Input, prerequisites, or environment are unsupported or malformed. | 3 |
| `INCONCLUSIVE` | Recording or completion evidence is missing. | 4 |

A matching signature is evidence of reproduction, not proof of an identical root
cause. The first observed failure determines the signature; invalid lifecycle
input anywhere invalidates the trial.

## Create a reference case

Start with the [included fixtures](fixtures) and the [trace-format reference](docs/REFERENCE.md).
Events describe allocation, read scheduling, retirement, reuse, consumption, and
explicit assertions. Dependencies must point to earlier events. Incomplete
recordings remain inconclusive.

The [C++ API](include/inf_failure/replay.hpp) supports embedding the same validator
and replayer. Current cases use the `cpu-reference-v1` environment; a trace from a
real engine needs an adapter that has not been implemented yet.

The next planned capabilities are state-aware reduction and one validated engine
integration. There is no GPU support or performance claim in the current
prototype. See the [reference](docs/REFERENCE.md) for reduction, ledger, and
bundle formats.

## Tests and feedback

```sh
ctest --test-dir build --output-on-failure --no-tests=error
```

Tests cover failure matching, invalid dependencies, generation reuse, missing
evidence, reduction properties, bundle tampering, and the full reduce, bundle, and
verify workflow in fresh processes. See
[CI details](.github/CI.md) for build checks and source delivery.
Prebuilt command-line bundles are on the
[releases page](https://github.com/kernelworks-com/inf-failure/releases); changes
are listed in the [changelog](CHANGELOG.md).

[Report a problem](https://github.com/kernelworks-com/inf-failure/issues) with a
synthetic case, the command you ran, and the expected verdict. Keep customer
captures and model artifacts private.

inf-failure is an independent [Kernelworks](https://github.com/kernelworks-com)
project; no sibling project is required. Licensed under [Apache-2.0](LICENSE).
