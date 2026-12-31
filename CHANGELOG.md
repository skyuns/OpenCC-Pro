# Changelog

## 0.0.1.0

- 以 Antigravity 生成的 OpenCC-Plus 為基礎，內建官方 OpenCC 詞庫與結巴三檔（壓縮打包於執行檔內），單一檔案即可使用。
- 外部詞庫存在時無條件優先（不檢查日期）。
- 圖示右上角 `+` 改為 `P`。
- GUI 記住上次轉換模式；`opencc-pro.ini` 無寫入權限時自動改存 `%APPDATA%\OpenCC-Pro\`，記錄檔 `opencc-pro.log` 與 ini 同目錄並只保留最後 100 行。
- 修正模式名稱顯示亂碼（`swprintf` `%S` 相容性），模式清單刷新保留選取位置。
- 補齊內建結巴模式設定（7 個 `*_jieba.json`），單檔即可選用。
