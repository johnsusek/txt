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
  auto count = [&](const std::string& line) { return edit.regex ? swapLine(edit, line).count : occurrences(line, edit.body[0]); };
  const std::string& old = edit.body[0];
  const std::string& line = document.lines[edit.start - 1];
  std::string message = path + ":" + std::to_string(edit.start);
  size_t found = count(line);

  if (found == 1) {
    if (edit.regex && swapLine(edit, line).empty) errors.push_back(message + " regex matches empty text");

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

// Turns a swap of whole lines into a replace of the one place in the file that holds them. Its lines are its guard, so it needs no read.
static void placeBlock(const std::string& path, const Document& document, Edit& edit, std::vector<std::string>& errors) {
  const std::vector<std::string>& lines = document.lines;
  std::vector<size_t> places;
  size_t closest = 0;
  size_t matched = 0;

  for (size_t index = 0; index < lines.size(); index++) {
    size_t length = 0;

    while (length < edit.body.size() && index + length < lines.size() && lines[index + length] == edit.body[length]) {
      length++;
    }

    if (length == edit.body.size()) places.push_back(index + 1);

    if (length > matched) {
      matched = length;
      closest = index + 1;
    }
  }

  if (places.size() == 1) {
    edit.kind = Kind::replace;
    edit.start = places[0];
    edit.end = places[0] + edit.body.size() - 1;
    edit.body = edit.replacement;
    return;
  }

  std::string total = std::to_string(edit.body.size());

  if (places.size() > 1) {
    errors.push_back(path + ": swap's lines are there " + std::to_string(places.size()) + " times, first at lines " + std::to_string(places[0]) + " and " + std::to_string(places[1]) + "; give more lines so that only one place has them");
    return;
  }

  if (matched > 0) {
    size_t number = closest + matched;
    std::string held = number <= lines.size() ? "\"" + trimmed(lines[number - 1]).substr(0, 60) + "\"" : "the end of the file";
    errors.push_back(path + ": swap matches " + std::to_string(matched) + " of its " + total + " lines from line " + std::to_string(closest) + ", then line " + std::to_string(number) + " is " + held + " where it has \"" + trimmed(edit.body[matched]).substr(0, 60) + "\"");
    return;
  }

  std::string wanted = trimmed(edit.body[0]);
  std::string message = path + ": no line is \"" + wanted.substr(0, 60) + "\", the first of swap's " + total;
  auto indented = std::find_if(lines.begin(), lines.end(), [&](const std::string& line) { return !wanted.empty() && trimmed(line) == wanted; });

  if (indented != lines.end()) message += "; line " + std::to_string(indented - lines.begin() + 1) + " holds it with other indentation";

  errors.push_back(message);
}

void validate(FileEdits& file, const Document& document, const Record& record, std::vector<std::string>& errors) {
  size_t count = document.lines.size();

  for (Edit& edit : file.edits) {
    if (edit.kind == Kind::swapAll) continue;

    if (edit.kind == Kind::swapBlock) {
      placeBlock(file.path, document, edit, errors);
      continue;
    }

    if (edit.end > count) {
      errors.push_back(file.path + ": " + edit.label + " is past the last line, " + std::to_string(count));
      continue;
    }

    // An insertion with no guard leans on the record, as a replace does: the line it goes after has to be one this key read.
    if (edit.kind == Kind::insert) {
      if (edit.end > 0 && edit.guarded) checkGuard(file.path, document, edit.end, edit.firstGuard, errors);

      if (edit.end > 0 && !edit.guarded) checkSeen(file.path, record, edit.end, edit.end, errors);

      continue;
    }

    if (edit.kind == Kind::swap) {
      try {
        checkSwap(file.path, document, edit, errors);
      } catch (const std::regex_error& failure) {
        errors.push_back(file.path + ": " + edit.label + " regex failed: " + failure.what());
      }

      continue;
    }

    size_t before = errors.size();

    if (edit.guarded) checkGuard(file.path, document, edit.start, edit.firstGuard, errors);

    if (edit.guarded && edit.end > edit.start) checkGuard(file.path, document, edit.end, edit.lastGuard, errors);

    if (errors.size() == before) checkSeen(file.path, record, edit.start, edit.end, errors);
  }

  // *~ has no lines of its own and sorts first, in the order given. An insertion sorts ahead of a replacement that starts on the line after it.
  std::stable_sort(file.edits.begin(), file.edits.end(), [](const Edit& left, const Edit& right) {
    return left.start != right.start ? left.start < right.start : left.end < right.end;
  });

  for (size_t index = 1; index < file.edits.size(); index++) {
    // A swap that found no place has no lines to overlap with, and has said so already.
    if (file.edits[index].kind == Kind::swapAll || file.edits[index].kind == Kind::swapBlock || file.edits[index - 1].kind == Kind::swapBlock) continue;

    if (file.edits[index].start > file.edits[index - 1].end) continue;

    errors.push_back(file.path + ": " + file.edits[index].label + " overlaps " + file.edits[index - 1].label);
  }
}
