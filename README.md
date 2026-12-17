<div align="center">

# S31 Buddy

### A physical approve button for Claude Code

**Claude wants to run `git push`. Your desk lights up, a small robot gets nervous, and you tap _Approve_ without leaving your coffee.**

A touchscreen desk companion for **Claude Code / Claude Cowork**, built on the **ESP32-S31** with a 4.96" 480×854 display.
It shows what your agents are doing and lets you **approve or deny tool calls with one tap**, over encrypted Bluetooth LE.

[![ESP32-S31](https://img.shields.io/badge/ESP32--S31-RISC--V%20320MHz-E7352C?logo=espressif&logoColor=white)](https://www.espressif.com/)
[![ESP-IDF](https://img.shields.io/badge/ESP--IDF-v6.1-blue)](https://github.com/espressif/esp-idf)
[![LVGL](https://img.shields.io/badge/LVGL-9.5-343839)](https://lvgl.io)
[![BLE](https://img.shields.io/badge/BLE-Claude%20Hardware%20Buddy-D97757)](https://github.com/anthropics/claude-desktop-buddy)
[![License](https://img.shields.io/badge/license-Apache--2.0-green)](LICENSE)

English | [简体中文](README_zh.md)

<img src="docs/images/hero.png" alt="S31 Buddy screens: live session dashboard, permission card, Chinese prompt" width="880">

</div>

---

## Why

Coding agents are great until they stop and wait for a "yes" while you're in another window, on a call, or making tea.
S31 Buddy sits next to your keyboard and makes that moment impossible to miss.

- 🔔 **Never miss a permission prompt.** A card slides up with the tool name and the exact command. Tap **Approve** or **Deny** and the answer goes straight back to Claude.
- 👀 **See your agents at a glance.** Open sessions, running and waiting counts, today's tokens, recent activity, and Claude's latest message.
- 🤖 **Spark, the mascot.** An original animated character that sleeps, works, gets anxious when you're needed, and celebrates (or sulks) after you decide.
- 🔒 **Encrypted by default.** LE Secure Connections pairing with a 6-digit code shown on the screen. The UART characteristics only accept writes and notifications over an encrypted link.
- 🀄 **Full Chinese support.** All 6,763 GB2312 characters (Noto Sans SC), so Chinese prompts and logs render properly.
- 🧩 **No cloud, no API keys, no extra software.** It uses the Hardware Buddy bridge built into the Claude desktop app.

## Demo

<div align="center">
<img src="docs/images/demo.gif" alt="Scripted session: pairing, working, approve a git push, deny a cleanup command" width="300">

<sub>Pair → work → approve <code>git push</code> → deny <code>rm -rf ./build</code>. Rendered from the firmware's own UI code with <a href="tools/preview">tools/preview</a>.</sub>
</div>

## How it works

```mermaid
flowchart LR
    A["Claude Code / Cowork<br/>session"] --> B["Claude desktop app<br/>Hardware Buddy (Developer Mode)"]
    B -- "BLE · Nordic UART Service<br/>JSON heartbeats, prompts" --> C["ESP32-S31<br/>S31 Buddy firmware"]
    C -- "{cmd: permission,<br/>decision: once | deny}" --> B
    C --> D["4.96&quot; 480×854 touch LCD<br/>tap Approve / Deny"]
```

The Claude desktop app (macOS / Windows) can connect Claude Code and Cowork to maker hardware over BLE.
It is documented in [anthropics/claude-desktop-buddy](https://github.com/anthropics/claude-desktop-buddy).
S31 Buddy implements that protocol: heartbeat snapshots, turn events, time sync, owner and name commands, status acks, permission decisions, unpairing, and passkey pairing. Folder push is not supported yet.

## Hardware

| | |
| --- | --- |
| Board | **DOIT ESPS31-DevKit**: ESPS31-32 module (ESP32-S31, dual-core RISC-V @ 320 MHz, Wi-Fi 6, BT 5.4 LE, in-package PSRAM). Made by [DOIT](http://www.doit.am) |
| Display | 4.96" ST7102 TDDI panel, 480×854, RGB565 parallel, integrated capacitive touch |
| Also on board (not used yet) | ES8311 codec + speaker amp, microphone, DVP camera (GC2145), microSD |
| Connection | USB-C labelled **UART** (CH340) for flashing |

Nothing to wire or solder. Flash it and put it on your desk.

> **Tip:** don't press the BOOT key while it's running. On this board BOOT shares GPIO61 with the LCD chip-select.

## Quick start

**1. Build and flash** (ESP-IDF **v6.1**; ESP32-S31 is a preview target, so commands need `--preview`):

```bash
idf.py --preview set-target esp32s31
idf.py --preview -p COM7 flash monitor
```

On Windows, ESP-IDF breaks on non-ASCII project paths. [`tools/build.ps1`](tools/build.ps1) mirrors the project to an ASCII folder and builds there:

```powershell
.\tools\build.ps1 flash monitor -Port COM7
```

**2. Connect to Claude**

1. In the Claude desktop app: **Help → Troubleshooting → Enable Developer Mode**
2. **Developer → Open Hardware Buddy… → Connect**, then pick `Claude-S31-XXXX`
3. Type the 6-digit code shown on the S31 screen when your OS asks to pair

That's it. The desktop app reconnects automatically from now on. **Forget** in the Hardware Buddy window also clears the bond on the device.

## No board yet? Two ways to try it

**See the UI on your PC.** [`tools/preview`](tools/preview) compiles the real `main/ui` code with LVGL on Windows (MSVC), plays a scripted Claude session, and writes the PNGs and the GIF above:

```powershell
.\tools\preview\render.ps1
```

**Drive a real board without Claude.** [`tools/sim_desktop.py`](tools/sim_desktop.py) plays the desktop side over BLE (idle → working → approval → Chinese approval → idle). Useful for development and for filming demos:

```bash
pip install bleak
python tools/sim_desktop.py --loop
```

## Configuration

`idf.py menuconfig` → **S31 Buddy**

| Option | Default | |
| --- | --- | --- |
| `BUDDY_BLE_REQUIRE_ENCRYPTION` | on | Require an encrypted link. Turn off only for bench tools that can't pair |
| `BUDDY_BACKLIGHT_PERCENT` | 80 | Backlight brightness |

## Project layout

| Path | What it does |
| --- | --- |
| `main/board/doit_s31_panel.c` | ST7102 init over a 9-bit bit-banged SPI that shares GPIO0/1 with I²C, plus RGB panel setup |
| `main/board/display.c` | Two PSRAM frame buffers, LVGL direct mode, tear-free page flips, VSYNC timestamps |
| `main/board/touch.c` | TDDI touch driver: every I²C read is scheduled inside the panel's vertical front porch, so touch never disturbs the picture |
| `main/buddy/ble_nus.c` | NimBLE Nordic UART Service, passkey pairing, MTU-sized notifications |
| `main/buddy/protocol.c` | Hardware Buddy protocol: snapshots, turns, time, commands and acks, decisions |
| `main/ui/` | Dashboard, permission card, pairing screen, Spark the mascot |
| `main/fonts/` | GB2312 Noto Sans SC 16 px bitmap font (regenerate with `tools/gen_cjk_font.py`) |
| `tools/` | Build script, PC preview, desktop simulator, font generator |

## Roadmap

- [x] Hardware Buddy protocol over encrypted BLE
- [x] Dashboard, one-tap approvals, animated mascot
- [x] Full GB2312 Chinese font
- [ ] 🔊 Voice alerts on the ES8311 + speaker ("Claude needs you", "All done")
- [ ] 📷 Presence detection with the camera: dim when you leave, chime when you're back
- [ ] 🧠 Hooks for other agents (Codex, Cursor, Gemini CLI) over Wi-Fi
- [ ] 🖨️ 3D-printable desk stand
- [ ] OTA updates

## Status

**v0.1, early release.** The firmware builds cleanly with ESP-IDF v6.1. The screenshots and GIF come from the real UI code rendered on a PC.
Hardware bring-up on the DevKit is in progress, so expect rough edges. Bug reports and photos of your build are very welcome!

If you like the idea, a ⭐ helps others find it.

## Credits

- LCD and touch bring-up ported from [SmartArduino/pxa-workspace](https://github.com/SmartArduino/pxa-workspace) (`firmware/boards/doit-esp32s31-devkit`)
- Protocol: [anthropics/claude-desktop-buddy](https://github.com/anthropics/claude-desktop-buddy) `REFERENCE.md` (no code reused)
- [LVGL](https://lvgl.io) (MIT), [cJSON](https://github.com/DaveGamble/cJSON) (MIT), [Noto Sans SC](https://github.com/notofonts/noto-cjk) (SIL OFL 1.1, see `main/fonts/OFL.txt`)

## License

Apache-2.0, see [LICENSE](LICENSE). The bundled font data is under the SIL Open Font License 1.1.

<sub>S31 Buddy is an independent community project and is not affiliated with or endorsed by Anthropic. "Claude" is a trademark of Anthropic, PBC.</sub>
