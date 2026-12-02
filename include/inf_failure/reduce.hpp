#pragma once

#include "inf_failure/replay.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <iosfwd>
#include <string>
#include <vector>

namespace inf_failure {
// A runner executes one candidate trace from fresh state against a target signature.
// Runners must not carry state between calls; an exception is recorded as INCONCLUSIVE.
using Runner = std::function<Result(const Trace&, const std::string& target)>;
// External replay on the CPU reference harness: every call is an independent replay().
Result reference_runner(const Trace&, const std::string& target);

enum class Phase { baseline, search, validation };
// ddmin: ordinary delta debugging over events (the default and the baseline).
// dependency: dependency-aware deletion over groups of coupled events; see docs/REFERENCE.md.
enum class Strategy { ddmin, dependency };
struct Trial {
  std::uint64_t sequence{};
  Phase phase{};
  Result result{Verdict::invalid, {}, {}, {}};
  bool accepted{};
  std::vector<std::uint64_t> kept;  // event IDs of the candidate, in file order
};
struct Reduction {
  std::string target;
  std::size_t input_events{};
  Trace trace;  // selected result; the unmodified input when the baseline is rejected
  std::vector<Trial> trials;
  std::size_t validation_successes{}, validation_trials{};
  Strategy strategy{Strategy::ddmin};
  // Generated candidates that were never sent to the runner (always zero for ddmin), by reason:
  // not closed under the removal rules, empty, or identical to an already executed candidate.
  std::size_t prerejected{}, unclosed{}, empty{}, duplicate{};
};
// Only SAME_FAILURE with exactly the target signature is accepted.
bool accepts(const Result&, const std::string& target);
// Stage 0 baseline, then the search strategy over events (file order kept, IDs never
// renumbered), then separate fresh validation trials of the selected candidate.
Reduction reduce(const Trace&, const std::string& target = "stale-generation",
                 const Runner& runner = reference_runner, std::size_t validation_trials = 3,
                 Strategy strategy = Strategy::ddmin);
// True when CANDIDATE keeps a subsequence of INPUT's events (matched by ID) that is closed under
// the dependency strategy's removal rules: no kept event loses something it requires.
bool dependency_closed(const Trace& input, const Trace& candidate);
const char* name(Phase);
const char* name(Strategy);
// IFL version 1 trial ledger; see docs/REFERENCE.md.
void write_ledger(std::ostream&, const Reduction&);
} // namespace inf_failure
