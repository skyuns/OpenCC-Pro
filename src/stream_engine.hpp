#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>

#include "config_engine.hpp"

namespace opencc_plus {

struct StreamOptions {
  size_t numThreads = 0;                 // 0 = auto (hardware_concurrency)
  size_t chunkTargetBytes = 512 * 1024;  // 512 KB target per chunk (better cache locality & RSS)
  size_t boundarySearchChars = 200;      // Forward scan limit for newline / punctuation
  std::atomic<bool>* cancelFlag = nullptr;
  uint64_t totalBytesHint = 0;
  std::function<void(uint64_t bytesRead, uint64_t totalBytes)> progressCb;
};

struct StreamStats {
  uint64_t inputBytes = 0;
  uint64_t outputBytes = 0;
  double convertMs = 0.0;
  double writeMs = 0.0;
  bool cancelled = false;
};

StreamStats ConvertStreamParallel(const ConverterEngine& engine,
                                  FILE* fin,
                                  FILE* fout,
                                  const StreamOptions& options = {});

}  // namespace opencc_plus
