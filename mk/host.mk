#
# Tiku Operating System v0.06
# Simple. Persistent. Intelligent.
# http://tiku-os.org
#
# Authors: Ambuj Varshney <ambuj@tiku-os.org>
#
# host.mk - Host build rules
#
# Compiles and links the host preview and product tests against the Stomme
# libraries.
#
# SPDX-License-Identifier: Apache-2.0

CC ?= cc
TIKUOS_ROOT ?= ..
MEDIA_INCLUDES := -idirafter $(TIKUOS_ROOT) -I$(TIKUOS_ROOT)/compat/posix
MEDIA_CLIENT := $(TIKUOS_ROOT)/compat/posix/tiku_posix_media.c
MEDIA_HEADERS := $(TIKUOS_ROOT)/compat/posix/tiku_posix_media.h $(TIKUOS_ROOT)/compat/posix/tiku_posix_media_io.h
BUILD ?= build/host
SDK_ROOT ?= $(CURDIR)/foundation/build/surface-host/sdk
FOUNDATION_TARGET := host-test
SURFACE_TRANSFERS ?= 0
ifeq ($(filter $(SURFACE_TRANSFERS),0 1),)
$(error SURFACE_TRANSFERS must be 0 or 1)
endif
SDK_REQUIRED_CAPABILITIES := local-rendering font-subset allocator-contexts bounded-input monotonic-time static-applications paged-storage-read word-calculator
SURFACE_DESKTOP ?= 0
ifeq ($(filter $(SURFACE_DESKTOP),0 1),)
$(error SURFACE_DESKTOP must be 0 or 1)
endif
ifeq ($(SURFACE_DESKTOP),1)
ifneq ($(SURFACE_DIRECTORIES)$(SURFACE_FILE_INFO),11)
$(error SURFACE_DESKTOP requires SURFACE_DIRECTORIES=1 and SURFACE_FILE_INFO=1)
endif
SDK_REQUIRED_CAPABILITIES += window-workspace deskbar-paint
endif
SURFACE_DIRECTORIES ?= 0
ifeq ($(filter $(SURFACE_DIRECTORIES),0 1),)
$(error SURFACE_DIRECTORIES must be 0 or 1)
endif
ifeq ($(SURFACE_DIRECTORIES),1)
ifneq ($(SURFACE_CONTENT_JOBS),1)
$(error SURFACE_DIRECTORIES requires SURFACE_CONTENT_JOBS=1)
endif
SDK_REQUIRED_CAPABILITIES += paged-storage-directories paged-storage-subtrees paged-storage-volume-features paged-storage-tree-copy
endif
SURFACE_PREFERENCES ?= 0
ifeq ($(filter $(SURFACE_PREFERENCES),0 1),)
$(error SURFACE_PREFERENCES must be 0 or 1)
endif
ifeq ($(SURFACE_PREFERENCES),1)
ifneq ($(SURFACE_DOCUMENTS),1)
$(error SURFACE_PREFERENCES requires SURFACE_DOCUMENTS=1)
endif
endif
SURFACE_DOCUMENTS ?= 0
ifeq ($(filter $(SURFACE_DOCUMENTS),0 1),)
$(error SURFACE_DOCUMENTS must be 0 or 1)
endif
ifeq ($(SURFACE_DOCUMENTS),1)
ifneq ($(SURFACE_HEX),1)
$(error SURFACE_DOCUMENTS requires SURFACE_HEX=1)
endif
SDK_REQUIRED_CAPABILITIES += document-handler-relation
endif
SURFACE_EDITOR_LINES ?= 0
ifeq ($(filter $(SURFACE_EDITOR_LINES),0 1),)
$(error SURFACE_EDITOR_LINES must be 0 or 1)
endif
ifeq ($(SURFACE_EDITOR_LINES),1)
ifneq ($(SURFACE_EDITOR),1)
$(error SURFACE_EDITOR_LINES requires SURFACE_EDITOR=1)
endif
SDK_REQUIRED_CAPABILITIES += editor-line-transactions editor-line-indentation
endif
SURFACE_EDITOR_DOCUMENTS ?= 0
ifeq ($(filter $(SURFACE_EDITOR_DOCUMENTS),0 1),)
$(error SURFACE_EDITOR_DOCUMENTS must be 0 or 1)
endif
ifeq ($(SURFACE_EDITOR_DOCUMENTS),1)
ifneq ($(SURFACE_NOTES),1)
$(error SURFACE_EDITOR_DOCUMENTS requires SURFACE_NOTES=1)
endif
endif
SURFACE_IMAGE ?= 0
ifeq ($(filter $(SURFACE_IMAGE),0 1),)
$(error SURFACE_IMAGE must be 0 or 1)
endif
ifeq ($(SURFACE_IMAGE),1)
ifneq ($(SURFACE_NOTES)$(SURFACE_DOCUMENTS),11)
$(error SURFACE_IMAGE requires SURFACE_NOTES=1 and SURFACE_DOCUMENTS=1)
endif
SDK_REQUIRED_CAPABILITIES += bitmap-progress png-progress image-view-model image-pointer-model
endif
SURFACE_NOTES ?= 0
ifeq ($(filter $(SURFACE_NOTES),0 1),)
$(error SURFACE_NOTES must be 0 or 1)
endif
ifeq ($(SURFACE_NOTES),1)
ifneq ($(SURFACE_DIFF)$(SURFACE_DIRECTORIES),11)
$(error SURFACE_NOTES requires SURFACE_DIFF=1 and SURFACE_DIRECTORIES=1)
endif
SDK_REQUIRED_CAPABILITIES += note-file-format
endif
SURFACE_DIFF ?= 0
ifeq ($(filter $(SURFACE_DIFF),0 1),)
$(error SURFACE_DIFF must be 0 or 1)
endif
ifeq ($(SURFACE_DIFF),1)
ifneq ($(SURFACE_HEX),1)
$(error SURFACE_DIFF requires SURFACE_HEX=1)
endif
SDK_REQUIRED_CAPABILITIES += diff-lines-progress diff-unified-progress
endif
SURFACE_HEX ?= 0
ifeq ($(filter $(SURFACE_HEX),0 1),)
$(error SURFACE_HEX must be 0 or 1)
endif
ifeq ($(SURFACE_HEX),1)
ifneq ($(SURFACE_READER)$(SURFACE_FILE_INFO),11)
$(error SURFACE_HEX requires SURFACE_READER=1 and SURFACE_FILE_INFO=1)
endif
SDK_REQUIRED_CAPABILITIES += hex-byte-model hex-key-input
endif
SURFACE_READER ?= 0
ifeq ($(filter $(SURFACE_READER),0 1),)
$(error SURFACE_READER must be 0 or 1)
endif
ifeq ($(SURFACE_READER),1)
ifneq ($(SURFACE_VFS),1)
$(error SURFACE_READER requires SURFACE_VFS=1)
endif
SDK_REQUIRED_CAPABILITIES += document-layout document-parser-steps document-paint markdown-subset document-text-geometry literal-search-progress
endif
SURFACE_VFS ?= 0
ifeq ($(filter $(SURFACE_VFS),0 1),)
$(error SURFACE_VFS must be 0 or 1)
endif
ifeq ($(SURFACE_VFS),1)
ifneq ($(SURFACE_DEVICE),1)
$(error SURFACE_VFS requires SURFACE_DEVICE=1)
endif
endif
SURFACE_DEVICE ?= 0
ifeq ($(filter $(SURFACE_DEVICE),0 1),)
$(error SURFACE_DEVICE must be 0 or 1)
endif
ifeq ($(SURFACE_DEVICE),1)
ifneq ($(SURFACE_BASIC),1)
$(error SURFACE_DEVICE requires SURFACE_BASIC=1)
endif
endif
SURFACE_BASIC ?= 0
ifeq ($(filter $(SURFACE_BASIC),0 1),)
$(error SURFACE_BASIC must be 0 or 1)
endif
ifeq ($(SURFACE_BASIC),1)
ifneq ($(SURFACE_TERMINAL),1)
$(error SURFACE_BASIC requires SURFACE_TERMINAL=1)
endif
endif
SURFACE_FILE_INFO ?= 0
ifeq ($(filter $(SURFACE_FILE_INFO),0 1),)
$(error SURFACE_FILE_INFO must be 0 or 1)
endif
ifeq ($(SURFACE_FILE_INFO),1)
SDK_REQUIRED_CAPABILITIES += paged-storage-info
ifneq ($(SURFACE_FILE_JOBS),1)
$(error SURFACE_FILE_INFO requires SURFACE_FILE_JOBS=1)
endif
endif
SURFACE_TERMINAL ?= 0
ifeq ($(filter $(SURFACE_TERMINAL),0 1),)
$(error SURFACE_TERMINAL must be 0 or 1)
endif
ifeq ($(SURFACE_TERMINAL),1)
SDK_REQUIRED_CAPABILITIES += terminal-grid
ifneq ($(SURFACE_EDITOR),1)
$(error SURFACE_TERMINAL requires SURFACE_EDITOR=1)
endif
endif
SURFACE_EDITOR ?= 0
ifeq ($(filter $(SURFACE_EDITOR),0 1),)
$(error SURFACE_EDITOR must be 0 or 1)
endif
ifeq ($(SURFACE_EDITOR),1)
SDK_REQUIRED_CAPABILITIES += editor-document editor-control editor-literal-search bounded-pool
ifneq ($(SURFACE_CONTENT_JOBS)$(SURFACE_ARITHMETIC),11)
$(error SURFACE_EDITOR requires SURFACE_CONTENT_JOBS=1 and SURFACE_ARITHMETIC=1)
endif
endif
SURFACE_CONTENT_JOBS ?= 0
ifeq ($(filter $(SURFACE_CONTENT_JOBS),0 1),)
$(error SURFACE_CONTENT_JOBS must be 0 or 1)
endif
ifeq ($(SURFACE_CONTENT_JOBS),1)
SDK_REQUIRED_CAPABILITIES += paged-storage-replacement
ifneq ($(SURFACE_FILE_JOBS),1)
$(error SURFACE_CONTENT_JOBS requires SURFACE_FILE_JOBS=1)
endif
endif
SURFACE_ARITHMETIC ?= 0
ifeq ($(filter $(SURFACE_ARITHMETIC),0 1),)
$(error SURFACE_ARITHMETIC must be 0 or 1)
endif
ifeq ($(SURFACE_ARITHMETIC),1)
SDK_REQUIRED_CAPABILITIES += arithmetic-calculator
ifneq ($(SURFACE_TEXT_INPUT),1)
$(error SURFACE_ARITHMETIC requires SURFACE_TEXT_INPUT=1)
endif
endif
SURFACE_FILE_JOBS ?= 0
ifeq ($(filter $(SURFACE_FILE_JOBS),0 1),)
$(error SURFACE_FILE_JOBS must be 0 or 1)
endif
ifeq ($(SURFACE_FILE_JOBS),1)
SDK_REQUIRED_CAPABILITIES += paged-storage-mutation
ifneq ($(SURFACE_TEXT_INPUT),1)
$(error SURFACE_FILE_JOBS requires SURFACE_TEXT_INPUT=1)
endif
endif
SURFACE_TEXT_INPUT ?= 0
ifeq ($(filter $(SURFACE_TEXT_INPUT),0 1),)
$(error SURFACE_TEXT_INPUT must be 0 or 1)
endif
ifeq ($(SURFACE_TEXT_INPUT),1)
SDK_REQUIRED_CAPABILITIES += text-field-events word-checksum-input
endif
include $(SDK_ROOT)/sdk.mk
CFLAGS ?= -O2 -g
FLAGS := $(MEDIA_INCLUDES) -DSURFACE_DESKTOP=$(SURFACE_DESKTOP) -DSURFACE_IMAGE=$(SURFACE_IMAGE) -DSURFACE_EDITOR_LINES=$(SURFACE_EDITOR_LINES) -DSURFACE_EDITOR_DOCUMENTS=$(SURFACE_EDITOR_DOCUMENTS) -DSURFACE_NOTES=$(SURFACE_NOTES) -DSURFACE_DIFF=$(SURFACE_DIFF) -DSURFACE_DIRECTORIES=$(SURFACE_DIRECTORIES) -DSURFACE_PREFERENCES=$(SURFACE_PREFERENCES) -DSURFACE_DOCUMENTS=$(SURFACE_DOCUMENTS) -DSURFACE_HEX=$(SURFACE_HEX) -DSURFACE_READER=$(SURFACE_READER) -DSURFACE_VFS=$(SURFACE_VFS) -DSURFACE_DEVICE=$(SURFACE_DEVICE) -DSURFACE_BASIC=$(SURFACE_BASIC) -DSURFACE_FILE_INFO=$(SURFACE_FILE_INFO) -DSURFACE_TERMINAL=$(SURFACE_TERMINAL) -DSURFACE_EDITOR=$(SURFACE_EDITOR) -DSURFACE_CONTENT_JOBS=$(SURFACE_CONTENT_JOBS) -DSURFACE_ARITHMETIC=$(SURFACE_ARITHMETIC) -DSURFACE_FILE_JOBS=$(SURFACE_FILE_JOBS) -DSURFACE_TEXT_INPUT=$(SURFACE_TEXT_INPUT) $(SDK_CFLAGS) -Ishell -Iplatform/host -Wall -Wextra -Werror -Wno-unused-parameter $(CFLAGS)
ifeq ($(SURFACE_DEVICE),1)
DEVICE_APP := apps/device.c
endif
ifeq ($(SURFACE_VFS),1)
DEVICE_APP += apps/inspector.c
endif
ifeq ($(SURFACE_READER),1)
DEVICE_APP += apps/reader.c
ifeq ($(SURFACE_NOTES),1)
DEVICE_APP += apps/notes.c
endif
ifeq ($(SURFACE_DIFF),1)
DEVICE_APP += apps/diff.c
endif
ifeq ($(SURFACE_HEX),1)
DEVICE_APP += apps/hex.c
ifeq ($(SURFACE_DOCUMENTS),1)
DEVICE_APP += shell/document.c
endif
endif
endif
PRODUCT := $(if $(filter 1,$(SURFACE_DESKTOP)),shell/desktop.c,) $(if $(filter 1,$(SURFACE_IMAGE)),apps/image.c,) $(if $(filter 1,$(SURFACE_EDITOR_DOCUMENTS)),apps/editor_documents.c,) $(if $(filter 1,$(SURFACE_TRANSFERS)),shell/transfers.c,) $(if $(filter 1,$(SURFACE_PREFERENCES)),shell/preferences.c,) $(DEVICE_APP) shell/settings.c shell/touch.c shell/surface.c shell/paint.c apps/apps.c apps/calculator.c
FLAGS += -DSURFACE_TRANSFERS=$(SURFACE_TRANSFERS)
ifeq ($(SURFACE_TEXT_INPUT),1)
PRODUCT += shell/text_entry.c
endif
ifeq ($(SURFACE_ARITHMETIC),1)
PRODUCT += apps/arithmetic.c
endif
ifeq ($(SURFACE_EDITOR),1)
PRODUCT += apps/editor.c shell/editor_context.c
endif
ifeq ($(SURFACE_TERMINAL),1)
PRODUCT += apps/terminal.c
endif
HOST := platform/host/host.c
FLAGS += -include $(BUILD)/identity.h
HEADERS := $(BUILD)/identity.h $(wildcard shell/*.h platform/tikuos/*.h) platform/host/host.h
LIBS := $(wildcard $(SDK_ROOT)/lib/*.a)
.PHONY: test preview capture identity-force
$(BUILD)/identity.h: identity-force
	python3 tools/build_identity.py label --product $(CURDIR) --output $@
$(BUILD):
	mkdir -p $@
$(BUILD)/test-surface: tests/test_surface.c tests/heap_trap.c $(PRODUCT) $(HOST) $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) tests/test_surface.c tests/heap_trap.c $(PRODUCT) $(HOST) $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@
$(BUILD)/test-runtime: tests/test_runtime.c tests/heap_trap.c $(PRODUCT) platform/tikuos/runtime.c platform/tikuos/runtime.h $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) -Iplatform/tikuos tests/test_runtime.c tests/heap_trap.c $(PRODUCT) platform/tikuos/runtime.c $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@
P4X_GEOMETRY_SRCS := platform/tikuos/presentation.c desktop/mouse_motion.c shell/settings.c shell/touch.c
$(BUILD)/test-p4x-panel: tests/test_p4x_panel.c $(P4X_GEOMETRY_SRCS) system/product/surface_panel.h $(HOST) $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) -DSURFACE_NATIVE_DESKTOP=1 -DTIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD=1 -Iplatform/tikuos -ffunction-sections tests/test_p4x_panel.c $(P4X_GEOMETRY_SRCS) $(HOST) $(SDK_LIBRARIES) -Wl,--gc-sections -o $@
.PHONY: p4x-panel-test
p4x-panel-test: $(BUILD)/test-p4x-panel
	$(BUILD)/test-p4x-panel
test: p4x-panel-test
$(BUILD)/test-presentation: tests/test_presentation.c tests/heap_trap.c platform/tikuos/presentation.c platform/tikuos/presentation.h $(HOST) $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) -Iplatform/tikuos tests/test_presentation.c tests/heap_trap.c platform/tikuos/presentation.c $(HOST) $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@
LCD_TEST_RUNTIME := $(if $(filter 1,$(SURFACE_IMAGE)),tests/runtime_image.c,$(if $(filter 1,$(SURFACE_EDITOR_DOCUMENTS)),tests/runtime_documents.c,platform/tikuos/runtime.c))

$(BUILD)/test-runtime-lcd: platform/tikuos/media.c platform/tikuos/media.h tests/test_runtime_lcd.c tests/heap_trap.c $(PRODUCT) $(LCD_TEST_RUNTIME) platform/tikuos/runtime.c platform/tikuos/runtime.h platform/tikuos/presentation.c platform/tikuos/presentation.h platform/tikuos/display.h $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) -DSURFACE_LCD_ENABLE=1 -Iplatform/tikuos tests/test_runtime_lcd.c tests/heap_trap.c $(PRODUCT) $(LCD_TEST_RUNTIME) platform/tikuos/presentation.c platform/tikuos/media.c $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@
AUDIO_TESTS := $(addprefix $(BUILD)/,test-audio-decoder test-audio-player test-radio-stream test-music test-radio test-radio-widget test-volume)
SOUND_TESTS := $(foreach rate,44100 16000,$(BUILD)/test-sound-$(rate) $(BUILD)/test-score-$(rate))
test: $(BUILD)/test-settings $(BUILD)/test-touch $(BUILD)/test-gesture $(BUILD)/test-sync-roots $(BUILD)/test-posix-layer $(BUILD)/test-board $(BUILD)/test-sys $(BUILD)/test-sys-ra8p1 $(BUILD)/test-camera $(BUILD)/test-recorder $(BUILD)/test-speaker $(SOUND_TESTS) $(BUILD)/test-video-file $(BUILD)/test-video-player $(BUILD)/test-video-player-tsan $(BUILD)/test-video $(AUDIO_TESTS) $(BUILD)/test-pdf $(BUILD)/test-posix-threads-tsan $(BUILD)/test-posix-threads-asan $(BUILD)/test-surface $(BUILD)/test-runtime $(BUILD)/test-presentation $(BUILD)/test-runtime-lcd
	$(BUILD)/test-product-acceptance theme
	$(BUILD)/test-product-acceptance reset
	$(BUILD)/test-product-acceptance states
	$(BUILD)/test-settings
	$(BUILD)/test-touch
	$(BUILD)/test-gesture
	$(BUILD)/test-sync-roots
	$(BUILD)/test-posix-layer
	$(BUILD)/test-posix-layer --store-held
	$(BUILD)/test-board
	$(BUILD)/test-sys
	$(BUILD)/test-sys-ra8p1
	$(BUILD)/test-camera
	$(BUILD)/test-recorder
	$(BUILD)/test-speaker
	for test in $(SOUND_TESTS); do ASAN_OPTIONS=detect_leaks=0 $$test > $$test.log || { cat $$test.log; exit 1; }; done
	$(BUILD)/test-video-file
	$(BUILD)/test-video-player
	setarch $(HOST_MACHINE) -R $(BUILD)/test-video-player-tsan
	$(BUILD)/test-video
	for test in $(AUDIO_TESTS); do $$test || exit 1; done
	$(BUILD)/test-pdf
	setarch $(HOST_MACHINE) -R $(BUILD)/test-posix-threads-tsan
	$(BUILD)/test-posix-threads-asan
	$(BUILD)/test-surface
	$(BUILD)/test-runtime
	$(BUILD)/test-presentation
	$(BUILD)/test-runtime-lcd
	$(BUILD)/test-runtime-connected
$(BUILD)/surface-preview: platform/host/keymap.c platform/host/keymap.h platform/host/main.c $(PRODUCT) $(HOST) $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) -D_POSIX_C_SOURCE=200809L platform/host/keymap.c platform/host/main.c $(PRODUCT) $(HOST) $(SDK_LIBRARIES) -lX11 -o $@
preview: $(BUILD)/surface-preview
	$(BUILD)/surface-preview
capture: $(BUILD)/surface-preview
	$(BUILD)/surface-preview --capture $(BUILD)

$(BUILD)/test-touch: $(BUILD)/identity.h tests/test_touch.c shell/touch.c shell/touch.h shell/touch_report.h | $(BUILD)
	$(CC) $(FLAGS) tests/test_touch.c shell/touch.c $(SDK_LIBRARIES) -o $@

$(BUILD)/test-gesture: tests/test_gesture.c desktop/gesture.c desktop/gesture.h mk/host.mk | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror $(CFLAGS) -Idesktop tests/test_gesture.c desktop/gesture.c -o $@

$(BUILD)/test-sync-roots: tests/test_sync_roots.c platform/tikuos/sync_roots.h mk/host.mk | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror $(CFLAGS) $(MEDIA_INCLUDES) -Iplatform/tikuos tests/test_sync_roots.c -o $@

# The native desktop's file layer on the host: tests/posix_host/ stands in for
# newlib's headers, and the sanitizers report what the layer does to memory.
# The layer is built from the pinned foundation's kits, as desktop/desktop.mk
# builds it, not from the exported SDK.  The host C library declares write()
# as must-use and the mkstemp() family's templates as non-null; newlib does
# neither, so those two warnings are off here.
# The host compiler fortifies at -O1, and a fortified call such as pread()
# reaches the C library by its symbol, past rename.h; fortification is off.
POSIX_LAYER_BASE := $(MEDIA_INCLUDES) -std=gnu11 -Wall -Wextra -Werror -Wno-format-truncation -Wno-unused-result \
    -Wno-nonnull-compare -O1 -g -U_FORTIFY_SOURCE -fno-omit-frame-pointer \
    -include tests/posix_host/rename.h \
    -Itests/posix_host -Idesktop -Idesktop/compat -I$(SDK_ROOT)/include -Ifoundation/kits/support
POSIX_LAYER_FLAGS := $(POSIX_LAYER_BASE) -fsanitize=address,undefined
$(BUILD)/test-posix-layer: tests/test_posix_layer.c desktop/posix.c $(MEDIA_CLIENT) $(MEDIA_HEADERS) desktop/bridge.h desktop/bridge_os.h \
    $(wildcard tests/posix_host/*.h) mk/host.mk | $(BUILD)
	$(CC) $(POSIX_LAYER_FLAGS) -DTIKU_BOARD_EK_RA8P1=1 -DSURFACE_PDF=1 tests/test_posix_layer.c desktop/posix.c $(MEDIA_CLIENT) -o $@
# The board's namespace as a Tracker device over a fake kernel namespace;
# Stomme's model header comes from the pinned foundation.
$(BUILD)/test-board: tests/test_board.c desktop/board.c desktop/board.h tests/posix_host/tiku_posix.h \
    mk/host.mk | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) -std=gnu11 -Wall -Wextra -Werror -O1 -g -pthread -fsanitize=address,undefined \
	    -Itests/posix_host -Idesktop -Ifoundation/kits/storage tests/test_board.c desktop/board.c -o $@
# Camera's window over a fake kernel bridge and job runner, drawn with the
# SDK's interface kit; the kits it uses beyond the SDK come from the pinned
# foundation.
$(BUILD)/test-camera: tests/test_camera.c desktop/camera.c desktop/camera.h desktop/bridge.h \
    platform/tikuos/camera.h $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) $(SDK_CFLAGS) -D_DEFAULT_SOURCE -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
	    -Idesktop $(addprefix -Ifoundation/kits/,support storage interface) \
	    tests/test_camera.c $(SDK_LIBRARIES) -lm -o $@
# Sound Recorder's window over a fake microphone and speaker behind the POSIX
# calls and a job runner, drawn with the SDK's interface kit; takes are written as
# real files.
$(BUILD)/test-recorder: tests/test_recorder.c tests/speaker_fixture.h desktop/recorder.c desktop/recorder.h \
    desktop/speaker.c desktop/speaker.h desktop/bridge.h foundation/kits/media/tiku_sound.c $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) $(SDK_CFLAGS) -D_DEFAULT_SOURCE -Wall -Wextra -Werror -O1 -g \
	    -fsanitize=address,undefined -pthread -Idesktop $(addprefix -Ifoundation/kits/,support storage interface media) \
	    tests/test_recorder.c desktop/speaker.c foundation/kits/media/tiku_sound.c $(SDK_LIBRARIES) -lm -o $@
# The system sounds over desktop/speaker.c and a speaker that follows the
# kernel's rules, at the boards' rate; then the sound kit's own tests, at
# its rate and at theirs.
SOUND_FLAGS := -std=gnu11 -D_DEFAULT_SOURCE -Wall -Wextra -Werror -O1 -g -pthread -fsanitize=address,undefined \
    -Ifoundation/kits/media -I$(BUILD)/sound
SOUND_KIT := $(addprefix foundation/kits/media/,tiku_sound.c tiku_sound_scores.c tiku_score.c tiku_wav.c)
SOUND_SCORES := $(wildcard foundation/resources/sounds/*.score)
$(BUILD)/test-speaker: tests/test_speaker.c tests/speaker_fixture.h desktop/speaker.c desktop/speaker.h \
    foundation/kits/media/tiku_sound.c foundation/kits/media/tiku_sound.h mk/host.mk | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) $(SOUND_FLAGS) -DTIKU_SOUND_RATE=16000u tests/test_speaker.c desktop/speaker.c \
	    foundation/kits/media/tiku_sound.c -Wl,--wrap=clock_gettime -o $@
$(BUILD)/sound/tiku_scores_default.h: $(SOUND_SCORES) foundation/kits/media/tools/genscores.py | $(BUILD)
	mkdir -p $(@D)
	python3 foundation/kits/media/tools/genscores.py foundation/resources/sounds > $@
$(SOUND_TESTS): $(SOUND_KIT) foundation/kits/media/tiku_sound.h $(BUILD)/sound/tiku_scores_default.h mk/host.mk
$(BUILD)/test-sound-%: foundation/tests/kits/test_sound.c
	$(CC) $(SOUND_FLAGS) -DTIKU_SOUND_RATE=$*u $< $(SOUND_KIT) foundation/kits/media/tiku_sound_pulse.c \
	    -Wl,--wrap=clock_gettime -lm -ldl -o $@
$(BUILD)/test-score-%: foundation/tests/kits/test_score.c
	$(CC) $(SOUND_FLAGS) -DTIKU_SOUND_RATE=$*u $< $(SOUND_KIT) -lm -o $@
# Video's file reader over MP4 and AVI files built in memory, whole and
# damaged.
$(BUILD)/test-video-file: tests/test_video_file.c desktop/video_file.c desktop/video_file.h mk/host.mk | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined tests/test_video_file.c -o $@
# Its player over made-up videos and a job runner the test steps, then over a
# thread, with address and thread sanitizers.
VIDEO_PLAYER := tests/test_video_player.c desktop/video_player.c desktop/video_render.c
VIDEO_HEADERS := tests/video_fixture.h desktop/video_player.h desktop/video_decoder.h desktop/video_file.h
VIDEO_PLAYER_BUILD = $(CC) -std=gnu11 -Wall -Wextra -Werror -O1 -g -Idesktop -Ifoundation/kits/support \
    $(VIDEO_PLAYER) -pthread -o $@
$(BUILD)/test-video-player: $(VIDEO_PLAYER) $(VIDEO_HEADERS) mk/host.mk | $(BUILD)
	$(VIDEO_PLAYER_BUILD) -fsanitize=address,undefined
$(BUILD)/test-video-player-tsan: $(VIDEO_PLAYER) $(VIDEO_HEADERS) mk/host.mk | $(BUILD)
	$(VIDEO_PLAYER_BUILD) -fsanitize=thread
# Video's window over a folder of made-up videos, drawn with the SDK's
# interface kit.
$(BUILD)/test-video: tests/test_video.c desktop/video.c desktop/video.h desktop/video_player.c \
    desktop/video_render.c $(VIDEO_HEADERS) $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) $(SDK_CFLAGS) -D_DEFAULT_SOURCE -Wall -Wextra -Werror -O1 -g \
	    -fsanitize=address,undefined -Idesktop $(addprefix -Ifoundation/kits/,support storage interface) \
	    tests/test_video.c desktop/video_player.c desktop/video_render.c $(SDK_LIBRARIES) -lm -o $@
# The sound decoders over small files and streams, whole and damaged; the
# player over a speaker and a job runner the test steps; the radio's stream
# over made-up servers; then the windows of Music and Radio. The codecs
# shift and add past the sign bit, which -fwrapv defines.
OPUS_ROOT := $(TIKUOS_ROOT)/third_party/opus
include $(OPUS_ROOT)/sources.mk
OPUS_OBJECTS := $(patsubst third_party/opus/%.c,$(BUILD)/opus/%.o,$(OPUS_PORT_SOURCES))
$(OPUS_OBJECTS): $(BUILD)/opus/%.o: $(OPUS_ROOT)/%.c desktop/opus/config.h mk/host.mk
	@mkdir -p $(@D)
	$(CC) -O2 -fwrapv -w -DHAVE_CONFIG_H -Idesktop/opus -I$(OPUS_ROOT)/include -I$(OPUS_ROOT)/celt \
	    -I$(OPUS_ROOT)/silk -I$(OPUS_ROOT)/silk/fixed -I$(OPUS_ROOT)/src -c $< -o $@
$(BUILD)/libopus.a: $(OPUS_OBJECTS)
	rm -f $@
	$(AR) rcs $@ $^
AUDIO_FLAGS := $(MEDIA_INCLUDES) $(SDK_CFLAGS) -D_GNU_SOURCE -Wall -Wextra -Werror -O1 -g \
    -fsanitize=address,undefined -fno-sanitize=shift,signed-integer-overflow -fno-sanitize-recover=all \
    -fwrapv -Idesktop $(addprefix -Ifoundation/kits/,support storage interface media) -isystem third_party/audio \
    -I$(OPUS_ROOT)/include '-DAUDIO_DATA="$(CURDIR)/tests/data/audio"'
AUDIO_DECODER := $(addprefix desktop/,audio_decoder.c audio_mp3.c audio_ogg.c audio_flac.c audio_wav.c)
AUDIO_PLAYER := desktop/audio_player.c desktop/speaker.c $(AUDIO_DECODER)
RADIO_STREAM := desktop/radio_stream.c desktop/browser_http.c desktop/browser_filter.c
AUDIO_HEADERS := $(wildcard desktop/audio_*.h desktop/radio*.h desktop/music.h desktop/volume*.h tests/data/audio/*) \
    desktop/speaker.h $(addprefix tests/,speaker_fixture.h audio_fixture.h radio_fixture.h) $(wildcard third_party/audio/*)
AUDIO_LIBRARIES = $(BUILD)/libopus.a $(SDK_LIBRARIES) -lm -pthread
# A source that another includes is not given to the compiler a second time.
audio_build = $(CC) $(AUDIO_FLAGS) $(filter-out third_party/% $(1),$(filter %.c,$^)) $(AUDIO_LIBRARIES) -o $@
$(addprefix $(BUILD)/test-,audio-decoder audio-player radio-stream music radio radio-widget volume): \
    $(AUDIO_HEADERS) $(HEADERS) $(LIBS) $(BUILD)/libopus.a mk/host.mk | $(BUILD)
$(BUILD)/test-audio-decoder: tests/test_audio_decoder.c $(AUDIO_DECODER)
	$(call audio_build)
$(BUILD)/test-audio-player: tests/test_audio_player.c $(AUDIO_PLAYER)
	$(call audio_build,desktop/audio_player.c)
$(BUILD)/test-radio-stream: tests/test_radio_stream.c $(RADIO_STREAM) $(AUDIO_DECODER)
	$(call audio_build,desktop/radio_stream.c)
$(BUILD)/test-music: tests/test_music.c desktop/music.c desktop/audio_controls.c $(AUDIO_PLAYER)
	$(call audio_build,desktop/music.c)
$(BUILD)/test-radio: tests/test_radio.c desktop/radio.c desktop/radio_tuner.c desktop/audio_controls.c \
    $(AUDIO_PLAYER) $(RADIO_STREAM)
	$(call audio_build,desktop/radio.c desktop/radio_tuner.c)
$(addprefix $(BUILD)/test-,radio-widget volume): private AUDIO_FLAGS += -Ifoundation/packages/shell/system/desktop -Ifoundation/kits/application
$(BUILD)/test-radio-widget: tests/test_radio_widget.c desktop/radio_widget.c desktop/radio.c desktop/radio_tuner.c \
    desktop/widgets_util.h desktop/audio_controls.c $(AUDIO_PLAYER) $(RADIO_STREAM)
	$(call audio_build,desktop/radio_widget.c desktop/radio.c desktop/radio_tuner.c)
$(BUILD)/test-volume: private AUDIO_FLAGS += -Ifoundation/kits/translation
$(BUILD)/test-volume: tests/test_volume.c desktop/volume.c desktop/audio_controls.c $(AUDIO_PLAYER)
	$(call audio_build,desktop/volume.c)
# TikuPDF: Stomme's reader with the board's limits over documents the test
# writes, a worker, and an allocator that counts and refuses.
include desktop/pdf.mk
PDF_KIT := $(wildcard $(addprefix foundation/kits/translation/tiku_,pdf*.c jbig2*.c jpx*.c mq.c)) \
    $(addprefix foundation/kits/translation/tiku_,deflate.c fax.c image.c inflate.c inflate_stream.c jpeg.c) \
    $(addprefix foundation/kits/interface/tiku_,cff.c glyphpath.c rowpack.c ttf.c type1.c vector_raster.c) \
    $(addprefix foundation/kits/support/tiku_,cipher.c cms.c der.c digest.c keyfile.c pubkey.c work.c)
$(BUILD)/pdf/surface_pdf_faces.h: tools/pdf_faces.py $(wildcard assets/fonts/*.ttf)
	@mkdir -p $(@D)
	python3 $< --header $@.tmp && mv $@.tmp $@
$(BUILD)/test-pdf: tests/test_pdf.c desktop/pdf.c desktop/pdf.h desktop/pdf.mk $(BUILD)/pdf/surface_pdf_faces.h \
    tests/pdf_product/tiku_app_product.h $(wildcard foundation/packages/apps/apps/pdf/*) $(PDF_KIT) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) $(SDK_CFLAGS) -std=gnu11 -D_DEFAULT_SOURCE -DSURFACE_TOUCH_MODE=1 -DTIKU_WORK_WORKERS=1 \
	    $(PDF_VIEW_LIMITS) $(PDF_DRAW_LIMITS) -Wall -Wno-unused-function -O1 -g -fsanitize=address,undefined \
	    -I$(BUILD)/pdf -Idesktop -Itests/pdf_product $(addprefix -Ifoundation/packages/apps/apps/,pdf shared) \
	    -Ifoundation/packages/shell/system/desktop \
	    $(addprefix -Ifoundation/kits/,app application interface media storage support translation) \
	    -ffunction-sections -fdata-sections tests/test_pdf.c $(PDF_KIT) $(SDK_LIBRARIES) \
	    -Wl,--gc-sections,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=tiku_ttf_is_font -pthread -lm -o $@
# The system facts the desktop's kits ask of TikuOS, over fake kernel nodes;
# the kits' headers come from the pinned foundation.
$(BUILD)/test-sys-ra8p1: private SYS_TEST_FLAGS := -DTIKU_BOARD_EK_RA8P1=1
$(BUILD)/test-sys-ra8p1: $(TIKUOS_ROOT)/arch/ra8p1/tiku_xflash_arch.h
$(BUILD)/test-sys $(BUILD)/test-sys-ra8p1: tests/test_sys.c desktop/sys.c desktop/bridge.h desktop/bridge_os.h \
    tests/posix_host/tiku_posix.h mk/host.mk | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) $(SYS_TEST_FLAGS) -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
	    -Itests/posix_host -Idesktop $(addprefix -Ifoundation/kits/,support interface device storage) \
	    tests/test_sys.c desktop/sys.c -o $@
# The layer from several threads: once under the thread sanitizer, run
# without address randomisation, which its memory map does not accept on
# newer kernels; once under the address sanitizer, whose leak check covers
# the kept card bytes.
HOST_MACHINE := $(shell uname -m)
POSIX_THREADS_FLAGS := $(POSIX_LAYER_BASE) -pthread
$(BUILD)/test-posix-threads-tsan $(BUILD)/test-posix-threads-asan: tests/test_posix_threads.c desktop/posix.c $(MEDIA_CLIENT) $(MEDIA_HEADERS) \
    desktop/bridge.h desktop/bridge_os.h $(wildcard tests/posix_host/*.h) mk/host.mk | $(BUILD)
$(BUILD)/test-posix-threads-tsan:
	$(CC) $(POSIX_THREADS_FLAGS) -fsanitize=thread tests/test_posix_threads.c desktop/posix.c $(MEDIA_CLIENT) -o $@
$(BUILD)/test-posix-threads-asan:
	$(CC) $(POSIX_THREADS_FLAGS) -fsanitize=address,undefined tests/test_posix_threads.c desktop/posix.c $(MEDIA_CLIENT) -o $@

$(BUILD)/test-settings: tests/test_settings.c $(PRODUCT) $(HOST) $(HEADERS) shell/settings.h | $(BUILD)
	$(CC) $(FLAGS) tests/test_settings.c $(PRODUCT) $(HOST) $(SDK_LIBRARIES) -o $@


$(BUILD)/test-runtime-connected: platform/tikuos/media.c platform/tikuos/media.h tests/test_runtime_lcd.c tests/heap_trap.c $(PRODUCT) $(LCD_TEST_RUNTIME) platform/tikuos/runtime.c platform/tikuos/runtime.h platform/tikuos/presentation.c platform/tikuos/presentation.h platform/tikuos/display.h platform/tikuos/services.h $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) -DSURFACE_LCD_ENABLE=1 -DSURFACE_CONNECTED_ENABLE=1 -Iplatform/tikuos tests/test_runtime_lcd.c tests/heap_trap.c $(PRODUCT) $(LCD_TEST_RUNTIME) platform/tikuos/presentation.c platform/tikuos/media.c $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@
test: $(BUILD)/test-runtime-connected

$(BUILD)/test-product-acceptance: tests/test_product_acceptance.c $(PRODUCT) $(HOST) $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) tests/test_product_acceptance.c $(PRODUCT) $(HOST) $(SDK_LIBRARIES) -o $@

test: $(BUILD)/test-product-acceptance

$(BUILD)/test-sessions: tests/test_sessions.c tests/heap_trap.c $(PRODUCT) $(HOST) $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) tests/test_sessions.c tests/heap_trap.c $(PRODUCT) $(HOST) $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@

test: test-sessions
.PHONY: test-sessions
test-sessions: $(BUILD)/test-sessions
	$(BUILD)/test-sessions

$(BUILD)/test-word-controls: tests/test_word_controls.c tests/heap_trap.c $(PRODUCT) $(HOST) $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) tests/test_word_controls.c tests/heap_trap.c $(PRODUCT) $(HOST) $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@

test: test-word-controls
.PHONY: test-word-controls
test-word-controls: $(BUILD)/test-word-controls
	$(BUILD)/test-word-controls

ifeq ($(SURFACE_TEXT_INPUT),1)
$(BUILD)/test-text-entry: tests/test_text_entry.c tests/heap_trap.c $(PRODUCT) $(HOST) $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) tests/test_text_entry.c tests/heap_trap.c $(PRODUCT) $(HOST) $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@
test: test-text-entry
.PHONY: test-text-entry
test-text-entry: $(BUILD)/test-text-entry
	$(BUILD)/test-text-entry
endif

ifeq ($(SURFACE_TEXT_INPUT),1)
$(BUILD)/test-word-ranges: tests/test_word_ranges.c tests/heap_trap.c $(PRODUCT) $(HOST) $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) tests/test_word_ranges.c tests/heap_trap.c $(PRODUCT) $(HOST) $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@
test: test-word-ranges
.PHONY: test-word-ranges
test-word-ranges: $(BUILD)/test-word-ranges
	$(BUILD)/test-word-ranges
endif

ifeq ($(SURFACE_ARITHMETIC),1)
$(BUILD)/test-arithmetic: tests/test_arithmetic.c tests/heap_trap.c $(PRODUCT) $(HOST) $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) tests/test_arithmetic.c tests/heap_trap.c $(PRODUCT) $(HOST) $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@
test: test-arithmetic
.PHONY: test-arithmetic
test-arithmetic: $(BUILD)/test-arithmetic
	$(BUILD)/test-arithmetic
endif

ifeq ($(SURFACE_TERMINAL),1)
$(BUILD)/test-terminal: tests/test_terminal.c tests/heap_trap.c $(PRODUCT) $(HOST) $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) tests/test_terminal.c tests/heap_trap.c $(PRODUCT) $(HOST) $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@
.PHONY: test-terminal
test-terminal: $(BUILD)/test-terminal
	$(BUILD)/test-terminal
test: test-terminal
endif

ifeq ($(SURFACE_BASIC),1)
$(BUILD)/test-basic-workflow: tests/test_basic_workflow.c tests/test_terminal.c tests/heap_trap.c $(PRODUCT) $(HOST) $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) $(filter-out tests/test_terminal.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@
.PHONY: test-basic-workflow
test-basic-workflow: $(BUILD)/test-basic-workflow
	$(BUILD)/test-basic-workflow
test: test-basic-workflow
endif

ifeq ($(SURFACE_DEVICE),1)
$(BUILD)/test-device: tests/test_device.c tests/test_terminal.c tests/heap_trap.c $(PRODUCT) $(HOST) $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) $(filter-out tests/test_terminal.c,$(filter %.c,$^)) $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@
.PHONY: test-device
test-device: $(BUILD)/test-device
	$(BUILD)/test-device
test: test-device
endif

ifeq ($(SURFACE_VFS),1)
$(BUILD)/test-inspector: tests/test_inspector.c tests/test_terminal.c tests/heap_trap.c $(PRODUCT) $(HOST) $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) tests/test_inspector.c tests/heap_trap.c $(PRODUCT) $(HOST) $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@
.PHONY: test-inspector
test-inspector: $(BUILD)/test-inspector
	$(BUILD)/test-inspector
test: test-inspector
endif

ifeq ($(SURFACE_DEVICE),1)
$(BUILD)/test-process-monitor: tests/test_process_monitor.c tests/test_terminal.c tests/heap_trap.c $(PRODUCT) $(HOST) $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) tests/test_process_monitor.c tests/heap_trap.c $(PRODUCT) $(HOST) $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@
.PHONY: test-process-monitor
test-process-monitor: $(BUILD)/test-process-monitor
	$(BUILD)/test-process-monitor
test: test-process-monitor
endif

ifeq ($(SURFACE_READER),1)
$(BUILD)/test-reader: tests/test_reader.c tests/test_terminal.c tests/heap_trap.c $(PRODUCT) $(HOST) $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) tests/test_reader.c tests/heap_trap.c $(PRODUCT) $(HOST) $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@
.PHONY: test-reader
test-reader: $(BUILD)/test-reader
	$(BUILD)/test-reader
test: test-reader
endif

$(BUILD)/test-navigation: tests/test_navigation.c tests/heap_trap.c $(PRODUCT) $(HOST) $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) $(filter %.c,$^) $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@
.PHONY: navigation-test
navigation-test: $(BUILD)/test-navigation
	$(BUILD)/test-navigation

$(BUILD)/test-keymap: tests/test_keymap.c platform/host/keymap.c platform/host/keymap.h desktop/hid_keyboard.c desktop/hid_keyboard.h $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) $(filter %.c,$^) $(SDK_LIBRARIES) -o $@
.PHONY: keymap-test
keymap-test: $(BUILD)/test-keymap
	$(BUILD)/test-keymap
test: navigation-test keymap-test

ifeq ($(SURFACE_TEXT_INPUT),1)
$(BUILD)/test-word-checksums: tests/test_word_checksums.c tests/test_text_entry.c tests/heap_trap.c $(PRODUCT) $(HOST) $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) tests/test_word_checksums.c tests/heap_trap.c $(PRODUCT) $(HOST) $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@
.PHONY: word-checksums-test
word-checksums-test: $(BUILD)/test-word-checksums
	$(BUILD)/test-word-checksums
test: word-checksums-test
endif

ifeq ($(SURFACE_PREFERENCES),1)
$(BUILD)/test-device-preferences: tests/test_device_preferences.c tests/test_terminal.c tests/heap_trap.c $(PRODUCT) $(HOST) $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) tests/test_device_preferences.c tests/heap_trap.c $(PRODUCT) $(HOST) $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@
.PHONY: device-preferences-test
device-preferences-test: $(BUILD)/test-device-preferences
	$(BUILD)/test-device-preferences
test: device-preferences-test
endif

ifeq ($(SURFACE_TRANSFERS),1)
$(BUILD)/test-transfers: tests/test_transfers.c tests/heap_trap.c $(PRODUCT) $(HOST) $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) tests/test_transfers.c tests/heap_trap.c $(PRODUCT) $(HOST) $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@
.PHONY: transfers-test
transfers-test: $(BUILD)/test-transfers
	$(BUILD)/test-transfers
test: transfers-test
endif

ifeq ($(SURFACE_EDITOR),1)
$(BUILD)/test-editor-context: tests/test_editor_context.c tests/heap_trap.c $(PRODUCT) $(HOST) $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) $(filter %.c,$^) $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@
.PHONY: editor-context-test
editor-context-test: $(BUILD)/test-editor-context
	$(BUILD)/test-editor-context
test: editor-context-test
endif

$(BUILD)/test-host-pointer: tests/test_host_pointer.c platform/host/main.c platform/host/keymap.c $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) -D_POSIX_C_SOURCE=200809L -ffunction-sections -fdata-sections tests/test_host_pointer.c platform/host/keymap.c $(SDK_LIBRARIES) -Wl,--gc-sections -lX11 -o $@
.PHONY: host-pointer-test
host-pointer-test: $(BUILD)/test-host-pointer
	$(BUILD)/test-host-pointer

ifeq ($(SURFACE_DESKTOP),1)
$(BUILD)/test-desktop: tests/test_desktop.c tests/heap_trap.c $(PRODUCT) $(HOST) $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) tests/test_desktop.c tests/heap_trap.c $(PRODUCT) $(HOST) $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@
.PHONY: desktop-test
desktop-test: $(BUILD)/test-desktop
	$(BUILD)/test-desktop
endif

ifeq ($(SURFACE_DESKTOP),1)
$(BUILD)/test-desktop-runtime $(BUILD)/test-desktop-connected: tests/test_desktop_runtime.c tests/test_runtime_lcd.c tests/heap_trap.c $(PRODUCT) platform/tikuos/runtime.c platform/tikuos/media.c platform/tikuos/presentation.c $(HEADERS) $(LIBS) mk/host.mk | $(BUILD)
	$(CC) $(FLAGS) -DSURFACE_LCD_ENABLE=1 -DSURFACE_CONNECTED_ENABLE=$(if $(filter %-connected,$@),1,0) -Iplatform/tikuos tests/test_desktop_runtime.c tests/heap_trap.c $(PRODUCT) platform/tikuos/runtime.c platform/tikuos/media.c platform/tikuos/presentation.c $(SDK_LIBRARIES) -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free,--wrap=strdup -o $@
.PHONY: desktop-runtime-test
desktop-runtime-test: $(BUILD)/test-desktop-runtime $(BUILD)/test-desktop-connected
	$(BUILD)/test-desktop-runtime
	$(BUILD)/test-desktop-connected
endif

$(BUILD)/test-mouse-motion: tests/test_mouse_motion.c desktop/mouse_motion.c desktop/mouse.h | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror $(CFLAGS) -Idesktop $(filter %.c,$^) -o $@
.PHONY: mouse-motion-test
mouse-motion-test: $(BUILD)/test-mouse-motion
	$(BUILD)/test-mouse-motion
test: mouse-motion-test

$(BUILD)/test-mouse-settings: tests/test_mouse_settings.c desktop/mouse_preferences.c desktop/touch_preferences.c desktop/touch_preferences.h platform/tikuos/presentation.c \
    foundation/kits/interface/tiku_text_layout_paint.c desktop/mouse.h | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) $(SDK_CFLAGS) -std=gnu11 -Wall -Wextra -Werror $(CFLAGS) \
	    -Idesktop -Ifoundation/kits/application -Ifoundation/packages/shell/system/desktop $(addprefix -Ifoundation/kits/,support interface) \
	    -ffunction-sections -fdata-sections $(filter %.c,$^) $(SDK_LIBRARIES) -Wl,--gc-sections -lm -o $@
.PHONY: mouse-settings-test
mouse-settings-test: $(BUILD)/test-mouse-settings
	$(BUILD)/test-mouse-settings
test: mouse-settings-test

$(BUILD)/test-orbit: tests/test_orbit.c desktop/orbit.c desktop/host.c desktop/orbit.h desktop/bridge.h $(LIBS) | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) $(SDK_CFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
	    -Idesktop -Ifoundation/kits/application -Ifoundation/packages/shell/system/desktop $(addprefix -Ifoundation/kits/,support interface device storage) \
	    -ffunction-sections -fdata-sections $(filter %.c,$^) $(SDK_LIBRARIES) \
	    -Wl,--gc-sections,--wrap=tiku_text -lm -o $@
.PHONY: orbit-test
orbit-test: $(BUILD)/test-orbit
	$(BUILD)/test-orbit
test: orbit-test

$(BUILD)/test-bluetooth-settings: tests/test_bluetooth_preferences.c desktop/bluetooth_preferences.c desktop/bluetooth.h \
        foundation/kits/interface/tiku_text_layout_paint.c $(LIBS) | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) $(SDK_CFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
	    -DTIKU_BOARD_ESP32_P4X_FUNCTION_EV_BOARD=1 -Idesktop -Ifoundation/kits/application -Ifoundation/packages/shell/system/desktop \
	    $(addprefix -Ifoundation/kits/,interface support translation storage) -ffunction-sections -fdata-sections \
	    $(filter %.c,$^) $(SDK_LIBRARIES) -Wl,--gc-sections -lm -o $@
.PHONY: bluetooth-settings-test
bluetooth-settings-test: $(BUILD)/test-bluetooth-settings
	$(BUILD)/test-bluetooth-settings
test: bluetooth-settings-test

$(BUILD)/test-network-preferences: tests/test_network_preferences.c desktop/network_preferences.c desktop/network_preferences.h desktop/wifi_icons.h desktop/bridge_os.h \
        foundation/kits/interface/tiku_text_layout_paint.c foundation/kits/application/tiku_app_cursor.c foundation/kits/support/tiku_msg.c $(LIBS) | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) $(SDK_CFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
	    -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -Itests/posix_host -Idesktop -Ifoundation/kits/application -Ifoundation/packages/shell/system/desktop \
	    $(addprefix -Ifoundation/kits/,interface support translation storage) -ffunction-sections -fdata-sections \
	    $(filter %.c,$^) $(SDK_LIBRARIES) -Wl,--gc-sections -lm -o $@
.PHONY: network-preferences-test
network-preferences-test: $(BUILD)/test-network-preferences
	$(BUILD)/test-network-preferences
test: network-preferences-test

$(BUILD)/test-data-sources: tests/test_data_sources.c desktop/data_sources.c desktop/data_sources.h packages/widgets/dengue/dengue_sg.c packages/widgets/dengue/dengue_sg.h bench/fixtures/forecast.json | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -Idesktop $(filter %.c,$^) -lm -o $@
.PHONY: data-sources-test
data-sources-test: $(BUILD)/test-data-sources
	$(BUILD)/test-data-sources
test: data-sources-test

WIFI_CRYPTO_SRCS := $(addprefix $(TIKUOS_ROOT)/tikukits/crypto/, \
    aes128/tiku_kits_crypto_aes128.c gcm/tiku_kits_crypto_gcm.c \
    hmac/tiku_kits_crypto_hmac.c sha256/tiku_kits_crypto_sha256.c)
# The crypto kit's hashes, MACs and ciphers are names for kernel/crypto; the
# random generator and the keys made with it need an entropy source.
WIFI_CRYPTO_SRCS += $(filter-out %_random.c %_keys.c,$(wildcard $(TIKUOS_ROOT)/kernel/crypto/*.c $(TIKUOS_ROOT)/kernel/crypto/sw/*.c))
$(BUILD)/test-timezone-wifi-store: tests/test_timezone_wifi_store.c desktop/timezone.c desktop/timezone.h \
        platform/tikuos/wifi_store.c platform/tikuos/wifi_store.h $(WIFI_CRYPTO_SRCS) | $(BUILD)
	$(CC) -std=gnu11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -DTIKU_KIT_CRYPTO_ENABLE=1 -I$(TIKUOS_ROOT) -Idesktop -Iplatform/tikuos $(filter %.c,$^) -o $@
.PHONY: timezone-wifi-store-test
timezone-wifi-store-test: $(BUILD)/test-timezone-wifi-store
	$(BUILD)/test-timezone-wifi-store
test: timezone-wifi-store-test

$(BUILD)/test-datetime-preferences: tests/test_datetime_preferences.c desktop/datetime_preferences.c \
        desktop/datetime_preferences.h desktop/timezone.c desktop/timezone.h \
        desktop/bridge_os.h desktop/widgets.h foundation/kits/interface/tiku_text_layout_paint.c $(LIBS) | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) $(SDK_CFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
	    -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -Itests/posix_host -Idesktop -Ifoundation/kits/application -Ifoundation/packages/shell/system/desktop \
	    $(addprefix -Ifoundation/kits/,interface support translation storage) -ffunction-sections -fdata-sections \
	    $(filter %.c,$^) $(SDK_LIBRARIES) -Wl,--gc-sections -lm -o $@
.PHONY: datetime-preferences-test
datetime-preferences-test: $(BUILD)/test-datetime-preferences
	$(BUILD)/test-datetime-preferences
test: datetime-preferences-test

$(BUILD)/test-widgets-preferences: tests/test_widgets_preferences.c desktop/widgets_preferences.c \
        desktop/widgets_preferences.h packages/widgets/dengue/dengue_sg.c packages/widgets/dengue/dengue_sg.h \
        desktop/browser_http.c desktop/browser_http.h desktop/browser_filter.c desktop/browser_filter.h \
        foundation/kits/interface/tiku_text_layout_paint.c $(LIBS) | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) $(SDK_CFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
	    -DSURFACE_NET_PREFS=1 -DSURFACE_EXTERNAL_WIDGETS=0 -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -Itests/posix_host -Idesktop -Ifoundation/kits/application -Ifoundation/packages/shell/system/desktop \
	    $(addprefix -Ifoundation/kits/,interface support translation storage) -ffunction-sections -fdata-sections \
	    $(filter %.c,$^) $(SDK_LIBRARIES) -Wl,--gc-sections -lm -o $@
$(BUILD)/test-widgets-preferences-external: tests/test_widgets_preferences.c desktop/widgets_preferences.c \
        desktop/widgets_preferences.h desktop/browser_http.c desktop/browser_http.h desktop/browser_filter.c desktop/browser_filter.h \
        foundation/kits/interface/tiku_text_layout_paint.c $(LIBS) | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) $(SDK_CFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
	    -DSURFACE_NET_PREFS=1 -DSURFACE_RADIO=1 -DSURFACE_EXTERNAL_WIDGETS=1 -fsanitize=address,undefined \
	    -fno-omit-frame-pointer -Itests/posix_host -Idesktop -Ifoundation/kits/application -Ifoundation/packages/shell/system/desktop \
	    $(addprefix -Ifoundation/kits/,interface support translation storage) -ffunction-sections -fdata-sections \
	    $(filter %.c,$^) $(SDK_LIBRARIES) -Wl,--gc-sections -lm -o $@
.PHONY: widgets-preferences-test
widgets-preferences-test: $(BUILD)/test-widgets-preferences $(BUILD)/test-widgets-preferences-external
	$(BUILD)/test-widgets-preferences
	$(BUILD)/test-widgets-preferences-external
test: widgets-preferences-test

LOADABLE_WIDGET_SRCS := $(foreach manifest,$(wildcard packages/widgets/*/*.manifest),$(wildcard $(dir $(manifest))*.c))
$(BUILD)/test-loadable-widgets: packages/widgets/tests/test_loadable_widgets.c $(LOADABLE_WIDGET_SRCS) \
        packages/widgets/widget_sdk_util.h packages/widgets/dengue/dengue_sg.h \
        packages/widgets/flights/flights.h packages/widgets/flights/flights_rain.h \
        packages/widgets/widget_net.h packages/widgets/widget_feed.h \
        packages/widgets/widget_feedlist.h \
        product/include/tiku_app_http.h foundation/kits/translation/tiku_image.c \
        foundation/kits/translation/tiku_inflate.c foundation/kits/translation/tiku_jpeg.c \
        foundation/kits/translation/tiku_png_write.c foundation/kits/translation/tiku_deflate.c \
        foundation/kits/support/tiku_digest.c \
        $(LIBS) | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) $(SDK_CFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
	    -DWSDK_HOST_TEST=1 -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -Ipackages/widgets -Iproduct/include -Idesktop -Ifoundation/kits/application \
	    $(addprefix -Ifoundation/kits/,interface support translation storage) -ffunction-sections -fdata-sections \
	    $(filter %.c,$^) $(SDK_LIBRARIES) -Wl,--gc-sections -lm -o $@
.PHONY: loadable-widgets-test
loadable-widgets-test: $(BUILD)/test-loadable-widgets
	$(BUILD)/test-loadable-widgets
test: loadable-widgets-test

BROWSER_HTML_SRCS := $(addprefix foundation/kits/interface/, \
    tiku_doc.c tiku_doc_paint.c tiku_html_document.c tiku_html_text.c \
    tiku_html_view.c tiku_html_view_event.c tiku_html_view_paint.c \
    tiku_text_layout_paint.c tiku_clipboard.c)
BROWSER_IMAGE_SRCS := desktop/browser_images.c desktop/browser_styles.c \
    $(addprefix foundation/kits/translation/, tiku_image.c tiku_png_write.c \
    tiku_deflate.c tiku_inflate.c tiku_jpeg.c) foundation/kits/support/tiku_digest.c
$(BUILD)/test-browser: tests/test_browser.c desktop/browser.c desktop/browser.h \
        desktop/browser_http.c desktop/browser_http.h desktop/browser_filter.c desktop/browser_filter.h \
        desktop/browser_images.h desktop/browser_styles.h $(BROWSER_IMAGE_SRCS) \
        desktop/rss_feed.c desktop/rss_feed.h $(BROWSER_HTML_SRCS) $(LIBS) | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) $(SDK_CFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
	    -Wno-unused-parameter -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -Idesktop -Ifoundation/kits/application -Ifoundation/packages/shell/system/desktop \
	    $(addprefix -Ifoundation/kits/,interface support translation storage) -ffunction-sections -fdata-sections \
	    $(filter %.c,$^) $(SDK_LIBRARIES) -Wl,--gc-sections -lm -o $@
$(BUILD)/test-browser-filter: tests/test_browser_filter.c desktop/browser_filter.c \
        desktop/browser_filter.h $(BROWSER_HTML_SRCS) $(LIBS) | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) $(SDK_CFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
	    -Wno-unused-parameter -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -Idesktop $(addprefix -Ifoundation/kits/,interface support translation storage) \
	    -ffunction-sections -fdata-sections \
	    $(filter %.c,$^) $(SDK_LIBRARIES) -Wl,--gc-sections -lm -o $@
.PHONY: browser-test
browser-test: $(BUILD)/test-browser $(BUILD)/test-browser-filter
	$(BUILD)/test-browser
	$(BUILD)/test-browser-filter
test: browser-test

$(BUILD)/test-news: tests/test_news.c desktop/news.c desktop/news.h \
        desktop/rss_feed.c desktop/rss_feed.h desktop/browser_http.c desktop/browser_http.h desktop/browser_filter.c desktop/browser_filter.h \
        product/include/tiku_app_http.h foundation/kits/translation/tiku_image.c \
        foundation/kits/translation/tiku_png_write.c foundation/kits/translation/tiku_deflate.c \
        foundation/kits/support/tiku_digest.c \
        foundation/kits/translation/tiku_inflate.c foundation/kits/translation/tiku_jpeg.c \
        foundation/kits/translation/tiku_iconpaint.c $(LIBS) | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) $(SDK_CFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
	    -Wno-unused-parameter -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -Iproduct/include -Idesktop -Ifoundation/kits/application -Ifoundation/packages/shell/system/desktop \
	    $(addprefix -Ifoundation/kits/,interface support translation storage) -ffunction-sections -fdata-sections \
	    $(filter %.c,$^) $(SDK_LIBRARIES) -Wl,--gc-sections -lm -o $@
.PHONY: news-test
news-test: $(BUILD)/test-news
	$(BUILD)/test-news
test: news-test

$(BUILD)/test-news-widget: tests/test_news_widget.c desktop/widgets_news.c desktop/widgets_news.h \
        desktop/news.c desktop/news.h desktop/rss_feed.c desktop/rss_feed.h \
        desktop/browser_http.c desktop/browser_http.h desktop/browser_filter.c desktop/browser_filter.h desktop/widgets_util.h \
        product/include/tiku_app_http.h foundation/kits/translation/tiku_image.c \
        foundation/kits/translation/tiku_png_write.c foundation/kits/translation/tiku_deflate.c \
        foundation/kits/support/tiku_digest.c \
        foundation/kits/translation/tiku_inflate.c foundation/kits/translation/tiku_jpeg.c \
        foundation/kits/translation/tiku_iconpaint.c $(LIBS) | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) $(SDK_CFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
	    -Wno-unused-parameter -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -Iproduct/include -Idesktop -Ifoundation/kits/application -Ifoundation/packages/shell/system/desktop \
	    $(addprefix -Ifoundation/kits/,interface support translation storage) -ffunction-sections -fdata-sections \
	    $(filter %.c,$^) $(SDK_LIBRARIES) -Wl,--gc-sections -lm -o $@
.PHONY: news-widget-test
news-widget-test: $(BUILD)/test-news-widget
	$(BUILD)/test-news-widget
	$(BUILD)/test-news-widget --saved
test: news-widget-test

$(BUILD)/test-weather-widget: tests/test_weather_widget.c desktop/widgets.c desktop/widgets.h \
        desktop/weather_radar.c desktop/weather_radar.h desktop/data_sources.c desktop/data_sources.h \
        product/include/tiku_app_http.h foundation/kits/translation/tiku_image.c \
        foundation/kits/translation/tiku_png_stream.c foundation/kits/translation/tiku_deflate.c \
        foundation/kits/support/tiku_digest.c \
        foundation/kits/translation/tiku_inflate.c foundation/kits/translation/tiku_jpeg.c \
        foundation/kits/translation/tiku_iconpaint.c $(LIBS) | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) $(SDK_CFLAGS) $(CFLAGS) -O1 -std=gnu11 -Wall -Wextra -Werror \
	    -DSURFACE_NET_PREFS=1 -DSURFACE_EXTERNAL_WIDGETS=1 -Wno-unused-parameter -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -Iproduct/include -Idesktop -Ifoundation/kits/application -Ifoundation/packages/shell/system/desktop \
	    $(addprefix -Ifoundation/kits/,interface support translation storage) -ffunction-sections -fdata-sections \
	    $(filter %.c,$^) $(SDK_LIBRARIES) -Wl,--gc-sections -Wl,--wrap=tiku_image_free -lm -o $@
.PHONY: weather-widget-test
weather-widget-test: $(BUILD)/test-weather-widget
	$(BUILD)/test-weather-widget
test: weather-widget-test

$(BUILD)/test-widget-session: tests/test_widget_session.c desktop/widget_session.c desktop/widget_session.h desktop/widgets.h \
        $(LIBS) | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) $(SDK_CFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
	    -Wno-unused-parameter -DSURFACE_NET_PREFS=1 -DSURFACE_RADIO=1 -DSURFACE_EXTERNAL_WIDGETS=1 \
	    -DTIKU_SHELL_PACKAGE_HOST=1 -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -Idesktop -Ifoundation/kits/application -Ifoundation/packages/shell/system/desktop \
	    $(addprefix -Ifoundation/kits/,interface support storage) -ffunction-sections -fdata-sections \
	    $(filter %.c,$^) $(SDK_LIBRARIES) -Wl,--gc-sections -lm -o $@
.PHONY: widget-session-test
widget-session-test: $(BUILD)/test-widget-session
	$(BUILD)/test-widget-session
test: widget-session-test

$(BUILD)/test-app-session: tests/test_app_session.c desktop/app_session.c desktop/app_session.h platform/tikuos/app_worker.h \
        $(addprefix foundation/kits/,application/tiku_remote.c application/tiku_app.c interface/tiku_clipboard.c interface/tiku_dl.c interface/tiku_access.c support/tiku_msg.c) $(LIBS) | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) $(SDK_CFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
	    -Wno-unused-parameter -DTIKU_SHELL_PACKAGE_PROCESSES=1 -DTIKU_REMOTE_PACKET_ONLY=1 \
	    -fsanitize=address,undefined -fno-omit-frame-pointer \
	    -Idesktop -Iplatform/tikuos -Ifoundation/kits/application -Ifoundation/packages/shell/system/desktop \
	    $(addprefix -Ifoundation/kits/,interface support storage device) -ffunction-sections -fdata-sections \
	    $(filter %.c,$^) $(SDK_LIBRARIES) -Wl,--gc-sections -lm -o $@
.PHONY: app-session-test
app-session-test: $(BUILD)/test-app-session
	$(BUILD)/test-app-session
test: app-session-test

# The Deskbar tray's icons, in a build whose widgets are packages and in one
# that holds every widget.  The link drops the table of programs in
# desktop/builtins.c with the entry points it names, which the sanitizer's
# record of globals would keep.
$(BUILD)/test-builtins-tray: private TRAY_WIDGETS := -DSURFACE_EXTERNAL_WIDGETS=1
$(BUILD)/test-builtins-tray-widgets: private TRAY_WIDGETS := -DSURFACE_EXTERNAL_WIDGETS=0
$(BUILD)/test-builtins-tray $(BUILD)/test-builtins-tray-widgets: tests/test_builtins_tray.c desktop/builtins.c \
        tests/builtins_tray/tiku_app_product.h $(LIBS) | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) $(SDK_CFLAGS) $(CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
	    -Wno-unused-parameter -DSURFACE_NET_PREFS=1 -DSURFACE_RADIO=1 $(TRAY_WIDGETS) -DSURFACE_TOUCH_MODE=1 \
	    -DSURFACE_TASK_MANAGER=1 -DSURFACE_PDF=1 -DSURFACE_MUSIC=1 -fsanitize=address,undefined --param asan-globals=0 \
	    -fno-omit-frame-pointer -Itests/builtins_tray -Idesktop -Iproduct/include -Ifoundation/kits/application \
	    -Ifoundation/packages/shell/system/desktop \
	    $(addprefix -Ifoundation/packages/apps/apps/,image shared) \
	    $(addprefix -Ifoundation/kits/,interface support storage media translation device) \
	    -ffunction-sections -fdata-sections \
	    $(filter %.c,$^) $(SDK_LIBRARIES) -Wl,--gc-sections -lm -o $@
.PHONY: builtins-tray-test
builtins-tray-test: $(BUILD)/test-builtins-tray $(BUILD)/test-builtins-tray-widgets
	$(BUILD)/test-builtins-tray
	$(BUILD)/test-builtins-tray-widgets
test: builtins-tray-test

$(BUILD)/test-task-manager-packages: private TASK_MANAGER_CFLAGS := -DSURFACE_APP_PROCESSES=1
$(BUILD)/test-task-manager $(BUILD)/test-task-manager-packages: tests/test_task_manager.c desktop/task_manager.c desktop/task_manager.h desktop/task_snapshot.h $(LIBS) | $(BUILD)
	$(CC) $(MEDIA_INCLUDES) $(SDK_CFLAGS) $(CFLAGS) $(TASK_MANAGER_CFLAGS) -std=gnu11 -Wall -Wextra -Werror \
	    -Idesktop -Ifoundation/kits/application -Ifoundation/packages/shell/system/desktop $(addprefix -Ifoundation/kits/,interface support storage) \
	    -ffunction-sections -fdata-sections $(filter %.c,$^) $(SDK_LIBRARIES) \
	    -Wl,--gc-sections,--wrap=tiku_text_line_draw -lm -o $@
.PHONY: task-manager-test
task-manager-test: $(BUILD)/test-task-manager $(BUILD)/test-task-manager-packages
	$(BUILD)/test-task-manager
	$(BUILD)/test-task-manager-packages
test: task-manager-test
