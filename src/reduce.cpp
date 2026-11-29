#include "inf_failure/reduce.hpp"

#include <algorithm>
#include <exception>
#include <ostream>
#include <stdexcept>
#include <utility>

namespace inf_failure {
namespace {
bool atom(const std::string& s) { return !s.empty() && s.find_first_of(" \t\r\n") == std::string::npos; }
} // namespace

Result reference_runner(const Trace& t, const std::string& target) { return replay(t, target); }

bool accepts(const Result& r, const std::string& target) {
  return r.verdict == Verdict::same_failure && r.signature == target;
}

const char* name(Phase p) {
  switch (p) {
    case Phase::baseline: return "baseline";
    case Phase::search: return "search";
    case Phase::validation: return "validation";
  }
  return "invalid";
}

Reduction reduce(const Trace& input, const std::string& target, const Runner& runner, std::size_t validation_trials) {
  if (!atom(target)) throw std::invalid_argument("empty or malformed target signature");
  Reduction out;
  out.target = target;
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
  std::size_t n = 2;
  while (current.size() >= 2) {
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
