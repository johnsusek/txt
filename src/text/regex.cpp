#include "text/regex.hpp"
#include "text/utf8.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>

extern "C" {
#include "quickjs/libregexp.h"
}

// libregexp polls every 10,000 steps, so this many polls is about a second of matching on one line before it is refused.
// The fuzz build sets a lower one, so patterns that backtrack give up fast and the fuzzer moves on.
#ifndef TXT_POLL_LIMIT
#define TXT_POLL_LIMIT 10000
#endif

constexpr size_t pollLimit = TXT_POLL_LIMIT;

// The parser recurses once per nested group or set, so nesting this deep is refused before it runs off the stack.
constexpr ptrdiff_t stackLimit = 128 * 1024;

// What libregexp's hooks get as their opaque pointer: where the stack stood when the call began, and the polls so far.
struct Budget {
  const char* base;
  size_t polls = 0;
};

extern "C" int lre_check_timeout(void* opaque) { return ++static_cast<Budget*>(opaque)->polls > pollLimit; }

extern "C" int lre_check_stack_overflow(void* opaque, size_t size) {
  char here;
  return static_cast<Budget*>(opaque)->base - &here + static_cast<ptrdiff_t>(size) > stackLimit;
}

extern "C" void* lre_realloc(void*, void* pointer, size_t size) {
  if (size > 0) return realloc(pointer, size);

  free(pointer);
  return nullptr;
}

// The runs of text every match of a regex holds, in the order it holds them. Only plain characters outside groups and sets, and not made optional
// by a quantifier, count; any | gives up, and so does an escape that reads on, as \x41, \u{41}, \p{L}, \k<name> and \1 do.
static std::vector<std::string> requiredRuns(const std::string& regex) {
  std::vector<std::string> runs;
  std::string run;
  int depth = 0;

  if (regex.find('|') != std::string::npos) return {};

  auto end = [&]() {
    if (!run.empty()) runs.push_back(run);

    run.clear();
  };

  for (size_t index = 0; index < regex.size(); index++) {
    char character = regex[index];
    size_t width = 1;

    while (static_cast<unsigned char>(character) >= 0xc0 && index + width < regex.size() && (regex[index + width] & 0xc0) == 0x80) {
      width++;
    }

    char next = index + width < regex.size() ? regex[index + width] : '\0';
    bool escaped = character == '\\';

    if (escaped) {
      index++;
      character = next;
      next = index + 1 < regex.size() ? regex[index + 1] : '\0';
    }

    if (escaped && std::isalnum(static_cast<unsigned char>(character)) && std::string("dDwWsSbBnrtfv").find(character) == std::string::npos) return {};

    bool literal = escaped ? std::ispunct(static_cast<unsigned char>(character)) : std::string("\\^$.|?*+()[]{}").find(character) == std::string::npos;

    if (!escaped && character == '[') {
      end();
      index++;

      while (index < regex.size() && regex[index] != ']') {
        index += regex[index] == '\\' ? 2 : 1;
      }

      if (index >= regex.size()) return {};

      continue;
    }

    // The numbers in a {2,5} quantifier are no text a match holds.
    if (!escaped && character == '{') {
      end();
      index = regex.find('}', index);

      if (index == std::string::npos) return {};

      continue;
    }

    if (!escaped && character == '(') depth++;

    if (!escaped && character == ')') depth--;

    if (!literal || depth > 0 || next == '?' || next == '*' || next == '{') {
      end();
      index += width - 1;
      continue;
    }

    run.append(regex, index, width);
    index += width - 1;

    if (next == '+') end();
  }

  end();
  return runs;
}

bool compileRegex(const std::string& source, Regex& regex, std::string& error) {
  char message[128];
  int length = 0;
  Budget budget{message};
  uint8_t* code = lre_compile(&length, message, sizeof(message), source.data(), source.size(), LRE_FLAG_UNICODE, &budget);

  if (!code) {
    error = message;
    return false;
  }

  regex.code = std::shared_ptr<uint8_t>(code, free);
  regex.groups = lre_get_capture_count(code);
  regex.names.assign(regex.groups, "");
  regex.runs = requiredRuns(source);

  // The names follow the code as one string per group after the first, each with a trailer, and an unnamed group's is empty.
  const char* names = lre_get_groupnames(code);

  for (size_t group = 1; names && group < regex.groups; group++) {
    regex.names[group] = names;
    names += regex.names[group].size() + LRE_GROUP_NAME_TRAILER_LEN;
  }

  return true;
}

// Whether the line holds every required run, in order.
static bool holdsRuns(const Regex& regex, std::string_view line) {
  size_t from = 0;

  return std::all_of(regex.runs.begin(), regex.runs.end(), [&](const std::string& run) {
    size_t at = line.find(run, from);
    from = at + run.size();
    return at != std::string_view::npos;
  });
}

// The line in UTF-16, which libregexp reads, and the byte each unit starts at, then the line's size. The second unit of a pair gets the
// byte its character starts at, since a match in u mode never starts or stops inside one.
static std::u16string encoded(std::string_view line, std::vector<size_t>& offsets) {
  std::u16string units;
  units.reserve(line.size());
  offsets.reserve(line.size() + 1);

  for (size_t index = 0; index < line.size();) {
    size_t start = index;
    char32_t point = nextPoint(line, index);

    if (point < 0x10000) {
      units += static_cast<char16_t>(point);
      offsets.push_back(start);
      continue;
    }

    units += static_cast<char16_t>(0xd800 + ((point - 0x10000) >> 10));
    units += static_cast<char16_t>(0xdc00 + ((point - 0x10000) & 0x3ff));
    offsets.insert(offsets.end(), 2, start);
  }

  offsets.push_back(line.size());
  return units;
}

// Runs the regex over the line, and stops after the first match unless every is set.
static std::vector<Match> run(const Regex& regex, std::string_view line, bool every) {
  std::vector<Match> matches;

  if (!holdsRuns(regex, line)) return matches;

  std::vector<size_t> offsets;
  std::u16string units = encoded(line, offsets);
  const uint8_t* buffer = reinterpret_cast<const uint8_t*>(units.data());
  std::vector<uint8_t*> captures(lre_get_alloc_count(regex.code.get()));
  char here;
  Budget budget{&here};
  size_t from = 0;

  while (from <= units.size()) {
    int result = lre_exec(captures.data(), regex.code.get(), buffer, static_cast<int>(from), static_cast<int>(units.size()), 1, &budget);

    if (result == LRE_RET_TIMEOUT) throw RegexFailure("too many steps");

    if (result < 0) throw RegexFailure("out of memory");

    if (result == 0) break;

    Match match;

    for (size_t group = 0; group < regex.groups; group++) {
      uint8_t* start = captures[group * 2];
      uint8_t* stop = captures[group * 2 + 1];

      if (!start || !stop) {
        match.emplace_back(std::string_view::npos, std::string_view::npos);
        continue;
      }

      match.emplace_back(offsets[(start - buffer) / 2], offsets[(stop - buffer) / 2]);
    }

    size_t end = (captures[1] - buffer) / 2;
    bool empty = captures[0] == captures[1];
    matches.push_back(std::move(match));

    if (!every) break;

    // An empty match moves on one code point, two units for a pair, as AdvanceStringIndex does in u mode.
    from = end + (empty ? (end + 1 < units.size() && units[end] >= 0xd800 && units[end] < 0xdc00 ? 2 : 1) : 0);
  }

  return matches;
}

std::vector<Match> regexMatches(const Regex& regex, std::string_view line) { return run(regex, line, true); }

bool regexSearch(const Regex& regex, std::string_view line) { return !run(regex, line, false).empty(); }

std::string substituted(const Regex& regex, const Match& match, std::string_view line, std::string_view replacement) {
  std::string result;
  bool named = std::any_of(regex.names.begin(), regex.names.end(), [](const std::string& name) { return !name.empty(); });

  auto group = [&](size_t index) {
    if (match[index].first != std::string_view::npos) result.append(line.substr(match[index].first, match[index].second - match[index].first));
  };

  for (size_t index = 0; index < replacement.size(); index++) {
    char character = replacement[index];
    char next = index + 1 < replacement.size() ? replacement[index + 1] : '\0';

    if (character != '$' || next == '\0') {
      result += character;
      continue;
    }

    if (next == '$') {
      result += '$';
      index++;
    } else if (next == '&') {
      group(0);
      index++;
    } else if (next == '`') {
      result.append(line.substr(0, match[0].first));
      index++;
    } else if (next == '\'') {
      result.append(line.substr(match[0].second));
      index++;
    } else if (std::isdigit(static_cast<unsigned char>(next))) {
      // Two digits name a group when there are that many, and otherwise the first digit alone does; $0 and a group past the last stay as written.
      size_t digits = index + 2 < replacement.size() && std::isdigit(static_cast<unsigned char>(replacement[index + 2])) ? 2 : 1;
      size_t number = std::stoul(std::string(replacement.substr(index + 1, digits)));

      if (digits == 2 && number >= regex.groups) {
        digits = 1;
        number = next - '0';
      }

      if (number >= 1 && number < regex.groups) {
        group(number);
      } else {
        result.append(replacement.substr(index, digits + 1));
      }

      index += digits;
    } else if (next == '<' && named && replacement.find('>', index + 2) != std::string_view::npos) {
      size_t close = replacement.find('>', index + 2);
      std::string_view name = replacement.substr(index + 2, close - index - 2);

      // Groups in different branches of an | can share a name, and the one that took part gives the text.
      for (size_t number = 1; !name.empty() && number < regex.groups; number++) {
        if (regex.names[number] != name || match[number].first == std::string_view::npos) continue;

        group(number);
        break;
      }

      index = close;
    } else {
      result += character;
    }
  }

  return result;
}
