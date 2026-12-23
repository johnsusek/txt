#include "edit/edit.hpp"
#include "seen/seen.hpp"

Swapped swapLine(const Edit& edit, const std::string& line) {
  Swapped result;
  std::string replacement = edit.body.size() > 1 ? edit.body[1] : "";

  if (edit.regex) {
    for (std::sregex_iterator match(line.begin(), line.end(), edit.pattern), last; match != last; ++match) {
      result.count++;
      result.empty = result.empty || match->length() == 0;
    }

    result.line = std::regex_replace(line, edit.pattern, replacement);
    return result;
  }

  const std::string& old = edit.body[0];
  size_t position = 0;

  for (size_t hit = line.find(old); hit != std::string::npos; hit = line.find(old, position)) {
    result.line.append(line, position, hit - position);
    result.line += replacement;
    position = hit + old.size();
    result.count++;
  }

  result.line.append(line, position, std::string::npos);
  return result;
}

// Runs one *~ over the lines no numbered edit owns. A replaced range keeps the text its edit gives it, and a line N~ also changes is a clash.
static void swapEverywhere(const FileEdits& file, const Edit& edit, const std::vector<const Edit*>& owner, std::vector<std::string>& lines, std::string& report, std::vector<std::string>& errors) {
  size_t total = 0;

  for (size_t index = 0; index < lines.size(); index++) {
    if (owner[index] && owner[index]->kind == Kind::replace) continue;

    Swapped result = swapLine(edit, lines[index]);

    if (result.count == 0) continue;

    if (owner[index]) {
      errors.push_back(file.path + ": " + edit.label + " overlaps " + owner[index]->label);
      return;
    }

    if (result.empty) {
      errors.push_back(file.path + ":" + std::to_string(index + 1) + " regex matches empty text");
      return;
    }

    lines[index] = result.line;
    total += result.count;
  }

  if (total == 0) {
    errors.push_back(file.path + " lacks \"" + edit.body[0] + "\"");
    return;
  }

  report += (report.empty() ? "" : ", ") + std::to_string(total) + " swapped";
}

std::string apply(const FileEdits& file, Document& document, Record& record, std::vector<Written>& written, std::vector<std::string>& errors, std::vector<size_t>& refused) {
  std::vector<std::string> lines = document.lines;
  std::vector<const Edit*> owner(lines.size(), nullptr);
  std::vector<std::string> result;
  std::vector<uint64_t> entries;
  std::vector<std::pair<size_t, long>> moves;
  std::string report;
  size_t next = 1;
  long shift = 0;
  long reported = 0;

  for (const Edit& edit : file.edits) {
    if (edit.kind != Kind::replace && edit.kind != Kind::swap) continue;

    for (size_t number = edit.start; number <= edit.end; number++) {
      owner[number - 1] = &edit;
    }
  }

  for (const Edit& edit : file.edits) {
    if (edit.kind != Kind::swapAll) continue;

    size_t before = errors.size();

    try {
      swapEverywhere(file, edit, owner, lines, report, errors);
    } catch (const std::regex_error& failure) {
      errors.push_back(file.path + ": " + edit.label + " regex failed: " + failure.what());
    }

    if (errors.size() > before) refused.push_back(edit.header);
  }

  // A kept line stays read or unread as it was, under the hash of what it now holds, so a line a swap changed counts as read only if it was read before.
  // It stays placed only while the edits above it have left the count of lines as it was.
  auto keep = [&](size_t number) {
    result.push_back(lines[number - 1]);
    entries.push_back(lineHash(lines[number - 1]) | (record.lines[number - 1] & (shift == 0 ? markBits : seenBit)));
  };

  for (const Edit& edit : file.edits) {
    if (edit.kind == Kind::swapAll) continue;

    for (; next < edit.start; next++) {
      keep(next);
    }

    next = edit.end + 1;

    if (edit.kind == Kind::swap) {
      lines[edit.start - 1] = swapLine(edit, document.lines[edit.start - 1]).line;
      keep(edit.start);
      continue;
    }

    long change = static_cast<long>(edit.body.size()) - static_cast<long>(edit.end + 1 - edit.start);

    // The caller knows the numbers of the lines an edit writes only when it named them and nothing above had moved.
    uint64_t known = shift == 0 && !edit.byText ? markBits : seenBit;
    shift += change;

    // Two edits can end at one line, an insertion after a replaced range or a second insertion. Only the last of them says how far the next line moved.
    if (change != 0 && edit.end < document.lines.size()) {
      if (!moves.empty() && moves.back().first == edit.end + 1) moves.pop_back();

      moves.push_back({edit.end + 1, shift});
    }

    if (edit.kind == Kind::replace || !edit.body.empty()) written.push_back({result.size() + 1, edit.body.size()});

    // A line a swap kept part of counts as read only if the file line it came from was.
    for (size_t index = 0; index < edit.body.size(); index++) {
      uint64_t marks = known;

      if (index == 0 && edit.keepsBefore) marks &= record.lines[edit.start - 1];

      if (index + 1 == edit.body.size() && edit.keepsAfter) marks &= record.lines[edit.end - 1];

      result.push_back(edit.body[index]);
      entries.push_back(lineHash(edit.body[index]) | marks);
    }
  }

  for (; next <= document.lines.size(); next++) {
    keep(next);
  }

  for (const std::pair<size_t, long>& move : moves) {
    if (move.second == reported) continue;

    reported = move.second;
    report += (report.empty() ? "" : ", ") + std::string(reported > 0 ? "+" : "") + std::to_string(reported) + " from " + std::to_string(move.first);
  }

  document.lines = result;
  record.lines = entries;
  return report;
}
