#include "edit/edit.hpp"
#include "seen/seen.hpp"
#include "text/utf8.hpp"

#include <algorithm>

std::vector<Hit> swapHits(const Edit& edit, const std::string& line) {
  static const std::string none;
  std::vector<Hit> hits;
  const std::string& replacement = edit.body.size() > 1 ? edit.body[1] : none;

  // A regex runs over code points, and its hits are put back in bytes.
  if (edit.regex) {
    std::vector<size_t> offsets;
    std::wstring wide = widened(line, &offsets);
    std::wstring format = widened(replacement);

    for (std::wsregex_iterator match(wide.begin(), wide.end(), edit.pattern), last; match != last; ++match) {
      size_t start = offsets[match->position()];
      size_t stop = offsets[match->position() + match->length()];
      hits.push_back({start, stop - start, narrowed(match->format(format))});
    }

    return hits;
  }

  const std::string& old = edit.body[0];

  for (size_t position = line.find(old); position != std::string::npos; position = line.find(old, position + old.size())) {
    hits.push_back({position, old.size(), replacement});
  }

  return hits;
}

static std::string spliced(const std::string& line, const std::vector<Hit>& hits) {
  std::string result;
  size_t position = 0;

  for (const Hit& hit : hits) {
    result.append(line, position, hit.position - position);
    result += hit.text;
    position = hit.position + hit.length;
  }

  result.append(line, position, std::string::npos);
  return result;
}

// One *~ of a file, with how many places it has changed so far and whether it has been refused.
struct Sweep {
  const Edit* edit;
  size_t total = 0;
  bool refused = false;
};

// Runs every *~ of a file over the lines no numbered edit owns. Each reads the lines as they were before the call, so one never changes
// what another put in, and two that take the same text on a line clash. A replaced range keeps the text its edit gives it, and a line N~ also changes is a clash.
static void swapEverywhere(const FileEdits& file, const std::vector<const Edit*>& owner, std::vector<std::string>& lines, std::vector<bool>& changed, std::string& report, std::vector<std::string>& errors, std::vector<size_t>& refused) {
  std::vector<Sweep> sweeps;

  for (const Edit& edit : file.edits) {
    if (edit.kind == Kind::swapAll) sweeps.push_back({&edit});
  }

  auto refuse = [&](Sweep& sweep, const std::string& message) {
    errors.push_back(message);
    refused.push_back(sweep.edit->header);
    sweep.refused = true;
  };

  for (size_t index = 0; index < lines.size(); index++) {
    if (owner[index] && owner[index]->kind == Kind::replace) continue;

    auto place = [&]() { return file.path + ":" + std::to_string(index + 1); };
    std::vector<Hit> taken;
    std::vector<const Sweep*> takers;

    for (Sweep& sweep : sweeps) {
      if (sweep.refused) continue;

      const Edit& edit = *sweep.edit;
      std::vector<Hit> hits;

      try {
        hits = swapHits(edit, lines[index]);
      } catch (const std::regex_error& failure) {
        refuse(sweep, file.path + ": " + edit.label + " regex failed: " + failure.what());
        continue;
      }

      if (hits.empty()) continue;

      if (owner[index]) {
        refuse(sweep, file.path + ": " + edit.label + " overlaps " + owner[index]->label);
        continue;
      }

      if (std::any_of(hits.begin(), hits.end(), [](const Hit& hit) { return hit.length == 0; })) {
        refuse(sweep, place() + " regex matches empty text");
        continue;
      }

      // Hits of one *~ never overlap each other, so only those of the ones before it are checked.
      auto clash = std::find_if(taken.begin(), taken.end(), [&](const Hit& other) {
        return std::any_of(hits.begin(), hits.end(), [&](const Hit& hit) { return hit.position < other.position + other.length && other.position < hit.position + hit.length; });
      });

      if (clash != taken.end()) {
        const Edit& other = *takers[clash - taken.begin()]->edit;
        refuse(sweep, place() + " " + edit.label + " \"" + edit.body[0] + "\" overlaps " + other.label + " \"" + other.body[0] + "\"");
        continue;
      }

      sweep.total += hits.size();
      taken.insert(taken.end(), hits.begin(), hits.end());
      takers.insert(takers.end(), hits.size(), &sweep);
    }

    if (taken.empty()) continue;

    std::sort(taken.begin(), taken.end(), [](const Hit& left, const Hit& right) { return left.position < right.position; });
    lines[index] = spliced(lines[index], taken);
    changed[index] = true;
  }

  for (Sweep& sweep : sweeps) {
    if (sweep.refused) continue;

    if (sweep.total == 0) {
      refuse(sweep, file.path + " lacks \"" + sweep.edit->body[0] + "\"");
      continue;
    }

    report += (report.empty() ? "" : ", ") + std::to_string(sweep.total) + " swapped";
  }
}

std::string apply(const FileEdits& file, Document& document, Record& record, std::vector<Written>& written, std::vector<std::string>& errors, std::vector<size_t>& refused) {
  // No edit owns a line twice, and each is kept or replaced once, so the document's lines are moved out and back rather than copied.
  std::vector<std::string> lines = std::move(document.lines);
  std::vector<const Edit*> owner(lines.size(), nullptr);
  std::vector<bool> changed(lines.size(), false);
  std::vector<std::string> result;
  std::vector<uint64_t> entries;
  std::vector<std::pair<size_t, long>> moves;
  std::string report;
  size_t next = 1;
  size_t tail = 0;
  long shift = 0;
  long reported = 0;

  for (const Edit& edit : file.edits) {
    if (edit.kind != Kind::replace && edit.kind != Kind::swap) continue;

    for (size_t number = edit.start; number <= edit.end; number++) {
      owner[number - 1] = &edit;
    }
  }

  result.reserve(lines.size());
  entries.reserve(lines.size());
  swapEverywhere(file, owner, lines, changed, report, errors, refused);

  // A kept line stays read or unread as it was, under the hash of what it now holds, so a line a swap changed counts as read only if it was read before.
  // It stays placed only while the edits above it have left the count of lines as it was. A line no swap changed keeps the hash it has.
  auto keep = [&](size_t number) {
    uint64_t hash = changed[number - 1] ? lineHash(lines[number - 1]) : record.lines[number - 1] & ~markBits;
    entries.push_back(hash | (record.lines[number - 1] & (shift == 0 ? markBits : seenBit)));
    result.push_back(std::move(lines[number - 1]));
    tail = number;
  };

  for (const Edit& edit : file.edits) {
    if (edit.kind == Kind::swapAll) continue;

    for (; next < edit.start; next++) {
      keep(next);
    }

    next = edit.end + 1;

    if (edit.kind == Kind::swap) {
      lines[edit.start - 1] = spliced(lines[edit.start - 1], swapHits(edit, lines[edit.start - 1]));
      changed[edit.start - 1] = true;
      keep(edit.start);
      continue;
    }

    long change = static_cast<long>(edit.body.size()) - static_cast<long>(edit.end + 1 - edit.start);

    // The caller knows the numbers of the lines an edit writes only when it named them and nothing above had moved.
    uint64_t known = shift == 0 && !edit.byText ? markBits : seenBit;
    shift += change;

    // Two edits can end at one line, an insertion after a replaced range or a second insertion. Only the last of them says how far the next line moved.
    if (change != 0 && edit.end < lines.size()) {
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
      tail = 0;
    }
  }

  for (; next <= lines.size(); next++) {
    keep(next);
  }

  for (const std::pair<size_t, long>& move : moves) {
    if (move.second == reported) continue;

    reported = move.second;
    report += (report.empty() ? "" : ", ") + std::string(reported > 0 ? "+" : "") + std::to_string(reported) + " from " + std::to_string(move.first);
  }

  // A missing final line break belongs to the file's last line or to an edit's last line. A kept line that ends the file now had its
  // break, and an empty last line needs one or it is no line at all.
  if (tail != 0 && tail < lines.size()) document.finalNewline = true;

  if (!result.empty() && result.back().empty()) document.finalNewline = true;

  document.lines = std::move(result);
  record.lines = std::move(entries);
  return report;
}
