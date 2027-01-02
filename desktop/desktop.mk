#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# desktop.mk - Desktop source selection
#
# Combines the Stomme shell and kits with the product configuration and the
# TikuOS desktop adapters.
#
# SPDX-License-Identifier: Apache-2.0

# DESKTOP_FOUNDATION names the Stomme checkout carrying packages/shell.
# DESKTOP_ASSETS names the TikuDesktop checkout whose strings and icons the
# desktop shows.
DESKTOP_ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))..)
DESKTOP_FOUNDATION ?= $(DESKTOP_ROOT)/foundation
DESKTOP_ASSETS ?=
DESKTOP_BOARD ?= $(if $(BOARD),$(BOARD),esp32s31_korvo1)
DESKTOP_BUILD ?= build/desktop-$(if $(filter ek_ra8p1,$(DESKTOP_BOARD)),ra8p1,$(if $(filter esp32_p4x_function_ev_board,$(DESKTOP_BOARD)),p4x,s31))
DESKTOP_CC ?= $(CROSS_COMPILE)gcc
DESKTOP_AR ?= $(CROSS_COMPILE)ar
ifeq ($(DESKTOP_ASSETS),)
$(error DESKTOP_ASSETS must name the TikuDesktop checkout that supplies strings and icons)
endif

ifneq ($(words $(wildcard $(DESKTOP_ROOT)/packages/apps/editor/editor_runner.c $(DESKTOP_ROOT)/packages/widgets/dengue/dengue_sg.h)),2)
$(error Initialize TikuSurface with git submodule update --init --recursive)
endif
F := $(DESKTOP_FOUNDATION)
DESKTOP_SHELL_SRCS := $(shell python3 $(DESKTOP_ROOT)/desktop/sources.py --foundation $(F) --kind shell)
DESKTOP_KIT_SRCS := $(filter-out interface/tiku_font.c,$(shell python3 $(DESKTOP_ROOT)/desktop/sources.py --foundation $(F) --kind kits))
SURFACE_TASK_MANAGER ?= 0
SURFACE_NET_PREFS ?= 0
# Video; the image supplies surface_video_decoder() (video_decoder.h).
SURFACE_VIDEO ?= 0
# TikuPDF, with the stand-in faces of assets/fonts.
SURFACE_PDF ?= 0
# Music, the volume in the Deskbar, and Radio with its widget where
# SURFACE_NET_PREFS is 1; the board has a speaker, and its image starts the
# radio's process (radio_stream.h).
SURFACE_MUSIC ?= 0
SURFACE_RADIO := $(if $(filter 11,$(SURFACE_MUSIC)$(SURFACE_NET_PREFS)),1,0)
# 1: the board's card is a FAT32 volume, read-only as /Card.
SURFACE_CARD_FAT ?= 0
SURFACE_EXTERNAL_WIDGETS ?= 0
DESKTOP_PLATFORM_SRCS := $(wildcard $(DESKTOP_ROOT)/desktop/*.c)
ifneq ($(SURFACE_VIDEO),1)
DESKTOP_PLATFORM_SRCS := $(filter-out $(DESKTOP_ROOT)/desktop/video%.c,$(DESKTOP_PLATFORM_SRCS))
endif
ifneq ($(SURFACE_MUSIC),1)
DESKTOP_PLATFORM_SRCS := $(filter-out $(addprefix $(DESKTOP_ROOT)/desktop/,audio_%.c music.c radio%.c volume.c),$(DESKTOP_PLATFORM_SRCS))
else ifeq ($(SURFACE_NET_PREFS),0)
DESKTOP_PLATFORM_SRCS := $(filter-out $(DESKTOP_ROOT)/desktop/radio%.c,$(DESKTOP_PLATFORM_SRCS))
endif
ifneq ($(SURFACE_PDF),1)
DESKTOP_PLATFORM_SRCS := $(filter-out $(DESKTOP_ROOT)/desktop/pdf.c,$(DESKTOP_PLATFORM_SRCS))
endif
ifeq ($(SURFACE_TASK_MANAGER),0)
DESKTOP_PLATFORM_SRCS := $(filter-out %/task_manager.c,$(DESKTOP_PLATFORM_SRCS))
endif
ifeq ($(SURFACE_NET_PREFS),0)
DESKTOP_PLATFORM_SRCS := $(filter-out %/network_preferences.c %/data_sources.c %/data_sources_preferences.c %/browser.c %/browser_http.c %/browser_filter.c %/browser_images.c %/browser_styles.c %/news.c %/rss_feed.c %/widgets_web.c %/widgets_news.c %/weather_radar.c,$(DESKTOP_PLATFORM_SRCS))
endif
ifeq ($(SURFACE_EXTERNAL_WIDGETS),1)
DESKTOP_PLATFORM_SRCS := $(filter-out %/widgets_desk.c %/widgets_time.c %/widgets_ambient.c %/widgets_dengue.c,$(DESKTOP_PLATFORM_SRCS))
endif
# The candidate's panel presentation and touch-settings codec, unchanged.
DESKTOP_SURFACE_SRCS := platform/tikuos/presentation.c shell/settings.c desktop/heap_profile.c
ifneq ($(SURFACE_EXTERNAL_WIDGETS),1)
DESKTOP_SURFACE_SRCS += packages/widgets/dengue/dengue_sg.c
endif
# The last code point the desktop's faces carry; see tools/desktop_fonts.py.
DESKTOP_FONT_LAST ?= 0x24f
DESKTOP_GEN := $(DESKTOP_BUILD)/generated

DESKTOP_INCLUDES := $(addprefix -I$(F)/kits/,support device storage interface translation application media editor) \
    -I$(DESKTOP_GEN) \
    $(addprefix -I$(F)/packages/shell/system/,shared/core shared/ui shared/ui/commands shared/ui/windows \
        shared/ui/overlays shared/ui/input deskbar shared/shell shared/shell/adapters shared/shell/session desktop) \
    -I$(DESKTOP_ROOT)/system/product -I$(DESKTOP_ASSETS)/kits/translation -I$(DESKTOP_ROOT)/desktop \
    -I$(DESKTOP_ROOT)/desktop/compat $(addprefix -I,$(wildcard $(F)/kits/*/portable)) \
    -I$(abspath compat/posix) -idirafter $(abspath .)
ifeq ($(DESKTOP_BOARD),esp32_p4x_function_ev_board)
DESKTOP_BOARD_FLAGS := -DTIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD=1
SURFACE_PPA_PAINT ?= $(if $(filter 0,$(SURFACE_PPA)),0,1)
endif
ifeq ($(DESKTOP_BOARD),ek_ra8p1)
DESKTOP_BOARD_FLAGS := -DTIKU_BOARD_EK_RA8P1=1 -D_POSIX_MONOTONIC_CLOCK=200809L \
    -D_POSIX_THREADS=200809L -D_UNIX98_THREAD_MUTEX_ATTRIBUTES=1 -I$(DESKTOP_ROOT)/desktop/compat/arm
endif
DESKTOP_ARCH ?= -march=rv32imafc_zicsr_zifencei -mabi=ilp32f
# Bounds the shared shell sizes for a desktop computer, set for the panel's
# PSRAM: entries per folder view, the largest state file an update reads,
# the native settings table, the resource registry's providers, and the
# remote sessions for board programs and Terminal, and the
# notices one batch holds (an event list is a stack local).  A desktop
# started on a fresh home holds 31 native entries and 52 providers.  The
# settings files are polled for outside edits every 5 s instead of 0.5 s,
# and that poll writes unsaved session records at most once an hour.
# Navigation menus open four levels deep: on an 800-pixel screen no more
# cascading submenus fit beside one another.  Window content caches and
# folder windows' kept pixels take at most 1 MiB each by default; ESP32-P4X
# raises the window content cache to 4 MiB in PSRAM so multiple widgets and
# windows stay cached simultaneously, and caches a window only while the heap
# still has a free block of 1 MiB, which a program's page or picture needs.
# The compact Korvo Editor profile limits
# each cache to 256 KiB for the second Editor window.
DESKTOP_CACHE_BYTES := 1048576
DESKTOP_WINDOW_CACHE_BYTES := $(DESKTOP_CACHE_BYTES)
DESKTOP_WINDOW_CACHE_RESERVE := 0
ifeq ($(DESKTOP_BOARD),esp32_p4x_function_ev_board)
DESKTOP_WINDOW_CACHE_BYTES := 4194304
DESKTOP_WINDOW_CACHE_RESERVE := 1048576
endif
ifeq ($(SURFACE_S31_COMPACT_TRACKER)$(SURFACE_S31_EDITOR_KIT),11)
DESKTOP_CACHE_BYTES := 262144
DESKTOP_WINDOW_CACHE_BYTES := 262144
endif
DESKTOP_LIMITS := -DTIKU_TRK_POSES_MAX=256 -DTIKU_STATE_UPDATE_BYTES=262144 \
    -DTIKU_TRK_NATIVE_ENTRIES_MAX=128 -DTIKU_TRK_RESOURCE_PROVIDERS=128 \
    -DTIKU_REMOTE_PACKET_ONLY=1 -DTIKU_REMOTE_SESSIONS=$(if $(filter 1,$(SURFACE_APP_PROCESSES)),4,2) -DTIKU_EVENTS_MAX=32 -DTIKU_SHELL_POLL_SCALE=10 \
    -DTIKU_TRK_RECORD_AUTOSAVE_MS=3600000 \
    -DTIKU_TRK_NAV_DEPTH=4 -DTIKU_WINDOW_CACHE_BYTES=$(DESKTOP_WINDOW_CACHE_BYTES) \
    -DTIKU_WINDOW_CACHE_RESERVE=$(DESKTOP_WINDOW_CACHE_RESERVE) \
    -DTIKU_TRK_KEPT_PIXELS_BYTES=$(DESKTOP_CACHE_BYTES)
# 1: a mark under the finger, a slop before the pointer moves and double taps
# landing on the first tap (desktop/gesture.h); 0: raw touch contacts.
SURFACE_TOUCH_MODE ?= 1
# Stomme background job threads (desktop/runtime.c carves one 384 KiB stack per
# worker in PSRAM, matched by TIKU_POSIX_THREADS in desktop/firmware.mk).
SURFACE_WORK_WORKERS ?= 1
# TIKU_STATE_XATTR: Stomme's state kit keeps folder views and icon places as
# extended attributes, which desktop/posix.c answers.
DESKTOP_CFLAGS := $(DESKTOP_BOARD_FLAGS) $(DESKTOP_ARCH) -Os -g -std=gnu11 -D_DEFAULT_SOURCE -D_GNU_SOURCE \
    -ffunction-sections -fdata-sections -fstack-usage -Wall -Wno-unused-parameter \
    -DTIKU_SURFACE_TIKUOS=1 -DSURFACE_NATIVE_DESKTOP=1 -DSURFACE_LCD_ENABLE=1 -DTIKU_SOUND_RATE=16000u -DTIKU_WORK_WORKERS=$(SURFACE_WORK_WORKERS) \
    -DSURFACE_TOUCH_MODE=$(SURFACE_TOUCH_MODE) -DSURFACE_TASK_MANAGER=$(SURFACE_TASK_MANAGER) \
    -DSURFACE_NET_PREFS=$(SURFACE_NET_PREFS) -DSURFACE_VIDEO=$(SURFACE_VIDEO) -DSURFACE_PDF=$(SURFACE_PDF) -DSURFACE_MUSIC=$(SURFACE_MUSIC) -DSURFACE_RADIO=$(SURFACE_RADIO) $(if $(filter 1,$(SURFACE_CARD_FAT)),-DSURFACE_CARD_FAT=1 -DTIKU_POSIX_MEDIA_NAME=192u) -DSURFACE_EXTERNAL_WIDGETS=$(SURFACE_EXTERNAL_WIDGETS) -DTIKU_STATE_XATTR=1 \
    -I$(DESKTOP_ROOT)/product/include \
    -include $(DESKTOP_ROOT)/desktop/tikuos_libc.h \
    -include $(DESKTOP_GEN)/tiku_sdk_identity.h $(DESKTOP_LIMITS) $(DESKTOP_INCLUDES)

ifeq ($(SURFACE_APP_PROCESSES),1)
DESKTOP_CFLAGS += -DTIKU_SHELL_PACKAGE_PROCESSES=1 -DSURFACE_APP_PROCESSES=1
$(DESKTOP_BUILD)/kits/interface/tiku_window.o: private DESKTOP_CFLAGS += -DTIKU_WINDOW_OPAQUE_BANDS=1
ifeq ($(DESKTOP_BOARD),esp32_p4x_function_ev_board)
ifeq ($(SURFACE_EXTERNAL_TERMINAL),1)
$(DESKTOP_BUILD)/kits/application/tiku_remote.o: private DESKTOP_CFLAGS += \
    -include $(DESKTOP_ROOT)/system/product/surface_panel.h '-DTIKU_REMOTE_FRAME_RESERVE_PIXELS=(SURFACE_DESKTOP_W * SURFACE_DESKTOP_H)'
$(DESKTOP_BUILD)/kits/application/tiku_remote.o: $(DESKTOP_ROOT)/desktop/desktop.mk
endif
endif
else
DESKTOP_PLATFORM_SRCS := $(filter-out %/app_session.c %/app_files.c,$(DESKTOP_PLATFORM_SRCS))
endif
ifeq ($(DESKTOP_BOARD),esp32_p4x_function_ev_board)
# Hot pixel/window compositing loops run in PSRAM at -O2 on P4X for both
# flash-boot and process builds, with opaque-band overdraw avoidance.
P4X_RASTER_OBJECTS := $(addprefix $(DESKTOP_BUILD)/,kits/interface/tiku_gfx.o \
    kits/interface/tiku_window.o kits/translation/tiku_iconpaint.o \
    shell/system/deskbar/bar/tiku_trk_deskbar_draw.o \
    platform/video.o platform/video_render.o)
$(P4X_RASTER_OBJECTS): private DESKTOP_CFLAGS += -O2
$(P4X_RASTER_OBJECTS): $(DESKTOP_ROOT)/desktop/desktop.mk
$(DESKTOP_BUILD)/kits/interface/tiku_window.o: private DESKTOP_CFLAGS += -DTIKU_WINDOW_OPAQUE_BANDS=1
$(DESKTOP_BUILD)/kits/translation/tiku_iconpaint.o: private DESKTOP_CFLAGS += -DTIKU_ICON_RASTER_ROWS=1
endif
ifeq ($(SURFACE_PACKAGES),1)
DESKTOP_CFLAGS += -DTIKU_SHELL_PACKAGE_HOST=1
endif
ifeq ($(SURFACE_APP_JOBS),1)
DESKTOP_CFLAGS += -DSURFACE_APP_JOBS=1 -I$(DESKTOP_ROOT)/product/include
endif

ifeq ($(SURFACE_S31_COMPACT_TRACKER),1)
ifeq ($(DESKTOP_BOARD),esp32s31_korvo1)
DESKTOP_CFLAGS += -DSURFACE_S31_COMPACT_TRACKER=1 -DTIKU_TRK_NAV_PACKED=1
ifeq ($(SURFACE_S31_EDITOR_KIT),1)
DESKTOP_CFLAGS += -DSURFACE_S31_EDITOR_KIT=1
# At four animation slots, the pixel copies use at most 256 KiB.
$(DESKTOP_BUILD)/kits/interface/tiku_window_alloc.o: $(DESKTOP_ROOT)/desktop/desktop.mk
$(DESKTOP_BUILD)/kits/interface/tiku_window_alloc.o: private DESKTOP_CFLAGS += -DTIKU_WINDOW_GHOST_PIXELS=16384
endif
else
$(error SURFACE_S31_COMPACT_TRACKER requires the S31 Korvo)
endif
endif

ifeq ($(SURFACE_MUSIC),1)
# The sound decoders, and TikuOS's copy of libopus with the settings of
# desktop/opus. They shift and add past the sign bit, which -fwrapv defines.
OPUS_ROOT := $(abspath third_party/opus)
include $(OPUS_ROOT)/sources.mk
DESKTOP_OPUS_OBJS := $(patsubst third_party/opus/%.c,$(DESKTOP_BUILD)/opus/%.o,$(OPUS_PORT_SOURCES))
DESKTOP_CODEC_OBJS := $(addprefix $(DESKTOP_BUILD)/platform/audio_,mp3.o ogg.o flac.o)
$(DESKTOP_CODEC_OBJS): private DESKTOP_CFLAGS += -O2 -fwrapv -isystem $(DESKTOP_ROOT)/third_party/audio -I$(OPUS_ROOT)/include
$(DESKTOP_CODEC_OBJS) $(DESKTOP_OPUS_OBJS): $(DESKTOP_ROOT)/desktop/desktop.mk
$(DESKTOP_OPUS_OBJS): $(DESKTOP_BUILD)/opus/%.o: $(OPUS_ROOT)/%.c $(DESKTOP_ROOT)/desktop/opus/config.h
	@mkdir -p $(@D)
	$(DESKTOP_CC) $(DESKTOP_ARCH) -O2 -g -std=gnu11 -fwrapv -ffunction-sections -fdata-sections -w -DHAVE_CONFIG_H \
	    -include $(DESKTOP_ROOT)/desktop/tikuos_libc.h -I$(DESKTOP_ROOT)/desktop/opus -I$(DESKTOP_ROOT)/desktop \
	    $(addprefix -I$(OPUS_ROOT)/,include celt silk silk/fixed src) -MMD -MP -c -o $@ $<
endif

# An argument list that does not match its format is an error in the shell,
# which prints with the format strings of system/product/tiku_shell_product.h,
# and in the kits.  Possible truncation by snprintf stays a warning.
DESKTOP_FORMAT_CFLAGS := -Werror=format -Wno-error=format-truncation

# Windows of Stomme's applications linked into the desktop, which opens
# them in its own workspace (desktop/builtins.c lists them).
DESKTOP_APP_SRCS := apps/image/tiku_image_window.c apps/terminal/tiku_term.c
ifeq ($(SURFACE_PDF),1)
DESKTOP_APP_SRCS += apps/pdf/tiku_pdfview.c
include $(DESKTOP_ROOT)/desktop/pdf.mk
$(DESKTOP_BUILD)/apps/apps/pdf/tiku_pdfview.o: private DESKTOP_CFLAGS += $(PDF_VIEW_LIMITS)
$(DESKTOP_BUILD)/kits/translation/tiku_pdf_render.o: private DESKTOP_CFLAGS += $(PDF_DRAW_LIMITS)
$(DESKTOP_BUILD)/apps/apps/pdf/tiku_pdfview.o $(DESKTOP_BUILD)/kits/translation/tiku_pdf_render.o: \
    $(DESKTOP_ROOT)/desktop/pdf.mk
endif
ifeq ($(SURFACE_EXTERNAL_TERMINAL),1)
DESKTOP_CFLAGS += -DSURFACE_EXTERNAL_TERMINAL=1
DESKTOP_APP_SRCS := $(filter-out apps/terminal/tiku_term.c,$(DESKTOP_APP_SRCS))
endif
ifeq ($(SURFACE_EXTERNAL_CALCULATOR),1)
DESKTOP_CFLAGS += -DSURFACE_EXTERNAL_CALCULATOR=1
else
DESKTOP_SURFACE_SRCS += packages/apps/calculator/calculator.c
endif
ifeq ($(SURFACE_EXTERNAL_MAGNIFY),1)
DESKTOP_CFLAGS += -DSURFACE_EXTERNAL_MAGNIFY=1
else
DESKTOP_SURFACE_SRCS += packages/apps/magnify/magnify.c
endif
ifeq ($(SURFACE_EXTERNAL_VFS_EXPLORER),1)
DESKTOP_CFLAGS += -DSURFACE_EXTERNAL_VFS_EXPLORER=1
else
DESKTOP_SURFACE_SRCS += packages/apps/vfs_explorer/vfs_explorer.c
endif
DESKTOP_APP_INCLUDES := -I$(F)/packages/apps/apps/image -I$(F)/packages/apps/apps/pdf -I$(F)/packages/apps/apps/shared \
    -I$(DESKTOP_ASSETS)/apps/shared

ifeq ($(DESKTOP_BOARD),esp32_p4x_function_ev_board)
DESKTOP_EDIT_DIR := $(DESKTOP_ROOT)/packages/apps/editor
ifeq ($(SURFACE_EXTERNAL_EDITOR),1)
DESKTOP_CFLAGS += -DSURFACE_EXTERNAL_EDITOR=1
else
DESKTOP_EDIT_OBJS := $(patsubst $(DESKTOP_EDIT_DIR)/%.c,$(DESKTOP_BUILD)/editor/%.o,$(wildcard $(DESKTOP_EDIT_DIR)/*.c))
DESKTOP_APP_SRCS += $(filter-out apps/editor/tiku_editor_main.c,$(patsubst $(F)/packages/apps/%,%,$(wildcard $(F)/packages/apps/apps/editor/*.c)))
endif
DESKTOP_APP_INCLUDES += -I$(DESKTOP_EDIT_DIR)
endif
ifneq ($(filter esp32_p4x_function_ev_board,$(DESKTOP_BOARD))$(filter 1,$(SURFACE_S31_EDITOR_KIT)),)
DESKTOP_KIT_SRCS += $(patsubst $(F)/kits/%,%,$(wildcard $(F)/kits/editor/*.c))
endif

DESKTOP_OBJS := $(DESKTOP_EDIT_OBJS) $(addprefix $(DESKTOP_BUILD)/apps/,$(DESKTOP_APP_SRCS:.c=.o)) \
    $(addprefix $(DESKTOP_BUILD)/shell/,$(DESKTOP_SHELL_SRCS:.c=.o)) \
    $(addprefix $(DESKTOP_BUILD)/kits/,$(DESKTOP_KIT_SRCS:.c=.o)) \
    $(DESKTOP_BUILD)/assets/tiku_icons_tiku.o $(DESKTOP_BUILD)/fonts/tiku_font.o \
    $(addprefix $(DESKTOP_BUILD)/surface/,$(DESKTOP_SURFACE_SRCS:.c=.o)) \
    $(patsubst $(DESKTOP_ROOT)/desktop/%.c,$(DESKTOP_BUILD)/platform/%.o,$(DESKTOP_PLATFORM_SRCS)) $(DESKTOP_OPUS_OBJS)
# Bind the ESP newlib regex workspace to the calling application. Release
# still uses free(), which selects the allocator that owns the pointer.
ifeq ($(SURFACE_APP_PROCESSES),1)
ifneq ($(filter editor/tiku_edit_regex.c,$(DESKTOP_KIT_SRCS)),)
DESKTOP_LIBC := $(shell $(DESKTOP_CC) $(DESKTOP_ARCH) -print-file-name=libc.a)
DESKTOP_REGEX_OBJS := $(addprefix $(DESKTOP_BUILD)/newlib/,libc_a-regcomp.o libc_a-regexec.o)
DESKTOP_OBJS += $(DESKTOP_REGEX_OBJS)
$(DESKTOP_REGEX_OBJS): $(DESKTOP_BUILD)/newlib/%.o: $(DESKTOP_LIBC) $(DESKTOP_ROOT)/desktop/desktop.mk
	@mkdir -p $(@D)
	$(DESKTOP_AR) p $< $(@F) > $@.input
	$(patsubst %gcc,%objcopy,$(DESKTOP_CC)) --redefine-sym malloc=surface_app_malloc \
	    --redefine-sym realloc=surface_app_realloc --redefine-sym reallocf=surface_app_reallocf $@.input $@.tmp
	@mv $@.tmp $@ && rm -f $@.input
endif
endif
DESKTOP_HEADERS := $(DESKTOP_GEN)/tiku_sdk_identity.h $(DESKTOP_GEN)/tiku_strings_default.h \
    $(DESKTOP_GEN)/tiku_scores_default.h $(DESKTOP_GEN)/tiku_saslprep_tables.h

# Made at each build and replaced when it differs: each object is compiled
# again when this header is newer.
.PHONY: desktop-identity
$(DESKTOP_GEN)/tiku_sdk_identity.h: desktop-identity
	@mkdir -p $(@D)
	@printf '#define TIKU_SDK_IDENTITY "tikusurface-desktop"\n#define TIKU_FOUNDATION_REVISION "%s"\n#define TIKU_SDK_HOST "tikuos"\n' \
	    "$$(git -C $(F) rev-parse HEAD)" > $@.new
	@cmp -s $@.new $@ || cp $@.new $@
DESKTOP_WALLPAPERS := $(sort $(wildcard $(DESKTOP_ASSETS)/assets/system/wallpapers/*.jpg))
$(DESKTOP_GEN)/surface_wallpapers.h: $(DESKTOP_WALLPAPERS) $(DESKTOP_ROOT)/desktop/wallpapers.py $(wildcard $(DESKTOP_ASSETS)/assets/system/wallpapers)
	@mkdir -p $(@D)
	python3 $(DESKTOP_ROOT)/desktop/wallpapers.py $(DESKTOP_WALLPAPERS) > $@.tmp && mv $@.tmp $@
$(DESKTOP_BUILD)/platform/posix.o: $(DESKTOP_GEN)/surface_wallpapers.h
$(DESKTOP_GEN)/surface_pdf_faces.h: $(DESKTOP_ROOT)/tools/pdf_faces.py $(wildcard $(DESKTOP_ROOT)/assets/fonts/*.ttf)
	@mkdir -p $(@D)
	python3 $< --header $@.tmp && mv $@.tmp $@
$(DESKTOP_BUILD)/platform/pdf.o: $(DESKTOP_GEN)/surface_pdf_faces.h
$(DESKTOP_BUILD)/platform/pdf.o: private DESKTOP_CFLAGS += $(DESKTOP_APP_INCLUDES)
$(DESKTOP_GEN)/tiku_strings_default.h: $(F)/resources/strings/en.xml $(DESKTOP_ASSETS)/assets/strings/en.xml
	@mkdir -p $(@D)
	python3 $(F)/kits/support/tools/genstrings.py $(F)/resources/strings/en.xml $(DESKTOP_ASSETS)/assets/strings/en.xml > $@.tmp && mv $@.tmp $@
$(DESKTOP_GEN)/tiku_scores_default.h: $(wildcard $(F)/resources/sounds/*.score) $(F)/kits/media/tools/genscores.py
	@mkdir -p $(@D)
	python3 $(F)/kits/media/tools/genscores.py $(F)/resources/sounds > $@.tmp && mv $@.tmp $@
$(DESKTOP_GEN)/tiku_saslprep_tables.h:
	@mkdir -p $(@D)
	python3 $(F)/kits/support/tools/gensaslprep.py > $@.tmp && mv $@.tmp $@

# The launcher holds the shell's main(); the runtime calls it by this name.
$(DESKTOP_BUILD)/shell/system/shared/shell/tiku_trk_launcher.o: private DESKTOP_EXTRA := -Dmain=surface_desktop_main
$(DESKTOP_BUILD)/shell/%.o: $(F)/packages/shell/%.c $(DESKTOP_HEADERS)
	@mkdir -p $(@D)
	$(DESKTOP_CC) $(DESKTOP_CFLAGS) $(DESKTOP_FORMAT_CFLAGS) $(DESKTOP_EXTRA) -MMD -MP -c -o $@ $<
$(DESKTOP_BUILD)/apps/apps/terminal/tiku_term.o: private DESKTOP_CFLAGS += -DTIKU_TERM_EXTERNAL_STREAM=1 -DTIKU_APP_EMBED=1 -DTIKU_TERM_ROWS=20 \
    -I$(DESKTOP_ROOT)/packages/apps/terminal -iquote $(DESKTOP_ROOT)/shell
$(DESKTOP_BUILD)/editor/tiku_editor_run.o: private DESKTOP_EXTRA := -DTIKU_EDITOR_NATIVE_RUNNER=1
$(DESKTOP_BUILD)/editor/%.o: $(DESKTOP_EDIT_DIR)/%.c $(DESKTOP_HEADERS)
	@mkdir -p $(@D)
	$(DESKTOP_CC) $(DESKTOP_CFLAGS) $(DESKTOP_APP_INCLUDES) $(DESKTOP_FORMAT_CFLAGS) $(DESKTOP_EXTRA) -MMD -MP -c -o $@ $<
$(DESKTOP_BUILD)/apps/%.o: $(F)/packages/apps/%.c $(DESKTOP_HEADERS)
	@mkdir -p $(@D)
	$(DESKTOP_CC) $(DESKTOP_CFLAGS) $(DESKTOP_APP_INCLUDES) $(DESKTOP_FORMAT_CFLAGS) -MMD -MP -c -o $@ $<
ifeq ($(SURFACE_APP_PROCESSES),1)
$(addprefix $(DESKTOP_BUILD)/kits/editor/,tiku_editdoc.o tiku_editdoc_alloc.o): private DESKTOP_CFLAGS += -DTIKU_EDITOR_OWNER_STATE=1
# Surface pixels, draw lists and document buffers belong to their caller.
$(addprefix $(DESKTOP_BUILD)/kits/,interface/tiku_gfx.o interface/tiku_dl.o editor/tiku_editdoc_alloc.o): private DESKTOP_CFLAGS += -Dmalloc=surface_app_malloc -Dcalloc=surface_app_calloc -Drealloc=surface_app_realloc
endif
$(DESKTOP_BUILD)/kits/editor/tiku_editdoc.o $(DESKTOP_BUILD)/kits/editor/tiku_editdoc_alloc.o: private DESKTOP_CFLAGS += -DTIKU_EDITOR_SINGLE_THREAD=1
$(DESKTOP_BUILD)/kits/interface/tiku_gfx.o: private DESKTOP_CFLAGS += -DTIKU_GFX_NATIVE_RASTER=$(if $(filter 0,$(SURFACE_PPA_PAINT)),0,1)
$(DESKTOP_BUILD)/kits/%.o: $(F)/kits/%.c $(DESKTOP_HEADERS)
	@mkdir -p $(@D)
	$(DESKTOP_CC) $(DESKTOP_CFLAGS) $(DESKTOP_FORMAT_CFLAGS) -MMD -MP -c -o $@ $<
$(DESKTOP_BUILD)/assets/tiku_icons_tiku.o: $(DESKTOP_ASSETS)/kits/translation/tiku_icons_tiku.c $(DESKTOP_HEADERS)
	@mkdir -p $(@D)
	$(DESKTOP_CC) $(DESKTOP_CFLAGS) -MMD -MP -c -o $@ $<
$(DESKTOP_BUILD)/platform/terminal.o: private DESKTOP_CFLAGS += -I$(F)/packages/apps/apps/terminal
$(DESKTOP_BUILD)/platform/builtins.o: private DESKTOP_CFLAGS += $(DESKTOP_APP_INCLUDES)
$(DESKTOP_BUILD)/platform/ui_vfs.o: private DESKTOP_CFLAGS += -DSURFACE_PPA_PAINT=$(if $(filter 0,$(SURFACE_PPA_PAINT)),0,1)
$(DESKTOP_BUILD)/platform/%.o: $(DESKTOP_ROOT)/desktop/%.c $(DESKTOP_HEADERS)
	@mkdir -p $(@D)
	$(DESKTOP_CC) $(DESKTOP_CFLAGS) -MMD -MP -c -o $@ $<

# tiku_font.c beside the selected faces: the generated data header takes
# the place of the full one, since the source includes it by name.
$(DESKTOP_GEN)/fonts/tiku_font_data.h: $(F)/kits/interface/tiku_font_data.h $(DESKTOP_ROOT)/tools/desktop_fonts.py
	python3 $(DESKTOP_ROOT)/tools/desktop_fonts.py --input $< --output $@ --last-codepoint $(DESKTOP_FONT_LAST)
DESKTOP_FONT_SOURCES := $(addprefix $(F)/kits/interface/,tiku_font.c tiku_font_utf8.inl tiku_font_blend.inl)
$(DESKTOP_GEN)/fonts/tiku_font.c: $(DESKTOP_FONT_SOURCES) $(DESKTOP_GEN)/fonts/tiku_font_data.h
	cp $(DESKTOP_FONT_SOURCES) $(@D)/
$(DESKTOP_BUILD)/fonts/tiku_font.o: $(DESKTOP_GEN)/fonts/tiku_font.c $(DESKTOP_HEADERS)
	@mkdir -p $(@D)
	$(DESKTOP_CC) $(DESKTOP_CFLAGS) -MMD -MP -c -o $@ $<
$(DESKTOP_BUILD)/surface/%.o: $(DESKTOP_ROOT)/%.c $(DESKTOP_HEADERS)
	@mkdir -p $(@D)
	$(DESKTOP_CC) $(DESKTOP_CFLAGS) -MMD -MP -c -o $@ $<

DESKTOP_ARCHIVE := $(DESKTOP_BUILD)/libsurface_desktop.a
$(DESKTOP_ARCHIVE): $(DESKTOP_OBJS)
	@rm -f $@
	$(DESKTOP_AR) rcs $@ $^

.PHONY: desktop-objects desktop-archive
desktop-objects: $(DESKTOP_OBJS)
desktop-archive: $(DESKTOP_ARCHIVE)
# Objects rebuild when the compile flags change.
DESKTOP_FLAGS_STAMP := $(DESKTOP_BUILD)/flags-$(shell printf '%s' '$(DESKTOP_CFLAGS) $(SURFACE_PPA_PAINT)' | sha1sum | cut -c1-16)
$(DESKTOP_FLAGS_STAMP):
	@mkdir -p $(dir $@)
	@rm -f $(DESKTOP_BUILD)/flags-*
	@touch $@
$(DESKTOP_OBJS): $(DESKTOP_FLAGS_STAMP)

-include $(DESKTOP_OBJS:.o=.d)
