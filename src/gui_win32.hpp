#pragma once

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace opencc_plus {

int RunGuiApp(HINSTANCE hInstance);

}  // namespace opencc_plus
#endif
