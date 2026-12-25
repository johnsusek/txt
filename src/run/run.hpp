#pragma once

#include "seen/seen.hpp"

#include <iosfwd>
#include <string>
#include <vector>

// Runs one spec, given as its blocks, under a key or with an empty one, and writes all it has to say to output. False if any part failed, and then no file was changed.
bool runSpec(const std::vector<std::string>& blocks, const std::string& key, Keys& keys, std::ostream& output);
