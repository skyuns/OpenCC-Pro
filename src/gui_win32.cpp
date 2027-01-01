#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "gui_win32.hpp"

#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <richedit.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <uxtheme.h>
#include <d2d1.h>
#include <dwrite.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "config_engine.hpp"
#include "embedded_zip.hpp"
#include "encoding.hpp"
#include "platform_io.hpp"
#include "stream_engine.hpp"
#include "utf8_util.hpp"
#include "virtual_text_buffer.hpp"

namespace opencc_plus {
namespace {

constexpr const wchar_t* kAppVerW = L"0.0.1.2";
constexpr const wchar_t* kGitHubUrl = L"https://github.com/skyuns/OpenCC-Pro";
constexpr int IDI_APPICON = 101;
constexpr size_t kLiveConvertMaxChars = 200 * 1024;
constexpr size_t kTextPasteMaxBytes = 256 * 1024 * 1024;
constexpr size_t kDiffMaxBytes = 200 * 1024;
constexpr size_t kSegViewMaxBytes = 200 * 1024;
constexpr size_t kCandMaxBytes = 200 * 1024;
constexpr size_t kDiffMaxChars = 200 * 1024;
constexpr size_t kDiffSliceMaxChars = 16 * 1024;
constexpr int kMruCount = 6;

constexpr UINT_PTR kTimerLiveConvert = 1;
constexpr UINT_PTR kTimerCopyResetLeft = 2;
constexpr UINT_PTR kTimerCopyResetRight = 3;
constexpr UINT_PTR kTimerVirtualSync = 4;

constexpr UINT WM_APP_PROGRESS = WM_APP + 10;
constexpr UINT WM_APP_CONVERT_DONE = WM_APP + 11;

// Dual Morandi Theme Palettes
struct ThemeColors {
  COLORREF bg;
  COLORREF panel;
  COLORREF subPanel;
  COLORREF border;
  COLORREF text;
  COLORREF muted;
  COLORREF accent;
  COLORREF accentHover;
  COLORREF accentSoft;
  COLORREF accentBorder;
  COLORREF diffDelFg;
  COLORREF diffDelBg;
  COLORREF diffInsFg;
  COLORREF diffInsBg;
};

// File Conversion: 3 light-background Morandi themes (0=A Oat Espresso, 1=B Sage Forest, 2=C Dusty Plum [default])
constexpr ThemeColors kFileThemes[3] = {
    // A: Oat Espresso (light warm white + deep espresso)
    {RGB(0xFA, 0xF8, 0xF5), RGB(0xFF, 0xFF, 0xFF), RGB(0xF3, 0xEE, 0xE7),
     RGB(0xDC, 0xD1, 0xC3), RGB(0x3D, 0x35, 0x2F), RGB(0x75, 0x6A, 0x60),
     RGB(0x6B, 0x4F, 0x3A), RGB(0x56, 0x3E, 0x2D), RGB(0xEE, 0xE4, 0xD8),
     RGB(0xC2, 0xAA, 0x93), RGB(0xB8, 0x54, 0x5C), RGB(0xFB, 0xE8, 0xE8),
     RGB(0x6B, 0x4F, 0x3A), RGB(0xF0, 0xE6, 0xDA)},
    // B: Sage Forest (light clean white + sage forest green)
    {RGB(0xF8, 0xFA, 0xF7), RGB(0xFF, 0xFF, 0xFF), RGB(0xEE, 0xF3, 0xEC),
     RGB(0xCB, 0xD6, 0xC7), RGB(0x32, 0x3C, 0x34), RGB(0x62, 0x70, 0x64),
     RGB(0x3D, 0x5A, 0x45), RGB(0x2F, 0x46, 0x35), RGB(0xE1, 0xEC, 0xDF),
     RGB(0x9F, 0xB8, 0x9A), RGB(0xB8, 0x54, 0x5C), RGB(0xFB, 0xE8, 0xE8),
     RGB(0x3D, 0x5A, 0x45), RGB(0xE1, 0xEC, 0xDF)},
    // C: Dusty Plum (light soft white + Morandi dusty plum, DEFAULT)
    {RGB(0xFA, 0xF8, 0xF9), RGB(0xFF, 0xFF, 0xFF), RGB(0xF2, 0xEC, 0xF0),
     RGB(0xDA, 0xCE, 0xD6), RGB(0x3E, 0x34, 0x3B), RGB(0x74, 0x66, 0x6F),
     RGB(0x6D, 0x4C, 0x62), RGB(0x58, 0x3B, 0x4F), RGB(0xEE, 0xE3, 0xEA),
     RGB(0xC3, 0xA6, 0xB9), RGB(0xB8, 0x54, 0x5C), RGB(0xFB, 0xE8, 0xE8),
     RGB(0x6D, 0x4C, 0x62), RGB(0xEE, 0xE3, 0xEA)},
};

// Text Conversion: Cool Morandi mist-blue + slate blue
constexpr ThemeColors kThemeText = {
    RGB(0xEB, 0xF1, 0xF6), RGB(0xFF, 0xFF, 0xFF), RGB(0xE3, 0xEB, 0xF3),
    RGB(0xC3, 0xD1, 0xE0), RGB(0x33, 0x3F, 0x4B), RGB(0x63, 0x73, 0x82),
    RGB(0x32, 0x5A, 0x82), RGB(0x26, 0x47, 0x68), RGB(0xDC, 0xE8, 0xF5),
    RGB(0x96, 0xB5, 0xD4), RGB(0xB8, 0x54, 0x5C), RGB(0xFB, 0xE8, 0xE8),
    RGB(0x32, 0x5A, 0x82), RGB(0xDC, 0xEA, 0xF7)};

constexpr COLORREF kColBlueText = RGB(0x26, 0x54, 0x86);
constexpr COLORREF kColCoralBg = RGB(0xFC, 0xEC, 0xE6);
constexpr COLORREF kColCoralText = RGB(0x8A, 0x4A, 0x33);
constexpr COLORREF kColCopyBg = RGB(0xD4, 0xED, 0xDA);
constexpr COLORREF kColCopyText = RGB(0x15, 0x57, 0x24);
constexpr COLORREF kColWarnText = RGB(0x9A, 0x5B, 0x13);

enum class UiLang { ZhTw = 0, ZhCn = 1, En = 2 };
enum class ThreadMode { AutoMinus2 = 0, All = 1, Single = 2 };

struct UiStrings {
  const wchar_t* tabFiles;
  const wchar_t* tabText;
  const wchar_t* settings;
  const wchar_t* langLbl;
  const wchar_t* targetFilesTitle;
  const wchar_t* fileListTitle;
  const wchar_t* logShort;
  const wchar_t* src;
  const wchar_t* dst;
  const wchar_t* phrases;
  const wchar_t* jieba;
  const wchar_t* mode;
  const wchar_t* recent;
  const wchar_t* sealHint;
  const wchar_t* addFiles;
  const wchar_t* clearList;
  const wchar_t* refresh;
  const wchar_t* batchListTitle;
  const wchar_t* inEnc;
  const wchar_t* outEnc;
  const wchar_t* encAuto;
  const wchar_t* encSame;
  const wchar_t* encUtf8NoBom;
  const wchar_t* encUtf8Bom;
  const wchar_t* previewTitle;
  const wchar_t* previewOpenErr;
  const wchar_t* previewDecodeErr;
  const wchar_t* startConv;
  const wchar_t* cancel;
  const wchar_t* openDir;
  const wchar_t* fileInitHint;
  const wchar_t* noShareWarn;
  const wchar_t* selectFilesHint;
  const wchar_t* loadingDict;
  const wchar_t* cancelling;
  const wchar_t* inTextTitle;
  const wchar_t* outTextTitle;
  const wchar_t* paste;
  const wchar_t* copy;
  const wchar_t* copied;
  const wchar_t* clear;
  const wchar_t* swap;
  const wchar_t* liveConv;
  const wchar_t* convertNow;
  const wchar_t* showDiff;
  const wchar_t* showSeg;
  const wchar_t* showCand;
  const wchar_t* textInitHint;
  const wchar_t* textCleared;
  const wchar_t* textTooLarge;
  const wchar_t* loadFailed;
  const wchar_t* langNames[6];
  const wchar_t* noOpenccFound;
  const wchar_t* dictDatePrefix;
  const wchar_t* exeDatePrefix;
  // Settings
  const wchar_t* setTitle;
  const wchar_t* setTofu;
  const wchar_t* setNormGroup;
  const wchar_t* setNormDef;
  const wchar_t* setNormOn;
  const wchar_t* setNormOff;
  const wchar_t* setSegGroup;
  const wchar_t* setSegDef;
  const wchar_t* setSegJieba;
  const wchar_t* setSegMmseg;
  const wchar_t* setThrGroup;
  const wchar_t* setThrAutoM2;
  const wchar_t* setThrAll;
  const wchar_t* setThrSingle;
  const wchar_t* setKeepEol;
  const wchar_t* setChunkLbl;
  const wchar_t* setChunk256;
  const wchar_t* setChunk512;
  const wchar_t* setChunk1024;
  const wchar_t* setThemeGroup;
  const wchar_t* setThemeA;
  const wchar_t* setThemeB;
  const wchar_t* setThemeC;
  const wchar_t* setStartTabGroup;
  const wchar_t* setStartTabLast;
  const wchar_t* setStartTabFiles;
  const wchar_t* setStartTabText;
  const wchar_t* setExtLbl;
  const wchar_t* setWriteLog;
  const wchar_t* setReset;
  const wchar_t* setSave;
  const wchar_t* setCancel;
  const wchar_t* setWarnTitle;
  const wchar_t* setWarnMsg;
  // Help
  const wchar_t* helpTitle;
  const wchar_t* helpBody;
  const wchar_t* helpMore;
  const wchar_t* helpAuthor;
  const wchar_t* helpClose;
};

const UiStrings kStrZhTw = {
    L"檔案轉換", L"文字轉換", L"設定", L"語系",
    L"要轉換的文字檔（可拖放）",
    L"資料夾下的文字檔清單", L"紀錄",
    L"來源", L"目標", L"轉換地域詞彙", L"結巴分詞 (Jieba)", L"模式",
    L"最近：", L"※ 顯示小篆（seal）字元需安裝 Unicode 18.0 小篆字型（如 Sealie）。",
    L"瀏覽...", L"清除", L"重新整理", L"資料夾下的文字檔清單", L"輸入編碼", L"輸出編碼", L"自動偵測", L"同輸入編碼",
    L"UTF-8 (無 BOM)", L"UTF-8 (BOM)", L"預覽（部分內容）", L"預覽（無法開啟檔案）", L"(無法以此編碼解碼預覽)",
    L"開始轉換", L"取消", L"開啟輸出資料夾",
    L"已自動列出同目錄文字檔；可用 Ctrl/Shift 多選或拖放加入檔案（輸出自動加後綴，不覆蓋原檔）。",
    L"※ 未偵測到外部詞庫，使用內建詞庫。",
    L"請先選取或拖放要轉換的檔案。", L"正在載入詞庫...", L"正在取消...",
    L"原文輸入", L"轉換結果", L"貼上", L"複製", L"已複製", L"清空", L"⇄ 交換",
    L"即時轉換", L"立即轉換", L"顯示差異 (Diff)", L"檢視分詞 (/)", L"候選字",
    L"請貼上或輸入文字。", L"已清空。",
    L"文字超過 200 KB，已暫停即時轉換；請按「立即轉換」或改用「檔案轉換」分頁。", L"載入失敗：",
    {L"簡體 (s)", L"繁體 (t)", L"台灣 (tw)", L"香港 (hk)", L"日本 (jp)", L"小篆 (seal)"},
    L"使用內建詞庫 b53112d (2026/12/31)", L"詞庫: ", L"詞庫: OpenCC ",
    L"進階設定（僅套用 GUI，CLI 不讀取）",
    L"啟用擴充字（豆腐字風險字典，僅繁轉簡）",
    L"CJK 相容漢字正規化", L"依 JSON 預設", L"強制開啟", L"強制關閉",
    L"分詞引擎覆寫", L"依 JSON 預設", L"強制 Jieba", L"強制 mmseg",
    L"執行緒數", L"全部核心 - 2（預設）", L"全部核心", L"單執行緒（1）",
    L"保留原始換行格式 (Binary I/O: LF / CRLF)",
    L"切塊大小（多執行緒平行切塊單位）",
    L"256 KB（低記憶體）", L"512 KB（預設）", L"1024 KB（1 MB，大檔）",
    L"檔案轉換配色（淺白背景）",
    L"A：燕麥咖啡", L"B：鼠尾草森林", L"C：莫蘭迪藕紫（預設）",
    L"啟動時開啟頁面",
    L"上次（預設）", L"檔案轉換", L"文字轉換",
    L"可轉換副檔名（逗號分隔，免加點）：",
    L"寫入紀錄檔 (opencc-pro.log)",
    L"恢復預設", L"儲存", L"取消",
    L"副檔名警告",
    L"偵測到可能為二進位或可執行檔的副檔名：\r\n%ls\r\n轉換這類檔案可能會損壞檔案內容。確定仍要儲存嗎？",
    L"關於 OpenCC Pro",
    L"• 相容官方 OpenCC 1.1.x 以上（支援 .ocd2 與舊版 .utf8 結巴詞庫）。\r\n"
    L"• 帶參數啟動走純 CLI 模式（不讀取 opencc-pro.ini）；雙擊直接開啟圖形介面。\r\n"
    L"• 標示 * 的藍色模式為內建額外 Jieba 組合（官方未提供對應 JSON）。\r\n"
    L"• 顯示小篆（seal）字元需安裝 Unicode 18.0 小篆字型（如 Sealie）。\r\n"
    L"• 檔案轉換：輸出自動加 _模式 後綴，不覆寫原檔。\r\n"
    L"• 文字轉換：即時轉換、顯示差異 (Diff)、檢視分詞 (/)、候選字上限皆為 200 KB；\r\n"
    L"   單純轉換文字上限為 256 MB（選項停用，並採用虛擬捲軸模式）。\r\n"
    L"\r\n"
    L"分工說明：\r\n"
    L"• 本程式以 Antigravity 生成的 OpenCC-Plus 為基礎。\r\n"
    L"• 內建詞庫打包、圖示微調與編譯：由 Muse 完成。",
    L"詳細說明：", L"作者：skyuns｜授權：Apache-2.0 License（內含 miniz、cppjieba，MIT License）\r\n詞庫：內建 OpenCC 詞庫，外部詞庫優先", L"關閉"};

const UiStrings kStrZhCn = {
    L"文件转换", L"文字转换", L"设置", L"语言",
    L"要转换的文本文件（可拖放）",
    L"文件夹下的文本文件清单", L"记录",
    L"来源", L"目标", L"转换地域词汇", L"结巴分词 (Jieba)", L"模式",
    L"最近：", L"※ 显示小篆（seal）字符需安装 Unicode 18.0 小篆字体（如 Sealie）。",
    L"浏览...", L"清除", L"刷新", L"文件夹下的文本文件清单", L"输入编码", L"输出编码", L"自动检测", L"同输入编码",
    L"UTF-8 (无 BOM)", L"UTF-8 (BOM)", L"预览（部分内容）", L"预览（无法打开文件）", L"(无法以此编码解码预览)",
    L"开始转换", L"取消", L"打开输出文件夹",
    L"已自动列出同目录文本文件；可用 Ctrl/Shift 多选或拖放添加文件（输出自动加后缀，不覆盖原文件）。",
    L"※ 未检测到外部词库，使用内置词库。",
    L"请先选择或拖放要转换的文件。", L"正在加载词库...", L"正在取消...",
    L"原文输入", L"转换结果", L"粘贴", L"复制", L"已复制", L"清空", L"⇄ 交换",
    L"实时转换", L"立即转换", L"显示差异 (Diff)", L"查看分词 (/)", L"候选字",
    L"请粘贴或输入文字。", L"已清空。",
    L"文字超过 200 KB，已暂停实时转换；请点击“立即转换”或改用“文件转换”标签。", L"加载失败：",
    {L"简体 (s)", L"繁体 (t)", L"台湾 (tw)", L"香港 (hk)", L"日本 (jp)", L"小篆 (seal)"},
    L"使用内置词库 b53112d (2026/12/31)", L"词库: ", L"词库: OpenCC ",
    L"高级设置（仅应用 GUI，CLI 不读取）",
    L"启用扩充字（豆腐字风险字典，仅繁转简）",
    L"CJK 兼容汉字正规化", L"依 JSON 默认", L"强制开启", L"强制关闭",
    L"分词引擎覆盖", L"依 JSON 默认", L"强制 Jieba", L"强制 mmseg",
    L"线程数", L"全部核心 - 2（默认）", L"全部核心", L"单线程（1）",
    L"保留原始换行格式 (Binary I/O: LF / CRLF)",
    L"切块大小（多线程并行切块单位）",
    L"256 KB（低内存）", L"512 KB（默认）", L"1024 KB（1 MB，大档）",
    L"文件转换配色（浅白背景）",
    L"A：燕麦咖啡", L"B：鼠尾草森林", L"C：莫兰迪藕紫（默认）",
    L"启动时打开页面",
    L"上次（默认）", L"文件转换", L"文字转换",
    L"可转换扩展名（逗号分隔，免加点）：",
    L"写入记录文件 (opencc-pro.log)",
    L"恢复默认", L"保存", L"取消",
    L"扩展名警告",
    L"检测到可能为二进制或可执行文件的扩展名：\r\n%ls\r\n转换这类文件可能会损坏文件内容。确定仍要保存吗？",
    L"关于 OpenCC Pro",
    L"• 兼容官方 OpenCC 1.1.x 以上（支持 .ocd2 与旧版 .utf8 结巴词库）。\r\n"
    L"• 带参数启动走纯 CLI 模式（不读取 opencc-pro.ini）；双击直接打开图形界面。\r\n"
    L"• 标示 * 的蓝色模式为内置额外 Jieba 组合（官方未提供对应 JSON）。\r\n"
    L"• 显示小篆（seal）字符需安装 Unicode 18.0 小篆字体（如 Sealie）。\r\n"
    L"• 文件转换：输出自动加 _模式 后缀，不覆盖原文件。\r\n"
    L"• 文字转换：实时转换、显示差异 (Diff)、查看分词 (/)、候选字上限均为 200 KB；\r\n"
    L"   单纯转换文字上限为 256 MB（选项停用，并采用虚拟滚动条模式）。\r\n"
    L"\r\n"
    L"分工说明：\r\n"
    L"• 本程序以 Antigravity 生成的 OpenCC-Plus 为基础。\r\n"
    L"• 内置词库打包、图标微调与编译：由 Muse 完成。",
    L"详细说明：", L"作者：skyuns｜许可：Apache-2.0 License（内含 miniz、cppjieba，MIT License）\r\n词库：内置 OpenCC 词库，外部词库优先", L"关闭"};

const UiStrings kStrEn = {
    L"File Convert", L"Text Convert", L"Settings", L"Lang",
    L"Files to convert (drag & drop)",
    L"Folder Text Files", L"Log",
    L"Source", L"Target", L"Regional Phrases", L"Jieba Segment", L"Mode",
    L"Recent:", L"※ Seal script display requires a Unicode 18.0 Small Seal font (e.g. Sealie).",
    L"Browse...", L"Clear", L"Refresh", L"Folder Text Files", L"Input Encoding", L"Output Encoding", L"Auto-detect", L"Same as Input",
    L"UTF-8 (no BOM)", L"UTF-8 (BOM)", L"Preview (Excerpt)", L"Preview (Cannot Open File)", L"(Cannot decode preview)",
    L"Start Convert", L"Cancel", L"Open Output Dir",
    L"Same-folder text files auto-listed. Use Ctrl/Shift to multi-select or drag & drop (adds suffix, never overwrites).",
    L"※ No external dictionaries found; using bundled dictionaries.",
    L"Select or drop files to convert first.", L"Loading dictionaries...", L"Cancelling...",
    L"Input Text", L"Output", L"Paste", L"Copy", L"Copied", L"Clear", L"⇄ Swap",
    L"Live Convert", L"Convert Now", L"Show Diff", L"Segments (/)", L"Candidates",
    L"Paste or type text to convert.", L"Cleared.",
    L"Text exceeds 200 KB; live convert paused. Click Convert Now or use File Convert.", L"Load failed: ",
    {L"Simplified (s)", L"Traditional (t)", L"Taiwan (tw)", L"Hong Kong (hk)", L"Japanese (jp)", L"Small Seal (seal)"},
    L"Bundled dicts b53112d (2026/12/31)", L"Dict: ", L"Dict: OpenCC ",
    L"Advanced Settings (GUI only; CLI ignores .ini)",
    L"Enable extended chars (tofu-risk, T→S only)",
    L"CJK Compatibility Normalization", L"Follow JSON", L"Force On", L"Force Off",
    L"Segmentation Override", L"Follow JSON", L"Force Jieba", L"Force mmseg",
    L"Threads", L"All Cores - 2 (Default)", L"All Cores", L"Single Thread (1)",
    L"Preserve original line endings (Binary I/O: LF / CRLF)",
    L"Chunk size (parallel processing unit)",
    L"256 KB (Low RAM)", L"512 KB (Default)", L"1024 KB (1 MB, Large)",
    L"File Convert Theme (Light background)",
    L"A: Oat Espresso", L"B: Sage Forest", L"C: Dusty Plum (Default)",
    L"Startup tab",
    L"Last used (Default)", L"File Convert", L"Text Convert",
    L"Allowed extensions (comma-separated, no dot):",
    L"Write conversion log (opencc-pro.log)",
    L"Reset Defaults", L"Save", L"Cancel",
    L"Extension Warning",
    L"Detected binary/executable extensions:\r\n%ls\r\nConverting these may corrupt files. Save anyway?",
    L"About OpenCC Pro",
    L"• Compatible with official OpenCC 1.1.x+ (supports .ocd2 & legacy .utf8\r\n"
    L"   Jieba dicts).\r\n"
    L"• CLI mode when launched with args (never reads opencc-pro.ini); GUI on\r\n"
    L"   double-click.\r\n"
    L"• Blue * modes are built-in extra Jieba combos not shipped in official JSON.\r\n"
    L"• Small Seal (seal) display requires a Unicode 18.0 Seal font (e.g. Sealie).\r\n"
    L"• File Convert: adds _mode suffix automatically without overwriting.\r\n"
    L"• Text Convert: Live, Diff, Segments (/), and Candidates are all capped\r\n"
    L"   at 200 KB; plain text convert supports up to 256 MB (virtual scroll).\r\n"
    L"\r\n"
    L"Credits:\r\n"
    L"• Based on OpenCC-Plus, generated by Antigravity.\r\n"
    L"• Bundled dictionaries, icon tweak & build: by Muse.",
    L"Docs: ", L"Author: skyuns | License: Apache-2.0 (includes miniz, cppjieba, MIT License)\r\nDicts: Bundled; external dicts take priority", L"Close"};

const UiStrings& Tr(UiLang lang) {
  switch (lang) {
    case UiLang::ZhCn: return kStrZhCn;
    case UiLang::En: return kStrEn;
    default: return kStrZhTw;
  }
}

enum CtrlId {
  ID_TAB_FILES = 1001,
  ID_TAB_TEXT,
  ID_LBL_LANG,
  ID_CB_UI_LANG,
  ID_BTN_SETTINGS,
  ID_BTN_HELP,

  ID_CB_SRC = 1101,
  ID_BTN_SWAP_LANG,
  ID_CB_DST,
  ID_CHK_PHRASES,
  ID_CHK_JIEBA,
  ID_CB_CONFIG,
  ID_LBL_SEAL_HINT,

  ID_LBL_MRU = 1150,
  ID_BTN_MRU_0 = 1151,  // .. 1156

  // File Tab
  ID_LBL_TARGET_FILES = 1200,
  ID_EDIT_TARGET_FILES,
  ID_BTN_ADD_FILES,
  ID_BTN_CLEAR_FILES,
  ID_BTN_REFRESH_FILES,
  ID_LBL_FILE_LIST,
  ID_BTN_SORT_NAME,
  ID_BTN_SORT_SIZE,
  ID_LIST_FILES,
  ID_LBL_PREVIEW,
  ID_EDIT_PREVIEW,
  ID_CB_IN_ENC,
  ID_CB_OUT_ENC,
  ID_BTN_START_FILE,
  ID_BTN_CANCEL_FILE,
  ID_BTN_OPEN_DIR,
  ID_PROGRESS_FILE,
  ID_CHK_WRITE_LOG_MAIN,
  ID_LBL_FILE_STATUS,

  // Text Tab
  ID_LBL_IN_TEXT = 1301,
  ID_BTN_PASTE_IN,
  ID_BTN_COPY_IN,
  ID_BTN_CLEAR_IN,
  ID_EDIT_IN_TEXT,
  ID_LBL_OUT_TEXT,
  ID_BTN_COPY_OUT,
  ID_BTN_SWAP_TEXT,
  ID_EDIT_OUT_TEXT,
  ID_CHK_LIVE,
  ID_BTN_CONVERT_NOW,
  ID_CHK_DIFF,
  ID_CHK_SEG_VIEW,
  ID_CHK_CANDIDATES,
  ID_EDIT_SEG_VIEW,
  ID_LBL_TEXT_STATUS,
  ID_SCROLL_IN = 1320,
  ID_SCROLL_OUT = 1321,
  ID_CB_OUT_FONT = 1322,
  ID_SEAL_VIEW = 1323,
  ID_CB_OUT_FONT_SIZE = 1324,

  // Footer
  ID_LINK_GITHUB = 1401,
  ID_LBL_OPENCC_VER,
  ID_LBL_VER_LEFT,

  // Settings dialog
  ID_SET_TOFU = 2001,
  ID_SET_NORM_DEF,
  ID_SET_NORM_ON,
  ID_SET_NORM_OFF,
  ID_SET_SEG_DEF,
  ID_SET_SEG_JIEBA,
  ID_SET_SEG_MMSEG,
  ID_SET_THR_AUTOM2,
  ID_SET_THR_ALL,
  ID_SET_THR_SINGLE,
  ID_SET_KEEP_EOL,
  ID_SET_CHUNK_256,
  ID_SET_CHUNK_512,
  ID_SET_CHUNK_1024,
  ID_SET_THEME_A,
  ID_SET_THEME_B,
  ID_SET_THEME_C,
  ID_SET_START_LAST,
  ID_SET_START_FILES,
  ID_SET_START_TEXT,
  ID_SET_EXTS,
  ID_SET_WRITE_LOG,
  ID_SET_RESET,
  ID_SET_OK,
  ID_SET_CANCEL,

  // Help dialog
  ID_HELP_GITHUB = 2101,
  ID_HELP_CLOSE,
};

struct GuiSettings {
  bool includeTofu = false;
  NormOverride normOverride = NormOverride::Default;
  SegOverride segOverride = SegOverride::Default;
  bool keepEol = true;
  ThreadMode threadMode = ThreadMode::AutoMinus2;
  int chunkKb = 512;
  int fileTheme = 2;  // 0=A Oat Espresso, 1=B Sage Forest, 2=C Dusty Plum (default)
  int startupTab = 0;  // 0=last used (default), 1=file convert, 2=text convert
  int lastTab = 0;     // 0=file convert, 1=text convert
  int fileSortMode = 0;  // 0=name (default), 1=size
  bool fileSortAsc = true;
  bool writeLog = false;
  UiLang uiLang = UiLang::ZhTw;
  std::string fileExts = ".txt,.text,.log,.md,.srt";
  std::string outFont;  // empty = default UI font
  int outFontSizeDelta = 0;  // 0, 2, 4, 6
  std::string lastConfig;
  std::vector<std::string> mruModes;
};

struct ConfigItem {
  std::string id;
  std::string fileOrBase;
  std::wstring display;
  bool isVirtual = false;
};

struct FileJobProgress {
  size_t fileIdx = 0;
  size_t totalFiles = 0;
  uint64_t bytesDone = 0;
  uint64_t bytesTotal = 0;
  double mbPerSec = 0.0;
  std::wstring statusText;
};

struct FileJobResult {
  bool cancelled = false;
  size_t succeeded = 0;
  size_t failed = 0;
  double elapsedSec = 0.0;
  std::wstring lastOutDir;
  std::wstring summary;
};

struct GuiCandidateSpan {
  LONG charStart = 0;
  LONG charLen = 0;
  size_t selectedIdx = 0;
  std::vector<std::wstring> candidates;
};

struct AppState {
  HWND hwnd = nullptr;
  HINSTANCE hInst = nullptr;
  HICON hIconBig = nullptr;
  HICON hIconSmall = nullptr;
  HICON hIcon32 = nullptr;
  HICON hIcon48 = nullptr;
  HBRUSH brBgFiles = nullptr;
  HBRUSH brBgText = nullptr;
  HBRUSH brPanel = nullptr;
  HFONT fontUi = nullptr;
  HFONT fontBold = nullptr;
  HFONT fontTitle = nullptr;
  HFONT fontSmall = nullptr;
  HFONT fontMono = nullptr;
  const wchar_t* richEditClass = L"RICHEDIT50W";
  int dpi = 96;

  std::string exeDir;
  std::string currentDir;
  std::vector<std::string> searchDirs;
  bool hasShareDir = false;
  bool hasJiebaDict = false;
  bool hasLegacyJiebaUtf8 = false;
  std::wstring openccVersionLabel;

  GuiSettings settings;
  std::vector<ConfigItem> configs;
  std::vector<int> srcLangIndices;  // indices into kLangCodes
  std::vector<int> dstLangIndices;  // dynamically filtered for selected src
  int activeTab = 0;
  bool syncingMode = false;
  bool copyInFlash = false;
  bool copyOutFlash = false;
  bool hasUserDroppedFiles = false;

  // Controls
  HWND hTabFiles = nullptr, hTabText = nullptr, hLblLang = nullptr, hCbUiLang = nullptr, hBtnSettings = nullptr, hBtnHelp = nullptr;
  HWND hSettingsDlg = nullptr;
  HWND hLblSrc = nullptr, hCbSrc = nullptr, hBtnSwapLang = nullptr, hLblDst = nullptr, hCbDst = nullptr;
  HWND hChkPhrases = nullptr, hChkJieba = nullptr, hLblCfg = nullptr, hCbConfig = nullptr, hLblSealHint = nullptr;
  HWND hLblMru = nullptr;
  HWND hBtnMru[kMruCount] = {};

  // File Tab controls
  HWND hLblTargetFiles = nullptr, hEditTargetFiles = nullptr;
  HWND hBtnAddFiles = nullptr, hBtnClearFiles = nullptr, hBtnRefreshFiles = nullptr, hLblFileList = nullptr, hListFiles = nullptr;
  HWND hBtnSortName = nullptr, hBtnSortSize = nullptr;
  int fileSortMode = 0;  // 0=name, 1=size
  bool fileSortAsc = true;
  HWND hLblPreview = nullptr, hEditPreview = nullptr;
  HWND hLblInEnc = nullptr, hCbInEnc = nullptr, hLblOutEnc = nullptr, hCbOutEnc = nullptr;
  HWND hBtnStartFile = nullptr, hBtnCancelFile = nullptr, hBtnOpenDir = nullptr;
  HWND hProgress = nullptr, hChkWriteLogMain = nullptr, hLblFileStatus = nullptr;

  // Text Tab controls
  HWND hLblInText = nullptr, hBtnPasteIn = nullptr, hBtnCopyIn = nullptr, hBtnClearIn = nullptr, hEditInText = nullptr;
  HWND hLblOutText = nullptr, hBtnCopyOut = nullptr, hBtnSwapText = nullptr, hEditOutText = nullptr;
  HWND hChkLive = nullptr, hBtnConvertNow = nullptr, hChkDiff = nullptr, hChkSegView = nullptr, hChkCandidates = nullptr;
  HWND hEditSegView = nullptr, hLblTextStatus = nullptr;
  HWND hScrollIn = nullptr, hScrollOut = nullptr;
  HWND hCbOutFont = nullptr;
  HWND hCbOutFontSize = nullptr;
  std::vector<std::wstring> outFontList;
  HWND hSealView = nullptr;
  bool sealViewActive = false;
  std::wstring sealViewText;
  int sealScrollY = 0;
  int sealContentH = 0;
  ID2D1Factory* d2dFactory = nullptr;
  IDWriteFactory* dwFactory = nullptr;
  ID2D1HwndRenderTarget* sealRt = nullptr;
  ID2D1SolidColorBrush* sealBrush = nullptr;
  IDWriteTextFormat* sealBaseFmt = nullptr;
  IDWriteTextLayout* sealLayout = nullptr;

  // Footer
  HWND hLblVerLeft = nullptr, hLinkGithub = nullptr, hLblOpenccVer = nullptr;

  // File state
  std::vector<std::string> filePaths;          // always current folder's text files
  std::vector<uint64_t> fileSizes;             // parallel to filePaths
  std::vector<FILETIME> fileMtimes;            // parallel to filePaths
  std::vector<std::string> droppedBatchFiles;  // separate list for drag-drop / Browse...
  std::set<std::string> recentOutputFiles;     // lowercase full paths to tint light green
  std::vector<std::string> pendingNewOutputs;
  std::wstring lastOutDir;
  std::atomic<bool> jobRunning{false};
  std::atomic<bool> cancelFlag{false};
  std::thread worker;
  std::mutex uiMu;
  FileJobProgress latestProg;
  FileJobResult latestResult;

  // Cached engine for Text tab
  std::unique_ptr<ConverterEngine> textEngine;
  std::string textEngineKey;
  std::string textEngineError;
  bool updatingTextOut = false;
  bool inHasDiffStyle = false;
  bool outHasStyle = false;
  VirtualTextBuffer inBuf;
  VirtualTextBuffer outBuf;
  std::vector<GuiCandidateSpan> outCandidates;
};

AppState* g_app = nullptr;

const ThemeColors& CurFileTheme() {
  int idx = g_app ? std::clamp(g_app->settings.fileTheme, 0, 2) : 2;
  return kFileThemes[idx];
}

const ThemeColors& CurTheme() {
  return (g_app && g_app->activeTab == 1) ? kThemeText : CurFileTheme();
}

HBRUSH CurBgBrush() {
  return (g_app && g_app->activeTab == 1) ? g_app->brBgText : g_app->brBgFiles;
}

const UiStrings& SStr() {
  return Tr(g_app ? g_app->settings.uiLang : UiLang::ZhTw);
}

int S(int px) {
  return MulDiv(px, g_app ? g_app->dpi : 96, 96);
}

std::wstring FormatBytesW(uint64_t b) {
  wchar_t buf[64];
  if (b < 1024) swprintf(buf, 64, L"%llu B", static_cast<unsigned long long>(b));
  else if (b < 1024 * 1024) swprintf(buf, 64, L"%.1f KB", b / 1024.0);
  else if (b < 1024ULL * 1024 * 1024) swprintf(buf, 64, L"%.2f MB", b / (1024.0 * 1024.0));
  else swprintf(buf, 64, L"%.2f GB", b / (1024.0 * 1024.0 * 1024.0));
  return buf;
}

// Compact format for left file list: B/KB/MB integer, GB 1 decimal
std::wstring FormatBytesCompactW(uint64_t b) {
  wchar_t buf[64];
  if (b < 1024) swprintf(buf, 64, L"%llu B", static_cast<unsigned long long>(b));
  else if (b < 1024ULL * 1024) swprintf(buf, 64, L"%llu KB", static_cast<unsigned long long>(b / 1024ULL));
  else if (b < 1024ULL * 1024 * 1024) swprintf(buf, 64, L"%llu MB", static_cast<unsigned long long>(b / (1024ULL * 1024ULL)));
  else swprintf(buf, 64, L"%.1f GB", b / (1024.0 * 1024.0 * 1024.0));
  return buf;
}

std::wstring FormatBytesWithCommasW(uint64_t b) {
  std::wstring raw = std::to_wstring(b);
  std::wstring out;
  out.reserve(raw.size() + raw.size() / 3);
  int cnt = 0;
  for (size_t i = raw.size(); i > 0; --i) {
    if (cnt > 0 && cnt % 3 == 0) out.push_back(L',');
    out.push_back(raw[i - 1]);
    ++cnt;
  }
  std::reverse(out.begin(), out.end());
  return out;
}

std::wstring FormatFileTimeShortW(const FILETIME& ftUtc) {
  if (ftUtc.dwLowDateTime == 0 && ftUtc.dwHighDateTime == 0) return L"";
  FILETIME ftLocal{};
  SYSTEMTIME st{};
  if (!FileTimeToLocalFileTime(&ftUtc, &ftLocal) || !FileTimeToSystemTime(&ftLocal, &st)) return L"";
  wchar_t buf[64];
  swprintf(buf, 64, L"%04u-%02u-%02u %02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute);
  return buf;
}

std::string ToLowerAscii(std::string s) {
  for (char& c : s) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return s;
}

std::string TrimAscii(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
  return s.substr(a, b - a);
}

std::vector<std::string> ParseExtList(const std::string& csv) {
  std::vector<std::string> out;
  size_t pos = 0;
  while (pos <= csv.size()) {
    size_t sep = csv.find_first_of(",; ", pos);
    std::string tok = (sep == std::string::npos) ? csv.substr(pos) : csv.substr(pos, sep - pos);
    tok = ToLowerAscii(TrimAscii(tok));
    while (!tok.empty() && (tok[0] == '*' || tok[0] == '.')) tok.erase(0, 1);
    if (!tok.empty()) {
      std::string withDot = "." + tok;
      if (std::find(out.begin(), out.end(), withDot) == out.end()) out.push_back(withDot);
    }
    if (sep == std::string::npos) break;
    pos = sep + 1;
  }
  return out;
}

std::vector<std::string> FindDangerousExts(const std::string& csv) {
  static const std::set<std::string> kDanger = {
      ".zip", ".7z", ".rar", ".tar", ".gz", ".exe", ".dll", ".sys", ".msi", ".bat",
      ".cmd", ".com", ".bin", ".iso", ".pdf", ".doc", ".docx", ".xls", ".xlsx",
      ".ppt", ".pptx", ".png", ".jpg", ".jpeg", ".gif", ".bmp", ".mp3", ".mp4",
      ".avi", ".mkv", ".wav", ".flac", ".ocd2"};
  std::vector<std::string> hits;
  for (const auto& ext : ParseExtList(csv)) {
    if (kDanger.count(ext)) hits.push_back(ext);
  }
  return hits;
}

std::string NormalizeExtCsv(const std::string& csv) {
  auto list = ParseExtList(csv);
  if (list.empty()) return "txt, text, log, md, srt";
  std::string out;
  for (size_t i = 0; i < list.size(); ++i) {
    if (i > 0) out += ", ";
    std::string bare = list[i];
    if (!bare.empty() && bare[0] == '.') bare.erase(0, 1);
    out += bare;
  }
  return out;
}

std::string GetIniPath() {
  static std::string s_cachedIniPath;
  if (!s_cachedIniPath.empty()) return s_cachedIniPath;

  std::string primary = g_app->exeDir + "\\opencc-pro.ini";
  std::wstring primaryW = Utf8ToWide(primary);
  DWORD attrs = GetFileAttributesW(primaryW.c_str());
  bool writable = false;
  if (attrs != INVALID_FILE_ATTRIBUTES) {
    HANDLE h = CreateFileW(primaryW.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
      CloseHandle(h);
      writable = true;
    }
  } else {
    std::wstring probeW = Utf8ToWide(g_app->exeDir + "\\.opencc_pro_write_test.tmp");
    HANDLE h = CreateFileW(probeW.c_str(), GENERIC_WRITE, 0, nullptr,
                           CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
      CloseHandle(h);
      writable = true;
    }
  }

  if (writable) {
    s_cachedIniPath = primary;
    return s_cachedIniPath;
  }

  wchar_t appData[MAX_PATH] = {};
  if (GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH) > 0) {
    std::wstring dir = std::wstring(appData) + L"\\OpenCC-Pro";
    CreateDirectoryW(dir.c_str(), nullptr);
    s_cachedIniPath = WideToUtf8(dir + L"\\opencc-pro.ini");
    return s_cachedIniPath;
  }

  s_cachedIniPath = primary;
  return s_cachedIniPath;
}

UiLang DetectSystemUiLang() {
  LANGID lid = GetUserDefaultUILanguage();
  WORD pri = PRIMARYLANGID(lid);
  WORD sub = SUBLANGID(lid);
  if (pri == LANG_CHINESE) {
    if (sub == SUBLANG_CHINESE_SIMPLIFIED || sub == SUBLANG_CHINESE_SINGAPORE) return UiLang::ZhCn;
    return UiLang::ZhTw;
  }
  return UiLang::En;
}

std::vector<std::string> DefaultMruList() {
  return {"tw2sp_jieba", "s2twp_jieba", "s2tw", "tw2s", "s2t", "t2s"};
}

size_t ResolveThreadCount(ThreadMode mode) {
  unsigned hw = std::thread::hardware_concurrency();
  if (hw == 0) hw = 4;
  switch (mode) {
    case ThreadMode::Single: return 1;
    case ThreadMode::All: return hw;
    case ThreadMode::AutoMinus2:
    default: return (hw > 2) ? static_cast<size_t>(hw - 2) : 1;
  }
}

void LoadGuiSettings(GuiSettings& st) {
  std::wstring ini = Utf8ToWide(GetIniPath());
  st.includeTofu = GetPrivateProfileIntW(L"Engine", L"IncludeTofu", 0, ini.c_str()) != 0;
  st.normOverride = static_cast<NormOverride>(
      std::clamp<int>(GetPrivateProfileIntW(L"Engine", L"NormOverride", 0, ini.c_str()), 0, 2));
  st.segOverride = static_cast<SegOverride>(
      std::clamp<int>(GetPrivateProfileIntW(L"Engine", L"SegOverride", 0, ini.c_str()), 0, 2));
  st.keepEol = GetPrivateProfileIntW(L"Engine", L"KeepEol", 1, ini.c_str()) != 0;
  st.threadMode = static_cast<ThreadMode>(
      std::clamp<int>(GetPrivateProfileIntW(L"Engine", L"ThreadMode", 0, ini.c_str()), 0, 2));
  int rawChunk = GetPrivateProfileIntW(L"Engine", L"ChunkKb", 512, ini.c_str());
  st.chunkKb = (rawChunk <= 384) ? 256 : (rawChunk >= 768 ? 1024 : 512);
  st.fileTheme = std::clamp<int>(GetPrivateProfileIntW(L"UI", L"FileTheme", 2, ini.c_str()), 0, 2);
  st.writeLog = GetPrivateProfileIntW(L"UI", L"WriteLog", 0, ini.c_str()) != 0;

  int langRaw = GetPrivateProfileIntW(L"UI", L"Language", -1, ini.c_str());
  if (langRaw >= 0 && langRaw <= 2) {
    st.uiLang = static_cast<UiLang>(langRaw);
  } else {
    st.uiLang = DetectSystemUiLang();
  }

  wchar_t extBuf[512] = {};
  GetPrivateProfileStringW(L"UI", L"FileExts", L".txt,.text,.log,.md,.srt", extBuf, 512, ini.c_str());
  st.fileExts = NormalizeExtCsv(WideToUtf8(extBuf));

  wchar_t outFontBuf[128] = {};
  GetPrivateProfileStringW(L"UI", L"OutFont", L"", outFontBuf, 128, ini.c_str());
  st.outFont = WideToUtf8(outFontBuf);
  int szDelta = static_cast<int>(GetPrivateProfileIntW(L"UI", L"OutFontSizeDelta", 0, ini.c_str()));
  if (szDelta != 0 && szDelta != 2 && szDelta != 4 && szDelta != 6) szDelta = 0;
  st.outFontSizeDelta = szDelta;
  st.startupTab = std::clamp<int>(
      static_cast<int>(GetPrivateProfileIntW(L"UI", L"StartupTab", 0, ini.c_str())), 0, 2);
  st.lastTab = std::clamp<int>(
      static_cast<int>(GetPrivateProfileIntW(L"UI", L"LastTab", 0, ini.c_str())), 0, 1);
  st.fileSortMode = std::clamp<int>(
      static_cast<int>(GetPrivateProfileIntW(L"UI", L"FileSortMode", 0, ini.c_str())), 0, 1);
  st.fileSortAsc = GetPrivateProfileIntW(L"UI", L"FileSortAsc", 1, ini.c_str()) != 0;

  wchar_t lastCfgBuf[256] = {};
  GetPrivateProfileStringW(L"UI", L"LastConfig", L"", lastCfgBuf, 256, ini.c_str());
  st.lastConfig = TrimAscii(WideToUtf8(lastCfgBuf));

  wchar_t mruBuf[512] = {};
  GetPrivateProfileStringW(L"UI", L"MruModes", L"", mruBuf, 512, ini.c_str());
  st.mruModes.clear();
  std::string mruCsv = WideToUtf8(mruBuf);
  size_t pos = 0;
  while (pos <= mruCsv.size() && st.mruModes.size() < kMruCount) {
    size_t sep = mruCsv.find(',', pos);
    std::string tok = TrimAscii(sep == std::string::npos ? mruCsv.substr(pos) : mruCsv.substr(pos, sep - pos));
    if (!tok.empty() && std::find(st.mruModes.begin(), st.mruModes.end(), tok) == st.mruModes.end()) {
      st.mruModes.push_back(tok);
    }
    if (sep == std::string::npos) break;
    pos = sep + 1;
  }
  for (const auto& def : DefaultMruList()) {
    if (st.mruModes.size() >= kMruCount) break;
    if (std::find(st.mruModes.begin(), st.mruModes.end(), def) == st.mruModes.end()) {
      st.mruModes.push_back(def);
    }
  }
}

void SaveGuiSettings(const GuiSettings& st) {
  std::wstring ini = Utf8ToWide(GetIniPath());
  auto putInt = [&](const wchar_t* sec, const wchar_t* key, int val) {
    wchar_t buf[32];
    swprintf(buf, 32, L"%d", val);
    WritePrivateProfileStringW(sec, key, buf, ini.c_str());
  };
  putInt(L"Engine", L"IncludeTofu", st.includeTofu ? 1 : 0);
  putInt(L"Engine", L"NormOverride", static_cast<int>(st.normOverride));
  putInt(L"Engine", L"SegOverride", static_cast<int>(st.segOverride));
  putInt(L"Engine", L"KeepEol", st.keepEol ? 1 : 0);
  putInt(L"Engine", L"ThreadMode", static_cast<int>(st.threadMode));
  putInt(L"Engine", L"ChunkKb", st.chunkKb);
  putInt(L"UI", L"FileTheme", std::clamp(st.fileTheme, 0, 2));
  putInt(L"UI", L"WriteLog", st.writeLog ? 1 : 0);
  putInt(L"UI", L"Language", static_cast<int>(st.uiLang));
  WritePrivateProfileStringW(L"UI", L"FileExts", Utf8ToWide(st.fileExts).c_str(), ini.c_str());
  WritePrivateProfileStringW(L"UI", L"OutFont", Utf8ToWide(st.outFont).c_str(), ini.c_str());
  putInt(L"UI", L"OutFontSizeDelta", st.outFontSizeDelta);
  putInt(L"UI", L"StartupTab", std::clamp(st.startupTab, 0, 2));
  putInt(L"UI", L"LastTab", std::clamp(st.lastTab, 0, 1));
  putInt(L"UI", L"FileSortMode", std::clamp(st.fileSortMode, 0, 1));
  putInt(L"UI", L"FileSortAsc", st.fileSortAsc ? 1 : 0);
  WritePrivateProfileStringW(L"UI", L"LastConfig", Utf8ToWide(st.lastConfig).c_str(), ini.c_str());

  std::string mruCsv;
  for (size_t i = 0; i < st.mruModes.size() && i < kMruCount; ++i) {
    if (i > 0) mruCsv += ",";
    mruCsv += st.mruModes[i];
  }
  WritePrivateProfileStringW(L"UI", L"MruModes", Utf8ToWide(mruCsv).c_str(), ini.c_str());
}

void AppendLogIfEnabled(const std::string& line) {
  if (!g_app || !g_app->settings.writeLog) return;
  constexpr size_t kMaxLogLines = 100;
  std::string iniPath = GetIniPath();
  size_t sep = iniPath.find_last_of("\\/");
  std::string dir = (sep != std::string::npos) ? iniPath.substr(0, sep) : g_app->exeDir;
  std::string path = dir + "\\opencc-pro.log";

  std::vector<std::string> lines;
  if (FILE* rf = OpenFileUtf8(path, "rb")) {
    std::string content;
    char buf[4096];
    size_t n = 0;
    while ((n = std::fread(buf, 1, sizeof(buf), rf)) > 0) {
      content.append(buf, n);
    }
    std::fclose(rf);
    size_t start = 0;
    if (content.size() >= 3 &&
        static_cast<unsigned char>(content[0]) == 0xEF &&
        static_cast<unsigned char>(content[1]) == 0xBB &&
        static_cast<unsigned char>(content[2]) == 0xBF) {
      start = 3;
    }
    while (start < content.size()) {
      size_t nl = content.find('\n', start);
      std::string row = (nl == std::string::npos)
                            ? content.substr(start)
                            : content.substr(start, nl - start);
      if (!row.empty() && row.back() == '\r') row.pop_back();
      if (!row.empty()) lines.push_back(std::move(row));
      if (nl == std::string::npos) break;
      start = nl + 1;
    }
  }

  SYSTEMTIME tm{};
  GetLocalTime(&tm);
  char ts[64];
  std::snprintf(ts, sizeof(ts), "[%04d-%02d-%02d %02d:%02d:%02d] ",
                tm.wYear, tm.wMonth, tm.wDay, tm.wHour, tm.wMinute, tm.wSecond);
  lines.push_back(std::string(ts) + line);
  if (lines.size() > kMaxLogLines) {
    lines.erase(lines.begin(), lines.begin() + static_cast<ptrdiff_t>(lines.size() - kMaxLogLines));
  }

  FILE* fp = OpenFileUtf8(path, "wb");
  if (!fp) return;
  std::fwrite("\xEF\xBB\xBF", 1, 3, fp);
  for (const auto& row : lines) {
    std::fwrite(row.data(), 1, row.size(), fp);
    std::fwrite("\r\n", 1, 2, fp);
  }
  std::fclose(fp);
}

// Pure read-only OpenCC version/date probe: NEVER executes opencc.exe!
std::wstring FormatFileTimeDate(const FILETIME& ft) {
  FILETIME local{};
  SYSTEMTIME st{};
  FileTimeToLocalFileTime(&ft, &local);
  FileTimeToSystemTime(&local, &st);
  wchar_t buf[32];
  swprintf(buf, 32, L"%04d-%02d-%02d", st.wYear, st.wMonth, st.wDay);
  return buf;
}

std::wstring ProbeOpenccVersionReadOnly(const std::string& exeDir,
                                        const std::vector<std::string>& searchDirs) {
  const auto& s = SStr();
  std::wstring openccExe = Utf8ToWide(exeDir + "\\opencc.exe");
  if (GetFileAttributesW(openccExe.c_str()) != INVALID_FILE_ATTRIBUTES) {
    std::wstring dateSuffix;
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(openccExe.c_str(), GetFileExInfoStandard, &fad)) {
      dateSuffix = L" (" + FormatFileTimeDate(fad.ftLastWriteTime) + L")";
    }
    DWORD dummy = 0;
    DWORD sz = GetFileVersionInfoSizeW(openccExe.c_str(), &dummy);
    if (sz > 0) {
      std::vector<BYTE> buf(sz);
      if (GetFileVersionInfoW(openccExe.c_str(), 0, sz, buf.data())) {
        struct LangCodePage { WORD lang; WORD cp; };
        LangCodePage* trans = nullptr;
        UINT transLen = 0;
        if (VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation",
                           reinterpret_cast<LPVOID*>(&trans), &transLen) &&
            transLen >= sizeof(LangCodePage)) {
          wchar_t sub[128];
          swprintf(sub, 128, L"\\StringFileInfo\\%04x%04x\\ProductVersion",
                   trans[0].lang, trans[0].cp);
          wchar_t* verStr = nullptr;
          UINT verLen = 0;
          if (VerQueryValueW(buf.data(), sub, reinterpret_cast<LPVOID*>(&verStr), &verLen) &&
              verLen > 1 && verStr && verStr[0] != L'\0') {
            return std::wstring(s.dictDatePrefix) + L"OpenCC " + verStr + dateSuffix;
          }
          swprintf(sub, 128, L"\\StringFileInfo\\%04x%04x\\FileVersion",
                   trans[0].lang, trans[0].cp);
          if (VerQueryValueW(buf.data(), sub, reinterpret_cast<LPVOID*>(&verStr), &verLen) &&
              verLen > 1 && verStr && verStr[0] != L'\0') {
            return std::wstring(s.dictDatePrefix) + L"OpenCC " + verStr + dateSuffix;
          }
        }
        VS_FIXEDFILEINFO* ffi = nullptr;
        UINT ffiLen = 0;
        if (VerQueryValueW(buf.data(), L"\\", reinterpret_cast<LPVOID*>(&ffi), &ffiLen) &&
            ffiLen >= sizeof(VS_FIXEDFILEINFO) &&
            (ffi->dwFileVersionMS != 0 || ffi->dwFileVersionLS != 0)) {
          wchar_t vbuf[64];
          swprintf(vbuf, 64, L"OpenCC %u.%u.%u",
                   HIWORD(ffi->dwFileVersionMS), LOWORD(ffi->dwFileVersionMS),
                   HIWORD(ffi->dwFileVersionLS));
          return std::wstring(s.dictDatePrefix) + vbuf + dateSuffix;
        }
      }
    }
    if (!dateSuffix.empty()) {
      return std::wstring(s.dictDatePrefix) + L"OpenCC" + dateSuffix;
    }
  }

  bool foundOcd2 = false;
  FILETIME newest{};
  for (const auto& dir : searchDirs) {
    std::wstring pat = Utf8ToWide(dir + "\\*.ocd2");
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pat.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) continue;
    do {
      if (!foundOcd2 || CompareFileTime(&fd.ftLastWriteTime, &newest) > 0) {
        newest = fd.ftLastWriteTime;
        foundOcd2 = true;
      }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (foundOcd2) break;
  }
  if (foundOcd2) return std::wstring(s.dictDatePrefix) + FormatFileTimeDate(newest);
  return s.noOpenccFound;
}

const char* kLangCodes[] = {"s", "t", "tw", "hk", "jp", "seal"};
constexpr int kNumLangs = 6;

const TextEncoding kInEncValues[] = {
    TextEncoding::Auto, TextEncoding::Utf8, TextEncoding::Utf16Le, TextEncoding::Utf16Be,
    TextEncoding::Big5, TextEncoding::Gbk, TextEncoding::Gb18030,
    TextEncoding::ShiftJis, TextEncoding::EucJp, TextEncoding::Iso2022Jp};
constexpr int kNumInEncs = 10;

const TextEncoding kOutEncValues[] = {
    TextEncoding::Same, TextEncoding::Utf8, TextEncoding::Utf8, TextEncoding::Utf16Le,
    TextEncoding::Utf16Be, TextEncoding::Big5, TextEncoding::Gbk, TextEncoding::Gb18030,
    TextEncoding::ShiftJis};
const bool kOutEncBom[] = {false, false, true, true, true, false, false, false, false};
constexpr int kNumOutEncs = 9;

void ScanConfigs() {
  g_app->configs.clear();
  g_app->hasShareDir = false;
  g_app->hasJiebaDict = false;
  g_app->hasLegacyJiebaUtf8 = false;

  std::set<std::string> seenIds;
  for (const auto& dir : g_app->searchDirs) {
    DWORD attr = GetFileAttributesW(Utf8ToWide(dir).c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) {
      bool dirHasOcd2 = false;
      {
        WIN32_FIND_DATAW fdOcd{};
        HANDLE hOcd = FindFirstFileW(Utf8ToWide(dir + "\\*.ocd2").c_str(), &fdOcd);
        if (hOcd != INVALID_HANDLE_VALUE) {
          dirHasOcd2 = true;
          FindClose(hOcd);
        }
      }
      if (IsRegularFileUtf8(dir + "\\jieba_dict\\jieba_merged.ocd2")) {
        g_app->hasJiebaDict = true;
      } else if (IsRegularFileUtf8(dir + "\\jieba_dict\\jieba.dict.utf8") &&
                 IsRegularFileUtf8(dir + "\\jieba_dict\\hmm_model.utf8")) {
        g_app->hasJiebaDict = true;
        g_app->hasLegacyJiebaUtf8 = true;
      }
      if (dirHasOcd2) {
        std::wstring pat = Utf8ToWide(dir + "\\*.json");
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW(pat.c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
          g_app->hasShareDir = true;
          do {
            std::string fname = WideToUtf8(fd.cFileName);
            if (fname.size() > 5 && fname.compare(fname.size() - 5, 5, ".json") == 0) {
              std::string id = fname.substr(0, fname.size() - 5);
              if (seenIds.insert(id).second) {
                ConfigItem ci;
                ci.id = id;
                ci.fileOrBase = fname;
                ci.display = Utf8ToWide(id);
                ci.isVirtual = false;
                g_app->configs.push_back(std::move(ci));
              }
            }
          } while (FindNextFileW(h, &fd));
          FindClose(h);
        }
      }
    }
  }

  if (auto* ez = EmbeddedZip()) {
    for (auto& name : ez->ListNames()) {
      if (name.size()>5 && name.compare(name.size()-5,5,".json")==0) {
        std::string id=name.substr(0,name.size()-5);
        if (seenIds.insert(id).second) { ConfigItem ci; ci.id=id; ci.fileOrBase=name; ci.display=Utf8ToWide(id); ci.isVirtual=false; g_app->configs.push_back(std::move(ci)); }
      }
    }
    g_app->hasShareDir = true;
    if (ez->Exists("jieba_dict/jieba.dict.utf8")) g_app->hasJiebaDict = true;
  }
  if (g_app->hasJiebaDict) {
    const char* extraBase[] = {"t2s", "tw2s", "hk2s"};
    for (const char* base : extraBase) {
      std::string vid = std::string(base) + "_jieba";
      if (seenIds.count(base) && !seenIds.count(vid)) {
        seenIds.insert(vid);
        ConfigItem ci;
        ci.id = vid;
        ci.fileOrBase = std::string(base) + ".json";
        ci.display = L"* " + Utf8ToWide(vid);
        ci.isVirtual = true;
        g_app->configs.push_back(std::move(ci));
      }
    }
  }

  auto rankOf = [](const ConfigItem& c) -> int {
    if (c.id == "tw2sp_jieba") return 0;
    if (c.id == "s2twp_jieba") return 1;
    if (c.id == "tw2s") return 2;
    if (c.id == "s2tw") return 3;
    if (c.id == "tw2sp") return 4;
    if (c.id == "s2twp") return 5;
    if (c.id == "t2s") return 6;
    if (c.id == "s2t") return 7;
    if (c.isVirtual) return 90;
    return 50;
  };
  std::sort(g_app->configs.begin(), g_app->configs.end(), [&](const ConfigItem& a, const ConfigItem& b) {
    int ra = rankOf(a), rb = rankOf(b);
    if (ra != rb) return ra < rb;
    return a.id < b.id;
  });
}

int FindConfigIndex(const std::string& id) {
  for (size_t i = 0; i < g_app->configs.size(); ++i) {
    if (g_app->configs[i].id == id) return static_cast<int>(i);
  }
  return -1;
}

std::string CurrentConfigId() {
  int idx = static_cast<int>(SendMessageW(g_app->hCbConfig, CB_GETCURSEL, 0, 0));
  if (idx >= 0 && static_cast<size_t>(idx) < g_app->configs.size()) {
    return g_app->configs[idx].id;
  }
  return "s2t";
}

bool IsVirtualModeId(const std::string& id) {
  int idx = FindConfigIndex(id);
  return (idx >= 0 && g_app->configs[idx].isVirtual);
}

void UpdateMruButtons() {
  for (int i = 0; i < kMruCount; ++i) {
    if (!g_app->hBtnMru[i]) continue;
    if (static_cast<size_t>(i) < g_app->settings.mruModes.size()) {
      const std::string& id = g_app->settings.mruModes[i];
      bool exists = (FindConfigIndex(id) >= 0);
      std::wstring label = (IsVirtualModeId(id) ? L"* " : L"") + Utf8ToWide(id);
      SetWindowTextW(g_app->hBtnMru[i], label.c_str());
      EnableWindow(g_app->hBtnMru[i], exists ? TRUE : FALSE);
      ShowWindow(g_app->hBtnMru[i], SW_SHOW);
    } else {
      ShowWindow(g_app->hBtnMru[i], SW_HIDE);
    }
    InvalidateRect(g_app->hBtnMru[i], nullptr, TRUE);
  }
}

void RecordMruMode(const std::string& cfgId) {
  if (cfgId.empty()) return;
  g_app->settings.lastConfig = cfgId;
  auto& mru = g_app->settings.mruModes;
  if (!mru.empty() && mru[0] == cfgId) {
    UpdateMruButtons();
    return;
  }
  mru.erase(std::remove(mru.begin(), mru.end(), cfgId), mru.end());
  mru.insert(mru.begin(), cfgId);
  if (mru.size() > kMruCount) mru.resize(kMruCount);
  SaveGuiSettings(g_app->settings);
  UpdateMruButtons();
}

void LayoutControls(int w, int h);

bool CurrentModeUsesJieba() {
  if (!g_app || !g_app->hasJiebaDict) return false;
  if (g_app->settings.segOverride == SegOverride::ForceJieba) return true;
  if (g_app->settings.segOverride == SegOverride::ForceMmseg) return false;
  std::string id = CurrentConfigId();
  return (id.find("_jieba") != std::string::npos);
}

size_t FastTextInputBytesEstimate() {
  if (!g_app || !g_app->hEditInText) return 0;
  if (g_app->inBuf.active) return g_app->inBuf.utf8Bytes;
  GETTEXTLENGTHEX gtl{};
  gtl.flags = GTL_NUMCHARS;
  gtl.codepage = 1200;  // UTF-16LE
  LRESULT charLen = SendMessageW(g_app->hEditInText, EM_GETTEXTLENGTHEX, reinterpret_cast<WPARAM>(&gtl), 0);
  if (charLen == 0) return 0;
  if (charLen > 0 && charLen <= 1024 * 1024) {
    // Exact UTF-8 byte length for inputs <= 1M UTF-16 chars (fast, avoids Wine RichEdit GTL_NUMBYTES overestimate)
    std::wstring buf(static_cast<size_t>(charLen) + 1, L'\0');
    GETTEXTEX gt{};
    gt.cb = static_cast<DWORD>(buf.size() * sizeof(wchar_t));
    gt.flags = GT_DEFAULT;
    gt.codepage = 1200;
    LRESULT copied = SendMessageW(g_app->hEditInText, EM_GETTEXTEX,
                                  reinterpret_cast<WPARAM>(&gt),
                                  reinterpret_cast<LPARAM>(buf.data()));
    if (copied > 0) {
      int utf8Bytes = WideCharToMultiByte(CP_UTF8, 0, buf.data(), static_cast<int>(copied),
                                          nullptr, 0, nullptr, nullptr);
      if (utf8Bytes >= 0) return static_cast<size_t>(utf8Bytes);
    }
  }
  int wlen = GetWindowTextLengthW(g_app->hEditInText);
  return (wlen > 0) ? static_cast<size_t>(wlen) * 2 : 0;
}

void UpdateSegViewAvailability() {
  if (!g_app) return;
  size_t estBytes = FastTextInputBytesEstimate();
  if (g_app->hLblInText) {
    size_t nChars = 0;
    if (g_app->inBuf.active) {
      nChars = g_app->inBuf.fullText.size();
    } else {
      GETTEXTLENGTHEX gtl{};
      gtl.flags = GTL_NUMCHARS;
      gtl.codepage = 1200;
      LRESULT charLen = SendMessageW(g_app->hEditInText, EM_GETTEXTLENGTHEX, reinterpret_cast<WPARAM>(&gtl), 0);
      nChars = (charLen > 0) ? static_cast<size_t>(charLen) : 0;
    }
    std::wstring lbl = SStr().inTextTitle;
    if (g_app->settings.uiLang == UiLang::En) {
      lbl += L" \x2027 " + FormatBytesWithCommasW(nChars) + L" chars";
    } else {
      lbl += L" \x2027 " + FormatBytesWithCommasW(nChars) + L" \u5b57";
    }
    SetWindowTextW(g_app->hLblInText, lbl.c_str());
    InvalidateRect(g_app->hLblInText, nullptr, TRUE);
  }
  bool canLive = !g_app->inBuf.active && (estBytes <= kLiveConvertMaxChars);
  bool canDiff = !g_app->inBuf.active && (estBytes <= kDiffMaxBytes);
  bool canCand = !g_app->inBuf.active && (estBytes <= kCandMaxBytes);
  bool canSeg = !g_app->inBuf.active && CurrentModeUsesJieba() && (estBytes <= kSegViewMaxBytes);

  if (g_app->hChkLive) {
    EnableWindow(g_app->hChkLive, canLive ? TRUE : FALSE);
    if (!canLive && SendMessageW(g_app->hChkLive, BM_GETCHECK, 0, 0) == BST_CHECKED) {
      SendMessageW(g_app->hChkLive, BM_SETCHECK, BST_UNCHECKED, 0);
    }
  }
  if (g_app->hChkDiff) {
    EnableWindow(g_app->hChkDiff, canDiff ? TRUE : FALSE);
    if (!canDiff && SendMessageW(g_app->hChkDiff, BM_GETCHECK, 0, 0) == BST_CHECKED) {
      SendMessageW(g_app->hChkDiff, BM_SETCHECK, BST_UNCHECKED, 0);
    }
  }
  if (g_app->hChkCandidates) {
    EnableWindow(g_app->hChkCandidates, canCand ? TRUE : FALSE);
    if (!canCand && SendMessageW(g_app->hChkCandidates, BM_GETCHECK, 0, 0) == BST_CHECKED) {
      SendMessageW(g_app->hChkCandidates, BM_SETCHECK, BST_UNCHECKED, 0);
      g_app->outCandidates.clear();
    }
  }
  if (!g_app->hChkSegView) return;
  EnableWindow(g_app->hChkSegView, canSeg ? TRUE : FALSE);
  if (!canSeg) {
    bool wasChecked = (SendMessageW(g_app->hChkSegView, BM_GETCHECK, 0, 0) == BST_CHECKED);
    if (wasChecked) {
      SendMessageW(g_app->hChkSegView, BM_SETCHECK, BST_UNCHECKED, 0);
    }
    if (g_app->hEditSegView && IsWindowVisible(g_app->hEditSegView)) {
      ShowWindow(g_app->hEditSegView, SW_HIDE);
      if (g_app->hwnd) {
        RECT rc{};
        GetClientRect(g_app->hwnd, &rc);
        LayoutControls(rc.right, rc.bottom);
        RedrawWindow(g_app->hwnd, nullptr, nullptr,
                     RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
      }
    }
  }
}

void UpdateSealHint() {
  std::string id = CurrentConfigId();
  bool isSeal = (id.find("seal") != std::string::npos);
  ShowWindow(g_app->hLblSealHint, isSeal ? SW_SHOW : SW_HIDE);
}

bool HasConfigForPair(const std::string& src, const std::string& dst) {
  if (src == dst) return false;
  for (const auto& c : g_app->configs) {
    std::string core = c.id;
    if (core.size() > 6 && core.compare(core.size() - 6, 6, "_jieba") == 0) core.resize(core.size() - 6);
    size_t p2 = core.find('2');
    if (p2 == std::string::npos) continue;
    std::string cs = core.substr(0, p2);
    std::string cd = core.substr(p2 + 1);
    if (cd.size() > 1 && cd.back() == 'p' && cd != "jp") cd.pop_back();
    if (cs == src && cd == dst) return true;
  }
  return false;
}

void PopulateSourceCombo(int preferLangIdx) {
  const auto& s = SStr();
  g_app->srcLangIndices.clear();
  SendMessageW(g_app->hCbSrc, CB_RESETCONTENT, 0, 0);
  int selPos = 0;
  for (int i = 0; i < kNumLangs; ++i) {
    bool any = false;
    for (int j = 0; j < kNumLangs; ++j) {
      if (HasConfigForPair(kLangCodes[i], kLangCodes[j])) { any = true; break; }
    }
    if (any || g_app->configs.empty()) {
      if (i == preferLangIdx) selPos = static_cast<int>(g_app->srcLangIndices.size());
      g_app->srcLangIndices.push_back(i);
      SendMessageW(g_app->hCbSrc, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s.langNames[i]));
    }
  }
  if (!g_app->srcLangIndices.empty()) {
    SendMessageW(g_app->hCbSrc, CB_SETCURSEL, selPos, 0);
  }
}

void PopulateTargetCombo(int srcLangIdx, int preferDstIdx) {
  const auto& s = SStr();
  g_app->dstLangIndices.clear();
  SendMessageW(g_app->hCbDst, CB_RESETCONTENT, 0, 0);
  int selPos = 0;
  if (srcLangIdx >= 0 && srcLangIdx < kNumLangs) {
    for (int j = 0; j < kNumLangs; ++j) {
      if (HasConfigForPair(kLangCodes[srcLangIdx], kLangCodes[j])) {
        if (j == preferDstIdx) selPos = static_cast<int>(g_app->dstLangIndices.size());
        g_app->dstLangIndices.push_back(j);
        SendMessageW(g_app->hCbDst, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s.langNames[j]));
      }
    }
  }
  if (!g_app->dstLangIndices.empty()) {
    SendMessageW(g_app->hCbDst, CB_SETCURSEL, selPos, 0);
  }
}

int CurrentSrcLangIdx() {
  int pos = static_cast<int>(SendMessageW(g_app->hCbSrc, CB_GETCURSEL, 0, 0));
  if (pos >= 0 && static_cast<size_t>(pos) < g_app->srcLangIndices.size()) {
    return g_app->srcLangIndices[pos];
  }
  return 0;
}

int CurrentDstLangIdx() {
  int pos = static_cast<int>(SendMessageW(g_app->hCbDst, CB_GETCURSEL, 0, 0));
  if (pos >= 0 && static_cast<size_t>(pos) < g_app->dstLangIndices.size()) {
    return g_app->dstLangIndices[pos];
  }
  return 0;
}

void SelectConfigFromSelectors() {
  if (g_app->syncingMode) return;
  g_app->syncingMode = true;

  int si = CurrentSrcLangIdx();
  int oldDi = CurrentDstLangIdx();
  PopulateTargetCombo(si, oldDi);
  int di = CurrentDstLangIdx();
  bool phrases = (SendMessageW(g_app->hChkPhrases, BM_GETCHECK, 0, 0) == BST_CHECKED);
  bool jieba = (SendMessageW(g_app->hChkJieba, BM_GETCHECK, 0, 0) == BST_CHECKED) && g_app->hasJiebaDict;

  std::string s = kLangCodes[std::clamp(si, 0, kNumLangs - 1)];
  std::string d = kLangCodes[std::clamp(di, 0, kNumLangs - 1)];
  std::vector<std::string> candidates;
  std::string pStr = phrases ? "p" : "";
  std::string jStr = jieba ? "_jieba" : "";

  candidates.push_back(s + "2" + d + pStr + jStr);
  if (phrases) candidates.push_back(s + "2" + d + jStr);
  if (jieba) candidates.push_back(s + "2" + d + pStr);
  candidates.push_back(s + "2" + d);

  int hit = -1;
  for (const auto& cand : candidates) {
    hit = FindConfigIndex(cand);
    if (hit >= 0) break;
  }
  if (hit >= 0) SendMessageW(g_app->hCbConfig, CB_SETCURSEL, hit, 0);
  UpdateSealHint();
  UpdateSegViewAvailability();
  UpdateMruButtons();
  g_app->syncingMode = false;
}

void SyncSelectorsFromConfig() {
  if (g_app->syncingMode) return;
  g_app->syncingMode = true;

  std::string id = CurrentConfigId();
  bool hasJieba = false;
  std::string core = id;
  if (core.size() > 6 && core.compare(core.size() - 6, 6, "_jieba") == 0) {
    hasJieba = true;
    core.resize(core.size() - 6);
  }
  size_t pos2 = core.find('2');
  if (pos2 != std::string::npos) {
    std::string src = core.substr(0, pos2);
    std::string dst = core.substr(pos2 + 1);
    bool hasP = false;
    if (dst.size() > 1 && dst.back() == 'p' && dst != "jp") {
      hasP = true;
      dst.pop_back();
    }
    int si = 0, di = 0;
    for (int i = 0; i < kNumLangs; ++i) {
      if (src == kLangCodes[i]) si = i;
      if (dst == kLangCodes[i]) di = i;
    }
    PopulateSourceCombo(si);
    PopulateTargetCombo(si, di);
    SendMessageW(g_app->hChkPhrases, BM_SETCHECK, hasP ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g_app->hChkJieba, BM_SETCHECK, hasJieba ? BST_CHECKED : BST_UNCHECKED, 0);
  }
  UpdateSealHint();
  UpdateSegViewAvailability();
  UpdateMruButtons();
  g_app->syncingMode = false;
}

std::string MakeUniqueOutPath(const std::string& inPath, const std::string& cfgId) {
  size_t slash = inPath.find_last_of("\\/");
  size_t fileStart = (slash == std::string::npos) ? 0 : (slash + 1);
  std::string dir = inPath.substr(0, fileStart);
  std::string file = inPath.substr(fileStart);
  size_t dot = file.find_last_of('.');
  std::string stem = (dot == std::string::npos || dot == 0) ? file : file.substr(0, dot);
  std::string ext = (dot == std::string::npos || dot == 0) ? "" : file.substr(dot);
  std::string base = dir + stem + "_" + cfgId;
  std::string candidate = base + ext;
  int n = 1;
  while (IsRegularFileUtf8(candidate)) {
    candidate = base + "_" + std::to_string(n++) + ext;
  }
  return candidate;
}

std::wstring ReadRichEditWide(HWND hEdit, bool useCrlf) {
  if (!hEdit) return L"";
  GETTEXTLENGTHEX gtl{};
  gtl.flags = GTL_NUMCHARS | (useCrlf ? GTL_USECRLF : GTL_DEFAULT);
  gtl.codepage = 1200;
  LRESULT len = SendMessageW(hEdit, EM_GETTEXTLENGTHEX, reinterpret_cast<WPARAM>(&gtl), 0);
  if (len <= 0) return L"";
  std::wstring w(static_cast<size_t>(len) + 2, L'\0');
  GETTEXTEX gt{};
  gt.cb = static_cast<DWORD>(w.size() * sizeof(wchar_t));
  gt.flags = useCrlf ? GT_USECRLF : GT_DEFAULT;
  gt.codepage = 1200;
  LRESULT got = SendMessageW(hEdit, EM_GETTEXTEX, reinterpret_cast<WPARAM>(&gt),
                             reinterpret_cast<LPARAM>(w.data()));
  if (got <= 0) return L"";
  w.resize(static_cast<size_t>(got));
  if (!useCrlf) {
    for (wchar_t& ch : w) {
      if (ch == L'\r') ch = L'\n';
    }
  }
  return w;
}

std::string ReadRichEditUtf8(HWND hEdit) {
  if (!hEdit) return "";
  std::wstring w = ReadRichEditWide(hEdit, false);
  if (w.empty()) return "";
  return WideToUtf8(w);
}

const wchar_t* DefaultFontLabel() {
  if (!g_app) return L"預設字型";
  switch (g_app->settings.uiLang) {
    case UiLang::ZhCn: return L"默认字体";
    case UiLang::En: return L"Default Font";
    default: return L"預設字型";
  }
}

static int CALLBACK EnumFontNameProc(const LOGFONTW* lf, const TEXTMETRICW* /*tm*/,
                                     DWORD /*fontType*/, LPARAM lp) {
  auto* outSet = reinterpret_cast<std::set<std::wstring>*>(lp);
  if (!lf || !outSet || lf->lfFaceName[0] == L'\0' || lf->lfFaceName[0] == L'@') return 1;
  outSet->insert(lf->lfFaceName);
  return 1;
}

static bool IsSealFontName(const std::wstring& name) {
  std::wstring lower = name;
  for (wchar_t& ch : lower) {
    if (ch >= L'A' && ch <= L'Z') ch = static_cast<wchar_t>(ch - L'A' + L'a');
  }
  return lower.find(L"seal") != std::wstring::npos || name.find(L"篆") != std::wstring::npos;
}

std::vector<std::wstring> EnumChineseAndSealFonts(HWND hOwner) {
  std::set<std::wstring> names;
  HDC hdc = GetDC(hOwner);
  if (hdc) {
    LOGFONTW lf{};
    lf.lfCharSet = CHINESEBIG5_CHARSET;
    EnumFontFamiliesExW(hdc, &lf, EnumFontNameProc, reinterpret_cast<LPARAM>(&names), 0);
    lf.lfCharSet = GB2312_CHARSET;
    EnumFontFamiliesExW(hdc, &lf, EnumFontNameProc, reinterpret_cast<LPARAM>(&names), 0);
    std::set<std::wstring> allNames;
    lf.lfCharSet = DEFAULT_CHARSET;
    EnumFontFamiliesExW(hdc, &lf, EnumFontNameProc, reinterpret_cast<LPARAM>(&allNames), 0);
    for (const auto& nm : allNames) {
      if (IsSealFontName(nm)) names.insert(nm);
    }
    ReleaseDC(hOwner, hdc);
  }
  return std::vector<std::wstring>(names.begin(), names.end());
}

const wchar_t* DefaultFontSizeLabel() {
  if (!g_app) return L"預設";
  switch (g_app->settings.uiLang) {
    case UiLang::ZhCn: return L"默认";
    case UiLang::En: return L"Default";
    default: return L"預設";
  }
}

void ApplyOutputFont(HWND hEdit, bool applyAll) {
  if (!hEdit || !g_app) return;
  std::wstring face = Utf8ToWide(g_app->settings.outFont);
  if (face.empty()) {
    face = L"Microsoft JhengHei UI";
  }
  const int pt = 11 + g_app->settings.outFontSizeDelta;
  CHARFORMAT2W cf{};
  cf.cbSize = sizeof(cf);
  cf.dwMask = CFM_FACE | CFM_SIZE;
  cf.yHeight = pt * 20;  // twips (1 pt = 20 twips)
  wcsncpy(cf.szFaceName, face.c_str(), LF_FACESIZE - 1);
  cf.szFaceName[LF_FACESIZE - 1] = L'\0';
  SendMessageW(hEdit, EM_SETCHARFORMAT, SCF_DEFAULT, reinterpret_cast<LPARAM>(&cf));
  if (applyAll) {
    SendMessageW(hEdit, EM_SETCHARFORMAT, SCF_ALL, reinterpret_cast<LPARAM>(&cf));
    InvalidateRect(hEdit, nullptr, TRUE);
  }
}

bool IsSealCodepoint(uint32_t cp) {
  return cp >= 0x3D000 && cp <= 0x3FC3F;
}

bool ContainsSealPlane3(std::wstring_view w) {
  const size_t n = w.size();
  for (size_t i = 0; i + 1 < n; ++i) {
    uint32_t hi = static_cast<uint32_t>(w[i]);
    if (hi >= 0xD800 && hi <= 0xDBFF) {
      uint32_t lo = static_cast<uint32_t>(w[i + 1]);
      if (lo >= 0xDC00 && lo <= 0xDFFF) {
        uint32_t cp = 0x10000u + ((hi - 0xD800u) << 10) + (lo - 0xDC00u);
        if (IsSealCodepoint(cp)) return true;
        ++i;
      }
    }
  }
  return false;
}

std::wstring ResolveSealFontName() {
  if (g_app && !g_app->settings.outFont.empty()) {
    return Utf8ToWide(g_app->settings.outFont);
  }
  if (g_app) {
    for (const auto& f : g_app->outFontList) {
      if (_wcsicmp(f.c_str(), L"Sealie") == 0) return f;
    }
    for (const auto& f : g_app->outFontList) {
      if (IsSealFontName(f)) return f;
    }
  }
  return L"Sealie";
}

void ReleaseSealRenderTarget() {
  if (!g_app) return;
  if (g_app->sealBrush) { g_app->sealBrush->Release(); g_app->sealBrush = nullptr; }
  if (g_app->sealRt) { g_app->sealRt->Release(); g_app->sealRt = nullptr; }
}

void ReleaseSealD2DResources() {
  if (!g_app) return;
  if (g_app->sealLayout) { g_app->sealLayout->Release(); g_app->sealLayout = nullptr; }
  if (g_app->sealBaseFmt) { g_app->sealBaseFmt->Release(); g_app->sealBaseFmt = nullptr; }
  ReleaseSealRenderTarget();
  if (g_app->dwFactory) { g_app->dwFactory->Release(); g_app->dwFactory = nullptr; }
  if (g_app->d2dFactory) { g_app->d2dFactory->Release(); g_app->d2dFactory = nullptr; }
}

bool EnsureSealDWriteFactories() {
  if (!g_app) return false;
  if (!g_app->d2dFactory) {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &g_app->d2dFactory))) {
      g_app->d2dFactory = nullptr;
      return false;
    }
  }
  if (!g_app->dwFactory) {
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(&g_app->dwFactory)))) {
      g_app->dwFactory = nullptr;
      return false;
    }
  }
  if (!g_app->sealBaseFmt) {
    float fontPx = 15.0f * (static_cast<float>(g_app->dpi) / 96.0f);
    if (FAILED(g_app->dwFactory->CreateTextFormat(
            L"Microsoft JhengHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, fontPx,
            L"zh-TW", &g_app->sealBaseFmt))) {
      g_app->sealBaseFmt = nullptr;
      return false;
    }
    g_app->sealBaseFmt->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
  }
  return true;
}

size_t EstimateVisibleSealUnits() {
  if (!g_app || !g_app->hSealView) return 20;
  RECT rc{};
  GetClientRect(g_app->hSealView, &rc);
  int viewH = std::max(1, static_cast<int>(rc.bottom - rc.top));
  float dpiScale = static_cast<float>(g_app->dpi) / 96.0f;
  float px = (15.0f + static_cast<float>(g_app->settings.outFontSizeDelta) * (96.0f / 72.0f)) * dpiScale;
  int lineH = std::max(14, static_cast<int>(std::ceil(px * 1.45f)));
  return std::max<size_t>(4, static_cast<size_t>(viewH / lineH));
}

void UpdateSealScrollBar() {
  if (!g_app || !g_app->hSealView) return;
  if (g_app->outBuf.active) {
    SCROLLINFO si{};
    si.cbSize = sizeof(si);
    si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
    si.nMin = 0;
    size_t maxIdx = g_app->outBuf.units.empty() ? 0 : (g_app->outBuf.units.size() - 1);
    if (maxIdx > static_cast<size_t>(INT_MAX)) maxIdx = static_cast<size_t>(INT_MAX);
    si.nMax = static_cast<int>(maxIdx);
    size_t page = EstimateVisibleSealUnits();
    si.nPage = static_cast<UINT>(std::min<size_t>(page, static_cast<size_t>(INT_MAX)));
    size_t pos = std::min(g_app->outBuf.topUnit, maxIdx);
    si.nPos = static_cast<int>(pos);
    SetScrollInfo(g_app->hSealView, SB_VERT, &si, TRUE);
    return;
  }
  RECT rc{};
  GetClientRect(g_app->hSealView, &rc);
  int viewH = std::max(1, static_cast<int>(rc.bottom - rc.top));
  int maxScroll = std::max(0, g_app->sealContentH - viewH);
  g_app->sealScrollY = std::clamp(g_app->sealScrollY, 0, maxScroll);
  SCROLLINFO si{};
  si.cbSize = sizeof(si);
  si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
  si.nMin = 0;
  si.nMax = std::max(0, g_app->sealContentH - 1);
  si.nPage = static_cast<UINT>(viewH);
  si.nPos = g_app->sealScrollY;
  SetScrollInfo(g_app->hSealView, SB_VERT, &si, TRUE);
}

void RebuildSealLayout() {
  if (!g_app || !g_app->hSealView) return;
  if (g_app->sealLayout) { g_app->sealLayout->Release(); g_app->sealLayout = nullptr; }
  g_app->sealContentH = 0;
  if (g_app->sealViewText.empty() || !EnsureSealDWriteFactories()) {
    UpdateSealScrollBar();
    return;
  }
  RECT rc{};
  GetClientRect(g_app->hSealView, &rc);
  float pad = static_cast<float>(S(6));
  float maxW = std::max(40.0f, static_cast<float>(rc.right - rc.left) - pad * 2.0f);
  float maxH = 100000.0f;
  HRESULT hr = g_app->dwFactory->CreateTextLayout(
      g_app->sealViewText.c_str(), static_cast<UINT32>(g_app->sealViewText.size()),
      g_app->sealBaseFmt, maxW, maxH, &g_app->sealLayout);
  if (FAILED(hr) || !g_app->sealLayout) {
    g_app->sealLayout = nullptr;
    UpdateSealScrollBar();
    return;
  }

  // Apply right-pane font size delta (+0/+2/+4/+6 pt) uniformly across layout
  float fontPx = (15.0f + static_cast<float>(g_app->settings.outFontSizeDelta) * (96.0f / 72.0f)) *
                 (static_cast<float>(g_app->dpi) / 96.0f);
  DWRITE_TEXT_RANGE allRng{0, static_cast<UINT32>(g_app->sealViewText.size())};
  g_app->sealLayout->SetFontSize(fontPx, allRng);

  std::wstring sealFont = ResolveSealFontName();
  const auto& t = g_app->sealViewText;
  const size_t n = t.size();
  size_t runStart = std::wstring::npos;
  size_t i = 0;
  while (i < n) {
    bool isSeal = false;
    size_t step = 1;
    uint32_t hi = static_cast<uint32_t>(t[i]);
    if (hi >= 0xD800 && hi <= 0xDBFF && i + 1 < n) {
      uint32_t lo = static_cast<uint32_t>(t[i + 1]);
      if (lo >= 0xDC00 && lo <= 0xDFFF) {
        uint32_t cp = 0x10000u + ((hi - 0xD800u) << 10) + (lo - 0xDC00u);
        isSeal = IsSealCodepoint(cp);
        step = 2;
      }
    }
    if (isSeal) {
      if (runStart == std::wstring::npos) runStart = i;
    } else if (runStart != std::wstring::npos) {
      DWRITE_TEXT_RANGE rng{static_cast<UINT32>(runStart), static_cast<UINT32>(i - runStart)};
      g_app->sealLayout->SetFontFamilyName(sealFont.c_str(), rng);
      runStart = std::wstring::npos;
    }
    i += step;
  }
  if (runStart != std::wstring::npos) {
    DWRITE_TEXT_RANGE rng{static_cast<UINT32>(runStart), static_cast<UINT32>(n - runStart)};
    g_app->sealLayout->SetFontFamilyName(sealFont.c_str(), rng);
  }

  DWRITE_TEXT_METRICS metrics{};
  if (SUCCEEDED(g_app->sealLayout->GetMetrics(&metrics))) {
    g_app->sealContentH = static_cast<int>(std::ceil(metrics.height + pad * 2.0f));
  }
  UpdateSealScrollBar();
}

void LoadSealVirtualSlice(size_t newTopUnit) {
  if (!g_app || !g_app->outBuf.active) return;
  size_t vis = EstimateVisibleSealUnits();
  size_t maxTop = g_app->outBuf.MaxTopUnit(vis);
  if (newTopUnit > maxTop) newTopUnit = maxTop;
  const bool atBottom = (newTopUnit >= maxTop);
  g_app->sealViewText = g_app->outBuf.GetSliceAt(newTopUnit);
  RebuildSealLayout();
  if (g_app->hSealView) {
    RECT rc{};
    GetClientRect(g_app->hSealView, &rc);
    int viewH = std::max(1, static_cast<int>(rc.bottom - rc.top));
    int maxScroll = std::max(0, g_app->sealContentH - viewH);
    g_app->sealScrollY = atBottom ? maxScroll : 0;
    UpdateSealScrollBar();
    InvalidateRect(g_app->hSealView, nullptr, FALSE);
  }
}

void SetSealViewText(std::wstring_view text) {
  if (!g_app) return;
  if (g_app->outBuf.active) {
    LoadSealVirtualSlice(0);
    return;
  }
  g_app->sealViewText.assign(text);
  g_app->sealScrollY = 0;
  RebuildSealLayout();
  if (g_app->hSealView) InvalidateRect(g_app->hSealView, nullptr, FALSE);
}

void CopyTextToClipboard(const std::wstring& text);

LRESULT CALLBACK SealViewProc(HWND hWnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_ERASEBKGND:
      return 1;
    case WM_LBUTTONDOWN:
      SetFocus(hWnd);
      return 0;
    case WM_SIZE:
      if (g_app && g_app->sealRt) {
        RECT rc{};
        GetClientRect(hWnd, &rc);
        D2D1_SIZE_U sz = D2D1::SizeU(std::max<LONG>(1, rc.right - rc.left),
                                     std::max<LONG>(1, rc.bottom - rc.top));
        g_app->sealRt->Resize(sz);
      }
      RebuildSealLayout();
      InvalidateRect(hWnd, nullptr, FALSE);
      return 0;
    case WM_VSCROLL: {
      if (!g_app) return 0;
      if (g_app->outBuf.active) {
        size_t vis = EstimateVisibleSealUnits();
        size_t maxTop = g_app->outBuf.MaxTopUnit(vis);
        size_t cur = g_app->outBuf.topUnit;
        size_t pageStep = vis;
        if (!g_app->outBuf.units.empty()) {
          size_t idx = std::min(cur, g_app->outBuf.units.size() - 1);
          size_t uStart = g_app->outBuf.units[idx];
          size_t uEnd = (idx + 1 < g_app->outBuf.units.size()) ? g_app->outBuf.units[idx + 1] : g_app->outBuf.fullText.size();
          size_t uLen = (uEnd > uStart) ? (uEnd - uStart) : 0;
          if (uLen > 256) pageStep = 1;
          else if (uLen > 120) pageStep = std::max<size_t>(1, vis / 4);
          else if (uLen > 60) pageStep = std::max<size_t>(2, vis / 2);
        }
        size_t next = cur;
        switch (LOWORD(wp)) {
          case SB_LINEUP: next = (cur > 3) ? (cur - 3) : 0; break;
          case SB_LINEDOWN: next = std::min(maxTop, cur + 3); break;
          case SB_PAGEUP: next = (cur > pageStep) ? (cur - pageStep) : 0; break;
          case SB_PAGEDOWN: next = std::min(maxTop, cur + pageStep); break;
          case SB_TOP: next = 0; break;
          case SB_BOTTOM: next = maxTop; break;
          case SB_THUMBTRACK:
          case SB_THUMBPOSITION: {
            SCROLLINFO si{};
            si.cbSize = sizeof(si);
            si.fMask = SIF_TRACKPOS;
            if (GetScrollInfo(hWnd, SB_VERT, &si)) {
              next = std::min<size_t>(maxTop, static_cast<size_t>(std::max(0, si.nTrackPos)));
            }
            break;
          }
          default: break;
        }
        LoadSealVirtualSlice(next);
        return 0;
      }
      RECT rc{};
      GetClientRect(hWnd, &rc);
      int viewH = std::max(1, static_cast<int>(rc.bottom - rc.top));
      int maxScroll = std::max(0, g_app->sealContentH - viewH);
      int lineStep = S(24);
      int pageStep = std::max(lineStep, viewH - lineStep);
      int y = g_app->sealScrollY;
      switch (LOWORD(wp)) {
        case SB_LINEUP: y -= lineStep; break;
        case SB_LINEDOWN: y += lineStep; break;
        case SB_PAGEUP: y -= pageStep; break;
        case SB_PAGEDOWN: y += pageStep; break;
        case SB_TOP: y = 0; break;
        case SB_BOTTOM: y = maxScroll; break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: {
          SCROLLINFO si{};
          si.cbSize = sizeof(si);
          si.fMask = SIF_TRACKPOS;
          if (GetScrollInfo(hWnd, SB_VERT, &si)) y = si.nTrackPos;
          break;
        }
        default: break;
      }
      g_app->sealScrollY = std::clamp(y, 0, maxScroll);
      UpdateSealScrollBar();
      InvalidateRect(hWnd, nullptr, FALSE);
      return 0;
    }
    case WM_MOUSEWHEEL: {
      if (!g_app) return 0;
      int delta = GET_WHEEL_DELTA_WPARAM(wp);
      if (g_app->outBuf.active) {
        int lines = -(delta / WHEEL_DELTA) * 3;
        if (lines != 0) {
          size_t maxTop = g_app->outBuf.MaxTopUnit(EstimateVisibleSealUnits());
          long long next = static_cast<long long>(g_app->outBuf.topUnit) + lines;
          if (next < 0) next = 0;
          if (next > static_cast<long long>(maxTop)) next = static_cast<long long>(maxTop);
          LoadSealVirtualSlice(static_cast<size_t>(next));
        }
        return 0;
      }
      int step = -(delta / WHEEL_DELTA) * S(64);
      RECT rc{};
      GetClientRect(hWnd, &rc);
      int viewH = std::max(1, static_cast<int>(rc.bottom - rc.top));
      int maxScroll = std::max(0, g_app->sealContentH - viewH);
      g_app->sealScrollY = std::clamp(g_app->sealScrollY + step, 0, maxScroll);
      UpdateSealScrollBar();
      InvalidateRect(hWnd, nullptr, FALSE);
      return 0;
    }
    case WM_KEYDOWN: {
      if (!g_app) return 0;
      bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
      if (ctrl && (wp == 'C' || wp == 'A')) {
        std::wstring full = g_app->outBuf.active ? g_app->outBuf.fullText : g_app->sealViewText;
        if (!full.empty()) CopyTextToClipboard(full);
        return 0;
      }
      if (wp == VK_PRIOR) SendMessageW(hWnd, WM_VSCROLL, SB_PAGEUP, 0);
      else if (wp == VK_NEXT) SendMessageW(hWnd, WM_VSCROLL, SB_PAGEDOWN, 0);
      else if (ctrl && wp == VK_HOME) SendMessageW(hWnd, WM_VSCROLL, SB_TOP, 0);
      else if (ctrl && wp == VK_END) SendMessageW(hWnd, WM_VSCROLL, SB_BOTTOM, 0);
      return 0;
    }
    case WM_PAINT: {
      PAINTSTRUCT ps{};
      HDC hdc = BeginPaint(hWnd, &ps);
      RECT rc{};
      GetClientRect(hWnd, &rc);
      const auto& th = CurTheme();
      bool rendered = false;
      if (g_app && EnsureSealDWriteFactories()) {
        if (!g_app->sealRt) {
          D2D1_SIZE_U sz = D2D1::SizeU(std::max<LONG>(1, rc.right - rc.left),
                                       std::max<LONG>(1, rc.bottom - rc.top));
          D2D1_RENDER_TARGET_PROPERTIES rtp = D2D1::RenderTargetProperties();
          rtp.dpiX = 96.0f;
          rtp.dpiY = 96.0f;
          if (SUCCEEDED(g_app->d2dFactory->CreateHwndRenderTarget(
                  rtp, D2D1::HwndRenderTargetProperties(hWnd, sz), &g_app->sealRt))) {
            D2D1_COLOR_F fg = D2D1::ColorF(GetRValue(th.text) / 255.0f,
                                           GetGValue(th.text) / 255.0f,
                                           GetBValue(th.text) / 255.0f, 1.0f);
            g_app->sealRt->CreateSolidColorBrush(fg, &g_app->sealBrush);
          }
        }
        if (g_app->sealRt && g_app->sealBrush) {
          g_app->sealRt->BeginDraw();
          D2D1_COLOR_F bg = D2D1::ColorF(GetRValue(th.panel) / 255.0f,
                                         GetGValue(th.panel) / 255.0f,
                                         GetBValue(th.panel) / 255.0f, 1.0f);
          g_app->sealRt->Clear(bg);
          if (g_app->sealLayout) {
            float pad = static_cast<float>(S(6));
            g_app->sealRt->DrawTextLayout(
                D2D1::Point2F(pad, pad - static_cast<float>(g_app->sealScrollY)),
                g_app->sealLayout, g_app->sealBrush, D2D1_DRAW_TEXT_OPTIONS_NONE);
          }
          HRESULT hr = g_app->sealRt->EndDraw();
          if (hr == D2DERR_RECREATE_TARGET) {
            ReleaseSealRenderTarget();
          } else {
            rendered = true;
          }
        }
      }
      if (!rendered) {
        HBRUSH br = CreateSolidBrush(th.panel);
        FillRect(hdc, &rc, br);
        DeleteObject(br);
        if (g_app && !g_app->sealViewText.empty()) {
          SetBkMode(hdc, TRANSPARENT);
          SetTextColor(hdc, th.text);
          HFONT hf = g_app->fontUi ? g_app->fontUi : reinterpret_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
          HGDIOBJ old = SelectObject(hdc, hf);
          RECT tr = rc;
          InflateRect(&tr, -S(6), -S(6));
          tr.top -= g_app->sealScrollY;
          DrawTextW(hdc, g_app->sealViewText.c_str(), static_cast<int>(g_app->sealViewText.size()),
                    &tr, DT_WORDBREAK | DT_NOPREFIX);
          SelectObject(hdc, old);
        }
      }
      EndPaint(hWnd, &ps);
      return 0;
    }
    default:
      break;
  }
  return DefWindowProcW(hWnd, msg, wp, lp);
}

void InitRichEditDefaults(HWND hEdit) {
  if (!hEdit) return;
  const auto& th = CurTheme();
  CHARFORMAT2W cf{};
  cf.cbSize = sizeof(cf);
  cf.dwMask = CFM_COLOR | CFM_BACKCOLOR | CFM_BOLD | CFM_UNDERLINE;
  cf.crTextColor = th.text;
  cf.crBackColor = th.panel;
  cf.dwEffects = 0;
  SendMessageW(hEdit, EM_SETCHARFORMAT, SCF_DEFAULT, reinterpret_cast<LPARAM>(&cf));
  if (g_app && hEdit == g_app->hEditOutText &&
      (!g_app->settings.outFont.empty() || g_app->settings.outFontSizeDelta != 0)) {
    ApplyOutputFont(hEdit, false);
  }
}

void SetRichEditPlainText(HWND hEdit, const std::wstring& text, bool disableUndo = false) {
  if (!hEdit) return;
  bool clearStyle = false;
  if (g_app) {
    if (hEdit == g_app->hEditInText && g_app->inHasDiffStyle) {
      clearStyle = true;
      g_app->inHasDiffStyle = false;
    } else if (hEdit == g_app->hEditOutText && g_app->outHasStyle) {
      clearStyle = true;
      g_app->outHasStyle = false;
    }
  }
  const bool vis = IsWindowVisible(hEdit) != FALSE;
  if (vis) SendMessageW(hEdit, WM_SETREDRAW, FALSE, 0);
  SendMessageW(hEdit, EM_SETUNDOLIMIT, 0, 0);
  SETTEXTEX st{};
  st.flags = ST_DEFAULT;
  st.codepage = 1200;
  SendMessageW(hEdit, EM_SETTEXTEX, reinterpret_cast<WPARAM>(&st),
               reinterpret_cast<LPARAM>(text.c_str()));
  if (clearStyle) {
    const auto& th = CurTheme();
    CHARFORMAT2W cf{};
    cf.cbSize = sizeof(cf);
    cf.dwMask = CFM_COLOR | CFM_BACKCOLOR | CFM_BOLD | CFM_UNDERLINE;
    cf.crTextColor = th.text;
    cf.crBackColor = th.panel;
    cf.dwEffects = 0;
    SendMessageW(hEdit, EM_SETCHARFORMAT, SCF_ALL, reinterpret_cast<LPARAM>(&cf));
  }
  if (!disableUndo) {
    SendMessageW(hEdit, EM_SETUNDOLIMIT, 100, 0);
  }
  if (vis) {
    SendMessageW(hEdit, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(hEdit, nullptr, TRUE);
  }
}

void ApplyCharRangeColor(HWND hEdit, LONG s, LONG e, COLORREF fg, COLORREF bg, bool bold) {
  CHARRANGE cr{s, e};
  SendMessageW(hEdit, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&cr));
  CHARFORMAT2W cf{};
  cf.cbSize = sizeof(cf);
  cf.dwMask = CFM_COLOR | CFM_BACKCOLOR | CFM_BOLD;
  cf.crTextColor = fg;
  cf.crBackColor = bg;
  cf.dwEffects = bold ? CFE_BOLD : 0;
  SendMessageW(hEdit, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&cf));
}

void ClearRichEditFormatting(HWND hEdit) {
  if (!hEdit) return;
  const auto& th = CurTheme();
  SendMessageW(hEdit, WM_SETREDRAW, FALSE, 0);
  CHARFORMAT2W cf{};
  cf.cbSize = sizeof(cf);
  cf.dwMask = CFM_COLOR | CFM_BACKCOLOR | CFM_BOLD | CFM_UNDERLINE;
  cf.crTextColor = th.text;
  cf.crBackColor = th.panel;
  cf.dwEffects = 0;
  SendMessageW(hEdit, EM_SETCHARFORMAT, SCF_ALL, reinterpret_cast<LPARAM>(&cf));
  SendMessageW(hEdit, WM_SETREDRAW, TRUE, 0);
  InvalidateRect(hEdit, nullptr, TRUE);
}

void HighlightDiff(HWND hIn, HWND hOut, const std::wstring& a, const std::wstring& b) {
  if (a.size() > kDiffMaxChars || b.size() > kDiffMaxChars) return;
  const auto& th = CurTheme();
  const bool prevUpd = g_app ? g_app->updatingTextOut : false;
  if (g_app) g_app->updatingTextOut = true;

  SendMessageW(hIn, WM_SETREDRAW, FALSE, 0);
  SendMessageW(hOut, WM_SETREDRAW, FALSE, 0);

  if (g_app && (g_app->inHasDiffStyle || g_app->outHasStyle)) {
    CHARFORMAT2W base{};
    base.cbSize = sizeof(base);
    base.dwMask = CFM_COLOR | CFM_BACKCOLOR | CFM_BOLD | CFM_UNDERLINE;
    base.crTextColor = th.text;
    base.crBackColor = th.panel;
    base.dwEffects = 0;
    if (g_app->inHasDiffStyle) {
      SendMessageW(hIn, EM_SETCHARFORMAT, SCF_ALL, reinterpret_cast<LPARAM>(&base));
    }
    if (g_app->outHasStyle) {
      SendMessageW(hOut, EM_SETCHARFORMAT, SCF_ALL, reinterpret_cast<LPARAM>(&base));
    }
  }

  CHARRANGE savedIn{};
  SendMessageW(hIn, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&savedIn));

  size_t ia = 0, ib = 0;
  while (ia < a.size() || ib < b.size()) {
    size_t ea = ia, eb = ib;
    while (ea < a.size() && a[ea] != L'\n' && a[ea] != L'\r') ++ea;
    while (eb < b.size() && b[eb] != L'\n' && b[eb] != L'\r') ++eb;

    size_t la = ea - ia, lb = eb - ib;
    if (la == lb && wmemcmp(a.data() + ia, b.data() + ib, la) == 0) {
      // identical
    } else {
      size_t pre = 0;
      while (pre < la && pre < lb && a[ia + pre] == b[ib + pre]) ++pre;
      size_t suf = 0;
      while (suf < (la - pre) && suf < (lb - pre) &&
             a[ea - 1 - suf] == b[eb - 1 - suf]) {
        ++suf;
      }
      size_t n = la - pre - suf;
      size_t m = lb - pre - suf;
      size_t baseA = ia + pre;
      size_t baseB = ib + pre;
      if (n == 0 || m == 0) {
        if (n > 0) {
          ApplyCharRangeColor(hIn, static_cast<LONG>(baseA), static_cast<LONG>(baseA + n),
                              th.diffDelFg, th.diffDelBg, true);
        }
        if (m > 0) {
          ApplyCharRangeColor(hOut, static_cast<LONG>(baseB), static_cast<LONG>(baseB + m),
                              th.diffInsFg, th.diffInsBg, true);
        }
      } else if (n * m <= 250000) {
        // Char-level LCS so regional replacements (e.g. 使用者 -> 用户) do not highlight identical text in between.
        const size_t stride = m + 1;
        std::vector<uint32_t> dp((n + 1) * stride, 0);
        for (size_t i = n; i-- > 0;) {
          const wchar_t ca = a[baseA + i];
          uint32_t* row = dp.data() + i * stride;
          const uint32_t* nextRow = row + stride;
          for (size_t j = m; j-- > 0;) {
            if (ca == b[baseB + j]) {
              row[j] = nextRow[j + 1] + 1;
            } else {
              row[j] = (nextRow[j] >= row[j + 1]) ? nextRow[j] : row[j + 1];
            }
          }
        }
        size_t i = 0, j = 0;
        size_t delStart = std::wstring::npos, delEnd = 0;
        size_t insStart = std::wstring::npos, insEnd = 0;
        auto flushDel = [&]() {
          if (delStart != std::wstring::npos) {
            ApplyCharRangeColor(hIn, static_cast<LONG>(baseA + delStart),
                                static_cast<LONG>(baseA + delEnd),
                                th.diffDelFg, th.diffDelBg, true);
            delStart = std::wstring::npos;
          }
        };
        auto flushIns = [&]() {
          if (insStart != std::wstring::npos) {
            ApplyCharRangeColor(hOut, static_cast<LONG>(baseB + insStart),
                                static_cast<LONG>(baseB + insEnd),
                                th.diffInsFg, th.diffInsBg, true);
            insStart = std::wstring::npos;
          }
        };
        while (i < n || j < m) {
          if (i < n && j < m && a[baseA + i] == b[baseB + j]) {
            flushDel();
            flushIns();
            ++i;
            ++j;
          } else if (j < m && (i == n || dp[i * stride + j + 1] >= dp[(i + 1) * stride + j])) {
            if (insStart == std::wstring::npos) insStart = j;
            insEnd = j + 1;
            ++j;
          } else {
            if (delStart == std::wstring::npos) delStart = i;
            delEnd = i + 1;
            ++i;
          }
        }
        flushDel();
        flushIns();
      } else {
        ApplyCharRangeColor(hIn, static_cast<LONG>(baseA), static_cast<LONG>(baseA + n),
                            th.diffDelFg, th.diffDelBg, true);
        ApplyCharRangeColor(hOut, static_cast<LONG>(baseB), static_cast<LONG>(baseB + m),
                            th.diffInsFg, th.diffInsBg, true);
      }
    }

    ia = ea; ib = eb;
    if (ia < a.size() && a[ia] == L'\r') ++ia;
    if (ia < a.size() && a[ia] == L'\n') ++ia;
    if (ib < b.size() && b[ib] == L'\r') ++ib;
    if (ib < b.size() && b[ib] == L'\n') ++ib;
  }

  if (g_app) {
    g_app->inHasDiffStyle = true;
    g_app->outHasStyle = true;
  }

  SendMessageW(hIn, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&savedIn));
  int inTopLine = static_cast<int>(SendMessageW(hIn, EM_GETFIRSTVISIBLELINE, 0, 0));
  int outTopLine = static_cast<int>(SendMessageW(hOut, EM_GETFIRSTVISIBLELINE, 0, 0));
  if (inTopLine != outTopLine) {
    SendMessageW(hOut, EM_LINESCROLL, 0, static_cast<LPARAM>(inTopLine - outTopLine));
  }
  SendMessageW(hIn, WM_SETREDRAW, TRUE, 0);
  SendMessageW(hOut, WM_SETREDRAW, TRUE, 0);
  RedrawWindow(hIn, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW);
  RedrawWindow(hOut, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW);
  if (g_app) g_app->updatingTextOut = prevUpd;
}

ConfigOptions BuildConfigOptionsFromSettings(const GuiSettings& st) {
  ConfigOptions opts;
  if (auto* ez = EmbeddedZip()) { opts.resourceZip = ez; opts.resourceZipFallback = true; }
  opts.includeTofuRiskDictionaries = st.includeTofu;
  opts.normOverride = st.normOverride;
  opts.segOverride = st.segOverride;
  return opts;
}

std::string EngineCacheKey(const std::string& cfgId, const GuiSettings& st) {
  return cfgId + "|" + (st.includeTofu ? "1" : "0") + "|" +
         std::to_string(static_cast<int>(st.normOverride)) + "|" +
         std::to_string(static_cast<int>(st.segOverride));
}

ConverterEngine* EnsureTextEngine(const std::string& cfgId) {
  std::string key = EngineCacheKey(cfgId, g_app->settings);
  if (g_app->textEngine && g_app->textEngineKey == key) return g_app->textEngine.get();
  g_app->textEngine.reset();
  g_app->textEngineError.clear();
  try {
    ConfigOptions opts = BuildConfigOptionsFromSettings(g_app->settings);
    std::string cfgPath = ConverterEngine::ResolveConfigWithVirtualFallback(
        cfgId, g_app->searchDirs, opts, nullptr);
    g_app->textEngine = ConverterEngine::LoadFromFile(cfgPath, g_app->searchDirs, opts);
    g_app->textEngineKey = key;
    return g_app->textEngine.get();
  } catch (const std::exception& e) {
    g_app->textEngineError = e.what();
    return nullptr;
  }
}

LONG Utf8BytesToRichEditLen(std::string_view utf8, size_t byteStart, size_t byteLen) {
  LONG count = 0;
  size_t i = byteStart;
  size_t end = std::min(utf8.size(), byteStart + byteLen);
  while (i < end) {
    if (utf8[i] == '\r' && i + 1 < end && utf8[i + 1] == '\n') {
      ++count;
      i += 2;
      continue;
    }
    size_t cl = NextCharLength(utf8.data() + i, end - i);
    if (cl == 0 || i + cl > end) break;
    uint32_t cp = DecodeCodePoint(utf8.data() + i, cl);
    count += (cp > 0xFFFF) ? 2 : 1;
    i += cl;
  }
  return count;
}

void StyleCandidateSpan(HWND hEdit, LONG charStart, LONG charLen) {
  CHARRANGE cr{charStart, charStart + charLen};
  SendMessageW(hEdit, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&cr));
  CHARFORMAT2W cf{};
  cf.cbSize = sizeof(cf);
  cf.dwMask = CFM_UNDERLINE | CFM_COLOR | CFM_BACKCOLOR;
  cf.dwEffects = CFE_UNDERLINE;
  cf.crTextColor = RGB(0x1E, 0x4E, 0x8C);
  cf.crBackColor = RGB(0xFF, 0xF3, 0xCD);
  SendMessageW(hEdit, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&cf));
}

int HitTestCandidateSpan(HWND hWnd, POINT clientPt) {
  if (!g_app || g_app->outCandidates.empty()) return -1;
  POINTL ptl{clientPt.x, clientPt.y};
  LRESULT chIdx = SendMessageW(hWnd, EM_CHARFROMPOS, 0, reinterpret_cast<LPARAM>(&ptl));
  if (chIdx < 0) return -1;
  LONG pos = static_cast<LONG>(chIdx);
  for (size_t i = 0; i < g_app->outCandidates.size(); ++i) {
    const auto& sp = g_app->outCandidates[i];
    if (pos >= sp.charStart && pos < sp.charStart + sp.charLen) {
      return static_cast<int>(i);
    }
  }
  return -1;
}

void CopyTextToClipboard(const std::wstring& text) {
  if (!OpenClipboard(g_app->hwnd)) return;
  EmptyClipboard();
  size_t bytes = (text.size() + 1) * sizeof(wchar_t);
  HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, bytes);
  if (hMem) {
    void* ptr = GlobalLock(hMem);
    if (ptr) {
      std::memcpy(ptr, text.c_str(), bytes);
      GlobalUnlock(hMem);
      SetClipboardData(CF_UNICODETEXT, hMem);
    } else {
      GlobalFree(hMem);
    }
  }
  CloseClipboard();
}

size_t EstimateVisibleUnits(HWND hEdit) {
  if (!hEdit) return 20;
  RECT rc{};
  GetClientRect(hEdit, &rc);
  int pt = 11;
  if (g_app && hEdit == g_app->hEditOutText) {
    pt += g_app->settings.outFontSizeDelta;
  }
  int lineH = std::max(12, MulDiv(pt, g_app ? g_app->dpi : 96, 72) * 145 / 100);
  return std::max<size_t>(4, static_cast<size_t>(std::max<LONG>(1, rc.bottom - rc.top) / lineH));
}

size_t EstimatePageUnits(const VirtualTextBuffer& buf, HWND hEdit) {
  size_t vis = EstimateVisibleUnits(hEdit);
  if (!buf.active || buf.units.empty()) return vis;
  size_t idx = std::min(buf.topUnit, buf.units.size() - 1);
  size_t uStart = buf.units[idx];
  size_t uEnd = (idx + 1 < buf.units.size()) ? buf.units[idx + 1] : buf.fullText.size();
  size_t uLen = (uEnd > uStart) ? (uEnd - uStart) : 0;
  if (uLen > 256) return 1;
  if (uLen > 120) return std::max<size_t>(1, vis / 4);
  if (uLen > 60) return std::max<size_t>(2, vis / 2);
  return vis;
}

void UpdateVirtualScrollBar(HWND hSb, const VirtualTextBuffer& buf, HWND hEdit) {
  if (!hSb) return;
  SCROLLINFO si{};
  si.cbSize = sizeof(si);
  si.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
  si.nMin = 0;
  size_t maxIdx = buf.units.empty() ? 0 : (buf.units.size() - 1);
  if (maxIdx > static_cast<size_t>(INT_MAX)) maxIdx = static_cast<size_t>(INT_MAX);
  si.nMax = static_cast<int>(maxIdx);
  size_t page = EstimateVisibleUnits(hEdit);
  si.nPage = static_cast<UINT>(std::min<size_t>(page, static_cast<size_t>(INT_MAX)));
  size_t pos = std::min(buf.topUnit, maxIdx);
  si.nPos = static_cast<int>(pos);
  SetScrollInfo(hSb, SB_CTL, &si, TRUE);
}

#ifndef EM_SHOWSCROLLBAR
#define EM_SHOWSCROLLBAR (WM_USER + 96)
#endif

static void SetRichEditInnerVScroll(HWND hEdit, bool enable) {
  if (!hEdit) return;
  SendMessageW(hEdit, EM_SHOWSCROLLBAR, SB_VERT, enable ? TRUE : FALSE);
  LONG_PTR style = GetWindowLongPtrW(hEdit, GWL_STYLE);
  bool has = (style & WS_VSCROLL) != 0;
  if (has == enable) return;
  LONG_PTR next = enable ? (style | WS_VSCROLL) : (style & ~static_cast<LONG_PTR>(WS_VSCROLL));
  SetWindowLongPtrW(hEdit, GWL_STYLE, next);
  SetWindowPos(hEdit, nullptr, 0, 0, 0, 0,
               SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

void LoadVirtualSlice(bool isInput, size_t newTopUnit, bool syncOtherForDiff);

void SyncVirtualLayoutAndBars() {
  if (!g_app || !g_app->hwnd) return;
  static bool prevSealActive = false;
  static bool prevInActive = false;
  static bool prevOutActive = false;
  SetRichEditInnerVScroll(g_app->hEditInText, !g_app->inBuf.active);
  SetRichEditInnerVScroll(g_app->hEditOutText, !g_app->outBuf.active);
  bool onTextTab = (g_app->activeTab == 1);
  if (g_app->hScrollIn) {
    ShowWindow(g_app->hScrollIn, (onTextTab && g_app->inBuf.active) ? SW_SHOW : SW_HIDE);
  }
  if (g_app->sealViewActive && g_app->hSealView) {
    ShowWindow(g_app->hEditOutText, SW_HIDE);
    if (g_app->hScrollOut) ShowWindow(g_app->hScrollOut, SW_HIDE);
    ShowWindow(g_app->hSealView, onTextTab ? SW_SHOW : SW_HIDE);
  } else {
    if (g_app->hSealView) ShowWindow(g_app->hSealView, SW_HIDE);
    ShowWindow(g_app->hEditOutText, onTextTab ? SW_SHOW : SW_HIDE);
    if (g_app->hScrollOut) {
      ShowWindow(g_app->hScrollOut, (onTextTab && g_app->outBuf.active) ? SW_SHOW : SW_HIDE);
    }
    if (prevSealActive && g_app->outBuf.active) {
      LoadVirtualSlice(false, g_app->outBuf.topUnit, false);
    }
  }
  const bool layoutChanged =
      (prevSealActive != g_app->sealViewActive) ||
      (prevInActive != g_app->inBuf.active) ||
      (prevOutActive != g_app->outBuf.active);
  prevSealActive = g_app->sealViewActive;
  prevInActive = g_app->inBuf.active;
  prevOutActive = g_app->outBuf.active;
  if (layoutChanged) {
    RECT rc{};
    GetClientRect(g_app->hwnd, &rc);
    LayoutControls(rc.right, rc.bottom);
  }
}

void CommitVirtualInputEdit() {
  if (!g_app || !g_app->inBuf.active || !g_app->inBuf.sliceDirty) return;
  std::wstring edited = ReadRichEditWide(g_app->hEditInText, g_app->inBuf.usesCrlf);
  g_app->inBuf.CommitSliceEdit(edited);
  UpdateVirtualScrollBar(g_app->hScrollIn, g_app->inBuf, g_app->hEditInText);
  UpdateSegViewAvailability();
}

std::wstring CapDiffText(const std::wstring& raw, size_t maxChars) {
  std::wstring out;
  out.reserve(std::min(raw.size(), maxChars));
  size_t lastNl = std::wstring::npos;
  for (size_t i = 0; i < raw.size() && out.size() < maxChars; ++i) {
    if (raw[i] == L'\r') {
      if (i + 1 < raw.size() && raw[i + 1] == L'\n') ++i;
      out.push_back(L'\n');
      lastNl = out.size();
    } else if (raw[i] == L'\n') {
      out.push_back(L'\n');
      lastNl = out.size();
    } else {
      out.push_back(raw[i]);
    }
  }
  if (out.size() >= maxChars && lastNl != std::wstring::npos && lastNl > maxChars / 2) {
    out.resize(lastNl);
  }
  return out;
}

void ApplyVisibleDiffIfEnabled() {
  if (!g_app || SendMessageW(g_app->hChkDiff, BM_GETCHECK, 0, 0) != BST_CHECKED) return;
  std::wstring rawA = ReadRichEditWide(g_app->hEditInText, false);
  std::wstring rawB = ReadRichEditWide(g_app->hEditOutText, false);
  if (rawA.empty() && rawB.empty()) return;
  std::wstring visA = CapDiffText(rawA, kDiffSliceMaxChars);
  std::wstring visB = CapDiffText(rawB, kDiffSliceMaxChars);
  HighlightDiff(g_app->hEditInText, g_app->hEditOutText, visA, visB);
}

void LoadVirtualSlice(bool isInput, size_t newTopUnit, bool syncOtherForDiff) {
  if (!g_app) return;
  if (isInput && g_app->inBuf.sliceDirty) {
    CommitVirtualInputEdit();
  }
  VirtualTextBuffer& buf = isInput ? g_app->inBuf : g_app->outBuf;
  HWND hEdit = isInput ? g_app->hEditInText : g_app->hEditOutText;
  HWND hSb = isInput ? g_app->hScrollIn : g_app->hScrollOut;
  if (!buf.active || !hEdit) return;

  size_t maxTop = buf.MaxTopUnit(EstimateVisibleUnits(hEdit));
  if (newTopUnit > maxTop) newTopUnit = maxTop;
  const bool atBottom = (newTopUnit >= maxTop);
  g_app->updatingTextOut = true;
  std::wstring slice = buf.GetSliceAt(newTopUnit);
  SetRichEditPlainText(hEdit, slice, true);
  SendMessageW(hEdit, EM_SHOWSCROLLBAR, SB_VERT, FALSE);
  if (atBottom) {
    SendMessageW(hEdit, WM_VSCROLL, SB_BOTTOM, 0);
  }
  g_app->updatingTextOut = false;
  UpdateVirtualScrollBar(hSb, buf, hEdit);

  if (syncOtherForDiff && SendMessageW(g_app->hChkDiff, BM_GETCHECK, 0, 0) == BST_CHECKED) {
    VirtualTextBuffer& otherBuf = isInput ? g_app->outBuf : g_app->inBuf;
    if (otherBuf.active) {
      size_t otherTop = newTopUnit;
      if (buf.units.size() > 1 && otherBuf.units.size() > 1 && buf.units.size() != otherBuf.units.size()) {
        double ratio = static_cast<double>(newTopUnit) / static_cast<double>(buf.units.size() - 1);
        otherTop = static_cast<size_t>(ratio * static_cast<double>(otherBuf.units.size() - 1));
      }
      LoadVirtualSlice(!isInput, otherTop, false);
    }
    ApplyVisibleDiffIfEnabled();
  }
}

void LoadTextIntoInput(std::wstring text) {
  if (!g_app) return;
  if (VirtualTextBuffer::ShouldActivate(text)) {
    g_app->inBuf.SetFullText(std::move(text), true);
    SyncVirtualLayoutAndBars();
    LoadVirtualSlice(true, 0, false);
  } else {
    g_app->inBuf.Clear();
    SyncVirtualLayoutAndBars();
    g_app->updatingTextOut = true;
    SetRichEditPlainText(g_app->hEditInText, text, false);
    g_app->updatingTextOut = false;
  }
  UpdateSegViewAvailability();
}

void LoadTextIntoOutput(std::wstring text) {
  if (!g_app) return;
  if (VirtualTextBuffer::ShouldActivate(text)) {
    g_app->outBuf.SetFullText(std::move(text), true);
    SyncVirtualLayoutAndBars();
    LoadVirtualSlice(false, 0, false);
  } else {
    g_app->outBuf.Clear();
    SyncVirtualLayoutAndBars();
    g_app->updatingTextOut = true;
    SetRichEditPlainText(g_app->hEditOutText, text, false);
    g_app->updatingTextOut = false;
  }
}

bool TryHandleVirtualCopy(HWND hWnd, bool isInput) {
  if (!g_app) return false;
  VirtualTextBuffer& buf = isInput ? g_app->inBuf : g_app->outBuf;
  if (!buf.active) return false;
  CHARRANGE sel{};
  SendMessageW(hWnd, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&sel));
  GETTEXTLENGTHEX gtl{};
  gtl.flags = GTL_NUMCHARS;
  gtl.codepage = 1200;
  LRESULT sliceLen = SendMessageW(hWnd, EM_GETTEXTLENGTHEX, reinterpret_cast<WPARAM>(&gtl), 0);
  bool fullSliceSel = (sliceLen > 0 && sel.cpMin == 0 && sel.cpMax >= sliceLen);
  if (buf.allSelected || fullSliceSel) {
    if (isInput) CommitVirtualInputEdit();
    CopyTextToClipboard(buf.fullText);
    return true;
  }
  return false;
}

bool HandleVirtualNavKey(HWND hWnd, bool isInput, WPARAM wp) {
  if (!g_app) return false;
  VirtualTextBuffer& buf = isInput ? g_app->inBuf : g_app->outBuf;
  if (!buf.active) return false;
  bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
  size_t vis = EstimateVisibleUnits(hWnd);
  size_t maxTop = buf.MaxTopUnit(vis);
  if (ctrl && wp == VK_HOME) {
    LoadVirtualSlice(isInput, 0, true);
    return true;
  }
  if (ctrl && wp == VK_END) {
    LoadVirtualSlice(isInput, maxTop, true);
    return true;
  }
  if (wp == VK_PRIOR) {
    size_t step = EstimatePageUnits(buf, hWnd);
    size_t nt = (buf.topUnit > step) ? (buf.topUnit - step) : 0;
    LoadVirtualSlice(isInput, nt, true);
    return true;
  }
  if (wp == VK_NEXT) {
    size_t step = EstimatePageUnits(buf, hWnd);
    size_t nt = std::min(maxTop, buf.topUnit + step);
    LoadVirtualSlice(isInput, nt, true);
    return true;
  }
  return false;
}

LRESULT CALLBACK RichEditOutSubclassProc(HWND hWnd, UINT msg, WPARAM wp, LPARAM lp,
                                         UINT_PTR /*uIdSubclass*/, DWORD_PTR /*dwRefData*/) {
  if (msg == WM_MOUSEWHEEL && g_app && g_app->outBuf.active) {
    int delta = GET_WHEEL_DELTA_WPARAM(wp);
    int lines = -(delta / WHEEL_DELTA) * 3;
    if (lines != 0) {
      size_t maxTop = g_app->outBuf.MaxTopUnit(EstimateVisibleUnits(hWnd));
      long long next = static_cast<long long>(g_app->outBuf.topUnit) + lines;
      if (next < 0) next = 0;
      if (next > static_cast<long long>(maxTop)) next = static_cast<long long>(maxTop);
      LoadVirtualSlice(false, static_cast<size_t>(next), true);
    }
    return 0;
  }
  if (msg == WM_COPY && TryHandleVirtualCopy(hWnd, false)) {
    return 0;
  }
  if (msg == WM_KEYDOWN) {
    bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    if (g_app && g_app->outBuf.active && ctrl && (wp == 'A' || wp == 'a')) {
      g_app->outBuf.allSelected = true;
      return DefSubclassProc(hWnd, msg, wp, lp);
    }
    if (ctrl && (wp == 'C' || wp == 'c') && TryHandleVirtualCopy(hWnd, false)) {
      return 0;
    }
    if (HandleVirtualNavKey(hWnd, false, wp)) {
      return 0;
    }
    if (g_app && g_app->outBuf.active && !ctrl && wp != VK_SHIFT && wp != VK_CONTROL) {
      g_app->outBuf.allSelected = false;
    }
  }
  if (msg == WM_SETCURSOR && g_app && !g_app->outCandidates.empty()) {
    POINT pt{};
    if (GetCursorPos(&pt) && ScreenToClient(hWnd, &pt)) {
      if (HitTestCandidateSpan(hWnd, pt) >= 0) {
        SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(32649)));  // IDC_HAND
        return TRUE;
      }
    }
  }
  if (msg == WM_LBUTTONUP && g_app && !g_app->outCandidates.empty()) {
    LRESULT r = DefSubclassProc(hWnd, msg, wp, lp);
    CHARRANGE sel{};
    SendMessageW(hWnd, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&sel));
    if (sel.cpMin == sel.cpMax) {
      POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
      int hit = HitTestCandidateSpan(hWnd, pt);
      if (hit >= 0) {
        auto& sp = g_app->outCandidates[hit];
        HMENU hMenu = CreatePopupMenu();
        if (hMenu) {
          for (size_t k = 0; k < sp.candidates.size(); ++k) {
            UINT flags = MF_STRING | ((k == sp.selectedIdx) ? MF_CHECKED : 0);
            AppendMenuW(hMenu, flags, static_cast<UINT_PTR>(k + 1), sp.candidates[k].c_str());
          }
          POINT spt = pt;
          ClientToScreen(hWnd, &spt);
          UINT cmd = static_cast<UINT>(
              TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN,
                             spt.x, spt.y, 0, hWnd, nullptr));
          DestroyMenu(hMenu);
          if (cmd >= 1 && cmd <= sp.candidates.size()) {
            size_t chosen = cmd - 1;
            const std::wstring& newText = sp.candidates[chosen];
            LONG oldLen = sp.charLen;
            LONG newLen = static_cast<LONG>(newText.size());
            SendMessageW(hWnd, WM_SETREDRAW, FALSE, 0);
            SendMessageW(hWnd, EM_SETREADONLY, FALSE, 0);
            CHARRANGE rep{sp.charStart, sp.charStart + oldLen};
            SendMessageW(hWnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&rep));
            SendMessageW(hWnd, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(newText.c_str()));
            StyleCandidateSpan(hWnd, sp.charStart, newLen);
            CHARRANGE endCr{sp.charStart + newLen, sp.charStart + newLen};
            SendMessageW(hWnd, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&endCr));
            SendMessageW(hWnd, EM_SETREADONLY, TRUE, 0);
            SendMessageW(hWnd, WM_SETREDRAW, TRUE, 0);
            InvalidateRect(hWnd, nullptr, TRUE);
            sp.selectedIdx = chosen;
            sp.charLen = newLen;
            LONG delta = newLen - oldLen;
            if (delta != 0) {
              for (size_t j = static_cast<size_t>(hit) + 1; j < g_app->outCandidates.size(); ++j) {
                g_app->outCandidates[j].charStart += delta;
              }
            }
          }
        }
      }
    }
    return r;
  }
  return DefSubclassProc(hWnd, msg, wp, lp);
}

void RunTextConvert(bool force) {
  const auto& s = SStr();
  if (!g_app->hasShareDir) {
    SetWindowTextW(g_app->hLblTextStatus, s.noShareWarn);
    return;
  }
  if (g_app->inBuf.active) {
    CommitVirtualInputEdit();
  }
  std::string inUtf8 = g_app->inBuf.active ? WideToUtf8(g_app->inBuf.fullText)
                                           : ReadRichEditUtf8(g_app->hEditInText);
  if (!force && inUtf8.size() > kLiveConvertMaxChars) {
    SetWindowTextW(g_app->hLblTextStatus, s.textTooLarge);
    return;
  }

  std::string cfgId = CurrentConfigId();
  auto t0 = std::chrono::steady_clock::now();
  ConverterEngine* eng = EnsureTextEngine(cfgId);
  if (!eng) {
    SetWindowTextW(g_app->hLblTextStatus, (std::wstring(s.loadFailed) + Utf8ToWide(g_app->textEngineError)).c_str());
    return;
  }

  WorkerScratch scratch;
  bool showCand = g_app->hChkCandidates &&
                  (SendMessageW(g_app->hChkCandidates, BM_GETCHECK, 0, 0) == BST_CHECKED);
  bool analyzeCand = showCand && !g_app->inBuf.active && !inUtf8.empty() && inUtf8.size() <= kCandMaxBytes;
  std::string outUtf8;
  AmbiguityResult ambRes;
  if (analyzeCand) {
    ambRes = eng->ConvertWithAmbiguities(inUtf8, scratch, true);
    outUtf8 = std::move(ambRes.output);
  } else {
    eng->Convert(inUtf8, outUtf8, scratch);
  }
  auto t1 = std::chrono::steady_clock::now();
  double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

  g_app->outCandidates.clear();
  std::wstring wOut = Utf8ToWide(outUtf8);
  const bool wantSeal = (cfgId == "t2seal" || cfgId == "s2seal" || ContainsSealPlane3(wOut));
  g_app->sealViewActive = wantSeal && (g_app->hSealView != nullptr);
  const bool freezeDiff = !g_app->inBuf.active && !g_app->outBuf.active;
  if (freezeDiff) {
    SendMessageW(g_app->hEditInText, WM_SETREDRAW, FALSE, 0);
    SendMessageW(g_app->hEditOutText, WM_SETREDRAW, FALSE, 0);
  }
  LoadTextIntoOutput(std::move(wOut));
  if (g_app->sealViewActive) {
    std::wstring_view outView = g_app->outBuf.active ? std::wstring_view(g_app->outBuf.fullText)
                                                     : std::wstring_view();
    if (g_app->outBuf.active) {
      SetSealViewText(outView);
    } else {
      SetSealViewText(ReadRichEditWide(g_app->hEditOutText, false));
    }
  } else if (!g_app->sealViewText.empty()) {
    g_app->sealViewText.clear();
    if (g_app->sealLayout) { g_app->sealLayout->Release(); g_app->sealLayout = nullptr; }
    g_app->sealContentH = 0;
  }
  SyncVirtualLayoutAndBars();

  bool showDiff = (SendMessageW(g_app->hChkDiff, BM_GETCHECK, 0, 0) == BST_CHECKED);
  if (showDiff && !inUtf8.empty() && !g_app->inBuf.active && !g_app->outBuf.active &&
      inUtf8.size() <= kDiffMaxBytes) {
    std::wstring visA = CapDiffText(Utf8ToWide(inUtf8), kDiffMaxChars);
    std::wstring visB = CapDiffText(Utf8ToWide(outUtf8), kDiffMaxChars);
    HighlightDiff(g_app->hEditInText, g_app->hEditOutText, visA, visB);
  } else if (g_app->inHasDiffStyle) {
    ClearRichEditFormatting(g_app->hEditInText);
    g_app->inHasDiffStyle = false;
  }
  if (freezeDiff) {
    SendMessageW(g_app->hEditInText, WM_SETREDRAW, TRUE, 0);
    SendMessageW(g_app->hEditOutText, WM_SETREDRAW, TRUE, 0);
    RedrawWindow(g_app->hEditInText, nullptr, nullptr,
                 RDW_ERASE | RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW);
    RedrawWindow(g_app->hEditOutText, nullptr, nullptr,
                 RDW_ERASE | RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW);
  }

  if (analyzeCand && !ambRes.ambiguities.empty()) {
    std::string_view outView(outUtf8);
    LONG prevChar = 0;
    size_t prevByte = 0;
    SendMessageW(g_app->hEditOutText, WM_SETREDRAW, FALSE, 0);
    for (const auto& sp : ambRes.ambiguities) {
      if (sp.candidates.size() <= 1 || sp.outputLength == 0) continue;
      if (sp.outputOffset < prevByte) continue;
      LONG chStart = prevChar + Utf8BytesToRichEditLen(outView, prevByte, sp.outputOffset - prevByte);
      LONG chLen = Utf8BytesToRichEditLen(outView, sp.outputOffset, sp.outputLength);
      prevByte = sp.outputOffset + sp.outputLength;
      prevChar = chStart + chLen;
      if (chLen <= 0) continue;
      GuiCandidateSpan gs;
      gs.charStart = chStart;
      gs.charLen = chLen;
      gs.selectedIdx = 0;
      gs.candidates.reserve(sp.candidates.size());
      for (const auto& c : sp.candidates) gs.candidates.push_back(Utf8ToWide(c));
      StyleCandidateSpan(g_app->hEditOutText, chStart, chLen);
      g_app->outCandidates.push_back(std::move(gs));
    }
    g_app->outHasStyle = true;
    CHARRANGE zero{0, 0};
    SendMessageW(g_app->hEditOutText, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&zero));
    SendMessageW(g_app->hEditOutText, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(g_app->hEditOutText, nullptr, TRUE);
  }

  bool showSeg = (SendMessageW(g_app->hChkSegView, BM_GETCHECK, 0, 0) == BST_CHECKED);
  if (showSeg) {
    if (inUtf8.size() > kSegViewMaxBytes) {
      const wchar_t* msg = (g_app->settings.uiLang == UiLang::En)
                               ? L"(Text exceeds 200 KB; segmentation view skipped.)"
                               : (g_app->settings.uiLang == UiLang::ZhCn
                                      ? L"（文字超过 200 KB，已略过分词查看。）"
                                      : L"（文字超過 200 KB，已略過分詞檢視。）");
      SetRichEditPlainText(g_app->hEditSegView, msg);
    } else {
      std::string segJoined;
      std::vector<std::string> tokens;
      const char* p = inUtf8.data();
      const char* end = p + inUtf8.size();
      while (p < end) {
        const char* nl = static_cast<const char*>(std::memchr(p, '\n', static_cast<size_t>(end - p)));
        std::string_view line = nl ? std::string_view(p, static_cast<size_t>(nl - p))
                                   : std::string_view(p, static_cast<size_t>(end - p));
        if (!line.empty()) {
          std::string_view cleanLine = line;
          if (cleanLine.back() == '\r') cleanLine.remove_suffix(1);
          eng->Segment(cleanLine, tokens, scratch);
          for (size_t i = 0; i < tokens.size(); ++i) {
            if (i > 0) segJoined.push_back('/');
            segJoined.append(tokens[i]);
          }
        }
        if (!nl) break;
        segJoined.push_back('\n');
        p = nl + 1;
      }
      SetRichEditPlainText(g_app->hEditSegView, Utf8ToWide(segJoined));
    }
  }
  g_app->updatingTextOut = false;

  if (!inUtf8.empty()) RecordMruMode(cfgId);

  double convSec = ms / 1000.0;
  double totalSec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  wchar_t status[192];
  std::wstring szStr = FormatBytesWithCommasW(inUtf8.size()) + L" bytes ("
                       + FormatBytesCompactW(inUtf8.size()) + L")";
  std::wstring cfgIdW = Utf8ToWide(cfgId);
  if (showCand && inUtf8.size() > kSegViewMaxBytes) {
    if (g_app->settings.uiLang == UiLang::En) {
      swprintf(status, 192, L"Mode: %ls | %ls | %.2f s (Total %.2f s, Candidates >200 KB skipped)", cfgIdW.c_str(), szStr.c_str(), convSec, totalSec);
    } else if (g_app->settings.uiLang == UiLang::ZhCn) {
      swprintf(status, 192, L"模式：%ls ｜ %ls ｜ 转换 %.2f 秒（含界面 %.2f 秒，超过 200 KB 略过候选字）", cfgIdW.c_str(), szStr.c_str(), convSec, totalSec);
    } else {
      swprintf(status, 192, L"模式：%ls ｜ %ls ｜ 轉換 %.2f 秒（含介面 %.2f 秒，超過 200 KB 略過候選字）", cfgIdW.c_str(), szStr.c_str(), convSec, totalSec);
    }
  } else if (showCand) {
    if (g_app->settings.uiLang == UiLang::En) {
      swprintf(status, 192, L"Mode: %ls | %ls | %.2f s (Total %.2f s) | %zu candidate(s)", cfgIdW.c_str(), szStr.c_str(), convSec, totalSec, g_app->outCandidates.size());
    } else if (g_app->settings.uiLang == UiLang::ZhCn) {
      swprintf(status, 192, L"模式：%ls ｜ %ls ｜ 转换 %.2f 秒（含界面 %.2f 秒）｜ %zu 处候选字", cfgIdW.c_str(), szStr.c_str(), convSec, totalSec, g_app->outCandidates.size());
    } else {
      swprintf(status, 192, L"模式：%ls ｜ %ls ｜ 轉換 %.2f 秒（含介面 %.2f 秒）｜ %zu 處候選字", cfgIdW.c_str(), szStr.c_str(), convSec, totalSec, g_app->outCandidates.size());
    }
  } else if (g_app->settings.uiLang == UiLang::En) {
    swprintf(status, 192, L"Mode: %ls | %ls | %.2f s (Total %.2f s)", cfgIdW.c_str(), szStr.c_str(), convSec, totalSec);
  } else if (g_app->settings.uiLang == UiLang::ZhCn) {
    swprintf(status, 192, L"模式：%ls ｜ %ls ｜ 转换 %.2f 秒（含界面 %.2f 秒）", cfgIdW.c_str(), szStr.c_str(), convSec, totalSec);
  } else {
    swprintf(status, 192, L"模式：%ls ｜ %ls ｜ 轉換 %.2f 秒（含介面 %.2f 秒）", cfgIdW.c_str(), szStr.c_str(), convSec, totalSec);
  }
  SetWindowTextW(g_app->hLblTextStatus, status);
}

// Instant plain-text clipboard check; rejects images/OLE (CF_UNICODETEXT / CF_TEXT only).
// Routes large pastes (>64K chars or >2000 lines) directly into VirtualTextBuffer.
bool TryPastePlainTextChecked(HWND hEdit, HWND hOwner) {
  auto showTotalTooLarge = [&](size_t totalBytes) {
    double mb = static_cast<double>(totalBytes) / (1024.0 * 1024.0);
    wchar_t msg[320];
    if (g_app->settings.uiLang == UiLang::En) {
      swprintf(msg, 320,
               L"Total text after paste would be ~%.1f MB, exceeding the 256 MB limit.\r\n"
               L"Please use the File Convert tab to convert as a file.", mb);
    } else if (g_app->settings.uiLang == UiLang::ZhCn) {
      swprintf(msg, 320,
               L"粘贴后总大小约 %.1f MB，超过文字转换上限（256 MB）。\r\n"
               L"请改用“文件转换”标签，以文件方式进行转换。", mb);
    } else {
      swprintf(msg, 320,
               L"貼上後總大小約 %.1f MB，超過文字轉換上限（256 MB）。\r\n"
               L"請改用「檔案轉換」分頁，以檔案方式進行轉換。", mb);
    }
    MessageBoxW(hOwner, msg, L"OpenCC Pro", MB_OK | MB_ICONINFORMATION);
  };

  if (!OpenClipboard(hOwner)) return false;
  UINT fmt = 0;
  SIZE_T bytes = 0;
  std::wstring pasted;
  bool tooLarge = false;
  size_t rawEstUtf8 = 0;
  if (IsClipboardFormatAvailable(CF_UNICODETEXT)) {
    HANDLE hUni = GetClipboardData(CF_UNICODETEXT);
    if (hUni) {
      fmt = CF_UNICODETEXT;
      bytes = GlobalSize(hUni);
      // Every UTF-16 code unit encodes to >= 1 UTF-8 byte (surrogate pairs 4 -> 4),
      // so UTF-16 byte size > 2 * kTextPasteMaxBytes strictly guarantees UTF-8 > kTextPasteMaxBytes.
      if (bytes > kTextPasteMaxBytes * 2) {
        tooLarge = true;
        rawEstUtf8 = bytes / sizeof(wchar_t);
      } else {
        const wchar_t* ptr = static_cast<const wchar_t*>(GlobalLock(hUni));
        if (ptr) {
          size_t maxW = bytes / sizeof(wchar_t);
          size_t len = wcsnlen(ptr, maxW);
          pasted.assign(ptr, len);
          GlobalUnlock(hUni);
        }
      }
    }
  } else if (IsClipboardFormatAvailable(CF_TEXT)) {
    HANDLE hAnsi = GetClipboardData(CF_TEXT);
    if (hAnsi) {
      fmt = CF_TEXT;
      bytes = GlobalSize(hAnsi);
      if (bytes > kTextPasteMaxBytes * 2) {
        tooLarge = true;
        rawEstUtf8 = bytes;
      } else {
        const char* ptr = static_cast<const char*>(GlobalLock(hAnsi));
        if (ptr) {
          size_t len = strnlen(ptr, bytes);
          int wlen = MultiByteToWideChar(CP_ACP, 0, ptr, static_cast<int>(len), nullptr, 0);
          if (wlen > 0) {
            pasted.resize(static_cast<size_t>(wlen));
            MultiByteToWideChar(CP_ACP, 0, ptr, static_cast<int>(len), pasted.data(), wlen);
          }
          GlobalUnlock(hAnsi);
        }
      }
    }
  }
  CloseClipboard();
  if (fmt == 0) return false;  // Clipboard has no plain text (e.g. image/screenshot only) -> silently ignore

  if (tooLarge) {
    showTotalTooLarge(rawEstUtf8);
    return false;
  }

  size_t pastedUtf8 = VirtualTextBuffer::ComputeUtf8ByteLen(pasted);
  if (g_app && hEdit == g_app->hEditInText) {
    if (g_app->inBuf.active) {
      CommitVirtualInputEdit();
      if (g_app->inBuf.allSelected) {
        if (pastedUtf8 > kTextPasteMaxBytes) {
          showTotalTooLarge(pastedUtf8);
          return false;
        }
        LoadTextIntoInput(std::move(pasted));
      } else {
        CHARRANGE sel{};
        SendMessageW(hEdit, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&sel));
        size_t gStart = std::min(g_app->inBuf.fullText.size(),
                                 g_app->inBuf.sliceStartChar + static_cast<size_t>(std::max<LONG>(0, sel.cpMin)));
        size_t gEnd = std::min(g_app->inBuf.fullText.size(),
                               g_app->inBuf.sliceStartChar + static_cast<size_t>(std::max<LONG>(0, sel.cpMax)));
        if (gEnd < gStart) gEnd = gStart;
        size_t replacedUtf8 = (gEnd > gStart)
                                  ? VirtualTextBuffer::ComputeUtf8ByteLen(
                                        std::wstring_view(g_app->inBuf.fullText).substr(gStart, gEnd - gStart))
                                  : 0;
        size_t baseBytes = (g_app->inBuf.utf8Bytes >= replacedUtf8)
                               ? (g_app->inBuf.utf8Bytes - replacedUtf8)
                               : 0;
        size_t projectedBytes = baseBytes + pastedUtf8;
        if (projectedBytes > kTextPasteMaxBytes) {
          showTotalTooLarge(projectedBytes);
          return false;
        }
        g_app->inBuf.SpliceAt(gStart, gEnd, pasted);
        UpdateVirtualScrollBar(g_app->hScrollIn, g_app->inBuf, hEdit);
        LoadVirtualSlice(true, g_app->inBuf.topUnit, false);
        UpdateSegViewAvailability();
      }
      return true;
    }
    std::wstring existing = ReadRichEditWide(hEdit, true);
    CHARRANGE sel{};
    SendMessageW(hEdit, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&sel));
    size_t s0 = std::min(existing.size(), static_cast<size_t>(std::max<LONG>(0, sel.cpMin)));
    size_t s1 = std::min(existing.size(), static_cast<size_t>(std::max<LONG>(0, sel.cpMax)));
    if (s1 < s0) s1 = s0;
    size_t curUtf8 = VirtualTextBuffer::ComputeUtf8ByteLen(existing);
    size_t replacedUtf8 = (s1 > s0)
                              ? VirtualTextBuffer::ComputeUtf8ByteLen(std::wstring_view(existing).substr(s0, s1 - s0))
                              : 0;
    size_t baseBytes = (curUtf8 >= replacedUtf8) ? (curUtf8 - replacedUtf8) : 0;
    size_t projectedBytes = baseBytes + pastedUtf8;
    if (projectedBytes > kTextPasteMaxBytes) {
      showTotalTooLarge(projectedBytes);
      return false;
    }
    if (VirtualTextBuffer::ShouldActivate(pasted) ||
        (existing.size() - (s1 - s0) + pasted.size() > VirtualTextBuffer::kVirtualThresholdChars)) {
      existing.replace(s0, s1 - s0, pasted);
      LoadTextIntoInput(std::move(existing));
      return true;
    }
  } else if (pastedUtf8 > kTextPasteMaxBytes) {
    showTotalTooLarge(pastedUtf8);
    return false;
  }

  SendMessageW(hEdit, EM_PASTESPECIAL, static_cast<WPARAM>(fmt), 0);
  return true;
}

LRESULT CALLBACK RichEditInSubclassProc(HWND hWnd, UINT msg, WPARAM wp, LPARAM lp,
                                        UINT_PTR /*uIdSubclass*/, DWORD_PTR /*dwRefData*/) {
  if (msg == WM_MOUSEWHEEL && g_app && g_app->inBuf.active) {
    int delta = GET_WHEEL_DELTA_WPARAM(wp);
    int lines = -(delta / WHEEL_DELTA) * 3;
    if (lines != 0) {
      size_t maxTop = g_app->inBuf.MaxTopUnit(EstimateVisibleUnits(hWnd));
      long long next = static_cast<long long>(g_app->inBuf.topUnit) + lines;
      if (next < 0) next = 0;
      if (next > static_cast<long long>(maxTop)) next = static_cast<long long>(maxTop);
      LoadVirtualSlice(true, static_cast<size_t>(next), true);
    }
    return 0;
  }
  if (msg == WM_COPY && TryHandleVirtualCopy(hWnd, true)) {
    return 0;
  }
  if (msg == WM_PASTE) {
    TryPastePlainTextChecked(hWnd, g_app ? g_app->hwnd : hWnd);
    return 0;
  }
  if (msg == EM_PASTESPECIAL) {
    if (wp == CF_UNICODETEXT || wp == CF_TEXT) {
      return DefSubclassProc(hWnd, msg, wp, lp);
    }
    return 0;  // Block non-text OLE/bitmap paste
  }
  if (msg == WM_KEYDOWN) {
    bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    if ((ctrl && (wp == 'V' || wp == 'v')) || (shift && wp == VK_INSERT)) {
      TryPastePlainTextChecked(hWnd, g_app ? g_app->hwnd : hWnd);
      return 0;
    }
    if (g_app && g_app->inBuf.active && ctrl && (wp == 'A' || wp == 'a')) {
      g_app->inBuf.allSelected = true;
      return DefSubclassProc(hWnd, msg, wp, lp);
    }
    if (ctrl && (wp == 'C' || wp == 'c') && TryHandleVirtualCopy(hWnd, true)) {
      return 0;
    }
    if (HandleVirtualNavKey(hWnd, true, wp)) {
      return 0;
    }
    if (g_app && g_app->inBuf.active && !ctrl && wp != VK_SHIFT && wp != VK_CONTROL &&
        wp != VK_LEFT && wp != VK_RIGHT && wp != VK_UP && wp != VK_DOWN &&
        wp != VK_HOME && wp != VK_END) {
      g_app->inBuf.allSelected = false;
    }
  }
  return DefSubclassProc(hWnd, msg, wp, lp);
}

std::vector<int> GetSelectedFileIndices() {
  std::vector<int> indices;
  int count = static_cast<int>(SendMessageW(g_app->hListFiles, LB_GETSELCOUNT, 0, 0));
  if (count <= 0) return indices;
  indices.resize(static_cast<size_t>(count));
  int got = static_cast<int>(SendMessageW(g_app->hListFiles, LB_GETSELITEMS, count,
                                          reinterpret_cast<LPARAM>(indices.data())));
  if (got < 0) got = 0;
  indices.resize(static_cast<size_t>(got));
  return indices;
}

std::string BaseNameUtf8(const std::string& path) {
  size_t sl = path.find_last_of("\\/");
  return (sl == std::string::npos) ? path : path.substr(sl + 1);
}

std::string DirNameUtf8(const std::string& path) {
  size_t sl = path.find_last_of("\\/");
  return (sl == std::string::npos) ? "" : path.substr(0, sl);
}

std::vector<std::string> GetActiveTargetFiles() {
  if (!g_app->droppedBatchFiles.empty()) return g_app->droppedBatchFiles;
  std::vector<std::string> files;
  for (int idx : GetSelectedFileIndices()) {
    if (idx >= 0 && static_cast<size_t>(idx) < g_app->filePaths.size()) {
      files.push_back(g_app->filePaths[idx]);
    }
  }
  return files;
}

std::wstring CompactDisplayPathW(const std::wstring& fullPath, HWND hEdit) {
  if (!hEdit || fullPath.empty()) return fullPath;
  RECT rc{};
  GetClientRect(hEdit, &rc);
  int maxPx = std::max(120, static_cast<int>(rc.right - rc.left) - S(16));
  HDC hdc = GetDC(hEdit);
  if (!hdc) return fullPath;
  HGDIOBJ oldF = SelectObject(hdc, g_app->fontUi);

  auto fits = [&](const std::wstring& s) -> bool {
    SIZE sz{};
    if (!GetTextExtentPoint32W(hdc, s.c_str(), static_cast<int>(s.size()), &sz)) return false;
    return sz.cx <= maxPx;
  };

  std::wstring result = fullPath;
  if (!fits(result)) {
    // Split into path segments while preserving the parent folder + filename (e.g. ...\bin\file.txt)
    size_t lastSlash = fullPath.find_last_of(L"\\/");
    size_t parentSlash = (lastSlash != std::wstring::npos && lastSlash > 0)
                             ? fullPath.find_last_of(L"\\/", lastSlash - 1)
                             : std::wstring::npos;
    if (parentSlash != std::wstring::npos) {
      std::wstring tail = fullPath.substr(parentSlash);  // e.g. \bin\file.txt
      wchar_t sep = fullPath[lastSlash];
      std::wstring ell = std::wstring(1, sep) + L"...";
      std::wstring head = fullPath.substr(0, parentSlash);
      // Try shortening head from the right at directory boundaries until head + "\..." + tail fits
      bool found = false;
      while (!head.empty()) {
        std::wstring cand = head + ell + tail;
        if (fits(cand)) {
          result = cand;
          found = true;
          break;
        }
        size_t cut = head.find_last_of(L"\\/");
        if (cut == std::wstring::npos || cut <= 2) break;
        head.resize(cut);
      }
      if (!found) {
        std::wstring root = (fullPath.size() >= 2 && fullPath[1] == L':')
                                ? fullPath.substr(0, 2)
                                : L"";
        std::wstring cand = root + ell + tail;
        if (fits(cand)) {
          result = cand;
        } else {
          wchar_t buf[1024] = {};
          wcsncpy(buf, fullPath.c_str(), 1023);
          PathCompactPathW(hdc, buf, maxPx);
          result = buf;
        }
      }
    } else {
      wchar_t buf[1024] = {};
      wcsncpy(buf, fullPath.c_str(), 1023);
      PathCompactPathW(hdc, buf, maxPx);
      result = buf;
    }
  }

  SelectObject(hdc, oldF);
  ReleaseDC(hEdit, hdc);
  return result;
}

void UpdateTargetFilesEditBox() {
  if (!g_app->hEditTargetFiles) return;
  auto targets = GetActiveTargetFiles();
  if (targets.empty()) {
    SetWindowTextW(g_app->hEditTargetFiles, L"");
  } else if (targets.size() == 1) {
    SetWindowTextW(g_app->hEditTargetFiles,
                   CompactDisplayPathW(Utf8ToWide(targets[0]), g_app->hEditTargetFiles).c_str());
  } else {
    std::string firstDir = DirNameUtf8(targets[0]);
    bool sameDir = !firstDir.empty();
    for (size_t i = 1; i < targets.size() && sameDir; ++i) {
      if (!PathsMatch(DirNameUtf8(targets[i]), firstDir)) sameDir = false;
    }
    wchar_t buf[512];
    if (sameDir) {
      std::wstring wDir = CompactDisplayPathW(Utf8ToWide(firstDir), g_app->hEditTargetFiles);
      if (g_app->settings.uiLang == UiLang::En) {
        swprintf(buf, 512, L"%ls (%zu files selected, batch)", wDir.c_str(), targets.size());
      } else if (g_app->settings.uiLang == UiLang::ZhCn) {
        swprintf(buf, 512, L"%ls（已选择 %zu 个文件，批量转换）", wDir.c_str(), targets.size());
      } else {
        swprintf(buf, 512, L"%ls（已選取 %zu 個檔案，批次轉換）", wDir.c_str(), targets.size());
      }
    } else {
      if (g_app->settings.uiLang == UiLang::En) {
        swprintf(buf, 512, L"%zu files selected (multiple folders, batch)", targets.size());
      } else if (g_app->settings.uiLang == UiLang::ZhCn) {
        swprintf(buf, 512, L"已选择 %zu 个文件（跨多个文件夹，批量转换）", targets.size());
      } else {
        swprintf(buf, 512, L"已選取 %zu 個檔案（跨多個資料夾，批次轉換）", targets.size());
      }
    }
    SetWindowTextW(g_app->hEditTargetFiles, buf);
  }
}

void PreviewSelectedFile() {
  const auto& s = SStr();
  std::string path;
  if (!g_app->droppedBatchFiles.empty()) {
    path = g_app->droppedBatchFiles[0];
  } else {
    int sel = static_cast<int>(SendMessageW(g_app->hListFiles, LB_GETCARETINDEX, 0, 0));
    auto sels = GetSelectedFileIndices();
    if (sels.empty()) {
      SetWindowTextW(g_app->hLblPreview, s.previewTitle);
      SetWindowTextW(g_app->hEditPreview, L"");
      return;
    }
    if (std::find(sels.begin(), sels.end(), sel) == sels.end()) sel = sels[0];
    if (sel < 0 || static_cast<size_t>(sel) >= g_app->filePaths.size()) {
      SetWindowTextW(g_app->hLblPreview, s.previewTitle);
      SetWindowTextW(g_app->hEditPreview, L"");
      return;
    }
    path = g_app->filePaths[sel];
  }

  FILE* fp = OpenFileUtf8(path, "rb");
  if (!fp) {
    SetWindowTextW(g_app->hLblPreview, s.previewOpenErr);
    SetWindowTextW(g_app->hEditPreview, L"");
    return;
  }
  std::vector<uint8_t> sample(65536);
  size_t got = std::fread(sample.data(), 1, sample.size(), fp);
  std::fclose(fp);
  sample.resize(got);

  DetectedEncoding det = DetectEncoding(sample.data(), sample.size());
  int inEncIdx = static_cast<int>(SendMessageW(g_app->hCbInEnc, CB_GETCURSEL, 0, 0));
  TextEncoding eff = det.encoding;
  size_t skipBom = det.bomBytes;
  if (inEncIdx > 0 && inEncIdx < kNumInEncs) {
    eff = kInEncValues[inEncIdx];
    skipBom = (eff == det.encoding) ? det.bomBytes : 0;
  }

  std::string utf8;
  try {
    utf8 = DecodeToUtf8(sample.data() + skipBom, sample.size() - skipBom, eff);
  } catch (...) {
    utf8 = WideToUtf8(s.previewDecodeErr);
  }

  std::wstring w = Utf8ToWide(utf8);
  std::wstring ten;
  int lines = 0;
  for (size_t i = 0; i < w.size() && lines < 18; ++i) {
    if (w[i] == L'\r') continue;
    if (w[i] == L'\n') {
      ten.append(L"\r\n");
      ++lines;
    } else {
      ten.push_back(w[i]);
    }
  }
  std::wstring lbl = std::wstring(s.previewTitle) + L" \x2027 " + Utf8ToWide(EncodingName(eff));
  if (det.hasBom && eff == det.encoding) lbl += L" (BOM)";
  WIN32_FILE_ATTRIBUTE_DATA fad{};
  if (GetFileAttributesExW(Utf8ToWide(path).c_str(), GetFileExInfoStandard, &fad)) {
    uint64_t fsize = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
    std::wstring dt = FormatFileTimeShortW(fad.ftLastWriteTime);
    lbl += L" \x2027 " + FormatBytesWithCommasW(fsize) + L" bytes";
    if (!dt.empty()) lbl += L" | " + dt;
  }
  SetWindowTextW(g_app->hLblPreview, lbl.c_str());
  SetWindowTextW(g_app->hEditPreview, ten.c_str());
}

void UpdateFileSelectionStatus() {
  UpdateTargetFilesEditBox();
  if (!g_app->hLblFileStatus || g_app->jobRunning.load()) return;
  if (g_app->hLblFileList) {
    SetWindowTextW(g_app->hLblFileList, SStr().fileListTitle);
  }
  if (!g_app->hasShareDir) {
    SetWindowTextW(g_app->hLblFileStatus, SStr().noShareWarn);
    return;
  }
  size_t total = g_app->filePaths.size();
  auto targets = GetActiveTargetFiles();
  wchar_t buf[320];
  if (!g_app->droppedBatchFiles.empty()) {
    if (targets.size() == 1) {
      swprintf(buf, 320, L"%ls", Utf8ToWide(BaseNameUtf8(targets[0])).c_str());
    } else if (g_app->settings.uiLang == UiLang::En) {
      swprintf(buf, 320, L"Batch target: %zu dropped/selected file(s).", targets.size());
    } else if (g_app->settings.uiLang == UiLang::ZhCn) {
      swprintf(buf, 320, L"批次目标：已加入 %zu 个文件（左侧保留文件夹清单）。", targets.size());
    } else {
      swprintf(buf, 320, L"批次目標：已加入 %zu 個檔案（左側保留資料夾清單）。", targets.size());
    }
    SetWindowTextW(g_app->hLblFileStatus, buf);
    return;
  }
  if (total == 0) {
    SetWindowTextW(g_app->hLblFileStatus, SStr().fileInitHint);
    return;
  }
  if (g_app->settings.uiLang == UiLang::En) {
    swprintf(buf, 320, L"Listed %zu file(s), %zu selected (Ctrl/Shift multi-select; adds _mode suffix).", total, targets.size());
  } else if (g_app->settings.uiLang == UiLang::ZhCn) {
    swprintf(buf, 320, L"共列出 %zu 个文件，已选 %zu 个（支持 Ctrl/Shift 多选，输出自动加后缀）。", total, targets.size());
  } else {
    swprintf(buf, 320, L"共列出 %zu 個檔案，已選 %zu 個（支援 Ctrl/Shift 多選，輸出自動加後綴）。", total, targets.size());
  }
  SetWindowTextW(g_app->hLblFileStatus, buf);
}

void AddFilePath(const std::string& path, bool selectAdded, uint64_t fsize = 0, FILETIME mtime = {}, bool hasMeta = false) {
  if (!hasMeta && !IsRegularFileUtf8(path)) return;
  for (size_t i = 0; i < g_app->filePaths.size(); ++i) {
    if (PathsMatch(g_app->filePaths[i], path)) {
      if (selectAdded) SendMessageW(g_app->hListFiles, LB_SETSEL, TRUE, static_cast<LPARAM>(i));
      return;
    }
  }
  if (!hasMeta) {
    WIN32_FILE_ATTRIBUTE_DATA fad{};
    if (GetFileAttributesExW(Utf8ToWide(path).c_str(), GetFileExInfoStandard, &fad)) {
      fsize = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
      mtime = fad.ftLastWriteTime;
    }
  }
  g_app->filePaths.push_back(path);
  g_app->fileSizes.push_back(fsize);
  g_app->fileMtimes.push_back(mtime);
  std::wstring base = Utf8ToWide(BaseNameUtf8(path));
  int idx = static_cast<int>(SendMessageW(g_app->hListFiles, LB_ADDSTRING, 0,
                                          reinterpret_cast<LPARAM>(base.c_str())));
  if (selectAdded && idx >= 0) {
    SendMessageW(g_app->hListFiles, LB_SETSEL, TRUE, idx);
    SendMessageW(g_app->hListFiles, LB_SETCARETINDEX, idx, FALSE);
  }
}

void UpdateSortButtons() {
  if (!g_app || !g_app->hBtnSortName || !g_app->hBtnSortSize) return;
  const wchar_t* arrow = g_app->fileSortAsc ? L" ▲" : L" ▼";
  std::wstring nameLbl, sizeLbl;
  if (g_app->settings.uiLang == UiLang::En) {
    nameLbl = L"Name";
    sizeLbl = L"Size";
  } else if (g_app->settings.uiLang == UiLang::ZhCn) {
    nameLbl = L"名称";
    sizeLbl = L"大小";
  } else {
    nameLbl = L"名稱";
    sizeLbl = L"大小";
  }
  if (g_app->fileSortMode == 0) nameLbl += arrow;
  else sizeLbl += arrow;
  SetWindowTextW(g_app->hBtnSortName, nameLbl.c_str());
  SetWindowTextW(g_app->hBtnSortSize, sizeLbl.c_str());
}

void ScanCurrentDirFiles() {
  std::string dir = g_app->currentDir.empty() ? g_app->exeDir : g_app->currentDir;
  if (dir.empty()) return;
  g_app->currentDir = dir;

  std::set<std::string> savedSel;
  std::string savedCaret;
  int savedTop = static_cast<int>(SendMessageW(g_app->hListFiles, LB_GETTOPINDEX, 0, 0));
  if (savedTop < 0) savedTop = 0;
  int oldCount = static_cast<int>(g_app->filePaths.size());
  if (oldCount > 0) {
    int caretIdx = static_cast<int>(SendMessageW(g_app->hListFiles, LB_GETCARETINDEX, 0, 0));
    if (caretIdx >= 0 && caretIdx < oldCount) {
      savedCaret = ToLowerAscii(g_app->filePaths[caretIdx]);
    }
    int selCount = static_cast<int>(SendMessageW(g_app->hListFiles, LB_GETSELCOUNT, 0, 0));
    if (selCount > 0) {
      std::vector<int> selIndices(static_cast<size_t>(selCount));
      int got = static_cast<int>(SendMessageW(g_app->hListFiles, LB_GETSELITEMS,
                                              static_cast<WPARAM>(selCount),
                                              reinterpret_cast<LPARAM>(selIndices.data())));
      for (int i = 0; i < got; ++i) {
        int idx = selIndices[i];
        if (idx >= 0 && idx < oldCount) {
          savedSel.insert(ToLowerAscii(g_app->filePaths[idx]));
        }
      }
    }
  }

  g_app->filePaths.clear();
  g_app->fileSizes.clear();
  g_app->fileMtimes.clear();
  SendMessageW(g_app->hListFiles, LB_RESETCONTENT, 0, 0);

  auto exts = ParseExtList(g_app->settings.fileExts);
  std::set<std::string> extSet(exts.begin(), exts.end());
  struct FoundEntry {
    std::string path;
    uint64_t size;
    FILETIME mtime;
  };
  std::vector<FoundEntry> found;

  std::wstring pat = Utf8ToWide(dir + "\\*");
  WIN32_FIND_DATAW fd{};
  HANDLE h = FindFirstFileW(pat.c_str(), &fd);
  if (h != INVALID_HANDLE_VALUE) {
    do {
      if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
      std::string name = WideToUtf8(fd.cFileName);
      size_t dot = name.find_last_of('.');
      if (dot == std::string::npos) continue;
      std::string ext = ToLowerAscii(name.substr(dot));
      if (extSet.count(ext)) {
        uint64_t fsz = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
        found.push_back({dir + "\\" + name, fsz, fd.ftLastWriteTime});
      }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
  }
  std::sort(found.begin(), found.end(), [](const FoundEntry& a, const FoundEntry& b) {
    if (g_app->fileSortMode == 1) {
      if (a.size != b.size) {
        return g_app->fileSortAsc ? (a.size < b.size) : (a.size > b.size);
      }
      return a.path < b.path;
    }
    return g_app->fileSortAsc ? (a.path < b.path) : (a.path > b.path);
  });
  for (const auto& e : found) AddFilePath(e.path, false, e.size, e.mtime, true);

  bool restoredAny = false;
  int restoredCaret = -1;
  if (!g_app->filePaths.empty() && g_app->droppedBatchFiles.empty()) {
    for (int i = 0; i < static_cast<int>(g_app->filePaths.size()); ++i) {
      std::string key = ToLowerAscii(g_app->filePaths[i]);
      if (savedSel.count(key)) {
        SendMessageW(g_app->hListFiles, LB_SETSEL, TRUE, i);
        restoredAny = true;
      }
      if (!savedCaret.empty() && key == savedCaret) {
        restoredCaret = i;
      }
    }
    if (restoredAny) {
      if (restoredCaret >= 0) {
        SendMessageW(g_app->hListFiles, LB_SETCARETINDEX, restoredCaret, FALSE);
      }
      int maxTop = static_cast<int>(g_app->filePaths.size()) - 1;
      SendMessageW(g_app->hListFiles, LB_SETTOPINDEX, std::min(savedTop, maxTop), 0);
    } else {
      SendMessageW(g_app->hListFiles, LB_SETSEL, TRUE, 0);
      SendMessageW(g_app->hListFiles, LB_SETCARETINDEX, 0, FALSE);
      SendMessageW(g_app->hListFiles, LB_SETTOPINDEX, 0, 0);
    }
  } else {
    SendMessageW(g_app->hListFiles, LB_SETTOPINDEX, 0, 0);
  }
  PreviewSelectedFile();
  UpdateFileSelectionStatus();
}

void StartFileConversionJob() {
  const auto& s = SStr();
  if (g_app->jobRunning.load()) return;
  if (!g_app->hasShareDir) {
    SetWindowTextW(g_app->hLblFileStatus, s.noShareWarn);
    return;
  }
  std::vector<std::string> files = GetActiveTargetFiles();
  if (files.empty()) {
    SetWindowTextW(g_app->hLblFileStatus, s.selectFilesHint);
    return;
  }

  std::string cfgId = CurrentConfigId();
  RecordMruMode(cfgId);
  GuiSettings st = g_app->settings;
  auto searchDirs = g_app->searchDirs;
  int inEncIdx = std::clamp<int>(static_cast<int>(SendMessageW(g_app->hCbInEnc, CB_GETCURSEL, 0, 0)), 0, kNumInEncs - 1);
  int outEncIdx = std::clamp<int>(static_cast<int>(SendMessageW(g_app->hCbOutEnc, CB_GETCURSEL, 0, 0)), 0, kNumOutEncs - 1);
  TextEncoding inEnc = kInEncValues[inEncIdx];
  TextEncoding outEnc = kOutEncValues[outEncIdx];
  bool outBomExplicit = kOutEncBom[outEncIdx];
  HWND hwnd = g_app->hwnd;
  size_t numThreads = ResolveThreadCount(st.threadMode);
  UiLang lang = st.uiLang;

  g_app->jobRunning.store(true);
  g_app->cancelFlag.store(false);
  EnableWindow(g_app->hBtnStartFile, FALSE);
  EnableWindow(g_app->hBtnCancelFile, TRUE);
  SendMessageW(g_app->hProgress, PBM_SETRANGE32, 0, 1000);
  SendMessageW(g_app->hProgress, PBM_SETPOS, 0, 0);
  SetWindowTextW(g_app->hLblFileStatus, s.loadingDict);

  if (g_app->worker.joinable()) g_app->worker.join();
  g_app->worker = std::thread([=]() {
    FileJobResult res;
    const char* stage = "LoadConfig";
    try {
      ConfigOptions opts = BuildConfigOptionsFromSettings(st);
      std::string cfgPath = ConverterEngine::ResolveConfigWithVirtualFallback(cfgId, searchDirs, opts, nullptr);
      auto engine = ConverterEngine::LoadFromFile(cfgPath, searchDirs, opts);

      double totalFileSec = 0.0;
      for (size_t i = 0; i < files.size(); ++i) {
        if (g_app->cancelFlag.load()) { res.cancelled = true; break; }
        auto tFileStart = std::chrono::steady_clock::now();
        stage = "OutPath";
        const std::string& inPath = files[i];
        std::string outPath = MakeUniqueOutPath(inPath, cfgId);
        auto writeFileLog = [&](uint64_t bytes, const char* status) {
          double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - tFileStart).count();
          totalFileSec += dt;
          char secBuf[32];
          std::snprintf(secBuf, sizeof(secBuf), "%.2f", dt);
          AppendLogIfEnabled(cfgId + " | " + BaseNameUtf8(inPath) + " -> " + BaseNameUtf8(outPath) +
                             " (" + std::to_string(bytes) + " bytes) | " + secBuf + " s | " + status);
        };
        size_t slash = outPath.find_last_of("\\/");
        res.lastOutDir = Utf8ToWide(slash == std::string::npos ? "." : outPath.substr(0, slash));

        stage = "Stat";
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        uint64_t totalSize = 0;
        if (GetFileAttributesExW(Utf8ToWide(inPath).c_str(), GetFileExInfoStandard, &fad)) {
          totalSize = (static_cast<uint64_t>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
        }

        stage = "OpenFile";
        FILE* fin = OpenFileUtf8(inPath, "rb");
        if (!fin) {
          ++res.failed;
          writeFileLog(totalSize, "FAIL");
          continue;
        }
        FILE* fout = OpenFileUtf8(outPath, "wb");
        if (!fout) {
          std::fclose(fin);
          ++res.failed;
          writeFileLog(totalSize, "FAIL");
          continue;
        }

        stage = "DetectEnc";
        uint8_t sample[65536];
        size_t got = std::fread(sample, 1, sizeof(sample), fin);
        std::fseek(fin, 0, SEEK_SET);
        DetectedEncoding det{};
        if (inEnc == TextEncoding::Auto) {
          det = DetectEncoding(sample, got);
        } else {
          det.encoding = inEnc;
          if (inEnc == TextEncoding::Utf8 && got >= 3 && sample[0] == 0xEF && sample[1] == 0xBB && sample[2] == 0xBF) {
            det.hasBom = true; det.bomBytes = 3;
          } else if (inEnc == TextEncoding::Utf16Le && got >= 2 && sample[0] == 0xFF && sample[1] == 0xFE) {
            det.hasBom = true; det.bomBytes = 2;
          } else if (inEnc == TextEncoding::Utf16Be && got >= 2 && sample[0] == 0xFE && sample[1] == 0xFF) {
            det.hasBom = true; det.bomBytes = 2;
          }
        }
        TextEncoding effOut = (outEnc == TextEncoding::Same) ? det.encoding : outEnc;
        bool needInTrans = (det.encoding != TextEncoding::Utf8);
        bool needOutTrans = (effOut != TextEncoding::Utf8);
        bool writeBom = (outEnc == TextEncoding::Same) ? det.hasBom : outBomExplicit;

        stage = "TranscodeIn";
        FILE* convIn = fin;
        FILE* tmpIn = nullptr;
        if (needInTrans) {
          tmpIn = OpenTempFilePortable();
          if (tmpIn) {
            TranscodeFileToUtf8(fin, det.encoding, det.bomBytes, tmpIn);
            std::fseek(tmpIn, 0, SEEK_SET);
            convIn = tmpIn;
          }
        } else if (det.bomBytes > 0) {
          std::fseek(fin, static_cast<long>(det.bomBytes), SEEK_SET);
        }

        FILE* convOut = fout;
        FILE* tmpOut = nullptr;
        if (needOutTrans) {
          tmpOut = OpenTempFilePortable();
          if (tmpOut) convOut = tmpOut;
        } else if (writeBom && effOut == TextEncoding::Utf8) {
          std::fwrite("\xEF\xBB\xBF", 1, 3, fout);
        }

        stage = "Convert";
        auto tFile0 = std::chrono::steady_clock::now();
        StreamOptions sopts;
        sopts.numThreads = numThreads;
        sopts.chunkTargetBytes = static_cast<size_t>(st.chunkKb) * 1024;
        sopts.cancelFlag = &g_app->cancelFlag;
        sopts.totalBytesHint = totalSize;
        sopts.progressCb = [&](uint64_t done, uint64_t total) {
          double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - tFile0).count();
          double mbps = dt > 0.001 ? (done / (1024.0 * 1024.0)) / dt : 0.0;
          std::lock_guard<std::mutex> lk(g_app->uiMu);
          g_app->latestProg.fileIdx = i;
          g_app->latestProg.totalFiles = files.size();
          g_app->latestProg.bytesDone = done;
          g_app->latestProg.bytesTotal = total;
          g_app->latestProg.mbPerSec = mbps;
          wchar_t msg[256];
          swprintf(msg, 256, L"(%zu/%zu) %ls / %ls (%.1f MB/s)",
                   i + 1, files.size(), FormatBytesW(done).c_str(), FormatBytesW(total).c_str(), mbps);
          g_app->latestProg.statusText = msg;
          PostMessageW(hwnd, WM_APP_PROGRESS, 0, 0);
        };

        StreamStats stats = ConvertStreamParallel(*engine, convIn, convOut, sopts);
        stage = "TranscodeOut";
        if (!stats.cancelled && needOutTrans && tmpOut) {
          std::fflush(tmpOut);
          std::fseek(tmpOut, 0, SEEK_SET);
          TranscodeFileFromUtf8(tmpOut, effOut, writeBom, fout);
        }

        if (tmpOut) std::fclose(tmpOut);
        if (tmpIn) std::fclose(tmpIn);
        std::fclose(fin);
        std::fclose(fout);

        if (stats.cancelled) {
          RemoveFileUtf8(outPath);
          stage = "Log";
          writeFileLog(stats.inputBytes, "CANCEL");
          res.cancelled = true;
          break;
        }
        ++res.succeeded;
        {
          std::lock_guard<std::mutex> lk(g_app->uiMu);
          g_app->pendingNewOutputs.push_back(outPath);
        }
        stage = "Log";
        writeFileLog(stats.inputBytes > 0 ? stats.inputBytes : totalSize, "OK");
      }
      res.elapsedSec = totalFileSec;
      wchar_t buf[256];
      std::wstring cfgIdW = Utf8ToWide(cfgId);
      if (lang == UiLang::En) {
        if (res.cancelled) swprintf(buf, 256, L"Cancelled (%zu ok, %zu failed).", res.succeeded, res.failed);
        else swprintf(buf, 256, L"Done! %zu ok, %zu failed | %.2f s (_%ls suffix added)", res.succeeded, res.failed, res.elapsedSec, cfgIdW.c_str());
      } else if (lang == UiLang::ZhCn) {
        if (res.cancelled) swprintf(buf, 256, L"已取消（已完成 %zu 个，失败 %zu 个）。", res.succeeded, res.failed);
        else swprintf(buf, 256, L"完成！成功 %zu 个，失败 %zu 个 ｜ 耗时 %.2f 秒（后缀 _%ls）", res.succeeded, res.failed, res.elapsedSec, cfgIdW.c_str());
      } else {
        if (res.cancelled) swprintf(buf, 256, L"已取消（已完成 %zu 檔，失敗 %zu 檔）。", res.succeeded, res.failed);
        else swprintf(buf, 256, L"完成！成功 %zu 檔，失敗 %zu 檔 ｜ 耗時 %.2f 秒（後綴 _%ls）", res.succeeded, res.failed, res.elapsedSec, cfgIdW.c_str());
      }
      res.summary = buf;
    } catch (const std::exception& e) {
      res.summary = std::wstring(Tr(lang).loadFailed) + L"[" + Utf8ToWide(stage) + L"] " + Utf8ToWide(e.what());
    }
    {
      std::lock_guard<std::mutex> lk(g_app->uiMu);
      g_app->latestResult = std::move(res);
    }
    PostMessageW(hwnd, WM_APP_CONVERT_DONE, 0, 0);
  });
}

void ApplyUiLanguage() {
  const auto& s = SStr();
  SetWindowTextW(g_app->hTabFiles, s.tabFiles);
  SetWindowTextW(g_app->hTabText, s.tabText);
  SetWindowTextW(g_app->hBtnSettings, s.settings);
  SetWindowTextW(g_app->hLblSrc, s.src);
  SetWindowTextW(g_app->hLblDst, s.dst);
  SetWindowTextW(g_app->hChkPhrases, s.phrases);
  SetWindowTextW(g_app->hChkJieba, s.jieba);
  SetWindowTextW(g_app->hLblCfg, s.mode);
  SetWindowTextW(g_app->hLblMru, s.recent);
  SetWindowTextW(g_app->hLblSealHint, s.sealHint);

  int si = CurrentSrcLangIdx();
  int di = CurrentDstLangIdx();
  PopulateSourceCombo(si);
  PopulateTargetCombo(CurrentSrcLangIdx(), di);

  SetWindowTextW(g_app->hBtnAddFiles, s.addFiles);
  SetWindowTextW(g_app->hBtnClearFiles, s.clearList);
  SetWindowTextW(g_app->hBtnRefreshFiles, s.refresh);
  SetWindowTextW(g_app->hLblTargetFiles, s.targetFilesTitle);
  SetWindowTextW(g_app->hLblInEnc, s.inEnc);
  SetWindowTextW(g_app->hLblOutEnc, s.outEnc);
  int inEi = static_cast<int>(SendMessageW(g_app->hCbInEnc, CB_GETCURSEL, 0, 0));
  int outEi = static_cast<int>(SendMessageW(g_app->hCbOutEnc, CB_GETCURSEL, 0, 0));
  const wchar_t* inLabels[] = {s.encAuto, L"UTF-8", L"UTF-16 LE", L"UTF-16 BE", L"Big5", L"GBK", L"GB18030", L"Shift_JIS", L"EUC-JP", L"ISO-2022-JP"};
  const wchar_t* outLabels[] = {s.encSame, s.encUtf8NoBom, s.encUtf8Bom, L"UTF-16 LE", L"UTF-16 BE", L"Big5", L"GBK", L"GB18030", L"Shift_JIS"};
  SendMessageW(g_app->hCbInEnc, CB_RESETCONTENT, 0, 0);
  SendMessageW(g_app->hCbOutEnc, CB_RESETCONTENT, 0, 0);
  for (int i = 0; i < kNumInEncs; ++i) SendMessageW(g_app->hCbInEnc, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(inLabels[i]));
  for (int i = 0; i < kNumOutEncs; ++i) SendMessageW(g_app->hCbOutEnc, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(outLabels[i]));
  SendMessageW(g_app->hCbInEnc, CB_SETCURSEL, std::max(0, inEi), 0);
  SendMessageW(g_app->hCbOutEnc, CB_SETCURSEL, std::max(0, outEi), 0);

  SetWindowTextW(g_app->hBtnStartFile, s.startConv);
  SetWindowTextW(g_app->hBtnCancelFile, s.cancel);
  SetWindowTextW(g_app->hBtnOpenDir, s.openDir);
  SetWindowTextW(g_app->hLblLang, s.langLbl);
  SetWindowTextW(g_app->hLblFileList, s.fileListTitle);
  UpdateSortButtons();
  SetWindowTextW(g_app->hChkWriteLogMain, s.logShort);
  SendMessageW(g_app->hChkWriteLogMain, BM_SETCHECK, g_app->settings.writeLog ? BST_CHECKED : BST_UNCHECKED, 0);

  EnableWindow(g_app->hBtnStartFile, (g_app->hasShareDir && !g_app->jobRunning.load()) ? TRUE : FALSE);
  EnableWindow(g_app->hBtnConvertNow, g_app->hasShareDir ? TRUE : FALSE);

  SetWindowTextW(g_app->hLblInText, s.inTextTitle);
  SetWindowTextW(g_app->hBtnPasteIn, s.paste);
  SetWindowTextW(g_app->hBtnCopyIn, g_app->copyInFlash ? s.copied : s.copy);
  SetWindowTextW(g_app->hBtnClearIn, s.clear);
  SetWindowTextW(g_app->hLblOutText, s.outTextTitle);
  SetWindowTextW(g_app->hBtnCopyOut, g_app->copyOutFlash ? s.copied : s.copy);
  if (g_app->hCbOutFont && SendMessageW(g_app->hCbOutFont, CB_GETCOUNT, 0, 0) > 0) {
    LRESULT curSel = SendMessageW(g_app->hCbOutFont, CB_GETCURSEL, 0, 0);
    SendMessageW(g_app->hCbOutFont, CB_DELETESTRING, 0, 0);
    SendMessageW(g_app->hCbOutFont, CB_INSERTSTRING, 0, reinterpret_cast<LPARAM>(DefaultFontLabel()));
    SendMessageW(g_app->hCbOutFont, CB_SETCURSEL, (curSel >= 0) ? curSel : 0, 0);
  }
  if (g_app->hCbOutFontSize && SendMessageW(g_app->hCbOutFontSize, CB_GETCOUNT, 0, 0) > 0) {
    LRESULT curSel = SendMessageW(g_app->hCbOutFontSize, CB_GETCURSEL, 0, 0);
    SendMessageW(g_app->hCbOutFontSize, CB_DELETESTRING, 0, 0);
    SendMessageW(g_app->hCbOutFontSize, CB_INSERTSTRING, 0, reinterpret_cast<LPARAM>(DefaultFontSizeLabel()));
    SendMessageW(g_app->hCbOutFontSize, CB_SETCURSEL, (curSel >= 0) ? curSel : 0, 0);
  }
  SetWindowTextW(g_app->hBtnSwapText, s.swap);
  SetWindowTextW(g_app->hChkLive, s.liveConv);
  SetWindowTextW(g_app->hBtnConvertNow, s.convertNow);
  SetWindowTextW(g_app->hChkDiff, s.showDiff);
  SetWindowTextW(g_app->hChkSegView, s.showSeg);
  SetWindowTextW(g_app->hChkCandidates, s.showCand);
  SetWindowTextW(g_app->hLblTextStatus, g_app->hasShareDir ? s.textInitHint : s.noShareWarn);

  g_app->openccVersionLabel = ProbeOpenccVersionReadOnly(g_app->exeDir, g_app->searchDirs);
  SetWindowTextW(g_app->hLblOpenccVer, g_app->openccVersionLabel.c_str());
  UpdateSegViewAvailability();
  PreviewSelectedFile();
  UpdateFileSelectionStatus();
  InvalidateRect(g_app->hwnd, nullptr, TRUE);
}

void ShowTab(int tab) {
  g_app->activeTab = tab;
  int fShow = (tab == 0) ? SW_SHOW : SW_HIDE;
  int tShow = (tab == 1) ? SW_SHOW : SW_HIDE;

  HWND fileCtrls[] = {
      g_app->hLblTargetFiles, g_app->hEditTargetFiles,
      g_app->hBtnAddFiles, g_app->hBtnClearFiles, g_app->hBtnRefreshFiles, g_app->hLblFileList,
      g_app->hBtnSortName, g_app->hBtnSortSize, g_app->hListFiles,
      g_app->hLblPreview, g_app->hEditPreview,
      g_app->hLblInEnc, g_app->hCbInEnc, g_app->hLblOutEnc, g_app->hCbOutEnc,
      g_app->hBtnStartFile, g_app->hBtnCancelFile, g_app->hBtnOpenDir,
      g_app->hProgress, g_app->hChkWriteLogMain, g_app->hLblFileStatus};
  for (HWND h : fileCtrls) ShowWindow(h, fShow);

  bool segVis = (tab == 1) && (SendMessageW(g_app->hChkSegView, BM_GETCHECK, 0, 0) == BST_CHECKED);
  HWND textCtrls[] = {
      g_app->hLblInText, g_app->hBtnPasteIn, g_app->hBtnCopyIn, g_app->hBtnClearIn, g_app->hEditInText,
      g_app->hLblOutText, g_app->hCbOutFont, g_app->hCbOutFontSize, g_app->hBtnCopyOut, g_app->hBtnSwapText, g_app->hEditOutText,
      g_app->hChkLive, g_app->hBtnConvertNow, g_app->hChkDiff, g_app->hChkSegView,
      g_app->hChkCandidates, g_app->hLblTextStatus};
  for (HWND h : textCtrls) ShowWindow(h, tShow);
  ShowWindow(g_app->hEditSegView, segVis ? SW_SHOW : SW_HIDE);
  if (g_app->hScrollIn) {
    ShowWindow(g_app->hScrollIn, (tab == 1 && g_app->inBuf.active) ? SW_SHOW : SW_HIDE);
  }
  if (g_app->sealViewActive && g_app->hSealView) {
    ShowWindow(g_app->hEditOutText, SW_HIDE);
    if (g_app->hScrollOut) ShowWindow(g_app->hScrollOut, SW_HIDE);
    ShowWindow(g_app->hSealView, (tab == 1) ? SW_SHOW : SW_HIDE);
  } else {
    if (g_app->hSealView) ShowWindow(g_app->hSealView, SW_HIDE);
    if (g_app->hScrollOut) {
      ShowWindow(g_app->hScrollOut, (tab == 1 && g_app->outBuf.active) ? SW_SHOW : SW_HIDE);
    }
  }

  SetClassLongPtrW(g_app->hwnd, GCLP_HBRBACKGROUND, reinterpret_cast<LONG_PTR>(CurBgBrush()));
  RedrawWindow(g_app->hwnd, nullptr, nullptr,
               RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
}

void LayoutControls(int w, int h) {
  int m = S(16);
  int cw = std::max(S(700), w - m * 2);

  // Header
  int y = S(12);
  MoveWindow(g_app->hTabFiles, m + S(200), y, S(126), S(36), TRUE);
  MoveWindow(g_app->hTabText, m + S(334), y, S(126), S(36), TRUE);
  MoveWindow(g_app->hBtnHelp, w - m - S(38), y, S(38), S(36), TRUE);
  MoveWindow(g_app->hBtnSettings, w - m - S(124), y, S(80), S(36), TRUE);
  MoveWindow(g_app->hCbUiLang, w - m - S(236), y + S(3), S(106), S(180), TRUE);
  MoveWindow(g_app->hLblLang, w - m - S(290), y + S(7), S(48), S(24), TRUE);

  // Shared Mode Bar (labels SS_RIGHT, tight to dropdowns, room for Hong Kong (hk) & tw2sp_jieba)
  int modeY = S(66);
  int mx = m + S(6);
  MoveWindow(g_app->hLblSrc, mx, modeY + S(5), S(48), S(24), TRUE); mx += S(52);
  MoveWindow(g_app->hCbSrc, mx, modeY, S(146), S(240), TRUE); mx += S(150);
  RECT cbRc{};
  GetWindowRect(g_app->hCbSrc, &cbRc);
  int cbH = std::max(S(24), static_cast<int>(cbRc.bottom - cbRc.top));
  MoveWindow(g_app->hBtnSwapLang, mx, modeY, S(34), cbH, TRUE); mx += S(38);
  MoveWindow(g_app->hLblDst, mx, modeY + S(5), S(44), S(24), TRUE); mx += S(48);
  MoveWindow(g_app->hCbDst, mx, modeY, S(146), S(240), TRUE); mx += S(152);
  MoveWindow(g_app->hChkPhrases, mx, modeY + S(3), S(136), S(24), TRUE); mx += S(140);
  MoveWindow(g_app->hChkJieba, mx, modeY + S(3), S(136), S(24), TRUE); mx += S(140);
  MoveWindow(g_app->hLblCfg, mx, modeY + S(5), S(42), S(24), TRUE); mx += S(46);
  int cfgRem = (w - m - S(10)) - mx;
  int cfgW = std::clamp(cfgRem, S(145), S(168));
  MoveWindow(g_app->hCbConfig, mx, modeY, cfgW, S(280), TRUE);
  MoveWindow(g_app->hLblSealHint, m + S(10), modeY + S(32), cw - S(20), S(20), TRUE);

  // Recent 6 (MRU) Quick Bar
  int mruY = S(132);
  MoveWindow(g_app->hLblMru, m + S(2), mruY + S(4), S(62), S(22), TRUE);
  int mruX = m + S(66);
  int mruGap = S(6);
  int pillW = std::max(S(96), (cw - S(66) - mruGap * (kMruCount - 1)) / kMruCount);
  for (int i = 0; i < kMruCount; ++i) {
    MoveWindow(g_app->hBtnMru[i], mruX + i * (pillW + mruGap), mruY, pillW, S(28), TRUE);
  }

  // Content area bounds
  int topY = S(168);
  int footerH = S(34);
  int botY = h - footerH - S(8);
  int bodyH = std::max(S(260), botY - topY);

  // File Tab layout (OpenCC_GUI-style target row + upper-right encoding dropdowns)
  {
    int fy = topY + S(2);
    int lblInW = S(108), cbInW = S(140), lblOutW = S(120), cbOutW = S(170);
    int encTotalW = lblInW + S(4) + cbInW + S(14) + lblOutW + S(4) + cbOutW;
    int targetLblW = std::max(S(220), cw - encTotalW - S(10));
    MoveWindow(g_app->hLblTargetFiles, m, fy + S(5), targetLblW, S(22), TRUE);

    int ex = w - m - encTotalW;
    MoveWindow(g_app->hLblInEnc, ex, fy + S(5), lblInW, S(22), TRUE); ex += lblInW + S(4);
    MoveWindow(g_app->hCbInEnc, ex, fy, cbInW, S(240), TRUE); ex += cbInW + S(14);
    MoveWindow(g_app->hLblOutEnc, ex, fy + S(5), lblOutW, S(22), TRUE); ex += lblOutW + S(4);
    MoveWindow(g_app->hCbOutEnc, ex, fy, cbOutW, S(240), TRUE);

    int rowY = fy + S(32);
    int bRefW = S(96), bAddW = S(86), bClrW = S(68), bGap = S(6);
    int rightBtnsW = bClrW + bGap + bAddW + bGap + bRefW;
    int editW = std::max(S(200), cw - rightBtnsW - S(8));
    MoveWindow(g_app->hEditTargetFiles, m, rowY + S(1), editW, S(28), TRUE);
    int bx = m + editW + S(8);
    MoveWindow(g_app->hBtnClearFiles, bx, rowY, bClrW, S(30), TRUE); bx += bClrW + bGap;
    MoveWindow(g_app->hBtnAddFiles, bx, rowY, bAddW, S(30), TRUE); bx += bAddW + bGap;
    MoveWindow(g_app->hBtnRefreshFiles, bx, rowY, bRefW, S(30), TRUE);

    int midY = rowY + S(40);
    int midH = std::max(S(160), bodyH - S(150));
    int gap = S(12);
    int leftW = (cw - gap) / 2;
    int rightX = m + leftW + gap;
    int rightW = cw - leftW - gap;
    const int sortSizeW = S(62);
    const int sortNameW = S(66);
    const int sortGap = S(4);
    const int lblW = std::max(S(100), leftW - sortNameW - sortSizeW - sortGap * 2);
    MoveWindow(g_app->hLblFileList, m, midY, lblW, S(22), TRUE);
    MoveWindow(g_app->hBtnSortName, m + leftW - sortSizeW - sortGap - sortNameW, midY - S(1), sortNameW, S(22), TRUE);
    MoveWindow(g_app->hBtnSortSize, m + leftW - sortSizeW, midY - S(1), sortSizeW, S(22), TRUE);
    MoveWindow(g_app->hListFiles, m, midY + S(26), leftW, midH - S(26), TRUE);
    MoveWindow(g_app->hLblPreview, rightX, midY, rightW, S(22), TRUE);
    MoveWindow(g_app->hEditPreview, rightX, midY + S(26), rightW, midH - S(26), TRUE);

    int actY = midY + midH + S(10);
    MoveWindow(g_app->hBtnStartFile, m, actY, S(142), S(36), TRUE);
    MoveWindow(g_app->hBtnCancelFile, m + S(152), actY, S(92), S(36), TRUE);
    MoveWindow(g_app->hBtnOpenDir, m + S(254), actY, S(148), S(36), TRUE);
    MoveWindow(g_app->hProgress, m + S(416), actY + S(7), std::max(S(120), cw - S(416)), S(22), TRUE);
    MoveWindow(g_app->hLblFileStatus, m, actY + S(42), std::max(S(200), cw - S(88)), S(22), TRUE);
    MoveWindow(g_app->hChkWriteLogMain, w - m - S(80), actY + S(40), S(80), S(24), TRUE);
  }

  // Text Tab layout
  {
    int ty = topY + S(2);
    int halfW = (cw - S(12)) / 2;
    int rx = m + halfW + S(12);
    int sbW = GetSystemMetrics(SM_CXVSCROLL);
    bool showSeg = (SendMessageW(g_app->hChkSegView, BM_GETCHECK, 0, 0) == BST_CHECKED);
    int segH = showSeg ? S(96) : 0;
    int edY = ty + S(34);
    int edH = std::max(S(140), bodyH - S(116) - (showSeg ? segH + S(8) : 0));

    MoveWindow(g_app->hLblInText, m, ty + S(6), std::max(S(120), halfW - S(224)), S(22), TRUE);
    MoveWindow(g_app->hBtnClearIn, m + halfW - S(68), ty, S(68), S(28), TRUE);
    MoveWindow(g_app->hBtnCopyIn, m + halfW - S(142), ty, S(68), S(28), TRUE);
    MoveWindow(g_app->hBtnPasteIn, m + halfW - S(216), ty, S(68), S(28), TRUE);
    if (g_app->inBuf.active && g_app->hScrollIn) {
      MoveWindow(g_app->hEditInText, m, edY, halfW - sbW, edH, TRUE);
      MoveWindow(g_app->hScrollIn, m + halfW - sbW, edY, sbW, edH, TRUE);
    } else {
      MoveWindow(g_app->hEditInText, m, edY, halfW, edH, TRUE);
    }

    int fontSzW = S(66);
    int fontSzX = rx + halfW - S(174) - fontSzW;
    int fontCbW = std::min(S(164), std::max(S(96), halfW - S(368)));
    int fontCbX = fontSzX - S(6) - fontCbW;
    MoveWindow(g_app->hLblOutText, rx, ty + S(6), std::max(S(80), fontCbX - rx - S(6)), S(22), TRUE);
    if (g_app->hCbOutFont) {
      MoveWindow(g_app->hCbOutFont, fontCbX, ty + S(1), fontCbW, S(240), TRUE);
    }
    if (g_app->hCbOutFontSize) {
      MoveWindow(g_app->hCbOutFontSize, fontSzX, ty + S(1), fontSzW, S(160), TRUE);
    }
    MoveWindow(g_app->hBtnSwapText, rx + halfW - S(92), ty, S(92), S(28), TRUE);
    MoveWindow(g_app->hBtnCopyOut, rx + halfW - S(166), ty, S(68), S(28), TRUE);
    if (g_app->outBuf.active && g_app->hScrollOut) {
      MoveWindow(g_app->hEditOutText, rx, edY, halfW - sbW, edH, TRUE);
      MoveWindow(g_app->hScrollOut, rx + halfW - sbW, edY, sbW, edH, TRUE);
    } else {
      MoveWindow(g_app->hEditOutText, rx, edY, halfW, edH, TRUE);
    }
    if (g_app->hSealView) {
      MoveWindow(g_app->hSealView, rx, edY, halfW, edH, TRUE);
    }

    int barY = edY + edH + S(8);
    if (showSeg) {
      MoveWindow(g_app->hEditSegView, m, barY, cw, segH, TRUE);
      barY += segH + S(8);
    }
    // Convert Now leftmost; 4 option checkboxes spaced evenly; status on full row below
    int btnW = S(118);
    MoveWindow(g_app->hBtnConvertNow, m, barY + S(1), btnW, S(32), TRUE);
    int optStart = m + btnW + S(26);
    int optW = std::max(S(120), (cw - btnW - S(26)) / 4);
    MoveWindow(g_app->hChkLive, optStart, barY + S(6), optW - S(8), S(24), TRUE);
    MoveWindow(g_app->hChkDiff, optStart + optW, barY + S(6), optW - S(8), S(24), TRUE);
    MoveWindow(g_app->hChkSegView, optStart + optW * 2, barY + S(6), optW - S(8), S(24), TRUE);
    MoveWindow(g_app->hChkCandidates, optStart + optW * 3, barY + S(6), optW - S(8), S(24), TRUE);
    MoveWindow(g_app->hLblTextStatus, m, barY + S(39), cw, S(22), TRUE);
  }

  // Footer
  int fy = h - footerH + S(5);
  MoveWindow(g_app->hLblVerLeft, m, fy, S(280), S(22), TRUE);
  MoveWindow(g_app->hLinkGithub, m + S(286), fy, S(70), S(22), TRUE);
  MoveWindow(g_app->hLblOpenccVer, w - m - S(360), fy, S(360), S(22), TRUE);
}

void DrawOwnerButton(const DRAWITEMSTRUCT* dis) {
  HDC hdc = dis->hDC;
  RECT rc = dis->rcItem;
  bool pressed = (dis->itemState & ODS_SELECTED) != 0;
  bool disabled = (dis->itemState & ODS_DISABLED) != 0;
  const auto& th = CurTheme();

  COLORREF bg = th.panel;
  COLORREF fg = th.text;
  COLORREF border = th.border;
  bool bold = false;

  if (dis->CtlID == ID_TAB_FILES || dis->CtlID == ID_TAB_TEXT) {
    bool isFiles = (dis->CtlID == ID_TAB_FILES);
    bool active = isFiles ? (g_app->activeTab == 0) : (g_app->activeTab == 1);
    const ThemeColors& tabTh = isFiles ? CurFileTheme() : kThemeText;
    bg = active ? tabTh.accentSoft : th.panel;
    fg = active ? tabTh.accent : th.muted;
    border = active ? tabTh.accentBorder : th.border;
    bold = active;

    FillRect(hdc, &rc, CurBgBrush());
    HBRUSH br = CreateSolidBrush(bg);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ oldBr = SelectObject(hdc, br);
    HGDIOBJ oldPen = SelectObject(hdc, pen);
    RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, S(6), S(6));
    SelectObject(hdc, oldBr);
    SelectObject(hdc, oldPen);
    DeleteObject(br);
    DeleteObject(pen);

    if (active) {
      RECT bar{rc.left + S(6), rc.bottom - S(3), rc.right - S(6), rc.bottom};
      HBRUSH bbr = CreateSolidBrush(tabTh.accent);
      FillRect(hdc, &bar, bbr);
      DeleteObject(bbr);
    }

    wchar_t txt[128] = {};
    GetWindowTextW(dis->hwndItem, txt, 128);
    SetBkMode(hdc, TRANSPARENT);
    SetTextColor(hdc, fg);
    HGDIOBJ oldFont = SelectObject(hdc, bold ? g_app->fontBold : g_app->fontUi);
    RECT tr = rc;
    if (active) tr.bottom -= S(2);
    DrawTextW(hdc, txt, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(hdc, oldFont);
    return;
  }

  if (dis->CtlID >= ID_BTN_MRU_0 && dis->CtlID < ID_BTN_MRU_0 + kMruCount) {
    int idx = static_cast<int>(dis->CtlID - ID_BTN_MRU_0);
    if (static_cast<size_t>(idx) < g_app->settings.mruModes.size()) {
      const std::string& mid = g_app->settings.mruModes[idx];
      bool isCur = (mid == CurrentConfigId());
      bool isVirt = IsVirtualModeId(mid);
      if (isCur) {
        bg = th.accentSoft;
        border = th.accent;
        fg = isVirt ? kColBlueText : th.accent;
        bold = true;
      } else {
        bg = disabled ? th.subPanel : th.panel;
        border = th.border;
        fg = disabled ? th.muted : (isVirt ? kColBlueText : th.text);
      }
    }
  } else {
    switch (dis->CtlID) {
      case ID_BTN_START_FILE:
      case ID_BTN_CONVERT_NOW:
        bg = disabled ? RGB(0xB8, 0xC6, 0xC3) : (pressed ? th.accentHover : th.accent);
        fg = RGB(0xFF, 0xFF, 0xFF);
        border = bg;
        bold = true;
        break;
      case ID_BTN_CANCEL_FILE:
        bg = disabled ? th.subPanel : kColCoralBg;
        fg = disabled ? th.muted : kColCoralText;
        border = disabled ? th.border : RGB(0xE8, 0xC4, 0xB8);
        break;
      case ID_BTN_COPY_IN:
        if (g_app->copyInFlash) { bg = kColCopyBg; fg = kColCopyText; border = RGB(0xC3, 0xE6, 0xCB); bold = true; }
        break;
      case ID_BTN_COPY_OUT:
        if (g_app->copyOutFlash) { bg = kColCopyBg; fg = kColCopyText; border = RGB(0xC3, 0xE6, 0xCB); bold = true; }
        break;
      default:
        if (pressed) bg = th.subPanel;
        break;
    }
  }

  FillRect(hdc, &rc, CurBgBrush());
  HBRUSH br = CreateSolidBrush(bg);
  HPEN pen = CreatePen(PS_SOLID, 1, border);
  HGDIOBJ oldBr = SelectObject(hdc, br);
  HGDIOBJ oldPen = SelectObject(hdc, pen);
  RoundRect(hdc, rc.left, rc.top, rc.right, rc.bottom, S(8), S(8));
  SelectObject(hdc, oldBr);
  SelectObject(hdc, oldPen);
  DeleteObject(br);
  DeleteObject(pen);

  wchar_t txt[128] = {};
  GetWindowTextW(dis->hwndItem, txt, 128);
  SetBkMode(hdc, TRANSPARENT);
  SetTextColor(hdc, fg);
  HGDIOBJ oldFont = SelectObject(hdc, bold ? g_app->fontBold : g_app->fontUi);
  DrawTextW(hdc, txt, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
  SelectObject(hdc, oldFont);
}

void DrawFileListItem(const DRAWITEMSTRUCT* dis) {
  if (dis->itemID == static_cast<UINT>(-1)) return;
  HDC hdc = dis->hDC;
  RECT rc = dis->rcItem;
  bool sel = (dis->itemState & ODS_SELECTED) != 0;
  bool isFreshOut = false;
  if (dis->itemID < g_app->filePaths.size()) {
    isFreshOut = (g_app->recentOutputFiles.count(ToLowerAscii(g_app->filePaths[dis->itemID])) > 0);
  }
  COLORREF bg = sel ? RGB(0x00, 0x78, 0xD7) : (isFreshOut ? RGB(0xE3, 0xF5, 0xE6) : RGB(0xFF, 0xFF, 0xFF));
  COLORREF fg = sel ? RGB(0xFF, 0xFF, 0xFF) : (isFreshOut ? RGB(0x1B, 0x5E, 0x20) : CurTheme().text);
  HBRUSH br = CreateSolidBrush(bg);
  FillRect(hdc, &rc, br);
  DeleteObject(br);

  int len = static_cast<int>(SendMessageW(dis->hwndItem, LB_GETTEXTLEN, dis->itemID, 0));
  if (len > 0) {
    std::wstring text(static_cast<size_t>(len) + 1, L'\0');
    SendMessageW(dis->hwndItem, LB_GETTEXT, dis->itemID, reinterpret_cast<LPARAM>(text.data()));
    text.resize(static_cast<size_t>(len));
    SetBkMode(hdc, TRANSPARENT);
    HGDIOBJ oldF = SelectObject(hdc, g_app->fontUi);

    int sizeColW = S(68);
    RECT nameRc = rc;
    nameRc.left += S(6);
    nameRc.right = std::max(nameRc.left + S(40), rc.right - sizeColW - S(8));
    SetTextColor(hdc, fg);
    DrawTextW(hdc, text.c_str(), -1, &nameRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    if (dis->itemID < g_app->fileSizes.size()) {
      std::wstring szText = FormatBytesCompactW(g_app->fileSizes[dis->itemID]);
      RECT szRc = rc;
      szRc.left = nameRc.right + S(4);
      szRc.right -= S(6);
      SetTextColor(hdc, sel ? RGB(0xEE, 0xF5, 0xFF) : (isFreshOut ? RGB(0x2E, 0x7D, 0x32) : CurTheme().muted));
      HGDIOBJ oldSzF = SelectObject(hdc, g_app->fontSmall);
      DrawTextW(hdc, szText.c_str(), -1, &szRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
      SelectObject(hdc, oldSzF);
    }
    SelectObject(hdc, oldF);
  }
}

void DrawConfigComboItem(const DRAWITEMSTRUCT* dis) {
  if (dis->itemID == static_cast<UINT>(-1)) return;
  HDC hdc = dis->hDC;
  RECT rc = dis->rcItem;
  bool sel = ((dis->itemState & ODS_SELECTED) != 0) ||
             ((dis->itemState & ODS_COMBOBOXEDIT) != 0);
  bool isVirt = false;
  std::wstring text;
  if (dis->itemID < g_app->configs.size()) {
    isVirt = g_app->configs[dis->itemID].isVirtual;
    text = g_app->configs[dis->itemID].display;
  }
  const auto& th = CurTheme();
  COLORREF bg = sel ? th.accentSoft : th.panel;
  COLORREF fg = isVirt ? kColBlueText : th.text;
  HBRUSH br = CreateSolidBrush(bg);
  FillRect(hdc, &rc, br);
  DeleteObject(br);

  rc.left += S(6);
  SetBkMode(hdc, TRANSPARENT);
  SetTextColor(hdc, fg);
  HGDIOBJ oldFont = SelectObject(hdc, isVirt ? g_app->fontBold : g_app->fontUi);
  DrawTextW(hdc, text.c_str(), -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
  SelectObject(hdc, oldFont);
}

LRESULT CALLBACK SettingsWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  const auto& th = CurTheme();
  switch (msg) {
    case WM_ERASEBKGND: {
      HDC hdc = reinterpret_cast<HDC>(wp);
      RECT rc; GetClientRect(hwnd, &rc);
      FillRect(hdc, &rc, CurBgBrush());
      return 1;
    }
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC hdc = BeginPaint(hwnd, &ps);
      RECT rc; GetClientRect(hwnd, &rc);
      HPEN pen = CreatePen(PS_SOLID, 1, th.border);
      HGDIOBJ op = SelectObject(hdc, pen);
      HGDIOBJ ob = SelectObject(hdc, GetStockObject(NULL_BRUSH));
      Rectangle(hdc, 0, 0, rc.right, rc.bottom);
      SelectObject(hdc, ob);
      SelectObject(hdc, op);
      DeleteObject(pen);
      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORDLG: {
      HDC hdc = reinterpret_cast<HDC>(wp);
      SetBkColor(hdc, th.bg);
      SetTextColor(hdc, th.text);
      return reinterpret_cast<LRESULT>(CurBgBrush());
    }
    case WM_CTLCOLORBTN: {
      HDC hdc = reinterpret_cast<HDC>(wp);
      SetBkColor(hdc, th.bg);
      SetTextColor(hdc, th.text);
      return reinterpret_cast<LRESULT>(CurBgBrush());
    }
    case WM_COMMAND: {
      int id = LOWORD(wp);
      if (id == ID_SET_RESET) {
        SendDlgItemMessageW(hwnd, ID_SET_TOFU, BM_SETCHECK, BST_UNCHECKED, 0);
        CheckRadioButton(hwnd, ID_SET_NORM_DEF, ID_SET_NORM_OFF, ID_SET_NORM_DEF);
        CheckRadioButton(hwnd, ID_SET_SEG_DEF, ID_SET_SEG_MMSEG, ID_SET_SEG_DEF);
        CheckRadioButton(hwnd, ID_SET_THR_AUTOM2, ID_SET_THR_SINGLE, ID_SET_THR_AUTOM2);
        SendDlgItemMessageW(hwnd, ID_SET_KEEP_EOL, BM_SETCHECK, BST_CHECKED, 0);
        CheckRadioButton(hwnd, ID_SET_CHUNK_256, ID_SET_CHUNK_1024, ID_SET_CHUNK_512);
        CheckRadioButton(hwnd, ID_SET_THEME_A, ID_SET_THEME_C, ID_SET_THEME_C);
        CheckRadioButton(hwnd, ID_SET_START_LAST, ID_SET_START_TEXT, ID_SET_START_LAST);
        SetDlgItemTextW(hwnd, ID_SET_EXTS, L"txt, text, log, md, srt");
        SendDlgItemMessageW(hwnd, ID_SET_WRITE_LOG, BM_SETCHECK, BST_UNCHECKED, 0);
        return 0;
      }
      if (id == ID_SET_OK) {
        const auto& s = SStr();
        wchar_t extBuf[512] = {};
        GetDlgItemTextW(hwnd, ID_SET_EXTS, extBuf, 512);
        std::string extUtf8 = WideToUtf8(extBuf);
        auto danger = FindDangerousExts(extUtf8);
        if (!danger.empty()) {
          std::string joined;
          for (size_t i = 0; i < danger.size(); ++i) {
            if (i > 0) joined += ", ";
            joined += danger[i];
          }
          wchar_t msgBuf[512];
          swprintf(msgBuf, 512, s.setWarnMsg, Utf8ToWide(joined).c_str());
          int ans = MessageBoxW(hwnd, msgBuf, s.setWarnTitle, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2);
          if (ans != IDYES) return 0;
        }

        GuiSettings st = g_app->settings;
        st.includeTofu = (SendDlgItemMessageW(hwnd, ID_SET_TOFU, BM_GETCHECK, 0, 0) == BST_CHECKED);
        if (IsDlgButtonChecked(hwnd, ID_SET_NORM_ON) == BST_CHECKED) st.normOverride = NormOverride::ForceOn;
        else if (IsDlgButtonChecked(hwnd, ID_SET_NORM_OFF) == BST_CHECKED) st.normOverride = NormOverride::ForceOff;
        else st.normOverride = NormOverride::Default;

        if (IsDlgButtonChecked(hwnd, ID_SET_SEG_JIEBA) == BST_CHECKED) st.segOverride = SegOverride::ForceJieba;
        else if (IsDlgButtonChecked(hwnd, ID_SET_SEG_MMSEG) == BST_CHECKED) st.segOverride = SegOverride::ForceMmseg;
        else st.segOverride = SegOverride::Default;

        if (IsDlgButtonChecked(hwnd, ID_SET_THR_ALL) == BST_CHECKED) st.threadMode = ThreadMode::All;
        else if (IsDlgButtonChecked(hwnd, ID_SET_THR_SINGLE) == BST_CHECKED) st.threadMode = ThreadMode::Single;
        else st.threadMode = ThreadMode::AutoMinus2;

        st.keepEol = (SendDlgItemMessageW(hwnd, ID_SET_KEEP_EOL, BM_GETCHECK, 0, 0) == BST_CHECKED);
        if (IsDlgButtonChecked(hwnd, ID_SET_CHUNK_256) == BST_CHECKED) st.chunkKb = 256;
        else if (IsDlgButtonChecked(hwnd, ID_SET_CHUNK_1024) == BST_CHECKED) st.chunkKb = 1024;
        else st.chunkKb = 512;
        if (IsDlgButtonChecked(hwnd, ID_SET_THEME_A) == BST_CHECKED) st.fileTheme = 0;
        else if (IsDlgButtonChecked(hwnd, ID_SET_THEME_C) == BST_CHECKED) st.fileTheme = 2;
        else st.fileTheme = 1;
        if (IsDlgButtonChecked(hwnd, ID_SET_START_FILES) == BST_CHECKED) st.startupTab = 1;
        else if (IsDlgButtonChecked(hwnd, ID_SET_START_TEXT) == BST_CHECKED) st.startupTab = 2;
        else st.startupTab = 0;
        st.fileExts = NormalizeExtCsv(extUtf8);
        st.writeLog = (SendDlgItemMessageW(hwnd, ID_SET_WRITE_LOG, BM_GETCHECK, 0, 0) == BST_CHECKED);

        g_app->settings = st;
        SaveGuiSettings(st);
        if (g_app->brBgFiles) DeleteObject(g_app->brBgFiles);
        if (g_app->brPanel) DeleteObject(g_app->brPanel);
        g_app->brBgFiles = CreateSolidBrush(CurFileTheme().bg);
        g_app->brPanel = CreateSolidBrush(CurFileTheme().panel);
        SetClassLongPtrW(g_app->hwnd, GCLP_HBRBACKGROUND, reinterpret_cast<LONG_PTR>(CurBgBrush()));
        RedrawWindow(g_app->hwnd, nullptr, nullptr,
                     RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
        if (g_app->hChkWriteLogMain) {
          SendMessageW(g_app->hChkWriteLogMain, BM_SETCHECK, st.writeLog ? BST_CHECKED : BST_UNCHECKED, 0);
        }
        g_app->textEngine.reset();
        UpdateSegViewAvailability();
        ScanCurrentDirFiles();
        DestroyWindow(hwnd);
        return 0;
      }
      if (id == ID_SET_CANCEL) {
        DestroyWindow(hwnd);
        return 0;
      }
      break;
    }
    case WM_KEYDOWN:
      if (wp == VK_ESCAPE) {
        DestroyWindow(hwnd);
        return 0;
      }
      break;
    case WM_CLOSE:
      DestroyWindow(hwnd);
      return 0;
    case WM_DESTROY:
      if (g_app && g_app->hSettingsDlg == hwnd) g_app->hSettingsDlg = nullptr;
      if (g_app && g_app->hwnd) {
        EnableWindow(g_app->hwnd, TRUE);
        SetForegroundWindow(g_app->hwnd);
      }
      return 0;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

void ShowSettingsDialog() {
  static bool registered = false;
  if (!registered) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = SettingsWndProc;
    wc.hInstance = g_app->hInst;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.lpszClassName = L"OpenCCPlus_Settings";
    RegisterClassW(&wc);
    registered = true;
  }
  const auto& s = SStr();
  RECT wr{0, 0, S(620), S(616)};
  DWORD dStyle = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE;
  DWORD dEx = WS_EX_DLGMODALFRAME;
  AdjustWindowRectEx(&wr, dStyle, FALSE, dEx);
  int dw = wr.right - wr.left;
  int dh = wr.bottom - wr.top;
  RECT pr{}; GetWindowRect(g_app->hwnd, &pr);
  int x = pr.left + ((pr.right - pr.left) - dw) / 2;
  int y = pr.top + ((pr.bottom - pr.top) - dh) / 2;
  EnableWindow(g_app->hwnd, FALSE);
  HWND dlg = CreateWindowExW(dEx, L"OpenCCPlus_Settings", s.setTitle, dStyle,
                             x, y, dw, dh, g_app->hwnd, nullptr, g_app->hInst, nullptr);
  if (!dlg) {
    EnableWindow(g_app->hwnd, TRUE);
    return;
  }
  g_app->hSettingsDlg = dlg;
  auto mk = [&](const wchar_t* cls, const wchar_t* txt, DWORD style, int cx, int cy, int cw, int ch, int id) {
    HWND h = CreateWindowExW(0, cls, txt, WS_CHILD | WS_VISIBLE | style,
                             S(cx), S(cy), S(cw), S(ch), dlg,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_app->hInst, nullptr);
    SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(g_app->fontUi), TRUE);
    return h;
  };
  const auto& st = g_app->settings;

  mk(L"BUTTON", s.setNormGroup, BS_GROUPBOX, 22, 14, 576, 58, 0);
  mk(L"BUTTON", s.setNormDef, BS_AUTORADIOBUTTON | WS_GROUP, 38, 38, 170, 24, ID_SET_NORM_DEF);
  mk(L"BUTTON", s.setNormOn, BS_AUTORADIOBUTTON, 224, 38, 170, 24, ID_SET_NORM_ON);
  mk(L"BUTTON", s.setNormOff, BS_AUTORADIOBUTTON, 410, 38, 170, 24, ID_SET_NORM_OFF);
  int normChk = (st.normOverride == NormOverride::ForceOn) ? ID_SET_NORM_ON
                : (st.normOverride == NormOverride::ForceOff) ? ID_SET_NORM_OFF : ID_SET_NORM_DEF;
  CheckRadioButton(dlg, ID_SET_NORM_DEF, ID_SET_NORM_OFF, normChk);

  mk(L"BUTTON", s.setSegGroup, BS_GROUPBOX, 22, 80, 576, 58, 0);
  mk(L"BUTTON", s.setSegDef, BS_AUTORADIOBUTTON | WS_GROUP, 38, 104, 170, 24, ID_SET_SEG_DEF);
  mk(L"BUTTON", s.setSegJieba, BS_AUTORADIOBUTTON, 224, 104, 170, 24, ID_SET_SEG_JIEBA);
  mk(L"BUTTON", s.setSegMmseg, BS_AUTORADIOBUTTON, 410, 104, 170, 24, ID_SET_SEG_MMSEG);
  int segChk = (st.segOverride == SegOverride::ForceJieba) ? ID_SET_SEG_JIEBA
               : (st.segOverride == SegOverride::ForceMmseg) ? ID_SET_SEG_MMSEG : ID_SET_SEG_DEF;
  CheckRadioButton(dlg, ID_SET_SEG_DEF, ID_SET_SEG_MMSEG, segChk);

  mk(L"BUTTON", s.setThrGroup, BS_GROUPBOX, 22, 146, 576, 58, 0);
  mk(L"BUTTON", s.setThrAutoM2, BS_AUTORADIOBUTTON | WS_GROUP, 38, 170, 218, 24, ID_SET_THR_AUTOM2);
  mk(L"BUTTON", s.setThrAll, BS_AUTORADIOBUTTON, 268, 170, 148, 24, ID_SET_THR_ALL);
  mk(L"BUTTON", s.setThrSingle, BS_AUTORADIOBUTTON, 424, 170, 160, 24, ID_SET_THR_SINGLE);
  int thrChk = (st.threadMode == ThreadMode::All) ? ID_SET_THR_ALL
               : (st.threadMode == ThreadMode::Single) ? ID_SET_THR_SINGLE : ID_SET_THR_AUTOM2;
  CheckRadioButton(dlg, ID_SET_THR_AUTOM2, ID_SET_THR_SINGLE, thrChk);

  mk(L"BUTTON", s.setChunkLbl, BS_GROUPBOX, 22, 212, 576, 58, 0);
  mk(L"BUTTON", s.setChunk256, BS_AUTORADIOBUTTON | WS_GROUP, 38, 236, 176, 24, ID_SET_CHUNK_256);
  mk(L"BUTTON", s.setChunk512, BS_AUTORADIOBUTTON, 222, 236, 160, 24, ID_SET_CHUNK_512);
  mk(L"BUTTON", s.setChunk1024, BS_AUTORADIOBUTTON, 390, 236, 198, 24, ID_SET_CHUNK_1024);
  int chunkChk = (st.chunkKb <= 384) ? ID_SET_CHUNK_256
                 : (st.chunkKb >= 768) ? ID_SET_CHUNK_1024 : ID_SET_CHUNK_512;
  CheckRadioButton(dlg, ID_SET_CHUNK_256, ID_SET_CHUNK_1024, chunkChk);

  mk(L"BUTTON", s.setThemeGroup, BS_GROUPBOX, 22, 278, 576, 58, 0);
  mk(L"BUTTON", s.setThemeA, BS_AUTORADIOBUTTON | WS_GROUP, 38, 302, 160, 24, ID_SET_THEME_A);
  mk(L"BUTTON", s.setThemeB, BS_AUTORADIOBUTTON, 204, 302, 168, 24, ID_SET_THEME_B);
  mk(L"BUTTON", s.setThemeC, BS_AUTORADIOBUTTON, 378, 302, 212, 24, ID_SET_THEME_C);
  int themeChk = (st.fileTheme == 0) ? ID_SET_THEME_A
                 : (st.fileTheme == 1) ? ID_SET_THEME_B : ID_SET_THEME_C;
  CheckRadioButton(dlg, ID_SET_THEME_A, ID_SET_THEME_C, themeChk);

  mk(L"BUTTON", s.setStartTabGroup, BS_GROUPBOX, 22, 344, 576, 58, 0);
  mk(L"BUTTON", s.setStartTabLast, BS_AUTORADIOBUTTON | WS_GROUP, 38, 368, 176, 24, ID_SET_START_LAST);
  mk(L"BUTTON", s.setStartTabFiles, BS_AUTORADIOBUTTON, 222, 368, 160, 24, ID_SET_START_FILES);
  mk(L"BUTTON", s.setStartTabText, BS_AUTORADIOBUTTON, 390, 368, 198, 24, ID_SET_START_TEXT);
  int startChk = (st.startupTab == 1) ? ID_SET_START_FILES
                 : (st.startupTab == 2) ? ID_SET_START_TEXT : ID_SET_START_LAST;
  CheckRadioButton(dlg, ID_SET_START_LAST, ID_SET_START_TEXT, startChk);

  HWND hTofu = mk(L"BUTTON", s.setTofu, BS_AUTOCHECKBOX, 22, 410, 576, 26, ID_SET_TOFU);
  SendMessageW(hTofu, BM_SETCHECK, st.includeTofu ? BST_CHECKED : BST_UNCHECKED, 0);

  HWND hEol = mk(L"BUTTON", s.setKeepEol, BS_AUTOCHECKBOX, 22, 442, 576, 26, ID_SET_KEEP_EOL);
  SendMessageW(hEol, BM_SETCHECK, st.keepEol ? BST_CHECKED : BST_UNCHECKED, 0);

  mk(L"STATIC", s.setExtLbl, 0, 22, 482, 346, 24, 0);
  mk(L"EDIT", Utf8ToWide(st.fileExts).c_str(), WS_BORDER | ES_AUTOHSCROLL, 374, 478, 224, 28, ID_SET_EXTS);

  HWND hLog = mk(L"BUTTON", s.setWriteLog, BS_AUTOCHECKBOX, 22, 520, 500, 26, ID_SET_WRITE_LOG);
  SendMessageW(hLog, BM_SETCHECK, st.writeLog ? BST_CHECKED : BST_UNCHECKED, 0);

  mk(L"BUTTON", s.setReset, 0, 22, 566, 146, 32, ID_SET_RESET);
  mk(L"BUTTON", s.setSave, BS_DEFPUSHBUTTON, 406, 566, 92, 32, ID_SET_OK);
  mk(L"BUTTON", s.setCancel, 0, 506, 566, 92, 32, ID_SET_CANCEL);
}

LRESULT CALLBACK HelpWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  const auto& th = CurTheme();
  switch (msg) {
    case WM_ERASEBKGND: {
      HDC hdc = reinterpret_cast<HDC>(wp);
      RECT rc; GetClientRect(hwnd, &rc);
      FillRect(hdc, &rc, CurBgBrush());
      return 1;
    }
    case WM_PAINT: {
      PAINTSTRUCT ps;
      HDC hdc = BeginPaint(hwnd, &ps);
      RECT rc; GetClientRect(hwnd, &rc);
      // 1px Morandi border around dialog
      HPEN pen = CreatePen(PS_SOLID, 1, th.border);
      HGDIOBJ op = SelectObject(hdc, pen);
      HGDIOBJ ob = SelectObject(hdc, GetStockObject(NULL_BRUSH));
      Rectangle(hdc, 0, 0, rc.right, rc.bottom);
      SelectObject(hdc, ob);
      SelectObject(hdc, op);
      DeleteObject(pen);

      // Header icon (crisp 1:1 48x48 native frame) + larger title
      if (g_app->hIcon48) {
        DrawIconEx(hdc, S(20), S(12), g_app->hIcon48, 48, 48, 0, nullptr, DI_NORMAL);
      }
      SetBkMode(hdc, TRANSPARENT);
      SetTextColor(hdc, th.accent);
      HGDIOBJ oldF = SelectObject(hdc, g_app->fontTitle);
      std::wstring head = std::wstring(L"OpenCC Pro v") + kAppVerW;
      RECT tr{S(20) + 56, S(14), rc.right - S(20), S(60)};
      DrawTextW(hdc, head.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
      SelectObject(hdc, oldF);

      HPEN dpen = CreatePen(PS_SOLID, 1, th.border);
      op = SelectObject(hdc, dpen);
      MoveToEx(hdc, S(20), S(68), nullptr);
      LineTo(hdc, rc.right - S(20), S(68));
      SelectObject(hdc, op);
      DeleteObject(dpen);

      EndPaint(hwnd, &ps);
      return 0;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORDLG: {
      HDC hdc = reinterpret_cast<HDC>(wp);
      SetBkColor(hdc, th.bg);
      SetTextColor(hdc, th.text);
      return reinterpret_cast<LRESULT>(CurBgBrush());
    }
    case WM_NOTIFY: {
      auto* nm = reinterpret_cast<NMHDR*>(lp);
      if (nm->idFrom == ID_HELP_GITHUB && (nm->code == NM_CLICK || nm->code == NM_RETURN)) {
        ShellExecuteW(nullptr, L"open", kGitHubUrl, nullptr, nullptr, SW_SHOWNORMAL);
      }
      break;
    }
    case WM_COMMAND:
      if (LOWORD(wp) == ID_HELP_CLOSE) { DestroyWindow(hwnd); return 0; }
      break;
    case WM_CLOSE:
      DestroyWindow(hwnd);
      return 0;
    case WM_DESTROY:
      if (g_app && g_app->hwnd) {
        EnableWindow(g_app->hwnd, TRUE);
        SetForegroundWindow(g_app->hwnd);
      }
      return 0;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

void ShowHelpDialog() {
  static bool registered = false;
  if (!registered) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = HelpWndProc;
    wc.hInstance = g_app->hInst;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.lpszClassName = L"OpenCCPlus_Help";
    RegisterClassW(&wc);
    registered = true;
  }
  const auto& s = SStr();
  RECT wr{0, 0, S(590), S(500)};
  DWORD dStyle = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE;
  DWORD dEx = WS_EX_DLGMODALFRAME;
  AdjustWindowRectEx(&wr, dStyle, FALSE, dEx);
  int dw = wr.right - wr.left;
  int dh = wr.bottom - wr.top;
  RECT pr{}; GetWindowRect(g_app->hwnd, &pr);
  int x = pr.left + ((pr.right - pr.left) - dw) / 2;
  int y = pr.top + ((pr.bottom - pr.top) - dh) / 2;
  EnableWindow(g_app->hwnd, FALSE);
  HWND dlg = CreateWindowExW(dEx, L"OpenCCPlus_Help", s.helpTitle, dStyle,
                             x, y, dw, dh, g_app->hwnd, nullptr, g_app->hInst, nullptr);
  if (!dlg) {
    EnableWindow(g_app->hwnd, TRUE);
    return;
  }
  HWND hTxt = CreateWindowExW(0, L"STATIC", s.helpBody, WS_CHILD | WS_VISIBLE | SS_NOPREFIX,
                              S(20), S(80), S(550), S(296), dlg, nullptr, g_app->hInst, nullptr);
  SendMessageW(hTxt, WM_SETFONT, reinterpret_cast<WPARAM>(g_app->fontUi), TRUE);

  std::wstring linkHtml = std::wstring(s.helpMore) +
                          L"<a href=\"https://github.com/skyuns/OpenCC-Pro\">https://github.com/skyuns/OpenCC-Pro</a>";
  HWND hLink = CreateWindowExW(0, WC_LINK, linkHtml.c_str(),
                               WS_CHILD | WS_VISIBLE, S(20), S(386), S(550), S(26), dlg,
                               reinterpret_cast<HMENU>(ID_HELP_GITHUB), g_app->hInst, nullptr);
  SendMessageW(hLink, WM_SETFONT, reinterpret_cast<WPARAM>(g_app->fontUi), TRUE);

  HWND hAuth = CreateWindowExW(0, L"STATIC", s.helpAuthor, WS_CHILD | WS_VISIBLE | SS_LEFT,
                               S(20), S(418), S(550), S(48), dlg, nullptr, g_app->hInst, nullptr);
  SendMessageW(hAuth, WM_SETFONT, reinterpret_cast<WPARAM>(g_app->fontUi), TRUE);

  HWND hBtn = CreateWindowExW(0, L"BUTTON", s.helpClose, WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                              S(472), S(450), S(98), S(34), dlg,
                              reinterpret_cast<HMENU>(ID_HELP_CLOSE), g_app->hInst, nullptr);
  SendMessageW(hBtn, WM_SETFONT, reinterpret_cast<WPARAM>(g_app->fontUi), TRUE);
}

void CreateMainControls(HWND hwnd) {
  auto mk = [&](const wchar_t* cls, const wchar_t* txt, DWORD style, DWORD exStyle, int id, HFONT f = nullptr) {
    HWND h = CreateWindowExW(exStyle, cls, txt, WS_CHILD | WS_VISIBLE | style,
                             0, 0, 10, 10, hwnd,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_app->hInst, nullptr);
    SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(f ? f : g_app->fontUi), TRUE);
    return h;
  };

  // Header
  g_app->hTabFiles = mk(L"BUTTON", L"", BS_OWNERDRAW, 0, ID_TAB_FILES, g_app->fontBold);
  g_app->hTabText = mk(L"BUTTON", L"", BS_OWNERDRAW, 0, ID_TAB_TEXT, g_app->fontBold);
  g_app->hLblLang = mk(L"STATIC", L"", SS_RIGHT, 0, ID_LBL_LANG, g_app->fontSmall);
  g_app->hCbUiLang = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 0, ID_CB_UI_LANG);
  SendMessageW(g_app->hCbUiLang, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"繁體中文"));
  SendMessageW(g_app->hCbUiLang, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"简体中文"));
  SendMessageW(g_app->hCbUiLang, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"English"));
  SendMessageW(g_app->hCbUiLang, CB_SETCURSEL, static_cast<int>(g_app->settings.uiLang), 0);
  g_app->hBtnSettings = mk(L"BUTTON", L"", BS_OWNERDRAW, 0, ID_BTN_SETTINGS);
  g_app->hBtnHelp = mk(L"BUTTON", L"?", BS_OWNERDRAW, 0, ID_BTN_HELP, g_app->fontBold);

  // Mode Bar (labels right-aligned next to dropdowns)
  g_app->hLblSrc = mk(L"STATIC", L"", SS_RIGHT, 0, 0);
  g_app->hCbSrc = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 0, ID_CB_SRC);
  g_app->hBtnSwapLang = mk(L"BUTTON", L"⇄", BS_OWNERDRAW, 0, ID_BTN_SWAP_LANG);
  g_app->hLblDst = mk(L"STATIC", L"", SS_RIGHT, 0, 0);
  g_app->hCbDst = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 0, ID_CB_DST);
  g_app->hChkPhrases = mk(L"BUTTON", L"", BS_AUTOCHECKBOX, 0, ID_CHK_PHRASES);
  g_app->hChkJieba = mk(L"BUTTON", L"", BS_AUTOCHECKBOX, 0, ID_CHK_JIEBA);
  if (!g_app->hasJiebaDict) EnableWindow(g_app->hChkJieba, FALSE);
  g_app->hLblCfg = mk(L"STATIC", L"", SS_RIGHT, 0, 0);
  g_app->hCbConfig = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL, 0, ID_CB_CONFIG);
  for (const auto& c : g_app->configs) {
    SendMessageW(g_app->hCbConfig, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(c.display.c_str()));
  }
  g_app->hLblSealHint = mk(L"STATIC", L"", 0, 0, ID_LBL_SEAL_HINT, g_app->fontSmall);
  ShowWindow(g_app->hLblSealHint, SW_HIDE);

  // Recent 6 (MRU) Quick Bar
  g_app->hLblMru = mk(L"STATIC", L"", 0, 0, ID_LBL_MRU, g_app->fontSmall);
  for (int i = 0; i < kMruCount; ++i) {
    g_app->hBtnMru[i] = mk(L"BUTTON", L"", BS_OWNERDRAW, 0, ID_BTN_MRU_0 + i, g_app->fontSmall);
  }

  // File Tab
  g_app->hLblTargetFiles = mk(L"STATIC", L"", 0, 0, ID_LBL_TARGET_FILES, g_app->fontBold);
  g_app->hEditTargetFiles = mk(L"EDIT", L"", ES_AUTOHSCROLL | ES_READONLY,
                               WS_EX_CLIENTEDGE, ID_EDIT_TARGET_FILES);
  g_app->hBtnAddFiles = mk(L"BUTTON", L"", BS_OWNERDRAW, 0, ID_BTN_ADD_FILES);
  g_app->hBtnClearFiles = mk(L"BUTTON", L"", BS_OWNERDRAW, 0, ID_BTN_CLEAR_FILES);
  g_app->hBtnRefreshFiles = mk(L"BUTTON", L"", BS_OWNERDRAW, 0, ID_BTN_REFRESH_FILES);
  g_app->hLblFileList = mk(L"STATIC", L"", 0, 0, ID_LBL_FILE_LIST, g_app->fontBold);
  g_app->hBtnSortName = mk(L"BUTTON", L"名稱 ▲", BS_PUSHBUTTON, 0, ID_BTN_SORT_NAME, g_app->fontSmall);
  g_app->hBtnSortSize = mk(L"BUTTON", L"大小", BS_PUSHBUTTON, 0, ID_BTN_SORT_SIZE, g_app->fontSmall);
  g_app->hListFiles = mk(L"LISTBOX", L"",
                         LBS_NOTIFY | LBS_EXTENDEDSEL | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | WS_VSCROLL | WS_HSCROLL,
                         WS_EX_CLIENTEDGE, ID_LIST_FILES);
  SendMessageW(g_app->hListFiles, LB_SETITEMHEIGHT, 0, S(24));
  SetWindowTheme(g_app->hListFiles, L"", L"");
  g_app->hLblPreview = mk(L"STATIC", L"", 0, 0, ID_LBL_PREVIEW, g_app->fontBold);
  g_app->hEditPreview = mk(L"EDIT", L"", ES_MULTILINE | ES_READONLY | WS_VSCROLL | WS_HSCROLL,
                           WS_EX_CLIENTEDGE, ID_EDIT_PREVIEW, g_app->fontMono);
  SetWindowTheme(g_app->hEditPreview, L"", L"");
  g_app->hLblInEnc = mk(L"STATIC", L"", SS_RIGHT, 0, 0);
  g_app->hCbInEnc = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 0, ID_CB_IN_ENC);
  g_app->hLblOutEnc = mk(L"STATIC", L"", SS_RIGHT, 0, 0);
  g_app->hCbOutEnc = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 0, ID_CB_OUT_ENC);
  g_app->hBtnStartFile = mk(L"BUTTON", L"", BS_OWNERDRAW, 0, ID_BTN_START_FILE);
  g_app->hBtnCancelFile = mk(L"BUTTON", L"", BS_OWNERDRAW, 0, ID_BTN_CANCEL_FILE);
  EnableWindow(g_app->hBtnCancelFile, FALSE);
  g_app->hBtnOpenDir = mk(L"BUTTON", L"", BS_OWNERDRAW, 0, ID_BTN_OPEN_DIR);
  g_app->hProgress = mk(PROGRESS_CLASSW, L"", PBS_SMOOTH, 0, ID_PROGRESS_FILE);
  // 關閉 Windows 預設進度條光澤動畫（完成後淺光滑一次像還沒做完）；
  // 拿掉主題後顏色會變藍色預設，設回原本主題綠 #0F7B0F 與底色 #E6E6E6。
  SetWindowTheme(g_app->hProgress, L"", L"");
  SendMessageW(g_app->hProgress, PBM_SETBARCOLOR, 0, RGB(15, 123, 15));
  SendMessageW(g_app->hProgress, PBM_SETBKCOLOR, 0, RGB(230, 230, 230));
  g_app->hChkWriteLogMain = mk(L"BUTTON", L"", BS_AUTOCHECKBOX, 0, ID_CHK_WRITE_LOG_MAIN, g_app->fontSmall);
  SendMessageW(g_app->hChkWriteLogMain, BM_SETCHECK, g_app->settings.writeLog ? BST_CHECKED : BST_UNCHECKED, 0);
  g_app->hLblFileStatus = mk(L"STATIC", L"", 0, 0, ID_LBL_FILE_STATUS, g_app->fontSmall);

  // Text Tab
  g_app->hLblInText = mk(L"STATIC", L"", 0, 0, ID_LBL_IN_TEXT, g_app->fontBold);
  g_app->hBtnPasteIn = mk(L"BUTTON", L"", BS_OWNERDRAW, 0, ID_BTN_PASTE_IN);
  g_app->hBtnCopyIn = mk(L"BUTTON", L"", BS_OWNERDRAW, 0, ID_BTN_COPY_IN);
  g_app->hBtnClearIn = mk(L"BUTTON", L"", BS_OWNERDRAW, 0, ID_BTN_CLEAR_IN);
  g_app->hEditInText = mk(g_app->richEditClass, L"", ES_MULTILINE | ES_WANTRETURN | WS_VSCROLL | ES_AUTOVSCROLL,
                          WS_EX_CLIENTEDGE, ID_EDIT_IN_TEXT);
  SetWindowTheme(g_app->hEditInText, L"", L"");
  InitRichEditDefaults(g_app->hEditInText);
  SendMessageW(g_app->hEditInText, EM_SETEVENTMASK, 0, ENM_CHANGE);
  SendMessageW(g_app->hEditInText, EM_EXLIMITTEXT, 0, static_cast<LPARAM>(kTextPasteMaxBytes));
  SetWindowSubclass(g_app->hEditInText, RichEditInSubclassProc, 1, 0);
  g_app->hScrollIn = mk(L"SCROLLBAR", L"", SBS_VERT, 0, ID_SCROLL_IN);
  SetWindowTheme(g_app->hScrollIn, L"", L"");
  ShowWindow(g_app->hScrollIn, SW_HIDE);

  g_app->hLblOutText = mk(L"STATIC", L"", 0, 0, ID_LBL_OUT_TEXT, g_app->fontBold);
  g_app->hCbOutFont = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL, 0, ID_CB_OUT_FONT, g_app->fontSmall);
  g_app->outFontList = EnumChineseAndSealFonts(hwnd);
  SendMessageW(g_app->hCbOutFont, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(DefaultFontLabel()));
  int selFontIdx = 0;
  std::wstring savedFontW = Utf8ToWide(g_app->settings.outFont);
  for (size_t i = 0; i < g_app->outFontList.size(); ++i) {
    SendMessageW(g_app->hCbOutFont, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(g_app->outFontList[i].c_str()));
    if (!savedFontW.empty() && g_app->outFontList[i] == savedFontW) {
      selFontIdx = static_cast<int>(i + 1);
    }
  }
  SendMessageW(g_app->hCbOutFont, CB_SETCURSEL, selFontIdx, 0);
  if (selFontIdx == 0 && !g_app->settings.outFont.empty()) {
    g_app->settings.outFont.clear();
  }
  g_app->hCbOutFontSize = mk(L"COMBOBOX", L"", CBS_DROPDOWNLIST, 0, ID_CB_OUT_FONT_SIZE, g_app->fontSmall);
  SendMessageW(g_app->hCbOutFontSize, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(DefaultFontSizeLabel()));
  SendMessageW(g_app->hCbOutFontSize, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"+2"));
  SendMessageW(g_app->hCbOutFontSize, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"+4"));
  SendMessageW(g_app->hCbOutFontSize, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"+6"));
  int selSzIdx = 0;
  if (g_app->settings.outFontSizeDelta == 2) selSzIdx = 1;
  else if (g_app->settings.outFontSizeDelta == 4) selSzIdx = 2;
  else if (g_app->settings.outFontSizeDelta == 6) selSzIdx = 3;
  SendMessageW(g_app->hCbOutFontSize, CB_SETCURSEL, selSzIdx, 0);
  g_app->hBtnCopyOut = mk(L"BUTTON", L"", BS_OWNERDRAW, 0, ID_BTN_COPY_OUT);
  g_app->hBtnSwapText = mk(L"BUTTON", L"", BS_OWNERDRAW, 0, ID_BTN_SWAP_TEXT);
  g_app->hEditOutText = mk(g_app->richEditClass, L"", ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL,
                           WS_EX_CLIENTEDGE, ID_EDIT_OUT_TEXT);
  SetWindowTheme(g_app->hEditOutText, L"", L"");
  InitRichEditDefaults(g_app->hEditOutText);
  SendMessageW(g_app->hEditOutText, EM_EXLIMITTEXT, 0, static_cast<LPARAM>(kTextPasteMaxBytes));
  SetWindowSubclass(g_app->hEditOutText, RichEditOutSubclassProc, 2, 0);
  g_app->hScrollOut = mk(L"SCROLLBAR", L"", SBS_VERT, 0, ID_SCROLL_OUT);
  SetWindowTheme(g_app->hScrollOut, L"", L"");
  ShowWindow(g_app->hScrollOut, SW_HIDE);

  {
    WNDCLASSEXW swc{};
    swc.cbSize = sizeof(swc);
    swc.lpfnWndProc = SealViewProc;
    swc.hInstance = GetModuleHandleW(nullptr);
    swc.hCursor = LoadCursorW(nullptr, IDC_IBEAM);
    swc.lpszClassName = L"OpenCCPlusSealViewW";
    RegisterClassExW(&swc);
    g_app->hSealView = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"OpenCCPlusSealViewW", L"",
        WS_CHILD | WS_VSCROLL | WS_TABSTOP, 0, 0, 100, 100,
        hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(ID_SEAL_VIEW)),
        GetModuleHandleW(nullptr), nullptr);
    SetWindowTheme(g_app->hSealView, L"", L"");
    ShowWindow(g_app->hSealView, SW_HIDE);
  }

  g_app->hChkLive = mk(L"BUTTON", L"", BS_AUTOCHECKBOX, 0, ID_CHK_LIVE);
  SendMessageW(g_app->hChkLive, BM_SETCHECK, BST_UNCHECKED, 0);
  g_app->hBtnConvertNow = mk(L"BUTTON", L"", BS_OWNERDRAW, 0, ID_BTN_CONVERT_NOW);
  g_app->hChkDiff = mk(L"BUTTON", L"", BS_AUTOCHECKBOX, 0, ID_CHK_DIFF);
  SendMessageW(g_app->hChkDiff, BM_SETCHECK, BST_UNCHECKED, 0);
  g_app->hChkSegView = mk(L"BUTTON", L"", BS_AUTOCHECKBOX, 0, ID_CHK_SEG_VIEW);
  g_app->hChkCandidates = mk(L"BUTTON", L"", BS_AUTOCHECKBOX, 0, ID_CHK_CANDIDATES);
  SendMessageW(g_app->hChkCandidates, BM_SETCHECK, BST_UNCHECKED, 0);
  g_app->hEditSegView = mk(g_app->richEditClass, L"", ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_AUTOVSCROLL,
                           WS_EX_CLIENTEDGE, ID_EDIT_SEG_VIEW);
  SetWindowTheme(g_app->hEditSegView, L"", L"");
  InitRichEditDefaults(g_app->hEditSegView);
  g_app->hLblTextStatus = mk(L"STATIC", L"", 0, 0, ID_LBL_TEXT_STATUS, g_app->fontSmall);

  // Footer
  std::wstring verLbl = std::wstring(L"OpenCC Pro v") + kAppVerW + L" ｜ Apache-2.0";
  g_app->hLblVerLeft = mk(L"STATIC", verLbl.c_str(), 0, 0, ID_LBL_VER_LEFT, g_app->fontSmall);
  g_app->hLinkGithub = mk(WC_LINK, L"<a href=\"https://github.com/skyuns/OpenCC-Pro\">GitHub</a>",
                          0, 0, ID_LINK_GITHUB, g_app->fontSmall);
  g_app->hLblOpenccVer = mk(L"STATIC", g_app->openccVersionLabel.c_str(), SS_RIGHT, 0, ID_LBL_OPENCC_VER, g_app->fontSmall);

  g_app->fileSortMode = g_app->settings.fileSortMode;
  g_app->fileSortAsc = g_app->settings.fileSortAsc;
  ApplyUiLanguage();

  if (!g_app->configs.empty()) {
    int defIdx = -1;
    if (!g_app->settings.lastConfig.empty()) {
      defIdx = FindConfigIndex(g_app->settings.lastConfig);
    }
    if (defIdx < 0) defIdx = FindConfigIndex("tw2sp_jieba");
    if (defIdx < 0) defIdx = FindConfigIndex("s2twp");
    if (defIdx < 0) defIdx = FindConfigIndex("s2t");
    if (defIdx < 0) defIdx = 0;
    SendMessageW(g_app->hCbConfig, CB_SETCURSEL, defIdx, 0);
    SyncSelectorsFromConfig();
  }
  UpdateMruButtons();
  ScanCurrentDirFiles();
  int initialTab = 0;
  if (g_app->settings.startupTab == 1) initialTab = 0;
  else if (g_app->settings.startupTab == 2) initialTab = 1;
  else initialTab = std::clamp(g_app->settings.lastTab, 0, 1);
  ShowTab(initialTab);
}

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
  switch (msg) {
    case WM_CREATE:
      g_app->hwnd = hwnd;
      DragAcceptFiles(hwnd, TRUE);
      CreateMainControls(hwnd);
      return 0;

    case WM_SIZE:
      LayoutControls(LOWORD(lp), HIWORD(lp));
      UpdateTargetFilesEditBox();
      RedrawWindow(hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_ALLCHILDREN);
      return 0;

    case WM_GETMINMAXINFO: {
      auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
      mmi->ptMinTrackSize.x = S(1080);
      mmi->ptMinTrackSize.y = S(660);
      return 0;
    }

    case WM_PAINT: {
      const auto& th = CurTheme();
      PAINTSTRUCT ps;
      HDC hdc = BeginPaint(hwnd, &ps);
      RECT rc; GetClientRect(hwnd, &rc);
      FillRect(hdc, &rc, CurBgBrush());

      int m = S(16);
      bool use48 = (g_app->dpi >= 120 && g_app->hIcon48 != nullptr);
      int icoSz = use48 ? 48 : 32;
      int icoY = std::max(4, (S(56) - icoSz) / 2);
      HICON ico = use48 ? g_app->hIcon48 : g_app->hIcon32;
      if (ico) {
        DrawIconEx(hdc, m, icoY, ico, icoSz, icoSz, 0, nullptr, DI_NORMAL);
      }
      SetBkMode(hdc, TRANSPARENT);
      SetTextColor(hdc, th.accent);
      HGDIOBJ oldFont = SelectObject(hdc, g_app->fontTitle);
      RECT tr{m + icoSz + S(10), S(12), m + S(200), S(48)};
      DrawTextW(hdc, L"OpenCC Pro", -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
      SelectObject(hdc, oldFont);

      // Card behind Mode Bar (extra bottom padding for Seal font hint)
      RECT modeCard{m, S(56), rc.right - m, S(124)};
      HPEN pen = CreatePen(PS_SOLID, 1, th.border);
      HGDIOBJ ob = SelectObject(hdc, g_app->brPanel);
      HGDIOBJ op = SelectObject(hdc, pen);
      RoundRect(hdc, modeCard.left, modeCard.top, modeCard.right, modeCard.bottom, S(10), S(10));
      SelectObject(hdc, ob);
      SelectObject(hdc, op);
      DeleteObject(pen);

      // Footer divider
      HPEN fpen = CreatePen(PS_SOLID, 1, th.border);
      op = SelectObject(hdc, fpen);
      MoveToEx(hdc, m, rc.bottom - S(36), nullptr);
      LineTo(hdc, rc.right - m, rc.bottom - S(36));
      SelectObject(hdc, op);
      DeleteObject(fpen);

      EndPaint(hwnd, &ps);
      return 0;
    }

    case WM_CTLCOLORSTATIC: {
      const auto& th = CurTheme();
      HDC hdc = reinterpret_cast<HDC>(wp);
      HWND hCtrl = reinterpret_cast<HWND>(lp);
      if (hCtrl == g_app->hLblSrc || hCtrl == g_app->hLblDst || hCtrl == g_app->hLblCfg ||
          hCtrl == g_app->hChkPhrases || hCtrl == g_app->hChkJieba || hCtrl == g_app->hLblSealHint) {
        SetBkColor(hdc, th.panel);
        SetTextColor(hdc, hCtrl == g_app->hLblSealHint ? kColWarnText : th.text);
        return reinterpret_cast<LRESULT>(g_app->brPanel);
      }
      SetBkMode(hdc, TRANSPARENT);
      SetBkColor(hdc, th.bg);
      bool muted = (hCtrl == g_app->hLblVerLeft || hCtrl == g_app->hLblOpenccVer ||
                    hCtrl == g_app->hLblFileStatus || hCtrl == g_app->hLblTextStatus ||
                    hCtrl == g_app->hLblMru);
      SetTextColor(hdc, muted ? th.muted : th.text);
      return reinterpret_cast<LRESULT>(CurBgBrush());
    }

    case WM_CTLCOLORBTN: {
      const auto& th = CurTheme();
      HDC hdc = reinterpret_cast<HDC>(wp);
      HWND hCtrl = reinterpret_cast<HWND>(lp);
      if (hCtrl == g_app->hChkPhrases || hCtrl == g_app->hChkJieba) {
        SetBkColor(hdc, th.panel);
        SetTextColor(hdc, th.text);
        return reinterpret_cast<LRESULT>(g_app->brPanel);
      }
      SetBkColor(hdc, th.bg);
      SetTextColor(hdc, th.text);
      return reinterpret_cast<LRESULT>(CurBgBrush());
    }

    case WM_DRAWITEM: {
      auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
      if (dis->CtlID == ID_CB_CONFIG) { DrawConfigComboItem(dis); return TRUE; }
      if (dis->CtlID == ID_LIST_FILES) { DrawFileListItem(dis); return TRUE; }
      DrawOwnerButton(dis);
      return TRUE;
    }

    case WM_DROPFILES: {
      HDROP hDrop = reinterpret_cast<HDROP>(wp);
      UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
      std::vector<std::string> dropped;
      for (UINT i = 0; i < count; ++i) {
        UINT len = DragQueryFileW(hDrop, i, nullptr, 0);
        if (len > 0) {
          std::wstring p(len + 1, L'\0');
          DragQueryFileW(hDrop, i, p.data(), len + 1);
          p.resize(len);
          std::string u = WideToUtf8(p);
          if (IsRegularFileUtf8(u)) dropped.push_back(std::move(u));
        }
      }
      DragFinish(hDrop);
      if (!dropped.empty()) {
        std::string dropDir = DirNameUtf8(dropped[0]);
        if (!dropDir.empty()) g_app->currentDir = dropDir;
        g_app->droppedBatchFiles = std::move(dropped);
        ScanCurrentDirFiles();
        SendMessageW(g_app->hListFiles, LB_SETSEL, FALSE, -1);
        PreviewSelectedFile();
        UpdateFileSelectionStatus();
        if (g_app->activeTab != 0) ShowTab(0);
      }
      return 0;
    }

    case WM_NOTIFY: {
      auto* nm = reinterpret_cast<NMHDR*>(lp);
      if (nm->idFrom == ID_LINK_GITHUB && (nm->code == NM_CLICK || nm->code == NM_RETURN)) {
        ShellExecuteW(nullptr, L"open", kGitHubUrl, nullptr, nullptr, SW_SHOWNORMAL);
      }
      return 0;
    }

    case WM_VSCROLL: {
      HWND hSb = reinterpret_cast<HWND>(lp);
      if (g_app && (hSb == g_app->hScrollIn || hSb == g_app->hScrollOut)) {
        bool isInput = (hSb == g_app->hScrollIn);
        VirtualTextBuffer& buf = isInput ? g_app->inBuf : g_app->outBuf;
        HWND hEdit = isInput ? g_app->hEditInText : g_app->hEditOutText;
        if (buf.active) {
          size_t vis = EstimateVisibleUnits(hEdit);
          size_t maxTop = buf.MaxTopUnit(vis);
          size_t cur = buf.topUnit;
          size_t next = cur;
          SCROLLINFO si{};
          si.cbSize = sizeof(si);
          si.fMask = SIF_TRACKPOS | SIF_POS;
          GetScrollInfo(hSb, SB_CTL, &si);
          switch (LOWORD(wp)) {
            case SB_LINEUP: next = (cur > 1) ? (cur - 1) : 0; break;
            case SB_LINEDOWN: next = std::min(maxTop, cur + 1); break;
            case SB_PAGEUP: {
              size_t step = EstimatePageUnits(buf, hEdit);
              next = (cur > step) ? (cur - step) : 0;
              break;
            }
            case SB_PAGEDOWN: {
              size_t step = EstimatePageUnits(buf, hEdit);
              next = std::min(maxTop, cur + step);
              break;
            }
            case SB_TOP: next = 0; break;
            case SB_BOTTOM: next = maxTop; break;
            case SB_THUMBTRACK:
            case SB_THUMBPOSITION:
              next = std::min(maxTop, static_cast<size_t>(std::max(0, si.nTrackPos)));
              break;
            default:
              return 0;
          }
          if (next != cur) {
            LoadVirtualSlice(isInput, next, true);
          }
        }
      }
      return 0;
    }

    case WM_TIMER: {
      if (wp == kTimerLiveConvert) {
        KillTimer(hwnd, kTimerLiveConvert);
        if (g_app->activeTab == 1) RunTextConvert(false);
      } else if (wp == kTimerVirtualSync) {
        KillTimer(hwnd, kTimerVirtualSync);
        CommitVirtualInputEdit();
      } else if (wp == kTimerCopyResetLeft) {
        KillTimer(hwnd, kTimerCopyResetLeft);
        g_app->copyInFlash = false;
        SetWindowTextW(g_app->hBtnCopyIn, SStr().copy);
        InvalidateRect(g_app->hBtnCopyIn, nullptr, TRUE);
      } else if (wp == kTimerCopyResetRight) {
        KillTimer(hwnd, kTimerCopyResetRight);
        g_app->copyOutFlash = false;
        SetWindowTextW(g_app->hBtnCopyOut, SStr().copy);
        InvalidateRect(g_app->hBtnCopyOut, nullptr, TRUE);
      }
      return 0;
    }

    case WM_APP_PROGRESS: {
      FileJobProgress p;
      {
        std::lock_guard<std::mutex> lk(g_app->uiMu);
        p = g_app->latestProg;
      }
      if (p.bytesTotal > 0) {
        int permille = static_cast<int>(std::min<uint64_t>(1000, (p.bytesDone * 1000) / p.bytesTotal));
        SendMessageW(g_app->hProgress, PBM_SETPOS, permille, 0);
      }
      SetWindowTextW(g_app->hLblFileStatus, p.statusText.c_str());
      return 0;
    }

    case WM_APP_CONVERT_DONE: {
      FileJobResult r;
      std::vector<std::string> newOuts;
      {
        std::lock_guard<std::mutex> lk(g_app->uiMu);
        r = g_app->latestResult;
        newOuts.swap(g_app->pendingNewOutputs);
      }
      g_app->jobRunning.store(false);
      if (!r.lastOutDir.empty()) g_app->lastOutDir = r.lastOutDir;
      for (const auto& p : newOuts) {
        g_app->recentOutputFiles.insert(ToLowerAscii(p));
      }
      if (!newOuts.empty()) {
        ScanCurrentDirFiles();
      } else {
        InvalidateRect(g_app->hListFiles, nullptr, TRUE);
      }
      EnableWindow(g_app->hBtnStartFile, g_app->hasShareDir ? TRUE : FALSE);
      EnableWindow(g_app->hBtnCancelFile, FALSE);
      if (r.cancelled) {
        SendMessageW(g_app->hProgress, PBM_SETPOS, 0, 0);
      } else {
        SendMessageW(g_app->hProgress, PBM_SETRANGE32, 0, 1001);
        SendMessageW(g_app->hProgress, PBM_SETPOS, 1001, 0);
        SendMessageW(g_app->hProgress, PBM_SETRANGE32, 0, 1000);
        SendMessageW(g_app->hProgress, PBM_SETPOS, 1000, 0);
      }
      SetWindowTextW(g_app->hLblFileStatus, r.summary.c_str());
      return 0;
    }

    case WM_COMMAND: {
      int id = LOWORD(wp);
      int code = HIWORD(wp);

      if (id == ID_EDIT_IN_TEXT && code == EN_CHANGE && !g_app->updatingTextOut) {
        if (g_app->inBuf.active) {
          g_app->inBuf.sliceDirty = true;
          g_app->inBuf.allSelected = false;
          SetTimer(hwnd, kTimerVirtualSync, 150, nullptr);
        } else {
          UpdateSegViewAvailability();
          if (SendMessageW(g_app->hChkLive, BM_GETCHECK, 0, 0) == BST_CHECKED) {
            SetTimer(hwnd, kTimerLiveConvert, 180, nullptr);
          }
        }
        return 0;
      }

      if (id >= ID_BTN_MRU_0 && id < ID_BTN_MRU_0 + kMruCount) {
        int idx = id - ID_BTN_MRU_0;
        if (static_cast<size_t>(idx) < g_app->settings.mruModes.size()) {
          int ci = FindConfigIndex(g_app->settings.mruModes[idx]);
          if (ci >= 0) {
            SendMessageW(g_app->hCbConfig, CB_SETCURSEL, ci, 0);
            SyncSelectorsFromConfig();
            if (g_app->activeTab == 1 && SendMessageW(g_app->hChkLive, BM_GETCHECK, 0, 0) == BST_CHECKED) {
              RunTextConvert(false);
            }
          }
        }
        return 0;
      }

      switch (id) {
        case ID_TAB_FILES:
          g_app->settings.lastTab = 0;
          SaveGuiSettings(g_app->settings);
          ShowTab(0);
          break;
        case ID_TAB_TEXT:
          g_app->settings.lastTab = 1;
          SaveGuiSettings(g_app->settings);
          ShowTab(1);
          break;
        case ID_CB_UI_LANG:
          if (code == CBN_SELCHANGE) {
            int sel = std::clamp<int>(static_cast<int>(SendMessageW(g_app->hCbUiLang, CB_GETCURSEL, 0, 0)), 0, 2);
            g_app->settings.uiLang = static_cast<UiLang>(sel);
            SaveGuiSettings(g_app->settings);
            ApplyUiLanguage();
          }
          break;
        case ID_BTN_SETTINGS: ShowSettingsDialog(); break;
        case ID_BTN_HELP: ShowHelpDialog(); break;

        case ID_CB_SRC:
        case ID_CB_DST:
          if (code == CBN_SELCHANGE) {
            SelectConfigFromSelectors();
            if (g_app->activeTab == 1 && SendMessageW(g_app->hChkLive, BM_GETCHECK, 0, 0) == BST_CHECKED) {
              RunTextConvert(false);
            }
          }
          break;
        case ID_BTN_SWAP_LANG: {
          int si = CurrentSrcLangIdx();
          int di = CurrentDstLangIdx();
          if (HasConfigForPair(kLangCodes[di], kLangCodes[si])) {
            g_app->syncingMode = true;
            PopulateSourceCombo(di);
            PopulateTargetCombo(di, si);
            g_app->syncingMode = false;
            SelectConfigFromSelectors();
            if (g_app->activeTab == 1 && SendMessageW(g_app->hChkLive, BM_GETCHECK, 0, 0) == BST_CHECKED) {
              RunTextConvert(false);
            }
          }
          break;
        }
        case ID_CHK_PHRASES:
        case ID_CHK_JIEBA:
          SelectConfigFromSelectors();
          if (g_app->activeTab == 1 && SendMessageW(g_app->hChkLive, BM_GETCHECK, 0, 0) == BST_CHECKED) {
            RunTextConvert(false);
          }
          break;
        case ID_CB_CONFIG:
          if (code == CBN_SELCHANGE) {
            SyncSelectorsFromConfig();
            if (g_app->activeTab == 1 && SendMessageW(g_app->hChkLive, BM_GETCHECK, 0, 0) == BST_CHECKED) {
              RunTextConvert(false);
            }
          }
          break;

        // File Tab
        case ID_BTN_ADD_FILES: {
          wchar_t buf[32768] = {};
          OPENFILENAMEW ofn{};
          ofn.lStructSize = sizeof(ofn);
          ofn.hwndOwner = hwnd;
          ofn.lpstrFilter = L"Text Files (*.txt;*.text;*.log;*.md;*.srt)\0*.txt;*.text;*.log;*.md;*.srt\0All Files (*.*)\0*.*\0";
          ofn.lpstrFile = buf;
          ofn.nMaxFile = 32768;
          ofn.Flags = OFN_ALLOWMULTISELECT | OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
          if (GetOpenFileNameW(&ofn)) {
            std::vector<std::string> picked;
            std::wstring first = buf;
            const wchar_t* p = buf + first.size() + 1;
            if (*p == L'\0') {
              picked.push_back(WideToUtf8(first));
            } else {
              while (*p) {
                std::wstring f = p;
                picked.push_back(WideToUtf8(first + L"\\" + f));
                p += f.size() + 1;
              }
            }
            if (!picked.empty()) {
              std::string pickDir = DirNameUtf8(picked[0]);
              if (!pickDir.empty()) g_app->currentDir = pickDir;
              g_app->droppedBatchFiles = std::move(picked);
              ScanCurrentDirFiles();
              SendMessageW(g_app->hListFiles, LB_SETSEL, FALSE, -1);
              PreviewSelectedFile();
              UpdateFileSelectionStatus();
            }
          }
          break;
        }
        case ID_BTN_CLEAR_FILES:
          g_app->droppedBatchFiles.clear();
          g_app->hasUserDroppedFiles = false;
          SendMessageW(g_app->hListFiles, LB_SETSEL, FALSE, -1);
          PreviewSelectedFile();
          UpdateFileSelectionStatus();
          break;
        case ID_BTN_SORT_NAME:
          if (g_app->fileSortMode == 0) g_app->fileSortAsc = !g_app->fileSortAsc;
          else { g_app->fileSortMode = 0; g_app->fileSortAsc = true; }
          g_app->settings.fileSortMode = g_app->fileSortMode;
          g_app->settings.fileSortAsc = g_app->fileSortAsc;
          SaveGuiSettings(g_app->settings);
          UpdateSortButtons();
          ScanCurrentDirFiles();
          break;
        case ID_BTN_SORT_SIZE:
          if (g_app->fileSortMode == 1) g_app->fileSortAsc = !g_app->fileSortAsc;
          else { g_app->fileSortMode = 1; g_app->fileSortAsc = true; }
          g_app->settings.fileSortMode = g_app->fileSortMode;
          g_app->settings.fileSortAsc = g_app->fileSortAsc;
          SaveGuiSettings(g_app->settings);
          UpdateSortButtons();
          ScanCurrentDirFiles();
          break;
        case ID_BTN_REFRESH_FILES:
          g_app->droppedBatchFiles.clear();
          g_app->hasUserDroppedFiles = false;
          g_app->recentOutputFiles.clear();
          ScanCurrentDirFiles();
          break;
        case ID_LIST_FILES:
          if (code == LBN_SELCHANGE) {
            g_app->droppedBatchFiles.clear();
            PreviewSelectedFile();
            UpdateFileSelectionStatus();
          }
          break;
        case ID_CB_IN_ENC:
          if (code == CBN_SELCHANGE) PreviewSelectedFile();
          break;
        case ID_BTN_START_FILE:
          StartFileConversionJob();
          break;
        case ID_BTN_CANCEL_FILE:
          g_app->cancelFlag.store(true);
          EnableWindow(g_app->hBtnCancelFile, FALSE);
          SetWindowTextW(g_app->hLblFileStatus, SStr().cancelling);
          break;
        case ID_CHK_WRITE_LOG_MAIN:
          g_app->settings.writeLog = (SendMessageW(g_app->hChkWriteLogMain, BM_GETCHECK, 0, 0) == BST_CHECKED);
          SaveGuiSettings(g_app->settings);
          break;
        case ID_BTN_OPEN_DIR: {
          std::wstring dir = g_app->lastOutDir;
          if (dir.empty() && !g_app->currentDir.empty()) dir = Utf8ToWide(g_app->currentDir);
          if (dir.empty() && !g_app->exeDir.empty()) dir = Utf8ToWide(g_app->exeDir);
          if (!dir.empty()) ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
          break;
        }

        // Text Tab
        case ID_BTN_PASTE_IN: {
          TryPastePlainTextChecked(g_app->hEditInText, hwnd);
          break;
        }
        case ID_BTN_COPY_IN:
          if (g_app->inBuf.active) {
            CommitVirtualInputEdit();
            CopyTextToClipboard(g_app->inBuf.fullText);
          } else {
            CopyTextToClipboard(ReadRichEditWide(g_app->hEditInText, false));
          }
          g_app->copyInFlash = true;
          SetWindowTextW(g_app->hBtnCopyIn, SStr().copied);
          InvalidateRect(g_app->hBtnCopyIn, nullptr, TRUE);
          SetTimer(hwnd, kTimerCopyResetLeft, 1200, nullptr);
          break;
        case ID_BTN_CLEAR_IN:
          KillTimer(hwnd, kTimerVirtualSync);
          g_app->updatingTextOut = true;
          g_app->outCandidates.clear();
          g_app->sealViewActive = false;
          g_app->sealViewText.clear();
          if (g_app->sealLayout) { g_app->sealLayout->Release(); g_app->sealLayout = nullptr; }
          g_app->sealContentH = 0;
          g_app->inBuf.Clear();
          g_app->outBuf.Clear();
          g_app->inHasDiffStyle = false;
          g_app->outHasStyle = false;
          SyncVirtualLayoutAndBars();
          SetRichEditPlainText(g_app->hEditInText, L"");
          SetRichEditPlainText(g_app->hEditOutText, L"");
          if (g_app->hEditSegView && IsWindowVisible(g_app->hEditSegView)) {
            SetRichEditPlainText(g_app->hEditSegView, L"");
          }
          g_app->updatingTextOut = false;
          UpdateSegViewAvailability();
          SetWindowTextW(g_app->hLblTextStatus, SStr().textCleared);
          break;
        case ID_BTN_COPY_OUT:
          if (g_app->outBuf.active) {
            CopyTextToClipboard(g_app->outBuf.fullText);
          } else {
            CopyTextToClipboard(ReadRichEditWide(g_app->hEditOutText, false));
          }
          g_app->copyOutFlash = true;
          SetWindowTextW(g_app->hBtnCopyOut, SStr().copied);
          InvalidateRect(g_app->hBtnCopyOut, nullptr, TRUE);
          SetTimer(hwnd, kTimerCopyResetRight, 1200, nullptr);
          break;
        case ID_CB_OUT_FONT:
          if (code == CBN_SELCHANGE) {
            int sel = static_cast<int>(SendMessageW(g_app->hCbOutFont, CB_GETCURSEL, 0, 0));
            if (sel <= 0 || static_cast<size_t>(sel - 1) >= g_app->outFontList.size()) {
              g_app->settings.outFont.clear();
            } else {
              g_app->settings.outFont = WideToUtf8(g_app->outFontList[static_cast<size_t>(sel - 1)]);
            }
            SaveGuiSettings(g_app->settings);
            ApplyOutputFont(g_app->hEditOutText, true);
            if (g_app->sealViewActive && g_app->hSealView) {
              RebuildSealLayout();
              InvalidateRect(g_app->hSealView, nullptr, FALSE);
            }
          }
          break;
        case ID_CB_OUT_FONT_SIZE:
          if (code == CBN_SELCHANGE) {
            int sel = static_cast<int>(SendMessageW(g_app->hCbOutFontSize, CB_GETCURSEL, 0, 0));
            int delta = 0;
            if (sel == 1) delta = 2;
            else if (sel == 2) delta = 4;
            else if (sel == 3) delta = 6;
            g_app->settings.outFontSizeDelta = delta;
            SaveGuiSettings(g_app->settings);
            ApplyOutputFont(g_app->hEditOutText, true);
            if (g_app->outBuf.active && g_app->hScrollOut) {
              UpdateVirtualScrollBar(g_app->hScrollOut, g_app->outBuf, g_app->hEditOutText);
            }
            if (g_app->sealViewActive && g_app->hSealView) {
              RebuildSealLayout();
              UpdateSealScrollBar();
              InvalidateRect(g_app->hSealView, nullptr, FALSE);
            }
          }
          break;
        case ID_BTN_SWAP_TEXT: {
          HCURSOR oldCur = SetCursor(LoadCursorW(nullptr, IDC_WAIT));
          SendMessageW(g_app->hEditInText, WM_SETREDRAW, FALSE, 0);
          SendMessageW(g_app->hEditOutText, WM_SETREDRAW, FALSE, 0);
          std::wstring outText = g_app->outBuf.active ? g_app->outBuf.fullText
                                                      : ReadRichEditWide(g_app->hEditOutText, false);
          LoadTextIntoInput(std::move(outText));
          SendMessageW(hwnd, WM_COMMAND, ID_BTN_SWAP_LANG, 0);
          RunTextConvert(true);
          SendMessageW(g_app->hEditInText, WM_SETREDRAW, TRUE, 0);
          SendMessageW(g_app->hEditOutText, WM_SETREDRAW, TRUE, 0);
          RedrawWindow(g_app->hEditInText, nullptr, nullptr,
                       RDW_ERASE | RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW);
          RedrawWindow(g_app->hEditOutText, nullptr, nullptr,
                       RDW_ERASE | RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW);
          SetCursor(oldCur);
          break;
        }
        case ID_CHK_LIVE:
          if (SendMessageW(g_app->hChkLive, BM_GETCHECK, 0, 0) == BST_CHECKED) {
            if (GetWindowTextLengthW(g_app->hEditInText) > 0) {
              RunTextConvert(false);
            }
          }
          break;
        case ID_BTN_CONVERT_NOW:
          RunTextConvert(true);
          break;
        case ID_CHK_DIFF:
          if (g_app->inBuf.active || g_app->outBuf.active) {
            if (SendMessageW(g_app->hChkDiff, BM_GETCHECK, 0, 0) == BST_CHECKED) {
              if (!g_app->outBuf.active && !g_app->inBuf.fullText.empty()) {
                RunTextConvert(true);
              } else {
                LoadVirtualSlice(true, g_app->inBuf.topUnit, true);
              }
            } else {
              if (g_app->inHasDiffStyle) {
                ClearRichEditFormatting(g_app->hEditInText);
                g_app->inHasDiffStyle = false;
              }
              if (g_app->outHasStyle) {
                ClearRichEditFormatting(g_app->hEditOutText);
                g_app->outHasStyle = false;
              }
            }
          } else {
            RunTextConvert(false);
          }
          break;
        case ID_CHK_SEG_VIEW: {
          RECT rc; GetClientRect(hwnd, &rc);
          LayoutControls(rc.right, rc.bottom);
          ShowTab(g_app->activeTab);
          if (SendMessageW(g_app->hChkSegView, BM_GETCHECK, 0, 0) == BST_CHECKED) {
            std::string cur = ReadRichEditUtf8(g_app->hEditInText);
            if (!cur.empty()) {
              if (cur.size() > kSegViewMaxBytes) {
                const wchar_t* msg = (g_app->settings.uiLang == UiLang::En)
                                         ? L"(Text exceeds 200 KB; segmentation view skipped.)"
                                         : (g_app->settings.uiLang == UiLang::ZhCn
                                                ? L"（文字超过 200 KB，已略过分词查看。）"
                                                : L"（文字超過 200 KB，已略過分詞檢視。）");
                SetRichEditPlainText(g_app->hEditSegView, msg);
              } else {
                RunTextConvert(false);
              }
            }
          }
          break;
        }
        case ID_CHK_CANDIDATES:
          if (GetWindowTextLengthW(g_app->hEditInText) > 0) {
            RunTextConvert(true);
          } else {
            g_app->outCandidates.clear();
          }
          break;
      }
      return 0;
    }

    case WM_CLOSE:
      if (g_app->jobRunning.load()) g_app->cancelFlag.store(true);
      DestroyWindow(hwnd);
      return 0;

    case WM_DESTROY:
      if (g_app->worker.joinable()) g_app->worker.join();
      ReleaseSealD2DResources();
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

int RunGuiApp(HINSTANCE hInstance) {
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_PROGRESS_CLASS | ICC_LINK_CLASS | ICC_STANDARD_CLASSES};
  InitCommonControlsEx(&icc);

  AppState state;
  g_app = &state;
  state.hInst = hInstance;
  state.exeDir = GetExeDirUtf8();
  state.currentDir = state.exeDir;
  if (!state.exeDir.empty()) {
    state.searchDirs.push_back(state.exeDir + "\\..\\share\\opencc");
    state.searchDirs.push_back(state.exeDir + "\\share\\opencc");
    state.searchDirs.push_back(state.exeDir);
  }

  HMODULE hRich = LoadLibraryW(L"Msftedit.dll");
  if (hRich) {
    state.richEditClass = L"RICHEDIT50W";
  } else {
    LoadLibraryW(L"Riched20.dll");
    state.richEditClass = L"RichEdit20W";
  }

  HDC scr = GetDC(nullptr);
  if (scr) {
    state.dpi = GetDeviceCaps(scr, LOGPIXELSX);
    ReleaseDC(nullptr, scr);
  }
  if (state.dpi <= 0) state.dpi = 96;

  LoadGuiSettings(state.settings);
  ScanConfigs();
  state.openccVersionLabel = ProbeOpenccVersionReadOnly(state.exeDir, state.searchDirs);

  state.brBgFiles = CreateSolidBrush(CurFileTheme().bg);
  state.brBgText = CreateSolidBrush(kThemeText.bg);
  state.brPanel = CreateSolidBrush(CurFileTheme().panel);

  auto mkFont = [&](int pt, int weight, const wchar_t* face) {
    return CreateFontW(-MulDiv(pt, state.dpi, 72), 0, 0, 0, weight, FALSE, FALSE, FALSE,
                       DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
  };
  state.fontUi = mkFont(11, FW_NORMAL, L"Microsoft JhengHei UI");
  state.fontBold = mkFont(11, FW_BOLD, L"Microsoft JhengHei UI");
  state.fontTitle = mkFont(15, FW_BOLD, L"Microsoft JhengHei UI");
  state.fontSmall = mkFont(10, FW_NORMAL, L"Microsoft JhengHei UI");
  state.fontMono = mkFont(11, FW_NORMAL, L"Consolas");

  state.hIconBig = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_APPICON),
                                                 IMAGE_ICON, 48, 48, LR_DEFAULTCOLOR));
  state.hIconSmall = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_APPICON),
                                                   IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
  state.hIcon32 = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_APPICON),
                                                IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR));
  state.hIcon48 = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_APPICON),
                                                IMAGE_ICON, 48, 48, LR_DEFAULTCOLOR));

  WNDCLASSEXW wc{};
  wc.cbSize = sizeof(wc);
  wc.lpfnWndProc = MainWndProc;
  wc.hInstance = hInstance;
  wc.hIcon = state.hIconBig;
  wc.hIconSm = state.hIconSmall;
  wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
  wc.hbrBackground = state.brBgFiles;
  wc.lpszClassName = L"OpenCCPlus_MainWnd";
  RegisterClassExW(&wc);

  int winW = S(1140), winH = S(760);
  int sx = (GetSystemMetrics(SM_CXSCREEN) - winW) / 2;
  int sy = (GetSystemMetrics(SM_CYSCREEN) - winH) / 2;
  std::wstring title = std::wstring(L"OpenCC Pro v") + kAppVerW;
  HWND hwnd = CreateWindowExW(0, wc.lpszClassName, title.c_str(),
                              WS_OVERLAPPEDWINDOW, sx, sy, winW, winH,
                              nullptr, nullptr, hInstance, nullptr);
  if (!hwnd) {
    CoUninitialize();
    return 1;
  }
  ShowWindow(hwnd, SW_SHOW);
  UpdateWindow(hwnd);

  MSG msg{};
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    // Esc in the settings dialog = Cancel (discard, do not save).
    // Focus is usually on a child control, so intercept here instead of
    // relying on the dialog's own WM_KEYDOWN.
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE && state.hSettingsDlg &&
        (msg.hwnd == state.hSettingsDlg || IsChild(state.hSettingsDlg, msg.hwnd))) {
      PostMessageW(state.hSettingsDlg, WM_COMMAND, ID_SET_CANCEL, 0);
      continue;
    }
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }

  DeleteObject(state.fontUi);
  DeleteObject(state.fontBold);
  DeleteObject(state.fontTitle);
  DeleteObject(state.fontSmall);
  DeleteObject(state.fontMono);
  DeleteObject(state.brBgFiles);
  DeleteObject(state.brBgText);
  DeleteObject(state.brPanel);
  if (state.hIconBig) DestroyIcon(state.hIconBig);
  if (state.hIconSmall) DestroyIcon(state.hIconSmall);
  if (state.hIcon32) DestroyIcon(state.hIcon32);
  if (state.hIcon48) DestroyIcon(state.hIcon48);
  g_app = nullptr;
  CoUninitialize();
  return static_cast<int>(msg.wParam);
}

}  // namespace opencc_plus

#endif  // _WIN32
