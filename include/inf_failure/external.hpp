#pragma once

#include "inf_failure/reduce.hpp"
#include "inf_failure/replay.hpp"

#include <chrono>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// Reduction of plain line files with an external runner command (POSIX only); see the
// reduce-external section of docs/REFERENCE.md.
namespace inf_failure {
// A text file split into lines. Each entry of LINES keeps its line terminator ("\n", so "\r\n"
// stays intact), except a final line without one. Blank lines (empty or whitespace-only) and
// lines whose first byte is '#' are always kept; every other line is a removable unit whose ID
// is its 1-based line number, counting every line.
struct LineFile {
  std::vector<std::string> lines;
  std::vector<char> unit;  // one entry per line: 1 for a removable unit
};
LineFile parse_lines(std::string_view content);
LineFile read_lines(const std::filesystem::path&);  // throws std::invalid_argument if unreadable
// One event per unit, in file order, with the line number as event ID. Only the IDs are
// meaningful; the trace is the input to reduce(), not an IFF case.
Trace unit_trace(const LineFile&);
// The kept lines plus the units listed in CANDIDATE, in original order, byte for byte.
// Throws std::invalid_argument if CANDIDATE names an ID that is not a unit of FILE.
std::string candidate_text(const LineFile& file, const Trace& candidate);

struct ExternalCommand {
  std::vector<std::string> argv;  // COMMAND [ARGS...]; the candidate path is appended
  std::chrono::seconds timeout{300};
};
// Runs COMMAND [ARGS...] CANDIDATE_PATH as a new process (PATH lookup, no shell) in its own
// process group, with INF_FAILURE_TARGET=TARGET added to the inherited environment and
// stdin, stdout, and stderr connected to /dev/null. The exit code is the verdict: 0
// SAME_FAILURE (signature TARGET), 1 NO_MATCH, 2 DIFFERENT_FAILURE (signature "unreported"),
// 3 INVALID, 4 INCONCLUSIVE. Any other exit code, death by a signal, failure to start, or
// timeout (the process group is killed with SIGKILL and reaped) is INCONCLUSIVE.
Result run_external(const ExternalCommand&, const std::string& candidate_path, const std::string& target);
// A Runner for reduce(): each call writes the candidate's text to a new temporary file
// (mkstemp, in $TMPDIR or /tmp), runs the command on it once, and removes the file.
Runner external_runner(LineFile, ExternalCommand);
} // namespace inf_failure
