#include "self_update.h"
#include "platform.h"

#include <algorithm>
#include <climits>
#include <cstdlib>
#include <dirent.h>
#include <fstream>
#include <iterator>
#include <unistd.h>
#include <vector>

static bool same_file(const struct stat &a, const struct stat &b) {
  return a.st_dev == b.st_dev && a.st_ino == b.st_ino && a.st_size == b.st_size && a.st_mtime == b.st_mtime;
}

SelfUpdate::SelfUpdate() {
  char buf[PATH_MAX];
  const ssize_t len = readlink("/proc/self/exe", buf, sizeof(buf));
  if (len > 0 && (size_t)len < sizeof(buf) && stat("/proc/self/exe", &running) == 0) {
    path.assign(buf, len);
  }
}

bool SelfUpdate::replaced() {
  struct stat now;
  // the executable bit is the last thing an update sets
  if (path.empty() || stat(path.c_str(), &now) != 0 || !S_ISREG(now.st_mode) || now.st_size == 0 ||
      access(path.c_str(), X_OK) != 0 || same_file(now, running)) {
    pending = {};
    return false;
  }
  if (same_file(now, pending)) {
    return true;
  }
  pending = now;
  return false;
}

void SelfUpdate::restart() {
#ifdef OS_ANDROID
  android_restart_app();
  sleep(10);  // this process ends meanwhile
  _exit(1);
#endif
  std::ifstream cmdline("/proc/self/cmdline", std::ios::binary);
  const std::string raw((std::istreambuf_iterator<char>(cmdline)), std::istreambuf_iterator<char>());
  cmdline.close();
  std::vector<std::string> args;
  for (size_t start = 0; start < raw.size();) {
    const size_t end = std::min(raw.find('\0', start), raw.size());
    args.push_back(raw.substr(start, end - start));
    start = end + 1;
  }
  if (args.empty()) {
    args.push_back(path);
  }
  std::vector<char *> argv;
  for (std::string &arg : args) {
    argv.push_back(&arg[0]);
  }
  argv.push_back(nullptr);

  // or moonraker would keep the old connection, and the touch device stay open
  std::vector<int> fds;
  if (DIR *dir = opendir("/proc/self/fd")) {
    while (struct dirent *entry = readdir(dir)) {
      const int fd = std::atoi(entry->d_name);
      if (fd > STDERR_FILENO && fd != dirfd(dir)) {
        fds.push_back(fd);
      }
    }
    closedir(dir);
  }
  for (int fd : fds) {
    close(fd);
  }
  execv(path.c_str(), argv.data());
  _exit(1);
}
