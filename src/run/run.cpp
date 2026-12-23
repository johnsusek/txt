#include "run/run.hpp"

#include "document/document.hpp"
#include "edit/edit.hpp"
#include "query/query.hpp"
#include "spec/spec.hpp"

#include <algorithm>
#include <sstream>
#include <unordered_map>

static bool fail(const std::vector<std::string>& errors, std::ostream& output) {
  for (const std::string& message : errors) {
    output << message << "\n";
  }

  return false;
}

// A write replaces the whole text, so over an existing file it needs every line read under the key first, as an edit of all of them would.
// No guard stands behind that, so seen is what the key had read before this call, and a read in the same spec does not count.
static void loadWrite(const FileEdits& file, const Seen* seen, Document& document, Record& record, std::vector<std::string>& errors) {
  if (load(file.path, document)) {
    record = loadRecord(seen, document);
  } else if (!create(file.path, document)) {
    errors.push_back(file.path + ": cannot write there");
    return;
  }

  bool read = !document.created && std::all_of(record.lines.begin(), record.lines.end(), [](uint64_t line) { return line & seenBit; });

  if (!document.created && !seen) {
    errors.push_back(file.path + ": writing over a file needs your key, which a read or find prints");
  } else if (!document.created && !read && !document.lines.empty()) {
    errors.push_back(file.path + ": read all of it in an earlier call before writing over it");
  }

  document.lines = file.body;
  document.finalNewline = true;
  record.lines.clear();

  for (const std::string& line : file.body) {
    record.lines.push_back(lineHash(line) | markBits);
  }
}

bool runSpec(const std::string& text, const std::string& key, Keys& keys, std::ostream& output) {
  Held* holder = nullptr;
  std::string error;

  if (!key.empty()) {
    auto held = keys.find(key);

    if (held == keys.end()) return fail({"unknown key " + key + ": a read or find without a key prints a new one"}, output);

    holder = &held->second;
  }

  Spec spec;
  std::istringstream input(text);

  if (!readSpec(input, spec, error)) return fail({error}, output);

  for (const FileEdits& file : spec.files) {
    for (const Edit& edit : file.edits) {
      bool leansOnRecord = edit.kind == Kind::replace || (edit.kind == Kind::insert && !edit.guarded && edit.end > 0);

      if (holder || !spec.queries.empty() || !leansOnRecord) continue;

      return fail({file.path + ": " + edit.label + " needs your key, which a read or find prints"}, output);
    }
  }

  bool writes = std::any_of(spec.files.begin(), spec.files.end(), [](const FileEdits& file) { return file.write; });
  Seen earlier;

  if (holder && writes) earlier = holder->seen;

  // % with no find before it stands for the key's find from before this call, which this call's own finds then replace.
  bool recalls = std::any_of(spec.files.begin(), spec.files.end(), [](const FileEdits& file) { return file.remembered; });
  Held recalled;

  if (holder && recalls) {
    recalled.found = holder->found;
    recalled.find = holder->find;
    recalled.listing = holder->listing;
    recalled.state = holder->state;
  }

  // A % :~ that succeeds prints nothing else, so this line is what tells the caller which find it took.
  if (recalls && recalled.state == Remembered::held) {
    size_t lines = 0;

    for (const Found& hit : recalled.found) {
      lines += hit.lines.size();
    }

    output << "% is " << recalled.find << ": ";

    if (!recalled.listing) output << lines << (lines == 1 ? " line in " : " lines in ");

    output << recalled.found.size() << (recalled.found.size() == 1 ? " file\n" : " files\n");
  }

  if (!holder && !spec.queries.empty()) {
    std::string minted = mintKey(keys);
    holder = &keys[minted];
    output << "key " << minted << "\n";
  }

  std::vector<std::vector<Found>> found;

  if (!spec.queries.empty() && !runQueries(spec.queries, holder->seen, output, found)) {
    if (!spec.files.empty()) output << "nothing edited, since a read or find failed\n";

    return false;
  }

  for (size_t index = 0; index < spec.queries.size(); index++) {
    const Query& query = spec.queries[index];

    if (!query.find) continue;

    holder->found = found[index];
    holder->find = "find in " + query.place;
    holder->listing = query.listing;
    holder->state = Remembered::held;

    if (!query.listing) holder->find = std::string(query.regex ? "find/" : "find") + " \"" + query.text + "\" in " + query.place;
  }

  std::vector<FileEdits> files;

  if (!expandFound(spec.files, found, holder ? &recalled : nullptr, files, error)) return fail({error}, output);

  std::vector<Document> documents(files.size());
  std::vector<Record> records(files.size());
  std::vector<std::string> reports(files.size());
  std::vector<std::string> errors;
  std::vector<std::string> paths;
  std::unordered_map<std::string, std::string> names;
  FolderLocks locks;

  for (const FileEdits& file : files) {
    paths.push_back(file.path);
  }

  if (!lockFolders(paths, locks, error)) return fail({error}, output);

  for (size_t index = 0; index < files.size(); index++) {
    Document& document = documents[index];

    if (files[index].write) {
      loadWrite(files[index], key.empty() ? nullptr : &earlier, document, records[index], errors);
    } else if (!load(files[index].path, document)) {
      errors.push_back(files[index].path + ": cannot read");
      continue;
    }

    if (document.path.empty()) continue;

    // Hard links give one file two paths, so a file is known by its device and inode, and one not made yet by its path.
    std::string identity = document.created ? document.path : std::to_string(document.device) + ":" + std::to_string(document.inode);
    auto [twin, first] = names.emplace(identity, files[index].path);

    if (!first) {
      errors.push_back(files[index].path + " names the same file as " + twin->second);
      continue;
    }

    if (files[index].write) continue;

    records[index] = loadRecord(holder ? &holder->seen : nullptr, document);
    validate(files[index], document, records[index], errors);
  }

  if (!errors.empty()) return fail(errors, output);

  for (size_t index = 0; index < files.size(); index++) {
    if (!files[index].write) reports[index] = apply(files[index], documents[index], records[index], errors);
  }

  if (!errors.empty()) return fail(errors, output);

  error = commit(documents);

  if (!error.empty()) return fail({error}, output);

  for (size_t index = 0; index < files.size(); index++) {
    const std::string& path = documents[index].path;

    if (holder) holder->seen[path] = records[index].lines;

    // Writing to a file the key's find matched uses that find up, since its line numbers and hashes may no longer hold.
    bool matched = holder && std::any_of(holder->found.begin(), holder->found.end(), [&](const Found& hit) { return hit.resolved == path; });

    if (matched && holder->state == Remembered::held) holder->state = Remembered::used;

    if (!reports[index].empty()) output << files[index].path << ": " << reports[index] << "\n";

    for (const Edit& edit : files[index].edits) {
      for (const std::string& note : edit.notes) {
        output << note << "\n";
      }
    }
  }

  return true;
}
