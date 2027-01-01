#include "config_engine.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <stdexcept>

#include "platform_io.hpp"
#include "rapidjson/document.h"
#include "resource_zip.hpp"
#include "utf8_util.hpp"

namespace opencc_plus {
namespace {

bool IsRegularFile(const std::string& path) {
  return IsRegularFileUtf8(path);
}

std::string ParentDir(const std::string& path) {
  size_t pos = path.find_last_of("/\\");
  if (pos == std::string::npos) return "";
  return path.substr(0, pos + 1);
}

std::string JoinPath(const std::string& dir, const std::string& file) {
  if (dir.empty()) return file;
  if (dir.back() == '/' || dir.back() == '\\') return dir + file;
  return dir + "/" + file;
}

std::string ReadTextFile(const std::string& path) {
  FILE* fp = OpenFileUtf8(path, "rb");
  if (!fp) {
    throw std::runtime_error("Cannot open file: " + path);
  }
  std::fseek(fp, 0, SEEK_END);
  long sz = std::ftell(fp);
  std::fseek(fp, 0, SEEK_SET);
  std::string out;
  if (sz > 0) {
    out.resize(static_cast<size_t>(sz));
    size_t got = std::fread(out.data(), 1, static_cast<size_t>(sz), fp);
    if (got != static_cast<size_t>(sz)) {
      std::fclose(fp);
      throw std::runtime_error("Failed reading file: " + path);
    }
  }
  std::fclose(fp);
  return out;
}

std::string ResolveFile(const std::string& name, const std::vector<std::string>& dirs) {
  if (IsRegularFile(name)) return name;
  for (const auto& d : dirs) {
    if (d.empty()) continue;
    std::string p = JoinPath(d, name);
    if (IsRegularFile(p)) return p;
  }
  throw std::runtime_error("Resource file not found: " + name);
}

using PairList = std::vector<std::pair<std::string, std::string>>;

PairList EntriesToPairs(const std::vector<RawDictEntry>& entries,
                         std::unordered_map<std::string, std::vector<std::string>>& multiOut) {
  PairList pairs;
  pairs.reserve(entries.size());
  for (const auto& e : entries) {
    if (e.key.empty() || e.values.empty()) continue;
    pairs.emplace_back(e.key, e.values[0]);
    if (e.values.size() > 1) {
      multiOut[e.key] = e.values;
    }
  }
  return pairs;
}

bool CollectDictPairs(const rapidjson::Value& doc,
                      const std::vector<std::string>& dirs,
                      const ConfigOptions& options,
                      std::vector<FastDict::DictSource>& outLists,
                      GroupPolicy parentPolicy,
                      uint8_t& nextPriority,
                      bool insideUnion) {
  if (!doc.IsObject() || !doc.HasMember("type") || !doc["type"].IsString()) {
    throw std::runtime_error("Dict object missing string 'type'");
  }
  std::string type = doc["type"].GetString();

  auto pushSource = [&](PairList pairs,
                        std::unordered_map<std::string, std::vector<std::string>> multi = {}) {
    uint8_t prio = insideUnion ? nextPriority : nextPriority++;
    outLists.push_back(FastDict::DictSource{std::move(pairs), prio, std::move(multi)});
  };

  if (type == "inline") {
    if (!doc.HasMember("entries") || !doc["entries"].IsObject()) {
      throw std::runtime_error("Inline dict missing 'entries' object");
    }
    PairList pairs;
    std::unordered_map<std::string, std::vector<std::string>> multi;
    const auto& entries = doc["entries"];
    for (auto it = entries.MemberBegin(); it != entries.MemberEnd(); ++it) {
      std::string key = it->name.GetString();
      std::string val;
      if (it->value.IsString()) {
        val = it->value.GetString();
      } else if (it->value.IsArray() && it->value.Size() > 0 && it->value[0].IsString()) {
        val = it->value[0].GetString();
        if (it->value.Size() > 1) {
          std::vector<std::string> vals;
          vals.reserve(it->value.Size());
          for (rapidjson::SizeType k = 0; k < it->value.Size(); ++k) {
            if (it->value[k].IsString()) vals.emplace_back(it->value[k].GetString());
          }
          if (vals.size() > 1) multi[key] = std::move(vals);
        }
      } else {
        throw std::runtime_error("Unsupported inline dict value for key: " + key);
      }
      pairs.emplace_back(std::move(key), std::move(val));
    }
    pushSource(std::move(pairs), std::move(multi));
    return true;
  }

  bool mayOutputTofu = false;
  if (doc.HasMember("may_output_tofu") && doc["may_output_tofu"].IsBool()) {
    mayOutputTofu = doc["may_output_tofu"].GetBool();
  }
  if (mayOutputTofu && !options.includeTofuRiskDictionaries) {
    return false;
  }

  if (type == "group") {
    GroupPolicy pol = GroupPolicy::ShortCircuit;
    if (doc.HasMember("match_policy") && doc["match_policy"].IsString()) {
      std::string p = doc["match_policy"].GetString();
      if (p == "short_circuit") pol = GroupPolicy::ShortCircuit;
      else if (p == "union") pol = GroupPolicy::Union;
      else throw std::runtime_error("Unknown match_policy: " + p);
    }
    if (!doc.HasMember("dicts") || !doc["dicts"].IsArray()) {
      throw std::runtime_error("Group dict missing 'dicts' array");
    }
    bool childUnion = insideUnion || (pol == GroupPolicy::Union);
    bool any = false;
    for (const auto& item : doc["dicts"].GetArray()) {
      if (item.IsObject()) {
        if (CollectDictPairs(item, dirs, options, outLists, pol, nextPriority, childUnion)) {
          any = true;
        }
      }
    }
    if (any && pol == GroupPolicy::Union && !insideUnion) {
      ++nextPriority;
    }
    (void)parentPolicy;
    return any;
  }

  if (!doc.HasMember("file") || !doc["file"].IsString()) {
    throw std::runtime_error("Dict object missing string 'file'");
  }
  std::string fileName = doc["file"].GetString();
  if (type != "ocd2" && type != "text") {
    throw std::runtime_error("Unsupported dictionary type: " + type);
  }
  bool useZip = options.resourceZip && !options.resourceZipFallback;
  if (options.resourceZip && options.resourceZipFallback) {
    try { ResolveFile(fileName, dirs); } catch (...) { useZip = true; }
  }
  std::vector<RawDictEntry> entries;
  if (useZip) {
    std::string raw;
    if (!options.resourceZip->ReadFile(fileName, raw)) {
      throw std::runtime_error("Resource file not found in zip: " + fileName);
    }
    entries = (type == "ocd2")
                  ? LoadOcd2Buffer(raw.data(), raw.size(), fileName)
                  : LoadTextDictBuffer(raw.data(), raw.size());
  } else {
    std::string fullPath = ResolveFile(fileName, dirs);
    entries = (type == "ocd2") ? LoadOcd2File(fullPath) : LoadTextDictFile(fullPath);
  }
  std::unordered_map<std::string, std::vector<std::string>> multi;
  PairList pairs = EntriesToPairs(entries, multi);
  pushSource(std::move(pairs), std::move(multi));
  return true;
}

DictPtr ParseDict(const rapidjson::Value& doc,
                  const std::vector<std::string>& dirs,
                  const ConfigOptions& options) {
  std::vector<FastDict::DictSource> lists;
  uint8_t nextPriority = 0;
  GroupPolicy rootPolicy = GroupPolicy::ShortCircuit;
  if (doc.IsObject() && doc.HasMember("match_policy") && doc["match_policy"].IsString()) {
    std::string p = doc["match_policy"].GetString();
    if (p == "union") rootPolicy = GroupPolicy::Union;
  }
  if (!CollectDictPairs(doc, dirs, options, lists, rootPolicy, nextPriority,
                        rootPolicy == GroupPolicy::Union) ||
      lists.empty()) {
    return nullptr;
  }
  return FastDict::MergeGroupRanked(lists, rootPolicy);
}

std::vector<DictPtr> ParseChain(const rapidjson::Value& arr,
                                const std::vector<std::string>& dirs,
                                const ConfigOptions& options) {
  if (!arr.IsArray()) {
    throw std::runtime_error("conversion_chain must be an array");
  }
  std::vector<DictPtr> chain;
  for (const auto& item : arr.GetArray()) {
    if (!item.IsObject() || !item.HasMember("dict")) {
      throw std::runtime_error("chain item missing 'dict'");
    }
    DictPtr d = ParseDict(item["dict"], dirs, options);
    if (d) chain.push_back(std::move(d));
  }
  return chain;
}

}  // namespace

std::unique_ptr<ConverterEngine> ConverterEngine::LoadFromFile(
    const std::string& configPath,
    const std::vector<std::string>& searchDirs,
    const ConfigOptions& options) {
  std::string jsonText;
  bool cfgInZip = options.resourceZip && (!options.resourceZipFallback || !IsRegularFileUtf8(configPath));
  if (cfgInZip) {
    if (!options.resourceZip->ReadFile(configPath, jsonText)) {
      throw std::runtime_error("Config file not found in zip: " + configPath);
    }
  } else {
    jsonText = ReadTextFile(configPath);
  }
  rapidjson::Document doc;
  doc.Parse<rapidjson::kParseCommentsFlag | rapidjson::kParseTrailingCommasFlag>(
      jsonText.c_str());
  if (doc.HasParseError() || !doc.IsObject()) {
    throw std::runtime_error("Failed to parse JSON config: " + configPath);
  }

  std::vector<std::string> dirs;
  std::string cfgDir = ParentDir(configPath);
  if (!cfgDir.empty()) dirs.push_back(cfgDir);
  for (const auto& d : searchDirs) {
    if (!d.empty()) dirs.push_back(d);
  }

  auto engine = std::make_unique<ConverterEngine>();

  if (options.normOverride == NormOverride::ForceOff) {
    // Skip normalization
  } else if (doc.HasMember("normalization")) {
    engine->normChain_ = ParseChain(doc["normalization"], dirs, options);
    for (const auto& d : engine->normChain_) {
      if (d->ContainsNewlineInKey()) engine->normHasNewline_ = true;
    }
  } else if (options.normOverride == NormOverride::ForceOn) {
    try {
      std::shared_ptr<FastDict> d;
      if (options.resourceZip && !options.resourceZipFallback) {
        std::string raw;
        if (!options.resourceZip->ReadFile("CJK_Compatibility_Ideographs.ocd2", raw)) {
          throw std::runtime_error("Missing CJK_Compatibility_Ideographs.ocd2 in zip");
        }
        d = FastDict::FromEntries(LoadOcd2Buffer(raw.data(), raw.size(), "CJK_Compatibility_Ideographs.ocd2"));
      } else {
        try {
          std::string compatPath = ResolveFile("CJK_Compatibility_Ideographs.ocd2", dirs);
          d = FastDict::FromEntries(LoadOcd2File(compatPath));
        } catch (...) {
          if (!options.resourceZip) throw;
          std::string raw;
          if (!options.resourceZip->ReadFile("CJK_Compatibility_Ideographs.ocd2", raw)) throw;
          d = FastDict::FromEntries(LoadOcd2Buffer(raw.data(), raw.size(), "CJK_Compatibility_Ideographs.ocd2"));
        }
      }
      if (d->ContainsNewlineInKey()) engine->normHasNewline_ = true;
      engine->normChain_.push_back(std::move(d));
    } catch (...) {
      // Optional resource missing; leave normalization empty
    }
  }

  auto loadJiebaSeg = [&](const rapidjson::Value* segObj) {
    std::string dictName = "jieba_dict/jieba_merged.ocd2";
    std::string modelName = "jieba_dict/hmm_model.utf8";
    std::string userDictName = "jieba_dict/user.dict.utf8";
    if (segObj && segObj->HasMember("resources") && (*segObj)["resources"].IsObject()) {
      const auto& res = (*segObj)["resources"];
      if (res.HasMember("dict_path") && res["dict_path"].IsString()) {
        dictName = res["dict_path"].GetString();
      }
      if (res.HasMember("model_path") && res["model_path"].IsString()) {
        modelName = res["model_path"].GetString();
      }
      if (res.HasMember("user_dict_path") && res["user_dict_path"].IsString()) {
        userDictName = res["user_dict_path"].GetString();
      }
    }
    bool jiebaExternal = false;
    if (options.resourceZip && options.resourceZipFallback) {
      try { ResolveFile(dictName, dirs); jiebaExternal=true; } catch (...) {
        try { ResolveFile("jieba_dict/jieba.dict.utf8", dirs); jiebaExternal=true; } catch (...) {}
      }
    }
    if (options.resourceZip && (!options.resourceZipFallback || !jiebaExternal)) {
      std::string dictData;
      std::string usedDictName = dictName;
      if (!options.resourceZip->ReadFile(usedDictName, dictData)) {
        usedDictName = "jieba_dict/jieba.dict.utf8";
        if (!options.resourceZip->ReadFile(usedDictName, dictData)) {
          throw std::runtime_error("Jieba dictionary not found in zip: " + dictName);
        }
      }
      bool isOcd2 = (usedDictName.size() >= 5 &&
                     usedDictName.compare(usedDictName.size() - 5, 5, ".ocd2") == 0);
      std::string modelData;
      if (!options.resourceZip->ReadFile(modelName, modelData)) {
        throw std::runtime_error("HMM model not found in zip: " + modelName);
      }
      std::string userDictData;
      if (!isOcd2) {
        options.resourceZip->ReadFile(userDictName, userDictData);
      }
      engine->jieba_ = FastJieba::FromMemory(
          dictData, isOcd2, usedDictName, modelData, modelName, userDictData);
    } else {
      std::string dictPath;
      try {
        dictPath = ResolveFile(dictName, dirs);
      } catch (...) {
        dictPath = ResolveFile("jieba_dict/jieba.dict.utf8", dirs);
      }
      std::string modelPath = ResolveFile(modelName, dirs);
      std::string userDictPath;
      try {
        userDictPath = ResolveFile(userDictName, dirs);
      } catch (...) {
        userDictPath.clear();
      }
      engine->jieba_ = std::make_unique<FastJieba>(dictPath, modelPath, userDictPath);
    }
    engine->maxKeyCharsHint_ = std::max(engine->maxKeyCharsHint_,
                                        engine->jieba_->MaxWordRunes());
  };

  if (options.segOverride == SegOverride::ForceJieba) {
    const rapidjson::Value* segObj =
        (doc.HasMember("segmentation") && doc["segmentation"].IsObject()) ? &doc["segmentation"] : nullptr;
    loadJiebaSeg(segObj);
  } else if (doc.HasMember("segmentation")) {
    const auto& seg = doc["segmentation"];
    if (!seg.IsObject() || !seg.HasMember("type") || !seg["type"].IsString()) {
      throw std::runtime_error("Invalid segmentation object");
    }
    std::string segType = seg["type"].GetString();
    if (segType == "mmseg" || options.segOverride == SegOverride::ForceMmseg) {
      if (segType == "mmseg" && seg.HasMember("dict")) {
        ConfigOptions segOpts;
        segOpts.includeTofuRiskDictionaries = true;
        segOpts.resourceZip = options.resourceZip; segOpts.resourceZipFallback = options.resourceZipFallback;
        engine->mmsegDict_ = ParseDict(seg["dict"], dirs, segOpts);
        if (engine->mmsegDict_) {
          engine->segHasNewline_ = engine->mmsegDict_->ContainsNewlineInKey();
          engine->maxKeyCharsHint_ = std::max(engine->maxKeyCharsHint_,
                                              engine->mmsegDict_->KeyMaxLength());
        }
      }
    } else if (segType == "jieba") {
      loadJiebaSeg(&seg);
    } else {
      throw std::runtime_error("Unsupported segmentation type: " + segType);
    }
  }

  if (!doc.HasMember("conversion_chain")) {
    throw std::runtime_error("Config missing conversion_chain");
  }
  engine->mainChain_ = ParseChain(doc["conversion_chain"], dirs, options);
  for (const auto& d : engine->mainChain_) {
    engine->maxKeyCharsHint_ = std::max(engine->maxKeyCharsHint_, d->KeyMaxLength());
  }

  return engine;
}

namespace {

inline const char* SkipNonCandidateBytes(const FastDict& dict, const char* p, const char* end) noexcept {
  if (!dict.AsciiHasCandidate()) {
    while (end - p >= 8) {
      uint64_t chunk;
      std::memcpy(&chunk, p, 8);
      if (chunk & 0x8080808080808080ULL) break;
      p += 8;
    }
  }
  while (p < end) {
    uint8_t b = static_cast<uint8_t>(*p);
    if (!dict.CanStartWithByte(b)) {
      ++p;
      continue;
    }
    if (b >= 0xE0 && b <= 0xEF && (end - p) >= 3) {
      uint8_t b1 = static_cast<uint8_t>(p[1]);
      uint8_t b2 = static_cast<uint8_t>(p[2]);
      if ((b1 & 0xC0) == 0x80 && (b2 & 0xC0) == 0x80) {
        uint32_t cp = (static_cast<uint32_t>(b & 0x0F) << 12) |
                      (static_cast<uint32_t>(b1 & 0x3F) << 6) |
                      static_cast<uint32_t>(b2 & 0x3F);
        if (!dict.CanStartWithBmp(cp)) {
          p += 3;
          continue;
        }
      }
    } else if (b >= 0xC2 && b <= 0xDF && (end - p) >= 2) {
      uint8_t b1 = static_cast<uint8_t>(p[1]);
      if ((b1 & 0xC0) == 0x80) {
        uint32_t cp = (static_cast<uint32_t>(b & 0x1F) << 6) |
                      static_cast<uint32_t>(b1 & 0x3F);
        if (!dict.CanStartWithBmp(cp)) {
          p += 2;
          continue;
        }
      }
    }
    break;
  }
  return p;
}

}  // namespace

bool ConverterEngine::ApplyDict(const FastDict& dict, std::string_view input, std::string& out) const {
  if (input.empty()) return false;
  bool modified = false;
  const char* p = input.data();
  const char* end = p + input.size();
  while (p < end) {
    const char* skipStart = p;
    p = SkipNonCandidateBytes(dict, p, end);
    if (p != skipStart) {
      out.append(skipStart, static_cast<size_t>(p - skipStart));
      if (p >= end) break;
    }

    size_t rem = static_cast<size_t>(end - p);
    MatchResult m = dict.MatchPrefix(p, rem);
    if (m.matched) {
      modified = true;
      size_t klen = m.keyLength <= rem ? m.keyLength : rem;
      out.append(m.value.data(), m.value.size());
      p += klen;
    } else {
      const char* runStart = p;
      size_t idsLen = NextIDSLength(p, rem);
      size_t adv = idsLen > 0 ? idsLen : NextCharLength(p, rem);
      p += (adv <= rem ? adv : rem);
      p = SkipNonCandidateBytes(dict, p, end);
      out.append(runStart, static_cast<size_t>(p - runStart));
    }
  }
  return modified;
}

// Lazy-copy variant: avoids writing to `out` at all when nothing in `input` matches `dict`.
// Safe byte-level and BMP char-level skip: non-candidate bytes and BMP codepoints can never start a dict key.
bool ConverterEngine::ApplyDictOrDetect(const FastDict& dict, std::string_view input, std::string& out) const {
  if (input.empty()) return false;
  const char* base = input.data();
  const char* p = base;
  const char* end = base + input.size();
  while (p < end) {
    p = SkipNonCandidateBytes(dict, p, end);
    if (p >= end) break;
    size_t rem = static_cast<size_t>(end - p);
    MatchResult m = dict.MatchPrefix(p, rem);
    if (!m.matched) {
      size_t idsLen = NextIDSLength(p, rem);
      size_t adv = idsLen > 0 ? idsLen : NextCharLength(p, rem);
      p += (adv <= rem ? adv : rem);
      continue;
    }
    // First match found: copy untouched prefix into `out`, append match, then finish rest.
    out.clear();
    out.append(base, static_cast<size_t>(p - base));
    size_t klen = m.keyLength <= rem ? m.keyLength : rem;
    out.append(m.value.data(), m.value.size());
    p += klen;
    if (p < end) {
      ApplyDict(dict, std::string_view(p, static_cast<size_t>(end - p)), out);
    }
    return true;
  }
  return false;
}

void ConverterEngine::ApplyChain(const std::vector<DictPtr>& chain,
                                 std::string_view segment,
                                 std::string& out,
                                 WorkerScratch& scratch) const {
  if (chain.empty()) {
    out.append(segment.data(), segment.size());
    return;
  }
  if (chain.size() == 1) {
    ApplyDict(*chain[0], segment, out);
    return;
  }

  std::string_view cur = segment;
  bool inA = false;
  for (size_t i = 0; i + 1 < chain.size(); ++i) {
    std::string& dst = inA ? scratch.stageBufB : scratch.stageBufA;
    if (ApplyDictOrDetect(*chain[i], cur, dst)) {
      cur = dst;
      inA = !inA;
    }
  }
  ApplyDict(*chain.back(), cur, out);
}

void ConverterEngine::ConvertSegmentBlock(std::string_view block,
                                          std::string& out,
                                          WorkerScratch& scratch) const {
  if (block.empty()) return;
  std::string_view working = block;
  if (!normChain_.empty()) {
    bool inNorm = false;
    for (size_t i = 0; i < normChain_.size(); ++i) {
      std::string& dst = inNorm ? scratch.stageBufB : scratch.normBuf;
      if (ApplyDictOrDetect(*normChain_[i], working, dst)) {
        working = dst;
        inNorm = !inNorm;
      }
    }
  }

  if (jieba_) {
    jieba_->Segment(working, scratch.jieba, [&](std::string_view seg) {
      ApplyChain(mainChain_, seg, out, scratch);
    });
  } else if (mmsegDict_) {
    const FastDict& mm = *mmsegDict_;
    const char* p = working.data();
    const char* end = p + working.size();
    const char* segStart = p;
    while (p < end) {
      size_t rem = static_cast<size_t>(end - p);
      if (!mm.CanStartWithByte(static_cast<uint8_t>(*p))) {
        p += NextCharLength(p, rem);
        while (p < end && !mm.CanStartWithByte(static_cast<uint8_t>(*p))) {
          size_t nrem = static_cast<size_t>(end - p);
          size_t ni = NextIDSLength(p, nrem);
          p += (ni > 0 ? ni : NextCharLength(p, nrem));
        }
        continue;
      }
      MatchResult m = mm.MatchPrefix(p, rem);
      if (!m.matched) {
        size_t ni = NextIDSLength(p, rem);
        p += (ni > 0 ? ni : NextCharLength(p, rem));
      } else {
        if (p > segStart) {
          ApplyChain(mainChain_, std::string_view(segStart, static_cast<size_t>(p - segStart)), out, scratch);
        }
        ApplyChain(mainChain_, std::string_view(p, m.keyLength), out, scratch);
        p += m.keyLength;
        segStart = p;
      }
    }
    if (p > segStart) {
      ApplyChain(mainChain_, std::string_view(segStart, static_cast<size_t>(p - segStart)), out, scratch);
    }
  } else {
    ApplyChain(mainChain_, working, out, scratch);
  }
}

void ConverterEngine::Convert(std::string_view input, std::string& output,
                              WorkerScratch& scratch) const {
  output.clear();
  if (input.empty()) return;
  output.reserve(input.size() + input.size() / 8 + 16);

  if (!normHasNewline_ && !segHasNewline_) {
    const char* p = input.data();
    const char* end = p + input.size();
    while (p < end) {
      const char* nl = static_cast<const char*>(std::memchr(p, '\n', static_cast<size_t>(end - p)));
      if (!nl) {
        ConvertSegmentBlock(std::string_view(p, static_cast<size_t>(end - p)), output, scratch);
        break;
      }
      if (nl > p) {
        ConvertSegmentBlock(std::string_view(p, static_cast<size_t>(nl - p)), output, scratch);
      }
      output.push_back('\n');
      p = nl + 1;
    }
    return;
  }

  ConvertSegmentBlock(input, output, scratch);
}

size_t ConverterEngine::FindSegmentBoundary(const char* data,
                                            size_t windowBegin,
                                            size_t windowEnd,
                                            size_t targetOffset,
                                            WorkerScratch& scratch) const {
  if (windowEnd <= windowBegin) return targetOffset;
  std::string_view win(data + windowBegin, windowEnd - windowBegin);

  std::string_view segInput = win;
  if (!normChain_.empty()) {
    bool inNorm = false;
    for (size_t i = 0; i < normChain_.size(); ++i) {
      std::string& dst = inNorm ? scratch.stageBufB : scratch.normBuf;
      if (ApplyDictOrDetect(*normChain_[i], segInput, dst)) {
        segInput = dst;
        inNorm = !inNorm;
      }
    }
    if (segInput.size() != win.size()) {
      segInput = win;
    }
  }

  const size_t relTarget = targetOffset > windowBegin ? (targetOffset - windowBegin) : 0;
  const size_t margin = std::min<size_t>(win.size() / 4, 32);
  size_t bestRel = relTarget;
  size_t bestDist = SIZE_MAX;

  auto considerBoundary = [&](size_t relEnd) {
    if (relEnd <= margin || relEnd + margin >= win.size()) return;
    size_t dist = (relEnd >= relTarget) ? (relEnd - relTarget) : (relTarget - relEnd);
    if (dist < bestDist) {
      bestDist = dist;
      bestRel = relEnd;
    }
  };

  const char* base = segInput.data();
  if (jieba_) {
    jieba_->Segment(segInput, scratch.jieba, [&](std::string_view seg) {
      size_t relEnd = static_cast<size_t>((seg.data() + seg.size()) - base);
      considerBoundary(relEnd);
    });
  } else if (mmsegDict_) {
    // Protect interior positions of matches in both mmsegDict_ AND mainChain_[0]
    // (fixes hk2sp/tw2sp where HKPhrasesRev/TWPhrasesRev contain phrases absent from TSPhrases).
    std::vector<uint8_t> inside(segInput.size(), 0);
    auto markMatches = [&](const FastDict& dict) {
      const char* p = base;
      const char* end = base + segInput.size();
      while (p < end) {
        size_t rem = static_cast<size_t>(end - p);
        MatchResult m = dict.MatchPrefix(p, rem);
        size_t adv = m.matched ? m.keyLength : NextCharLength(p, rem);
        if (adv == 0 || adv > rem) adv = rem;
        size_t s = static_cast<size_t>(p - base);
        if (m.matched && adv > 1) {
          for (size_t k = s + 1; k < s + adv && k < inside.size(); ++k) {
            inside[k] = 1;
          }
        }
        p += adv;
      }
    };
    markMatches(*mmsegDict_);
    if (!mainChain_.empty()) {
      markMatches(*mainChain_[0]);
    }
    const char* p = base;
    const char* end = base + segInput.size();
    while (p < end) {
      size_t rem = static_cast<size_t>(end - p);
      size_t adv = NextCharLength(p, rem);
      if (adv == 0 || adv > rem) adv = rem;
      p += adv;
      size_t relEnd = static_cast<size_t>(p - base);
      if (relEnd < inside.size() && inside[relEnd] == 0) {
        considerBoundary(relEnd);
      }
    }
  } else {
    return AlignToUtf8StartForward(data, targetOffset, windowEnd);
  }

  size_t absCut = windowBegin + bestRel;
  return AlignToUtf8StartForward(data, absCut, windowEnd);
}

std::string ConverterEngine::ResolveConfigWithVirtualFallback(
    const std::string& configArg,
    const std::vector<std::string>& searchDirs,
    ConfigOptions& cfgOpts,
    bool* usedVirtual) {
  if (usedVirtual) *usedVirtual = false;
  auto tryPath = [&](const std::string& p) -> std::string {
    if (cfgOpts.resourceZip && cfgOpts.resourceZipFallback) {
      if (IsRegularFileUtf8(p)) return p;
      if (p.size() < 5 || p.compare(p.size() - 5, 5, ".json") != 0) { std::string w=p+".json"; if(IsRegularFileUtf8(w)) return w; }
      if (auto hit = cfgOpts.resourceZip->FindCanonicalName(p); !hit.empty()) return hit;
      if (p.size() < 5 || p.compare(p.size() - 5, 5, ".json") != 0) { std::string w=p+".json"; if(auto hit=cfgOpts.resourceZip->FindCanonicalName(w); !hit.empty()) return hit; }
      return "";
    }
    if (cfgOpts.resourceZip) {
      if (auto hit = cfgOpts.resourceZip->FindCanonicalName(p); !hit.empty()) return hit;
      if (p.size() < 5 || p.compare(p.size() - 5, 5, ".json") != 0) {
        std::string withJson = p + ".json";
        if (auto hit = cfgOpts.resourceZip->FindCanonicalName(withJson); !hit.empty()) return hit;
      }
      return "";
    }
    if (IsRegularFileUtf8(p)) return p;
    if (p.size() < 5 || p.compare(p.size() - 5, 5, ".json") != 0) {
      std::string withJson = p + ".json";
      if (IsRegularFileUtf8(withJson)) return withJson;
    }
    return "";
  };
  auto resolveDirect = [&](const std::string& arg) -> std::string {
    if (auto hit = tryPath(arg); !hit.empty()) return hit;
    if (!cfgOpts.resourceZip || cfgOpts.resourceZipFallback) {
      for (const auto& d : searchDirs) {
        if (d.empty()) continue;
        std::string p = JoinPath(d, arg);
        if (auto hit = tryPath(p); !hit.empty()) return hit;
      }
    }
    return "";
  };

  if (auto hit = resolveDirect(configArg); !hit.empty()) {
    return hit;
  }

  std::string stem = configArg;
  if (stem.size() > 5 && stem.compare(stem.size() - 5, 5, ".json") == 0) {
    stem.resize(stem.size() - 5);
  }
  if (stem.size() > 6 && stem.compare(stem.size() - 6, 6, "_jieba") == 0) {
    std::string baseName = stem.substr(0, stem.size() - 6) + ".json";
    if (auto hit = resolveDirect(baseName); !hit.empty()) {
      cfgOpts.segOverride = SegOverride::ForceJieba;
      if (usedVirtual) *usedVirtual = true;
      return hit;
    }
  }
  throw std::runtime_error("Config file not found: " + configArg);
}

void ConverterEngine::Segment(std::string_view input,
                              std::vector<std::string>& outSegments,
                              WorkerScratch& scratch) const {
  outSegments.clear();
  if (input.empty()) return;

  std::string_view working = input;
  if (!normChain_.empty()) {
    bool inNorm = false;
    for (size_t i = 0; i < normChain_.size(); ++i) {
      std::string& dst = inNorm ? scratch.stageBufB : scratch.normBuf;
      if (ApplyDictOrDetect(*normChain_[i], working, dst)) {
        working = dst;
        inNorm = !inNorm;
      }
    }
  }

  if (jieba_) {
    jieba_->Segment(working, scratch.jieba, [&](std::string_view seg) {
      outSegments.emplace_back(seg);
    });
  } else if (mmsegDict_) {
    const FastDict& mm = *mmsegDict_;
    const char* p = working.data();
    const char* end = p + working.size();
    const char* segStart = p;
    while (p < end) {
      size_t rem = static_cast<size_t>(end - p);
      if (!mm.CanStartWithByte(static_cast<uint8_t>(*p))) {
        p += NextCharLength(p, rem);
        while (p < end && !mm.CanStartWithByte(static_cast<uint8_t>(*p))) {
          size_t nrem = static_cast<size_t>(end - p);
          size_t ni = NextIDSLength(p, nrem);
          p += (ni > 0 ? ni : NextCharLength(p, nrem));
        }
        continue;
      }
      MatchResult m = mm.MatchPrefix(p, rem);
      if (!m.matched) {
        size_t ni = NextIDSLength(p, rem);
        p += (ni > 0 ? ni : NextCharLength(p, rem));
      } else {
        if (p > segStart) {
          outSegments.emplace_back(segStart, static_cast<size_t>(p - segStart));
        }
        outSegments.emplace_back(p, m.keyLength);
        p += m.keyLength;
        segStart = p;
      }
    }
    if (p > segStart) {
      outSegments.emplace_back(segStart, static_cast<size_t>(p - segStart));
    }
  } else {
    outSegments.emplace_back(working);
  }
}

InspectResult ConverterEngine::Inspect(std::string_view input,
                                       WorkerScratch& scratch) const {
  InspectResult res;
  res.input.assign(input);
  std::string_view mainIn = input;
  if (!normChain_.empty()) {
    std::string cur(input);
    res.normStages.reserve(normChain_.size());
    for (size_t s = 0; s < normChain_.size(); ++s) {
      std::string next;
      ApplyDict(*normChain_[s], cur, next);
      res.normStages.push_back({next});
      cur.swap(next);
    }
    res.normOutput = cur;
    mainIn = res.normOutput;
  }

  Segment(mainIn, res.segments, scratch);

  res.stages.reserve(mainChain_.size());
  const std::vector<std::string>* prev = &res.segments;
  for (size_t s = 0; s < mainChain_.size(); ++s) {
    std::vector<std::string> stageOut;
    stageOut.reserve(prev->size());
    std::string buf;
    for (const auto& seg : *prev) {
      buf.clear();
      ApplyDict(*mainChain_[s], seg, buf);
      stageOut.push_back(buf);
    }
    res.stages.push_back(std::move(stageOut));
    prev = &res.stages.back();
  }

  for (const auto& seg : *prev) {
    res.output.append(seg);
  }
  return res;
}

namespace {

struct AlignRun {
  size_t srcLen = 0;
  size_t dstLen = 0;
  bool ambiguous = false;
};

void WalkStageAmbig(const FastDict& dict, std::string_view in, std::string& out,
                    std::vector<AlignRun>& runs) {
  const char* pstr = in.data();
  const char* const end = pstr + in.size();
  while (pstr < end) {
    const size_t remaining = static_cast<size_t>(end - pstr);
    MatchResult m = dict.MatchPrefix(pstr, remaining);
    if (!m.matched) {
      size_t charLen = NextIDSLength(pstr, remaining);
      if (charLen == 0) charLen = NextCharLength(pstr, remaining);
      if (charLen > remaining) charLen = remaining;
      if (charLen == 0) break;
      out.append(pstr, charLen);
      runs.push_back(AlignRun{charLen, charLen, false});
      pstr += charLen;
    } else {
      size_t keyLen = std::min(m.keyLength, remaining);
      std::string_view matchedKey(pstr, keyLen);
      bool isAmbig = (dict.GetMultiValues(matchedKey) != nullptr);
      out.append(m.value.data(), m.value.size());
      runs.push_back(AlignRun{keyLen, m.value.size(), isAmbig});
      pstr += keyLen;
    }
  }
}

std::vector<AlignRun> ComposeRuns(const std::vector<AlignRun>& a,
                                  const std::vector<AlignRun>& b) {
  std::vector<AlignRun> out;
  size_t ia = 0, ib = 0;
  while (ia < a.size() && ib < b.size()) {
    size_t srcLen = a[ia].srcLen;
    size_t aMid = a[ia].dstLen;
    bool ambiguous = a[ia].ambiguous;
    ++ia;
    size_t bMid = b[ib].srcLen;
    size_t dstLen = b[ib].dstLen;
    ambiguous = ambiguous || b[ib].ambiguous;
    ++ib;
    while (aMid != bMid) {
      if (aMid < bMid) {
        if (ia >= a.size()) break;
        srcLen += a[ia].srcLen;
        aMid += a[ia].dstLen;
        ambiguous = ambiguous || a[ia].ambiguous;
        ++ia;
      } else {
        if (ib >= b.size()) break;
        bMid += b[ib].srcLen;
        dstLen += b[ib].dstLen;
        ambiguous = ambiguous || b[ib].ambiguous;
        ++ib;
      }
    }
    out.push_back(AlignRun{srcLen, dstLen, ambiguous});
  }
  for (; ia < a.size(); ++ia) {
    if (out.empty()) out.push_back(AlignRun{0, 0, false});
    out.back().srcLen += a[ia].srcLen;
    out.back().ambiguous = out.back().ambiguous || a[ia].ambiguous;
  }
  return out;
}

std::vector<std::string> ExpandCandidates(const std::vector<DictPtr>& chain,
                                          std::string_view source,
                                          const std::string& defaultOut) {
  constexpr size_t kMaxFrontier = 32;
  constexpr size_t kMaxCandidates = 16;

  std::vector<std::string> frontier;
  frontier.emplace_back(source);

  for (const auto& dictPtr : chain) {
    if (!dictPtr) continue;
    const FastDict& dict = *dictPtr;
    std::vector<std::string> nextFrontier;
    for (const std::string& cur : frontier) {
      std::vector<std::string> expanded = {""};
      const char* p = cur.data();
      const char* const end = p + cur.size();
      while (p < end) {
        const size_t rem = static_cast<size_t>(end - p);
        MatchResult m = dict.MatchPrefix(p, rem);
        if (!m.matched) {
          size_t cl = NextIDSLength(p, rem);
          if (cl == 0) cl = NextCharLength(p, rem);
          if (cl > rem) cl = rem;
          if (cl == 0) break;
          for (auto& s : expanded) s.append(p, cl);
          p += cl;
        } else {
          size_t keyLen = std::min(m.keyLength, rem);
          const auto* mv = dict.GetMultiValues(std::string_view(p, keyLen));
          if (mv && mv->size() > 1 && expanded.size() < kMaxFrontier) {
            std::vector<std::string> branched;
            branched.reserve(std::min(kMaxFrontier, expanded.size() * mv->size()));
            for (const auto& base : expanded) {
              for (const auto& val : *mv) {
                if (branched.size() >= kMaxFrontier) break;
                branched.push_back(base + val);
              }
              if (branched.size() >= kMaxFrontier) break;
            }
            expanded.swap(branched);
          } else {
            for (auto& s : expanded) s.append(m.value.data(), m.value.size());
          }
          p += keyLen;
        }
      }
      for (auto& cand : expanded) {
        if (nextFrontier.size() >= kMaxFrontier) break;
        if (std::find(nextFrontier.begin(), nextFrontier.end(), cand) == nextFrontier.end()) {
          nextFrontier.push_back(std::move(cand));
        }
      }
      if (nextFrontier.size() >= kMaxFrontier) break;
    }
    frontier.swap(nextFrontier);
  }

  std::vector<std::string> result;
  result.push_back(defaultOut);
  for (auto& cand : frontier) {
    if (result.size() >= kMaxCandidates) break;
    if (std::find(result.begin(), result.end(), cand) == result.end()) {
      result.push_back(std::move(cand));
    }
  }
  return result;
}

}  // namespace

AmbiguityResult ConverterEngine::ConvertWithAmbiguities(std::string_view input,
                                                        WorkerScratch& scratch,
                                                        bool collectCandidates) const {
  AmbiguityResult result;
  if (input.empty()) return result;

  std::string_view text = input;
  std::string normalized;
  if (!normChain_.empty()) {
    std::string cur(input);
    std::string next;
    for (const auto& d : normChain_) {
      next.clear();
      ApplyDict(*d, cur, next);
      cur.swap(next);
    }
    normalized.swap(cur);
    text = normalized;
  }

  std::unordered_map<std::string, size_t> sourceIndexes;
  auto walkSegment = [&](std::string_view segView) {
    std::vector<AlignRun> aligned;
    std::string current(segView);
    bool firstStage = true;
    std::vector<AlignRun> stageRuns;
    std::string next;
    for (const auto& dictPtr : mainChain_) {
      if (!dictPtr) continue;
      stageRuns.clear();
      next.clear();
      next.reserve(current.size() + current.size() / 5);
      WalkStageAmbig(*dictPtr, current, next, stageRuns);
      aligned = firstStage ? std::move(stageRuns) : ComposeRuns(aligned, stageRuns);
      firstStage = false;
      current.swap(next);
    }
    if (firstStage) {
      aligned.push_back(AlignRun{segView.size(), segView.size(), false});
    }

    size_t srcOffset = 0;
    size_t dstOffset = result.output.size();
    for (const AlignRun& run : aligned) {
      if (run.ambiguous) {
        std::string source(segView.substr(srcOffset, run.srcLen));
        auto ins = sourceIndexes.emplace(source, result.sources.size());
        if (ins.second) {
          result.sources.push_back(source);
        }
        AmbiguousSpan sp;
        sp.outputOffset = dstOffset;
        sp.outputLength = run.dstLen;
        sp.sourceIndex = ins.first->second;
        if (collectCandidates) {
          std::string defaultOut = current.substr(dstOffset - result.output.size(), run.dstLen);
          sp.candidates = ExpandCandidates(mainChain_, source, defaultOut);
        }
        result.ambiguities.push_back(std::move(sp));
      }
      srcOffset += run.srcLen;
      dstOffset += run.dstLen;
    }
    result.output.append(current);
  };

  if (!jieba_ && !mmsegDict_) {
    walkSegment(text);
  } else {
    std::vector<std::string> segments;
    Segment(text, segments, scratch);
    for (const auto& seg : segments) {
      walkSegment(seg);
    }
  }
  return result;
}

}  // namespace opencc_plus
