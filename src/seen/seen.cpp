#include "seen/seen.hpp"

#include <algorithm>
#include <random>

static const std::string keyCharacters = "abcdefghijklmnopqrstuvwxyz0123456789";

uint64_t lineHash(std::string_view line) {
  uint64_t hash = 14695981039346656037ull;

  for (unsigned char byte : line) {
    hash = (hash ^ byte) * 1099511628211ull;
  }

  return hash & ~markBits;
}

std::string mintKey(Keys& keys) {
  std::random_device random;
  std::string key;

  if (keys.size() >= keyLimit) keys.erase(std::min_element(keys.begin(), keys.end(), [](const auto& left, const auto& right) { return left.second.used < right.second.used; }));

  do {
    key = keyCharacters[random() % 26];

    for (int index = 0; index < 3; index++) {
      key += keyCharacters[random() % keyCharacters.size()];
    }
  } while (!keys.emplace(key, Held()).second);

  return key;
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
