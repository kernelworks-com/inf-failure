#include "inf_failure/bundle.hpp"
#include "inf_failure/external.hpp"
#include "inf_failure/reduce.hpp"
#include "inf_failure/replay.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace {
using namespace inf_failure;
int code(Verdict v) {
  switch (v) {
    case Verdict::same_failure: return 0;
    case Verdict::no_match: return 1;
    case Verdict::different_failure: return 2;
    case Verdict::invalid: return 3;
    case Verdict::inconclusive: return 4;
  }
  return 3;
}
int print(const Result& result, const std::string& detail) {
  std::cout << name(result.verdict) << " signature=" << result.signature << " witness=";
  for (auto id : result.witness) std::cout << id << ',';
  std::cout << " detail=" << detail << '\n';
  return code(result.verdict);
}
Trace load(const std::string& path) {
  std::ifstream in(path);
  if (!in) throw std::invalid_argument("cannot open trace");
  return read_trace(in);
}
void refuse_existing(const std::filesystem::path& p, const char* what) {
  if (std::filesystem::exists(std::filesystem::symlink_status(p))) throw std::invalid_argument(std::string(what) + " already exists");
}
// Splits ARGS after the command into positionals and FLAG VALUE pairs. Each flag must be one of
// FLAGS, appear at most once, and have a value.
using Options = std::map<std::string, std::string>;
bool split(const std::vector<std::string>& args, const std::vector<std::string>& flags,
           std::vector<std::string>& positional, Options& options) {
  for (std::size_t i = 1; i < args.size(); ++i) {
    if (std::find(flags.begin(), flags.end(), args[i]) != flags.end()) {
      if (options.contains(args[i]) || i + 1 >= args.size()) return false;
      options.emplace(args[i], args[i + 1]);
      ++i;
    } else if (args[i].rfind("--", 0) == 0) {
      return false;
    } else {
      positional.push_back(args[i]);
    }
  }
  return true;
}

void check_paths(const std::filesystem::path& output, const std::optional<std::string>& ledger) {
  refuse_existing(output, "output");
  if (ledger) {
    refuse_existing(*ledger, "ledger");
    if (std::filesystem::absolute(*ledger).lexically_normal() == std::filesystem::absolute(output).lexically_normal())
      throw std::invalid_argument("ledger and output must differ");
  }
}
// Writes the ledger if requested. Returns the exit code when the baseline or a validation trial
// was rejected (and prints that result), or nothing when OUTPUT should be written.
std::optional<int> finish(const Reduction& r, const std::optional<std::string>& ledger) {
  if (ledger) {
    std::ofstream out(*ledger);
    if (!out) throw std::runtime_error("cannot open ledger");
    write_ledger(out, r);
    out.close();
    if (!out) throw std::runtime_error("cannot finish ledger");
  }
  const auto& baseline = r.trials.front();
  if (!baseline.accepted) {
    auto shown = baseline.result;
    if (shown.verdict == Verdict::same_failure) shown.verdict = Verdict::invalid;  // runner signature mismatch
    return print(shown, "baseline: " + baseline.result.detail + "; no output written");
  }
  if (r.validation_successes != r.validation_trials) {
    for (const auto& t : r.trials)
      if (t.phase == Phase::validation && !t.accepted) {
        auto shown = t.result;
        if (shown.verdict == Verdict::same_failure) shown.verdict = Verdict::invalid;
        return print(shown, "final validation " + std::to_string(r.validation_successes) + "/" +
                                std::to_string(r.validation_trials) + "; no output written");
      }
  }
  return std::nullopt;
}

int reduce_command(const std::vector<std::string>& positional, const Options& options) {
  const std::filesystem::path output = positional[1];
  const std::string target = positional.size() == 3 ? positional[2] : "stale-generation";
  std::optional<std::string> ledger;
  if (auto l = options.find("--ledger"); l != options.end()) ledger = l->second;
  auto strategy = Strategy::ddmin;
  if (auto s = options.find("--strategy"); s != options.end()) {
    if (s->second == "dependency") strategy = Strategy::dependency;
    else if (s->second != "ddmin") throw std::invalid_argument("strategy must be ddmin or dependency");
  }
  check_paths(output, ledger);
  const auto input = load(positional[0]);
  const auto r = reduce(input, target, reference_runner, 3, strategy);
  if (auto rejected = finish(r, ledger)) return *rejected;
  std::ofstream out(output);
  if (!out) throw std::runtime_error("cannot open output");
  write_trace(out, r.trace);
  out.close();
  if (!out) throw std::runtime_error("cannot finish output");
  std::cout << "SAME_FAILURE signature=" << target;
  if (strategy != Strategy::ddmin) std::cout << " strategy=" << name(strategy);
  std::cout << " events=" << r.input_events << "->" << r.trace.events.size() << " trials=" << r.trials.size();
  if (strategy != Strategy::ddmin) std::cout << " prerejected=" << r.prerejected;
  std::cout << " validation=" << r.validation_successes << '/' << r.validation_trials << '\n';
  return 0;
}

std::chrono::seconds parse_timeout(const std::string& text) {
  unsigned long long value = 0;
  const auto* end = text.data() + text.size();
  const auto [stop, error] = std::from_chars(text.data(), end, value);
  if (text.empty() || error != std::errc{} || stop != end || value == 0 || value > 2147483647ULL)
    throw std::invalid_argument("timeout must be a positive integer number of seconds");
  return std::chrono::seconds(static_cast<std::chrono::seconds::rep>(value));
}

int reduce_external_command(const std::vector<std::string>& positional, const Options& options,
                            std::vector<std::string> command) {
  const std::filesystem::path output = positional[1];
  const std::string& target = positional[2];
  std::optional<std::string> ledger;
  if (auto l = options.find("--ledger"); l != options.end()) ledger = l->second;
  ExternalCommand external{std::move(command)};
  if (auto t = options.find("--timeout"); t != options.end()) external.timeout = parse_timeout(t->second);
  check_paths(output, ledger);
  auto lines = read_lines(positional[0]);
  const auto units = unit_trace(lines);
  if (units.events.empty()) throw std::invalid_argument("input has no removable lines");
  const auto r = reduce(units, target, external_runner(lines, std::move(external)), 3, Strategy::ddmin);
  if (auto rejected = finish(r, ledger)) return *rejected;
  const auto text = candidate_text(lines, r.trace);
  std::ofstream out(output, std::ios::binary);
  if (!out) throw std::runtime_error("cannot open output");
  out << text;
  out.close();
  if (!out) throw std::runtime_error("cannot finish output");
  std::cout << "SAME_FAILURE signature=" << target << " events=" << r.input_events << "->" << r.trace.events.size()
            << " trials=" << r.trials.size() << " validation=" << r.validation_successes << '/' << r.validation_trials
            << " runner=external\n";
  return 0;
}
} // namespace

int main(int argc, char** argv) {
  try {
    const std::vector<std::string> args(argv + 1, argv + argc);
    const std::string command = args.empty() ? "" : args[0];
    if (argc == 4 && command == "fixture") {
      const std::string which = argv[2];
      if (which != "stale" && which != "benign" && which != "long" && which != "interleaved")
        throw std::invalid_argument("fixture must be stale, benign, long, or interleaved");
      if (std::filesystem::exists(argv[3])) throw std::invalid_argument("output already exists");
      std::ofstream out(argv[3]);
      if (!out) throw std::runtime_error("cannot open output");
      write_trace(out, which == "long"          ? long_fixture()
                       : which == "interleaved" ? interleaved_fixture()
                                                : fixture(which == "benign"));
      out.close();
      if (!out) throw std::runtime_error("cannot finish output");
      return 0;
    }
    if ((argc == 3 || argc == 4) && command == "replay") {
      auto result = replay(load(argv[2]), argc == 4 ? argv[3] : "stale-generation");
      return print(result, result.detail);
    }
    if (argc == 2 && command == "--version") {
      std::cout << "inf-failure " << version() << '\n';
      return 0;
    }
    if (argc == 3 && command == "verify") {
      const auto result = verify_bundle(argv[2]);
      return print(result, result.detail);
    }
    std::vector<std::string> positional;
    Options flags;
    if (command == "reduce" && split(args, {"--ledger", "--strategy"}, positional, flags) &&
        (positional.size() == 2 || positional.size() == 3))
      return reduce_command(positional, flags);
    if (command == "reduce-external") {
      const auto dashes = std::find(args.begin() + 1, args.end(), std::string("--"));
      if (dashes != args.end() && dashes + 1 != args.end() &&
          split(std::vector<std::string>(args.begin(), dashes), {"--ledger", "--timeout"}, positional, flags) &&
          positional.size() == 3)
        return reduce_external_command(positional, flags, std::vector<std::string>(dashes + 1, args.end()));
    }
    if (command == "bundle" && split(args, {"--origin"}, positional, flags) &&
        (positional.size() == 2 || positional.size() == 3)) {
      BundleOptions options;
      if (positional.size() == 3) options.target = positional[2];
      if (auto origin = flags.find("--origin"); origin != flags.end()) {
        if (origin->second != "synthetic" && origin->second != "redacted" && origin->second != "unredacted")
          throw std::invalid_argument("origin must be synthetic, redacted, or unredacted");
        options.origin = origin->second;
      }
      refuse_existing(positional[1], "bundle directory");
      const auto result = export_bundle(load(positional[0]), positional[1], options);
      return print(result, result.verdict == Verdict::same_failure ? result.detail : result.detail + "; no bundle written");
    }
    std::cerr << "Usage: inf-failure fixture stale|benign|long|interleaved FILE\n"
                 "       inf-failure replay FILE [SIGNATURE]\n"
                 "       inf-failure reduce INPUT OUTPUT [SIGNATURE] [--ledger FILE] [--strategy ddmin|dependency]\n"
                 "       inf-failure reduce-external INPUT OUTPUT SIGNATURE [--ledger FILE] [--timeout SECONDS] -- COMMAND [ARGS...]\n"
                 "       inf-failure bundle TRACE DIR [SIGNATURE] [--origin synthetic|redacted|unredacted]\n"
                 "       inf-failure verify DIR\n"
                 "       inf-failure --version\n";
    return 3;
  } catch (const std::exception& e) {
    std::cerr << "INVALID: " << e.what() << '\n';
    return 3;
  }
}
