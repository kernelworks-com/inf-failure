#include "inf_failure/reduce.hpp"
#include "inf_failure/replay.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace inf_failure;
void check(bool condition, const char* message) {
  if (!condition) { std::cerr << message << '\n'; std::exit(1); }
}
std::vector<std::uint64_t> ids(const Trace& t) {
  std::vector<std::uint64_t> out;
  for (const auto& e : t.events) out.push_back(e.id);
  return out;
}
bool subsequence(const Trace& small, const Trace& big) {
  std::size_t j = 0;
  for (const auto& e : big.events)
    if (j < small.events.size() && small.events[j].id == e.id) ++j;
  return j == small.events.size();
}
bool one_minimal(const Trace& t, const std::string& target) {
  for (std::size_t i = 0; i < t.events.size(); ++i) {
    auto c = t; c.events.erase(c.events.begin() + static_cast<std::ptrdiff_t>(i));
    if (accepts(replay(c, target), target)) return false;
  }
  return true;
}
std::string ledger(const Reduction& r) {
  std::ostringstream s; write_ledger(s, r); return s.str();
}
void check_rows(const Reduction& r) {
  check(!r.trials.empty() && r.trials.front().phase == Phase::baseline, "first trial is the baseline");
  for (std::size_t i = 0; i < r.trials.size(); ++i) {
    const auto& t = r.trials[i];
    check(t.sequence == i + 1, "trial sequence numbers are contiguous");
    check(t.accepted == accepts(t.result, r.target), "accepted exactly when SAME_FAILURE for target");
    check(!t.accepted || (t.result.verdict == Verdict::same_failure && t.result.signature == r.target), "accepted rows match");
    check(t.result.verdict != Verdict::different_failure || !t.accepted, "different failure never accepted");
    check(i == 0 || t.phase != Phase::baseline, "single baseline");
  }
  std::size_t validation = 0;
  for (const auto& t : r.trials) if (t.phase == Phase::validation) ++validation;
  check(validation == r.validation_trials, "validation rows recorded");
  for (std::size_t i = r.trials.size() - validation; i < r.trials.size(); ++i)
    check(r.trials[i].phase == Phase::validation, "validation follows search");
}

// splitmix64: identical output on every platform.
struct Rng {
  std::uint64_t s;
  std::uint64_t next() {
    auto z = (s += 0x9e3779b97f4a7c15ULL);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
    return z ^ (z >> 31);
  }
  std::size_t below(std::size_t n) { return static_cast<std::size_t>(next() % n); }
};
struct Step { Kind kind; std::uint64_t allocation, generation, operation; std::string state; std::vector<std::size_t> deps; };
// Valid trace with one planted failure (stale witness or assertion), noise, and an optional decoy.
// EXPECTED is the planted failure's own size, or 0 when it depends on a random prerequisite.
Trace generate(std::uint64_t seed, std::string& target, std::size_t& expected) {
  Rng rng{seed};
  std::vector<std::vector<Step>> chains;
  std::uint64_t op = 0;
  const bool stale = rng.below(2) == 0;
  const bool decoy = rng.below(2) == 0;
  const bool cross = !stale && rng.below(2) == 0;
  const std::uint64_t witness_allocation = 100;
  if (stale) {
    target = "stale-generation";
    expected = 5;
    ++op;
    chains.push_back({{Kind::allocate, witness_allocation, 1, 0, "w-A", {}}, {Kind::schedule, witness_allocation, 1, op, "w-A", {0}},
                      {Kind::retire, witness_allocation, 1, 0, "w-A", {1}}, {Kind::reuse, witness_allocation, 2, 0, "w-B", {2}},
                      {Kind::consume, witness_allocation, 1, op, "w-A", {1, 3}}});
  } else {
    target = "planted-assert";
    expected = cross ? 0 : 1;
    chains.push_back({{Kind::assertion, 0, 0, 0, "planted-assert", {}}});
  }
  if (decoy) chains[0].push_back({Kind::assertion, 0, 0, 0, "decoy-assert", {}});
  const auto noise = rng.below(7);
  for (std::uint64_t a = 1; a <= noise; ++a) {
    std::vector<Step> c;
    const auto cycles = 1 + rng.below(3);
    const bool edges = rng.below(4) != 0;
    for (std::uint64_t g = 1; g <= cycles; ++g) {
      const auto state = "n" + std::to_string(a) + "-" + std::to_string(g);
      const auto base = c.size();
      auto deps = [&](std::vector<std::size_t> d) { return edges ? d : std::vector<std::size_t>{}; };
      if (g == 1) c.push_back({Kind::allocate, a, g, 0, state, {}});
      else c.push_back({Kind::reuse, a, g, 0, state, deps({base - 1})});
      const auto readers = rng.below(3);
      std::vector<std::size_t> consumes;
      for (std::size_t r = 0; r < readers; ++r) c.push_back({Kind::schedule, a, g, op + 1 + r, state, deps({base})});
      for (std::size_t r = 0; r < readers; ++r) {
        consumes.push_back(c.size());
        c.push_back({Kind::consume, a, g, op + 1 + r, state, deps({base + 1 + r})});
      }
      op += readers;
      if (g < cycles || rng.below(2)) c.push_back({Kind::retire, a, g, 0, state, deps(readers ? consumes : std::vector<std::size_t>{base})});
    }
    chains.push_back(std::move(c));
  }
  std::vector<std::size_t> next(chains.size());
  std::vector<std::vector<std::uint64_t>> assigned(chains.size());
  std::size_t remaining = 0;
  for (const auto& c : chains) remaining += c.size();
  Trace t;
  while (remaining) {
    auto pick = rng.below(remaining);
    std::size_t c = 0;
    while (pick >= chains[c].size() - next[c]) { pick -= chains[c].size() - next[c]; ++c; }
    const auto& s = chains[c][next[c]++];
    Event e{t.events.size() + 1, s.kind, s.allocation, s.generation, s.operation, s.state, {}};
    for (auto d : s.deps) e.dependencies.push_back(assigned[c][d]);
    if (cross && c == 0 && s.state == "planted-assert" && !t.events.empty()) e.dependencies.push_back(t.events[rng.below(t.events.size())].id);
    assigned[c].push_back(e.id);
    t.events.push_back(std::move(e));
    --remaining;
  }
  return t;
}

int main() {
  const auto input = long_fixture();
  check(input.events.size() >= 100 && input.events.size() <= 300, "long fixture size");
  check(ids(input) == ids(long_fixture()), "long fixture is deterministic");
  const auto base = replay(input);
  check(base.verdict == Verdict::same_failure && base.witness.size() == 5, "long fixture planted witness");
  check(replay(input, "scheduler-assert").verdict == Verdict::different_failure, "stale read precedes the assertion");

  const auto r = reduce(input);
  check(r.trace.events.size() == 5, "long fixture reduces to the witness");
  const std::vector<Kind> shape{Kind::allocate, Kind::schedule, Kind::retire, Kind::reuse, Kind::consume};
  for (std::size_t i = 0; i < 5; ++i) check(r.trace.events[i].kind == shape[i], "witness shape");
  check(ids(r.trace) == base.witness, "original IDs retained");
  check(replay(r.trace).witness == base.witness, "reduced witness unchanged");
  check(subsequence(r.trace, input), "reduced trace is a subsequence");
  check(one_minimal(r.trace, "stale-generation"), "1-minimal under single-event deletion");
  check(r.validation_trials == 3 && r.validation_successes == 3, "fresh validation");
  check_rows(r);
  // A careless deletion of the witness leaves the later planted assertion as the first failure.
  auto careless = input;
  std::erase_if(careless.events, [&](const Event& e) {
    return std::find(base.witness.begin(), base.witness.end(), e.id) != base.witness.end();
  });
  check(replay(careless).verdict == Verdict::different_failure, "dropping the witness surfaces scheduler-assert");
  check(ledger(r) == ledger(reduce(input)), "deterministic trial sequence");

  const auto other = reduce(input, "scheduler-assert");
  check(other.trials.size() == 1 && other.trials[0].result.verdict == Verdict::different_failure, "baseline different failure");
  check(!other.trials[0].accepted && ids(other.trace) == ids(input) && other.validation_trials == 0, "nothing reduced");
  const auto benign = reduce(fixture(true));
  check(benign.trials.size() == 1 && benign.trials[0].result.verdict == Verdict::no_match, "benign baseline");
  check(ids(benign.trace) == ids(fixture(true)), "benign trace unchanged");
  auto incomplete = fixture(false); incomplete.complete = false;
  const auto partial = reduce(incomplete);
  check(partial.trials.size() == 1 && partial.trials[0].result.verdict == Verdict::inconclusive, "incomplete baseline");
  check(partial.trace.events.size() == 5, "incomplete trace not reduced");
  bool threw = false;
  try { (void)reduce(input, "two words"); } catch (const std::invalid_argument&) { threw = true; }
  check(threw, "malformed target refused");

  // Adversarial runners: smaller candidates never come back as an acceptable failure.
  std::size_t calls = 0;
  const auto adversary = [&](const Trace& t, const std::string& target) -> Result {
    ++calls;
    if (t.events.size() == input.events.size()) return replay(t, target);
    switch (calls % 5) {
      case 0: return {Verdict::different_failure, "scheduler-assert", "planted", {}};
      case 1: return {Verdict::inconclusive, {}, "timeout", {}};
      case 2: return {Verdict::invalid, {}, "bad candidate", {}};
      case 3: return {Verdict::same_failure, "decoy-signature", "wrong signature", {}};
      default: throw std::runtime_error("runner crashed");
    }
  };
  const auto hostile = reduce(input, "stale-generation", adversary);
  check(calls == hostile.trials.size(), "every runner call is recorded");
  for (const auto& t : hostile.trials)
    check(t.phase != Phase::search || !t.accepted, "no adversarial candidate accepted");
  check(ids(hostile.trace) == ids(input) && hostile.validation_successes == 3, "input kept and validated");
  bool crash = false;
  for (const auto& t : hostile.trials)
    crash |= t.result.verdict == Verdict::inconclusive && t.result.detail == "runner error: runner crashed";
  check(crash, "runner exception recorded as inconclusive");
  check_rows(hostile);

  // Validation is a separate phase: a runner that stops reproducing is reported, not hidden.
  calls = 0;
  const auto fading = [&](const Trace& t, const std::string& target) -> Result {
    return ++calls + 3 > r.trials.size() ? Result{Verdict::no_match, {}, "gone", {}} : replay(t, target);
  };
  const auto faded = reduce(input, "stale-generation", fading);
  check(faded.trials.size() == r.trials.size() && faded.validation_successes == 0, "failed validation reported");

  // Ledger: header, one row per trial, phases and kept IDs.
  std::istringstream text(ledger(r));
  std::string line;
  std::getline(text, line);
  check(line == "IFL 1 stale-generation " + std::to_string(input.events.size()), "ledger header");
  std::size_t rows = 0;
  while (std::getline(text, line)) {
    const auto& t = r.trials.at(rows++);
    std::istringstream row(line);
    std::uint64_t seq{}, sigs{}, kept{};
    std::string phase, verdict, signature;
    int accepted{};
    row >> seq >> phase >> verdict >> accepted >> sigs;
    if (sigs) row >> signature;
    row >> kept;
    std::vector<std::uint64_t> listed(kept);
    for (auto& id : listed) row >> id;
    std::string extra;
    check(row && !(row >> extra), "ledger row field count");
    check(seq == t.sequence && phase == name(t.phase) && verdict == name(t.result.verdict), "ledger row identity");
    check((accepted == 1) == t.accepted && signature == t.result.signature && listed == t.kept, "ledger row contents");
  }
  check(rows == r.trials.size(), "one ledger row per trial");
  check(ledger(benign) == "IFL 1 stale-generation 6\n1 baseline NO_MATCH 0 0 6 1 2 3 4 5 6\n", "baseline-only ledger");

  // Deterministic property loop over generated traces. Plain ddmin may keep unrelated events
  // (for example a schedule/consume pair it cannot delete one at a time); count those cases.
  std::size_t planted_only = 0, sized = 0;
  for (std::uint64_t seed = 1; seed <= 150; ++seed) {
    std::string target;
    std::size_t expected{};
    const auto t = generate(seed, target, expected);
    check(accepts(replay(t, target), target), "generated trace has the planted failure");
    const auto a = reduce(t, target);
    check(accepts(replay(a.trace, target), target), "property: reduced trace reproduces");
    check(subsequence(a.trace, t), "property: subsequence");
    check(one_minimal(a.trace, target), "property: 1-minimal");
    const auto planted = replay(t, target).witness;
    const auto kept = ids(a.trace);
    for (auto id : planted) check(std::find(kept.begin(), kept.end(), id) != kept.end(), "property: planted events kept");
    check(replay(a.trace, target).witness == planted, "property: same witness");
    if (expected) { ++sized; planted_only += a.trace.events.size() == expected; }
    check(a.validation_successes == a.validation_trials, "property: validation");
    check_rows(a);
    check(ledger(a) == ledger(reduce(t, target)), "property: identical trial sequence");
  }
  std::cout << "property loop: " << planted_only << '/' << sized << " fixed-size plants reduced to the plant alone\n";
  std::cout << "reduction checks passed\n";
}
