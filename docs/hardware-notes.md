# BOX-3 硬件實測筆記（2026-12-14）

呢份記錄「試出來」嘅事實，特別係幾個唔查就會踩死嘅坑。改動前請先睇呢份。
協定細節見 `protocol.md`，工具鏈手術史見 `install.md`，里程碑見 `README.md`。

---

## 1. 板上事實（已實測，非猜測）

| 項目 | 值 | 來源 |
|---|---|---|
| 板 | ESP32-S3-BOX-3（rev v0.2），16 MB flash + 8 MB octal PSRAM | 開機 log / esptool |
| USB | `USB\VID_303A&PID_1001`，**COM6**（USB-Serial/JTAG） | 裝置管理員 |
| LCD | ILI9341 320×240，SPI3 @ 40 MHz | esp-bsp + 實測 |
| LCD pin | MOSI 6、SCK 7、CS 5、DC 4、RST 48、BL 47 | `bsp/esp-box-3.h` |
| 背光 | GPIO47，LEDC ch0 / timer0，5 kHz，10-bit | `lcd.c` |
| 觸控 | **GT911** @ I2C `0x5D`，INT = GPIO3，RST 同 LCD 共用 GPIO48 | 實測（見 §3） |
| I2C | SDA 8 / SCL 18，100 kHz（ES8311、GT911 共用） | `i2c_bus.c` |
| 音效 | ES8311（I2C 0x18）+ I2S0，PA_EN 46 | `audio.c` |
| 掣 | GPIO0 = CONFIG（確認）、GPIO1 = MUTE | `pins.h` |
| 原廠 firmware | `backup/hiit_box3-16MB.bin`（16 MB，SHA256 `fb3fda76…f61d7d4`） | 已備份、可還原 |

`esptool` 偵測：`ESP32-S3 (QFN56) (revision v0.2)`、`Embedded PSRAM 8MB (AP_3v3)`。

---

## 2. 屏幕方向：唔可以信 MADCTL

**症狀**：原廠 BSP 嘅 `esp_lcd_panel_mirror(panel, true, true)` 出嚟係 180° 倒轉，
而且**改一隻軸只會轉半個方向**（改 `mirror_x=false` 之後由「左右反」變「上下反」）。

**原因**：呢塊 panel 對 MADCTL 嘅 y-mirror 位反應唔可靠。

**解法**：MADCTL 固定用廠商 init table 嘅 `0x36=0x08`（唔再郁 mirror），
方向交畀**軟件翻 framebuffer**：`ui_set_orient(mode)`，bit0 = 左右、bit1 = 上下。
四個方向都一定到位。

- 本機正確值：**`PANEL_DEFAULT_ORIENT = 2u`（只上下反）**
- 換 panel／換機重搵：`tools/orient-scan.py`（出黃塊左上、紅條喺底、右上 `TOP` 嘅校正卡，每 6 秒轉一次）
- 臨時覆寫：協定欄位 `o`，或 bridge 環境變數 `DSH_PANEL_ORIENT`

---

## 3. 觸控：GT911，兩個坑

### 3.1 探測結果

```
addr=5D acks=1 id=39313100   → I2C 0x5D，product id "911"
```

- 只 `0x5D` 應答（`0x14`、`0x2C` 都唔應）→ 呢塊係 GT911，唔係 TT21100。
- 位址由 RST 上升沿時 INT 嘅電平決定。`touch_prepare()` 喺 `lcd_init()` 之前
  把 INT 拉低並保持，所以 reset 之後一定落到 `0x5D`。

### 3.2 坑一：報告結構有 byte 位移

大部分文件寫「point 由 `0x8150` 開始：id, x, y, size…」。**呢塊唔係**。
由 `0x814E` 連續讀 8 bytes 先啱：

```
[0] status      bit7 = 有新報告, bits3:0 = 點數
[1] track id
[2..3] x  (小端)
[4..5] y  (小端)
[6..7] size
```

用 `0x8150` 起讀會整個位移一個 byte，x/y 變成 `0x4500` 之類嘅垃圾，再被 clamp
成 `(319,0)` —— 表現係「十字永遠跳右上角，好似只 touch 到一次」。

- 清除報告：向 `0x814E` 寫 `0x00`，否則永遠唔會更新。
- 防假訊號：GT911 最多 5 點，`points > 5` 一律當 bus noise 丟棄（之前收過
  `status=0xFF`、8 bytes 全 `0xFF` 嘅假報告）。

### 3.3 坑二：座標系係 portrait，要 swap 軸

GT911 用 **240×320 portrait** 原生座標，螢幕係 landscape，所以**軸要對調**
（任何 x/y 翻轉組合都對唔到）。校正結果（5 點最小二乘）：

```
screen_x = 1.0074 * raw_y + 5.1     rms 5.3
screen_y = -1.0160 * raw_x + 240.3  rms 4.3
screen_x: raw 23…216   screen_y: raw 13…294
```

已燒入 `firmware/src/panel.h`：

```c
#define PANEL_TOUCH_AX    258     /* Q8: (raw * AX) >> 8 */
#define PANEL_TOUCH_BX    5
#define PANEL_TOUCH_AY    (-260)
#define PANEL_TOUCH_BY    240
#define PANEL_TOUCH_SWAP  1
```

驗證輪平均誤差 **11.8 px**（其餘係手指本身誤差，唔值得再建模）。

重新校正：`tools/touch-cal.py`（5 個十字 → 推送仿射 → 再 5 個十字驗證誤差）。
臨時改：協定欄位 `ax/bx/ay/by/sw`（Q8）或 `tf`（純翻轉位，會覆蓋仿射）。

### 3.4 觸控行為

| 動作 | 效果 |
|---|---|
| 點右上角 `MUTE` 熱區（72×24 px，`UI_MUTE_W/H`） | 靜音開關（同 GPIO1 一樣） |
| 點其他位置 | 確認（同 GPIO0 一樣，清 DONE） |
| 校正／測試畫面 | 只顯示，唔觸發動作 |

---

## 4. 顏色：唔係 BGR，係 pixel byte 序

**症狀**：以為係 RGB/BGR 元素序，但實際上顏色似**頻道輪轉**。

用「請揀紅色」嘅色塊問題問出嚟（`tools/color-wizard.py`），三次答案完全一致：

| 我們畫 | 你睇到 | 16-bit 值實際被讀成 | 換算 |
|---|---|---|---|
| 紅 `0xF800` | 藍 | `0x00F8` | R=0, G=7, B=24 |
| 綠 `0x07E0` | 紅 | `0xE007` | R=28, G=0, B=7 |
| 藍 `0x001F` | 綠 | `0x1F00` | R=3, G=56, B=0 |

**原因**：`esp_lcd` 嘅 SPI panel IO 直接 DMA 記憶體裡嘅 `uint16_t`（小端，低 byte 先），
但 ILI9341 要**高 byte 先**。（IDF 只有 i80 有 `swap_color_bytes`，SPI 冇。）

**修法**（`firmware/src/ui.c`，一行搞掂全畫面）：

```c
#define RGB565(r, g, b) \
    ((uint16_t)__builtin_bswap16((uint16_t)((((r) & 0xF8) << 8) | \
                                            (((g) & 0xFC) << 3) | \
                                            (((b) & 0xF8) >> 3))))
```

- 元素序維持廠商表：`0x36 = 0x08`（BGR）、`0x3A = 0x55`（RGB565）
- 顏色模式（MADCTL BGR 位 + INVON）：`PANEL_DEFAULT_COLOR = 1u`（BGR、唔反相）
- 已用六色卡（紅綠藍／黃青紫）逐一核對標籤，**全部正確**
- 工具：`tools/color-wizard.py`（逐色問「邊塊睇落係紅」）、`tools/color-pick.py`（六色卡）、`tools/color-scan.py`（按時序輪 4 個 mode）

---

## 5. 韌體結構

```
src/
  main.c        開機次序、掣、觸控事件、心跳
  link.c/h      USB-Serial/JTAG 收發 + 40 行 JSON 取值器
  lcd.c/h       ILI9341 初始化、framebuffer、flush、顏色模式
  ui.c/h        手繪 UI（無 LVGL）：狀態畫面 + 6 種校正卡
  touch.c/h     GT911 直驅 I2C（無 esp_lcd_touch 依賴）
  i2c_bus.c/h   ES8311 / GT911 共用 I2C master
  audio.c/h     ES8311 + I2S 合成提示音
  panel.h       裝置狀態結構 + 所有校正常數
  pins.h        腳位（全部有出處，唔准猜）
  font_*.h      8×16 / 16×32 bitmap 字型（tools/gen_font.py 生成）
```

開機次序（**有依賴，唔可以亂**）：

```
buttons_init → link_init → i2c_bus_ensure → touch_prepare
  → lcd_init（同時 reset GT911，INT 已拉低 → 0x5D）
  → ui_init → ui_boot_screen → audio_init → touch_init → 主迴圈
```

主迴圈 20 ms：掣 → 觸控 → 心跳（5 s）→ UI 重繪（250 ms）。

實測體積：**309,433 bytes**（Flash 7.4%、RAM 6.0%）。

---

## 6. 建置與燒錄（本機唯一可行指令）

```powershell
$ws='C:\Users\jacky\OneDrive\桌面\Project\ESP-32'
Get-Process cmake,ninja -EA SilentlyContinue | Stop-Process -Force -EA SilentlyContinue
$env:PLATFORMIO_CORE_DIR='D:\esp32\core'; $env:PYTHONUTF8='1'
$env:Path = (($env:Path -split ';') | Where-Object { $_ -and ($_ -notmatch '\\Git\\(cmd|bin|usr\\bin)') }) -join ';'
Set-Location "$ws\firmware"
& 'C:\Users\jacky\anaconda3\Scripts\pio.exe' run *> "$ws\logs\pio-build.log"
& 'C:\Users\jacky\anaconda3\Scripts\pio.exe' run -t upload *> "$ws\logs\pio-upload.log"
```

- 由 agent 執行時必須 `danger-full-access`（sandbox 會令 ninja 起唔到子進程），
  而且**唔可以背景跑**（會靜默失敗）。使用者自己開 PowerShell 冇此限制。
- 燒錄成功判據：`Hash of data verified` + `Hard resetting via RTS pin`。
- 完整環境地雷（中文路徑、Git sh.exe、pip、framework 下載）見 `install.md`。

---

## 7. 工具清單

| 工具 | 用途 |
|---|---|
| `tools/orient-scan.py` | 四個方向 + 校正卡，搵正確 `o` |
| `tools/color-wizard.py` | 逐色問答（紅→綠→藍）自動推斷顏色模式 |
| `tools/color-pick.py` | 六色卡長顯示，肉眼核對 |
| `tools/color-scan.py` | 按時序輪 4 個顏色 mode |
| `tools/touch-test.py` | 觸控測試畫面，十字跟手指 + 印 tap 座標 |
| `tools/touch-diag.py` | 直接讀 GT911 暫存器（`addr/acks/id/raw`） |
| `tools/touch-cal.py` | 5 點校正 → 推送仿射 → 再驗證誤差 |
| `tools/beep-test.py` | 5 個狀態提示音 |
| `tools/preview_ui.py` | 1:1 PNG 預覽（改 UI 前先睇） |

跑任何工具前：**bridge 唔可以同時佔住 COM6**。

---

## 8. 未做／下一步

1. **中文摘要**：目前只做 ASCII，中文字型要 4 MB+ 子集或即時生成。
2. 備份還原未實測：`tools/restore-flash.cmd`。

（M4 已完成：plugin 長駐 → 唔會再 `NO LINK`；多 session 總覽；approval 可操作。）

---

## 9. 觸控靶要放喺下半部（M4 實測）

M4 第一版將 `‹ BACK` 同 `MUTE` 放喺頂部 24 px 條，結果用戶話「出唔返去」。
翻查裝置回報嘅 `tap` 事件：

```
tap x=28 y=18  → nav home     ← 中
tap x=48 y=18  → 冇反應       ← 差 18 px 就中
tap x=42 y=33  → 冇反應       ← y 高過 24
tap x=25 y=24  → 冇反應       ← 差 1 px
```

**唔係壞，係靶太細太貼邊。** 人瞄住個 `‹` 圖示撳，落點散佈喺 x 37–57、y 17–40，
而當時嘅熱區係 `x<30 && y<24` —— 一條 30×24 嘅死角。

規則（已寫入 `ui.c` 的 `ui_hit_test`）：

1. 主要控制全部放**下半部**（y ≥ 168），高度 **48–56 px**。
2. 相鄰掣之間留 8–16 px 空隙；每邊再預鬆 10 px（touch 誤差 ~12 px）。
3. 頂部兩角保留**大範圍**做次要靶（左上 `x<100,y<44` = BACK、
   右上 `x≥240,y<44` = MUTE），因為眼同手都會走去上面。
4. 空白位置**唔好**再無條件送 `ack` —— 亂撳會製造假事件。
