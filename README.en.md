<p align="center">
  <img src="docs/design/c-poster.png" width="320" alt="PanelPal approval screen">
</p>

<h1 align="center">PanelPal</h1>

<p align="center">
  <b>A desk-side status panel for DeepSeek Harness, built on an ESP32-S3-BOX-3</b><br>
  See what the agent is doing · approve from the device · preview AI questions · USB only
</p>

<p align="center">
  <b>English</b> ·
  <a href="README.md">简体中文</a>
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
  <a href="docs/protocol.md">Protocol</a> · <a href="docs/hardware-notes.md">Hardware notes</a> · <a href="docs/install.md">Install notes</a>
</p>

---

### What it is

**PanelPal** turns an idle **ESP32-S3-BOX-3** into a desk-side status panel for **DeepSeek Harness (DSH)**.
When you switch your monitor away — or step away from the desk — one glance tells you whether the agent
is working, waiting for your approval, or already done.

Plain USB: **no WiFi, no IP, no daemon to babysit.**
The host plugin pushes state over serial, the board shows a face and makes a sound, and its buttons
send real approve/deny decisions back.

<p align="center">
  <img src="docs/design/layouts.png" width="520" alt="All PanelPal screens">
  <br>
  <sub>Design baseline: 1:1 renders from <code>tools/design_mock.py</code> (see <code>docs/design/</code>)</sub>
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
  <br>
  <sub>AI question · approval · four-session overview</sub>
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
git clone https://github.com/jackysywk/PanelPal.git
cd PanelPal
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
