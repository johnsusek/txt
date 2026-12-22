#pragma once

#include "document/document.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// A record belongs to one key and one file. It holds an entry for each line of the file as the key last read or edited it:
// a hash of the line, with seenBit set if a read or find printed the line or an edit wrote it.
constexpr uint64_t seenBit = 1ull << 63;

struct Record {
  std::vector<uint64_t> lines;
  size_t changedAt = 0;
};

// What one key has read: the stored lines of each file, under the path the file resolves to.
using Seen = std::unordered_map<std::string, std::vector<uint64_t>>;

// Every key handed out so far. They are kept in memory, so they last as long as the server does.
using Keys = std::unordered_map<std::string, Seen>;

uint64_t lineHash(const std::string& line);

// Nothing in a tool call tells one agent from another, so each holds a key. Returns a new one, already added to keys.
std::string mintKey(Keys& keys);

// The record brought up to the file as it is now. Past the first line something else changed, at changedAt, no line counts as read,
// because the numbers the key's holder knows may have moved. A null seen, for a call without a key, gives a record with nothing read.
Record loadRecord(const Seen* seen, const Document& document);
