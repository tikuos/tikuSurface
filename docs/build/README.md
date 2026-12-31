# Dependency and SDK checks

[Desktop and Tracker](core-desktop.md) describes the core windowed composition,
its SDK capabilities, operations and resource limits.
[Native desktop](native-desktop.md) describes TikuDesktop's desktop, Deskbar
and Tracker built for the S31 panel.

Initialize Stomme, the apps and widgets, then install the checkout's commit hooks.

```sh
git submodule update --init --recursive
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

## TikuBench suites

`bench/` holds TikuSurface's suites for
[TikuBench](https://github.com/tikuos/TikuBench). TikuBench loads them when
`TIKUBENCH_SUITES` names the directory and runs each only when it is named.
`tikusurface-host`, `tikusurface-size`, `tikusurface-look` and
`tikusurface-gate` run on the host and open no board port; `tikusurface-run`, `tikusurface-bench` and
`tikusurface-screens` drive the image installed on a P4X or, with the checks
that arm no fixture, on an EK-RA8P1 or an S31 Korvo-1;
`tikusurface-install` writes a candidate's image to any of the three, and
`tikusurface-seeded` installs one built with a defect and puts the first
back. Run them from the
TikuBench checkout of the TikuOS checkout that holds this one:

```sh
cd /path/to/tikuOS/TikuBench
TIKUBENCH_SUITES=/path/to/tikuOS/tikuSurface/bench python3 -m tikubench run tikusurface-host
TIKUBENCH_SUITES=/path/to/tikuOS/tikuSurface/bench python3 -m tikubench run tikusurface-size \
    --target-manifest /path/to/candidate/candidate.json
```

`tikusurface-host` runs five categories in this order: `check` (`make check`),
`sdk` (`make sdk-host`), `host` (`make test-host`), `tikuos` (`make test-tikuos
test-display test-input test-settings` against that TikuOS checkout) and `asan`
(`make test-asan`). `host`, `tikuos` and `asan` build on the SDK that `sdk`
exports; when `sdk` fails they are reported blocked and do not run. `--only check,sdk`
runs the named categories. Each category writes its make output to
`results/tikusurface-host/<attempt>/<category>.log` in the TikuBench checkout,
and a failed category prints the last 40 lines of its log. It reports each
failed test that log names, up to 50: a Python test by its dotted name
(`test_bench_driver.RecordTests.test_out_of_range_value_fails`), a C assertion
as its file, function and expression (`tests/test_ui_vfs.c: main:
capture_row_asked == 65535u`) and a sanitizer report as the sanitizer, the
error and the function.

`bench/proofs.py` names five source changes the host checks must fail under,
each with the category that runs its test and the test that fails: a record
field accepted one above its range and two pixels that compare equal when
their low bytes differ (`check`), a capture page that ends a row short and a
capture seek that goes to row 0 (`tikuos`), and a presentation error after
which the presenter accepts frames (`host`). TikuBench makes the change in a
copy of the TikuOS checkout, runs the category there and records whether the
named test failed:

```sh
TIKUBENCH_SUITES=/path/to/tikuOS/tikuSurface/bench python3 -m tikubench run tikusurface-host \
    --expect-fail surface-capture-row-cut
TIKUBENCH_SUITES=/path/to/tikuOS/tikuSurface/bench python3 -m tikubench seen --board host
```

A record stands until the file the change edits, the change itself or a file
of the category's test changes: `Makefile` and `tests/test_*.py` for `check`,
`mk/host.mk`, `tests/*.c` and `tests/*.h` for `host` and `asan`, and
`mk/tikuos-test.mk`, `tests/*.c`, `tests/*.h` and the files of `tests/tikuos/`
for `tikuos`. The checkout exports the changes only when it lies inside the
TikuOS checkout, where the copy reaches it.

`tikusurface-size` measures a built candidate. A P4X candidate is a directory
holding `worker.bin`, `assets.bin`, `worker.elf` and `native.map` from one
link, and a `candidate.json` that names the board:

```json
{"board": "p4x_function_ev"}
```

The suite reports each region's used, limit and remaining bytes. The flash
ranges come from TikuOS's `arch/esp32p4/flash_layout_p4x.def`, the `.surface_assets` bound from the
map's `SIZEOF` assertion, the `.surface_zero` bound from the `ZEROS` region and
the HP SRAM tier from `__tier_sram_start` and `__tier_sram_end`, which
`worker.elf` and the map must agree on. A region fails when it uses more than
its limit or keeps fewer bytes than its `min_remaining` in
`bench/limits/p4x_function_ev.json`. An optional `parent_regions` object, a
region name to `{"remaining": n}` each, adds each region's change from that
parent to the record.

An EK-RA8P1 candidate (`"board": "ra8p1"`) is a directory holding `native.elf`
and `main.map` from one link. The suite reads five regions from the map, and
refuses the pair when the ELF places a section end or the SRAM tier elsewhere:

| Region | Used | Limit |
|---|---|---|
| `MRAM code` | The code and its initialised data in code MRAM | `__tiku_code_limit` |
| `.persistent` | The durable cells | The end of the persist partition |
| `.surface_image` | The desktop image in NOR | The end of the `SURFACE_NOR` region |
| `SDRAM` | The image and its zeroed statics in `SURFACE_RAM` | The region's length; the remaining bytes are those the image attaches at boot |
| `SRAM tier` | | Its size is its remaining bytes |

The reserves are in `bench/limits/ra8p1.json`.

An S31 candidate (`"board": "esp32s31_korvo1"`) is a directory holding
`main.bin`, `partition-table.bin`, `main.elf` and `main.map` from one link.
The suite refuses the files when the ELF places a symbol elsewhere than the
map, or when `main.bin` has no segment of the map's constants and of its code:

| Region | Used | Limit |
|---|---|---|
| `main.bin` | The image's bytes | The application partition of `partition-table.bin` |
| `flash constants` | `.flash.rodata` | The `DROM` region's length |
| `flash code` | `__tiku_s31_irom_start` to `__tiku_s31_irom_end` | The end of the `IROM` region |
| `PSRAM statics` | The `PSRAMSTATIC` region up to `__surface_psram_bss_end` | The region's length |
| `SRAM tier` | | Its size is its remaining bytes |

The reserves are in `bench/limits/esp32s31_korvo1.json`.

`tikusurface-run` builds and installs nothing. It takes the board, its port and
its USB serial, and for every check but `inventory` the candidate the board
must match:

```sh
TIKUBENCH_SUITES=/path/to/tikuOS/tikuSurface/bench python3 -m tikubench run tikusurface-run \
    --board p4x_function_ev --port "$PORT" --serial "$SERIAL" \
    --target-manifest /path/to/candidate/candidate.json
```

It runs ten categories in this order, and `--only` names a subset:

- `inventory` waits for `/sys/desktop` to read `ready=1` and reads the records
  under `/surface` that identify the image. With a manifest it compares the
  board, the profile, `input_id`, `sdk_abi`, the digest of `assets.bin`, the
  screen size, the display state and each installed package's digest, and
  names the first that differs. It runs before any other category, selected
  or not: a board that is not the candidate is left as it is.
- `input` opens the Clock widget, moves it clear of the program windows and
  the Deskbar, and aims at its mode control: a `tap` changes
  `/surface/widgets/clock/mode`; a finger placed with `finger=` and lifted
  with `lift` appends a press and a release to `/surface/touchlog` and changes
  the mode at the lift; a finger moved off the control before its lift changes
  nothing but the widget's place. It then launches Calculator, types `12+30`
  and Return, taps Copy and reads `42` from `/surface/clipboard`. It refuses
  to start when the clipboard holds text a write cannot put back: more than
  one line, 224 bytes or more, or both kinds of quote.
- `apps` launches each program of the profile's table in `bench/programs.py`
  twice. The first launch opens one window with the program's title; the
  second focuses it where the table says so, and may open one more window
  elsewhere. The windows are counted 1 s after the second launch, or after
  twice the time the first window took to show when that is longer. Each
  window leaves the list within 3 s of
  `write /surface/windows/<id>/close 1`, and `heap_live` returns to within
  65,536 bytes of its reading before the launch. A program of the launch list
  that is in neither the table nor its exclusions fails the category; Terminal,
  Camera and Sound Recorder are excluded, with the reason in the result.
- `radar` requires the Weather source to read `internet` and leaves it as it
  is. It installs the fixture package, arms it, sets the location to
  `Bench,0.5,0.5`, writes `weather` to `/surface/sync/refresh` and waits for
  the Weather nodes to read the fixture's forecast. It then taps the Weather
  widget into Radar and back, and reads `/surface/widgets/weather/radar`,
  `/surface/fixture`, the window list and `heap_live` at each step. Other
  widgets hold bytes for a moment, so `heap_live` is the lowest of four
  readings before the tap and may take 5 s to come back within the bound.
  Once the location is restored the check asks the feed again and waits for
  the Weather nodes to leave the fixture's forecast. The Weather feed starts
  only with the network ready and the time set, armed or not; without them
  this category fails with the feed's state and last error.
- `drag` launches Calculator, turns both snap settings off, places Weather
  across the program's left edge and drags it through three checkpoints,
  reading the window list at each.
- `workload-drag` drags Weather under each of the four pairs of
  `/surface/widgets/auto_snap` and `/surface/widgets/snap_on_release`, with
  the Clock widget opened when Weather is the only widget shown. A short drag
  ends 7 pixels from an alignment: released with snap on release off the
  widget rests where it was held, and with it on it rests 1 to 11 pixels from
  there. A long drag ends over another widget: with auto-snap off Weather
  rests there, and with it on no two widgets overlap 3 s after the release.
- `workload-modes` launches Calculator and enters and leaves Widgets mode
  through `/surface/widget_mode` under the light and the dark theme, and with
  the theme changed inside it. Entering hides each program window and no
  widget; leaving shows them at their frames and in their order; the theme
  written holds through both. Inside Widgets mode it writes the two snap
  settings one at a time and reads both after each write, and reads them
  again 1 s after leaving. A theme may take 5 s to read as written. With
  `/surface/widgets/on_desktop` off, each widget is hidden and each program
  shown on the Desktop, before Widgets mode is entered and after it is left,
  and inside the mode it is the other way round.
  `/surface/widgets/snap_on_enter` is off for those round trips. The check
  then places one widget over another, with the Clock widget opened when one
  widget is shown: with snap on enter off the two rest as placed 1 s after
  Widgets mode is entered, and with it on no two widgets overlap 3 s after
  each of two entries. A widget placed over another inside the mode rests
  there, and leaving the mode moves none. The setting is written back after
  the windows are restored.
- `workload-weather` fills Forecast as `radar` does and keeps the radar tile
  held. It opens Radar, reads `fetching` for 1 s, taps back, releases the
  tile and reads Forecast with no request, image or job for 2 s. It opens
  Radar again and taps back on the read that shows `decoding`, with the same
  2 s after it. At the text sizes 12, 14 and 16 it taps one column outside
  each side of the view button, which leaves Forecast, and makes a round trip
  with the taps on the button's first and last column. With
  `/surface/widgets/weather/hourly_open` 1 and then 0 it makes a round trip
  where Weather stands and near the bottom and the right edge of the screen,
  and reads the Radar frame moved to stay on the screen and the Forecast
  frame back in its place. It then makes 100 round trips: the fixture answers
  two requests for each, and the frame, the unit, the Forecast and `heap_live`
  within 65,536 bytes read as before them. Last it presses the view button
  four times with the release one column outside it, which leaves the view:
  the smallest `pixels` of `/surface/input_timing` after the first press is no
  more than the button's 2,880. The check reads the daily forecast's text at
  each size and not the icons, which need a capture.
- `workload-news` opens the News reader on its first source, which the
  fixture answers with three articles, and keeps the photo of the first one
  held. A move is a drag of 120 pixels in the article. After three moves the
  check releases the photo and reads it ready, with a height, and
  `anchor_line` and `anchor_y` of `/surface/news/state` as before the
  release. It moves on to the end of the article, where a move scrolls fewer
  pixels and the next none. It closes the reader and opens it again with the
  photo there from the start, makes the three moves and one more of the
  pixels `scroll_y` changed by when the photo arrived, and reads the record
  the first reader gave after the arrival; after each further move it reads
  the record the first reader gave after that move. Then the fixture has
  answered four requests or more and `heap_live` reads within 65,536 bytes of
  its value before the check. The check fails without a press when a News
  reader is open, which it leaves as it is, or when the Deskbar or a window
  covers the point it presses. The reader hands its feed to a News widget
  set to the same source: when the widget's status changes during the check,
  the check writes `/surface/widgets/news/reload` once the fixture is off.
- `restore` fails the `radar` check while Radar is open and compares the
  windows, the settings, the packages, the fixture state and the Radar record
  with what they read before.

A check that passes after arming the fixture package reports `offline`:
whether the board proves that it ran without the network. The guard reads
`/sys/net/state`, `/sys/net/generation` and the board's sent-frame counters
when it arms the package and again before it disarms it, with the `refused`
count of `/surface/fixture`. The claim is proven when the fixture refused no
request and each counter reads the same at both readings. The P4X image has
no sent-frame counter: there the claim is proven only when the network read
`offline` at both readings with one link generation, and with the network
`ready` the report says so in `reasons`. A claim that is not proven does not
fail the check.

A press goes to the topmost window at its point. A check that taps or presses
the Clock or Weather first puts it above the other widgets with a focus write.
`radar` and `drag` fail without the tap or the press when a program window or
the Deskbar covers the point. Radar takes a frame half again as wide and as
high as Forecast, moved left and up to stay on the screen; `radar` and
`restore` fail without a tap when the view button would be covered in that
frame, since no tap could then return Weather to Forecast.

The Desktop shows programs and Widgets mode shows widgets. With
`/surface/widgets/on_desktop` on, which is saved with the widgets' places and
is off until it is written, the Desktop shows the widgets behind the programs.
Each category of the three board suites that changes the desktop runs with that
setting on and auto-snap off, and writes both back after the rest of what it
restores.

Each category that changes the desktop saves what it changes and restores it
when it ends, pass or fail. When a restore step fails, the categories after it
are reported blocked, and TikuBench keeps the attempt's file under
`results/attempts/`. The restore waits up to 5 s for the windows, their order
and the focus to read as saved. The desktop stacks widgets below programs and
each kind in the order of its focus writes, so the restore focuses the windows
that are out of place, in the saved order. A widget keeps a focus for 3 s and
no write leaves the desktop without a focused window: when none was focused
before a check and a program is after it, the restore focuses the top widget.
With no widget shown the focus stays, the result carries that as a note and
the check is not failed for it. A window still open 2 s after its close request is closed
by a tap on its close box, with `/surface/touch_magnifier` off for the tap
and set back after it: while the touch lens is on it takes a press beside a
tab box. A saved Weather location and the clipboard's text appear in no
report. A fixture
package that a run left installed fails the next `inventory`;
`tools/surface_packages.py --port "$PORT" remove tsb-fixtures` removes it.

`radar`, `workload-weather`, `workload-news` and `restore` read the fixture
package from
`bench/tsb-fixtures.tsp` beside the manifest. `make -f
tikuSurface/desktop/p4x-flash.mk ... surface-p4x-fixtures` builds it there for
the image in `BUILD_DIR`, from `bench/fixtures/`: a module that does not start,
the map of the URL the Weather feed requests for that location and the two the
radar requests, the forecast, the index and a 256 x 256 tile, and for News
the URL of the reader's first source with a feed of three articles and the
URL of a 480 x 270 photo. The map tags the tile `tile` and the photo
`photo`: the image holds each answer until `fixture=release:<tag>` is
written to `/surface/control`, which `radar` and `restore` write for the tile
before they open Radar. A package built before a tag answers at once, and
`workload-weather` and `workload-news` fail on it by name.

While a fixture package is armed, the image answers the Weather feed and each
application HTTP request from the package when its map names the URL, refuses
the others and starts no Stocks or Dengue feed, and the News widget starts no
fetch of a source it does not show. The built-in browser, DNS and the time
service are not behind the fixture.

On the EK-RA8P1 the suite has the categories `inventory`, `input`, `apps`,
`drag`, `workload-drag` and `workload-modes`. The board is `ra8p1`,
its console is a port of its J-Link, and `TIKUBENCH_JLINK_SN` names that
probe in place of `--serial`:

```sh
TIKUBENCH_JLINK_SN="$JLINK_SN" TIKUBENCH_SUITES=/path/to/tikuOS/tikuSurface/bench \
    python3 -m tikubench run tikusurface-run --board ra8p1 --port "$PORT" \
    --target-manifest /path/to/candidate/candidate.json
```

The suite refuses a port that is not a port of the named probe. There
`inventory` waits for `/surface/status` to read `running=1` and `stopping=0`
with a frame presented, since the image has no `/sys/desktop`, and reads
`assets=none` in `/surface/build`, since the image has no assets file. The
board's desktop prints a status line on the console every two seconds, and
the suite takes that line out of what it reads. `apps` goes by the table of
programs of the profile `desktop-net-packages-processes`, whose launch list
names the program of a package by the package's ID; `input`, `drag` and
`workload-modes` open the Calculator under that ID. The four categories that
arm the fixture package are refused for the board: its image has no fixture
source.

On the S31 Korvo-1 the suite has the six categories of the EK-RA8P1. The
board is `esp32s31_korvo1`, its console is the port of its USB bridge, and
the suite takes no `--serial`:

```sh
TIKUBENCH_SUITES=/path/to/tikuOS/tikuSurface/bench python3 -m tikubench run tikusurface-run \
    --board esp32s31_korvo1 --port "$PORT" \
    --target-manifest /path/to/candidate/candidate.json
```

`inventory` waits for `/surface/status` as on the EK-RA8P1 and takes the
status line out of what it reads. The image has no package SDK: its candidate
has a null `sdk_abi` and no package, `/surface/build` reads `sdk_abi=none`
and `assets=none`, and `/surface/packages`, which the image lacks, is not
read. The screen is 800 by 480. `apps` goes by the table of programs of the
profile `desktop`: ten programs, with no network program, no Task Manager and
no program of a package. Its guard compares no package list. `input`, `drag`
and `workload-modes` open the Calculator as `calculator`. The four categories
that arm the fixture package are refused for the board: its image has no
fixture source.

The S31 shows a preference once the file that holds it is saved, about 3
seconds after the write, and saves one setting after the other. `SAVE_SECONDS`
in `bench/run.py` gives the board 4 seconds a setting: the wait for a setting
to read back, and the guard's wait for the settings it restored, are longer by
that much for each setting written.

`tikusurface-bench` times the installed image. It takes what `tikusurface-run`
takes, with the manifest required, and records its figures as benchmark
metrics:

```sh
TIKUBENCH_SUITES=/path/to/tikuOS/tikuSurface/bench python3 -m tikubench bench run \
    --suite tikusurface-bench --board p4x_function_ev --port "$PORT" --serial "$SERIAL" \
    --target-manifest /path/to/candidate/candidate.json
```

The image must have `queue_us` and `submit_us` in `/surface/input_timing` and
the `/surface/trace` node. Every measurement but `stacks` runs under the light
theme and reads the theme, the text size and the display's acceleration before
and after: a difference fails it, as do a line added to `/surface/touchlog`,
which a finger on the panel adds, and a reset. `press`, `switch`,
`transitions`, `loaded`, `memory` and `soak` fill Forecast from the fixture
package at text size 16 with Hourly open and auto-snap off. The suite runs
thirteen categories in this order. `bench run` takes them all;
`run tikusurface-bench --only` with the same arguments takes a subset, and its
record is not a benchmark run:

- `inventory`, as in `tikusurface-run`.
- `press` presses the view button of Weather and releases beside it, so the
  view stays. One press is a sample: `input_us` of the frame that followed
  it, which must equal `queue_us + submit_us + present_us`. The first press
  in Radar and the first in Forecast after it are
  `press.first_view.<view>.input_us`; 5 warm-up presses and 32 more give
  `press.view_button.input_us` and one metric per stage, with the warm-up
  samples kept beside the 32; 8 presses with the trace recording give
  `press.traced.input_us`. The least repaint of the 32 must fit the button.
- `keys` launches Calculator and presses four of its keys four times each
  after 2 warm-up presses, releasing each press on the window's tab:
  `press.program_key.input_us` and one metric per stage, with the least and
  the most pixels a press repainted.
- `switch` launches Calculator and, eight times, presses and releases on its
  tab and then presses the view button of Weather, so each press lands on a
  surface the press before it left: `press.switch.input_us` and one metric per
  stage.
- `transitions` times five Radar round trips and five launches each of
  Calculator and Task Manager on the host's clock, from just before the write
  that starts one to the read that first shows its state:
  `weather.radar.resize_us` for the Radar frame, `tile_ready_us` for the radar
  ready on its image, `return_us` for Forecast with the image returned and the
  frame of before, and `app.launch.<id>_us` for the window. Each metric's
  resolution is the longest time between two reads.
- `motion` presses Weather, replays 60 moves over 60 pixels to the right and 60
  back, 17 ms apart, with snapping off, and reads `/surface/trace`. A frame
  shows the last move it carries. `motion.drag.latency_us` is the completion
  of each shown move's frame less the time the move was due,
  `post_delay_us` the posting less the due time, and `frame_gap_us` the time
  between two frames of one replay; the shown positions and the dropped moves
  are counted. An overflow, a last move without a frame, no shown position
  between the ends of the replays, or a widget more than 8 pixels from the
  pointer at the far end fails it.
- `window-drag` launches Calculator and makes the same drag by the window's
  tab, to the left when the window has no room on its right, as
  `motion.window.*`.
- `scroll` opens the first article of the fixture package's feed in the News
  reader with its photo loaded and drags the article 120 pixels up and back,
  as `motion.scroll.*`. The article must have scrolled at the far end and read
  as it opened after the release. A News reader open at the start fails it.
- `loaded` opens that article with its photo held, moves the reader clear of
  Weather, and drags Weather as `motion` does while the photo is released and
  decoded: `motion.loaded.*`. It then writes a launch of Calculator and
  presses the view button of Weather at once, eight times, closing the window
  after each: `press.loaded.input_us` and one metric per stage.
- `memory` reads `heap_live` at rest, with Radar ready and after round trips
  1, 10 and 100, each of which must end with no radar image and within
  65,536 bytes of the reading at rest.
- `soak` takes 300 presses as `press.soak.input_us`.
- `drag-soak` makes the drag of `motion` ten times as `motion.soak.*`.
- `stacks` waits for two more rounds of stack scans and reads
  `/surface/memory`: the desktop stack's capacity less its deepest use, and
  one worker's 393,216-byte stack less the deepest uses of all the workers,
  which the record adds up.

On the EK-RA8P1 the suite takes `--board ra8p1`, no `--serial` and the
board's J-Link in `TIKUBENCH_JLINK_SN`, as `tikusurface-run` does there. It
has `inventory` and the five measurements that arm no fixture: `keys`,
`motion`, `window-drag`, `drag-soak` and `stacks`. The policy's ceilings and
floors are the same on both boards.

On the S31 Korvo-1 the suite takes `--board esp32s31_korvo1` and no
`--serial`, and has the same six categories under the same policy. The
board's image has four workers, each with a 393,216-byte stack. Its profile
`desktop` names no network: the image has no `/sys/net/state`, nothing under
`/surface/sync` and no radar record, so a measurement's conditions hold the
theme, the text size and the display's acceleration alone, and the guard
saves no Weather location and compares no package list.

`bench/baselines/surface_benchmarks.json` is the suite's policy. A `ceiling`
is a bound no sample of its metric may exceed, warm-up samples included, and
a `floor` one no sample may fall under; a `p50_ceiling` bounds the median of
the samples after the warm-up, and a `p95_ceiling` their 95th percentile. Each
stands with its reason. A measurement outside them fails and its metrics are
still recorded. A press answers within 100 ms, or 250 ms for the first press
in a view and a press made while a program launches. A drag or a scroll shows
a frame every 50 ms at the median and follows the pointer within 100 ms at the
median, with no pause over 100 ms and no move shown later than 250 ms; under a
photo decode the pause may reach 250 ms. The file's `profiles` hold the reviewed medians that `p50`, and
`p95` where the budget asks, are compared with; a board with no entry reads
`unproven`. `bench report` and `bench promote` take the file by name:

```sh
python3 -m tikubench bench report --suite tikusurface-bench \
    --baseline /path/to/tikuOS/tikuSurface/bench/baselines/surface_benchmarks.json
```

`tikusurface-screens` compares what the panel shows with reference pictures.
It is a run of its own, outside `tikusurface-bench`, and takes what
`tikusurface-run` takes, with the manifest required:

```sh
TIKUBENCH_SUITES=/path/to/tikuOS/tikuSurface/bench python3 -m tikubench run tikusurface-screens \
    --board p4x_function_ev --port "$PORT" --serial "$SERIAL" \
    --target-manifest /path/to/candidate/candidate.json
```

After `inventory` it captures 48 states in this order, and `--only` names a
subset. A run of them all takes about 40 minutes on the P4X. The first eight
show the desktop and Weather:

- `rest`: the desktop on the wallpaper `/system/wallpapers/dune.jpg`.
- `forecast`: Forecast with Hourly open.
- `radar`: Radar with the fixture's tile.
- `window`: Calculator over Weather.
- `drag`: Weather held in a drag 7 pixels right of the left margin, with snap
  on release on and the margin's guide showing.
- `menu`: the Deskbar's menu, opened by a tap on its button.
- `keyboard`: the editor fitted above the touch keyboard.
- `news`: the News reader on the fixture's first article with its delayed
  photo laid out.

Eleven states `app-<launch ID>` each show one program as it opens, with
Weather moved under the Deskbar as well:

| State | Leaves out |
|---|---|
| `app-basic-launcher` | the list of programs, which holds the files of the board's user, and its count |
| `app-browser` | nothing: the start page |
| `app-datetime-prefs` | the time and the date, the map with its day and night, the time in the zone's row |
| `app-widgets-prefs` | the list of widgets with those its user has open, and their count |
| `app-mouse-prefs`, `app-touch-prefs`, `app-image`, `app-magnify` | nothing |
| `app-task-manager` | the counts of the heading, the state of each process, the figures of the selected one |
| `app-vfs-explorer` | the ID of the node and the counts of the tree |
| `app-orbit` | the moving bodies and the frame rate |

The other programs have none. `window` shows Calculator, `keyboard` the editor
and `news` the News reader. Network, Bluetooth and Data Sources list the Wi-Fi
networks and the devices in range of the board and the place of its user's
weather. Terminal, Camera and Sound Recorder are the programs
`tikusurface-run` leaves out as well.

Six states `widget-<name>` each show one widget alone and without the focus:

- `widget-clock`: the Clock in its digital face with seconds; its time and
  date are left out.
- `widget-calendar`: the Calendar on 15 January 2000.
- `widget-pomodoro`, `widget-timer`, `widget-stopwatch`, `widget-sketch`: the
  widget as its package draws it first. These four keep what their user does
  with them in memory, and no node reads it or puts it back: where the user
  has one open, its state is reported as blocked.

The other widgets have none. Sticky Notes, Stocks, Web Page and News show
what their user entered or what the network sent. Slideshow, Checklist, Tally,
Smart Home, World Clock, Telemetry and Dengue draw what their package stored
under `/data/ts`, which no node sets. Now Playing plays from the moment it
opens.

Every state but `rest` and `drag` is then captured again in the dark theme,
as `dark-<state>`.

Each state starts from one scene, under a guard that puts the desktop back:
the light theme, or the dark one in a `dark-` state, text size 16, Hourly open,
auto-snap and snap on release off,
the Deskbar at the right edge with its clock off, reduced motion on, the
timezone `UTC`, degrees Celsius, the mouse speed 100, the cursor size 16, the
touch magnifier on, the global menu bar on, icons of 32 pixels,
no wallpaper in every state but `rest`, Forecast filled from
the fixture package, Weather at a fixed place, the other widgets moved under
the Deskbar and the program windows minimized. The suite waits until
`/surface/timing` counts no new frame for 0.5 s, or for 4 s, then holds a
capture and reads it: about 18 s without a wallpaper and about a minute with
one over the P4X's USB console. A line added to `/surface/touchlog` between the
scene and the end of the capture, which a finger on the panel adds, fails the
state.

A reference is two files under `bench/references/<board>/`. `<state>.json`
names the panel's size, the rectangles left out, the SHA-256 of the other
pixels, and the foundation revision, the digest of `assets.bin` and the digest
of the fixture package the capture was made with. `<state>.png` holds the
pixels, with the left-out rectangles in one colour. Every state leaves out the
Deskbar below its button, where the tray, the list of the user's windows and
the moved widgets show, the 10 columns left of it, which the shadows of the
moved widgets reach, and the Trash icon; the states that show Forecast leave
out the time of its last fetch, and `keyboard` the editor's caret. Icons the
user has put on the desktop are not left out: a capture that shows one does
not match.

A state passes when its capture hashes as its reference says. One that does
not fails with the count of changed pixels and their bounding box, and names
the files it wrote under `results/screens/<attempt>/` in the TikuBench
checkout: `<state>.png`, the capture; `<state>-diff.png`, the capture with the
changed pixels marked; and `<state>.reference.json` with
`<state>.reference.png`, a reference made from the capture. A state with no
reference fails the same way and writes the last two. The capture shows the
whole desktop of the board's user and stays in the TikuBench checkout. After a
look at the proposed picture, `tools/promote_screens.py` copies the proposals
whose picture hashes as its record says to `bench/references/<board>/`:

```sh
python3 tools/promote_screens.py /path/to/tikuOS/TikuBench/results/screens/<attempt> \
    p4x_function_ev [state ...]
```

The touch keyboard shows by itself on a board with no keyboard paired, and
the state captures it as it is. Where the board's user has hidden it, the
state shows it by a tap on its button and hides it again by its Hide key.
With a keyboard paired the touch keyboard stays closed and `keyboard` is
reported as blocked.

On the EK-RA8P1 the suite takes `--board ra8p1`, no `--serial` and the
board's J-Link in `TIKUBENCH_JLINK_SN`, and needs no fixture package beside
the candidate: the image has no fixture source. After `inventory` it captures
28 states: `menu`, the eleven `app-` states, `widget-clock` and
`widget-calendar`, and each of them again in the dark theme. A run of them
all takes about 19 minutes over the board's 115,200-baud console. Every state
has Weather under the Deskbar with the other widgets. The states that show
Weather, News or the editor are not among them, and neither are
`widget-pomodoro`, `widget-timer`, `widget-stopwatch` and `widget-sketch`:
the board's image builds those four in, and no node puts back what their user
did with them. Two states leave out more than on the P4X. `app-widgets-prefs`
leaves out the pane of the selected widget as well, as far as the window's
edge: its fields hold the settings of the board's user. `app-task-manager`
leaves out the row of each process, since the last row names the package
program that ran last. A reference of this board names `none` for the assets
and for the fixture. A widget state allows a setting written to the widget
3 seconds to read back; on this board one took between 0.3 and 1.0 seconds.

On the S31 Korvo-1 the suite takes `--board esp32s31_korvo1` and no
`--serial`, and needs no fixture package. After `inventory` it captures 24
states: `menu`, the nine `app-` states of the programs the board's profile
lists, `widget-clock` and `widget-calendar`, and each of them again in the
dark theme. A run of them all takes about 9 minutes. The panel is 800 by
480. A program whose window fits between the Trash and the Deskbar opens at
the P4X's corner; Date & Time and the Widgets settings start left of the
Trash, whose rectangle is left out of their title bars; TikuImage and the VFS
Explorer reach under the Deskbar, and the capture has the part of each the
panel shows. The board's store erases seven flash sectors for each sector it
writes, so the suite writes the fixed settings once for the run and puts them
back after the last state, where on the other boards each state does both. A
state puts back the other settings it writes. Two runs of the 24 states
erased 563 and 595 sectors.

A reference holds what the panel showed when it was promoted, and
`tikusurface-screens` passes while the panel shows the same. Neither says
that the picture is laid out as intended. `tikusurface-look` measures the
pictures and judges what it finds by rules. It runs on the host, reads the
references of the board `--target-manifest` names and opens no board port:

```sh
TIKUBENCH_SUITES=/path/to/tikuOS/tikuSurface/bench python3 -m tikubench run tikusurface-look \
    --target-manifest /path/to/candidate/candidate.json
```

`references` comes first and passes when the picture of each state hashes as
the record beside it says. Then come the states that have figures, in the
order `tikusurface-screens` captures them: `forecast`, `radar`, `window`,
`menu`, `keyboard` and `news`, the eleven `app-` states, the six `widget-`
states and the `dark-` twin of each. `--only` names a subset. A state whose
picture is missing or is not its record's is reported as blocked. The run's
record holds, for each state judged, the digest of the picture it was judged
in; `tikusurface-gate` compares it with the reference in force.

For an EK-RA8P1 candidate the suite judges the 28 states
`tikusurface-screens` captures on that board. Their figures are the P4X's,
whose windows the board's layout puts at the same corners, with two
differences. The board's Deskbar menu has 12 rows where the P4X's has 13. The
figures that lie in the pane of Widgets preferences and in the process rows
of the Task Manager are not declared, since the board's references leave
those out. A state of the other board is refused by name.

For an S31 Korvo-1 candidate the suite judges the 24 states
`tikusurface-screens` captures on that board. Their figures are the P4X's for
the same programs and widgets, counted from the corners the board's layout
gives, less each figure that is not whole on the panel of 800 by 480 or meets
what the state leaves out, the Deskbar with the strip under it, the Trash or
the Widgets button. The heading of the Widgets settings has a box that ends
before the Trash. The board's Deskbar menu has rows of 25 pixels, and after
the row of its board the form the board publishes, which the Deskbar lists
without an icon: the menu is judged as the list above the form, the form as a
line of text, and the list under it.

`bench/look.py` declares the figures of each state: a part of the picture
with its place, counted from the corners `bench/states.py` gives the board's
layout, and the rules it is judged by. A figure is one of four kinds:

| Kind | Found as | On the P4X |
|---|---|---|
| grid | cells in rows, which lines of one ground colour separate | the keys of the Calculator and its mode buttons, the keys of the touch keyboard, the hours and the day cards of Forecast, the bookmarks of the browser, the cursor sizes of Mouse, the modes of Pomodoro |
| list | rows on one ground colour, each an icon and then a label, in groups that a separator ends | the rows of the Deskbar menu |
| text | what is drawn on the fill of a box | buttons, headings, hints, dates, the status lines of the editor, News, the browser and the image viewer, the lines of Weather, the labels beside the fields of Date & Time and of Widgets |
| stack | parts one above the other on one fill | the Disks icon over its label |

The rules, with lengths in pixels of the panel:

| Rule | Of | Broken when |
|---|---|---|
| `gaps` | grid | the gaps between the cells of the rows differ by more than 1, or the gaps between the rows do |
| `level` | grid | the cells of a row differ in top or in height |
| `widths`, `heights` | grid | the cells differ by more than 1 |
| `margins` | grid | the space of the box to the left of the rows and the space to their right differ by more than 1 |
| `labels` | grid | a cell has nothing drawn in it, or a cell declared blank has something |
| `centred` | grid, text, stack | the space to the left of what is drawn and the space to its right differ by more than 2 |
| `clear` | grid, text | what is drawn reaches the border of its cell, or an edge of its box that the figure names; a label beside a control keeps under 3 from the control, which has then cut the label short |
| `contrast` | grid, list, text | the contrast of the text against the colour it is drawn on is under 4.5, computed as WCAG 2.2 does for success criterion 1.4.3 |
| `size` | text | a line is under 10 high: the cap height of `tiku_font_small()` at the text size 16 of the scene |
| `pitch` | list | the tops of the labels of a group are not one distance apart, each within 1 of its place |
| `icons` | list | the middles of the icons lie more than 1 apart across, or an icon is larger than 24 x 24 |
| `labels` | list | the labels start at columns more than 1 apart |
| `beside` | list | the middle of a label is more than 2 above or below the middle of its icon |
| `clear` | list | a label leaves less of the box to its right than the icons leave to their left |
| `axis` | stack | the middles of the parts lie more than 1 apart across |

A state fails when a rule of one of its figures is broken, and names the
figure, the rule and the lengths or the contrast it measured. The suite
prints a table of every figure with what was measured. A figure that is not
found where it is declared, after a change of layout or of the fixture,
fails its state with what was found there: its place in `bench/look.py` is
then declared again with the new reference. A figure whose place meets a
rectangle the reference leaves out is not measured and fails its state.

The suite judges 46 pictures at text size 16: 23 states in the light theme
and the dark twin of each, whose figures are those of its state on the dark
theme's ground colours. `rest` and `drag` have no figures: they show
Forecast on the wallpaper and held in a drag. A row of buttons that holds a
latched one is not judged by `centred`: `tiku_ui_button()` draws a latched
label one pixel right and down. The suite does not judge the pixels a
reference leaves out, a program or widget that has no reference, or the
shapes of the glyphs.

Each entry under `bench/limits/` carries the reason for its figure. Run records
and logs stay in the TikuBench checkout. `bench/driver.py` drives a board
through the TikuOS shell's `read` and `write` commands over a byte link,
`bench/run.py` and `bench/programs.py` hold the checks of `tikusurface-run`
and `bench/timing.py` the measurements of `tikusurface-bench`.
`bench/screens.py` reads the panel: it holds a capture with `capture=hold`,
reads `/surface/capture` page by page, asks again from a row whose page did
not arrive whole, and releases the capture. It compares a capture with a
reference record, which names the panel's size, the rectangles left out, the
SHA-256 of the other pixels as two bytes of RGB565 each in row order, and the
foundation, assets and fixture the pixels depend on. On a mismatch it writes
the capture as a PNG and, given the reference's pixels, the count of changed
pixels, their bounding box and an image that marks them.
`bench/states.py` holds the scene and the states of `tikusurface-screens`,
the layout of each board's states and the comparison with the references.
`bench/look.py` holds the measures of `tikusurface-look`, the rules and the
figures of each board's states.
`bench/gate.py` holds the judging of `tikusurface-gate`,
`bench/seeded.py` the order of the steps of `tikusurface-seeded` and
`bench/install.py` that of `tikusurface-install`.
`make test-tools` runs the unit tests of `bench/host.py`, `bench/size.py`,
`bench/driver.py`, `bench/run.py`, `bench/programs.py`, `bench/timing.py`,
`bench/screens.py`, `bench/states.py`, `bench/look.py`, `bench/proofs.py`,
`bench/gate.py`, `bench/seeded.py` and `bench/install.py`, which load each
module by path and need no TikuBench checkout.

The suite injects its presses and moves through `/surface/control`, after the
touch controller: the controller's own delay is in no figure. It times no key
typed on a keyboard, since `/surface/input_timing` starts at a pointer press,
and no menu, since no node says that one is open. The fixture package keeps
the board's requests off the network, so no figure is taken under Wi-Fi or TLS
work, and none covers the time from reset to the first frame.

### Installing a candidate

`tikusurface-install` writes the image of a candidate manifest to a P4X whose
installed image answers the shell:

```sh
TIKUBENCH_SUITES=/path/to/tikuOS/tikuSurface/bench python3 -m tikubench run tikusurface-install \
    --flash --board p4x_function_ev --port /dev/ttyACM0 --serial <USB serial> \
    --target-manifest /path/to/candidate/candidate.json \
    --make-var PYTHON=/path/to/python
```

`PYTHON` names an interpreter with `esptool`, which runs
`tools/install_p4x.py`; without it the installer runs under TikuBench's own.
The suite reports four steps in order, and a step that fails blocks the ones
after it:

1. `files`: `worker.bin` and `assets.bin` beside the manifest have the
   digests the manifest names.
2. `packages`: each package the board lists is built for the candidate's
   SDK. The suite installs no package: when one is built for another SDK, or
   the board does not print its list, nothing is written.
3. `write`: `tools/install_p4x.py` checks the chip revision, the USB serial
   and the 16 MiB flash, writes and verifies both files and waits for the
   desktop. It runs without `--erase-all`, so `/data`, the packages and the
   Bluetooth bonds stay.
4. `inventory`: the booted image is read against the manifest, as
   `tikusurface-run` reads it.

The installer's output is kept under `results/tikusurface-install/`. A run
that passes removes the mark an expect-fail run left on the board. A board
that does not answer its shell takes its image from `tools/install_p4x.py`
run by hand.

For an EK-RA8P1 the suite takes `--board ra8p1`, no `--serial`, and the
board's J-Link in `TIKUBENCH_JLINK_SN`; it refuses a port that is not a port
of that probe:

```sh
TIKUBENCH_JLINK_SN="$JLINK_SN" TIKUBENCH_SUITES=/path/to/tikuOS/tikuSurface/bench \
    python3 -m tikubench run tikusurface-install --flash --board ra8p1 --port "$PORT" \
    --target-manifest /path/to/candidate/candidate.json
```

`files` checks `native.elf` beside the manifest. `write` runs `JLinkExe` on
the named probe with the commands of TikuOS's `flash` target: reset and halt,
`loadfile` of that ELF, reset and go. The tool exits 0 whatever happens, so
the step fails when its log names a failure or shows no download. It then
waits for the shell, for `/surface/status` to read a running desktop with a
frame presented and for `/surface/memory` to read a `heap_live` above 0,
which it does after the desktop's first heap scan. The write leaves the
package volume and `/data` in NOR as they are. The suite does not run `make
flash`: that target links the ELF again when a source has changed since the
manifest was written. The log kept under `results/tikusurface-install/`
holds `<serial>` in place of the probe's serial.

For an S31 Korvo-1 the suite takes `--board esp32s31_korvo1`, no `--serial`,
and a 16 MiB backup of that board's flash as the make variable `S31_BACKUP`;
it refuses to start without one. The backup's SHA-256 is read from the file
of the backup's name with the suffix `.sha256` in place of its own:

```sh
TIKUBENCH_SUITES=/path/to/tikuOS/tikuSurface/bench python3 -m tikubench run tikusurface-install \
    --flash --board esp32s31_korvo1 --port "$PORT" \
    --target-manifest /path/to/candidate/candidate.json \
    --make-var PYTHON=/path/to/venv/bin/python --make-var S31_BACKUP=/path/to/flash.bin
```

`files` checks `main.bin` and `partition-table.bin` beside the manifest.
`packages` reads nothing: the candidate has no package SDK, and its image no
package list. `write` runs TikuOS's `tools/esp32s31_install.py` with those two
files, as the `flash` target of TikuOS does: the installer requires the
board's bootloader to be the backup's, writes the image at `0x10000` on a
board that has the TikuOS partition table, keeps `/data` and waits for the
shell prompt. On a board with the factory table it first moves `/data` and
the table to the TikuOS layout. The step then waits for the desktop as on the
EK-RA8P1. `PYTHON` names an interpreter with esptool 5.6 or later. The
console output after the reset is kept beside the installer's log.

### Proofs on the board

`tikusurface-seeded` proves that a board check fails on firmware with a
defect. `BOARD_DEFECTS` in `bench/proofs.py` lists each defect: a change to
one source file, the category of `tikusurface-run`, `tikusurface-bench` or
`tikusurface-screens` that must fail under it, and the check that must fail,
by the name the suite gives it. TikuBench copies the tree and makes the
change in the copy. The suite, run from the copy, builds the P4X image there,
installs it, runs the category and installs the recovery image again.

```sh
TIKUBENCH_SUITES=/path/to/tikuOS/tikuSurface/bench python3 -m tikubench run tikusurface-seeded \
    --expect-fail surface-radar-image-kept --flash \
    --board p4x_function_ev --port /dev/ttyACM0 --serial <USB serial> \
    --recovery-manifest /path/to/candidate/candidate.json \
    --make-var SURFACE_PACKAGES=1 --make-var SURFACE_P4X_NET=1 \
    --make-var TOOLCHAIN_PREFIX=riscv32-esp-elf- --make-var DESKTOP_ASSETS=/path/to/TikuDesktop \
    --make-var PYTHON=/path/to/python --make-var APP_SDK_PYTHON=/path/to/python
```

The recovery manifest is the `candidate.json` of the image the board holds,
with its `worker.bin` and `assets.bin` beside it. The `--make-var` settings
are the ones that image was built with; the toolchain is found on `PATH`, and
`PYTHON` names an interpreter with `esptool`, which also runs the installer.
The suite takes these steps:

1. It reads the board against the recovery manifest, as `inventory` reads it
   against a candidate. A board that is not that image with its packages is
   not written, and each category is reported as blocked.
2. It builds `surface-p4x-candidate` and `surface-p4x-fixtures` in
   `build/esp32p4/p4x/seeded` of the copy. When the build fails, or the
   image's board, profile, SDK fingerprint or package digests differ from the
   recovery image's, nothing is installed and each category is reported as
   `build/flash failed`.
3. `tools/install_p4x.py` writes the image, without `--erase-all`, and the
   categories run against the image's own manifest and fixture package.
   `--only` names other categories as `<suite>/<category>`; without it
   TikuBench names the defect's.
4. `tools/install_p4x.py` writes the recovery image, after checking both
   files against the digests in the manifest, and the suite reads the board
   against the manifest again. The result is reported as `restore`. This step
   runs whatever the third one did.

The output of the build and of each install is kept under
`results/tikusurface-seeded/` of the copy, which TikuBench removes when the
run gives a verdict and keeps when the run is invalid.

A category is seen failing when the check the defect names failed in it. A
check has a name where `bench/run.py`, `bench/timing.py` or `bench/screens.py`
gives it one (`RADAR_FREED`, `DRAG_FOLLOWS`, `NEWS_PLACE`, `PRESS_FRAME`,
`WHOLE_ROWS`); samples over a limit and a screen that differs from its
reference have the names `LIMIT` and `REFERENCE` of `bench/seeded.py`. A
failure without a name makes the run invalid.

TikuBench marks the board before the run starts
(`results/board_state.json`), with the USB serial and the recovery manifest.
While the mark stands `tikusurface-gate` fails the board. The next run of
`tikusurface-run`, `tikusurface-bench` or `tikusurface-screens` on that
device reads it against the manifest the mark names, removes the mark when
the image and the packages are the manifest's, and exits 2 with the first
difference when they are not.

### The release verdict

`tikusurface-gate` reads a policy in `bench/policy/` and the attempts
TikuBench recorded, and gives one verdict for a candidate. It runs nothing
and opens no port.

```sh
TIKUBENCH_SUITES=/path/to/tikuOS/tikuSurface/bench python3 -m tikubench run tikusurface-gate \
    --target-manifest /path/to/candidate/candidate.json --target-profile p4x_qualification
```

`--target-profile` names the policy; without it the policy is
`p4x_qualification`. A policy lists rows of board, profile, suite and scope,
each with the categories it requires, how its attempts are matched to the
candidate (`candidate`: the SHA-256 of the manifest; `files`: the digests of
the candidate's files; `revisions`: the revisions the candidate was built at;
`board`: the candidate's board, for a suite that judges the pictures held for
that board) and the categories that need a seen-failing record.
`p4x_qualification` has six rows: `tikusurface-host`, `tikusurface-size` and
`tikusurface-look` on the host, and `tikusurface-run`, `tikusurface-bench` and
`tikusurface-screens` on the P4X.
`ra8p1_qualification` has the same six rows for an EK-RA8P1 candidate, each
with the categories the suite has on that board, and the P4X policy's age and
count of attempts in a row. Its board rows name no seen-failing record:
`tikusurface-seeded` builds no image of this board.
`s31_qualification` has the six rows for an S31 Korvo-1 candidate in the same
way, on the profile `desktop`.

For each row the gate takes the attempt that started last among those
recorded in `results/runs.jsonl` for the candidate on that board, run with
every category and without the live network. A failed attempt is one of them.
A run with `--only` and an `--expect-fail` run are not. The row is:

| Verdict | When |
|---|---|
| `fail` | The board holds firmware built with a defect (`results/board_state.json`). A checkout the suite declares was modified. A category failed or was blocked, the exit status was not 0, or the board was not left as found. A recorded sample or percentile is outside `bench/baselines/surface_benchmarks.json` as it reads now. A state differs from its reference. |
| `not run` | An entry for the board lies in `results/attempts/`. The candidate has another profile. No attempt is recorded for the candidate. A check was skipped or a required category did not run. The attempt is older than the policy's `max_age_hours`. Fewer attempts in a row than the row's `consecutive` are without a breach. A state was compared with a reference that is no longer the current one, or `tikusurface-look` judged it in a picture that is not the current reference. A category in the row's `proofs` has no seen-failing record that stands. |
| `pass` | None of these. |

`fail` outranks `not run` in a row, on a board and for the candidate. The
suite prints one line per row and one per board: the verdict, the row that
decided it, the reason, the observed and allowed values and the attempt. It
exits 0 for `pass`, 1 for `fail` and `not run`, and 2 when the policy, the
manifest or a ledger cannot be read.

`p4x_qualification` asks for seen-failing records of five categories on the
board, each from a run of `tikusurface-seeded`:
`tikusurface-seeded:tikusurface-run/drag`, `.../radar` and
`.../workload-news` for the row of `tikusurface-run`,
`tikusurface-seeded:tikusurface-bench/press` for `tikusurface-bench` and
`tikusurface-seeded:tikusurface-screens/rest` for `tikusurface-screens`.

## Package sources

Use the package name to find its directory in
[TikuSurface-apps](https://github.com/tikuos/TikuSurface-apps) or
[TikuSurface-widgets](https://github.com/tikuos/TikuSurface-widgets).
For example, `packages/apps/calculator/` supplies Calculator for both the
bundled P4X build and the EK-RA8P1 package. The Counter widget's code,
manifest and settings live together in `packages/widgets/counter/`.
News and the News widget ship with the desktop in `desktop/news.c` and
`desktop/widgets_news.c`.

| Target | Build |
| --- | --- |
| ESP32-P4X | [Build the firmware and packages together](native-desktop.md#p4x-application-sdk) |
| EK-RA8P1 | Run `make test-ra8p1-app-sdk DESKTOP_ASSETS=/path/to/TikuDesktop` here to compile the four packages. The firmware target below checks them against the linked ELF. |
| ESP32-S31 | Use the Editor and Terminal SDK commands below. |

TikuMarkup uses a separate [Reader-enabled SDK](https://github.com/tikuos/TikuSurface-apps#build-tikumarkup).
The P4X package targets omit it because the standard firmware lacks the
Reader imports.

## EK-RA8P1 native desktop

This profile runs the Stomme desktop used by TikuDesktop, including its Deskbar,
Tracker, Terminal and built-in applications. Connect the development computer
to J10 (DEBUG1) and the 1024 × 600 touch panel to J1. J10 supplies the on-board
J-Link and the 115200 baud console.

This profile selects a 1 GHz boot rate for the Cortex-M85 and caps the
LCD pixel clock at 35 MHz. The system tick uses a fixed oscillator reference
measured against the board crystal at boot.

Use the TikuSurface and TikuOS checkouts with RA8P1 support. Initialize
TikuSurface's submodules at their pinned revisions. Supply a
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
for recovery before the desktop image. The first 4 MiB of NOR
(`0x90000000`–`0x903FFFFF`) hold the application package volume when
`SURFACE_PACKAGES=1` (the default in `product/ra8p1-native.mk`), with two
recovery sectors at `0x903FE000` and `0x903FF000`. Firmware and durable cells
use MRAM. Use `TIKU_RA8P1_NOR_DATA=0` to build the desktop with the MRAM store
and `SURFACE_PACKAGES=0` to omit the loadable-application stack.

With `SURFACE_PACKAGES=1` (which also enables `SURFACE_APP_PROCESSES=1`,
`SURFACE_EXTERNAL_APPS=1` and `SURFACE_TASK_MANAGER=1`), the firmware build
omits Calculator, Magnify and VFS Explorer from the base image, generates
`ra8p1-app-sdk.zip` under `BUILD_DIR` and checks the firmware's exported symbol
addresses and kinds against the SDK fingerprint (`tools/check_app_exports.py`).
Pass `SURFACE_EXTERNAL_APPS=0` to keep those three applications linked into the
desktop. Build all ARM Thumb-2 packages (`swatches.tsp`, `calculator.tsp`,
`magnify.tsp` and `vfs_explorer.tsp`) with:

```sh
make MCU=ra8p1 TIKU_APPLICATION_MANIFEST=tikuSurface/product/ra8p1-native.mk \
    DESKTOP_ASSETS=/path/to/TikuDesktop BUILD_DIR=build/ra8p1-native \
    TARGET=build/ra8p1-native/native.elf ra8p1-packages
```

This writes the `.tsp` bundles under `BUILD_DIR/packages/`. Standalone modules
can also be built with `tools/build_app_sdk.py --target ek-ra8p1` and installed
over the board console with `tools/surface_packages.py`.

The image answers `cat /surface/build` with the record of its inputs: the
board key `ra8p1`, the profile (`desktop-net-packages-processes` for the
defaults), the input ID, the Stomme revision and the SDK fingerprint. The
image has no assets file, and the record's `assets` field reads `none`. The
target `ra8p1-candidate` builds the image and its packages and writes
`candidate.json` beside them in `BUILD_DIR`, with the digests of `native.elf`
and `main.map`, the regions `tikusurface-size` measures and the packages:

```sh
make MCU=ra8p1 TIKU_APPLICATION_MANIFEST=tikuSurface/product/ra8p1-native.mk \
    DESKTOP_ASSETS=/path/to/TikuDesktop BUILD_DIR=build/ra8p1-native \
    TARGET=build/ra8p1-native/native.elf ra8p1-candidate
```

`CANDIDATE_PARENT=/path/to/candidate.json` records the regions of a parent
candidate for the board.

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

## Detached Editor for the ESP32-S31

The Korvo package profile links the shared Editor kit and the TikuOS BASIC job
service into the firmware. The application and its manifest are built separately.
From the TikuSurface checkout, with the RISC-V cross-compiler on PATH, run

```sh
python3 tools/build_app_sdk.py --target esp32-s31 --packages --editor-kit \
    --desktop /path/to/TikuDesktop --archive build/s31-editor-sdk.zip \
    --table build/s31-editor-exports.o
python3 packages/apps/editor/package.py --sdk build/s31-editor-sdk.zip \
    --output build/editor.tsp
```

Link the generated export table and its implementations into the matching
package-enabled firmware. The bundle declares its SDK identity. The loader
checks that identity before invoking the Editor. The packager reserves 1,344 KiB
of private heap on the Korvo and 2 MiB on the P4X. The process launcher also
reserves a 64 KiB worker stack. Pass `--heap-bytes` to select a different
reservation for a measured workload.

## Detached Terminal

The `--terminal` SDK option exports the four shell stream operations used by
Stomme Terminal. The shell, stream and its kernel-owned console reservation
belong to the base firmware. Build the module with a board SDK, the Stomme
Terminal source and the manifest in `packages/apps/terminal/`. From the TikuSurface
checkout, create the S31 SDK and package with the cross-compiler on PATH.

```sh
mkdir -p build/terminal
python3 tools/build_app_sdk.py --target esp32-s31 --packages --terminal \
    --desktop /path/to/TikuDesktop --archive build/terminal/sdk.zip \
    --table build/terminal/exports.o
python3 packages/apps/terminal/package.py --sdk build/terminal/sdk.zip \
    --output build/terminal/terminal.tsp
```

For a firmware that also exports the Editor kit, pass `--editor-kit` when
building its S31 SDK. Use that same SDK to build Editor and Terminal.
The S31 package reserves 1,773,568 bytes of worker heap. The client keeps
one 800 × 480 canvas and 500 rows of scrollback across window resizes.

Use `--target esp32-p4x` for the P4X archive. Each package requires firmware
with the matching export table. For the P4X production desktop, pass
`SURFACE_EXTERNAL_TERMINAL=1` to the firmware make command and build the
`surface-p4x-ram` and `surface-p4x-terminal-package` targets. This produces
the base firmware and `packages/terminal.tsp` under `BUILD_DIR`. Install
the package in the application store to expose its Utilities entry. Its
manifest requests 3,276,800 bytes for the VT100 grid, scrollback and an
application canvas sized for the 1024 × 600 panel. Each resize reuses the
canvas. The desktop retains the published frame in its own heap.
The standard firmware profile keeps the built-in Terminal.

Applications call `tiku_app_text_focus(services, window, 1)` when the focused
control accepts text and pass `0` when focus leaves that control. The shell
remembers the state per window. It shows the touch keyboard at the bottom
while that window has focus and no Bluetooth keyboard is paired. Hide
suppresses automatic display across applications and restarts. The keyboard
icon in the bottom-right corner reopens the panel. Tracker supplies the same
focus information for its own fields, including file renames and the name in
the Save panel.
