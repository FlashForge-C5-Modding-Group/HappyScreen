// test_self_update.cpp
//
// Updates a running copy of this very program the way moonraker does: unlink,
// copy the new file in, make it executable last. The copy has to notice, start
// the new file in its own place, and not before that file is complete.

#undef NDEBUG
#include "self_update.h"

#include <cassert>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <iterator>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static void put_file(const std::string &from, const std::string &to, size_t keep = std::string::npos) {
  std::ifstream in(from, std::ios::binary);
  std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  std::ofstream(to, std::ios::binary) << data.substr(0, keep);
}

// runs as the installed program: argv = <path> child <source binary>
static int child(const std::string &path, const std::string &source) {
  if (const char *pid = std::getenv("SELF_UPDATE_PID")) {
    // the new version, started by restart()
    assert(std::atoi(pid) == getpid());
    assert(fcntl(std::atoi(std::getenv("SELF_UPDATE_FD")), F_GETFD) == -1);  // old connections are gone
    SelfUpdate again;
    assert(!again.replaced() && !again.replaced());  // and it does not loop
    return 42;
  }
  SelfUpdate update;
  assert(!update.replaced() && !update.replaced());

  unlink(path.c_str());
  assert(!update.replaced() && !update.replaced());  // gone, nothing to start
  put_file(source, path, 1000);
  chmod(path.c_str(), 0644);
  assert(!update.replaced() && !update.replaced());  // half copied
  put_file(source, path);
  assert(!update.replaced() && !update.replaced());  // whole, not executable yet
  chmod(path.c_str(), 0755);
  assert(!update.replaced());  // first sight of it
  assert(update.replaced());

  const int fd = open("/dev/null", O_RDONLY);
  assert(fd > 2);
  setenv("SELF_UPDATE_PID", std::to_string(getpid()).c_str(), 1);
  setenv("SELF_UPDATE_FD", std::to_string(fd).c_str(), 1);
  update.restart();
}

int main(int argc, char **argv) {
  if (argc == 3 && std::strcmp(argv[1], "child") == 0) {
    return child(argv[0], argv[2]);
  }
  char self[4096] = {};
  assert(readlink("/proc/self/exe", self, sizeof(self) - 1) > 0);
  char dir[] = "/tmp/self-update-XXXXXX";
  assert(mkdtemp(dir));
  const std::string installed = std::string(dir) + "/program";
  put_file(self, installed);
  chmod(installed.c_str(), 0755);

  const pid_t pid = fork();
  if (pid == 0) {
    execl(installed.c_str(), installed.c_str(), "child", self, (char *)nullptr);
    _exit(1);
  }
  int status = 0;
  waitpid(pid, &status, 0);
  unlink(installed.c_str());
  rmdir(dir);
  assert(WIFEXITED(status) && WEXITSTATUS(status) == 42);
  std::cout << "Self update tests passed" << std::endl;
}
