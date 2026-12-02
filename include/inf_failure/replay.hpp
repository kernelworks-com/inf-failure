#pragma once

#include <cstdint>
#include <iosfwd>
#include <string>
#include <vector>

namespace inf_failure {
enum class Kind { allocate, schedule, retire, reuse, consume, assertion };
enum class Verdict { same_failure, no_match, different_failure, invalid, inconclusive };
struct Event {
  std::uint64_t id{};
  Kind kind{};
  std::uint64_t allocation{}, generation{}, operation{};
  std::string state;
  std::vector<std::uint64_t> dependencies;
};
struct Trace {
  unsigned version{1};
  bool complete{true};
  std::uint64_t dropped{};
  std::string environment{"cpu-reference-v1"};
  std::vector<Event> events;
};
struct Result {
  Verdict verdict;
  std::string signature;
  std::string detail;
  std::vector<std::uint64_t> witness;
};
// The CPU fixture executes the supplied total order, validating explicit prerequisites.
// It intentionally permits reuse with an outstanding read to model a planted bug.
Result replay(const Trace&, const std::string& target = "stale-generation");
Trace read_trace(std::istream&);
void write_trace(std::ostream&, const Trace&);
Trace fixture(bool benign);
// 158 deterministic events: the stale-generation witness among legal unrelated lifecycles
// and shared readers, followed later by a scheduler-assert assertion.
Trace long_fixture();
// 148 deterministic events: the same witness and later assertion, with shared readers and reuse
// chains interleaved round-robin through the witness window.
Trace interleaved_fixture();
const char* name(Verdict);
const char* version();
} // namespace inf_failure
