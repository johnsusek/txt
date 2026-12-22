#include "document/document.hpp"
#include "edit/edit.hpp"
#include "filter/filter.hpp"
#include "query/query.hpp"
#include "seen/seen.hpp"
#include "spec/spec.hpp"

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <sstream>

static int fail(const std::vector<std::string>& errors, int code) {
  for (const std::string& message : errors) {
    std::cerr << message << "\n";
  }

  return code;
}

static bool sameFile(const Document& one, const Document& other) {
  std::error_code failure;
  return one.path == other.path || std::filesystem::equivalent(one.path, other.path, failure);
}

// A write replaces the whole text, so over an existing file it needs every line read under the key first, as an edit of all of them would.
static void loadWrite(const FileEdits& file, const std::string& key, const std::string& directory, Document& document, Record& record, std::vector<std::string>& errors) {
  if (load(file.path, document)) {
    record = loadRecord(directory, document);
  } else if (!create(file.path, document)) {
    errors.push_back(file.path + ": cannot write there");
    return;
  }

  bool read = !document.created && std::all_of(record.lines.begin(), record.lines.end(), [](uint64_t line) { return line & seenBit; });

  if (!document.created && key.empty()) {
    errors.push_back(file.path + ": writing over a file needs your key, which a read or find prints");
  } else if (!document.created && !read && !document.lines.empty()) {
    errors.push_back(file.path + ": read all of it before writing over it");
  }

  document.lines = file.body;
  document.finalNewline = true;
  record.lines.clear();

  for (const std::string& line : file.body) {
    record.lines.push_back(lineHash(line) | seenBit);
  }
}

int main(int argc, char** argv) {
  std::vector<std::string> arguments(argv + 1, argv + argc);
  std::string key;
  std::string directory;
  std::string error;

  if (!arguments.empty() && isKey(arguments[0])) {
    key = arguments[0];
    arguments.erase(arguments.begin());

    if (!keyDirectory(key, directory, error)) return fail({error}, 2);
  }

  if (arguments.size() > 1) return fail({usage}, 2);

  bool given = arguments.size() == 1;

  if (given && arguments[0].rfind("@@", 0) != 0) {
    if (!key.empty()) return fail({"a filter takes no key"}, 2);

    if (!runFilter(arguments[0], std::cin, error)) return fail({error}, 2);

    return 0;
  }

  Spec spec;
  std::istringstream text(given ? arguments[0] : "");

  if (!readSpec(given ? static_cast<std::istream&>(text) : std::cin, spec, error)) return fail({error}, 2);

  for (const FileEdits& file : spec.files) {
    for (const Edit& edit : file.edits) {
      if (!key.empty() || !spec.queries.empty() || edit.kind != Kind::replace) continue;

      return fail({file.path + ": " + edit.label + " needs your key, which a read or find prints"}, 2);
    }
  }

  if (key.empty() && !spec.queries.empty()) {
    if (!mintKey(key, directory, error)) return fail({error}, 2);

    std::cout << "key " << key << "\n";
  }

  std::vector<std::vector<Found>> found;

  if (!runQueries(spec.queries, directory, found)) {
    if (!spec.files.empty()) std::cerr << "nothing edited, since a read or find failed\n";

    return 1;
  }

  std::vector<FileEdits> files;

  if (!expandFound(spec.files, found, files, error)) return fail({error}, 1);

  std::vector<Document> documents(files.size());
  std::vector<Record> records(files.size());
  std::vector<std::string> reports(files.size());
  std::vector<std::string> errors;
  std::vector<std::string> paths;

  for (const FileEdits& file : files) {
    paths.push_back(file.path);
  }

  if (!lockFolders(paths, error)) return fail({error}, 2);

  for (size_t index = 0; index < files.size(); index++) {
    Document& document = documents[index];

    if (files[index].write) {
      loadWrite(files[index], key, directory, document, records[index], errors);
    } else if (!load(files[index].path, document)) {
      errors.push_back(files[index].path + ": cannot read");
      continue;
    }

    // Hard links give one file two paths, so an earlier file is matched by what it is on disk and not by its path.
    auto twin = std::find_if(documents.begin(), documents.begin() + index, [&](const Document& other) { return !other.path.empty() && sameFile(other, document); });

    if (twin != documents.begin() + index) {
      errors.push_back(files[index].path + " names the same file as " + twin->name);
      continue;
    }

    if (files[index].write) continue;

    records[index] = loadRecord(directory, document);
    validate(files[index], document, records[index], errors);
  }

  if (!errors.empty()) return fail(errors, 1);

  for (size_t index = 0; index < files.size(); index++) {
    if (!files[index].write) reports[index] = apply(files[index], documents[index], records[index], errors);
  }

  if (!errors.empty()) return fail(errors, 1);

  error = commit(documents);

  if (!error.empty()) return fail({error}, 2);

  for (size_t index = 0; index < files.size(); index++) {
    if (!key.empty() && !saveRecord(directory, documents[index].path, records[index].lines)) std::cerr << files[index].path << ": changed, but its record of read lines was not saved\n";

    if (!reports[index].empty()) std::cout << files[index].path << ": " << reports[index] << "\n";
  }

  return 0;
}
