<p align="center">
  <img src="assets/crab_happy.gif" width="140" alt="ClawPal 像素螃蟹">
</p>

<h1 align="center">ClawPal-Custom</h1>

<p align="center">
  桌面 Wi-Fi 触控副屏：实时显示电脑状态、媒体歌词、音量混合器、AI 助手额度、天气、时钟与番茄钟。
</p>

<p align="center">
  <a href="https://github.com/ltao0829/ClawPal-Custom/releases/latest/download/ClawPal-Setup.exe"><img src="assets/readme/button-download.png" height="44" alt="下载 Windows 安装包"></a>
  <a href="https://makerworld.com/en/models/3546648-esp32-s3-pc-monitor-spotify-weather-desk-buddy#profileId-4057099"><img src="assets/readme/button-case.png" height="44" alt="MakerWorld 3D 打印外壳（4.3B 专用）"></a>
</p>

<p align="center">
  <a href="https://github.com/ltao0829/ClawPal-Custom/releases/latest"><img src="https://img.shields.io/github/v/release/ltao0829/ClawPal-Custom?style=flat-square&label=release&labelColor=161210&color=f26b2a" alt="最新版本"></a>
  <img src="https://img.shields.io/badge/Windows-x64-2c2926?style=flat-square&labelColor=161210" alt="Windows x64">
  <img src="https://img.shields.io/badge/ESP32--S3-16MB%20Flash-2c2926?style=flat-square&labelColor=161210" alt="ESP32-S3 16MB">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPLv3-ffbd55?style=flat-square&labelColor=161210" alt="GPLv3"></a>
  <br>
  <sub>基于 <a href="https://github.com/Kaayoos/clawpal">Kaayoos/clawpal</a>（<a href="https://minimalpulse.com/">MinimalPulse</a>）独立维护 · <a href="https://github.com/ltao0829/ClawPal-Custom/releases/latest">更新日志</a> · <a href="docs/BUILDING.md">源码构建</a></sub>
</p>

> **衍生版本说明**：本仓库是非官方的独立衍生版本，基于 **[Kaayoos/clawpal](https://github.com/Kaayoos/clawpal)**（`v0.16.0`）二次开发，保留原项目 **GNU GPLv3** 协议及所有版权、署名与平台/插件例外条款（详见 [LICENSE](LICENSE)、[NOTICE](NOTICE)、[TRADEMARKS.md](TRADEMARKS.md)）。本仓库不包含任何个人密钥、私网地址或私有配置。

<img src="assets/ClawPalDeskShoot.jpg" width="100%" alt="ClawPal 桌面实拍">

---

## 硬件与系统

### 支持的开发板（16 MB Flash）

本版本内置完整 **GB2312-L1 简体中文 + 日语假名/汉字 + 粤语** 点阵字库，固件体积约 `3.5 MB`，当前发行版仅构建并适配 **16 MB Flash** 的 ESP32-S3 开发板（不包含 8 MB 板型）：

| 开发板型号 | 分辨率 | 状态 | 说明 |
| --- | :---: | :---: | --- |
| **Waveshare ESP32-S3-Touch-LCD-4.3B** | 800 × 480 | **已实测** | 主力开发板，官方 3D 外壳唯一适配型号 |
| **Waveshare ESP32-S3-Touch-LCD-4.3** | 800 × 480 | **已实测** | 无 B 后缀版本，安装时选 `4.3B` |
| **Waveshare ESP32-S3-Touch-LCD-7（16 MB）** | 800 × 480 | **已实测** | 请确认 Flash 容量为 16 MB |
| **LCDWIKI 2.8" ESP32-S3（ES3C28P）** | 320 × 240 | **已实测** | 电容触控版，页面底部固定导航栏可滚动 |
| Waveshare ESP32-S3-Touch-LCD-5 | 800 × 480 | 实验性 | 仅标准版，不支持 5B（1024 × 600） |
| Waveshare ESP32-S3-Touch-LCD-2.8C | 480 × 480 | 实验性 | 方形屏，内容可上下滚动 |
| Guition ESP32-4848S040C_I | 480 × 480 | 实验性 | 仅电容触控版 |
| M5Stack CoreS3 | 320 × 240 | 实验性 | 不支持 Core / Core2 |

各板型引脚与恢复说明见 [boards/README.md](boards/README.md)。

### 必备条件与系统组成

- **PC 端**：Windows x64（伴侣程序 `ClawPal.Companion.exe` 为单文件自包含应用，无需另装 .NET/Python/ESP-IDF）。
- **副屏端**：上述 ESP32-S3 触控屏（运行基于 ESP-IDF 5.5.2 + LVGL 8.4 的固件）。
- **连接与供电**：首次安装需 **USB 数据线**（纯充电线无法识别）；日常通信与 OTA 使用 **2.4 GHz Wi-Fi**（PC 与副屏同局域网即可，PC 可走有线网）。
- **外壳（可选）**：仅适配 Waveshare 4.3B（不带电池），可在 MakerWorld 免费打印 [Slim 版](https://makerworld.com/en/models/3546648-esp32-s3-pc-monitor-spotify-weather-desk-buddy#profileId-4057099) 或 [Original 版](https://makerworld.com/en/models/3430625-esp32-clawpal-your-desk-pc-buddy-for-daily-use#profileId-3911176)。

---

## 安装方式

### 方式一：安装包（推荐）

从 [Releases](https://github.com/ltao0829/ClawPal-Custom/releases/latest) 下载 `ClawPal-Setup.exe`（已内置全部 16 MB 固件、`esptool`、`PresentMon` 与运行时）：

1. 用 USB 数据线将开发板接入电脑。
2. 运行安装器，核对检测到的芯片与**板型型号**（USB 无法区分屏幕型号，请按板载丝印确认）。
3. 填写 2.4 GHz Wi-Fi、城市/时区、PC 与副屏语言，按需开启开机自启、FPS 监控和自动切页。
4. 建议保持勾选 **保存完整设备备份**，备份校验通过后再自动刷入固件并配网。

- 配置与备份保存在 `%USERPROFILE%\.clawpal`，请勿公开该目录。
- 后续支持在副屏点击右上角状态栏打开 **连接与主机** 页面：管理最多 **4 台配对 PC** 与 **4 个 Wi-Fi 槽位**，通过 **6 位 PIN（ECDH + AES-256-GCM）** 无线配对新主机，或手动开启 SoftAP 热点添加 Wi-Fi。
- 卸载：在 Windows **设置 → 应用** 中卸载，或运行 `ClawPal.Companion.exe --uninstall`。

### 方式二：从源码构建

需要 **ESP-IDF 5.5.2**、**.NET SDK 8.0.425** 和 **Python 3.12**：

```powershell
# 仅构建 16 MB Flash 板型（完整中/日/粤字库必需）
$env:CLAWPAL_FLASH_MB = '16'
python scripts/build-firmware.py --all

# 运行检查与打包 Windows 安装包
./scripts/test-ui.ps1
./scripts/build.ps1
```

- **可选 SRun4K 校园网门户认证**：编译固件时通过 `CLAWPAL_SRUN_PORTAL_HOST` 传入你的校园网认证网关域名（本仓库不包含任何特定学校配置）。
- **自定义 OTA 签名**：若需启用 Wi-Fi 无线固件更新签名，请先离线生成密钥并执行 `python scripts/sign-firmware.py --init --key <your-key.pem>`，详见 [docs/BUILDING.md](docs/BUILDING.md) 与 [docs/UPDATES.md](docs/UPDATES.md)。

> **说明**：本衍生仓库的公开 CI 在未配置 `CLAWPAL_SIGNING_KEY` 时会自动跳过固件签名步骤，直接发布包含安装包与未签名固件的 Release；如自行开启签名校验，请使用同一把私钥签名后再通过 OTA 更新。

---

## 界面与功能

### 外观与多语言

提供 4 套界面风格（**Crab** / **Studio** / **Crab v2** / **Crastudio**），支持 PC 与副屏独立切换 **简体中文 / English / Polski**。

<p><img src="assets/readme/looks.webp" width="100%" alt="四套界面主题预览"></p>

### 主要页面与功能

| 模块 | 功能概览 |
| --- | --- |
| **主页与桌宠** | 最多固定 5 个常用应用入口（禁用项自动紧凑排列）；番茄专注等级徽章；按场景自动切换螃蟹动画（咖啡休息、游戏、高负载发热、夜间值守、雪天、雷暴等）；点击触发多种跳跃/横移互动动画。 |
| **全局休息提醒** | 久坐/喝水提醒以顶部横幅覆盖所有页面，提供 **稍后提醒（10 分钟）** 与 **已休息** 操作。 |
| **PC 监控** | 实时显示 CPU / GPU 占用与温度、内存、显存、网速与 60 秒历史曲线；可选 Intel PresentMon 游戏 FPS 监测。<br><sub>CPU 温度需同时运行 LibreHardwareMonitor 或开启共享内存的 HWiNFO。</sub> |
| **媒体与歌词** | 接管 Windows SMTC 会话（Spotify、Apple Music、网易云音乐、浏览器等），显示专辑封面、切歌/随机/循环/进度拖动与播放器音量；800×480 支持**封面/歌词分屏**与**全屏歌词**一键切换。内置**动态 `CLF1` PSRAM 歌词字库**（PC 设置可选 `24 / 30 / 36 / 42 px` 实时生效）、**双语翻译歌词**、快捷时间轴偏移，支持 LRCLIB 与网易云公开接口回退。<br><sub>原版网易云如需毫秒级进度同步与拖动，可搭配 BetterNCM + InfLink-rs 插件（自动识别 `NCM-*` 歌曲 ID）。</sub> |
| **音量混合器（Audio）** | 独立滑动条与静音开关控制主输出、麦克风及各发声应用音量。 |
| **AI 编程助手** | 原生支持 **Claude Code**、**Codex**、**Antigravity**、**Gemini**：显示额度窗口与重置倒计时、概览/任务双标签页；任一助手等待确认时全局弹出 **需要你** 提示，点击 **在电脑上显示** 可置前对应窗口。 |
| **天气** | Open-Meteo 实时天气、**24 小时**与 **7 天**预报，展示紫外线、气压、能见度、风向、日出日落及对应天气动画。 |
| **时钟、待机与计时器** | 待机时钟支持 **经典 / 艺术 / 本地相册轮播** 三种模式；计时器含预设倒计时与 **番茄钟** 专注/休息循环；PC 锁屏或休眠时桌宠进入小憩状态。 |
| **快捷面板（Shortcuts）** | PC 端自定义 6 / 8 / 12 / 16 格网格，支持静音、音量、媒体、锁屏、息屏、截屏、打开应用/网页/文件夹或组合键。 |
| **屏幕图钉（Pins）** | 按 **Win+Alt+P**（或托盘菜单）框选电脑屏幕区域发送到副屏，最多保留 8 张，支持切换、原尺寸拖动查看与一键清空。 |
| **3D 打印机（Printer）** | 支持局域网发现并监控 Bambu Lab / Moonraker 打印进度与状态提醒。 |
| **插件系统** | 原生设备端插件框架（最多 6 个槽位），详见 [docs/PLUGINS.md](docs/PLUGINS.md) 与 [docs/FIRST-PLUGIN.md](docs/FIRST-PLUGIN.md)。 |
| **情景切换与自动回首页** | 可按前台程序/游戏/会议/音乐自动切页；支持 **无操作自动返回首页**（可设延迟），并在回到首页后衔接当前前台情景。 |
| **连接与主机** | 点击主页状态栏打开：最多 4 台主机与 4 个 Wi-Fi 槽位、6 位 PIN 无线配对、SoftAP 补配网、可选通用 SRun4K 校园网认证状态与重连。 |

---

## 隐私与安全边界

- **局域网通信**：PC 与副屏间通过本地 HTTP 通信，请求由配对密钥签名（密钥本身不传输、防伪造/重放），但不加密，请仅在可信局域网使用。
- **外部请求**：
  - **Open-Meteo**：天气预报与城市地理编码查询。
  - **GitHub**：检查 `ltao0829/ClawPal-Custom` 最新版本（可在设置中关闭）。
  - **LRCLIB / 网易云公开歌词接口**：仅在开启歌词/双语翻译时查询曲目与歌词。
  - **Anthropic**：仅在手动开启 **实时 Claude 额度** 时请求用量接口（不发送聊天内容、不保存或透传 Token）。

---

## 相关文档与开源协议

- [源码构建说明](docs/BUILDING.md) · [发布与更新机制](docs/UPDATES.md) · [通信协议](docs/PROTOCOL.md) · [架构说明](docs/ARCHITECTURE.md)
- [Claude Code 接入](docs/CLAUDE.md) · [多语言翻译](languages/README.md) · [添加内置应用](docs/ADDING-AN-APP.md) · [插件开发](docs/PLUGINS.md)

本项目遵循 **GNU GPLv3** 许可证，包含原项目的 [ESP-IDF 链接例外](LICENSES/ESP-IDF-exception.txt)、[Windows SDK 链接例外](LICENSES/Windows-SDK-exception.txt) 与 [插件例外](LICENSES/Plugin-exception.txt)。第三方组件与素材署名见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md)。
