#include "platform/platform.hpp"

#include <algorithm>
#include <cerrno>
#include <copyfile.h>
#include <cstdio>
#include <sys/acl.h>
#include <sys/resource.h>
#include <sys/syslimits.h>
#include <unistd.h>

bool copyMetadata(const std::string& original, const std::string& copy) {
  return copyfile(original.c_str(), copy.c_str(), nullptr, COPYFILE_XATTR | COPYFILE_ACL) == 0;
}

bool renameOver(const std::string& from, const std::string& to, bool exclusive) {
  return renamex_np(from.c_str(), to.c_str(), exclusive ? RENAME_EXCL : 0) == 0;
}

void removeTemporary(const std::string& path) {
  if (unlink(path.c_str()) == 0 || errno == ENOENT) return;

  // An ACL copied from the original can forbid deleting the copy, so it comes off first.
  acl_t none = acl_init(0);
  acl_set_file(path.c_str(), ACL_TYPE_EXTENDED, none);
  acl_free(none);
  unlink(path.c_str());
}

// The hard limit here reads as unlimited, but the kernel takes no soft limit above OPEN_MAX.
void raiseFileLimit() {
  struct rlimit limit;

  if (getrlimit(RLIMIT_NOFILE, &limit) != 0) return;

  limit.rlim_cur = std::min<rlim_t>(limit.rlim_max, OPEN_MAX);
  setrlimit(RLIMIT_NOFILE, &limit);
}
