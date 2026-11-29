#pragma once

#include "inf_failure/replay.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace inf_failure {
// Lowercase hexadecimal SHA-256 digest (FIPS 180-4).
std::string sha256_hex(std::string_view);

// IFB version 1 manifest; see docs/REFERENCE.md for the exact layout.
inline constexpr const char* replay_mode = "external-replay-cpu-reference-harness";
struct Manifest {
  std::string tool_version{version()};
  std::string environment{"cpu-reference-v1"};
  std::string mode{replay_mode};
  std::string target;
  std::string expected_verdict{"SAME_FAILURE"};
  std::vector<std::uint64_t> witness;
  std::uint64_t events{};
  std::string origin{"unspecified"};
  std::uint64_t validation_successes{}, validation_trials{};
};
std::string format_manifest(const Manifest&);
Manifest parse_manifest(const std::string&);  // throws std::invalid_argument

struct BundleOptions {
  std::string target{"stale-generation"};
  std::string origin{"unspecified"};  // unspecified, synthetic, redacted, or unredacted
  std::size_t validation_trials{3};
};
// Replays the trace from fresh state. Only when it is SAME_FAILURE for the target, and every
// fresh validation trial agrees, is DIR created with case.iff, MANIFEST, REPRODUCE.md, and
// SHA256SUMS. Otherwise nothing is created and the rejecting result is returned.
// Throws if DIR already exists or a file cannot be written.
Result export_bundle(const Trace&, const std::filesystem::path& dir, const BundleOptions& = {});
// Checks SHA256SUMS, parses MANIFEST, and replays case.iff from fresh state. Integrity or
// manifest problems are INVALID; otherwise the replay verdict, which must also match the witness.
Result verify_bundle(const std::filesystem::path& dir);
} // namespace inf_failure
