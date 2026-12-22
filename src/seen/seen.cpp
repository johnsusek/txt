#include "seen/seen.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <sys/stat.h>

static const std::string keyCharacters = "abcdefghijklmnopqrstuvwxyz0123456789";

uint64_t lineHash(const std::string& line) {
  uint64_t hash = 14695981039346656037ull;

  for (unsigned char byte : line) {
    hash = (hash ^ byte) * 1099511628211ull;
  }

  return hash & ~seenBit;
}

static std::string root() {
  const char* temporary = getenv("TMPDIR");
  return std::string(temporary && *temporary ? temporary : "/tmp") + "/txt";
}

bool isKey(const std::string& token) {
  return token.size() == 4 && token[0] >= 'a' && token.find_first_not_of(keyCharacters) == std::string::npos;
}

// Nothing in a shell tells one agent from another, so each holds a key. Making the key's folder fails if the name is taken, so no two callers are ever given the same one.
bool mintKey(std::string& key, std::string& directory, std::string& error) {
  std::random_device random;
  std::error_code failure;
  std::filesystem::create_directories(root(), failure);

  for (int attempt = 0; attempt < 100; attempt++) {
    key = keyCharacters[random() % 26];

    for (int index = 0; index < 3; index++) {
      key += keyCharacters[random() % keyCharacters.size()];
    }

    directory = root() + "/" + key;

    if (mkdir(directory.c_str(), 0700) == 0) return true;

    if (errno != EEXIST) break;
  }

  error = root() + ": cannot make a key";
  return false;
}

bool keyDirectory(const std::string& key, std::string& directory, std::string& error) {
  std::error_code failure;
  directory = root() + "/" + key;

  if (std::filesystem::is_directory(directory, failure)) return true;

  error = "unknown key " + key + ": a read or find without a key prints a new one";
  return false;
}

static std::string recordPath(const std::string& directory, const std::string& path) {
  char name[17];
  snprintf(name, sizeof name, "%016llx", static_cast<unsigned long long>(lineHash(path)));
  return directory + "/" + name;
}

Record loadRecord(const std::string& directory, const Document& document) {
  Record record;
  std::vector<uint64_t> stored;
  std::ifstream input;

  if (!directory.empty()) input.open(recordPath(directory, document.path), std::ios::binary | std::ios::ate);

  if (input.is_open()) {
    stored.resize(static_cast<size_t>(input.tellg()) / sizeof(uint64_t));
    input.seekg(0);
    input.read(reinterpret_cast<char*>(stored.data()), static_cast<std::streamsize>(stored.size() * sizeof(uint64_t)));
  }

  size_t count = document.lines.size();
  size_t stable = 0;

  for (const std::string& line : document.lines) {
    record.lines.push_back(lineHash(line));
  }

  while (stable < std::min(stored.size(), count) && (stored[stable] & ~seenBit) == record.lines[stable]) {
    record.lines[stable] |= stored[stable] & seenBit;
    stable++;
  }

  if (!stored.empty() && (stable < stored.size() || stable < count)) record.changedAt = stable + 1;

  return record;
}

bool saveRecord(const std::string& directory, const std::string& path, const std::vector<uint64_t>& lines) {
  std::ofstream output(recordPath(directory, path), std::ios::binary | std::ios::trunc);
  output.write(reinterpret_cast<const char*>(lines.data()), static_cast<std::streamsize>(lines.size() * sizeof(uint64_t)));
  output.close();
  return !output.fail();
}
