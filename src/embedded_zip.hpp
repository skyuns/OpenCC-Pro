#pragma once
#include "resource_zip.hpp"
#include <memory>
#ifdef _WIN32
#include <windows.h>
#endif
namespace opencc_plus {
inline ResourceZip* EmbeddedZip() {
  static std::unique_ptr<ResourceZip> zip;
  static bool tried=false;
  if(!tried){ tried=true;
#ifdef _WIN32
    HRSRC r=FindResourceW(nullptr, MAKEINTRESOURCEW(201), RT_RCDATA);
    if(r){ HGLOBAL h=LoadResource(nullptr,r); if(h){ void* d=LockResource(h); DWORD sz=SizeofResource(nullptr,r); if(d&&sz) zip=ResourceZip::OpenFromMemory(d,sz); } }
#endif
  }
  return zip.get();
}
}
