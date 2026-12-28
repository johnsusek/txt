#include "seen/seen.hpp"

#include <algorithm>
#include <ostream>

namespace txt {

uint64_t lineHash(std::string_view line) {
  uint64_t hash = 14695981039346656037ull;

  for (unsigned char byte : line) {
    hash = (hash ^ byte) * 1099511628211ull;
  }

  return hash & ~markBits;
}

Record loadRecord(const Seen* seen, const Document& document) {
  static const std::vector<uint64_t> none;
  auto held = seen ? seen->find(document.path) : Seen::const_iterator();
  const std::vector<uint64_t>& stored = seen && held != seen->end() ? held->second : none;
  Record record;
  size_t count = document.lines.size();
  size_t stable = 0;
  record.lines.reserve(count);

  for (const std::string& line : document.lines) {
    record.lines.push_back(lineHash(line));
  }

  while (stable < std::min(stored.size(), count) && (stored[stable] & ~markBits) == record.lines[stable]) {
    record.lines[stable] |= stored[stable] & markBits;
    stable++;
  }

  if (!stored.empty() && (stable < stored.size() || stable < count)) record.changedAt = stable + 1;

  return record;
}

// The cut backs up to the start of a UTF-8 character.
void printLine(std::ostream& output, const Document& document, size_t number, Record& record) {
  const std::string& line = document.lines[number - 1];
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

  if (width == line.size()) record.lines[number - 1] |= markBits;
}

}
