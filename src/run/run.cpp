#include "run/run.hpp"

#include "document/document.hpp"
#include "edit/edit.hpp"
#include "query/query.hpp"
#include "spec/spec.hpp"

#include <algorithm>
#include <filesystem>
#include <set>
#include <sstream>
#include <unordered_map>

static bool fail(const std::vector<std::string>& errors, std::ostream& output) {
  for (const std::string& message : errors) {
    output << message << "\n";
  }

  return false;
}

// Prints why a call was refused and holds the edits of it that passed under the key, minting one for a call without,
// so the next call can send "@@ again" and only the refused edits. A % header is one edit, so a refusal anywhere drops all it made.
static bool refuse(const std::vector<std::string>& errors, const std::vector<size_t>& refused, std::vector<FileEdits> files, Held* holder, Keys& keys, std::ostream& output) {
  std::set<size_t> headers;
  std::set<size_t> kept;
  auto dropped = [&](size_t header) { return std::find(refused.begin(), refused.end(), header) != refused.end(); };

  fail(errors, output);

  if (holder) holder->pending.clear();

  for (FileEdits& file : files) {
    for (const Edit& edit : file.edits) {
      headers.insert(edit.header);
    }

    if (file.write) headers.insert(file.header);

    std::erase_if(file.edits, [&](const Edit& edit) { return dropped(edit.header); });

    if (file.write && dropped(file.header)) {
      file.write = false;
      file.body.clear();
    }

    for (const Edit& edit : file.edits) {
      kept.insert(edit.header);
    }

    if (file.write) kept.insert(file.header);
  }

  std::erase_if(files, [](const FileEdits& file) { return file.edits.empty() && !file.write; });

  if (files.empty() || refused.empty()) return false;

  std::string named;

  if (!holder) {
    std::string minted = mintKey(keys);
    holder = &keys[minted];
    named = " under key " + minted;
  }

  holder->pending = std::move(files);
  output << "nothing edited; " << kept.size() << " of " << headers.size() << " edits passed and are held" << named << ": send \"@@ again\", then only the refused ones, corrected\n";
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
    holder->used = std::chrono::steady_clock::now();
  }

  Spec spec;
  std::istringstream input(text);

  if (!readSpec(input, spec, error)) return fail({error}, output);

  if (spec.again && !holder) return fail({"@@ again needs your key"}, output);

  if (spec.again && holder->pending.empty()) return fail({"@@ again has no held edits: it follows a refused call under your key"}, output);

  for (const FileEdits& file : spec.files) {
    for (const Edit& edit : file.edits) {
      bool leansOnRecord = edit.kind == Kind::replace || edit.needsEarlierRead();

      if (holder || !spec.queries.empty() || !leansOnRecord) continue;

      return fail({file.path + ": " + edit.label + " needs your key, which a read or find prints"}, output);
    }
  }

  // Held edits go first, and the call's own headers are numbered on from the last of theirs. A call with edits of its own drops what was held,
  // but only once its edits are checked or made: one that fails before then, on a read or a lock, leaves them held.
  std::vector<FileEdits> entries;
  size_t raise = 0;

  if (spec.again) entries = holder->pending;

  for (const FileEdits& file : entries) {
    raise = std::max(raise, file.header);

    for (const Edit& edit : file.edits) {
      raise = std::max(raise, edit.header);
    }
  }

  bool recalls = std::any_of(spec.files.begin(), spec.files.end(), [](const FileEdits& file) { return file.remembered; });

  for (FileEdits& file : spec.files) {
    if (file.write) file.header += raise;

    for (Edit& edit : file.edits) {
      edit.header += raise;
    }

    entries.push_back(std::move(file));
  }

  // Queries add to the key's record. Keep the old lines only for files a write or unguarded number can use.
  Seen earlier;

  for (const FileEdits& file : entries) {
    if (!holder || spec.queries.empty()) break;

    if (!file.write && std::none_of(file.edits.begin(), file.edits.end(), [](const Edit& edit) { return edit.needsEarlierRead(); })) continue;

    std::error_code failure;
    auto stored = holder->seen.find(std::filesystem::canonical(file.path, failure).string());

    if (stored != holder->seen.end()) earlier.try_emplace(stored->first, stored->second);
  }

  const Seen* prior = spec.queries.empty() && holder ? &holder->seen : &earlier;

  // % with no find before it stands for the key's find from before this call. The call's own finds replace that one, so then it is copied first.
  bool finds = std::any_of(spec.queries.begin(), spec.queries.end(), [](const Query& query) { return query.find; });
  const Held* recalled = holder;
  Held copied;

  if (holder && recalls && finds) {
    copied.found = holder->found;
    copied.find = holder->find;
    copied.listing = holder->listing;
    copied.state = holder->state;
    recalled = &copied;
  }

  // A % :~ that succeeds prints nothing else, so this line is what tells the caller which find it took.
  if (recalls && recalled && recalled->state == Remembered::held) {
    size_t lines = 0;

    for (const Found& hit : recalled->found) {
      lines += hit.lines.size();
    }

    output << "% is " << recalled->find << ": ";

    if (!recalled->listing) output << lines << (lines == 1 ? " line in " : " lines in ");

    output << recalled->found.size() << (recalled->found.size() == 1 ? " file\n" : " files\n");
  }

  if (!holder && !spec.queries.empty()) {
    std::string minted = mintKey(keys);
    holder = &keys[minted];
    output << "key " << minted << "\n";
  }

  std::vector<std::vector<Found>> found;
  std::vector<bool> passed;
  bool queried = spec.queries.empty() || runQueries(spec.queries, holder->seen, output, found, passed);

  // A find that failed matched less than its place holds, so it is kept as the key's last find only to refuse the next %.
  for (size_t index = 0; index < spec.queries.size(); index++) {
    const Query& query = spec.queries[index];

    if (!query.find) continue;

    holder->found = found[index];
    holder->find = "find in " + query.place;
    holder->listing = query.listing;
    holder->state = passed[index] ? Remembered::held : Remembered::failed;

    if (!query.listing) holder->find = std::string(query.regex ? "find/" : "find") + " \"" + query.text + "\" in " + query.place;
  }

  if (!queried) {
    if (!entries.empty()) output << "nothing edited, since a read or find failed\n";

    return false;
  }

  std::vector<FileEdits> files;

  if (!expandFound(entries, found, recalled, files, error)) return fail({error}, output);

  // validate turns swaps into replaces and sorts the edits, so what a refused call holds is copied before it runs.
  std::vector<FileEdits> sent = files;
  std::vector<Document> documents(files.size());
  std::vector<Record> records(files.size());
  std::vector<std::string> reports(files.size());
  std::vector<std::vector<Written>> written(files.size());
  std::vector<std::string> errors;
  std::vector<size_t> refused;
  std::vector<std::string> paths;
  std::unordered_map<std::string, std::string> names;
  FolderLocks locks;

  auto refuseFile = [&](const FileEdits& file) {
    if (file.write) refused.push_back(file.header);

    for (const Edit& edit : file.edits) {
      refused.push_back(edit.header);
    }
  };

  for (const FileEdits& file : files) {
    paths.push_back(file.path);
  }

  if (!lockFolders(paths, locks, error)) return fail({error}, output);

  for (size_t index = 0; index < files.size(); index++) {
    Document& document = documents[index];
    size_t before = errors.size();

    if (files[index].write) {
      loadWrite(files[index], key.empty() ? nullptr : prior, document, records[index], errors);
    } else if (!load(files[index].path, document)) {
      errors.push_back(files[index].path + ": cannot read");
    }

    if (errors.size() > before) refuseFile(files[index]);

    if (document.path.empty()) continue;

    // Hard links give one file two paths, so a file is known by its device and inode, and one not made yet by its path.
    std::string identity = document.created ? document.path : std::to_string(document.device) + ":" + std::to_string(document.inode);
    auto [twin, first] = names.emplace(identity, files[index].path);

    if (!first) {
      errors.push_back(files[index].path + " names the same file as " + twin->second);
      refuseFile(files[index]);
      continue;
    }

    if (files[index].write) continue;

    records[index] = loadRecord(holder ? &holder->seen : nullptr, document);
    validate(files[index], document, records[index], spec.queries.empty() ? nullptr : prior, errors, refused);

    // A later read can grant permission to edit the same numbers over different text. Keep the original hashes for @@ again.
    for (Edit& edit : sent[index].edits) {
      if (edit.kind != Kind::replace && edit.kind != Kind::insert && edit.kind != Kind::swap) continue;

      if (edit.firstLine() == 0 || edit.end > document.lines.size() || edit.foundHash || !edit.heldHashes.empty()) continue;

      for (size_t number = edit.firstLine(); number <= edit.end; number++) {
        edit.heldHashes.push_back(records[index].lines[number - 1] & ~markBits);
      }
    }
  }

  // A file this call makes can't also be the folder of another one it makes.
  for (size_t index = 0; index < files.size(); index++) {
    if (!documents[index].created) continue;

    for (size_t other = 0; other < files.size(); other++) {
      if (!documents[other].created || !documents[other].path.starts_with(documents[index].path + "/")) continue;

      errors.push_back(files[index].path + " is also the folder of " + files[other].path);
      refuseFile(files[index]);
      break;
    }
  }

  if (!errors.empty()) return refuse(errors, refused, std::move(sent), holder, keys, output);

  for (size_t index = 0; index < files.size(); index++) {
    if (!files[index].write) reports[index] = apply(files[index], documents[index], records[index], written[index], errors, refused);
  }

  if (!errors.empty()) return refuse(errors, refused, std::move(sent), holder, keys, output);

  error = commit(documents);

  if (!error.empty()) return fail({error}, output);

  if (holder && !entries.empty()) holder->pending.clear();

  size_t budget = printLimit;
  size_t hidden = 0;

  for (size_t index = 0; index < files.size(); index++) {
    const std::string& path = documents[index].path;

    // Writing to a file the key's find matched uses that find up, since its line numbers and hashes may no longer hold.
    bool matched = holder && std::any_of(holder->found.begin(), holder->found.end(), [&](const Found& hit) { return hit.resolved == path; });

    if (matched && holder->state == Remembered::held) holder->state = Remembered::used;

    if (!reports[index].empty()) output << files[index].path << ": " << reports[index] << "\n";

    if (reports[index].empty() && !written[index].empty()) output << files[index].path << ":\n";

    for (const Edit& edit : files[index].edits) {
      for (const std::string& note : edit.notes) {
        output << note << "\n";
      }
    }

    // The seams mark the lines they print as read, so the record is stored after them.
    hidden += printSeams(documents[index], records[index], written[index], budget, output);

    if (holder) holder->seen[path] = std::move(records[index].lines);
  }

  if (hidden > 0) output << "... " << hidden << (hidden == 1 ? " more edit not shown\n" : " more edits not shown\n");

  return true;
}
