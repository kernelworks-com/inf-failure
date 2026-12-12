# Changelog

All notable changes to this project are documented here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/). inf-failure is in an
experimental 0.x series: the command line, the file formats, and the C++ API may
change between releases.

## [Unreleased]

## [0.2.0]

### Added

- `inf-failure reduce ... --strategy ddmin|dependency`. The default, `ddmin`, is
  unchanged, including its summary line. `dependency` is dependency-aware deletion:
  events tied by dependencies, schedule/consume pairing, or allocation lifecycle are
  removed together, so every candidate it runs is closed under those rules, and a
  final single-event pass keeps the result 1-minimal relative to single-event
  deletion. Candidates rejected before running are not trials; the summary line
  reports them as `prerejected=N` and the ledger format is unchanged.
- `inf-failure fixture interleaved FILE` and `fixtures/interleaved.iff`: 148 events
  with shared readers and reuse chains interleaved round-robin through the stale
  read, and the same later assertion as `long`. On the synthetic CPU reference
  traces, measured on macOS arm64, ddmin reduced it to 30 events in 1500 trials and
  `--strategy dependency` to 5 events in 25 trials (23 candidates pre-rejected).
- C++ API: `Strategy` and an optional strategy argument to `reduce`, and
  `dependency_closed` to check a candidate against the removal rules.
- `inf-failure reduce-external INPUT OUTPUT SIGNATURE [--ledger FILE]
  [--timeout SECONDS] -- COMMAND [ARGS...]`: ordinary ddmin over the lines of a
  plain text file (blank lines and `#` lines are always kept), with a runner
  command that is started without a shell as a new process for every trial, gets
  the candidate file as its last argument and the target in `INF_FAILURE_TARGET`,
  and reports the verdict as its exit code (0-4; anything else, a signal, a failed
  start, or the timeout, default 300 seconds, is `INCONCLUSIVE`). Runner output is
  discarded. Same baseline, validation, ledger, and no-overwrite rules as `reduce`;
  the summary line ends with `runner=external`. Linux and macOS only. Tested with
  small shell-script runners only; the runner is responsible for starting each
  trial from fresh state.
- C++ API: `inf_failure/external.hpp` (`parse_lines`, `unit_trace`,
  `candidate_text`, `run_external`, `external_runner`).

## [0.1.0]

First release. Everything here runs on the built-in CPU reference harness with
synthetic traces. No serving engine or GPU is supported or was tested.

### Added

- `inf-failure replay FILE [SIGNATURE]`: validates an IFF version 1 trace and
  replays it from fresh state. The result is one of five verdicts
  (`SAME_FAILURE`, `NO_MATCH`, `DIFFERENT_FAILURE`, `INVALID`, `INCONCLUSIVE`),
  each with its own exit code, and a witness of event IDs for a match.
- `inf-failure fixture stale|benign|long FILE`: writes a synthetic trace. `stale`
  is a read that finishes after its allocation was retired and reused, `benign`
  is legal shared reading, and `long` puts the stale read among 158 events with a
  later, different assertion.
- `inf-failure reduce INPUT OUTPUT [SIGNATURE] [--ledger FILE]`: ordinary ddmin
  over the events of a trace. A candidate is accepted only when it still gives
  `SAME_FAILURE` for the target, and the selected result is replayed three more
  times before it is written. The result is 1-minimal relative to single-event
  deletion, not the smallest possible case.
- Trial ledger (`IFL 1`): every baseline, search, and validation trial, including
  rejected candidates.
- `inf-failure bundle TRACE DIR [SIGNATURE] [--origin ...]` and
  `inf-failure verify DIR`: a reproducer directory with the trace, a manifest
  (`IFB 1`), instructions, and `SHA256SUMS`, and a command that checks the
  checksums and replays the case in a fresh process.
- `inf-failure --version`.
- Release bundles of the command-line tool for Linux x86-64, Linux arm64, and
  macOS arm64, and a source archive, each with a SHA-256 checksum.

### Known limits

- ddmin knows nothing about dependencies. Events that can only be removed
  together, such as a read schedule and its consume, can stay in the result.
  `fixtures/long.iff` is laid out so that plain ddmin reaches the five witness
  events; that is not a general reduction figure.
- A matching signature is evidence of reproduction, not proof of an identical
  root cause.
- Tested on Ubuntu 24.04 (GCC 13, and Clang 18 with address and undefined-behavior
  sanitizers) and macOS 15 (Apple Clang) in CI. Windows is not tested.
- Release bundles are not signed or notarized. The library and header are not
  installed.

[Unreleased]: https://github.com/kernelworks-com/inf-failure/compare/v0.2.0...HEAD
[0.2.0]: https://github.com/kernelworks-com/inf-failure/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/kernelworks-com/inf-failure/releases/tag/v0.1.0
