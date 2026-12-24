#include "document/document.hpp"
#include "query/query.hpp"
#include "seen/seen.hpp"
#include "text/utf8.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <ostream>
#include <string_view>

// The cut backs up to the start of a UTF-8 character.
bool printLine(std::ostream& output, size_t number, const std::string& line) {
  size_t width = line.size();

  if (width > widthLimit) {
    width = widthLimit;

    while (width > 0 && (static_cast<unsigned char>(line[width]) & 0xC0) == 0x80) {
      width--;
    }
  }

  output << number << "\t";
  output.write(line.data(), width);
  output << (width < line.size() ? "..." : "") << "\n";
  return width == line.size();
}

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
      if (printLine(output, numbers[index], document.lines[numbers[index] - 1])) record.lines[numbers[index] - 1] |= markBits;
    }

    if (numbers.size() > printLimit) output << "... " << numbers.size() - printLimit << " more from line " << numbers[printLimit] << "\n";
  }

  if (succeeded && last < count) output << count << " lines\n";

  seen[document.path] = std::move(record.lines);
  return succeeded;
}

// The runs of text every match of a regex holds, in the order it holds them, so lines without them all skip std::regex, which is slow
// and on a long line can take seconds. Only plain characters outside groups and classes, and not made optional by a quantifier, count;
// any | gives up, and so does an escape that reads on. A character of several UTF-8 bytes counts as one.
static std::vector<std::string> requiredRuns(const std::string& regex) {
  std::vector<std::string> runs;
  std::string run;
  int depth = 0;

  if (regex.find('|') != std::string::npos) return {};

  auto end = [&]() {
    if (!run.empty()) runs.push_back(run);

    run.clear();
  };

  for (size_t index = 0; index < regex.size(); index++) {
    char character = regex[index];
    size_t width = 1;

    while (static_cast<unsigned char>(character) >= 0xc0 && index + width < regex.size() && (regex[index + width] & 0xc0) == 0x80) {
      width++;
    }

    char next = index + width < regex.size() ? regex[index + width] : '\0';
    bool escaped = character == '\\';

    if (escaped) {
      index++;
      character = next;
      next = index + 1 < regex.size() ? regex[index + 1] : '\0';
    }

    // \x41, A, \cA and \1 take in the characters after them, so only an escape that stands alone is read past.
    if (escaped && std::isalnum(static_cast<unsigned char>(character)) && std::string("dDwWsSbBnrtfv").find(character) == std::string::npos) return {};

    bool literal = escaped ? std::ispunct(static_cast<unsigned char>(character)) : std::string("\\^$.|?*+()[]{}").find(character) == std::string::npos;

    if (!escaped && character == '[') {
      end();
      index++;

      // A class inside the set, [:alpha:], [=a=] or [.a.], has a ] of its own, which does not end the set.
      while (index < regex.size() && regex[index] != ']') {
        char kind = regex[index] == '[' && index + 1 < regex.size() ? regex[index + 1] : '\0';

        if (kind != ':' && kind != '=' && kind != '.') {
          index += regex[index] == '\\' ? 2 : 1;
          continue;
        }

        index = regex.find(std::string{kind, ']'}, index + 2);

        if (index == std::string::npos) return {};

        index += 2;
      }

      if (index >= regex.size()) return {};

      continue;
    }

    // The numbers in a {2,5} quantifier are no text a match holds.
    if (!escaped && character == '{') {
      end();
      index = regex.find('}', index);

      if (index == std::string::npos) return {};

      continue;
    }

    if (!escaped && character == '(') depth++;

    if (!escaped && character == ')') depth--;

    if (!literal || depth > 0 || next == '?' || next == '*' || next == '{') {
      end();
      index += width - 1;
      continue;
    }

    run.append(regex, index, width);
    index += width - 1;

    if (next == '+') end();
  }

  end();
  return runs;
}

// Finds the matching lines in the file's whole text, jumping from one place that holds the longest required run to the next, so a file is split
// into lines only if it prints. Each line is cut as splitLines would cut it, so its hash is the one a load gives.
static void matchText(const Query& query, const std::vector<std::string>& runs, const Document& document, Found& hits) {
  std::string_view text = document.original;
  std::string lead = runs.empty() ? "" : *std::max_element(runs.begin(), runs.end(), [](const std::string& left, const std::string& right) { return left.size() < right.size(); });
  size_t start = 0;
  size_t number = 1;

  auto ordered = [&](std::string_view line) {
    size_t from = 0;

    return std::all_of(runs.begin(), runs.end(), [&](const std::string& run) {
      size_t at = line.find(run, from);
      from = at + run.size();
      return at != std::string_view::npos;
    });
  };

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

    if (!query.regex || (ordered(line) && std::regex_search(widened(line), query.pattern))) {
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

// Lists the files of a place with their line counts. A binary file is listed but left out of found, and files past the limit are found but not printed.
static bool runListing(const Query& query, std::ostream& output, std::vector<Found>& found) {
  std::vector<PlaceFile> files;
  std::string error;
  bool succeeded = true;
  size_t listed = 0;

  if (!expandPlace(query.place, files, error)) {
    output << error << "\n";
    return false;
  }

  std::sort(files.begin(), files.end(), [](const PlaceFile& left, const PlaceFile& right) { return left.name < right.name; });

  if (files.empty()) output << query.place << " has no files\n";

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
};

static bool runFind(const Query& query, Seen& seen, std::ostream& output, std::vector<Found>& found) {
  if (query.listing) return runListing(query, output, found);

  std::vector<PlaceFile> files;
  std::string error;
  bool succeeded = true;
  size_t printed = 0;
  size_t unprinted = 0;
  size_t unprintedFiles = 0;
  std::atomic<bool> spent = false;
  std::vector<std::string> runs = query.regex ? requiredRuns(query.text) : std::vector<std::string>{query.text};

  if (!expandPlace(query.place, files, error)) {
    output << error << "\n";
    return false;
  }

  std::sort(files.begin(), files.end(), [](const PlaceFile& left, const PlaceFile& right) { return left.name < right.name; });

  std::vector<Matched> slots(files.size());

  auto match = [&](size_t index) -> size_t {
    Matched& slot = slots[index];
    Document& document = slot.document;

    if (!loadText(files[index].name, files[index].resolved, document) || document.binary) return 0;

    slot.hits = {files[index].name, {}, {}, document.path};

    try {
      matchText(query, runs, document, slot.hits);
    } catch (const std::regex_error& failure) {
      slot.failure = failure.what();
    }

    // Once the print budget is spent a file prints none of its text, so only its matches go to the calling thread.
    if (slot.hits.lines.empty() || spent) document.original = std::string();

    return document.original.size();
  };

  auto report = [&](size_t index) {
    Matched slot = std::move(slots[index]);
    Document& document = slot.document;
    Found& hits = slot.hits;
    const std::string& file = files[index].name;

    if (document.path.empty()) {
      output << file << ": cannot read\n";
      succeeded = false;
      return true;
    }

    if (!slot.failure.empty()) {
      output << file << ": find regex failed: " << slot.failure << "\n";
      return false;
    }

    if (hits.lines.empty()) return true;

    // A file past the print budget is not split, and the loop below then prints none of it and only counts its matches.
    if (printed < printLimit) splitLines(document);

    Record record;
    size_t shown = 0;
    size_t last = 0;

    auto print = [&](size_t number) {
      if (last == 0) {
        output << "== " << file << "\n";
        record = loadRecord(&seen, document);
      }

      if (printLine(output, number, document.lines[number - 1])) record.lines[number - 1] |= markBits;

      printed++;
      last = number;
    };

    // Each match prints with its context or its block, from where the match before it left off, so no line prints twice.
    for (size_t number : hits.lines) {
      Range range = {number > query.context ? number - query.context : 1, std::min(document.lines.size(), number + query.context)};

      if (query.block && printed < printLimit) range = block(document, number);

      for (size_t line = std::max(last + 1, range.first); line <= range.second && printed < printLimit; line++) {
        print(line);
      }

      if (last >= number) {
        shown++;
      } else {
        unprinted++;
      }
    }

    if (shown < hits.lines.size()) unprintedFiles++;

    if (last > 0) seen[document.path] = std::move(record.lines);

    hits.printed = last > 0;
    found.push_back(std::move(hits));
    spent = printed >= printLimit;
    return true;
  };

  if (!runOrdered(files.size(), match, report)) return false;

  if (found.empty() && succeeded) output << "no line holds \"" << query.text << "\"\n";

  if (unprinted > 0) output << "... " << unprinted << " more lines in " << unprintedFiles << (unprintedFiles == 1 ? " file\n" : " files\n");

  return succeeded;
}

bool runQueries(const std::vector<Query>& queries, Seen& seen, std::ostream& output, std::vector<std::vector<Found>>& found, std::vector<bool>& passed) {
  found.assign(queries.size(), {});
  passed.assign(queries.size(), false);

  // A lone read prints bare numbered lines; with more than one thing to show, each file read is headed by its path.
  bool headed = queries.size() > 1;

  for (size_t index = 0; index < queries.size(); index++) {
    const Query& query = queries[index];
    passed[index] = query.find ? runFind(query, seen, output, found[index]) : runRead(query.read, headed, seen, output);
  }

  return std::find(passed.begin(), passed.end(), false) == passed.end();
}
