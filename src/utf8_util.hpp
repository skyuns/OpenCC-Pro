#pragma once

#include <cstddef>
#include <cstdint>

namespace opencc_plus {

inline constexpr uint32_t kFirstIDSOp = 0x2FF0;
inline constexpr uint32_t kLastIDSOp = 0x2FFF;

inline size_t NextCharLengthNoException(const char* str) noexcept {
  uint8_t ch = static_cast<uint8_t>(str[0]);
  if ((ch & 0x80) == 0) return 1;
  if ((ch & 0xE0) == 0xC0) return 2;
  if ((ch & 0xF0) == 0xE0) return 3;
  if ((ch & 0xF8) == 0xF0) return 4;
  return 1;
}

inline size_t NextCharLength(const char* str, size_t remaining) noexcept {
  if (remaining == 0) return 0;
  uint8_t ch = static_cast<uint8_t>(str[0]);
  size_t len = 1;
  if ((ch & 0x80) == 0) len = 1;
  else if ((ch & 0xE0) == 0xC0) len = 2;
  else if ((ch & 0xF0) == 0xE0) len = 3;
  else if ((ch & 0xF8) == 0xF0) len = 4;
  else len = 1;
  return len <= remaining ? len : remaining;
}

// Mirrors cppjieba::DecodeUTF8ToRune exactly
struct RuneLite {
  uint32_t rune;
  uint32_t len;
};

inline RuneLite DecodeJiebaRune(const char* str, size_t len) noexcept {
  RuneLite rp{0, 0};
  if (!str || len == 0) return rp;
  uint8_t c0 = static_cast<uint8_t>(str[0]);
  if (!(c0 & 0x80)) {
    rp.rune = c0 & 0x7F;
    rp.len = 1;
  } else if (c0 <= 0xDF && len > 1) {
    rp.rune = ((static_cast<uint32_t>(c0 & 0x1F) << 6) |
               (static_cast<uint32_t>(static_cast<uint8_t>(str[1]) & 0x3F)));
    rp.len = 2;
  } else if (c0 <= 0xEF && len > 2) {
    rp.rune = ((static_cast<uint32_t>(c0 & 0x0F) << 12) |
               (static_cast<uint32_t>(static_cast<uint8_t>(str[1]) & 0x3F) << 6) |
               (static_cast<uint32_t>(static_cast<uint8_t>(str[2]) & 0x3F)));
    rp.len = 3;
  } else if (c0 <= 0xF7 && len > 3) {
    rp.rune = ((static_cast<uint32_t>(c0 & 0x07) << 18) |
               (static_cast<uint32_t>(static_cast<uint8_t>(str[1]) & 0x3F) << 12) |
               (static_cast<uint32_t>(static_cast<uint8_t>(str[2]) & 0x3F) << 6) |
               (static_cast<uint32_t>(static_cast<uint8_t>(str[3]) & 0x3F)));
    rp.len = 4;
  }
  return rp;
}

inline uint32_t DecodeCodePoint(const char* str, size_t charLen) noexcept {
  uint8_t c0 = static_cast<uint8_t>(str[0]);
  if (charLen == 1) return c0;
  if (charLen == 2) {
    return (static_cast<uint32_t>(c0 & 0x1F) << 6) |
           static_cast<uint32_t>(static_cast<uint8_t>(str[1]) & 0x3F);
  }
  if (charLen == 3) {
    return (static_cast<uint32_t>(c0 & 0x0F) << 12) |
           (static_cast<uint32_t>(static_cast<uint8_t>(str[1]) & 0x3F) << 6) |
           static_cast<uint32_t>(static_cast<uint8_t>(str[2]) & 0x3F);
  }
  if (charLen == 4) {
    return (static_cast<uint32_t>(c0 & 0x07) << 18) |
           (static_cast<uint32_t>(static_cast<uint8_t>(str[1]) & 0x3F) << 12) |
           (static_cast<uint32_t>(static_cast<uint8_t>(str[2]) & 0x3F) << 6) |
           static_cast<uint32_t>(static_cast<uint8_t>(str[3]) & 0x3F);
  }
  return c0;
}

inline bool IsUtf8Continuation(uint8_t b) noexcept {
  return (b & 0xC0) == 0x80;
}

inline size_t AlignToUtf8StartForward(const char* data, size_t pos, size_t end) noexcept {
  while (pos < end && IsUtf8Continuation(static_cast<uint8_t>(data[pos]))) {
    ++pos;
  }
  return pos;
}

inline size_t AlignToUtf8StartBackward(const char* data, size_t pos, size_t begin) noexcept {
  while (pos > begin && IsUtf8Continuation(static_cast<uint8_t>(data[pos]))) {
    --pos;
  }
  return pos;
}

inline size_t IdeographicDescriptionOperatorArity(uint32_t cp) noexcept {
  switch (cp) {
    case 0x2FF2:
    case 0x2FF3:
      return 3;
    case 0x2FFE:
    case 0x2FFF:
      return 1;
    case 0x2FF0:
    case 0x2FF1:
    case 0x2FF4:
    case 0x2FF5:
    case 0x2FF6:
    case 0x2FF7:
    case 0x2FF8:
    case 0x2FF9:
    case 0x2FFA:
    case 0x2FFB:
    case 0x2FFC:
    case 0x2FFD:
      return 2;
    default:
      return 0;
  }
}

inline bool ConsumeIDS(const char* str, size_t len, size_t maxDepth,
                       size_t maxCodePoints, size_t* consumed,
                       size_t* codePoints, size_t depth) noexcept {
  if (depth > maxDepth || *codePoints >= maxCodePoints || *consumed >= len) {
    return false;
  }
  size_t rem = len - *consumed;
  size_t charLen = NextCharLength(str + *consumed, rem);
  if (charLen == 0 || charLen > rem) return false;
  uint32_t cp = DecodeCodePoint(str + *consumed, charLen);
  *consumed += charLen;
  *codePoints += 1;
  size_t arity = IdeographicDescriptionOperatorArity(cp);
  for (size_t i = 0; i < arity; ++i) {
    if (!ConsumeIDS(str, len, maxDepth, maxCodePoints, consumed, codePoints, depth + 1)) {
      return false;
    }
  }
  return true;
}

inline size_t NextIDSLength(const char* str, size_t len) noexcept {
  if (len < 3) return 0;
  // All Ideographic Description Operators (U+2FF0..U+2FFF) start with UTF-8 bytes 0xE2 0xBF.
  if (static_cast<uint8_t>(str[0]) != 0xE2 || static_cast<uint8_t>(str[1]) != 0xBF) return 0;
  uint8_t b2 = static_cast<uint8_t>(str[2]);
  if (b2 < 0xB0 || b2 > 0xBF) return 0;
  size_t consumed = 0;
  size_t codePoints = 0;
  if (ConsumeIDS(str, len, 16, 64, &consumed, &codePoints, 0)) {
    return consumed;
  }
  return 0;
}

}  // namespace opencc_plus
