#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "fast_jieba.hpp"
#include "ocd2_loader.hpp"

namespace opencc_plus {

struct WorkerScratch {
  JiebaScratch jieba;
  std::string normBuf;
  std::string stageBufA;
  std::string stageBufB;
};

class ResourceZip;

enum class SegOverride { Default, ForceJieba, ForceMmseg };
enum class NormOverride { Default, ForceOn, ForceOff };

struct ConfigOptions {
  bool includeTofuRiskDictionaries = false;
  SegOverride segOverride = SegOverride::Default;
  NormOverride normOverride = NormOverride::Default;
  const ResourceZip* resourceZip = nullptr;
  bool resourceZipFallback = false;
};

struct InspectResult {
  std::string input;
  std::string normOutput;
  std::vector<std::vector<std::string>> normStages;
  std::vector<std::string> segments;
  std::vector<std::vector<std::string>> stages;
  std::string output;
};

struct AmbiguousSpan {
  size_t outputOffset = 0;
  size_t outputLength = 0;
  size_t sourceIndex = 0;
  std::vector<std::string> candidates;
};

struct AmbiguityResult {
  std::string output;
  std::vector<std::string> sources;
  std::vector<AmbiguousSpan> ambiguities;
};

class ConverterEngine {
 public:
  static std::string ResolveConfigWithVirtualFallback(
      const std::string& configArg,
      const std::vector<std::string>& searchDirs,
      ConfigOptions& cfgOpts,
      bool* usedVirtual = nullptr);

  static std::unique_ptr<ConverterEngine> LoadFromFile(
      const std::string& configPath,
      const std::vector<std::string>& searchDirs,
      const ConfigOptions& options = {});

  // Thread-safe conversion using caller-provided reusable scratch buffers.
  void Convert(std::string_view input, std::string& output, WorkerScratch& scratch) const;

  // Segments input (after normalization, if any) without running mainChain_.
  void Segment(std::string_view input, std::vector<std::string>& outSegments,
               WorkerScratch& scratch) const;

  // Full per-stage inspection mirroring official --inspect output.
  InspectResult Inspect(std::string_view input, WorkerScratch& scratch) const;

  // Multi-stage conversion with ambiguity span alignment (and optional candidate expansion).
  AmbiguityResult ConvertWithAmbiguities(std::string_view input, WorkerScratch& scratch,
                                         bool collectCandidates = false) const;

  // Returns a safe cut offset near targetOffset within [windowBegin, windowEnd)
  // using the converter's own segmenter/dictionary when no newline/punctuation exists.
  size_t FindSegmentBoundary(const char* data, size_t windowBegin, size_t windowEnd,
                             size_t targetOffset, WorkerScratch& scratch) const;

  size_t MaxKeyCharsHint() const noexcept { return maxKeyCharsHint_; }
  bool HasJieba() const noexcept { return jieba_ != nullptr; }
  bool HasMmseg() const noexcept { return mmsegDict_ != nullptr; }
  bool HasNormalization() const noexcept { return !normChain_.empty(); }

 private:
  void ApplyChain(const std::vector<DictPtr>& chain, std::string_view segment,
                  std::string& out, WorkerScratch& scratch) const;
  bool ApplyDict(const FastDict& dict, std::string_view input, std::string& out) const;
  bool ApplyDictOrDetect(const FastDict& dict, std::string_view input, std::string& out) const;
  void ConvertWithMmseg(std::string_view text, std::string& out, WorkerScratch& scratch) const;
  void ConvertSegmentBlock(std::string_view block, std::string& out, WorkerScratch& scratch) const;

  std::vector<DictPtr> normChain_;
  std::vector<DictPtr> mainChain_;
  std::unique_ptr<FastJieba> jieba_;
  DictPtr mmsegDict_;
  size_t maxKeyCharsHint_ = 32;
  bool normHasNewline_ = false;
  bool segHasNewline_ = false;
};

}  // namespace opencc_plus
