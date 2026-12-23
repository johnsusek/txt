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

static bool contents(const std::string& path, std::string& text) {
  std::ifstream input(path, std::ios::binary | std::ios::ate);
  std::streamoff size = input ? static_cast<std::streamoff>(input.tellg()) : -1;

  if (size < 0) return false;

  // One read into a string of the file's size. A file that shrank since gives the bytes it still has.
  text.resize(size);
  input.seekg(0);
  input.read(text.data(), size);
  text.resize(input.gcount());
  return !input.bad();
}

bool loadText(const std::string& name, Document& document) {
  std::error_code failure;
  std::filesystem::path resolved = std::filesystem::canonical(name, failure);
  struct stat status;

  if (failure || stat(resolved.c_str(), &status) != 0 || !S_ISREG(status.st_mode)) return false;

  if (!contents(resolved.string(), document.original)) return false;

  document.name = name;
  document.path = resolved.string();
  document.device = static_cast<uint64_t>(status.st_dev);
  document.inode = status.st_ino;
  return true;
}

void splitLines(Document& document) {
  const std::string& text = document.original;
  document.finalNewline = text.empty() || text.back() == '\n';
  size_t position = 0;

  while (position < text.size()) {
    size_t newline = text.find('\n', position);
    size_t stop = newline == std::string::npos ? text.size() : newline;
    document.lines.push_back(text.substr(position, stop - position));
    position = stop + 1;
  }

  // A file is CRLF only when every line break in it is one. In any other file a \r stays part of its line, so a line no edit touches is written back byte for byte.
  size_t terminated = document.lines.size() - (document.finalNewline ? 0 : 1);
  document.carriageReturns = terminated > 0 && std::all_of(document.lines.begin(), document.lines.begin() + terminated, [](const std::string& line) { return !line.empty() && line.back() == '\r'; });

  if (!document.carriageReturns) return;

  for (size_t index = 0; index < terminated; index++) {
    document.lines[index].pop_back();
  }
}

bool load(const std::string& name, Document& document) {
  if (!loadText(name, document)) return false;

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
  std::string text;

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

// Writes the text to a new file beside the original and gives it the original's mode, extended attributes and ACL.
// The modification time is left alone, so build tools see the change.
static bool writeBeside(const std::string& path, const std::string& text, const std::string& temporary, bool created) {
  if (!writeText(temporary, text)) return false;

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
  std::string suffix = ".txt-" + std::to_string(getpid());
  std::string error;
  std::vector<bool> linked(documents.size());
  size_t replaced = 0;

  for (size_t index = 0; index < documents.size(); index++) {
    const Document& document = documents[index];
    std::error_code failure;
    struct stat status;

    if (document.created) std::filesystem::create_directories(std::filesystem::path(document.path).parent_path(), failure);

    // A rename would leave a file's other hard links on the old text, so a file with more than one is written in place.
    linked[index] = !document.created && stat(document.path.c_str(), &status) == 0 && status.st_nlink > 1;
    bool writable = document.created ? !failure : access(document.path.c_str(), W_OK) == 0;

    if (writable && (linked[index] || writeBeside(document.path, rendered(document), document.path + suffix, document.created))) continue;

    error = document.name + ": cannot write";
    break;
  }

  // The folder lock keeps other txt calls out, but not other editors, so each file is checked once more just before any is replaced.
  for (size_t index = 0; error.empty() && index < documents.size(); index++) {
    const Document& document = documents[index];
    std::string now;

    if (document.created || (contents(document.path, now) && now == document.original)) continue;

    error = document.name + ": changed during the call, so nothing was written; read it again";
  }

  if (error.empty()) {
    for (; replaced < documents.size(); replaced++) {
      const Document& document = documents[replaced];

      if (linked[replaced] && writeText(document.path, rendered(document))) continue;

      if (!linked[replaced] && replace(document.path + suffix, document)) continue;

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
    std::string temporary = document.path + suffix;

    if (document.created && unlink(document.path.c_str()) == 0) continue;

    if (linked[index] && writeText(document.path, document.original)) continue;

    if (!document.created && !linked[index] && writeBeside(document.path, document.original, temporary, false) && rename(temporary.c_str(), document.path.c_str()) == 0) continue;

    error += "; " + document.name + " could not be put back";
  }

  for (const Document& document : documents) {
    removeTemporary(document.path + suffix);
  }

  return error;
}
