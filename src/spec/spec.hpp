#pragma once

#include <cstdint>
#include <iosfwd>
#include <optional>
#include <regex>
#include <string>
#include <vector>

enum class Kind { replace, insert, append, swap, swapAll, swapFound, swapBlock };

// A swapBlock holds the lines to find in body and the lines to put there in replacement. Once its place is found it becomes a replace,
// byText, and keepsBefore and keepsAfter say whether its first and last lines hold text from around the match. notes are what the reply says of that text.
// A swap made from :~ carries foundHash, the hash its line had when the find ran. An append becomes an insert after the file's last line.
struct Edit {
  std::string label;
  Kind kind = Kind::replace;
  size_t start = 0;
  size_t end = 0;
  bool regex = false;
  bool guarded = false;
  bool hasLastGuard = false;
  std::string firstGuard;
  std::string lastGuard;
  std::vector<std::string> body;
  std::vector<std::string> replacement;
  std::regex pattern;
  bool byText = false;
  bool keepsBefore = false;
  bool keepsAfter = false;
  std::vector<std::string> notes;
  std::optional<uint64_t> foundHash;
};

// The edits for one file, or a whole new text for it. A path of % stands for every file the find numbered `find` matched,
// or, when remembered, the files of the last find made under the key in an earlier call.
struct FileEdits {
  std::string path;
  std::vector<Edit> edits;
  bool write = false;
  std::vector<std::string> body;
  size_t find = 0;
  bool remembered = false;
};

using Range = std::pair<size_t, size_t>;

// An outline read prints only the lines that outline the file, or the part of it in ranges.
struct Read {
  std::string path;
  std::vector<Range> ranges;
  bool outline = false;
};

// A read of one file or a find in one place, run in spec order before any edit. A listing is a find with no text, which lists the files of its place.
struct Query {
  bool find = false;
  bool listing = false;
  Read read;
  std::string place;
  std::string text;
  bool regex = false;
  std::regex pattern;
  size_t context = 0;
};

struct Spec {
  std::vector<Query> queries;
  std::vector<FileEdits> files;
};

// How to write a spec, given to clients as the tool's description.
extern const char* usage;

// When to reach for the tool, which a client shows its model before any tool description is loaded.
extern const char* instructions;

std::string trimmed(const std::string& text);
bool readSpec(std::istream& input, Spec& spec, std::string& error);
