#pragma once

#include "seen/seen.hpp"
#include "spec/spec.hpp"

#include <chrono>
#include <string>
#include <unordered_map>
#include <vector>

namespace txt {

// What one key holds: what it has read, its last find, and in pending the edits of its last refused call that passed,
// as expandFound gave them, for @@ again.
struct Held {
  Seen seen;
  LastFind last;
  std::vector<FileEdits> pending;
  std::chrono::steady_clock::time_point used = std::chrono::steady_clock::now();
};

// The keys handed out and still held, in memory. Past keyLimit of them, minting one more drops the one used longest ago, with all it held.
using Keys = std::unordered_map<std::string, Held>;
constexpr size_t keyLimit = 256;

// Nothing in a tool call tells one agent from another, so each holds a key. Returns a new one, already added to keys.
[[nodiscard]] std::string mintKey(Keys& keys);

}
