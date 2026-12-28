#pragma once

#include "text/regex.hpp"

#include <cstdint>
#include <iosfwd>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace txt {

// N or N-M. An unguarded one has neither guard, and one of a single line has no lastGuard.
struct Replace {
  std::optional<std::string> firstGuard = {};
  std::optional<std::string> lastGuard = {};
};

// N+ or 0+.
struct Insert {
  std::optional<std::string> guard = {};
};

// $+, which goes after the file's last line.
struct Append {};

// The text a swap within a line takes out and the text it puts there. pattern is old compiled, when regex is set.
struct SwapText {
  bool regex = false;
  std::string old = {};
  std::string replacement = {};
  Regex pattern = {};
};

// N~. One made from :~ carries foundHash, the hash its line had when the find ran.
struct SwapLine : SwapText {
  std::optional<uint64_t> foundHash = {};
};

// *~.
struct SwapAll : SwapText {};

// :~, which expandFound turns into a SwapLine for each line the find matched.
struct SwapFound : SwapText {};

// A swap of whole lines, which validate turns into a PlacedBlock once it finds where the wanted lines are. gap is how many of them sit above its @@ ..., or 0.
// finalBlank marks a last line that is the blank one a spec's final line break made, which the swap takes only where a blank line follows its other lines.
struct SwapBlock {
  std::vector<std::string> wanted = {};
  size_t gap = 0;
  bool finalBlank = false;
};

// A swap whose lines were found. keepsBefore and keepsAfter say whether its first and last new lines hold text from around the match,
// and notes are what the reply says of the lines its @@ ... took.
struct PlacedBlock {
  bool keepsBefore = false;
  bool keepsAfter = false;
  std::vector<std::string> notes = {};
};

using Kind = std::variant<Replace, Insert, Append, SwapLine, SwapAll, SwapFound, SwapBlock, PlacedBlock>;

// start and end are the lines the edit changes, with end one before start when it only inserts. They are 0 for an edit that names no line,
// until validate gives an Append or a SwapBlock its place. body is the new lines, which a swap within a line leaves empty.
// foundPath is the file a % header's find matched, and heldHashes are what the lines an edit names held when a refused call kept it for @@ again.
// header is the edit's place among the spec's edit and write headers, from 1.
struct Edit {
  std::string label;
  Kind kind;
  size_t start = 0;
  size_t end = 0;
  std::vector<std::string> body;
  std::optional<std::string> foundPath;
  std::vector<uint64_t> heldHashes;
  size_t header = 0;

  size_t firstLine() const { return std::holds_alternative<Insert>(kind) ? end : start; }

  bool needsEarlierRead() const {
    if (const Replace* replace = std::get_if<Replace>(&kind)) return !replace->firstGuard;

    const Insert* insert = std::get_if<Insert>(&kind);
    return insert && !insert->guard && end > 0;
  }
};

// The edits for one file, or a whole new text for it. A path of % stands for every file the find numbered `find` matched,
// or, when remembered, the files of the last find made under the key in an earlier call.
struct FileEdits {
  std::string path;
  std::vector<Edit> edits = {};
  bool write = false;
  std::vector<std::string> body = {};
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

}
