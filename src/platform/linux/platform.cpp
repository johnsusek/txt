#include "platform/platform.hpp"

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/xattr.h>
#include <unistd.h>
#include <vector>

namespace txt {

// POSIX ACLs are the system.posix_acl_* attributes, so copying attributes carries them too.
// Security labels come from policy and trusted attributes need root, so those two namespaces are left to the system.
// A mount that keeps no attributes, as sshfs and 9p shares are, answers ENOTSUP.
bool copyMetadata(const std::string& original, const std::string& copy) {
  ssize_t size = listxattr(original.c_str(), nullptr, 0);

  if (size < 0) return errno == ENOTSUP;

  std::vector<char> names(size);
  size = listxattr(original.c_str(), names.data(), names.size());

  if (size < 0) return false;

  for (ssize_t position = 0; position < size;) {
    std::string name(names.data() + position);
    position += name.size() + 1;

    if (name.starts_with("security.") || name.starts_with("trusted.")) continue;

    ssize_t length = getxattr(original.c_str(), name.c_str(), nullptr, 0);

    if (length < 0) return false;

    std::vector<char> value(length);
    length = getxattr(original.c_str(), name.c_str(), value.data(), value.size());

    if (length < 0 || setxattr(copy.c_str(), name.c_str(), value.data(), length, 0) != 0) return false;
  }

  return true;
}

// musl has no renameat2 wrapper, so the system call is made directly. A filesystem without RENAME_NOREPLACE, as NFS is, answers EINVAL.
bool renameExclusive(const std::string& from, const std::string& to) {
  if (syscall(SYS_renameat2, AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str(), RENAME_NOREPLACE) == 0) return true;

  if (errno == EINVAL) errno = ENOTSUP;

  return false;
}

void removeTemporary(const std::string& path) {
  unlink(path.c_str());
}

void raiseFileLimit() {
  struct rlimit limit;

  if (getrlimit(RLIMIT_NOFILE, &limit) != 0) return;

  limit.rlim_cur = limit.rlim_max;
  setrlimit(RLIMIT_NOFILE, &limit);
}

}
