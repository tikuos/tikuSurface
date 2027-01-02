# Kernel use

TikuSurface runs on TikuOS and takes from it what TikuOS provides. A need the
kernel answers is answered by the kernel, through the bindings in
`platform/tikuos/`. A need it does not answer is raised in TikuOS and closed
there; until then the product's own code for it is listed below with its
reason. TikuSurface's own code is what no kernel has: panel presentation,
gestures, and the adapter that lets a desktop written for POSIX run. The
adapter adapts and does not store: state that must outlast the desktop
thread belongs in a kernel store.

This page lists, for the native desktop (`SURFACE_NATIVE_DESKTOP=1`), where
each operating-system facility comes from, the context that uses it, and how
long what it holds lasts. Change it in the same commit as the code it
describes.

On ESP32-P4X the RAM bench image exercises worker creation, worker-to-kernel
calls, monotonic time, POSIX VFS reads, paired display submission and GT911
input. The native RAM desktop also uses the kernel SAR entropy provider through
`/dev/urandom` for resource identifiers. Tracker enumerates the live kernel VFS
using the board backend. TFS stores the session’s files in volatile PSRAM.
The product maps the GT911 coordinates to screen pixels and handles
the resulting Deskbar gesture. The P4X trap entry checks the interrupted worker's stack bounds
before saving its registers in external RAM. The board-specific rows below
identify the providers used on the S31.

On EK-RA8P1, `platform/tikuos/ra8p1_display.c` hands two RGB565 buffers in
SDRAM to the GLCDC and cleans the CPU cache before the display reads a dirty
region. The native profile caps the panel clock at 35 MHz to keep scan-out
within the SDRAM read bandwidth. The desktop converts its pixels in software.
The FT5316 provider uses the panel's report interrupt and reads the status
and coordinates together through the kernel I2C bus. The board uses
open-drain GPIO for repeated-start transactions in this profile. The kernel's
conditioned oscillator entropy supplies the VFS random devices, and the
SysTick clock supplies monotonic microseconds. The RA8P1 settings binding
stores calibration in `/data` under `surface-ra8p1-cal` when the store is
mounted.

On the P4X, Settings → Bluetooth uses TikuOS discovery, secure LE links,
bond storage and HID over GATT. The native adapter supplies device names
and connection state to the window. Mouse reports enter the desktop’s
pointer path. Keyboard reports become Stomme key events with a US layout.
The two input devices can occupy separate encrypted links.

## From the kernel

| Facility | Kernel provider | Binding | Context | Lifetime |
| --- | --- | --- | --- | --- |
| Panel scan-out | `tiku_display_init`, `_set_buffers`, `_submit`, `_poll`, `_queued`, `tiku_s31_psram_sync`; the S31 driver releases its startup buffer after pairing. The P4X DSI driver hands off the RGB565 buffers at DMA completion and publishes CPU writes with `tiku_cpu_dcache_clean`. The P4X desktop has three buffers: before a submission it pairs the buffer to show with the one on show, and `_queued` tells it when the panel has that buffer | `platform/tikuos/display.c` | Owner turn | Frame |
| Desktop drawing | The S31 PPA and RA8P1 D/AVE 2D fill large solid rectangles and copy same-scale 32-bit pixels. The S31, P4X and RA8P1 convert desktop rectangles to RGB565. On RA8P1 the display list flushes writeback before a completion interrupt. The desktop can reuse its source when conversion finishes. The display driver holds its scanout buffer until the frame is handed off. | `platform/tikuos/display.c`, `platform/tikuos/ra8p1_display.c` | Desktop worker requests a paint operation. The kernel process retires it. | Source and destination through completion |
| Video pictures | `tiku_p4_ppa_srm_async` enlarges an RGB565 picture into a scan-out buffer or into the desktop's surface and copies rectangles between scan-out buffers; `tiku_p4_jpeg_decode` decodes JPEG frames; `tiku_tier_arena_create_span` lends the pictures' memory from the external tier; `tiku_arena_create_raw` hands the H.264 decoder the HP SRAM that `p4x.ld` leaves below the image | `platform/tikuos/display.c`, `platform/tikuos/video_p4x.c` | The owner turn draws and lends; the player's job decodes; a worker pinned to the kernel's core converts H.264 pictures | Playing video |
| Touch reports | `tiku_touch_poll` on the I2C bus. The S31 uses a bus time budget. The EK-RA8P1 reads on a touch interrupt or when 15 ms has elapsed since the last read. | `platform/tikuos/input.c` | Owner turn | Report |
| The camera | `tiku_s31_camera_open`, `_stream`, `_latest`, `_capture`, `_poll`, `_close`: the SC101IOT on the DVP port, its pictures or a whole frame into a buffer from the desktop's heap, its end of frame waking the owner turn; `tiku_s31_psram_invalidate` before the desktop reads a picture | `platform/tikuos/camera.c`, the kernel call and published picture number | Owner turn | Camera window |
| JPEG encoding | `tiku_s31_jpeg_encode`, `_poll` on the S31's codec | `platform/tikuos/camera.c`, the kernel camera request | Owner turn | Photo |
| Runtime-loaded applications | The TikuOS ELF32 loader reads a stable byte snapshot, checks its ABI identity, places its segments and applies RV32 (`esp32-p4x`, `esp32-s31`) or ARM Thumb-2 (`ek-ra8p1`) relocations. The external-RAM tier supplies an arena and the CPU HAL publishes the instructions. | `platform/tikuos/app_module.c` supplies the desktop export table and `platform/tikuos/app_descriptor.c` checks the Stomme descriptor. | The kernel thread holds a file read lease during loading. Each window or callback using the image acquires its own module lease. | The file lease ends when load returns. Unload closes admission, and the last module lease releases the executable arena. |
| Desktop memory | Two PSRAM tier arenas, `tiku_tier_arena_create_span`: the frames before the panel opens, the stacks, stages and heap after | `surface_os_reserve_frames()`, `surface_os_reserve()` in `platform/tikuos/bindings.c` | Start | Until restart |
| The desktop thread | `tiku_thread_start`, `_wait`, `_wake_all`, `_exit` | `platform/tikuos/desktop_bindings.c` | Desktop thread | Until restart |
| Native device requests | The worker calls `tiku_thread_call` to submit frames, card and camera operations, change the touch map, dequeue input, and claim or finish a diagnostic hash. The surface process advances the hardware on its scheduler turns. | `surface_os_desktop_call()`, `desktop/runtime.c` | Kernel receives the request. The desktop or job worker waits for frames, media and calibration on the kernel wait queue. | The worker retains pixels and media buffers until completion. Camera buffers remain in the desktop heap while the sensor or codec uses them. |
| The owner turn | One process, `surface_process`, woken by a timer and by polls | `platform/tikuos/bindings.c` | Kernel | Until restart |
| Local program windows | Two bounded queues over the local message link. The desktop worker calls the kernel through `tiku_thread_call`. The BASIC job owns its input and a display list. Stomme decodes that list and routes window input back to the job. | `platform/tikuos/local_programs.c`, `desktop/local_session.c` | Kernel and desktop thread | Connection |
| Local process forms | The C process publishes its rows under `/gui/demo`. Tracker enumerates the live directory and opens its described panel. Row writes check the registered owner and the desktop's VFS capability in kernel context. | `desktop/board.c`, `platform/tikuos/local_form.c` | Kernel and desktop thread | Process instance |
| Monotonic time | `tiku_clock_usec` | `surface_os_time()` | Both | Since boot |
| Wall-clock time | `tiku_rtc_read`, through TikuOS's `compat/posix` `clock_gettime`, `gettimeofday` and `time` | Linked with `TIKU_POSIX_ENABLE := 1`, `desktop/firmware.mk` | Desktop thread | Durable |
| The clock's standing | `tiku_rtc_state`: unset, set this boot, or resumed after a restart | `surface_os_clock_state()`; the Deskbar's `tiku_shell_clock_state()`; file times are 0 while unset | Desktop thread | Boot |
| SD card files | TikuOS's POSIX media group and the mounted card service. The group enumerates one catalog epoch, opens versioned readers, reads by offset, publishes staged or streamed writes and checks object IDs on rename and delete. | `desktop/posix.c` calls `tiku_posix_media_*` through the native card request. `platform/tikuos/media_io.c` sets the client's rights and checks owner context. On the P4X the card is a FAT32 volume, read-only: TikuOS's FAT32 client (`compat/posix/tiku_posix_fat.c`) walks it on the asking worker in `desktop/runtime.c`, and `platform/tikuos/p4x_card.c` reads its sectors through `services/storage/tiku_sd_volume.h`. | Desktop and job workers, serviced on the kernel thread | Card |
| Background work | Stomme's jobs (`tiku_work.c`, `TIKU_WORK_WORKERS=1`) on one thread of TikuOS's `compat/posix` threads group: a kernel worker with a 384 KiB stack in the runtime's PSRAM span, taken from the desktop's heap | `desktop/desktop.mk`, `desktop/firmware.mk`; `surface_os_desktop_jobs_memory()` | Job thread | Until restart |
| The C library's heap | TikuOS's `compat/posix` heap group (`TIKU_POSIX_HEAP`): `_sbrk_r` over the part of the runtime's PSRAM arena the desktop gives, and the allocator's lock, a short interrupt-masked section; newlib's allocator runs inside it. The kernel keeps no heap. | `surface_os_desktop_heap_memory()`, `surface_os_desktop_heap_use()`; the post-link check refuses a heap hook from anywhere else | Desktop, job and kernel threads | Until restart |
| Mutexes, condition variables, the C library's locks | TikuOS's `compat/posix` threads group: `pthread_mutex_*`, `pthread_cond_*` and newlib's stream, environment and time-zone locks on kernel wait queues | Linked with the library; `desktop/posix.c` defines none; the status line's `locks=` shows their use | Desktop and job threads | Call |
| The kernel's namespace | A Tracker device at `/devices/<name>` (`/sys/device/name`): the manifest `/sys/vfs/manifest` for nodes, descriptors, capabilities and ids, `compat/posix`'s reads, its node writes under the authority `TIKU_VFS_CAP_SYS` and `TIKU_VFS_CAP_FS`, and the file store for `/data`'s files; changes from the backend's own reader of the VFS change ring, a descriptor on `/sys/vfs/events`, beside the console's | `desktop/board.c`, mounted through Stomme's `TIKU_SHELL_LOCAL_BOARD`; `surface_os_desktop_authority()`. Writes reach `/data`'s files, editable local form rows and five reviewed settings (device name, CPU frequency target, crypto mode, radio power, time); a secret is not read | Desktop and job threads | Call |
| Touch keyboard | The P4X exposes saved Bluetooth HID keyboard membership at `/sys/keyboard-paired`. The desktop reads this node when a text field takes focus and saves Hide in `/data/ts/touch-keys`. | `desktop/touch_keyboard.c` | Desktop thread | Preference and Bluetooth bonds survive restart |
| Touch magnifier | The desktop saves the magnifier choice in `/data/ts/touch` through TikuOS POSIX file operations. | `desktop/touch_preferences.c` | Desktop thread | Durable |
| System volume | The desktop saves the percentage and the mute in `/data/ts/volume` through TikuOS POSIX file operations. | `desktop/volume.c` | A job writes; read before the desktop starts | Durable |
| Touch calibration | File store record `tikusurface-cal-v1` in `/data` | `platform/tikuos/settings_io.c` | Owner turn | Durable |
| Desktop settings and session state | TikuOS's `compat/posix` store group over the file store: `TrackerSettings`, `tracker/types` and `devices/local.state` are `/data/ts/settings`, `ts/types` and `ts/session`, their temporaries the key with the same ending; written through 16 KiB stages from the runtime's arena and published by `fsync`, `close` and `rename`.  TikuPDF's recent places and bookmarks are `/data/ts/pdf-recent` and `pdf-marks`.  The start-up folders' extended attributes are `/data/ts/views`, written an hour after its last write and when the desktop quits | `desktop/posix.c` routes the paths and reads each file from a copy of its published content; `surface_os_desktop_store_memory()` | Desktop and job threads | Durable |
| The processor's name and clock | `/sys/device/mcu` and `/sys/cpu/freq`, the rate in force, through `compat/posix`'s reads | `tiku_sys_processor()` in `desktop/sys.c`, for the About box | Desktop thread | Call |
| Configured and online cores | `/sys/cpu/cores` and `/sys/cpu/online` through `compat/posix`'s reads | `sysconf()` in `desktop/posix.c` and `surface_about_system_release()` in `desktop/sys.c`, for the About box | Desktop thread | Call |
| The memory maps | `/sys/mem/sram_map` and `/sys/mem/nvm_map` through `compat/posix`'s reads; detected PSRAM size from the board driver, tier capacity and free bytes from `tiku_tier_span_stats`, and live heap bytes from newlib’s `mallinfo`. About reports the PSRAM capacity and adds unreserved tier space to unused desktop heap space | `tiku_sys_memory()` and `tiku_sys_memory_map()` in `desktop/sys.c`, for the About box; `surface_os_psram_extent()`, `surface_os_desktop_heap_live()` | Owner turn; desktop thread | Call |
| The microphones | TikuOS's microphone service: `/sys/audio/mic/enable` (capability `TIKU_VFS_CAP_HW`, which the desktop's authority carries when the image has the service) and `/dev/mic`, a character device of mono 16 kHz PCM16 read through `compat/posix`; the service's kernel process fills a four-second PSRAM ring from I2S0 and the board codec (ES8389 on the S31 Korvo, ES8311 on the P4X) | `desktop/recorder.c`; `surface_os_desktop_authority()` | Desktop thread reads; a job writes the WAV | Take |
| The speaker | TikuOS's speaker service: `/sys/audio/speaker/enable`, `rate`, `volume`, `master`, `state`, `buffered` and `played` (capability `TIKU_VFS_CAP_HW`), and `/dev/speaker`, a character device of mono PCM16 that takes a write whole or refuses it; the service plays its PSRAM ring, `TIKU_SPEAKER_RING_SAMPLES=262144` in this image, through I2S0 and the ES8311 | `desktop/speaker.c` has one owner at a time: the system sounds, or the program that plays a recording, a song or a station, each at its `volume`; `desktop/volume.c` sets `master`, the system's | Desktop thread writes; a job decodes | Sound |
| A radio station | `tiku_kits_net_tcp_connect`, `_send`, `_read`, `_abort` and `_periodic` on one connection, and `tiku_kits_net_dns_resolve` and `_poll` on the resolver it shares with the web requests: each waits while the other's query is under way | `platform/tikuos/lookup.c` asks the resolver for both; `platform/tikuos/radio_link.c`, the process `radio`, runs `desktop/radio_stream.c` on a received segment and on a 50 ms timer | Kernel writes the stream's ring and a job reads it, under `tiku_atomic_enter` | Station |
| Random devices | TikuOS VFS character devices `/dev/random` and `/dev/urandom`, using the S31 entropy driver | `desktop/posix.c` routes each open to the POSIX read group | Desktop and job threads | One sample per read |
| File digest | TikuKits streaming SHA-256 | `platform/tikuos/desktop_hash.c` reads the file in 1 KiB chunks | Desktop worker | Open file |
| Profiler | `tiku_thread_sample()` reads a ready worker's saved registers and finds candidate code addresses within its stack | `surface_os_desktop_sample()` | Owner turn | One sample |
| Console output | `tiku_console_write` | `surface_os_desktop_print()` | Owner turn | Line |
| Diagnostics | VFS nodes under `/surface` | `platform/tikuos/diagnostics.c` | Owner turn | Until restart |

## Carried by the product

| Facility | Product code | Why it is here | Kernel provider to use |
| --- | --- | --- | --- |
| Files, directories, descriptors | A tree in the desktop's heap, `desktop/posix.c`, under one lock that a card request gives back while it waits; `/home` and `/Card` are card objects in it | Stomme and newlib call POSIX. Synthetic nodes report `ENOTSUP` for volume capacity. The mounted card and its home alias report storage space from MFS. The tree's own folders are lost at restart | The VFS, `/data` and the media store, through a POSIX library in TikuOS |
| Per-file view state | Extended attributes on the tree's nodes, `desktop/posix.c`, for Stomme built with `TIKU_STATE_XATTR`; those of `/home`, its `Desktop` and `Documents` and the Tracker desktop are kept in `/data/ts/views`, and a card Trash's original paths in its `.origins` object | The file store and the media volume have no attributes; the other attributes are lost at restart | Attributes in the file store |
| Change notices | TikuOS's POSIX media group keeps the directory change ring and each reader's cursor. The desktop supplies the directory inode for a local change and the root inode when another card client's catalog changes. | Tracker maps the same volume into its home and card trees. On refresh it merges a complete listing and preserves open writers. | Kernel VFS nodes publish through the VFS change ring. Desktop directory inodes use the media change ring. |
| Card namespace | The desktop maps `/Card` and `/home`, owns open descriptors and their staged bytes, chooses temporary stream names and manages Trash metadata and folder placeholders. | These names and open handles belong to the desktop session. | The POSIX media group supplies the underlying file, directory and change-cursor operations. |

## Local programs and the shell

The native desktop opens registered program windows through Stomme's packet
session. The numbered BASIC counter owns its window. The C form publishes
its controls under `/gui/demo`. Terminal runs Stomme's grid, VT100 parser
and menus in the desktop worker. Its own window session carries keyboard
and menu events even when the board has no program-window service. A kernel process owns the shell capture and
restores the previous console on close or process exit. The capture takes
the intersection of the desktop and UART capabilities. On the installed P4X desktop, USB and Terminal share the
shell started at boot. Terminal displays the current prompt on opening and
wakes the shell when keyboard input arrives. Closing the window returns the
console to USB. The RAM qualification image starts a shell for each capture.

The optional Terminal SDK exports stream open, read, write and close. A
separately built Stomme Terminal uses those operations to reach the same shell
capture. A package contains its parser, scrollback, menus and window code.
[Package build](../build/README.md#detached-terminal)

With application processes enabled, the POSIX adapter records the worker that
opened each file descriptor and directory. A loaded app's `fopen` and
`fdopen` streams are tracked until `fclose`. The application worker closes
remaining streams, descriptors and directories before its private heap and
stack return to the kernel. The same cleanup runs when startup fails.

The P4X kernel registers TikuSurface at boot. In `ps`, the three `(img)`
columns report linked bytes by component. SRAM and PSRAM give their resident
sizes, including code, constants and static data. Flash gives the initialized
payload stored for those same components. Zero-initialized data occupies RAM.
The flash figure excludes the boot image wrapper, documents and bonds.
`Shared/other` includes common code, section padding and linked components
without a registered PID. Its bytes and the PID rows sum to `Image total` in
each column. The boot stack is a separate reservation outside the ELF sections.

`PSRAM(res)` gives the capacity of the process's registered PSRAM arenas.
A dash marks an unreported quantity. `Wakes` counts calls to the event
process since it started, modulo 65,536. `read /proc/<pid>/resources` also
lists the individual arenas and the worker's stack capacity, context switches
and cumulative CPU cycles. The desktop worker stack occupies part of the
runtime arena. Tracker and the built-in application views share that worker.
A program with its own registered TikuOS process has its own PID.

The connected profile selects DNS, SNTP and the kernel's `ntp` command.
Tracker reads the board manifest and exposes the Wi-Fi controls it lists.
Scan, disconnect and staged profile SSID, authentication and connect go
through the compatibility library and the kernel capability check.
Credential values remain hidden. The local profile omits the radio nodes.

The default desktop starts its linked applications through Deskbar. The P4X
package profile loads trusted application modules with the TikuOS ELF reader,
reserves their images through the PSRAM tier, and holds a module lease until
the workspace releases the application. TFS stores the manifest, executable
and resources as one file. The USB installer publishes a verified replacement
with TFS rename. The S31 card package adapter uses the POSIX media client
to scan a directory at one epoch, hold a file version for reads, and rename
or unlink an expected object ID. After a publication or removal through the
desktop’s own card client, the catalog calls `surface_desktop_card_published()`.
The POSIX namespace refreshes its directory listings and publishes a root change
to its readers. The P4X package profile runs graphical descriptors on the desktop worker.
The application-process profile gives each loaded descriptor its own worker.
`execvp` and `fork` return `ENOSYS`.

The P4X desktop built with `SURFACE_APP_JOBS=1` supplies the versioned
`tiku_app_basic_v1` service to Editor. Submit, output, status and close
run on the kernel thread through `tiku_thread_call` and the existing
owned BASIC job API. A positive job token remains valid until close.
The SDK header installs with `make sdk-basic-job SDK_INCLUDE=/path/to/include`.
The Korvo Editor package profile links the same BASIC job provider.

On the P4X flash image, TikuOS starts the shell at boot. USB and the
graphical Terminal share its command line. Terminal displays the current
prompt on opening and releases its console capture on close. The desktop
registers its event process and associates the desktop worker and the
runtime and scanout PSRAM arenas with its PID.

## Checks

The native image's post-link step refuses a system call taken from libnosys,
and a heap hook or allocator lock taken from anywhere but TikuOS's
`compat/posix` (`tools/libc_stubs.py`); without the library, `clock_gettime` would come from
libnosys and fail the link. `tests/test_posix_layer.c` builds `desktop/posix.c`
on the host under the address and undefined-behaviour sanitizers, and
`tests/test_posix_threads.c` calls it from several threads against a card
whose requests the test holds open, under the thread sanitizer and under the
address sanitizer.

## Installed application workers on P4X, Korvo and EK-RA8P1

The package-enabled process profile assigns a kernel process and a scheduled worker to each of two installed applications. Each worker communicates with the desktop through its own Stomme window session. The desktop copies submitted pixels before returning to the producer. The kernel owns the worker stack and its external-RAM heap arena. The package catalog holds the loaded image across worker exit and window retirement. The manifest's optional decimal `heap_bytes` selects an arena of at least 4096 bytes. An omitted value selects 1 MiB.

The kernel publishes loaded code, writable data including zero-filled storage, stored package bytes and heap block usage through the process resource provider. Task Manager and the shell read that provider. After the desktop requests session shutdown, `ps`, `/proc/<pid>/state` and Task Manager report a retained worker as `stopping`. Its stack, heap and executable remain reserved until it returns. Heap use counts live blocks in the application's private arena (`compat/posix/tiku_posix_app_heap.c`, backed by TLSF on ESP32 and a boundary-tag coalescing allocator on EK-RA8P1). C library and resident service allocations from the shared heap are outside that count.

On EK-RA8P1 with `SURFACE_PACKAGES=1`, `platform/tikuos/ra8p1_packages_store.c` mounts a 4 MiB power-cut-safe TFS package volume in the first 4 MiB of external OSPI NOR (`0x90000000`–`0x903FDFFF`, with two recovery sectors at `0x903FE000` and `0x903FF000`), leaving `/data` (`0x90400000`–`0x93BFE000`) untouched. The board accepts package installs, listings and removals over console channel `0xf7` (`platform/tikuos/p4x_packages.c`). Loaded ARM Thumb-2 modules execute from SDRAM arenas; `arch/ra8p1/tiku_thread_arch.c` switches newlib's `_impure_ptr` to each worker slot on PendSV and reclaims it on worker exit before freeing the slot's stack and private heap.

On the Korvo, the compact Tracker profile returns 608 KiB to the kernel PSRAM tier. The S31 process qualification profile uses TikuSurface's window-session adapter, TikuOS process registration, scheduled workers, local message queues and per-worker heaps. The card catalog owns the installed package bytes and holds an executable slot until its window session retires. The shell and the optional Task Manager use the kernel process resource provider for application code, writable data, stored package size, private heap use and worker stack size. The S31 qualification image has no linked footprint table for resident processes. Task Manager shows their linked memory as unreported. Worker exit reclaims the slot’s newlib state on the kernel thread before releasing its heap and stack.

The compact S31 Editor profile keeps up to 16,384 sampled pixels per closing or minimizing window. Stomme draws from this snapshot during the animation and releases it when the animation ends. The four animation slots together can retain up to 256 KiB of pixels in the desktop heap. The compact Editor profile also limits the window drawing cache and the retained folder rows to 256 KiB each. The Editor process profile leaves another 960 KiB outside the desktop runtime reservation for kernel allocations. Each installed package declares its own private heap size. The Editor surface and document allocator use the worker heap. The process profile routes the Editor kit’s regex allocations to the calling worker’s heap. The process also owns BASIC jobs submitted through the package SDK. The kernel stops an abandoned job before reusing the worker slot. BASIC retains its interpreter workspace across jobs.
