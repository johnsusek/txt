#pragma once

#include "document/document.hpp"

#include <cstdint>
#include <string>
#include <vector>

// A record belongs to one key and one file. It holds an entry for each line of the file as the key last read or edited it:
// a hash of the line, with seenBit set if a read or find printed the line or an edit wrote it.
constexpr uint64_t seenBit = 1ull << 63;

struct Record {
  std::vector<uint64_t> lines;
  size_t changedAt = 0;
};

uint64_t lineHash(const std::string& line);
bool isKey(const std::string& token);
bool mintKey(std::string& key, std::string& directory, std::string& error);
bool keyDirectory(const std::string& key, std::string& directory, std::string& error);

// The record brought up to the file as it is now. Past the first line something else changed, at changedAt, no line counts as read,
// because the numbers the key's holder knows may have moved. An empty directory, for a call without a key, gives a record with nothing read.
Record loadRecord(const std::string& directory, const Document& document);
bool saveRecord(const std::string& directory, const std::string& path, const std::vector<uint64_t>& lines);
