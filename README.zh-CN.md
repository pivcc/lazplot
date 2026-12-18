# lazplot

[![Cross-Platform CI](https://github.com/pivcc/lazplot/actions/workflows/ci.yml/badge.svg)](https://github.com/pivcc/lazplot/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

[English Documentation (README.md)](README.md)

**lazplot** 是一款基于现代 **C++17** 与 [**lazcpp**](https://github.com/pivcc/lazcpp) 构建的超轻量级、**零第三方 C++ 库**、跨平台实时串口 / TCP / UDP 示波器与协议分析仪。

Windows 端打包为 **~2.46 MB 单个可执行文件**（无任何 DLL、无需 Qt 运行库、无需 VC++ 运行库），Linux / macOS 端为 **~2.6–3.2 MB 单文件二进制**，底层直接调用操作系统原生 API（`Win32`、`termios2` / `IOSSIOSPEED`、`Winsock2` / POSIX Socket）与 `lazcpp::sdk_embedded`。

---

## 实机运行截图

### Windows 11（200% Per-Monitor V2 HiDPI — 原生暗黑 / 亮色模式）

| 暗黑模式 | 亮色模式 |
| :---: | :---: |
| ![Windows 11 Dark Mode](docs/images/win11-dark.png) | ![Windows 11 Light Mode](docs/images/win11-light.png) |

### Linux Qt5（暗黑模式 — 全部 4 个功能页签）

| 数据源与协议配置 | 通道管理与实时统计 |
| :---: | :---: |
| ![Linux Qt5 Dark](docs/images/linux-qt5-dark.png) | ![Linux Qt5 Channels](docs/images/linux-qt5-channels.png) |

| 快捷指令与定时发送 | 虚拟化数据包日志 |
| :---: | :---: |
| ![Linux Qt5 Commands](docs/images/linux-qt5-commands.png) | ![Linux Qt5 Log](docs/images/linux-qt5-log.png) |

---

## 核心特性

- **单文件绿色运行，零第三方 C++ 依赖**
  - 仅依赖 C++17 标准库、操作系统原生 API 与 `lazcpp` —— 无需 Qt、Qwt、Boost、libserialport 或任何 JSON 库。
  - 纯文本 `.lfm` 界面描述（`forms/MainForm.lfm`）在编译期自动转为 C++17 字节数组内嵌，开发期亦支持 `--lfm <path>` 热加载调试。
- **4 类数据源（统一 `ITransport` 抽象）**
  - **内置演示信号源（Demo）**：正弦 / 方波 / 锯齿波 / 带噪 PID 阶跃响应（1–16 通道，10–10,000 Hz），无硬件即可开箱测试。
  - **原生串口**：Windows `CreateFileW` + `OVERLAPPED` + `CancelIoEx`、Linux `termios2`（原生支持 `250000`、`500000`、`2000000` 等任意非标准波特率）、macOS `IOSSIOSPEED`，支持 DTR/RTS 控制与串口自动枚举。
  - **TCP 客户端**：非阻塞事件驱动 I/O（Windows `WSAEventSelect` / POSIX `poll` + self-pipe），支持可选 **自动重连（Auto-Reconnect）**。
  - **UDP 收发**：支持 64 KB 数据报、IPv4/IPv6 双栈，支持指定对端或自动回发最近发送方。
- **3 种流式协议解析器（支持热切换）**
  - **ASCII / CSV**：支持逗号、制表符、空格、分号分隔，可选首行通道名，自动剥离 `key=value` 前缀（如 `temp:24.5,volt=3.3`）。
  - **Simple Binary**：支持 `int8` / `uint8` / `int16` / `uint16` / `int32` / `uint32` / `float32` / `float64`，1–16 通道，支持大端 / 小端。
  - **Framed Binary**：自定义 HEX 帧头（如 `AA 55`），支持定长 / `uint8` 变长 / `uint16 LE` 变长，支持 `None` / `Sum8` / `XOR8` / `CRC8-MAXIM` 校验，丢包噪声链路下滑动窗口自动重同步。
- **60 FPS 离屏抗锯齿实时示波器**
  - 16 通道 × 65,536 点环形缓冲，内置 **Min-Max 保峰抽稀**（缩放全景不丢毛刺）。
  - 双精度 Liang-Barsky 裁剪 + **Xiaolin Wu 抗锯齿**画线，单次 RGBA 推送到原生画布，叠加清晰矢量坐标刻度、十字游标与浮动多通道读数卡片。
  - **暂停独立快照（Copy-on-Pause）**：暂停时冻结完整 65,536 点快照，支持滚轮缩放与拖拽回看历史，同时后台采集与 CSV 录波不中断。
- **诊断、快捷指令与录波**
  - **Channels & Stats**：实时显示每通道 `Latest` / `Min` / `Max` / `Mean`，点击即可切换通道显隐并显示色块。
  - **Quick Commands**：6 组独立 ASCII / HEX 快捷指令，支持 `None`/`LF`/`CRLF` 换行及 `10–60,000 ms` 定时循环发送。
  - **Packet Log**：基于 `OwnerData` 虚拟化 `TListView` 与 32 MB 扁平环形内存池（Win32/Qt5/Qt6/Cocoa 最高 50 万条；GTK2 自动限流 5,000 条），支持 ASCII/HEX/Mixed 视图、防抖子串过滤、暂停跟随与导出。
  - **异步 CSV 录波**：独立后台写盘线程 + 64 KB 批量刷盘，严格列对齐不产生参差行。
- **全平台真原生暗黑模式与 HiDPI 缩放**
  - 基于 `lazcpp v1.0.2`，一键切换 Win32 / macOS Cocoa / Linux Qt5 / Qt6 / GTK2 原生暗黑与亮色外观。

---

## 与 SerialPlot（Qt6 + Qwt）对比

| 维度 | **lazplot**（`C++17` + `lazcpp`） | **SerialPlot**（`C++` + `Qt6` + `Qwt`） |
| :--- | :--- | :--- |
| **Win64 发布体积** | **2.46 MB** 单文件 `.exe`（零 DLL） | ~35–50 MB（含 Qt6 + Qwt + ICU + CRT 等数十个 DLL） |
| **第三方 C++ 库** | **0 个**（仅 C++17 STL + 系统 API + `lazcpp`） | Qt6 + Qwt |
| **支持的数据源** | 串口 + **TCP 客户端** + **UDP** + Demo | 串口 + Demo |
| **流式协议解析** | ASCII/CSV + 裸二进制 + **帧协议（CRC8/XOR8/Sum8）** | ASCII + 裸二进制 + 帧协议 |
| **数据包日志** | 50 万行虚拟化日志（ASCII/HEX/Mixed + 过滤 + 导出） | 基础文本串口终端 |
| **编译环境要求** | **仅需 CMake + C++17 编译器**（自动拉取 `lazcpp` SDK） | 需完整安装 Qt6 SDK + 编译 Qwt + CMake |
| **原生暗黑主题** | 内置支持 Win32 / Cocoa / Qt5 / Qt6 / GTK2 | 依赖系统/Qt 样式表 |
| **开源协议** | **MIT** | GPL-3.0 |

---

## 快速构建

### 前置条件

**仅需 CMake（>= 3.16）与任意 C++17 编译器**（MSVC、MinGW-w64、GCC 或 Clang）—— **无需安装 Lazarus、Free Pascal 或 Qt SDK**。CMake 会自动从 GitHub Release 拉取对应平台的 [`lazcpp v1.0.2`](https://github.com/pivcc/lazcpp/releases/tag/v1.0.2) 预编译 SDK。

### Windows (MSVC)

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
.\build\Release\lazplot.exe --demo
```

### Linux (Qt5 / Qt6 / GTK2)

```bash
# 可选 LAZPLOT_LINUX_WS = qt5（默认）| qt6 | gtk2
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DLAZPLOT_LINUX_WS=qt6
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/lazplot --demo
```

### macOS (Apple Silicon / Intel Cocoa)

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
./build/lazplot --demo
```

---

## 命令行参数

| 参数 | 说明 |
| :--- | :--- |
| `--demo` | 启动后立即连接内置 4 通道演示信号源 |
| `--dark` | 以原生暗黑模式启动（不覆盖已保存的主题配置） |
| `--portable` | 便携模式：将 `lazplot.ini` 保存在可执行文件同目录 |
| `--lfm <path>` | 从外部 `.lfm` 文件加载界面布局（覆盖内嵌布局） |
| `--inspect [dir]` | 执行 4 页签自动化布局体检并保存 PNG 截图到 `[dir]` |
| `-h`, `--help` | 打印命令行帮助 |

---

## 项目结构

```text
lazplot/
├── forms/MainForm.lfm            # 纯文本界面描述（编译期自动内嵌为字节数组）
├── scripts/embed_lfm.cmake       # 零外部依赖的 .lfm -> C++17 字节数组生成脚本
├── src/
│   ├── core/                     # ChannelStore, RingBuffer, LogStore, CsvRecorder, AppConfig, Engine
│   ├── parser/                   # AsciiParser, BinaryParser, FramedParser (CRC8/Sum8/XOR8)
│   ├── transport/                # SerialTransport (Win32/termios2/IOSSIOSPEED), NetTransport (TCP/UDP), DemoTransport
│   └── ui/                       # PlotRenderer (Min-Max + Xiaolin Wu AA), MainController, ThemePalette, main.cpp
└── tests/                        # 纯 C++17 单元测试与环回集成测试（解析器、环形缓冲、引擎、TCP/UDP/PTY）
```

---

## 开源协议

- **lazplot** 应用源码采用 **MIT** 开源协议，详见 [LICENSE](LICENSE)。
- 预编译二进制链接了 [**lazcpp**](https://github.com/pivcc/lazcpp)（Lazarus modified LGPL，含静态链接例外）。Linux 端 `qt5` / `qt6` 单文件内嵌包额外内嵌了遵循 **GNU LGPL v3** 的 `libQt5Pas` / `libQt6Pas`（如不希望内嵌 LGPL v3 绑定，可选用 `gtk2` 后端或动态链接模式）。
