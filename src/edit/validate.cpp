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
static void checkSeen(const std::string& path, const Record& record, const Edit& edit, std::vector<std::string>& errors) {
  for (size_t number = edit.start; number <= edit.end; number++) {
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

void validate(FileEdits& file, const Document& document, const Record& record, std::vector<std::string>& errors) {
  size_t count = document.lines.size();

  for (const Edit& edit : file.edits) {
    if (edit.kind == Kind::swapAll) continue;

    if (edit.end > count) {
      errors.push_back(file.path + ": " + edit.label + " is past the last line, " + std::to_string(count));
      continue;
    }

    if (edit.kind == Kind::insert) {
      if (edit.end > 0) checkGuard(file.path, document, edit.end, edit.firstGuard, errors);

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
    checkGuard(file.path, document, edit.start, edit.firstGuard, errors);

    if (edit.end > edit.start) checkGuard(file.path, document, edit.end, edit.lastGuard, errors);

    if (errors.size() == before) checkSeen(file.path, record, edit, errors);
  }

  // *~ has no lines of its own and sorts first, in the order given. An insertion sorts ahead of a replacement that starts on the line after it.
  std::stable_sort(file.edits.begin(), file.edits.end(), [](const Edit& left, const Edit& right) {
    return left.start != right.start ? left.start < right.start : left.end < right.end;
  });

  for (size_t index = 1; index < file.edits.size(); index++) {
    if (file.edits[index].kind == Kind::swapAll || file.edits[index].start > file.edits[index - 1].end) continue;

    errors.push_back(file.path + ": " + file.edits[index].label + " overlaps " + file.edits[index - 1].label);
  }
}
