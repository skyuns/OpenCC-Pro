#include "encoding.hpp"
#include "platform_io.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <stdexcept>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <iconv.h>
#include <sys/stat.h>
#endif

namespace opencc_plus {
namespace {

std::string ToLowerAscii(std::string s) {
  for (char& c : s) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return s;
}

bool IsValidUtf8(const uint8_t* p, size_t len) noexcept {
  size_t i = 0;
  while (i < len) {
    uint8_t c = p[i];
    if (c < 0x80) {
      ++i;
      continue;
    }
    size_t need = 0;
    uint32_t cp = 0;
    if ((c & 0xE0) == 0xC0) {
      need = 2;
      cp = c & 0x1F;
      if (cp < 2) return false;  // overlong
    } else if ((c & 0xF0) == 0xE0) {
      need = 3;
      cp = c & 0x0F;
    } else if ((c & 0xF8) == 0xF0) {
      need = 4;
      cp = c & 0x07;
      if (c > 0xF4) return false;
    } else {
      return false;
    }
    if (i + need > len) {
      // Truncated trailing char at sample boundary is OK if we're inspecting a sample
      return (len >= 4096);
    }
    for (size_t k = 1; k < need; ++k) {
      uint8_t cc = p[i + k];
      if ((cc & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (cc & 0x3F);
    }
    if (need == 3 && (cp < 0x800 || (cp >= 0xD800 && cp <= 0xDFFF))) return false;
    if (need == 4 && (cp < 0x10000 || cp > 0x10FFFF)) return false;
    i += need;
  }
  return true;
}

// Fast structural check for Big5 vs GBK/GB18030 invalid byte sequences.
int StructuralInvalid(const uint8_t* p, size_t len, bool big5, bool* hasGb18030) noexcept {
  int bad = 0;
  if (hasGb18030) *hasGb18030 = false;
  size_t i = 0;
  while (i < len) {
    uint8_t b0 = p[i];
    if (b0 < 0x80) {
      ++i;
      continue;
    }
    if (i + 1 >= len) {
      break;  // ignore sample boundary truncation
    }
    uint8_t b1 = p[i + 1];
    if (big5) {
      bool leadOk = (b0 >= 0x81 && b0 <= 0xFE);
      bool trailOk = (b1 >= 0x40 && b1 <= 0x7E) || (b1 >= 0xA1 && b1 <= 0xFE);
      if (leadOk && trailOk) {
        i += 2;
      } else {
        ++bad;
        ++i;
      }
    } else {
      bool leadOk = (b0 >= 0x81 && b0 <= 0xFE);
      bool trail2Ok = (b1 >= 0x40 && b1 <= 0xFE && b1 != 0x7F);
      if (leadOk && trail2Ok) {
        i += 2;
      } else if (leadOk && b1 >= 0x30 && b1 <= 0x39 && i + 3 < len) {
        uint8_t b2 = p[i + 2];
        uint8_t b3 = p[i + 3];
        if (b2 >= 0x81 && b2 <= 0xFE && b3 >= 0x30 && b3 <= 0x39) {
          if (hasGb18030) *hasGb18030 = true;
          i += 4;
        } else {
          ++bad;
          ++i;
        }
      } else {
        ++bad;
        ++i;
      }
    }
  }
  return bad;
}

void AppendUtf8CodePoint(std::string& out, uint32_t cp) {
  if (cp < 0x80) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp <= 0x10FFFF) {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

std::string DecodeUtf16ToUtf8(const uint8_t* data, size_t len, bool bigEndian) {
  std::string out;
  out.reserve(len + len / 2);
  size_t i = 0;
  while (i + 1 < len) {
    uint16_t u1 = bigEndian
                      ? static_cast<uint16_t>((data[i] << 8) | data[i + 1])
                      : static_cast<uint16_t>(data[i] | (data[i + 1] << 8));
    i += 2;
    if (u1 >= 0xD800 && u1 <= 0xDBFF && i + 1 < len) {
      uint16_t u2 = bigEndian
                        ? static_cast<uint16_t>((data[i] << 8) | data[i + 1])
                        : static_cast<uint16_t>(data[i] | (data[i + 1] << 8));
      if (u2 >= 0xDC00 && u2 <= 0xDFFF) {
        i += 2;
        uint32_t cp = 0x10000u + ((static_cast<uint32_t>(u1 - 0xD800) << 10) |
                                  static_cast<uint32_t>(u2 - 0xDC00));
        AppendUtf8CodePoint(out, cp);
        continue;
      }
    }
    AppendUtf8CodePoint(out, u1);
  }
  return out;
}

std::string EncodeUtf8ToUtf16(std::string_view utf8, bool bigEndian, bool writeBom) {
  std::string out;
  out.reserve(utf8.size() * 2 + 2);
  auto emit16 = [&](uint16_t u) {
    if (bigEndian) {
      out.push_back(static_cast<char>((u >> 8) & 0xFF));
      out.push_back(static_cast<char>(u & 0xFF));
    } else {
      out.push_back(static_cast<char>(u & 0xFF));
      out.push_back(static_cast<char>((u >> 8) & 0xFF));
    }
  };
  if (writeBom) emit16(0xFEFF);

  const uint8_t* p = reinterpret_cast<const uint8_t*>(utf8.data());
  size_t len = utf8.size();
  size_t i = 0;
  while (i < len) {
    uint8_t c0 = p[i];
    uint32_t cp = 0;
    size_t step = 1;
    if (c0 < 0x80) {
      cp = c0;
      step = 1;
    } else if ((c0 & 0xE0) == 0xC0 && i + 1 < len) {
      cp = ((c0 & 0x1Fu) << 6) | (p[i + 1] & 0x3Fu);
      step = 2;
    } else if ((c0 & 0xF0) == 0xE0 && i + 2 < len) {
      cp = ((c0 & 0x0Fu) << 12) | ((p[i + 1] & 0x3Fu) << 6) | (p[i + 2] & 0x3Fu);
      step = 3;
    } else if ((c0 & 0xF8) == 0xF0 && i + 3 < len) {
      cp = ((c0 & 0x07u) << 18) | ((p[i + 1] & 0x3Fu) << 12) |
           ((p[i + 2] & 0x3Fu) << 6) | (p[i + 3] & 0x3Fu);
      step = 4;
    } else {
      cp = c0;
      step = 1;
    }
    i += step;
    if (cp < 0x10000) {
      emit16(static_cast<uint16_t>(cp));
    } else {
      uint32_t v = cp - 0x10000;
      emit16(static_cast<uint16_t>(0xD800 + (v >> 10)));
      emit16(static_cast<uint16_t>(0xDC00 + (v & 0x3FF)));
    }
  }
  return out;
}

#ifdef _WIN32
UINT CodePageFor(TextEncoding enc) {
  switch (enc) {
    case TextEncoding::Big5: return 950;
    case TextEncoding::Gbk: return 936;
    case TextEncoding::Gb18030: return 54936;
    case TextEncoding::ShiftJis: return 932;
    case TextEncoding::EucJp: return 20932;
    case TextEncoding::Iso2022Jp: return 50220;
    default: return CP_UTF8;
  }
}

std::string WinTranscodeToUtf8(const uint8_t* data, size_t len, UINT cp) {
  if (len == 0) return "";
  int wlen = MultiByteToWideChar(cp, 0, reinterpret_cast<const char*>(data),
                                 static_cast<int>(len), nullptr, 0);
  if (wlen <= 0) {
    throw std::runtime_error("MultiByteToWideChar failed for input encoding");
  }
  std::wstring wide(static_cast<size_t>(wlen), L'\0');
  MultiByteToWideChar(cp, 0, reinterpret_cast<const char*>(data),
                      static_cast<int>(len), wide.data(), wlen);
  int ulen = WideCharToMultiByte(CP_UTF8, 0, wide.data(), wlen, nullptr, 0, nullptr, nullptr);
  if (ulen <= 0) {
    throw std::runtime_error("WideCharToMultiByte(UTF-8) failed");
  }
  std::string out(static_cast<size_t>(ulen), '\0');
  WideCharToMultiByte(CP_UTF8, 0, wide.data(), wlen, out.data(), ulen, nullptr, nullptr);
  return out;
}

std::string WinTranscodeFromUtf8(std::string_view utf8, UINT cp) {
  if (utf8.empty()) return "";
  int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8.data(),
                                 static_cast<int>(utf8.size()), nullptr, 0);
  if (wlen <= 0) {
    throw std::runtime_error("MultiByteToWideChar(UTF-8) failed");
  }
  std::wstring wide(static_cast<size_t>(wlen), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(),
                      static_cast<int>(utf8.size()), wide.data(), wlen);
  int mlen = WideCharToMultiByte(cp, 0, wide.data(), wlen, nullptr, 0, nullptr, nullptr);
  if (mlen <= 0) {
    throw std::runtime_error("WideCharToMultiByte failed for output encoding");
  }
  std::string out(static_cast<size_t>(mlen), '\0');
  WideCharToMultiByte(cp, 0, wide.data(), wlen, out.data(), mlen, nullptr, nullptr);
  return out;
}
#else
const char* IconvNameFor(TextEncoding enc) {
  switch (enc) {
    case TextEncoding::Big5: return "BIG5";
    case TextEncoding::Gbk: return "GBK";
    case TextEncoding::Gb18030: return "GB18030";
    case TextEncoding::ShiftJis: return "CP932";
    case TextEncoding::EucJp: return "EUC-JP";
    case TextEncoding::Iso2022Jp: return "ISO-2022-JP";
    default: return "UTF-8";
  }
}

std::string IconvConvert(const char* src, size_t len, const char* from, const char* to) {
  if (len == 0) return "";
  iconv_t cd = iconv_open(to, from);
  if (cd == reinterpret_cast<iconv_t>(-1)) {
    throw std::runtime_error(std::string("iconv_open failed for ") + from + " -> " + to);
  }
  std::string out;
  out.resize(len * 2 + 64);
  char* inPtr = const_cast<char*>(src);
  size_t inLeft = len;
  size_t outUsed = 0;

  while (inLeft > 0) {
    if (out.size() - outUsed < 64) {
      out.resize(out.size() * 2);
    }
    char* outPtr = out.data() + outUsed;
    size_t outLeft = out.size() - outUsed;
    size_t res = iconv(cd, &inPtr, &inLeft, &outPtr, &outLeft);
    outUsed = out.size() - outLeft;
    if (res == static_cast<size_t>(-1)) {
      if (errno == E2BIG) {
        out.resize(out.size() * 2);
      } else {
        iconv_close(cd);
        throw std::runtime_error(std::string("iconv conversion error (") + from + " -> " + to + ")");
      }
    }
  }
  // Flush shift state
  while (true) {
    if (out.size() - outUsed < 16) out.resize(out.size() + 64);
    char* outPtr = out.data() + outUsed;
    size_t outLeft = out.size() - outUsed;
    size_t res = iconv(cd, nullptr, nullptr, &outPtr, &outLeft);
    outUsed = out.size() - outLeft;
    if (res == static_cast<size_t>(-1) && errno == E2BIG) continue;
    break;
  }
  iconv_close(cd);
  out.resize(outUsed);
  return out;
}
#endif

bool HasIso2022JpEscape(const uint8_t* p, size_t len) noexcept {
  for (size_t i = 0; i + 2 < len; ++i) {
    if (p[i] == 0x1B) {
      if ((p[i + 1] == 0x24 && (p[i + 2] == 0x42 || p[i + 2] == 0x40)) ||
          (p[i + 1] == 0x28 && (p[i + 2] == 0x42 || p[i + 2] == 0x4A || p[i + 2] == 0x49))) {
        return true;
      }
    }
  }
  return false;
}

int StructuralInvalidShiftJis(const uint8_t* p, size_t len) noexcept {
  int bad = 0;
  size_t i = 0;
  while (i < len) {
    uint8_t b0 = p[i];
    if (b0 < 0x80) { ++i; continue; }
    if (b0 >= 0xA1 && b0 <= 0xDF) { ++i; continue; }  // half-width katakana
    if ((b0 >= 0x81 && b0 <= 0x9F) || (b0 >= 0xE0 && b0 <= 0xFC)) {
      if (i + 1 >= len) break;
      uint8_t b1 = p[i + 1];
      if ((b1 >= 0x40 && b1 <= 0x7E) || (b1 >= 0x80 && b1 <= 0xFC)) {
        i += 2;
      } else {
        ++bad;
        ++i;
      }
    } else {
      ++bad;
      ++i;
    }
  }
  return bad;
}

int StructuralInvalidEucJp(const uint8_t* p, size_t len) noexcept {
  int bad = 0;
  size_t i = 0;
  while (i < len) {
    uint8_t b0 = p[i];
    if (b0 < 0x80) { ++i; continue; }
    if (b0 == 0x8E) {
      if (i + 1 >= len) break;
      uint8_t b1 = p[i + 1];
      if (b1 >= 0xA1 && b1 <= 0xDF) i += 2;
      else { ++bad; ++i; }
    } else if (b0 == 0x8F) {
      if (i + 2 >= len) break;
      if (p[i + 1] >= 0xA1 && p[i + 1] <= 0xFE && p[i + 2] >= 0xA1 && p[i + 2] <= 0xFE) i += 3;
      else { ++bad; ++i; }
    } else if (b0 >= 0xA1 && b0 <= 0xFE) {
      if (i + 1 >= len) break;
      uint8_t b1 = p[i + 1];
      if (b1 >= 0xA1 && b1 <= 0xFE) i += 2;
      else { ++bad; ++i; }
    } else {
      ++bad;
      ++i;
    }
  }
  return bad;
}

// Score decoded UTF-8 snippet for Traditional/Simplified Chinese vs Japanese heuristic.
enum class ScoreMode { Big5, Gb, Japanese, Neutral };

int ScoreCjkUtf8(const std::string& utf8, ScoreMode mode) {
  int score = 0;
  const uint8_t* p = reinterpret_cast<const uint8_t*>(utf8.data());
  size_t n = utf8.size();
  size_t i = 0;
  int kanaCount = 0;
  while (i < n) {
    uint8_t c0 = p[i];
    if (c0 < 0x80) {
      if (c0 == '\n' || c0 == '\r' || c0 == '\t' || (c0 >= 0x20 && c0 <= 0x7E)) {
        score += 1;
      } else if (c0 < 0x20) {
        score -= 10;
      }
      ++i;
      continue;
    }
    uint32_t cp = 0;
    size_t step = 1;
    if ((c0 & 0xE0) == 0xC0 && i + 1 < n) {
      cp = ((c0 & 0x1Fu) << 6) | (p[i + 1] & 0x3Fu);
      step = 2;
    } else if ((c0 & 0xF0) == 0xE0 && i + 2 < n) {
      cp = ((c0 & 0x0Fu) << 12) | ((p[i + 1] & 0x3Fu) << 6) | (p[i + 2] & 0x3Fu);
      step = 3;
    } else if ((c0 & 0xF8) == 0xF0 && i + 3 < n) {
      cp = ((c0 & 0x07u) << 18) | ((p[i + 1] & 0x3Fu) << 12) |
           ((p[i + 2] & 0x3Fu) << 6) | (p[i + 3] & 0x3Fu);
      step = 4;
    }
    i += step;
    if (cp == 0xFFFD) {
      score -= 20;
    } else if (cp >= 0x3040 && cp <= 0x30FF) {
      ++kanaCount;
      // Reward Hiragana/Katakana heavily for Japanese decoding, mildly otherwise
      score += (mode == ScoreMode::Japanese || mode == ScoreMode::Neutral) ? 8 : -2;
    } else if (cp >= 0xFF65 && cp <= 0xFF9F) {
      // Half-width katakana often appears from misdecoded Big5/GBK bytes!
      score += (mode == ScoreMode::Japanese) ? -1 : -8;
    } else if ((cp >= 0x4E00 && cp <= 0x9FFF) || (cp >= 0x3000 && cp <= 0x303F) ||
               (cp >= 0xFF00 && cp <= 0xFFEF)) {
      score += 3;
      if (cp == 0x7684 || cp == 0x662F || cp == 0x4E0D || cp == 0x4E86 || cp == 0x5728) {
        score += (mode == ScoreMode::Japanese) ? 2 : 4;  // 的 是 不 了 在
      } else if (mode == ScoreMode::Big5 || mode == ScoreMode::Neutral) {
        if (cp == 0x9019 || cp == 0x70BA || cp == 0x5011 || cp == 0x500B || cp == 0x8AAA || cp == 0x6642) {
          score += 5;  // 這 為 們 個 說 時
        } else if (cp == 0x8FD9 || cp == 0x4E3A || cp == 0x4EEC || cp == 0x4E2A || cp == 0x8BF4 || cp == 0x65F6) {
          score -= 3;  // 这 为 们 个 说 时
        }
      } else if (mode == ScoreMode::Gb) {
        if (cp == 0x8FD9 || cp == 0x4E3A || cp == 0x4EEC || cp == 0x4E2A || cp == 0x8BF4 || cp == 0x65F6) {
          score += 5;
        }
      }
    } else if (cp >= 0xE000 && cp <= 0xF8FF) {
      score -= 8;  // private use
    }
  }
  if (mode == ScoreMode::Japanese && kanaCount == 0) {
    // Without any kana, avoid beating valid Big5/GBK on pure Chinese text
    score -= 12;
  }
  return score;
}

}  // namespace

const char* EncodingName(TextEncoding enc) noexcept {
  switch (enc) {
    case TextEncoding::Auto: return "auto";
    case TextEncoding::Same: return "same";
    case TextEncoding::Utf8: return "utf-8";
    case TextEncoding::Utf16Le: return "utf-16le";
    case TextEncoding::Utf16Be: return "utf-16be";
    case TextEncoding::Big5: return "big5";
    case TextEncoding::Gbk: return "gbk";
    case TextEncoding::Gb18030: return "gb18030";
    case TextEncoding::ShiftJis: return "shift_jis";
    case TextEncoding::EucJp: return "euc-jp";
    case TextEncoding::Iso2022Jp: return "iso-2022-jp";
  }
  return "utf-8";
}

bool ParseEncodingName(const std::string& name, TextEncoding& out) noexcept {
  std::string s = ToLowerAscii(name);
  if (s == "auto") { out = TextEncoding::Auto; return true; }
  if (s == "same") { out = TextEncoding::Same; return true; }
  if (s == "utf8" || s == "utf-8") { out = TextEncoding::Utf8; return true; }
  if (s == "utf16" || s == "utf-16" || s == "utf16le" || s == "utf-16le") { out = TextEncoding::Utf16Le; return true; }
  if (s == "utf16be" || s == "utf-16be") { out = TextEncoding::Utf16Be; return true; }
  if (s == "big5" || s == "cp950" || s == "big5-hkscs") { out = TextEncoding::Big5; return true; }
  if (s == "gbk" || s == "cp936" || s == "gb2312") { out = TextEncoding::Gbk; return true; }
  if (s == "gb18030" || s == "cp54936") { out = TextEncoding::Gb18030; return true; }
  if (s == "shift_jis" || s == "shift-jis" || s == "sjis" || s == "cp932" || s == "ms932") { out = TextEncoding::ShiftJis; return true; }
  if (s == "euc-jp" || s == "eucjp" || s == "cp20932") { out = TextEncoding::EucJp; return true; }
  if (s == "iso-2022-jp" || s == "jis" || s == "cp50220") { out = TextEncoding::Iso2022Jp; return true; }
  return false;
}

DetectedEncoding DetectEncoding(const uint8_t* data, size_t len) {
  if (len >= 3 && data[0] == 0xEF && data[1] == 0xBB && data[2] == 0xBF) {
    return DetectedEncoding{TextEncoding::Utf8, true, 3};
  }
  if (len >= 2 && data[0] == 0xFF && data[1] == 0xFE) {
    return DetectedEncoding{TextEncoding::Utf16Le, true, 2};
  }
  if (len >= 2 && data[0] == 0xFE && data[1] == 0xFF) {
    return DetectedEncoding{TextEncoding::Utf16Be, true, 2};
  }
  if (len == 0) {
    return DetectedEncoding{TextEncoding::Utf8, false, 0};
  }

  // ISO-2022-JP uses distinctive 7-bit ESC sequences (valid ASCII bytes, so check before IsValidUtf8)
  if (HasIso2022JpEscape(data, std::min<size_t>(len, 4096))) {
    return DetectedEncoding{TextEncoding::Iso2022Jp, false, 0};
  }

  // Heuristic for UTF-16 without BOM: check NUL byte parity
  size_t nulEven = 0, nulOdd = 0;
  size_t pairs = std::min<size_t>(len / 2, 1024);
  for (size_t i = 0; i < pairs; ++i) {
    if (data[2 * i] == 0) ++nulEven;
    if (data[2 * i + 1] == 0) ++nulOdd;
  }
  if (pairs >= 4) {
    if (nulOdd > pairs / 4 && nulEven < nulOdd / 4) {
      return DetectedEncoding{TextEncoding::Utf16Le, false, 0};
    }
    if (nulEven > pairs / 4 && nulOdd < nulEven / 4) {
      return DetectedEncoding{TextEncoding::Utf16Be, false, 0};
    }
  }

  if (IsValidUtf8(data, len)) {
    return DetectedEncoding{TextEncoding::Utf8, false, 0};
  }

  // Score Big5 vs GBK/GB18030 vs Shift_JIS vs EUC-JP vs UTF-16LE/BE no-BOM
  bool hasGb18030 = false;
  size_t sampleLen = std::min<size_t>(len, 4096);
  auto scoreCandidate = [&](TextEncoding enc, int invalidPenalty, ScoreMode mode) -> int {
    int s = -invalidPenalty * 100;
    try {
      std::string u = DecodeToUtf8(data, sampleLen, enc);
      s += ScoreCjkUtf8(u, mode);
    } catch (...) {
      s -= 100000;
    }
    return s;
  };

  int badBig5 = StructuralInvalid(data, sampleLen, true, nullptr);
  int badGb = StructuralInvalid(data, sampleLen, false, &hasGb18030);
  int badSjis = StructuralInvalidShiftJis(data, sampleLen);
  int badEucJp = StructuralInvalidEucJp(data, sampleLen);
  TextEncoding gbEnc = hasGb18030 ? TextEncoding::Gb18030 : TextEncoding::Gbk;

  int scoreBig5 = scoreCandidate(TextEncoding::Big5, badBig5, ScoreMode::Big5);
  int scoreGb = scoreCandidate(gbEnc, badGb, ScoreMode::Gb);
  int scoreSjis = scoreCandidate(TextEncoding::ShiftJis, badSjis, ScoreMode::Japanese);
  int scoreEucJp = scoreCandidate(TextEncoding::EucJp, badEucJp, ScoreMode::Japanese);

  TextEncoding bestEnc = TextEncoding::Big5;
  int bestScore = scoreBig5;
  if (scoreGb > bestScore) { bestScore = scoreGb; bestEnc = gbEnc; }
  if (scoreSjis > bestScore) { bestScore = scoreSjis; bestEnc = TextEncoding::ShiftJis; }
  if (scoreEucJp > bestScore) { bestScore = scoreEucJp; bestEnc = TextEncoding::EucJp; }

  if ((len % 2) == 0 && len >= 4) {
    size_t u16Sample = sampleLen & ~static_cast<size_t>(1);
    std::string u16le = DecodeUtf16ToUtf8(data, u16Sample, false);
    std::string u16be = DecodeUtf16ToUtf8(data, u16Sample, true);
    int sLe = ScoreCjkUtf8(u16le, ScoreMode::Neutral);
    int sBe = ScoreCjkUtf8(u16be, ScoreMode::Neutral);
    if (sLe > bestScore) { bestScore = sLe; bestEnc = TextEncoding::Utf16Le; }
    if (sBe > bestScore) { bestScore = sBe; bestEnc = TextEncoding::Utf16Be; }
  }

  return DetectedEncoding{bestEnc, false, 0};
}

std::string DecodeToUtf8(const uint8_t* data, size_t len, TextEncoding enc) {
  if (enc == TextEncoding::Utf8) {
    return std::string(reinterpret_cast<const char*>(data), len);
  }
  if (enc == TextEncoding::Utf16Le) {
    return DecodeUtf16ToUtf8(data, len, false);
  }
  if (enc == TextEncoding::Utf16Be) {
    return DecodeUtf16ToUtf8(data, len, true);
  }
#ifdef _WIN32
  return WinTranscodeToUtf8(data, len, CodePageFor(enc));
#else
  return IconvConvert(reinterpret_cast<const char*>(data), len, IconvNameFor(enc), "UTF-8");
#endif
}

std::string EncodeFromUtf8(std::string_view utf8, TextEncoding enc, bool writeBom) {
  if (enc == TextEncoding::Utf8) {
    if (!writeBom) return std::string(utf8);
    std::string out;
    out.reserve(utf8.size() + 3);
    out.append("\xEF\xBB\xBF", 3);
    out.append(utf8);
    return out;
  }
  if (enc == TextEncoding::Utf16Le) {
    return EncodeUtf8ToUtf16(utf8, false, writeBom);
  }
  if (enc == TextEncoding::Utf16Be) {
    return EncodeUtf8ToUtf16(utf8, true, writeBom);
  }
#ifdef _WIN32
  return WinTranscodeFromUtf8(utf8, CodePageFor(enc));
#else
  return IconvConvert(utf8.data(), utf8.size(), "UTF-8", IconvNameFor(enc));
#endif
}

bool PathsMatch(const std::string& a, const std::string& b) {
  if (a.empty() || b.empty()) return false;
  if (a == b) return true;
#ifdef _WIN32
  wchar_t fa[MAX_PATH * 4], fb[MAX_PATH * 4];
  DWORD na = GetFullPathNameW(Utf8ToWide(a).c_str(), sizeof(fa) / sizeof(fa[0]), fa, nullptr);
  DWORD nb = GetFullPathNameW(Utf8ToWide(b).c_str(), sizeof(fb) / sizeof(fb[0]), fb, nullptr);
  if (na > 0 && nb > 0) {
    return _wcsicmp(fa, fb) == 0;
  }
  return false;
#else
  struct stat sa, sb;
  if (::stat(a.c_str(), &sa) == 0 && ::stat(b.c_str(), &sb) == 0) {
    return sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
  }
  return false;
#endif
}

void TranscodeFileToUtf8(FILE* fin, TextEncoding enc, size_t bomBytes, FILE* foutUtf8) {
  std::fseek(fin, static_cast<long>(bomBytes), SEEK_SET);
  const size_t kBlock = 1024 * 1024;
  std::vector<uint8_t> buf(kBlock);
  std::vector<uint8_t> carry;

  while (true) {
    size_t got = std::fread(buf.data(), 1, kBlock, fin);
    if (got == 0) break;
    const bool eof = (got < kBlock) && std::feof(fin);

    std::vector<uint8_t> work;
    const uint8_t* ptr = buf.data();
    size_t len = got;
    if (!carry.empty()) {
      work.reserve(carry.size() + got);
      work.insert(work.end(), carry.begin(), carry.end());
      work.insert(work.end(), buf.data(), buf.data() + got);
      carry.clear();
      ptr = work.data();
      len = work.size();
    }

    size_t safeLen = len;
    if (!eof) {
      if (enc == TextEncoding::Utf16Le || enc == TextEncoding::Utf16Be) {
        safeLen &= ~static_cast<size_t>(1);
        if (safeLen >= 2) {
          uint16_t last = (enc == TextEncoding::Utf16Be)
                              ? static_cast<uint16_t>((ptr[safeLen - 2] << 8) | ptr[safeLen - 1])
                              : static_cast<uint16_t>(ptr[safeLen - 2] | (ptr[safeLen - 1] << 8));
          if (last >= 0xD800 && last <= 0xDBFF) safeLen -= 2;
        }
      } else if (enc == TextEncoding::Big5 || enc == TextEncoding::Gbk || enc == TextEncoding::Gb18030) {
        // Walk from start of block to ensure we don't cut a 2-byte or 4-byte MBCS char
        size_t pos = 0;
        while (pos < len) {
          uint8_t b0 = ptr[pos];
          if (b0 < 0x80) {
            ++pos;
          } else if (enc == TextEncoding::Gb18030 && pos + 1 < len &&
                     ptr[pos + 1] >= 0x30 && ptr[pos + 1] <= 0x39) {
            if (pos + 4 > len) break;
            pos += 4;
          } else {
            if (pos + 2 > len) break;
            pos += 2;
          }
        }
        safeLen = pos;
      } else if (enc == TextEncoding::ShiftJis) {
        size_t pos = 0;
        while (pos < len) {
          uint8_t b0 = ptr[pos];
          if (b0 < 0x80 || (b0 >= 0xA1 && b0 <= 0xDF)) {
            ++pos;
          } else {
            if (pos + 2 > len) break;
            pos += 2;
          }
        }
        safeLen = pos;
      } else if (enc == TextEncoding::EucJp) {
        size_t pos = 0;
        while (pos < len) {
          uint8_t b0 = ptr[pos];
          if (b0 < 0x80) {
            ++pos;
          } else if (b0 == 0x8F) {
            if (pos + 3 > len) break;
            pos += 3;
          } else {
            if (pos + 2 > len) break;
            pos += 2;
          }
        }
        safeLen = pos;
      } else if (enc == TextEncoding::Iso2022Jp) {
        // Avoid splitting an ESC sequence or ending mid-JIS pair by backing up to the last newline or ESC(B
        size_t cut = len;
        while (cut > 0 && ptr[cut - 1] != '\n') --cut;
        if (cut > 0) safeLen = cut;
      }
    }

    if (safeLen < len) {
      carry.assign(ptr + safeLen, ptr + len);
    }
    if (safeLen > 0) {
      std::string utf8 = DecodeToUtf8(ptr, safeLen, enc);
      if (!utf8.empty() && std::fwrite(utf8.data(), 1, utf8.size(), foutUtf8) != utf8.size()) {
        throw std::runtime_error("Failed writing temporary UTF-8 buffer");
      }
    }
    if (eof) break;
  }
  if (!carry.empty()) {
    std::string utf8 = DecodeToUtf8(carry.data(), carry.size(), enc);
    if (!utf8.empty() && std::fwrite(utf8.data(), 1, utf8.size(), foutUtf8) != utf8.size()) {
      throw std::runtime_error("Failed writing final temporary UTF-8 buffer");
    }
  }
}

void TranscodeFileFromUtf8(FILE* finUtf8, TextEncoding enc, bool writeBom, FILE* fout) {
  if (writeBom && (enc == TextEncoding::Utf8 || enc == TextEncoding::Utf16Le || enc == TextEncoding::Utf16Be)) {
    std::string bom = EncodeFromUtf8("", enc, true);
    if (!bom.empty()) std::fwrite(bom.data(), 1, bom.size(), fout);
  }

  const size_t kBlock = 1024 * 1024;
  std::vector<char> buf(kBlock);
  std::string carry;
  while (true) {
    size_t got = std::fread(buf.data(), 1, kBlock, finUtf8);
    if (got == 0) break;
    const bool eof = (got < kBlock) && std::feof(finUtf8);

    std::string work;
    const char* ptr = buf.data();
    size_t len = got;
    if (!carry.empty()) {
      work.reserve(carry.size() + got);
      work.append(carry);
      work.append(buf.data(), got);
      carry.clear();
      ptr = work.data();
      len = work.size();
    }

    size_t safeLen = len;
    if (!eof) {
      // Back up past any incomplete trailing UTF-8 sequence
      size_t back = 0;
      while (back < 4 && safeLen > back &&
             (static_cast<uint8_t>(ptr[safeLen - 1 - back]) & 0xC0) == 0x80) {
        ++back;
      }
      if (safeLen > back) {
        uint8_t lead = static_cast<uint8_t>(ptr[safeLen - 1 - back]);
        size_t need = 1;
        if ((lead & 0xE0) == 0xC0) need = 2;
        else if ((lead & 0xF0) == 0xE0) need = 3;
        else if ((lead & 0xF8) == 0xF0) need = 4;
        if (back + 1 < need) {
          safeLen -= (back + 1);
        }
      }
    }
    if (safeLen < len) {
      carry.assign(ptr + safeLen, len - safeLen);
    }
    if (safeLen > 0) {
      std::string outBytes = EncodeFromUtf8(std::string_view(ptr, safeLen), enc, false);
      if (!outBytes.empty() && std::fwrite(outBytes.data(), 1, outBytes.size(), fout) != outBytes.size()) {
        throw std::runtime_error("Failed writing transcoded output");
      }
    }
    if (eof) break;
  }
  if (!carry.empty()) {
    std::string outBytes = EncodeFromUtf8(carry, enc, false);
    if (!outBytes.empty() && std::fwrite(outBytes.data(), 1, outBytes.size(), fout) != outBytes.size()) {
      throw std::runtime_error("Failed writing final transcoded output");
    }
  }
}

}  // namespace opencc_plus
