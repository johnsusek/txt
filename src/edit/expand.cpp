#include "edit/edit.hpp"

#include <algorithm>

// Puts % edits on the files their find matched and gathers every file's edits into one entry: *~ is copied to each file, :~ becomes N~ on each matched line.
bool expandFound(const std::vector<FileEdits>& entries, const std::vector<std::vector<Found>>& found, std::vector<FileEdits>& files, std::string& error) {
  auto entry = [&](const std::string& path) -> FileEdits& {
    auto file = std::find_if(files.begin(), files.end(), [&](const FileEdits& other) { return other.path == path; });

    if (file != files.end()) return *file;

    files.push_back({path, {}, false, {}, 0});
    return files.back();
  };

  for (const FileEdits& source : entries) {
    if (source.path != "%") {
      FileEdits& file = entry(source.path);
      file.write = source.write;
      file.body = source.body;
      file.edits.insert(file.edits.end(), source.edits.begin(), source.edits.end());
      continue;
    }

    const std::vector<Found>& hits = found[source.find - 1];

    if (hits.empty()) {
      error = "%: the find before it matched nothing";
      return false;
    }

    for (const Found& hit : hits) {
      FileEdits& file = entry(hit.path);

      for (const Edit& edit : source.edits) {
        if (edit.kind == Kind::swapAll) {
          file.edits.push_back(edit);
          continue;
        }

        for (size_t number : hit.lines) {
          Edit swap = edit;
          swap.kind = Kind::swap;
          swap.start = number;
          swap.end = number;
          swap.label = std::to_string(number) + (edit.regex ? "~/" : "~");
          file.edits.push_back(swap);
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
