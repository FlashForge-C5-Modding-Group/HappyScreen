#ifdef HAPPY_PLUGINS
#include "plugin_process.h"

#include <fmt/format.h>

#include <cerrno>
#include <csignal>
#include <cstring>
#include <ctime>
#include <fcntl.h>
#include <fstream>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

namespace {

constexpr size_t MOST_LINE = 1024 * 1024;

// In the new process, where nothing may be allocated: other threads were in the
// middle of anything.
[[noreturn]] void become(int talk, int picture, const char *folder, const char *program, char *const argv[], char *const env[],
                         rlim_t memory) {
  // out of the way first: either could have the other's number
  const int talk_at = fcntl(talk, F_DUPFD, 10);
  const int picture_at = picture >= 0 ? fcntl(picture, F_DUPFD, 10) : -1;
  dup2(talk_at, PluginProcess::TALK_FD);
  if (picture_at >= 0) {
    dup2(picture_at, PluginProcess::PICTURE_FD);
  }
  for (int other = picture_at >= 0 ? PluginProcess::PICTURE_FD + 1 : PluginProcess::TALK_FD + 1; other < 256; other++) {
    close(other);  // the screen, the touch panel, the connection to the printer
  }
  const int nothing = open("/dev/null", O_RDONLY);
  if (nothing >= 0) {
    dup2(nothing, STDIN_FILENO);
    close(nothing);
  }
  prctl(PR_SET_PDEATHSIG, SIGKILL);
  setpriority(PRIO_PROCESS, 0, 15);
  const rlimit most = {memory, memory};
  setrlimit(RLIMIT_DATA, &most);
  const rlimit no_dump = {0, 0};
  setrlimit(RLIMIT_CORE, &no_dump);
  // when the printer runs out of memory, before Klipper
  const int score = open("/proc/self/oom_score_adj", O_WRONLY);
  if (score >= 0) {
    const ssize_t written = write(score, "900", 3);
    (void)written;
    close(score);
  }
  signal(SIGPIPE, SIG_DFL);
  if (chdir(folder) == 0) {
    execve(program, argv, env);
  }
  _exit(127);
}

std::vector<char *> pointers(const std::vector<std::string> &texts) {
  std::vector<char *> all;
  for (const auto &text : texts) {
    all.push_back(const_cast<char *>(text.c_str()));
  }
  return all;
}

}  // namespace

pid_t PluginProcess::start(const Start &what, Talk *talk) {
  int ends[2];
  if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, ends) != 0) {
    return -1;
  }
  auto arguments = pointers(what.arguments);
  arguments.push_back(nullptr);
  auto environment = pointers(what.environment);
  for (char **at = environ; *at != nullptr; at++) {
    environment.push_back(*at);
  }
  environment.push_back(nullptr);
  const pid_t pid = fork();
  if (pid == 0) {
    become(ends[1], what.picture, what.folder.c_str(), what.program.c_str(), arguments.data(), environment.data(),
           static_cast<rlim_t>(what.memory_kb) * 1024 * 2);
  }
  const int error = errno;
  close(ends[1]);
  if (pid < 0) {
    close(ends[0]);
    errno = error;
    return -1;
  }
  fcntl(ends[0], F_SETFL, O_NONBLOCK);
  talk->fd = ends[0];
  talk->in.clear();
  talk->too_much = false;
  talk->out.clear();
  return pid;
}

std::string PluginProcess::how_it_ended(pid_t pid, const Talk &talk) {
  int status = 0;
  for (int waited = 0; waited < 100 && !talk.too_much; waited++) {
    if (waitpid(pid, &status, WNOHANG) != 0) {
      if (WIFSIGNALED(status)) {
        return fmt::format("It crashed ({})", strsignal(WTERMSIG(status)));
      }
      return WEXITSTATUS(status) == 0     ? ""
             : WEXITSTATUS(status) == 127 ? "It could not be started"
                                          : fmt::format("It ended with an error ({})", WEXITSTATUS(status));
    }
    usleep(2000);
  }
  kill(pid, SIGKILL);
  waitpid(pid, nullptr, 0);
  return talk.too_much ? "It said too much at once" : "It closed its connection";
}

double PluginProcess::processor_time(pid_t pid) {
  clockid_t clock;
  timespec t;
  if (clock_getcpuclockid(pid, &clock) != 0 || clock_gettime(clock, &t) != 0) {
    return 0;
  }
  return static_cast<double>(t.tv_sec) + static_cast<double>(t.tv_nsec) / 1e9;
}

long PluginProcess::memory_kb(pid_t pid) {
  long pages = 0, resident = 0, shared = 0;
  std::ifstream("/proc/" + std::to_string(pid) + "/statm") >> pages >> resident >> shared;
  return (resident - shared) * (sysconf(_SC_PAGESIZE) / 1024);
}

bool PluginProcess::Talk::write() {
  while (!out.empty()) {
    const ssize_t sent = send(fd, out.data(), out.size(), MSG_NOSIGNAL | MSG_DONTWAIT);
    if (sent <= 0) {
      return false;  // later, or it has ended, which reading finds out
    }
    out.erase(0, static_cast<size_t>(sent));
  }
  return true;
}

std::vector<nlohmann::json> PluginProcess::Talk::read(bool *gone) {
  std::vector<nlohmann::json> lines;
  char part[16384];
  const ssize_t n = ::read(fd, part, sizeof(part));
  if (n <= 0) {
    *gone = n == 0 || (errno != EAGAIN && errno != EINTR);
    return lines;
  }
  in.append(part, static_cast<size_t>(n));
  size_t start = 0, end;
  while ((end = in.find('\n', start)) != std::string::npos) {
    lines.push_back(nlohmann::json::parse(in.begin() + static_cast<std::ptrdiff_t>(start),
                                          in.begin() + static_cast<std::ptrdiff_t>(end), nullptr, false));
    start = end + 1;
  }
  in.erase(0, start);
  *gone = too_much = in.size() > MOST_LINE;
  return lines;
}

void PluginProcess::Talk::close() {
  if (fd >= 0) {
    ::close(fd);
    fd = -1;
  }
}
#endif
