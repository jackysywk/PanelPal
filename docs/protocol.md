# PC ⇄ BOX-3 序列協定 v2

純文字、行導向（`\n` 結尾）、UTF-8。因為 USB-Serial/JTAG 同時係除錯出口，
兩個方向都用**固定前綴**區分，雙方只認自己嘅前綴，其餘行直接丟棄。

| 方向 | 前綴 | 用途 |
|---|---|---|
| PC → 裝置 | `@D1\|` | 狀態推送（主線） |
| 裝置 → PC | `@H1\|` | 事件／心跳（bridge 讀） |
| 裝置 → PC | `@L1\|` | 裝置 log（bridge 忽略，人睇） |

## PC → 裝置

```json
@D1|{"v":1,"seq":42,"st":"working","el":37,"tc":7,"tool":"pwsh","proj":"ESP-32","note":"","acts":0}
```

| 欄位 | 型別 | 說明 |
|---|---|---|
| `v` | int | 協定版本，現時 `1` |
| `seq` | int | 遞增序號，裝置用來偵測掉包 |
| `st` | string | `idle` / `working` / `approval` / `question` / `done` / `error` |
| `el` | int | 本回已用秒數 |
| `tc` | int | 本回工具呼叫次數 |
| `tool` | string | 現時工具名，ASCII、≤24 字元，無工具時為 `""` |
| `proj` | string | 專案資料夾名（session `cwd` 的最後一段） |
| `note` | string | 短備註，**v1 只准 ASCII**，≤48 字元 |
| `acts` | int | 本回改動過的檔案數 |
| `o` | int | 螢幕方向 0–3：bit0 = 左右反、bit1 = 上下反。**本機 BOX-3 要 `2`** |
| `col` | int | 顏色模式 0–3：bit0 = BGR 元素序、bit1 = 反相。本機用 `1` |
| `cal` | int | 畫面模式：`0` 正常／`1` 方向卡（黃塊左上／紅條喺底）／`2` 六色塊／`3` 觸控測試／`4` 校正十字／`5` 六色卡／`6` 選色題 |
| `ct` | int | `cal=4` 時要顯示嘅目標點序號（0–4） |
| `ch` | int | `cal=6` 時要問嘅顏色：0 紅、1 綠、2 藍 |
| `tf` | int | 觸控翻轉位（快速除錯用，會覆蓋校正仿射） |
| `ax`/`bx`/`ay`/`by`/`sw` | int | 觸控仿射（Q8）。`screen = (raw*ax)>>8 + bx`，`sw=1` 表示軸對調 |
| `diag` | int | 要求裝置回報 N 次觸控 controller 原始暫存器 |

`o` / `col` 唔係送一次就算：裝置唔會寫 flash，重開機返去韌體預設
（`PANEL_DEFAULT_ORIENT` = `2`、`PANEL_DEFAULT_COLOR` = `1`），所以 bridge
每次推送都帶埋佢哋。觸控仿射同理，預設燒死在 `PANEL_TOUCH_*`。

## 裝置 → PC

| `ev` | 說明 | 額外欄位 |
|---|---|---|
| `boot` | 裝置開機完成 | `fw` 韌體版本（例 `m4.1`）、`touch` GT911 位址（`0x5D` 正常、`none` = 冇應答） |
| `hb` | 心跳，每 5 秒 | `fw` 韌體版本、`up` 開機秒數、`st` 目前狀態、`muted` 靜音、`o`/`col`/`cal`/`tf` 目前設定、`tp` 觸控 controller 有冇應答 |
| `btn` | 實體掣事件 | `id` 掣號（1/2/3）、`st` 當時狀態 |
| `ack` | 確認（清 DONE／ERROR） | `i` = 畫面上嗰個 session index（唔送就由 PC 用自己嘅 focus 猜） |
| `tap` | 觸控事件（每次按下） | `x`/`y` 螢幕座標、`rx`/`ry` 原始值、`st` 狀態 byte、`n` 點數 |
| `tdiag` | 觸控診斷 | `d` 原始暫存器 hex（由 `0x814E` 連續 17 bytes） |

## 邊界情況

- **10 秒**收唔到 `@D1|` → 裝置顯示 OFFLINE（灰）。
- 超過 `BOX_LINE_MAX`（4096）嘅行 → 丟棄並記 `@L1|W|line overflow`。
- 未知 JSON 欄位 → 忽略（向前兼容）。
- 未知 `ev` → bridge 忽略並記 log。
- 同一行重複送（`seq` 相同）→ 裝置忽略。
- 裝置→PC 嘅事件只係 trace 用；真係影響決定嘅只有 `act` / `ack` / `mute`。

## v2：多 session + 可操作批准（M4）

`v` 升到 `2`。**所有新欄位都係可選**：只送 v1 欄位，裝置照舊得一頁 status 畫面。

### PC → 裝置（新增）

```json
@D1|{"v":2,"seq":43,"st":"approval","proj":"ESP-32","tool":"run_code","el":133,
     "tc":7,"acts":3,"n":3,"f":0,"aid":42,
     "s0":"a|ESP-32|run_code|133|7|3","s1":"w|web-app|pwsh|47|2|0",
     "s2":"d|docs|-|725|11|4","s3":"i|ledger|-|2470|0|0"}
```

| 欄位 | 型別 | 說明 |
|---|---|---|
| `n` | int | 有幾個 session 要顯示（0–4），`s0`–`s3` 依次對應 |
| `s0`…`s3` | string | 單一 session：`<st>|<proj>|<tool>|<el>|<tc>|<acts>`。`st` 係單字母 `i`/`w`/`a`/`q`/`d`/`e`；`proj`、`tool` 最多 16 個 ASCII 字元，**唔可以含 `|`**；數字欄位係十進位 |
| `f` | int | 建議聚焦嘅 session index（0–3）。裝置**只會喺用戶未手動揀過**嘅時候採用 |
| `aid` | int | 批准請求 ID。`>0` = 有一個批准等緊，裝置要出 APPROVE／DENY；`0` = 取消或者已經解決 |
| `ask` | string | 呢個批准**批准啲乜**，最多 200 個 ASCII 字元，例：`pwsh: pio run -t upload`。裝置第 1 頁折成兩行（每行 25 字、旁邊有 Barry），第 2 頁起收埋 Barry 用全寬 4 行；撳文字區翻頁。`aid = 0` 時裝置自動清走 |
| `q` | string | 等緊你答嘅 `ask_user_question`：問題、header 同選項 label，**UTF-8**（可以用中文），以 `\n` 分行，最多 600 字。裝置用內建 16x16 中文點陣字型顯示，第 1 頁 4 行（旁邊 Barry），第 2 頁起收埋 Barry 用全寬 4 行；撳文字區翻頁。`""` = 冇問題 |
| `qi` | int | `q` 屬於邊個 session row（`s0`–`s3` 嘅 index），`-1` = 冇。裝置只會喺嗰行上咗 detail 頁時顯示 `q` |

頂層 `st`/`proj`/`tool`/`el`/`tc`/`acts` 照舊，代表**聚焦中**嘅 session
（detail 頁直接用它，唔使拆 `s*`）。

### `question`（等緊你答問題）

DSH 嘅 `ask_user_question` 會令回合停低等人答。plugin 見到 `tool/call`
就叫呢個 session 做 `question`（`q`），答案照舊喺 PC 嘅問題卡度揀；
面板係**預覽 + 通知**（紫色 + 兩聲 blip），唔會代你答。

- `qi` 一出現，裝置會自動跳去嗰個 session 嘅 detail 頁（同 approval 一樣）；
  你可以之後自己撳返去其他 session。
- 問題太長就撳文字區翻頁（同 `ask` 一樣）；右下角 `n/m tap for more`。
- `q` 清空（例如你答完，或者工具做完）→ 即刻返回普通 WORKING/DONE 畫面。

### 裝置 → PC（新增）

| `ev` | 說明 | 額外欄位 |
|---|---|---|
| `act` | 用戶喺螢幕撳咗批准用嘅掣 | `a` = `allow`/`deny`、`aid` = 對應請求 ID、`i` = session index |
| `mute` | 用戶撳咗右上角靜音 pill | `muted` 新狀態 |
| `nav` | 畫面切換 | `v2` = `home`／`detail`、`i` = session index |

### 行為約定

- `aid > 0` 時 detail 頁底部換成 APPROVE／DENY；`aid` 變回 `0`（例如用戶喺
  GUI 答完）→ 立即縮返普通畫面，唔會留住兩個過期掣。
- 裝置**同一時間只會處理一個** approval。
- `n == 1` → 開機直接入 detail；`n >= 2` → 開機入 home（列表）。
- 用戶撳過 `‹`（home）或者撳過某一行之後，`f` 唔會再覆蓋佢嘅選擇。
- `seq` 跳號唔算錯，只係未必每一次狀態變化都睇得到。
