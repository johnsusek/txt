#include "run/keys.hpp"

#include <algorithm>
#include <random>

namespace txt {

static const std::string keyCharacters = "abcdefghijklmnopqrstuvwxyz0123456789";

std::string mintKey(Keys& keys) {
  std::random_device random;
  std::string key;

  if (keys.size() >= keyLimit) keys.erase(std::ranges::min_element(keys, {}, [](const auto& entry) { return entry.second.used; }));

  do {
    key = keyCharacters[random() % 26];

    for (int index = 0; index < 3; index++) {
      key += keyCharacters[random() % keyCharacters.size()];
    }
  } while (!keys.emplace(key, Held()).second);

  return key;
}

}
