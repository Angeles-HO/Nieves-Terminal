<p align="center">
  <img src="include/imgs/nt.webp" alt="Nieves Terminal logo" width="160">
</p>

<h1 align="center">Nieves Terminal</h1>

<p align="center">
  <a href="https://github.com/Angeles-HO/Nieves-Terminal/releases"><img src="https://img.shields.io/github/v/release/Angeles-HO/Nieves-Terminal?include_prereleases&sort=semver" alt="Latest release"></a>
  <a href="https://github.com/Angeles-HO/Nieves-Terminal/actions/workflows/linux-tests.yml"><img src="https://github.com/Angeles-HO/Nieves-Terminal/actions/workflows/linux-tests.yml/badge.svg" alt="Linux tests"></a>
  <a href="LICENSE"><img src="https://img.shields.io/github/license/Angeles-HO/Nieves-Terminal" alt="MIT License"></a>
  <a href="https://github.com/Angeles-HO/Nieves-Terminal/commits/main"><img src="https://img.shields.io/github/commits-since/Angeles-HO/Nieves-Terminal/v0.1.0-rc.1/main" alt="Commits since last release"></a>
</p>

Nieves Terminal is a Linux terminal with a GTK 4 and VTE interface, its own shell, and built-in modules. The project is under active development.

## Features

- Independent tabs and windows, with per-session directories, search, images, and up to four visible tab groups.
- Immediate closure of inactive sessions and confirmation when processes are active or their status cannot be checked.
- Visual profiles, preferences with preview, and opacity settings.
- Per-tab font zoom, `Ctrl+Shift+V` paste, and `Ctrl+click` access to paths and links.
- History, completion, aliases, terminal content search, and a prompt with Git information.
- `icat` for images, `preview` for images and PDFs, `z` for visited directories, `fnote` for notes, and `mon` for metrics and processes.
- Nex provides a quick console with `Ctrl+X`, fixed to the directory open when it starts. It runs non-interactive commands and displays their output; `Ctrl+C` closes Nex without closing the terminal and terminates the active command.
- `iav` plays and inspects audio and video. Nex displays metadata and posters without autoplaying; with preview focused, Space or `k` plays or pauses, arrows seek or adjust volume, `j` and `l` seek ten seconds, `m` mutes, and Esc or `q` stops and returns to the list.

See the [feature guide](Docs/features.md) for details, limits, and shortcuts.

## Project Structure

```text
nieves-terminal/
├── Docs/            Feature and command guides
├── include/         Application and shell interfaces
├── modules/         Module registry and implementations
├── scripts/         Build and dependency checks
├── src/             Window, preferences, shell, and themes
├── tests/           Tests
├── Makefile
└── theme.conf       Visual configuration
```

The build places executables and objects under `build/`.

## Technologies

- C, Make y pkg-config.
- Linux, GTK 4, VTE, GtkSourceView 5, GLib/GIO, GdkPixbuf, PCRE2, libsoup 3, JSON-GLib, Fontconfig, and PangoFT2.

## Installation

### Install the latest release

Download the newest GitHub release, unpack it, install dependencies when needed, compile it, and install it in `~/.local`:

```sh
curl -fsSL https://raw.githubusercontent.com/Angeles-HO/Nieves-Terminal/main/scripts/install-release.sh | bash
```

The installer does not replace an existing theme or profile. It also registers Nieves Terminal in the desktop application menu.

### Build from source

Building requires a C compiler (such as GCC or Clang), Make, pkg-config, GTK 4, VTE, GtkSourceView 5, PCRE2, libsoup 3, JSON-GLib, Fontconfig, and PangoFT2 development files. Nex and iav require Python 3 and the listed GObject introspection bindings. On Linux Mint or Ubuntu, install the dependencies with:

```sh
sudo apt install build-essential pkg-config libgtk-4-dev libvte-2.91-gtk4-dev libgtksourceview-5-dev libgdk-pixbuf-2.0-dev libglib2.0-dev libpcre2-dev libsoup-3.0-dev libjson-glib-dev libfontconfig1-dev libpango1.0-dev python3 python3-gi python3-cairo gir1.2-gtk-4.0 gir1.2-gdkpixbuf-2.0
sudo apt install gir1.2-gstreamer-1.0 gir1.2-gst-plugins-base-1.0 gstreamer1.0-plugins-base gstreamer1.0-plugins-good gstreamer1.0-tools
```

For additional codecs such as H.264, optionally install `gstreamer1.0-libav`.

To check dependencies before building, run `./scripts/check-dependencies.sh`. The script checks Makefile modules, tools, linking, and C sources and headers outside generated directories. It summarizes missing dependencies and suggests Debian, Ubuntu, and Mint packages without installing anything. Headers or modules it cannot associate with a package require manual review; the preprocessor reports the first missing header per file. It exits with 0 when all checks pass and 1 when dependencies or checks remain outstanding.

Then, from the project root:

```sh
make
make run
```

`make run` opens the graphical window. `make shell` builds only the console shell at `./build/nieves-shell`; `make run-shell` starts it. `make clean` removes generated build artifacts.

To rebuild, check, and install Nieves in `~/.local` without overwriting the installed theme or profiles, run:

```sh
./scripts/build-install.sh
```

The script installs the project theme only when no installed theme exists. Choose another destination with `PREFIX=/absolute/path ./scripts/build-install.sh`. Restart Nieves to load the new executables.

To install `nt`, its desktop file, and icon under `/usr/local`, run `sudo make install`. Change the destination with `PREFIX`, or prepare a package tree without privileges using `make install DESTDIR=/temporary/path`. PDF previews require Poppler's `pdftoppm`.

Nex can optionally download Font Awesome Free Solid 6.5.1 for the current user after asking once. Use `nex --install-font`, `nex --font-status`, or `nex --remove-font` to manage it. The download and license are verified, and Unicode icons remain available as a fallback. See [FONT-LICENSES.md](FONT-LICENSES.md) for provenance, hashes, attribution, and license details.

## License

Nieves Terminal is available under the [MIT License](LICENSE).

## Project Links

- [GitHub repository](https://github.com/Angeles-HO/Nieves-Terminal)
- [Releases](https://github.com/Angeles-HO/Nieves-Terminal/releases)
- [Issues](https://github.com/Angeles-HO/Nieves-Terminal/issues)
- [Actions](https://github.com/Angeles-HO/Nieves-Terminal/actions)
- [License](LICENSE)

## Usage and Configuration

With a single tab, use `Ctrl+Shift+T` or the context menu to open another. `Ctrl+Shift+N` opens a window and `Ctrl+W` closes the active tab. The [feature guide](Docs/features.md) describes other shortcuts, profiles, aliases, and settings.

Drag a tab to the center of another group to add it, or to one of its four edges to split it. Up to four groups are supported in a 2×2 layout; with four groups, only dropping into the center is allowed. You can also use the tab context menu to move it to another window in the same instance or to a new one. Dropping outside creates another window unless it is the only tab in the original window. Independent instances do not share tabs.

The tab adopts the destination window's visual profile; colors already loaded by the running shell remain until a new shell starts. On X11, the detached window appears at the drop point; on Wayland, its position depends on the compositor.

Each instance uses one private socket at `$XDG_RUNTIME_DIR/nieves/app-<pid>.sock` for its windows. The shell receives `NIEVES_APP_SOCKET` and a stable `NIEVES_TAB_ID` for each terminal; the server checks client credentials and rejects closed-tab IDs. `NIEVES_IMAGE_SOCKET` is an alias for the same path, not an additional socket. The application does not open windows if the runtime directory is not private or the socket cannot be created.

`scrollback_lines` controls the history lines of each terminal: the default is 10000, `0` disables scrollback, and values up to 10000000 are supported. It can be saved in the theme profile.

To edit HTTP requests, run `req -e [file.rest]` inside Nieves or select the new REST tab from the context menu. Send the current request with `Ctrl+Enter` or the gutter; `Ctrl+Shift+Enter` runs all requests in order and asks for confirmation for methods other than GET and HEAD. `Esc` cancels sending. The panel retains up to 20 responses and can copy the body or a curl template with header and body values replaced by variables. Outside Nieves, `req -e` uses `$EDITOR`.

The editor attempts to hide known `.env` and `$processEnv` values, but cannot identify every possible transformation or directly entered secret: review responses and curl output before sharing. Request dependencies still have to be run manually.

When saving open files, the editor compares disk contents with the loaded version and checks its ETag. If it detects a change, it preserves both the external file and the editor text for comparison. This check is not atomic with the write: a concurrent modification between them can still be lost. Avoid editing the same file in multiple programs at once and keep separate backups.

## Tests

From the project root:

```sh
make test-core
```

This target runs the console, PTY, local network, Nex, `iav`, and catalog suites. It requires Linux with `/proc`, Unix sockets, and IPv4 loopback available; failures are not automatically converted to skips. Enable the optional 100000-file test with `NEX_TEST_SCALE=1 make test-fm`. The optional real font download tests use `NEX_TEST_REAL_FONT=1 make test-fm` and isolated temporary directories.

Before a major release, measure the scale test separately:

```sh
NEX_TEST_SCALE=1 PYTHONDONTWRITEBYTECODE=1 /usr/bin/time -v /usr/bin/python3 -m unittest -v tests.test_fm.NexTests.test_large_directory
```

December 3, 2026 reference: 6.08 s and 62720 KiB maximum RSS, Linux 7.0.0-44 x86_64, Python 3.12.3, and temporary files on ext4; base commit `737878f` with uncommitted local changes. Graphical tests ran concurrently, so this is a reference under concurrent load. The measurement includes file creation and cleanup; `time` RSS is not the simultaneous sum of all process memory.

To run individual or graphical suites:

```sh
make test-prompt
make test-mon
make test-iav
make test-fm
make test-image-overlay
make test-fnote
make test-fnote-gui
make test-req
make asan
```

`make asan` builds in `build-asan` and runs C and shell tests with AddressSanitizer and LeakSanitizer; it does not include graphical tests.

Graphical tests require an available display. `test-fnote-gui` and `test-fm-gui` report `SKIP` without one; a skip is not a pass. To run tab lifecycle checks with Xvfb and D-Bus installed:

```sh
G_DEBUG=fatal-criticals NIEVES_TEST_TABS_ONLY=1 xvfb-run -a make test-image-overlay
G_DEBUG=fatal-criticals NIEVES_TEST_CROSS_DRAG_ONLY=1 xvfb-run -a make test-image-overlay
G_DEBUG=fatal-criticals xvfb-run -a make test-fnote-gui
```

The cross-window test uses XTest when available. If it cannot simulate detaching outside the window, test in a real graphical session: open two windows of the same instance with a terminal in each, note `echo $$` in both, and drag one tab to the center of the other window. Check that the source closes and both PIDs remain unchanged; drag a tab outside, check the PIDs, and merge them again. Also check all four edges, the four-group limit, and that a second independent instance does not accept those tabs. On Wayland, check detachment without requiring a specific position.

To manually check socket permissions from a Nieves shell with `socat` installed:

```sh
sudo -u nobody socat - "UNIX-CONNECT:${NIEVES_APP_SOCKET},socktype=5" </dev/null
```

This should fail with permission denied: the runtime directory and socket are private. `socktype=5` selects `SOCK_SEQPACKET`. This check only tests filesystem permissions; UID comparison via `SO_PEERCRED` is covered separately in `test-fnote-gui`. Do not change the real instance's permissions to run the check.

To measure an isolated concurrent workload on Linux:

```sh
G_DEBUG=fatal-criticals xvfb-run -a make test-performance
```

The test runs three rounds in one application: two windows with four groups each, eight terminals, two builds, notes, `fnote` captures, and local REST requests. It checks results and reports graphical process RSS, total process-tree RSS, descriptors, timings, and maximum observed dispatch time. Compare RSS after closing windows in rounds 1 and 3; this difference alone does not prove a leak. Total RSS counts shared memory more than once; maximum dispatch time is not a frame-latency measurement. On glibc, RSS after `malloc_trim` is also shown as a diagnostic, without applying it to the application; it is called between rounds, so allocator conditions may differ. Test files remain in the temporary directories listed under `artifacts`.

## License

Project code is distributed under the [MIT license](LICENSE). Images have a separate [license and trademark notice](IMAGE-LICENSE.md). The optional icon font has its own [license and attribution](FONT-LICENSES.md); the combined Nerd font is not included while its audit remains open.
