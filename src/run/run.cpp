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
static void loadWrite(const FileEdits& file, const Seen* seen, Document& document, Record& record, std::string& error) {
  if (load(file.path, document)) {
    record = loadRecord(seen, document);
  } else if (!create(file.path, document)) {
    error = file.path + ": cannot write there";
    return;
  }

  bool read = !document.created && std::all_of(record.lines.begin(), record.lines.end(), [](uint64_t line) { return line & seenBit; });

  if (!document.created && !seen) {
    error = file.path + ": writing over a file needs your key, which a read or find prints";
  } else if (!document.created && !read && !document.lines.empty()) {
    error = file.path + ": read all of it in an earlier call before writing over it";
  }

  document.lines = file.body;
  document.finalNewline = true;
  record.lines.clear();

  for (const std::string& line : file.body) {
    record.lines.push_back(lineHash(line) | markBits);
  }
}

// Whether the key's holder, or the lack of one, allows what the spec asks for.
static bool checkHolder(const Spec& spec, const Held* holder, std::string& error) {
  if (spec.again && !holder) {
    error = "@@ again needs your key";
    return false;
  }

  if (spec.again && holder->pending.empty()) {
    error = "@@ again has no held edits: it follows a refused call under your key";
    return false;
  }

  if (holder || !spec.queries.empty()) return true;

  for (const FileEdits& file : spec.files) {
    for (const Edit& edit : file.edits) {
      bool leansOnRecord = std::holds_alternative<Replace>(edit.kind) || edit.needsEarlierRead();

      if (!leansOnRecord) continue;

      error = file.path + ": " + edit.label + " needs your key, which a read or find prints";
      return false;
    }
  }

  return true;
}

// Puts the call's own edits after the held ones, with their headers numbered on from the last of theirs.
static std::vector<FileEdits> gatherEntries(std::vector<FileEdits> held, std::vector<FileEdits> own) {
  size_t raise = 0;

  for (const FileEdits& file : held) {
    raise = std::max(raise, file.header);

    for (const Edit& edit : file.edits) {
      raise = std::max(raise, edit.header);
    }
  }

  for (FileEdits& file : own) {
    if (file.write) file.header += raise;

    for (Edit& edit : file.edits) {
      edit.header += raise;
    }

    held.push_back(std::move(file));
  }

  return held;
}

// The stored lines of each file a write or an unguarded number can use.
static Seen storedLines(const std::vector<FileEdits>& entries, const Seen& seen) {
  Seen result;

  for (const FileEdits& file : entries) {
    if (!file.write && std::none_of(file.edits.begin(), file.edits.end(), [](const Edit& edit) { return edit.needsEarlierRead(); })) continue;

    std::error_code failure;
    auto stored = seen.find(std::filesystem::canonical(file.path, failure).string());

    if (stored != seen.end()) result.try_emplace(stored->first, stored->second);
  }

  return result;
}

// A % :~ that succeeds prints nothing else, so this line is what tells the caller which find it took.
static void printRecalled(const Held& recalled, std::ostream& output) {
  size_t lines = 0;

  for (const Found& hit : recalled.found) {
    lines += hit.lines.size();
  }

  output << "% is " << recalled.find << ": ";

  if (!recalled.listing) output << lines << (lines == 1 ? " line in " : " lines in ");

  output << recalled.found.size() << (recalled.found.size() == 1 ? " file\n" : " files\n");
}

// Runs the call's reads and finds and keeps its last find under the key. A find that failed matched less than its place holds,
// so it is kept only to refuse the next %.
static bool runAndKeep(const std::vector<Query>& queries, Held& holder, std::vector<std::vector<Found>>& found, std::ostream& output) {
  std::vector<bool> passed;
  bool succeeded = runQueries(queries, holder.seen, output, found, passed);

  for (size_t index = 0; index < queries.size(); index++) {
    const Find* find = std::get_if<Find>(&queries[index]);
    const Listing* listing = std::get_if<Listing>(&queries[index]);

    if (!find && !listing) continue;

    holder.found = found[index];
    holder.listing = listing != nullptr;
    holder.state = passed[index] ? Remembered::held : Remembered::failed;

    if (listing) holder.find = "find in " + listing->place;

    if (find) holder.find = std::string(find->regex ? "find/" : "find") + " \"" + find->text + "\" in " + find->place;
  }

  return succeeded;
}

// The files one call edits. files, sent, documents, records, reports and written hold one entry for each, at the same index.
// validate gives swaps their places and sorts the edits, so sent is files copied before it runs, which is what a refused call holds.
struct Batch {
  std::vector<FileEdits> files;
  std::vector<FileEdits> sent;
  std::vector<Document> documents;
  std::vector<Record> records;
  std::vector<std::string> reports;
  std::vector<std::vector<Written>> written;
  std::vector<std::string> errors;
  std::vector<size_t> refused;
};

static void refuseFile(Batch& batch, const FileEdits& file, const std::string& message) {
  batch.errors.push_back(message);

  if (file.write) batch.refused.push_back(file.header);

  for (const Edit& edit : file.edits) {
    batch.refused.push_back(edit.header);
  }
}

// Loads every file and checks its edits against it. seen is what the key has read by now. beforeWrite and beforeQueries are what it had read
// before this call, the first for a write and null for a call without a key, the second for an unguarded number and null for a call without queries.
static void loadFiles(Batch& batch, const Seen* seen, const Seen* beforeWrite, const Seen* beforeQueries) {
  std::unordered_map<std::string, std::string> names;
  batch.documents.resize(batch.files.size());
  batch.records.resize(batch.files.size());

  for (size_t index = 0; index < batch.files.size(); index++) {
    FileEdits& file = batch.files[index];
    Document& document = batch.documents[index];
    std::string error;

    if (file.write) {
      loadWrite(file, beforeWrite, document, batch.records[index], error);
    } else if (!load(file.path, document)) {
      error = file.path + ": cannot read";
    }

    if (!error.empty()) refuseFile(batch, file, error);

    if (document.path.empty()) continue;

    // Hard links give one file two paths, so a file is known by its device and inode, and one not made yet by its path.
    std::string identity = document.created ? document.path : std::to_string(document.device) + ":" + std::to_string(document.inode);
    auto [twin, first] = names.emplace(identity, file.path);

    if (!first) {
      refuseFile(batch, file, file.path + " names the same file as " + twin->second);
      continue;
    }

    if (file.write) continue;

    batch.records[index] = loadRecord(seen, document);
    validate(file, document, batch.records[index], beforeQueries, batch.errors, batch.refused);

    // A later read can grant permission to edit the same numbers over different text. Keep the original hashes for @@ again.
    for (Edit& edit : batch.sent[index].edits) {
      const SwapLine* swap = std::get_if<SwapLine>(&edit.kind);

      if (edit.firstLine() == 0 || edit.end > document.lines.size() || (swap && swap->foundHash) || !edit.heldHashes.empty()) continue;

      for (size_t number = edit.firstLine(); number <= edit.end; number++) {
        edit.heldHashes.push_back(batch.records[index].lines[number - 1] & ~markBits);
      }
    }
  }
}

// A file this call makes can't also be the folder of another one it makes.
static void checkFolders(Batch& batch) {
  const std::vector<Document>& documents = batch.documents;

  for (size_t index = 0; index < documents.size(); index++) {
    if (!documents[index].created) continue;

    for (size_t other = 0; other < documents.size(); other++) {
      if (!documents[other].created || !documents[other].path.starts_with(documents[index].path + "/")) continue;

      refuseFile(batch, batch.files[index], batch.files[index].path + " is also the folder of " + batch.files[other].path);
      break;
    }
  }
}

static void applyEdits(Batch& batch) {
  batch.reports.resize(batch.files.size());
  batch.written.resize(batch.files.size());

  for (size_t index = 0; index < batch.files.size(); index++) {
    if (!batch.files[index].write) batch.reports[index] = apply(batch.files[index], batch.documents[index], batch.records[index], batch.written[index], batch.errors, batch.refused);
  }
}

// Prints what the call did to each file and stores the file's record under the key.
static void reportEdits(Batch& batch, Held* holder, std::ostream& output) {
  size_t budget = printLimit;
  size_t hidden = 0;

  for (size_t index = 0; index < batch.files.size(); index++) {
    const FileEdits& file = batch.files[index];
    const std::string& path = batch.documents[index].path;
    const std::string& report = batch.reports[index];
    const std::vector<Written>& written = batch.written[index];

    // Writing to a file the key's find matched uses that find up, since its line numbers and hashes may no longer hold.
    bool matched = holder && std::any_of(holder->found.begin(), holder->found.end(), [&](const Found& hit) { return hit.resolved == path; });

    if (matched && holder->state == Remembered::held) holder->state = Remembered::used;

    if (!report.empty()) output << file.path << ": " << report << "\n";

    if (report.empty() && !written.empty()) output << file.path << ":\n";

    for (const Edit& edit : file.edits) {
      const PlacedBlock* placed = std::get_if<PlacedBlock>(&edit.kind);

      if (!placed) continue;

      for (const std::string& note : placed->notes) {
        output << note << "\n";
      }
    }

    // The seams mark the lines they print as read, so the record is stored after them.
    hidden += printSeams(batch.documents[index], batch.records[index], written, budget, output);

    if (holder) holder->seen[path] = std::move(batch.records[index].lines);
  }

  if (hidden > 0) output << "... " << hidden << (hidden == 1 ? " more edit not shown\n" : " more edits not shown\n");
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

  if (!readSpec(input, spec, error) || !checkHolder(spec, holder, error)) return fail({error}, output);

  bool recalls = std::any_of(spec.files.begin(), spec.files.end(), [](const FileEdits& file) { return file.remembered; });
  bool finds = std::any_of(spec.queries.begin(), spec.queries.end(), [](const Query& query) { return !std::holds_alternative<Read>(query); });

  // A call with edits of its own drops what was held, but only once its edits are checked or made: one that fails before then,
  // on a read or a lock, leaves them held.
  std::vector<FileEdits> entries = gatherEntries(spec.again ? holder->pending : std::vector<FileEdits>(), std::move(spec.files));

  // Queries add to the key's record. Keep the old lines only for files a write or unguarded number can use.
  Seen earlier = holder && !spec.queries.empty() ? storedLines(entries, holder->seen) : Seen();
  const Seen* prior = spec.queries.empty() && holder ? &holder->seen : &earlier;

  // % with no find before it stands for the key's find from before this call. The call's own finds replace that one, so then it is copied first.
  const Held* recalled = holder;
  Held copied;

  if (holder && recalls && finds) {
    copied.found = holder->found;
    copied.find = holder->find;
    copied.listing = holder->listing;
    copied.state = holder->state;
    recalled = &copied;
  }

  if (recalls && recalled && recalled->state == Remembered::held) printRecalled(*recalled, output);

  if (!holder && !spec.queries.empty()) {
    std::string minted = mintKey(keys);
    holder = &keys[minted];
    output << "key " << minted << "\n";
  }

  std::vector<std::vector<Found>> found;

  if (!spec.queries.empty() && !runAndKeep(spec.queries, *holder, found, output)) {
    if (!entries.empty()) output << "nothing edited, since a read or find failed\n";

    return false;
  }

  Batch batch;

  if (!expandFound(entries, found, recalled, batch.files, error)) return fail({error}, output);

  batch.sent = batch.files;
  std::vector<std::string> paths;
  FolderLocks locks;

  for (const FileEdits& file : batch.files) {
    paths.push_back(file.path);
  }

  if (!lockFolders(paths, locks, error)) return fail({error}, output);

  loadFiles(batch, holder ? &holder->seen : nullptr, key.empty() ? nullptr : prior, spec.queries.empty() ? nullptr : prior);
  checkFolders(batch);

  if (batch.errors.empty()) applyEdits(batch);

  if (!batch.errors.empty()) return refuse(batch.errors, batch.refused, std::move(batch.sent), holder, keys, output);

  if (!commit(batch.documents, error)) return fail({error}, output);

  if (holder && !entries.empty()) holder->pending.clear();

  reportEdits(batch, holder, output);
  return true;
}
