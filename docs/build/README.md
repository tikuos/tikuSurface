# Dependency and SDK checks

[Desktop and Tracker](core-desktop.md) describes the core windowed composition,
its SDK capabilities, operations and resource limits.
[Native desktop](native-desktop.md) describes TikuDesktop's desktop, Deskbar
and Tracker built for the S31 panel.

Initialize the pinned foundation and install the checkout's commit hook:

```sh
git submodule update --init
sh hygiene/install_hooks.sh
make check
```

`make check` verifies the gitlink, commit, source-content hash and unchanged
foundation checkout, then runs product prose/comment checks and dependency tests.
New files must be staged for tracked-source checks. The hook verifies the
foundation dependency and applies Stomme's commit-message and author rules.

The native adapter tests link the media group from TikuOS. With the product checked out
under TikuOS, the host suite finds it in the parent directory. For separate checkouts
pass `TIKUOS_ROOT=/path/to/tikuOS` to `make test`, `make test-asan` and `make check`.

Build and execute the product host suite:

```sh
make -j6 test
```

This exports/checks the pinned host SDK and tests the shell, calculator, fixture
browser, input cancellation, allocation failures, delayed presentation and
1000 application-switch cycles. `make test-asan` instruments product and host
provider sources with AddressSanitizer and UndefinedBehaviorSanitizer; the
exported foundation archives remain uninstrumented. `make test-foundation`
separately runs the foundation models, services, lifetimes, pixel fixtures,
tooling tests and relocated SDK consumer.

Build and run the Linux X11 preview with `make preview`. X11 headers and the
X11 library are required for that executable; the product tests do not need
a native window library. `make host` builds without opening a window.
`build/host/surface-preview --smoke` opens a window, exercises pointer
translation and rendering, and closes it after ten owner turns.

`make capture` writes `home.ppm`, `calculator.ppm`, `browser.ppm` and
`settings.ppm` under `build/host/`. This path opens no native window and
requires no display server. `build/host/surface-preview --capture DIRECTORY`
writes the same deterministic frames into an existing directory.

Host output lives in `build/host/`; sanitizer output lives in `build/asan/`.
The preview's clock and delayed provider completions are fixtures. Its timings
are not device latency measurements. Captures use full-frame painting.

Build the S31 portable SDK and link its consumers:

```sh
make -j6 sdk-s31 CROSS_COMPILE=/path/to/riscv32-esp-elf-
make -j6 sdk-s31-lto CROSS_COMPILE=/path/to/riscv32-esp-elf-
```

The compiler must support RV32 `ilp32f`. Each configuration has a separate
directory under `foundation/build/`: `surface-host`, `surface-s31` and
`surface-s31-lto`. The latter uses `-Os -g -flto`. SDK exports carry their
target, ABI and content identities, and consumer links verify those identities.
These targets build SDK consumers and do not flash or access board ports.

An S31 SDK link does not establish firmware placement or board execution.
Build the diagnostic runtime from the TikuOS root after exporting its SDK:

```sh
make MCU=esp32s31 S31_PROFILE=s31-local \
    S31_APPLICATION_MANIFEST=tikuSurface/product/tikuos.mk \
    CROSS_COMPILE=/path/to/riscv32-esp-elf- PYTHON=/path/to/venv/bin/python
make MCU=esp32s31 S31_PROFILE=s31-connected S31_WIFI_COUNTRY=SG \
    S31_APPLICATION_MANIFEST=tikuSurface/product/tikuos.mk \
    CROSS_COMPILE=/path/to/riscv32-esp-elf- PYTHON=/path/to/venv/bin/python
```

Use the Wi-Fi country code for the deployment location. The connected profile
requires the port's verified Wi-Fi/PHY and SAE assets. The local profile uses
ROM symbol declarations from the driver checkout without linking radio archives.
Both select 80 MHz PSRAM. `S31_APPLICATION_MANIFEST` names this manifest; the
profiles refuse to build without it. Missing product or SDK inputs are
configuration errors.
The native desktop composes the board GUI client and form provider from the applications overlay. It also accepts an explicit `TIKU_APPL_GUI=1`. The diagnostic and LCD fixture runtimes accept the remote GUI through a separate application build.

For UI/SDK LTO, export `sdk-s31-lto` and add `S31_UI_LTO=1`. Use a distinct
`S31_DIR=build/surface-local-lto` or `build/surface-connected-lto`. The final
firmware link consumes the native UI unit produced by the LTO partial link;
it does not apply LTO to firmware interrupt or storage objects. SDK identities
and final placement are checked before generating `kernel.bin`.

[Runtime bindings](../../platform/tikuos/README.md) describe the diagnostic
providers. The default builds use diagnostic presentation. Add
`S31_SURFACE_LCD=1 S31_DIR=build/surface-lcd-local` to drive the LCD; use a
separate output directory for each profile/LTO selection. LCD builds select
GT1151 touch and persistent product calibration.
These images require the
installed second-stage flash bootloader. Build commands do not access a board;
boot, dispatch timing, stack and console qualification use the protected
providers described in the runtime bindings.

`make test-tikuos TIKUOS_ROOT=/path/to/tikuOS` links the diagnostic controls with
the production VFS and TikuBench's hardware-free host hooks. For sanitizer
coverage of that integration, run:

```sh
make -f mk/tikuos-test.mk TIKUOS_ROOT=/path/to/tikuOS \
    BUILD=build/tikuos-asan \
    CFLAGS='-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie'
```

The [text-input candidate](input-candidate.md) uses an explicit SDK override for
field events, touch entry, clipboard and Developer Calculator extensions.

The [Editor candidate](editor-candidate.md) adds retained document editing and
Tracker text opening through the explicit portable SDK.

The [Terminal candidate](terminal-candidate.md) connects a retained console to
the local TikuOS shell through copied input and output queues.

[Persistent folder candidate](directories-candidate.md) describes typed empty
folders, explicit provisioning, queued actions and legacy-volume behavior.

The firmware runtime and bindings share fixed media and console bridge capacity
constants. Each binding statically checks its private state against the runtime
reservation. Lifecycle fixtures initialize the complete capacities and verify
refusal above them; a size-only link does not establish successful startup.

Runtime `peak_bytes` includes its own state, alignment and allocation gaps.
`live_bytes` counts currently allocated payloads. Admission uses the peak extent
against the complete PSRAM reservation.

## EK-RA8P1 native desktop

This profile runs the Stomme desktop used by TikuDesktop, including its Deskbar,
Tracker, Terminal and built-in applications. Connect the development computer
to J10 (DEBUG1) and the 1024 × 600 touch panel to J1. J10 supplies the on-board
J-Link and the 115200 baud console.

This profile selects a 1 GHz boot rate for the Cortex-M85 and caps the
LCD pixel clock at 35 MHz. The system tick uses a fixed oscillator reference
measured against the board crystal at boot.

Use the TikuSurface and TikuOS checkouts with RA8P1 support. Initialize
TikuSurface's `foundation` submodule at its pinned revision. Supply a
TikuDesktop checkout with its `assets/` and `kits/translation/` directories.
With Arm GNU Toolchain and J-Link installed, run from the TikuOS directory:

```sh
make MCU=ra8p1 TIKU_APPLICATION_MANIFEST=tikuSurface/product/ra8p1-native.mk \
    DESKTOP_ASSETS=/path/to/TikuDesktop BUILD_DIR=build/ra8p1-native \
    TARGET=build/ra8p1-native/native.elf
```

Add `flash` to the command to program the ELF. On a multi-probe setup, set
`JLINK_SN` to the board's J-Link serial. The ELF puts the kernel in code MRAM
and stores the desktop code and assets in the upper 4 MiB of external NOR at
`0x93C00000`. At boot TikuOS copies them to SDRAM, which also holds the
desktop's statics, heap, stacks and two RGB565 buffers.

The desktop profile maps the shared NVM tier and `/data` to external NOR
starting at `0x90400000`. The default 32 KiB tier puts `/data` at
`0x90408000`. Its extent ends at `0x93BFE000`, followed by two sectors
for recovery before the desktop image. The first 4 MiB of NOR are outside
this allocation. Firmware and durable cells use MRAM. Use
`TIKU_RA8P1_NOR_DATA=0` to build the desktop with the MRAM store.

D/AVE 2D executes display lists for large fills, copies and RGB565
conversion. The desktop checks each operation on the back buffer during
startup and uses CPU rendering for operations that fail the check.
The GLCDC scans out the completed buffers.

Run `cat /surface/display`, `cat /surface/touch` and `cat /surface/timing` in
the board console to observe it. Tracker exposes the local session and the
board's VFS. Desktop settings and touch calibration use the board's `/data`
store when it is mounted. When `/data` is unavailable at desktop startup,
appearance preferences apply for the current session. The profile uses a
touch panel and provides no SD media or camera binding.
