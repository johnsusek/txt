#include "document/document.hpp"
#include "platform/platform.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <fcntl.h>
#include <fstream>
#include <sys/stat.h>
#include <unistd.h>

// A NUL byte in a file's first this many bytes marks it as binary.
constexpr size_t binaryHead = 8000;

// Reads the head of the file, then the rest into a string of the file's size, or with stopAtBinary, nothing past the head of a binary file.
// A file that shrank since gives the bytes it still has.
static bool contents(const std::string& path, std::string& text, bool stopAtBinary) {
  std::ifstream input(path, std::ios::binary | std::ios::ate);
  std::streamoff size = input ? static_cast<std::streamoff>(input.tellg()) : -1;

  if (size < 0) return false;

  size_t head = std::min<size_t>(size, binaryHead);
  input.seekg(0);
  text.resize(head);
  input.read(text.data(), head);
  text.resize(input.gcount());

  if (text.size() < head || (stopAtBinary && text.find('\0') != std::string::npos)) return !input.bad();

  text.resize(size);
  input.read(text.data() + head, size - head);
  text.resize(head + input.gcount());
  return !input.bad();
}

// Fills all of a document but its lines from the file at resolved, the path name leads to with links followed.
static bool fill(const std::string& name, const std::string& resolved, Document& document, bool whole) {
  struct stat status;

  if (stat(resolved.c_str(), &status) != 0 || !S_ISREG(status.st_mode)) return false;

  if (!contents(resolved, document.original, !whole)) return false;

  const std::string& text = document.original;
  document.name = name;
  document.path = resolved;
  document.device = static_cast<uint64_t>(status.st_dev);
  document.inode = status.st_ino;
  document.binary = text.find('\0') < binaryHead;
  document.bom = text.starts_with(byteOrderMark);
  document.finalNewline = text.size() == (document.bom ? byteOrderMark.size() : 0) || text.back() == '\n';

  // A file is CRLF only when it has a line break and every one is \r\n. In any other file a \r stays part of its line, so a line no edit touches
  // is written back byte for byte. The search stops at the first lone \n, so an LF file is read only up to its first line break.
  size_t lone = text.find('\n');
  bool broken = lone != std::string::npos;

  while (lone != std::string::npos && lone > 0 && text[lone - 1] == '\r') {
    lone = text.find('\n', lone + 1);
  }

  document.carriageReturns = broken && lone == std::string::npos;
  return true;
}

bool loadText(const std::string& name, const std::string& resolved, Document& document) { return fill(name, resolved, document, false); }

void splitLines(Document& document) {
  const std::string& text = document.original;
  size_t position = document.bom ? byteOrderMark.size() : 0;
  document.lines.reserve(std::count(text.begin(), text.end(), '\n') + 1);

  while (position < text.size()) {
    size_t newline = text.find('\n', position);
    size_t stop = newline == std::string::npos ? text.size() : newline;
    size_t cut = document.carriageReturns && newline != std::string::npos ? 1 : 0;
    document.lines.emplace_back(text, position, stop - position - cut);
    position = stop + 1;
  }
}

bool load(const std::string& name, Document& document) {
  std::error_code failure;
  std::filesystem::path resolved = std::filesystem::canonical(name, failure);

  if (failure || !fill(name, resolved.string(), document, true)) return false;

  splitLines(document);
  return true;
}

bool create(const std::string& name, Document& document) {
  std::error_code failure;
  std::filesystem::path path = std::filesystem::absolute(name, failure);

  if (failure || std::filesystem::symlink_status(path, failure).type() != std::filesystem::file_type::not_found) return false;

  // The folders that exist are resolved, links followed, so this is the path a load of the finished file gives.
  path = std::filesystem::weakly_canonical(path, failure);

  if (failure) return false;

  document.name = name;
  document.path = path.string();
  document.created = true;
  return true;
}

static std::string rendered(const Document& document) {
  std::string ending = document.carriageReturns ? "\r\n" : "\n";
  std::string text(document.bom ? byteOrderMark : "");
  size_t size = text.size();

  for (const std::string& line : document.lines) {
    size += line.size() + ending.size();
  }

  text.reserve(size);

  for (size_t index = 0; index < document.lines.size(); index++) {
    text += document.lines[index];

    if (index + 1 < document.lines.size() || document.finalNewline) text += ending;
  }

  return text;
}

static bool writeText(const std::string& path, const std::string& text) {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output << text;
  output.close();
  return !output.fail();
}

// Makes an empty file beside the path under a name nothing else holds, so a file that already has the name is never written over or removed.
static std::string claimTemporary(const std::string& path) {
  for (int attempt = 0; attempt < 100; attempt++) {
    std::string name = path + ".txt-" + std::to_string(getpid()) + "-" + std::to_string(attempt);
    int handle = open(name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);

    if (handle >= 0) {
      close(handle);
      return name;
    }

    if (errno != EEXIST) return "";
  }

  return "";
}

// Writes the text to a new file beside the original and gives it the original's mode, extended attributes and ACL.
// The modification time is left alone, so build tools see the change.
static bool writeBeside(const std::string& path, const std::string& text, const std::string& temporary, bool created) {
  if (temporary.empty() || !writeText(temporary, text)) return false;

  if (created) return true;

  struct stat status;

  if (stat(path.c_str(), &status) != 0) return false;

  if (!copyMetadata(path, temporary)) return false;

  return chmod(temporary.c_str(), status.st_mode & 07777) == 0;
}

// Moves the new text to its path. A file made by this call must still be missing, and an exclusive rename checks that in the same step.
// A volume with no such rename, as SMB, exFAT and NFS are, gets an empty file made exclusively at the path, which the new text then replaces.
static bool replace(const std::string& temporary, const Document& document) {
  if (!document.created) return rename(temporary.c_str(), document.path.c_str()) == 0;

  if (renameExclusive(temporary, document.path)) return true;

  if (errno != ENOTSUP) return false;

  int handle = open(document.path.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);

  if (handle < 0) return false;

  close(handle);

  if (rename(temporary.c_str(), document.path.c_str()) == 0) return true;

  unlink(document.path.c_str());
  return false;
}

std::string commit(const std::vector<Document>& documents) {
  std::string error;
  std::vector<bool> linked(documents.size());
  std::vector<std::string> temporaries(documents.size());
  std::vector<std::filesystem::path> folders;
  size_t replaced = 0;

  for (size_t index = 0; index < documents.size(); index++) {
    const Document& document = documents[index];
    std::error_code failure;
    struct stat status;

    if (document.created) {
      std::filesystem::path folder = std::filesystem::path(document.path).parent_path();

      std::vector<std::filesystem::path> missing;

      while (std::filesystem::symlink_status(folder, failure).type() == std::filesystem::file_type::not_found) {
        missing.push_back(folder);
        folder = folder.parent_path();
      }

      while (!failure && !missing.empty()) {
        if (std::filesystem::create_directory(missing.back(), failure)) folders.push_back(missing.back());

        missing.pop_back();
      }
    }

    // A rename would leave a file's other hard links on the old text, so a file with more than one is written in place.
    linked[index] = !document.created && stat(document.path.c_str(), &status) == 0 && status.st_nlink > 1;
    bool writable = document.created ? !failure : access(document.path.c_str(), W_OK) == 0;

    if (writable && !linked[index]) temporaries[index] = claimTemporary(document.path);

    if (writable && (linked[index] || writeBeside(document.path, rendered(document), temporaries[index], document.created))) continue;

    error = document.name + ": cannot write";
    break;
  }

  // The folder lock keeps other txt calls out, but not other editors, so each file is checked once more just before any is replaced.
  for (size_t index = 0; error.empty() && index < documents.size(); index++) {
    const Document& document = documents[index];
    std::string now;

    if (document.created || (contents(document.path, now, false) && now == document.original)) continue;

    error = document.name + ": changed during the call, so nothing was written; read it again";
  }

  if (error.empty()) {
    for (; replaced < documents.size(); replaced++) {
      const Document& document = documents[replaced];

      if (linked[replaced] && writeText(document.path, rendered(document))) continue;

      if (!linked[replaced] && replace(temporaries[replaced], document)) continue;

      error = document.name + (document.created && errno == EEXIST ? ": made by something else during the call" : ": cannot replace");

      // A write in place that stops part way has changed its file, so that one is put back with the rest.
      if (linked[replaced]) replaced++;

      break;
    }
  }

  if (error.empty()) return "";

  // A step failed part way: put back the files already replaced and remove the ones made, so every file reads as it did before the call.
  for (size_t index = 0; index < replaced; index++) {
    const Document& document = documents[index];
    // The temporary was renamed over the file, so the name it had is no longer this call's to remove.
    std::string& temporary = temporaries[index];
    temporary.clear();

    if (document.created && unlink(document.path.c_str()) == 0) continue;

    if (linked[index] && writeText(document.path, document.original)) continue;

    if (!document.created && !linked[index]) {
      temporary = claimTemporary(document.path);

      if (writeBeside(document.path, document.original, temporary, false) && rename(temporary.c_str(), document.path.c_str()) == 0) {
        temporary.clear();
        continue;
      }
    }

    error += "; " + document.name + " could not be put back";
  }

  for (const std::string& temporary : temporaries) {
    if (!temporary.empty()) removeTemporary(temporary);
  }

  // Only undo successful mkdirs, in reverse order. rmdir leaves files and links alone.
  for (auto folder = folders.rbegin(); folder != folders.rend(); folder++) {
    rmdir(folder->c_str());
  }

  return error;
}
