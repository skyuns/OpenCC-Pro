#include "fast_jieba.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <stdexcept>

#include "ocd2_loader.hpp"
#include "platform_io.hpp"
#include "utf8_util.hpp"

namespace opencc_plus {
namespace {

bool ParseStrictDouble(const std::string& text, double& value) {
  if (text.empty()) return false;
  const char* begin = text.data();
  const char* end = begin + text.size();
  double parsed = 0.0;
  auto [ptr, ec] = std::from_chars(begin, end, parsed);
  if (ec != std::errc{} || ptr != end || !std::isfinite(parsed)) return false;
  value = parsed;
  return true;
}

bool ParsePositiveDouble(const std::string& text, double& value) {
  double parsed = 0.0;
  if (!ParseStrictDouble(text, parsed) || parsed <= 0.0) return false;
  value = parsed;
  return true;
}

bool ParseNonNegativeDouble(const std::string& text, double& value) {
  if (text.empty()) return false;
  char* end = nullptr;
  double parsed = std::strtod(text.c_str(), &end);
  if (end == text.c_str() || *end != '\0' || parsed < 0.0) return false;
  value = parsed;
  return true;
}

std::vector<uint32_t> DecodeRunes(const std::string& s) {
  std::vector<uint32_t> out;
  size_t i = 0;
  while (i < s.size()) {
    RuneLite rl = DecodeJiebaRune(s.data() + i, s.size() - i);
    if (rl.len == 0) {
      throw std::runtime_error("UTF-8 decode failed for jieba word: " + s);
    }
    out.push_back(rl.rune);
    i += rl.len;
  }
  return out;
}

void TrimInPlace(std::string& s) {
  size_t start = 0;
  while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r' || s[start] == '\n')) {
    ++start;
  }
  size_t end = s.size();
  while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r' || s[end - 1] == '\n')) {
    --end;
  }
  if (start > 0 || end < s.size()) {
    s = s.substr(start, end - start);
  }
}

std::vector<std::string> SplitString(const std::string& s, char sep) {
  std::vector<std::string> out;
  size_t start = 0;
  while (start <= s.size()) {
    size_t pos = s.find(sep, start);
    if (pos == std::string::npos) {
      if (start < s.size()) out.push_back(s.substr(start));
      break;
    }
    if (pos > start) out.push_back(s.substr(start, pos - start));
    start = pos + 1;
  }
  return out;
}

bool GetNextModelLine(std::istream& in, std::string& line) {
  while (std::getline(in, line)) {
    TrimInPlace(line);
    if (line.empty() || line[0] == '#') continue;
    return true;
  }
  return false;
}

}  // namespace

FastJieba::FastJieba(const std::string& dictPath, const std::string& modelPath,
                     const std::string& userDictPath) {
  LoadDict(dictPath, userDictPath);
  LoadHmmModel(modelPath);
}

std::unique_ptr<FastJieba> FastJieba::FromMemory(
    const std::string& dictData, bool dictIsOcd2, const std::string& dictLabel,
    const std::string& modelData, const std::string& modelLabel,
    const std::string& userDictData) {
  std::unique_ptr<FastJieba> j(new FastJieba());
  j->LoadDictFromData(dictData, dictIsOcd2, dictLabel, userDictData);
  j->LoadHmmModelFromData(modelData, modelLabel);
  return j;
}

void FastJieba::LoadDict(const std::string& dictPath, const std::string& userDictPath) {
  auto readBinaryFileUtf8 = [](const std::string& p) -> std::string {
    FILE* fp = OpenFileUtf8(p, "rb");
    if (!fp) throw std::runtime_error("Cannot open jieba dictionary: " + p);
    std::string buf;
    char tmp[65536];
    size_t n = 0;
    while ((n = std::fread(tmp, 1, sizeof(tmp), fp)) > 0) buf.append(tmp, n);
    std::fclose(fp);
    return buf;
  };
  bool isOcd2 = (dictPath.size() >= 5 &&
                 dictPath.compare(dictPath.size() - 5, 5, ".ocd2") == 0);
  std::string dictData = readBinaryFileUtf8(dictPath);
  std::string userDictData;
  if (!isOcd2 && !userDictPath.empty()) {
    try {
      userDictData = readBinaryFileUtf8(userDictPath);
    } catch (...) {
      // Optional user dict unreadable; ignore safely
    }
  }
  LoadDictFromData(dictData, isOcd2, dictPath, userDictData);
}

void FastJieba::LoadDictFromData(const std::string& dictData, bool isOcd2,
                                 const std::string& dictLabel,
                                 const std::string& userDictData) {
  struct RawItem {
    std::string word;
    double freq = 0.0;
    bool contributes = false;
    bool usesDefault = false;
  };
  std::vector<RawItem> items;
  double baseFreqSum = 0.0;
  bool sawMetadata = false;

  if (isOcd2) {
    auto entries = LoadOcd2Buffer(dictData.data(), dictData.size(), dictLabel);
    if (entries.empty()) {
      throw std::runtime_error("Merged jieba dictionary is empty: " + dictLabel);
    }
    items.reserve(entries.size());
    for (const auto& entry : entries) {
      RawItem raw;
      raw.word = entry.key;
      const auto& vals = entry.values;
      if (vals.size() == 3) {
        sawMetadata = true;
        if (vals[2] == "base") {
          if (!ParsePositiveDouble(vals[0], raw.freq)) {
            throw std::runtime_error("Invalid jieba base freq for: " + raw.word);
          }
          raw.contributes = true;
        } else if (vals[2] == "user_freq") {
          if (!ParseNonNegativeDouble(vals[0], raw.freq)) {
            throw std::runtime_error("Invalid jieba user freq for: " + raw.word);
          }
          if (raw.freq == 0.0) raw.usesDefault = true;
        } else if (vals[2] == "user_default") {
          raw.usesDefault = true;
        } else {
          throw std::runtime_error("Unknown jieba entry kind: " + vals[2]);
        }
      } else if (vals.size() == 2) {
        if (!ParsePositiveDouble(vals[0], raw.freq)) {
          throw std::runtime_error("Invalid jieba freq for: " + raw.word);
        }
        raw.contributes = true;
      } else if (vals.size() == 1) {
        raw.usesDefault = true;
      } else {
        throw std::runtime_error("Invalid jieba values count for: " + raw.word);
      }
      if (raw.contributes) baseFreqSum += raw.freq;
      items.push_back(std::move(raw));
    }
  } else {
    // Legacy OpenCC 1.4.2 plain-text jieba.dict.utf8 (+ optional user.dict.utf8)
    sawMetadata = true;
    std::istringstream in(dictData);
    std::string line;
    bool firstLine = true;
    while (std::getline(in, line)) {
      if (firstLine && line.size() >= 3 &&
          static_cast<unsigned char>(line[0]) == 0xEF &&
          static_cast<unsigned char>(line[1]) == 0xBB &&
          static_cast<unsigned char>(line[2]) == 0xBF) {
        line.erase(0, 3);
      }
      firstLine = false;
      TrimInPlace(line);
      if (line.empty()) continue;
      auto parts = SplitString(line, ' ');
      if (parts.size() < 2) continue;
      RawItem raw;
      raw.word = std::move(parts[0]);
      if (!ParsePositiveDouble(parts[1], raw.freq)) continue;
      raw.contributes = true;
      baseFreqSum += raw.freq;
      items.push_back(std::move(raw));
    }
    if (!userDictData.empty()) {
      std::istringstream uin(userDictData);
      bool ufirst = true;
      while (std::getline(uin, line)) {
        if (ufirst && line.size() >= 3 &&
            static_cast<unsigned char>(line[0]) == 0xEF &&
            static_cast<unsigned char>(line[1]) == 0xBB &&
            static_cast<unsigned char>(line[2]) == 0xBF) {
          line.erase(0, 3);
        }
        ufirst = false;
        TrimInPlace(line);
        if (line.empty() || line[0] == '#') continue;
        auto parts = SplitString(line, ' ');
        if (parts.empty()) continue;
        RawItem raw;
        raw.word = std::move(parts[0]);
        raw.contributes = false;
        double parsed = 0.0;
        if (parts.size() >= 2 && ParseNonNegativeDouble(parts[1], parsed) && parsed > 0.0) {
          raw.freq = parsed;
          raw.usesDefault = false;
        } else {
          raw.usesDefault = true;
        }
        items.push_back(std::move(raw));
      }
    }
    if (items.empty()) {
      throw std::runtime_error("Text jieba dictionary is empty: " + dictLabel);
    }
  }

  if (baseFreqSum <= 0.0) {
    throw std::runtime_error("Merged jieba dict has no base frequencies");
  }

  std::vector<double> baseWeights;
  baseWeights.reserve(items.size());
  for (const auto& it : items) {
    if (it.contributes) {
      baseWeights.push_back(std::log(it.freq / baseFreqSum));
    } else if (!sawMetadata && !it.usesDefault && it.freq > 0.0) {
      baseWeights.push_back(std::log(it.freq / baseFreqSum));
    }
  }
  if (baseWeights.empty()) {
    throw std::runtime_error("Merged jieba dict has no base weights");
  }
  std::sort(baseWeights.begin(), baseWeights.end());
  minWeight_ = baseWeights.front();
  maxWeight_ = baseWeights.back();
  medianWeight_ = baseWeights[baseWeights.size() / 2];

  bmp_.assign(65536, BmpEntry{});

  struct BuildNode {
    std::vector<std::pair<uint32_t, int32_t>> children;
    uint8_t hasVal = 0;
    double weight = 0.0;
  };
  std::vector<BuildNode> bnodes;
  auto addNode = [&]() -> int32_t {
    int32_t id = static_cast<int32_t>(bnodes.size());
    bnodes.emplace_back();
    return id;
  };

  for (const auto& it : items) {
    auto runes = DecodeRunes(it.word);
    if (runes.empty()) continue;
    maxWordRunes_ = std::max(maxWordRunes_, runes.size());
    double weight = it.usesDefault ? medianWeight_ : std::log(it.freq / baseFreqSum);
    bool isUserEntry = !it.contributes && (it.usesDefault || it.freq >= 0.0);

    if (runes.size() == 1) {
      uint32_t r = runes[0];
      if (r < 65536) {
        bmp_[r].weight = weight;
        bmp_[r].flags = static_cast<uint8_t>(1u | (isUserEntry ? 2u : 0u));
      } else {
        singleNonBmp_[r] = weight;
        if (isUserEntry) singleUserNonBmp_.insert(r);
      }
      continue;
    }

    uint32_t r0 = runes[0];
    int32_t cur = -1;
    if (r0 < 65536) {
      if (bmp_[r0].multiRoot < 0) bmp_[r0].multiRoot = addNode();
      cur = bmp_[r0].multiRoot;
    } else {
      auto mit = multiRootNonBmp_.find(r0);
      if (mit == multiRootNonBmp_.end()) {
        cur = addNode();
        multiRootNonBmp_[r0] = cur;
      } else {
        cur = mit->second;
      }
    }

    for (size_t k = 1; k < runes.size(); ++k) {
      uint32_t r = runes[k];
      int32_t next = -1;
      for (const auto& ch : bnodes[cur].children) {
        if (ch.first == r) {
          next = ch.second;
          break;
        }
      }
      if (next < 0) {
        next = addNode();
        bnodes[cur].children.emplace_back(r, next);
      }
      cur = next;
    }
    bnodes[cur].hasVal = 1;
    bnodes[cur].weight = weight;
  }

  nodes_.resize(bnodes.size());
  size_t totalEdges = 0;
  for (const auto& bn : bnodes) totalEdges += bn.children.size();
  edges_.reserve(totalEdges);

  for (size_t i = 0; i < bnodes.size(); ++i) {
    auto& bn = bnodes[i];
    std::sort(bn.children.begin(), bn.children.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    Node n;
    if (bn.children.size() > UINT16_MAX) {
      throw std::runtime_error("FastJieba trie node exceeds max edge count (65535)");
    }
    n.edgeStart = static_cast<uint32_t>(edges_.size());
    n.edgeCount = static_cast<uint16_t>(bn.children.size());
    n.hasVal = bn.hasVal;
    n.weight = bn.weight;
    nodes_[i] = n;
    for (const auto& ch : bn.children) {
      edges_.push_back(Edge{ch.first, ch.second});
    }
  }
}

void FastJieba::LoadHmmModel(const std::string& modelPath) {
  std::string content;
  std::string err;
  if (!ReadEntireFileToBuffer(modelPath, content, err)) {
    throw std::runtime_error("Cannot read HMM model: " + modelPath + " (" + err + ")");
  }
  LoadHmmModelFromData(content, modelPath);
}

void FastJieba::LoadHmmModelFromData(const std::string& content, const std::string& modelLabel) {
  std::istringstream in(content);
  std::string line;
  if (!GetNextModelLine(in, line)) {
    throw std::runtime_error("HMM model missing startProb: " + modelLabel);
  }
  auto sp = SplitString(line, ' ');
  if (sp.size() != kStatusSum) {
    throw std::runtime_error("HMM startProb count mismatch");
  }
  for (size_t j = 0; j < kStatusSum; ++j) {
    if (!ParseStrictDouble(sp[j], startProb_[j])) {
      throw std::runtime_error("Invalid HMM startProb value: " + sp[j]);
    }
  }

  for (size_t i = 0; i < kStatusSum; ++i) {
    if (!GetNextModelLine(in, line)) {
      throw std::runtime_error("HMM model missing transProb row");
    }
    auto tp = SplitString(line, ' ');
    if (tp.size() != kStatusSum) {
      throw std::runtime_error("HMM transProb count mismatch");
    }
    for (size_t j = 0; j < kStatusSum; ++j) {
      if (!ParseStrictDouble(tp[j], transProb_[i][j])) {
        throw std::runtime_error("Invalid HMM transProb value: " + tp[j]);
      }
    }
  }

  for (size_t y = 0; y < kStatusSum; ++y) {
    emitBmp_[y].assign(65536, kMinDouble);
    if (!GetNextModelLine(in, line)) {
      throw std::runtime_error("HMM model missing emitProb row");
    }
    auto entries = SplitString(line, ',');
    for (const auto& item : entries) {
      size_t colon = item.find(':');
      if (colon == std::string::npos || colon == 0) continue;
      std::string ch = item.substr(0, colon);
      std::string valStr = item.substr(colon + 1);
      auto runes = DecodeRunes(ch);
      if (runes.size() != 1) continue;
      double prob = 0.0;
      if (!ParseStrictDouble(valStr, prob)) continue;
      uint32_t r = runes[0];
      if (r < 65536) {
        emitBmp_[y][r] = prob;
      } else {
        emitNonBmp_[y][r] = prob;
      }
    }
  }
}

int32_t FastJieba::FindChild(const Node& node, uint32_t r) const noexcept {
  uint32_t start = node.edgeStart;
  uint32_t count = node.edgeCount;
  if (count == 1) {
    return edges_[start].rune == r ? edges_[start].child : -1;
  }
  if (count == 2) {
    if (edges_[start].rune == r) return edges_[start].child;
    return edges_[start + 1].rune == r ? edges_[start + 1].child : -1;
  }
  if (count <= 8) {
    for (uint32_t i = 0; i < count; ++i) {
      uint32_t er = edges_[start + i].rune;
      if (er == r) return edges_[start + i].child;
      if (er > r) return -1;
    }
    return -1;
  }
  uint32_t lo = 0, hi = count;
  while (lo < hi) {
    uint32_t mid = lo + (hi - lo) / 2;
    uint32_t er = edges_[start + mid].rune;
    if (er == r) return edges_[start + mid].child;
    if (er < r) lo = mid + 1;
    else hi = mid;
  }
  return -1;
}

}  // namespace opencc_plus
