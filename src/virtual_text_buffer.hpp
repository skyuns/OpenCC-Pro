#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace opencc_plus {

// Pure C++20 sliding-window buffer for large text editing/viewing without Win32 headers.
// Splits both multi-short-line files and super-long single lines into surrogate-safe units.
struct VirtualTextBuffer {
  static constexpr size_t kVirtualThresholdChars = 200 * 1024;
  static constexpr size_t kVirtualThresholdLines = 3000;
  static constexpr size_t kMaxUnitChars = 4096;
  static constexpr size_t kSliceMaxUnits = 1000;
  static constexpr size_t kSliceMaxChars = 64 * 1024;

  bool active = false;
  std::wstring fullText;
  size_t utf8Bytes = 0;
  bool usesCrlf = false;
  std::vector<size_t> units;
  size_t topUnit = 0;
  size_t sliceStartChar = 0;
  size_t sliceEndChar = 0;
  bool sliceDirty = false;
  bool allSelected = false;

  static size_t ComputeUtf8ByteLen(std::wstring_view w) {
    size_t bytes = 0;
    size_t i = 0;
    const size_t n = w.size();
    while (i < n) {
      uint32_t c = static_cast<uint32_t>(w[i]);
      if constexpr (sizeof(wchar_t) == 2) {
        if (c >= 0xD800 && c <= 0xDBFF && i + 1 < n) {
          uint32_t low = static_cast<uint32_t>(w[i + 1]);
          if (low >= 0xDC00 && low <= 0xDFFF) {
            bytes += 4;
            i += 2;
            continue;
          }
        }
        if (c < 0x80) bytes += 1;
        else if (c < 0x800) bytes += 2;
        else bytes += 3;
      } else {
        if (c < 0x80) bytes += 1;
        else if (c < 0x800) bytes += 2;
        else if (c < 0x10000) bytes += 3;
        else bytes += 4;
      }
      ++i;
    }
    return bytes;
  }

  static bool ShouldActivate(std::wstring_view w) {
    if (w.size() > kVirtualThresholdChars) return true;
    size_t newlines = 0;
    for (wchar_t ch : w) {
      if (ch == L'\n') {
        if (++newlines > kVirtualThresholdLines) return true;
      }
    }
    return false;
  }

  void Clear() {
    active = false;
    fullText.clear();
    fullText.shrink_to_fit();
    utf8Bytes = 0;
    usesCrlf = false;
    units.clear();
    units.shrink_to_fit();
    topUnit = 0;
    sliceStartChar = 0;
    sliceEndChar = 0;
    sliceDirty = false;
    allSelected = false;
  }

  void RebuildUnits() {
    units.clear();
    utf8Bytes = ComputeUtf8ByteLen(fullText);
    const size_t n = fullText.size();
    if (n == 0) {
      topUnit = 0;
      sliceStartChar = 0;
      sliceEndChar = 0;
      return;
    }
    units.push_back(0);
    size_t unitStart = 0;
    for (size_t i = 0; i < n; ++i) {
      if (fullText[i] == L'\n') {
        size_t nextStart = i + 1;
        if (nextStart < n) {
          units.push_back(nextStart);
          unitStart = nextStart;
        }
      } else if (i + 1 - unitStart >= kMaxUnitChars) {
        size_t split = i + 1;
        if (split < n) {
          if constexpr (sizeof(wchar_t) == 2) {
            uint32_t prev = static_cast<uint32_t>(fullText[split - 1]);
            if (prev >= 0xD800 && prev <= 0xDBFF) {
              // Avoid splitting a UTF-16 surrogate pair across unit boundaries.
              if (split + 1 < n) {
                ++split;
                ++i;
              } else if (split - 1 > unitStart) {
                --split;
              }
            }
          }
          // Avoid splitting \r\n pair.
          if (split > unitStart && split < n &&
              fullText[split - 1] == L'\r' && fullText[split] == L'\n') {
            if (split + 1 < n) {
              ++split;
              ++i;
            } else if (split - 1 > unitStart) {
              --split;
            }
          }
          if (split < n && split > unitStart) {
            units.push_back(split);
            unitStart = split;
          }
        }
      }
    }
    if (topUnit >= units.size()) {
      topUnit = units.size() - 1;
    }
  }

  void SetFullText(std::wstring text, bool forceVirtual = false) {
    usesCrlf = (text.find(L"\r\n") != std::wstring::npos);
    fullText = std::move(text);
    active = forceVirtual || ShouldActivate(fullText);
    topUnit = 0;
    sliceStartChar = 0;
    sliceEndChar = 0;
    sliceDirty = false;
    allSelected = false;
    RebuildUnits();
  }

  size_t MaxTopUnit(size_t visibleUnits) const {
    if (units.empty() || fullText.empty()) return 0;
    size_t byUnits = (units.size() > visibleUnits) ? (units.size() - visibleUnits) : 0;
    // Also ensure GetSliceAt(maxTop) reaches fullText.size() within kSliceMaxChars
    // (needed when units are large, e.g. super-long single-line files).
    const size_t endPos = fullText.size();
    size_t byChars = units.size() - 1;
    while (byChars > 0 && (endPos - units[byChars - 1]) <= kSliceMaxChars &&
           (units.size() - (byChars - 1)) <= kSliceMaxUnits) {
      --byChars;
    }
    return std::max(byUnits, byChars);
  }

  std::wstring GetSliceAt(size_t newTopUnit) {
    if (units.empty() || fullText.empty()) {
      topUnit = 0;
      sliceStartChar = 0;
      sliceEndChar = 0;
      return L"";
    }
    if (newTopUnit >= units.size()) newTopUnit = units.size() - 1;
    topUnit = newTopUnit;
    sliceStartChar = units[topUnit];

    size_t u = topUnit + 1;
    while (u < units.size() && (u - topUnit) < kSliceMaxUnits) {
      size_t candEnd = (u + 1 < units.size()) ? units[u + 1] : fullText.size();
      if (candEnd - sliceStartChar > kSliceMaxChars) break;
      ++u;
    }
    // Always include at least the starting unit (u >= topUnit + 1).
    sliceEndChar = (u < units.size()) ? units[u] : fullText.size();
    return fullText.substr(sliceStartChar, sliceEndChar - sliceStartChar);
  }

  std::wstring NormalizeEol(const std::wstring& s) const {
    std::wstring out;
    out.reserve(s.size() + (usesCrlf ? s.size() / 32 : 0));
    for (size_t i = 0; i < s.size(); ++i) {
      if (s[i] == L'\r') {
        if (i + 1 < s.size() && s[i + 1] == L'\n') ++i;
        if (usesCrlf) out.append(L"\r\n");
        else out.push_back(L'\n');
      } else if (s[i] == L'\n') {
        if (usesCrlf) out.append(L"\r\n");
        else out.push_back(L'\n');
      } else {
        out.push_back(s[i]);
      }
    }
    return out;
  }

  void CommitSliceEdit(const std::wstring& editedFromRichEdit) {
    if (sliceStartChar > fullText.size()) sliceStartChar = fullText.size();
    if (sliceEndChar > fullText.size()) sliceEndChar = fullText.size();
    if (sliceEndChar < sliceStartChar) sliceEndChar = sliceStartChar;

    std::wstring normalized = NormalizeEol(editedFromRichEdit);
    fullText.replace(sliceStartChar, sliceEndChar - sliceStartChar, normalized);
    sliceEndChar = sliceStartChar + normalized.size();
    sliceDirty = false;
    allSelected = false;
    RebuildUnits();

    // Keep topUnit aligned near the edited sliceStartChar.
    if (!units.empty()) {
      auto it = std::upper_bound(units.begin(), units.end(), sliceStartChar);
      size_t idx = (it == units.begin()) ? 0 : static_cast<size_t>((it - units.begin()) - 1);
      topUnit = std::min(idx, units.size() - 1);
    } else {
      topUnit = 0;
    }
  }

  void SpliceAt(size_t globalStart, size_t globalEnd, std::wstring_view insertText) {
    if (globalStart > fullText.size()) globalStart = fullText.size();
    if (globalEnd > fullText.size()) globalEnd = fullText.size();
    if (globalEnd < globalStart) globalEnd = globalStart;
    if (insertText.find(L"\r\n") != std::wstring_view::npos) usesCrlf = true;
    fullText.replace(globalStart, globalEnd - globalStart, insertText);
    sliceDirty = false;
    allSelected = false;
    RebuildUnits();
  }
};

}  // namespace opencc_plus
