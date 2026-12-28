#include "edit/edit.hpp"
#include "seen/seen.hpp"

#include <algorithm>

namespace txt {

std::vector<Hit> swapHits(const SwapText& swap, std::string_view line) {
  std::vector<Hit> hits;

  if (swap.regex) {
    for (const Match& match : regexMatches(swap.pattern, line)) {
      hits.push_back({match[0].first, match[0].second - match[0].first, substituted(swap.pattern, match, line, swap.replacement)});
    }

    return hits;
  }

  for (size_t position = line.find(swap.old); position != std::string::npos; position = line.find(swap.old, position + swap.old.size())) {
    hits.push_back({position, swap.old.size(), swap.replacement});
  }

  return hits;
}

static std::string spliced(std::string_view line, std::span<const Hit> hits) {
  std::string result;
  size_t position = 0;

  for (const Hit& hit : hits) {
    result.append(line, position, hit.position - position);
    result += hit.text;
    position = hit.end();
  }

  result.append(line, position, std::string::npos);
  return result;
}

// One *~ of a file, with how many places it has changed so far and whether it has been refused.
struct Sweep {
  const Edit* edit;
  const SwapAll* swap;
  size_t total = 0;
  bool refused = false;
};

// A file's lines while its edits are made, each with the numbered edit that owns it, or null, and whether a swap within a line changed it.
struct Draft {
  std::vector<std::string> lines;
  std::vector<const Edit*> owner;
  std::vector<bool> changed;
};

// Runs every *~ of a file over the lines no numbered edit owns, and returns their part of the report. Each reads the lines as they were
// before the call, so one never changes what another put in, and two that take the same text on a line clash.
// A replaced range keeps the text its edit gives it, and a line N~ also changes is a clash.
static std::string swapEverywhere(const FileEdits& file, Draft& draft, Refusals& refusals) {
  std::vector<Sweep> sweeps;
  std::string report;

  for (const Edit& edit : file.edits) {
    if (const SwapAll* swap = std::get_if<SwapAll>(&edit.kind)) sweeps.push_back({&edit, swap});
  }

  auto refuse = [&](Sweep& sweep, const std::string& message) {
    refusals.errors.push_back(message);
    refusals.headers.push_back(sweep.edit->header);
    sweep.refused = true;
  };

  for (size_t index = 0; index < draft.lines.size(); index++) {
    const Edit* owner = draft.owner[index];

    if (owner && !std::holds_alternative<SwapLine>(owner->kind)) continue;

    auto place = [&]() { return file.path + ":" + std::to_string(index + 1); };
    std::vector<Hit> taken;
    std::vector<const Sweep*> takers;

    for (Sweep& sweep : sweeps) {
      if (sweep.refused) continue;

      const Edit& edit = *sweep.edit;
      std::vector<Hit> hits;

      try {
        hits = swapHits(*sweep.swap, draft.lines[index]);
      } catch (const RegexFailure& failure) {
        refuse(sweep, place() + " " + edit.label + " regex failed: " + failure.what());
        continue;
      }

      if (hits.empty()) continue;

      if (owner) {
        refuse(sweep, file.path + ": " + edit.label + " overlaps " + owner->label);
        continue;
      }

      if (std::ranges::any_of(hits, [](const Hit& hit) { return hit.length == 0; })) {
        refuse(sweep, place() + " regex matches empty text");
        continue;
      }

      // Hits of one *~ never overlap each other, so only those of the ones before it are checked.
      auto clash = std::ranges::find_if(taken, [&](const Hit& other) {
        return std::ranges::any_of(hits, [&](const Hit& hit) { return hit.position < other.end() && other.position < hit.end(); });
      });

      if (clash != taken.end()) {
        const Sweep& other = *takers[clash - taken.begin()];
        refuse(sweep, place() + " " + edit.label + " \"" + sweep.swap->old + "\" overlaps " + other.edit->label + " \"" + other.swap->old + "\"");
        continue;
      }

      sweep.total += hits.size();
      taken.insert(taken.end(), hits.begin(), hits.end());
      takers.insert(takers.end(), hits.size(), &sweep);
    }

    if (taken.empty()) continue;

    std::ranges::sort(taken, {}, &Hit::position);
    draft.lines[index] = spliced(draft.lines[index], taken);
    draft.changed[index] = true;
  }

  for (Sweep& sweep : sweeps) {
    if (sweep.refused) continue;

    if (sweep.total == 0) {
      refuse(sweep, file.path + " lacks \"" + sweep.swap->old + "\"");
      continue;
    }

    report += (report.empty() ? "" : ", ") + std::to_string(sweep.total) + " swapped";
  }

  return report;
}

std::string apply(const FileEdits& file, Document& document, Record& record, std::vector<Written>& written, Refusals& refusals) {
  // No edit owns a line twice, and each is kept or replaced once, so the document's lines are moved out and back rather than copied.
  size_t count = document.lines.size();
  Draft draft{std::move(document.lines), std::vector<const Edit*>(count), std::vector<bool>(count)};
  std::vector<std::string> result;
  std::vector<uint64_t> entries;
  std::vector<std::pair<size_t, long>> moves;
  size_t next = 1;
  size_t tail = 0;
  long shift = 0;
  long reported = 0;

  for (const Edit& edit : file.edits) {
    if (std::holds_alternative<SwapAll>(edit.kind)) continue;

    for (size_t number = edit.start; number <= edit.end; number++) {
      draft.owner[number - 1] = &edit;
    }
  }

  result.reserve(draft.lines.size());
  entries.reserve(draft.lines.size());
  std::string report = swapEverywhere(file, draft, refusals);

  // A kept line stays read or unread as it was, under the hash of what it now holds, so a line a swap changed counts as read only if it was read before.
  // It stays placed only while the edits above it have left the count of lines as it was. A line no swap changed keeps the hash it has.
  auto keep = [&](size_t number) {
    std::string& line = draft.lines[number - 1];
    uint64_t hash = draft.changed[number - 1] ? lineHash(line) : record.lines[number - 1] & ~markBits;
    entries.push_back(hash | (record.lines[number - 1] & (shift == 0 ? markBits : seenBit)));
    result.push_back(std::move(line));
    tail = number;
  };

  for (const Edit& edit : file.edits) {
    if (std::holds_alternative<SwapAll>(edit.kind)) continue;

    for (; next < edit.start; next++) {
      keep(next);
    }

    next = edit.end + 1;

    if (const SwapLine* swap = std::get_if<SwapLine>(&edit.kind)) {
      std::string& line = draft.lines[edit.start - 1];
      line = spliced(line, swapHits(*swap, line));
      draft.changed[edit.start - 1] = true;
      keep(edit.start);
      continue;
    }

    const PlacedBlock* placed = std::get_if<PlacedBlock>(&edit.kind);
    long change = static_cast<long>(edit.body.size()) - static_cast<long>(edit.end + 1 - edit.start);

    // The caller knows the numbers of the lines an edit writes only when it named them and nothing above had moved.
    uint64_t known = shift == 0 && !placed ? markBits : seenBit;
    shift += change;

    // A move names the first line kept after an edit. One this edit removes, or the same line after a second insertion there,
    // gives way to the line after this edit.
    if (!moves.empty() && moves.back().first >= edit.start) moves.pop_back();

    if (edit.end < draft.lines.size()) moves.push_back({edit.end + 1, shift});

    if (edit.start <= edit.end || !edit.body.empty()) written.push_back({result.size() + 1, edit.body.size()});

    // A line a swap kept part of counts as read only if the file line it came from was.
    for (size_t index = 0; index < edit.body.size(); index++) {
      uint64_t marks = known;

      if (placed && index == 0 && placed->keepsBefore) marks &= record.lines[edit.start - 1];

      if (placed && index + 1 == edit.body.size() && placed->keepsAfter) marks &= record.lines[edit.end - 1];

      result.push_back(edit.body[index]);
      entries.push_back(lineHash(edit.body[index]) | marks);
      tail = 0;
    }
  }

  for (; next <= draft.lines.size(); next++) {
    keep(next);
  }

  for (const std::pair<size_t, long>& move : moves) {
    if (move.second == reported) continue;

    reported = move.second;
    report += (report.empty() ? "" : ", ") + std::string(reported > 0 ? "+" : "") + std::to_string(reported) + " from " + std::to_string(move.first);
  }

  // A missing final line break belongs to the file's last line or to an edit's last line. A kept line that ends the file now had its
  // break, and an empty last line needs one or it is no line at all.
  if (tail != 0 && tail < draft.lines.size()) document.finalNewline = true;

  if (!result.empty() && result.back().empty()) document.finalNewline = true;

  document.lines = std::move(result);
  record.lines = std::move(entries);
  return report;
}

}
