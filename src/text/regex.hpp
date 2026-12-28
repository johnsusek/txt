#pragma once

#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace txt {

// An ECMAScript regex compiled in u mode by QuickJS's libregexp, which runs over a line's code points. runs are the pieces of text
// every match holds, in order, so a line without them all is passed over without running the regex.
struct Regex {
  std::shared_ptr<uint8_t> code;
  size_t groups = 0;
  std::vector<std::string> names;
  std::vector<std::string> runs;
};

// Where a match and each of its groups start and stop in the line, in bytes; a group that took no part holds npos twice.
using Match = std::vector<std::pair<size_t, size_t>>;

// Thrown when a match takes too many steps or runs out of memory.
struct RegexFailure : std::runtime_error {
  using std::runtime_error::runtime_error;
};

[[nodiscard]] bool compileRegex(const std::string& source, Regex& regex, std::string& error);

// Every match on the line, left to right, as a global JavaScript replace takes them: an empty match moves on one code point.
[[nodiscard]] std::vector<Match> regexMatches(const Regex& regex, std::string_view line);

[[nodiscard]] bool regexSearch(const Regex& regex, std::string_view line);

// The new text for one match, read as JavaScript's GetSubstitution reads it: $$, $&, $`, $', $1 to $99 and $<name>.
std::string substituted(const Regex& regex, const Match& match, std::string_view line, std::string_view replacement);

}
