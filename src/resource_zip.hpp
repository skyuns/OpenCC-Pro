#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#include "platform_io.hpp"
#include "third_party/miniz.h"

namespace opencc_plus {

// Lightweight ZIP resource reader backed by miniz (MIT License).
// Supports both STORED and DEFLATE entries, UTF-8 safe file opening.
class ResourceZip {
 public:
  ResourceZip() = default;
  ~ResourceZip() { Close(); }

  ResourceZip(const ResourceZip&) = delete;
  ResourceZip& operator=(const ResourceZip&) = delete;

  static std::unique_ptr<ResourceZip> OpenFromFile(const std::string& path) {
    FILE* fp = OpenFileUtf8(path, "rb");
    if (!fp) {
      throw std::runtime_error(path + " not found or not accessible.");
    }
    auto zip = std::make_unique<ResourceZip>();
    std::fseek(fp, 0, SEEK_END);
    long sz = std::ftell(fp);
    std::fseek(fp, 0, SEEK_SET);
    if (sz < 0) {
      std::fclose(fp);
      throw std::runtime_error("Invalid format: Invalid zip archive");
    }
    zip->archiveBytes_.resize(static_cast<size_t>(sz));
    if (sz > 0) {
      size_t got = std::fread(zip->archiveBytes_.data(), 1, static_cast<size_t>(sz), fp);
      if (got != static_cast<size_t>(sz)) {
        std::fclose(fp);
        throw std::runtime_error(path + " not found or not accessible.");
      }
    }
    std::fclose(fp);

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
      char nameBuf[1024] = {};
      if (mz_zip_reader_get_filename(&zip->za_, i, nameBuf, sizeof(nameBuf)) == 0) continue;
      std::string norm = NormalizePath(nameBuf);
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
      char nameBuf[1024] = {};
      if (mz_zip_reader_get_filename(&za_, it->second, nameBuf, sizeof(nameBuf)) > 0) {
        return NormalizePath(nameBuf);
      }
    }
    return "";
  }

 private:
  static constexpr mz_uint kInvalidIndex = static_cast<mz_uint>(-1);

  void Close() {
    if (initialized_) {
      mz_zip_reader_end(&za_);
      initialized_ = false;
    }
  }

  static std::string NormalizePath(std::string_view p) {
    std::string out;
    out.reserve(p.size());
    for (char ch : p) {
      out.push_back(ch == '\\' ? '/' : ch);
    }
    while (out.size() >= 2 && out[0] == '.' && out[1] == '/') {
      out.erase(0, 2);
    }
    while (!out.empty() && out[0] == '/') {
      out.erase(0, 1);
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
    auto it = exactMap_.find(norm);
    if (it != exactMap_.end()) return it->second;
    std::string base = Basename(norm);
    auto bit = baseMap_.find(base);
    if (bit != baseMap_.end()) return bit->second;
    return kInvalidIndex;
  }

  mutable mz_zip_archive za_{};
  bool initialized_ = false;
  std::vector<uint8_t> archiveBytes_;
  std::unordered_map<std::string, mz_uint> exactMap_;
  std::unordered_map<std::string, mz_uint> baseMap_;
};

}  // namespace opencc_plus
