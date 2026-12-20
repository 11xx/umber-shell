CC ?= gcc
AR ?= ar
NM ?= nm
CC_GCC ?= gcc
CC_CLANG ?= clang
CXX_GXX ?= g++
CXX_CLANGXX ?= clang++
PYTHON ?= python3
PKG_CONFIG ?= pkg-config

export PKG_CONFIG_PATH := $(HOME)/.local/lib/pkgconfig:$(PKG_CONFIG_PATH)

BUILD_DIR := build
VERSION := $(shell cat VERSION)

PREFIX ?= $(HOME)/.local
LIBDIR ?= $(PREFIX)/lib
INCLUDEDIR ?= $(PREFIX)/include
PKGCONFIGDIR ?= $(LIBDIR)/pkgconfig

IS_CLANG := $(findstring clang,$(shell $(CC) --version 2>/dev/null | head -n 1))

C11_COMMON_FLAGS := -std=c11 \
	-Wall -Wextra -Wpedantic -Wshadow -Wconversion \
	-Wstrict-prototypes -Wmissing-prototypes -Wmissing-variable-declarations \
	-Wvla -Wundef -Wcast-qual -Wwrite-strings -Wformat=2 -Wimplicit-fallthrough \
	-Werror

C11_GCC_FLAGS := $(C11_COMMON_FLAGS)
C11_CLANG_FLAGS := $(C11_COMMON_FLAGS) -Wcomma
CPP26_FLAGS := -std=c++26 -Wall -Wextra -Wpedantic -Werror

INC_FLAGS := -Iinclude
UMBER_CFLAGS := $(shell $(PKG_CONFIG) --cflags umber)
UMBER_LIBS := $(shell $(PKG_CONFIG) --static --libs umber)
UMBER_LIBDIR := $(shell $(PKG_CONFIG) --variable=libdir umber)
UMBER_HOST_LIBS := -L$(UMBER_LIBDIR) -lumber_cpu -lumber_gate -lumber_material_ref $(UMBER_LIBS)
GISHUR_CFLAGS := $(shell $(PKG_CONFIG) --cflags gishur)
GISHUR_LIBS := $(shell $(PKG_CONFIG) --static --libs gishur)
SDL3_CFLAGS := $(shell $(PKG_CONFIG) --cflags sdl3)
SDL3_LIBS := $(shell $(PKG_CONFIG) --libs sdl3)

HAVE_FONTCONFIG := $(shell $(PKG_CONFIG) --exists fontconfig && echo 1 || echo 0)
FONTCONFIG_CFLAGS := $(if $(filter 1,$(HAVE_FONTCONFIG)),-DUSH_HAVE_FONTCONFIG=1 $(shell $(PKG_CONFIG) --cflags fontconfig),-DUSH_HAVE_FONTCONFIG=0)
FONTCONFIG_LIBS := $(if $(filter 1,$(HAVE_FONTCONFIG)),$(shell $(PKG_CONFIG) --libs fontconfig),)

HAVE_SDBUS := $(shell $(PKG_CONFIG) --exists libsystemd && echo 1 || echo 0)
SDBUS_CFLAGS := $(if $(filter 1,$(HAVE_SDBUS)),-DUSH_HAVE_SDBUS=1 $(shell $(PKG_CONFIG) --cflags libsystemd),-DUSH_HAVE_SDBUS=0)
SDBUS_LIBS := $(if $(filter 1,$(HAVE_SDBUS)),$(shell $(PKG_CONFIG) --libs libsystemd),)

HAVE_ATSPI := $(if $(filter 1,$(HAVE_SDBUS)),$(shell $(PKG_CONFIG) --exists atspi-2 && echo 1 || echo 0),0)
ATSPI_CFLAGS := $(if $(filter 1,$(HAVE_ATSPI)),-DUSH_HAVE_ATSPI=1 $(patsubst -I%,-isystem%,$(shell $(PKG_CONFIG) --cflags atspi-2)),-DUSH_HAVE_ATSPI=0)

PNG_CFLAGS := $(shell $(PKG_CONFIG) --cflags libpng)
PNG_LIBS := $(shell $(PKG_CONFIG) --libs libpng)
JPEG_CFLAGS := $(shell $(PKG_CONFIG) --cflags libjpeg)
JPEG_LIBS := $(shell $(PKG_CONFIG) --libs libjpeg)

HAVE_WEBP := $(shell $(PKG_CONFIG) --exists libwebp && echo 1 || echo 0)
WEBP_CFLAGS := $(if $(filter 1,$(HAVE_WEBP)),-DUSH_HAVE_WEBP=1 $(shell $(PKG_CONFIG) --cflags libwebp),-DUSH_HAVE_WEBP=0)
WEBP_LIBS := $(if $(filter 1,$(HAVE_WEBP)),$(shell $(PKG_CONFIG) --libs libwebp),)

HAVE_JSON_C := $(shell $(PKG_CONFIG) --exists json-c && echo 1 || echo 0)
JSON_C_CFLAGS := -DUSH_HAVE_JSON_C=$(HAVE_JSON_C) $(if $(filter 1,$(HAVE_JSON_C)),$(shell $(PKG_CONFIG) --cflags json-c),)
JSON_C_LIBS := $(if $(filter 1,$(HAVE_JSON_C)),$(shell $(PKG_CONFIG) --libs json-c),)

HAVE_WAYLAND_SERVER := $(shell $(PKG_CONFIG) --exists wayland-server && echo 1 || echo 0)
WL_SERVER_CFLAGS := $(if $(filter 1,$(HAVE_WAYLAND_SERVER)),$(shell $(PKG_CONFIG) --cflags wayland-server),)
WL_SERVER_LIBS := $(if $(filter 1,$(HAVE_WAYLAND_SERVER)),$(shell $(PKG_CONFIG) --libs wayland-server),)

HAVE_JXL := $(shell $(PKG_CONFIG) --exists libjxl && echo 1 || echo 0)
JXL_SONAME := $(if $(filter 1,$(HAVE_JXL)),$(shell s="$$(readelf -d "$$($(PKG_CONFIG) --variable=libdir libjxl)/libjxl.so" 2>/dev/null | sed -n 's/.*SONAME.*\[\(.*\)\].*/\1/p' | head -n 1)"; echo "$${s:-libjxl.so}"),)
JXL_CFLAGS := $(if $(filter 1,$(HAVE_JXL)),-DUSH_HAVE_JXL=1 -DUSH_JXL_SONAME=\"$(JXL_SONAME)\" $(shell $(PKG_CONFIG) --cflags libjxl),-DUSH_HAVE_JXL=0)
JXL_TEST_LIBS := $(if $(filter 1,$(HAVE_JXL)),$(shell $(PKG_CONFIG) --libs libjxl),)

PC_OPT_REQUIRES := $(strip \
	$(if $(filter 1,$(HAVE_FONTCONFIG)),fontconfig) \
	$(if $(filter 1,$(HAVE_SDBUS)),libsystemd) \
	$(if $(filter 1,$(HAVE_JSON_C)),json-c) \
	$(if $(filter 1,$(HAVE_WEBP)),libwebp))

CONTROLS_CFLAGS := $(INC_FLAGS) $(UMBER_CFLAGS) $(GISHUR_CFLAGS)
PLAT_CFLAGS := $(INC_FLAGS) $(JSON_C_CFLAGS) $(UMBER_CFLAGS) $(FONTCONFIG_CFLAGS) $(SDBUS_CFLAGS) $(ATSPI_CFLAGS)
MEDIA_CFLAGS := $(INC_FLAGS) $(UMBER_CFLAGS) $(PNG_CFLAGS) $(JPEG_CFLAGS) $(WEBP_CFLAGS) $(JXL_CFLAGS)
DSL_CFLAGS := $(INC_FLAGS)
HOST_CFLAGS := $(INC_FLAGS) $(UMBER_CFLAGS) $(GISHUR_CFLAGS) $(SDL3_CFLAGS) $(PNG_CFLAGS)

ALL_LIBS_LDFLAGS := $(UMBER_HOST_LIBS) $(GISHUR_LIBS) $(SDL3_LIBS) $(FONTCONFIG_LIBS) $(SDBUS_LIBS) $(JSON_C_LIBS) $(PNG_LIBS) $(JPEG_LIBS) $(WEBP_LIBS) -lm -pthread -ldl

BASE_CFLAGS := $(strip $(CFLAGS) $(C11_COMMON_FLAGS) $(if $(IS_CLANG),-Wcomma) -O2)

PUB_HEADERS := include/umber-shell/common.h include/umber-shell/controls.h \
	include/umber-shell/plat.h include/umber-shell/media.h include/umber-shell/dsl.h \
	include/umber-shell/host.h include/umber-shell/host_testing.h \
	include/umber-shell/layer.h \
	include/umber-shell/access.h include/umber-shell/atspi.h
PUB_HEADERS += include/umber-shell/protocol.h

CONTROLS_SRCS := src/controls/ush_text_input.c src/controls/ush_text_area.c src/controls/ush_password.c src/controls/ush_scroll.c \
	src/controls/ush_selection.c src/controls/ush_table_columns.c src/controls/ush_forms.c \
	src/controls/ush_marquee.c src/controls/ush_overlay.c src/controls/ush_tooltip.c \
	src/controls/ush_toast.c src/controls/ush_focus.c
PLAT_SRCS := src/plat/ush_sha256.c src/plat/ush_xdg.c src/plat/ush_state_file.c \
	src/plat/ush_portal.c src/plat/ush_tray.c src/plat/ush_fonts.c src/plat/ush_atspi.c
PLAT_SRCS += src/plat/ush_protocol.c
MEDIA_SRCS := src/media/ush_image_decode.c src/media/ush_image_bmp_gif.c \
	src/media/ush_image_resample.c src/media/ush_cover_cache.c
DSL_SRCS := src/dsl/ush_dsl_color.c src/dsl/ush_dsl.c src/dsl/ush_dsl_format.c
HOST_SRCS := src/host/ush_desktop.c src/host/ush_host.c src/host/ush_render_thread.c \
	src/host/ush_events.c src/host/ush_see_through.c \
	src/host/ush_layer_proto.c src/host/ush_layer_input.c src/host/ush_layer.c src/host/ush_layer_capture.c \
	src/host/ush_layer_cpu.c \
	src/host/ush_studio_window.c

OBJ_DIR := $(BUILD_DIR)/obj
CONTROLS_OBJS := $(patsubst %.c,$(OBJ_DIR)/%.o,$(CONTROLS_SRCS))
PLAT_OBJS := $(patsubst %.c,$(OBJ_DIR)/%.o,$(PLAT_SRCS))
MEDIA_OBJS := $(patsubst %.c,$(OBJ_DIR)/%.o,$(MEDIA_SRCS))
DSL_OBJS := $(patsubst %.c,$(OBJ_DIR)/%.o,$(DSL_SRCS))
HOST_OBJS := $(patsubst %.c,$(OBJ_DIR)/%.o,$(HOST_SRCS))

ARCHIVES := $(BUILD_DIR)/libush_controls.a $(BUILD_DIR)/libush_plat.a \
	$(BUILD_DIR)/libush_media.a $(BUILD_DIR)/libush_dsl.a $(BUILD_DIR)/libush_host.a

.PHONY: FORCE all libs install clean test test-p2 sanitized check-style check-clang check-cpp26 check-install check

all: libs $(BUILD_DIR)/umber-shell.pc $(BUILD_DIR)/umber-shell-host.pc

libs: $(ARCHIVES)

$(BUILD_DIR):
	@mkdir -p $(BUILD_DIR)

$(OBJ_DIR)/src/controls/%.o: src/controls/%.c $(PUB_HEADERS) src/controls/ush_controls_internal.h
	@mkdir -p $(dir $@)
	$(CC) $(BASE_CFLAGS) $(CONTROLS_CFLAGS) -c $< -o $@

$(OBJ_DIR)/src/plat/%.o: src/plat/%.c $(PUB_HEADERS) src/plat/ush_plat_internal.h
	@mkdir -p $(dir $@)
	$(CC) $(BASE_CFLAGS) $(PLAT_CFLAGS) -c $< -o $@

$(OBJ_DIR)/src/media/%.o: src/media/%.c $(PUB_HEADERS) src/media/ush_media_internal.h
	@mkdir -p $(dir $@)
	$(CC) $(BASE_CFLAGS) $(MEDIA_CFLAGS) -c $< -o $@

$(OBJ_DIR)/src/dsl/%.o: src/dsl/%.c $(PUB_HEADERS) src/dsl/ush_dsl_internal.h
	@mkdir -p $(dir $@)
	$(CC) $(BASE_CFLAGS) $(DSL_CFLAGS) -c $< -o $@

$(OBJ_DIR)/src/host/%.o: src/host/%.c $(PUB_HEADERS) src/host/ush_host_internal.h src/host/ush_layer_internal.h
	@mkdir -p $(dir $@)
	$(CC) $(BASE_CFLAGS) $(HOST_CFLAGS) -c $< -o $@

$(BUILD_DIR)/libush_controls.a: $(CONTROLS_OBJS) | $(BUILD_DIR)
	rm -f $@
	$(AR) rcs $@ $^

$(BUILD_DIR)/libush_plat.a: $(PLAT_OBJS) | $(BUILD_DIR)
	rm -f $@
	$(AR) rcs $@ $^

$(BUILD_DIR)/libush_media.a: $(MEDIA_OBJS) | $(BUILD_DIR)
	rm -f $@
	$(AR) rcs $@ $^

$(BUILD_DIR)/libush_dsl.a: $(DSL_OBJS) | $(BUILD_DIR)
	rm -f $@
	$(AR) rcs $@ $^

$(BUILD_DIR)/libush_host.a: $(HOST_OBJS) | $(BUILD_DIR)
	rm -f $@
	$(AR) rcs $@ $^

PC_LIBDIR = $(patsubst $(PREFIX)/%,$${prefix}/%,$(LIBDIR))
PC_INCLUDEDIR = $(patsubst $(PREFIX)/%,$${prefix}/%,$(INCLUDEDIR))
$(BUILD_DIR)/umber-shell.pc: umber-shell.pc.in VERSION FORCE | $(BUILD_DIR)
	sed -e 's|@PREFIX@|$(PREFIX)|g' \
	    -e 's|@LIBDIR@|$(PC_LIBDIR)|g' \
	    -e 's|@INCLUDEDIR@|$(PC_INCLUDEDIR)|g' \
	    -e 's|@VERSION@|$(VERSION)|g' \
	    -e 's|@PC_OPT_REQUIRES@|$(PC_OPT_REQUIRES)|g' "$<" > "$@"

$(BUILD_DIR)/umber-shell-host.pc: umber-shell-host.pc.in VERSION FORCE | $(BUILD_DIR)
	sed -e 's|@PREFIX@|$(PREFIX)|g' \
	    -e 's|@LIBDIR@|$(PC_LIBDIR)|g' \
	    -e 's|@INCLUDEDIR@|$(PC_INCLUDEDIR)|g' \
	    -e 's|@VERSION@|$(VERSION)|g' "$<" > "$@"

install: $(ARCHIVES) $(BUILD_DIR)/umber-shell.pc $(BUILD_DIR)/umber-shell-host.pc
	install -d "$(DESTDIR)$(INCLUDEDIR)/umber-shell" "$(DESTDIR)$(LIBDIR)" "$(DESTDIR)$(PKGCONFIGDIR)"
	install -m 644 $(PUB_HEADERS) "$(DESTDIR)$(INCLUDEDIR)/umber-shell/"
	install -m 644 $(ARCHIVES) "$(DESTDIR)$(LIBDIR)/"
	install -m 644 $(BUILD_DIR)/umber-shell.pc "$(DESTDIR)$(PKGCONFIGDIR)/umber-shell.pc"
	install -m 644 $(BUILD_DIR)/umber-shell-host.pc "$(DESTDIR)$(PKGCONFIGDIR)/umber-shell-host.pc"

P0_WRAP_FLAGS := -Wl,--wrap=umber_finish -Wl,--wrap=umber_draw \
	-Wl,--wrap=umber_target_close -Wl,--wrap=umber_target_resize \
	-Wl,--wrap=umber_query_backend_info -Wl,--wrap=umber_vulkan_window_presented \
	-Wl,--wrap=umber_cpu_draw
P1_WRAP_FLAGS := -Wl,--wrap=umber_draw -Wl,--wrap=umber_target_resize \
	-Wl,--wrap=umber_query_backend_info \
	-Wl,--wrap=umber_vulkan_window_presented -Wl,--wrap=umber_vulkan_window_busy \
	-Wl,--wrap=umber_cpu_draw -Wl,--wrap=umber_cpu_set_image \
	-Wl,--wrap=umber_cpu_drop_image -Wl,--wrap=umber_image \
	-Wl,--wrap=umber_image_drop -Wl,--wrap=SDL_RunOnMainThread \
	-Wl,--wrap=ush_host_schedule_sdl_teardown
P1_OOM_WRAP_FLAGS := -DUSH_TEST_WRAP_ALLOC=1 -Wl,--wrap=malloc -Wl,--wrap=calloc -Wl,--wrap=realloc
P2_WRAP_FLAGS := -Wl,--wrap=SDL_GetWindowFlags -Wl,--wrap=SDL_RestoreWindow -Wl,--wrap=SDL_RaiseWindow \
	-Wl,--wrap=SDL_CreateWindow -Wl,--wrap=ush_see_through_open -Wl,--wrap=ush_see_through_close \
	-Wl,--wrap=ush_see_through_attach -Wl,--wrap=ush_see_through_state_get -Wl,--wrap=ush_see_through_update \
	-Wl,--wrap=umber_vulkan_open -Wl,--wrap=umber_window_target -Wl,--wrap=umber_vulkan_window_alpha \
	-Wl,--wrap=umber_prepare -Wl,--wrap=umber_draw

test: $(ARCHIVES) | $(BUILD_DIR)
	$(CC_GCC) $(C11_GCC_FLAGS) -O2 $(CONTROLS_CFLAGS) tests/test_controls.c $(BUILD_DIR)/libush_controls.a $(UMBER_LIBS) $(GISHUR_LIBS) -lm -pthread -o $(BUILD_DIR)/test_controls
	$(BUILD_DIR)/test_controls
	$(CC_GCC) $(C11_GCC_FLAGS) -O2 $(CONTROLS_CFLAGS) tests/test_text_area.c $(BUILD_DIR)/libush_controls.a $(UMBER_LIBS) $(GISHUR_LIBS) -lm -pthread -o $(BUILD_DIR)/test_text_area
	$(BUILD_DIR)/test_text_area
	$(CC_GCC) $(C11_GCC_FLAGS) -O2 $(CONTROLS_CFLAGS) $(P1_OOM_WRAP_FLAGS) tests/test_controls_p2.c $(BUILD_DIR)/libush_controls.a $(UMBER_LIBS) $(GISHUR_LIBS) -lm -pthread -o $(BUILD_DIR)/test_controls_p2
	$(BUILD_DIR)/test_controls_p2
	$(CC_GCC) $(C11_GCC_FLAGS) -O2 $(PLAT_CFLAGS) tests/test_plat.c $(BUILD_DIR)/libush_plat.a $(UMBER_LIBS) $(FONTCONFIG_LIBS) $(SDBUS_LIBS) $(JSON_C_LIBS) -lm -pthread -ldl -o $(BUILD_DIR)/test_plat
	$(BUILD_DIR)/test_plat
ifeq ($(HAVE_JSON_C),1)
	$(CC_GCC) $(C11_GCC_FLAGS) -O2 $(PLAT_CFLAGS) tests/test_protocol.c $(BUILD_DIR)/libush_plat.a $(JSON_C_LIBS) -lm -o $(BUILD_DIR)/test_protocol
	$(BUILD_DIR)/test_protocol
endif
	$(CC_GCC) $(C11_GCC_FLAGS) -O2 $(MEDIA_CFLAGS) tests/test_media.c $(BUILD_DIR)/libush_media.a $(UMBER_LIBS) $(PNG_LIBS) $(JPEG_LIBS) $(WEBP_LIBS) $(JXL_TEST_LIBS) -lm -pthread -ldl -o $(BUILD_DIR)/test_media
	$(BUILD_DIR)/test_media
	$(CC_GCC) $(C11_GCC_FLAGS) -O2 $(DSL_CFLAGS) tests/test_dsl.c $(BUILD_DIR)/libush_dsl.a -lm -o $(BUILD_DIR)/test_dsl
	$(BUILD_DIR)/test_dsl
	$(CC_GCC) $(C11_GCC_FLAGS) -O2 $(HOST_CFLAGS) $(PLAT_CFLAGS) $(MEDIA_CFLAGS) tests/test_host.c $(BUILD_DIR)/libush_host.a $(BUILD_DIR)/libush_plat.a $(BUILD_DIR)/libush_media.a $(UMBER_HOST_LIBS) $(SDL3_LIBS) $(FONTCONFIG_LIBS) $(SDBUS_LIBS) $(JSON_C_LIBS) $(PNG_LIBS) $(JPEG_LIBS) $(WEBP_LIBS) -lm -pthread -ldl -o $(BUILD_DIR)/test_host
	$(BUILD_DIR)/test_host
	$(CC_GCC) $(C11_GCC_FLAGS) -O2 $(HOST_CFLAGS) $(PLAT_CFLAGS) $(MEDIA_CFLAGS) tests/test_host_p0.c $(BUILD_DIR)/libush_host.a $(BUILD_DIR)/libush_plat.a $(BUILD_DIR)/libush_media.a $(UMBER_HOST_LIBS) $(SDL3_LIBS) $(FONTCONFIG_LIBS) $(SDBUS_LIBS) $(JSON_C_LIBS) $(PNG_LIBS) $(JPEG_LIBS) $(WEBP_LIBS) $(P0_WRAP_FLAGS) -lm -pthread -ldl -o $(BUILD_DIR)/test_host_p0
	$(BUILD_DIR)/test_host_p0
	$(CC_GCC) $(C11_GCC_FLAGS) -O2 $(HOST_CFLAGS) $(PLAT_CFLAGS) $(MEDIA_CFLAGS) tests/test_host_p1.c $(BUILD_DIR)/libush_host.a $(BUILD_DIR)/libush_plat.a $(BUILD_DIR)/libush_media.a $(UMBER_HOST_LIBS) $(SDL3_LIBS) $(FONTCONFIG_LIBS) $(SDBUS_LIBS) $(JSON_C_LIBS) $(PNG_LIBS) $(JPEG_LIBS) $(WEBP_LIBS) $(P1_WRAP_FLAGS) $(P1_OOM_WRAP_FLAGS) -lm -pthread -ldl -o $(BUILD_DIR)/test_host_p1
	$(BUILD_DIR)/test_host_p1
ifeq ($(HAVE_WAYLAND_SERVER),1)
	$(CC_GCC) $(C11_GCC_FLAGS) -O2 $(HOST_CFLAGS) -DUSH_HAVE_WAYLAND_SERVER=1 $(WL_SERVER_CFLAGS) tests/test_layer.c $(BUILD_DIR)/libush_host.a $(UMBER_HOST_LIBS) $(SDL3_LIBS) $(PNG_LIBS) $(WL_SERVER_LIBS) -lm -pthread -ldl -o $(BUILD_DIR)/test_layer
else
	$(CC_GCC) $(C11_GCC_FLAGS) -O2 $(HOST_CFLAGS) tests/test_layer.c $(BUILD_DIR)/libush_host.a $(UMBER_HOST_LIBS) $(SDL3_LIBS) $(PNG_LIBS) -lm -pthread -ldl -o $(BUILD_DIR)/test_layer
endif
	$(BUILD_DIR)/test_layer
ifeq ($(HAVE_WAYLAND_SERVER),1)
	$(CC_GCC) $(C11_GCC_FLAGS) -O2 $(HOST_CFLAGS) $(CONTROLS_CFLAGS) $(WL_SERVER_CFLAGS) tests/test_layer_cpu.c $(BUILD_DIR)/libush_host.a $(BUILD_DIR)/libush_controls.a $(UMBER_HOST_LIBS) $(GISHUR_LIBS) $(WL_SERVER_LIBS) -lm -pthread -ldl -o $(BUILD_DIR)/test_layer_cpu
	$(BUILD_DIR)/test_layer_cpu
	$(CC_GCC) $(C11_GCC_FLAGS) -O2 $(HOST_CFLAGS) $(CONTROLS_CFLAGS) $(WL_SERVER_CFLAGS) tests/test_layer_capture.c $(BUILD_DIR)/libush_host.a $(BUILD_DIR)/libush_controls.a $(UMBER_HOST_LIBS) $(GISHUR_LIBS) $(WL_SERVER_LIBS) -lm -pthread -ldl -o $(BUILD_DIR)/test_layer_capture
	$(BUILD_DIR)/test_layer_capture
endif
	$(MAKE) --no-print-directory CC="$(CC_GCC)" test-p2

test-p2: $(BUILD_DIR)/libush_host.a $(BUILD_DIR)/libush_plat.a
	$(CC) $(BASE_CFLAGS) $(PLAT_CFLAGS) tests/test_plat_p2.c $(BUILD_DIR)/libush_plat.a $(UMBER_LIBS) $(FONTCONFIG_LIBS) $(SDBUS_LIBS) $(JSON_C_LIBS) -lm -pthread -ldl -o $(BUILD_DIR)/test_plat_p2
	@if command -v dbus-run-session >/dev/null 2>&1; then \
		USH_TEST_PRIVATE_PORTAL_BUS=1 dbus-run-session -- $(BUILD_DIR)/test_plat_p2; \
	else \
		$(BUILD_DIR)/test_plat_p2; \
	fi
	$(CC) $(BASE_CFLAGS) $(HOST_CFLAGS) tests/test_host_p2.c $(BUILD_DIR)/libush_host.a $(UMBER_HOST_LIBS) $(SDL3_LIBS) $(PNG_LIBS) $(P2_WRAP_FLAGS) -lm -pthread -ldl -o $(BUILD_DIR)/test_host_p2
	$(BUILD_DIR)/test_host_p2

SAN_FLAGS := -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer

sanitized: | $(BUILD_DIR)
	$(CC_CLANG) $(C11_CLANG_FLAGS) $(SAN_FLAGS) $(CONTROLS_CFLAGS) $(CONTROLS_SRCS) tests/test_controls.c $(UMBER_LIBS) $(GISHUR_LIBS) -lm -pthread -o $(BUILD_DIR)/test_controls_asan
	$(BUILD_DIR)/test_controls_asan
	$(CC_CLANG) $(C11_CLANG_FLAGS) $(SAN_FLAGS) $(CONTROLS_CFLAGS) $(CONTROLS_SRCS) tests/test_text_area.c $(UMBER_LIBS) $(GISHUR_LIBS) -lm -pthread -o $(BUILD_DIR)/test_text_area_asan
	$(BUILD_DIR)/test_text_area_asan
	$(CC_CLANG) $(C11_CLANG_FLAGS) $(SAN_FLAGS) $(CONTROLS_CFLAGS) $(CONTROLS_SRCS) tests/test_controls_p2.c $(UMBER_LIBS) $(GISHUR_LIBS) -lm -pthread -o $(BUILD_DIR)/test_controls_p2_asan
	$(BUILD_DIR)/test_controls_p2_asan
	$(CC_CLANG) $(C11_CLANG_FLAGS) $(SAN_FLAGS) $(PLAT_CFLAGS) $(PLAT_SRCS) tests/test_plat.c $(UMBER_LIBS) $(FONTCONFIG_LIBS) $(SDBUS_LIBS) $(JSON_C_LIBS) -lm -pthread -ldl -o $(BUILD_DIR)/test_plat_asan
	$(BUILD_DIR)/test_plat_asan
ifeq ($(HAVE_JSON_C),1)
	$(CC_CLANG) $(C11_CLANG_FLAGS) $(SAN_FLAGS) $(PLAT_CFLAGS) tests/test_protocol.c src/plat/ush_protocol.c $(JSON_C_LIBS) -lm -o $(BUILD_DIR)/test_protocol_asan
	$(BUILD_DIR)/test_protocol_asan
endif
	$(CC_CLANG) $(C11_CLANG_FLAGS) $(SAN_FLAGS) $(MEDIA_CFLAGS) $(MEDIA_SRCS) tests/test_media.c $(UMBER_LIBS) $(PNG_LIBS) $(JPEG_LIBS) $(WEBP_LIBS) $(JXL_TEST_LIBS) -lm -pthread -ldl -o $(BUILD_DIR)/test_media_asan
	$(BUILD_DIR)/test_media_asan
	$(CC_CLANG) $(C11_CLANG_FLAGS) $(SAN_FLAGS) $(DSL_CFLAGS) $(DSL_SRCS) tests/test_dsl.c -lm -o $(BUILD_DIR)/test_dsl_asan
	$(BUILD_DIR)/test_dsl_asan
ifeq ($(HAVE_WAYLAND_SERVER),1)
	$(CC_CLANG) $(C11_CLANG_FLAGS) $(SAN_FLAGS) $(HOST_CFLAGS) -DUSH_HAVE_WAYLAND_SERVER=1 $(WL_SERVER_CFLAGS) src/host/ush_layer_proto.c src/host/ush_layer_input.c src/host/ush_layer.c src/host/ush_layer_capture.c src/host/ush_layer_cpu.c tests/test_layer.c $(UMBER_HOST_LIBS) $(WL_SERVER_LIBS) -lm -pthread -ldl -o $(BUILD_DIR)/test_layer_asan
else
	$(CC_CLANG) $(C11_CLANG_FLAGS) $(SAN_FLAGS) $(HOST_CFLAGS) src/host/ush_layer_proto.c src/host/ush_layer_input.c src/host/ush_layer.c src/host/ush_layer_capture.c src/host/ush_layer_cpu.c tests/test_layer.c $(UMBER_HOST_LIBS) -lm -pthread -ldl -o $(BUILD_DIR)/test_layer_asan
endif
	ASAN_OPTIONS="detect_leaks=1" $(BUILD_DIR)/test_layer_asan
ifeq ($(HAVE_WAYLAND_SERVER),1)
	$(CC_CLANG) $(C11_CLANG_FLAGS) $(SAN_FLAGS) $(HOST_CFLAGS) $(CONTROLS_CFLAGS) $(WL_SERVER_CFLAGS) src/host/ush_layer_proto.c src/host/ush_layer_input.c src/host/ush_layer.c src/host/ush_layer_capture.c src/host/ush_layer_cpu.c $(CONTROLS_SRCS) tests/test_layer_cpu.c $(UMBER_HOST_LIBS) $(GISHUR_LIBS) $(WL_SERVER_LIBS) -lm -pthread -ldl -o $(BUILD_DIR)/test_layer_cpu_asan
	ASAN_OPTIONS="detect_leaks=1" $(BUILD_DIR)/test_layer_cpu_asan
	$(CC_CLANG) $(C11_CLANG_FLAGS) $(SAN_FLAGS) $(HOST_CFLAGS) $(CONTROLS_CFLAGS) $(WL_SERVER_CFLAGS) src/host/ush_layer_proto.c src/host/ush_layer_input.c src/host/ush_layer.c src/host/ush_layer_capture.c src/host/ush_layer_cpu.c $(CONTROLS_SRCS) tests/test_layer_capture.c $(UMBER_HOST_LIBS) $(GISHUR_LIBS) $(WL_SERVER_LIBS) -lm -pthread -ldl -o $(BUILD_DIR)/test_layer_capture_asan
	ASAN_OPTIONS="detect_leaks=1" $(BUILD_DIR)/test_layer_capture_asan
endif
	$(CC_CLANG) $(C11_CLANG_FLAGS) $(SAN_FLAGS) $(HOST_CFLAGS) $(PLAT_CFLAGS) $(MEDIA_CFLAGS) $(HOST_SRCS) $(PLAT_SRCS) $(MEDIA_SRCS) tests/test_host.c $(UMBER_HOST_LIBS) $(SDL3_LIBS) $(FONTCONFIG_LIBS) $(SDBUS_LIBS) $(JSON_C_LIBS) $(PNG_LIBS) $(JPEG_LIBS) $(WEBP_LIBS) -lm -pthread -ldl -o $(BUILD_DIR)/test_host_asan
	$(CC_CLANG) $(C11_CLANG_FLAGS) $(SAN_FLAGS) $(HOST_CFLAGS) $(PLAT_CFLAGS) $(MEDIA_CFLAGS) $(HOST_SRCS) $(PLAT_SRCS) $(MEDIA_SRCS) tests/test_host_p0.c $(UMBER_HOST_LIBS) $(SDL3_LIBS) $(FONTCONFIG_LIBS) $(SDBUS_LIBS) $(JSON_C_LIBS) $(PNG_LIBS) $(JPEG_LIBS) $(WEBP_LIBS) $(P0_WRAP_FLAGS) -lm -pthread -ldl -o $(BUILD_DIR)/test_host_p0_asan
	$(CC_CLANG) $(C11_CLANG_FLAGS) $(SAN_FLAGS) $(HOST_CFLAGS) $(PLAT_CFLAGS) $(MEDIA_CFLAGS) $(HOST_SRCS) $(PLAT_SRCS) $(MEDIA_SRCS) tests/test_host_p1.c $(UMBER_HOST_LIBS) $(SDL3_LIBS) $(FONTCONFIG_LIBS) $(SDBUS_LIBS) $(JSON_C_LIBS) $(PNG_LIBS) $(JPEG_LIBS) $(WEBP_LIBS) $(P1_WRAP_FLAGS) -lm -pthread -ldl -o $(BUILD_DIR)/test_host_p1_asan
	@set -e; \
	lvp_icd="$$(ls /usr/share/vulkan/icd.d/lvp_icd*.json 2>/dev/null | head -n 1)"; \
	if [ -n "$$lvp_icd" ]; then \
		VK_DRIVER_FILES="$$lvp_icd" USH_PIN_VK_ICD="libvulkan_lvp.so" ASAN_OPTIONS="detect_leaks=1" $(BUILD_DIR)/test_host_asan && \
		VK_DRIVER_FILES="$$lvp_icd" USH_PIN_VK_ICD="libvulkan_lvp.so" ASAN_OPTIONS="detect_leaks=1" $(BUILD_DIR)/test_host_p0_asan && \
		VK_DRIVER_FILES="$$lvp_icd" USH_PIN_VK_ICD="libvulkan_lvp.so" ASAN_OPTIONS="detect_leaks=1" $(BUILD_DIR)/test_host_p1_asan; \
	else \
		ASAN_OPTIONS="detect_leaks=1" $(BUILD_DIR)/test_host_asan && \
		ASAN_OPTIONS="detect_leaks=1" $(BUILD_DIR)/test_host_p0_asan && \
		ASAN_OPTIONS="detect_leaks=1" $(BUILD_DIR)/test_host_p1_asan; \
	fi

check-clang: | $(BUILD_DIR)
	$(MAKE) --no-print-directory CC="$(CC_CLANG)" BUILD_DIR="$(BUILD_DIR)/clang" libs
	NM="$(NM)" $(PYTHON) scripts/check-style.py --archives $(BUILD_DIR)/clang/libush_controls.a $(BUILD_DIR)/clang/libush_plat.a $(BUILD_DIR)/clang/libush_media.a $(BUILD_DIR)/clang/libush_dsl.a $(BUILD_DIR)/clang/libush_host.a
	$(CC_CLANG) $(C11_CLANG_FLAGS) -O2 $(CONTROLS_CFLAGS) tests/test_controls.c $(BUILD_DIR)/clang/libush_controls.a $(UMBER_LIBS) $(GISHUR_LIBS) -lm -pthread -o $(BUILD_DIR)/clang/test_controls
	$(BUILD_DIR)/clang/test_controls
	$(CC_CLANG) $(C11_CLANG_FLAGS) -O2 $(CONTROLS_CFLAGS) tests/test_text_area.c $(BUILD_DIR)/clang/libush_controls.a $(UMBER_LIBS) $(GISHUR_LIBS) -lm -pthread -o $(BUILD_DIR)/clang/test_text_area
	$(BUILD_DIR)/clang/test_text_area
	$(CC_CLANG) $(C11_CLANG_FLAGS) -O2 $(CONTROLS_CFLAGS) $(P1_OOM_WRAP_FLAGS) tests/test_controls_p2.c $(BUILD_DIR)/clang/libush_controls.a $(UMBER_LIBS) $(GISHUR_LIBS) -lm -pthread -o $(BUILD_DIR)/clang/test_controls_p2
	$(BUILD_DIR)/clang/test_controls_p2
	$(CC_CLANG) $(C11_CLANG_FLAGS) -O2 $(PLAT_CFLAGS) tests/test_plat.c $(BUILD_DIR)/clang/libush_plat.a $(UMBER_LIBS) $(FONTCONFIG_LIBS) $(SDBUS_LIBS) $(JSON_C_LIBS) -lm -pthread -ldl -o $(BUILD_DIR)/clang/test_plat
	$(BUILD_DIR)/clang/test_plat
ifeq ($(HAVE_JSON_C),1)
	$(CC_CLANG) $(C11_CLANG_FLAGS) -O2 $(PLAT_CFLAGS) tests/test_protocol.c $(BUILD_DIR)/clang/libush_plat.a $(JSON_C_LIBS) -lm -o $(BUILD_DIR)/clang/test_protocol
	$(BUILD_DIR)/clang/test_protocol
endif
	$(CC_CLANG) $(C11_CLANG_FLAGS) -O2 $(MEDIA_CFLAGS) tests/test_media.c $(BUILD_DIR)/clang/libush_media.a $(UMBER_LIBS) $(PNG_LIBS) $(JPEG_LIBS) $(WEBP_LIBS) $(JXL_TEST_LIBS) -lm -pthread -ldl -o $(BUILD_DIR)/clang/test_media
	$(BUILD_DIR)/clang/test_media
	$(CC_CLANG) $(C11_CLANG_FLAGS) -O2 $(DSL_CFLAGS) tests/test_dsl.c $(BUILD_DIR)/clang/libush_dsl.a -lm -o $(BUILD_DIR)/clang/test_dsl
	$(BUILD_DIR)/clang/test_dsl
	$(CC_CLANG) $(C11_CLANG_FLAGS) -O2 $(HOST_CFLAGS) $(PLAT_CFLAGS) $(MEDIA_CFLAGS) tests/test_host.c $(BUILD_DIR)/clang/libush_host.a $(BUILD_DIR)/clang/libush_plat.a $(BUILD_DIR)/clang/libush_media.a $(UMBER_HOST_LIBS) $(SDL3_LIBS) $(FONTCONFIG_LIBS) $(SDBUS_LIBS) $(JSON_C_LIBS) $(PNG_LIBS) $(JPEG_LIBS) $(WEBP_LIBS) -lm -pthread -ldl -o $(BUILD_DIR)/clang/test_host
	$(BUILD_DIR)/clang/test_host
	$(CC_CLANG) $(C11_CLANG_FLAGS) -O2 $(HOST_CFLAGS) $(PLAT_CFLAGS) $(MEDIA_CFLAGS) tests/test_host_p0.c $(BUILD_DIR)/clang/libush_host.a $(BUILD_DIR)/clang/libush_plat.a $(BUILD_DIR)/clang/libush_media.a $(UMBER_HOST_LIBS) $(SDL3_LIBS) $(FONTCONFIG_LIBS) $(SDBUS_LIBS) $(JSON_C_LIBS) $(PNG_LIBS) $(JPEG_LIBS) $(WEBP_LIBS) $(P0_WRAP_FLAGS) -lm -pthread -ldl -o $(BUILD_DIR)/clang/test_host_p0
	$(BUILD_DIR)/clang/test_host_p0
	$(CC_CLANG) $(C11_CLANG_FLAGS) -O2 $(HOST_CFLAGS) $(PLAT_CFLAGS) $(MEDIA_CFLAGS) tests/test_host_p1.c $(BUILD_DIR)/clang/libush_host.a $(BUILD_DIR)/clang/libush_plat.a $(BUILD_DIR)/clang/libush_media.a $(UMBER_HOST_LIBS) $(SDL3_LIBS) $(FONTCONFIG_LIBS) $(SDBUS_LIBS) $(JSON_C_LIBS) $(PNG_LIBS) $(JPEG_LIBS) $(WEBP_LIBS) $(P1_WRAP_FLAGS) $(P1_OOM_WRAP_FLAGS) -lm -pthread -ldl -o $(BUILD_DIR)/clang/test_host_p1
	$(BUILD_DIR)/clang/test_host_p1
ifeq ($(HAVE_WAYLAND_SERVER),1)
	$(CC_CLANG) $(C11_CLANG_FLAGS) -O2 $(HOST_CFLAGS) -DUSH_HAVE_WAYLAND_SERVER=1 $(WL_SERVER_CFLAGS) tests/test_layer.c $(BUILD_DIR)/clang/libush_host.a $(UMBER_HOST_LIBS) $(SDL3_LIBS) $(PNG_LIBS) $(WL_SERVER_LIBS) -lm -pthread -ldl -o $(BUILD_DIR)/clang/test_layer
else
	$(CC_CLANG) $(C11_CLANG_FLAGS) -O2 $(HOST_CFLAGS) tests/test_layer.c $(BUILD_DIR)/clang/libush_host.a $(UMBER_HOST_LIBS) $(SDL3_LIBS) $(PNG_LIBS) -lm -pthread -ldl -o $(BUILD_DIR)/clang/test_layer
endif
	$(BUILD_DIR)/clang/test_layer
ifeq ($(HAVE_WAYLAND_SERVER),1)
	$(CC_CLANG) $(C11_CLANG_FLAGS) -O2 $(HOST_CFLAGS) $(CONTROLS_CFLAGS) $(WL_SERVER_CFLAGS) tests/test_layer_cpu.c $(BUILD_DIR)/clang/libush_host.a $(BUILD_DIR)/clang/libush_controls.a $(UMBER_HOST_LIBS) $(GISHUR_LIBS) $(WL_SERVER_LIBS) -lm -pthread -ldl -o $(BUILD_DIR)/clang/test_layer_cpu
	$(BUILD_DIR)/clang/test_layer_cpu
	$(CC_CLANG) $(C11_CLANG_FLAGS) -O2 $(HOST_CFLAGS) $(CONTROLS_CFLAGS) $(WL_SERVER_CFLAGS) tests/test_layer_capture.c $(BUILD_DIR)/clang/libush_host.a $(BUILD_DIR)/clang/libush_controls.a $(UMBER_HOST_LIBS) $(GISHUR_LIBS) $(WL_SERVER_LIBS) -lm -pthread -ldl -o $(BUILD_DIR)/clang/test_layer_capture
	$(BUILD_DIR)/clang/test_layer_capture
endif
	$(MAKE) --no-print-directory CC="$(CC_CLANG)" BUILD_DIR="$(BUILD_DIR)/clang" test-p2

check-cpp26: $(ARCHIVES) | $(BUILD_DIR)
	$(CXX_GXX) $(CPP26_FLAGS) -O2 $(INC_FLAGS) $(UMBER_CFLAGS) $(GISHUR_CFLAGS) $(SDL3_CFLAGS) tests/test_cpp26.cpp $(ARCHIVES) $(ALL_LIBS_LDFLAGS) -o $(BUILD_DIR)/test_cpp26_gxx
	$(BUILD_DIR)/test_cpp26_gxx
	@set -e; \
	if command -v $(CXX_CLANGXX) >/dev/null 2>&1; then \
		$(CXX_CLANGXX) $(CPP26_FLAGS) -O2 $(INC_FLAGS) $(UMBER_CFLAGS) $(GISHUR_CFLAGS) $(SDL3_CFLAGS) tests/test_cpp26.cpp $(ARCHIVES) $(ALL_LIBS_LDFLAGS) -o $(BUILD_DIR)/test_cpp26_clangxx && \
		$(BUILD_DIR)/test_cpp26_clangxx; \
	fi

check-style: $(ARCHIVES)
	chmod +x scripts/check-style.py
	NM="$(NM)" $(PYTHON) scripts/check-style.py --archives $(ARCHIVES)

check-install: $(ARCHIVES) | $(BUILD_DIR)
	@set -e; \
	rm -rf "$(BUILD_DIR)/stage-install" "$(BUILD_DIR)/stage-check"; \
	mkdir -p "$(BUILD_DIR)/stage-check"; \
	stage_prefix="$(CURDIR)/$(BUILD_DIR)/stage-install"; \
	stage_pcdir="$$stage_prefix/lib/pkgconfig"; \
	$(MAKE) --no-print-directory DESTDIR="" PREFIX="$$stage_prefix" LIBDIR="$$stage_prefix/lib" \
		INCLUDEDIR="$$stage_prefix/include" PKGCONFIGDIR="$$stage_pcdir" install; \
	for h in access.h atspi.h protocol.h common.h controls.h plat.h media.h dsl.h host.h layer.h; do \
		test -f "$$stage_prefix/include/umber-shell/$$h"; \
	done; \
	for lib in libush_controls.a libush_plat.a libush_media.a libush_dsl.a libush_host.a; do \
		test -f "$$stage_prefix/lib/$$lib"; \
	done; \
	test -f "$$stage_pcdir/umber-shell.pc"; \
	test -f "$$stage_pcdir/umber-shell-host.pc"; \
	if grep -q -- '-Werror' "$$stage_pcdir/umber-shell.pc" "$$stage_pcdir/umber-shell-host.pc"; then \
		echo "FAIL: pkg-config file contains -Werror" >&2; exit 1; \
	fi; \
	if grep -q -- 'sdl3' "$$stage_pcdir/umber-shell.pc"; then \
		echo "FAIL: umber-shell.pc unexpectedly depends on sdl3" >&2; exit 1; \
	fi; \
	pc_cflags="$$(PKG_CONFIG_PATH="$$stage_pcdir:$(HOME)/.local/lib/pkgconfig:$$PKG_CONFIG_PATH" $(PKG_CONFIG) --static --cflags umber-shell)"; \
	pc_libs="$$(PKG_CONFIG_PATH="$$stage_pcdir:$(HOME)/.local/lib/pkgconfig:$$PKG_CONFIG_PATH" $(PKG_CONFIG) --static --libs umber-shell)"; \
	$(CC_GCC) -std=c11 -Wall -Wextra -Wpedantic -Werror tests/test_install_c11.c $$pc_cflags $$pc_libs -o "$(BUILD_DIR)/stage-check/consumer_c11"; \
	"$(BUILD_DIR)/stage-check/consumer_c11"; \
	$(CXX_GXX) -std=c++26 -Wall -Wextra -Wpedantic -Werror tests/test_install_cpp26.cpp $$pc_cflags $$pc_libs -o "$(BUILD_DIR)/stage-check/consumer_cpp26"; \
	"$(BUILD_DIR)/stage-check/consumer_cpp26"; \
	host_cflags="$$(PKG_CONFIG_PATH="$$stage_pcdir:$(HOME)/.local/lib/pkgconfig:$$PKG_CONFIG_PATH" $(PKG_CONFIG) --static --cflags umber-shell-host)"; \
	host_libs="$$(PKG_CONFIG_PATH="$$stage_pcdir:$(HOME)/.local/lib/pkgconfig:$$PKG_CONFIG_PATH" $(PKG_CONFIG) --static --libs umber-shell-host)"; \
	$(CC_GCC) -std=c11 -Wall -Wextra -Wpedantic -Werror tests/test_install_host_c11.c $$host_cflags $$host_libs -o "$(BUILD_DIR)/stage-check/consumer_host_c11"; \
	"$(BUILD_DIR)/stage-check/consumer_host_c11"; \
	$(CXX_GXX) -std=c++26 -Wall -Wextra -Wpedantic -Werror tests/test_install_host_cpp26.cpp $$host_cflags $$host_libs -o "$(BUILD_DIR)/stage-check/consumer_host_cpp26"; \
	"$(BUILD_DIR)/stage-check/consumer_host_cpp26"; \
	$(MAKE) --no-print-directory PREFIX="$(PREFIX)" LIBDIR="$(LIBDIR)" INCLUDEDIR="$(INCLUDEDIR)" $(BUILD_DIR)/umber-shell.pc $(BUILD_DIR)/umber-shell-host.pc; \
	echo "OK: check-install passed"

check: all check-style test sanitized check-clang check-cpp26 check-install
	@echo "ALL UMBER-SHELL PHASE 2B CHECKS PASSED"

clean:
	rm -rf $(BUILD_DIR)

FORCE:

.PHONY: test-atspi
test-atspi: $(BUILD_DIR)/libush_plat.a
	$(CC) $(BASE_CFLAGS) $(PLAT_CFLAGS) tests/test_atspi.c $< $(SDBUS_LIBS) $(JSON_C_LIBS) -o $(BUILD_DIR)/test_atspi
ifeq ($(HAVE_ATSPI),1)
	$(PYTHON) -IB tests/test_atspi.py $(BUILD_DIR)/test_atspi
else
	USH_PRIVATE_TEST=1 USH_EXPECT_UNAVAILABLE=1 $(BUILD_DIR)/test_atspi
endif
