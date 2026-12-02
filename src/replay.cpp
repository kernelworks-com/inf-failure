#include "inf_failure/replay.hpp"

#include <cstddef>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#ifndef INF_FAILURE_VERSION
#error "INF_FAILURE_VERSION must be defined by the build"
#endif

namespace inf_failure {
namespace {
const char* kind_name(Kind k) {
  switch (k) {
    case Kind::allocate: return "allocate";
    case Kind::schedule: return "schedule";
    case Kind::retire: return "retire";
    case Kind::reuse: return "reuse";
    case Kind::consume: return "consume";
    case Kind::assertion: return "assertion";
  }
  throw std::invalid_argument("unknown event kind");
}
Kind parse_kind(const std::string& s) {
  for (auto k : {Kind::allocate, Kind::schedule, Kind::retire, Kind::reuse,
                 Kind::consume, Kind::assertion}) if (s == kind_name(k)) return k;
  throw std::invalid_argument("unknown event kind: " + s);
}
bool atom(const std::string& s) {
  return !s.empty() && s.find_first_of(" \t\r\n") == std::string::npos;
}
std::uint64_t number(std::istream& in) {
  std::string s;
  if (!(in >> s) || s.empty() || s.find_first_not_of("0123456789") != std::string::npos)
    throw std::invalid_argument("expected unsigned integer");
  std::size_t used = 0;
  auto value = std::stoull(s, &used);
  if (used != s.size()) throw std::invalid_argument("invalid unsigned integer");
  return value;
}
void end(std::istream& in) {
  std::string extra;
  if (in >> extra) throw std::invalid_argument("unexpected trailing field");
}
} // namespace

const char* version() { return INF_FAILURE_VERSION; }

const char* name(Verdict v) {
  switch (v) {
    case Verdict::same_failure: return "SAME_FAILURE";
    case Verdict::no_match: return "NO_MATCH";
    case Verdict::different_failure: return "DIFFERENT_FAILURE";
    case Verdict::invalid: return "INVALID";
    case Verdict::inconclusive: return "INCONCLUSIVE";
  }
  return "INVALID";
}

Result replay(const Trace& t, const std::string& target) {
  auto invalid = [](std::string why) { return Result{Verdict::invalid, {}, std::move(why), {}}; };
  if (t.version != 1 || t.environment != "cpu-reference-v1") return invalid("unsupported schema or environment");
  if (!atom(target)) return invalid("empty or malformed target signature");
  std::set<std::uint64_t> seen;
  for (const auto& e : t.events) {
    if (e.id == 0 || seen.contains(e.id) || !atom(e.state)) return invalid("invalid event identity or state");
    try { (void)kind_name(e.kind); } catch (...) { return invalid("unknown event kind"); }
    std::set<std::uint64_t> deps;
    for (auto dep : e.dependencies)
      if (!seen.contains(dep) || !deps.insert(dep).second) return invalid("missing, forward, or duplicate dependency");
    seen.insert(e.id);
  }
  if (!t.complete || t.dropped) return {Verdict::inconclusive, {}, "recording is incomplete", {}};
  struct Allocation { std::uint64_t generation, origin, retirement; std::string state; bool retired; };
  struct Read { std::uint64_t allocation, generation, schedule, origin; std::string state; };
  std::map<std::uint64_t, Allocation> allocations;
  std::map<std::uint64_t, Read> reads;
  std::set<std::uint64_t> used_operations;
  Result result{Verdict::no_match, {}, "reference replay completed", {}};
  auto failure = [&](std::string signature, std::vector<std::uint64_t> witness) {
    if (result.verdict == Verdict::no_match)
      result = {signature == target ? Verdict::same_failure : Verdict::different_failure,
                std::move(signature), "observed reference invariant violation", std::move(witness)};
  };
  for (const auto& e : t.events) {
    if (e.kind == Kind::assertion) {
      if (e.allocation || e.generation || e.operation) return invalid("assertion has irrelevant identity fields");
      failure(e.state, {e.id});
      continue;
    }
    if (!e.allocation || !e.generation) return invalid("zero allocation or generation");
    auto a = allocations.find(e.allocation);
    if (e.kind == Kind::allocate) {
      if (e.operation || a != allocations.end()) return invalid("duplicate allocation or unexpected operation");
      allocations.emplace(e.allocation, Allocation{e.generation, e.id, 0, e.state, false});
      continue;
    }
    if (a == allocations.end()) return invalid("allocation prerequisite missing");
    auto& allocation = a->second;
    if (e.kind == Kind::reuse) {
      if (e.operation || !allocation.retired || allocation.generation == std::numeric_limits<std::uint64_t>::max() ||
          e.generation != allocation.generation + 1) return invalid("reuse requires retirement and next generation");
      allocation = {e.generation, e.id, allocation.retirement, e.state, false};
    } else if (e.kind == Kind::retire) {
      if (e.operation || allocation.retired || e.generation != allocation.generation || e.state != allocation.state)
        return invalid("invalid retirement");
      allocation.retired = true;
      allocation.retirement = e.id;
    } else if (e.kind == Kind::schedule) {
      if (!e.operation || used_operations.contains(e.operation) || allocation.retired ||
          e.generation != allocation.generation || e.state != allocation.state) return invalid("invalid read scheduling");
      used_operations.insert(e.operation);
      reads.emplace(e.operation, Read{e.allocation, e.generation, e.id, allocation.origin, e.state});
    } else if (e.kind == Kind::consume) {
      auto r = reads.find(e.operation);
      if (r == reads.end() || r->second.allocation != e.allocation || r->second.generation != e.generation ||
          r->second.state != e.state) return invalid("read prerequisite missing or mismatched");
      if (allocation.generation != r->second.generation || allocation.state != r->second.state)
        failure("stale-generation", {r->second.origin, r->second.schedule, allocation.retirement, allocation.origin, e.id});
      reads.erase(r);
    }
  }
  if (!reads.empty()) return {Verdict::inconclusive, {}, "outstanding reads at end of recording", {}};
  return result;
}

Trace read_trace(std::istream& in) {
  Trace t;
  std::string line, magic;
  if (!std::getline(in, line)) throw std::invalid_argument("missing header");
  std::istringstream header(line);
  header >> magic;
  const auto version = number(header), complete = number(header);
  t.dropped = number(header);
  if (!(header >> t.environment) || magic != "IFF" || version != 1 || complete > 1)
    throw std::invalid_argument("invalid trace header");
  t.version = static_cast<unsigned>(version);
  t.complete = complete == 1;
  const auto count = number(header);
  if (count > 1000000) throw std::invalid_argument("trace event limit exceeded");
  end(header);
  for (std::uint64_t i = 0; i < count; ++i) {
    if (!std::getline(in, line)) throw std::invalid_argument("truncated trace");
    std::istringstream row(line);
    Event e;
    std::string kind;
    e.id = number(row);
    if (!(row >> kind)) throw std::invalid_argument("missing kind");
    e.kind = parse_kind(kind);
    e.allocation = number(row); e.generation = number(row); e.operation = number(row);
    if (!(row >> e.state)) throw std::invalid_argument("missing state");
    const auto n = number(row);
    if (n > count) throw std::invalid_argument("dependency limit exceeded");
    for (std::uint64_t j = 0; j < n; ++j) e.dependencies.push_back(number(row));
    end(row);
    t.events.push_back(std::move(e));
  }
  end(in);
  if (in.bad()) throw std::invalid_argument("trace read failure");
  return t;
}

void write_trace(std::ostream& out, const Trace& t) {
  if (replay(t).verdict == Verdict::invalid) throw std::invalid_argument("cannot serialize invalid trace");
  out << "IFF " << t.version << ' ' << t.complete << ' ' << t.dropped << ' ' << t.environment << ' ' << t.events.size() << '\n';
  for (const auto& e : t.events) {
    out << e.id << ' ' << kind_name(e.kind) << ' ' << e.allocation << ' ' << e.generation << ' '
        << e.operation << ' ' << e.state << ' ' << e.dependencies.size();
    for (auto d : e.dependencies) out << ' ' << d;
    out << '\n';
  }
  if (!out) throw std::runtime_error("trace write failure");
}

Trace fixture(bool benign) {
  Trace t;
  t.events = {{1, Kind::allocate, 1, 1, 0, "prefix-A", {}},
              {2, Kind::schedule, 1, 1, 1, "prefix-A", {1}}};
  if (benign) {
    t.events.push_back({3, Kind::schedule, 1, 1, 2, "prefix-A", {1}});
    t.events.push_back({4, Kind::consume, 1, 1, 1, "prefix-A", {2}});
    t.events.push_back({5, Kind::consume, 1, 1, 2, "prefix-A", {3}});
    t.events.push_back({6, Kind::retire, 1, 1, 0, "prefix-A", {4, 5}});
  } else {
    t.events.push_back({3, Kind::retire, 1, 1, 0, "prefix-A", {2}});
    t.events.push_back({4, Kind::reuse, 1, 2, 0, "prefix-B", {3}});
    t.events.push_back({5, Kind::consume, 1, 1, 1, "prefix-A", {2, 4}});
  }
  return t;
}

Trace long_fixture() {
  struct Step { Kind kind; std::uint64_t allocation, generation, operation; std::string state; std::vector<std::size_t> deps; };
  using Unit = std::vector<Step>;  // emitted contiguously; deps index earlier steps of the same chain
  std::vector<std::vector<Unit>> chains;
  // Witness on allocation 5: a read outlives retirement and reuse. The later assertion has no
  // dependencies, so deleting the witness but keeping it surfaces a different failure.
  chains.push_back({{{Kind::allocate, 5, 1, 0, "prefix-A", {}}}, {{Kind::schedule, 5, 1, 1, "prefix-A", {0}}},
                    {{Kind::retire, 5, 1, 0, "prefix-A", {1}}}, {{Kind::reuse, 5, 2, 0, "prefix-B", {2}}},
                    {{Kind::consume, 5, 1, 1, "prefix-A", {1, 3}}}, {{Kind::assertion, 0, 0, 0, "scheduler-assert", {}}}});
  // Unrelated allocations, each retired and reused through eight legal generations.
  for (std::uint64_t a = 10; a < 18; ++a) {
    std::vector<Unit> c;
    for (std::uint64_t g = 1; g <= 8; ++g) {
      const auto state = "kv-" + std::to_string(a) + "-" + std::to_string(g);
      if (g == 1) c.push_back({{Kind::allocate, a, g, 0, state, {}}});
      else c.push_back({{Kind::reuse, a, g, 0, state, {2 * g - 3}}});
      c.push_back({{Kind::retire, a, g, 0, state, {2 * g - 2}}});
    }
    chains.push_back(std::move(c));
  }
  // Benign shared readers, finished before retirement. They start only after the stale consume:
  // plain ddmin cannot delete a schedule/consume pair one event at a time, so interleaving them
  // through the witness would leave unrelated events in a 1-minimal result.
  const std::size_t readers = chains.size();
  std::uint64_t op = 1;
  for (std::uint64_t a = 20; a < 24; ++a, op += 2) {
    const auto state = "shared-" + std::to_string(a);
    chains.push_back({{{Kind::allocate, a, 1, 0, state, {}}, {Kind::schedule, a, 1, op + 1, state, {0}},
                       {Kind::schedule, a, 1, op + 2, state, {0}}, {Kind::consume, a, 1, op + 1, state, {1}},
                       {Kind::consume, a, 1, op + 2, state, {2}}, {Kind::retire, a, 1, 0, state, {3, 4}}}});
  }
  // Interleave units with a fixed xorshift64 sequence, weighted by remaining units.
  std::uint64_t x = 0x8ff34785799e5cbeULL;
  std::vector<std::size_t> next(chains.size());
  std::vector<std::vector<std::uint64_t>> ids(chains.size());
  Trace t;
  for (;;) {
    const bool open = next[0] >= 5;
    std::size_t remaining = 0;
    for (std::size_t c = 0; c < chains.size(); ++c) if (open || c < readers) remaining += chains[c].size() - next[c];
    if (!remaining) break;
    x ^= x << 13; x ^= x >> 7; x ^= x << 17;
    auto pick = static_cast<std::size_t>(x % remaining);
    std::size_t c = 0;
    for (;; ++c) {
      if (!open && c >= readers) continue;
      if (pick < chains[c].size() - next[c]) break;
      pick -= chains[c].size() - next[c];
    }
    for (const auto& s : chains[c][next[c]++]) {
      Event e{t.events.size() + 1, s.kind, s.allocation, s.generation, s.operation, s.state, {}};
      for (auto d : s.deps) e.dependencies.push_back(ids[c][d]);
      ids[c].push_back(e.id);
      t.events.push_back(std::move(e));
    }
  }
  return t;
}

Trace interleaved_fixture() {
  struct Step { Kind kind; std::uint64_t allocation, generation, operation; std::string state; std::vector<std::size_t> deps; };
  std::vector<std::vector<Step>> chains;  // deps index earlier steps of the same chain
  // The same witness and later assertion as long_fixture(), on allocation 5.
  chains.push_back({{Kind::allocate, 5, 1, 0, "prefix-A", {}}, {Kind::schedule, 5, 1, 1, "prefix-A", {0}},
                    {Kind::retire, 5, 1, 0, "prefix-A", {1}}, {Kind::reuse, 5, 2, 0, "prefix-B", {2}},
                    {Kind::consume, 5, 1, 1, "prefix-A", {1, 3}}, {Kind::assertion, 0, 0, 0, "scheduler-assert", {}}});
  // Unrelated allocations, each retired and reused through seven legal generations.
  for (std::uint64_t a = 10; a < 18; ++a) {
    std::vector<Step> c;
    for (std::uint64_t g = 1; g <= 7; ++g) {
      const auto state = "kv-" + std::to_string(a) + "-" + std::to_string(g);
      if (g == 1) c.push_back({Kind::allocate, a, g, 0, state, {}});
      else c.push_back({Kind::reuse, a, g, 0, state, {2 * g - 3}});
      c.push_back({Kind::retire, a, g, 0, state, {2 * g - 2}});
    }
    chains.push_back(std::move(c));
  }
  // Benign shared readers: two reads of one state, finished before retirement.
  std::uint64_t op = 1;
  for (std::uint64_t a = 20; a < 25; ++a, op += 2) {
    const auto state = "shared-" + std::to_string(a);
    chains.push_back({{Kind::allocate, a, 1, 0, state, {}}, {Kind::schedule, a, 1, op + 1, state, {0}},
                      {Kind::schedule, a, 1, op + 2, state, {0}}, {Kind::consume, a, 1, op + 1, state, {1}},
                      {Kind::consume, a, 1, op + 2, state, {2}}, {Kind::retire, a, 1, 0, state, {3, 4}}});
  }
  // Fixed round-robin: each round emits the next step of every unfinished chain, in chain order,
  // so the readers and reuse chains run through the witness window. No seed and no tuning.
  std::vector<std::vector<std::uint64_t>> ids(chains.size());
  Trace t;
  for (std::size_t round = 0, emitted = 1; emitted; ++round) {
    emitted = 0;
    for (std::size_t c = 0; c < chains.size(); ++c) {
      if (round >= chains[c].size()) continue;
      const auto& s = chains[c][round];
      Event e{t.events.size() + 1, s.kind, s.allocation, s.generation, s.operation, s.state, {}};
      for (auto d : s.deps) e.dependencies.push_back(ids[c][d]);
      ids[c].push_back(e.id);
      t.events.push_back(std::move(e));
      ++emitted;
    }
  }
  return t;
}
} // namespace inf_failure
