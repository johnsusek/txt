#include "run/keys.hpp"

#include <algorithm>
#include <random>

static const std::string keyCharacters = "abcdefghijklmnopqrstuvwxyz0123456789";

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
