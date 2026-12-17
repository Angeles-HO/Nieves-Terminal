# Commands

This guide covers commands built into the Nieves Terminal shell. Other commands, such as `ls` or `git`, run through `/bin/sh` or, if configured, Bash with `~/.bashrc_nt`; their options depend on each program.

<a id="opciones-reservadas"></a>

## Reserved Options

Reserved options have the same meaning across commands and are rejected when unavailable. Other short options have command-specific long equivalents. Forced, bulk, or difficult-to-undo operations use long options only. Individual removal retains `-rm` for compatibility with the command contract.

| Short | Long        | Meaning                |
| ----- | ----------- | ---------------------- |
| `-h`  | `--help`    | Help                   |
| `-l`  | `--list`    | List                   |
| `-i`  | `--info`    | Show details           |
| `-c`  | `--create`  | Create                 |
| `-e`  | `--edit`    | Open in editor         |
| `-rm` | `--remove`  | Remove                 |
| `-f`  | `--find`    | Find text              |
| `-o`  | `--output`  | Write output to a file |
| `-n`  | `--count`   | Count                  |
| `-y`  | `--yes`     | Skip confirmation      |
| `-v`  | `--verbose` | More detail            |
| —     | `--force`   | Overwrite or force     |
| —     | `--json`    | Structured output      |

Each built-in command accepts `-h` and `--help` to display help in English. Help text is maintained in separate INI files under `lang/en/`, such as [fnote.ini](../lang/en/fnote.ini), and installed with the shell; there is no language selector yet. This separation covers help, not all messages or command output.

The `todo`, `mon`, and `pinfo` commands and direct `req` requests implement `--json`. This writes one JSON object to stdout without color or terminal escape bytes, even on a TTY. The root includes `version: 1`. A failure includes `error` and `code`, matching the exit status, and may also include partial results:

```json
{ "version": 1, "error": "Invalid arguments", "code": 2 }
```

Shell syntax errors before command dispatch, such as unclosed quotes, do not reach the module and do not use this format.

## Interface Changes

Removed forms exit with status 2 and indicate their replacement without applying changes:

| Before                                        | Now                                                                 |
| --------------------------------------------- | ------------------------------------------------------------------- |
| `profile -d`                                  | `profile default`                                                   |
| `req -s METHOD URL`                           | `req METHOD URL`; history still supports `req -l ID -s` or `--send` |
| `icat -h HEIGHT PATH`                         | `icat -H HEIGHT PATH` or `--height`                                 |
| `pinfo -l DIR`                                | `pinfo -v DIR`; `-l` now lists rules                                |
| `z -o N`                                      | `z N`                                                               |
| `todo -d N`                                   | `todo -rm N` or `--remove`                                          |
| `wallpaper -c` or `--clear`                   | `wallpaper -rm` or `--remove`                                       |
| `wallpaper -o N`                              | `wallpaper --opacity N`                                             |
| `wallpaper -fill`, `-fit`, `-center`, `-tile` | `wallpaper -m MODE` or `--mode MODE`                                |
| `mon -h -n` or `mon --help -n`                | `mon --keys`                                                        |

To replace an existing alias with `alias -c`, add `--force`.

## Implemented Features

### Monitoring

- [`mon port`](#mon) - ports, owning process, and approximate TCP traffic per port; UDP counters unavailable
- [`mon net`](#mon) - interfaces, bandwidth, established TCP connections, and errors
- [`mon disk`](#mon) - per-disk I/O, usage, inodes, and latency
- [`mon temp`](#mon) - sensors, temperature, battery, and fans

### Safety

- [`killport`](#killport) - sends SIGTERM to the identifiable owner of a port, with confirmation

### Existing Commands

- [`alias -e`](#alias) - edits an alias command in `$EDITOR`

## Basic Commands

| Command                   | Description                                          |
| ------------------------- | ---------------------------------------------------- |
| `help`                    | Shows help and available modules.                    |
| `exit`                    | Closes the shell session.                            |
| `reload` or `nt --reload` | Restarts the Nieves window in the current directory. |

`cd` accepts relative or absolute paths and `~`; quote paths containing spaces. On exit, the shell returns the status of the last command executed, or `0` if none ran. Empty lines and `exit` do not change that status.

The prompt indicator refers to the previous command, not the one being typed. Pipes and redirections support built-ins, for example `ts 0 | cat` or `mon --json | jq .`. As in `/bin/sh`, a pipeline returns the status of its last stage, so an earlier failure can be hidden. Stages run in separate processes: `cd`, `z`, and theme changes in a pipeline do not modify the parent shell, although persistent operations such as saving an alias affect their files.

After building, `reload` or `nt --reload` starts the updated executables and closes the old window. It works only inside Nieves and requires a window with one tab and no active processes, to avoid losing other sessions or jobs. If startup fails, the current window remains open. Terminal contents and visible scrollback are not preserved; saved command history is.

Commands that interact with the Nieves window use `NIEVES_APP_SOCKET` and their terminal's `NIEVES_TAB_ID`. If a tab moves to another window in the same instance, `fnote --open`, `req -e`, and `mon`'s `Ctrl+G` act on the current window even if the original closes. The socket is private and client credentials are checked; a closed tab no longer accepts requests. `NIEVES_IMAGE_SOCKET` is a compatibility alias for the same socket. See [Features](features.md#uso-de-la-terminal) for movement controls.

## z

The shell records successful interactive `cd path` changes and successful `z` jumps with their timestamps. `z -l` lists history by frequency, showing entry numbers and visit counts separately. `z 1h` or `z -l 1h` filters the last hour; minutes (`m`), days (`d`), and weeks (`w`) are also accepted, although only the last 24 hours are retained.

In a terminal, `z` without arguments opens the directory selector: ↑ and ↓ navigate the list, Enter opens the selected directory in the file manager without closing the selector or changing the terminal directory, and `q` or Esc exits. Entering a number and pressing Enter changes the terminal directory to that entry and closes the selector. `z number` also changes to the entry in the most recent list without opening the file manager. If input or output is not a terminal, `z` prints the list without waiting for keys. `z --interactive` explicitly requests the selector.

`z 1` changes to the first directory of the last displayed list, even if filtered, provided it has a current visit. Before any list is displayed, the number applies to the complete history. `z text` changes to the most frequently visited existing fuzzy match; use `z -- 123` for numeric search text or `z -- -text` for text beginning with `-`. Jumps currently use frequency, not a frecency score. See `z -h` or `z --help` for help.

Visits are stored with `0600` permissions in `$XDG_STATE_HOME/nieves-terminal/directories`, or `~/.local/state/nieves-terminal/directories`. Running `z` removes visits older than 24 hours; there is no background cleanup or count limit. The record contains paths and timestamps and can be deleted if unwanted. It does not record `cd` without arguments or non-interactive `cd`; successful `z` jumps are also recorded in non-interactive mode.

## nex · Nex

`nex [DIR]` opens Nex in the specified or current directory. Use the arrow keys to navigate, `/` to filter, `.` for hidden entries, `i` for metadata, and `?` for available keys. `o` opens the graphical file manager; `e` and `E` use the external editor. Nex does not execute the selected file.

`Ctrl+X` opens or closes a quick console below the directories. `Tab` switches between the list and the console; the mouse can also select a panel. Page Up and Page Down, or the wheel over the panel, scroll output. The console retains the directory open when it started, even when navigating Nex; reopening it uses the current directory. It runs each command with `/bin/sh`, captures stdout and stderr, and supports pipes and redirections. It is not an interactive terminal: programs requiring interactive input are unsupported, and `cd` only affects the command containing it. Closing the panel terminates the active command.

In the list, Enter or → opens a directory or focuses file contents. In a file, ↑/↓ and Page Up/Page Down scroll vertically; ←/→ scroll horizontally, Home/End reach the ends, and `g`/`G` go to the first/last line. `w` toggles line wrapping and Esc returns to the list. Holding ← stops at the first column; release and press again to return to the list. The wheel scrolls vertically and Shift+wheel horizontally. `nex_key_release_ms=0` in `nieves.conf` derives the pause from keyboard delay; a positive integer sets it in milliseconds.

Nex opens files in an external editor. It uses `editor_command`, then `$VISUAL`, then `$EDITOR`; `editor_command` accepts `{file}` and `{line}`. If none is configured, Nex shows its read-only preview and a warning. Use `a` to choose a registered application for the file.

The built-in `fnote -e` and REST editor analyzes files off the graphical thread and loads a validated copy with character wrapping. `editor_max_size=2MB` and `editor_max_line=5000` can lower, but not raise, the opening limits: the built-in maximum is 2 MiB and 5000 characters per line. Size accepts `B`, `KB`, and `MB` suffixes based on 1024. Files exceeding the limits, containing NUL, or not encoded as UTF-8 use the external editor or a read-only preview. Highlighting is disabled for files over 512 KiB or lines over 1000 characters. Editing and pasting also respect the maximum limits of 2 MiB and 5000 characters per line.

The footer offers clickable actions: `o` shows the selection in the file manager, `e` edits it, `a` selects a registered application for its type, and `x` uses the default. One click selects an entry; double-click opens it or focuses its preview. Ctrl+click is equivalent to `o` and uses the full path even if the name is clipped. Side shortcuts navigate with one click. `/` filters by case-insensitive substring; Enter keeps the filter and Esc cancels it while editing. `s` opens sorting by name, size, date, or extension; arrows scroll options when they do not fit. Directories and hidden files remain in separate groups. `nex_sort=name|size|date|extension` sets initial ordering and `nex_sort_headers=false` disables extension separators in `nieves.conf`.

In the interactive Nieves shell, `q` exits in the current directory and `Q` exits without changing it. `Ctrl+C` interrupts Nex without closing the terminal or changing the shell directory; it returns status 130 and terminates any active quick-console command. The standalone `nex` executable cannot change its parent shell's directory. `nex --pick` writes only the selected path to stdout; cancellation returns 130. `--hidden` and `--no-preview` are also supported.

The theme accepts `nex_icons=auto|nerd|unicode|none`. In `auto` (the default), Nex prioritizes a Nerd font already loaded by Nieves; otherwise it uses Font Awesome Free when Nieves confirms it is loaded, or Unicode as a fallback. `nerd` forces Nerd icons, `unicode` forces Unicode, and `none` removes entry and preview icons. Older profiles still read `fm_icons`; if both keys appear in the same file, `nex_icons` takes precedence.

If the font is missing and Nex runs interactively, it asks once whether to install Font Awesome Free for your user. The decision is stored in `$XDG_STATE_HOME/nieves-terminal/nex-font-prompt` (default `~/.local/state/nieves-terminal/nex-font-prompt`); declining retains the fallback. You can also manage the font with:

```sh
nex --install-font
nex --font-status
nex --remove-font
```

Installation downloads and verifies both the font and its license before writing to `$XDG_DATA_HOME/nieves-terminal/fonts/` (default `~/.local/share/nieves-terminal/fonts/`), without `sudo` or changes to system fonts. Nieves attempts to load it in the open session; if downloading, verification, or loading fails, Nex retains the fallback. It is not activated automatically outside Nieves. After removal, restart Nieves to unload it from the running graphical process.

The alternative is unmodified **Font Awesome Free Solid 6.5.1**. Font: [fa-solid-900.ttf](https://raw.githubusercontent.com/FortAwesome/Font-Awesome/6.5.1/webfonts/fa-solid-900.ttf), SHA-256 `f1ce0da12a01f7ec15ae69c4ed54999ea875bd236e62fef58ac4ddbcb39b367a`. License: [LICENSE.txt](https://raw.githubusercontent.com/FortAwesome/Font-Awesome/6.5.1/LICENSE.txt), SHA-256 `0aa8f86525273b2efa4f40f4272a188e187704252170e979dc06879adf68d43c`. Font files are licensed under SIL Open Font License 1.1, Copyright (c) 2023 Fonticons, Inc. (https://fontawesome.com), with Reserved Font Name "Font Awesome". They are saved as `FontAwesome-Free-Solid-6.5.1.ttf` and `FontAwesome-Free-6.5.1-LICENSE.txt` in the path above. The combined Symbols Nerd Font is not downloaded: its audit remains open.

Colors come from `ls_*` and the `req` JSON palette. Local rules in `$XDG_CONFIG_HOME/nieves-terminal/fm/icons.ini` override package rules by key. Preferences (`fm_quit_cd`, `fm_show_hidden`, `fm_metadata`, `fm_preview`, `fm_date`, `fm_sort`, and `editor_command`) belong in `nieves.conf`. To use an IDE, for example, set `editor_command=code -g {file}:{line}`.

## iav

`iav FILE` plays audio or video in an interactive terminal. `iav -i FILE` inspects the file without playing it; add `--json` for structured metadata. `-w WIDTH` and `-H HEIGHT` limit video dimensions. `--start TIME` accepts seconds, `M:SS`, or `H:MM:SS`; `--volume N`, `--mute`, `--loop`, and `--no-video` set initial playback options.

Space or `k` toggles pause; left and right arrows seek five seconds, `j` and `l` seek ten, up and down adjust volume, and `m` mutes. Number keys seek by tenths; `n` and `N` move forward or backward through media of the same type. `q` or Esc stops playback. The bar supports click and drag to seek and the wheel to adjust volume.

In `$XDG_CONFIG_HOME/nieves-terminal/nieves.conf` (or `~/.config/nieves-terminal/nieves.conf`), `iav_show_previous=true` shows the previous button and `iav_autoplay_next=true` plays the next item when playback ends. Both default to disabled. In Nex, neighbors follow the visible order and filter; standalone `iav` uses natural directory order.

## preview

`preview FILE` displays an image or the first page of a PDF. PDFs require Poppler's `pdftoppm`; the page is converted in a private temporary directory and displayed with `icat`. Use `preview -- FILE` for paths beginning with `-`. Images are not displayed outside an interactive terminal.

## alias

Manage Nieves aliases. `COMMAND` is the text executed when the alias is invoked; `DESCRIPTION` is optional when creating it.

| Command                               | Description                                    |
| ------------------------------------- | ---------------------------------------------- |
| `alias -c NAME COMMAND [DESCRIPTION]` | Create an alias; `--force` allows replacement. |
| `alias -e NAME`                       | Edit the command with `$EDITOR`.               |
| `alias -ev NAME COMMAND`              | Change an existing alias command.              |
| `alias -ed NAME DESCRIPTION`          | Change its description.                        |
| `alias -rm NAME`                      | Remove the alias.                              |
| `alias -l`                            | List Nieves aliases.                           |
| `alias -i NAME`                       | Show alias details.                            |

Names accept up to 64 ASCII letters, numbers, hyphens, and underscores; built-in command names are reserved. Aliases accept extra arguments and can be chained, but cannot form cycles. Quote commands and descriptions containing spaces:

```sh
alias -c ll "ls -la" "List files"
ll /tmp
alias -i ll
```

Nieves aliases are independent of Bash aliases and stored in user configuration. See [Features](features.md#alias-de-nieves) for details.

`alias -e NAME` opens the current command in `$EDITOR` (or `vi` if unset). Save a single nonempty line; the description is retained. If the editor fails or the command changes while being edited, the edit is not saved.

## pinfo

Detects JHipster, Maven, Gradle, Node.js, React, Angular, Spring Boot in Maven, Python, Make/CMake, and Docker Compose using INI rules. It groups results by project directory and shows discovered versions without running project scripts.

The text report identifies each project by name and relative root. Only categories with findings are shown; Node.js and Python appear under runtime, and declarations inside `.devcontainer` belong to the parent project's development environment. Rows with the same component, version, and type are grouped; `-v` retains all evidence. Columns indicate component, version, and type: `DECLARED` denotes a declaration, `DEFAULT` a default, `WRAPPER` a wrapper, and `EFFECTIVE` a value marked as such by the rule. None verifies the installed tool; `—` indicates no version was extracted. The JDK requirement is a derived range, not a check of the environment.

Dependency validation remains `PENDING`. The states `DETECTED` (found in the environment), `VALID` (compatibility verified), and `MISSING` (absence verified) are reserved for actual checks and are not inferred from files. The summary counts detections, not unique files: one manifest can declare multiple technologies. The Obsidian Mono palette is used only in a color terminal and disabled by `NO_COLOR`. Use `--json` for automation and `-v` to locate declarations.

```text
pinfo [DIR]                    Detect files in the current directory or DIR.
pinfo -v|--verbose [DIR]       Show evidence file and line and identical copies.
pinfo -l|--list [--json]       List loaded rules and their origin.
pinfo --json [DIR]             Return a JSON object with detections.
pinfo --depth N [DIR]          Search up to N subdirectory levels (0 to 64; default 1).
pinfo -i|--info RULE           Show an available rule.
pinfo -h|--help                Show help.
```

Included rules are installed in `share/nieves-terminal/pinfo/`; rules in `$XDG_CONFIG_HOME/nieves-terminal/pinfo/` or `~/.config/nieves-terminal/pinfo/` can replace them by `id`. In `[rule]`, `detect` accepts filenames or patterns separated by `;`, without paths. `json_has` requires at least one JSON text property, `json_object` requires an object, and `json_version` extracts a declared version without requiring its presence. `xml_maven` checks Maven coordinates and `xml_version_property` can warn when a local property differs from the discovered version.

In `[extract]`, each key has the form `name.type`, where `type` is `declared`, `default`, `wrapper`, or `effective`. The value is a chain of extractors separated by `|`; the first result found is used. An empty JSON string counts as an explicit value and does not fall back to the next extractor:

| Extractor                 | Selection                                                                                             |
| ------------------------- | ----------------------------------------------------------------------------------------------------- |
| `xml:FILE:PATH`           | Absolute element path, with `//` and predicates such as `plugin[artifactId='maven-compiler-plugin']`. |
| `json:FILE:path.to.field` | Scalar JSON field.                                                                                    |
| `properties:FILE:key`     | Java property, including escapes and continuations.                                                   |
| `regex:FILE:PATTERN`      | First captured group in a UTF-8 text file.                                                            |

The JSON extractor accepts comments and trailing commas in `devcontainer.json` files, preserving original evidence lines.

Extractor files are relative to the detected manifest directory; absolute paths, `..`, and symlinks are rejected. Manifests are limited to 2 MiB. `${...}` properties in the same POM are resolved when possible; inherited or cyclic properties are marked unresolved. No rules are loaded from the analyzed project and no scripts are executed. `target`, `build`, `out`, common dependency directories, and `.classpath` outputs with `kind="output"` are skipped. Identical manifests are shown once; `-v` lists identified copies.

The Maven rule prioritizes compiler plugin configuration, including in `pluginManagement`, over POM properties. It warns if `source` and `target` differ. `[compat.java]` maps the declared level to a derived JDK range, for example `1.6 = 8..11`; it does not check what is installed. The wrapper, devcontainer default, and `maven.version` are shown separately. `build.args.MAVEN_VERSION` takes precedence over Dockerfile `ARG MAVEN_VERSION`; a `maven.version` property does not imply the installed or wrapper version. Inherited POMs are not resolved.

For example, a user rule can change Java priority without recompiling. When replacing the entire rule, also include any other extractors and ranges you want to keep:

```ini
[rule]
id=java-maven
name=Java / Maven
detect=pom.xml
[extract]
java.declared=xml:pom.xml:/project/properties/java.version | xml:pom.xml:/project/properties/maven.compiler.release
[compat.java]
1.6=8..11
17=17..
```

In JSON, `version` is `1`, `detections` contains detections and their typed `values` with `value`, `evidence`, `line`, and `selector`; `jdk_range` appears when a compatibility entry exists. `projects` groups `detections` indices by `root`, and `warnings` collects errors and discrepancies. `-v` includes identical copies. `pinfo -l --json` returns `rules` with their file and origin. A declared or default version does not necessarily represent the effective or installed version: `verification: "not_implemented"` indicates tools have not been checked. The exit status is `0` after analysis, `1` if the directory cannot be opened or the requested rule does not exist, and `2` for invalid arguments.

## todo

`todo` scans the current directory and subdirectories when run, showing tasks found in comments of files with recognized languages. Default keywords are `TODO`, `FIX`, `FIXME`, `BUG`, and `ERROR`; replace them with, for example, `todo_keywords=TODO,BUG` in `nieves.conf`. Supported forms include `//TODO:text`, `# TODO(name): text`, `TODO - text`, and `@todo text`. Keywords are matched whole and in uppercase, except `@todo`. Output includes language, file, line, and text.

Included rules are installed in `share/nieves-terminal/todo/languages.ini`; `$XDG_CONFIG_HOME/nieves-terminal/todo/languages.ini` can replace sections by id or add languages. On extension or name conflicts, the user rule wins and, within the same file, the first wins. Rules are not loaded from the project. `.m` has no default rule because it is ambiguous; Ruby `=begin`/`=end` blocks and assemblers are not included. `todo_python_docstrings=true` also searches Python triple-quoted strings and `todo_markdown_text=true` searches Markdown text. Analysis is lexical, not a full compiler; complex constructs or embedded syntax can produce incorrect matches.

In a Git repository, `git ls-files --cached --others --exclude-standard` is used; `--no-gitignore` forces the internal walker. Outside Git, these names are excluded: `.git`, `node_modules`, `vendor`, `target`, `build`, `dist`, `out`, `bin`, `obj`, `.gradle`, `.mvn`, `.venv`, `venv`, `__pycache__`, `.pytest_cache`, `.idea`, `.vscode`, `.next`, `.nuxt`, `coverage`, `.cache`, `.terraform`, and `Pods`. `todo_exclude` in `nieves.conf` replaces that list for the internal walker; separate names with commas or spaces. For example, `todo_exclude=.git,build,build-vulkan`.

`--include PATH` includes a path even if excluded; `--exclude PATH` adds an exclusion. Both may be repeated, and inclusion wins for the specified path and its contents, except `.git`, which is never traversed. Paths must exist, be relative to the scan root, and not traverse symlinks. Symlinks, binary files, and files over 1 MiB are skipped; scans are limited to 10,000 results and 64 levels of depth. Errors and reached limits are reported in output or JSON.

Cache and snapshot are independent per directory and stored in `$XDG_STATE_HOME/nieves-terminal/todo`, or `~/.local/state/nieves-terminal/todo`, using atomic writes and `0600` permissions. The cache reuses metadata or SHA-256 and is invalidated when rules or configuration change; `--force` rescans. `todo -l` reads the last snapshot without walking files. `todo -rm N` dismisses a task without modifying its file: it remains dismissed until its text changes. In an interactive terminal, when there are more than 20 results, the menu supports navigation with `<`, `>`, a page number, or `q`.

`todo --json` also accepts scan options and writes an object to stdout with `items` (`type`, `lang`, `path`, `task`), `files`, `opened`, `analyzed`, `cached`, `errors`, `truncated`, `skipped_files`, `skipped_directories`, and `shortened_tasks`. `truncated` indicates the result limit was reached. Both normal and JSON scans return `3` if a limit was reached, truncation occurred, or reading failed; `0` indicates a complete scan within the described exclusions. Persistence failures return `1` and invalid arguments return `2`.

```json
{
  "version": 1,
  "errors": 0,
  "truncated": false,
  "skipped_files": 0,
  "skipped_directories": 0,
  "shortened_tasks": 0,
  "items": [{ "type": "TODO", "path": "main.c:1", "task": "TODO: example" }]
}
```

## ts

`ts [MILLISECONDS]` shows a Unix timestamp in milliseconds, its local date, and an approximate distance from the present. Without an argument it uses the current time. Negative values are accepted, for example `ts -1`.

## wallpaper

`wallpaper PATH` applies an image shared across the window and copies the file to `$XDG_CONFIG_HOME/nieves-terminal/wallpapers/` (or `~/.config/nieves-terminal/wallpapers/`). With a selected profile it is saved there; without one it lasts for the session and a warning is shown. Tabs, notes, and responses can show the image depending on their opacity.

`wallpaper` shows settings; `wallpaper -m fill|fit|center|tile` changes the fit, `wallpaper -d N` sets dimming, and `wallpaper --opacity N` sets image opacity, both from 0 to 100. `wallpaper -a focus|always|never` changes animation policy and `wallpaper -b true|false` enables or disables pausing on battery. `wallpaper -rm` or `--remove` removes the background without deleting the copy. These options are also saved in the active profile. Preferences can select the image and adjust and preview these values.

Requires a Nieves window and a readable image up to 32 MiB and 64 million pixels. Animated GIFs play at up to 30 fps with one instance per window; the profile supports `wallpaper_animate=focus|always|never` and `wallpaper_pause_on_battery=true|false`. Support for other animated formats depends on the installed GdkPixbuf decoder. Videos are not implemented yet. Tab opacity and dimming affect backgrounds, not text.

## killport

`killport PORT` finds listening TCP sockets and local UDP sockets for the specified port number. If it identifies a single owning process, it shows its PID and name and asks for confirmation; `s` or `y` sends `SIGTERM`, and any other response cancels. It requires an interactive terminal and does not use `SIGKILL`.

It sends no signal if multiple owners are visible, any socket cannot be associated with a process, or the owner changes during confirmation. Visibility depends on `/proc`, permissions, and the network namespace; a descriptor shared with an inaccessible process may not be detectable. PID 1 and the shell itself are protected, and `pidfd` support and signal permissions are required. `SIGTERM` can be ignored and does not guarantee that the port becomes free.

## profile

Manage visual profile selection from the shell:

| Command            | Description                                                                           |
| ------------------ | ------------------------------------------------------------------------------------- |
| `profile -l`       | List `default`, saved profiles, and `config` when available.                          |
| `profile -c NAME`  | Create and select a profile from current settings without overwriting another.        |
| `profile -e NAME`  | Edit a saved profile with `$VISUAL`, `$EDITOR`, or `vi`.                              |
| `profile -rm NAME` | Remove a saved profile that is not selected.                                          |
| `profile default`  | Deactivate the current profile and select `default`.                                  |
| `profile NAME`     | Apply the profile to the current window and shell and remember it for future windows. |
| `profile -p NAME`  | Compatible form of `profile NAME`.                                                    |

`NAME` can be a saved profile, `default`, or `config` if user configuration exists. `-c` also preserves the temporary background and its settings; `-e` requires a saved profile and reloads changes if it is selected. `default` and `config` cannot be edited with `-e` or deleted. To remove the selected profile, first use `profile default`; selection is stored in `$XDG_CONFIG_HOME/nieves-terminal/selected-profile` or `~/.config/nieves-terminal/selected-profile`, and profiles in the `profiles/` subdirectory.

When moving a terminal to another window, its appearance adopts the destination profile; colors already loaded by the shell for the prompt and commands remain until a new shell starts.

For profiles whose names begin with `-`, use `profile -p NAME`, since those arguments may have special meaning.

## icat

```text
icat [-w WIDTH | --width WIDTH] [-H HEIGHT | --height HEIGHT] [--] PATH
```

`WIDTH` and `HEIGHT` are positive integers in pixels. With only one, the aspect ratio is preserved; with both, the specified size is used, adjusted to fit the terminal if necessary. Without options, the default fit is retained. Options may appear before or after the path; use `--` before a path beginning with `-`.

`icat -h` or `icat --help` shows help.

Displays the image at `PATH` in an interactive terminal. Relative and absolute paths and `~` are supported; quote paths containing spaces. Outside a Nieves window it uses a text-terminal-compatible representation: dimensions refer to pixels in that representation, not necessarily physical screen pixels. Redirecting output to a file or pipe is not supported.

## mon

```text
mon [cpu | gpu | mm | proc | port | net | disk | temp | -t [N] | --top [N] | -1 | --once | --json | --keys | -h | --help]
```

| Command                  | Description                                                                          |
| ------------------------ | ------------------------------------------------------------------------------------ |
| `mon`                    | Open the CPU, memory, GPU, and system overview.                                      |
| `mon cpu`                | Show CPU and logical thread information.                                             |
| `mon gpu`                | Show detected GPUs.                                                                  |
| `mon mm`                 | Show RAM, swap, and AMD VRAM.                                                        |
| `mon proc`               | Open the full process view, without a ten-row limit.                                 |
| `mon port`               | Show approximate TCP traffic by port and listening ports with accessible processes.  |
| `mon net`                | Show interfaces, traffic rates, link speed, errors, and established TCP connections. |
| `mon disk`               | Show I/O, average latency, and filesystem and inode usage.                           |
| `mon temp`               | Show available thermal sensors, fans, and batteries.                                 |
| `mon -t [N]`             | Show processes with the highest CPU usage.                                           |
| `mon --top [N]`          | Equivalent to `mon -t [N]`.                                                          |
| `mon -1`                 | Show a single sample without terminal sequences.                                     |
| `mon --json`             | Show a CPU, memory, and GPU sample in JSON.                                          |
| `mon -h` or `mon --help` | Show brief help and main keys.                                                       |
| `mon --keys`             | Show navigation controls and process actions.                                        |

`N` is the maximum number of processes and must be a positive integer; the default is 10. In an interactive terminal, `mon` updates continuously and exits with `q` or `Ctrl+C`; with redirected output it shows one sample. The parameters above cannot be combined. See [Features](features.md#monitor-del-sistema) for controls and metrics.

`mon --json` takes two CPU readings approximately 200 ms apart. It includes `cpu_percent`, memory in bytes, and a `gpus` list with available metrics; `null` represents unknown data and an empty list means no GPUs were detected. It does not yet include processes, networking, disks, or general sensors. If the GPU directory cannot be accessed, `gpus` is `null`.

Each GPU includes `name`, `driver`, `busy_percent`, `vram_used_bytes`, `vram_total_bytes`, `frequency_mhz`, `max_frequency_mhz`, `temperature_celsius`, and `power_watts`; unknown values are `null`.

```json
{
  "version": 1,
  "cpu_percent": 12.5,
  "memory": {
    "total_bytes": 2048,
    "available_bytes": 1024,
    "swap_total_bytes": 0,
    "swap_free_bytes": 0,
    "cached_bytes": 256,
    "buffers_bytes": 128
  },
  "gpus": []
}
```

In the four new views, `↑`/`↓` scroll, space pauses, `+`/`-` changes the interval, and `q` or `Esc` exits. With redirected output, one sample is taken without terminal sequences; rates are calculated between two readings.

`mon port` shows `?` when it cannot associate a socket with a process. The traffic table sums rates by local port number for established TCP sockets present in both samples, including IPv4 and IPv6. RX is received bytes and TX CONF is application bytes acknowledged by the receiver; these are not interface bytes and exclude headers and retransmissions. Figures are approximate: they exclude connections opened or closed between samples and traffic in other TCP states. `-` indicates no comparable pair of samples; UDP does not have these counters. Reading uses `sock_diag` without requiring root, but it may be unavailable depending on the kernel, permissions, or network namespace. `mon net` rates are per interface. `mon disk` calculates average latency from operation counters and queries usage only for recognized local mounts, not network or FUSE mounts. Sensors and link speed depend on hardware and permissions.

Text in the new views and help supports INI files with a `[mon]` section; missing keys use English. To use the example [es.ini](../modules/mon/lang/es.ini), start Nieves from another shell with `NIEVES_MON_LANGUAGE_FILE` pointing to that file. This does not yet translate all earlier `mon` text.

```sh
NIEVES_MON_LANGUAGE_FILE="$PWD/modules/mon/lang/es.ini" ./build/nieves-terminal
```

## fnote

Notes associated with the current Git repository or, outside one, the working directory.

```text
fnote | fnote -c NAME | fnote -e NAME|N | fnote -i NAME|N
fnote -l | fnote -f TEXT | fnote -rm NAME|N [-y]
fnote --run COMMAND [-c NAME] [--open] [--append | --force] [-q]
COMMAND 2>&1 | fnote [-c NAME] [--open] [--append | --force]
```

| Command                      | Description                                                   |
| ---------------------------- | ------------------------------------------------------------- |
| `fnote`                      | Open a new note; with redirected stdin, capture its contents. |
| `fnote -c NAME`              | Create and open a named note.                                 |
| `fnote -e NAME\|N`           | Open an existing note.                                        |
| `fnote -i NAME\|N`           | Show a note's contents.                                       |
| `fnote -l`                   | List project notes.                                           |
| `fnote -f TEXT`              | Search literal text; `--find` is also supported.              |
| `fnote -rm NAME\|N [-y]`     | Delete a note after confirmation; `-y` skips confirmation.    |
| `fnote -h` or `fnote --help` | Show help.                                                    |

Files are stored in `<Desktop>/fnote/<project>/<name>-<Unix milliseconds>.md`, or under `fnote_dir/<project>/` if that absolute path is configured. The project is the name of the Git repository root containing the current directory; outside Git it is the name of the directory itself. A header retains the full path and distinguishes projects with the same name. Notes in older `<project>-fnote` folders appear in listings and remain in their original location, without automatic migration.

Spaces in names become hyphens, and slashes and control characters are removed. An unnamed graphical note is saved as `nota-<milliseconds>.md`. Creating another note with the same name creates a new version and reports the count. `fnote -l` shows name, readable date, and number, grouping versions of each name with the newest first. Numbers refer to the current listing; numeric names are interpreted as list numbers. Selecting by name uses the newest version. If there are multiple versions, `-rm NAME` confirms deletion of the newest; `-y` skips that confirmation. Search is case-sensitive and displays `N:LINE: excerpt`.

To capture a new command or pipe output:

```sh
fnote -c "notas rapidas"
fnote --run "make test" -c temporal --open
make test 2>&1 | fnote -c temporal --append
fnote --run "make test" -c temporal --force -q
```

Without `-c`, captures use `run-<command>-<milliseconds>.md` or `stdin-<milliseconds>.md`. A repeated capture name creates another version; `--append` adds a section to the newest version and `--force` replaces it. If none exists, both create a note. These options require a name and are mutually exclusive.

`--run` uses the Nieves dispatcher, including its aliases and `~/.bashrc_nt` when available. It preserves stdin, displays stdout and stderr on their respective channels, and stores text without ANSI or OSC, resolving carriage returns and replacing invalid UTF-8. `-q` or `--quiet` suppresses displayed output, only with `--run`. The result is the command's exit status; SIGINT is recorded as an interruption and returns 130. If saving or a requested open fails after a successful command, it returns an error. A stdin capture identifies its source and does not know the producer's exit status or duration.

Notes are stored with private permissions (`0600`) and updated atomically approximately every second. Each capture is limited to 10 MB; above that size, up to the first and last 2000 lines are retained, with a notice of omitted lines. Very long individual lines may also be truncated. Accumulated notes have a technical limit near 2 GB. Output may contain sensitive data, and programs may change their format when not writing to a TTY.

`--open` opens the capture in Nieves while it runs: the tab is read-only and becomes editable when it finishes. If the capture exceeds the editor's safe limits, view updates stop and the contents remain in the file. Outside Nieves it shows the path when finished and uses `$EDITOR` if set. `fnote_run_open=true` in `nieves.conf` enables this opening by default. `fnote --run` does not retrieve output from previous commands.

## req

Send HTTP requests and work with REST files.

```text
req [--json] METHOD URL [-H HEADER] [-d BODY]
req -r FILE [--list | --all | --request NAME]
req -e [FILE]
req -l [-n N | ID [-s] | --clear]
req -h | --help
```

`-H` or `--header` adds headers and `-d` or `--data` a body. `-r` or `--file` lists requests in a file; `--all` runs them in order and `--request` runs only the named request, without its dependencies. `-e` or `--edit` opens the REST editor. `-l`, `--list`, or `--history` reads history; `ID -s` or `ID --send` resends an entry and `--clear` deletes history, both with confirmation.

```sh
req GET https://api.example.com/users
req POST https://api.example.com/users -H 'Content-Type: application/json' -d '{"name":"Ana"}'
req -r api.rest --all
req -e api.rest
```

Responses are limited to 2 MB. The CLI and saved response files can reveal secrets; panel and history filtering is not complete. Avoid literal credentials and review output before sharing.

In a terminal, JSON responses are indented and separated by a newline. Redirected or piped output retains the original response body.

In a `multipart/form-data` body, a line containing `< ./file.pdf` inserts the file's raw bytes. Paths are relative to the REST file (or the editor's working directory for an unsaved file). Use a boundary in the `Content-Type` header and in the body. Named responses expose cookies as `{{requestName.response.cookies.cookieName}}`; send a cookie explicitly when required, for example:

```http
# @name csrf
GET http://localhost:8080/management/health

###
POST http://localhost:8080/api/documentos/recepcion
Cookie: XSRF-TOKEN={{csrf.response.cookies.XSRF-TOKEN}}
X-XSRF-TOKEN: {{csrf.response.cookies.XSRF-TOKEN}}
Content-Type: multipart/form-data; boundary=example-boundary

--example-boundary
Content-Disposition: form-data; name="files"; filename="file.pdf"
Content-Type: application/pdf

< ./file.pdf
--example-boundary--
```

For direct requests, `--json` returns `status`, `truncated`, `bytes` (retained bytes), `body`, and `body_encoding`. The body is UTF-8 text when valid and NUL-free; otherwise it is Base64-encoded. Control characters use JSON escapes. A history-save failure appears in `history_error` without changing the request's exit status. Failed or truncated HTTP responses retain body and metadata alongside `error` and `code`; transport failures have no response. `--json` cannot be combined with file, editor, or history modes.

```json
{
  "version": 1,
  "status": 200,
  "truncated": false,
  "bytes": 11,
  "body_encoding": "utf-8",
  "body": "{\"ok\":true}"
}
```

The exit status is `0` for complete HTTP responses below 400, `1` for HTTP or transport errors, `2` for invalid arguments, and `3` for any truncated response, even with an HTTP error status. For compatibility, `--metadata-json` still writes versioned metadata to stderr and the text body to stdout; its errors may be text and binary responses are not written as a body. It cannot be combined with `--json`.

<a id="opciones-de-inicio"></a>

## Startup options

Pass these options when starting `./build/nieves-terminal` or `./build/nieves-shell`; they are not `profile` subcommands:

| Option                                    | Description                                                                 |
| ----------------------------------------- | --------------------------------------------------------------------------- |
| `--profile NAME`, `--p NAME` or `-p NAME` | Start with the specified profile without changing the remembered selection. |
| `--save-profile NAME` or `--sp NAME`      | Save the current theme as a new profile and exit.                           |
| `--list-profiles` or `--lp`               | List saved profiles and exit.                                               |
| `--delete-profile NAME` or `--dp NAME`    | Delete a non-selected saved profile and exit without confirmation.          |

Profile names accept ASCII letters, numbers, hyphens, and underscores; `default` and `config` are reserved names. Saving does not overwrite an existing profile.

The graphical application uses one instance per D-Bus session: starting `nt` again opens another window in the existing process. `nt --tab DIR` opens a tab in the last active window, or creates a window if none exists. `nt --new-instance` starts an independent process; a profile explicitly specified with `--profile` also uses an independent process. These options are not available in `nieves-shell`.

Tabs can move between windows in the same process, but not between independent instances. Moving a tab does not start another shell or stop the existing one; an empty source window closes automatically.

The console shell also supports `--help` or `-h` to show help and `--version` to show the version:

```sh
./build/nieves-terminal --profile trabajo
./build/nieves-shell --help
```

To invoke `req` directly from another shell without starting an interactive Nieves session, use `./build/nieves-shell --req` followed by the `req` arguments, for example `./build/nieves-shell --req GET https://api.example.com/users`.
