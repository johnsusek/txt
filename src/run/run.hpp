#pragma once

#include "run/keys.hpp"

#include <iosfwd>
#include <string>

namespace txt {

// Runs one spec, under a key or with an empty one, and writes all it has to say to output. False if any part failed, and then no file was changed.
[[nodiscard]] bool runSpec(const std::string& text, const std::string& key, Keys& keys, std::ostream& output);

}
