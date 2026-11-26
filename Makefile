CC ?= cc
CFLAGS ?= -std=c11 -Wall -Wextra -Wpedantic -Iinclude
PKG_CONFIG ?= pkg-config
BUILD_DIR := build
GUI_TARGET := $(BUILD_DIR)/nieves-terminal
SHELL_TARGET := $(BUILD_DIR)/nieves-shell
GUI_PACKAGES := gtk4 vte-2.91-gtk4 libpcre2-8
GUI_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(GUI_PACKAGES) 2>/dev/null | sed 's/-I/-isystem /g')
GUI_LIBS := $(shell $(PKG_CONFIG) --libs $(GUI_PACKAGES) 2>/dev/null) $(shell $(PKG_CONFIG) --libs x11 2>/dev/null)
GUI_SOURCES := src/gui.c src/preferences.c src/submodules/init.c src/theme.c
SHELL_PACKAGES := gdk-pixbuf-2.0 gio-2.0
SHELL_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(SHELL_PACKAGES) 2>/dev/null)
SHELL_LIBS := $(shell $(PKG_CONFIG) --libs $(SHELL_PACKAGES) 2>/dev/null) -lm
SHELL_SOURCES := src/main.c src/theme.c src/shell/prompt.c src/shell/history.c src/shell/input.c src/shell/commands.c src/shell/aliases.c modules/registry.c modules/icat/icat.c modules/icat/sixel.c modules/mon/mon.c
SHELL_OBJECTS := $(SHELL_SOURCES:%.c=$(BUILD_DIR)/%.o)

.PHONY: all gui shell run run-shell test-image-overlay test-prompt test-mon clean

all: gui shell

gui:
	@if ! $(PKG_CONFIG) --exists $(GUI_PACKAGES); then \
		printf '%s\n' 'Faltan GTK 4, VTE o PCRE2. Instala libgtk-4-dev, libvte-2.91-gtk4-dev y libpcre2-dev.'; \
		exit 1; \
	fi
	$(MAKE) $(GUI_TARGET)

$(GUI_TARGET): $(GUI_SOURCES) include/app_init.h include/preferences.h include/theme.h include/imgs/nt.png Makefile
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(GUI_CFLAGS) $(GUI_SOURCES) $(GUI_LIBS) -o $@

shell: $(SHELL_TARGET)

$(SHELL_TARGET): $(SHELL_OBJECTS) Makefile
	$(CC) $(CFLAGS) $(SHELL_OBJECTS) $(SHELL_LIBS) -o $@

$(BUILD_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SHELL_CFLAGS) -c $< -o $@

$(SHELL_OBJECTS): Makefile include/cmd.h include/theme.h include/shell/aliases.h include/shell/commands.h include/shell/history.h include/shell/input.h include/shell/prompt.h
$(BUILD_DIR)/modules/icat/icat.o $(BUILD_DIR)/modules/icat/sixel.o: modules/icat/sixel.h
$(BUILD_DIR)/modules/mon/mon.o: modules/mon/lang/en.h

run: gui shell
	./$(GUI_TARGET)

run-shell: shell
	./$(SHELL_TARGET)

test-image-overlay: $(GUI_TARGET) $(SHELL_TARGET)
	$(CC) $(CFLAGS) $(GUI_CFLAGS) tests/test_image_overlay.c src/submodules/init.c src/theme.c $(GUI_LIBS) -o $(BUILD_DIR)/test-image-overlay
	@./$(BUILD_DIR)/test-image-overlay; status=$$?; [ $$status -eq 0 ] || [ $$status -eq 77 ]

test-prompt: $(SHELL_TARGET)
	$(CC) $(CFLAGS) $(SHELL_CFLAGS) tests/test_prompt.c src/shell/prompt.c src/theme.c $(SHELL_LIBS) -o $(BUILD_DIR)/test-prompt
	./$(BUILD_DIR)/test-prompt

test-mon: $(SHELL_TARGET)
	$(CC) $(CFLAGS) $(SHELL_CFLAGS) tests/test_mon.c src/theme.c $(SHELL_LIBS) -o $(BUILD_DIR)/test-mon
	./$(BUILD_DIR)/test-mon

clean:
	rm -rf $(BUILD_DIR)