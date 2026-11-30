# SPDX-FileCopyrightText: 2026 N.Leiten
# SPDX-License-Identifier: LicenseRef-KW-Game-Plugin
REPO_ROOT := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))
KWMOD_SDK_ROOT ?= $(abspath $(REPO_ROOT)/../kw_modloader)
include $(KWMOD_SDK_ROOT)/mk/plugin.mk
.DEFAULT_GOAL := all
CFLAGS := $(filter-out -Wpedantic,$(CFLAGS))
PACING_SOURCES := src/pacing.c src/implementation/archive_shadow.c src/implementation/archive_directory.c \
                  src/implementation/archive_name_index.c src/implementation/archive_findnext_locator.c \
                  src/implementation/refpack_decode.c src/implementation/refpack_hook.c
PACING_OBJECTS := $(call objects,$(PACING_SOURCES))
ALL_OBJECTS := $(sort $(PACING_OBJECTS))
BIN_TARGETS := $(BIN_DIR)/kw_pacing.dll
CONFIG_INPUTS := $(wildcard $(REPO_ROOT)/config/*)
CONFIG_TARGETS := $(patsubst $(REPO_ROOT)/config/%,$(CONFIG_DIR)/%,$(CONFIG_INPUTS))
.PHONY: all config developer clean check-archive-index check-refpack
all: $(BIN_DIR)/kw_pacing.dll config
developer: $(BIN_TARGETS) config
config: $(CONFIG_TARGETS)
check-archive-index:
	@mkdir -p "$(BUILD_DIR)/tests"
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror src/implementation/archive_name_index.c tests/archive_name_index_test.c -o "$(BUILD_DIR)/tests/archive_name_index_test"
	"$(BUILD_DIR)/tests/archive_name_index_test"
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror src/implementation/archive_findnext_locator.c tests/archive_findnext_locator_test.c -o "$(BUILD_DIR)/tests/archive_findnext_locator_test"
	"$(BUILD_DIR)/tests/archive_findnext_locator_test"
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror src/implementation/archive_name_index.c src/implementation/archive_directory.c tests/archive_directory_test.c -o "$(BUILD_DIR)/tests/archive_directory_test"
	"$(BUILD_DIR)/tests/archive_directory_test"
check-refpack:
	@mkdir -p "$(BUILD_DIR)/tests"
	$(CC) -std=c11 -O2 -Wall -Wextra -Werror src/implementation/refpack_decode.c tests/refpack_decode_test.c -o "$(BUILD_DIR)/tests/refpack_decode_test"
	"$(BUILD_DIR)/tests/refpack_decode_test"
.PHONY: test-pacing-wait-windows test-pacing-wait-i386
test-pacing-wait-windows: $(BUILD_DIR)/tests/test_pacing_wait_standalone.exe
$(BUILD_DIR)/tests/test_pacing_wait_standalone.exe: $(REPO_ROOT)/tests/test_pacing_wait_standalone.c $(KWMOD_TIMING_LIB)
	@mkdir -p "$(@D)"
	$(WINDOWS_CC) $(CPPFLAGS) $(CFLAGS) -Wl,--image-base,0x20000000 "$<" "$(KWMOD_TIMING_LIB)" -o "$@"
test-pacing-wait-i386:
	@test -n "$(ENGINE_IMAGES)" || { echo 'Set ENGINE_IMAGES for private executable compatibility checks.' >&2; exit 2; }
	@mkdir -p "$(BUILD_DIR)/tests"
	$(CC) -m32 -std=c11 -O2 -Wall -Wextra -Werror -D_GNU_SOURCE -D_WIN32 -DKWMOD_HOST_FIXTURE \
	    -I"$(REPO_ROOT)/tests/platform/timing" -I"$(KWMOD_SDK_ROOT)/include" \
	    "$(REPO_ROOT)/tests/test_pacing_wait_standalone.c" "$(KWMOD_SDK_ROOT)/src/timing/game_layout.c" -o "$(BUILD_DIR)/tests/test_pacing_wait_i386"
	qemu-i386 "$(BUILD_DIR)/tests/test_pacing_wait_i386" $(ENGINE_IMAGES)
$(CONFIG_DIR)/%: $(REPO_ROOT)/config/%
	@mkdir -p "$(@D)"
	cp "$<" "$@"
ENGINE_ARTIFACTS := $(KWMOD_TIMING_LIB)
include $(KWMOD_SDK_ROOT)/mk/sdk_dependencies.mk
$(ENGINE_ARTIFACTS): | $(SDK_ARTIFACT_STAMP)
	@test -f "$@"
$(BIN_DIR)/kw_pacing.dll: $(PACING_OBJECTS) $(KWMOD_TIMING_LIB)
	@mkdir -p "$(@D)"
	$(WINDOWS_CC) $(DLL_FLAGS) $(PACING_OBJECTS) $(KWMOD_TIMING_LIB) -lwinmm -o "$@"
clean:
	$(RM) $(BIN_TARGETS) $(ALL_OBJECTS) $(ALL_OBJECTS:.o=.d) $(CONFIG_TARGETS)
-include $(ALL_OBJECTS:.o=.d)

BUNDLE_FILES := $(BIN_DIR)/kw_pacing.dll=plugins/kw_pacing.dll \
    $(REPO_ROOT)/config/kw_pacing.kwplugin=plugins/kw_pacing.kwplugin \
    $(REPO_ROOT)/config/kw_pacing.ini=plugins/kw_pacing.ini
include $(KWMOD_SDK_ROOT)/mk/bundle.mk
