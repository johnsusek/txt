#include "query/query.hpp"

#include <algorithm>
#include <atomic>
#include <ostream>
#include <string_view>

static bool runRead(const Read& read, bool headed, Seen& seen, std::ostream& output) {
  Document document;

  if (!load(read.path, document)) {
    output << read.path << ": cannot read\n";
    return false;
  }

  size_t count = document.lines.size();
  Record record = loadRecord(&seen, document);
  std::vector<Range> ranges = read.ranges;
  bool succeeded = true;
  size_t last = 0;

  if (ranges.empty() && count > 0) ranges.push_back({1, count});

  if (headed) output << "== " << read.path << "\n";

  for (const Range& range : ranges) {
    if (range.first > count) {
      output << read.path << ": " << range.first << " is past the last line, " << count << "\n";
      succeeded = false;
      break;
    }

    // An outline prints once every range has passed, since its two depths are picked across all of them.
    if (read.outline) continue;

    for (size_t number = range.first; number <= std::min(range.second, count); number++) {
      output << number << "\t" << document.lines[number - 1] << "\n";
      record.lines[number - 1] |= markBits;
      last = std::max(last, number);
    }
  }

  if (read.outline && succeeded) {
    std::vector<size_t> numbers = outline(document, ranges);

    if (numbers.empty()) output << read.path << ": nothing to outline\n";

    for (size_t index = 0; index < std::min(numbers.size(), printLimit); index++) {
      printLine(output, document, numbers[index], record);
    }

    if (numbers.size() > printLimit) output << "... " << numbers.size() - printLimit << " more from line " << numbers[printLimit] << "\n";
  }

  if (succeeded && last < count) output << count << " lines\n";

  seen[document.path] = std::move(record.lines);
  return succeeded;
}

// Finds the matching lines in the file's whole text, jumping from one place that holds the longest run of text a match needs to the next,
// so a file is split into lines only if it prints. Each line is cut as splitLines would cut it, so its hash is the one a load gives.
static void matchText(const Find& find, const Document& document, Found& hits) {
  std::string_view text = document.original;
  const std::vector<std::string>& runs = find.pattern.runs;
  std::string lead = !find.regex ? find.text : runs.empty() ? "" : *std::max_element(runs.begin(), runs.end(), [](const std::string& left, const std::string& right) { return left.size() < right.size(); });
  size_t start = document.bom ? byteOrderMark.size() : 0;
  size_t number = 1;

  while (start < text.size()) {
    size_t hit = text.find(lead, start);

    if (hit == std::string_view::npos) return;

    std::string_view skipped = text.substr(start, hit - start);
    size_t lastBreak = skipped.rfind('\n');
    size_t begin = lastBreak == std::string_view::npos ? start : start + lastBreak + 1;
    size_t stop = std::min(text.find('\n', hit), text.size());
    std::string_view line = text.substr(begin, stop - begin);
    number += std::count(skipped.begin(), skipped.end(), '\n');

    if (document.carriageReturns && stop < text.size()) line.remove_suffix(1);

    bool matched = !find.regex;

    try {
      matched = matched || regexSearch(find.pattern, line);
    } catch (const RegexFailure& failure) {
      throw RegexFailure(failure.what() + std::string(" on line ") + std::to_string(number));
    }

    if (matched) {
      hits.lines.push_back(number);
      hits.hashes.push_back(lineHash(line));
    }

    start = stop + 1;
    number++;
  }
}

// What a worker thread made of one file of a listing.
struct Listed {
  bool read = false;
  bool binary = false;
  size_t count = 0;
};

// Expands a place into its files, in name order, or prints why it can't.
static bool placeFiles(const std::string& place, std::vector<PlaceFile>& files, std::ostream& output) {
  std::string error;

  if (!expandPlace(place, files, error)) {
    output << error << "\n";
    return false;
  }

  std::sort(files.begin(), files.end(), [](const PlaceFile& left, const PlaceFile& right) { return left.name < right.name; });
  return true;
}

// Lists the files of a place with their line counts. A binary file is listed but left out of found, and files past the limit are found but not printed.
static bool runListing(const Listing& listing, std::ostream& output, std::vector<Found>& found) {
  std::vector<PlaceFile> files;
  bool succeeded = true;
  size_t listed = 0;

  if (!placeFiles(listing.place, files, output)) return false;

  if (files.empty()) output << listing.place << " has no files\n";

  std::vector<Listed> slots(files.size());

  auto measure = [&](size_t index) -> size_t {
    Document document;
    Listed& slot = slots[index];
    slot.read = loadText(files[index].name, files[index].resolved, document);
    slot.binary = document.binary;
    slot.count = std::count(document.original.begin(), document.original.end(), '\n') + (document.finalNewline ? 0 : 1);
    return 0;
  };

  auto list = [&](size_t index) {
    const auto& [file, resolved] = files[index];
    const Listed& slot = slots[index];

    if (!slot.read) {
      output << file << ": cannot read\n";
      succeeded = false;
      return true;
    }

    bool printed = listed < printLimit;
    listed++;

    if (printed && slot.binary) output << "== " << file << " (binary)\n";

    if (slot.binary) return true;

    if (printed) output << "== " << file << " (" << slot.count << (slot.count == 1 ? " line)\n" : " lines)\n");

    found.push_back({file, {}, {}, resolved, printed});
    return true;
  };

  runOrdered(files.size(), measure, list);

  if (listed > printLimit) output << "... " << listed - printLimit << " more files\n";

  return succeeded;
}

// What a worker thread made of one file of a find: its text, kept only while the find can still print it, and the lines that matched or how the regex failed.
struct Matched {
  Document document;
  Found hits;
  std::string failure;
  bool binary = false;
};

// One find as it runs: what it reads and writes, and its counts so far. The calling thread changes these, and the workers read only find and spent,
// which says the print budget is used up.
struct FindRun {
  const Find& find;
  Seen& seen;
  std::ostream& output;
  std::vector<Found>& found;
  bool succeeded = true;
  size_t printed = 0;
  size_t unprinted = 0;
  size_t unprintedFiles = 0;
  size_t binaries = 0;
  std::atomic<bool> spent = false;
};

static Matched matchFile(const FindRun& run, const PlaceFile& file) {
  Matched slot;
  Document& document = slot.document;

  if (!loadText(file.name, file.resolved, document)) return slot;

  slot.binary = document.binary;

  if (slot.binary) return slot;

  slot.hits = {file.name, {}, {}, document.path};

  try {
    matchText(run.find, document, slot.hits);
  } catch (const RegexFailure& failure) {
    slot.failure = failure.what();
  }

  // Once the print budget is spent a file prints none of its text, so only its matches go to the calling thread.
  if (slot.hits.lines.empty() || run.spent) document.original = std::string();

  return slot;
}

// Prints each match with its context or its block, from where the match before it left off, so no line prints twice.
static void printMatches(FindRun& run, Document& document, Found& hits) {
  Record record;
  size_t shown = 0;
  size_t last = 0;

  // A file past the print budget is not split, and the loop below then prints none of it and only counts its matches.
  if (run.printed < printLimit) splitLines(document);

  for (size_t number : hits.lines) {
    size_t context = run.find.context;
    Range range = {number > context ? number - context : 1, std::min(document.lines.size(), number + context)};

    if (run.find.block && run.printed < printLimit) range = block(document, number);

    for (size_t line = std::max(last + 1, range.first); line <= range.second && run.printed < printLimit; line++) {
      if (last == 0) {
        run.output << "== " << hits.path << "\n";
        record = loadRecord(&run.seen, document);
      }

      printLine(run.output, document, line, record);
      run.printed++;
      last = line;
    }

    if (last >= number) shown++;
  }

  run.unprinted += hits.lines.size() - shown;

  if (shown < hits.lines.size()) run.unprintedFiles++;

  if (last > 0) run.seen[document.path] = std::move(record.lines);

  hits.printed = last > 0;
  run.spent = run.printed >= printLimit;
}

// Says what came of one file and adds its matches to found. False when the regex failed on it, which ends the find.
static bool reportFile(FindRun& run, const std::string& file, Matched slot) {
  if (slot.document.path.empty()) {
    run.output << file << ": cannot read\n";
    run.succeeded = false;
    return true;
  }

  if (!slot.failure.empty()) {
    run.output << file << ": find regex failed: " << slot.failure << "\n";
    return false;
  }

  if (slot.binary) run.binaries++;

  if (slot.hits.lines.empty()) return true;

  printMatches(run, slot.document, slot.hits);
  run.found.push_back(std::move(slot.hits));
  return true;
}

static bool runFind(const Find& find, Seen& seen, std::ostream& output, std::vector<Found>& found) {
  std::vector<PlaceFile> files;

  if (!placeFiles(find.place, files, output)) return false;

  FindRun run{find, seen, output, found};
  std::vector<Matched> slots(files.size());

  auto match = [&](size_t index) {
    slots[index] = matchFile(run, files[index]);
    return slots[index].document.original.size();
  };

  auto report = [&](size_t index) { return reportFile(run, files[index].name, std::move(slots[index])); };

  if (!runOrdered(files.size(), match, report)) return false;

  if (found.empty() && run.succeeded) output << "no line holds \"" << find.text << "\"\n";

  if (run.unprinted > 0) output << "... " << run.unprinted << " more lines in " << run.unprintedFiles << (run.unprintedFiles == 1 ? " file\n" : " files\n");

  if (run.binaries > 0) output << run.binaries << (run.binaries == 1 ? " binary file skipped\n" : " binary files skipped\n");

  return run.succeeded;
}

bool runQueries(const std::vector<Query>& queries, Seen& seen, std::ostream& output, std::vector<std::vector<Found>>& found, std::vector<bool>& passed) {
  found.assign(queries.size(), {});
  passed.assign(queries.size(), false);

  // A lone read prints bare numbered lines; with more than one thing to show, each file read is headed by its path.
  bool headed = queries.size() > 1;

  for (size_t index = 0; index < queries.size(); index++) {
    const Query& query = queries[index];

    if (const Read* read = std::get_if<Read>(&query)) {
      passed[index] = runRead(*read, headed, seen, output);
    } else if (const Find* find = std::get_if<Find>(&query)) {
      passed[index] = runFind(*find, seen, output, found[index]);
    } else {
      passed[index] = runListing(std::get<Listing>(query), output, found[index]);
    }
  }

  return std::find(passed.begin(), passed.end(), false) == passed.end();
}
