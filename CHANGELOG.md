# Changelog

## v0.0.1.3

- 同步 OpenCC-Plus v0.0.6.3：優化 `FastJieba::Segment()` 熱路徑：改為邊解碼邊切句（常駐 L1 Cache）、合併 4 個 BMP 查表為單一緊湊 `BmpEntry` struct、移除多餘 `mpStart`/`mpLen` 重建迴圈；演算法與輸出與官方完全一致（雲端單執行緒 `tw2sp_jieba` 實測 581.6 → 505.6 ms，**-13.1%**）。
- 穩定性強化：`ThreadPool` 以 `std::exception_ptr` 捕捉背景例外並補上 `ncl == 0` 防護；統一抽離 64-bit RAII 讀檔 helper（`ScopedFile` / `_ftelli64` / `ftello`）；`FastJieba` 改用 locale 無關之 `std::from_chars` 並補上 Trie `edgeCount` 溢位檢查；`--in-place` 暫存檔名加入 PID + 時間戳；`ResourceZip` 補上 128 MiB 單檔上限、`..` 路徑正規化與 mutex 保護；CI 固定 `BYVoid/OpenCC` commit。
- 文件對齊：明確說明 CLI 預設使用全部邏輯核心（`-t <N>` 可指定）、GUI 預設保留 2 條核心（`核心數 − 2`，設定內可切換）以維持介面流暢。

## v0.0.1.2

- 同步 OpenCC-Plus v0.0.6.2：新增 8 KiB BMP 候選字元 bitmap 跳字，非候選字元整段略過，提升轉換速度；設定視窗新增 Esc 等於取消（不儲存變更直接關閉）。
- 檔案轉換進度條取消 Windows 預設光澤動畫（完成後淺光滑一次），顏色維持原本綠色。

## v0.0.1.1

- 同步 OpenCC-Plus v0.0.6.1：交換只對子控制項重繪、Diff 色塊殘影修正、虛擬捲軸門檻 200 KB／3,000 行、關於三語更新、檔案清單名稱／大小排序並記憶至 `opencc-pro.ini`。
- 內建詞庫更新至官方 OpenCC `b53112d`（2026/12/31）。

## v0.0.1.0

- 以 Antigravity 生成的 OpenCC-Plus 為基礎，內建官方 OpenCC 詞庫與結巴三檔（壓縮打包於執行檔內），單一檔案即可使用。
- 外部詞庫存在時無條件優先（不檢查日期）。
- 圖示右上角 `+` 改為 `P`。
- GUI 記住上次轉換模式；`opencc-pro.ini` 無寫入權限時自動改存 `%APPDATA%\OpenCC-Pro\`，記錄檔 `opencc-pro.log` 與 ini 同目錄並只保留最後 100 行。
- 修正模式名稱顯示亂碼（`swprintf` `%S` 相容性），模式清單刷新保留選取位置。
- 補齊內建結巴模式設定（7 個 `*_jieba.json`），單檔即可選用。
