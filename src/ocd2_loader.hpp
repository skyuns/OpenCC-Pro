#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace opencc_plus {

struct RawDictEntry {
  std::string key;
  std::vector<std::string> values;
};

// Loads all entries from an OpenCC .ocd2 (OPENCC_MARISA_0.2.5) file.
std::vector<RawDictEntry> LoadOcd2File(const std::string& path);

// Loads all entries from an in-memory OpenCC .ocd2 buffer.
std::vector<RawDictEntry> LoadOcd2Buffer(const char* data, size_t size, const std::string& label);

// Loads all entries from an OpenCC tab-separated text dictionary file.
std::vector<RawDictEntry> LoadTextDictFile(const std::string& path);

// Loads all entries from an in-memory OpenCC tab-separated text dictionary buffer.
std::vector<RawDictEntry> LoadTextDictBuffer(const char* data, size_t size);

struct MatchResult {
  bool matched = false;
  size_t keyLength = 0;
  std::string_view value;
};

enum class GroupPolicy : uint8_t { ShortCircuit, Union };

// Ultra-fast read-only dictionary backed by BMP O(1) tables + compact codepoint trie.
// Supports both single dictionaries and pre-merged DictGroups with exact
// ShortCircuit / Union semantics in ONE single UTF-8 pass and zero virtual calls.
class FastDict final {
 public:
  struct DictSource {
    std::vector<std::pair<std::string, std::string>> pairs;
    uint8_t priority = 0;
    std::unordered_map<std::string, std::vector<std::string>> multiValues;
  };

  static std::shared_ptr<FastDict> FromEntries(const std::vector<RawDictEntry>& entries);
  static std::shared_ptr<FastDict> FromPairs(const std::vector<std::pair<std::string, std::string>>& pairs);
  static std::shared_ptr<FastDict> MergeGroup(
      const std::vector<std::vector<std::pair<std::string, std::string>>>& dicts,
      GroupPolicy policy);
  static std::shared_ptr<FastDict> MergeGroupRanked(
      const std::vector<DictSource>& dicts,
      GroupPolicy policy);

  MatchResult MatchPrefix(const char* word, size_t len) const noexcept;
  const std::vector<std::string>* GetMultiValues(std::string_view key) const;
  size_t KeyMaxLength() const noexcept { return maxKeyBytes_; }
  bool CanStartWithByte(uint8_t b) const noexcept { return firstByte_[b] != 0; }
  bool CanStartWithBmp(uint32_t cp) const noexcept {
    return (bmpCandidate_[cp >> 3] & static_cast<uint8_t>(1u << (cp & 7u))) != 0;
  }
  bool AsciiHasCandidate() const noexcept { return asciiHasCandidate_; }
  bool ContainsNewlineInKey() const noexcept { return hasNewlineInKey_; }
  bool IsMerged() const noexcept { return isMerged_; }
  GroupPolicy Policy() const noexcept { return policy_; }

 private:
  static constexpr uint32_t kInvalidLen = UINT32_MAX;
  static constexpr uint8_t kNoDict = 0xFF;

  struct ValSpan {
    uint32_t offset = 0;
    uint32_t len = kInvalidLen;
    uint8_t dictIdx = kNoDict;
  };

  struct Edge {
    uint32_t cp = 0;
    int32_t child = -1;
  };

  struct Node {
    uint32_t edgeStart = 0;
    uint16_t edgeCount = 0;
    uint8_t dictIdx = kNoDict;
    uint8_t minSubtreeDictIdx = kNoDict;
    uint32_t valOff = 0;
    uint32_t valLen = kInvalidLen;
  };

  void BuildFromDictList(
      const std::vector<DictSource>& dicts,
      GroupPolicy policy,
      bool isMerged);
  int32_t FindChild(const Node& node, uint32_t cp) const noexcept;

  std::string valueArena_;
  std::vector<ValSpan> singleBmp_;
  std::vector<int32_t> multiRootBmp_;
  std::vector<uint8_t> multiRootMinDictBmp_;
  std::unordered_map<uint32_t, ValSpan> singleNonBmp_;
  std::unordered_map<uint32_t, int32_t> multiRootNonBmp_;
  std::unordered_map<std::string, std::vector<std::string>> multiValues_;
  std::vector<Node> nodes_;
  std::vector<Edge> edges_;
  uint8_t firstByte_[256] = {};
  uint8_t bmpCandidate_[8192] = {};
  size_t maxKeyBytes_ = 0;
  bool hasNewlineInKey_ = false;
  bool asciiHasCandidate_ = false;
  bool isMerged_ = false;
  GroupPolicy policy_ = GroupPolicy::ShortCircuit;
};

using DictPtr = std::shared_ptr<const FastDict>;

}  // namespace opencc_plus
