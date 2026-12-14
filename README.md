# ESP32-S3-BOX-3 → DSH 狀態面板

用一部閒置嘅 ESP32-S3-BOX-3，做 DeepSeek Harness（DSH）嘅**實體狀態燈**。
解決嘅問題：用 KVM 切走 HDMI 之後，唔知 agent 做完未、抑或卡住等你批准。

USB 直連（冇 WiFi、冇 IP、冇要開嘅伺服器）：
**PC 推狀態 → 序列埠 → 板仔出聲／出畫面**。

```
┌─ Windows ────────────────────────────────┐
│ DeepSeek Harness                         │
│   └ ~/.dsh/sessions/**.jsonl.zstd        │
│            │ 增量解壓 + 事件狀態機        │
│       [bridge] Python 常駐                │
│            │ USB CDC (COM6)              │
└────────────┼─────────────────────────────┘
             ▼
   ┌─ ESP32-S3-BOX-3 ─────────────┐
   │ 狀態機 → 喇叭提示音 + 螢幕    │
   │ 掣：靜音 / 確認              │
   └──────────────────────────────┘
```

## 你會得到咩

| 情況 | 板仔反應 |
|---|---|
| agent 思考中 | 藍色 WORKING + 計時器 |
| agent 跑工具 | 顯示工具名（`pwsh`、`read`…）+ 次數 |
| **等你批准** | 橙色 APPROVAL + **三短嗶** |
| **AI 問你嘢**（`ask_user_question`） | 紫色 QUESTION + **兩下 blip**，面板摺行顯示問題、選項（中文 OK），答案喺桌面揀 |
| **做完** | 綠色 DONE + **「叮咚」** |
| 出錯 | 紅色 ERROR + 低音兩下 |
| USB 斷開 | 灰色 NO LINK |

唔使望住螢幕都知發生咩事 —— 出聲設計係重點。

## 里程碑

| | 內容 | 狀態 |
|---|---|---|
| M0 | 工具鏈、USB 協定、原廠 firmware 已備份 | ✅ |
| M1 | 喇叭提示音 + 掣 | ✅ |
| M2 | ILI9341 螢幕介面（狀態字／計時／工具數） | ✅ |
| M3 | GT911 觸控 + 校正（點右上角靜音、點其他地方確認） | ✅ |
| M4 | 多 session 總覽、approval 操作、吉祥物、開機自動啟動 | ✅（一般中文摘要未做） |
| M5 | AI 問問題時面板預覽題目／選項（16x16 中文點陣字型，答案仍喺桌面） | ✅ |

實測（2026-12-14 11:37）：固件 309 KB（Flash 7.4%、RAM 6.0%），
`esptool` 寫入 `0x00010000` 並校驗通過；bridge 推送狀態後裝置心跳回報
`WORKING` → `ERROR` → `IDLE`，螢幕與提示音同步。

### M4：吉祥物 + 多 session + 真正批准

- 吉祥物 **Barry**：沙色狗、左耳低右耳高、橙頸圈，六種表情對應六個狀態。
- **兩頁 UI**：`home` 一次過睇 4 個 session；點一行入 `detail` 睇詳情 + 大掣。
  只有一個 session 時直接入 detail。
- **批准可以喺板上面做**：`approval/request` 由 plugin 以 waterfall 攔截，
  板仔撳 ALLOW／DENY 就等於喺 GUI 答。GUI 有 2 秒優先權，唔會搶走桌面嘅提示。
- **開機自動啟動**：plugin 住喺 DSH 入面，DSH 一開就推狀態，唔使再手動開 bridge。

### M5：AI 問問題時，面板唔再靜英英

AI 用 `ask_user_question` 問你嘢嗰陣，回合會停低等人答。之前面板只當佢係一個
普通 tool call（WORKING + 截斷嘅 `ask_user_questio`），完全睇唔出佢等緊你。
而家：

- `question` 狀態（紫色）＋兩下 blip，`q`/`qi` 欄位帶住問題同所屬 session row；
- 面板用**內建 16x16 中文點陣字型**顯示問題、header 同選項 label（可以撳文字翻頁）；
- 答案照舊喺桌面嘅問題卡度揀 —— 面板只做預覽／提示，唔會代你答。
- 字型由 `tools/gen_cjk_font.py` 從 Noto Sans TC 產生（SIL OFL 1.1），
  已經 checked in，正常 build 唔使再跑。

### 三個實測坑（詳細見 [docs/hardware-notes.md](docs/hardware-notes.md)）

| 坑 | 真相 | 現況 |
|---|---|---|
| 螢幕 180° 倒轉、改極只轉半個方向 | 呢塊 panel 唔可靠咁反應 MADCTL y-mirror | 方向改軟件翻 framebuffer，`PANEL_DEFAULT_ORIENT = 2` |
| 顏色似「頻道輪轉」（紅變藍、綠變紅） | `esp_lcd` SPI DMA 記憶體小端 byte，但 ILI9341 要高 byte 先 | `ui.c` 的 `RGB565()` 加 `__builtin_bswap16()`，已全對 |
| 觸控座標亂飛、永遠跳右上角 | 報告結構位移一個 byte + GT911 係 portrait 要 swap 軸 | 由 `0x814E` 連讀 8 bytes；仿射已燒入 `PANEL_TOUCH_*`（驗證誤差 11.8 px） |

重做校正（換機／換 panel 時）：

```powershell
C:\Users\jacky\anaconda3\python.exe tools\orient-scan.py   # 方向：四選一
C:\Users\jacky\anaconda3\python.exe tools\touch-cal.py     # 觸控：5 點校正 + 驗證
C:\Users\jacky\anaconda3\python.exe tools\color-wizard.py  # 顏色：逐色問答
```
## 目錄

```
panel-plugin/    DSH Host plugin：讀 session 事件 → 推序列埠；板仔嘅掣 → 真批准
bridge/          PC 側（Python）：讀 session log → 推序列埠
firmware/        ESP32 側（PlatformIO + ESP-IDF）：收協定 → 出聲／出畫面
  components/    由 espressif/esp-bsp 引入嘅驅動（es8311、ili9341）
tools/           安裝、燒錄、還原、字型產生、UI 預覽
docs/design/     1:1 UI mock（tools/design_mock.py 出圖，係 UI 嘅設計基準）
backup/          原廠 hiit_box3 16 MB flash 映像（保命用）
docs/protocol.md PC ⇄ 裝置 協定規格
docs/hardware-notes.md 硬件實測筆記：方向、顏色 byte 序、觸控校正（改嘢前先睇）
```

> `panel-plugin/` 係**主要**通路（DSH 一開就自動跑）。`bridge/` 係舊嘅純 Python
> 版本，只保留做除錯同無 plugin 時嘅後備。

## 日常使用

```powershell
# 0) 一次性：安裝 plugin（之後 DSH 啟動就會自己行）
#    Plugins > Add plugin > 揀 panel-plugin\ 資料夾；
#    或者由 agent 用 plugin_manager install_bundle 安裝。
#    若 serialport 載入失敗，喺 panel-plugin\ 內跑：
#    node <pnpm.mjs> install --node-linker=hoisted

# 1) 改完韌體要燒錄
tools\flash.cmd

# 2) 睇 UI 設計（出 1:1 PNG，唔使部板）
python tools\design_mock.py

# 3) 跑 plugin 嘅離線測試（唔使部板、唔佔 COM6，plugin 照跑都得）
tools\test-panel.cmd

# 4) 板仔有咩唔對路：睇 plugin 嘅 trace 摘要
python tools\check-trace.py

# 5) 想試某個畫面（會佔住 COM6，plugin 要暫停）
tools\pause-bridge.cmd 或 建立 .bridge-pause 檔案
.venv\Scripts\python.exe tools\ui-demo.py --scene approval
.venv\Scripts\python.exe tools\ui-demo.py --scene question   # AI 問問題嘅畫面
```

- 燒錄前 `flash.cmd` 會先建立 `.bridge-pause`，plugin 見到就放開 COM6，燒完自動重連。
- 螢幕掣：左下 **BACK**、右下 **MUTE**；批准時變 **ALLOW / DENY / MUTE**。
- 實體掣：**GPIO1（MUTE）** 靜音開關、**GPIO0（CONFIG）** 確認清走 DONE。
- 換字型／加中文字：`python tools/gen_cjk_font.py`（要 Noto Sans TC；輸出
  `firmware/src/font_cjk.h` 已經 checked in）。
- 觸控靶一律 ≥48 px 高、放喺**下半部** —— 詳見 docs/hardware-notes.md §9。
- **`.panel-node.log`**（專案根目錄）係 plugin 嘅 bring-up trace：每一幀裝置事件、
  每一次批准狀態轉換、每次開／關埠都有一行。滿 256 KB 會輪替成 `.panel-node.log.1`
  （唔會就咁清走，上一段仲睇得返）。板仔有咩唔對路，第一個睇呢個檔；
  `python tools\check-trace.py` 會幫你摘要同一句講出可疑地方。

## 搬去另一台機（clone 之後）

Repo 只帶**源碼**；以下唔會入 git（見 `.gitignore`）：`node_modules/`、`.venv/`、
PlatformIO 工具鏈、`backup/*.bin`（16 MB 原廠映像）、`tools/uv/`、`.panel-node.log*`。

新機要過三關：

1. **掛 plugin**（DSH 要 ≥ 0.3.0-rc.1，同 `panel-plugin/package.json` 嘅 `engines.dsh`）
   - `Plugins > Add plugin` → 揀 clone 出嚟嘅 `panel-plugin\` 資料夾。
   - plugin bundle 喺 repo 嘅 subfolder，所以**要 clone 完再揀資料夾**，唔可以直接填 git URL。
   - 正常 Add plugin 會自己裝 `serialport`；如果日誌話載入失敗，喺 `panel-plugin\` 內
     用 DSH 內置 pnpm 重裝（路徑跟返你部機）：

     ```powershell
     node "<DSH 安裝目錄>\resources\runtime\primary-runtime\dependencies\pnpm\bin\pnpm.mjs" install --node-linker=hoisted
     ```

2. **燒固件**（新機第一次）
   - 裝 PlatformIO + ESP-IDF：`docs/install.md` 有重建步驟。如果新機路徑全 ASCII，
     可以簡化做普通 `pio run`（唔使 `D:\esp32` 嗰啲 workaround）。
   - 改 `firmware/platformio.ini` 兩行：
     - `build_dir = D:/esp32/build` → 刪走（用預設 `.pio/build`）或改做新機路徑；
     - `upload_port = COM6` → 改做新機嘅 COM，或刪走等 PlatformIO 自動偵測。
   - 跑 `tools\flash.cmd`，或者喺 `firmware\` 內 `pio run -t upload`。
   - 如果係**另一塊** BOX-3（唔係本機嗰塊），方向／顏色／觸控都要重校：
     `tools\orient-scan.py`、`tools\color-wizard.py`、`tools\touch-cal.py`，
     再將結果寫返 `PANEL_DEFAULT_ORIENT` 同 `PANEL_TOUCH_*`（詳見 docs/hardware-notes.md）。

3. **接返 DSH**：plugin 會自己搵 `VID_303A&PID_1001` 開埠；DSH 開住、板仔插 USB，
   心跳出 `WORKING` 就通。唔通就睇 `.panel-node.log` 同 `python tools\check-trace.py`。

## 上 GitHub

```powershell
# 本機已 git init + 第一次 commit；只差 remote
git remote add origin https://github.com/<你>/esp32-dsh-panel.git
git push -u origin main
```

- DSH profile 嘅插件登記係 `link:` 到你本機嘅絕對路徑（`~/.dsh/profiles/desktop/package.json`），
  **唔會**跟 repo 走；新機用 Plugins > Add plugin 重新登記一次就得。
- 授權：plugin MIT；`firmware/components/` 係 Espressif 嘅 Apache-2.0（保留 SPDX 頭）；
  中文點陣字型來自 Noto Sans TC，SIL OFL 1.1（聲明喺 `firmware/src/font_cjk.h` 頂）。

## 還原原廠 firmware

```powershell
tools\restore-flash.cmd
```

會把 `backup/hiit_box3-16MB.bin` 原封不動寫回（SHA256 記錄在 `backup/SHA256SUMS.txt`）。

## 疑難排解

| 症狀 | 原因 / 處理 |
|---|---|
| 板仔完全冇反應、COM 埠消失 | 可能被推入 download 模式：拔插 USB。或 KVM 連 USB 一齊切走 —— 請把 USB 插去**唔經 KVM** 嘅埠 |
| bridge 說 `no ESP32-S3 USB serial device found` | 部機冇接／驅動未上。用 `pnputil /enum-devices /connected /class Ports` 確認有 `VID_303A&PID_1001` |
| 燒錄失敗 `port busy` | 有另一個程式（Arduino IDE / 序列埠監視器）佔住 COM6 |
| 畫面 180° 倒轉／左右反 | 用 `tools\orient-scan.py` 搵方向，再改 `PANEL_DEFAULT_ORIENT`（本機 = `2`） |
| 顏色似「頻道輪轉」（紅變藍、綠變紅） | Pixel 高低 byte 掉轉：確認 `ui.c` 嘅 `RGB565()` 有 `__builtin_bswap16()` |
| 觸控位置偏／軸對調 | 跑 `tools\touch-cal.py` 重新量，把係數寫入 `PANEL_TOUCH_*` |
| 觸控完全冇反應 | `tools\touch-diag.py` 睇 GT911 有冇應答（正常係 `id=39313100`、`addr=5D`） |
| 中文顯示成 `?` | 畫面只做 ASCII／內建 8x16 字型；中文摘要要 CJK 子集字型（未做，見 M4 餘項） |

### 環境備註（重要）

呢部機嘅 **`pip` 喺 DSH sandbox 內會卡死**（下載時 stall），但 `urllib` 正常。
因此本專案用 **`uv`** 管理所有 Python 依賴，並用 `tools/` 內嘅腳本繞過 pip：

- `tools/uv/uv.exe` —— 獨立 binary，唔靠 pip
- PlatformIO 個 IDF venv 用 uv 預先餵滿，再寫 `pio-idf-venv.json` 令 PlatformIO 唔會再跑 pip
- `framework-espidf` 套件若下載卡住，由快取 tarball 手動解壓到 `.pio-core/packages/`

另外呢個資料夾喺 OneDrive 內。**目前 OneDrive 冇運行**（所以冇問題）；
如果你開返同步，請先排除 `.pio-core/`、`.uvcache/`、`firmware/.pio/`（合共幾 GB），
同埋 `panel-plugin/node_modules/`、`.pnpm-store/`（幾萬個細檔，同步會好慢）。
