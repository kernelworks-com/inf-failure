#include "inf_failure/bundle.hpp"
#include "inf_failure/reduce.hpp"
#include "inf_failure/replay.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>

using namespace inf_failure;
namespace fs = std::filesystem;
void check(bool condition, const char* message) {
  if (!condition) { std::cerr << message << '\n'; std::exit(1); }
}
std::string slurp(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
void put(const fs::path& p, const std::string& data) {
  std::ofstream out(p, std::ios::binary);
  out << data;
}
void resum(const fs::path& dir) {
  std::string sums;
  for (const char* f : {"MANIFEST", "REPRODUCE.md", "case.iff"}) sums += sha256_hex(slurp(dir / f)) + "  " + f + "\n";
  put(dir / "SHA256SUMS", sums);
}
bool throws(auto f) {
  try { f(); } catch (const std::exception&) { return true; }
  return false;
}

int main(int argc, char** argv) {
  check(argc == 2, "usage: bundle_test WORK_DIR");
  const fs::path work = argv[1];
  fs::remove_all(work);
  fs::create_directories(work);

  check(sha256_hex("") == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", "sha256 empty");
  check(sha256_hex("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "sha256 abc");
  check(sha256_hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
        "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", "sha256 two blocks");
  check(sha256_hex(std::string(1000000, 'a')) ==
        "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0", "sha256 million a");

  Manifest m;
  m.target = "stale-generation";
  m.witness = {3, 9, 12};
  m.events = 5;
  m.validation_successes = m.validation_trials = 3;
  const auto text = format_manifest(m);
  check(text.rfind("IFB 1\ntool-version " + std::string(version()) + "\n", 0) == 0, "manifest header");
  const auto parsed = parse_manifest(text);
  check(parsed.witness == m.witness && parsed.events == 5 && parsed.target == m.target && parsed.origin == "unspecified" &&
        parsed.validation_trials == 3, "manifest round trip");
  check(format_manifest(parsed) == text, "manifest canonical");
  auto edit = [&](const std::string& from, const std::string& to) {
    auto t = text; t.replace(t.find(from), from.size(), to); return t;
  };
  for (const auto& bad : {edit("IFB 1", "IFB 2"), edit("origin unspecified", "origin public"),
                          edit("event-count 5", "event-count 05"), edit("3,9,12", "3,,12"), edit("3,9,12", "3,0"),
                          edit("validation 3/3", "validation 4/3"), edit("validation 3/3", "validation 3"),
                          edit("replay-mode ", "replay-mode  "), edit("origin unspecified\n", ""),
                          text + "extra 1\n", text.substr(0, text.size() - 1), edit("event-count 5", "event-count -5"),
                          edit("environment cpu-reference-v1", "environment gpu"),
                          edit("tool-version", "version")})
    check(throws([&] { (void)parse_manifest(bad); }), "malformed manifest rejected");

  const auto reduced = reduce(long_fixture()).trace;
  const auto dir = work / "case";
  const auto exported = export_bundle(reduced, dir, {"stale-generation", "synthetic", 3});
  check(exported.verdict == Verdict::same_failure && exported.detail == "bundle exported; validation=3/3", "bundle exported");
  for (const char* f : {"MANIFEST", "REPRODUCE.md", "SHA256SUMS", "case.iff"}) check(fs::is_regular_file(dir / f), "bundle file");
  check(std::distance(fs::directory_iterator(dir), fs::directory_iterator()) == 4, "no ledger or extra files in bundle");
  const auto manifest = parse_manifest(slurp(dir / "MANIFEST"));
  check(manifest.origin == "synthetic" && manifest.events == 5 && manifest.witness == replay(reduced).witness, "manifest contents");
  const auto sums = slurp(dir / "SHA256SUMS");
  check(sums == sha256_hex(slurp(dir / "MANIFEST")) + "  MANIFEST\n" + sha256_hex(slurp(dir / "REPRODUCE.md")) +
                    "  REPRODUCE.md\n" + sha256_hex(slurp(dir / "case.iff")) + "  case.iff\n", "sha256sum format");
  check(slurp(dir / "REPRODUCE.md").find("not proof of an identical root cause") != std::string::npos, "evidence caveat");
  const auto verified = verify_bundle(dir);
  check(verified.verdict == Verdict::same_failure && verified.witness == manifest.witness, "fresh verification");
  check(throws([&] { (void)export_bundle(reduced, dir); }), "existing bundle directory refused");

  const auto benign_dir = work / "benign";
  check(export_bundle(fixture(true), benign_dir).verdict == Verdict::no_match && !fs::exists(benign_dir), "benign refused");
  check(export_bundle(long_fixture(), benign_dir, {"scheduler-assert", "unspecified", 3}).verdict ==
        Verdict::different_failure && !fs::exists(benign_dir), "different failure refused");
  check(throws([&] { (void)export_bundle(reduced, benign_dir, {"stale-generation", "public", 3}); }) &&
        !fs::exists(benign_dir), "unknown origin refused");

  // Each tampering scenario starts from a fresh copy of the verified bundle.
  auto tampered = [&](const char* label, auto change) {
    const auto copy = work / label;
    fs::copy(dir, copy, fs::copy_options::recursive);
    change(copy);
    const auto r = verify_bundle(copy);
    fs::remove_all(copy);
    return r.verdict;
  };
  auto replace = [](const fs::path& p, const std::string& from, const std::string& to) {
    auto t = slurp(p); t.replace(t.find(from), from.size(), to); put(p, t);
  };
  check(tampered("trace", [&](const fs::path& d) { put(d / "case.iff", slurp(d / "case.iff") + "\n"); }) == Verdict::invalid, "trace tamper");
  check(tampered("manifest", [&](const fs::path& d) { replace(d / "MANIFEST", "synthetic", "redacted"); }) == Verdict::invalid,
        "manifest tamper");
  check(tampered("witness", [&](const fs::path& d) {
          auto t = manifest; t.witness.back() += 1; put(d / "MANIFEST", format_manifest(t)); resum(d);
        }) == Verdict::invalid, "witness mismatch with recomputed sums");
  check(tampered("target", [&](const fs::path& d) {
          auto t = manifest; t.target = "scheduler-assert"; put(d / "MANIFEST", format_manifest(t)); resum(d);
        }) == Verdict::different_failure, "target change with recomputed sums");
  check(tampered("count", [&](const fs::path& d) {
          auto t = manifest; t.events = 6; put(d / "MANIFEST", format_manifest(t)); resum(d);
        }) == Verdict::invalid, "event count mismatch");
  check(tampered("traversal", [&](const fs::path& d) {
          put(d / "SHA256SUMS", slurp(d / "SHA256SUMS") + sha256_hex("") + "  ../escape\n");
        }) == Verdict::invalid, "path traversal rejected");
  check(tampered("absolute", [&](const fs::path& d) {
          put(d / "SHA256SUMS", slurp(d / "SHA256SUMS") + sha256_hex("") + "  /etc/hosts\n");
        }) == Verdict::invalid, "absolute path rejected");
  check(tampered("extra", [&](const fs::path& d) {
          put(d / "notes.txt", ""); put(d / "SHA256SUMS", slurp(d / "SHA256SUMS") + sha256_hex("") + "  notes.txt\n");
        }) == Verdict::invalid, "extra listed file rejected");
  check(tampered("duplicate", [&](const fs::path& d) {
          const auto s = slurp(d / "SHA256SUMS"); put(d / "SHA256SUMS", s + s.substr(0, s.find('\n') + 1));
        }) == Verdict::invalid, "duplicate entry rejected");
  check(tampered("unlisted", [&](const fs::path& d) {
          const auto s = slurp(d / "SHA256SUMS"); put(d / "SHA256SUMS", s.substr(s.find('\n') + 1));
        }) == Verdict::invalid, "missing listing rejected");
  check(tampered("missing", [&](const fs::path& d) { fs::remove(d / "REPRODUCE.md"); }) == Verdict::invalid, "missing file");
  check(tampered("crlf", [&](const fs::path& d) { replace(d / "SHA256SUMS", "\n", "\r\n"); }) == Verdict::invalid, "CRLF sums");
  check(tampered("benign", [&](const fs::path& d) {
          std::ofstream out(d / "case.iff"); write_trace(out, fixture(true)); out.close();
          auto t = manifest; t.events = 6; put(d / "MANIFEST", format_manifest(t)); resum(d);
        }) == Verdict::no_match, "replaced trace reports its own verdict");
  check(verify_bundle(work / "absent").verdict == Verdict::invalid, "missing bundle");

  fs::remove_all(work);
  std::cout << "bundle checks passed\n";
}
