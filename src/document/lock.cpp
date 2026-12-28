#include "document/document.hpp"

#include <algorithm>
#include <fcntl.h>
#include <filesystem>
#include <sys/file.h>
#include <unistd.h>

namespace txt {

FolderLocks::~FolderLocks() {
  for (int handle : handles) {
    close(handle);
  }
}

// A file's own inode is no use to lock, since the rename that ends an edit puts a new one in its place, so the lock goes on its folder.
// A file not made yet locks the nearest folder that exists, which is where a second call making it would look too.
// The locks are taken in sorted order so two calls can never wait on each other, and closing a handle drops its lock.
bool lockFolders(const std::vector<std::string>& paths, FolderLocks& locks, std::string& error) {
  std::vector<std::string> folders;

  for (const std::string& path : paths) {
    std::error_code failure;
    std::filesystem::path folder = std::filesystem::absolute(path, failure).lexically_normal();

    if (std::filesystem::exists(folder, failure)) folder = std::filesystem::canonical(folder, failure);

    folder = folder.parent_path();

    while (folder.has_parent_path() && folder != folder.parent_path() && !std::filesystem::is_directory(folder, failure)) {
      folder = folder.parent_path();
    }

    folders.push_back(std::filesystem::canonical(folder, failure).string());
  }

  std::ranges::sort(folders);
  folders.erase(std::unique(folders.begin(), folders.end()), folders.end());

  for (const std::string& folder : folders) {
    int handle = open(folder.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);

    if (handle >= 0) locks.handles.push_back(handle);

    if (handle >= 0 && flock(handle, LOCK_EX) == 0) continue;

    error = folder + ": cannot lock";
    return false;
  }

  return true;
}

}
