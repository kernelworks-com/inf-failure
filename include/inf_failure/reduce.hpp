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
};
// Only SAME_FAILURE with exactly the target signature is accepted.
bool accepts(const Result&, const std::string& target);
// Stage 0 baseline, then ddmin over events (file order kept, IDs never renumbered),
// then separate fresh validation trials of the selected candidate.
Reduction reduce(const Trace&, const std::string& target = "stale-generation",
                 const Runner& runner = reference_runner, std::size_t validation_trials = 3);
const char* name(Phase);
// IFL version 1 trial ledger; see docs/REFERENCE.md.
void write_ledger(std::ostream&, const Reduction&);
} // namespace inf_failure
