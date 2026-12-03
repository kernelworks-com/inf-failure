#include "inf_failure/external.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace inf_failure {
namespace {
constexpr const char* target_variable = "INF_FAILURE_TARGET";

bool kept_line(const std::string& line) {
  if (!line.empty() && line.front() == '#') return true;
  return line.find_first_not_of(" \t\r\n\v\f") == std::string::npos;
}

// A candidate file created with mkstemp and removed when this object goes away.
class TempFile {
 public:
  explicit TempFile(const std::string& content) {
    const char* dir = std::getenv("TMPDIR");
    std::string pattern = (dir && *dir ? std::string(dir) : std::string("/tmp")) + "/inf-failure-XXXXXX";
    std::vector<char> name(pattern.begin(), pattern.end());
    name.push_back('\0');
    const int fd = ::mkstemp(name.data());
    if (fd == -1) throw std::runtime_error("cannot create candidate file: " + std::string(std::strerror(errno)));
    path_.assign(name.data());
    std::size_t done = 0;
    while (done < content.size()) {
      const auto n = ::write(fd, content.data() + done, content.size() - done);
      if (n == -1 && errno == EINTR) continue;
      if (n <= 0) {
        const int error = errno;
        ::close(fd);
        ::unlink(path_.c_str());
        throw std::runtime_error("cannot write candidate file: " + std::string(std::strerror(error)));
      }
      done += static_cast<std::size_t>(n);
    }
    if (::close(fd) == -1) {
      const int error = errno;
      ::unlink(path_.c_str());
      throw std::runtime_error("cannot finish candidate file: " + std::string(std::strerror(error)));
    }
  }
  ~TempFile() { ::unlink(path_.c_str()); }
  TempFile(const TempFile&) = delete;
  TempFile& operator=(const TempFile&) = delete;
  const std::string& path() const { return path_; }

 private:
  std::string path_;
};

struct SpawnSetup {
  posix_spawn_file_actions_t actions{};
  posix_spawnattr_t attributes{};
  bool have_actions = false, have_attributes = false;
  ~SpawnSetup() {
    if (have_actions) posix_spawn_file_actions_destroy(&actions);
    if (have_attributes) posix_spawnattr_destroy(&attributes);
  }
};

Result inconclusive(const std::string& detail) { return {Verdict::inconclusive, {}, detail, {}}; }

void pause_briefly(long long microseconds) {
  timespec delay{};
  delay.tv_sec = static_cast<std::time_t>(microseconds / 1000000);
  delay.tv_nsec = static_cast<long>((microseconds % 1000000) * 1000);
  ::nanosleep(&delay, nullptr);
}

void reap(pid_t pid, int& status) {
  while (::waitpid(pid, &status, 0) == -1 && errno == EINTR) {
  }
}

void kill_runner(pid_t pid) {
  ::kill(-pid, SIGKILL);  // its process group, including anything it started there
  ::kill(pid, SIGKILL);
}
} // namespace

LineFile parse_lines(std::string_view content) {
  LineFile out;
  std::size_t start = 0;
  while (start < content.size()) {
    const auto end = content.find('\n', start);
    const auto stop = end == std::string_view::npos ? content.size() : end + 1;
    out.lines.emplace_back(content.substr(start, stop - start));
    out.unit.push_back(kept_line(out.lines.back()) ? 0 : 1);
    start = stop;
  }
  return out;
}

LineFile read_lines(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) throw std::invalid_argument("cannot open input");
  std::ostringstream content;
  content << in.rdbuf();
  if (in.bad()) throw std::invalid_argument("cannot read input");
  return parse_lines(content.str());
}

Trace unit_trace(const LineFile& file) {
  Trace t;
  t.environment = "external-lines";
  for (std::size_t i = 0; i < file.lines.size(); ++i) {
    if (!file.unit[i]) continue;
    Event e;
    e.id = i + 1;
    e.kind = Kind::assertion;
    e.state = "line";
    t.events.push_back(std::move(e));
  }
  return t;
}

std::string candidate_text(const LineFile& file, const Trace& candidate) {
  std::set<std::uint64_t> ids;
  for (const auto& e : candidate.events) {
    if (e.id == 0 || e.id > file.lines.size() || !file.unit[e.id - 1])
      throw std::invalid_argument("candidate names a line that is not a removable unit");
    ids.insert(e.id);
  }
  std::string out;
  for (std::size_t i = 0; i < file.lines.size(); ++i)
    if (!file.unit[i] || ids.contains(i + 1)) out += file.lines[i];
  return out;
}

Result run_external(const ExternalCommand& command, const std::string& candidate_path, const std::string& target) {
  if (command.argv.empty() || command.argv.front().empty()) return inconclusive("no runner command");
  std::vector<std::string> args = command.argv;
  args.push_back(candidate_path);
  std::vector<char*> argv;
  for (auto& a : args) argv.push_back(a.data());
  argv.push_back(nullptr);

  std::string assignment = std::string(target_variable) + "=" + target;
  const auto prefix = std::string(target_variable) + "=";
  std::vector<char*> envp;
  for (char** e = environ; e && *e; ++e)
    if (std::strncmp(*e, prefix.c_str(), prefix.size()) != 0) envp.push_back(*e);
  envp.push_back(assignment.data());
  envp.push_back(nullptr);

  SpawnSetup setup;
  int rc = posix_spawn_file_actions_init(&setup.actions);
  if (rc == 0) {
    setup.have_actions = true;
    rc = posix_spawn_file_actions_addopen(&setup.actions, 0, "/dev/null", O_RDONLY, 0);
  }
  if (rc == 0) rc = posix_spawn_file_actions_addopen(&setup.actions, 1, "/dev/null", O_WRONLY, 0);
  if (rc == 0) rc = posix_spawn_file_actions_addopen(&setup.actions, 2, "/dev/null", O_WRONLY, 0);
  if (rc == 0) {
    rc = posix_spawnattr_init(&setup.attributes);
    if (rc == 0) setup.have_attributes = true;
  }
  if (rc == 0) rc = posix_spawnattr_setflags(&setup.attributes, POSIX_SPAWN_SETPGROUP);
  if (rc == 0) rc = posix_spawnattr_setpgroup(&setup.attributes, 0);
  pid_t pid = -1;
  if (rc == 0) rc = posix_spawnp(&pid, argv[0], &setup.actions, &setup.attributes, argv.data(), envp.data());
  if (rc != 0) return inconclusive("cannot start runner: " + std::string(std::strerror(rc)));

  const auto deadline = std::chrono::steady_clock::now() + command.timeout;
  long long delay = 1000;  // microseconds; grows to 50 ms between checks
  int status = 0;
  for (;;) {
    const pid_t waited = ::waitpid(pid, &status, WNOHANG);
    if (waited == pid) break;
    if (waited == -1 && errno != EINTR) {
      const int error = errno;
      kill_runner(pid);
      reap(pid, status);
      return inconclusive("cannot wait for runner: " + std::string(std::strerror(error)));
    }
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) {
      kill_runner(pid);
      reap(pid, status);
      return inconclusive("runner timed out after " + std::to_string(command.timeout.count()) + "s and was killed");
    }
    const auto left = std::chrono::duration_cast<std::chrono::microseconds>(deadline - now).count();
    pause_briefly(std::min<long long>(delay, left + 1));
    delay = std::min<long long>(delay * 2, 50000);
  }
  if (WIFSIGNALED(status)) return inconclusive("runner killed by signal " + std::to_string(WTERMSIG(status)));
  if (!WIFEXITED(status)) return inconclusive("runner ended without an exit code");
  const int code = WEXITSTATUS(status);
  const std::string detail = "runner exit " + std::to_string(code);
  switch (code) {
    case 0: return {Verdict::same_failure, target, detail, {}};
    case 1: return {Verdict::no_match, {}, detail, {}};
    case 2: return {Verdict::different_failure, "unreported", detail, {}};
    case 3: return {Verdict::invalid, {}, detail, {}};
    case 4: return {Verdict::inconclusive, {}, detail, {}};
    default: return inconclusive(detail + " is not a verdict code");
  }
}

Runner external_runner(LineFile file, ExternalCommand command) {
  if (command.argv.empty() || command.argv.front().empty()) throw std::invalid_argument("no runner command");
  if (command.timeout.count() <= 0) throw std::invalid_argument("timeout must be positive");
  return [file = std::move(file), command = std::move(command)](const Trace& candidate, const std::string& target) {
    const TempFile temp(candidate_text(file, candidate));
    return run_external(command, temp.path(), target);
  };
}
} // namespace inf_failure
