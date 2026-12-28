#include "edit/edit.hpp"
#include "seen/seen.hpp"

#include <algorithm>

static bool matches(const std::string& line, const std::string& guard) {
  std::string content = trimmed(line);

  if (guard.empty()) return content.empty();

  return content.rfind(guard, 0) == 0;
}

// The nearest line within 500 that passes the test, or 0. It lets a shifted edit be fixed without reading the file again.
template <typename Test>
static size_t nearest(const Document& document, size_t number, Test test) {
  for (size_t distance = 1; distance <= 500; distance++) {
    if (number > distance && test(document.lines[number - distance - 1])) return number - distance;

    if (number + distance <= document.lines.size() && test(document.lines[number + distance - 1])) return number + distance;
  }

  return 0;
}

// Counts overlapping hits too, so "aa" in "aaa" reads as ambiguous.
static size_t occurrences(const std::string& line, const std::string& text) {
  size_t count = 0;

  for (size_t position = line.find(text); position != std::string::npos; position = line.find(text, position + 1)) {
    count++;
  }

  return count;
}

static void checkGuard(const std::string& path, const Document& document, size_t number, const std::string& guard, std::vector<std::string>& errors) {
  if (matches(document.lines[number - 1], guard)) return;

  std::string expected = guard.empty() ? "a blank line" : "\"" + guard + "\"";
  std::string message = path + ":" + std::to_string(number) + " expected " + expected + ", found \"" + trimmed(document.lines[number - 1]).substr(0, 60) + "\"";
  size_t hit = 0;

  if (!guard.empty()) hit = nearest(document, number, [&](const std::string& line) { return matches(line, guard); });

  if (hit > 0) message += "; line " + std::to_string(hit) + " starts with it";

  errors.push_back(message);
}

// A swap's old text is its guard: it has to sit on the line exactly once.
static void checkSwap(const std::string& path, const Document& document, size_t number, const SwapText& swap, std::vector<std::string>& errors) {
  auto count = [&](const std::string& line) { return swap.regex ? swapHits(swap, line).size() : occurrences(line, swap.old); };
  const std::string& line = document.lines[number - 1];
  std::string message = path + ":" + std::to_string(number);
  size_t found = count(line);

  if (found == 1) {
    if (swap.regex && swapHits(swap, line)[0].length == 0) errors.push_back(message + " regex matches empty text");

    return;
  }

  if (found > 1) {
    errors.push_back(message + " has \"" + swap.old + "\" " + std::to_string(found) + " times");
    return;
  }

  message += " lacks \"" + swap.old + "\", found \"" + trimmed(line).substr(0, 60) + "\"";
  size_t hit = nearest(document, number, [&](const std::string& other) { return count(other) == 1; });

  if (hit > 0) message += "; line " + std::to_string(hit) + " has it";

  errors.push_back(message);
}

// A replaced line has to be one a read or find printed, or an edit wrote, under this key, in a part of the file nothing else has changed since.
// That covers the lines the guards do not, and line numbers that moved.
static void checkSeen(const std::string& path, const Record& record, size_t first, size_t last, std::vector<std::string>& errors) {
  for (size_t number = first; number <= last; number++) {
    if (record.lines[number - 1] & seenBit) continue;

    std::string message = path + ":" + std::to_string(number);

    if (record.changedAt == 0 || number < record.changedAt) {
      message += " was not read";
    } else if (number == record.changedAt) {
      message += " changed since it was read";
    } else {
      message += " has to be read again: line " + std::to_string(record.changedAt) + " changed since it was read";
    }

    errors.push_back(message);
    return;
  }
}

// Without guards nothing checks which line a number names, so every line has to keep the number the caller last saw.
static void checkPlaced(const std::string& path, const Record& record, size_t first, size_t last, std::vector<std::string>& errors) {
  for (size_t number = first; number <= last; number++) {
    if (record.lines[number - 1] & placedBit) continue;

    errors.push_back(path + ":" + std::to_string(number) + " needs guards or a new read: its number has not been shown since lines moved");
    return;
  }
}

static std::string indent(const std::string& text) { return text.substr(0, text.find_first_not_of(" \t")); }

static std::string unindented(const std::string& text) { return text.substr(indent(text).size()); }

// Whether the line of a run at index, of count, fits a file line. A free first line may end the file line and a free last line start it;
// any other, and any blank one, is all of it.
static bool fits(const std::string& line, const std::string& wanted, size_t index, size_t count, bool firstFree, bool lastFree) {
  if (blank(wanted)) return line == wanted;

  if (index == 0 && firstFree) return line.ends_with(wanted);

  if (index + 1 == count && lastFree) return line.starts_with(wanted);

  return line == wanted;
}

// Where a run of lines fits from file line index from on, and how far the longest partial match got, for the message when it fits nowhere.
// A place is the index of its first file line and the column the match starts at there.
struct Search {
  std::vector<std::pair<size_t, size_t>> places;
  size_t matched = 0;
  size_t closest = 0;
};

// One line free at both ends is found anywhere on a line, once per time it is there.
static Search search(const std::vector<std::string>& lines, const std::vector<std::string>& wanted, size_t from, bool firstFree, bool lastFree) {
  Search found;
  size_t total = wanted.size();
  bool anywhere = total == 1 && firstFree && lastFree && !blank(wanted[0]);

  for (size_t index = from; index < lines.size(); index++) {
    if (anywhere) {
      for (size_t column = lines[index].find(wanted[0]); column != std::string::npos; column = lines[index].find(wanted[0], column + 1)) {
        found.places.push_back({index, column});
      }

      continue;
    }

    size_t length = 0;

    while (length < total && index + length < lines.size() && fits(lines[index + length], wanted[length], length, total, firstFree, lastFree)) {
      length++;
    }

    if (length == total) found.places.push_back({index, firstFree ? lines[index].size() - wanted[0].size() : 0});

    if (total > 1 && length > found.matched) {
      found.matched = length;
      found.closest = index + 1;
    }
  }

  return found;
}

// Says where a run of lines is when more than one place holds it.
static std::string repeated(const std::vector<std::pair<size_t, size_t>>& places, bool several, bool gap) {
  std::string count = std::to_string(places.size());
  std::string first = std::to_string(places[0].first + 1);
  std::string second = std::to_string(places[1].first + 1);

  if (gap) return "the lines above swap's @@ ... are there " + count + " times, first at lines " + first + " and " + second + "; give more of them";

  std::string where = first == second ? "twice on line " + first : "at lines " + first + " and " + second;
  std::string advice = several ? "give more lines so that only one place has them" : "give more text so that only one place has it";
  return "swap's lines are there " + count + " times, first " + where + "; " + advice;
}

// Says how the line that ends the longest partial match differs from the one wanted there.
static std::string brokenOff(const std::vector<std::string>& lines, const std::vector<std::string>& wanted, const Search& found, bool gap) {
  size_t number = found.closest + found.matched;
  const std::string& want = wanted[found.matched];
  std::string matched = std::to_string(found.matched) + " of its " + std::to_string(wanted.size()) + " lines";
  std::string message = "swap matches " + matched + " from line " + std::to_string(found.closest) + ", then line " + std::to_string(number);
  std::string wantStart = trimmed(want).substr(0, 60);

  if (number > lines.size()) return message + " is the end of the file where it has \"" + wantStart + "\"";

  const std::string& whole = lines[number - 1];

  // A CRLF line in a file of mixed line breaks keeps its \r, which no spec line can hold. This comes first, since the checks below read a \r as whitespace.
  if (whole.ends_with('\r') && whole.substr(0, whole.size() - 1) == want) return message + " ends in a CR; edit it by its number";

  std::string line = unindented(whole);
  bool indentation = line == unindented(want);

  // A swap's last line may stop part way through a file line, but the last line above an @@ ... is all of its line.
  if (found.matched + 1 == wanted.size() && !gap) indentation = line.starts_with(unindented(want));

  if (blank(want)) indentation = blank(line);

  if (indentation) return message + " has other indentation";

  if (trimmed(line) == trimmed(want)) return message + (indent(whole) == indent(want) ? " has other trailing whitespace" : " has other indentation and trailing whitespace");

  return message + " is \"" + trimmed(line).substr(0, 60) + "\" where it has \"" + wantStart + "\"";
}

// Says what differs on a line that holds the wanted text with whitespace aside: around it, after it, a CR, or the indentation before it.
static std::string otherWhitespace(const std::string& line, const std::string& want, bool anywhere) {
  std::string text = trimmed(want);
  std::string tail = line.substr(line.find_last_not_of(" \t\r") + 1);
  std::string trail = want.substr(want.find_last_not_of(" \t") + 1);

  if (anywhere && line.find(text + trail) != std::string::npos) return "other indentation";

  if (anywhere && line.find(indent(want) + text) != std::string::npos) return "other trailing whitespace";

  if (anywhere) return "other whitespace around it";

  if (tail.find('\r') != std::string::npos && want.find('\r') == std::string::npos) return "a CR at its end; edit it by its number";

  return tail == trail ? "other indentation" : "other trailing whitespace";
}

// Says that no line fits the first wanted one, and names a line that would but for its whitespace.
static std::string absent(const std::vector<std::string>& lines, const std::vector<std::string>& wanted, bool gap) {
  const std::string& want = wanted[0];
  std::string text = trimmed(want);
  bool anywhere = wanted.size() == 1 && !gap;
  std::string which = "the first of swap's " + std::to_string(wanted.size());

  if (wanted.size() == 1) which = gap ? "the line above swap's @@ ..." : "swap's one line";

  // A blank line has to be in the file as written, so the reply quotes its spaces and tabs and names a blank line that has others.
  if (text.empty()) {
    auto other = std::find_if(lines.begin(), lines.end(), [](const std::string& line) { return blank(line); });
    std::string message = "no line is " + (want.empty() ? "empty" : "\"" + want + "\"") + ", " + which;

    if (other == lines.end()) return message;

    return message + "; line " + std::to_string(other - lines.begin() + 1) + " is blank with other whitespace";
  }

  std::string message = (anywhere ? "no line holds \"" : "no line ends with \"") + unindented(want).substr(0, 60) + "\", " + which;

  auto close = std::find_if(lines.begin(), lines.end(), [&](const std::string& line) {
    return anywhere ? line.find(text) != std::string::npos : trimmed(line).ends_with(text);
  });

  if (close == lines.end()) return message;

  return message + "; line " + std::to_string(close - lines.begin() + 1) + " holds it with " + otherWhitespace(*close, want, anywhere);
}

// Says why a swap's lines, or the lines above its @@ ..., fit no place or more than one.
static std::string misfit(const std::vector<std::string>& lines, const std::vector<std::string>& wanted, const Search& found, bool gap) {
  if (found.places.size() > 1) return repeated(found.places, wanted.size() > 1, gap);

  return found.matched > 0 ? brokenOff(lines, wanted, found, gap) : absent(lines, wanted, gap);
}

// Turns a SwapBlock into a PlacedBlock at the one place in the file that holds its lines, whose first may start part way through a file line
// and whose last may stop part way through one. Its lines are its guard, so it needs no read. With @@ ..., the lines above it have to be
// in the file once, and the lines below it are taken at the nearest place after them that fits. The blank line a spec's final line break
// gave it is found without, so it never picks between places, and is taken too when a blank line follows the place.
static void placeBlock(const std::string& path, const Document& document, Edit& edit, std::vector<std::string>& errors) {
  const std::vector<std::string>& lines = document.lines;
  const SwapBlock& swap = std::get<SwapBlock>(edit.kind);
  PlacedBlock placed;
  auto stop = swap.wanted.end() - (swap.finalBlank ? 1 : 0);
  auto split = swap.gap > 0 ? swap.wanted.begin() + swap.gap : stop;
  std::vector<std::string> above(swap.wanted.begin(), split);
  std::vector<std::string> below(split, stop);
  Search top = search(lines, above, 0, true, swap.gap == 0);

  if (top.places.size() != 1) {
    errors.push_back(path + ": " + misfit(lines, above, top, swap.gap > 0));
    return;
  }

  auto [index, column] = top.places[0];
  size_t last = index + above.size() - 1;
  std::string after = above.size() == 1 ? lines[index].substr(column + above[0].size()) : lines[last].substr(above.back().size());

  if (swap.gap > 0) {
    size_t from = last + 1;
    Search bottom = search(lines, below, from, false, true);

    if (bottom.places.empty()) {
      errors.push_back(path + ": swap's lines above @@ ... are at line " + std::to_string(index + 1) + ", and nothing below fits the lines under it, the first of which is \"" + trimmed(below[0]).substr(0, 60) + "\"");
      return;
    }

    size_t lower = bottom.places[0].first;
    last = lower + below.size() - 1;
    after = lines[last].substr(below.back().size());

    if (lower == from) placed.notes.push_back(path + ": @@ ... took no lines");

    if (lower == from + 1) placed.notes.push_back(path + ": @@ ... took line " + std::to_string(from + 1));

    if (lower > from + 1) placed.notes.push_back(path + ": @@ ... took lines " + std::to_string(from + 1) + "-" + std::to_string(lower));
  }

  if (swap.finalBlank && after.empty() && last + 1 < lines.size() && lines[last + 1].empty()) last++;

  std::string before = lines[index].substr(0, column);

  // With nothing to put in, the lines go, unless text is left around the match: then one line holds it.
  if (edit.body.empty()) {
    if (!blank(before + after)) edit.body.push_back(before + after);
  } else {
    edit.body.front() = before + edit.body.front();
    edit.body.back() += after;
  }

  placed.keepsBefore = !before.empty();
  placed.keepsAfter = !after.empty();
  edit.kind = std::move(placed);
  edit.start = index + 1;
  edit.end = last + 1;
}

static void checkEdit(const std::string& path, const Document& document, const Record& record, Edit& edit, std::vector<std::string>& errors) {
  size_t count = document.lines.size();

  if (edit.foundPath && (*edit.foundPath != document.path || document.binary)) {
    errors.push_back(path + ": " + (document.binary ? "is now binary" : "points to a different file") + "; find again");
    return;
  }

  if (std::holds_alternative<SwapAll>(edit.kind)) return;

  // An append goes after the last line, wherever that is now, so it needs no guard and no read. It stays an append, which sorts after any other insertion there.
  if (std::holds_alternative<Append>(edit.kind)) {
    edit.start = count + 1;
    edit.end = count;
    return;
  }

  const SwapLine* swap = std::get_if<SwapLine>(&edit.kind);

  if (swap && swap->foundHash && (edit.start > count || lineHash(document.lines[edit.start - 1]) != *swap->foundHash)) {
    errors.push_back(path + ":" + std::to_string(edit.start) + " changed since the find; find again");
    return;
  }

  if (std::holds_alternative<SwapBlock>(edit.kind)) {
    placeBlock(path, document, edit, errors);
    return;
  }

  if (edit.end > count) {
    errors.push_back(path + ": " + edit.label + " is past the last line, " + std::to_string(count));
    return;
  }

  for (size_t index = 0; index < edit.heldHashes.size(); index++) {
    size_t number = edit.firstLine() + index;

    if ((record.lines[number - 1] & ~markBits) == edit.heldHashes[index]) continue;

    errors.push_back(path + ":" + std::to_string(number) + " changed since the edit was held; send it again");
    return;
  }

  // An insertion with no guard leans on the record, as a replace does: the line it goes after has to be one this key read.
  if (const Insert* insert = std::get_if<Insert>(&edit.kind)) {
    if (insert->guard) checkGuard(path, document, edit.end, *insert->guard, errors);

    size_t before = errors.size();

    if (edit.needsEarlierRead()) checkSeen(path, record, edit.end, edit.end, errors);

    if (edit.needsEarlierRead() && errors.size() == before) checkPlaced(path, record, edit.end, edit.end, errors);

    return;
  }

  if (swap) {
    try {
      checkSwap(path, document, edit.start, *swap, errors);
    } catch (const RegexFailure& failure) {
      errors.push_back(path + ": " + edit.label + " regex failed: " + failure.what());
    }

    return;
  }

  const Replace& replace = std::get<Replace>(edit.kind);
  size_t before = errors.size();

  if (replace.firstGuard) checkGuard(path, document, edit.start, *replace.firstGuard, errors);

  if (replace.lastGuard) checkGuard(path, document, edit.end, *replace.lastGuard, errors);

  if (errors.size() == before) checkSeen(path, record, edit.start, edit.end, errors);

  if (errors.size() == before && !replace.firstGuard) checkPlaced(path, record, edit.start, edit.end, errors);
}

// A mistyped % :~ fails on every line its find matched, in every file, so its header is refused this many times and the rest of its lines go unchecked.
constexpr size_t foundLimit = 10;

void validate(FileEdits& file, const Document& document, const Record& record, const Seen* earlier, std::vector<std::string>& errors, std::vector<size_t>& refused) {
  std::optional<Record> prior;

  for (Edit& edit : file.edits) {
    const SwapLine* swap = std::get_if<SwapLine>(&edit.kind);
    size_t failures = swap && swap->foundHash ? std::count(refused.begin(), refused.end(), edit.header) : 0;

    if (failures > foundLimit) continue;

    if (failures == foundLimit) {
      errors.push_back(std::string("%: :~") + (swap->regex ? "/" : "") + " fits none of those " + std::to_string(foundLimit) + " lines, and its other lines were not checked");
      refused.push_back(edit.header);
      continue;
    }

    size_t before = errors.size();
    bool needsPrior = earlier && edit.needsEarlierRead();

    if (needsPrior && !prior) prior = loadRecord(earlier, document);

    checkEdit(file.path, document, needsPrior ? *prior : record, edit, errors);

    if (errors.size() > before) refused.push_back(edit.header);
  }

  // *~ has no lines of its own and sorts first, in the order given. An insertion sorts ahead of a replacement that starts on the line after it, and $+ after N+ of the last line.
  std::stable_sort(file.edits.begin(), file.edits.end(), [](const Edit& left, const Edit& right) {
    if (left.start != right.start) return left.start < right.start;

    if (left.end != right.end) return left.end < right.end;

    return !std::holds_alternative<Append>(left.kind) && std::holds_alternative<Append>(right.kind);
  });

  for (size_t index = 1; index < file.edits.size(); index++) {
    const Edit& edit = file.edits[index];
    const Edit& above = file.edits[index - 1];

    // A swap that found no place has no lines to overlap with, and has said so already.
    if (std::holds_alternative<SwapAll>(edit.kind) || std::holds_alternative<SwapBlock>(edit.kind) || std::holds_alternative<SwapBlock>(above.kind)) continue;

    if (edit.start > above.end) continue;

    errors.push_back(file.path + ": " + edit.label + " overlaps " + above.label);
    refused.push_back(edit.header);
  }
}
