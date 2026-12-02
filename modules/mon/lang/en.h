#ifndef NIEVES_MON_LANG_EN_H
#define NIEVES_MON_LANG_EN_H

#define MON_TEXT_PROCESS_ENDED "▶ %s · ended · %s"
#define MON_TEXT_ACTION_OPEN "OPEN     Ctrl+A: executable folder   Ctrl+G: working directory in new tab"
#define MON_TEXT_ACTION_COPY "COPY     Ctrl+X: command line        Ctrl+Y: process ID"
#define MON_TEXT_ACTION_CONTROL "PROCESS  Ctrl+S: pause/resume   Ctrl+T: request termination (TERM)   Ctrl+K: force quit (KILL)"
#define MON_TEXT_UNAVAILABLE "unavailable"
#define MON_TEXT_PROCESS_METADATA "cwd %s · exe %s · started %s"
#define MON_TEXT_EXPANDED_HELP "\033[1;36m PageUp/PageDown: scroll process details · Enter: collapse\033[0m"
#define MON_TEXT_SELECT_HELP "Click/↑↓ select process · Shift+drag text"
#define MON_TEXT_FOOTER "q quit · space pause · Tab focus · ←→ column · Enter sort · d detail · k kernel · +/- interval"
#define MON_TEXT_PROCESS_TITLE "Processes%s · sort: %s %s · kernel: %s"
#define MON_TEXT_PROCESS_TITLE_COMPACT "Processes · sort: %s %s · kernel: %s%s"
#define MON_TEXT_PROCESS_GONE "The process ended or its PID was reused."
#define MON_TEXT_PATH_UNAVAILABLE "The process path is unavailable."
#define MON_TEXT_DIRECTORY_UNAVAILABLE "The directory does not exist or is inaccessible."
#define MON_TEXT_FOLDER_OPENED "Executable folder opened."
#define MON_TEXT_FOLDER_ERROR "Could not open the executable folder."
#define MON_TEXT_TAB_ONLY_NIEVES "Opening a tab is only available inside Nieves."
#define MON_TEXT_TAB_OPENED "Tab request sent."
#define MON_TEXT_TAB_ERROR "Could not open the tab."
#define MON_TEXT_PROCESS_PROTECTED "Protected process: cannot send a signal."
#define MON_TEXT_PERMISSION_DENIED "Permission denied."
#define MON_TEXT_PROCESS_EXITED "The process ended."
#define MON_TEXT_PROCESS_REFERENCE_ERROR "Could not open a safe process reference."
#define MON_TEXT_PROCESS_RESUMED "Process resumed."
#define MON_TEXT_PROCESS_STOPPED "Process stopped."
#define MON_TEXT_SIGNAL_SENT "Signal sent."
#define MON_TEXT_SIGNAL_ERROR "Could not send the signal."
#define MON_TEXT_COMMAND_UNAVAILABLE "The command line is unavailable."
#define MON_TEXT_COMMAND_COPIED "Command copied."
#define MON_TEXT_PID_COPIED "PID copied."
#define MON_TEXT_CLIPBOARD_ERROR "Could not copy to the clipboard."
#define MON_TEXT_CLIPBOARD_UNAVAILABLE "No clipboard tool available."
#define MON_TEXT_ACTION_CANCELLED "Action cancelled."
#define MON_TEXT_SIGNAL_CONFIRM "%s PID %s? [y] Yes  [n] No · %s"
#define MON_TEXT_TERMINATE "Terminate"
#define MON_TEXT_KILL "Kill"
#define MON_TEXT_COLUMNS {"CPU", "RAM", "PID", "USER", "NAME", "THREADS", "CHILDREN", "COMMAND", \
						  "TIME", "CPU%", "RAM%", "PRI", "NI", "VIRT", "RES", "SHR", "S", "PORTS"}
#define MON_TEXT_USAGE_LABEL "Usage"
#define MON_TEXT_LOAD_LABEL "Load"
#define MON_TEXT_FREQUENCY_LABEL "Freq"
#define MON_TEXT_HISTORY_LABEL "Hist"
#define MON_TEXT_CORES_LABEL "Cores"
#define MON_TEXT_SWAP_LABEL "Swap"
#define MON_TEXT_CACHE_LABEL "Cache"
#define MON_TEXT_DEVICE_LABEL "Device"
#define MON_TEXT_TEMPERATURE_LABEL "Temp"
#define MON_TEXT_POWER_LABEL "Power"
#define MON_TEXT_MEMORY_TITLE "Memory"
#define MON_TEXT_NONE "none"
#define MON_TEXT_NOT_DETECTED "not detected"
#define MON_TEXT_NO_SWAP "no swap"
#define MON_TEXT_GPU_NOT_DETECTED "GPU not detected"
#define MON_TEXT_TOP_HEADER "     NAME                   CPU                     RAM MiB THREADS CHILDREN"
#define MON_TEXT_INVALID_ARGUMENT "mon: invalid argument; use mon -h\n"
#define MON_TEXT_TERMINAL_ERROR "mon: could not prepare terminal\n"
#define MON_TEXT_NET_TITLE mon_language_text("net_title", "Network interfaces")
#define MON_TEXT_NET_HEADER mon_language_text("net_header", "INTERFACE        RX B/s       TX B/s       RX ERRORS  TX ERRORS  Mbit/s STATE")
#define MON_TEXT_DISK_TITLE mon_language_text("disk_title", "Disks and filesystems")
#define MON_TEXT_DISK_HEADER mon_language_text("disk_header", "DEVICE            READ B/s    WRITE B/s  READ ms/op WRITE ms/op")
#define MON_TEXT_FILESYSTEM_HEADER mon_language_text("filesystem_header", "FILESYSTEM / MOUNT                          USED%  INODES%")
#define MON_TEXT_TEMP_TITLE mon_language_text("temp_title", "Temperatures, fans and batteries")
#define MON_TEXT_TEMP_SENSOR "%s %s: %.1f C"
#define MON_TEXT_FAN_SENSOR "%s %s: %" G_GUINT64_FORMAT " RPM"
#define MON_TEXT_BATTERY_SENSOR "%s: %s %s"
#define MON_TEXT_THERMAL_SENSOR "%s: %.1f C"
#define MON_TEXT_PORT_TITLE mon_language_text("port_title", "Ports and TCP traffic")
#define MON_TEXT_PORT_HEADER mon_language_text("port_header", "PROTOCOL  LOCAL ADDRESS                           PID / PROCESS")
#define MON_TEXT_PORT_TRAFFIC mon_language_text("port_traffic", "TCP traffic (approximate); UDP: unavailable")
#define MON_TEXT_PORT_TRAFFIC_HEADER mon_language_text("port_traffic_header", "LOCAL PORT           RX B/s     TX ACK B/s")
#define MON_TEXT_PORT_TRAFFIC_EMPTY mon_language_text("port_traffic_empty", "No established TCP connections.")
#define MON_TEXT_PORT_TRAFFIC_UNAVAILABLE mon_language_text("port_traffic_unavailable", "TCP traffic unavailable.")
#define MON_TEXT_PORT_SCANNING mon_language_text("port_scanning", "Scanning process descriptors...")
#define MON_TEXT_NET_CONNECTIONS mon_language_text("net_connections", "TCP established")
#define MON_TEXT_NET_UNAVAILABLE mon_language_text("net_unavailable", "TCP: unavailable")
#define MON_TEXT_EXTRA_EMPTY mon_language_text("extra_empty", "No data available or access denied.")
#define MON_TEXT_EXTRA_FOOTER mon_language_text("extra_footer", "q quit | space pause | Up/Down scroll | +/- interval")
#define MON_TEXT_HELP mon_language_text("help", \
	"Usage: mon [cpu|gpu|mm|proc|port|net|disk|temp|-t [N]|--top [N]|-1|--once|--json|--keys|-h|--help]\n" \
	"Examples: mon cpu; mon mm; mon -t 10\n" \
	"Keys: q quit; space pause; c/m/g/p panels; Tab and arrows navigate; Enter select/sort.\n" \
	"Use mon --keys for navigation and process actions.")
#define MON_TEXT_NAVIGATION_HELP mon_language_text("navigation_help", \
	"In a terminal: q quit; Esc deselect/quit; space pause; c/m/g/p panel;\n" \
	"Tab selects columns then processes; left/right select a column;\n" \
	"Enter or header click sorts; click or up/down selects processes;\n" \
	"Enter expands; PageUp/PageDown scroll details; Esc closes.\n" \
	"Expanded: Ctrl+T terminate, Ctrl+K kill, Ctrl+S stop/continue,\n" \
	"Ctrl+A open executable folder, Ctrl+G open cwd in a Nieves tab,\n" \
	"Ctrl+X copy command, Ctrl+Y copy PID. Signals require permission.\n" \
	"Up/down select processes in live or paused mode; d detail;\n" \
	"k kernel threads; +/- interval 0.5–5 s; Shift+drag selects text.\n" \
	"mon -1 or redirected output: one sample without terminal escapes.")

#endif