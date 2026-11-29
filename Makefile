# dense-dragonslayer - build
#
#   make                  build/bin/dense-dragonslayer (the window)
#   make test             the worker's tests (python), the client's command tests and its build
#   make screenshot       render one frame headless to build/screenshot.bmp (needs a GL driver);
#                         python3 -I scripts/screenshots.py renders the README's set
#   make check-ascii      fail on any non-ASCII byte in our sources and docs
#   make dist             dense-dragonslayer-<version>.zip next to the source tree
#   make clean
#
# The window needs a C11 compiler, pkg-config, SDL3, FreeType (libfreetype-dev)
# and an OpenGL 3.3 or ES 3.0 driver. The worker needs only Python 3.10+.
# V=1 prints the full compiler commands.

.DEFAULT_GOAL := all

VERSION := $(shell cat VERSION)
CC ?= cc
BUILD ?= build
OPT ?= -O2 -g
WERROR ?= -Werror
V ?= 0
ifeq ($(V),1)
Q :=
else
Q := @
endif
WARN := -std=c11 -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wformat=2 -Wundef $(WERROR)
DEFS := -DDS_VERSION_STRING=\"$(VERSION)\"
SDL_CFLAGS := $(shell pkg-config --cflags sdl3 2>/dev/null)
SDL_LIBS := $(shell pkg-config --libs sdl3 2>/dev/null)
FT_CFLAGS := $(shell pkg-config --cflags freetype2 2>/dev/null | sed 's/-I/-isystem /g')
FT_LIBS := $(shell pkg-config --libs freetype2 2>/dev/null)

VIEW_SRC := $(filter-out src/view/view_platform_sdl3.c src/view/view_font.c,$(wildcard src/view/*.c))
APP_SRC := $(wildcard src/app/*.c)
# VERSION is a prerequisite too: the version string is compiled in.
HEADERS := $(wildcard src/*/*.h) third_party/cjson/cJSON.h VERSION

VIEW_OBJ := $(patsubst src/%.c,$(BUILD)/obj/%.o,$(VIEW_SRC)) $(BUILD)/obj/view/view_font.o $(BUILD)/obj/view/view_platform_sdl3.o
APP_OBJ := $(patsubst src/%.c,$(BUILD)/obj/%.o,$(APP_SRC)) $(BUILD)/obj/third_party/cJSON.o
INC := -Ithird_party/cjson

GUI := $(BUILD)/bin/dense-dragonslayer

.PHONY: all gui test test-python test-client screenshot check-deps check-ascii dist clean

all: gui

gui: check-deps $(GUI)

check-deps:
	@pkg-config --exists sdl3 || { echo "the client needs SDL3 (pkg-config sdl3 found nothing; set PKG_CONFIG_PATH)"; exit 1; }
	@pkg-config --exists freetype2 || { echo "the client needs FreeType (libfreetype-dev)"; exit 1; }

$(BUILD)/obj/view/%.o: src/view/%.c $(HEADERS)
	@mkdir -p $(dir $@)
	@echo "  CC    $<"
	$(Q)$(CC) $(DEFS) $(WARN) $(OPT) -D_POSIX_C_SOURCE=200809L -c $< -o $@

$(BUILD)/obj/view/view_font.o: src/view/view_font.c $(HEADERS)
	@mkdir -p $(dir $@)
	@echo "  CC    $<"
	$(Q)$(CC) $(DEFS) $(FT_CFLAGS) $(WARN) $(OPT) -D_POSIX_C_SOURCE=200809L -c $< -o $@

$(BUILD)/obj/view/view_platform_sdl3.o: src/view/view_platform_sdl3.c $(HEADERS)
	@mkdir -p $(dir $@)
	@echo "  CC    $<"
	$(Q)$(CC) $(DEFS) $(SDL_CFLAGS) $(WARN) $(OPT) -D_POSIX_C_SOURCE=200809L -c $< -o $@

$(BUILD)/obj/app/%.o: src/app/%.c $(HEADERS)
	@mkdir -p $(dir $@)
	@echo "  CC    $<"
	$(Q)$(CC) $(DEFS) $(INC) $(WARN) $(OPT) -D_POSIX_C_SOURCE=200809L -c $< -o $@

# Third-party code keeps its own warning profile.
$(BUILD)/obj/third_party/cJSON.o: third_party/cjson/cJSON.c third_party/cjson/cJSON.h
	@mkdir -p $(dir $@)
	@echo "  CC    $<"
	$(Q)$(CC) -std=c99 $(OPT) -c $< -o $@

$(GUI): $(VIEW_OBJ) $(APP_OBJ)
	@mkdir -p $(dir $@)
	@echo "  LINK  $@"
	$(Q)$(CC) $(LDFLAGS) $^ -o $@ $(SDL_LIBS) $(FT_LIBS) -lm

test-python:
	python3 -I tests/test_daemon.py
	python3 -I tests/test_browser.py
	python3 -I tests/test_hub.py
	cd python && python3 -m dragonslayer selftest

TEST_COMMANDS := $(BUILD)/bin/test-commands

$(TEST_COMMANDS): tests/test_commands.c $(BUILD)/obj/app/ds_commands.o $(BUILD)/obj/app/ds_state.o $(BUILD)/obj/third_party/cJSON.o $(HEADERS)
	@mkdir -p $(dir $@)
	@echo "  CC    $@"
	$(Q)$(CC) $(OPT) $(WARN) $(DEFS) $(INC) -D_POSIX_C_SOURCE=200809L tests/test_commands.c $(BUILD)/obj/app/ds_commands.o \
	    $(BUILD)/obj/app/ds_state.o $(BUILD)/obj/third_party/cJSON.o -o $@ -lm

test-client: $(TEST_COMMANDS)
	$(TEST_COMMANDS)

test: test-python test-client gui

screenshot: $(GUI)
	python3 -I scripts/demo_state.py $(BUILD)/screenshot-state >/dev/null
	$(GUI) --state $(BUILD)/screenshot-state --view overview --hidden --frames 3 --screenshot $(BUILD)/screenshot.bmp

ASCII_FILES := $(shell find src tests scripts docs config python skills .github -type f \( -name '*.c' -o -name '*.h' -o -name '*.sh' \
               -o -name '*.md' -o -name '*.json' -o -name '*.py' -o -name '*.yml' \) 2>/dev/null) Makefile README.md CHANGELOG.md AGENTS.md \
               CONTRIBUTING.md SECURITY.md THIRD_PARTY_NOTICES.md LICENSE VERSION .gitignore

check-ascii:
	@bad=0; for f in $(ASCII_FILES); do \
	  if LC_ALL=C grep -n -P '[^\x09\x0a\x0d\x20-\x7e]' "$$f" >/dev/null 2>&1; then \
	    echo "non-ASCII bytes in $$f:"; LC_ALL=C grep -n -P '[^\x09\x0a\x0d\x20-\x7e]' "$$f" | head -5; bad=1; fi; \
	done; test $$bad -eq 0 && echo "check-ascii: ok ($(words $(ASCII_FILES)) files)"

dist: check-ascii
	python3 scripts/release_package.py

clean:
	rm -rf $(BUILD)
