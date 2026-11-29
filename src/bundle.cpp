#include "inf_failure/bundle.hpp"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <exception>
#include <fstream>
#include <iterator>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace inf_failure {
namespace fs = std::filesystem;
namespace {
const std::set<std::string> listed{"MANIFEST", "REPRODUCE.md", "case.iff"};
const std::set<std::string> origins{"unspecified", "synthetic", "redacted", "unredacted"};

bool atom(const std::string& s) {
  return !s.empty() && s.find_first_of(" \t\r\n") == std::string::npos;
}
std::uint64_t decimal(const std::string& s) {
  std::uint64_t v{};
  const auto* end = s.data() + s.size();
  if (s.empty() || (s.size() > 1 && s[0] == '0') || std::from_chars(s.data(), end, v).ptr != end ||
      s.find_first_not_of("0123456789") != std::string::npos)
    throw std::invalid_argument("invalid manifest number: " + s);
  return v;
}
std::string witness_list(const std::vector<std::uint64_t>& w, const char* separator) {
  std::string out;
  for (std::size_t i = 0; i < w.size(); ++i) out += (i ? separator : "") + std::to_string(w[i]);
  return out;
}
std::string read_file(const fs::path& p, std::uintmax_t limit) {
  if (!fs::is_regular_file(fs::symlink_status(p))) throw std::invalid_argument("missing or non-regular file: " + p.filename().string());
  if (fs::file_size(p) > limit) throw std::invalid_argument("file too large: " + p.filename().string());
  std::ifstream in(p, std::ios::binary);
  std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  if (in.bad()) throw std::invalid_argument("cannot read " + p.filename().string());
  return data;
}
void write_file(const fs::path& p, const std::string& data) {
  std::ofstream out(p, std::ios::binary);
  out << data;
  out.close();
  if (!out) throw std::runtime_error("cannot write " + p.string());
}
std::string reproduce_text(const Manifest& m) {
  std::ostringstream s;
  s << "# Reproduce this case\n\n"
       "This is a synthetic case for the inf-failure CPU reference harness (`cpu-reference-v1`),\n"
       "replayed externally from fresh state. It is not a serving-engine reproducer.\n\n"
       "1. From inside this directory, check file integrity:\n\n"
       "   ```sh\n"
       "   sha256sum -c SHA256SUMS        # Linux\n"
       "   shasum -a 256 -c SHA256SUMS    # macOS\n"
       "   ```\n\n"
       "2. Replay the case with inf-failure " << m.tool_version << " or a compatible later version,\n"
       "   passing the path of this directory:\n\n"
       "   ```sh\n"
       "   inf-failure verify BUNDLE_DIR\n"
       "   ```\n\n"
       "   Expected output, with exit code 0:\n\n"
       "   ```text\n"
       "   SAME_FAILURE signature=" << m.target << " witness=" << witness_list(m.witness, ",")
    << ", detail=observed reference invariant violation\n"
       "   ```\n\n"
       "Any other first word is the verdict that was observed instead. Exit codes: 1 NO_MATCH,\n"
       "2 DIFFERENT_FAILURE, 3 INVALID (including checksum or manifest problems), 4 INCONCLUSIVE.\n\n"
       "A matching signature is evidence of reproduction, not proof of an identical root cause.\n"
       "Exported validation: " << m.validation_successes << '/' << m.validation_trials
    << " fresh trials matched. Origin: " << m.origin << ".\n";
  return s.str();
}
Result invalid(std::string why) { return {Verdict::invalid, {}, std::move(why), {}}; }
} // namespace

std::string format_manifest(const Manifest& m) {
  std::ostringstream s;
  s << "IFB 1\n"
    << "tool-version " << m.tool_version << '\n'
    << "environment " << m.environment << '\n'
    << "replay-mode " << m.mode << '\n'
    << "target-signature " << m.target << '\n'
    << "expected-verdict " << m.expected_verdict << '\n'
    << "expected-witness " << witness_list(m.witness, ",") << '\n'
    << "event-count " << m.events << '\n'
    << "origin " << m.origin << '\n'
    << "validation " << m.validation_successes << '/' << m.validation_trials << '\n';
  return s.str();
}

Manifest parse_manifest(const std::string& text) {
  static const std::vector<std::string> keys{"IFB", "tool-version", "environment", "replay-mode",
      "target-signature", "expected-verdict", "expected-witness", "event-count", "origin", "validation"};
  if (text.empty() || text.back() != '\n') throw std::invalid_argument("manifest must end with a newline");
  std::vector<std::string> values;
  std::size_t start = 0;
  while (start < text.size()) {
    const auto stop = text.find('\n', start);
    const auto line = text.substr(start, stop - start);
    start = stop + 1;
    const auto space = line.find(' ');
    if (values.size() >= keys.size() || space == std::string::npos || line.substr(0, space) != keys[values.size()])
      throw std::invalid_argument("unexpected manifest line: " + line);
    auto value = line.substr(space + 1);
    if (!atom(value)) throw std::invalid_argument("malformed manifest value: " + line);
    values.push_back(std::move(value));
  }
  if (values.size() != keys.size()) throw std::invalid_argument("manifest is missing keys");
  Manifest m;
  if (values[0] != "1") throw std::invalid_argument("unsupported manifest version");
  m.tool_version = values[1];
  m.environment = values[2];
  m.mode = values[3];
  m.target = values[4];
  m.expected_verdict = values[5];
  if (m.environment != "cpu-reference-v1") throw std::invalid_argument("unsupported environment");
  if (m.mode != replay_mode) throw std::invalid_argument("unsupported replay mode");
  if (m.expected_verdict != "SAME_FAILURE") throw std::invalid_argument("unsupported expected verdict");
  m.witness.clear();
  std::size_t from = 0;
  for (;;) {
    const auto comma = values[6].find(',', from);
    const auto id = decimal(values[6].substr(from, comma == std::string::npos ? std::string::npos : comma - from));
    if (!id) throw std::invalid_argument("zero witness ID");
    m.witness.push_back(id);
    if (comma == std::string::npos) break;
    from = comma + 1;
  }
  m.events = decimal(values[7]);
  m.origin = values[8];
  if (!origins.contains(m.origin)) throw std::invalid_argument("unknown origin: " + m.origin);
  const auto slash = values[9].find('/');
  if (slash == std::string::npos) throw std::invalid_argument("validation must be SUCCESSES/TRIALS");
  m.validation_successes = decimal(values[9].substr(0, slash));
  m.validation_trials = decimal(values[9].substr(slash + 1));
  if (!m.validation_trials || m.validation_successes > m.validation_trials)
    throw std::invalid_argument("inconsistent validation counts");
  return m;
}

Result export_bundle(const Trace& trace, const fs::path& dir, const BundleOptions& options) {
  if (fs::exists(fs::symlink_status(dir))) throw std::invalid_argument("bundle directory already exists");
  if (!origins.contains(options.origin)) throw std::invalid_argument("origin must be synthetic, redacted, or unredacted");
  if (!options.validation_trials) throw std::invalid_argument("at least one validation trial is required");
  const auto gate = replay(trace, options.target);
  if (gate.verdict != Verdict::same_failure) return gate;
  Manifest m;
  m.target = options.target;
  m.witness = gate.witness;
  m.events = trace.events.size();
  m.origin = options.origin;
  m.validation_trials = options.validation_trials;
  for (std::size_t i = 0; i < options.validation_trials; ++i) {
    auto r = replay(trace, options.target);
    if (r.verdict != Verdict::same_failure) return r;
    if (r.witness != gate.witness) return {Verdict::inconclusive, r.signature, "fresh validation witness changed", r.witness};
    ++m.validation_successes;
  }
  std::ostringstream iff;
  write_trace(iff, trace);
  const std::map<std::string, std::string> files{
      {"MANIFEST", format_manifest(m)}, {"REPRODUCE.md", reproduce_text(m)}, {"case.iff", iff.str()}};
  std::string sums;
  for (const auto& [file, data] : files) sums += sha256_hex(data) + "  " + file + "\n";
  if (!fs::create_directory(dir)) throw std::invalid_argument("bundle directory already exists");
  try {
    for (const auto& [file, data] : files) write_file(dir / file, data);
    write_file(dir / "SHA256SUMS", sums);
  } catch (...) {
    std::error_code ignored;
    fs::remove_all(dir, ignored);
    throw;
  }
  Result done = gate;
  done.detail = "bundle exported; validation=" + std::to_string(m.validation_successes) + "/" +
                std::to_string(m.validation_trials);
  return done;
}

Result verify_bundle(const fs::path& dir) {
  try {
    if (!fs::is_directory(dir)) return invalid("bundle directory not found");
    const auto sums = read_file(dir / "SHA256SUMS", 4096);
    if (sums.empty() || sums.back() != '\n') return invalid("SHA256SUMS must end with a newline");
    std::map<std::string, std::string> digests;
    std::size_t start = 0;
    while (start < sums.size()) {
      const auto stop = sums.find('\n', start);
      const auto line = sums.substr(start, stop - start);
      start = stop + 1;
      if (line.size() < 67 || line.compare(64, 2, "  ") != 0 ||
          line.find_first_not_of("0123456789abcdef") < 64) return invalid("malformed SHA256SUMS line");
      const auto file = line.substr(66);
      if (file.empty() || file.front() == '/' || file.find_first_of("/\\") != std::string::npos ||
          file == "." || file == ".." || file.find_first_of(" \t\r") != std::string::npos)
        return invalid("unsafe path in SHA256SUMS: " + file);
      if (!listed.contains(file)) return invalid("unexpected file listed in SHA256SUMS: " + file);
      if (!digests.emplace(file, line.substr(0, 64)).second) return invalid("duplicate SHA256SUMS entry: " + file);
    }
    for (const auto& file : listed)
      if (!digests.contains(file)) return invalid("SHA256SUMS does not list " + file);
    std::map<std::string, std::string> contents;
    for (const auto& [file, digest] : digests) {
      auto data = read_file(dir / file, std::uintmax_t{1} << 28);
      if (sha256_hex(data) != digest) return invalid("checksum mismatch for " + file);
      contents.emplace(file, std::move(data));
    }
    const auto m = parse_manifest(contents.at("MANIFEST"));
    std::istringstream in(contents.at("case.iff"));
    const auto trace = read_trace(in);
    if (trace.events.size() != m.events) return invalid("manifest event count does not match case.iff");
    auto r = replay(trace, m.target);
    if (r.verdict == Verdict::same_failure && r.witness != m.witness)
      return {Verdict::invalid, r.signature, "replay witness does not match manifest", r.witness};
    return r;
  } catch (const std::exception& e) {
    return invalid(e.what());
  }
}
} // namespace inf_failure
