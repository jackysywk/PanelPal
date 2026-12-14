<p align="center">
  <img src="docs/design/c-poster.png" width="320" alt="PanelPal approval screen">
</p>

<h1 align="center">PanelPal</h1>

<p align="center">
  <b>把一块 ESP32-S3-BOX-3 变成 DeepSeek Harness 的实体状态面板</b><br>
  显示 AI 正在做什么 · 在板子上批准操作 · 预览 AI 提问 · 纯 USB 直连
</p>

<p align="center">
  <img src="https://img.shields.io/badge/ESP32--S3-BOX--3-E7352C?style=flat-square&logo=espressif&logoColor=white" alt="ESP32-S3-BOX-3">
  <img src="https://img.shields.io/badge/ESP--IDF-6.x-4B32C3?style=flat-square" alt="ESP-IDF">
  <img src="https://img.shields.io/badge/PlatformIO-6.x-F6822B?style=flat-square" alt="PlatformIO">
  <img src="https://img.shields.io/badge/DSH-%E2%89%A50.3.0--rc.1-6E40C9?style=flat-square" alt="DSH">
  <img src="https://img.shields.io/badge/font-Noto%20Sans%20TC%20%C2%B7%20OFL-8957E5?style=flat-square" alt="CJK font">
  <img src="https://img.shields.io/badge/license-MIT-2EA44F?style=flat-square" alt="MIT">
</p>

<p align="center">
  <a href="#zh-cn">简体中文</a> · <a href="#english">English</a> · <a href="docs/protocol.md">协议</a> · <a href="docs/hardware-notes.md">硬件笔记</a>
</p>

---

<a id="zh-cn"></a>

## 简体中文

### 这是什么

用一块闲置的 **ESP32-S3-BOX-3**，给 [DeepSeek Harness](https://github.com/deepseek-ai)（DSH）做一个桌上的实体状态灯。
你切走 HDMI、去看别的东西时，一眼就知道 agent 是在干活、在等你批准，还是已经做完。

USB 直连：**没有 WiFi、没有 IP、没有要开的服务器**。
PC 推状态到串口 → 板子出画面、出声音；板子上的按键按下去，就是真正的批准或拒绝。

<p align="center">
  <img src="docs/design/layouts.png" width="520" alt="PanelPal 全部画面">
  <br>
  <sub>设计基准：<code>tools/design_mock.py</code> 生成的 1:1 画面（<code>docs/design/</code>）</sub>
</p>

### 为什么做

- 用 KVM 把显示器切走后，agent 做完没有、是不是卡在批准，全看不见。
- 远程/多任务时，不想一直开着一个终端窗口盯日志。
- 想要一个**不用看屏幕也知道状态**的提示：声音 + 颜色 + 一句人话。

### 能看见什么

| 状态 | 屏幕 | 声音 | 板子上可以做什么 |
|---|---|---|---|
| **IDLE** | 灰底 IDLE | — | MUTE |
| **WORKING** | 蓝底 + 计时器 + 当前工具名/次数 | — | MUTE |
| **APPROVAL** | 橙底 + 待批准的命令预览 | 三声短哔 | **ALLOW / DENY** / MUTE |
| **QUESTION** | 紫底 + AI 问题全文（中文），可翻页 | 两声 blip | 点文字翻页 / MUTE（答案回 PC 选） |
| **DONE** | 绿底 + 用时/工具数 | 「叮咚」 | OK / MUTE |
| **ERROR** | 红底 + 错误信息 | 低音两声 | MUTE |
| **NO LINK** | 灰底 NO LINK | — | — |

<p align="center">
  <img src="docs/design/a-question.png" width="240" alt="AI 提问预览"> &nbsp;
  <img src="docs/design/a-approval-ask.png" width="240" alt="批准预览"> &nbsp;
  <img src="docs/design/b-sessions.png" width="240" alt="多 session 总览">
  <br>
  <sub>AI 提问 · 批准 · 4 个 session 总览</sub>
</p>

<details>
<summary><b>Barry：面板的吉祥物</b>（点开看六种心情）</summary>
<p align="center">
  <img src="docs/design/barry-moods.png" width="420" alt="Barry 的六种表情">
</p>
<p align="center"><sub>沙色小狗 Barry —— 它的表情就是 agent 的状态。面板第一页永远留给它。</sub></p>
</details>

### 硬件与连接

| | |
|---|---|
| 主控 | ESP32-S3，16 MB Flash / 8 MB octal PSRAM @ 80 MHz |
| 屏幕 | 2.4" 320×240 SPI LCD（ILI9341） |
| 触摸 | GT911（I²C） |
| 声音 | ES8311 codec + 扬声器 |
| 连接 | USB-C 原生 USB-Serial/JTAG（`VID_303A&PID_1001`，115200） |
| 实体键 | GPIO1 = MUTE；GPIO0 = 确认（清掉 DONE） |

```
DeepSeek Harness                          ESP32-S3-BOX-3
  ├─ session 事件 ──► panel-plugin ──┐
  ├─ approval 请求 ─────────────────┤   USB CDC 115200        状态机
  └─ ask_user_question 提问 ────────┘  ── @D1 JSON 行 ──►  画面 + 声音 + 触摸
                                                              │
                                          按键/触摸 ◄─────────┘  = 真批准 / 静音 / 翻页
```

- **批准**：plugin 以 waterfall 方式拦截 `approval/request`。插着板子时，面板先**独占**
  决定权（`panelHoldMs`，默认 30 秒）：这段时间按 ALLOW / DENY 就是最终决定；不按就自动
  交给桌面 GUI。这样两边不会同时出现批准卡，面板按了也不会留下过期的桌面提示；
  没插板、拔线或队列满了，直接走桌面 GUI。
- **提问**：`ask_user_question` 期间板子只做**只读预览**，答案仍在 PC 的问题卡里选 ——
  板子不会替你回答。

### 里程碑

| | 内容 | 状态 |
|---|---|---|
| M0 | 工具链、USB 协议、原厂固件已备份 | ✅ |
| M1 | 扬声器提示音 + 按键 | ✅ |
| M2 | ILI9341 屏幕 UI（状态字 / 计时 / 工具计数） | ✅ |
| M3 | GT911 触摸 + 校正（点按看详情、静音、确认） | ✅ |
| M4 | 多 session 总览、板上批准、Barry、随 DSH 自动启动 | ✅ |
| M5 | AI 提问预览：16×16 中文点阵字体、翻页、紫色 QUESTION | ✅ |

### 快速开始

需要：一块 ESP32-S3-BOX-3、USB 线、[DSH](https://github.com/deepseek-ai) ≥ 0.3.0-rc.1（本机实测）、Windows（工具脚本以 PowerShell 为主）。

```powershell
git clone https://github.com/<you>/panelpal.git
cd panelpal
```

**1）烧固件**

```powershell
# 第一次：装 PlatformIO（或用 docs/install.md 里的 uv 流程）
pip install platformio

# 改 firmware/platformio.ini：
#   build_dir = D:/esp32/build  → 项目路径含中文时保留（ASCII 目录），否则可删掉
#   upload_port = COM6          → 改成你的 COM，或删掉让 PlatformIO 自动检测

cd firmware
pio run -t upload
```

> 实测：Flash 1,010,325 B（24.1% / 4 MB），RAM 27,868 B（8.5%）。
> 换一块板子要重做方向/颜色/触控校正，见 `docs/hardware-notes.md`。

**2）挂 plugin**

DSH 里 `Plugins > Add plugin` → 选仓库里的 `panel-plugin/` 文件夹。
DSH 会把插件登记到你本机 profile 的 `link:` 绝对路径，**移动仓库后要重新添加一次**。

如果日志说 `serialport` 载入失败，在 `panel-plugin/` 里用 DSH 自带的 pnpm 重装：

```powershell
node "<DSH 安装目录>\resources\runtime\primary-runtime\dependencies\pnpm\bin\pnpm.mjs" install --node-linker=hoisted
```

**3）插上 USB，打开 DSH**

plugin 会自动找 `VID_303A&PID_1001` 开串口；面板心跳出现 `WORKING` 就通了。
不通就看 `.panel-node.log`，或者跑 `python tools\check-trace.py`。

### 日常使用

```powershell
tools\flash.cmd                  # 建置 + 烧录（会先暂停 plugin，释放 COM）
tools\test-panel.cmd             # 插件离线测试（不占 COM，板子可以继续跑）
python tools\design_mock.py      # 生成 1:1 UI 预览 PNG（不用板子）
.venv\Scripts\python.exe tools\ui-demo.py --scene question   # 在真板上试某个画面
python tools\check-trace.py      # 摘要 .panel-node.log，一句话说出可疑点
python tools\gen_cjk_font.py     # 重新生成中文点阵字体（需要 Noto Sans TC）
```

- 屏幕按键：左下 **BACK**、右下 **MUTE**；批准时变成 **ALLOW / DENY / MUTE**。
- 想自己试某个画面：先建 `.bridge-pause` 让 plugin 放开串口，跑完删掉。
- 问句超过 4 行可以点文字区翻页（右下角有 `n/m` 提示）。

### 项目结构

```
panel-plugin/   DSH Host 插件（主通路：事件 → 串口；板子按键 → 真批准）
firmware/       ESP32 固件（ESP-IDF + PlatformIO，含 16×16 中文点阵）
  components/   esp-bsp 的 es8311 / esp_lcd_ili9341 驱动
bridge/         旧版纯 Python 桥（仅调试或没装 plugin 时备用）
tools/          烧录、校准、UI 预览、字体生成、trace 检查
docs/           protocol.md、install.md、hardware-notes.md、design/（设计基准 PNG）
backup/         本机原厂 16 MB flash 镜像（不入库，仅本机保命用）
```

### 协议速查

PC → 板子：一行一个 JSON，前缀 `@D1|`，例如

```text
@D1|{"v":2,"st":"question","s0":"ESP-32","qi":0,"q":"市场范围：你想分析今天的哪只股票？","f":0,"aid":0}
```

板子 → PC：同样的 JSON 行（心跳、触摸 `tap`、按键动作 `act`）。
完整字段与状态机见 [`docs/protocol.md`](docs/protocol.md)。

### 疑难排解

| 症状 | 处理 |
|---|---|
| 板子完全没反应 / COM 消失 | 拔插 USB；别把 USB 插在 KVM 上 |
| 烧录报 `port busy` | 关掉其它串口程序（Arduino IDE / 串口监视器） |
| 中文显示成 `?` | 旧固件没有中文点阵；本仓库固件内置 16×16 CJK 字体 |
| 画面倒转 / 颜色错 / 触控飘 | 跑 `tools/orient-scan.py`、`color-wizard.py`、`touch-cal.py`，把系数写回固件 |
| plugin 连不上 | 看 `.panel-node.log`；确认 DSH ≥ 0.3.0-rc.1，`serialport` 已装好 |

### 致谢与许可

- 代码：**MIT**（见 `panel-plugin/package.json`；建议在 GitHub 上补一个 `LICENSE` 文件）。
- `firmware/components/`：来自 Espressif esp-bsp，**Apache-2.0**（保留 SPDX 头）。
- 中文点阵字体：由 [Noto Sans TC](https://fonts.google.com/noto/specimen/Noto+Sans+TC) 生成，
  **SIL OFL 1.1**（声明在 `firmware/src/font_cjk.h` 顶部）。
- 原厂 flash 镜像 `backup/hiit_box3-16MB.bin` 不入库（与本项目无关，且体积大）。

> Barry 是第一页永远的主角。

---

<a id="english"></a>

## English

### What it is

**PanelPal** turns an idle **ESP32-S3-BOX-3** into a desk-side status panel for **DeepSeek Harness (DSH)**.
When you switch your monitor away — or step away from the desk — one glance tells you whether the agent
is working, waiting for your approval, or already done.

Plain USB: **no WiFi, no IP, no daemon to babysit.**
The host plugin pushes state over serial, the board shows a face and makes a sound, and its buttons
send real approve/deny decisions back.

<p align="center">
  <img src="docs/design/layouts.png" width="520" alt="All PanelPal screens">
</p>

### Why

- After KVM-switching the monitor away you cannot tell if the agent finished or is stuck waiting for approval.
- You do not want a terminal window open just to watch logs.
- You want status you can *hear and see at a glance*: sound, colour, one human-readable line.

### What you get

| State | Screen | Sound | Buttons on the device |
|---|---|---|---|
| **IDLE** | grey IDLE | — | MUTE |
| **WORKING** | blue + elapsed time + current tool / call count | — | MUTE |
| **APPROVAL** | amber + preview of the pending command | three short beeps | **ALLOW / DENY** / MUTE |
| **QUESTION** | violet + the AI's question (CJK bitmap font), paged | two blips | tap the text to page / MUTE (answer on the PC) |
| **DONE** | green + elapsed / tool count | a small chime | OK / MUTE |
| **ERROR** | red + error text | two low beeps | MUTE |
| **NO LINK** | grey NO LINK | — | — |

<p align="center">
  <img src="docs/design/a-question.png" width="240" alt="question preview"> &nbsp;
  <img src="docs/design/a-approval-ask.png" width="240" alt="approval preview"> &nbsp;
  <img src="docs/design/b-sessions.png" width="240" alt="session overview">
</p>

<details>
<summary><b>Barry, the mascot</b></summary>
<p align="center">
  <img src="docs/design/barry-moods.png" width="420" alt="Barry's six moods">
</p>
<p align="center"><sub>A sand-coloured dog whose face is the agent's state. Page one always belongs to Barry.</sub></p>
</details>

### Hardware

| | |
|---|---|
| MCU | ESP32-S3, 16 MB flash / 8 MB octal PSRAM @ 80 MHz |
| Display | 2.4" 320×240 SPI LCD (ILI9341) |
| Touch | GT911 (I²C) |
| Audio | ES8311 codec + speaker |
| Link | native USB-Serial/JTAG (`VID_303A&PID_1001`, 115200) |
| Buttons | GPIO1 = mute; GPIO0 = acknowledge (clears DONE) |

```
DeepSeek Harness                          ESP32-S3-BOX-3
  ├─ session events ──► panel-plugin ──┐
  ├─ approval requests ────────────────┤   USB CDC 115200        state machine
  └─ ask_user_question ────────────────┘  ── @D1 JSON lines ──► screens + sound + touch
                                                               │
                                          taps/buttons ◄───────┘  real approval / mute / paging
```

- **Approvals** go through a waterfall. While the panel is connected it holds the decision first
  (`panelHoldMs`, default 30 s): an ALLOW / DENY tap is final; if nothing is tapped it hands the
  request to the desktop GUI. That way the two prompts never appear at once, and a panel tap cannot
  leave a stale GUI card behind. No panel, unplugged, or a full queue → the GUI is asked immediately.
- **Questions** are a read-only preview — the panel never answers for you; the answer stays in the
  desktop question card.

### Milestones

M0 toolchain + USB protocol + factory firmware backup · M1 sound + buttons · M2 LCD UI ·
M3 touch + calibration · M4 multi-session overview, on-device approvals, mascot, autostart ·
M5 AI question preview with a 16×16 CJK bitmap font.

### Quick start

You need an ESP32-S3-BOX-3, a USB cable, DSH ≥ 0.3.0-rc.1, and Windows (the helper scripts are PowerShell).

```powershell
git clone https://github.com/<you>/panelpal.git
cd panelpal
```

**1) Flash the firmware**

```powershell
pip install platformio

# edit firmware/platformio.ini:
#   build_dir = D:/esp32/build  → keep it if your repo path contains non-ASCII characters
#   upload_port = COM6          → set your port, or delete the line to auto-detect

cd firmware
pio run -t upload
```

> Measured: 1,010,325 B flash (24.1% of 4 MB), 27,868 B RAM (8.5%).
> A different BOX-3 unit needs its own orientation / colour / touch calibration — see `docs/hardware-notes.md`.

**2) Install the plugin**

In DSH: `Plugins > Add plugin` → pick the `panel-plugin/` folder of this repo.
DSH registers it as a `link:` to an absolute local path, so **re-add it after moving the repo**.

If the log says `serialport` failed to load, reinstall with DSH's bundled pnpm inside `panel-plugin/`:

```powershell
node "<DSH install dir>\resources\runtime\primary-runtime\dependencies\pnpm\bin\pnpm.mjs" install --node-linker=hoisted
```

**3) Plug in USB and open DSH**

The plugin auto-detects `VID_303A&PID_1001`, opens the port, and the panel should start reporting
`WORKING`. If it does not, check `.panel-node.log` or run `python tools\check-trace.py`.

### Daily use

```powershell
tools\flash.cmd                  # build + flash (pauses the plugin and frees the port)
tools\test-panel.cmd             # offline plugin tests (no serial port needed)
python tools\design_mock.py      # render 1:1 UI previews without the board
.venv\Scripts\python.exe tools\ui-demo.py --scene question   # try one screen on the real panel
python tools\check-trace.py      # summarise .panel-node.log into one actionable hint
python tools\gen_cjk_font.py     # regenerate the CJK bitmap font (needs Noto Sans TC)
```

### Layout

```
panel-plugin/   DSH host plugin — events → serial, taps → real approvals
firmware/       ESP32 firmware (ESP-IDF + PlatformIO, CJK bitmap included)
  components/   Espressif es8311 / esp_lcd_ili9341 drivers
bridge/         legacy pure-Python bridge (debug / fallback only)
tools/          flashing, calibration, UI previews, font generation, trace check
docs/           protocol, install notes, hardware notes, design mocks (1:1 PNGs)
backup/         this unit's factory 16 MB flash image (not committed)
```

### Protocol

One JSON object per line, prefixed with `@D1|` in both directions:

```text
@D1|{"v":2,"st":"question","s0":"ESP-32","qi":0,"q":"Which stock should I analyse today?","f":0,"aid":0}
```

The board sends heartbeats, `tap` events and `act` decisions back.
See [`docs/protocol.md`](docs/protocol.md) for the full field list and state machine.

### Licence & credits

- Code: **MIT** (declared in `panel-plugin/package.json`; a `LICENSE` file is a good next step).
- `firmware/components/`: Espressif esp-bsp, **Apache-2.0** (SPDX headers retained).
- CJK bitmap font: generated from **Noto Sans TC**, **SIL OFL 1.1**
  (notice at the top of `firmware/src/font_cjk.h`).
- The factory flash image under `backup/` is not redistributed.
