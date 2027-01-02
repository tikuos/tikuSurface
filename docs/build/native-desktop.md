# Native desktop build

`SURFACE_NATIVE_DESKTOP=1` puts TikuDesktop's desktop, Deskbar and Tracker,
from Stomme's `packages/shell`, in the S31 application slot. `desktop/desktop.mk`
compiles the shell package and the kits it uses against `desktop/`, the TikuOS
side of the desktop. `desktop/firmware.mk` links them with the panel, touch and
settings bindings of the LCD runtime. Both native profiles link the SHA-256
implementation from the firmware checkout at `tikukits/crypto/sha256/`.

From the matching TikuOS root, with TikuSurface at `tikuSurface/`:

```sh
make MCU=esp32s31 BOARD=esp32s31_korvo1 \
    TIKU_APPLICATION_MANIFEST=tikuSurface/product/tikuos.mk \
    SURFACE_NATIVE_DESKTOP=1 S31_SURFACE_LCD=1 S31_CPU_MHZ=320 \
    DESKTOP_ASSETS=/path/to/TikuDesktop \
    ESP_PYTHON=/path/to/venv/bin/python
```

This is TikuOS's standard build with the desktop as its application
manifest. It writes `main.bin` and the TikuOS layout's `partition-table.bin`
under `build/esp32s31/main/<board>/`. Its image answers `cat /surface/build`
with the record of its inputs: the board key, the profile (`desktop` for the
defaults), the input ID and the Stomme revision. The image has no package SDK
and no assets file, and the record's `sdk_abi` and `assets` fields read
`none`. With `s31-candidate` as its goal the command builds the image and
writes `candidate.json` beside it, with the digests of `main.bin`,
`partition-table.bin`, `main.elf` and `main.map` and the regions
`tikusurface-size` measures.

TikuOS finds the RISC-V compiler on `PATH`, or under `TOOLCHAIN_PREFIX` when
that is set, and `ESP_PYTHON` names an interpreter with esptool 5.6 or later.
`CANDIDATE_PARENT=/path/to/candidate.json` records the regions of a parent
candidate for the board.

The build refuses to start without `S31_SURFACE_LCD=1` and `S31_CPU_MHZ` of
160 or 320. At 320 MHz a tap takes a median 136 ms idle and 158 ms while a
card copy runs (160 ms and 286 ms at 160 MHz).
After the link, `tools/desktop_placement.py` checks where the desktop's code
and statics landed, and `tools/libc_stubs.py` reads the link map for system
calls taken from libnosys, whose definitions set `errno` to `ENOSYS`; a call
the desktop needs that no object defines links without an error and fails
when it runs. Kept libnosys calls other than `_execve`, `_fork`, `_kill` and
`_wait` fail the build, and the image is deleted.
`DESKTOP_ASSETS` names the TikuDesktop checkout that supplies the desktop's
strings, sounds and icons. `DESKTOP_FOUNDATION` names the Stomme checkout and
defaults to the pinned `foundation/`.

On the Korvo, `SURFACE_S31_COMPACT_TRACKER=1` sizes folder-navigation text
to the entries in each open menu and returns 608 KiB of the desktop stack
reservation to the kernel PSRAM tier. The desktop heap keeps its configured
capacity. Tracker releases the entry text when the menu closes.

## Graphics acceleration

Stomme passes clipped rectangle fills and same-scale image copies to the native
renderer. On the desktop thread, rectangles of at least 16,384 pixels with a
suitable row stride can use the S31 Pixel Processing Accelerator. The CPU paints
the end strips outside whole cache lines and handles small operations and
hardware refusals. The worker can draw into the surface again after the kernel
has retired the job. The `paint` field in the desktop status line counts
completed hardware fills, copies and accepted jobs that failed.

Build with `SURFACE_PPA_PAINT=0` to measure software drawing with the same
hardware conversion to the LCD’s RGB565 format. `SURFACE_PPA=0` disables both
hardware drawing and conversion.

## Runtime

Start reserves the RGB565 frame buffers in the PSRAM tier, three on the P4X
and two on the other boards, and opens the panel
on the first two; the S31's display driver then returns its own 768,000-byte
scan-out buffer. Start reserves the rest after that, in the room the driver left: the
desktop thread's 2.75 MiB stack, the job thread's 384 KiB stack, the settings
files' stages and the C library's heap, 9,275,392 bytes. It mounts the SD
card without writing, opens touch, and
starts the desktop on a TikuOS thread. Each owner turn turns touch
reports into pointer events, presents a frame the desktop handed over and
advances the desktop's card request. The shell's zero-initialized statics sit
in a 640 KiB section at the top of PSRAM; the firmware's PSRAM tier ends below it.

The About box draws the panel's SRAM, PSRAM and flash as bars, each with its
areas and what is in use, from `tiku_sys_memory_map()` in `desktop/sys.c`:
the kernel's `/sys/mem/sram_map` and `/sys/mem/nvm_map`, and PSRAM in address
order, the file store's shadow below the kernel's tier, the tier's free bytes,
the drivers' buffers in it (the card's bitmap), the two stacks with their
deepest use, the stages, the heap with the bytes its allocator has handed out
and the runtime's frames, then the shell's statics. Its free memory is the
heap less those bytes. The desktop draws the box on its own surface through
the box's painter (`open_drawn` in Stomme's application services), so the box
keeps no pixels: it takes about 46 KB of the heap while it is open.

## Clock

The desktop's clock calls, `clock_gettime`, `gettimeofday` and `time`, come
from TikuOS's `compat/posix` library, which `desktop/firmware.mk` selects
with `TIKU_POSIX_ENABLE := 1`; real time is the kernel's wall clock. Until
the clock is set, by `write /sys/time` or the network time command, the
Deskbar shows dashes for the time and files made then have no date. After
a restart the clock goes on from the time last set: the Deskbar shows that
time dimmed, with a question mark, until the clock is set again.

## Files

The desktop's files live in a tree in its heap, built again at each start,
with its settings in the store and the `/proc` files the volume kit reads.
With an SD card in the board, `/home` is the card's `home` folder: `Desktop`,
`Documents`, the Trash and each file saved there are card objects, made the
first time the desktop starts with that card, while `.config` and `.local`
stay in the tree. `/Card` shows the rest of the card's media volume through
the queued media bridge. A card file opened to write holds its bytes in its
node and is published whole at `fsync()` or `close()`, one atomic replacement
of at most 64 KiB. A larger file is written front to back: its bytes stream
into a hidden object at the card's root in 64 KiB pieces, `fsync()` commits
them there, and at `close()` the object takes the file's name in one store
transaction, so the old version stays whole until then; while it streams,
a read of the file returns `EBUSY`. A hidden object left by a cut is removed
before the next large write. Renames, deletes
and folders reach the card. A folder keeps a hidden empty `.folder` object,
so it stays after a restart when empty, and renaming one renames each object
under it, putting them back in turn when one is refused. A card Trash keeps
its items' original paths in a hidden `.origins` object, so Restore works
after a restart. A move between the card and the tree's own folders returns
`EXDEV`, and Tracker copies instead. After another client changes the card,
such as the shell's `media` command or a computer transfer, a file is found
again by name before it is next opened, renamed or deleted: one that is gone
returns `ENOENT` and leaves its folder, and one replaced refuses its first
rename or delete with `ESTALE`. A folder shows a file another client added
after the next start. On the S31 without a card, `Desktop` and
`Documents` hold a read-only notice. The P4X uses its onboard TikuOS
file store for `Documents`. `/Board` is the kernel's namespace, `/sys`, `/dev`, `/data`
and the rest, read through TikuOS's `compat/posix` (`desktop/firmware.mk`
selects it and leaves the library's own file hooks out); a change under it
returns `EROFS`. Tracker lists it as a volume in the root window.
`/dev/urandom` and `/dev/random` read the S31's health-checked random source
through TikuOS character devices. A read returns up to 64 bytes or `EIO` on a source fault. Tracker starts with image thumbnails off.

The P4X reads a FAT32 card written on a computer. `/Card` shows the first
FAT32 volume of the card in the slot and takes no changes: each one returns
`EROFS`. `/home` stays in the tree. `/Card` is there without a card too, as
an empty folder, and follows a card put in or taken out within about 3
seconds; a file open on a card taken out returns an error at its next read
past the bytes already kept. FAT32 files are smaller than 4 GiB, and a path on
the card has up to 191 bytes. Cards sold as SDXC (64 GB and more) hold exFAT
and need a new FAT32 volume. The radio and the card share the chip's SD
controller, one transfer at a time. `SURFACE_P4X_CARD=0` builds the image
without the card.

## Applications

Open **Demos → Orbit** in the Deskbar to watch three satellites and measure
desktop FPS. Orbit divides successful desktop presentations by elapsed time
and updates the reading about once a second. Minimizing the window pauses
the animation. Restoring it starts a fresh measurement.

`desktop/builtins.c` lists the applications linked into the desktop, which
open their windows in its own workspace: Camera, in the Deskbar's Graphics &
Design group, and Sound Recorder, in its Audio group; the icons `camera` and
`sound_recorder` come from the `DESKTOP_ASSETS` checkout. Camera opened
alone shows the board's camera; handed a PNG, JPEG or BMP file, from Tracker
through the launcher's host for built-in applications, it shows the file in
TikuImage's viewer from Stomme's `packages/apps/apps/image`.

Camera's window (`desktop/camera.c`) asks the owner turn, through the
bridge's camera request served by `platform/tikuos/camera.c`, to start the
S31's DVP camera streaming: 10.4 pictures a second, each every other line of
a 1280 by 720 UYVY frame, into the two halves of a 1,843,200-byte buffer
from the heap. The owner turn drops the cache's copy of each new picture's
half and publishes its number and half on the bridge, waking the desktop.
Each desktop turn the window compares the number with the one it last drew
and, when it changed, asks for its picture rectangle alone to be drawn
again (`tiku_trk_builtin_damage()`). The window is opaque, so that frame
draws nothing under it; the window converts the picture on the processor,
one pair of pixels to one pixel, its two lumas averaged, into a 640 by 360
rectangle, or 320 by 180 and smaller in a smaller window. On the panel the
conversion takes 44 ms and Camera shows about 8 pictures a second; it needs
PSRAM at 200 MHz, at 80 MHz scanout underruns.

Take photo captures one whole frame in the stream's buffer, encodes it with
the S31's JPEG encoder at quality 80 into a 512 KiB buffer, about 60 KB for a
room scene, and starts the stream again while a job saves the photo as
`~/Pictures/photo-YYYYMMDD-HHMMSS.jpg` on the card, numbered when the second
is taken; the view says so meanwhile. Photos shows the last one saved in
the viewer. The photo's buffer comes from the heap while it is encoded and
saved; closing the window stops the stream and the sensor once the running
request ends and frees the frame then.

Sound Recorder (`desktop/recorder.c`) records the board's microphones
through the kernel's microphone service (`services/audio/AGENTS.md` in
TikuOS). Record writes `1` to `/sys/audio/mic/enable`, under the desktop's
`TIKU_VFS_CAP_HW` authority, and opens `/dev/mic`; each desktop turn it
reads what waits, up to 16 reads of 4,096 samples, into a take held in the
heap a second to a 32,000-byte chunk, and draws the last four seconds as a
waveform in the scope with a level meter beside the elapsed time. Stop
writes `0` and hands the take to a job, which writes it as a mono 16 kHz
PCM16 WAV named `recording-YYYYMMDD-HHMMSS.wav` in `~/Recordings` on the
card. The take ends when the heap has no room for the next second, when the
microphone fails, or when the window closes, and is saved in each case.
Samples the microphone's four-second ring dropped while the desktop did not
read, such as during a screen capture over the UART, are reported with the
saved take.
The list shows the WAV files in `~/Recordings`, newest first; a tapped one's
waveform fills the scope. The microphone's gain is 30 dB unless
`/sys/audio/mic/gain` is set. `S31_MIC=1`, set in `desktop/firmware.mk`,
builds the service and its nodes into the S31 image. The P4X RAM desktop
selects the ES8311 with `P4X_MIC=1`. Its `~/Recordings` directory lives in
RAM and holds the WAV files until reset.

Music (`desktop/music.c`) and Radio (`desktop/radio.c`) play through the
P4X's speaker; `SURFACE_MUSIC=0` leaves them and the volume in the Deskbar out. Music lists the MP3, Ogg
Vorbis, Opus, FLAC and WAV files of `/Card/Music` and `~/Music` and of the
folders in them, up to 500, by the titles and artists the files name. A tap
plays a song and the ones after it follow; Shuffle plays each song once
before any comes again. The space bar plays and pauses, the arrow keys move
ten seconds, `n` and `p` change the song, and `+` and `-` the volume, which
is kept in `~/Music/.player`. Both programs keep four seconds of decoded sound
in the speaker, which plays on while the desktop or the store is busy.

Radio plays stations that send MP3, Ogg Vorbis or Opus over plain HTTP.
It comes with those of `desktop/radio_stations.h`, in four groups: Singapore,
Sweden, India and World. The program keeps the stations the user adds in
`~/Music/Stations.txt`, a station on each line: the address, a space and the
name. They form a group of their own, Yours. The strip above the list changes
the group. Settings, Widgets, Radio switches the four groups on and off; a
station that plays goes on when its group is switched off. The title a station
sends is shown when its sound is heard. The volume, the last station and the
groups that are off are kept in `~/Music/.radio`, which is written once they
have rested for a second. These two files and Music's are records of TikuOS's
file store and stay after a restart; the rest of `~/Music` is in memory. AAC
stations and addresses that begin with `https://` are refused with the
reason. A connection that ends is made again, up to six times in a row with
growing pauses, while the 256 KiB of sound already received play on.
A server sends at most one TCP receive buffer per round trip. The P4X image
has 32 KiB for each connection, which carries 320 kbit/s over round trips of
up to 0.8 seconds.

The Radio widget (`desktop/radio_widget.c`) plays the same stations in Widgets
mode, with buttons for the station before, Play and the next, and the volume.
The stations before and after are those of the same group. Its list button, or
a tap on the station, shows the stations of that group, and a tap on the
group's name shows the groups. The widget and the program's window show and
use one radio (`desktop/radio_tuner.c`). It plays on in the other mode. What
was started in one of the two ends when that one closes, and goes on when the
other does. Under `/surface/widgets/radio`, `open`, `playing`, `station`,
`volume` and `countries` are read and written, and `title` and `status` are
read. `station` takes a name or the number of a station, counted over all
groups. `countries` reads as `Singapore=1 Sweden=1 India=1 World=1` and takes
one of them, such as `India=0`.

The loudspeaker in the Deskbar's tray shows the system volume and opens its
panel (`desktop/volume.c`): a track from 0 to 100 percent and a button that
mutes. It scales what each program and the system sounds play at their own
volume, through `/sys/audio/speaker/master`, and follows that node when the
shell writes it. A press outside the panel or Escape closes it; the arrow keys
move the volume by five and `m` mutes. The volume and the mute are kept in
`/data/ts/volume`, a second after the last change.

The speaker plays one program at a time, and the system sounds are silent
meanwhile. Music pauses when Radio begins, Radio ends when Music
begins, and Sound Recorder says that the speaker is in use.
`desktop/audio_player.c` reads and decodes on a job thread, mixes the channels
into one and keeps the four seconds in the speaker's ring.
`desktop/radio_stream.c` follows a station's redirects, chunks and titles in
steps that do not wait; the kernel process `radio`
(`platform/tikuos/radio_link.c`) runs them. The decoders are in
`third_party/audio`, and libopus in TikuOS.

TikuPDF (`desktop/pdf.c`) is Stomme's PDF reader
(`foundation/packages/apps/apps/pdf`) on the P4X; `SURFACE_PDF=0` leaves it
out. It opens from the Applications menu, where **File → Open...** asks for a
file, or from a PDF in the file manager. A finger's drag moves the page, and
a drag that begins after a finger has rested for half a second selects text.
The view shows the outline or the pages in a side column, finds words, turns
and zooms the pages, and opens a document again on the page where it was
left. The last 16 places are kept in `/data/ts/pdf-recent` and the bookmarks
in `/data/ts/pdf-marks`.

A worker opens the document and draws its pages, so the desktop answers
meanwhile. A file longer than 256 KiB stays on the card and is read a part at
a time, and a picture is decoded only for the rows and columns drawn. A page
is drawn in bands of at most 131,072 pixels; the bands kept, packed, take at
most 2.5 MiB. `desktop/pdf.mk` holds these limits. When a page needs memory
that the desktop's heap does not have, the reader gives back every band that
is not in view and the copies the desktop keeps of windows, and draws again;
while the heap has no block for a band, it halves the bands, to 16,384 pixels
at the least. If that is not enough either, the status line says that the
page could not be drawn, or names the page that misses a picture or a font,
and **View → Retry Failed Pages** draws it again. The desktop keeps a copy of
a window only while a block of 1 MiB is free after it.

A document that embeds no fonts is drawn with the faces of `assets/fonts`,
which cover Latin, Greek and Cyrillic; text in other scripts shows only when
the document embeds its font. A picture's packed bytes are read whole, a
progressive JPEG is held unpacked while it is drawn, and a digital signature
is checked over the whole file; when one of these does not fit, the reader
says so.

Video (`desktop/video.c`) plays MP4, MOV and AVI files on the P4X, from an
SD card or from `~/Videos`. Fetch
Espressif's H.264 decoder library with `sh platform/tikuos/h264/fetch.sh` and
build with `SURFACE_VIDEO=1`. The window lists `/Card/Videos` and `~/Videos`
with a picture, the length and the size of each file, and plays one with Play, Loop, a track to
drag and a view as large as the screen allows. It keeps where a video was left
in `~/Videos/.places`. It plays JPEG video in all three kinds of file and
H.264 constrained baseline in MP4 and MOV; a file it cannot play shows the
reason in its place. There is no sound.

The player (`desktop/video_player.c`) reads and decodes on a job thread into a
ring of four RGB565 pictures. The PPA puts the one that is due into the
scan-out buffers, enlarged in steps of a sixteenth. The window fills the
picture's place in the desktop's frame with one colour,
`SURFACE_PLANE_KEY`, and each later picture goes to the panel without a
desktop frame. While the window moves, changes size, or lies under another
window or its shadow, it draws the picture into its own frames, and the
buffers take the picture again when the window has stood uncovered for
300 ms. A pixel of that colour drawn above the picture shows the video, and
a reader of the desktop's frame finds the colour in the picture's place.
The pictures lie in external memory outside the
desktop's heap and are given back when the video closes. JPEG frames go
through the chip's codec. H.264 is decoded in software: the decoder's code
and tables, the colour conversion and a pool for the memory the decoder asks
to have inside the chip take the 128 KiB of HP SRAM below the image, and a
thread on the kernel's core turns each picture into RGB565 with the vector
unit while the next is decoded. A JPEG video of 640 by 360 pixels and 24
frames a second shows about 24 a second. An H.264 one shows about 18, and
one of 848 by 480 about 11: decoding takes longer than the frame's time, so
pictures are passed over and the video keeps its speed.

The viewer's window fills the screen below the bar, and it decodes each
picture no larger than its view, after letting the one shown go: a baseline
JPEG of one scan is converted a row of MCUs at a time, its planes reduced to
a half, quarter or eighth of each block by the means of the samples they
cover, so a 1640 by 1232 photo needs the file's bytes, its 427 by 321
pixels and a few kilobytes of planes. A PNG or BMP is decoded whole first. The view is
painted a row at a time with no cache. On the panel at 320 MHz the 176 KiB
`camera-1640x1232.jpg` on the card takes 2.1 s to read and 2.0 s to decode.
The Open button is unavailable; pictures are opened from Tracker.

## Limits

`DESKTOP_LIMITS` in `desktop/desktop.mk` sizes the shell for the panel's PSRAM:
256 entries per folder view, a 256 KiB largest state file, 128 native settings
entries and resource providers, one remote session, 32 notices per batch, menus
four levels deep, and 1 MiB each for window content caches and kept folder
pixels. Settings files are polled for outside edits every 5 s.
`SURFACE_HEAP_PROFILE=1` records the desktop's heap blocks by call site.

## Touch

With `SURFACE_TOUCH_MODE=1`, the default, a finger gets a mark under it as
soon as the first report arrives: the runtime draws it into the buffer on show
between submissions and writes those rows back to PSRAM, and each frame
presented while the finger stays carries it. The pointer stays where the press
landed until the finger travels 10 pixels, and a press within 24 pixels of a
tap and 400 ms after it lands on that tap, so the desktop sees a double click
(`desktop/gesture.h`). `SURFACE_TOUCH_MODE=0` posts the raw contacts.

In touch mode, open **Deskbar → Settings → Touch**. **Magnify small controls**
enlarges menus and small targets under the finger. It starts enabled and the
desktop saves the choice in `/data/ts/touch`. **Calibrate touchscreen** opens
the same nine-target page as **Calibrate Touch** in the Tiku menu. Tap each
target, then tap **Keep** to save the alignment. The page reaches the touch map through
`tiku_shell_touch_fit()`, `tiku_shell_touch_keep()` and
`tiku_shell_touch_revert()` in `desktop/runtime.c`: a fit corrects the map in
force from the edges the page measured and stores nothing, keep writes the
calibration record, and revert reads it back.

## Diagnostics

`/surface/control` accepts these commands from the owner context:

| command | effect |
|---|---|
| `capture` | print the panel's front buffer on the console as run-length rows |
| `capture=hold` `capture=row:N` `capture=off` | hold the panel's front buffer for `/surface/capture` with new frames waiting, make row `N` the first of its next page, or release it; `capture=hold` reads `EBUSY` while a frame, a capture or a sample dump is in progress |
| `report` | the desktop prints frame statistics, mounts and its trail |
| `hash=PATH` | the desktop prints the size and SHA-256 of a file in its tree |
| `samples` | print the last 4096 program counters of the desktop thread |
| `stacks` | take and print 1024 stack samples of the desktop thread |
| `heap` | print the heap profile of a `SURFACE_HEAP_PROFILE=1` build |
| `down=X,Y` `move=X,Y` `up=X,Y` `tap=X,Y` `dtap=X,Y` | queue pointer events as touch posts them |
| `drag=X0,Y0,X1,Y1` | queue a press, eight moves along the line and a release |
| `replay=X0,Y0,X1,Y1,STEPS,PERIOD_MS` | queue `STEPS` moves along the line, one each `PERIOD_MS` milliseconds on the kernel's turns: up to 120 moves, up to 1000 ms apart; `EBUSY` while a replay is in progress |
| `pinch=X,Y,FROM,TO,STEPS,PERIOD_MS` | press two fingers on one row, with `X,Y` in the middle, move them from `FROM` to `TO` pixels apart in `STEPS`, and lift them; `EINVAL` while a finger is down, the rest as for `replay=` |
| `trace=arm` `trace=off` | record replayed moves for `/surface/trace`, or stop; `trace=arm` empties the record and reads `EBUSY` while a replay is in progress |
| `finger=X,Y` `lift` | place a finger at a panel point, or lift it, through the touch path: mark, slop and tap landing |
| `target=X,Y` | show the touch mark alone at a panel point, as a point to aim a finger at; a finger moves it and its lift removes it |

`/surface/input_timing` reads the last press that a frame followed, with times
in microseconds:

| field | value |
|---|---|
| `input_frame` | the count of completed frames at the frame that followed the press |
| `input_us` | from the post of the press to that frame's completion: the sum of the three stages below |
| `queue_us` | from the post until the desktop took the press |
| `submit_us` | from there to the frame's submission: dispatch, drawing and the wait for a presentation in flight |
| `present_us` | from the submission to the completion |
| `pixels` | the pixels converted for the frame |

`/surface/trace` reads the record of replayed moves. Its first line is
`schema=1 armed=A replay=R count=N overflow=O dropped_moves=D waiting=W`:
whether moves are being recorded, whether a replay is in progress, the records
in use, the moves posted with all 120 records in use, the recorded moves the
desktop did not take, and the moves taken that no frame has followed yet. The
desktop does not take a move when a later one is queued behind it or the event
queue is full. One line `T NUMBER X Y DUE POSTED COMPLETED PIXELS` follows per
record: the move's number in its replay from 1, its point, the time it was due,
the time it was posted, the completion of the first frame the desktop drew
after taking it, and that frame's converted pixels. The times count
microseconds from `trace=arm`; `COMPLETED` and `PIXELS` read 0 for a move no
frame has followed.

`/surface/capture` reads a held front buffer in pages. Its first line is
`schema=1 held=H width=W height=N front=F row=R`: whether a capture is held,
the panel's size, the buffer on the panel and the first row of this page. One
line `F<row> ` and its runs follows for each whole row that fits the read; a
run is two hexadecimal digits of length, 1 to 255 pixels, and four of RGB565.
The next read continues after the last row of this one, and a page that
starts at row `N`, the height, has no rows. The desktop draws no new frame on
the panel while a capture is held. A hold ends at `capture=off`, and by itself
5 s after its last page was read. On the image the installer writes, which
keeps the console for the shell, this node is the way to read the panel:
`capture`, `report`, `hash=PATH`, `samples`, `stacks` and `heap` print nothing
there.

## ESP32-P4X desktop archive

The P4X board selection builds the shared desktop, Deskbar, Tracker,
mouse motion and presentation code for a 1024 by 600 surface. The host
test covers the final row and column, source stride and calibration data.
Open **TikuOS → Documents → Editor** for a blank document, or double-click
a text file in Tracker. The P4X links Editor from `packages/apps/editor` with Stomme's
editor kit. Its Save panel opens in `/home/Documents`. This folder holds
individual files of up to 16 KiB and takes names of up to 59 bytes.
For a numbered BASIC program, save with a `.bas` extension and choose
**View → Run** or press Ctrl+R. The TikuOS interpreter accepts up to
8192 bytes of source and sends output to the Editor's lower pane.

Build the archive from the matching TikuOS root. The build reads
`applications/board/gui/tiku_draw_program.h` from the Tracker checkout
under TikuOS. Set `DESKTOP_ASSETS` to the separate TikuDesktop checkout.
The RAM and flash images also use the board fixture in
`TikuBench/tests/esp32p4/test_p4x_panel.c` and SHA-256 from `tikukits/`.

```sh
make -f tikuSurface/desktop/desktop.mk DESKTOP_BOARD=esp32_p4x_function_ev_board \
    DESKTOP_ASSETS=/path/to/TikuDesktop DESKTOP_FOUNDATION=/path/to/Stomme \
    CROSS_COMPILE=riscv32-esp-elf- desktop-archive
```

The archive lands in `build/desktop-p4x/libsurface_desktop.a`. TikuOS's
`arch/esp32p4/README.md` describes the separate RAM image for display,
touch and external memory. The display adapter uses the kernel’s paired
submission API at 1024 by 600. Each RGB565 scanout buffer occupies
1,228,800 bytes. The native runtime reserves 3,686,400 bytes for three of
them: a frame is converted into the third while the one before it waits for
the panel to switch.
The GT911 default maps raw (0, 0) to screen (1023, 599). A saved calibration
overrides the board default.

The P4X renderer draws the desktop on CPU0. For presentation, TikuSurface
submits each changed XRGB8888 rectangle to the TikuOS PPA scaler at unit
scale. The completion interrupt wakes the owner to present the RGB565 buffer.
The worker can draw into the source again while the display completes
the previous frame.
If the engine refuses a rectangle, the CPU converts it. If a conversion is
still pending after 250 ms, the driver resets its DMA engine and retires the
request. The desktop then uses CPU conversion until the display reopens.
Build the RAM image with `SURFACE_PPA=0` to measure CPU conversion.
Pass `--require-ppa` to the loader to check that hardware jobs completed
and the display reported zero conversion failures.

The RAM desktop runs the shared Tracker, Deskbar and application server on a
TikuOS worker on CPU0 at 400 MHz. At startup the test measures CPU cycles
against a 10 ms interval on the 16 MHz system timer and checks the selected
frequency within 0.5%. Pass `P4X_CPU_MHZ=40` to build the crystal-clock
configuration. The pixel clock is 40 MHz in both configurations. Tracker opens `/devices/board/sys/clock` and lists the kernel's
`ticks` device node. The loader places the desktop in PSRAM and verifies its
SHA-256 digest before starting it. The kernel file store uses a separate 3 MiB
PSRAM region that the test formats on each run. Settings last for the session.
The RAM profile leaves the SD card, camera and BASIC adapters offline.
The wall clock starts unset.

From the TikuOS checkout, build the RAM image with the matching kernel, drivers,
TikuBench, Stomme and TikuDesktop sources. The Python interpreter needs esptool
and pyserial. Run the loader with the board's USB Serial/JTAG port and serial
number. By default the loader resets the P4X to its installed firmware when
the test finishes. Add `--leave-running` to release the console and use
the RAM desktop until the next board reset.

```sh
make -j8 -f tikuSurface/tests/p4x/ram.mk TOOLCHAIN_PREFIX=riscv32-esp-elf- \
    DESKTOP_ASSETS=/path/to/TikuDesktop DESKTOP_FOUNDATION=/path/to/Stomme
python3 tikuSurface/tools/qualify_p4x.py --port "$PORT" --serial "$P4_SERIAL" \
    --capture tracker.png
```

`--test-recorder` opens **Audio → Sound Recorder** on the P4X, records two
takes through its Record and Stop controls, and reopens the WAV files on
the board to check the PCM format, sample counts and signal variation.

`--test-live-row` checks three distinct frame counters while Tracker displays
the clock folder. Each sampled conversion must cover less than half the panel.
`--test-menu` taps the Deskbar in software, selects the button in the touch
magnifier when enabled, and checks the shared Deskbar's painted menu state
before and after dismissal. With `--capture tracker.png --test-app`, the
runner opens **Settings → Touch** through the Deskbar, switches off
**Magnify small controls** and checks the saved byte in the kernel file
store. It closes the window, reopens it by direct taps, restores magnification
and closes it through the touch lens. The runner saves the window and
the restored Tracker frame alongside `tracker.png`. Both checks inject
screen coordinates into the desktop input queue. `--hold 120` leaves the
desktop available for physical touch for two minutes after capture.
The board reports the GT911 touch history before
reset. `--corrupt-segment` changes one byte in the transfer to check that the
loader rejects the payload.

The P4X reserves 16 MiB of PSRAM for the desktop runtime. Its heap holds the
application pixels and the window session’s copy alongside the other open
windows. On the P4X, **Utilities → Terminal** opens the TikuOS shell. Use `help`
to list its commands, `ps` to inspect processes and `read /sys/device/mcu`
to read the processor name. The RAM runner's `--test-terminal` opens
Bluetooth, Touch and Sound Recorder before launching Terminal from the Deskbar.
With `--capture` it checks the initial prompt and the calculation on the display.
It closes and reopens Terminal and reads the CPU clock from the board.

## Standalone P4X flash boot

On the ESP32-P4X-Function-EV-Board with silicon revision 3.2 and 16 MiB
flash, the ROM loads TikuOS from offset `0x2000`. TikuOS initializes
PSRAM, copies the desktop from offset `0x400000` and checks its SHA-256
before starting TikuSurface. Power or reset starts the desktop without a
host computer. The kernel registers TikuSurface and runs its event process
and desktop worker through the scheduler. USB and the graphical Terminal
share the TikuOS shell. Run `ps` to find TikuSurface's PID and
`read /proc/<pid>/resources` to inspect the desktop worker and its PSRAM
reservations.

The desktop occupies flash offsets `0x400000` through `0x7fffff`; TikuOS's
`arch/esp32p4/flash_layout_p4x.def` holds every range of this image. Plain
TikuOS keeps its files in the same flash, so installing the desktop over it
replaces them. `SURFACE_PACKAGES=1` loads Editor and the installable widgets
from packages instead of linking them into the desktop. The firmware
installer leaves the package store in place. [Build and install the packages](#p4x-application-sdk)
with the SDK for that firmware.

From the matching TikuOS checkout, with the Espressif RISC-V toolchain on
the path and esptool 5.6 installed in the selected Python interpreter, run

```sh
make -j8 -f tikuSurface/desktop/p4x-flash.mk SURFACE_PACKAGES=1 install-p4x-desktop \
    TOOLCHAIN_PREFIX=riscv32-esp-elf- DESKTOP_ASSETS=/path/to/TikuDesktop \
    DESKTOP_FOUNDATION=/path/to/Stomme PORT="$PORT" SERIAL="$P4_SERIAL"
```

The installer checks the board identity and the paired images, programs
the desktop followed by its matching kernel, verifies both flash ranges
and resets the board. It waits for the desktop to report a presented frame
and completed startup. Run the same command after changing the sources.


The desktop's onboard TFS occupies flash offsets `0x380000` through
`0x3fffff`. Each logical page uses two erase sectors. TikuOS publishes
a new copy after writing its payload and checks the CRC when mounting.
A blank extent is provisioned on first boot. An unrecognized extent
leaves its contents in place and the kernel shell available over USB. The normal installer writes
the boot image below this extent and the desktop above it, and preserves both documents and Bluetooth bonds.
The installer's explicit `--erase-all` option erases the entire chip.

## Bluetooth input on the ESP32-P4X

Open **TikuOS → Settings → Bluetooth** to see saved and connected devices.
To add a mouse or keyboard, put it in Bluetooth LE pairing mode and choose
**Scan**. Nearby devices appear in the same list. Scroll with the wheel,
drag the list or use the scrollbar. Select the device and choose **Pair**.
If a keyboard asks for a passkey, type the six digits shown and press
Enter. If both devices display a number, confirm that the numbers match.

**Disconnect** releases the link. **Connect** reopens it and **Forget**
removes the bond. Pointer speed and cursor size are in **Settings → Mouse**.
The C6 runs its ESP-Hosted firmware. Pairing information resides in the
P4 flash mirrors. The desktop supports two input links and a US keyboard
layout. The board runner’s `--test-bluetooth-window` option opens the window
through the Deskbar and taps its Scan button.

## P4X application SDK

Build the production desktop with `SURFACE_APP_EXPORTS=1` to include the kernel ELF32 loader and the desktop's export table. The build writes `p4x-app-sdk.zip` beside `native.elf` and checks each exported address and symbol kind against that ELF. The option also enables the public BASIC job service. The default desktop opens its built-in Editor. The P4X profile `SURFACE_EXTERNAL_EDITOR=1` enables the loader and omits the built-in Editor, its runner and its Documents menu entry. The placement check rejects an Editor implementation linked into that profile. The shared Editor kit stays in the base and supplies imports for the external application.

An application developer needs the archive, the matching Espressif RV32 compiler and newlib, Python 3 and pyelftools. Extract the archive into an empty directory. The application supplies the Stomme `tiku_app_v1` export and includes its own source and private headers. Use the compiler prefix and paths for the selected toolchain and application.

```sh
unzip p4x-app-sdk.zip -d sdk
python3 sdk/app_sdk.py build --cross "$CROSS_COMPILE" -I app -o Edit.so app/*.c
python3 sdk/app_sdk.py check --firmware native.elf Edit.so
```

The SDK fixes the target, floating-point ABI and position-independent code flags. It fingerprints the preprocessed public declarations, compiler macros, target flags, export list and ABI layout. The Stomme revision is not part of it: an application stays valid across Stomme commits that leave these unchanged. A declaration or toolchain change can require rebuilding an application. The kernel loads trusted modules from a stable reader. On the kernel thread, `surface_app_module_load_file()` takes a TFS read lease, loads the named ELF and releases the file on return. Its optional file status distinguishes an open writer from a missing file. A window or queued callback acquires a module lease before receiving its descriptor and releases the lease after its last call returns. An unload request closes admission. The last borrower releases the executable arena. The external profile requires a host for the loaded descriptor. Persistent package installation and Deskbar discovery remain open.

## P4X installed applications

`SURFACE_PACKAGES=1` builds the desktop with a package catalog, the SDK's
asset reader and the console installer. Deskbar reads each installed
manifest's name, category and icon. Tracker uses its file types to find a
document handler. Editor is supplied as a separate package. Swapping an
application requires its windows to close first. One instance of each ID
can run on the desktop worker.

Build from the P4X TikuOS checkout with the tool paths from the standalone
desktop build. These targets build Editor, Terminal and the widgets from
the pinned package repositories. The widget builder checks each module
against the linked firmware. The packages appear in `$out/packages/`.
For the flash command above, omit both `SURFACE_EXTERNAL_TERMINAL=1`
and `surface-p4x-terminal-package` to keep Terminal in the firmware.
Use the same options for the firmware and package builds so their SDK
fingerprints match.

```sh
make -j8 -f tikuSurface/desktop/p4x-flash.mk SURFACE_PACKAGES=1 \
    SURFACE_EXTERNAL_TERMINAL=1 \
    DESKTOP_ASSETS="$DESKTOP_ASSETS" TOOLCHAIN_PREFIX="$CROSS_COMPILE" \
    PYTHON="$PYTHON" APP_SDK_PYTHON="$PYTHON" BUILD_DIR="$out" \
    surface-p4x-ram surface-p4x-editor-package surface-p4x-terminal-package \
    surface-p4x-widget-packages
```

With this firmware running and exclusive access to its USB console, the
host can manage packages without rebooting.

```sh
"$PYTHON" tikuSurface/tools/surface_packages.py --port "$port" install "$out/packages/editor.tsp"
"$PYTHON" tikuSurface/tools/surface_packages.py --port "$port" list
"$PYTHON" tikuSurface/tools/surface_packages.py --port "$port" remove org.tikuos.edit
```

An interrupted host transfer can be discarded with the installer's `abort`
command. A reset discards an unpublished staging file when the volume mounts.
A package occupies one file containing the UTF-8 Stomme manifest, the
RV32 ELF, and its named resources. The manifest ID matches the application's
descriptor ID. The package SDK includes the Swatches example and the USB
installer. From a separate directory, use the ESP toolchain, pyelftools and
pyserial to build and install the example.

```sh
unzip "$out/p4x-app-sdk.zip" -d sdk
sdk="$PWD/sdk"
example="$sdk/examples/swatches"
"$PYTHON" "$sdk/app_sdk.py" build --cross "$CROSS_COMPILE" "$example/swatches.c" -o swatches.so
"$PYTHON" "$sdk/app_sdk.py" package swatches.so "$example/app.manifest" \
    --resource "$example/palette.rgb" -o swatches.tsp
"$PYTHON" "$sdk/surface_packages.py" --port "$port" install swatches.tsp
```

On a 16 MiB P4X, desktop assets end at or before 0x280000. Packages use
0x280000–0x37ffff and documents and settings use 0x380000–0x3fffff.
The package TFS has 521,216 bytes of mirrored page payload before its
directory and slot overhead. Replacement uses space for both generations.
An unrecognized occupied volume reports an error to the installer. A missing
package store leaves the resident desktop available.
