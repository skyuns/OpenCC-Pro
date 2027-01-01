#include "ocd2_loader.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <unordered_map>

#include "marisa.h"
#include "platform_io.hpp"
#include "utf8_util.hpp"

namespace opencc_plus {
namespace {

constexpr const char* kOcd2Header = "OPENCC_MARISA_0.2.5";

template <typename T>
T ReadInt(const char* data, size_t size, size_t& offset) {
  if (size - offset < sizeof(T)) {
    throw std::runtime_error("Invalid OpenCC binary dictionary (truncated)");
  }
  T val;
  std::memcpy(&val, data + offset, sizeof(T));
  offset += sizeof(T);
  return val;
}

std::vector<char> ReadEntireFile(const std::string& path) {
  FILE* fp = OpenFileUtf8(path, "rb");
  if (!fp) {
    throw std::runtime_error("Cannot open file: " + path);
  }
  std::fseek(fp, 0, SEEK_END);
  long sz = std::ftell(fp);
  if (sz < 0) {
    std::fclose(fp);
    throw std::runtime_error("Cannot stat file: " + path);
  }
  std::fseek(fp, 0, SEEK_SET);
  std::vector<char> buf(static_cast<size_t>(sz));
  if (sz > 0) {
    size_t got = std::fread(buf.data(), 1, static_cast<size_t>(sz), fp);
    if (got != static_cast<size_t>(sz)) {
      std::fclose(fp);
      throw std::runtime_error("Failed reading file: " + path);
    }
  }
  std::fclose(fp);
  return buf;
}

std::vector<uint32_t> DecodeAllCodePoints(const std::string& s) {
  std::vector<uint32_t> cps;
  size_t i = 0;
  while (i < s.size()) {
    size_t cl = NextCharLength(s.data() + i, s.size() - i);
    if (cl == 0) break;
    cps.push_back(DecodeCodePoint(s.data() + i, cl));
    i += cl;
  }
  return cps;
}

}  // namespace

std::vector<RawDictEntry> LoadOcd2Buffer(const char* data, size_t size, const std::string& label) {
  const size_t headerLen = std::strlen(kOcd2Header);
  if (size < headerLen || std::memcmp(data, kOcd2Header, headerLen) != 0) {
    throw std::runtime_error("Invalid OpenCC .ocd2 header: " + label);
  }

  const char* body = data + headerLen;
  const size_t bodySize = size - headerLen;

  marisa::Trie trie;
  try {
    trie.map(body, bodySize);
  } catch (const std::exception& e) {
    throw std::runtime_error(std::string("Invalid Marisa trie in ") + label + ": " + e.what());
  }

  const size_t trieSize = trie.io_size();
  if (trieSize > bodySize) {
    throw std::runtime_error("Invalid OpenCC .ocd2 (trie exceeds file size): " + label);
  }

  const char* vdata = body + trieSize;
  const size_t vsize = bodySize - trieSize;
  size_t off = 0;

  uint32_t numItems = ReadInt<uint32_t>(vdata, vsize, off);
  uint32_t valueTotalLength = ReadInt<uint32_t>(vdata, vsize, off);
  if (valueTotalLength > vsize - off) {
    throw std::runtime_error("Invalid OpenCC .ocd2 (value buffer overflow): " + label);
  }

  const char* valBase = vdata + off;
  const char* valEnd = valBase + valueTotalLength;
  const char* pVal = valBase;
  off += valueTotalLength;

  if (numItems != trie.num_keys()) {
    throw std::runtime_error("Invalid OpenCC .ocd2 (key/value count mismatch): " + label);
  }

  std::vector<RawDictEntry> entries(numItems);
  for (uint32_t i = 0; i < numItems; ++i) {
    uint16_t numValues = ReadInt<uint16_t>(vdata, vsize, off);
    auto& vals = entries[i].values;
    vals.reserve(numValues);
    for (uint16_t j = 0; j < numValues; ++j) {
      uint16_t nb = ReadInt<uint16_t>(vdata, vsize, off);
      if (nb == 0 || pVal + nb > valEnd || pVal[nb - 1] != '\0') {
        throw std::runtime_error("Invalid OpenCC .ocd2 (bad value span): " + label);
      }
      vals.emplace_back(pVal, nb - 1);
      pVal += nb;
    }
  }

  marisa::Agent agent;
  agent.set_query("");
  while (trie.predictive_search(agent)) {
    size_t id = agent.key().id();
    if (id >= numItems) {
      throw std::runtime_error("Invalid OpenCC .ocd2 (key id out of range): " + label);
    }
    entries[id].key.assign(agent.key().ptr(), agent.key().length());
  }

  return entries;
}

std::vector<RawDictEntry> LoadOcd2File(const std::string& path) {
  std::vector<char> buf = ReadEntireFile(path);
  return LoadOcd2Buffer(buf.data(), buf.size(), path);
}

std::vector<RawDictEntry> LoadTextDictBuffer(const char* data, size_t size) {
  std::vector<RawDictEntry> entries;
  size_t pos = 0;
  while (pos < size) {
    size_t nl = pos;
    while (nl < size && data[nl] != '\n') ++nl;
    size_t lineEnd = nl;
    if (lineEnd > pos && data[lineEnd - 1] == '\r') --lineEnd;
    if (lineEnd > pos && data[pos] != '#') {
      std::string_view line(data + pos, lineEnd - pos);
      size_t tab = line.find('\t');
      if (tab != std::string_view::npos && tab > 0) {
        RawDictEntry e;
        e.key.assign(line.substr(0, tab));
        std::string_view rest = line.substr(tab + 1);
        size_t s = 0;
        while (s <= rest.size()) {
          size_t sp = rest.find(' ', s);
          if (sp == std::string_view::npos) sp = rest.size();
          if (sp > s) e.values.emplace_back(rest.substr(s, sp - s));
          if (sp == rest.size()) break;
          s = sp + 1;
        }
        if (!e.values.empty()) {
          entries.push_back(std::move(e));
        }
      }
    }
    pos = nl + 1;
  }
  return entries;
}

std::vector<RawDictEntry> LoadTextDictFile(const std::string& path) {
  std::vector<char> buf = ReadEntireFile(path);
  return LoadTextDictBuffer(buf.data(), buf.size());
}

std::shared_ptr<FastDict> FastDict::FromEntries(const std::vector<RawDictEntry>& entries) {
  DictSource src;
  src.priority = 0;
  src.pairs.reserve(entries.size());
  for (const auto& e : entries) {
    if (e.key.empty() || e.values.empty()) continue;
    src.pairs.emplace_back(e.key, e.values[0]);
    if (e.values.size() > 1) {
      src.multiValues[e.key] = e.values;
    }
  }
  auto d = std::make_shared<FastDict>();
  d->BuildFromDictList({std::move(src)}, GroupPolicy::ShortCircuit, false);
  return d;
}

std::shared_ptr<FastDict> FastDict::FromPairs(
    const std::vector<std::pair<std::string, std::string>>& pairs) {
  auto d = std::make_shared<FastDict>();
  d->BuildFromDictList({DictSource{pairs, 0, {}}}, GroupPolicy::ShortCircuit, false);
  return d;
}

std::shared_ptr<FastDict> FastDict::MergeGroup(
    const std::vector<std::vector<std::pair<std::string, std::string>>>& dicts,
    GroupPolicy policy) {
  std::vector<DictSource> ranked;
  ranked.reserve(dicts.size());
  for (size_t i = 0; i < dicts.size(); ++i) {
    ranked.push_back(DictSource{dicts[i], static_cast<uint8_t>(i), {}});
  }
  return MergeGroupRanked(ranked, policy);
}

std::shared_ptr<FastDict> FastDict::MergeGroupRanked(
    const std::vector<DictSource>& dicts,
    GroupPolicy policy) {
  auto d = std::make_shared<FastDict>();
  d->BuildFromDictList(dicts, policy, dicts.size() > 1);
  return d;
}

void FastDict::BuildFromDictList(
    const std::vector<DictSource>& dicts,
    GroupPolicy policy,
    bool isMerged) {
  if (dicts.size() > 250) {
    throw std::runtime_error("Too many dictionaries in single group");
  }
  policy_ = policy;
  isMerged_ = isMerged;

  singleBmp_.assign(65536, ValSpan{});
  multiRootBmp_.assign(65536, -1);
  multiRootMinDictBmp_.assign(65536, kNoDict);

  struct BuildNode {
    std::vector<std::pair<uint32_t, int32_t>> children;
    uint32_t valOff = 0;
    uint32_t valLen = kInvalidLen;
    uint8_t dictIdx = kNoDict;
    uint8_t minSubtreeDictIdx = kNoDict;
  };
  std::vector<BuildNode> bnodes;
  auto addNode = [&]() -> int32_t {
    int32_t id = static_cast<int32_t>(bnodes.size());
    bnodes.emplace_back();
    return id;
  };

  auto internValue = [&](const std::string& val) -> std::pair<uint32_t, uint32_t> {
    uint32_t off = static_cast<uint32_t>(valueArena_.size());
    uint32_t len = static_cast<uint32_t>(val.size());
    valueArena_.append(val);
    return {off, len};
  };

  auto updateMulti = [&](const std::string& key,
                         const std::unordered_map<std::string, std::vector<std::string>>& srcMulti) {
    auto mit = srcMulti.find(key);
    if (mit != srcMulti.end()) {
      multiValues_[key] = mit->second;
    } else {
      multiValues_.erase(key);
    }
  };

  for (uint32_t ids = 0x2FF0; ids <= 0x2FFB; ++ids) {
    bmpCandidate_[ids >> 3] |= static_cast<uint8_t>(1u << (ids & 7u));
  }

  for (size_t di = 0; di < dicts.size(); ++di) {
    const uint8_t dIdx = dicts[di].priority;
    const auto& srcMulti = dicts[di].multiValues;
    for (const auto& [key, val] : dicts[di].pairs) {
      if (key.empty()) continue;
      maxKeyBytes_ = std::max(maxKeyBytes_, key.size());
      uint8_t lead = static_cast<uint8_t>(key[0]);
      firstByte_[lead] = 1;
      if (lead < 0x80) asciiHasCandidate_ = true;
      if (key.find('\n') != std::string::npos) {
        hasNewlineInKey_ = true;
      }

      auto cps = DecodeAllCodePoints(key);
      if (cps.empty()) continue;
      if (cps[0] < 65536) {
        uint32_t c0 = cps[0];
        bmpCandidate_[c0 >> 3] |= static_cast<uint8_t>(1u << (c0 & 7u));
      }

      if (cps.size() == 1) {
        uint32_t cp = cps[0];
        if (cp < 65536) {
          if (singleBmp_[cp].dictIdx <= dIdx) continue;
          auto [off, len] = internValue(val);
          singleBmp_[cp] = ValSpan{off, len, dIdx};
          updateMulti(key, srcMulti);
        } else {
          auto it = singleNonBmp_.find(cp);
          if (it != singleNonBmp_.end() && it->second.dictIdx <= dIdx) continue;
          auto [off, len] = internValue(val);
          singleNonBmp_[cp] = ValSpan{off, len, dIdx};
          updateMulti(key, srcMulti);
        }
        continue;
      }

      uint32_t c0 = cps[0];
      int32_t cur = -1;
      if (c0 < 65536) {
        if (multiRootBmp_[c0] < 0) multiRootBmp_[c0] = addNode();
        cur = multiRootBmp_[c0];
        if (dIdx < multiRootMinDictBmp_[c0]) multiRootMinDictBmp_[c0] = dIdx;
      } else {
        auto it = multiRootNonBmp_.find(c0);
        if (it == multiRootNonBmp_.end()) {
          cur = addNode();
          multiRootNonBmp_[c0] = cur;
        } else {
          cur = it->second;
        }
      }

      if (dIdx < bnodes[cur].minSubtreeDictIdx) {
        bnodes[cur].minSubtreeDictIdx = dIdx;
      }

      for (size_t k = 1; k < cps.size(); ++k) {
        uint32_t c = cps[k];
        int32_t next = -1;
        for (const auto& ch : bnodes[cur].children) {
          if (ch.first == c) {
            next = ch.second;
            break;
          }
        }
        if (next < 0) {
          next = addNode();
          bnodes[cur].children.emplace_back(c, next);
        }
        cur = next;
        if (dIdx < bnodes[cur].minSubtreeDictIdx) {
          bnodes[cur].minSubtreeDictIdx = dIdx;
        }
      }
      if (bnodes[cur].dictIdx > dIdx) {
        auto [off, len] = internValue(val);
        bnodes[cur].valOff = off;
        bnodes[cur].valLen = len;
        bnodes[cur].dictIdx = dIdx;
        updateMulti(key, srcMulti);
      }
    }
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
    n.edgeStart = static_cast<uint32_t>(edges_.size());
    n.edgeCount = static_cast<uint16_t>(bn.children.size());
    n.dictIdx = bn.dictIdx;
    n.minSubtreeDictIdx = bn.minSubtreeDictIdx;
    n.valOff = bn.valOff;
    n.valLen = bn.valLen;
    nodes_[i] = n;
    for (const auto& ch : bn.children) {
      edges_.push_back(Edge{ch.first, ch.second});
    }
  }
}

int32_t FastDict::FindChild(const Node& node, uint32_t cp) const noexcept {
  uint32_t start = node.edgeStart;
  uint32_t count = node.edgeCount;
  if (count <= 8) {
    for (uint32_t i = 0; i < count; ++i) {
      uint32_t ec = edges_[start + i].cp;
      if (ec == cp) return edges_[start + i].child;
      if (ec > cp) return -1;
    }
    return -1;
  }
  uint32_t lo = 0, hi = count;
  while (lo < hi) {
    uint32_t mid = lo + (hi - lo) / 2;
    uint32_t ec = edges_[start + mid].cp;
    if (ec == cp) return edges_[start + mid].child;
    if (ec < cp) lo = mid + 1;
    else hi = mid;
  }
  return -1;
}

MatchResult FastDict::MatchPrefix(const char* word, size_t len) const noexcept {
  if (len == 0 || !firstByte_[static_cast<uint8_t>(word[0])]) {
    return {};
  }

  size_t c0len = NextCharLength(word, len);
  if (c0len == 0 || c0len > len) return {};
  uint32_t c0 = DecodeCodePoint(word, c0len);

  MatchResult best;
  uint8_t bestDictIdx = kNoDict;
  int32_t nodeId = -1;

  if (c0 < 65536) {
    const ValSpan& sv = singleBmp_[c0];
    if (sv.len != kInvalidLen) {
      best.matched = true;
      best.keyLength = c0len;
      best.value = std::string_view(valueArena_.data() + sv.offset, sv.len);
      bestDictIdx = sv.dictIdx;
    }
    nodeId = multiRootBmp_[c0];
    if (policy_ == GroupPolicy::ShortCircuit && bestDictIdx < multiRootMinDictBmp_[c0]) {
      return best;
    }
  } else {
    auto sit = singleNonBmp_.find(c0);
    if (sit != singleNonBmp_.end()) {
      best.matched = true;
      best.keyLength = c0len;
      best.value = std::string_view(valueArena_.data() + sit->second.offset, sit->second.len);
      bestDictIdx = sit->second.dictIdx;
    }
    auto mit = multiRootNonBmp_.find(c0);
    if (mit != multiRootNonBmp_.end()) {
      nodeId = mit->second;
    }
  }

  if (nodeId < 0) return best;

  size_t pos = c0len;
  const size_t limit = std::min(len, maxKeyBytes_);
  const bool shortCircuit = (policy_ == GroupPolicy::ShortCircuit);
  while (pos < limit && nodeId >= 0) {
    const Node& node = nodes_[nodeId];
    if (node.edgeCount == 0) break;
    if (shortCircuit && bestDictIdx < node.minSubtreeDictIdx) break;
    size_t cl = NextCharLength(word + pos, len - pos);
    if (cl == 0 || pos + cl > limit) break;
    uint32_t cp = DecodeCodePoint(word + pos, cl);
    int32_t next = FindChild(node, cp);
    if (next < 0) break;
    pos += cl;
    nodeId = next;
    const Node& nextNode = nodes_[nodeId];
    if (nextNode.valLen != kInvalidLen) {
      if (!shortCircuit || nextNode.dictIdx <= bestDictIdx) {
        best.matched = true;
        best.keyLength = pos;
        best.value = std::string_view(valueArena_.data() + nextNode.valOff, nextNode.valLen);
        bestDictIdx = nextNode.dictIdx;
      }
    }
  }
  return best;
}

const std::vector<std::string>* FastDict::GetMultiValues(std::string_view key) const {
  if (multiValues_.empty()) return nullptr;
  auto it = multiValues_.find(std::string(key));
  return (it != multiValues_.end()) ? &it->second : nullptr;
}

}  // namespace opencc_plus
