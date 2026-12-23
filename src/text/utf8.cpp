#include "text/utf8.hpp"

std::wstring widened(std::string_view text, std::vector<size_t>* offsets) {
  std::wstring wide;
  wide.reserve(text.size());

  for (size_t index = 0; index < text.size();) {
    if (offsets) offsets->push_back(index);

    unsigned char lead = text[index];
    size_t length = 0;

    if (lead < 0x80) {
      wide += static_cast<wchar_t>(lead);
      index++;
      continue;
    }

    if (lead >= 0xc2 && lead < 0xe0) {
      length = 2;
    } else if (lead >= 0xe0 && lead < 0xf0) {
      length = 3;
    } else if (lead >= 0xf0 && lead < 0xf5) {
      length = 4;
    }

    char32_t point = lead & (0xff >> (length + 1));
    bool valid = length > 0 && index + length <= text.size();

    for (size_t step = 1; valid && step < length; step++) {
      unsigned char next = text[index + step];
      valid = (next & 0xc0) == 0x80;
      point = (point << 6) | (next & 0x3f);
    }

    // Overlong forms, surrogates and points past U+10FFFF are no valid UTF-8.
    if (length == 3 && (point < 0x800 || (point >= 0xd800 && point < 0xe000))) valid = false;

    if (length == 4 && (point < 0x10000 || point > 0x10ffff)) valid = false;

    if (!valid) {
      wide += static_cast<wchar_t>(0xdc00 + lead);
      index++;
      continue;
    }

    wide += static_cast<wchar_t>(point);
    index += length;
  }

  if (offsets) offsets->push_back(text.size());

  return wide;
}

std::string narrowed(std::wstring_view text) {
  std::string narrow;
  narrow.reserve(text.size());

  for (wchar_t character : text) {
    char32_t point = static_cast<char32_t>(character);

    if (point >= 0xdc80 && point <= 0xdcff) {
      narrow += static_cast<char>(point - 0xdc00);
    } else if (point < 0x80) {
      narrow += static_cast<char>(point);
    } else if (point < 0x800) {
      narrow += static_cast<char>(0xc0 | (point >> 6));
      narrow += static_cast<char>(0x80 | (point & 0x3f));
    } else if (point < 0x10000) {
      narrow += static_cast<char>(0xe0 | (point >> 12));
      narrow += static_cast<char>(0x80 | ((point >> 6) & 0x3f));
      narrow += static_cast<char>(0x80 | (point & 0x3f));
    } else {
      narrow += static_cast<char>(0xf0 | (point >> 18));
      narrow += static_cast<char>(0x80 | ((point >> 12) & 0x3f));
      narrow += static_cast<char>(0x80 | ((point >> 6) & 0x3f));
      narrow += static_cast<char>(0x80 | (point & 0x3f));
    }
  }

  return narrow;
}
