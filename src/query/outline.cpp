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

static size_t indentation(const std::string& line) { return std::min(line.find_first_not_of(" \t"), line.size()); }

// A line of brackets or dashes alone names nothing, and an opening brace on its own line stands between a declaration and its block.
static bool worded(const std::string& line) {
  return std::any_of(line.begin(), line.end(), [](unsigned char character) { return std::isalnum(character) || character >= 0x80; });
}

// A Markdown file's headings outside its fenced code, each as deep as it has # signs.
static std::vector<Entry> headings(const Document& document) {
  std::vector<Entry> entries;
  bool fenced = false;

  for (size_t index = 0; index < document.lines.size(); index++) {
    const std::string& line = document.lines[index];
    size_t start = indentation(line);

    if (line.compare(start, 3, "```") == 0 || line.compare(start, 3, "~~~") == 0) fenced = !fenced;

    size_t signs = line.find_first_not_of('#');

    if (fenced || signs == 0 || signs == std::string::npos || signs > 6 || line[signs] != ' ') continue;

    entries.push_back({index + 1, signs});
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

    if (!opens || std::string_view(")}]").find(line[depth]) != std::string_view::npos) continue;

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
