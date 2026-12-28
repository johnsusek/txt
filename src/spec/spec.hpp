#pragma once

#include "text/regex.hpp"

#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

enum class Kind { replace, insert, append, swap, swapAll, swapFound, swapBlock };

// A swapBlock holds the lines to find in body and the lines to put there in replacement. Once its place is found it becomes a replace,
// byText, and keepsBefore and keepsAfter say whether its first and last lines hold text from around the match. notes are what the reply says of that text.
// A swap made from :~ carries foundHash, the hash its line had when the find ran. An append goes after the file's last line.
// finalBlank marks a swap whose last line is the blank one a spec's final line break made, which it takes only where a blank line follows its other lines.
// gap is how many of a swap's lines sit above its @@ ..., or 0. header is the edit's place among the spec's edit and write headers, from 1.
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
  Regex pattern;
  bool byText = false;
  bool keepsBefore = false;
  bool keepsAfter = false;
  std::vector<std::string> notes;
  std::optional<uint64_t> foundHash;
  std::optional<std::string> foundPath;
  std::vector<uint64_t> heldHashes;
  bool finalBlank = false;
  size_t gap = 0;
  size_t header = 0;

  bool needsEarlierRead() const { return !guarded && (kind == Kind::replace || (kind == Kind::insert && end > 0)); }
  size_t firstLine() const { return kind == Kind::insert ? end : start; }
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
  size_t header = 0;
};

using Range = std::pair<size_t, size_t>;

// An outline read prints only the lines that outline the file, or the part of it in ranges.
struct Read {
  std::string path;
  std::vector<Range> ranges;
  bool outline = false;
};

// A find of one line of text, or of a regex, in the files of one place.
struct Find {
  std::string place;
  std::string text;
  bool regex = false;
  Regex pattern;
  size_t context = 0;
  bool block = false;
};

// A find with no text, which lists the files of its place.
struct Listing {
  std::string place;
};

// What a spec asks to see. Queries run in spec order, before any edit.
using Query = std::variant<Read, Find, Listing>;

// again says the spec starts with @@ again, which runs the edits the key's last refused call held.
struct Spec {
  std::vector<Query> queries;
  std::vector<FileEdits> files;
  bool again = false;
};

// How to write a spec, given to clients as the tool's description.
extern const char* usage;

// When to reach for the tool, which a client shows its model before any tool description is loaded.
extern const char* instructions;

[[nodiscard]] std::string trimmed(const std::string& text);
[[nodiscard]] bool blank(std::string_view text);
[[nodiscard]] bool readSpec(std::istream& input, Spec& spec, std::string& error);
