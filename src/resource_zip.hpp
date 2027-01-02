#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "platform_io.hpp"
#include "third_party/miniz.h"

namespace opencc_plus {

// Lightweight ZIP resource reader backed by miniz (MIT License).
// Supports both STORED and DEFLATE entries, UTF-8 safe file opening.
class ResourceZip {
 public:
  static constexpr mz_uint64 kMaxEntryUncompBytes = 128ULL * 1024ULL * 1024ULL;

  ResourceZip() = default;
  ~ResourceZip() { Close(); }

  ResourceZip(const ResourceZip&) = delete;
  ResourceZip& operator=(const ResourceZip&) = delete;

  static std::unique_ptr<ResourceZip> OpenFromFile(const std::string& path) {
    auto zip = std::make_unique<ResourceZip>();
    std::string err;
    if (!ReadEntireFileToBuffer(path, zip->archiveBytes_, err)) {
      throw std::runtime_error(path + " not found or not accessible.");
    }

    if (zip->archiveBytes_.empty()) {
      throw std::runtime_error("Invalid format: Invalid zip archive");
    }

    std::memset(&zip->za_, 0, sizeof(zip->za_));
    if (!mz_zip_reader_init_mem(&zip->za_, zip->archiveBytes_.data(), zip->archiveBytes_.size(), 0)) {
      throw std::runtime_error("Invalid format: Invalid zip archive");
    }
    zip->initialized_ = true;

    const mz_uint count = mz_zip_reader_get_num_files(&zip->za_);
    for (mz_uint i = 0; i < count; ++i) {
      if (mz_zip_reader_is_file_a_directory(&zip->za_, i)) continue;
      std::string rawName = GetEntryFilenameLocked(zip->za_, i);
      std::string norm = NormalizePath(rawName);
      if (!norm.empty()) {
        zip->exactMap_[norm] = i;
        std::string base = Basename(norm);
        if (!base.empty() && zip->baseMap_.find(base) == zip->baseMap_.end()) {
          zip->baseMap_[base] = i;
        }
      }
    }
    return zip;
  }

  static std::unique_ptr<ResourceZip> OpenFromMemory(const void* data, size_t size) {
    auto zip = std::make_unique<ResourceZip>();
    zip->archiveBytes_.assign(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data)+size);
    std::memset(&zip->za_,0,sizeof(zip->za_));
    if(!mz_zip_reader_init_mem(&zip->za_,zip->archiveBytes_.data(),zip->archiveBytes_.size(),0)) return nullptr;
    zip->initialized_=true;
    const mz_uint count=mz_zip_reader_get_num_files(&zip->za_);
    for(mz_uint i=0;i<count;++i){ if(mz_zip_reader_is_file_a_directory(&zip->za_,i)) continue; char b[1024]={}; if(!mz_zip_reader_get_filename(&zip->za_,i,b,sizeof(b))) continue; std::string n=NormalizePath(b); if(!n.empty()){zip->exactMap_[n]=i; std::string base=Basename(n); if(!base.empty()&&!zip->baseMap_.count(base)) zip->baseMap_[base]=i;} }
    return zip;
  }
  std::vector<std::string> ListNames() const { std::vector<std::string> v; for(auto &kv:exactMap_) v.push_back(kv.first); return v; }
  bool Exists(const std::string& name) const {
    return FindIndex(name) != kInvalidIndex;
  }

  bool ReadFile(const std::string& name, std::string& out) const {
    mz_uint idx = FindIndex(name);
    if (idx == kInvalidIndex) return false;
    std::lock_guard<std::mutex> lock(mu_);
    mz_zip_archive_file_stat stat{};
    if (!mz_zip_reader_file_stat(&za_, idx, &stat)) return false;
    if (stat.m_uncomp_size > kMaxEntryUncompBytes) return false;
    size_t uncompSize = 0;
    void* ptr = mz_zip_reader_extract_to_heap(&za_, idx, &uncompSize, 0);
    if (!ptr) return false;
    out.assign(static_cast<const char*>(ptr), uncompSize);
    mz_free(ptr);
    return true;
  }

  std::string FindCanonicalName(const std::string& name) const {
    std::string norm = NormalizePath(name);
    if (exactMap_.find(norm) != exactMap_.end()) return norm;
    std::string base = Basename(norm);
    auto it = baseMap_.find(base);
    if (it != baseMap_.end()) {
      std::lock_guard<std::mutex> lock(mu_);
      std::string rawName = GetEntryFilenameLocked(za_, it->second);
      if (!rawName.empty()) {
        return NormalizePath(rawName);
      }
    }
    return "";
  }

 private:
  static constexpr mz_uint kInvalidIndex = static_cast<mz_uint>(-1);

  void Close() {
    std::lock_guard<std::mutex> lock(mu_);
    if (initialized_) {
      mz_zip_reader_end(&za_);
      initialized_ = false;
    }
  }

  static std::string GetEntryFilenameLocked(mz_zip_archive& za, mz_uint idx) {
    mz_uint needed = mz_zip_reader_get_filename(&za, idx, nullptr, 0);
    if (needed == 0) return "";
    std::string buf(needed, '\0');
    mz_uint got = mz_zip_reader_get_filename(&za, idx, buf.data(), needed);
    if (got == 0) return "";
    if (!buf.empty() && buf.back() == '\0') buf.pop_back();
    return buf;
  }

  static std::string NormalizePath(std::string_view p) {
    std::vector<std::string_view> parts;
    size_t i = 0;
    while (i < p.size()) {
      while (i < p.size() && (p[i] == '/' || p[i] == '\\')) ++i;
      size_t start = i;
      while (i < p.size() && p[i] != '/' && p[i] != '\\') ++i;
      if (i == start) break;
      std::string_view seg = p.substr(start, i - start);
      if (seg == ".") continue;
      if (seg == "..") {
        if (!parts.empty()) parts.pop_back();
        continue;
      }
      parts.push_back(seg);
    }
    std::string out;
    for (size_t k = 0; k < parts.size(); ++k) {
      if (k > 0) out.push_back('/');
      out.append(parts[k]);
    }
    return out;
  }

  static std::string Basename(std::string_view p) {
    size_t pos = p.find_last_of('/');
    return (pos == std::string_view::npos) ? std::string(p) : std::string(p.substr(pos + 1));
  }

  mz_uint FindIndex(const std::string& name) const {
    if (!initialized_) return kInvalidIndex;
    std::string norm = NormalizePath(name);
    if (norm.empty()) return kInvalidIndex;
    auto it = exactMap_.find(norm);
    if (it != exactMap_.end()) return it->second;
    std::string base = Basename(norm);
    auto bit = baseMap_.find(base);
    if (bit != baseMap_.end()) return bit->second;
    return kInvalidIndex;
  }

  mutable std::mutex mu_;
  mutable mz_zip_archive za_{};
  bool initialized_ = false;
  std::vector<uint8_t> archiveBytes_;
  std::unordered_map<std::string, mz_uint> exactMap_;
  std::unordered_map<std::string, mz_uint> baseMap_;
};

}  // namespace opencc_plus
