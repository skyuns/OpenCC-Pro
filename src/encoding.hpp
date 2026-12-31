#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>

namespace opencc_plus {

enum class TextEncoding {
  Auto,
  Same,
  Utf8,
  Utf16Le,
  Utf16Be,
  Big5,
  Gbk,
  Gb18030,
  ShiftJis,
  EucJp,
  Iso2022Jp,
};

struct DetectedEncoding {
  TextEncoding encoding = TextEncoding::Utf8;
  bool hasBom = false;
  size_t bomBytes = 0;
};

const char* EncodingName(TextEncoding enc) noexcept;
bool ParseEncodingName(const std::string& name, TextEncoding& out) noexcept;

// Detects encoding from a leading sample buffer (up to e.g. 64 KB).
DetectedEncoding DetectEncoding(const uint8_t* data, size_t len);

// Converts arbitrary encoded bytes into UTF-8 string.
std::string DecodeToUtf8(const uint8_t* data, size_t len, TextEncoding enc);

// Converts UTF-8 bytes into the target encoding (optionally prepending BOM for UTF-8/UTF-16).
std::string EncodeFromUtf8(std::string_view utf8, TextEncoding enc, bool writeBom);

// Helper: checks if two paths likely refer to the same file for --in-place handling.
bool PathsMatch(const std::string& a, const std::string& b);

// Converts a FILE* from `inEnc` (skipping BOM if detected) to a temporary UTF-8 FILE* or string.
// For fast UTF-8 -> UTF-8 streaming, callers skip transcoding entirely.
void TranscodeFileToUtf8(FILE* fin, TextEncoding enc, size_t bomBytes, FILE* foutUtf8);
void TranscodeFileFromUtf8(FILE* finUtf8, TextEncoding enc, bool writeBom, FILE* fout);

}  // namespace opencc_plus
