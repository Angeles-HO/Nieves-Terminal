# Features, Usage, and Configuration

Commands beginning with `./build/` run from the project root. For building and installing Nieves, see the [README](../README.md#installation).

## Visual Configuration

In `theme.conf`, `normal_text_color`, `normal_text_font_family`, `normal_text_font_weight`, and `normal_text_font_size` configure all terminal text; VTE uses one font and size for all sections. Prompt colors are configured with `user_section_color`, `host_section_color`, `arroba_section_color`, `directory_section_color` (also `dir_section_color`), and `symbol_section_color`. Weights are configured independently with `user_section_font_weight`, `host_section_font_weight`, `directory_section_font_weight`, and `symbol_section_font_weight` (`bold` or `normal`). Colors accept names or hexadecimal values. You can also configure `terminal_background`, `window_width`, and `window_height`.

### Theme Priority

On startup, Nieves uses the first available option in this order:

1. The profile specified with `--profile name` (also `--p` or `-p`).
2. The profile specified in `NIEVES_PROFILE`, if nonempty.
3. The selection remembered after `profile -p name`.
4. `theme.conf` in the directory from which Nieves starts.
5. The project's included `theme.conf`.
6. Built-in defaults, if none of the above can be opened.

In the first three cases, the name can be `default` (the project theme), `config` (the user theme), or a saved profile. `config` refers to `$XDG_CONFIG_HOME/nieves-terminal/theme.conf`, or `~/.config/nieves-terminal/theme.conf` if `XDG_CONFIG_HOME` is not absolute. You can copy the project file there and edit it; Nieves does not create or overwrite it.

If the profile specified by argument or environment variable is missing or invalid, Nieves reports an error and does not start. If the remembered selection is unavailable, it warns and continues with the local theme. Only one file is loaded: missing options use built-in defaults, without merging other files. Invalid values are reported on stderr.

### Visual Profiles

You can save a copy of the current visual settings, list profiles, and open a window with one:

```sh
./build/nieves-terminal --save-profile trabajo
./build/nieves-terminal --list-profiles
./build/nieves-terminal --profile trabajo
./build/nieves-terminal --delete-profile trabajo
```

You can also use the aliases `--sp`, `--lp`, `--p` (or `-p`), and `--dp`, respectively:

```sh
./build/nieves-terminal --dp trabajo
./build/nieves-terminal --sp trabajo
./build/nieves-terminal --lp
./build/nieves-terminal --p trabajo
```

Inside Nieves, use:

```sh
profile -l
profile -c trabajo
profile -e trabajo
profile -p main
profile -p default
profile -p config
```

`profile -l` lists `default`, saved profiles, and `config` when the user theme exists and is readable. `default` uses the included project theme; `config` requires the user theme to exist. `profile name` applies the profile to the current window and shell and remembers it for future windows; `profile -p name` remains supported. It does not modify other open windows. If the selected profile is deleted, Nieves warns and returns to the priority order without a remembered selection. If you change profiles while Preferences is open, close and reopen it before saving.

`profile -c name` creates and selects a profile using the current window settings, including a temporary background, without overwriting existing profiles. `profile -e name` opens a saved profile with `$VISUAL`, `$EDITOR`, or `vi`, and reloads it if selected; it does not edit `default` or `config`.

The same startup arguments work with `./build/nieves-shell`. Profiles are stored in `~/.config/nieves-terminal/profiles/`, or `$XDG_CONFIG_HOME/nieves-terminal/profiles/` when `XDG_CONFIG_HOME` is absolute. Names accept ASCII letters, numbers, hyphens, and underscores; `default` and `config` are reserved. Saving does not overwrite an existing profile. Deleting removes the file without confirmation and does not change open windows. Each profile is an editable `.conf` file with the same settings as `theme.conf`. A `--profile` argument or `NIEVES_PROFILE` overrides the remembered selection only for that instance. Explicitly selecting a nonexistent profile produces an error.

From the right-click menu, **Preferences** edits the selected profile with a separate preview. If the window opened without a profile, provide a new name to create one. **Apply** saves settings and changes the current terminal's font and colors; **Restore** recovers the last applied values and **Cancel** discards pending changes. The profile is rewritten with supported options, without preserving comments. Prompt, suggestion, module, and `ls` colors load when the shell starts, so they require another instance using the saved profile; the configured size is the initial window size. This does not change the default selection of other windows.

The **Terminal** tab adjusts `window_opacity`, `tab_opacity`, `tabbar_opacity`, and `editor_opacity` from 0 to 100. `window_opacity` affects only the background layer, never text or decorations. If `tab_opacity` is unspecified, it is 0 with or without an image, leaving the background visible; `tabbar_opacity` and `editor_opacity` default to 60 and 70. Explicit `tab_opacity` adds opacity to the terminal layer and can obscure window transparency. Remove the key from the profile to restore automatic `tab_opacity`. Preview updates do not modify the window until **Apply** is pressed.

`wallpaper_opacity` independently controls image opacity over the background color, from 0 to 100; the default is 100. It does not affect text or background-color opacity. `wallpaper_dim` adds further darkening.

The **REST** tab customizes `req` editor and response colors and enables or disables persistent history with `req_history`. Available profile color keys are `req_method_color`, `req_url_color`, `req_variable_color`, `req_header_color`, `req_comment_color`, `req_separator_color`, `req_send_color`, `req_status_2xx_color`, `req_status_3xx_color`, `req_status_4xx_color`, `req_status_5xx_color`, `req_json_key_color`, `req_json_string_color`, `req_json_number_color`, and `req_json_literal_color`. An empty key retains the default. Applying a profile updates open REST tabs. See [Commands](commands.md#req) for history privacy limits.

### `ls` Colors

For GNU `ls`, `theme.conf` configures `ls_color` (regular files), `ls_directory_color`, `ls_symlink_color`, `ls_broken_symlink_color`, `ls_executable_color`, `ls_archive_color` (compressed and tar archives), and `ls_old_color` (`.old` files). `ls_file_color` is also accepted as an alias for `ls_color`. Empty values retain existing `LS_COLORS` rules; `ls_font_weight` applies `normal` or `bold` to configured rules. Colors are applied when Nieves starts and appear only when `ls` color is enabled, for example with `ls --color=auto` or an equivalent alias.

<a id="uso-de-la-terminal"></a>

## Terminal Usage

On exit, the shell returns the last command's status, including with redirected input. Empty lines and `exit` without arguments preserve that status; if no command ran, it returns `0`.

The prompt shows `user@host:directory$` (or `#` as root), abbreviating the home directory as `~`. `user_section_color`, `host_section_color`, `arroba_section_color`, `directory_section_color`, and `symbol_section_color` configure each part separately; `prompt_color` is the default for unspecified parts. `cd` changes the current directory; without arguments it returns to `HOME`. `help` shows available built-ins and `exit` closes the terminal. Other commands are passed to `/bin/sh`.

The tab bar is visible even with one tab. `Ctrl+Shift+T` or the context menu opens another; `Ctrl+Shift+N` opens a new window. Bar buttons also open tabs and windows. Each tab has its own shell, directory, search, and images. A new session starts in the active shell's directory if available, otherwise in the application's startup directory. New tabs are selected when opened and can be reordered by dragging. Closing a tab asks for confirmation if a command is active or its status cannot be checked; an idle prompt closes directly. Closing a window applies the same check to all its tabs. Exiting a shell closes only its tab, or the window if it was the last.

With at least two tabs, `Ctrl+Shift+E` moves the active tab to another group, creating a split if necessary. With more than two groups, it cycles by grid position, top to bottom and left to right. Up to four groups are supported in a two-row, two-column grid; when a group becomes empty, its sibling fills the space. The shell and its processes continue when a tab moves. The active tab of an unfocused group is dimmed.

When dragging a tab over a group in the same window or another window of the same instance, drop zones add it to the center or split the group at an edge. Splits respect the two-row, two-column limit and cannot split a group using its own last tab; with four groups only the center is available. Zones fade in and out according to GTK's animation settings. The **Layout** context menu offers eight arrangements; it requires at least one tab per group and preserves tabs when changing layouts. Dividers can be dragged or centered by double-clicking; their proportions persist when the window is resized.

The tab context menu offers **Move to new window** and **Move to** for choosing another open window in the same instance. Dropping outside windows can also create a new window, unless the tab is the only one in its window. The new window inherits the source profile and dimensions. On X11, its position is requested at the drop point; on Wayland, the compositor decides. Independent instances do not share tabs.

On X11, **Open in floating window** moves the tab to a small window kept above others. **Always on top** can be toggled from the tab menu or window options button; the title displays `· encima` while active. This state is not saved across sessions. You can also start a window with `nt --above` or apply the option to the window receiving a tab with `nt --tab directory --above`. On Wayland, these options are hidden and `--above` directs you to the compositor's window menu (`Alt+Space`).

Moving preserves the session and its processes, terminal search and images, notes, and the link between the REST editor and its responses. If the source becomes empty, it closes without confirmation or signals to moved processes. The tab adopts the destination visual profile, while colors loaded by the shell, such as prompt and module colors, remain until another shell starts. Tab indicators and actions use its current window.

Each instance maintains one private socket at `$XDG_RUNTIME_DIR/nieves/app-<pid>.sock`, with credentials checked using `SO_PEERCRED`. Each terminal receives a stable `NIEVES_TAB_ID` and `NIEVES_APP_SOCKET`; `NIEVES_IMAGE_SOCKET` points to the same socket for compatibility. Thus `fnote`, `req -e`, and graphical `mon` actions reach the current window even if the source window closes. Closed-tab IDs are rejected. If the private socket cannot be created, the application does not open windows.

`pane_min_cols` and `pane_min_rows` in `theme.conf` or a profile set each group's minimum size in equivalent columns and rows; defaults are 20 and 5. The minimum depends on font and zoom and includes the tab bar. Splits or layouts that do not fit show a warning and are not applied.

Inside a Git repository, the prompt shows the current branch between the directory and symbol, for example `user@host:~/project (main) $`. This also works in subdirectories, worktrees, and submodules. With detached HEAD, including during a rebase, it shows the first seven commit characters. No branch is shown if Git is unavailable or there is no repository.

`git_branch_color` (also `git_section_color`) sets the branch color using a name or `#RRGGBB`; it defaults to `prompt_color`. `git_branch_font_weight` accepts `normal` or `bold`, defaulting to `normal`. With `git_show_dirty=true`, a star indicates staged, unstaged, or untracked changes; this is disabled by default because status checks can be slow in large repositories. `git_branch_height` is unsupported: VTE uses the same font size for all text, configured with `normal_text_font_size`.

If the branch has an upstream, the prompt shows commits ahead and behind, for example `(main* ↑1 ↓2)`, omitting zero counts. `git_show_ahead_behind=false` disables this query; it is enabled by default. `git_ahead_color` and `git_behind_color` accept names or `#RRGGBB` and default to `git_branch_color`. No `git fetch` is run: the behind indicator reflects the user's last fetch. Counts are omitted without an upstream or with detached HEAD. Git queries share an approximately 200 ms deadline; parts that do not finish in time are omitted.

The prompt shows failures, for example `[✗ 1]`, adding duration when it reaches the threshold, as in `[✗ 1 · 0.3s]`. Successful commands appear only when they reach the threshold, for example `[✓ 2.4s]`. Long durations use minutes and seconds or hours and minutes. Enter on an empty line clears the previous result. Directly observed signals are shown by name, such as `[✗ INT]`; when an intermediate shell converts them to an exit status, that status is shown.

`status_show` enables or disables the block (default `true`); `status_ok_color` and `status_error_color` accept names or `#RRGGBB` (default `green` and `red`). `status_min_duration` sets the threshold in seconds, accepts decimals from 0 to 1000000000, and defaults to `1`. With `0`, durations of quick commands are also shown.

Tabs show activity and pending results with an indicator to the left of the title. `tab_indicators=false` hides it and `tab_indicator_animate=false` disables animation. `tab_indicator_color` sets the activity color, defaulting to `normal_text_color`. Results use `status_ok_color` and `status_error_color`. Returning to a tab while its window is focused clears pending results and output. Activity detection during resizing still has limitations.

The interactive shell emits OSC 133 marks and reports the start and end of its own commands to the window. Sessions using another shell do not record commands this way, although they can indicate new output. With at least two groups, the context menu can repeat the last completed command in a new tab in the other group, using its original working directory. It does not modify input in existing terminals.

Notifications and actions to send or search block output are not implemented yet: VTE does not expose reliable alternate-screen detection, and output boundaries are not synchronized with shell events.

For a new command, `fnote --run "command"` displays output and saves it to a note in the current directory; `-c "name"` names it and `--open` opens the live capture. Stdin can also be captured through a pipe. It does not retroactively capture previous commands. See [Commands](commands.md#fnote) for the size limit and capture details.

In interactive mode, history retains the last 100 commands in `~/.nieves_history`. From two characters onward, it suggests the most recent matching command; `autocomplete_color` and `autocomplete_font_weight` set its color and weight. `Tab` completes Nieves aliases, built-ins, `PATH` executables, or paths, escaping spaces and special characters according to quoting. Newly created or deleted aliases are reflected immediately. Names containing control characters are not completed, and shell expansions are not interpreted during lookup.

### Shortcuts

| Key                             | Action                                                                                |
| ------------------------------- | ------------------------------------------------------------------------------------- |
| `↑` / `↓`                       | Navigate command history.                                                             |
| `←` / `→`                       | Move the cursor; `→` at the end accepts a history suggestion.                         |
| `Ctrl+←` / `Ctrl+→`             | Move between space-separated words.                                                   |
| `Home` / `Ctrl+A`               | Go to the start of the line.                                                          |
| `End` / `Ctrl+E`                | Go to the end of the line.                                                            |
| `Backspace` / `Delete`          | Delete the previous character / character under the cursor.                           |
| `Ctrl+U`                        | Clear the line.                                                                       |
| `Ctrl+Backspace`                | Delete the previous word.                                                             |
| `Ctrl+Delete`                   | Delete following spaces and word.                                                     |
| `Tab`                           | Complete; press twice to show candidates when no longer common prefix exists.         |
| `Ctrl+C`                        | Cancel the line or interrupt the command; copy selected text in the graphical window. |
| `Ctrl+D`                        | Close the shell on an empty line; otherwise delete the character under the cursor.    |
| `Ctrl+L`                        | Clear the screen and redraw the current line.                                         |
| `Ctrl+Shift+C`                  | Copy selected text in the graphical window.                                           |
| `Ctrl+Shift+V`                  | Paste from the clipboard in the graphical window.                                     |
| `Ctrl++` / `Ctrl+-`             | Increase / decrease font size for the current tab.                                    |
| `Ctrl+Shift+F`                  | Open search in the graphical window.                                                  |
| `Ctrl+Shift+T`                  | Open a new tab.                                                                       |
| `Ctrl+Shift+N`                  | Open a new window.                                                                    |
| `Ctrl+Shift+E`                  | Move the tab to the next group or create a split.                                     |
| `Ctrl+Shift+←↑→↓`               | Focus the neighboring group in the specified direction.                               |
| `Ctrl+Shift+Alt+←↑→↓`           | Move the tab to the neighboring group or create a split in that direction.            |
| `Ctrl+W` / `Ctrl+Shift+W`       | Close the tab; confirm if active or if its status cannot be checked.                  |
| `Ctrl+PageUp` / `Ctrl+PageDown` | Switch to the previous / next tab in the active group.                                |
| `Enter` / `Shift+Enter`         | In search, go to the next / previous match.                                           |
| `Esc`                           | Close the search bar.                                                                 |

`Ctrl+Backspace` depends on the codes sent by the terminal and may coincide with `Ctrl+H`. In other terminals, `Ctrl+W` still deletes the previous word; in the graphical window it closes the tab, even inside interactive applications.

`Ctrl+V` does not paste in terminal tabs and remains available to terminal applications; in notes it pastes text. Zoom is independent per terminal tab and does not modify the saved profile.

Search is literal and case-sensitive; it scans visible content and terminal history, wrapping at the end. The right-click menu offers copy, paste, select all, search, and close. At the prompt, pasted text is not executed until `Enter`; internal newlines and tabs become spaces.

### Paths and Links

With `Ctrl+click`, HTTP and HTTPS links ask for confirmation before opening in the browser. IPv4 addresses without a scheme, with or without a port, open as HTTP after the same confirmation. OSC 8 hyperlinks are also recognized, but other schemes are not opened.

Recognized paths, such as `src/main.c:42`, are resolved from that tab's current shell directory. The containing folder opens in the default file manager; if unavailable or unsuccessful, a tab opens in that folder. Numeric line and column suffixes help locate the file, but no editor is opened and the file is not executed. Paths containing spaces are not recognized in full.

### Images with `icat`

Inside Nieves, `icat` displays an image from its path:

```sh
icat include/imgs/nt.png
icat "mis imágenes/foto.png"
```

It accepts one path per invocation and formats GdkPixbuf can decode, such as PNG, JPEG, and WebP. `icat -w WIDTH` or `icat --width WIDTH` sets width; `icat -H HEIGHT` or `icat --height HEIGHT` sets height. With one dimension, aspect ratio is preserved; with both, the specified size is used within available space. Without dimensions, the graphical window applies a maximum of 320 × 240 pixels. The image appears between the command and the next prompt. Images are temporarily hidden while external commands run and restored afterward, so they do not cover applications such as `htop`. `clear` removes visible images.

When `nieves-shell` runs in another terminal, `icat` uses a color representation compatible with text terminals. Output must be an interactive terminal; it cannot be redirected to a file or pipe.

<a id="monitor-del-sistema"></a>

### System Monitor

`mon` shows a CPU, RAM, GPU, and system overview. `mon cpu` details each logical thread; `mon gpu` shows all detected GPUs; `mon mm` includes RAM, swap, and AMD VRAM; `mon proc` opens the full process view; and `mon -t N` or `mon --top N` shows the highest CPU users (10 if `N` is omitted). `mon -h` shows help. Process CPU percentage is relative to one core and can exceed 100%.

The `mon` interface is in English by default; its main labels, help, and action messages are maintained in [modules/mon/lang/en.h](../modules/mon/lang/en.h). Help and text for newer views support partial translations through an INI file, as described in [Commands](commands.md#mon).

In a terminal, `mon` uses an alternate screen and updates every second. `q` or `Ctrl+C` exits and restores the screen and input mode; `Esc` first clears the selected column or process and exits if there is no selection. `Space` pauses or resumes; `c`, `m`, `g`, and `p` open CPU, memory, GPU, and process panels, and the same key returns to the overview. `d` toggles normal and detailed tables; `k` shows or hides kernel threads; `+` and `-` change the interval between 0.5 and 5 seconds. At 120 columns or more, the overview shows CPU beside memory and GPU and reserves the remaining height for processes; narrower terminals retain the compact layout. `mon -1`, or any redirected output, prints one sample without control sequences and exits.

In the process table, `Tab` starts at PID and after `COMMAND` selects the first visible process; another `Tab` returns to PID and `Shift+Tab` from a process returns to `COMMAND`. `←` and `→` traverse columns without wrapping and initially select the current sort column. `Enter` sorts by the selected column and reverses the order if already sorted by it; left-clicking a header also works. The initial order is descending CPU, breaking ties by ascending PID. Clicking a row or using `↑` and `↓` selects processes, both live and paused. Selection follows the PID and its start identity; if it exits, the selection remains gray until changed. `mon -t N` retains the requested limit. With mouse support enabled, hold `Shift` and drag to select text in VTE.

With a process selected, `Enter` opens or closes its details; `Esc` also closes them. The full command, `cwd`, executable, and start time are shown when available. Page Up and Page Down scroll long details. While details are open, row order remains fixed and metrics continue updating live.

In details, `Ctrl+A` opens the executable's folder in the default file manager and `Ctrl+G` opens the working directory (`cwd`) in a new Nieves tab without closing `mon`. `Ctrl+G` is available only inside a Nieves window; inaccessible paths or exited processes are reported. Process identity is checked when reading the path; shell startup errors appear in the new tab.

`Ctrl+T` requests termination (`SIGTERM`) and `Ctrl+K` requests forceful termination (`SIGKILL`); both require confirmation with `y` or cancellation with `n` or `Esc`. `s` is also accepted for compatibility. `Ctrl+S` pauses or resumes the process (`SIGSTOP`/`SIGCONT`). Before sending a signal, process identity is checked and a Linux `pidfd` reference is used; if unavailable, no signal is sent. PID 1 and the shell itself are protected, and permission errors are reported. `Ctrl+X` copies the command with quoted arguments and `Ctrl+Y` copies the PID; `Ctrl+X` is used because `Ctrl+C` still exits `mon`. The Nieves window uses the native clipboard; other terminals require `wl-copy`, `xclip`, or `xsel`, with a warning if none is available.

Data is read from `/proc` and `/sys`; unavailable metrics are omitted. Displayed data includes CPU history with blocks per sample, P/E cores on supported hybrid processors, average, peak and hardware maximum frequency, available CPU temperature, load, cache, and detected batteries. GPU and battery data depend on sensors exposed by the system. Usage changes to warning color above 60% and critical above 85%; temperature changes to warning at 75 °C and critical above 85 °C. `mon_label_color`, `mon_ok_color`, `mon_warn_color`, and `mon_crit_color` configure label and usage-level colors.

The table shows user, name, CPU and RAM usage, threads, children, and command with arguments. Detailed mode includes accumulated CPU time, priority, _nice_, virtual, resident, and shared memory, state, and ports; `R` is green, `D` red, and `Z` gray. `PORTS` shows listening TCP and UDP ports of the process and descendants; `u` denotes UDP, `*` a descendant, and `?` inaccessible data. Expanded details show each address and protocol separately without repeating identical entries from the same process. When sorting by `PORTS`, the previous order remains until the first scan completes. Time sums user and system time. An empty command is shown as the name in brackets. The CPU bar is limited to 100%, but the number can exceed it.

### Project Notes

`fnote` opens a new note for the current directory; `fnote -l` lists saved notes and `fnote -e NAME|N` opens an existing one. `fnote -i NAME|N` shows its contents and `fnote -rm NAME|N` removes it after confirmation. `fnote -f "text"` or `fnote --find "text"` searches saved notes literally and shows the note number, line, and excerpt; search is case-sensitive. `fnote -h` shows help. Notes are UTF-8 text and each capture is limited to 10 MB; in the editor, `Ctrl+V` pastes without executing text, `Ctrl+S` saves, and `Ctrl+F` searches. A dot on the tab indicates unsaved changes.

By default, the note opens in the right group, creating a split if necessary. To open it in the active group or change the base save directory, configure these options in `$XDG_CONFIG_HOME/nieves-terminal/nieves.conf` (or `~/.config/nieves-terminal/nieves.conf` if `XDG_CONFIG_HOME` is not absolute):

```ini
fnote_open = tab
fnote_dir = /absolute/path/to/notes
```

`fnote_open` accepts `split` (default) or `tab`. The notes root is `<Desktop>/fnote/`, or exactly `fnote_dir` if configured. Notes are saved as `<root>/<project>/<name>-<Unix milliseconds>.md`: the project is the Git root name or, outside a repository, the current directory name. A header preserves the full path to distinguish projects with the same name. Reusing a name creates another version; listings group them and operations by name select the most recent. Notes from older `<project>-fnote` folders are included in listings and remain in their original locations without automatic migration.

Changes are autosaved as drafts approximately every two seconds in `$XDG_CACHE_HOME/nieves-terminal/fnote/` or `~/.cache/nieves-terminal/fnote/`. Opening a window offers recovery of orphaned drafts; drafts belonging to other active instances are untouched. A recovered note is saved as a new file. Closing a modified note offers save, discard, or cancel; closing a window collects pending notes in one dialog.

Outside a Nieves window, `fnote` opens a draft with `$EDITOR` or `nano` and prints its path when the editor closes. The draft can later be recovered from the window; it is not automatically converted to a final note. `fnote -e N` opens the saved file directly in the external editor.

<a id="alias-de-nieves"></a>

### Nieves Aliases

```sh
alias -c "ll" "ls -la" "List files"
alias -ev "ll" "ls -lh"
alias -ed "ll" "Detailed listing"
alias -l
alias -i "ll"
alias -rm "ll"
```

`-c` creates an alias and requires `--force` to replace an existing one; its description is optional. `-ev` changes only the command and `-ed` only the description. Names accept up to 64 ASCII letters, numbers, hyphens, and underscores, except reserved built-in command names. Aliases expand when their name is the first word, accept additional arguments, and can be chained; cycles are rejected. Aliases targeting `cd` or `icat` accept their usual arguments, but compound shell operators must run as external commands. Values are interpreted as commands only when the alias is invoked.

Aliases are stored in `$XDG_CONFIG_HOME/nieves-terminal/aliases.conf` when `XDG_CONFIG_HOME` is absolute, or `~/.config/nieves-terminal/aliases.conf` otherwise. Changes are saved atomically and available to other instances. These aliases take precedence over Bash aliases with the same name and do not modify `~/.bashrc_nt`; `alias` management shows only Nieves aliases.

### Bash Configuration

To enable Bash aliases, functions, and variables in external commands, create `~/.bashrc_nt`, for example:

```bash
[[ -r "$HOME/.bashrc" ]] && source "$HOME/.bashrc"
alias ll='ls -alF'
```

Nieves loads this file for each external command and uses Bash only for that command; the prompt, history, and editor remain Nieves'. If the file does not exist, `/bin/sh` remains in use; if loading fails, that command also runs with `/bin/sh`. To revert, rename or remove `~/.bashrc_nt`.

`~/.bashrc_nt` loads before the command runs, so a `~/.bashrc` with slow initialization can delay even a small `cat`. The command's `time` does not include that load. To reduce the delay, load only what you need, for example:

```bash
[[ -r "$HOME/.bash_aliases" ]] && source "$HOME/.bash_aliases"
alias ll='ls -alF'
```

This alternative does not load functions or variables defined only in `~/.bashrc`; add them explicitly to `~/.bashrc_nt` if needed. Commands inherit variables exported by the process starting Nieves.

## Modules

The built-in commands `icat`, `preview`, `alias`, `mon`, `killport`, `fnote`, `pinfo`, `req`, `ts`, `todo`, and `wallpaper` are registered in [modules/registry.c](../modules/registry.c). The registry associates each name with its function and description for `help` and completion. `icat` is implemented in [modules/icat/icat.c](../modules/icat/icat.c), `alias` in [src/shell/aliases.c](../src/shell/aliases.c), and `mon` in [modules/mon/mon.c](../modules/mon/mon.c).

The registry and sources are compiled with the shell using the [Makefile](../Makefile); there is no dynamic loading or runtime module installation. To add a built-in command, implement its function, declare it in [include/cmd.h](../include/cmd.h), register it, and add its source to the Makefile when applicable.

The shell also dispatches `nex` and `iav`, implemented in Python in [modules/fm](../modules/fm) and [modules/iav](../modules/iav). Nex starts `iav` as an embedded process for media playback; in a Nieves window, frames are delivered to the GUI through the tab's private socket. Options and controls are described in [Commands](commands.md#iav).
