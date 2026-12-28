#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace txt {

struct Document {
  std::string name;
  std::string path;
  std::string original;
  std::vector<std::string> lines;
  uint64_t device = 0;
  uint64_t inode = 0;
  bool binary = false;
  bool bom = false;
  bool finalNewline = true;
  bool carriageReturns = false;
  bool created = false;
};

// A UTF-8 byte order mark, which no line holds: a document keeps it apart and puts it back in front when written.
constexpr std::string_view byteOrderMark = "\xEF\xBB\xBF";

// Fills the document from the file a path leads to, symbolic links followed.
[[nodiscard]] bool load(const std::string& name, Document& document);

// The two halves of load, for a find, which drops most files on their text alone: loadText fills all but the lines,
// holding only the head of a binary file, and splitLines fills those.
[[nodiscard]] bool loadText(const std::string& name, const std::string& resolved, Document& document);
void splitLines(Document& document);

// Makes an empty document for a file that does not exist yet, whose folders are made when it is written. False if something is at the path.
[[nodiscard]] bool create(const std::string& name, Document& document);

// Folder locks, let go when this goes out of scope.
struct FolderLocks {
  std::vector<int> handles;
  FolderLocks() = default;
  FolderLocks(const FolderLocks&) = delete;
  FolderLocks& operator=(const FolderLocks&) = delete;
  ~FolderLocks();
};

// Locks the folder of every path, so no other call edits those files between this one's load and its write.
[[nodiscard]] bool lockFolders(const std::vector<std::string>& paths, FolderLocks& locks, std::string& error);

// Writes every document or none, and none if any file changed since it was loaded.
[[nodiscard]] bool commit(const std::vector<Document>& documents, std::string& error);

}
