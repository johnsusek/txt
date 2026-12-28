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
static void checkSwap(const std::string& path, const Document& document, const Edit& edit, std::vector<std::string>& errors) {
  auto count = [&](const std::string& line) { return edit.regex ? swapHits(edit, line).size() : occurrences(line, edit.body[0]); };
  const std::string& old = edit.body[0];
  const std::string& line = document.lines[edit.start - 1];
  std::string message = path + ":" + std::to_string(edit.start);
  size_t found = count(line);

  if (found == 1) {
    if (edit.regex && swapHits(edit, line)[0].length == 0) errors.push_back(message + " regex matches empty text");

    return;
  }

  if (found > 1) {
    errors.push_back(message + " has \"" + old + "\" " + std::to_string(found) + " times");
    return;
  }

  message += " lacks \"" + old + "\", found \"" + trimmed(line).substr(0, 60) + "\"";
  size_t hit = nearest(document, edit.start, [&](const std::string& other) { return count(other) == 1; });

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

static std::string unindented(const std::string& text) { return text.substr(std::min(text.find_first_not_of(" \t"), text.size())); }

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

// Says why a swap's lines, or the lines above its @@ ..., fit no place or more than one.
static void misfit(const std::string& path, const std::vector<std::string>& lines, const std::vector<std::string>& wanted, const Search& found, bool gap, std::vector<std::string>& errors) {
  const std::vector<std::pair<size_t, size_t>>& places = found.places;
  size_t total = wanted.size();
  size_t matched = found.matched;
  size_t closest = found.closest;
  std::string count = std::to_string(total);

  if (places.size() > 1 && gap) {
    errors.push_back(path + ": the lines above swap's @@ ... are there " + std::to_string(places.size()) + " times, first at lines " + std::to_string(places[0].first + 1) + " and " + std::to_string(places[1].first + 1) + "; give more of them");
    return;
  }

  if (places.size() > 1) {
    std::string first = std::to_string(places[0].first + 1);
    std::string where = places[0].first == places[1].first ? "twice on line " + first : "at lines " + first + " and " + std::to_string(places[1].first + 1);
    std::string advice = total == 1 ? "give more text so that only one place has it" : "give more lines so that only one place has them";
    errors.push_back(path + ": swap's lines are there " + std::to_string(places.size()) + " times, first " + where + "; " + advice);
    return;
  }

  if (matched > 0) {
    size_t number = closest + matched;
    std::string message = path + ": swap matches " + std::to_string(matched) + " of its " + count + " lines from line " + std::to_string(closest) + ", then line " + std::to_string(number);
    const std::string& want = wanted[matched];

    if (number > lines.size()) {
      errors.push_back(message + " is the end of the file where it has \"" + trimmed(want).substr(0, 60) + "\"");
      return;
    }

    // A CRLF line in a file of mixed line breaks keeps its \r, which no spec line can hold. This comes first, since the checks below read a \r as whitespace.
    if (lines[number - 1].ends_with('\r') && lines[number - 1].substr(0, lines[number - 1].size() - 1) == want) {
      errors.push_back(message + " ends in a CR; edit it by its number");
      return;
    }

    std::string line = unindented(lines[number - 1]);
    bool indentation = line == unindented(want);

    // A swap's last line may stop part way through a file line, but the last line above an @@ ... is all of its line.
    if (matched + 1 == total && !gap) indentation = line.starts_with(unindented(want));

    if (blank(want)) indentation = blank(line);

    if (indentation) {
      errors.push_back(message + " has other indentation");
      return;
    }

    if (trimmed(line) == trimmed(want)) {
      bool leading = lines[number - 1].substr(0, lines[number - 1].size() - line.size()) != want.substr(0, want.size() - unindented(want).size());
      errors.push_back(message + (leading ? " has other indentation and trailing whitespace" : " has other trailing whitespace"));
      return;
    }

    errors.push_back(message + " is \"" + trimmed(line).substr(0, 60) + "\" where it has \"" + trimmed(want).substr(0, 60) + "\"");
    return;
  }

  const std::string& want = wanted[0];
  std::string text = trimmed(want);
  std::string quoted = "\"" + unindented(want).substr(0, 60) + "\"";
  std::string which = total == 1 && !gap ? "swap's one line" : total == 1 ? "the line above swap's @@ ..." : "the first of swap's " + count;
  bool anywhere = total == 1 && !gap;

  // A blank line has to be in the file as written, so the reply quotes its spaces and tabs and names a blank line that has others.
  if (text.empty()) {
    auto other = std::find_if(lines.begin(), lines.end(), [](const std::string& line) { return blank(line); });
    std::string message = path + ": no line is " + (want.empty() ? "empty" : "\"" + want + "\"") + ", " + which;

    if (other != lines.end()) message += "; line " + std::to_string(other - lines.begin() + 1) + " is blank with other whitespace";

    errors.push_back(message);
    return;
  }

  std::string message = path + (anywhere ? ": no line holds " : ": no line ends with ") + quoted + ", " + which;

  auto close = std::find_if(lines.begin(), lines.end(), [&](const std::string& line) {
    return anywhere ? line.find(text) != std::string::npos : trimmed(line).ends_with(text);
  });

  if (close == lines.end()) {
    errors.push_back(message);
    return;
  }

  // Of a line that holds the text with whitespace aside, say what differs: around it, after it, a CR, or the indentation before it.
  const std::string& line = *close;
  std::string tail = line.substr(line.find_last_not_of(" \t\r") + 1);
  std::string place = "; line " + std::to_string(close - lines.begin() + 1) + " holds it";

  std::string lead = want.substr(0, want.size() - unindented(want).size());
  std::string trail = want.substr(want.find_last_not_of(" \t") + 1);

  if (anywhere && line.find(text + trail) != std::string::npos) {
    message += place + " with other indentation";
  } else if (anywhere && line.find(lead + text) != std::string::npos) {
    message += place + " with other trailing whitespace";
  } else if (anywhere) {
    message += place + " with other whitespace around it";
  } else if (tail.find('\r') != std::string::npos && want.find('\r') == std::string::npos) {
    message += place + " with a CR at its end; edit it by its number";
  } else if (tail != trail) {
    message += place + " with other trailing whitespace";
  } else {
    message += place + " with other indentation";
  }

  errors.push_back(message);
}

// Turns a swap into a replace of the one place in the file that holds its lines, whose first may start part way through a file line
// and whose last may stop part way through one. Its lines are its guard, so it needs no read. With @@ ..., the lines above it have to be
// in the file once, and the lines below it are taken at the nearest place after them that fits. The blank line a spec's final line break
// gave it is found without, so it never picks between places, and is taken too when a blank line follows the place.
static void placeBlock(const std::string& path, const Document& document, Edit& edit, std::vector<std::string>& errors) {
  const std::vector<std::string>& lines = document.lines;
  bool trailing = edit.finalBlank;

  if (trailing) edit.body.pop_back();

  edit.finalBlank = false;
  size_t split = edit.gap > 0 ? edit.gap : edit.body.size();
  std::vector<std::string> above(edit.body.begin(), edit.body.begin() + split);
  std::vector<std::string> below(edit.body.begin() + split, edit.body.end());
  Search top = search(lines, above, 0, true, edit.gap == 0);

  if (top.places.size() != 1) {
    misfit(path, lines, above, top, edit.gap > 0, errors);
    return;
  }

  auto [index, column] = top.places[0];
  size_t last = index + above.size() - 1;
  std::string after = above.size() == 1 ? lines[index].substr(column + above[0].size()) : lines[last].substr(above.back().size());

  if (edit.gap > 0) {
    size_t from = last + 1;
    Search bottom = search(lines, below, from, false, true);

    if (bottom.places.empty()) {
      errors.push_back(path + ": swap's lines above @@ ... are at line " + std::to_string(index + 1) + ", and nothing below fits the lines under it, the first of which is \"" + trimmed(below[0]).substr(0, 60) + "\"");
      return;
    }

    size_t lower = bottom.places[0].first;
    last = lower + below.size() - 1;
    after = lines[last].substr(below.back().size());

    if (lower == from) edit.notes.push_back(path + ": @@ ... took no lines");

    if (lower == from + 1) edit.notes.push_back(path + ": @@ ... took line " + std::to_string(from + 1));

    if (lower > from + 1) edit.notes.push_back(path + ": @@ ... took lines " + std::to_string(from + 1) + "-" + std::to_string(lower));
  }

  if (trailing && after.empty() && last + 1 < lines.size() && lines[last + 1].empty()) last++;

  std::string before = lines[index].substr(0, column);
  std::vector<std::string> body = edit.replacement;

  // With nothing to put in, the lines go, unless text is left around the match: then one line holds it.
  if (body.empty() && !blank(before + after)) body.push_back(before + after);

  if (!edit.replacement.empty()) {
    body.front() = before + body.front();
    body.back() += after;
  }

  edit.kind = Kind::replace;
  edit.start = index + 1;
  edit.end = last + 1;
  edit.body = std::move(body);
  edit.byText = true;
  edit.keepsBefore = !before.empty();
  edit.keepsAfter = !after.empty();
}

static void checkEdit(const std::string& path, const Document& document, const Record& record, Edit& edit, std::vector<std::string>& errors) {
  size_t count = document.lines.size();

  if (edit.foundPath && (*edit.foundPath != document.path || document.binary)) {
    errors.push_back(path + ": " + (document.binary ? "is now binary" : "points to a different file") + "; find again");
    return;
  }

  if (edit.kind == Kind::swapAll) return;

  // An append goes after the last line, wherever that is now, so it needs no guard and no read. It stays an append, which sorts after any other insertion there.
  if (edit.kind == Kind::append) {
    edit.start = count + 1;
    edit.end = count;
    return;
  }

  if (edit.foundHash && (edit.start > count || lineHash(document.lines[edit.start - 1]) != *edit.foundHash)) {
    errors.push_back(path + ":" + std::to_string(edit.start) + " changed since the find; find again");
    return;
  }

  if (edit.kind == Kind::swapBlock) {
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
  if (edit.kind == Kind::insert) {
    if (edit.end > 0 && edit.guarded) checkGuard(path, document, edit.end, edit.firstGuard, errors);

    size_t before = errors.size();

    if (edit.end > 0 && !edit.guarded) checkSeen(path, record, edit.end, edit.end, errors);

    if (edit.end > 0 && !edit.guarded && errors.size() == before) checkPlaced(path, record, edit.end, edit.end, errors);

    return;
  }

  if (edit.kind == Kind::swap) {
    try {
      checkSwap(path, document, edit, errors);
    } catch (const RegexFailure& failure) {
      errors.push_back(path + ": " + edit.label + " regex failed: " + failure.what());
    }

    return;
  }

  size_t before = errors.size();

  if (edit.guarded) checkGuard(path, document, edit.start, edit.firstGuard, errors);

  if (edit.guarded && edit.end > edit.start) checkGuard(path, document, edit.end, edit.lastGuard, errors);

  if (errors.size() == before) checkSeen(path, record, edit.start, edit.end, errors);

  if (errors.size() == before && !edit.guarded) checkPlaced(path, record, edit.start, edit.end, errors);
}

// A mistyped % :~ fails on every line its find matched, in every file, so its header is refused this many times and the rest of its lines go unchecked.
constexpr size_t foundLimit = 10;

void validate(FileEdits& file, const Document& document, const Record& record, const Seen* earlier, std::vector<std::string>& errors, std::vector<size_t>& refused) {
  std::optional<Record> prior;

  for (Edit& edit : file.edits) {
    size_t failures = edit.foundHash ? std::count(refused.begin(), refused.end(), edit.header) : 0;

    if (failures > foundLimit) continue;

    if (failures == foundLimit) {
      errors.push_back(std::string("%: :~") + (edit.regex ? "/" : "") + " fits none of those " + std::to_string(foundLimit) + " lines, and its other lines were not checked");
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

    return left.kind != Kind::append && right.kind == Kind::append;
  });

  for (size_t index = 1; index < file.edits.size(); index++) {
    // A swap that found no place has no lines to overlap with, and has said so already.
    if (file.edits[index].kind == Kind::swapAll || file.edits[index].kind == Kind::swapBlock || file.edits[index - 1].kind == Kind::swapBlock) continue;

    if (file.edits[index].start > file.edits[index - 1].end) continue;

    errors.push_back(file.path + ": " + file.edits[index].label + " overlaps " + file.edits[index - 1].label);
    refused.push_back(file.edits[index].header);
  }
}
