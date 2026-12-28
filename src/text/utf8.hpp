#pragma once

#include <string_view>

namespace txt {

// The code point of the UTF-8 character at index, which moves past it. A byte that starts no valid sequence is one character,
// U+DC00 plus the byte, a surrogate no UTF-8 decodes to, so a regex or a glob can still take it and give the same byte back.
char32_t nextPoint(std::string_view text, size_t& index);

}
