#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "config_engine.hpp"
#include "encoding.hpp"
#include "platform_io.hpp"
#include "rapidjson/prettywriter.h"
#include "rapidjson/stringbuffer.h"
#include "rapidjson/writer.h"
#include "resource_zip.hpp"
#include "embedded_zip.hpp"
#include "stream_engine.hpp"

#ifdef _WIN32
#include "gui_win32.hpp"
#endif

namespace {

constexpr const char* kAppVersion = "0.0.1.3";

enum class OutputMode { Convert, Segmentation, Inspect, Ambiguities };

bool ParseStrictUInt(const std::string& s, size_t minVal, size_t maxVal, size_t& out) {
  if (s.empty()) return false;
  size_t val = 0;
  for (unsigned char ch : s) {
    if (ch < '0' || ch > '9') return false;
    size_t digit = static_cast<size_t>(ch - '0');
    if (val > (maxVal - digit) / 10) return false;
    val = val * 10 + digit;
  }
  if (val < minVal || val > maxVal) return false;
  out = val;
  return true;
}

void PrintUsage(const char* prog, std::ostream& os = std::cout) {
  std::string progName = prog ? prog : "opencc-pro";
  size_t slashPos = progName.find_last_of("/\\");
  if (slashPos != std::string::npos) {
    progName = progName.substr(slashPos + 1);
  }
  os
      << "\nOpenCC Pro v" << kAppVersion << "\n"
      << "Author: skyuns | License: Apache-2.0 (includes miniz, cppjieba, MIT License)\n"
      << "Project: https://github.com/skyuns/OpenCC-Pro\n"
      << "Usage: " << progName << " [options]\n"
      << "  -c, --config <file>                  Config file (e.g. tw2s.json, or any *_jieba virtual variant or custom .json)\n"
      << "  -i, --input <file>                   Input file (default: stdin)\n"
      << "  -o, --output <file>                  Output file (default: stdout)\n"
      << "  --path <dir>                         Additional search path for configs/dicts\n"
      << "  --in-place                           Allow -i and -o to refer to the same file\n"
      << "  --include-tofu-risk-dictionaries     Include dictionaries with may_output_tofu\n"
      << "  --segmentation                       Output segmentation result as JSON per line\n"
      << "  --inspect                            Output full per-stage inspection JSON per line\n"
      << "  --ambiguities                        Output ambiguity JSONL stream (def/lit/amb/end)\n"
      << "  --measured_result <file>             Write timing measurement JSON to <file>\n"
      << "  --noflush <0|1>                      Accepted for official CLI compatibility\n"
      << "  --resource-zip <file>                Load configs and dicts from ZIP (STORED/DEFLATE)\n"
      << "  --, --ignore_rest                    Stop parsing remaining arguments\n"
      << "  --from-encoding, --encoding <enc>    [Pro] utf8|auto|utf16le|utf16be|big5|gbk|gb18030|shift_jis|euc-jp|iso-2022-jp\n"
      << "  --to-encoding <enc>                  [Pro] same|utf8|utf16le|utf16be|big5|gbk|gb18030|shift_jis|euc-jp|iso-2022-jp\n"
      << "  -t, --threads <N> (or -j <N>)        [Pro] Worker threads, 0=auto or 1..256 (default: auto)\n"
      << "  --chunk-kb <KB>                      [Pro] Target chunk size in KB, 64..2048 (default: 512)\n"
      << "  --measure                            [Pro] Print load/convert timing to stderr\n"
      << "  --version                            Display version information and exit\n"
      << "  -h, --help                           Show this help message\n"
      << "\n"
      << "Common built-in config names (bundled dictionaries):\n"
      << "  s2t, t2s, s2tw, tw2s, s2hk, hk2s, s2twp, tw2sp, t2tw, tw2t, t2hk, hk2t, t2jp, jp2t,\n"
      << "  s2t_jieba, s2tw_jieba, s2twp_jieba, tw2s_jieba, tw2sp_jieba, s2hk_jieba, hk2s_jieba\n"
      << "Press Enter to return to the command prompt.\n";
}

bool ReadLineBinary(FILE* fp, std::string& line) {
  line.clear();
  int ch = 0;
  while ((ch = std::fgetc(fp)) != EOF) {
    if (ch == '\n') return true;
    line.push_back(static_cast<char>(ch));
  }
  return !line.empty();
}

std::string SerializeSegmentationJson(const std::string& input,
                                      const std::vector<std::string>& segments) {
  rapidjson::StringBuffer buf;
  rapidjson::Writer<rapidjson::StringBuffer> w(buf);
  w.StartObject();
  w.Key("input");
  w.String(input.data(), static_cast<rapidjson::SizeType>(input.size()));
  w.Key("segments");
  w.StartArray();
  for (const auto& s : segments) {
    w.String(s.data(), static_cast<rapidjson::SizeType>(s.size()));
  }
  w.EndArray();
  w.EndObject();
  return std::string(buf.GetString(), buf.GetSize());
}

std::string SerializeInspectJson(const opencc_plus::InspectResult& r) {
  rapidjson::StringBuffer buf;
  rapidjson::Writer<rapidjson::StringBuffer> w(buf);
  auto writeStages = [&](const std::vector<std::vector<std::string>>& stages) {
    w.Key("stages");
    w.StartArray();
    for (size_t i = 0; i < stages.size(); ++i) {
      w.StartObject();
      w.Key("index");
      w.Uint64(i + 1);
      w.Key("segments");
      w.StartArray();
      for (const auto& s : stages[i]) w.String(s.data(), static_cast<rapidjson::SizeType>(s.size()));
      w.EndArray();
      w.EndObject();
    }
    w.EndArray();
  };
  auto writeStrArr = [&](const char* key, const std::vector<std::string>& arr) {
    w.Key(key);
    w.StartArray();
    for (const auto& s : arr) w.String(s.data(), static_cast<rapidjson::SizeType>(s.size()));
    w.EndArray();
  };

  w.StartObject();
  w.Key("input");
  w.String(r.input.data(), static_cast<rapidjson::SizeType>(r.input.size()));
  if (!r.normStages.empty()) {
    writeStrArr("segments", {});
    writeStages({});
    w.Key("pipelineStages");
    w.StartArray();
    // Stage 0: normalization
    w.StartObject();
    w.Key("input");
    w.String(r.input.data(), static_cast<rapidjson::SizeType>(r.input.size()));
    writeStrArr("segments", {r.input});
    writeStages(r.normStages);
    w.Key("pipelineStages"); w.StartArray(); w.EndArray();
    w.Key("output");
    w.String(r.normOutput.data(), static_cast<rapidjson::SizeType>(r.normOutput.size()));
    w.EndObject();
    // Stage 1: main converter
    w.StartObject();
    w.Key("input");
    w.String(r.normOutput.data(), static_cast<rapidjson::SizeType>(r.normOutput.size()));
    writeStrArr("segments", r.segments);
    writeStages(r.stages);
    w.Key("pipelineStages"); w.StartArray(); w.EndArray();
    w.Key("output");
    w.String(r.output.data(), static_cast<rapidjson::SizeType>(r.output.size()));
    w.EndObject();
    w.EndArray();
  } else {
    writeStrArr("segments", r.segments);
    writeStages(r.stages);
    w.Key("pipelineStages"); w.StartArray(); w.EndArray();
  }
  w.Key("output");
  w.String(r.output.data(), static_cast<rapidjson::SizeType>(r.output.size()));
  w.EndObject();
  return std::string(buf.GetString(), buf.GetSize());
}

void WriteMeasuredResultJson(const std::string& path,
                             const std::string& configArg,
                             const std::string& inputPath,
                             const std::string& outputPath,
                             double loadMs,
                             double convertMs,
                             double writeMs,
                             double totalMs,
                             uint64_t inputBytes,
                             uint64_t outputBytes,
                             bool lineByLine,
                             OutputMode mode) {
  rapidjson::StringBuffer buf;
  rapidjson::PrettyWriter<rapidjson::StringBuffer> w(buf);
  (void)lineByLine;
  const char* m = "line_by_line";
  const char* om = "convert";
  if (mode == OutputMode::Segmentation) {
    m = "segmentation";
    om = "segmentation";
  } else if (mode == OutputMode::Inspect) {
    m = "inspect";
    om = "inspect";
  } else if (mode == OutputMode::Ambiguities) {
    m = "ambiguities";
    om = "ambiguities";
  }
  w.StartObject();
  w.Key("config");
  w.String(configArg.data(), static_cast<rapidjson::SizeType>(configArg.size()));
  w.Key("input");
  if (inputPath.empty()) w.Null();
  else w.String(inputPath.data(), static_cast<rapidjson::SizeType>(inputPath.size()));
  w.Key("output");
  if (outputPath.empty()) w.Null();
  else w.String(outputPath.data(), static_cast<rapidjson::SizeType>(outputPath.size()));
  w.Key("mode");
  w.String(m);
  w.Key("output_mode");
  w.String(om);
  w.Key("load_ms");
  w.Double(loadMs);
  w.Key("convert_ms");
  w.Double(convertMs);
  w.Key("write_ms");
  w.Double(writeMs);
  w.Key("total_ms");
  w.Double(totalMs);
  w.Key("input_bytes");
  w.Uint64(inputBytes);
  w.Key("output_bytes");
  w.Uint64(outputBytes);
  w.EndObject();

  FILE* fp = opencc_plus::OpenFileUtf8(path, "wb");
  if (!fp) {
    throw std::runtime_error("Cannot write --measured_result file: " + path);
  }
  std::fwrite(buf.GetString(), 1, buf.GetSize(), fp);
  std::fputc('\n', fp);
  std::fclose(fp);
}

size_t WriteAmbiguitiesJsonl(const opencc_plus::AmbiguityResult& res, FILE* fout) {
  rapidjson::StringBuffer buf;
  size_t bytesWritten = 0;
  auto flush = [&]() {
    std::fwrite(buf.GetString(), 1, buf.GetSize(), fout);
    std::fputc('\n', fout);
    bytesWritten += buf.GetSize() + 1;
    buf.Clear();
  };

  for (const std::string& src : res.sources) {
    rapidjson::Writer<rapidjson::StringBuffer> w(buf);
    w.StartObject();
    w.Key("def");
    w.String(src.data(), static_cast<rapidjson::SizeType>(src.size()));
    w.EndObject();
    flush();
  }

  size_t consumed = 0;
  auto writeLit = [&](size_t until) {
    if (until > consumed) {
      rapidjson::Writer<rapidjson::StringBuffer> w(buf);
      w.StartObject();
      w.Key("lit");
      w.String(res.output.data() + consumed, static_cast<rapidjson::SizeType>(until - consumed));
      w.EndObject();
      flush();
    }
  };

  for (const auto& sp : res.ambiguities) {
    writeLit(sp.outputOffset);
    rapidjson::Writer<rapidjson::StringBuffer> w(buf);
    w.StartObject();
    w.Key("amb");
    w.StartObject();
    w.Key("t");
    w.String(res.output.data() + sp.outputOffset, static_cast<rapidjson::SizeType>(sp.outputLength));
    w.Key("s");
    w.Uint64(sp.sourceIndex);
    w.EndObject();
    w.EndObject();
    flush();
    consumed = sp.outputOffset + sp.outputLength;
  }
  writeLit(res.output.size());

  rapidjson::Writer<rapidjson::StringBuffer> w(buf);
  w.StartObject();
  w.Key("end");
  w.StartObject();
  w.Key("output_bytes");
  w.Uint64(res.output.size());
  w.Key("ambiguities");
  w.Uint64(res.ambiguities.size());
  w.Key("sources");
  w.Uint64(res.sources.size());
  w.EndObject();
  w.EndObject();
  flush();
  return bytesWritten;
}

#ifdef _WIN32
void AttachParentConsoleIfNeeded() {
  HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
  HANDLE hErr = GetStdHandle(STD_ERROR_HANDLE);
  DWORD outType = (hOut && hOut != INVALID_HANDLE_VALUE) ? GetFileType(hOut) : FILE_TYPE_UNKNOWN;
  DWORD errType = (hErr && hErr != INVALID_HANDLE_VALUE) ? GetFileType(hErr) : FILE_TYPE_UNKNOWN;
  if (outType == FILE_TYPE_UNKNOWN && errType == FILE_TYPE_UNKNOWN) {
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
      FILE* f = nullptr;
      freopen_s(&f, "CONOUT$", "w", stdout);
      freopen_s(&f, "CONOUT$", "w", stderr);
      freopen_s(&f, "CONIN$", "r", stdin);
    }
  }
}
#endif

}  // namespace

int main(int argc, char* argv[]) {
  auto args = opencc_plus::GetCliArgsUtf8(argc, argv);

#ifdef _WIN32
  // Double-click (no CLI arguments) launches the dual-tab GUI directly.
  if (args.size() <= 1) {
    return opencc_plus::RunGuiApp(GetModuleHandleW(nullptr));
  }
  AttachParentConsoleIfNeeded();
#endif

  opencc_plus::SetBinaryStdio();

  std::string configArg;
  std::string inputPath;
  std::string outputPath;
  std::string measuredResultPath;
  std::string resourceZipPath;
  std::vector<std::string> extraPaths;
  opencc_plus::ConfigOptions cfgOpts;
  opencc_plus::StreamOptions streamOpts;
  opencc_plus::TextEncoding fromEnc = opencc_plus::TextEncoding::Utf8;
  opencc_plus::TextEncoding toEnc = opencc_plus::TextEncoding::Same;
  OutputMode outputMode = OutputMode::Convert;
  bool inPlace = false;
  bool measure = false;
  bool fromEncExplicit = false;
  int modeFlags = 0;

  for (size_t i = 1; i < args.size(); ++i) {
    const std::string& arg = args[i];
    if ((arg == "-c" || arg == "--config") && i + 1 < args.size()) {
      configArg = args[++i];
    } else if ((arg == "-i" || arg == "--input") && i + 1 < args.size()) {
      inputPath = args[++i];
    } else if ((arg == "-o" || arg == "--output") && i + 1 < args.size()) {
      outputPath = args[++i];
    } else if (arg == "--path" && i + 1 < args.size()) {
      extraPaths.push_back(args[++i]);
    } else if (arg == "--in-place") {
      inPlace = true;
    } else if ((arg == "--from-encoding" || arg == "--encoding") && i + 1 < args.size()) {
      if (!opencc_plus::ParseEncodingName(args[++i], fromEnc)) {
        std::cerr << "Unknown encoding: " << args[i] << "\n";
        return 1;
      }
      fromEncExplicit = true;
    } else if (arg == "--to-encoding" && i + 1 < args.size()) {
      if (!opencc_plus::ParseEncodingName(args[++i], toEnc)) {
        std::cerr << "Unknown encoding: " << args[i] << "\n";
        return 1;
      }
    } else if ((arg == "-t" || arg == "-j" || arg == "--threads") && i + 1 < args.size()) {
      const std::string& val = args[++i];
      size_t threads = 0;
      if (!ParseStrictUInt(val, 0, 256, threads)) {
        std::cerr << "Invalid value for " << arg << ": " << val << " (expected integer 0..256)\n";
        return 1;
      }
      streamOpts.numThreads = threads;
    } else if (arg == "--chunk-kb" && i + 1 < args.size()) {
      const std::string& val = args[++i];
      size_t chunkKb = 0;
      if (!ParseStrictUInt(val, 64, 2048, chunkKb)) {
        std::cerr << "Invalid value for --chunk-kb: " << val << " (expected integer 64..2048)\n";
        return 1;
      }
      streamOpts.chunkTargetBytes = chunkKb * 1024;
    } else if (arg == "--include-tofu-risk-dictionaries") {
      cfgOpts.includeTofuRiskDictionaries = true;
    } else if (arg == "--segmentation") {
      outputMode = OutputMode::Segmentation;
      ++modeFlags;
    } else if (arg == "--inspect") {
      outputMode = OutputMode::Inspect;
      ++modeFlags;
    } else if (arg == "--ambiguities") {
      outputMode = OutputMode::Ambiguities;
      ++modeFlags;
    } else if (arg == "--measured_result" && i + 1 < args.size()) {
      measuredResultPath = args[++i];
    } else if (arg == "--noflush" && i + 1 < args.size()) {
      const std::string& val = args[++i];
      if (val != "0" && val != "1") {
        std::cerr << "Invalid value for --noflush: " << val << " (expected 0 or 1)\n";
        return 1;
      }
    } else if (arg == "--resource-zip" && i + 1 < args.size()) {
      resourceZipPath = args[++i];
    } else if (arg == "--" || arg == "--ignore_rest") {
      break;  // stop parsing remaining arguments (matches official TCLAP behavior)
    } else if (arg == "--measure") {
      measure = true;
    } else if (arg == "--version") {
      std::cout << "OpenCC Pro " << kAppVersion << "\n";
      return 0;
    } else if (arg == "-h" || arg == "--help") {
      PrintUsage(args.empty() ? "opencc-pro" : args[0].c_str(), std::cout);
      return 0;
    } else {
      std::cerr << "Unknown or incomplete argument: " << arg << "\n";
      PrintUsage(args.empty() ? "opencc-pro" : args[0].c_str(), std::cerr);
      return 1;
    }
  }

  if (modeFlags > 1) {
    std::cerr << "error: --segmentation, --inspect and --ambiguities are mutually exclusive.\n";
    return 1;
  }

  if (configArg.empty()) {
    configArg = "s2t.json";
  }

  try {
    auto t0 = std::chrono::steady_clock::now();

    std::unique_ptr<opencc_plus::ResourceZip> resourceZip;
    if (!resourceZipPath.empty()) {
      resourceZip = opencc_plus::ResourceZip::OpenFromFile(resourceZipPath);
      cfgOpts.resourceZip = resourceZip.get();
    } else if (auto* ez = opencc_plus::EmbeddedZip()) {
      cfgOpts.resourceZip = ez;
      cfgOpts.resourceZipFallback = true;
    }

    std::vector<std::string> searchDirs = extraPaths;
    std::string exeDir = opencc_plus::GetExeDirUtf8();
    if (!exeDir.empty()) {
      searchDirs.push_back(exeDir + "/../share/opencc");
      searchDirs.push_back(exeDir + "/share/opencc");
      searchDirs.push_back(exeDir);
    }

    bool usedVirtual = false;
    std::string cfgPath = opencc_plus::ConverterEngine::ResolveConfigWithVirtualFallback(
        configArg, searchDirs, cfgOpts, &usedVirtual);
    if (measure && usedVirtual) {
      std::fprintf(stderr, "info: using built-in virtual jieba config for %s (base=%s)\n",
                   configArg.c_str(), cfgPath.c_str());
    }
    auto engine = opencc_plus::ConverterEngine::LoadFromFile(cfgPath, searchDirs, cfgOpts);

    auto t1 = std::chrono::steady_clock::now();

    bool sameFile = !inputPath.empty() && !outputPath.empty() &&
                    opencc_plus::PathsMatch(inputPath, outputPath);
    if (sameFile && !inPlace) {
      std::cerr << "Input and output refer to the same file; pass --in-place to overwrite.\n";
      return 1;
    }

    opencc_plus::ScopedFile finOwner;
    FILE* fin = stdin;
    if (!inputPath.empty()) {
      finOwner.reset(opencc_plus::OpenFileUtf8(inputPath, "rb"));
      if (!finOwner) {
        std::cerr << "Cannot open input file: " << inputPath << "\n";
        return 1;
      }
      fin = finOwner.get();
    }

    opencc_plus::ScopedFile foutOwner;
    std::string tempOutPath;
    FILE* fout = stdout;
    if (!outputPath.empty()) {
      if (sameFile) {
        auto tick = static_cast<uint64_t>(
            std::chrono::steady_clock::now().time_since_epoch().count());
        tempOutPath = outputPath + ".opencc_plus_" +
                      std::to_string(opencc_plus::GetCurrentPid()) + "_" +
                      std::to_string(tick) + ".tmp";
        foutOwner.reset(opencc_plus::OpenFileUtf8(tempOutPath, "wb"));
      } else {
        foutOwner.reset(opencc_plus::OpenFileUtf8(outputPath, "wb"));
      }
      if (!foutOwner) {
        std::cerr << "Cannot open output file: " << outputPath << "\n";
        return 1;
      }
      fout = foutOwner.get();
    }

    struct TempRemover {
      std::string* path = nullptr;
      bool armed = true;
      ~TempRemover() {
        if (armed && path && !path->empty()) {
          opencc_plus::RemoveFileUtf8(*path);
        }
      }
    } tempGuard{&tempOutPath, !tempOutPath.empty()};

    opencc_plus::StreamStats stats;
    bool lineByLine = (outputMode != OutputMode::Convert);

    if (outputMode == OutputMode::Ambiguities) {
      opencc_plus::WorkerScratch scratch;
      std::string allIn;
      char rbuf[65536];
      size_t got = 0;
      while ((got = std::fread(rbuf, 1, sizeof(rbuf), fin)) > 0) {
        allIn.append(rbuf, got);
      }
      stats.inputBytes = allIn.size();
      auto tc0 = std::chrono::steady_clock::now();
      auto res = engine->ConvertWithAmbiguities(allIn, scratch, false);
      auto tc1 = std::chrono::steady_clock::now();
      stats.convertMs = std::chrono::duration<double, std::milli>(tc1 - tc0).count();
      auto tw0 = std::chrono::steady_clock::now();
      stats.outputBytes = WriteAmbiguitiesJsonl(res, fout);
      auto tw1 = std::chrono::steady_clock::now();
      stats.writeMs = std::chrono::duration<double, std::milli>(tw1 - tw0).count();
    } else if (outputMode == OutputMode::Segmentation || outputMode == OutputMode::Inspect) {
      opencc_plus::WorkerScratch scratch;
      std::vector<std::string> segs;
      std::string line;
      bool first = true;
      while (ReadLineBinary(fin, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        stats.inputBytes += line.size();
        if (!first) std::fputc('\n', fout);
        else first = false;

        auto tc0 = std::chrono::steady_clock::now();
        std::string json;
        if (outputMode == OutputMode::Segmentation) {
          engine->Segment(line, segs, scratch);
          json = SerializeSegmentationJson(line, segs);
        } else {
          auto res = engine->Inspect(line, scratch);
          json = SerializeInspectJson(res);
        }
        auto tc1 = std::chrono::steady_clock::now();
        stats.convertMs += std::chrono::duration<double, std::milli>(tc1 - tc0).count();

        auto tw0 = std::chrono::steady_clock::now();
        std::fwrite(json.data(), 1, json.size(), fout);
        auto tw1 = std::chrono::steady_clock::now();
        stats.writeMs += std::chrono::duration<double, std::milli>(tw1 - tw0).count();
        stats.outputBytes += json.size();
      }
    } else if (!inputPath.empty() && (fromEncExplicit || toEnc != opencc_plus::TextEncoding::Same)) {
      uint8_t sample[65536];
      size_t got = std::fread(sample, 1, sizeof(sample), fin);
      std::fseek(fin, 0, SEEK_SET);
      opencc_plus::DetectedEncoding det{};
      if (fromEnc == opencc_plus::TextEncoding::Auto) {
        det = opencc_plus::DetectEncoding(sample, got);
      } else {
        det.encoding = fromEnc;
        if (fromEnc == opencc_plus::TextEncoding::Utf8 && got >= 3 &&
            sample[0] == 0xEF && sample[1] == 0xBB && sample[2] == 0xBF) {
          det.hasBom = true;
          det.bomBytes = 3;
        } else if (fromEnc == opencc_plus::TextEncoding::Utf16Le && got >= 2 &&
                   sample[0] == 0xFF && sample[1] == 0xFE) {
          det.hasBom = true;
          det.bomBytes = 2;
        } else if (fromEnc == opencc_plus::TextEncoding::Utf16Be && got >= 2 &&
                   sample[0] == 0xFE && sample[1] == 0xFF) {
          det.hasBom = true;
          det.bomBytes = 2;
        }
      }
      if (measure && fromEnc == opencc_plus::TextEncoding::Auto) {
        std::fprintf(stderr, "detected_encoding=%s bom=%s\n",
                     opencc_plus::EncodingName(det.encoding), det.hasBom ? "yes" : "no");
      }
      opencc_plus::TextEncoding effectiveOut =
          (toEnc == opencc_plus::TextEncoding::Same) ? det.encoding : toEnc;
      bool needTranscodeIn = (det.encoding != opencc_plus::TextEncoding::Utf8);
      bool needTranscodeOut = (effectiveOut != opencc_plus::TextEncoding::Utf8);

      FILE* convIn = fin;
      opencc_plus::ScopedFile tmpIn;
      if (needTranscodeIn) {
        tmpIn.reset(opencc_plus::OpenTempFilePortable());
        if (!tmpIn) throw std::runtime_error("Cannot create temporary input buffer");
        opencc_plus::TranscodeFileToUtf8(fin, det.encoding, det.bomBytes, tmpIn.get());
        std::fseek(tmpIn.get(), 0, SEEK_SET);
        convIn = tmpIn.get();
      }

      FILE* convOut = fout;
      opencc_plus::ScopedFile tmpOut;
      if (needTranscodeOut) {
        tmpOut.reset(opencc_plus::OpenTempFilePortable());
        if (!tmpOut) {
          throw std::runtime_error("Cannot create temporary output buffer");
        }
        convOut = tmpOut.get();
      }

      stats = opencc_plus::ConvertStreamParallel(*engine, convIn, convOut, streamOpts);

      if (needTranscodeOut) {
        std::fflush(tmpOut.get());
        std::fseek(tmpOut.get(), 0, SEEK_SET);
        bool writeBom = (toEnc == opencc_plus::TextEncoding::Same) ? det.hasBom
                        : (effectiveOut == opencc_plus::TextEncoding::Utf16Le ||
                           effectiveOut == opencc_plus::TextEncoding::Utf16Be);
        opencc_plus::TranscodeFileFromUtf8(tmpOut.get(), effectiveOut, writeBom, fout);
        tmpOut.reset();
      }
      tmpIn.reset();
    } else {
      stats = opencc_plus::ConvertStreamParallel(*engine, fin, fout, streamOpts);
    }

    bool writeErr = (std::ferror(fout) != 0);
    if (std::fflush(fout) != 0) writeErr = true;
    finOwner.reset();
    if (foutOwner) {
      FILE* rawOut = foutOwner.release();
      if (std::fclose(rawOut) != 0) writeErr = true;
    }

    if (writeErr) {
      throw std::runtime_error("Write failed for output file: " +
                               (outputPath.empty() ? std::string("stdout") : outputPath));
    }
    tempGuard.armed = false;

    if (!tempOutPath.empty()) {
      if (!opencc_plus::RenameFileReplaceUtf8(tempOutPath, outputPath)) {
        opencc_plus::RemoveFileUtf8(tempOutPath);
        throw std::runtime_error("Failed replacing input file in-place: " + outputPath);
      }
    }

    auto t2 = std::chrono::steady_clock::now();
    double loadMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    double totalMs = std::chrono::duration<double, std::milli>(t2 - t0).count();
    double convTotalMs = std::chrono::duration<double, std::milli>(t2 - t1).count();

    if (!measuredResultPath.empty()) {
      WriteMeasuredResultJson(measuredResultPath, configArg, inputPath, outputPath,
                              loadMs, stats.convertMs, stats.writeMs,
                              totalMs, stats.inputBytes, stats.outputBytes, lineByLine, outputMode);
    }

    if (measure) {
      std::fprintf(stderr, "load=%.1fms convert=%.1fms total=%.1fms\n", loadMs, convTotalMs, totalMs);
    }
  } catch (const std::exception& e) {
    std::cerr << "opencc-pro error: " << e.what() << "\n";
    return 1;
  }

  return 0;
}
