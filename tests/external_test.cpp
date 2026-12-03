#include "inf_failure/external.hpp"
#include "inf_failure/reduce.hpp"

#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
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
Trace only(std::vector<std::uint64_t> keep) {
  Trace t;
  for (auto id : keep) t.events.push_back(Event{id, Kind::assertion, 0, 0, 0, "line", {}});
  return t;
}

int main() {
  // Units, kept lines, and IDs counted over every line; terminators are kept byte for byte.
  const std::string text = "# comment\nalpha\r\n\n  \t\nbeta  \n  # indented\n#\nlast";
  const auto file = parse_lines(text);
  check(file.lines.size() == 8, "eight lines");
  check(file.lines[1] == "alpha\r\n" && file.lines[7] == "last", "line bytes kept");
  check(ids(unit_trace(file)) == std::vector<std::uint64_t>{2, 5, 6, 8}, "unit IDs are line numbers");
  check(candidate_text(file, unit_trace(file)) == text, "all units give the input back");
  check(candidate_text(file, only({})) == "# comment\n\n  \t\n#\n", "no units leaves the kept lines");
  check(candidate_text(file, only({8, 2})) == "# comment\nalpha\r\n\n  \t\n#\nlast", "original order");
  bool refused = false;
  try { candidate_text(file, only({3})); } catch (const std::invalid_argument&) { refused = true; }
  check(refused, "a kept line is not a unit");
  check(parse_lines("").lines.empty(), "empty file has no lines");
  check(unit_trace(parse_lines("# only\n\n \n")).events.empty(), "comments and blanks are not units");
  check(parse_lines("a\n").lines.size() == 1, "a final newline does not start a line");

  // One process per call; exit codes map to verdicts. The script checks the target variable and
  // that the candidate (its last argument, $1 here) is a regular file.
  const std::string script = "test \"$INF_FAILURE_TARGET\" = target-x || exit 3; test -f \"$1\" || exit 3; exit \"$0\"";
  auto runner = external_runner(file, ExternalCommand{{"sh", "-c", script, "0"}, std::chrono::seconds(30)});
  const auto same = runner(unit_trace(file), "target-x");
  check(same.verdict == Verdict::same_failure && same.signature == "target-x", "exit 0 is SAME_FAILURE for the target");
  check(accepts(same, "target-x"), "exit 0 is accepted");
  auto with_code = [&](const std::string& code) {
    return external_runner(file, ExternalCommand{{"sh", "-c", script, code}, std::chrono::seconds(30)})(unit_trace(file),
                                                                                                         "target-x");
  };
  check(with_code("1").verdict == Verdict::no_match && with_code("1").signature.empty(), "exit 1 is NO_MATCH");
  const auto different = with_code("2");
  check(different.verdict == Verdict::different_failure && different.signature == "unreported", "exit 2");
  check(with_code("3").verdict == Verdict::invalid, "exit 3 is INVALID");
  check(with_code("4").verdict == Verdict::inconclusive, "exit 4 is INCONCLUSIVE");
  check(with_code("7").verdict == Verdict::inconclusive, "unknown exit code is INCONCLUSIVE");
  const auto missing = run_external(ExternalCommand{{"inf-failure-test-no-such-command"}, std::chrono::seconds(30)},
                                    "/dev/null", "target-x");
  check(missing.verdict == Verdict::inconclusive, "a command that cannot start is INCONCLUSIVE");
  const auto killed = run_external(ExternalCommand{{"sh", "-c", "kill -TERM $$"}, std::chrono::seconds(30)},
                                   "/dev/null", "target-x");
  check(killed.verdict == Verdict::inconclusive && killed.detail.find("signal") != std::string::npos,
        "death by signal is INCONCLUSIVE");
  const auto start = std::chrono::steady_clock::now();
  const auto slow = run_external(ExternalCommand{{"sh", "-c", "sleep 20"}, std::chrono::seconds(1)}, "/dev/null", "t");
  const auto elapsed = std::chrono::steady_clock::now() - start;
  check(slow.verdict == Verdict::inconclusive && slow.detail.find("timed out") != std::string::npos,
        "timeout is INCONCLUSIVE");
  check(elapsed < std::chrono::seconds(10), "timeout kills the runner promptly");

  bool rejected = false;
  try { external_runner(file, ExternalCommand{{}, std::chrono::seconds(1)}); } catch (const std::invalid_argument&) { rejected = true; }
  check(rejected, "empty command refused");
  std::cout << "external runner checks passed\n";
}
