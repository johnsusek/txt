#pragma once

#include "document/document.hpp"

#include <cstdint>
#include <iosfwd>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace txt {

// A record belongs to one key and one file. It holds an entry for each line of the file as the key last read or edited it:
// a hash of the line, with seenBit set if a read or find printed the line or an edit wrote it,
// and placedBit set while the line still has the number it had when the key's holder last saw it.
constexpr uint64_t seenBit = 1ull << 63;
constexpr uint64_t placedBit = 1ull << 62;
constexpr uint64_t markBits = seenBit | placedBit;

struct Record {
  std::vector<uint64_t> lines;
  size_t changedAt = 0;
};

// What one key has read: the stored lines of each file, under the path the file resolves to.
using Seen = std::unordered_map<std::string, std::vector<uint64_t>>;

// The lines a find matched in one file, all of them, printed or not, with the hash each had when the find ran.
// resolved is the path the file loads under, and printed says whether the find printed any of the file.
struct Found {
  std::string path;
  std::vector<size_t> lines = {};
  std::vector<uint64_t> hashes = {};
  std::string resolved = {};
  bool printed = false;
};

enum class Remembered { absent, held, used, failed };

// What each query of a call matched, by the query's index.
using FoundByQuery = std::vector<std::vector<Found>>;

// A key's last find, which % with no find before it stands for until a call writes to a file the find matched.
// A find that could not read all of its place is failed, and % refuses it. name is what the reply calls the find.
struct LastFind {
  std::vector<Found> found;
  std::string name;
  bool listing = false;
  Remembered state = Remembered::absent;
};

[[nodiscard]] uint64_t lineHash(std::string_view line);

// The record brought up to the file as it is now. Past the first line something else changed, at changedAt, no line counts as read or placed,
// because the numbers the key's holder knows may have moved. A null seen, for a call without a key, gives a record with nothing read.
[[nodiscard]] Record loadRecord(const Seen* seen, const Document& document);

// How many lines a find, an outline or the seams of one call print, and how many characters of each line.
constexpr size_t printLimit = 200;
constexpr size_t widthLimit = 300;

// Prints a numbered line, cut at widthLimit, and marks it read and placed if it printed whole. A cut line is not all the caller saw, so it stays unread.
void printLine(std::ostream& output, const Document& document, size_t number, Record& record);

}
