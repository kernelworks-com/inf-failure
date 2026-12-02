#include "inf_failure/reduce.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <limits>
#include <map>
#include <ostream>
#include <set>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

namespace inf_failure {
namespace {
bool atom(const std::string& s) { return !s.empty() && s.find_first_of(" \t\r\n") == std::string::npos; }

// Removal implications over event indices: an edge x -> y means that a candidate without x must
// also be without y. Derived only from the trace: explicit dependencies, operation pairing, and
// allocation lifecycle. See docs/REFERENCE.md for the rules.
using Graph = std::vector<std::vector<std::size_t>>;
Graph implications(const Trace& t) {
  const auto n = t.events.size();
  Graph out(n);
  std::unordered_map<std::uint64_t, std::size_t> index;
  for (std::size_t i = 0; i < n; ++i) index.emplace(t.events[i].id, i);
  std::map<std::uint64_t, std::vector<std::size_t>> by_allocation, by_operation;
  std::map<std::pair<std::uint64_t, std::uint64_t>, std::vector<std::size_t>> by_generation, reuses;
  for (std::size_t i = 0; i < n; ++i) {
    const auto& e = t.events[i];
    for (auto d : e.dependencies)
      if (auto j = index.find(d); j != index.end()) out[j->second].push_back(i);  // dependents go with a dependency
    if (e.kind == Kind::assertion || !e.allocation) continue;
    by_allocation[e.allocation].push_back(i);
    by_generation[{e.allocation, e.generation}].push_back(i);
    if (e.kind == Kind::reuse) reuses[{e.allocation, e.generation}].push_back(i);
    if ((e.kind == Kind::schedule || e.kind == Kind::consume) && e.operation) by_operation[e.operation].push_back(i);
  }
  auto next_reuses = [&](const Event& e) -> const std::vector<std::size_t>* {
    if (e.generation == std::numeric_limits<std::uint64_t>::max()) return nullptr;
    auto r = reuses.find({e.allocation, e.generation + 1});
    return r == reuses.end() ? nullptr : &r->second;
  };
  for (std::size_t i = 0; i < n; ++i) {
    const auto& e = t.events[i];
    if (e.kind == Kind::allocate) {
      for (auto j : by_allocation[e.allocation]) if (j != i) out[i].push_back(j);
    } else if (e.kind == Kind::reuse) {
      for (auto j : by_generation[{e.allocation, e.generation}]) if (j != i) out[i].push_back(j);
      if (auto r = next_reuses(e)) out[i].insert(out[i].end(), r->begin(), r->end());
    } else if (e.kind == Kind::retire) {
      if (auto r = next_reuses(e)) out[i].insert(out[i].end(), r->begin(), r->end());
    }
  }
  for (const auto& entry : by_operation) {  // schedule and consume of one operation go together
    const auto& events = entry.second;
    for (std::size_t k = 1; k < events.size(); ++k) {
      out[events[0]].push_back(events[k]);
      out[events[k]].push_back(events[0]);
    }
  }
  return out;
}

bool closed(const Graph& g, const std::vector<char>& keep) {
  for (std::size_t x = 0; x < g.size(); ++x)
    if (!keep[x])
      for (auto y : g[x]) if (keep[y]) return false;
  return true;
}

// Strongly connected components (iterative Tarjan): events that imply each other's removal.
// Returned as groups of sorted event indices, ordered by their first event.
std::vector<std::vector<std::size_t>> groups(const Graph& g) {
  const auto n = g.size();
  constexpr auto none = static_cast<std::size_t>(-1);
  std::vector<std::size_t> order(n, none), low(n), stack;
  std::vector<char> on_stack(n);
  std::vector<std::vector<std::size_t>> out;
  std::size_t counter = 0;
  for (std::size_t root = 0; root < n; ++root) {
    if (order[root] != none) continue;
    std::vector<std::pair<std::size_t, std::size_t>> frames{{root, 0}};
    order[root] = low[root] = counter++;
    stack.push_back(root); on_stack[root] = 1;
    while (!frames.empty()) {
      auto& [v, edge] = frames.back();
      if (edge < g[v].size()) {
        const auto w = g[v][edge++];
        if (order[w] == none) {
          order[w] = low[w] = counter++;
          stack.push_back(w); on_stack[w] = 1;
          frames.emplace_back(w, 0);
        } else if (on_stack[w]) {
          low[v] = std::min(low[v], order[w]);
        }
        continue;
      }
      const auto done = v;
      frames.pop_back();
      if (!frames.empty()) low[frames.back().first] = std::min(low[frames.back().first], low[done]);
      if (low[done] == order[done]) {
        std::vector<std::size_t> members;
        for (;;) {
          const auto w = stack.back();
          stack.pop_back(); on_stack[w] = 0;
          members.push_back(w);
          if (w == done) break;
        }
        std::sort(members.begin(), members.end());
        out.push_back(std::move(members));
      }
    }
  }
  std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.front() < b.front(); });
  return out;
}

// Dependency-aware deletion: ddmin over groups of events that imply each other's removal, where
// every candidate is the current events minus a removal closure, then a single-event pass. RUN
// executes one candidate (given as sorted event indices) and reports whether it was accepted.
std::vector<std::size_t> dependency_search(const Trace& input, Reduction& out,
                                           const std::function<bool(const std::vector<std::size_t>&)>& run) {
  const auto graph = implications(input);
  std::vector<std::size_t> current(input.events.size());
  for (std::size_t i = 0; i < current.size(); ++i) current[i] = i;
  const auto units = groups(graph);
  std::vector<char> in(input.events.size(), 1);
  std::vector<std::size_t> live(units.size());  // indices into units, in file order of first event
  for (std::size_t i = 0; i < live.size(); ++i) live[i] = i;
  std::set<std::vector<std::size_t>> executed;
  // Pre-check, then run. Candidates that are empty, not closed, or already executed never reach the runner.
  auto attempt = [&](const std::vector<char>& keep) {
    std::vector<std::size_t> kept;
    for (std::size_t i = 0; i < keep.size(); ++i) if (keep[i]) kept.push_back(i);
    if (kept.empty()) { ++out.empty; ++out.prerejected; return false; }
    if (!closed(graph, keep)) { ++out.unclosed; ++out.prerejected; return false; }
    if (!executed.insert(kept).second) { ++out.duplicate; ++out.prerejected; return false; }
    if (!run(kept)) return false;
    in = keep;
    current = std::move(kept);
    return true;
  };
  // Current events minus the removal closure of the given units.
  auto without = [&](const std::vector<std::size_t>& removed_units) {
    auto keep = in;
    std::vector<std::size_t> work;
    for (auto u : removed_units)
      for (auto i : units[u]) if (keep[i]) { keep[i] = 0; work.push_back(i); }
    while (!work.empty()) {
      const auto x = work.back();
      work.pop_back();
      for (auto y : graph[x]) if (keep[y]) { keep[y] = 0; work.push_back(y); }
    }
    return keep;
  };
  auto refresh = [&] { std::erase_if(live, [&](std::size_t u) { return !in[units[u].front()]; }); };
  // ddmin over units; each candidate is closed by construction.
  std::size_t n = 2;
  while (live.size() >= 2) {
    n = std::min(n, live.size());
    std::vector<std::vector<std::size_t>> parts;
    for (std::size_t i = 0; i < n; ++i)
      parts.emplace_back(live.begin() + static_cast<std::ptrdiff_t>(i * live.size() / n),
                         live.begin() + static_cast<std::ptrdiff_t>((i + 1) * live.size() / n));
    bool progress = false;
    for (std::size_t i = 0; !progress && i < n; ++i) {
      std::vector<std::size_t> others;
      for (std::size_t j = 0; j < n; ++j) if (j != i) others.insert(others.end(), parts[j].begin(), parts[j].end());
      if (attempt(without(others))) { refresh(); n = 2; progress = true; }
    }
    // With two parts, removing one part is the same candidate as keeping the other.
    for (std::size_t i = 0; !progress && n > 2 && i < n; ++i)
      if (attempt(without(parts[i]))) { refresh(); n = std::max<std::size_t>(n - 1, 2); progress = true; }
    if (!progress) {
      if (n >= live.size()) break;
      n = std::min(n * 2, live.size());
    }
  }
  // Single-event pass: the result is 1-minimal relative to single-event deletion among closed
  // candidates; a deletion that is not closed is counted as pre-rejected and not run.
  for (bool changed = true; changed;) {
    changed = false;
    const auto snapshot = current;
    for (auto i : snapshot) {
      auto keep = in;
      keep[i] = 0;
      if (attempt(keep)) changed = true;
    }
  }
  return current;
}
} // namespace

Result reference_runner(const Trace& t, const std::string& target) { return replay(t, target); }

bool accepts(const Result& r, const std::string& target) {
  return r.verdict == Verdict::same_failure && r.signature == target;
}

const char* name(Strategy s) {
  switch (s) {
    case Strategy::ddmin: return "ddmin";
    case Strategy::dependency: return "dependency";
  }
  return "invalid";
}

bool dependency_closed(const Trace& input, const Trace& candidate) {
  std::unordered_map<std::uint64_t, std::size_t> index;
  for (std::size_t i = 0; i < input.events.size(); ++i) index.emplace(input.events[i].id, i);
  std::vector<char> keep(input.events.size());
  std::size_t last = 0;
  for (const auto& e : candidate.events) {
    auto i = index.find(e.id);
    if (i == index.end() || i->second < last) return false;  // not a subsequence of INPUT
    keep[i->second] = 1;
    last = i->second + 1;
  }
  return closed(implications(input), keep);
}

const char* name(Phase p) {
  switch (p) {
    case Phase::baseline: return "baseline";
    case Phase::search: return "search";
    case Phase::validation: return "validation";
  }
  return "invalid";
}

Reduction reduce(const Trace& input, const std::string& target, const Runner& runner, std::size_t validation_trials,
                 Strategy strategy) {
  if (!atom(target)) throw std::invalid_argument("empty or malformed target signature");
  if (strategy != Strategy::ddmin && strategy != Strategy::dependency) throw std::invalid_argument("unknown strategy");
  Reduction out;
  out.target = target;
  out.strategy = strategy;
  out.input_events = input.events.size();
  out.trace = input;
  auto candidate = [&](const std::vector<std::size_t>& keep) {
    Trace t = input;
    t.events.clear();
    for (auto i : keep) t.events.push_back(input.events[i]);
    return t;
  };
  auto trial = [&](Phase phase, const Trace& t) {
    Trial row;
    row.sequence = out.trials.size() + 1;
    row.phase = phase;
    try {
      row.result = runner(t, target);
    } catch (const std::exception& e) {
      row.result = {Verdict::inconclusive, {}, std::string("runner error: ") + e.what(), {}};
    }
    row.accepted = accepts(row.result, target);
    for (const auto& e : t.events) row.kept.push_back(e.id);
    out.trials.push_back(std::move(row));
    return out.trials.back().accepted;
  };
  if (!trial(Phase::baseline, input)) return out;

  std::vector<std::size_t> current(input.events.size());
  for (std::size_t i = 0; i < current.size(); ++i) current[i] = i;
  auto test = [&](const std::vector<std::size_t>& keep) { return trial(Phase::search, candidate(keep)); };
  if (strategy == Strategy::dependency) current = dependency_search(input, out, test);
  std::size_t n = 2;
  while (strategy == Strategy::ddmin && current.size() >= 2) {
    std::vector<std::vector<std::size_t>> parts;
    for (std::size_t i = 0; i < n; ++i)
      parts.emplace_back(current.begin() + static_cast<std::ptrdiff_t>(i * current.size() / n),
                         current.begin() + static_cast<std::ptrdiff_t>((i + 1) * current.size() / n));
    bool progress = false;
    for (const auto& part : parts)
      if (test(part)) { current = part; n = 2; progress = true; break; }
    // With two parts each complement equals the other subset, already tested above.
    for (std::size_t i = 0; !progress && n > 2 && i < n; ++i) {
      std::vector<std::size_t> complement;
      for (std::size_t j = 0; j < n; ++j)
        if (j != i) complement.insert(complement.end(), parts[j].begin(), parts[j].end());
      if (test(complement)) { current = std::move(complement); n = std::max<std::size_t>(n - 1, 2); progress = true; }
    }
    if (!progress) {
      if (n >= current.size()) break;
      n = std::min(n * 2, current.size());
    }
  }
  out.trace = candidate(current);
  out.validation_trials = validation_trials;
  for (std::size_t i = 0; i < validation_trials; ++i)
    if (trial(Phase::validation, out.trace)) ++out.validation_successes;
  return out;
}

void write_ledger(std::ostream& out, const Reduction& r) {
  out << "IFL 1 " << r.target << ' ' << r.input_events << '\n';
  for (const auto& t : r.trials) {
    out << t.sequence << ' ' << name(t.phase) << ' ' << name(t.result.verdict) << ' ' << t.accepted << ' ';
    if (t.result.signature.empty()) out << 0;
    else if (!atom(t.result.signature)) throw std::invalid_argument("runner signature is not a single field");
    else out << 1 << ' ' << t.result.signature;
    out << ' ' << t.kept.size();
    for (auto id : t.kept) out << ' ' << id;
    out << '\n';
  }
  if (!out) throw std::runtime_error("ledger write failure");
}
} // namespace inf_failure
