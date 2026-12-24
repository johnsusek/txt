#include "query/query.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <string_view>

struct Entry {
  size_t number;
  size_t depth;
};

// A line that starts with one of these opens a branch or a loop, which names nothing a reader would look for.
constexpr std::array<std::string_view, 23> controlWords = {"if", "else", "elif", "for", "foreach", "while", "do", "switch", "case", "default", "try", "catch", "except", "finally", "guard", "with", "match", "when", "unless", "until", "repeat", "defer", "return"};

constexpr std::string_view closers = ")}]";

static size_t indentation(const std::string& line) { return std::min(line.find_first_not_of(" \t"), line.size()); }

// A line of brackets or dashes alone names nothing, and an opening brace on its own line stands between a declaration and its block.
static bool worded(const std::string& line) {
  return std::any_of(line.begin(), line.end(), [](unsigned char character) { return std::isalnum(character) || character >= 0x80; });
}

// A Markdown file's headings outside its fenced code, each as deep as it has # signs. A fence is three or more backticks or tildes,
// and only a line of at least as many of the same, with nothing after them, closes it. A heading is indented by three spaces at most.
static std::vector<Entry> headings(const Document& document) {
  std::vector<Entry> entries;
  char fence = '\0';
  size_t fenceLength = 0;

  for (size_t index = 0; index < document.lines.size(); index++) {
    const std::string& line = document.lines[index];
    size_t start = indentation(line);
    char mark = start < line.size() ? line[start] : '\0';
    size_t run = std::min(line.find_first_not_of(mark, start), line.size()) - start;

    if (fence == '\0' && (mark == '`' || mark == '~') && run >= 3) {
      fence = mark;
      fenceLength = run;
      continue;
    }

    if (fence != '\0') {
      if (mark == fence && run >= fenceLength && blank(std::string_view(line).substr(start + run))) fence = '\0';

      continue;
    }

    if (mark != '#' || run > 6 || start > 3 || line.find('\t') < start || start + run == line.size() || line[start + run] != ' ') continue;

    entries.push_back({index + 1, run});
  }

  return entries;
}

// The lines that open a block: each has the next worded line indented deeper than itself. The walk runs from the last line up,
// so below is always the indentation of that next line.
static std::vector<Entry> openers(const Document& document) {
  std::vector<Entry> entries;
  size_t below = 0;

  for (size_t index = document.lines.size(); index-- > 0;) {
    const std::string& line = document.lines[index];

    if (!worded(line)) continue;

    size_t depth = indentation(line);
    bool opens = below > depth;
    below = depth;

    if (!opens || closers.find(line[depth]) != std::string_view::npos) continue;

    size_t end = depth;

    while (end < line.size() && (std::isalpha(static_cast<unsigned char>(line[end])) || line[end] == '_')) {
      end++;
    }

    std::string_view word(line.data() + depth, end - depth);

    if (std::find(controlWords.begin(), controlWords.end(), word) != controlWords.end()) continue;

    entries.push_back({index + 1, depth});
  }

  std::reverse(entries.begin(), entries.end());
  return entries;
}

std::vector<size_t> outline(const Document& document, const std::vector<Range>& ranges) {
  bool markdown = document.name.ends_with(".md") || document.name.ends_with(".markdown");
  std::vector<Entry> entries = markdown ? headings(document) : openers(document);
  std::vector<size_t> depths;
  std::vector<size_t> numbers;

  std::erase_if(entries, [&](const Entry& entry) {
    return std::none_of(ranges.begin(), ranges.end(), [&](const Range& range) { return entry.number >= range.first && entry.number <= range.second; });
  });

  for (const Entry& entry : entries) {
    depths.push_back(entry.depth);
  }

  std::sort(depths.begin(), depths.end());
  depths.erase(std::unique(depths.begin(), depths.end()), depths.end());
  depths.resize(std::min<size_t>(depths.size(), 2));

  for (const Entry& entry : entries) {
    if (std::find(depths.begin(), depths.end(), entry.depth) != depths.end()) numbers.push_back(entry.number);
  }

  return numbers;
}

// The last line of the block a line opens: the one before the next line indented no deeper. A line at its own depth that starts by closing
// a bracket is taken in with whatever it opens in turn, and so is an opening brace on the line right after it.
// A branch such as "} else {" ends at the next line of that kind, so it does not run on through the branches after it.
static size_t blockEnd(const std::vector<std::string>& lines, size_t opener) {
  size_t depth = indentation(lines[opener]);
  size_t end = opener;
  bool branch = depth < lines[opener].size() && lines[opener][depth] == '}';

  for (size_t index = opener + 1; index < lines.size(); index++) {
    const std::string& line = lines[index];
    size_t indent = indentation(line);

    if (blank(line)) continue;

    bool joined = closers.find(line[indent]) != std::string_view::npos || (line[indent] == '{' && end == opener);

    if (indent < depth || (indent == depth && !joined)) break;

    end = index;

    if (branch && indent == depth) break;
  }

  return end;
}

// The nearest line above that is indented less, or lines.size() if there is none. A line that starts by closing a bracket is passed over,
// since it carries on what a line above it opened, unless it is a branch such as "} else {".
static size_t parent(const std::vector<std::string>& lines, size_t index) {
  size_t depth = indentation(lines[index]);

  for (size_t above = index; above-- > 0;) {
    const std::string& line = lines[above];
    size_t indent = indentation(line);

    bool carries = closers.find(line[indent]) != std::string_view::npos && !(line[indent] == '}' && worded(line));

    if (blank(line) || indent >= depth || carries) continue;

    // An opening brace on its own line belongs to the declaration above it.
    bool declared = !worded(line) && above > 0 && worded(lines[above - 1]) && indentation(lines[above - 1]) == indent;

    return declared ? above - 1 : above;
  }

  return lines.size();
}

Range block(const Document& document, size_t number) {
  const std::vector<std::string>& lines = document.lines;
  Range best = {number, number};
  size_t opener = number - 1;

  if (blockEnd(lines, opener) == opener) opener = parent(lines, opener);

  // Each block further out is longer, so the walk stops at the first one past the limit.
  while (opener < lines.size()) {
    size_t end = blockEnd(lines, opener);

    if (end - opener >= blockLimit) break;

    best = {opener + 1, end + 1};
    opener = parent(lines, opener);
  }

  return best;
}
