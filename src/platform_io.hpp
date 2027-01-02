#pragma once

#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include <fcntl.h>
#include <io.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace opencc_plus {

#ifdef _WIN32
inline std::wstring Utf8ToWide(const std::string& s) {
  if (s.empty()) return L"";
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
  if (n <= 0) return L"";
  std::wstring w(static_cast<size_t>(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
  return w;
}

inline std::string WideToUtf8(const std::wstring& w) {
  if (w.empty()) return "";
  int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                              nullptr, 0, nullptr, nullptr);
  if (n <= 0) return "";
  std::string s(static_cast<size_t>(n), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                      s.data(), n, nullptr, nullptr);
  return s;
}

inline FILE* OpenFileUtf8(const std::string& path, const char* mode) {
  std::wstring wp = Utf8ToWide(path);
  std::wstring wm;
  for (const char* p = mode; *p; ++p) wm.push_back(static_cast<wchar_t>(*p));
  return _wfopen(wp.c_str(), wm.c_str());
}

inline bool IsRegularFileUtf8(const std::string& path) {
  DWORD attr = GetFileAttributesW(Utf8ToWide(path).c_str());
  return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

inline std::string GetExeDirUtf8() {
  wchar_t buf[MAX_PATH * 4];
  DWORD n = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(sizeof(buf) / sizeof(buf[0])));
  if (n == 0) return "";
  std::wstring p(buf, n);
  size_t pos = p.find_last_of(L"\\/");
  if (pos == std::wstring::npos) return "";
  return WideToUtf8(p.substr(0, pos));
}

inline std::vector<std::string> GetCliArgsUtf8(int argc, char* argv[]) {
  (void)argc;
  (void)argv;
  int wargc = 0;
  wchar_t** wargv = CommandLineToArgvW(GetCommandLineW(), &wargc);
  std::vector<std::string> args;
  if (!wargv) return args;
  args.reserve(static_cast<size_t>(wargc));
  for (int i = 0; i < wargc; ++i) {
    args.push_back(WideToUtf8(wargv[i]));
  }
  LocalFree(wargv);
  return args;
}

inline void SetBinaryStdio() {
  _setmode(_fileno(stdin), _O_BINARY);
  _setmode(_fileno(stdout), _O_BINARY);
}

inline bool RenameFileReplaceUtf8(const std::string& src, const std::string& dst) {
  return MoveFileExW(Utf8ToWide(src).c_str(), Utf8ToWide(dst).c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

inline void RemoveFileUtf8(const std::string& path) {
  DeleteFileW(Utf8ToWide(path).c_str());
}

inline FILE* OpenTempFilePortable() {
  wchar_t dir[MAX_PATH + 1];
  DWORD n = GetTempPathW(MAX_PATH, dir);
  if (n == 0 || n > MAX_PATH) return nullptr;
  wchar_t name[MAX_PATH + 1];
  if (GetTempFileNameW(dir, L"ocp", 0, name) == 0) return nullptr;
  return _wfopen(name, L"w+bD");
}

#else

inline FILE* OpenFileUtf8(const std::string& path, const char* mode) {
  return std::fopen(path.c_str(), mode);
}

inline bool IsRegularFileUtf8(const std::string& path) {
  struct stat st;
  return ::stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

inline std::string GetExeDirUtf8() {
  char buf[4096];
  ssize_t n = ::readlink("/proc/self/exe", buf, sizeof(buf) - 1);
  if (n <= 0) return "";
  buf[n] = '\0';
  std::string p(buf, static_cast<size_t>(n));
  size_t pos = p.find_last_of('/');
  if (pos == std::string::npos) return "";
  return p.substr(0, pos);
}

inline std::vector<std::string> GetCliArgsUtf8(int argc, char* argv[]) {
  std::vector<std::string> args;
  args.reserve(static_cast<size_t>(argc));
  for (int i = 0; i < argc; ++i) {
    args.emplace_back(argv[i]);
  }
  return args;
}

inline void SetBinaryStdio() {}

inline bool RenameFileReplaceUtf8(const std::string& src, const std::string& dst) {
  return std::rename(src.c_str(), dst.c_str()) == 0;
}

inline void RemoveFileUtf8(const std::string& path) {
  std::remove(path.c_str());
}

inline FILE* OpenTempFilePortable() {
  return std::tmpfile();
}

#endif

struct FileCloser {
  void operator()(FILE* fp) const noexcept {
    if (fp) std::fclose(fp);
  }
};
using ScopedFile = std::unique_ptr<FILE, FileCloser>;

inline int64_t TellFile64(FILE* fp) noexcept {
#ifdef _WIN32
  return static_cast<int64_t>(_ftelli64(fp));
#else
  return static_cast<int64_t>(::ftello(fp));
#endif
}

inline int SeekFile64(FILE* fp, int64_t offset, int origin) noexcept {
#ifdef _WIN32
  return _fseeki64(fp, static_cast<__int64>(offset), origin);
#else
  return ::fseeko(fp, static_cast<off_t>(offset), origin);
#endif
}

inline uint64_t GetCurrentPid() noexcept {
#ifdef _WIN32
  return static_cast<uint64_t>(GetCurrentProcessId());
#else
  return static_cast<uint64_t>(::getpid());
#endif
}

template <typename BufferT>
inline bool ReadEntireFileToBuffer(const std::string& path, BufferT& out, std::string& errOut) {
  ScopedFile fp(OpenFileUtf8(path, "rb"));
  if (!fp) {
    errOut = "Cannot open file: " + path;
    return false;
  }
  if (SeekFile64(fp.get(), 0, SEEK_END) != 0) {
    errOut = "Cannot seek file: " + path;
    return false;
  }
  int64_t sz = TellFile64(fp.get());
  if (sz < 0) {
    errOut = "Cannot stat file: " + path;
    return false;
  }
  if (SeekFile64(fp.get(), 0, SEEK_SET) != 0) {
    errOut = "Cannot seek file: " + path;
    return false;
  }
  out.resize(static_cast<size_t>(sz));
  if (sz > 0) {
    size_t got = std::fread(out.data(), 1, static_cast<size_t>(sz), fp.get());
    if (got != static_cast<size_t>(sz)) {
      errOut = "Failed reading file: " + path;
      return false;
    }
  }
  return true;
}

}  // namespace opencc_plus
