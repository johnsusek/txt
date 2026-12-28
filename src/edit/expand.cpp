#include "edit/edit.hpp"

#include <algorithm>
#include <unordered_map>

// Checks that a % edit can go on the files its find matched: 0+ and $+ need every file printed, and :~ needs lines.
static bool fitsFind(const Edit& edit, const std::vector<Found>& hits, std::string& error) {
  size_t unprinted = std::count_if(hits.begin(), hits.end(), [](const Found& hit) { return !hit.printed; });
  bool listing = std::all_of(hits.begin(), hits.end(), [](const Found& hit) { return hit.lines.empty(); });

  if ((std::holds_alternative<Insert>(edit.kind) || std::holds_alternative<Append>(edit.kind)) && unprinted > 0) {
    error = "%: " + edit.label + " needs every file of the find printed, and " + std::to_string(unprinted) + " of " + std::to_string(hits.size()) + " were not; narrow the find";
  } else if (std::holds_alternative<SwapFound>(edit.kind) && listing) {
    error = "%: " + edit.label + " needs a find with text";
  }

  return error.empty();
}

// Puts % edits on the files their find matched and gathers every file's edits into one entry: *~, 0+ and $+ are copied to each file,
// and :~ becomes N~ on each matched line, holding the hash the line had when the find ran.
bool expandFound(const std::vector<FileEdits>& entries, const std::vector<std::vector<Found>>& found, const LastFind* earlier, std::vector<FileEdits>& files, std::string& error) {
  std::unordered_map<std::string, size_t> places;

  auto entry = [&](const std::string& path) -> FileEdits& {
    auto [place, added] = places.emplace(path, files.size());

    if (added) files.push_back({path, {}, false, {}, 0});

    return files[place->second];
  };

  for (const FileEdits& source : entries) {
    // Held edits come first, so a file can have an entry from them and another from the call that runs them.
    if (source.path != "%") {
      FileEdits& file = entry(source.path);

      if (source.write && file.write) {
        error = source.path + " is written twice";
        return false;
      }

      if (source.write) {
        file.write = true;
        file.body = source.body;
        file.header = source.header;
      }

      file.edits.insert(file.edits.end(), source.edits.begin(), source.edits.end());
      continue;
    }

    if (source.remembered && (!earlier || earlier->state != Remembered::held)) {
      error = "% needs a find before it, in this call or an earlier one under your key";

      if (earlier && earlier->state == Remembered::used) error += "; the last one was used";

      if (earlier && earlier->state == Remembered::failed) error += "; the last one failed";

      return false;
    }

    const std::vector<Found>& hits = source.remembered ? earlier->found : found[source.find - 1];

    if (hits.empty()) {
      error = "%: the find before it matched nothing";
      return false;
    }

    for (const Edit& edit : source.edits) {
      if (!fitsFind(edit, hits, error)) return false;
    }

    for (const Found& hit : hits) {
      FileEdits& file = entry(hit.path);

      for (Edit edit : source.edits) {
        edit.foundPath = hit.resolved;

        const SwapFound* matched = std::get_if<SwapFound>(&edit.kind);

        if (!matched) {
          file.edits.push_back(std::move(edit));
          continue;
        }

        for (size_t index = 0; index < hit.lines.size(); index++) {
          Edit swap = edit;
          swap.kind = SwapLine{*matched, hit.hashes[index]};
          swap.start = hit.lines[index];
          swap.end = hit.lines[index];
          swap.label = std::to_string(hit.lines[index]) + (matched->regex ? "~/" : "~");
          file.edits.push_back(std::move(swap));
        }
      }
    }
  }

  for (const FileEdits& file : files) {
    if (!file.write || file.edits.empty()) continue;

    error = file.path + " is both written and edited";
    return false;
  }

  return true;
}
