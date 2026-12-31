#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace opencc_plus {

struct JiebaRune {
  uint32_t rune;
  uint32_t offset;
  uint32_t len;
};

struct JiebaScratch {
  std::vector<JiebaRune> runes;
  std::vector<double> dpWeight;
  std::vector<uint32_t> dpLen;
  std::vector<uint8_t> dpIsDict;
  std::vector<uint32_t> mpStart;  // rune index relative to range
  std::vector<uint32_t> mpLen;
  std::vector<uint8_t> hmmStatus;
  std::vector<int32_t> hmmPath;
  std::vector<double> hmmWeight;
};

class FastJieba {
 public:
  FastJieba(const std::string& dictPath, const std::string& modelPath,
            const std::string& userDictPath = "");

  static std::unique_ptr<FastJieba> FromMemory(
      const std::string& dictData, bool dictIsOcd2, const std::string& dictLabel,
      const std::string& modelData, const std::string& modelLabel,
      const std::string& userDictData = "");

  // Segments UTF-8 text and invokes cb(std::string_view segment) for every emitted token.
  // Exact behavioral parity with cppjieba MixSegment (hmm=true) used by OpenCC jieba plugin.
  template <typename Callback>
  void Segment(std::string_view text, JiebaScratch& scratch, Callback&& cb) const {
    if (text.empty()) return;
    scratch.runes.clear();
    if (scratch.runes.capacity() < text.size() / 2) {
      scratch.runes.reserve(text.size() / 2 + 16);
    }
    const char* p = text.data();
    const size_t total = text.size();
    for (size_t i = 0; i < total;) {
      uint8_t c0 = static_cast<uint8_t>(p[i]);
      uint32_t r = 0;
      uint32_t l = 0;
      if (!(c0 & 0x80)) {
        r = c0;
        l = 1;
      } else if (c0 <= 0xDF && i + 1 < total) {
        r = (static_cast<uint32_t>(c0 & 0x1F) << 6) |
            static_cast<uint32_t>(static_cast<uint8_t>(p[i + 1]) & 0x3F);
        l = 2;
      } else if (c0 <= 0xEF && i + 2 < total) {
        r = (static_cast<uint32_t>(c0 & 0x0F) << 12) |
            (static_cast<uint32_t>(static_cast<uint8_t>(p[i + 1]) & 0x3F) << 6) |
            static_cast<uint32_t>(static_cast<uint8_t>(p[i + 2]) & 0x3F);
        l = 3;
      } else if (c0 <= 0xF7 && i + 3 < total) {
        r = (static_cast<uint32_t>(c0 & 0x07) << 18) |
            (static_cast<uint32_t>(static_cast<uint8_t>(p[i + 1]) & 0x3F) << 12) |
            (static_cast<uint32_t>(static_cast<uint8_t>(p[i + 2]) & 0x3F) << 6) |
            static_cast<uint32_t>(static_cast<uint8_t>(p[i + 3]) & 0x3F);
        l = 4;
      } else {
        // Invalid UTF-8 fallback: mirror cppjieba PreFilter failure by returning empty
        // (or emitting raw remaining bytes safely - let's match cppjieba no-op or handle cleanly).
        return;
      }
      scratch.runes.push_back(JiebaRune{r, static_cast<uint32_t>(i), l});
      i += l;
    }

    const size_t n = scratch.runes.size();
    const JiebaRune* rs = scratch.runes.data();
    size_t cursor = 0;
    while (cursor < n) {
      size_t start = cursor;
      while (cursor < n) {
        if (IsSeparator(rs[cursor].rune)) {
          if (cursor == start) {
            ++cursor;
          }
          break;
        }
        ++cursor;
      }
      CutRange(p, rs + start, cursor - start, scratch, cb);
    }
  }

  size_t MaxWordRunes() const noexcept { return maxWordRunes_; }

 private:
  static constexpr double kMinDouble = -3.14e+100;
  static constexpr size_t kMaxWordLength = 512;
  enum Status { kB = 0, kE = 1, kM = 2, kS = 3, kStatusSum = 4 };

  struct Edge {
    uint32_t rune = 0;
    int32_t child = -1;
  };

  struct Node {
    uint32_t edgeStart = 0;
    uint16_t edgeCount = 0;
    uint8_t hasVal = 0;
    uint8_t pad = 0;
    double weight = 0.0;
  };

  static bool IsSeparator(uint32_t r) noexcept {
    return r == ' ' || r == '\t' || r == '\n' || r == 0xFF0C || r == 0x3002;
  }

  bool IsSingleUserWord(uint32_t r) const noexcept {
    if (r < 65536) return isSingleUserBmp_[r] != 0;
    return singleUserNonBmp_.find(r) != singleUserNonBmp_.end();
  }

  double GetEmit(int y, uint32_t r) const noexcept {
    if (r < 65536) return emitBmp_[y][r];
    auto it = emitNonBmp_[y].find(r);
    return it == emitNonBmp_[y].end() ? kMinDouble : it->second;
  }

  FastJieba() = default;
  int32_t FindChild(const Node& node, uint32_t r) const noexcept;
  void LoadDict(const std::string& dictPath, const std::string& userDictPath = "");
  void LoadDictFromData(const std::string& dictData, bool isOcd2, const std::string& dictLabel,
                        const std::string& userDictData = "");
  void LoadHmmModel(const std::string& modelPath);
  void LoadHmmModelFromData(const std::string& content, const std::string& modelLabel);

  template <typename Callback>
  void CutRange(const char* base, const JiebaRune* rs, size_t n,
                JiebaScratch& scratch, Callback&& cb) const {
    if (n == 0) return;
    if (n == 1) {
      cb(std::string_view(base + rs[0].offset, rs[0].len));
      return;
    }

    if (scratch.dpWeight.size() < n) {
      scratch.dpWeight.resize(n);
      scratch.dpLen.resize(n);
      scratch.dpIsDict.resize(n);
    }

    // Combined forward Trie walk inside backward DP loop (identical to cppjieba Find+CalcDP)
    for (size_t i = n; i-- > 0;) {
      double bestW = kMinDouble;
      uint32_t bestL = 1;
      uint8_t bestDict = 0;

      const uint32_t r0 = rs[i].rune;
      double tailW = (i + 1 < n) ? scratch.dpWeight[i + 1] : 0.0;
      double w0 = minWeight_;
      uint8_t has0 = 0;
      int32_t nodeId = -1;

      if (r0 < 65536) {
        if (hasSingleBmp_[r0]) {
          w0 = singleWeightBmp_[r0];
          has0 = 1;
        }
        nodeId = multiRootBmp_[r0];
      } else {
        auto sit = singleNonBmp_.find(r0);
        if (sit != singleNonBmp_.end()) {
          w0 = sit->second;
          has0 = 1;
        }
        auto mit = multiRootNonBmp_.find(r0);
        if (mit != multiRootNonBmp_.end()) {
          nodeId = mit->second;
        }
      }

      double val0 = tailW + w0;
      if (val0 > bestW) {
        bestW = val0;
        bestL = 1;
        bestDict = has0;
      }

      if (nodeId >= 0) {
        const size_t maxJ = (n - i < kMaxWordLength) ? n : (i + kMaxWordLength);
        for (size_t j = i + 1; j < maxJ; ++j) {
          const Node& node = nodes_[nodeId];
          if (node.edgeCount == 0) break;
          int32_t next = FindChild(node, rs[j].rune);
          if (next < 0) break;
          nodeId = next;
          const Node& nn = nodes_[nodeId];
          if (nn.hasVal) {
            double val = ((j + 1 < n) ? scratch.dpWeight[j + 1] : 0.0) + nn.weight;
            if (val > bestW) {
              bestW = val;
              bestL = static_cast<uint32_t>(j - i + 1);
              bestDict = 1;
            }
          }
        }
      }

      scratch.dpWeight[i] = bestW;
      scratch.dpLen[i] = bestL;
      scratch.dpIsDict[i] = bestDict;
    }

    // Reconstruct MP tokens into flat arrays
    scratch.mpStart.clear();
    scratch.mpLen.clear();
    for (size_t i = 0; i < n;) {
      uint32_t len = scratch.dpIsDict[i] ? scratch.dpLen[i] : 1;
      scratch.mpStart.push_back(static_cast<uint32_t>(i));
      scratch.mpLen.push_back(len);
      i += len;
    }

    auto emitSpan = [&](size_t s, size_t l) {
      uint32_t byteOff = rs[s].offset;
      uint32_t byteEnd = rs[s + l - 1].offset + rs[s + l - 1].len;
      cb(std::string_view(base + byteOff, byteEnd - byteOff));
    };

    const size_t m = scratch.mpStart.size();
    for (size_t i = 0; i < m; ++i) {
      uint32_t ws = scratch.mpStart[i];
      uint32_t wl = scratch.mpLen[i];
      if (wl != 1 || IsSingleUserWord(rs[ws].rune)) {
        emitSpan(ws, wl);
        continue;
      }
      size_t j = i;
      while (j < m && scratch.mpLen[j] == 1 && !IsSingleUserWord(rs[scratch.mpStart[j]].rune)) {
        ++j;
      }
      size_t seqStart = scratch.mpStart[i];
      size_t seqLen = j - i;
      if (seqLen == 1) {
        emitSpan(seqStart, 1);
      } else {
        RunHmmOnSeq(base, rs + seqStart, seqLen, scratch, cb);
      }
      i = j - 1;
    }
  }

  template <typename Callback>
  void RunHmmOnSeq(const char* base, const JiebaRune* rs, size_t len,
                   JiebaScratch& scratch, Callback&& cb) const {
    auto emitSub = [&](size_t s, size_t e) {
      uint32_t byteOff = rs[s].offset;
      uint32_t byteEnd = rs[e - 1].offset + rs[e - 1].len;
      cb(std::string_view(base + byteOff, byteEnd - byteOff));
    };

    size_t left = 0;
    size_t right = 0;
    while (right < len) {
      if (rs[right].rune < 0x80) {
        if (left != right) {
          ViterbiCut(rs + left, right - left, base, scratch, cb);
        }
        left = right;
        size_t adv = SequentialLetterRule(rs, left, len);
        if (adv == left) adv = NumbersRule(rs, left, len);
        if (adv == left) adv = left + 1;
        emitSub(left, adv);
        right = adv;
        left = adv;
      } else {
        ++right;
      }
    }
    if (left != right) {
      ViterbiCut(rs + left, right - left, base, scratch, cb);
    }
  }

  static size_t SequentialLetterRule(const JiebaRune* rs, size_t begin, size_t end) noexcept {
    uint32_t x = rs[begin].rune;
    if (('a' <= x && x <= 'z') || ('A' <= x && x <= 'Z')) {
      ++begin;
    } else {
      return begin;
    }
    while (begin < end) {
      x = rs[begin].rune;
      if (('a' <= x && x <= 'z') || ('A' <= x && x <= 'Z') || ('0' <= x && x <= '9')) {
        ++begin;
      } else {
        break;
      }
    }
    if (begin < end && rs[begin].rune == '.') {
      size_t after = begin + 1;
      if (after < end && '0' <= rs[after].rune && rs[after].rune <= '9') {
        begin = after;
        while (begin < end && '0' <= rs[begin].rune && rs[begin].rune <= '9') ++begin;
      }
    }
    return begin;
  }

  static size_t NumbersRule(const JiebaRune* rs, size_t begin, size_t end) noexcept {
    uint32_t x = rs[begin].rune;
    if ('0' <= x && x <= '9') {
      ++begin;
    } else {
      return begin;
    }
    while (begin < end) {
      x = rs[begin].rune;
      if (('0' <= x && x <= '9') || ('a' <= x && x <= 'z') || ('A' <= x && x <= 'Z')) {
        ++begin;
      } else {
        break;
      }
    }
    if (begin < end && rs[begin].rune == '.') {
      size_t after = begin + 1;
      if (after < end && '0' <= rs[after].rune && rs[after].rune <= '9') {
        begin = after;
        while (begin < end && '0' <= rs[begin].rune && rs[begin].rune <= '9') ++begin;
      }
    }
    return begin;
  }

  template <typename Callback>
  void ViterbiCut(const JiebaRune* rs, size_t X, const char* base,
                  JiebaScratch& scratch, Callback&& cb) const {
    if (X == 0) return;
    if (X == 1) {
      cb(std::string_view(base + rs[0].offset, rs[0].len));
      return;
    }
    const size_t xySize = X * kStatusSum;
    if (scratch.hmmPath.size() < xySize) {
      scratch.hmmPath.resize(xySize);
      scratch.hmmWeight.resize(xySize);
    }
    if (scratch.hmmStatus.size() < X) {
      scratch.hmmStatus.resize(X);
    }

    int32_t* path = scratch.hmmPath.data();
    double* weight = scratch.hmmWeight.data();

    for (size_t y = 0; y < kStatusSum; ++y) {
      weight[y * X] = startProb_[y] + GetEmit(static_cast<int>(y), rs[0].rune);
      path[y * X] = -1;
    }

    for (size_t x = 1; x < X; ++x) {
      const uint32_t r = rs[x].rune;
      for (size_t y = 0; y < kStatusSum; ++y) {
        size_t now = x + y * X;
        double bestW = kMinDouble;
        int32_t bestP = kE;
        double emitProb = GetEmit(static_cast<int>(y), r);
        for (size_t preY = 0; preY < kStatusSum; ++preY) {
          double tmp = weight[x - 1 + preY * X] + transProb_[preY][y] + emitProb;
          if (tmp > bestW) {
            bestW = tmp;
            bestP = static_cast<int32_t>(preY);
          }
        }
        weight[now] = bestW;
        path[now] = bestP;
      }
    }

    double endE = weight[X - 1 + kE * X];
    double endS = weight[X - 1 + kS * X];
    int32_t stat = (endE >= endS) ? kE : kS;
    for (size_t x = X; x-- > 0;) {
      scratch.hmmStatus[x] = static_cast<uint8_t>(stat);
      stat = path[x + static_cast<size_t>(stat) * X];
    }

    size_t left = 0;
    for (size_t i = 0; i < X; ++i) {
      if (scratch.hmmStatus[i] & 1) {  // E(1) or S(3)
        uint32_t byteOff = rs[left].offset;
        uint32_t byteEnd = rs[i].offset + rs[i].len;
        cb(std::string_view(base + byteOff, byteEnd - byteOff));
        left = i + 1;
      }
    }
  }

  double minWeight_ = 0.0;
  double maxWeight_ = 0.0;
  double medianWeight_ = 0.0;
  size_t maxWordRunes_ = 1;

  std::vector<uint8_t> hasSingleBmp_;
  std::vector<double> singleWeightBmp_;
  std::vector<int32_t> multiRootBmp_;
  std::vector<uint8_t> isSingleUserBmp_;
  std::unordered_map<uint32_t, double> singleNonBmp_;
  std::unordered_map<uint32_t, int32_t> multiRootNonBmp_;
  std::unordered_set<uint32_t> singleUserNonBmp_;
  std::vector<Node> nodes_;
  std::vector<Edge> edges_;

  double startProb_[kStatusSum] = {};
  double transProb_[kStatusSum][kStatusSum] = {};
  std::vector<double> emitBmp_[kStatusSum];
  std::unordered_map<uint32_t, double> emitNonBmp_[kStatusSum];
};

}  // namespace opencc_plus
