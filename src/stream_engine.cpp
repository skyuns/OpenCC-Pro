#include "stream_engine.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "utf8_util.hpp"

namespace opencc_plus {
namespace {

bool IsJiebaHardSep(uint32_t cp) noexcept {
  return cp == ' ' || cp == '\t' || cp == 0xFF0C || cp == 0x3002;  // ' ', '\t', '，', '。'
}

bool IsPunctuationBoundary(uint32_t cp, const char* nextPtr, size_t nextRem) noexcept {
  switch (cp) {
    case 0x3001:  // 、
    case 0xFF01:  // ！
    case 0xFF1F:  // ？
    case 0xFF1B:  // ；
    case 0xFF1A:  // ：
    case 0x300D:  // 」
    case 0x300F:  // 』
    case 0xFF09:  // ）
    case 0x3011:  // 】
    case 0x201D:  // ”
    case 0x2019:  // ’
    case '!':
    case '?':
    case ';':
    case ':':
    case ',':
    case ')':
    case ']':
    case '}':
    case '/':
      return true;
    case '.':
      // Avoid splitting decimal numbers like 3.14 or abc1.2
      if (nextRem > 0 && nextPtr[0] >= '0' && nextPtr[0] <= '9') {
        return false;
      }
      return true;
    default:
      return false;
  }
}

bool IsAsciiAlnum(uint8_t c) noexcept {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

// Finds a clean cut position >= startPos (or safely inside an overlap window around targetPos).
size_t FindSmartCutPoint(const ConverterEngine& engine,
                         const char* data,
                         size_t dataLen,
                         size_t targetPos,
                         size_t maxSearchChars,
                         WorkerScratch& scratch) {
  if (targetPos >= dataLen) return dataLen;

  size_t pos = AlignToUtf8StartForward(data, targetPos, dataLen);
  if (pos >= dataLen) return dataLen;

  // Priority 1: first '\n' within maxSearchChars codepoints
  {
    size_t p = pos;
    size_t chars = 0;
    while (p < dataLen && chars < maxSearchChars) {
      if (data[p] == '\n') {
        return p + 1;
      }
      size_t cl = NextCharLength(data + p, dataLen - p);
      if (cl == 0) break;
      p += cl;
      ++chars;
    }
  }

  // Priority 2: Jieba built-in separators (' ', '\t', '，', '。') within maxSearchChars codepoints
  // Note: cut right AFTER the separator so context on both sides is strictly independent in Jieba.
  {
    size_t p = pos;
    size_t chars = 0;
    while (p < dataLen && chars < maxSearchChars) {
      size_t cl = NextCharLength(data + p, dataLen - p);
      if (cl == 0) break;
      uint32_t cp = DecodeCodePoint(data + p, cl);
      if (IsJiebaHardSep(cp)) {
        return p + cl;
      }
      p += cl;
      ++chars;
    }
  }

  // Priority 3: general punctuation within maxSearchChars codepoints
  // Note: avoid cutting immediately before a closing quote/bracket if followed by one?
  // Wait: if we hit '：' followed by '「' (like "：「"), don't split between them; keep searching.
  {
    size_t p = pos;
    size_t chars = 0;
    while (p < dataLen && chars < maxSearchChars) {
      size_t cl = NextCharLength(data + p, dataLen - p);
      if (cl == 0) break;
      uint32_t cp = DecodeCodePoint(data + p, cl);
      size_t nextP = p + cl;
      size_t nextRem = dataLen - nextP;
      if (IsPunctuationBoundary(cp, data + nextP, nextRem)) {
        // Avoid splitting "：「" or "：“"
        if ((cp == 0xFF1A || cp == ':') && nextRem > 0) {
          size_t ncl = NextCharLength(data + nextP, nextRem);
          if (ncl > 0) {
            uint32_t ncp = DecodeCodePoint(data + nextP, ncl);
            if (ncp == 0x300C || ncp == 0x300E || ncp == 0x201C || ncp == '"') {
              p += cl;
              ++chars;
              continue;
            }
          }
        }
        return nextP;
      }
      p += cl;
      ++chars;
    }
  }

  // Priority 4 (Fallback): no newline and no punctuation in 200 chars.
  // Use an overlap window >= max(64, maxDictKeyChars * 2) codepoints before & after targetPos
  // and place the cut on a verified segment boundary so no multi-char word is split.
  size_t overlapChars = std::max<size_t>(64, engine.MaxKeyCharsHint() * 2);
  size_t winBegin = pos;
  size_t backChars = 0;
  while (winBegin > 0 && backChars < overlapChars) {
    --winBegin;
    winBegin = AlignToUtf8StartBackward(data, winBegin, 0);
    ++backChars;
  }
  size_t winEnd = pos;
  size_t fwdChars = 0;
  while (winEnd < dataLen && fwdChars < overlapChars) {
    size_t cl = NextCharLength(data + winEnd, dataLen - winEnd);
    if (cl == 0) break;
    winEnd += cl;
    ++fwdChars;
  }

  size_t cut = engine.FindSegmentBoundary(data, winBegin, winEnd, pos, scratch);
  // Extra guard: don't split inside a contiguous ASCII alphanumeric run
  if (cut > 0 && cut < dataLen &&
      IsAsciiAlnum(static_cast<uint8_t>(data[cut - 1])) &&
      IsAsciiAlnum(static_cast<uint8_t>(data[cut]))) {
    size_t scan = cut;
    while (scan < dataLen && IsAsciiAlnum(static_cast<uint8_t>(data[scan]))) {
      ++scan;
    }
    if (scan < dataLen) cut = scan;
  }
  if (cut == 0 || cut >= dataLen) {
    return pos;
  }
  return cut;
}

class ThreadPool {
 public:
  explicit ThreadPool(size_t n) : workers_(n), scratches_(n) {
    for (size_t i = 0; i < n; ++i) {
      threads_.emplace_back([this, i]() { WorkerLoop(i); });
    }
  }
  ~ThreadPool() {
    {
      std::lock_guard<std::mutex> lock(mu_);
      stop_ = true;
    }
    cvStart_.notify_all();
    for (auto& t : threads_) {
      if (t.joinable()) t.join();
    }
  }

  template <typename Fn>
  void RunBatch(size_t numTasks, Fn&& fn) {
    if (numTasks == 0) return;
    if (workers_ == 0) return;
    {
      std::lock_guard<std::mutex> lock(mu_);
      nextIdx_.store(0, std::memory_order_relaxed);
      totalTasks_ = numTasks;
      remaining_ = workers_;
      currentFn_ = &fn;
      invoker_ = [](void* ptr, size_t taskIdx, WorkerScratch& scratch) {
        (*static_cast<std::remove_reference_t<Fn>*>(ptr))(taskIdx, scratch);
      };
      firstError_ = nullptr;
      ++epoch_;
    }
    cvStart_.notify_all();
    std::exception_ptr rethrow;
    {
      std::unique_lock<std::mutex> lock(mu_);
      cvDone_.wait(lock, [&]() { return remaining_ == 0; });
      rethrow = firstError_;
      firstError_ = nullptr;
    }
    if (rethrow) {
      std::rethrow_exception(rethrow);
    }
  }

 private:
  void WorkerLoop(size_t workerId) {
    uint64_t seenEpoch = 0;
    WorkerScratch& scratch = scratches_[workerId];
    while (true) {
      void* fnPtr = nullptr;
      void (*inv)(void*, size_t, WorkerScratch&) = nullptr;
      size_t total = 0;
      {
        std::unique_lock<std::mutex> lock(mu_);
        cvStart_.wait(lock, [&]() { return stop_ || epoch_ != seenEpoch; });
        if (stop_) return;
        seenEpoch = epoch_;
        fnPtr = currentFn_;
        inv = invoker_;
        total = totalTasks_;
      }

      std::exception_ptr localError;
      try {
        while (true) {
          size_t idx = nextIdx_.fetch_add(1, std::memory_order_relaxed);
          if (idx >= total) break;
          inv(fnPtr, idx, scratch);
        }
      } catch (...) {
        localError = std::current_exception();
        nextIdx_.store(total, std::memory_order_relaxed);
      }

      {
        std::lock_guard<std::mutex> lock(mu_);
        if (localError && !firstError_) {
          firstError_ = std::move(localError);
        }
        if (--remaining_ == 0) {
          cvDone_.notify_one();
        }
      }
    }
  }

  size_t workers_;
  std::vector<WorkerScratch> scratches_;
  std::vector<std::thread> threads_;
  std::mutex mu_;
  std::condition_variable cvStart_;
  std::condition_variable cvDone_;
  bool stop_ = false;
  uint64_t epoch_ = 0;
  size_t totalTasks_ = 0;
  size_t remaining_ = 0;
  std::atomic<size_t> nextIdx_{0};
  void* currentFn_ = nullptr;
  void (*invoker_)(void*, size_t, WorkerScratch&) = nullptr;
  std::exception_ptr firstError_;
};

}  // namespace

StreamStats ConvertStreamParallel(const ConverterEngine& engine,
                                  FILE* fin,
                                  FILE* fout,
                                  const StreamOptions& options) {
  StreamStats stats;
  size_t numThreads = options.numThreads;
  if (numThreads == 0) {
    numThreads = std::thread::hardware_concurrency();
    if (numThreads == 0) numThreads = 1;
  }
  const size_t chunkTarget = std::max<size_t>(64 * 1024, options.chunkTargetBytes);
  const size_t batchChunks = (numThreads == 1) ? 1 : (numThreads * 2);
  const size_t readBlockSize = chunkTarget * batchChunks;
  // Margin read ahead so boundary scanner + fallback overlap window always sees past chunkTarget.
  const size_t overlapReserveBytes = std::max<size_t>(4096, engine.MaxKeyCharsHint() * 12 + options.boundarySearchChars * 8);

  std::string rawBuf;
  rawBuf.reserve(readBlockSize + overlapReserveBytes);
  std::string leftover;

  WorkerScratch mainScratch;
  std::unique_ptr<ThreadPool> pool;
  if (numThreads > 1) {
    pool = std::make_unique<ThreadPool>(numThreads);
  }

  std::vector<std::string_view> chunks;
  std::vector<std::string> outputs;
  std::vector<char> readTemp(1024 * 1024);

  auto isCancelled = [&]() -> bool {
    return options.cancelFlag && options.cancelFlag->load(std::memory_order_relaxed);
  };

  bool eof = false;
  while (!eof) {
    if (isCancelled()) {
      stats.cancelled = true;
      break;
    }

    rawBuf.clear();
    if (!leftover.empty()) {
      rawBuf.append(leftover);
      leftover.clear();
    }

    const size_t wantTotal = readBlockSize + overlapReserveBytes;
    while (rawBuf.size() < wantTotal) {
      size_t toRead = std::min(readTemp.size(), wantTotal - rawBuf.size());
      size_t got = std::fread(readTemp.data(), 1, toRead, fin);
      if (got > 0) {
        rawBuf.append(readTemp.data(), got);
        stats.inputBytes += got;
      }
      if (got < toRead) {
        if (std::ferror(fin)) {
          throw std::runtime_error("Error reading input stream");
        }
        eof = true;
        break;
      }
    }

    if (rawBuf.empty()) break;

    const size_t processLimit = eof
                                    ? rawBuf.size()
                                    : (rawBuf.size() > overlapReserveBytes
                                           ? rawBuf.size() - overlapReserveBytes
                                           : 0);
    if (!eof && processLimit == 0) {
      leftover.swap(rawBuf);
      continue;
    }

    chunks.clear();
    size_t cursor = 0;
    while (cursor < processLimit) {
      size_t desiredEnd = cursor + chunkTarget;
      size_t cut = 0;
      if (eof && desiredEnd >= rawBuf.size()) {
        cut = rawBuf.size();
      } else if (!eof && desiredEnd >= processLimit) {
        if (!chunks.empty()) {
          break;
        }
        cut = FindSmartCutPoint(engine, rawBuf.data(), rawBuf.size(), processLimit,
                                options.boundarySearchChars, mainScratch);
      } else {
        cut = FindSmartCutPoint(engine, rawBuf.data(), rawBuf.size(), desiredEnd,
                                options.boundarySearchChars, mainScratch);
      }
      if (cut <= cursor) {
        cut = std::min(rawBuf.size(), cursor + chunkTarget);
        cut = AlignToUtf8StartForward(rawBuf.data(), cut, rawBuf.size());
        if (cut <= cursor) cut = rawBuf.size();
      }
      chunks.emplace_back(rawBuf.data() + cursor, cut - cursor);
      cursor = cut;
    }

    if (!eof && cursor < rawBuf.size()) {
      leftover.assign(rawBuf.data() + cursor, rawBuf.size() - cursor);
    }

    auto tc0 = std::chrono::steady_clock::now();
    outputs.resize(chunks.size());
    if (numThreads == 1 || chunks.size() == 1) {
      for (size_t i = 0; i < chunks.size(); ++i) {
        if (isCancelled()) {
          stats.cancelled = true;
          break;
        }
        engine.Convert(chunks[i], outputs[i], mainScratch);
      }
    } else {
      pool->RunBatch(chunks.size(), [&](size_t idx, WorkerScratch& sc) {
        if (isCancelled()) return;
        engine.Convert(chunks[idx], outputs[idx], sc);
      });
      if (isCancelled()) stats.cancelled = true;
    }
    auto tc1 = std::chrono::steady_clock::now();
    stats.convertMs += std::chrono::duration<double, std::milli>(tc1 - tc0).count();

    if (stats.cancelled) break;

    auto tw0 = std::chrono::steady_clock::now();
    for (const auto& out : outputs) {
      if (!out.empty()) {
        size_t written = std::fwrite(out.data(), 1, out.size(), fout);
        if (written != out.size()) {
          throw std::runtime_error("Error writing output stream");
        }
        stats.outputBytes += out.size();
      }
    }
    auto tw1 = std::chrono::steady_clock::now();
    stats.writeMs += std::chrono::duration<double, std::milli>(tw1 - tw0).count();

    if (options.progressCb) {
      options.progressCb(stats.inputBytes, options.totalBytesHint);
    }
  }
  return stats;
}

}  // namespace opencc_plus
