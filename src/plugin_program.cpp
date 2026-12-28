#ifdef HAPPY_PLUGINS
#include "plugin_program.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace {

// The last of the file, from the Makefile: this name, and the size in 12 digits
constexpr char MARK[] = "HappyPlugins";
constexpr size_t MARK_SIZE = sizeof(MARK) - 1;
constexpr size_t END_SIZE = MARK_SIZE + 12;

struct File {
  int fd;
  explicit File(int f) : fd(f) {}
  ~File() {
    if (fd >= 0) {
      close(fd);
    }
  }
  File(const File &) = delete;
  File &operator=(const File &) = delete;
};

// Where it is in this program's file
bool find(int self, off_t *at, off_t *size) {
  struct stat info;
  char end[END_SIZE + 1] = {};
  if (fstat(self, &info) != 0 || info.st_size < static_cast<off_t>(END_SIZE) ||
      pread(self, end, END_SIZE, info.st_size - static_cast<off_t>(END_SIZE)) != static_cast<ssize_t>(END_SIZE) ||
      std::memcmp(end, MARK, MARK_SIZE) != 0) {
    return false;
  }
  *size = static_cast<off_t>(std::strtoll(end + MARK_SIZE, nullptr, 10));
  *at = info.st_size - static_cast<off_t>(END_SIZE) - *size;
  return *size > 0 && *at > 0;
}

// Each part of it, until one is refused
template <typename Use>
bool each_part(int self, off_t at, off_t size, Use use) {
  char part[16384];
  for (off_t done = 0; done < size;) {
    const ssize_t n = pread(self, part, static_cast<size_t>(std::min<off_t>(sizeof(part), size - done)), at + done);
    if (n <= 0 || !use(part, n, done)) {
      return false;
    }
    done += n;
  }
  return true;
}

bool is_there(const std::string &path, int self, off_t at, off_t size) {
  const File file(open(path.c_str(), O_RDONLY | O_CLOEXEC));
  struct stat info;
  return file.fd >= 0 && fstat(file.fd, &info) == 0 && info.st_size == size && access(path.c_str(), X_OK) == 0 &&
         each_part(self, at, size, [&file](const char *part, ssize_t n, off_t done) {
           char same[16384];
           return pread(file.fd, same, static_cast<size_t>(n), done) == n && std::memcmp(part, same, static_cast<size_t>(n)) == 0;
         });
}

}  // namespace

std::string PluginProgram::unpack(const std::string &folder, std::string *wrong) {
  static std::string checked;  // once is enough: this program does not change while it runs
  const std::string path = folder + "/happyplugins";
  if (checked == path && access(path.c_str(), X_OK) == 0) {
    return path;
  }
  const File self(open("/proc/self/exe", O_RDONLY | O_CLOEXEC));
  off_t at = 0, size = 0;
  if (self.fd < 0 || !find(self.fd, &at, &size)) {
    *wrong = "This HappyScreen was built without happyplugins";
    return "";
  }
  if (!is_there(path, self.fd, at, size)) {
    const std::string next = path + ".new";
    bool written = false;
    {
      const File file(open(next.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0755));
      written = file.fd >= 0 && fchmod(file.fd, 0755) == 0 && each_part(self.fd, at, size, [&file](const char *part, ssize_t n, off_t) {
        return write(file.fd, part, static_cast<size_t>(n)) == n;
      });
    }
    if (!written || std::rename(next.c_str(), path.c_str()) != 0) {
      *wrong = "happyplugins cannot be written: " + std::string(std::strerror(errno));
      unlink(next.c_str());
      return "";
    }
  }
  checked = path;
  return path;
}
#endif
