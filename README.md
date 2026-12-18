# lazplot

[![Cross-Platform CI](https://github.com/pivcc/lazplot/actions/workflows/ci.yml/badge.svg)](https://github.com/pivcc/lazplot/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

[中文文档 (README.zh-CN.md)](README.zh-CN.md)

**lazplot** is an ultra-lightweight, zero-third-party-library, cross-platform real-time serial / TCP / UDP oscilloscope and protocol analyzer written in modern **C++17** and powered by [**lazcpp**](https://github.com/pivcc/lazcpp).

It ships as a **~2.46 MB single-file executable on Windows** (zero DLLs, zero Qt runtime, zero VC++ redistributable) and a **~2.6–3.2 MB standalone binary on Linux & macOS** — built directly from native OS APIs (`Win32`, `termios2` / `IOSSIOSPEED`, `Winsock2` / POSIX sockets) and `lazcpp::sdk_embedded`.

---

## Screenshots

### Windows 11 (200% Per-Monitor V2 HiDPI — Native Fluent Dark & Light)

| Dark Mode | Light Mode |
| :---: | :---: |
| ![Windows 11 Dark Mode](docs/images/win11-dark.png) | ![Windows 11 Light Mode](docs/images/win11-light.png) |

### Linux Qt5 (Dark Mode — All 4 Tool Tabs)

| Source & Format | Channels & Stats |
| :---: | :---: |
| ![Linux Qt5 Dark](docs/images/linux-qt5-dark.png) | ![Linux Qt5 Channels](docs/images/linux-qt5-channels.png) |

| Quick Commands | Virtual Packet Log |
| :---: | :---: |
| ![Linux Qt5 Commands](docs/images/linux-qt5-commands.png) | ![Linux Qt5 Log](docs/images/linux-qt5-log.png) |

---

## Key Features

- **Single-File Portable Binary, Zero Third-Party C++ Libraries**
  - Uses **only** C++17 STL, OS native APIs, and `lazcpp` — no Qt, no Qwt, no Boost, no libserialport, no nlohmann/json.
  - Pure-text `.lfm` layout (`forms/MainForm.lfm`) embedded as a C++17 byte array for standalone distribution, with optional `--lfm <path>` hot-reload during development.
- **4 Data Sources (Unified `ITransport`)**
  - **Built-in Demo Generator**: Sine / Square / Sawtooth / Noisy PID Step (1–16 channels, 10–10,000 Hz) for instant testing without hardware.
  - **Native Serial Port**: Windows `CreateFileW` + `OVERLAPPED` + `CancelIoEx`, Linux `termios2` (`TCGETS2`/`TCSETS2` arbitrary non-standard baud rates like `250000`, `500000`, `2000000`), macOS `IOSSIOSPEED`, DTR/RTS control, and automatic port enumeration.
  - **TCP Client**: Non-blocking event-driven I/O (`WSAEventSelect` on Windows / `poll` + self-pipe on POSIX) with optional **Auto-Reconnect**.
  - **UDP Receiver & Responder**: 64 KB datagram support, IPv4/IPv6 dual-stack, explicit TX peer target or automatic reply to last sender.
- **3 Streaming Parsers (Hot-Swappable)**
  - **ASCII / CSV**: Comma, tab, space, or semicolon delimited; optional first-line channel names; strips `key=value` prefixes (e.g., `temp:24.5,volt=3.3`).
  - **Simple Binary**: Packed `int8` / `uint8` / `int16` / `uint16` / `int32` / `uint32` / `float32` / `float64`, 1–16 channels, little-endian or big-endian.
  - **Framed Binary**: Custom HEX sync header (e.g., `AA 55`), Fixed / `uint8` / `uint16 LE` length modes, `None` / `Sum8` / `XOR8` / `CRC8-MAXIM` checksums, with sliding-window resync on noisy links.
- **60 FPS Offscreen Anti-Aliased Oscilloscope**
  - 16 channels × 65,536-sample ring buffers with **Min-Max peak-preserving decimation** (zero spike aliasing when zoomed out).
  - Double-precision Liang-Barsky clipped **Xiaolin Wu anti-aliased** traces composited into a single RGBA blit + crisp native vector axis labels, crosshair, and floating multi-channel readout card.
  - **Copy-on-Pause**: Freeze a complete 65,536-point snapshot for mouse-wheel zoom and drag-pan inspection while background acquisition & CSV recording continue uninterrupted.
- **Diagnostics & Recording**
  - **Channels & Stats**: Live `Latest` / `Min` / `Max` / `Mean` table with click-to-toggle channel visibility and color swatches.
  - **Quick Commands**: 6 configurable ASCII / HEX TX slots with `None`/`LF`/`CRLF` line endings and periodic auto-send (`10–60,000 ms`).
  - **Virtual Packet Log**: `OwnerData` virtual `TListView` backed by a 32 MB flat circular slab (up to 500,000 rows on Win32/Qt5/Qt6/Cocoa; auto-capped to 5,000 on GTK2), live ASCII/HEX/Mixed view, debounced substring filter, Pause Follow, and `.txt` export.
  - **Async CSV Recorder**: Lock-free/bounded background writer thread with 64 KB batching and strict non-ragged columns.
- **True Native Dark & Light Themes + Per-Monitor V2 HiDPI**
  - Instant dark/light toggle powered by `lazcpp v1.0.2` across Win32, macOS Cocoa, Linux Qt5/Qt6, and Linux GTK2.

---

## Comparison with SerialPlot (Qt6 + Qwt)

| Dimension | **lazplot** (`C++17` + `lazcpp`) | **SerialPlot** (`C++` + `Qt6` + `Qwt`) |
| :--- | :--- | :--- |
| **Win64 Release Footprint** | **2.46 MB** single `.exe` (zero DLLs) | ~35–50 MB (Qt6Core/Gui/Widgets/SerialPort + Qwt + ICU + CRT DLLs) |
| **Third-Party C++ Libraries** | **0** (C++17 STL + OS APIs + `lazcpp`) | Qt6 + Qwt |
| **Data Sources** | Serial + **TCP Client** + **UDP** + Demo | Serial + Demo |
| **Streaming Parsers** | ASCII/CSV + Simple Binary + **Framed Binary (CRC8/XOR8/Sum8)** | ASCII + Simple Binary + Framed Binary |
| **Packet Log** | 500k-row virtual `OwnerData` log (ASCII/HEX/Mixed + filter + export) | Basic serial text console |
| **Build Prerequisites** | **CMake + C++17 compiler only** (auto-fetches `lazcpp` SDK) | Qt6 SDK + Qwt build + CMake |
| **Native Dark Mode** | Built-in Win32 / Cocoa / Qt5 / Qt6 / GTK2 | System/Qt stylesheet dependent |
| **License** | **MIT** | GPL-3.0 |

---

## Quick Start & Build

### Prerequisites

**Only CMake (>= 3.16) and a C++17 compiler** (MSVC, MinGW-w64, GCC, or Clang) are required — **no Lazarus, no Free Pascal, and no Qt SDK needed**. CMake automatically downloads the matching prebuilt [`lazcpp v1.0.2`](https://github.com/pivcc/lazcpp/releases/tag/v1.0.2) SDK archive via `FetchContent`.

### Windows (MSVC)

```powershell
cmake -S . -B build -A x64
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
.\build\Release\lazplot.exe --demo
```

### Linux (Qt5 / Qt6 / GTK2)

```bash
# Choose LAZPLOT_LINUX_WS = qt5 (default) | qt6 | gtk2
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

## Command-Line Options

| Flag | Description |
| :--- | :--- |
| `--demo` | Start immediately with built-in 4-channel demo telemetry |
| `--dark` | Launch in native dark mode (without overwriting saved theme preference) |
| `--portable` | Store `lazplot.ini` beside the executable instead of the OS config directory |
| `--lfm <path>` | Override the embedded UI layout with an external `.lfm` file |
| `--inspect [dir]` | Run automated 4-tab layout verification and capture PNG screenshots to `[dir]` |
| `-h`, `--help` | Print CLI usage |

---

## Architecture

```text
lazplot/
├── forms/MainForm.lfm            # Pure-text UI layout (embedded at build time)
├── scripts/embed_lfm.cmake       # Zero-dependency .lfm -> C++17 byte-array generator
├── src/
│   ├── core/                     # ChannelStore, RingBuffer, LogStore, CsvRecorder, AppConfig, Engine
│   ├── parser/                   # AsciiParser, BinaryParser, FramedParser (CRC8/Sum8/XOR8)
│   ├── transport/                # SerialTransport (Win32/termios2/IOSSIOSPEED), NetTransport (TCP/UDP), DemoTransport
│   └── ui/                       # PlotRenderer (Min-Max + Xiaolin Wu AA), MainController, ThemePalette, main.cpp
└── tests/                        # Pure C++17 unit & loopback integration tests (parsers, buffers, engine, TCP/UDP/PTY)
```

---

## License

- **lazplot** application source code is licensed under the **MIT License** — see [LICENSE](LICENSE).
- Prebuilt binaries link against [**lazcpp**](https://github.com/pivcc/lazcpp) (Lazarus modified LGPL with static-linking exception). On Linux, the `qt5` and `qt6` single-file embedded archives additionally bundle `libQt5Pas` / `libQt6Pas` under **GNU LGPL v3** (use the `gtk2` backend or dynamic linking if you prefer not to embed LGPL v3 bindings).
