#pragma once

#include "text/utf8.hpp"

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace txt {

// Text with every byte outside printable ASCII written as \xHH, so a failure shows exactly what was in the file.
inline std::string shown(const std::string& text) {
  std::string result = "\"";

  for (unsigned char byte : text) {
    char hex[5];
    std::snprintf(hex, sizeof hex, "\\x%02X", byte);
    result += byte >= 0x20 && byte < 0x7F && byte != '\\' && byte != '"' ? std::string(1, byte) : std::string(hex);
  }

  return result + "\"";
}

// A spec reaches txt as a JSON string, which the server's parser takes only as valid UTF-8, so only a file's text can hold anything else.
// nextPoint gives each byte it cannot read as 0xDC00 plus the byte, a lone surrogate no valid UTF-8 holds.
inline bool sendable(const std::string& text) {
  for (size_t index = 0; index < text.size();) {
    char32_t point = nextPoint(text, index);

    if (point >= 0xdc80 && point <= 0xdcff) return false;
  }

  return true;
}

[[noreturn]] inline void report(const std::string& why, const std::vector<std::pair<std::string, std::string>>& fields) {
  std::cerr << "\n" << why << "\n";

  for (const auto& [label, value] : fields) {
    std::cerr << "  " << label << ": " << value << "\n";
  }

  std::abort();
}

}
