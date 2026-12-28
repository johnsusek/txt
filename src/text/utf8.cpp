#include "text/utf8.hpp"

namespace txt {

char32_t nextPoint(std::string_view text, size_t& index) {
  unsigned char lead = text[index];
  size_t length = 0;

  if (lead < 0x80) {
    index++;
    return lead;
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
    index++;
    return 0xdc00 + lead;
  }

  index += length;
  return point;
}

}
