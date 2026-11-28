CC ?= cc
CFLAGS ?= -std=c11 -Wall -Wextra -Wpedantic -Iinclude
PKG_CONFIG ?= pkg-config
BUILD_DIR := build
GUI_TARGET := $(BUILD_DIR)/nieves-terminal
SHELL_TARGET := $(BUILD_DIR)/nieves-shell
GUI_PACKAGES := gtk4 vte-2.91-gtk4 libpcre2-8 gtksourceview-5 libsoup-3.0 json-glib-1.0
GUI_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(GUI_PACKAGES) 2>/dev/null | sed 's/-I/-isystem /g')
GUI_LIBS := $(shell $(PKG_CONFIG) --libs $(GUI_PACKAGES) 2>/dev/null) $(shell $(PKG_CONFIG) --libs x11 2>/dev/null)
REQ_CORE := modules/req/core/http.c modules/req/core/rest.c modules/req/core/history.c
REQ_RESOURCE := $(BUILD_DIR)/req-resources.c
GUI_SOURCES := src/gui.c src/fnote.c src/preferences.c src/submodules/init.c src/theme.c $(REQ_CORE) $(REQ_RESOURCE)
SHELL_PACKAGES := gdk-pixbuf-2.0 gio-2.0 libsoup-3.0 json-glib-1.0
SHELL_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(SHELL_PACKAGES) 2>/dev/null)
SHELL_LIBS := $(shell $(PKG_CONFIG) --libs $(SHELL_PACKAGES) 2>/dev/null) -lm
SHELL_SOURCES := src/main.c src/theme.c src/fnote.c src/shell/prompt.c src/shell/history.c src/shell/input.c src/shell/commands.c src/shell/aliases.c modules/registry.c modules/fnote/fnote.c modules/icat/icat.c modules/icat/sixel.c modules/mon/mon.c modules/ts/ts.c modules/todo/todo.c modules/wallpaper/wallpaper.c modules/req/req.c modules/req/core/http.c modules/req/core/rest.c modules/req/core/history.c
SHELL_OBJECTS := $(SHELL_SOURCES:%.c=$(BUILD_DIR)/%.o)

.PHONY: all gui shell run run-shell test-image-overlay test-prompt test-mon test-fnote test-fnote-gui test-req test-todo test-ts clean

all: gui shell

gui:
	@if ! $(PKG_CONFIG) --exists $(GUI_PACKAGES); then \
		printf '%s\n' 'Faltan GTK 4, VTE, PCRE2 o GtkSourceView 5. Instala sus paquetes de desarrollo.'; \
		exit 1; \
	fi
	$(MAKE) $(GUI_TARGET)

$(GUI_TARGET): $(GUI_SOURCES) include/app_init.h include/fnote.h include/preferences.h include/theme.h include/imgs/nt.png modules/req/core/history.h Makefile
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(GUI_CFLAGS) $(GUI_SOURCES) $(GUI_LIBS) -o $@

$(REQ_RESOURCE): modules/req/resources.xml modules/req/rest.lang
	@mkdir -p $(dir $@)
	glib-compile-resources modules/req/resources.xml --sourcedir=modules/req --generate-source --target=$@ --c-name=nieves_req

shell: $(SHELL_TARGET)

$(SHELL_TARGET): $(SHELL_OBJECTS) Makefile
	$(CC) $(CFLAGS) $(SHELL_OBJECTS) $(SHELL_LIBS) -o $@

$(BUILD_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(SHELL_CFLAGS) -c $< -o $@

$(SHELL_OBJECTS): Makefile include/cmd.h include/theme.h include/shell/aliases.h include/shell/commands.h include/shell/history.h include/shell/input.h include/shell/prompt.h
$(BUILD_DIR)/modules/icat/icat.o $(BUILD_DIR)/modules/icat/sixel.o: modules/icat/sixel.h
$(BUILD_DIR)/modules/mon/mon.o: modules/mon/lang/en.h
$(BUILD_DIR)/src/fnote.o $(BUILD_DIR)/modules/fnote/fnote.o: include/fnote.h
$(BUILD_DIR)/modules/req/req.o $(BUILD_DIR)/modules/req/core/http.o $(BUILD_DIR)/modules/req/core/rest.o: modules/req/core/http.h modules/req/core/rest.h
$(BUILD_DIR)/modules/req/req.o $(BUILD_DIR)/modules/req/core/history.o: modules/req/core/history.h

run: gui shell
	./$(GUI_TARGET)

run-shell: shell
	./$(SHELL_TARGET)

test-image-overlay: $(GUI_TARGET) $(SHELL_TARGET)
	$(CC) $(CFLAGS) $(GUI_CFLAGS) tests/test_image_overlay.c src/fnote.c src/submodules/init.c src/theme.c $(REQ_CORE) $(REQ_RESOURCE) $(GUI_LIBS) -o $(BUILD_DIR)/test-image-overlay
	@./$(BUILD_DIR)/test-image-overlay; status=$$?; [ $$status -eq 0 ] || [ $$status -eq 77 ]

test-prompt: $(SHELL_TARGET)
	$(CC) $(CFLAGS) $(SHELL_CFLAGS) tests/test_prompt.c src/shell/prompt.c src/theme.c $(SHELL_LIBS) -o $(BUILD_DIR)/test-prompt
	./$(BUILD_DIR)/test-prompt

test-mon: $(SHELL_TARGET)
	$(CC) $(CFLAGS) $(SHELL_CFLAGS) tests/test_mon.c src/theme.c $(SHELL_LIBS) -o $(BUILD_DIR)/test-mon
	./$(BUILD_DIR)/test-mon

test-fnote:
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $(SHELL_CFLAGS) tests/test_fnote.c src/fnote.c modules/fnote/fnote.c modules/registry.c $(SHELL_LIBS) -o $(BUILD_DIR)/test-fnote
	./$(BUILD_DIR)/test-fnote

test-fnote-gui: $(GUI_TARGET) $(SHELL_TARGET)
	$(CC) $(CFLAGS) $(GUI_CFLAGS) tests/test_fnote_gui.c src/fnote.c src/submodules/init.c src/theme.c $(REQ_CORE) $(REQ_RESOURCE) $(GUI_LIBS) -o $(BUILD_DIR)/test-fnote-gui
	./$(BUILD_DIR)/test-fnote-gui

test-req: $(SHELL_TARGET)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $$(pkg-config --cflags libsoup-3.0 json-glib-1.0) tests/test_req.c modules/req/req.c $(REQ_CORE) src/theme.c $$(pkg-config --libs libsoup-3.0 json-glib-1.0) -lutil -o $(BUILD_DIR)/test-req
	./$(BUILD_DIR)/test-req

test-todo: $(SHELL_TARGET)
	$(CC) $(CFLAGS) $(SHELL_CFLAGS) tests/test_todo.c $(SHELL_LIBS) -lutil -o $(BUILD_DIR)/test-todo
	./$(BUILD_DIR)/test-todo

test-ts: $(SHELL_TARGET)
	$(CC) $(CFLAGS) $(SHELL_CFLAGS) tests/test_ts.c $(SHELL_LIBS) -o $(BUILD_DIR)/test-ts
	./$(BUILD_DIR)/test-ts

clean:
	rm -rf $(BUILD_DIR)