# TikuSurface

TikuSurface is the local graphical desktop for [TikuOS](https://github.com/tikuos/tikuOS), built on the [Stomme](https://github.com/tikuos/Stomme) UI foundation. It runs directly on microcontrollers without a host computer, bringing a windowed desktop, Deskbar, File Manager, Terminal and built-in applications to touch and display panels. Hardware 2D acceleration drives full-screen rendering, and desktop settings, files and touch calibration persist to on-board storage.

## 🚀 Getting started

**1️⃣ Clone into a TikuOS checkout**

TikuOS ignores `tikuSurface/`. A recursive clone checks out Stomme, the installable apps and the installable widgets.

```bash
git clone --recurse-submodules https://github.com/tikuos/tikuSurface.git tikuSurface
cd tikuSurface
sh hygiene/install_hooks.sh
```

In an existing checkout, run `git submodule update --init --recursive` after pulling changes.

**2️⃣ Run the host suite and X11 preview**

```bash
make test          # host SDK export and runtime test suite
make preview       # 800 x 480 X11 preview on Linux
make capture       # headless PPM captures in build/host/
```

**3️⃣ Build for a board**

From the parent `tikuOS/` checkout, point `DESKTOP_ASSETS` at a [TikuDesktop](https://github.com/tikuos/TikuDesktop) checkout for strings, sounds and icons:

```bash
# Renesas EK-RA8P1 (1024 x 600 GLCDC, FT5316 touch, D/AVE 2D)
make MCU=ra8p1 TIKU_APPLICATION_MANIFEST=tikuSurface/product/ra8p1-native.mk \
    DESKTOP_ASSETS=/path/to/TikuDesktop BUILD_DIR=build/ra8p1-native \
    TARGET=build/ra8p1-native/native.elf flash

# Espressif ESP32-S31-Korvo-1 (800 x 480 LCD, GT1151 touch, PPA)
make MCU=esp32s31 BOARD=esp32s31_korvo1 \
    TIKU_APPLICATION_MANIFEST=tikuSurface/product/tikuos.mk \
    SURFACE_NATIVE_DESKTOP=1 S31_SURFACE_LCD=1 S31_CPU_MHZ=320 \
    DESKTOP_ASSETS=/path/to/TikuDesktop ESP_PYTHON=/path/to/venv/bin/python
```

## 🔌 Supported boards

| Family | Board · core | Display & input | Acceleration & storage |
|--------|--------------|-----------------|------------------------|
| **Renesas RA8**<br><sub>32-bit · Cortex-M85</sub> | EK-RA8P1 · 1 GHz | 1024 × 600 GLCDC · FT5316 touch | D/AVE 2D · SDRAM + OSPI NOR `/data` |
| **Espressif**<br><sub>32-bit · RISC-V</sub> | ESP32-S31-Korvo-1 · 160/320 MHz | 800 × 480 RGB565 · GT1151 touch | PPA · PSRAM + SD card (`/home`, `/Card`) |
| | ESP32-P4 Function EV Board · 400 MHz | 1024 × 600 MIPI-DSI · touch | PPA & DMA2D · PSRAM + SD card (`/Card`, read-only) + microphone |
| **Host**<br><sub>Linux</sub> | X11 preview & test harness | 800 × 480 X11 window | Software rendering · fixture media & ASan/UBSan |

## 🖥️ Desktop and applications

| What you want to change | Source |
| --- | --- |
| Desktop, bundled apps and widgets, package loader and SDK | `desktop/`, `apps/`, `platform/tikuos/` and `product/sdk/` in this repository |
| Apps with their own `.tsp` files | [TikuSurface-apps](https://github.com/tikuos/TikuSurface-apps) in `packages/apps/` |
| Widgets with their own `.tsp` files | [TikuSurface-widgets](https://github.com/tikuos/TikuSurface-widgets) in `packages/widgets/` |
| Shared UI kits and shell | [Stomme](https://github.com/tikuos/Stomme) in `foundation/` |

Each package directory holds its manifest and source. Some board profiles link
the same application into the firmware. See [building packages](docs/build/README.md#package-sources)
for the board targets and SDK requirements.

- **Workspace:** Windowed desktop, dockable Deskbar (left, right, top or bottom, expanded or mini, auto-hide and light, dark and monochrome themes), global top menu bar and File Manager browsing both local files and the TikuOS VFS.
- **Built-in applications:** Terminal connected to the local TikuOS shell, Text Editor, Camera and Image Viewer (PNG, JPEG and BMP), TikuPDF on the P4X, Sound Recorder with playback on a board with a speaker, Music (MP3, Ogg Vorbis, Opus, FLAC and WAV) and Radio (Internet stations) on the P4X, BASIC Counter and Orbit demo, alongside the host preview's Word Calculator and fixture browser.
- **System sounds:** On the P4X's speaker, a chime at start, a beep for an alert and a ring when the Timers or Pomodoro widget reaches zero; Sounds preferences set their volume and turn them off. The loudspeaker in the Deskbar sets the volume of the whole system and mutes it.
- **Touch and preferences:** On-screen touch keyboard, touch magnifier for small controls, nine-point touch calibration saved to `/data`, and preferences windows for Desktop, Deskbar, File Manager, Fonts, Sounds, Mouse, Touch, Startup and File Associations.

## 🐚 Observing from the TikuOS shell

On a running board, the TikuOS serial shell exposes TikuSurface state under `/surface`:

```
tikuOS:/> cat /surface/display
tikuOS:/> cat /surface/touch
tikuOS:/> cat /surface/timing
tikuOS:/> cat /surface/calibration
```

## 📚 Documentation

- [Build instructions](docs/build/README.md) — host tests, SDK exports, S31, P4X and EK-RA8P1 builds
- [Native desktop](docs/build/native-desktop.md) — memory layout, graphics acceleration, clock and storage
- [Platform capabilities](product/capabilities.json) — profile targets and limits
- [Appearance contract](docs/contracts/appearance.md) and [kernel use](docs/contracts/kernel-use.md)
- [Operating guide](docs/operation/README.md) — navigation, calibration and recovery

Shared UI changes belong in [Stomme](https://github.com/tikuos/Stomme); kernel and driver changes belong in [TikuOS](https://github.com/tikuos/tikuOS). See [AGENTS.md](AGENTS.md) for verification rules.

## 📄 License

Apache License 2.0; see [LICENSE](LICENSE).
[tiku-os.org](http://tiku-os.org) · ambuj@tiku-os.org
