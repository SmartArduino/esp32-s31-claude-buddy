<div align="center">

# S31 Buddy

### 给 Claude Code 装一个实体“批准键”

**Claude 想执行 `git push`？桌上的小屏幕亮起，小怪兽急得冒感叹号，你点一下“批准”就行，不用切窗口，不用放下咖啡。**

基于 **ESP32-S31** 和 4.96 寸 480×854 触摸屏的 **Claude Code / Claude Cowork 桌面伙伴**：
实时显示 Agent 在做什么，需要权限时**点屏幕即可批准或拒绝**，全程走加密蓝牙。

[![ESP32-S31](https://img.shields.io/badge/ESP32--S31-RISC--V%20320MHz-E7352C?logo=espressif&logoColor=white)](https://www.espressif.com/)
[![ESP-IDF](https://img.shields.io/badge/ESP--IDF-v6.1-blue)](https://github.com/espressif/esp-idf)
[![LVGL](https://img.shields.io/badge/LVGL-9.5-343839)](https://lvgl.io)
[![BLE](https://img.shields.io/badge/BLE-Claude%20Hardware%20Buddy-D97757)](https://github.com/anthropics/claude-desktop-buddy)
[![License](https://img.shields.io/badge/license-Apache--2.0-green)](LICENSE)

[English](README.md) | 简体中文

<img src="docs/images/hero.png" alt="S31 Buddy 界面：会话看板、审批卡片、中文命令审批" width="880">

</div>

---

## 为什么做这个

AI 编程 Agent 很能干，但它常常停下来等你一句“可以”。这时你可能在别的窗口、在开会、或者在泡茶。
S31 Buddy 摆在键盘旁边，让你不会再错过这一刻。

- 🔔 **审批不再漏掉**：卡片从屏幕底部滑出，显示工具名和完整命令。点 **Approve / Deny**，结果立刻回传给 Claude
- 👀 **Agent 状态一眼看清**：会话数、运行中、等待审批、今日 token、最近活动、Claude 最新一句话
- 🤖 **小怪兽 Spark**：原创动画角色，会睡觉、会干活、等你时会着急，你批准后开心、拒绝后失落
- 🔒 **默认加密**：LE Secure Connections 配对，6 位配对码显示在屏幕上；未加密的链路无法读写
- 🀄 **完整中文**：内置 GB2312 全部 6763 个汉字（Noto Sans SC），中文命令和日志正常显示
- 🧩 **不需要云服务、API Key 或额外软件**：直接使用 Claude 桌面端自带的 Hardware Buddy 通道

## 演示

<div align="center">
<img src="docs/images/demo.gif" alt="演示：配对、工作、批准 git push、拒绝删除命令" width="300">

<sub>配对 → 干活 → 批准 <code>git push</code> → 拒绝 <code>rm -rf ./build</code>。画面由固件自己的界面代码在电脑上渲染（<a href="tools/preview">tools/preview</a>）。</sub>
</div>

## 工作原理

```mermaid
flowchart LR
    A["Claude Code / Cowork<br/>会话"] --> B["Claude 桌面端<br/>Hardware Buddy（开发者模式）"]
    B -- "BLE · Nordic UART Service<br/>JSON 心跳、审批请求" --> C["ESP32-S31<br/>S31 Buddy 固件"]
    C -- "{cmd: permission,<br/>decision: once | deny}" --> B
    C --> D["4.96 寸 480×854 触摸屏<br/>点批准 / 拒绝"]
```

Claude 桌面端（macOS / Windows）可以通过 BLE 把 Claude Code 和 Cowork 连到创客硬件上，协议见 [anthropics/claude-desktop-buddy](https://github.com/anthropics/claude-desktop-buddy)。
S31 Buddy 实现了这套协议的主要部分：心跳快照、turn 事件、时间同步、owner / name 命令、status 应答、审批回传、解绑、配对码配对。文件夹推送暂未支持。

## 硬件

| | |
| --- | --- |
| 开发板 | **DOIT ESPS31-DevKit**：ESPS31-32 模组（ESP32-S31，双核 RISC-V 320 MHz，Wi-Fi 6，BT 5.4 LE，内置 PSRAM）。[四博智联 DOIT](http://www.doit.am) 出品 |
| 屏幕 | 4.96 寸 ST7102 TDDI 屏，480×854，RGB565 并口，内置电容触摸 |
| 板上其他资源（后续会用到） | ES8311 音频编解码 + 功放喇叭、麦克风、DVP 摄像头（GC2145）、microSD |
| 下载口 | 标有 **UART** 的 Type-C（CH340） |

无需接线、无需焊接，烧录后直接放桌上就能用。

> **注意：** 运行时不要按 BOOT 键。这块板的 BOOT 与屏幕片选共用 GPIO61。

## 快速开始

**1. 编译与烧录**（ESP-IDF **v6.1**；ESP32-S31 目前是 preview 目标，命令需加 `--preview`）：

```bash
idf.py --preview set-target esp32s31
idf.py --preview -p COM7 flash monitor
```

ESP-IDF 不支持含中文的项目路径。Windows 上可以用 [`tools/build.ps1`](tools/build.ps1)，它会把源码镜像到纯英文目录再编译：

```powershell
.\tools\build.ps1 flash monitor -Port COM7
```

**2. 连接 Claude**

1. Claude 桌面端：**Help → Troubleshooting → Enable Developer Mode**
2. **Developer → Open Hardware Buddy… → Connect**，选择 `Claude-S31-XXXX`
3. 系统弹出配对框时，输入开发板屏幕上的 6 位配对码

之后桌面端会自动重连。在 Hardware Buddy 窗口点 **Forget** 会同时清除开发板上的配对信息。

## 没有开发板也能体验

**在电脑上看界面**：[`tools/preview`](tools/preview) 用 MSVC 把真实的 `main/ui` 代码和 LVGL 一起编译，跑一段模拟的 Claude 会话，生成上面的截图和动图：

```powershell
.\tools\preview\render.ps1
```

**不开 Claude 驱动真机**：[`tools/sim_desktop.py`](tools/sim_desktop.py) 通过 BLE 扮演桌面端，流程是空闲 → 干活 → 审批 → 中文审批 → 空闲，适合开发调试和拍视频：

```bash
pip install bleak
python tools/sim_desktop.py --loop
```

## 配置

`idf.py menuconfig` → **S31 Buddy**

| 选项 | 默认 | 说明 |
| --- | --- | --- |
| `BUDDY_BLE_REQUIRE_ENCRYPTION` | 开 | 要求加密链路。只在台架测试工具无法配对时关闭 |
| `BUDDY_BACKLIGHT_PERCENT` | 80 | 背光亮度 |

## 代码结构

| 路径 | 作用 |
| --- | --- |
| `main/board/doit_s31_panel.c` | ST7102 初始化（与 I²C 共用 GPIO0/1 的 9 位软件 SPI）+ RGB 面板 |
| `main/board/display.c` | PSRAM 双帧缓冲、LVGL direct 模式、无撕裂翻页、VSYNC 时间戳 |
| `main/board/touch.c` | TDDI 触摸驱动：所有 I²C 读取都安排在屏幕垂直前肩（VFP）内，触摸不干扰显示 |
| `main/buddy/ble_nus.c` | NimBLE Nordic UART Service、配对码、按 MTU 分包 |
| `main/buddy/protocol.c` | Hardware Buddy 协议：快照、turn、时间、命令应答、审批回传 |
| `main/ui/` | 看板、审批卡片、配对界面、小怪兽 Spark |
| `main/fonts/` | GB2312 Noto Sans SC 16px 点阵字库（用 `tools/gen_cjk_font.py` 重新生成） |
| `tools/` | 编译脚本、电脑端预览、桌面端模拟器、字库生成器 |

## 路线图

- [x] 加密 BLE 上的 Hardware Buddy 协议
- [x] 看板、一键审批、动画吉祥物
- [x] GB2312 全字库中文
- [ ] 🔊 ES8311 + 喇叭语音提醒（“Claude 需要你”“任务完成”）
- [ ] 📷 摄像头人在 / 离开检测：离开时熄屏，回来时提示
- [ ] 🧠 通过 Wi-Fi 接入其他 Agent（Codex、Cursor、Gemini CLI）
- [ ] 🖨️ 3D 打印桌面支架
- [ ] OTA 升级

## 项目状态

**v0.1，早期版本。** 固件已在 ESP-IDF v6.1 下完整编译通过；截图和动图由真实界面代码在电脑上渲染。
开发板上的实机联调正在进行，可能还有不完善的地方。欢迎提 Issue，也欢迎晒出你的成品！

觉得有意思的话，点个 ⭐ 能让更多人看到。

## 致谢

- 屏幕与触摸驱动移植自 [SmartArduino/pxa-workspace](https://github.com/SmartArduino/pxa-workspace)（`firmware/boards/doit-esp32s31-devkit`）
- 协议参考 [anthropics/claude-desktop-buddy](https://github.com/anthropics/claude-desktop-buddy) 的 `REFERENCE.md`（未使用其代码）
- [LVGL](https://lvgl.io)（MIT）、[cJSON](https://github.com/DaveGamble/cJSON)（MIT）、[Noto Sans SC](https://github.com/notofonts/noto-cjk)（SIL OFL 1.1，见 `main/fonts/OFL.txt`）

## 许可证

Apache-2.0，见 [LICENSE](LICENSE)。内置字库数据采用 SIL Open Font License 1.1。

<sub>S31 Buddy 是独立的社区项目，与 Anthropic 无关联，也未获其背书。“Claude” 是 Anthropic, PBC 的商标。</sub>
