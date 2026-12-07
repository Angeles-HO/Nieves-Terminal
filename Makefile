CC ?= cc
CFLAGS ?= -std=c11 -Wall -Wextra -Wpedantic -Iinclude
PKG_CONFIG ?= pkg-config
PYTHON ?= python3
PYTHON_TESTS ?= tests.test_completion
BUILD_DIR := build
PREFIX ?= /usr/local
DESTDIR ?=
GUI_TARGET := $(BUILD_DIR)/nieves-terminal
SHELL_TARGET := $(BUILD_DIR)/nieves-shell
GUI_PACKAGES := gtk4 vte-2.91-gtk4 libpcre2-8 gtksourceview-5 libsoup-3.0 json-glib-1.0 fontconfig pangoft2
GUI_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(GUI_PACKAGES) 2>/dev/null | sed 's/-I/-isystem /g')
GUI_LIBS := $(shell $(PKG_CONFIG) --libs $(GUI_PACKAGES) 2>/dev/null) $(shell $(PKG_CONFIG) --libs x11 2>/dev/null) -lm
REQ_CORE := modules/req/core/http.c modules/req/core/rest.c modules/req/core/history.c
REQ_RESOURCE := $(BUILD_DIR)/req-resources.c
GUI_SOURCES := src/gui.c src/fnote.c src/preferences.c src/submodules/init.c src/theme.c $(REQ_CORE) $(REQ_RESOURCE)
SHELL_PACKAGES := gdk-pixbuf-2.0 gio-2.0 gio-unix-2.0 libsoup-3.0 json-glib-1.0
SHELL_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(SHELL_PACKAGES) 2>/dev/null)
SHELL_LIBS := $(shell $(PKG_CONFIG) --libs $(SHELL_PACKAGES) 2>/dev/null) -lm
SHELL_SOURCES := src/main.c src/theme.c src/fnote.c src/shell/prompt.c src/shell/history.c src/shell/visits.c src/shell/input.c src/shell/commands.c src/shell/aliases.c modules/registry.c modules/fnote/fnote.c modules/pinfo/pinfo.c modules/icat/icat.c modules/icat/preview.c modules/icat/sixel.c modules/mon/mon.c modules/mon/json.c modules/ts/ts.c modules/todo/todo.c modules/wallpaper/wallpaper.c modules/req/req.c modules/req/core/http.c modules/req/core/rest.c modules/req/core/history.c
SHELL_OBJECTS := $(SHELL_SOURCES:%.c=$(BUILD_DIR)/%.o)

TEST_TARGETS := test-image-overlay test-image-instance-isolation test-floating test-performance test-vte-glow-probe test-prompt test-mon test-fnote test-fnote-gui test-fm test-fm-gui test-iav test-pinfo test-window-process test-req test-todo test-ts test-python test-catalog

.PHONY: all gui shell install run run-shell check test-core $(TEST_TARGETS) asan clean

$(TEST_TARGETS): export PYTHONDONTWRITEBYTECODE := 1
$(TEST_TARGETS): export NIEVES_TEST_SHELL := $(abspath $(SHELL_TARGET))
$(TEST_TARGETS): export NIEVES_APP_SOCKET :=
$(TEST_TARGETS): export NIEVES_TAB_ID :=
$(TEST_TARGETS): export NIEVES_IMAGE_SOCKET :=

all: gui shell

install: all
	install -d "$(DESTDIR)$(PREFIX)/lib/nieves-terminal/build" "$(DESTDIR)$(PREFIX)/lib/nieves-terminal/include/imgs"
	install -d "$(DESTDIR)$(PREFIX)/lib/nieves-terminal/lang/en"
	install -d "$(DESTDIR)$(PREFIX)/share/nieves-terminal/pinfo"
	install -d "$(DESTDIR)$(PREFIX)/share/nieves-terminal/todo"
	install -d "$(DESTDIR)$(PREFIX)/share/doc/nieves-terminal"
	install -d "$(DESTDIR)$(PREFIX)/bin" "$(DESTDIR)$(PREFIX)/share/applications" "$(DESTDIR)$(PREFIX)/share/pixmaps" "$(DESTDIR)$(PREFIX)/share/icons/hicolor/512x512/apps"
	install -m 755 $(GUI_TARGET) $(SHELL_TARGET) "$(DESTDIR)$(PREFIX)/lib/nieves-terminal/build/"
	install -m 644 theme.conf "$(DESTDIR)$(PREFIX)/lib/nieves-terminal/theme.conf"
	install -m 644 lang/en/*.ini "$(DESTDIR)$(PREFIX)/lib/nieves-terminal/lang/en/"
	install -m 644 LICENSE "$(DESTDIR)$(PREFIX)/share/doc/nieves-terminal/LICENSE"
	install -m 644 IMAGE-LICENSE.md "$(DESTDIR)$(PREFIX)/share/doc/nieves-terminal/IMAGE-LICENSE.md"
	install -m 644 share/nieves-terminal/pinfo/*.ini "$(DESTDIR)$(PREFIX)/share/nieves-terminal/pinfo/"
	install -m 644 share/nieves-terminal/todo/languages.ini "$(DESTDIR)$(PREFIX)/share/nieves-terminal/todo/"
	install -m 644 include/imgs/nt.png "$(DESTDIR)$(PREFIX)/lib/nieves-terminal/include/imgs/nt.png"
	install -m 644 include/imgs/nt.png "$(DESTDIR)$(PREFIX)/share/pixmaps/nieves-terminal.png"
	install -m 644 include/imgs/nt.png "$(DESTDIR)$(PREFIX)/share/icons/hicolor/512x512/apps/nieves-terminal.png"
	install -m 644 dev.nieves.terminal.desktop "$(DESTDIR)$(PREFIX)/share/applications/dev.nieves.terminal.desktop"
	ln -sfn ../lib/nieves-terminal/build/nieves-terminal "$(DESTDIR)$(PREFIX)/bin/nt"
	$(MAKE) install-fm

.PHONY: install-fm
install-fm:
	@if { test -e "$(DESTDIR)$(PREFIX)/bin/nex" || test -L "$(DESTDIR)$(PREFIX)/bin/nex"; } && test "$$(readlink -- "$(DESTDIR)$(PREFIX)/bin/nex")" != ../lib/nieves-terminal/modules/fm/fm; then printf '%s\n' 'No se reemplazará un lanzador nex ajeno.' >&2; exit 1; fi
	install -d "$(DESTDIR)$(PREFIX)/share/nieves-terminal/fonts/LICENSES"
	install -m 644 share/nieves-terminal/fonts/LICENSES/* "$(DESTDIR)$(PREFIX)/share/nieves-terminal/fonts/LICENSES/"
	install -d "$(DESTDIR)$(PREFIX)/share/doc/nieves-terminal"
	install -m 644 FONT-LICENSES.md "$(DESTDIR)$(PREFIX)/share/doc/nieves-terminal/FONT-LICENSES.md"
	install -d "$(DESTDIR)$(PREFIX)/lib/nieves-terminal/modules/fm" "$(DESTDIR)$(PREFIX)/share/nieves-terminal/fm" "$(DESTDIR)$(PREFIX)/bin"
	install -d "$(DESTDIR)$(PREFIX)/lib/nieves-terminal/modules/iav"
	install -m 644 modules/iav/*.py "$(DESTDIR)$(PREFIX)/lib/nieves-terminal/modules/iav/"
	install -m 755 modules/fm/fm "$(DESTDIR)$(PREFIX)/lib/nieves-terminal/modules/fm/"
	install -m 644 modules/fm/*.py "$(DESTDIR)$(PREFIX)/lib/nieves-terminal/modules/fm/"
	install -m 644 share/nieves-terminal/fm/icons.ini "$(DESTDIR)$(PREFIX)/share/nieves-terminal/fm/"
	ln -sfn ../lib/nieves-terminal/modules/fm/fm "$(DESTDIR)$(PREFIX)/bin/nex"
	@if test "$$(readlink -- "$(DESTDIR)$(PREFIX)/bin/fm")" = ../lib/nieves-terminal/modules/fm/fm; then rm -- "$(DESTDIR)$(PREFIX)/bin/fm"; fi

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

$(SHELL_OBJECTS): Makefile include/cmd.h include/theme.h include/shell/aliases.h include/shell/commands.h include/shell/history.h include/shell/visits.h include/shell/input.h include/shell/prompt.h
$(BUILD_DIR)/src/main.o $(BUILD_DIR)/src/shell/commands.o $(BUILD_DIR)/modules/fnote/fnote.o $(BUILD_DIR)/modules/req/req.o $(BUILD_DIR)/modules/mon/mon.o $(BUILD_DIR)/modules/icat/icat.o $(BUILD_DIR)/modules/wallpaper/wallpaper.o: include/instance_ipc.h
$(BUILD_DIR)/modules/mon/mon.o $(BUILD_DIR)/modules/todo/todo.o $(BUILD_DIR)/modules/req/req.o $(BUILD_DIR)/modules/pinfo/pinfo.o: include/structured_json.h
$(BUILD_DIR)/modules/todo/todo.o: modules/todo/languages.h modules/todo/comments.h include/fnote.h
$(BUILD_DIR)/modules/icat/icat.o $(BUILD_DIR)/modules/icat/sixel.o: modules/icat/sixel.h
$(BUILD_DIR)/modules/mon/mon.o: modules/mon/lang/en.h
$(BUILD_DIR)/modules/mon/mon.o $(BUILD_DIR)/modules/mon/json.o: modules/mon/metrics.h
$(BUILD_DIR)/src/fnote.o $(BUILD_DIR)/modules/fnote/fnote.o: include/fnote.h
$(BUILD_DIR)/modules/req/req.o $(BUILD_DIR)/modules/req/core/http.o $(BUILD_DIR)/modules/req/core/rest.o: modules/req/core/http.h modules/req/core/rest.h
$(BUILD_DIR)/modules/req/req.o $(BUILD_DIR)/modules/req/core/history.o: modules/req/core/history.h

run: gui shell
	./$(GUI_TARGET)

run-shell: shell
	./$(SHELL_TARGET)

$(BUILD_DIR)/test-image-overlay: tests/test_image_overlay.c $(GUI_TARGET) $(SHELL_TARGET) Makefile
	$(CC) $(CFLAGS) $(GUI_CFLAGS) tests/test_image_overlay.c src/fnote.c src/submodules/init.c src/theme.c $(REQ_CORE) $(REQ_RESOURCE) $(GUI_LIBS) -o $(BUILD_DIR)/test-image-overlay

test-image-overlay: $(BUILD_DIR)/test-image-overlay
	@sh tests/test_image_isolation.sh normal; status=$$?; [ $$status -eq 0 ] || [ $$status -eq 77 ]

test-image-instance-isolation: $(BUILD_DIR)/test-image-overlay
	@sh tests/test_image_isolation.sh existing; status=$$?; [ $$status -eq 0 ] || [ $$status -eq 77 ]
	@sh tests/test_image_isolation.sh reload-existing; status=$$?; [ $$status -eq 0 ] || [ $$status -eq 77 ]

test-floating: $(BUILD_DIR)/test-image-overlay
	NIEVES_TEST_FLOATING_ONLY=1 sh tests/test_image_isolation.sh normal

test-performance: $(BUILD_DIR)/test-image-overlay
	NIEVES_TEST_PERF=1 ./$(BUILD_DIR)/test-image-overlay

$(BUILD_DIR)/test-vte-glow-probe: tests/test_vte_glow_probe.c Makefile
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(GUI_CFLAGS) $< $(GUI_LIBS) -o $@

test-vte-glow-probe: $(BUILD_DIR)/test-vte-glow-probe
	./$(BUILD_DIR)/test-vte-glow-probe

test-prompt: $(SHELL_TARGET)
	$(CC) $(CFLAGS) $(SHELL_CFLAGS) tests/test_prompt.c src/shell/prompt.c src/theme.c $(SHELL_LIBS) -o $(BUILD_DIR)/test-prompt
	./$(BUILD_DIR)/test-prompt

test-mon: $(SHELL_TARGET)
	$(CC) $(CFLAGS) $(SHELL_CFLAGS) tests/test_mon.c modules/mon/json.c src/theme.c $(SHELL_LIBS) -o $(BUILD_DIR)/test-mon
	./$(BUILD_DIR)/test-mon

test-fnote: $(SHELL_TARGET)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $(SHELL_CFLAGS) tests/test_fnote.c src/fnote.c modules/fnote/fnote.c modules/registry.c $(SHELL_LIBS) -o $(BUILD_DIR)/test-fnote
	./$(BUILD_DIR)/test-fnote

test-fm: $(SHELL_TARGET)
	PYTHONDONTWRITEBYTECODE=1 /usr/bin/python3 -m unittest -v tests.test_fm

test-iav: $(SHELL_TARGET)
	PYTHONDONTWRITEBYTECODE=1 /usr/bin/python3 -m unittest tests.test_iav

$(BUILD_DIR)/test-fnote-gui: tests/test_fnote_gui.c $(GUI_TARGET) $(SHELL_TARGET)
	$(CC) $(CFLAGS) $(GUI_CFLAGS) tests/test_fnote_gui.c src/fnote.c src/submodules/init.c src/theme.c $(REQ_CORE) $(REQ_RESOURCE) $(GUI_LIBS) -o $(BUILD_DIR)/test-fnote-gui
test-fnote-gui: $(BUILD_DIR)/test-fnote-gui
	@./$(BUILD_DIR)/test-fnote-gui; status=$$?; if [ $$status -eq 77 ]; then printf '%s\n' 'SKIP test-fnote-gui: no hay pantalla disponible'; else exit $$status; fi

test-fm-gui: $(BUILD_DIR)/test-fnote-gui
	@./$(BUILD_DIR)/test-fnote-gui -p /fm/gui; status=$$?; if [ $$status -eq 77 ]; then printf '%s\n' 'SKIP test-fm-gui: no hay pantalla disponible'; else exit $$status; fi

test-pinfo: $(SHELL_TARGET)
	$(CC) $(CFLAGS) $(SHELL_CFLAGS) tests/test_pinfo.c modules/pinfo/pinfo.c $(SHELL_LIBS) -o $(BUILD_DIR)/test-pinfo
	./$(BUILD_DIR)/test-pinfo

test-window-process: $(GUI_TARGET) $(SHELL_TARGET)
	sh tests/test_window_process.sh "$(abspath $(GUI_TARGET))"

test-req: $(SHELL_TARGET)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CFLAGS) $$(pkg-config --cflags libsoup-3.0 json-glib-1.0) tests/test_req.c modules/req/req.c $(REQ_CORE) src/theme.c $$(pkg-config --libs libsoup-3.0 json-glib-1.0) -lutil -o $(BUILD_DIR)/test-req
	./$(BUILD_DIR)/test-req

test-todo: $(SHELL_TARGET)
	$(CC) $(CFLAGS) $(SHELL_CFLAGS) tests/test_todo.c src/fnote.c $(SHELL_LIBS) -lutil -o $(BUILD_DIR)/test-todo
	./$(BUILD_DIR)/test-todo

test-ts: $(SHELL_TARGET)
	$(CC) $(CFLAGS) $(SHELL_CFLAGS) tests/test_ts.c $(SHELL_LIBS) -o $(BUILD_DIR)/test-ts
	./$(BUILD_DIR)/test-ts

test-python: $(SHELL_TARGET)
	$(PYTHON) -m unittest $(PYTHON_TESTS)

test-catalog: $(SHELL_TARGET)
	$(CC) $(CFLAGS) $(SHELL_CFLAGS) tests/test_catalog.c $(filter-out $(BUILD_DIR)/src/main.o,$(SHELL_OBJECTS)) $(SHELL_LIBS) -o $(BUILD_DIR)/test-catalog
	./$(BUILD_DIR)/test-catalog

check: test-catalog

test-core: test-prompt test-mon test-fnote test-pinfo test-req test-todo test-ts test-python test-fm test-iav test-catalog

asan:
		ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 $(MAKE) -k BUILD_DIR=build-asan CFLAGS="$(CFLAGS) -O1 -g -fsanitize=address -fno-omit-frame-pointer" test-prompt test-mon test-fnote test-req test-todo test-ts

clean:
	rm -rf $(BUILD_DIR)