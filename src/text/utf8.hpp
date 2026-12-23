#pragma once

#include <string>
#include <string_view>
#include <vector>

static_assert(sizeof(wchar_t) == 4, "a wide string holds one code point per character");

// The code points of UTF-8 text, so std::wregex sees é as one character. A byte that starts no valid sequence becomes U+DC00 plus
// the byte, a surrogate no UTF-8 decodes to, so narrowed gives back the same bytes. offsets, when given, gets the byte where each
// code point starts and then the text's size.
std::wstring widened(std::string_view text, std::vector<size_t>* offsets = nullptr);

std::string narrowed(std::wstring_view text);
