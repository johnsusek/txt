#pragma once

#include "document/document.hpp"
#include "spec/spec.hpp"

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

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
  std::vector<size_t> lines;
  std::vector<uint64_t> hashes;
  std::string resolved;
  bool printed = false;
};

enum class Remembered { absent, held, used, failed };

// What one key holds: what it has read, and its last find, which % with no find before it stands for until a call writes to a file the find matched.
// A find that could not read all of its place is failed, and % refuses it.
// find is how the reply names that find. pending holds the edits of the key's last refused call that passed, as expandFound gave them, for @@ again.
struct Held {
  Seen seen;
  std::vector<Found> found;
  std::string find;
  bool listing = false;
  Remembered state = Remembered::absent;
  std::vector<FileEdits> pending;
  std::chrono::steady_clock::time_point used = std::chrono::steady_clock::now();
};

// The keys handed out and still held, in memory. Past keyLimit of them, minting one more drops the one used longest ago, with all it held.
using Keys = std::unordered_map<std::string, Held>;
constexpr size_t keyLimit = 256;

[[nodiscard]] uint64_t lineHash(std::string_view line);

// Nothing in a tool call tells one agent from another, so each holds a key. Returns a new one, already added to keys.
[[nodiscard]] std::string mintKey(Keys& keys);

// The record brought up to the file as it is now. Past the first line something else changed, at changedAt, no line counts as read or placed,
// because the numbers the key's holder knows may have moved. A null seen, for a call without a key, gives a record with nothing read.
[[nodiscard]] Record loadRecord(const Seen* seen, const Document& document);
