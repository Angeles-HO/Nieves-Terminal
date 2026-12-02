#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include "cmd.h"
#include "lang/en.h"
#include "metrics.h"
#include "structured_json.h"
#include "instance_ipc.h"

#include <glib.h>
#include <gio/gio.h>
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <linux/inet_diag.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <linux/sock_diag.h>
#include <linux/tcp.h>
#include <math.h>
#include <mntent.h>
#include <stddef.h>
#include <poll.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#ifndef MON_PROC_ROOT
#define MON_PROC_ROOT "/proc"
#endif
#ifndef MON_SYS_ROOT
#define MON_SYS_ROOT "/sys"
#endif

typedef struct {
    guint64 total;
    guint64 idle;
} CpuTimes;

static gboolean mon_plain_output;
static GHashTable *mon_language;

static void mon_language_load(void)
{
    const char *path = g_getenv("NIEVES_MON_LANGUAGE_FILE");
    GKeyFile *file;
    GError *error = NULL;
    char **keys;
    g_clear_pointer(&mon_language, g_hash_table_unref);
    if (path == NULL || *path == '\0') return;
    file = g_key_file_new();
    if (!g_key_file_load_from_file(file, path, G_KEY_FILE_NONE, &error)) {
        fprintf(stderr, "mon: %s\n", error->message);
        g_clear_error(&error);
        g_key_file_unref(file);
        return;
    }
    keys = g_key_file_get_keys(file, "mon", NULL, NULL);
    mon_language = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    for (guint index = 0; keys != NULL && keys[index] != NULL; index++) {
        char *value = g_key_file_get_string(file, "mon", keys[index], NULL);
        if (value != NULL && *value != '\0') g_hash_table_insert(mon_language, g_strdup(keys[index]), value);
        else g_free(value);
    }
    g_strfreev(keys);
    g_key_file_unref(file);
}

static const char *mon_language_text(const char *key, const char *fallback)
{
    const char *value = mon_language != NULL ? g_hash_table_lookup(mon_language, key) : NULL;
    return value != NULL ? value : fallback;
}

static char *read_text(const char *path)
{
    char *text = NULL;
    return g_file_get_contents(path, &text, NULL, NULL) ? text : NULL;
}

typedef struct {
    guint64 inode;
    guint port;
    gboolean udp, ipv6;
    char address[INET6_ADDRSTRLEN];
} MonSocket;

typedef struct {
    guint port;
    guint64 received, acknowledged;
} MonTcpTraffic;

static gboolean read_tcp_diag_message(const struct nlmsghdr *header, GHashTable *samples)
{
    const struct inet_diag_msg *message;
    struct rtattr *attribute;
    int remaining;
    if (header->nlmsg_len < NLMSG_LENGTH(sizeof(*message))) return FALSE;
    message = NLMSG_DATA(header);
    if (message->idiag_inode == 0) return TRUE;
    remaining = (int)(header->nlmsg_len - NLMSG_LENGTH(sizeof(*message)));
    attribute = (struct rtattr *)((char *)message + NLMSG_ALIGN(sizeof(*message)));
    for (; RTA_OK(attribute, remaining); attribute = RTA_NEXT(attribute, remaining)) {
        if (attribute->rta_type == INET_DIAG_INFO) {
            MonTcpTraffic *sample;
            char *key;
            if (RTA_PAYLOAD(attribute) < offsetof(struct tcp_info, tcpi_bytes_received) + sizeof(((struct tcp_info *)0)->tcpi_bytes_received))
                return FALSE;
            sample = g_new0(MonTcpTraffic, 1);
            sample->port = ntohs(message->id.idiag_sport);
            memcpy(&sample->acknowledged, (char *)RTA_DATA(attribute) + offsetof(struct tcp_info, tcpi_bytes_acked), sizeof(sample->acknowledged));
            memcpy(&sample->received, (char *)RTA_DATA(attribute) + offsetof(struct tcp_info, tcpi_bytes_received), sizeof(sample->received));
            key = g_strdup_printf("%u:%u:%u", message->idiag_family, message->id.idiag_cookie[0], message->id.idiag_cookie[1]);
            g_hash_table_replace(samples, key, sample);
            return TRUE;
        }
    }
    return FALSE;
}

static GHashTable *read_tcp_traffic(void)
{
    GHashTable *samples = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    int descriptor = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_SOCK_DIAG);
    struct timeval timeout = {1, 0};
    const int families[] = {AF_INET, AF_INET6};
    gboolean success = descriptor >= 0;
    if (success && setsockopt(descriptor, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) != 0) success = FALSE;
    for (guint index = 0; success && index < G_N_ELEMENTS(families); index++) {
        struct {
            struct nlmsghdr header;
            struct inet_diag_req_v2 request;
        } request = {0};
        struct sockaddr_nl kernel = {.nl_family = AF_NETLINK};
        gboolean done = FALSE;
        request.header.nlmsg_len = NLMSG_LENGTH(sizeof(request.request));
        request.header.nlmsg_type = SOCK_DIAG_BY_FAMILY;
        request.header.nlmsg_flags = NLM_F_REQUEST | NLM_F_DUMP;
        request.header.nlmsg_seq = index + 1;
        request.request.sdiag_family = families[index];
        request.request.sdiag_protocol = IPPROTO_TCP;
        request.request.idiag_ext = 1U << (INET_DIAG_INFO - 1);
        request.request.idiag_states = 1U << 1;
        if (sendto(descriptor, &request, request.header.nlmsg_len, 0, (struct sockaddr *)&kernel, sizeof(kernel)) < 0) { success = FALSE; break; }
        while (success && !done) {
            union { struct nlmsghdr alignment; char bytes[65536]; } buffer;
            struct iovec iov = {buffer.bytes, sizeof(buffer.bytes)};
            struct sockaddr_nl source = {.nl_family = AF_NETLINK};
            struct msghdr response = {.msg_name = &source, .msg_namelen = sizeof(source), .msg_iov = &iov, .msg_iovlen = 1};
            ssize_t received = recvmsg(descriptor, &response, 0);
            int remaining;
            struct nlmsghdr *header;
            if (received < 0 && errno == EINTR) continue;
            if (received <= 0 || (response.msg_flags & MSG_TRUNC) || source.nl_pid != 0) { success = FALSE; break; }
            remaining = (int)received;
            for (header = (struct nlmsghdr *)buffer.bytes; NLMSG_OK(header, remaining); header = NLMSG_NEXT(header, remaining)) {
                if (header->nlmsg_seq != index + 1) continue;
                if (header->nlmsg_flags & NLM_F_DUMP_INTR) { success = FALSE; break; }
                if (header->nlmsg_type == NLMSG_DONE) {
                    int error = 0;
                    if (NLMSG_PAYLOAD(header, 0) >= sizeof(error)) memcpy(&error, NLMSG_DATA(header), sizeof(error));
                    if (error != 0) success = FALSE;
                    done = TRUE;
                    break;
                }
                if (header->nlmsg_type != SOCK_DIAG_BY_FAMILY || !read_tcp_diag_message(header, samples)) { success = FALSE; break; }
            }
            if (remaining != 0 && !done) success = FALSE;
        }
    }
    if (descriptor >= 0) close(descriptor);
    if (!success) g_clear_pointer(&samples, g_hash_table_unref);
    return samples;
}

typedef struct {
    guint port;
    gboolean udp, child;
} MonPort;

static gint compare_mon_ports(gconstpointer first, gconstpointer second)
{
    const MonPort *left = first, *right = second;
    if (left->port != right->port) return left->port < right->port ? -1 : 1;
    if (left->udp != right->udp) return left->udp ? 1 : -1;
    return (int)left->child - (int)right->child;
}

static char *format_mon_ports(GArray *ports, gboolean denied, guint width)
{
    GString *text;
    guint unique = 0, shown = 0;
    if (denied) return g_strdup("?");
    if (ports == NULL || ports->len == 0) return g_strdup("");
    g_array_sort(ports, compare_mon_ports);
    for (guint index = 0; index < ports->len; index++) {
        MonPort port = g_array_index(ports, MonPort, index);
        if (unique && port.port == g_array_index(ports, MonPort, unique - 1).port &&
            port.udp == g_array_index(ports, MonPort, unique - 1).udp) continue;
        g_array_index(ports, MonPort, unique++) = port;
    }
    g_array_set_size(ports, unique);
    text = g_string_new("[");
    for (guint index = 0; index < unique; index++) {
        MonPort port = g_array_index(ports, MonPort, index);
        char *entry = g_strdup_printf("%s%s%s:%u", index ? "," : "",
                                      port.child ? "*" : "", port.udp ? "u" : "", port.port);
        guint remaining = unique - index - 1;
        char *suffix = remaining ? g_strdup_printf(",+%u]", remaining) : g_strdup("]");
        if (text->len + strlen(entry) + strlen(suffix) > width) {
            g_free(entry);
            g_free(suffix);
            break;
        }
        g_string_append(text, entry);
        shown++;
        g_free(entry);
        g_free(suffix);
    }
    if (shown < unique) g_string_append_printf(text, "%s+%u", shown ? "," : "", unique - shown);
    g_string_append_c(text, ']');
    return g_string_free(text, FALSE);
}

static GPtrArray *read_mon_sockets(void)
{
    static const char *names[] = {"tcp", "tcp6", "udp", "udp6"};
    GPtrArray *sockets = g_ptr_array_new_with_free_func(g_free);
    for (guint table = 0; table < G_N_ELEMENTS(names); table++) {
        char *path = g_build_filename(MON_PROC_ROOT, "net", names[table], NULL);
        char *text = read_text(path);
        char **lines = text ? g_strsplit(text, "\n", -1) : NULL;
        g_free(path);
        for (guint line = 0; lines && lines[line]; line++) {
            char address[33], remote[38];
            unsigned int port, state;
            unsigned long long inode;
            guint32 words[4];
            guint8 bytes[16];
            guint word_count = table % 2 ? 4 : 1;
            MonSocket *socket;
            if (sscanf(lines[line], " %*u: %32[0-9A-Fa-f]:%x %37s %x %*s %*s %*s %*s %*s %llu",
                       address, &port, remote, &state, &inode) != 5 ||
                strlen(address) != word_count * 8 || port == 0 || port > 65535 ||
                (table < 2 && state != 0x0a) || inode == 0) continue;
            for (guint word = 0; word < word_count; word++) {
                char chunk[9];
                memcpy(chunk, address + word * 8, 8);
                chunk[8] = '\0';
                words[word] = (guint32)g_ascii_strtoull(chunk, NULL, 16);
                memcpy(bytes + word * 4, &words[word], 4);
            }
            socket = g_new0(MonSocket, 1);
            socket->inode = inode;
            socket->port = port;
            socket->udp = table >= 2;
            socket->ipv6 = word_count == 4;
            if (!inet_ntop(socket->ipv6 ? AF_INET6 : AF_INET, bytes, socket->address, sizeof(socket->address))) {
                g_free(socket);
                continue;
            }
            g_ptr_array_add(sockets, socket);
        }
        g_strfreev(lines);
        g_free(text);
    }
    return sockets;
}

static gboolean read_number(const char *path, guint64 *value)
{
    char *text = read_text(path);
    char *end;
    guint64 number;

    if (text == NULL) return FALSE;
    g_strstrip(text);
    if (!g_ascii_isdigit(text[0])) {
        g_free(text);
        return FALSE;
    }
    errno = 0;
    number = g_ascii_strtoull(text, &end, 10);
    if (*end != '\0' || errno == ERANGE) {
        g_free(text);
        return FALSE;
    }
    *value = number;
    g_free(text);
    return TRUE;
}

static gboolean numbered_name(const char *name, const char *prefix)
{
    const char *character;
    if (!g_str_has_prefix(name, prefix)) return FALSE;
    character = name + strlen(prefix);
    if (!g_ascii_isdigit(*character)) return FALSE;
    for (; *character; character++) if (!g_ascii_isdigit(*character)) return FALSE;
    return TRUE;
}

static GHashTable *read_cpu_times(void)
{
    char *path = g_build_filename(MON_PROC_ROOT, "stat", NULL);
    char *text = read_text(path);
    GHashTable *times = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    char **lines;
    size_t index;

    g_free(path);
    if (text == NULL) return times;
    lines = g_strsplit(text, "\n", -1);
    for (index = 0; lines[index] != NULL; index++) {
        char name[32];
        unsigned long long user, nice, system, idle, wait = 0, irq = 0, softirq = 0, steal = 0;
        int fields = sscanf(lines[index], "%31s %llu %llu %llu %llu %llu %llu %llu %llu",
                            name, &user, &nice, &system, &idle, &wait, &irq, &softirq, &steal);
        CpuTimes *entry;
        if (fields < 5 || (strcmp(name, "cpu") != 0 && !numbered_name(name, "cpu"))) continue;
        entry = g_new(CpuTimes, 1);
        entry->idle = idle + wait;
        entry->total = user + nice + system + idle + wait + irq + softirq + steal;
        g_hash_table_replace(times, g_strdup(name), entry);
    }
    g_strfreev(lines);
    g_free(text);
    return times;
}

static gboolean cpu_percent(GHashTable *first, GHashTable *second, const char *name, double *percent)
{
    CpuTimes *before = g_hash_table_lookup(first, name);
    CpuTimes *after = g_hash_table_lookup(second, name);
    guint64 total, idle;
    if (before == NULL || after == NULL || after->total <= before->total || after->idle < before->idle)
        return FALSE;
    total = after->total - before->total;
    idle = after->idle - before->idle;
    *percent = idle >= total ? 0 : 100.0 * (total - idle) / total;
    return TRUE;
}

static void label(const Theme *theme, const char *text)
{
    if (!mon_plain_output && isatty(STDOUT_FILENO)) printf("\033[%sm", theme_ansi_code(theme->mon_label_color));
    printf("%-5s", text);
    if (!mon_plain_output && isatty(STDOUT_FILENO)) fputs("\033[0m", stdout);
}

static const char *load_color(const Theme *theme, double percent)
{
    return percent <= 60 ? theme->mon_ok_color : percent <= 85 ? theme->mon_warn_color : theme->mon_crit_color;
}

static const char *temperature_color(const Theme *theme, double temperature)
{
    return theme_ansi_code(temperature < 75 ? theme->mon_ok_color : temperature <= 85 ? theme->mon_warn_color : theme->mon_crit_color);
}

static void bar(const Theme *theme, double percent, gboolean decimal)
{
    int filled, index;
    const char *color = load_color(theme, percent);
    double bounded = CLAMP(percent, 0.0, 100.0);
    filled = (int)(bounded * 16 / 100 + 0.5);
    if (!mon_plain_output && isatty(STDOUT_FILENO)) printf("\033[%sm", theme_ansi_code(color));
    if (decimal) printf("%5.1f%% ", percent);
    else printf("%3.0f%% ", percent);
    for (index = 0; index < 16; index++) fputs(index < filled ? "█" : "░", stdout);
    if (!mon_plain_output && isatty(STDOUT_FILENO)) fputs("\033[0m", stdout);
}

static void size_text(char *buffer, size_t length, guint64 bytes)
{
    if (bytes >= 1024ULL * 1024 * 1024)
        snprintf(buffer, length, "%.1f GiB", bytes / (1024.0 * 1024 * 1024));
    else
        snprintf(buffer, length, "%.1f MiB", bytes / (1024.0 * 1024));
}

static void usage_line(const Theme *theme, const char *name, guint64 used, guint64 total)
{
    char used_text[32], total_text[32];
    if (total == 0) return;
    size_text(used_text, sizeof(used_text), used);
    size_text(total_text, sizeof(total_text), total);
    label(theme, name);
    bar(theme, 100.0 * used / total, FALSE);
    printf("  %s / %s\n", used_text, total_text);
}

static Memory read_memory(void)
{
    Memory memory = {0};
    char *path = g_build_filename(MON_PROC_ROOT, "meminfo", NULL);
    char *text = read_text(path);
    char **lines;
    size_t index;
    g_free(path);
    if (text == NULL) return memory;
    lines = g_strsplit(text, "\n", -1);
    for (index = 0; lines[index] != NULL; index++) {
        char key[64];
        unsigned long long value;
        if (sscanf(lines[index], "%63[^:]: %llu", key, &value) != 2) continue;
        if (strcmp(key, "MemTotal") == 0) { memory.total = value * 1024; memory.has_total = TRUE; }
        else if (strcmp(key, "MemAvailable") == 0) { memory.available = value * 1024; memory.has_available = TRUE; }
        else if (strcmp(key, "SwapTotal") == 0) { memory.swap_total = value * 1024; memory.has_swap_total = TRUE; }
        else if (strcmp(key, "SwapFree") == 0) { memory.swap_free = value * 1024; memory.has_swap_free = TRUE; }
        else if (strcmp(key, "Cached") == 0) { memory.cached = value * 1024; memory.has_cached = TRUE; }
        else if (strcmp(key, "Buffers") == 0) { memory.buffers = value * 1024; memory.has_buffers = TRUE; }
    }
    g_strfreev(lines);
    g_free(text);
    return memory;
}

static void print_memory(const Theme *theme, gboolean swap)
{
    Memory memory = read_memory();
    if (memory.has_total && memory.has_available && memory.available <= memory.total)
        usage_line(theme, "RAM", memory.total - memory.available, memory.total);
    if (!swap || !memory.has_swap_total) return;
    if (memory.swap_total == 0) {
        label(theme, "SWAP");
        puts(MON_TEXT_NO_SWAP);
    } else if (memory.has_swap_free && memory.swap_free <= memory.swap_total) {
        usage_line(theme, "SWAP", memory.swap_total - memory.swap_free, memory.swap_total);
    }
}

static char *cpuinfo_value(const char *key)
{
    char *path = g_build_filename(MON_PROC_ROOT, "cpuinfo", NULL);
    char *text = read_text(path);
    char **lines;
    char *value = NULL;
    size_t index;
    g_free(path);
    if (text == NULL) return NULL;
    lines = g_strsplit(text, "\n", -1);
    for (index = 0; lines[index] != NULL; index++) {
        char *separator = strchr(lines[index], ':');
        if (separator == NULL) continue;
        *separator = '\0';
        if (strcmp(g_strstrip(lines[index]), key) == 0) {
            value = g_strdup(g_strstrip(separator + 1));
            break;
        }
    }
    g_strfreev(lines);
    g_free(text);
    return value;
}

static gint compare_names(gconstpointer left, gconstpointer right)
{
    const char *first = *(char *const *)left;
    const char *second = *(char *const *)right;
    return g_ascii_strtoull(first + 3, NULL, 10) < g_ascii_strtoull(second + 3, NULL, 10) ? -1 :
           g_ascii_strtoull(first + 3, NULL, 10) > g_ascii_strtoull(second + 3, NULL, 10) ? 1 : 0;
}

static void print_cpu(const Theme *theme, GHashTable *first, GHashTable *second, gboolean detailed)
{
    GPtrArray *cpus = g_ptr_array_new();
    GHashTable *cores = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GHashTableIter iterator;
    gpointer key;
    char *model = cpuinfo_value("model name");
    guint64 current = 0, maximum = 0;
    double percent, frequency = 0;
    gboolean has_percent;
    guint index;
    g_hash_table_iter_init(&iterator, second);
    while (g_hash_table_iter_next(&iterator, &key, NULL))
        if (numbered_name(key, "cpu")) g_ptr_array_add(cpus, key);
    g_ptr_array_sort(cpus, compare_names);
    for (index = 0; index < cpus->len; index++) {
        const char *cpu = g_ptr_array_index(cpus, index);
        char *base = g_build_filename(MON_SYS_ROOT, "devices/system/cpu", cpu, NULL);
        char *package_path = g_build_filename(base, "topology/physical_package_id", NULL);
        char *core_path = g_build_filename(base, "topology/core_id", NULL);
        char *frequency_path = g_build_filename(base, "cpufreq/scaling_cur_freq", NULL);
        char *maximum_path = g_build_filename(base, "cpufreq/cpuinfo_max_freq", NULL);
        guint64 package, core;
        if (read_number(package_path, &package) && read_number(core_path, &core))
            g_hash_table_add(cores, g_strdup_printf("%" G_GUINT64_FORMAT ":%" G_GUINT64_FORMAT, package, core));
        if (current == 0 && read_number(frequency_path, &current)) read_number(maximum_path, &maximum);
        g_free(maximum_path); g_free(frequency_path); g_free(core_path); g_free(package_path); g_free(base);
    }
    if ((model != NULL && model[0] != '\0') || cpus->len > 0) {
        label(theme, "CPU");
        if (model != NULL && model[0] != '\0') printf("%s", model);
        if (g_hash_table_size(cores) > 0) printf("  %u cores", g_hash_table_size(cores));
        if (cpus->len > 0) printf(" / %u threads", cpus->len);
        putchar('\n');
    }
    if (current != 0) {
        frequency = current / 1000000.0;
    } else {
        char *mhz = cpuinfo_value("cpu MHz");
        char *end;
        double fallback = mhz != NULL ? g_ascii_strtod(mhz, &end) : 0;
        if (mhz != NULL && end != mhz && isfinite(fallback) && fallback > 0) frequency = fallback / 1000;
        g_free(mhz);
    }
    has_percent = cpu_percent(first, second, "cpu", &percent);
    if (has_percent || frequency > 0) {
        fputs("     ", stdout);
        if (has_percent) bar(theme, percent, TRUE);
        if (frequency > 0) {
            printf("%s%.2f", has_percent ? "  " : "", frequency);
            if (maximum != 0) printf(" / %.2f", maximum / 1000000.0);
            fputs(" GHz", stdout);
        }
        putchar('\n');
    }
    if (detailed) for (index = 0; index < cpus->len; index++) {
        const char *cpu = g_ptr_array_index(cpus, index);
        if (cpu_percent(first, second, cpu, &percent)) {
            printf("%-5s", cpu);
            bar(theme, percent, TRUE);
            putchar('\n');
        }
    }
    g_free(model);
    g_hash_table_unref(cores);
    g_ptr_array_free(cpus, TRUE);
}

static gboolean gpu_number(const char *card, const char *name, guint64 *value)
{
    char *path = g_build_filename(card, "device", name, NULL);
    gboolean found = read_number(path, value);
    g_free(path);
    return found;
}

static gboolean intel_frequency(const char *card, const char *name, guint64 *value)
{
    char *path = g_build_filename(card, name, NULL);
    gboolean found = read_number(path, value);
    g_free(path);
    return found || gpu_number(card, name, value);
}

static double amd_clock(const char *card)
{
    char *path = g_build_filename(card, "device/pp_dpm_sclk", NULL);
    char *text = read_text(path);
    char **lines;
    double frequency = 0;
    size_t index;
    g_free(path);
    if (text == NULL) return 0;
    lines = g_strsplit(text, "\n", -1);
    for (index = 0; lines[index] != NULL; index++) {
        char *colon = strchr(lines[index], ':');
        char *end;
        if (colon == NULL || strchr(colon, '*') == NULL) continue;
        frequency = g_ascii_strtod(colon + 1, &end);
        if (end == colon + 1 || frequency <= 0) frequency = 0;
        else if (g_ascii_strncasecmp(g_strstrip(end), "ghz", 3) == 0) frequency *= 1000;
        break;
    }
    g_strfreev(lines);
    g_free(text);
    return frequency;
}

static gboolean gpu_hwmon_number(const char *card, const char *name, guint64 *value)
{
    char *path = g_build_filename(card, "device/hwmon", NULL);
    GDir *directory = g_dir_open(path, 0, NULL);
    const char *entry;
    gboolean found = FALSE;
    if (directory != NULL) {
        while ((entry = g_dir_read_name(directory)) != NULL) {
            char *sensor;
            if (!numbered_name(entry, "hwmon")) continue;
            sensor = g_build_filename(path, entry, name, NULL);
            found = read_number(sensor, value);
            g_free(sensor);
            if (found) break;
        }
        g_dir_close(directory);
    }
    g_free(path);
    return found;
}

static gboolean gpu_temperature(const char *card, guint64 *temperature)
{
    return gpu_hwmon_number(card, "temp1_input", temperature);
}

static gint compare_strings(gconstpointer left, gconstpointer right)
{
    return strcmp(*(char *const *)left, *(char *const *)right);
}

static void print_gpus(const Theme *theme, gboolean memory_only)
{
    char *root = g_build_filename(MON_SYS_ROOT, "class/drm", NULL);
    GDir *directory = g_dir_open(root, 0, NULL);
    GPtrArray *cards = g_ptr_array_new_with_free_func(g_free);
    const char *name;
    guint index;
    if (directory != NULL) {
        while ((name = g_dir_read_name(directory)) != NULL)
            if (numbered_name(name, "card")) g_ptr_array_add(cards, g_strdup(name));
        g_dir_close(directory);
    }
    g_ptr_array_sort(cards, compare_strings);
    if (cards->len == 0 && !memory_only) puts(MON_TEXT_GPU_NOT_DETECTED);
    for (index = 0; index < cards->len; index++) {
        const char *card_name = g_ptr_array_index(cards, index);
        char *card = g_build_filename(root, card_name, NULL);
        char *driver_path = g_build_filename(card, "device/driver", NULL);
        char *link = g_file_read_link(driver_path, NULL);
        char *driver = link != NULL ? g_path_get_basename(link) : NULL;
        guint64 used, total, busy, current, maximum, temperature;
        gboolean amd = g_strcmp0(driver, "amdgpu") == 0;
        gboolean has_vram = amd && gpu_number(card, "mem_info_vram_used", &used) &&
            gpu_number(card, "mem_info_vram_total", &total) && total > 0 && used <= total;
        if (memory_only) {
            if (has_vram) {
                char *vram_label = g_strdup_printf("VRAM %s ", card_name);
                usage_line(theme, vram_label, used, total);
                g_free(vram_label);
            }
        } else {
            label(theme, "GPU");
            printf("%s", card_name);
            if (driver != NULL) printf(" %s", driver);
            if (amd) {
                double clock = amd_clock(card);
                if (gpu_number(card, "gpu_busy_percent", &busy)) {
                    fputs("  ", stdout);
                    bar(theme, (double)busy, FALSE);
                }
                if (has_vram) {
                    char used_text[32], total_text[32];
                    size_text(used_text, sizeof(used_text), used);
                    size_text(total_text, sizeof(total_text), total);
                    fputs("  VRAM ", stdout);
                    bar(theme, 100.0 * used / total, FALSE);
                    printf(" %s / %s", used_text, total_text);
                }
                if (clock > 0) printf("  %.0f MHz", clock);
                if (gpu_temperature(card, &temperature)) printf("  %.0f °C", temperature / 1000.0);
            } else if (g_strcmp0(driver, "i915") == 0 || g_strcmp0(driver, "xe") == 0) {
                gboolean has_current = intel_frequency(card, "gt_cur_freq_mhz", &current);
                gboolean has_maximum = intel_frequency(card, "gt_max_freq_mhz", &maximum);
                if (has_current) printf("  %" G_GUINT64_FORMAT, current);
                if (has_maximum) printf(has_current ? " / %" G_GUINT64_FORMAT : "  max %" G_GUINT64_FORMAT, maximum);
                if (has_current || has_maximum) fputs(" MHz", stdout);
            }
            putchar('\n');
        }
        g_free(driver); g_free(link); g_free(driver_path); g_free(card);
    }
    g_ptr_array_free(cards, TRUE);
    g_free(root);
}

static gboolean read_threads(const char *pid, guint64 *threads)
{
    char *path = g_build_filename(MON_PROC_ROOT, pid, "status", NULL);
    char *text = read_text(path);
    char **lines;
    gboolean found = FALSE;
    size_t index;
    g_free(path);
    if (text == NULL) return FALSE;
    lines = g_strsplit(text, "\n", -1);
    for (index = 0; lines[index] != NULL; index++) {
        unsigned long long value;
        if (sscanf(lines[index], "Threads: %llu", &value) == 1) {
            *threads = value;
            found = TRUE;
            break;
        }
    }
    g_strfreev(lines);
    g_free(text);
    return found;
}

static void print_system(const Theme *theme)
{
    char *path = g_build_filename(MON_PROC_ROOT, "uptime", NULL);
    char *text = read_text(path);
    char *end;
    double uptime = text != NULL ? g_ascii_strtod(text, &end) : 0;
    GDir *directory = g_dir_open(MON_PROC_ROOT, 0, NULL);
    guint64 processes = 0, threads = 0;
    gboolean has_threads = TRUE;
    const char *name;
    if (directory != NULL) {
        while ((name = g_dir_read_name(directory)) != NULL) {
            guint64 count;
            if (!numbered_name(name, "")) continue;
            processes++;
            if (read_threads(name, &count)) threads += count;
            else has_threads = FALSE;
        }
        g_dir_close(directory);
    }
    if ((text != NULL && end != text && isfinite(uptime) && uptime >= 0 && uptime < (double)G_MAXUINT64) || directory != NULL) {
        gboolean separator = FALSE;
        label(theme, "SYS");
        if (text != NULL && end != text && isfinite(uptime) && uptime >= 0 && uptime < (double)G_MAXUINT64) {
            guint64 minutes = (guint64)uptime / 60;
            printf("uptime ");
            if (minutes >= 1440) printf("%" G_GUINT64_FORMAT "d ", minutes / 1440);
            if (minutes >= 60) printf("%" G_GUINT64_FORMAT "h ", (minutes / 60) % 24);
            printf("%" G_GUINT64_FORMAT "m", minutes % 60);
            separator = TRUE;
        }
        if (directory != NULL) {
            printf("%s%" G_GUINT64_FORMAT " processes", separator ? " · " : "", processes);
            if (has_threads) printf(" · %" G_GUINT64_FORMAT " threads", threads);
        }
        putchar('\n');
    }
    g_free(text);
    g_free(path);
}

typedef struct {
    char *pid;
    char *name;
    char *owner;
    char *command;
    char *command_quoted;
    char *ports, *ports_detail;
    guint first_port;
    gboolean ports_denied;
    guint64 parent;
    guint64 ticks;
    guint64 started;
    guint64 rss_pages;
    guint64 threads;
    guint64 virtual_bytes, shared_pages, flags;
    gint64 priority, nice;
    char state;
    gboolean has_threads, has_shared, has_virtual;
    double percent;
} Process;

static void free_process(gpointer data)
{
    Process *process = data;
    g_free(process->pid);
    g_free(process->name);
    g_free(process->owner);
    g_free(process->command);
    g_free(process->command_quoted);
    g_free(process->ports);
    g_free(process->ports_detail);
    g_free(process);
}

static Process *copy_process(const Process *source)
{
    Process *copy = g_memdup2(source, sizeof(*source));
    copy->pid = g_strdup(source->pid);
    copy->name = g_strdup(source->name);
    copy->owner = g_strdup(source->owner);
    copy->command = g_strdup(source->command);
    copy->command_quoted = g_strdup(source->command_quoted);
    copy->ports = g_strdup(source->ports);
    copy->ports_detail = g_strdup(source->ports_detail);
    return copy;
}

static gboolean parse_unsigned(const char *text, guint64 *value)
{
    char *end;
    if (text == NULL || !g_ascii_isdigit(text[0])) return FALSE;
    errno = 0;
    *value = g_ascii_strtoull(text, &end, 10);
    return errno != ERANGE && *end == '\0';
}

typedef struct {
    guint64 started;
    guint generation;
    gboolean denied;
    GArray *inodes;
} MonFdSnapshot;

static void free_fd_snapshot(gpointer data)
{
    MonFdSnapshot *snapshot = data;
    g_array_unref(snapshot->inodes);
    g_free(snapshot);
}

static MonFdSnapshot *read_process_sockets(const Process *process)
{
    char *path = g_build_filename(MON_PROC_ROOT, process->pid, "fd", NULL);
    GError *error = NULL;
    GDir *directory = g_dir_open(path, 0, &error);
    MonFdSnapshot *snapshot = g_new0(MonFdSnapshot, 1);
    const char *name;
    snapshot->started = process->started;
    snapshot->inodes = g_array_new(FALSE, FALSE, sizeof(guint64));
    if (directory == NULL) {
        snapshot->denied = error != NULL && error->domain == G_FILE_ERROR &&
                           (error->code == G_FILE_ERROR_ACCES || error->code == G_FILE_ERROR_PERM);
        g_clear_error(&error);
        g_free(path);
        return snapshot;
    }
    while ((name = g_dir_read_name(directory)) != NULL) {
        char *fd_path, *target;
        guint64 inode;
        if (!numbered_name(name, "")) continue;
        fd_path = g_build_filename(path, name, NULL);
        target = g_file_read_link(fd_path, NULL);
        if (target && g_str_has_prefix(target, "socket:[") && g_str_has_suffix(target, "]")) {
            target[strlen(target) - 1] = '\0';
            if (parse_unsigned(target + strlen("socket:["), &inode) && inode != 0)
                g_array_append_val(snapshot->inodes, inode);
        }
        g_free(target);
        g_free(fd_path);
    }
    g_dir_close(directory);
    g_free(path);
    return snapshot;
}

static gboolean process_identity_matches(const Process *process)
{
    char *path = g_build_filename(MON_PROC_ROOT, process->pid, "stat", NULL);
    char *text = read_text(path), *right, *token, *save = NULL;
    guint64 started = 0;
    gboolean matches = FALSE;
    g_free(path);
    if (text == NULL) return FALSE;
    right = strrchr(text, ')');
    if (right != NULL && right[1] == ' ') {
        token = strtok_r(right + 2, " \t\n", &save);
        for (guint field = 3; token != NULL && field <= 22; field++, token = strtok_r(NULL, " \t\n", &save))
            if (field == 22 && parse_unsigned(token, &started)) matches = started == process->started;
    }
    g_free(text);
    return matches;
}

typedef struct {
    GThread *thread;
    GPtrArray *processes;
    GHashTable *results;
    gint finished, cancelled;
    gint64 elapsed;
} MonPortScan;

static gpointer scan_all_process_ports(gpointer data)
{
    MonPortScan *scan = data;
    gint64 started = g_get_monotonic_time();
    scan->results = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, free_fd_snapshot);
    for (guint index = 0; index < scan->processes->len && !g_atomic_int_get(&scan->cancelled); index++) {
        Process *process = g_ptr_array_index(scan->processes, index);
        MonFdSnapshot *snapshot = read_process_sockets(process);
        if (process_identity_matches(process))
            g_hash_table_insert(scan->results, g_strdup(process->pid), snapshot);
        else free_fd_snapshot(snapshot);
    }
    scan->elapsed = g_get_monotonic_time() - started;
    g_atomic_int_set(&scan->finished, TRUE);
    return NULL;
}

static Process *read_process(const char *pid)
{
    char *path = g_build_filename(MON_PROC_ROOT, pid, "stat", NULL);
    char *text = read_text(path);
    char *left, *right, *token, *save = NULL;
    guint64 user = 0, system = 0;
    gboolean has_parent = FALSE, has_user = FALSE, has_system = FALSE;
    gboolean has_start = FALSE, has_rss = FALSE;
    int field;
    Process *process;
    g_free(path);
    if (text == NULL) return NULL;
    left = strchr(text, '(');
    right = strrchr(text, ')');
    if (left == NULL || right == NULL || right <= left || right[1] != ' ') {
        g_free(text);
        return NULL;
    }
    *right = '\0';
    process = g_new0(Process, 1);
    process->pid = g_strdup(pid);
    process->name = g_utf8_make_valid(left + 1, -1);
    for (char *character = process->name; *character; character++)
        if ((unsigned char)*character < 32 || (unsigned char)*character == 127) *character = '?';
    token = strtok_r(right + 2, " \t\n", &save);
    for (field = 3; token != NULL && field <= 24; field++, token = strtok_r(NULL, " \t\n", &save)) {
        if (field == 3) process->state = token[0];
        else if (field == 4) has_parent = parse_unsigned(token, &process->parent);
        else if (field == 9) parse_unsigned(token, &process->flags);
        else if (field == 14) has_user = parse_unsigned(token, &user);
        else if (field == 15) has_system = parse_unsigned(token, &system);
        else if (field == 18) process->priority = g_ascii_strtoll(token, NULL, 10);
        else if (field == 19) process->nice = g_ascii_strtoll(token, NULL, 10);
        else if (field == 22) has_start = parse_unsigned(token, &process->started);
        else if (field == 23) process->has_virtual = parse_unsigned(token, &process->virtual_bytes);
        else if (field == 24) has_rss = parse_unsigned(token, &process->rss_pages);
    }
    g_free(text);
    if (!has_parent || !has_user || !has_system || !has_start || !has_rss || G_MAXUINT64 - user < system) {
        free_process(process);
        return NULL;
    }
    process->ticks = user + system;
    process->has_threads = read_threads(pid, &process->threads);
    path = g_build_filename(MON_PROC_ROOT, pid, "status", NULL);
    text = read_text(path);
    if (text != NULL) {
        char **lines = g_strsplit(text, "\n", -1);
        for (guint index = 0; lines[index] != NULL; index++) {
            unsigned long uid;
            if (sscanf(lines[index], "Uid: %lu", &uid) == 1) {
                struct passwd *entry = getpwuid((uid_t)uid);
                process->owner = entry != NULL ? g_utf8_make_valid(entry->pw_name, -1) : g_strdup_printf("%lu", uid);
                break;
            }
        }
        g_strfreev(lines);
    }
    g_free(text); g_free(path);
    path = g_build_filename(MON_PROC_ROOT, pid, "statm", NULL);
    text = read_text(path);
    if (text != NULL) {
        unsigned long long size, resident, shared;
        if (sscanf(text, "%llu %llu %llu", &size, &resident, &shared) == 3) {
            process->shared_pages = shared;
            process->has_shared = TRUE;
        }
    }
    g_free(text); g_free(path);
    {
        gsize length = 0;
        path = g_build_filename(MON_PROC_ROOT, pid, "cmdline", NULL);
        text = NULL;
        if (g_file_get_contents(path, &text, &length, NULL) && length > 0) {
            GString *quoted = g_string_new(NULL);
            for (gsize offset = 0; offset < length;) {
                gsize argument_length = strnlen(text + offset, length - offset);
                char *argument = g_strndup(text + offset, argument_length);
                char *escaped = g_shell_quote(argument);
                if (offset > 0) g_string_append_c(quoted, ' ');
                g_string_append(quoted, escaped);
                g_free(escaped);
                g_free(argument);
                offset += argument_length + 1;
            }
            process->command_quoted = g_string_free(quoted, FALSE);
            for (gsize index = 0; index < length; index++)
                if ((unsigned char)text[index] < 32 || (unsigned char)text[index] == 127) text[index] = ' ';
            g_strstrip(text);
            if (*text) process->command = g_utf8_make_valid(text, -1);
        }
        g_free(text); g_free(path);
    }
    if (process->owner == NULL) process->owner = g_strdup("?");
    if (process->command == NULL) process->command = g_strdup_printf("[%s]", process->name);
    return process;
}

static GHashTable *read_processes(void)
{
    GHashTable *processes = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, free_process);
    GDir *directory = g_dir_open(MON_PROC_ROOT, 0, NULL);
    const char *name;
    if (directory == NULL) return processes;
    while ((name = g_dir_read_name(directory)) != NULL) {
        Process *process;
        if (!numbered_name(name, "")) continue;
        process = read_process(name);
        if (process != NULL) g_hash_table_insert(processes, process->pid, process);
    }
    g_dir_close(directory);
    return processes;
}

static gint compare_processes(gconstpointer left, gconstpointer right)
{
    const Process *first = *(Process *const *)left;
    const Process *second = *(Process *const *)right;
    if (first->percent != second->percent) return first->percent > second->percent ? -1 : 1;
    return g_ascii_strtoull(first->pid, NULL, 10) < g_ascii_strtoull(second->pid, NULL, 10) ? -1 :
           g_ascii_strtoull(first->pid, NULL, 10) > g_ascii_strtoull(second->pid, NULL, 10) ? 1 : 0;
}

static void print_top(const Theme *theme, GHashTable *first, GHashTable *second, double seconds, guint limit)
{
    GPtrArray *ranked = g_ptr_array_new();
    GHashTable *children = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GHashTableIter iterator;
    gpointer value;
    long ticks_per_second = sysconf(_SC_CLK_TCK);
    long page_size = sysconf(_SC_PAGESIZE);
    guint index;
    g_hash_table_iter_init(&iterator, second);
    while (g_hash_table_iter_next(&iterator, NULL, &value)) {
        Process *process = value;
        Process *before = g_hash_table_lookup(first, process->pid);
        char *parent = g_strdup_printf("%" G_GUINT64_FORMAT, process->parent);
        guint count = GPOINTER_TO_UINT(g_hash_table_lookup(children, parent));
        g_hash_table_replace(children, parent, GUINT_TO_POINTER(count + 1));
        if (before == NULL || before->started != process->started || process->ticks < before->ticks ||
            ticks_per_second <= 0 || seconds <= 0) continue;
        process->percent = 100.0 * (process->ticks - before->ticks) / ticks_per_second / seconds;
        g_ptr_array_add(ranked, process);
    }
    g_ptr_array_sort(ranked, compare_processes);
    label(theme, "PID");
    puts(MON_TEXT_TOP_HEADER);
    for (index = 0; index < ranked->len && index < limit; index++) {
        Process *process = g_ptr_array_index(ranked, index);
        guint64 threads;
        char *display_name = g_utf8_substring(process->name, 0, 20);
        printf("%-9s %-20s ", process->pid, display_name);
        bar(theme, process->percent, TRUE);
        putchar(' ');
        if (page_size > 0) printf("%10.1f ", process->rss_pages * (double)page_size / (1024 * 1024));
        else printf("%10s ", "-");
        if (read_threads(process->pid, &threads)) printf("%6" G_GUINT64_FORMAT, threads);
        else printf("%6s", "-");
        printf(" %6u\n", GPOINTER_TO_UINT(g_hash_table_lookup(children, process->pid)));
        g_free(display_name);
    }
    g_hash_table_unref(children);
    g_ptr_array_free(ranked, TRUE);
}

static volatile sig_atomic_t mon_interrupted;
static volatile sig_atomic_t mon_resized;
static struct termios mon_saved_terminal;
static gboolean mon_terminal_active;
static gboolean mon_cleanup_registered;

static void interrupt_mon(int signal_number)
{
    if (signal_number == SIGWINCH) mon_resized = 1;
    else mon_interrupted = signal_number;
}

static void restore_terminal(void)
{
    if (!mon_terminal_active) return;
    mon_terminal_active = FALSE;
    tcsetattr(STDIN_FILENO, TCSANOW, &mon_saved_terminal);
    (void)write(STDOUT_FILENO, "\033[?1000l\033[?1006l\033[?25h\033[?1049l", sizeof("\033[?1000l\033[?1006l\033[?25h\033[?1049l") - 1);
}

static void wait_until(gint64 deadline)
{
    while (!mon_interrupted) {
        gint64 remaining = deadline - g_get_monotonic_time();
        struct timespec delay;
        if (remaining <= 0) break;
        delay.tv_sec = (time_t)(remaining / G_USEC_PER_SEC);
        delay.tv_nsec = (long)(remaining % G_USEC_PER_SEC) * 1000;
        if (nanosleep(&delay, NULL) < 0 && errno != EINTR) break;
    }
}

static void print_snapshot(const Theme *theme, gboolean summary, gboolean cpu,
                           gboolean memory, gboolean gpu, gboolean top, guint limit)
{
    GHashTable *first, *second;
    if (cpu || top) {
        GHashTable *first_processes = NULL, *second_processes = NULL;
        gint64 started = 0, finished = 0;
        first = read_cpu_times();
        if (top) {
            gint64 scan_start = g_get_monotonic_time();
            first_processes = read_processes();
            started = (scan_start + g_get_monotonic_time()) / 2;
        }
        wait_until(g_get_monotonic_time() + 200000);
        second = read_cpu_times();
        if (top) {
            gint64 scan_start = g_get_monotonic_time();
            second_processes = read_processes();
            finished = (scan_start + g_get_monotonic_time()) / 2;
            if (!mon_interrupted)
                print_top(theme, first_processes, second_processes, (finished - started) / 1000000.0, limit);
            g_hash_table_unref(first_processes);
            g_hash_table_unref(second_processes);
        } else if (!mon_interrupted) {
            print_cpu(theme, first, second, !summary);
        }
        g_hash_table_unref(first);
        g_hash_table_unref(second);
    }
    if (mon_interrupted) return;
    if (memory) print_memory(theme, !summary);
    if (gpu) print_gpus(theme, FALSE);
    else if (memory) print_gpus(theme, TRUE);
    if (summary) print_system(theme);
}

typedef enum { PANEL_ALL, PANEL_CPU, PANEL_MEMORY, PANEL_GPU, PANEL_PROCESSES, PANEL_NET, PANEL_DISK, PANEL_TEMP, PANEL_PORT } MonPanel;

typedef enum {
    COLUMN_CPU, COLUMN_RAM, COLUMN_PID, COLUMN_USER, COLUMN_NAME, COLUMN_THREADS,
    COLUMN_CHILDREN, COLUMN_COMMAND, COLUMN_TIME, COLUMN_CPU_PERCENT, COLUMN_RAM_PERCENT,
    COLUMN_PRIORITY, COLUMN_NICE, COLUMN_VIRTUAL, COLUMN_RESIDENT, COLUMN_SHARED, COLUMN_STATE,
    COLUMN_PORTS
} ProcessColumn;

typedef struct {
    char *name, *status;
    guint64 capacity;
    gboolean has_capacity, has_power;
    double power;
} Battery;

typedef struct {
    GHashTable *before_cpu, *cpu;
    GHashTable *before_processes, *processes;
    GHashTable *port_fds, *port_sockets, *port_children;
    GPtrArray *socket_entries;
    guint port_generation;
    MonPortScan *port_scan;
    gboolean port_sort_ready;
    ProcessColumn port_previous_sort;
    gboolean port_previous_ascending;
    gint64 port_last_scan, port_scan_interval;
    guint port_last_generation;
    gint64 before_time, sample_time;
    Memory memory;
    char *model;
    char *load, *uptime;
    GPtrArray *batteries;
    GHashTable *performance_cpus, *efficiency_cpus;
    guint physical_cores, performance_cores, efficiency_cores;
    double frequency_average, frequency_peak, frequency_maximum, temperature;
    gboolean has_temperature;
    GPtrArray *gpus;
    guint64 process_count, thread_count;
    gboolean has_process_count, has_thread_count;
    double history[60];
    guint history_start, history_count;
    MonPanel panel;
    guint limit;
    guint process_offset, process_max_offset;
    double interval;
    ProcessColumn sort_column;
    guint selected_column;
    guint process_header_row, process_header_x, process_header_width;
    GPtrArray *ranked_processes;
    GPtrArray *frozen_processes;
    GArray *process_row_indices;
    Process *selected_snapshot;
    guint process_visible_rows;
    guint selected_index, detail_offset;
    char *selected_pid;
    char *action_message;
    int pending_signal;
    guint64 selected_started;
    gboolean selected_ended, expanded;
    gboolean sort_ascending;
    gboolean paused, detailed, show_kernel;
    GHashTable *extra_previous;
    GHashTable *tcp_previous;
    GPtrArray *extra_lines;
    gint64 extra_time;
    gint64 tcp_time;
    guint extra_offset;
} MonView;

static const char *process_column_name(ProcessColumn column)
{
    static const char *names[] = MON_TEXT_COLUMNS;
    return names[column];
}

typedef struct {
    ProcessColumn column;
    guint width;
    gboolean right;
} ProcessColumnSpec;

static const ProcessColumnSpec normal_columns[] = {
    {COLUMN_PID, 7, TRUE}, {COLUMN_USER, 8, FALSE}, {COLUMN_NAME, 14, FALSE},
    {COLUMN_CPU, 19, FALSE}, {COLUMN_RAM, 11, TRUE}, {COLUMN_THREADS, 7, TRUE},
    {COLUMN_CHILDREN, 8, TRUE}, {COLUMN_COMMAND, 0, FALSE}
};

static const ProcessColumnSpec detailed_columns[] = {
    {COLUMN_PID, 7, TRUE}, {COLUMN_USER, 8, FALSE}, {COLUMN_NAME, 14, FALSE},
    {COLUMN_TIME, 8, TRUE}, {COLUMN_CPU_PERCENT, 6, TRUE}, {COLUMN_RAM_PERCENT, 6, TRUE},
    {COLUMN_PRIORITY, 4, TRUE}, {COLUMN_NICE, 3, TRUE}, {COLUMN_VIRTUAL, 7, TRUE},
    {COLUMN_RESIDENT, 7, TRUE}, {COLUMN_SHARED, 7, TRUE}, {COLUMN_STATE, 3, FALSE},
    {COLUMN_THREADS, 7, TRUE}, {COLUMN_CHILDREN, 8, TRUE}, {COLUMN_PORTS, 18, FALSE}, {COLUMN_COMMAND, 0, FALSE}
};

static const ProcessColumnSpec *process_columns(const MonView *view, guint *count)
{
    *count = view->detailed ? G_N_ELEMENTS(detailed_columns) : G_N_ELEMENTS(normal_columns);
    return view->detailed ? detailed_columns : normal_columns;
}

static void reset_port_sample(MonView *view)
{
    g_clear_pointer(&view->port_sockets, g_hash_table_unref);
    g_clear_pointer(&view->socket_entries, g_ptr_array_unref);
    g_clear_pointer(&view->port_children, g_hash_table_unref);
}

static void finish_port_scan(MonView *view, gboolean cancel)
{
    MonPortScan *scan = view->port_scan;
    if (scan == NULL) return;
    if (cancel) g_atomic_int_set(&scan->cancelled, TRUE);
    if (!cancel && !g_atomic_int_get(&scan->finished)) return;
    if (scan->thread != NULL) g_thread_join(scan->thread);
    if (!g_atomic_int_get(&scan->cancelled) &&
        (view->panel == PANEL_PORT || (view->sort_column == COLUMN_PORTS && view->detailed))) {
        GHashTableIter iterator;
        gpointer value;
        g_clear_pointer(&view->port_fds, g_hash_table_unref);
        view->port_fds = scan->results;
        scan->results = NULL;
        g_hash_table_iter_init(&iterator, view->port_fds);
        while (g_hash_table_iter_next(&iterator, NULL, &value))
            ((MonFdSnapshot *)value)->generation = view->port_generation;
        view->port_sort_ready = TRUE;
        if (scan->elapsed > 300000)
            view->port_scan_interval = MIN(MAX(view->port_scan_interval, 3 * G_USEC_PER_SEC) * 2, 10 * G_USEC_PER_SEC);
    }
    g_clear_pointer(&scan->results, g_hash_table_unref);
    g_ptr_array_unref(scan->processes);
    g_free(scan);
    view->port_scan = NULL;
}

static void start_port_scan(MonView *view)
{
    GHashTableIter iterator;
    gpointer value;
    MonPortScan *scan;
    gint64 now = g_get_monotonic_time();
    finish_port_scan(view, FALSE);
    if ((view->panel != PANEL_PORT && (!view->detailed || view->sort_column != COLUMN_PORTS)) ||
        view->port_scan != NULL || view->processes == NULL) return;
    if (view->port_sort_ready && (now - view->port_last_scan < MAX(view->port_scan_interval, 3 * G_USEC_PER_SEC) ||
        view->port_generation - view->port_last_generation < 3)) return;
    scan = g_new0(MonPortScan, 1);
    scan->processes = g_ptr_array_new_with_free_func(free_process);
    g_hash_table_iter_init(&iterator, view->processes);
    while (g_hash_table_iter_next(&iterator, NULL, &value))
        g_ptr_array_add(scan->processes, copy_process(value));
    view->port_last_scan = now;
    view->port_last_generation = view->port_generation;
    view->port_scan = scan;
    scan->thread = g_thread_new("mon-port-scan", scan_all_process_ports, scan);
}

static void prepare_port_sample(MonView *view)
{
    GHashTableIter iterator;
    gpointer value;
    if (view->port_sockets != NULL) return;
    if (view->port_fds == NULL)
        view->port_fds = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, free_fd_snapshot);
    view->socket_entries = read_mon_sockets();
    view->port_sockets = g_hash_table_new(g_int64_hash, g_int64_equal);
    view->port_children = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_ptr_array_unref);
    for (guint index = 0; index < view->socket_entries->len; index++) {
        MonSocket *socket = g_ptr_array_index(view->socket_entries, index);
        g_hash_table_insert(view->port_sockets, &socket->inode, socket);
    }
    if (view->processes == NULL) return;
    g_hash_table_iter_init(&iterator, view->processes);
    while (g_hash_table_iter_next(&iterator, NULL, &value)) {
        Process *process = value;
        char *parent = g_strdup_printf("%" G_GUINT64_FORMAT, process->parent);
        GPtrArray *children = g_hash_table_lookup(view->port_children, parent);
        if (children == NULL) {
            children = g_ptr_array_new();
            g_hash_table_insert(view->port_children, parent, children);
        } else g_free(parent);
        g_ptr_array_add(children, process);
    }
}

static void populate_process_ports(MonView *view, Process *root)
{
    GArray *ports = g_array_new(FALSE, FALSE, sizeof(MonPort));
    GPtrArray *pending = g_ptr_array_new();
    GHashTable *visited = g_hash_table_new(g_str_hash, g_str_equal);
    GHashTable *seen_details = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GString *details = g_string_new(NULL);
    gboolean denied = FALSE;
    prepare_port_sample(view);
    g_ptr_array_add(pending, root);
    for (guint index = 0; index < pending->len; index++) {
        Process *process = g_ptr_array_index(pending, index);
        MonFdSnapshot *snapshot;
        GPtrArray *children;
        if (g_hash_table_contains(visited, process->pid)) continue;
        g_hash_table_add(visited, process->pid);
        snapshot = g_hash_table_lookup(view->port_fds, process->pid);
        if (view->sort_column == COLUMN_PORTS && view->port_sort_ready &&
            (snapshot == NULL || snapshot->started != process->started)) {
            denied = TRUE;
            snapshot = NULL;
        } else if (snapshot == NULL || snapshot->started != process->started ||
            (!(view->sort_column == COLUMN_PORTS && view->port_sort_ready) &&
             view->port_generation - snapshot->generation >= 2)) {
            snapshot = read_process_sockets(process);
            snapshot->generation = view->port_generation;
            g_hash_table_replace(view->port_fds, g_strdup(process->pid), snapshot);
        }
        if (snapshot != NULL) denied |= snapshot->denied;
        for (guint inode_index = 0; snapshot != NULL && inode_index < snapshot->inodes->len; inode_index++) {
            guint64 inode = g_array_index(snapshot->inodes, guint64, inode_index);
            MonSocket *socket = g_hash_table_lookup(view->port_sockets, &inode);
            MonPort port;
            GString *entry;
            if (socket == NULL) continue;
            port = (MonPort){socket->port, socket->udp, index != 0};
            g_array_append_val(ports, port);
            entry = g_string_new(NULL);
            g_string_append_printf(entry, "%s%s %s%s%s:%u", socket->udp ? "udp" : "tcp",
                                   socket->ipv6 ? "6" : "", socket->ipv6 ? "[" : "",
                                   socket->address, socket->ipv6 ? "]" : "", socket->port);
            if (index != 0) g_string_append_printf(entry, " (child %s %s)", process->pid, process->name);
            if (!g_hash_table_contains(seen_details, entry->str)) {
                if (details->len) g_string_append(details, " · ");
                g_string_append(details, entry->str);
                g_hash_table_add(seen_details, g_string_free(entry, FALSE));
            } else g_string_free(entry, TRUE);
        }
        children = g_hash_table_lookup(view->port_children, process->pid);
        for (guint child = 0; children && child < children->len; child++)
            g_ptr_array_add(pending, g_ptr_array_index(children, child));
    }
    g_free(root->ports);
    g_free(root->ports_detail);
    root->ports = format_mon_ports(ports, denied, 18);
    root->ports_detail = g_string_free(details, FALSE);
    root->ports_denied = denied;
    root->first_port = ports->len ? g_array_index(ports, MonPort, 0).port : 0;
    g_hash_table_unref(seen_details);
    g_hash_table_unref(visited);
    g_ptr_array_unref(pending);
    g_array_unref(ports);
}

static gboolean cpu_list_contains(const char *list, guint64 cpu)
{
    const char *position = list;
    if (position == NULL) return FALSE;
    while (*position) {
        char *end;
        guint64 first, last;
        while (*position == ' ' || *position == '\n' || *position == '\t') position++;
        if (!g_ascii_isdigit(*position)) return FALSE;
        first = g_ascii_strtoull(position, &end, 10);
        if (end == position) return FALSE;
        position = end;
        last = first;
        if (*position == '-') {
            position++;
            if (!g_ascii_isdigit(*position)) return FALSE;
            last = g_ascii_strtoull(position, &end, 10);
            if (end == position || last < first) return FALSE;
            position = end;
        }
        if (cpu >= first && cpu <= last) return TRUE;
        while (*position == ' ' || *position == '\n' || *position == '\t') position++;
        if (*position == ',') position++;
        else if (*position != '\0') return FALSE;
    }
    return FALSE;
}

static void read_cpu_details(MonView *view)
{
    char *performance_path = g_build_filename(MON_SYS_ROOT, "devices/cpu_core/cpus", NULL);
    char *efficiency_path = g_build_filename(MON_SYS_ROOT, "devices/cpu_atom/cpus", NULL);
    char *performance = read_text(performance_path);
    char *efficiency = read_text(efficiency_path);
    GHashTable *cores = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GHashTable *p_cores = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GHashTable *e_cores = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GHashTableIter iterator;
    gpointer key;
    double total = 0;
    guint frequencies = 0;
    guint64 max_current = 0, max_hardware = 0;
    g_clear_pointer(&view->performance_cpus, g_hash_table_unref);
    g_clear_pointer(&view->efficiency_cpus, g_hash_table_unref);
    view->performance_cpus = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    view->efficiency_cpus = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    g_hash_table_iter_init(&iterator, view->cpu);
    while (g_hash_table_iter_next(&iterator, &key, NULL)) {
        const char *cpu = key;
        char *base, *path;
        guint64 package, core, value, cpu_number;
        gboolean has_package, has_core, is_performance, is_efficiency;
        if (!numbered_name(cpu, "cpu")) continue;
        cpu_number = g_ascii_strtoull(cpu + 3, NULL, 10);
        is_performance = cpu_list_contains(performance, cpu_number);
        is_efficiency = cpu_list_contains(efficiency, cpu_number);
        if (is_performance) g_hash_table_add(view->performance_cpus, g_strdup(cpu));
        if (is_efficiency) g_hash_table_add(view->efficiency_cpus, g_strdup(cpu));
        base = g_build_filename(MON_SYS_ROOT, "devices/system/cpu", cpu, NULL);
        path = g_build_filename(base, "topology/physical_package_id", NULL);
        has_package = read_number(path, &package);
        g_free(path);
        path = g_build_filename(base, "topology/core_id", NULL);
        has_core = read_number(path, &core);
        g_free(path);
        if (has_package && has_core) {
            char *identifier = g_strdup_printf("%" G_GUINT64_FORMAT ":%" G_GUINT64_FORMAT, package, core);
            g_hash_table_add(cores, g_strdup(identifier));
            if (is_performance) g_hash_table_add(p_cores, g_strdup(identifier));
            if (is_efficiency) g_hash_table_add(e_cores, g_strdup(identifier));
            g_free(identifier);
        }
        path = g_build_filename(base, "cpufreq/scaling_cur_freq", NULL);
        if (read_number(path, &value) && value > 0) {
            total += value;
            frequencies++;
            max_current = MAX(max_current, value);
        }
        g_free(path);
        path = g_build_filename(base, "cpufreq/cpuinfo_max_freq", NULL);
        if (read_number(path, &value)) max_hardware = MAX(max_hardware, value);
        g_free(path);
        g_free(base);
    }
    view->physical_cores = g_hash_table_size(cores);
    view->performance_cores = g_hash_table_size(p_cores);
    view->efficiency_cores = g_hash_table_size(e_cores);
    view->frequency_average = frequencies ? total / frequencies / 1000000.0 : 0;
    view->frequency_peak = max_current / 1000000.0;
    view->frequency_maximum = max_hardware / 1000000.0;
    if (!frequencies) {
        char *mhz = cpuinfo_value("cpu MHz"), *end;
        double fallback = mhz != NULL ? g_ascii_strtod(mhz, &end) : 0;
        if (mhz != NULL && end != mhz && isfinite(fallback) && fallback > 0) view->frequency_average = fallback / 1000;
        view->frequency_maximum = 0;
        g_free(mhz);
    }
    g_hash_table_unref(cores); g_hash_table_unref(p_cores); g_hash_table_unref(e_cores);
    g_free(performance); g_free(efficiency); g_free(performance_path); g_free(efficiency_path);
}

static gboolean cpu_temperature(double *temperature)
{
    char *root = g_build_filename(MON_SYS_ROOT, "class/hwmon", NULL);
    GDir *directory = g_dir_open(root, 0, NULL);
    const char *name;
    gboolean found = FALSE;
    if (directory != NULL) {
        while ((name = g_dir_read_name(directory)) != NULL && !found) {
            char *base, *path, *driver;
            GDir *sensors;
            const char *sensor;
            if (!numbered_name(name, "hwmon")) continue;
            base = g_build_filename(root, name, NULL);
            path = g_build_filename(base, "name", NULL);
            driver = read_text(path);
            g_free(path);
            if (driver != NULL) g_strstrip(driver);
            if (g_strcmp0(driver, "coretemp") != 0 && g_strcmp0(driver, "k10temp") != 0 &&
                g_strcmp0(driver, "zenpower") != 0) { g_free(driver); g_free(base); continue; }
            sensors = g_dir_open(base, 0, NULL);
            while (sensors != NULL && (sensor = g_dir_read_name(sensors)) != NULL) {
                char *label_path, *label, *input_path;
                char *stem;
                guint64 value;
                if (!g_str_has_prefix(sensor, "temp") || !g_str_has_suffix(sensor, "_input")) continue;
                stem = g_strndup(sensor, strlen(sensor) - strlen("_input"));
                if (!numbered_name(stem, "temp")) { g_free(stem); continue; }
                label_path = g_strdup_printf("%s/%s_label", base, stem);
                label = read_text(label_path);
                if (label != NULL) g_strstrip(label);
                input_path = g_build_filename(base, sensor, NULL);
                if (label != NULL && (strstr(label, "Package") != NULL || strcmp(label, "Tctl") == 0) &&
                    read_number(input_path, &value)) {
                    *temperature = value / 1000.0;
                    found = TRUE;
                }
                g_free(input_path); g_free(label); g_free(label_path); g_free(stem);
                if (found) break;
            }
            if (sensors != NULL) g_dir_close(sensors);
            g_free(driver); g_free(base);
        }
        g_dir_close(directory);
    }
    g_free(root);
    if (found) return TRUE;
    root = g_build_filename(MON_SYS_ROOT, "class/thermal", NULL);
    directory = g_dir_open(root, 0, NULL);
    if (directory != NULL) {
        while ((name = g_dir_read_name(directory)) != NULL && !found) {
            char *base, *path, *type;
            guint64 value;
            if (!numbered_name(name, "thermal_zone")) continue;
            base = g_build_filename(root, name, NULL);
            path = g_build_filename(base, "type", NULL);
            type = read_text(path);
            g_free(path);
            if (type != NULL) g_strstrip(type);
            path = g_build_filename(base, "temp", NULL);
            if (g_strcmp0(type, "x86_pkg_temp") == 0 && read_number(path, &value)) {
                *temperature = value / 1000.0;
                found = TRUE;
            }
            g_free(path); g_free(type); g_free(base);
        }
        g_dir_close(directory);
    }
    g_free(root);
    return found;
}

static void free_battery(gpointer data)
{
    Battery *battery = data;
    g_free(battery->name); g_free(battery->status); g_free(battery);
}

static GPtrArray *read_batteries(void)
{
    char *root = g_build_filename(MON_SYS_ROOT, "class/power_supply", NULL);
    GDir *directory = g_dir_open(root, 0, NULL);
    GPtrArray *batteries = g_ptr_array_new_with_free_func(free_battery);
    const char *name;
    if (directory != NULL) {
        while ((name = g_dir_read_name(directory)) != NULL) {
            char *base, *path;
            guint64 value, current, voltage;
            Battery *battery;
            if (!g_str_has_prefix(name, "BAT")) continue;
            base = g_build_filename(root, name, NULL);
            battery = g_new0(Battery, 1);
            battery->name = g_strdup(name);
            path = g_build_filename(base, "capacity", NULL);
            battery->has_capacity = read_number(path, &battery->capacity) && battery->capacity <= 100;
            g_free(path);
            path = g_build_filename(base, "status", NULL);
            battery->status = read_text(path);
            if (battery->status != NULL) g_strstrip(battery->status);
            g_free(path);
            path = g_build_filename(base, "power_now", NULL);
            if (read_number(path, &value)) { battery->power = value / 1000000.0; battery->has_power = TRUE; }
            g_free(path);
            if (!battery->has_power) {
                char *current_path = g_build_filename(base, "current_now", NULL);
                char *voltage_path = g_build_filename(base, "voltage_now", NULL);
                if (read_number(current_path, &current) && read_number(voltage_path, &voltage)) {
                    battery->power = (double)current * voltage / 1000000000000.0;
                    battery->has_power = TRUE;
                }
                g_free(current_path); g_free(voltage_path);
            }
            if (battery->has_capacity || battery->has_power || battery->status != NULL) g_ptr_array_add(batteries, battery);
            else free_battery(battery);
            g_free(base);
        }
        g_dir_close(directory);
    }
    g_free(root);
    return batteries;
}

static void free_gpu(gpointer data)
{
    MonGpu *gpu = data;
    g_free(gpu->name); g_free(gpu->driver); g_free(gpu);
}

static GPtrArray *read_gpus(void)
{
    char *root = g_build_filename(MON_SYS_ROOT, "class/drm", NULL);
    GDir *directory = g_dir_open(root, 0, NULL);
    GPtrArray *cards = g_ptr_array_new_with_free_func(g_free);
    GPtrArray *gpus = g_ptr_array_new_with_free_func(free_gpu);
    const char *name;
    guint index;
    if (directory != NULL) {
        while ((name = g_dir_read_name(directory)) != NULL)
            if (numbered_name(name, "card")) g_ptr_array_add(cards, g_strdup(name));
        g_dir_close(directory);
    }
    g_ptr_array_sort(cards, compare_strings);
    for (index = 0; index < cards->len; index++) {
        const char *card_name = g_ptr_array_index(cards, index);
        char *card = g_build_filename(root, card_name, NULL);
        char *driver_path = g_build_filename(card, "device/driver", NULL);
        char *link = g_file_read_link(driver_path, NULL);
        MonGpu *gpu = g_new0(MonGpu, 1);
        gpu->name = g_strdup(card_name);
        gpu->driver = link != NULL ? g_path_get_basename(link) : NULL;
        if (g_strcmp0(gpu->driver, "amdgpu") == 0) {
            gpu->clock = amd_clock(card);
            gpu->has_busy = gpu_number(card, "gpu_busy_percent", &gpu->busy);
            gpu->has_vram = gpu_number(card, "mem_info_vram_used", &gpu->used) &&
                            gpu_number(card, "mem_info_vram_total", &gpu->total) && gpu->total > 0 && gpu->used <= gpu->total;
            gpu->has_temperature = gpu_temperature(card, &gpu->temperature);
        } else if (g_strcmp0(gpu->driver, "i915") == 0 || g_strcmp0(gpu->driver, "xe") == 0) {
            gpu->has_current = intel_frequency(card, "gt_cur_freq_mhz", &gpu->current);
            gpu->has_maximum = intel_frequency(card, "gt_max_freq_mhz", &gpu->maximum);
            gpu->has_temperature = gpu_temperature(card, &gpu->temperature);
            gpu->has_power = gpu_hwmon_number(card, "power1_input", &gpu->power);
        }
        g_ptr_array_add(gpus, gpu);
        g_free(link); g_free(driver_path); g_free(card);
    }
    g_ptr_array_free(cards, TRUE);
    g_free(root);
    return gpus;
}

typedef struct {
    guint64 received, transmitted, receive_errors, transmit_errors;
} MonNetCounters;

static void sample_network(MonView *view)
{
    char *path = g_build_filename(MON_PROC_ROOT, "net", "dev", NULL);
    char *text = read_text(path);
    char **lines = text != NULL ? g_strsplit(text, "\n", -1) : NULL;
    GHashTable *current = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    gint64 now = g_get_monotonic_time();
    double seconds = (now - view->extra_time) / 1000000.0;
    g_clear_pointer(&view->extra_lines, g_ptr_array_unref);
    view->extra_lines = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(view->extra_lines, g_strdup(MON_TEXT_NET_HEADER));
    for (guint index = 0; lines != NULL && lines[index] != NULL; index++) {
        char *separator = strchr(lines[index], ':');
        char **tokens;
        guint64 values[16];
        guint count = 0;
        MonNetCounters *counters, *previous;
        char *state_path, *state, *speed_path, *speed, *receive_rate, *transmit_rate;
        guint64 speed_value;
        if (separator == NULL) continue;
        *separator = '\0';
        g_strstrip(lines[index]);
        if (lines[index][0] == '\0' || strchr(lines[index], '/') != NULL) continue;
        tokens = g_strsplit_set(separator + 1, " \t\r", -1);
        for (guint token = 0; tokens[token] != NULL && count < G_N_ELEMENTS(values); token++) {
            if (tokens[token][0] == '\0') continue;
            if (!parse_unsigned(tokens[token], &values[count])) break;
            count++;
        }
        g_strfreev(tokens);
        if (count != G_N_ELEMENTS(values)) continue;
        counters = g_new0(MonNetCounters, 1);
        counters->received = values[0]; counters->receive_errors = values[2];
        counters->transmitted = values[8]; counters->transmit_errors = values[10];
        previous = view->extra_previous != NULL ? g_hash_table_lookup(view->extra_previous, lines[index]) : NULL;
        receive_rate = previous != NULL && seconds > 0 && counters->received >= previous->received
            ? g_strdup_printf("%.0f", (counters->received - previous->received) / seconds) : g_strdup("-");
        transmit_rate = previous != NULL && seconds > 0 && counters->transmitted >= previous->transmitted
            ? g_strdup_printf("%.0f", (counters->transmitted - previous->transmitted) / seconds) : g_strdup("-");
        state_path = g_build_filename(MON_SYS_ROOT, "class/net", lines[index], "operstate", NULL);
        state = read_text(state_path);
        if (state != NULL) g_strstrip(state);
        speed_path = g_build_filename(MON_SYS_ROOT, "class/net", lines[index], "speed", NULL);
        speed = read_number(speed_path, &speed_value) ? g_strdup_printf("%" G_GUINT64_FORMAT, speed_value) : g_strdup("-");
        g_ptr_array_add(view->extra_lines, g_strdup_printf("%-16s %12s %12s %12" G_GUINT64_FORMAT " %10" G_GUINT64_FORMAT " %6s %s",
            lines[index], receive_rate, transmit_rate, counters->receive_errors, counters->transmit_errors,
            speed, state != NULL && *state ? state : MON_TEXT_UNAVAILABLE));
        g_hash_table_insert(current, g_strdup(lines[index]), counters);
        g_free(state_path); g_free(state); g_free(speed_path); g_free(speed); g_free(receive_rate); g_free(transmit_rate);
    }
    if (view->extra_lines->len == 1) g_ptr_array_add(view->extra_lines, g_strdup(MON_TEXT_EXTRA_EMPTY));
    g_clear_pointer(&view->extra_previous, g_hash_table_unref);
    view->extra_previous = current;
    view->extra_time = now;
    {
        static const char *tables[] = {"tcp", "tcp6"};
        guint established = 0, available = 0;
        for (guint table = 0; table < G_N_ELEMENTS(tables); table++) {
            char *table_path = g_build_filename(MON_PROC_ROOT, "net", tables[table], NULL);
            char *table_text = read_text(table_path);
            char **table_lines = table_text != NULL ? g_strsplit(table_text, "\n", -1) : NULL;
            if (table_text != NULL) available++;
            for (guint line = 0; table_lines != NULL && table_lines[line] != NULL; line++) {
                unsigned int state;
                if (sscanf(table_lines[line], " %*u: %*s %*s %x", &state) == 1 && state == 1) established++;
            }
            g_strfreev(table_lines); g_free(table_text); g_free(table_path);
        }
        if (available == G_N_ELEMENTS(tables))
            g_ptr_array_add(view->extra_lines, g_strdup_printf("%s: %u", MON_TEXT_NET_CONNECTIONS, established));
        else g_ptr_array_add(view->extra_lines, g_strdup(MON_TEXT_NET_UNAVAILABLE));
    }
    g_strfreev(lines); g_free(text); g_free(path);
}

typedef struct {
    guint64 reads, read_sectors, read_ms, writes, write_sectors, write_ms;
} MonDiskCounters;

static void sample_disk(MonView *view)
{
    char *path = g_build_filename(MON_PROC_ROOT, "diskstats", NULL);
    char *text = read_text(path);
    char **lines = text != NULL ? g_strsplit(text, "\n", -1) : NULL;
    GHashTable *current = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    gint64 now = g_get_monotonic_time();
    double seconds = (now - view->extra_time) / 1000000.0;
    g_clear_pointer(&view->extra_lines, g_ptr_array_unref);
    view->extra_lines = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(view->extra_lines, g_strdup(MON_TEXT_DISK_HEADER));
    for (guint index = 0; lines != NULL && lines[index] != NULL; index++) {
        char **tokens = g_strsplit_set(lines[index], " \t\r", -1);
        const char *fields[32];
        guint count = 0;
        MonDiskCounters *counters, *previous;
        char *read_rate, *write_rate, *read_latency, *write_latency;
        for (guint token = 0; tokens[token] != NULL && count < G_N_ELEMENTS(fields); token++)
            if (tokens[token][0] != '\0') fields[count++] = tokens[token];
        if (count < 11) { g_strfreev(tokens); continue; }
        counters = g_new0(MonDiskCounters, 1);
        if (!parse_unsigned(fields[3], &counters->reads) || !parse_unsigned(fields[5], &counters->read_sectors) ||
            !parse_unsigned(fields[6], &counters->read_ms) || !parse_unsigned(fields[7], &counters->writes) ||
            !parse_unsigned(fields[9], &counters->write_sectors) || !parse_unsigned(fields[10], &counters->write_ms)) {
            g_free(counters); g_strfreev(tokens); continue;
        }
        previous = view->extra_previous != NULL ? g_hash_table_lookup(view->extra_previous, fields[2]) : NULL;
        read_rate = previous != NULL && seconds > 0 && counters->read_sectors >= previous->read_sectors
            ? g_strdup_printf("%.0f", (counters->read_sectors - previous->read_sectors) * 512.0 / seconds) : g_strdup("-");
        write_rate = previous != NULL && seconds > 0 && counters->write_sectors >= previous->write_sectors
            ? g_strdup_printf("%.0f", (counters->write_sectors - previous->write_sectors) * 512.0 / seconds) : g_strdup("-");
        read_latency = previous != NULL && counters->reads > previous->reads && counters->read_ms >= previous->read_ms
            ? g_strdup_printf("%.1f", (double)(counters->read_ms - previous->read_ms) / (counters->reads - previous->reads)) : g_strdup("-");
        write_latency = previous != NULL && counters->writes > previous->writes && counters->write_ms >= previous->write_ms
            ? g_strdup_printf("%.1f", (double)(counters->write_ms - previous->write_ms) / (counters->writes - previous->writes)) : g_strdup("-");
        g_ptr_array_add(view->extra_lines, g_strdup_printf("%-16s %12s %12s %11s %11s", fields[2], read_rate, write_rate, read_latency, write_latency));
        g_hash_table_insert(current, g_strdup(fields[2]), counters);
        g_free(read_rate); g_free(write_rate); g_free(read_latency); g_free(write_latency); g_strfreev(tokens);
    }
    if (view->extra_lines->len == 1) g_ptr_array_add(view->extra_lines, g_strdup(MON_TEXT_EXTRA_EMPTY));
    g_ptr_array_add(view->extra_lines, g_strdup(MON_TEXT_FILESYSTEM_HEADER));
    {
        char *mount_path = g_build_filename(MON_PROC_ROOT, "self", "mounts", NULL);
        FILE *mounts = setmntent(mount_path, "r");
        struct mntent *mount;
        guint displayed = 0;
        while (mounts != NULL && displayed < 64 && (mount = getmntent(mounts)) != NULL) {
            struct statvfs stats;
            if ((mount->mnt_fsname[0] != '/' && strcmp(mount->mnt_type, "overlay") != 0) ||
                g_str_has_prefix(mount->mnt_type, "nfs") || g_str_has_prefix(mount->mnt_type, "fuse") ||
                strcmp(mount->mnt_type, "cifs") == 0) continue;
            if (statvfs(mount->mnt_dir, &stats) != 0) continue;
            {
                char *used = stats.f_blocks ? g_strdup_printf("%.1f%%", 100.0 * (stats.f_blocks - stats.f_bfree) / stats.f_blocks) : g_strdup("-");
                char *inodes = stats.f_files ? g_strdup_printf("%.1f%%", 100.0 * (stats.f_files - stats.f_ffree) / stats.f_files) : g_strdup("-");
                g_ptr_array_add(view->extra_lines, g_strdup_printf("%-42s %6s %8s", mount->mnt_dir, used, inodes));
                g_free(used); g_free(inodes);
            }
            displayed++;
        }
        if (mounts != NULL) endmntent(mounts);
        if (displayed == 0) g_ptr_array_add(view->extra_lines, g_strdup(MON_TEXT_EXTRA_EMPTY));
        g_free(mount_path);
    }
    g_clear_pointer(&view->extra_previous, g_hash_table_unref);
    view->extra_previous = current;
    view->extra_time = now;
    g_strfreev(lines); g_free(text); g_free(path);
}

static void sample_temperature(MonView *view)
{
    char *root = g_build_filename(MON_SYS_ROOT, "class/hwmon", NULL);
    GDir *directory = g_dir_open(root, 0, NULL);
    const char *name;
    g_clear_pointer(&view->extra_lines, g_ptr_array_unref);
    view->extra_lines = g_ptr_array_new_with_free_func(g_free);
    while (directory != NULL && (name = g_dir_read_name(directory)) != NULL) {
        char *base, *path, *driver;
        GDir *sensors;
        const char *sensor;
        if (!numbered_name(name, "hwmon")) continue;
        base = g_build_filename(root, name, NULL);
        path = g_build_filename(base, "name", NULL);
        driver = read_text(path); g_free(path);
        if (driver != NULL) g_strstrip(driver);
        sensors = g_dir_open(base, 0, NULL);
        while (sensors != NULL && (sensor = g_dir_read_name(sensors)) != NULL) {
            gboolean temperature = g_str_has_prefix(sensor, "temp");
            char *stem, *label_path, *label, *input, *end;
            gint64 value;
            if ((!temperature && !g_str_has_prefix(sensor, "fan")) || !g_str_has_suffix(sensor, "_input")) continue;
            stem = g_strndup(sensor, strlen(sensor) - strlen("_input"));
            if (!numbered_name(stem, temperature ? "temp" : "fan")) { g_free(stem); continue; }
            label_path = g_strdup_printf("%s/%s_label", base, stem);
            label = read_text(label_path);
            if (label != NULL) g_strstrip(label);
            path = g_build_filename(base, sensor, NULL); input = read_text(path); g_free(path);
            errno = 0;
            value = input != NULL ? g_ascii_strtoll(input, &end, 10) : 0;
            if (input != NULL && end != input && errno != ERANGE && (temperature || value >= 0)) {
                const char *sensor_name = label != NULL && *label ? label : stem;
                if (temperature) g_ptr_array_add(view->extra_lines, g_strdup_printf(MON_TEXT_TEMP_SENSOR, driver != NULL ? driver : name, sensor_name, value / 1000.0));
                else g_ptr_array_add(view->extra_lines, g_strdup_printf(MON_TEXT_FAN_SENSOR, driver != NULL ? driver : name, sensor_name, (guint64)value));
            }
            g_free(input); g_free(label); g_free(label_path); g_free(stem);
        }
        if (sensors != NULL) g_dir_close(sensors);
        g_free(driver); g_free(base);
    }
    if (directory != NULL) g_dir_close(directory);
    g_free(root);
    root = g_build_filename(MON_SYS_ROOT, "class/thermal", NULL);
    directory = g_dir_open(root, 0, NULL);
    while (directory != NULL && (name = g_dir_read_name(directory)) != NULL) {
        char *base, *path, *type, *input, *end;
        gint64 value;
        if (!numbered_name(name, "thermal_zone")) continue;
        base = g_build_filename(root, name, NULL);
        path = g_build_filename(base, "type", NULL); type = read_text(path); g_free(path);
        if (type != NULL) g_strstrip(type);
        path = g_build_filename(base, "temp", NULL); input = read_text(path); g_free(path);
        errno = 0; value = input != NULL ? g_ascii_strtoll(input, &end, 10) : 0;
        if (input != NULL && end != input && errno != ERANGE)
            g_ptr_array_add(view->extra_lines, g_strdup_printf(MON_TEXT_THERMAL_SENSOR, type != NULL && *type ? type : name, value / 1000.0));
        g_free(input); g_free(type); g_free(base);
    }
    if (directory != NULL) g_dir_close(directory);
    g_free(root);
    {
        GPtrArray *batteries = read_batteries();
        for (guint index = 0; index < batteries->len; index++) {
            Battery *battery = g_ptr_array_index(batteries, index);
            char *capacity = battery->has_capacity ? g_strdup_printf("%" G_GUINT64_FORMAT "%%", battery->capacity) : g_strdup(MON_TEXT_UNAVAILABLE);
            g_ptr_array_add(view->extra_lines, g_strdup_printf(MON_TEXT_BATTERY_SENSOR, battery->name, capacity,
                battery->status != NULL ? battery->status : MON_TEXT_UNAVAILABLE));
            g_free(capacity);
        }
        g_ptr_array_unref(batteries);
    }
    if (view->extra_lines->len == 0) g_ptr_array_add(view->extra_lines, g_strdup(MON_TEXT_EXTRA_EMPTY));
}

typedef struct {
    double received, acknowledged;
    guint matched;
} MonTcpPortRate;

static gint compare_tcp_port_keys(gconstpointer first, gconstpointer second)
{
    guint left = GPOINTER_TO_UINT(first), right = GPOINTER_TO_UINT(second);
    return left < right ? -1 : left > right;
}

static void append_tcp_traffic(MonView *view, GHashTable *samples, gint64 now)
{
    GHashTable *rates;
    GHashTableIter iterator;
    gpointer key, value;
    GList *ports;
    double seconds = (now - view->tcp_time) / (double)G_USEC_PER_SEC;
    g_ptr_array_add(view->extra_lines, g_strdup(MON_TEXT_PORT_TRAFFIC));
    if (samples == NULL) {
        g_ptr_array_add(view->extra_lines, g_strdup(MON_TEXT_PORT_TRAFFIC_UNAVAILABLE));
        g_clear_pointer(&view->tcp_previous, g_hash_table_unref);
        view->tcp_time = 0;
        return;
    }
    rates = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
    g_hash_table_iter_init(&iterator, samples);
    while (g_hash_table_iter_next(&iterator, &key, &value)) {
        MonTcpTraffic *sample = value;
        MonTcpTraffic *previous = view->tcp_previous != NULL ? g_hash_table_lookup(view->tcp_previous, key) : NULL;
        gpointer port = GUINT_TO_POINTER(sample->port);
        MonTcpPortRate *rate = g_hash_table_lookup(rates, port);
        if (rate == NULL) {
            rate = g_new0(MonTcpPortRate, 1);
            g_hash_table_insert(rates, port, rate);
        }
        if (previous != NULL && previous->port == sample->port && seconds > 0 &&
            sample->received >= previous->received && sample->acknowledged >= previous->acknowledged) {
            rate->received += (sample->received - previous->received) / seconds;
            rate->acknowledged += (sample->acknowledged - previous->acknowledged) / seconds;
            rate->matched++;
        }
    }
    g_ptr_array_add(view->extra_lines, g_strdup(MON_TEXT_PORT_TRAFFIC_HEADER));
    ports = g_list_sort(g_hash_table_get_keys(rates), compare_tcp_port_keys);
    for (GList *entry = ports; entry != NULL; entry = entry->next) {
        MonTcpPortRate *rate = g_hash_table_lookup(rates, entry->data);
        if (rate->matched)
            g_ptr_array_add(view->extra_lines, g_strdup_printf("%-12u %14.0f %14.0f", GPOINTER_TO_UINT(entry->data), rate->received, rate->acknowledged));
        else
            g_ptr_array_add(view->extra_lines, g_strdup_printf("%-12u %14s %14s", GPOINTER_TO_UINT(entry->data), "-", "-"));
    }
    if (ports == NULL) g_ptr_array_add(view->extra_lines, g_strdup(MON_TEXT_PORT_TRAFFIC_EMPTY));
    g_list_free(ports);
    g_hash_table_unref(rates);
    g_clear_pointer(&view->tcp_previous, g_hash_table_unref);
    view->tcp_previous = samples;
    view->tcp_time = now;
}

static void sample_ports(MonView *view)
{
    GPtrArray *sockets = read_mon_sockets();
    GHashTable *traffic;
    GHashTable *owners = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, g_free);
    GHashTableIter iterator;
    gpointer key, value;
    g_clear_pointer(&view->processes, g_hash_table_unref);
    view->processes = read_processes();
    view->port_generation++;
    start_port_scan(view);
    if (view->port_fds != NULL) {
        g_hash_table_iter_init(&iterator, view->port_fds);
        while (g_hash_table_iter_next(&iterator, &key, &value)) {
            MonFdSnapshot *snapshot = value;
            Process *process = g_hash_table_lookup(view->processes, key);
            GHashTable *seen;
            if (process == NULL || process->started != snapshot->started) continue;
            seen = g_hash_table_new_full(g_int64_hash, g_int64_equal, g_free, NULL);
            for (guint index = 0; index < snapshot->inodes->len; index++) {
                guint64 inode = g_array_index(snapshot->inodes, guint64, index);
                char *previous, *owner;
                guint64 *stored, *seen_inode;
                if (g_hash_table_contains(seen, &inode)) continue;
                seen_inode = g_new(guint64, 1);
                *seen_inode = inode;
                g_hash_table_add(seen, seen_inode);
                previous = g_hash_table_lookup(owners, &inode);
                stored = g_new(guint64, 1);
                owner = g_strdup_printf("%s%s%s %s", previous != NULL ? previous : "", previous != NULL ? ", " : "", process->pid, process->name);
                *stored = inode;
                g_hash_table_replace(owners, stored, owner);
            }
            g_hash_table_unref(seen);
        }
    }
    g_clear_pointer(&view->extra_lines, g_ptr_array_unref);
    view->extra_lines = g_ptr_array_new_with_free_func(g_free);
    traffic = read_tcp_traffic();
    append_tcp_traffic(view, traffic, g_get_monotonic_time());
    g_ptr_array_add(view->extra_lines, g_strdup(MON_TEXT_PORT_HEADER));
    for (guint index = 0; index < sockets->len; index++) {
        MonSocket *socket = g_ptr_array_index(sockets, index);
        const char *owner = g_hash_table_lookup(owners, &socket->inode);
        char *address = g_strdup_printf(socket->ipv6 ? "[%s]:%u" : "%s:%u", socket->address, socket->port);
        g_ptr_array_add(view->extra_lines, g_strdup_printf("%-9s %-39s %s", socket->udp ? (socket->ipv6 ? "udp6" : "udp") : (socket->ipv6 ? "tcp6" : "tcp"),
            address, owner != NULL ? owner : "?"));
        g_free(address);
    }
    if (sockets->len == 0) g_ptr_array_add(view->extra_lines, g_strdup(MON_TEXT_EXTRA_EMPTY));
    if (view->port_scan != NULL) g_ptr_array_add(view->extra_lines, g_strdup(MON_TEXT_PORT_SCANNING));
    g_hash_table_unref(owners);
    g_ptr_array_unref(sockets);
}

static void view_sample(MonView *view)
{
    double percent;
    char *path, *text;
    if (view->panel == PANEL_NET) { sample_network(view); return; }
    if (view->panel == PANEL_DISK) { sample_disk(view); return; }
    if (view->panel == PANEL_TEMP) { sample_temperature(view); return; }
    if (view->panel == PANEL_PORT) { sample_ports(view); return; }
    if (view->before_cpu != NULL) g_hash_table_unref(view->before_cpu);
    view->before_cpu = view->cpu;
    view->cpu = read_cpu_times();
    if (view->before_processes != NULL) g_hash_table_unref(view->before_processes);
    view->before_processes = view->processes;
    view->before_time = view->sample_time;
    view->processes = read_processes();
    view->port_generation++;
    reset_port_sample(view);
    view->sample_time = g_get_monotonic_time();
    view->memory = read_memory();
    read_cpu_details(view);
    view->has_temperature = cpu_temperature(&view->temperature);
    if (view->batteries != NULL) g_ptr_array_free(view->batteries, TRUE);
    view->batteries = read_batteries();
    g_clear_pointer(&view->uptime, g_free);
    path = g_build_filename(MON_PROC_ROOT, "uptime", NULL);
    text = read_text(path);
    if (text != NULL) {
        char *end;
        double seconds = g_ascii_strtod(text, &end);
        if (end != text && isfinite(seconds) && seconds >= 0 && seconds < (double)G_MAXUINT64) {
            guint64 minutes = (guint64)seconds / 60;
            if (minutes >= 1440) view->uptime = g_strdup_printf("%" G_GUINT64_FORMAT "d %" G_GUINT64_FORMAT "h %" G_GUINT64_FORMAT "m", minutes / 1440, (minutes / 60) % 24, minutes % 60);
            else if (minutes >= 60) view->uptime = g_strdup_printf("%" G_GUINT64_FORMAT "h %" G_GUINT64_FORMAT "m", minutes / 60, minutes % 60);
            else view->uptime = g_strdup_printf("%" G_GUINT64_FORMAT "m", minutes);
        }
    }
    g_free(text); g_free(path);
    g_clear_pointer(&view->load, g_free);
    path = g_build_filename(MON_PROC_ROOT, "loadavg", NULL);
    text = read_text(path);
    if (text != NULL) {
        double values[3];
        char *position = text, *end;
        guint index;
        for (index = 0; index < G_N_ELEMENTS(values); index++) {
            while (g_ascii_isspace(*position)) position++;
            values[index] = g_ascii_strtod(position, &end);
            if (position == end || !isfinite(values[index]) || values[index] < 0) break;
            position = end;
        }
        if (index == G_N_ELEMENTS(values)) view->load = g_strdup_printf("%.2f  %.2f  %.2f", values[0], values[1], values[2]);
    }
    g_free(text); g_free(path);
    if (view->gpus != NULL) g_ptr_array_free(view->gpus, TRUE);
    view->gpus = read_gpus();
    {
        GDir *directory = g_dir_open(MON_PROC_ROOT, 0, NULL);
        const char *name;
        view->process_count = view->thread_count = 0;
        view->has_process_count = directory != NULL;
        view->has_thread_count = directory != NULL;
        if (directory != NULL) {
            while ((name = g_dir_read_name(directory)) != NULL) {
                guint64 threads;
                if (!numbered_name(name, "")) continue;
                view->process_count++;
                if (read_threads(name, &threads)) view->thread_count += threads;
                else view->has_thread_count = FALSE;
            }
            g_dir_close(directory);
        }
    }
    if (view->before_cpu != NULL && cpu_percent(view->before_cpu, view->cpu, "cpu", &percent)) {
        guint position = (view->history_start + view->history_count) % G_N_ELEMENTS(view->history);
        view->history[position] = percent;
        if (view->history_count < G_N_ELEMENTS(view->history)) view->history_count++;
        else view->history_start = (view->history_start + 1) % G_N_ELEMENTS(view->history);
    }
}

static void view_free(MonView *view)
{
    g_clear_pointer(&view->extra_previous, g_hash_table_unref);
    g_clear_pointer(&view->tcp_previous, g_hash_table_unref);
    g_clear_pointer(&view->extra_lines, g_ptr_array_unref);
    finish_port_scan(view, TRUE);
    reset_port_sample(view);
    g_clear_pointer(&view->port_fds, g_hash_table_unref);
    if (view->before_cpu != NULL) g_hash_table_unref(view->before_cpu);
    if (view->cpu != NULL) g_hash_table_unref(view->cpu);
    if (view->before_processes != NULL) g_hash_table_unref(view->before_processes);
    if (view->processes != NULL) g_hash_table_unref(view->processes);
    g_clear_pointer(&view->ranked_processes, g_ptr_array_unref);
    g_clear_pointer(&view->frozen_processes, g_ptr_array_unref);
    g_clear_pointer(&view->process_row_indices, g_array_unref);
    g_clear_pointer(&view->selected_snapshot, free_process);
    g_free(view->selected_pid);
    g_free(view->action_message);
    if (view->gpus != NULL) g_ptr_array_free(view->gpus, TRUE);
    if (view->batteries != NULL) g_ptr_array_free(view->batteries, TRUE);
    g_clear_pointer(&view->performance_cpus, g_hash_table_unref);
    g_clear_pointer(&view->efficiency_cpus, g_hash_table_unref);
    g_free(view->load);
    g_free(view->uptime);
    g_free(view->model);
}

static void print_plain_details(const Theme *theme, gboolean summary, gboolean cpu, gboolean memory)
{
    MonView view = {0};
    view_sample(&view);
    if (cpu && (view.performance_cores || view.efficiency_cores || view.frequency_average > 0 || view.has_temperature)) {
        label(theme, "CPU");
        if (view.performance_cores || view.efficiency_cores) printf("%uP + %uE  ", view.performance_cores, view.efficiency_cores);
        if (view.frequency_average > 0) printf("%.2f GHz avg", view.frequency_average);
        if (view.frequency_peak > 0) printf("  %.2f GHz peak", view.frequency_peak);
        if (view.frequency_maximum > 0) printf(" / %.2f GHz max", view.frequency_maximum);
        if (view.has_temperature) printf("  %.0f °C", view.temperature);
        putchar('\n');
    }
    if (memory && view.memory.has_cached && view.memory.has_buffers && G_MAXUINT64 - view.memory.cached >= view.memory.buffers) {
        char cache[32];
        size_text(cache, sizeof(cache), view.memory.cached + view.memory.buffers);
        label(theme, "CACHE");
        printf(" %s\n", cache);
    }
    if (summary && view.load != NULL) { label(theme, "LOAD"); printf(" %s\n", view.load); }
    for (guint index = 0; summary && view.batteries != NULL && index < view.batteries->len; index++) {
        Battery *battery = g_ptr_array_index(view.batteries, index);
        const char *state = g_strcmp0(battery->status, "Charging") == 0 ? "▲" :
                            g_strcmp0(battery->status, "Discharging") == 0 ? "▼" :
                            g_strcmp0(battery->status, "Full") == 0 ? "=" : "";
        label(theme, "BATTERY");
        printf(" %s %s", battery->name, state);
        if (battery->has_capacity) printf(" %" G_GUINT64_FORMAT "%%", battery->capacity);
        if (battery->has_power) printf(" %.1f W", battery->power);
        putchar('\n');
    }
    view_free(&view);
}

static char *display_bar(const Theme *theme, double percent, gboolean decimal)
{
    static const char *partial[] = {"", "▏", "▎", "▍", "▌", "▋", "▊", "▉"};
    const char *color = load_color(theme, percent);
    int eighths = (int)(CLAMP(percent, 0.0, 100.0) * 12 * 8 / 100.0 + 0.5);
    int full = eighths / 8, fraction = eighths % 8, index;
    GString *result = g_string_new(NULL);
    g_string_append_printf(result, "\033[%sm", theme_ansi_code(color));
    if (decimal) g_string_append_printf(result, "%6.1f%% ", percent);
    else g_string_append_printf(result, "%6.0f%% ", percent);
    g_string_append(result, "▕");
    for (index = 0; index < full; index++) g_string_append(result, "█");
    if (fraction) g_string_append(result, partial[fraction]);
    for (index = full + (fraction != 0); index < 12; index++) g_string_append_c(result, ' ');
    g_string_append(result, "▏\033[0m");
    return g_string_free(result, FALSE);
}

static void add_line(GPtrArray *lines, const char *format, ...)
{
    va_list arguments;
    va_start(arguments, format);
    g_ptr_array_add(lines, g_strdup_vprintf(format, arguments));
    va_end(arguments);
}

static void add_usage(GPtrArray *lines, const Theme *theme, const char *name, guint64 used, guint64 total)
{
    char first[32], second[32];
    char *bar_text;
    if (total == 0 || used > total) return;
    size_text(first, sizeof(first), used);
    size_text(second, sizeof(second), total);
    bar_text = display_bar(theme, 100.0 * used / total, FALSE);
    add_line(lines, "%-9s %s  %12s / %12s", name, bar_text, first, second);
    g_free(bar_text);
}

typedef struct {
    MonView *view;
    GHashTable *children;
} ProcessSort;

static gint compare_process_column(gconstpointer left, gconstpointer right, gpointer data)
{
    const Process *first = *(Process *const *)left;
    const Process *second = *(Process *const *)right;
    ProcessSort *sort = data;
    gint result = 0;
    guint64 first_number = 0, second_number = 0;
    const char *first_text = NULL, *second_text = NULL;
    switch (sort->view->sort_column) {
    case COLUMN_CPU: case COLUMN_CPU_PERCENT:
        result = (first->percent > second->percent) - (first->percent < second->percent); break;
    case COLUMN_RAM: case COLUMN_RAM_PERCENT: case COLUMN_RESIDENT:
        first_number = first->rss_pages; second_number = second->rss_pages; break;
    case COLUMN_PID:
        first_number = g_ascii_strtoull(first->pid, NULL, 10); second_number = g_ascii_strtoull(second->pid, NULL, 10); break;
    case COLUMN_USER: first_text = first->owner; second_text = second->owner; break;
    case COLUMN_NAME: first_text = first->name; second_text = second->name; break;
    case COLUMN_COMMAND: first_text = first->command; second_text = second->command; break;
    case COLUMN_THREADS: first_number = first->threads; second_number = second->threads; break;
    case COLUMN_CHILDREN:
        first_number = GPOINTER_TO_UINT(g_hash_table_lookup(sort->children, first->pid));
        second_number = GPOINTER_TO_UINT(g_hash_table_lookup(sort->children, second->pid)); break;
    case COLUMN_TIME: first_number = first->ticks; second_number = second->ticks; break;
    case COLUMN_PRIORITY: result = (first->priority > second->priority) - (first->priority < second->priority); break;
    case COLUMN_NICE: result = (first->nice > second->nice) - (first->nice < second->nice); break;
    case COLUMN_VIRTUAL: first_number = first->virtual_bytes; second_number = second->virtual_bytes; break;
    case COLUMN_SHARED: first_number = first->shared_pages; second_number = second->shared_pages; break;
    case COLUMN_STATE: result = (g_ascii_tolower(first->state) > g_ascii_tolower(second->state)) - (g_ascii_tolower(first->state) < g_ascii_tolower(second->state)); break;
    case COLUMN_PORTS:
        if ((!first->first_port || first->ports_denied) != (!second->first_port || second->ports_denied))
            return (!first->first_port || first->ports_denied) ? 1 : -1;
        first_number = first->first_port; second_number = second->first_port; break;
    }
    if (first_text != NULL && second_text != NULL) {
        char *first_folded = g_utf8_casefold(first_text, -1), *second_folded = g_utf8_casefold(second_text, -1);
        result = strcmp(first_folded, second_folded);
        g_free(first_folded); g_free(second_folded);
    } else if (result == 0) result = (first_number > second_number) - (first_number < second_number);
    if (result != 0) return sort->view->sort_ascending ? result : -result;
    first_number = g_ascii_strtoull(first->pid, NULL, 10);
    second_number = g_ascii_strtoull(second->pid, NULL, 10);
    return (first_number > second_number) - (first_number < second_number);
}

static void append_clipped(GString *frame, const char *text, guint width)
{
    const char *position = text;
    guint used = 0;
    while (*position != '\0') {
        gunichar character;
        const char *next;
        guint cells;
        if (*position == '\033' && position[1] == '[') {
            const char *end = position + 2;
            while (*end && (*end < '@' || *end > '~')) end++;
            if (*end) {
                gboolean color = *end == 'm';
                for (const char *part = position + 2; color && part < end; part++)
                    if (!g_ascii_isdigit(*part) && *part != ';') color = FALSE;
                if (color) g_string_append_len(frame, position, end - position + 1);
                position = end + 1;
                continue;
            }
            break;
        }
        character = g_utf8_get_char_validated(position, -1);
        if (character == (gunichar)-1 || character == (gunichar)-2) { position++; continue; }
        next = g_utf8_next_char(position);
        if (g_unichar_iscntrl(character)) { position = next; continue; }
        cells = g_unichar_iszerowidth(character) || g_unichar_combining_class(character) ? 0 :
                g_unichar_iswide(character) ? 2 : 1;
        if (used + cells > width) break;
        g_string_append_len(frame, position, next - position);
        used += cells;
        position = next;
    }
    g_string_append(frame, "\033[0m");
    while (used++ < width) g_string_append_c(frame, ' ');
}

static guint visible_width(const char *text)
{
    guint width = 0;
    while (*text) {
        if (*text == '\033' && text[1] == '[') {
            text += 2;
            while (*text && (*text < '@' || *text > '~')) text++;
            if (*text) text++;
        } else {
            gunichar character = g_utf8_get_char_validated(text, -1);
            if (character == (gunichar)-1 || character == (gunichar)-2) { text++; continue; }
            if (!g_unichar_iscntrl(character) && !g_unichar_iszerowidth(character) && !g_unichar_combining_class(character))
                width += g_unichar_iswide(character) ? 2 : 1;
            text = g_utf8_next_char(text);
        }
    }
    return width;
}

static char *mock_bar(const Theme *theme, double percent, guint cells)
{
    static const char *fractions[] = {"", "▏", "▎", "▍", "▌", "▋", "▊", "▉"};
    const char *color = load_color(theme, percent);
    guint eighths = (guint)(CLAMP(percent, 0.0, 100.0) * cells * 8 / 100.0 + 0.5);
    guint full = eighths / 8, partial = eighths % 8;
    GString *bar_text = g_string_new(NULL);
    g_string_append_printf(bar_text, "\033[%sm", theme_ansi_code(color));
    for (guint index = 0; index < full; index++) g_string_append(bar_text, "█");
    if (partial) g_string_append(bar_text, fractions[partial]);
    for (guint index = full + (partial != 0); index < cells; index++) g_string_append(bar_text, "░");
    g_string_append(bar_text, "\033[0m");
    return g_string_free(bar_text, FALSE);
}

static const char *percent_color(const Theme *theme, double percent)
{
    return theme_ansi_code(load_color(theme, percent));
}

static void compact_size(char *buffer, size_t length, guint64 bytes)
{
    if (bytes >= 1024ULL * 1024 * 1024 * 1024)
        snprintf(buffer, length, "%.1fT", bytes / (1024.0 * 1024 * 1024 * 1024));
    else if (bytes >= 1024ULL * 1024 * 1024)
        snprintf(buffer, length, "%.1fG", bytes / (1024.0 * 1024 * 1024));
    else snprintf(buffer, length, "%.1fM", bytes / (1024.0 * 1024));
}

static void append_command(GString *line, const char *command, guint width)
{
    guint occupied = visible_width(line->str);
    guint available = width > occupied ? width - occupied : 0;
    if (available == 0) return;
    if (visible_width(command) <= available) append_clipped(line, command, available);
    else {
        append_clipped(line, command, available - 1);
        g_string_append(line, "…");
    }
}

static void append_process_cell(GString *line, const char *text, guint width,
                                gboolean right, gboolean selected, gboolean ellipsis)
{
    GString *cell = g_string_new(NULL);
    guint text_width = visible_width(text);
    if (right && text_width < width)
        for (guint index = text_width; index < width; index++) g_string_append_c(cell, ' ');
    if (ellipsis && text_width > width && width > 0) {
        append_clipped(cell, text, width - 1);
        g_string_append(cell, "…");
    } else append_clipped(cell, text, right && text_width < width ? text_width : width);
    if (selected) {
        char **parts = g_strsplit(cell->str, "\033[0m", -1);
        char *highlighted = g_strjoinv("\033[0;7m", parts);
        g_string_append_printf(line, "\033[7m%s\033[0m", highlighted);
        g_free(highlighted);
        g_strfreev(parts);
    } else g_string_append(line, cell->str);
    g_string_free(cell, TRUE);
}

static char *process_cell_text(ProcessColumn column, const Process *process,
                               const MonView *view, const Theme *theme,
                               guint children, long ticks_per_second, long page_size)
{
    guint64 resident = page_size > 0 && process->rss_pages <= G_MAXUINT64 / (guint64)page_size ?
                       process->rss_pages * (guint64)page_size : 0;
    char size[32];
    switch (column) {
    case COLUMN_PID: return g_strdup(process->pid);
    case COLUMN_USER: return g_strdup(process->owner);
    case COLUMN_NAME: return g_strdup(process->name);
    case COLUMN_COMMAND: return g_strdup(process->command);
    case COLUMN_CPU: {
        char *bar_text = mock_bar(theme, process->percent, 10);
        char *text = g_strdup_printf("%s \033[%sm%5.1f%%\033[0m", bar_text, percent_color(theme, process->percent), process->percent);
        g_free(bar_text);
        return text;
    }
    case COLUMN_RAM:
        size_text(size, sizeof(size), resident);
        return view->memory.has_total && view->memory.total ? g_strdup_printf("\033[%sm%s\033[0m", percent_color(theme, 100.0 * resident / view->memory.total), size) : g_strdup(size);
    case COLUMN_THREADS: return process->has_threads ? g_strdup_printf("%" G_GUINT64_FORMAT, process->threads) : g_strdup("-");
    case COLUMN_CHILDREN: return g_strdup_printf("%u", children);
    case COLUMN_PORTS: return g_strdup(process->ports != NULL ? process->ports : "");
    case COLUMN_TIME: {
        guint64 elapsed = process->ticks / (guint64)ticks_per_second;
        return elapsed >= 3600 ? g_strdup_printf("%" G_GUINT64_FORMAT ":%02" G_GUINT64_FORMAT ":%02" G_GUINT64_FORMAT, elapsed / 3600, (elapsed / 60) % 60, elapsed % 60) :
                                 g_strdup_printf("%" G_GUINT64_FORMAT ":%02" G_GUINT64_FORMAT, elapsed / 60, elapsed % 60);
    }
    case COLUMN_CPU_PERCENT: return g_strdup_printf("\033[%sm%.1f\033[0m", percent_color(theme, process->percent), process->percent);
    case COLUMN_RAM_PERCENT:
        return view->memory.has_total && view->memory.total ? g_strdup_printf("\033[%sm%.1f\033[0m", percent_color(theme, 100.0 * resident / view->memory.total), 100.0 * resident / view->memory.total) : g_strdup("-");
    case COLUMN_PRIORITY: return g_strdup_printf("%" G_GINT64_FORMAT, process->priority);
    case COLUMN_NICE: return g_strdup_printf("%" G_GINT64_FORMAT, process->nice);
    case COLUMN_VIRTUAL:
        if (!process->has_virtual) return g_strdup("-");
        compact_size(size, sizeof(size), process->virtual_bytes); return g_strdup(size);
    case COLUMN_RESIDENT: compact_size(size, sizeof(size), resident); return g_strdup(size);
    case COLUMN_SHARED:
        if (!process->has_shared || page_size <= 0 || process->shared_pages > G_MAXUINT64 / (guint64)page_size) return g_strdup("-");
        compact_size(size, sizeof(size), process->shared_pages * (guint64)page_size); return g_strdup(size);
    case COLUMN_STATE:
        return g_strdup_printf("\033[%sm%c\033[0m", process->state == 'R' ? "32" : process->state == 'D' ? "31" : process->state == 'Z' ? "90" : "0", process->state ? process->state : '?');
    }
    return g_strdup("");
}

static char *process_row(const MonView *view, const Theme *theme, guint width,
                         const Process *process, guint children, long ticks_per_second, long page_size)
{
    GString *line = g_string_new(NULL);
    guint count;
    const ProcessColumnSpec *columns = process_columns(view, &count);
    gboolean selected_row = process != NULL && view->selected_pid != NULL &&
        strcmp(process->pid, view->selected_pid) == 0 && process->started == view->selected_started;
    if (selected_row && view->selected_ended) {
        char *text = g_strdup_printf(MON_TEXT_PROCESS_ENDED, process->pid, process->name);
        GString *gray = g_string_new("\033[7;90m");
        append_clipped(gray, text, width);
        g_free(text);
        g_string_free(line, TRUE);
        return g_string_free(gray, FALSE);
    }
    for (guint index = 0; index < count && visible_width(line->str) < width; index++) {
        const ProcessColumnSpec *spec = &columns[index];
        guint remaining = width - visible_width(line->str);
        guint cell_width = spec->width ? MIN(spec->width, remaining) : remaining;
        gboolean selected = selected_row || view->selected_column == (guint)spec->column + 1;
        gboolean marker_in_separator = FALSE;
        char *text;
        if (selected_row && spec->column == COLUMN_PID && strlen(process->pid) < cell_width)
            text = g_strdup_printf("▶%*s", (int)cell_width - 1, process->pid);
        else if (process != NULL) text = process_cell_text(spec->column, process, view, theme, children, ticks_per_second, page_size);
        else if (spec->column == view->sort_column) {
            marker_in_separator = spec->width && visible_width(process_column_name(spec->column)) >= spec->width;
            text = marker_in_separator ? g_strdup(process_column_name(spec->column)) :
                   g_strdup_printf("%s%s", process_column_name(spec->column), view->sort_ascending ? "▲" : "▼");
        }
        else text = g_strdup(process_column_name(spec->column));
        append_process_cell(line, text, cell_width, process != NULL && spec->right, selected,
                            process != NULL && spec->column == COLUMN_COMMAND);
        g_free(text);
        if (visible_width(line->str) < width && index + 1 < count) {
            if (selected_row) g_string_append(line, "\033[7m");
            g_string_append(line, selected_row && spec->column == COLUMN_PID && strlen(process->pid) >= cell_width ? "▶" :
                            marker_in_separator ? (view->sort_ascending ? "▲" : "▼") : " ");
            if (selected_row) g_string_append(line, "\033[0m");
        }
    }
    return g_string_free(line, FALSE);
}

static void close_process_details(MonView *view)
{
    view->expanded = FALSE;
    view->detail_offset = 0;
    view->pending_signal = 0;
    g_clear_pointer(&view->action_message, g_free);
    g_clear_pointer(&view->frozen_processes, g_ptr_array_unref);
}

static void clear_process_selection(MonView *view)
{
    close_process_details(view);
    g_clear_pointer(&view->selected_pid, g_free);
    g_clear_pointer(&view->selected_snapshot, free_process);
    view->selected_ended = FALSE;
}

static GString *detail_line(guint indent, const char *color)
{
    GString *line = g_string_new("┊ ");
    for (guint index = 0; index < indent; index++) g_string_append_c(line, ' ');
    if (color != NULL) g_string_append_printf(line, "\033[%sm", theme_ansi_code(color));
    return line;
}

static void add_wrapped_detail(GPtrArray *details, const char *text, guint width, gboolean indented, const char *color)
{
    guint indent = indented && width >= 7 ? 4 : 0;
    guint prefix = 2 + indent;
    GString *line = detail_line(indent, color);
    guint occupied = prefix;
    const char *position = text;
    width = MAX(width, 3U);
    while (*position) {
        gunichar character = g_utf8_get_char_validated(position, -1);
        const char *next;
        guint cells;
        if (character == ' ' && occupied > prefix) {
            const char *word = position + 1;
            guint word_cells = 0;
            while (*word && *word != ' ') {
                gunichar next_character = g_utf8_get_char_validated(word, -1);
                if (next_character == (gunichar)-1 || next_character == (gunichar)-2) {
                    word_cells++;
                    word++;
                } else {
                    word_cells += g_unichar_iszerowidth(next_character) || g_unichar_combining_class(next_character) ? 0 :
                                  g_unichar_iswide(next_character) ? 2 : 1;
                    word = g_utf8_next_char(word);
                }
            }
            if (word_cells <= width - prefix && occupied + 1 + word_cells > width) {
                if (color != NULL) g_string_append(line, "\033[0m");
                g_ptr_array_add(details, g_string_free(line, FALSE));
                line = detail_line(indent, color);
                occupied = prefix;
                position++;
                continue;
            }
        }
        if (character == (gunichar)-1 || character == (gunichar)-2) {
            character = '?';
            next = position + 1;
        } else next = g_utf8_next_char(position);
        if (g_unichar_iscntrl(character)) character = ' ';
        cells = g_unichar_iszerowidth(character) || g_unichar_combining_class(character) ? 0 :
                g_unichar_iswide(character) ? 2 : 1;
        if (occupied + cells > width && occupied > prefix) {
            if (color != NULL) g_string_append(line, "\033[0m");
            g_ptr_array_add(details, g_string_free(line, FALSE));
            line = detail_line(indent, color);
            occupied = prefix;
        }
        g_string_append_unichar(line, character);
        occupied += cells;
        position = next;
    }
    if (color != NULL) g_string_append(line, "\033[0m");
    g_ptr_array_add(details, g_string_free(line, FALSE));
}

static void add_command_rows(GPtrArray *details, const Process *process, const Theme *theme, guint width)
{
    g_auto(GStrv) args = NULL;
    if (!process->command_quoted || !g_shell_parse_argv(process->command_quoted, NULL, &args, NULL)) {
        args = g_new0(char *, 2);
        args[0] = g_strdup(process->command);
    }
    const char *bg = theme_ansi_code(theme->mon_command_background);
    g_autofree char *background = g_str_has_prefix(bg, "38;") ? g_strdup_printf("48%s", bg + 2) :
        g_strdup_printf("%d", atoi(bg) == 0 ? 49 : atoi(bg) + 10);
    guint indent = width >= 8 ? 4 : 0;
    guint capacity = MAX(width, 4U) - 2 - indent, occupied = 0;
    GString *line = detail_line(indent, NULL);
    const char *last_color = NULL;
    for (guint index = 0; args[index]; index++) {
        g_autofree char *arg = g_utf8_make_valid(*args[index] ? args[index] : "''", -1);
        for (char *pos = arg; *pos; pos = g_utf8_next_char(pos))
            if (g_unichar_iscntrl(g_utf8_get_char(pos))) memset(pos, ' ', g_utf8_next_char(pos) - pos);
        gboolean option = index && arg[0] == '-' && arg[1];
        const char *equals = option ? strchr(arg, '=') : NULL;
        gboolean separate = index == 1 || (occupied && occupied + 1 + visible_width(arg) > capacity);
        for (const char *pos = arg; *pos; pos = g_utf8_next_char(pos)) {
            gunichar character = g_utf8_get_char(pos);
            guint cells = g_unichar_iszerowidth(character) ? 0 : g_unichar_iswide(character) ? 2 : 1;
            if (occupied && (separate || occupied + cells > capacity)) {
                g_string_append(line, "\033[0m");
                g_ptr_array_add(details, g_string_free(line, FALSE));
                line = detail_line(indent, NULL);
                occupied = 0;
                last_color = NULL;
            }
            separate = FALSE;
            if (!last_color) g_string_append_printf(line, "\033[%sm", background);
            if (occupied && pos == arg) { g_string_append_c(line, ' '); occupied++; }
            const char *color = !index ? theme->mon_command_exe_color :
                option && (!equals || pos < equals) ? theme->mon_command_option_color : theme->mon_command_value_color;
            if (color != last_color) g_string_append_printf(line, "\033[%sm", theme_ansi_code(color));
            last_color = color;
            g_string_append_unichar(line, character);
            occupied += cells;
        }
    }
    g_string_append(line, "\033[0m");
    g_ptr_array_add(details, g_string_free(line, FALSE));
}

static GPtrArray *process_details(const MonView *view, const Process *process, const Theme *theme, guint width)
{
    GPtrArray *details = g_ptr_array_new_with_free_func(g_free);
    char *cwd_path = g_build_filename(MON_PROC_ROOT, process->pid, "cwd", NULL);
    char *exe_path = g_build_filename(MON_PROC_ROOT, process->pid, "exe", NULL);
    char *cwd = view->selected_ended ? NULL : g_file_read_link(cwd_path, NULL);
    char *exe = view->selected_ended ? NULL : g_file_read_link(exe_path, NULL);
    char *uptime_path = g_build_filename(MON_PROC_ROOT, "uptime", NULL);
    char *uptime_text = read_text(uptime_path);
    long ticks_per_second = sysconf(_SC_CLK_TCK);
    double uptime = uptime_text != NULL ? g_ascii_strtod(uptime_text, NULL) : -1;
    char started[64] = MON_TEXT_UNAVAILABLE;
    g_autofree char *ident = g_strdup_printf("PROCESS DETAILS · PID %s", process->pid);
    add_wrapped_detail(details, ident, width, TRUE, NULL);
    add_wrapped_detail(details, "COMMAND", width, TRUE, NULL);
    add_command_rows(details, process, theme, width);
    if (ticks_per_second > 0 && uptime >= 0 && isfinite(uptime)) {
        double age = uptime - (double)process->started / ticks_per_second;
        if (age >= 0 && age < (double)G_MAXINT64) {
            time_t start_time = time(NULL) - (time_t)age;
            struct tm local;
            char clock[32];
            if (localtime_r(&start_time, &local) != NULL && strftime(clock, sizeof(clock), "%H:%M", &local))
                snprintf(started, sizeof(started), "%s (%" G_GUINT64_FORMAT "h %02" G_GUINT64_FORMAT "m)",
                         clock, (guint64)age / 3600, ((guint64)age / 60) % 60);
        }
    }
    add_wrapped_detail(details, "PROCESS METADATA", width, FALSE, NULL);
    const char *labels[] = {"CWD", "EXE", "STARTED", "OPEN","COPY", "PROCESS"};
    const char *values[] = {cwd, exe, started, MON_TEXT_ACTION_OPEN, MON_TEXT_ACTION_COPY, MON_TEXT_ACTION_CONTROL};
    for (guint field = 0; field < G_N_ELEMENTS(labels); field++) {
        g_autofree char *metadata = g_strdup_printf("%-7s  %s", labels[field], values[field] ? values[field] : MON_TEXT_UNAVAILABLE);
        add_wrapped_detail(details, metadata, width, TRUE, theme->mon_metadata_color);
    }
    if (view->detailed) {
        add_wrapped_detail(details, process->ports_denied ? "ports ?" : "ports", width, TRUE, theme->mon_metadata_color);
        if (process->ports_detail != NULL && process->ports_detail[0] != '\0') {
            char **entries = g_strsplit(process->ports_detail, " · ", -1);
            for (guint index = 0; entries[index] != NULL; index++) {
                char *entry = g_strconcat("  ", entries[index], NULL);
                add_wrapped_detail(details, entry, width, TRUE, theme->mon_metadata_color);
                g_free(entry);
            }
            g_strfreev(entries);
        }
    }
    g_free(cwd); g_free(exe); g_free(cwd_path); g_free(exe_path);
    g_free(uptime_path); g_free(uptime_text);
    return details;
}

static void add_mock_processes(GPtrArray *lines, MonView *view, const Theme *theme, guint width, guint maximum)
{
    GPtrArray *ranked = g_ptr_array_new_with_free_func(free_process);
    GHashTable *children = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GHashTableIter iterator;
    gpointer value;
    long ticks_per_second = sysconf(_SC_CLK_TCK), page_size = sysconf(_SC_PAGESIZE);
    double seconds = (view->sample_time - view->before_time) / 1000000.0;
    g_clear_pointer(&view->ranked_processes, g_ptr_array_unref);
    g_clear_pointer(&view->process_row_indices, g_array_unref);
    view->process_row_indices = g_array_new(FALSE, FALSE, sizeof(guint));
    view->process_visible_rows = maximum;
    view->process_max_offset = 0;
    if (view->before_processes == NULL || view->processes == NULL) { view->process_offset = 0; goto done; }
    g_hash_table_iter_init(&iterator, view->processes);
    while (g_hash_table_iter_next(&iterator, NULL, &value)) {
        Process *process = value;
        Process *before = g_hash_table_lookup(view->before_processes, process->pid);
        char *parent = g_strdup_printf("%" G_GUINT64_FORMAT, process->parent);
        guint count = GPOINTER_TO_UINT(g_hash_table_lookup(children, parent));
        g_hash_table_replace(children, parent, GUINT_TO_POINTER(count + 1));
        if ((!view->show_kernel && (process->flags & 0x00200000U)) || before == NULL ||
            before->started != process->started || process->ticks < before->ticks || ticks_per_second <= 0 || seconds <= 0) continue;
        process->percent = 100.0 * (process->ticks - before->ticks) / ticks_per_second / seconds;
        g_ptr_array_add(ranked, copy_process(process));
    }
    finish_port_scan(view, FALSE);
    if (view->detailed && view->sort_column == COLUMN_PORTS) {
        start_port_scan(view);
        if (view->port_sort_ready)
            for (guint index = 0; index < ranked->len; index++)
                populate_process_ports(view, g_ptr_array_index(ranked, index));
    }
    {
        ProcessSort sort = {view, children};
        ProcessColumn requested = view->sort_column;
        gboolean ascending = view->sort_ascending;
        if (requested == COLUMN_PORTS && !view->port_sort_ready) {
            view->sort_column = view->port_previous_sort;
            view->sort_ascending = view->port_previous_ascending;
        }
        g_ptr_array_sort_with_data(ranked, compare_process_column, &sort);
        view->sort_column = requested;
        view->sort_ascending = ascending;
    }
    if (view->selected_pid != NULL && view->selected_snapshot != NULL) {
        Process *current = g_hash_table_lookup(view->processes, view->selected_pid);
        gboolean present = FALSE;
        view->selected_ended = current == NULL || current->started != view->selected_started ||
                       current->state == 'Z' || current->state == 'X';
        if (!view->selected_ended) {
            Process *snapshot = copy_process(current);
            g_clear_pointer(&view->selected_snapshot, free_process);
            view->selected_snapshot = snapshot;
            for (guint index = 0; index < ranked->len; index++) {
                Process *entry = g_ptr_array_index(ranked, index);
                if (strcmp(entry->pid, current->pid) == 0 && entry->started == current->started) present = TRUE;
            }
            if (!present) g_ptr_array_insert(ranked, MIN(view->selected_index, ranked->len), copy_process(current));
        } else {
            for (guint index = 0; index < ranked->len; index++) {
                Process *entry = g_ptr_array_index(ranked, index);
                if (strcmp(entry->pid, view->selected_pid) == 0 && entry->started == view->selected_started) {
                    g_ptr_array_remove_index(ranked, index);
                    break;
                }
            }
            g_ptr_array_insert(ranked, MIN(view->selected_index, ranked->len), copy_process(view->selected_snapshot));
        }
    }
    if (view->expanded && view->frozen_processes != NULL) {
        GPtrArray *ordered = g_ptr_array_new_with_free_func(free_process);
        GHashTable *eligible = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
        GHashTable *added = g_hash_table_new(g_direct_hash, g_direct_equal);
        for (guint index = 0; index < ranked->len; index++) {
            Process *current = g_ptr_array_index(ranked, index);
            g_hash_table_insert(eligible, g_strdup_printf("%s/%" G_GUINT64_FORMAT, current->pid, current->started), current);
        }
        for (guint frozen = 0; frozen < view->frozen_processes->len; frozen++) {
            Process *previous = g_ptr_array_index(view->frozen_processes, frozen);
            char *key = g_strdup_printf("%s/%" G_GUINT64_FORMAT, previous->pid, previous->started);
            Process *current = g_hash_table_lookup(eligible, key);
            g_free(key);
            if (current != NULL && !g_hash_table_contains(added, current)) {
                g_ptr_array_add(ordered, current);
                g_hash_table_add(added, current);
            }
        }
        for (guint index = 0; index < ranked->len; index++) {
            gpointer current = g_ptr_array_index(ranked, index);
            if (!g_hash_table_contains(added, current)) g_ptr_array_add(ordered, current);
        }
        g_hash_table_unref(eligible);
        g_hash_table_unref(added);
        g_ptr_array_set_free_func(ranked, NULL);
        g_ptr_array_unref(ranked);
        ranked = ordered;
    }
    {
        guint total = MIN(ranked->len, view->limit);
        guint selected_index = total;
        if (view->selected_pid != NULL) {
            for (guint index = 0; index < total; index++) {
                Process *process = g_ptr_array_index(ranked, index);
                if (strcmp(process->pid, view->selected_pid) == 0 && process->started == view->selected_started) {
                    selected_index = index;
                    break;
                }
            }
            if (selected_index == total && total > 0) {
                for (guint index = total; index < ranked->len; index++) {
                    Process *process = g_ptr_array_index(ranked, index);
                    if (strcmp(process->pid, view->selected_pid) == 0 && process->started == view->selected_started) {
                        g_ptr_array_steal_index(ranked, index);
                        g_ptr_array_insert(ranked, total - 1, process);
                        selected_index = total - 1;
                        break;
                    }
                }
            }
            if (selected_index < total) view->selected_index = selected_index;
        }
        view->process_max_offset = view->expanded && total > 0 ? total - 1 : total > maximum ? total - maximum : 0;
        view->process_offset = MIN(view->process_offset, view->process_max_offset);
        if (selected_index < total && maximum > 0) {
            if (selected_index < view->process_offset) view->process_offset = selected_index;
            else if (selected_index - view->process_offset >= maximum)
                view->process_offset = selected_index - maximum + 1;
        }
        g_ptr_array_set_size(ranked, total);
    }
    g_ptr_array_add(lines, process_row(view, theme, width, NULL, 0, ticks_per_second, page_size));
    for (guint index = view->process_offset; index < ranked->len && index < view->limit && view->process_row_indices->len < maximum; index++) {
        Process *process = g_ptr_array_index(ranked, index);
        guint children_count = GPOINTER_TO_UINT(g_hash_table_lookup(children, process->pid));
        if (view->detailed && process->ports == NULL) populate_process_ports(view, process);
        g_ptr_array_add(lines, process_row(view, theme, width, process, children_count, ticks_per_second, page_size));
        g_array_append_val(view->process_row_indices, index);
        if (view->expanded && view->selected_pid != NULL && process->started == view->selected_started &&
            strcmp(process->pid, view->selected_pid) == 0) {
            GPtrArray *details = process_details(view, process, theme, width);
            view->detail_offset = MIN(view->detail_offset, details->len ? details->len - 1 : 0);
            for (guint detail = view->detail_offset; detail < details->len && view->process_row_indices->len < maximum; detail++) {
                guint no_process = G_MAXUINT;
                g_ptr_array_add(lines, g_strdup(g_ptr_array_index(details, detail)));
                g_array_append_val(view->process_row_indices, no_process);
            }
            g_ptr_array_unref(details);
        }
    }
done:
    g_hash_table_unref(children);
    view->ranked_processes = ranked;
}

static void add_gpu_lines(GPtrArray *lines, MonView *view, const Theme *theme, gboolean memory_only)
{
    guint index;
    if (!memory_only && view->gpus != NULL && view->gpus->len == 0)
        add_line(lines, "%-9s %s", "GPU", MON_TEXT_NOT_DETECTED);
    for (index = 0; view->gpus != NULL && index < view->gpus->len; index++) {
        MonGpu *gpu = g_ptr_array_index(view->gpus, index);
        if (!memory_only) {
            GString *detail = g_string_new(gpu->name);
            if (gpu->driver != NULL) g_string_append_printf(detail, "  %s", gpu->driver);
            if (gpu->has_busy) {
                char *bar_text = display_bar(theme, gpu->busy, FALSE);
                g_string_append_printf(detail, "  %s", bar_text);
                g_free(bar_text);
            }
            if (gpu->has_current) g_string_append_printf(detail, "  %5" G_GUINT64_FORMAT, gpu->current);
            if (gpu->has_maximum) g_string_append_printf(detail, gpu->has_current ? " / %5" G_GUINT64_FORMAT : "  max %5" G_GUINT64_FORMAT, gpu->maximum);
            if (gpu->has_current || gpu->has_maximum) g_string_append(detail, " MHz");
            if (gpu->clock > 0) g_string_append_printf(detail, "  %5.0f MHz", gpu->clock);
            if (gpu->has_temperature) g_string_append_printf(detail, "  \033[%sm%3.0f °C\033[0m", temperature_color(theme, gpu->temperature / 1000.0), gpu->temperature / 1000.0);
            add_line(lines, "%-9s %s", "GPU", detail->str);
            g_string_free(detail, TRUE);
        }
        if (gpu->has_vram) {
            char *label_text = g_strdup_printf("VRAM %s", gpu->name);
            add_usage(lines, theme, label_text, gpu->used, gpu->total);
            g_free(label_text);
        }
    }
}

static char *box_border(guint width, const char *title, gboolean bottom)
{
    GString *line = g_string_new(bottom ? "╰" : "╭");
    if (title != NULL && *title) {
        g_string_append(line, "─ ");
        g_string_append(line, title);
        g_string_append_c(line, ' ');
    }
    while (visible_width(line->str) < width - 1) g_string_append(line, "─");
    g_string_append(line, bottom ? "╯" : "╮");
    return g_string_free(line, FALSE);
}

static char *box_content(guint width, const char *content)
{
    GString *line = g_string_new("│ ");
    append_clipped(line, content, width - 4);
    g_string_append(line, " │");
    return g_string_free(line, FALSE);
}

static void add_box(GPtrArray *rows, guint width, const char *title, GPtrArray *content, guint height)
{
    if (height < 2) return;
    g_ptr_array_add(rows, box_border(width, title, FALSE));
    for (guint index = 0; index < height - 2; index++)
        g_ptr_array_add(rows, box_content(width, index < content->len ? g_ptr_array_index(content, index) : ""));
    g_ptr_array_add(rows, box_border(width, NULL, TRUE));
}

static void add_mock_usage(GPtrArray *lines, const Theme *theme, const char *label_text, guint64 used, guint64 total)
{
    char first[32], second[32];
    char *bar_text;
    if (!total || used > total) return;
    size_text(first, sizeof(first), used);
    size_text(second, sizeof(second), total);
    bar_text = mock_bar(theme, 100.0 * used / total, 20);
    add_line(lines, "%-7s%s \033[%sm%3.0f%%\033[0m  %s / %s", label_text, bar_text, percent_color(theme, 100.0 * used / total), 100.0 * used / total, first, second);
    g_free(bar_text);
}

static void color_mock_labels(GPtrArray *lines, const Theme *theme)
{
    static const char *labels[] = {MON_TEXT_USAGE_LABEL, MON_TEXT_LOAD_LABEL, MON_TEXT_FREQUENCY_LABEL, MON_TEXT_HISTORY_LABEL, "P", "E", MON_TEXT_CORES_LABEL, "RAM", MON_TEXT_SWAP_LABEL, MON_TEXT_CACHE_LABEL, MON_TEXT_DEVICE_LABEL, "VRAM", MON_TEXT_TEMPERATURE_LABEL, MON_TEXT_POWER_LABEL};
    for (guint index = 0; index < lines->len; index++) {
        char *line = g_ptr_array_index(lines, index);
        for (guint label_index = 0; label_index < G_N_ELEMENTS(labels); label_index++) {
            size_t length = strlen(labels[label_index]);
            if (strlen(line) >= 7 && g_str_has_prefix(line, labels[label_index]) && line[length] == ' ') {
                g_ptr_array_index(lines, index) = g_strdup_printf("\033[%sm%.7s\033[0m%s", theme_ansi_code(theme->mon_label_color), line, line + 7);
                g_free(line);
                break;
            }
        }
    }
}

static GPtrArray *mock_cpu_lines(MonView *view, const Theme *theme, guint width)
{
    GPtrArray *lines = g_ptr_array_new_with_free_func(g_free);
    GString *model = g_string_new(NULL);
    GString *details = g_string_new(NULL);
    double percent;
    if (view->performance_cores || view->efficiency_cores)
        g_string_append_printf(details, " · %uP + %uE", view->performance_cores, view->efficiency_cores);
    else if (view->physical_cores) g_string_append_printf(details, " · %u cores", view->physical_cores);
    if (view->cpu != NULL) {
        guint threads = g_hash_table_size(view->cpu);
        if (g_hash_table_contains(view->cpu, "cpu") && threads) threads--;
        g_string_append_printf(details, " · %u threads", threads);
    }
    if (view->has_temperature) g_string_append_printf(details, " · \033[%sm%.0f °C\033[0m", temperature_color(theme, view->temperature), view->temperature);
    {
        guint content_width = width > 4 ? width - 4 : 0;
        guint details_width = visible_width(details->str);
        const char *name = view->model != NULL ? view->model : "CPU";
        if (visible_width(name) + details_width <= content_width) g_string_append(model, name);
        else append_command(model, name, content_width > details_width ? content_width - details_width : 0);
        g_string_append(model, details->str);
    }
    g_string_free(details, TRUE);
    g_ptr_array_add(lines, g_string_free(model, FALSE));
    if (view->before_cpu != NULL && cpu_percent(view->before_cpu, view->cpu, "cpu", &percent)) {
        char *bar_text = mock_bar(theme, percent, 20);
        add_line(lines, "%-7s%s \033[%sm%5.1f%%\033[0m", MON_TEXT_USAGE_LABEL, bar_text, percent_color(theme, percent), percent);
        g_free(bar_text);
    }
    if (view->load != NULL) add_line(lines, "%-7s%s", MON_TEXT_LOAD_LABEL, view->load);
    if (view->frequency_average > 0) {
        GString *frequency = g_string_new(NULL);
        g_string_append_printf(frequency, "%-7s%.2f GHz avg", MON_TEXT_FREQUENCY_LABEL, view->frequency_average);
        if (view->frequency_peak > 0) g_string_append_printf(frequency, " · %.2f peak", view->frequency_peak);
        if (view->frequency_maximum > 0) g_string_append_printf(frequency, " · %.2f max", view->frequency_maximum);
        g_ptr_array_add(lines, g_string_free(frequency, FALSE));
    }
    {
        static const char *levels[] = {"▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
        GString *history = g_string_new(MON_TEXT_HISTORY_LABEL "   ");
        guint count = MIN(view->history_count, width > 11 ? width - 11 : 0);
        for (guint index = view->history_count - count; index < view->history_count; index++) {
            double value = view->history[(view->history_start + index) % G_N_ELEMENTS(view->history)];
            g_string_append_printf(history, "\033[%sm%s\033[0m", percent_color(theme, value), levels[MIN(7U, (guint)(CLAMP(value, 0.0, 100.0) * 8 / 100))]);
        }
        g_ptr_array_add(lines, g_string_free(history, FALSE));
    }
    if (view->cpu != NULL && view->before_cpu != NULL) {
        GPtrArray *cpus = g_ptr_array_new();
        GHashTableIter iterator;
        gpointer key;
        guint per_row = MAX(1U, width > 11 ? (width - 11) / 12 : 1U);
        g_hash_table_iter_init(&iterator, view->cpu);
        while (g_hash_table_iter_next(&iterator, &key, NULL))
            if (numbered_name(key, "cpu")) g_ptr_array_add(cpus, key);
        g_ptr_array_sort(cpus, compare_names);
        for (int group = 0; group < 3; group++) {
            GString *line = NULL;
            guint count = 0;
            for (guint index = 0; index < cpus->len; index++) {
                const char *name = g_ptr_array_index(cpus, index);
                int current = g_hash_table_contains(view->performance_cpus, name) ? 0 :
                              g_hash_table_contains(view->efficiency_cpus, name) ? 1 : 2;
                if (current != group || !cpu_percent(view->before_cpu, view->cpu, name, &percent)) continue;
                if (line == NULL || count == per_row) {
                    if (line != NULL) g_ptr_array_add(lines, g_string_free(line, FALSE));
                    line = g_string_new(NULL);
                    g_string_append_printf(line, "%-7s", count ? "" : group == 0 ? "P" : group == 1 ? "E" : MON_TEXT_CORES_LABEL);
                    count = 0;
                }
                char *bar_text = mock_bar(theme, percent, 4);
                g_string_append_printf(line, "%2s %s\033[%sm%3.0f%%\033[0m ", name + 3, bar_text, percent_color(theme, percent), percent);
                g_free(bar_text);
                count++;
            }
            if (line != NULL) g_ptr_array_add(lines, g_string_free(line, FALSE));
        }
        g_ptr_array_free(cpus, TRUE);
    }
    color_mock_labels(lines, theme);
    return lines;
}

static GPtrArray *mock_memory_lines(MonView *view, const Theme *theme)
{
    GPtrArray *lines = g_ptr_array_new_with_free_func(g_free);
    Memory *memory = &view->memory;
    if (memory->has_total && memory->has_available && memory->available <= memory->total)
        add_mock_usage(lines, theme, "RAM", memory->total - memory->available, memory->total);
    if (memory->has_swap_total && memory->swap_total == 0) add_line(lines, "%-7s%s", MON_TEXT_SWAP_LABEL, MON_TEXT_NONE);
    else if (memory->has_swap_total && memory->has_swap_free && memory->swap_free <= memory->swap_total)
        add_mock_usage(lines, theme, MON_TEXT_SWAP_LABEL, memory->swap_total - memory->swap_free, memory->swap_total);
    if (memory->has_cached && memory->has_buffers && memory->cached <= G_MAXUINT64 - memory->buffers) {
        char cache[32];
        size_text(cache, sizeof(cache), memory->cached + memory->buffers);
        add_line(lines, "%-7s%s", MON_TEXT_CACHE_LABEL, cache);
    }
    color_mock_labels(lines, theme);
    return lines;
}

static GPtrArray *mock_gpu_lines(MonView *view, const Theme *theme)
{
    GPtrArray *lines = g_ptr_array_new_with_free_func(g_free);
    if (view->gpus == NULL || view->gpus->len == 0) add_line(lines, "%-7s%s", MON_TEXT_DEVICE_LABEL, MON_TEXT_NOT_DETECTED);
    for (guint index = 0; view->gpus != NULL && index < view->gpus->len; index++) {
        MonGpu *gpu = g_ptr_array_index(view->gpus, index);
        add_line(lines, "%-7s%s%s%s", MON_TEXT_DEVICE_LABEL, gpu->name, gpu->driver ? " · " : "", gpu->driver ? gpu->driver : "");
        if (gpu->has_busy) {
            char *bar_text = mock_bar(theme, gpu->busy, 20);
            add_line(lines, "%-7s%s \033[%sm%3" G_GUINT64_FORMAT "%%\033[0m", MON_TEXT_USAGE_LABEL, bar_text, percent_color(theme, gpu->busy), gpu->busy);
            g_free(bar_text);
        }
        if (gpu->has_vram) add_mock_usage(lines, theme, "VRAM", gpu->used, gpu->total);
        if (gpu->has_current && gpu->has_maximum && gpu->maximum > 0) {
            double percent = 100.0 * gpu->current / gpu->maximum;
            char *bar_text = mock_bar(theme, percent, 20);
            add_line(lines, "%-7s%s \033[%sm%3.0f%%\033[0m  %" G_GUINT64_FORMAT " / %" G_GUINT64_FORMAT " MHz", MON_TEXT_FREQUENCY_LABEL, bar_text, percent_color(theme, percent), percent, gpu->current, gpu->maximum);
            g_free(bar_text);
        } else if (gpu->has_current) add_line(lines, "%-7s%" G_GUINT64_FORMAT " MHz", MON_TEXT_FREQUENCY_LABEL, gpu->current);
        else if (gpu->clock > 0) add_line(lines, "%-7s%.0f MHz", MON_TEXT_FREQUENCY_LABEL, gpu->clock);
        if (gpu->has_temperature) add_line(lines, "%-7s\033[%sm%.0f °C\033[0m", MON_TEXT_TEMPERATURE_LABEL, temperature_color(theme, gpu->temperature / 1000.0), gpu->temperature / 1000.0);
        else if (gpu->has_power) add_line(lines, "%-7s%.1f W", MON_TEXT_POWER_LABEL, gpu->power / 1000000.0);
    }
    color_mock_labels(lines, theme);
    return lines;
}

static void append_header_part(GString *header, const char *part, guint budget)
{
    if (visible_width(header->str) + visible_width(part) <= budget) g_string_append(header, part);
}

static char *process_status_line(const MonView *view)
{
    if (view->action_message != NULL) {
        return g_strdup_printf(view->pending_signal ? "\033[1;30;103m %s \033[0m" : "\033[1;37m %s \033[0m",
                               view->action_message);
    }
    if (view->expanded)
        return g_strdup(MON_TEXT_EXPANDED_HELP);
    return g_strdup(MON_TEXT_SELECT_HELP);
}

static char *render_wide_frame(MonView *view, const Theme *theme, guint columns, guint height)
{
    GPtrArray *rows = g_ptr_array_new_with_free_func(g_free);
    GPtrArray *cpu, *memory, *gpu;
    GString *header = g_string_new("NIEVES MON");
    GString *frame = g_string_new("\033[H");
    const char *username = g_get_user_name();
    char clock_text[16] = "--:--:--";
    time_t now = time(NULL);
    struct tm local;
    guint left_width = (columns - 1) / 2, right_width = columns - left_width - 1;
    const char *footer = MON_TEXT_FOOTER;
    GPtrArray *battery_parts = g_ptr_array_new_with_free_func(g_free);
    char *suffix;
    guint header_budget, metadata_budget;
    if (localtime_r(&now, &local) != NULL) strftime(clock_text, sizeof(clock_text), "%H:%M:%S", &local);
    suffix = g_strdup_printf(" · %s · %.1fs%s", clock_text, view->interval, view->paused ? " · PAUSED" : "");
    header_budget = columns > visible_width(suffix) ? columns - visible_width(suffix) : 0;
    for (guint index = 0; view->batteries != NULL && index < view->batteries->len; index++) {
        Battery *battery = g_ptr_array_index(view->batteries, index);
        const char *state = g_strcmp0(battery->status, "Charging") == 0 ? "▲" : g_strcmp0(battery->status, "Discharging") == 0 ? "▼" : g_strcmp0(battery->status, "Full") == 0 ? "=" : "";
        GString *part = g_string_new(NULL);
        g_string_append_printf(part, " · %s", view->batteries->len > 1 ? battery->name : "bat");
        if (battery->has_capacity) g_string_append_printf(part, " %" G_GUINT64_FORMAT "%%", battery->capacity);
        if (*state) g_string_append_printf(part, " %s", state);
        if (battery->has_power && strcmp(state, "=") != 0) g_string_append_printf(part, " %.1f W", battery->power);
        g_ptr_array_add(battery_parts, g_string_free(part, FALSE));
    }
    metadata_budget = header_budget;
    if (battery_parts->len && visible_width(g_ptr_array_index(battery_parts, 0)) < metadata_budget)
        metadata_budget -= visible_width(g_ptr_array_index(battery_parts, 0));
    g_string_append(header, " · ");
    if (visible_width(username) > 20) append_command(header, username, visible_width(header->str) + 20);
    else g_string_append(header, username);
    if (view->uptime) {
        char *part = g_strdup_printf(" · uptime %s", view->uptime);
        append_header_part(header, part, metadata_budget); g_free(part);
    }
    if (view->has_process_count) {
        char *part = g_strdup_printf(" · %" G_GUINT64_FORMAT " processes", view->process_count);
        append_header_part(header, part, metadata_budget); g_free(part);
    }
    if (view->has_thread_count) {
        char *part = g_strdup_printf(" · %" G_GUINT64_FORMAT " threads", view->thread_count);
        append_header_part(header, part, metadata_budget); g_free(part);
    }
    for (guint index = 0; index < battery_parts->len; index++)
        append_header_part(header, g_ptr_array_index(battery_parts, index), header_budget);
    {
        GString *line = g_string_new(NULL);
        append_clipped(line, header->str, header_budget);
        g_string_append(line, suffix);
        g_ptr_array_add(rows, g_string_free(line, FALSE));
        g_free(suffix);
        g_string_free(header, TRUE);
    }
    g_ptr_array_free(battery_parts, TRUE);
    cpu = mock_cpu_lines(view, theme, view->panel == PANEL_ALL ? left_width : columns);
    memory = mock_memory_lines(view, theme);
    gpu = mock_gpu_lines(view, theme);
    if (view->panel == PANEL_ALL && height >= 12) {
        GPtrArray *left = g_ptr_array_new_with_free_func(g_free);
        GPtrArray *right = g_ptr_array_new_with_free_func(g_free);
        guint upper_height = MIN(height - 5, MAX(10U, MIN(14U, MAX(cpu->len + 2, memory->len + gpu->len + 4))));
        guint memory_height = MIN(upper_height - 2, MAX(3U, memory->len + 2));
        add_box(left, left_width, "CPU", cpu, upper_height);
        add_box(right, right_width, MON_TEXT_MEMORY_TITLE, memory, memory_height);
        add_box(right, right_width, "GPU", gpu, upper_height - memory_height);
        for (guint index = 0; index < upper_height; index++)
            add_line(rows, "%s %s", (char *)g_ptr_array_index(left, index), (char *)g_ptr_array_index(right, index));
        g_ptr_array_free(left, TRUE); g_ptr_array_free(right, TRUE);
    } else if (view->panel == PANEL_CPU || view->panel == PANEL_MEMORY || view->panel == PANEL_GPU) {
        GPtrArray *selected = view->panel == PANEL_CPU ? cpu : view->panel == PANEL_MEMORY ? memory : gpu;
        const char *title = view->panel == PANEL_CPU ? "CPU" : view->panel == PANEL_MEMORY ? MON_TEXT_MEMORY_TITLE : "GPU";
        if (view->panel == PANEL_MEMORY)
            for (guint index = 0; view->gpus != NULL && index < view->gpus->len; index++) {
                MonGpu *card = g_ptr_array_index(view->gpus, index);
                if (card->has_vram) add_mock_usage(memory, theme, "VRAM", card->used, card->total);
            }
        if (height > 2) add_box(rows, columns, title, selected, height - 2);
    }
    if ((view->panel == PANEL_ALL || view->panel == PANEL_PROCESSES) && rows->len + 2 < height) {
        GPtrArray *processes = g_ptr_array_new_with_free_func(g_free);
        char *title = g_strdup_printf(MON_TEXT_PROCESS_TITLE "%s", view->detailed ? " · detail" : "", process_column_name(view->sort_column), view->sort_ascending ? "▲" : "▼", view->show_kernel ? "shown" : "hidden", view->sort_column == COLUMN_PORTS && !view->port_sort_ready ? " · sorting..." : "");
        guint available = height - rows->len - 3;
        g_ptr_array_add(rows, box_border(columns, title, FALSE));
        add_mock_processes(processes, view, theme, columns - 4, available > 1 ? available - 1 : 0);
        if (processes->len > 0 && rows->len + 2 < height) {
            view->process_header_row = rows->len + 1;
            view->process_header_x = 3;
            view->process_header_width = columns - 4;
        }
        for (guint index = 0; index < processes->len && rows->len + 1 < height; index++)
            g_ptr_array_add(rows, box_content(columns, g_ptr_array_index(processes, index)));
        g_free(title);
        g_ptr_array_free(processes, TRUE);
    }
    while (rows->len + 2 < height) g_ptr_array_add(rows, box_content(columns, ""));
    if (rows->len + 1 < height) {
        char *status = process_status_line(view);
        g_ptr_array_add(rows, box_content(columns, status));
        g_free(status);
    }
    if (height > 1) g_ptr_array_add(rows, box_border(columns, footer, TRUE));
    for (guint index = 0; index < height; index++) {
        append_clipped(frame, index < rows->len ? g_ptr_array_index(rows, index) : "", columns);
        g_string_append(frame, "\033[K");
        if (index + 1 < height) g_string_append(frame, "\r\n");
    }
    g_ptr_array_free(cpu, TRUE); g_ptr_array_free(memory, TRUE); g_ptr_array_free(gpu, TRUE); g_ptr_array_free(rows, TRUE);
    return g_string_free(frame, FALSE);
}

static void move_process_selection(MonView *view, int direction, gboolean wrap)
{
    guint count, current = 0;
    const ProcessColumnSpec *columns = process_columns(view, &count);
    ProcessColumn selected = view->selected_column ? (ProcessColumn)(view->selected_column - 1) : view->sort_column;
    for (guint index = 0; index < count; index++)
        if (columns[index].column == selected) { current = index; break; }
    if (view->selected_column) {
        if (direction > 0 && current + 1 < count) current++;
        else if (direction < 0 && current > 0) current--;
        else if (wrap) current = direction > 0 ? 0 : count - 1;
    }
    view->selected_column = (guint)columns[current].column + 1;
}

static void apply_process_sort(MonView *view, ProcessColumn column)
{
    view->process_offset = 0;
    if (column == COLUMN_PORTS && view->sort_column != COLUMN_PORTS) {
        view->port_previous_sort = view->sort_column;
        view->port_previous_ascending = view->sort_ascending;
        view->port_sort_ready = FALSE;
    } else if (column != COLUMN_PORTS && view->sort_column == COLUMN_PORTS) {
        view->port_sort_ready = FALSE;
        if (view->port_scan != NULL) g_atomic_int_set(&view->port_scan->cancelled, TRUE);
    }
    if (view->sort_column == column) view->sort_ascending = !view->sort_ascending;
    else {
        view->sort_column = column;
        view->sort_ascending = column == COLUMN_PID || column == COLUMN_USER || column == COLUMN_NAME ||
                               column == COLUMN_COMMAND || column == COLUMN_STATE || column == COLUMN_PORTS;
    }
}

static void toggle_process_detail(MonView *view)
{
    ProcessColumn selected = view->selected_column ? (ProcessColumn)(view->selected_column - 1) : COLUMN_CPU;
    view->detailed = !view->detailed;
    if (view->detailed) {
        if (view->sort_column == COLUMN_CPU) view->sort_column = COLUMN_CPU_PERCENT;
        else if (view->sort_column == COLUMN_RAM) view->sort_column = COLUMN_RAM_PERCENT;
        if (selected == COLUMN_CPU) selected = COLUMN_CPU_PERCENT;
        else if (selected == COLUMN_RAM) selected = COLUMN_RAM_PERCENT;
    } else {
        if (view->sort_column == COLUMN_PORTS) {
            view->port_sort_ready = FALSE;
            if (view->port_scan != NULL) g_atomic_int_set(&view->port_scan->cancelled, TRUE);
        }
        if (view->sort_column == COLUMN_CPU_PERCENT) view->sort_column = COLUMN_CPU;
        else if (view->sort_column == COLUMN_RAM_PERCENT || view->sort_column == COLUMN_RESIDENT) view->sort_column = COLUMN_RAM;
        else if (view->sort_column >= COLUMN_TIME) { view->sort_column = COLUMN_CPU; view->sort_ascending = FALSE; }
        if (selected == COLUMN_CPU_PERCENT) selected = COLUMN_CPU;
        else if (selected == COLUMN_RAM_PERCENT || selected == COLUMN_RESIDENT) selected = COLUMN_RAM;
        else if (selected >= COLUMN_TIME) view->selected_column = 0;
    }
    if (view->selected_column) view->selected_column = (guint)selected + 1;
}

static gboolean select_process_at(MonView *view, guint index)
{
    Process *process;
    Process *snapshot;
    if (view->ranked_processes == NULL || index >= view->ranked_processes->len) return FALSE;
    process = g_ptr_array_index(view->ranked_processes, index);
    snapshot = copy_process(process);
    clear_process_selection(view);
    view->selected_pid = g_strdup(snapshot->pid);
    view->selected_started = snapshot->started;
    view->selected_snapshot = snapshot;
    view->selected_index = index;
    view->selected_column = 0;
    return TRUE;
}

static gboolean move_selected_process(MonView *view, int direction)
{
    if (view->ranked_processes == NULL || view->selected_pid == NULL) return FALSE;
    for (guint index = 0; index < view->ranked_processes->len; index++) {
        Process *process = g_ptr_array_index(view->ranked_processes, index);
        if (strcmp(process->pid, view->selected_pid) != 0 || process->started != view->selected_started) continue;
        if (direction < 0 && index > 0) return select_process_at(view, index - 1);
        if (direction > 0 && index + 1 < view->ranked_processes->len) return select_process_at(view, index + 1);
        return TRUE;
    }
    return FALSE;
}

static gboolean process_mouse_click(MonView *view, guint x, guint y)
{
    guint count, offset = 0;
    const ProcessColumnSpec *columns = process_columns(view, &count);
    if (!view->process_header_row || x < view->process_header_x ||
        x - view->process_header_x >= view->process_header_width) return FALSE;
    if (y > view->process_header_row && view->process_row_indices != NULL &&
        y - view->process_header_row <= view->process_row_indices->len) {
        guint index = g_array_index(view->process_row_indices, guint, y - view->process_header_row - 1);
        return index != G_MAXUINT && select_process_at(view, index);
    }
    if (y != view->process_header_row) return FALSE;
    if (view->expanded) return FALSE;
    x -= view->process_header_x;
    for (guint index = 0; index < count; index++) {
        guint width = columns[index].width ? columns[index].width : view->process_header_width - MIN(offset, view->process_header_width);
        if ((x >= offset && x < offset + width) ||
            (x == offset + width && columns[index].column == view->sort_column && columns[index].width &&
             visible_width(process_column_name(columns[index].column)) >= columns[index].width)) {
            view->selected_column = (guint)columns[index].column + 1;
            clear_process_selection(view);
            apply_process_sort(view, columns[index].column);
            return TRUE;
        }
        offset += width + 1;
        if (offset >= view->process_header_width) break;
    }
    return FALSE;
}

static void set_action_message(MonView *view, const char *message)
{
    g_free(view->action_message);
    view->action_message = g_strdup(message);
}

static char *selected_process_directory(MonView *view, gboolean executable)
{
    Process *current;
    char *link_path, *path, *directory;
    if (view->selected_pid == NULL) return NULL;
    current = read_process(view->selected_pid);
    if (current == NULL || current->started != view->selected_started || current->state == 'Z' || current->state == 'X') {
        if (current != NULL) free_process(current);
        set_action_message(view, MON_TEXT_PROCESS_GONE);
        return NULL;
    }
    free_process(current);
    link_path = g_build_filename(MON_PROC_ROOT, view->selected_pid, executable ? "exe" : "cwd", NULL);
    path = g_file_read_link(link_path, NULL);
    g_free(link_path);
    current = read_process(view->selected_pid);
    if (current == NULL || current->started != view->selected_started || current->state == 'Z' || current->state == 'X') {
        if (current != NULL) free_process(current);
        g_free(path);
        set_action_message(view, MON_TEXT_PROCESS_GONE);
        return NULL;
    }
    free_process(current);
    if (path == NULL || !g_path_is_absolute(path) || (executable && g_str_has_suffix(path, " (deleted)"))) {
        g_free(path);
        set_action_message(view, MON_TEXT_PATH_UNAVAILABLE);
        return NULL;
    }
    directory = executable ? g_path_get_dirname(path) : g_strdup(path);
    g_free(path);
    if (!g_file_test(directory, G_FILE_TEST_IS_DIR) || access(directory, X_OK) != 0) {
        g_free(directory);
        set_action_message(view, MON_TEXT_DIRECTORY_UNAVAILABLE);
        return NULL;
    }
    return directory;
}

static gboolean open_executable_directory(MonView *view)
{
    char *directory = selected_process_directory(view, TRUE);
    GFile *file;
    char *uri;
    gboolean success;
    if (directory == NULL) return FALSE;
    file = g_file_new_for_path(directory);
    uri = g_file_get_uri(file);
    success = g_app_info_launch_default_for_uri(uri, NULL, NULL);
    set_action_message(view, success ? MON_TEXT_FOLDER_OPENED : MON_TEXT_FOLDER_ERROR);
    g_free(uri);
    g_object_unref(file);
    g_free(directory);
    return success;
}

static gboolean open_process_tab(MonView *view)
{
    char *directory, *request;
    int socket_fd = -1, acknowledged = 0;
    if (!nieves_instance_available()) {
        set_action_message(view, MON_TEXT_TAB_ONLY_NIEVES);
        return FALSE;
    }
    directory = selected_process_directory(view, FALSE);
    if (directory == NULL) return FALSE;
    request = g_strconcat("OPEN_TAB:", directory, NULL);
    if (strlen(request) >= 4096) goto done;
    socket_fd = nieves_instance_connect();
    if (socket_fd < 0 || nieves_instance_send(socket_fd, request, strlen(request), MSG_DONTWAIT, -1) != (ssize_t)strlen(request) ||
        nieves_instance_receive(socket_fd, &acknowledged, sizeof(acknowledged), 1500) != (ssize_t)sizeof(acknowledged)) acknowledged = 0;
done:
    if (socket_fd >= 0) close(socket_fd);
    g_free(request);
    g_free(directory);
    set_action_message(view, acknowledged == 1 ? MON_TEXT_TAB_OPENED : MON_TEXT_TAB_ERROR);
    return acknowledged == 1;
}

static gboolean signal_selected_process(MonView *view, int signal_number)
{
    guint64 number;
    int descriptor;
    Process *current;
    gboolean success = FALSE;
    if (view->selected_pid == NULL || !parse_unsigned(view->selected_pid, &number) ||
        number <= 1 || number > G_MAXINT || number == (guint64)getpid()) {
        set_action_message(view, MON_TEXT_PROCESS_PROTECTED);
        return FALSE;
    }
#if defined(SYS_pidfd_open) && defined(SYS_pidfd_send_signal)
    descriptor = (int)syscall(SYS_pidfd_open, (pid_t)number, 0);
#else
    errno = ENOSYS;
    descriptor = -1;
#endif
    if (descriptor < 0) {
        set_action_message(view, errno == EPERM || errno == EACCES ? MON_TEXT_PERMISSION_DENIED :
                   errno == ESRCH ? MON_TEXT_PROCESS_EXITED : MON_TEXT_PROCESS_REFERENCE_ERROR);
        return FALSE;
    }
    current = read_process(view->selected_pid);
    if (current == NULL || current->started != view->selected_started || current->state == 'Z' || current->state == 'X') {
        set_action_message(view, MON_TEXT_PROCESS_GONE);
    } else {
        if (signal_number == SIGSTOP && (current->state == 'T' || current->state == 't')) signal_number = SIGCONT;
    #if defined(SYS_pidfd_open) && defined(SYS_pidfd_send_signal)
        if (syscall(SYS_pidfd_send_signal, descriptor, signal_number, NULL, 0) == 0) {
    #else
        if (FALSE) {
    #endif
            set_action_message(view, signal_number == SIGCONT ? MON_TEXT_PROCESS_RESUMED :
                               signal_number == SIGSTOP ? MON_TEXT_PROCESS_STOPPED : MON_TEXT_SIGNAL_SENT);
            success = TRUE;
        } else set_action_message(view, errno == EPERM || errno == EACCES ? MON_TEXT_PERMISSION_DENIED :
                      errno == ESRCH ? MON_TEXT_PROCESS_EXITED : MON_TEXT_SIGNAL_ERROR);
    }
    if (current != NULL) free_process(current);
    close(descriptor);
    return success;
}

static GPtrArray *find_port_owners(guint port, gboolean *complete, guint *socket_count)
{
    GPtrArray *sockets = read_mon_sockets();
    GPtrArray *owners = g_ptr_array_new_with_free_func(free_process);
    GHashTable *inodes = g_hash_table_new(g_int64_hash, g_int64_equal);
    GHashTable *processes = read_processes();
    GHashTableIter iterator;
    gpointer value;
    for (guint index = 0; index < sockets->len; index++) {
        MonSocket *socket = g_ptr_array_index(sockets, index);
        if (socket->port == port) g_hash_table_insert(inodes, &socket->inode, NULL);
    }
    g_hash_table_iter_init(&iterator, processes);
    while (g_hash_table_iter_next(&iterator, NULL, &value)) {
        Process *process = value;
        MonFdSnapshot *snapshot = read_process_sockets(process);
        for (guint index = 0; index < snapshot->inodes->len; index++) {
            guint64 inode = g_array_index(snapshot->inodes, guint64, index);
            gpointer stored;
            if (g_hash_table_lookup_extended(inodes, &inode, &stored, NULL) && process_identity_matches(process)) {
                gboolean found = FALSE;
                g_hash_table_insert(inodes, stored, GINT_TO_POINTER(1));
                for (guint owner_index = 0; owner_index < owners->len; owner_index++) {
                    Process *owner = g_ptr_array_index(owners, owner_index);
                    if (strcmp(owner->pid, process->pid) == 0) found = TRUE;
                }
                if (!found) g_ptr_array_add(owners, copy_process(process));
            }
        }
        free_fd_snapshot(snapshot);
    }
    *complete = TRUE;
    *socket_count = g_hash_table_size(inodes);
    g_hash_table_iter_init(&iterator, inodes);
    while (g_hash_table_iter_next(&iterator, NULL, &value))
        if (value == NULL) *complete = FALSE;
    g_hash_table_unref(processes);
    g_hash_table_unref(inodes);
    g_ptr_array_unref(sockets);
    return owners;
}

int killport_run(int argc, char **argv, const Theme *theme)
{
    guint64 number;
    guint socket_count;
    gboolean complete;
    GPtrArray *owners, *verified;
    Process *owner;
    MonView view = {0};
    char answer[32];
    char *name;
    int result = 1;
    (void)theme;
    if (argc != 2 || !parse_unsigned(argv[1], &number) || number == 0 || number > 65535) {
        fprintf(stderr, "Uso: killport PUERTO (1-65535)\n");
        return 2;
    }
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        fprintf(stderr, "killport: se requiere una terminal interactiva para confirmar\n");
        return 1;
    }
    owners = find_port_owners((guint)number, &complete, &socket_count);
    if (socket_count == 0) fprintf(stderr, "killport: no hay sockets TCP en escucha ni UDP en el puerto %" G_GUINT64_FORMAT "\n", number);
    else if (!complete) fprintf(stderr, "killport: no se pudo identificar al dueño de todos los sockets; comprueba los permisos\n");
    else if (owners->len != 1) fprintf(stderr, "killport: hay varios procesos dueños; no se enviará ninguna señal\n");
    else {
        owner = g_ptr_array_index(owners, 0);
        if (strcmp(owner->pid, "1") == 0 || g_ascii_strtoull(owner->pid, NULL, 10) == (guint64)getpid()) {
            fprintf(stderr, "killport: proceso protegido\n");
            goto done;
        }
        name = g_strescape(owner->name, NULL);
        printf("Puerto %" G_GUINT64_FORMAT ": PID %s (%s). Enviar SIGTERM? [s/N] ", number, owner->pid, name);
        g_free(name);
        fflush(stdout);
        if (fgets(answer, sizeof(answer), stdin) == NULL ||
            (g_ascii_strcasecmp(g_strstrip(answer), "s") != 0 && g_ascii_strcasecmp(answer, "y") != 0)) {
            puts("Cancelado.");
            result = 0;
            goto done;
        }
        verified = find_port_owners((guint)number, &complete, &socket_count);
        if (!complete || verified->len != 1 ||
            strcmp(((Process *)g_ptr_array_index(verified, 0))->pid, owner->pid) != 0 ||
            ((Process *)g_ptr_array_index(verified, 0))->started != owner->started) {
            fprintf(stderr, "killport: el puerto o su dueño cambió; no se envió ninguna señal\n");
        } else {
            view.selected_pid = g_strdup(owner->pid);
            view.selected_started = owner->started;
            if (signal_selected_process(&view, SIGTERM)) { puts("Señal SIGTERM enviada."); result = 0; }
            else fprintf(stderr, "killport: %s\n", view.action_message != NULL ? view.action_message : "no se pudo enviar SIGTERM");
            g_free(view.selected_pid);
            g_free(view.action_message);
        }
        g_ptr_array_unref(verified);
    }
done:
    g_ptr_array_unref(owners);
    return result;
}

typedef struct {
    GMainLoop *loop;
    GSubprocess *process;
    GCancellable *cancellable;
    gboolean success;
} ClipboardRequest;

static gboolean clipboard_timeout(gpointer data)
{
    ClipboardRequest *request = data;
    g_cancellable_cancel(request->cancellable);
    g_subprocess_force_exit(request->process);
    return G_SOURCE_REMOVE;
}

static void clipboard_finished(GObject *source, GAsyncResult *result, gpointer data)
{
    ClipboardRequest *request = data;
    request->success = g_subprocess_communicate_finish(G_SUBPROCESS(source), result, NULL, NULL, NULL) &&
                       g_subprocess_get_successful(request->process);
    g_main_loop_quit(request->loop);
}

static gboolean copy_to_native_clipboard(const char *text)
{
#if defined(SYS_memfd_create)
    size_t length = strlen(text), offset = 0;
    int descriptor = -1, socket_fd = -1, acknowledged = 0;
    if (g_strcmp0(g_getenv("NIEVES_NATIVE_CLIPBOARD"), "1") != 0 || !nieves_instance_available() ||
        length > 16 * 1024 * 1024 || !g_utf8_validate(text, -1, NULL)) return FALSE;
    descriptor = (int)syscall(SYS_memfd_create, "nieves-clipboard", 1U);
    if (descriptor < 0) goto done;
    while (offset < length) {
        ssize_t written = write(descriptor, text + offset, length - offset);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) goto done;
        offset += (size_t)written;
    }
    socket_fd = nieves_instance_connect();
    if (socket_fd < 0 || nieves_instance_send(socket_fd, "CLIPBOARD", sizeof("CLIPBOARD"), MSG_DONTWAIT, descriptor) != (ssize_t)sizeof("CLIPBOARD") ||
        nieves_instance_receive(socket_fd, &acknowledged, sizeof(acknowledged), 1500) != (ssize_t)sizeof(acknowledged)) acknowledged = 0;
done:
    if (socket_fd >= 0) close(socket_fd);
    if (descriptor >= 0) close(descriptor);
    return acknowledged == 1;
#else
    (void)text;
    return FALSE;
#endif
}

static gboolean copy_process_text(MonView *view, gboolean command)
{
    static const char *programs[] = {"wl-copy", "xclip", "xsel"};
    Process *current;
    const char *text;
    gboolean found = FALSE, success = FALSE;
    if (view->selected_pid == NULL) return FALSE;
    current = read_process(view->selected_pid);
    if (current == NULL || current->started != view->selected_started || current->state == 'Z' || current->state == 'X') {
        if (current != NULL) free_process(current);
        set_action_message(view, MON_TEXT_PROCESS_GONE);
        return FALSE;
    }
    text = command ? current->command_quoted : current->pid;
    if (text == NULL) {
        set_action_message(view, MON_TEXT_COMMAND_UNAVAILABLE);
        free_process(current);
        return FALSE;
    }
    success = copy_to_native_clipboard(text);
    for (guint index = 0; index < G_N_ELEMENTS(programs) && !success; index++) {
        char *program = g_find_program_in_path(programs[index]);
        const char *arguments[5] = {program, NULL, NULL, NULL, NULL};
        GSubprocess *process;
        GMainContext *context;
        GSource *timeout;
        GBytes *input;
        ClipboardRequest request = {0};
        if (program == NULL) continue;
        found = TRUE;
        if (index == 1) { arguments[1] = "-selection"; arguments[2] = "clipboard"; arguments[3] = "-i"; }
        else if (index == 2) { arguments[1] = "--clipboard"; arguments[2] = "--input"; }
        process = g_subprocess_newv(arguments, G_SUBPROCESS_FLAGS_STDIN_PIPE |
                                    G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL);
        g_free(program);
        if (process == NULL) continue;
        context = g_main_context_new();
        g_main_context_push_thread_default(context);
        request.loop = g_main_loop_new(context, FALSE);
        request.process = process;
        request.cancellable = g_cancellable_new();
        input = g_bytes_new(text, strlen(text));
        timeout = g_timeout_source_new_seconds(3);
        g_source_set_callback(timeout, clipboard_timeout, &request, NULL);
        g_source_attach(timeout, context);
        g_subprocess_communicate_async(process, input, request.cancellable, clipboard_finished, &request);
        g_main_loop_run(request.loop);
        g_source_destroy(timeout);
        g_source_unref(timeout);
        success = request.success;
        g_bytes_unref(input);
        g_object_unref(request.cancellable);
        g_main_loop_unref(request.loop);
        g_main_context_pop_thread_default(context);
        g_main_context_unref(context);
        g_object_unref(process);
    }
    set_action_message(view, success ? (command ? MON_TEXT_COMMAND_COPIED : MON_TEXT_PID_COPIED) :
                       found ? MON_TEXT_CLIPBOARD_ERROR : MON_TEXT_CLIPBOARD_UNAVAILABLE);
    free_process(current);
    return success;
}

static gboolean handle_mon_sequence(MonView *view, const char *sequence)
{
    guint button, x, y;
    int consumed = 0;
    if (view->panel >= PANEL_NET) {
        if (strcmp(sequence, "\033[A") == 0 && view->extra_offset > 0) view->extra_offset--;
        else if (strcmp(sequence, "\033[B") == 0 && view->extra_lines != NULL &&
                 view->extra_offset + 1 < view->extra_lines->len) view->extra_offset++;
        else return FALSE;
        return TRUE;
    }
    if (view->expanded && strcmp(sequence, "\033[5~") == 0) {
        if (view->detail_offset > 0) view->detail_offset--;
        return TRUE;
    }
    if (view->expanded && strcmp(sequence, "\033[6~") == 0) {
        view->detail_offset++;
        return TRUE;
    }
    if (strcmp(sequence, "\033[C") == 0 && view->selected_pid == NULL) move_process_selection(view, 1, FALSE);
    else if (strcmp(sequence, "\033[D") == 0 && view->selected_pid == NULL) move_process_selection(view, -1, FALSE);
    else if (strcmp(sequence, "\033[Z") == 0 && view->selected_pid != NULL) {
        clear_process_selection(view);
        view->selected_column = COLUMN_COMMAND + 1;
    } else if (strcmp(sequence, "\033[Z") == 0) move_process_selection(view, -1, TRUE);
    else if (strcmp(sequence, "\033[A") == 0 && view->selected_pid != NULL && view->process_header_row)
        return move_selected_process(view, -1);
    else if (strcmp(sequence, "\033[B") == 0 && view->selected_pid != NULL && view->process_header_row)
        return move_selected_process(view, 1);
    else if ((strcmp(sequence, "\033[A") == 0 || strcmp(sequence, "\033[B") == 0) &&
             view->process_header_row && view->process_visible_rows)
        return select_process_at(view, view->process_offset);
    else if (sscanf(sequence, "\033[<%u;%u;%uM%n", &button, &x, &y, &consumed) == 3 &&
             consumed > 0 && sequence[consumed] == '\0' && button == 0)
        return process_mouse_click(view, x, y);
    else return FALSE;
    return TRUE;
}

static gboolean handle_mon_key(MonView *view, unsigned char key, gboolean *quit, gint64 *next_update)
{
    MonPanel panel = key == 'c' ? PANEL_CPU : key == 'm' ? PANEL_MEMORY :
                     key == 'g' ? PANEL_GPU : key == 'p' ? PANEL_PROCESSES : PANEL_ALL;
    if (key == 'q' || key == 3) { *quit = TRUE; return FALSE; }
    if (view->panel >= PANEL_NET && key != 27 && key != ' ' && key != '+' && key != '-') return FALSE;
    if (view->pending_signal) {
        int signal_number = view->pending_signal;
        if (key == 'y' || key == 'Y' || key == 's' || key == 'S') {
            view->pending_signal = 0;
            signal_selected_process(view, signal_number);
            return TRUE;
        }
        if (key == 'n' || key == 'N' || key == 27) {
            view->pending_signal = 0;
            set_action_message(view, MON_TEXT_ACTION_CANCELLED);
            return TRUE;
        }
        return FALSE;
    }
    if (view->expanded && view->selected_pid != NULL) {
        if (key == 1) { open_executable_directory(view); return TRUE; }
        if (key == 7) { open_process_tab(view); return TRUE; }
        if (key == 20 || key == 11) {
            char *message = g_strdup_printf(MON_TEXT_SIGNAL_CONFIRM, key == 20 ? MON_TEXT_TERMINATE : MON_TEXT_KILL,
                                            view->selected_pid, view->selected_snapshot->name);
            view->pending_signal = key == 20 ? SIGTERM : SIGKILL;
            set_action_message(view, message);
            g_free(message);
            return TRUE;
        }
        if (key == 19) { signal_selected_process(view, SIGSTOP); return TRUE; }
        if (key == 24 || key == 25) { copy_process_text(view, key == 24); return TRUE; }
    }
    if (key == 27) {
        if (view->expanded) { close_process_details(view); return TRUE; }
        if (view->selected_pid != NULL) { clear_process_selection(view); return TRUE; }
        if (view->selected_column) { view->selected_column = 0; return TRUE; }
        *quit = TRUE; return FALSE;
    }
    if (key == '\t') {
        if (view->selected_pid != NULL) {
            clear_process_selection(view);
            view->selected_column = COLUMN_PID + 1;
        } else if (!view->selected_column) view->selected_column = COLUMN_PID + 1;
        else if (view->selected_column != COLUMN_COMMAND + 1 || !view->process_header_row ||
                 !view->process_visible_rows || !select_process_at(view, view->process_offset))
            move_process_selection(view, 1, TRUE);
    }
    else if (key == '\r' || key == '\n') {
        if (view->selected_pid != NULL) {
            if (view->expanded) close_process_details(view);
            else if (view->ranked_processes != NULL) {
                view->frozen_processes = g_ptr_array_new_with_free_func(free_process);
                for (guint index = 0; index < view->ranked_processes->len; index++)
                    g_ptr_array_add(view->frozen_processes, copy_process(g_ptr_array_index(view->ranked_processes, index)));
                view->expanded = TRUE;
                view->process_offset = view->selected_index;
            }
            return TRUE;
        }
        if (!view->selected_column) return FALSE;
        apply_process_sort(view, (ProcessColumn)(view->selected_column - 1));
    } else if (key == ' ') {
        view->paused = !view->paused;
        if (!view->paused) { view->process_offset = 0; *next_update = g_get_monotonic_time(); }
    } else if (key == 'c' || key == 'm' || key == 'g' || key == 'p') view->panel = view->panel == panel ? PANEL_ALL : panel;
    else if (key == 'd') toggle_process_detail(view);
    else if (key == 'k') view->show_kernel = !view->show_kernel;
    else if (key == '+' || key == '-') {
        view->interval = CLAMP(view->interval + (key == '+' ? 0.5 : -0.5), 0.5, 5.0);
        *next_update = g_get_monotonic_time() + (gint64)(view->interval * G_USEC_PER_SEC);
    } else return FALSE;
    return TRUE;
}

static char *render_frame(MonView *view, const Theme *theme, guint columns, guint rows)
{
    view->process_header_row = 0;
    view->process_header_x = 0;
    view->process_header_width = 0;
    if (view->panel >= PANEL_NET) {
        GString *frame = g_string_new("\033[H");
        gboolean framed = columns >= 60 && rows >= 5;
        const char *title = view->panel == PANEL_NET ? MON_TEXT_NET_TITLE :
                            view->panel == PANEL_DISK ? MON_TEXT_DISK_TITLE :
                            view->panel == PANEL_TEMP ? MON_TEXT_TEMP_TITLE : MON_TEXT_PORT_TITLE;
        char clock_text[16] = "--:--:--";
        time_t now = time(NULL);
        struct tm local;
        if (localtime_r(&now, &local) != NULL) strftime(clock_text, sizeof(clock_text), "%H:%M:%S", &local);
        for (guint row = 0; row < rows; row++) {
            const char *line = "";
            char *owned = NULL;
            if (framed && row == 0)
                owned = g_strdup_printf("NIEVES MON  %-24.24s %s%s  %.1fs", g_get_user_name(), clock_text,
                                        view->paused ? "  PAUSED" : "", view->interval);
            else if (framed && row == 1) owned = box_border(columns, title, FALSE);
            else if (framed && row + 1 == rows) owned = box_border(columns, NULL, TRUE);
            else if (framed && row + 2 == rows) owned = box_content(columns, MON_TEXT_EXTRA_FOOTER);
            else if (framed) {
                guint index = row - 2 + view->extra_offset;
                char *colored = NULL;
                if (view->extra_lines != NULL && index < view->extra_lines->len)
                    line = g_ptr_array_index(view->extra_lines, index);
                if (index == 0) {
                    colored = g_strdup_printf("\033[%sm%s\033[0m", theme_ansi_code(theme->mon_label_color), line);
                    line = colored;
                }
                owned = box_content(columns, line);
                g_free(colored);
            } else if (row == 0) line = title;
            else if (row + 1 == rows) line = MON_TEXT_EXTRA_FOOTER;
            else if (view->extra_lines != NULL && row - 1 + view->extra_offset < view->extra_lines->len)
                line = g_ptr_array_index(view->extra_lines, row - 1 + view->extra_offset);
            if (owned != NULL) line = owned;
            append_clipped(frame, line, columns);
            g_free(owned);
            g_string_append(frame, "\033[K");
            if (row + 1 < rows) g_string_append(frame, "\r\n");
        }
        return g_string_free(frame, FALSE);
    }
    if (columns >= 120 && rows >= 5) return render_wide_frame(view, theme, columns, rows);
    GPtrArray *lines = g_ptr_array_new_with_free_func(g_free);
    GString *frame = g_string_new("\033[H");
    gboolean framed = columns >= 60 && rows >= 5;
    guint width = framed ? columns - 4 : columns;
    guint capacity = rows > (framed ? 5U : 2U) ? rows - (framed ? 5U : 2U) : 0;
    guint index, line_index = 0;
    guint process_header_line = G_MAXUINT;
    double percent;
    const char *username = g_get_user_name();
    time_t now = time(NULL);
    struct tm local;
    char clock_text[16] = "--:--:--";
    if (localtime_r(&now, &local) != NULL) strftime(clock_text, sizeof(clock_text), "%H:%M:%S", &local);
    if (framed) add_line(lines, "NIEVES MON  %-24.24s %s%s  %.1fs", username, clock_text, view->paused ? "  PAUSED" : "", view->interval);
    else add_line(lines, "MON %.8s %s%s %.1fs", username, clock_text, view->paused ? " PAUSED" : "", view->interval);
    if (view->panel == PANEL_ALL || view->panel == PANEL_CPU) {
        if (view->performance_cores || view->efficiency_cores)
            add_line(lines, "%-9s %s  %uP + %uE", "CPU", view->model != NULL ? view->model : "", view->performance_cores, view->efficiency_cores);
        else
            add_line(lines, "%-9s %s  %u cores", "CPU", view->model != NULL ? view->model : "", view->physical_cores);
        if (view->before_cpu != NULL && cpu_percent(view->before_cpu, view->cpu, "cpu", &percent)) {
            char *bar_text = display_bar(theme, percent, TRUE);
            GString *history = g_string_new(NULL);
            static const char *levels[] = {"▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
            guint count = MIN(view->history_count, width > 35 ? width - 35 : 0);
            for (index = view->history_count - count; framed && index < view->history_count; index++) {
                double value = view->history[(view->history_start + index) % G_N_ELEMENTS(view->history)];
                guint level = MIN(7U, (guint)(CLAMP(value, 0.0, 100.0) * 8 / 100));
                g_string_append(history, levels[level]);
            }
            add_line(lines, "%-9s %s  %s", "", bar_text, history->str);
            g_string_free(history, TRUE);
            g_free(bar_text);
        }
        if (view->frequency_average > 0) {
            GString *frequency = g_string_new(NULL);
            g_string_append_printf(frequency, "%5.2f GHz avg", view->frequency_average);
            if (view->frequency_peak > 0) g_string_append_printf(frequency, "  %5.2f GHz peak", view->frequency_peak);
            if (view->frequency_maximum > 0) g_string_append_printf(frequency, " / %5.2f GHz max", view->frequency_maximum);
            if (view->has_temperature) g_string_append_printf(frequency, "  \033[%sm%3.0f °C\033[0m", temperature_color(theme, view->temperature), view->temperature);
            add_line(lines, "%-9s %s", "FREQ", frequency->str);
            g_string_free(frequency, TRUE);
        } else if (view->has_temperature) add_line(lines, "%-9s \033[%sm%3.0f °C\033[0m", "TEMP", temperature_color(theme, view->temperature), view->temperature);
        if (framed && view->before_cpu != NULL) {
            GPtrArray *cpus = g_ptr_array_new();
            GHashTableIter iterator;
            gpointer key;
            GString *line = NULL;
            guint per_row = MAX(1U, (width - 10) / 14);
            guint filled = 0;
            guint grid_rows = 0;
            guint max_grid_rows = view->panel == PANEL_ALL ? 2 : capacity;
            gboolean hybrid = view->performance_cores > 0 && view->efficiency_cores > 0;
            int previous_group = -1;
            g_hash_table_iter_init(&iterator, view->cpu);
            while (g_hash_table_iter_next(&iterator, &key, NULL))
                if (numbered_name(key, "cpu")) g_ptr_array_add(cpus, key);
            g_ptr_array_sort(cpus, compare_names);
            for (int group = 0; group < 3; group++) {
                guint group_rows = 0;
                for (index = 0; index < cpus->len; index++) {
                    const char *cpu_name = g_ptr_array_index(cpus, index);
                    int cpu_group = g_hash_table_contains(view->performance_cpus, cpu_name) ? 0 :
                                    g_hash_table_contains(view->efficiency_cpus, cpu_name) ? 1 : 2;
                    const char *group_label = cpu_group == 0 ? "P" : cpu_group == 1 ? "E" : "CORES";
                    if (cpu_group != group || !cpu_percent(view->before_cpu, view->cpu, cpu_name, &percent)) continue;
                    if (line == NULL || cpu_group != previous_group || filled == per_row) {
                        if (grid_rows >= max_grid_rows || (view->panel == PANEL_ALL && hybrid && group_rows >= 1)) break;
                        if (line != NULL) g_ptr_array_add(lines, g_string_free(line, FALSE));
                        line = g_string_new(NULL);
                        g_string_append_printf(line, "%-9s ", group_label);
                        filled = 0;
                        previous_group = cpu_group;
                        grid_rows++;
                        group_rows++;
                    }
                    const char *color = load_color(theme, percent);
                    g_string_append_printf(line, "%-5s \033[%sm%5.1f%%\033[0m  ", cpu_name, theme_ansi_code(color), percent);
                    filled++;
                }
            }
            if (line != NULL) g_ptr_array_add(lines, g_string_free(line, FALSE));
            g_ptr_array_free(cpus, TRUE);
        }
    }
    if (view->panel == PANEL_ALL || view->panel == PANEL_MEMORY) {
        Memory *memory = &view->memory;
        if (memory->has_total && memory->has_available && memory->available <= memory->total)
            add_usage(lines, theme, "RAM", memory->total - memory->available, memory->total);
        if (memory->has_swap_total && memory->swap_total == 0) add_line(lines, "%-9s %s", "SWAP", MON_TEXT_NONE);
        else if (memory->has_swap_total && memory->has_swap_free && memory->swap_free <= memory->swap_total)
            add_usage(lines, theme, "SWAP", memory->swap_total - memory->swap_free, memory->swap_total);
        if (memory->has_cached && memory->has_buffers) {
            char cache[32];
            size_text(cache, sizeof(cache), memory->cached + memory->buffers);
            add_line(lines, "%-9s %12s", "CACHE", cache);
        }
    }
    if (view->panel == PANEL_ALL || view->panel == PANEL_GPU)
        add_gpu_lines(lines, view, theme, FALSE);
    else if (view->panel == PANEL_MEMORY) add_gpu_lines(lines, view, theme, TRUE);
    if (view->panel == PANEL_ALL) {
        if (view->uptime != NULL || view->has_process_count) {
            GString *detail = g_string_new(view->uptime != NULL ? view->uptime : "");
            if (view->has_process_count) g_string_append_printf(detail, "  %" G_GUINT64_FORMAT " processes", view->process_count);
            if (view->has_thread_count) g_string_append_printf(detail, "  %" G_GUINT64_FORMAT " threads", view->thread_count);
            add_line(lines, "%-9s %s", "SYSTEM", detail->str);
            g_string_free(detail, TRUE);
        }
        if (view->load != NULL) add_line(lines, "%-9s %s", "LOAD", view->load);
        for (index = 0; view->batteries != NULL && index < view->batteries->len; index++) {
            Battery *battery = g_ptr_array_index(view->batteries, index);
            const char *state = g_strcmp0(battery->status, "Charging") == 0 ? "▲" :
                                g_strcmp0(battery->status, "Discharging") == 0 ? "▼" :
                                g_strcmp0(battery->status, "Full") == 0 ? "=" : "";
            GString *detail = g_string_new(battery->name);
            g_string_append_printf(detail, "  %s", state);
            if (battery->has_capacity) {
                char *bar_text = display_bar(theme, battery->capacity, FALSE);
                g_string_append_printf(detail, " %s", bar_text);
                g_free(bar_text);
            }
            if (battery->has_power) g_string_append_printf(detail, "  %5.1f W", battery->power);
            add_line(lines, "%-9s %s", "BATTERY", detail->str);
            g_string_free(detail, TRUE);
        }
    }
    if (view->panel == PANEL_ALL || view->panel == PANEL_PROCESSES) {
        guint available = capacity > lines->len ? capacity - lines->len : 0;
        if (available > 1) {
            add_line(lines, MON_TEXT_PROCESS_TITLE_COMPACT "%s", process_column_name(view->sort_column), view->sort_ascending ? "▲" : "▼", view->show_kernel ? "shown" : "hidden", view->detailed ? " · detail" : "", view->sort_column == COLUMN_PORTS && !view->port_sort_ready ? " · sorting..." : "");
            process_header_line = lines->len;
            add_mock_processes(lines, view, theme, width, available - 2);
        }
    }
    if (framed && rows > 0) {
        g_string_append(frame, "╭");
        for (index = 0; index < columns - 2; index++) g_string_append(frame, "─");
        g_string_append(frame, "╮\033[K");
        if (rows > 1) g_string_append(frame, "\r\n");
    }
    for (index = framed ? 1 : 0; index < rows; index++) {
        gboolean footer = index == rows - (framed ? 2U : 1U);
        gboolean mouse_help = index == rows - (framed ? 3U : 2U);
        gboolean bottom = framed && index == rows - 1;
        gboolean separator = framed && index == 2;
        if (bottom) {
            g_string_append(frame, "╰");
            for (guint column = 0; column < columns - 2; column++) g_string_append(frame, "─");
            g_string_append(frame, "╯");
        } else if (separator) {
            g_string_append(frame, "├");
            for (guint column = 0; column < columns - 2; column++) g_string_append(frame, "─");
            g_string_append(frame, "┤");
        } else {
            char *status = mouse_help ? process_status_line(view) : NULL;
            const char *line = footer ? MON_TEXT_FOOTER :
                mouse_help ? status :
                line_index < lines->len ? g_ptr_array_index(lines, line_index++) : "";
            static const char *labels[] = {"CPU", "FREQ", "TEMP", "P", "E", "CORES", "RAM", "SWAP", "CACHE", "GPU", "VRAM", "SYSTEM", "LOAD", "BATTERY", "Processes"};
            char *colored = NULL;
            if (!footer && !mouse_help && process_header_line != G_MAXUINT && line_index == process_header_line + 1 && process_header_line < lines->len) {
                view->process_header_row = index + 1;
                view->process_header_x = framed ? 3 : 1;
                view->process_header_width = width;
            }
            for (guint label_index = 0; !footer && !mouse_help && label_index < G_N_ELEMENTS(labels); label_index++) {
                size_t length = strlen(labels[label_index]);
                if (g_str_has_prefix(line, labels[label_index]) && line[length] == ' ' && strlen(line) >= 9) {
                    size_t label_width = 9;
                    while (line[label_width] && line[label_width] != ' ') label_width++;
                    colored = g_strdup_printf("\033[%sm%.*s\033[0m%s", theme_ansi_code(theme->mon_label_color), (int)label_width, line, line + label_width);
                    line = colored;
                    break;
                }
            }
            if (framed) g_string_append(frame, "│ ");
            append_clipped(frame, line, width);
            if (framed) g_string_append(frame, " │");
            g_free(colored);
            g_free(status);
        }
        g_string_append(frame, "\033[K");
        if (index + 1 < rows) g_string_append(frame, "\r\n");
    }
    g_ptr_array_free(lines, TRUE);
    return g_string_free(frame, FALSE);
}

int mon_run(int argc, char **argv, const Theme *theme)
{
    gboolean once = argc == 2 && (strcmp(argv[1], "-1") == 0 || strcmp(argv[1], "--once") == 0);
    gboolean summary = argc == 1 || once;
    gboolean cpu = summary || (argc == 2 && strcmp(argv[1], "cpu") == 0);
    gboolean memory = summary || (argc == 2 && strcmp(argv[1], "mm") == 0);
    gboolean gpu = summary || (argc == 2 && strcmp(argv[1], "gpu") == 0);
    gboolean proc = argc == 2 && strcmp(argv[1], "proc") == 0;
    gboolean top = proc || (argc >= 2 && (strcmp(argv[1], "-t") == 0 || strcmp(argv[1], "--top") == 0));
    gboolean net = argc == 2 && strcmp(argv[1], "net") == 0;
    gboolean disk = argc == 2 && strcmp(argv[1], "disk") == 0;
    gboolean temp = argc == 2 && strcmp(argv[1], "temp") == 0;
    gboolean port = argc == 2 && strcmp(argv[1], "port") == 0;
    guint64 limit = 10;
    gboolean interactive = isatty(STDOUT_FILENO) && isatty(STDIN_FILENO) && !once;
    struct sigaction action = {0}, previous[4];
    const int signals[] = {SIGINT, SIGTERM, SIGHUP, SIGWINCH};
    size_t installed = 0;
    gboolean quit = FALSE;
    MonView view = {0};
    if (argc == 3 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) && strcmp(argv[2], "-n") == 0) {
        fputs("mon: opción retirada '-n' para la ayuda; usa 'mon --keys'\n", stderr);
        return 2;
    }
    if (structured_json_requested(argc, argv) && (argc != 2 || strcmp(argv[1], "--json") != 0))
        return structured_json_error("Invalid mon arguments", 2);
    if (argc == 2 && strcmp(argv[1], "--json") == 0) {
        GHashTable *first = read_cpu_times();
        GHashTable *second;
        Memory snapshot;
        GPtrArray *gpus;
        char *gpu_root = g_build_filename(MON_SYS_ROOT, "class", "drm", NULL);
        double percent = 0;
        gboolean has_cpu;
        mon_interrupted = 0;
        wait_until(g_get_monotonic_time() + 200000);
        second = read_cpu_times();
        has_cpu = cpu_percent(first, second, "cpu", &percent);
        snapshot = read_memory();
        gpus = access(gpu_root, R_OK | X_OK) == 0 ? read_gpus() : NULL;
        mon_json_print(has_cpu, percent, &snapshot, gpus);
        if (gpus != NULL) g_ptr_array_unref(gpus);
        g_free(gpu_root);
        g_hash_table_unref(first); g_hash_table_unref(second);
        return 0;
    }
    mon_language_load();
    if (proc) limit = G_MAXUINT;
    if (argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "--keys") == 0)) {
        puts(strcmp(argv[1], "--keys") == 0 ? MON_TEXT_NAVIGATION_HELP : MON_TEXT_HELP);
        return 0;
    }
    if ((!cpu && !memory && !gpu && !top && !net && !disk && !temp && !port) ||
        (top && (argc > 3 || (argc == 3 && (!parse_unsigned(argv[2], &limit) || limit == 0 || limit > G_MAXUINT))))) {
        fputs(MON_TEXT_INVALID_ARGUMENT, stderr);
        return 2;
    }
    mon_interrupted = 0;
    mon_plain_output = !interactive;
    if (interactive) {
        struct termios raw;
        if (tcgetattr(STDIN_FILENO, &mon_saved_terminal) != 0) return 1;
        raw = mon_saved_terminal;
        raw.c_lflag &= (tcflag_t)~(ICANON | ECHO);
        raw.c_iflag &= (tcflag_t)~IXON;
        raw.c_cc[VMIN] = 1;
        raw.c_cc[VTIME] = 0;
        if (!mon_cleanup_registered) {
            if (atexit(restore_terminal) != 0) return 1;
            mon_cleanup_registered = TRUE;
        }
        action.sa_handler = interrupt_mon;
        sigemptyset(&action.sa_mask);
        for (installed = 0; installed < G_N_ELEMENTS(signals); installed++) {
            if (sigaction(signals[installed], &action, &previous[installed]) != 0) break;
        }
        if (installed != G_N_ELEMENTS(signals) || tcsetattr(STDIN_FILENO, TCSANOW, &raw) != 0) {
            while (installed > 0) { installed--; sigaction(signals[installed], &previous[installed], NULL); }
            fputs(MON_TEXT_TERMINAL_ERROR, stderr);
            return 1;
        }
        mon_terminal_active = TRUE;
        fflush(stdout);
        if (write(STDOUT_FILENO, "\033[?1049h\033[?25l\033[?1000h\033[?1006h", sizeof("\033[?1049h\033[?25l\033[?1000h\033[?1006h") - 1) < 0)
            quit = TRUE;
    }
    if (!interactive) {
        if (net || disk || temp || port) {
            gint64 next_sample;
            view.panel = net ? PANEL_NET : disk ? PANEL_DISK : temp ? PANEL_TEMP : PANEL_PORT;
            view_sample(&view);
            next_sample = g_get_monotonic_time() + 200000;
            if (port && view.port_scan != NULL && view.port_scan->thread != NULL) {
                g_thread_join(view.port_scan->thread);
                view.port_scan->thread = NULL;
                finish_port_scan(&view, FALSE);
            }
            wait_until(next_sample);
            if (!mon_interrupted) view_sample(&view);
            puts(net ? MON_TEXT_NET_TITLE : disk ? MON_TEXT_DISK_TITLE : temp ? MON_TEXT_TEMP_TITLE : MON_TEXT_PORT_TITLE);
            for (guint index = 0; view.extra_lines != NULL && index < view.extra_lines->len; index++)
                puts(g_ptr_array_index(view.extra_lines, index));
            view_free(&view);
        } else {
            print_snapshot(theme, summary, cpu, memory, gpu, top, (guint)limit);
            if (!mon_interrupted && (cpu || memory)) print_plain_details(theme, summary, cpu, memory);
        }
        fflush(stdout);
    } else {
        gint64 next_update;
        gint64 escape_deadline = 0;
        GString *sequence = g_string_new(NULL);
        gboolean redraw = TRUE;
        view.panel = net ? PANEL_NET : disk ? PANEL_DISK : temp ? PANEL_TEMP : port ? PANEL_PORT : top ? PANEL_PROCESSES : !summary && cpu ? PANEL_CPU :
                     !summary && memory ? PANEL_MEMORY : !summary && gpu ? PANEL_GPU : PANEL_ALL;
        view.interval = 1.0;
        view.limit = top ? (guint)limit : G_MAXUINT;
        view.model = cpuinfo_value("model name");
        view_sample(&view);
        wait_until(g_get_monotonic_time() + 200000);
        if (!mon_interrupted && !quit) view_sample(&view);
        next_update = g_get_monotonic_time() + G_USEC_PER_SEC;
        while (!mon_interrupted && !quit) {
            struct pollfd input = {STDIN_FILENO, POLLIN, 0};
            gint64 remaining;
            int ready, timeout;
            if (view.port_scan != NULL && g_atomic_int_get(&view.port_scan->finished)) {
                finish_port_scan(&view, FALSE);
                redraw = TRUE;
            }
            if (sequence->len && g_get_monotonic_time() >= escape_deadline) {
                if (sequence->len == 1) redraw |= handle_mon_key(&view, 27, &quit, &next_update);
                g_string_truncate(sequence, 0);
                if (quit) break;
            }
            if (mon_resized) { redraw = TRUE; mon_resized = 0; }
            if (redraw) {
                struct winsize size = {0};
                char *frame;
                size_t length, offset = 0;
                if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) != 0 || size.ws_col == 0 || size.ws_row == 0) {
                    size.ws_col = 80;
                    size.ws_row = 24;
                }
                frame = render_frame(&view, theme, size.ws_col, size.ws_row);
                length = strlen(frame);
                while (offset < length && !mon_interrupted) {
                    ssize_t written = write(STDOUT_FILENO, frame + offset, length - offset);
                    if (written < 0 && errno == EINTR) continue;
                    if (written <= 0) { quit = TRUE; break; }
                    offset += (size_t)written;
                }
                g_free(frame);
                redraw = FALSE;
                if (quit || mon_interrupted) break;
            }
            remaining = next_update - g_get_monotonic_time();
            if (!view.paused && remaining <= 0) {
                view_sample(&view);
                next_update = g_get_monotonic_time() + (gint64)(view.interval * G_USEC_PER_SEC);
                redraw = TRUE;
                continue;
            }
            timeout = view.paused ? -1 : (int)((remaining + 999) / 1000);
            if (view.port_scan != NULL && (timeout < 0 || timeout > 100)) timeout = 100;
            if (sequence->len) {
                gint64 escape_remaining = MAX((gint64)0, escape_deadline - g_get_monotonic_time());
                int escape_timeout = (int)((escape_remaining + 999) / 1000);
                if (timeout < 0 || escape_timeout < timeout) timeout = escape_timeout;
            }
            ready = poll(&input, 1, timeout);
            if (ready < 0 && errno == EINTR) continue;
            if (ready < 0 || (ready > 0 && !(input.revents & POLLIN))) { quit = TRUE; break; }
            if (ready > 0) {
                unsigned char keys[64];
                ssize_t count = read(STDIN_FILENO, keys, sizeof(keys));
                if (count <= 0) { quit = TRUE; break; }
                for (ssize_t index = 0; index < count; index++) {
                    unsigned char key = keys[index];
                    if (key == 'q' || key == 3) { quit = TRUE; break; }
                    if (sequence->len) {
                        g_string_append_c(sequence, key);
                        escape_deadline = g_get_monotonic_time() + 50000;
                        if ((sequence->len == 2 && key != '[') || sequence->len > 64) g_string_truncate(sequence, 0);
                        else if (sequence->len > 2 && key >= '@' && key <= '~') {
                            redraw |= handle_mon_sequence(&view, sequence->str);
                            g_string_truncate(sequence, 0);
                        }
                    } else if (key == 27) {
                        g_string_append_c(sequence, key);
                        escape_deadline = g_get_monotonic_time() + 50000;
                    } else redraw |= handle_mon_key(&view, key, &quit, &next_update);
                    if (quit) break;
                }
            }
        }
        g_string_free(sequence, TRUE);
        view_free(&view);
    }
    if (interactive) {
        fflush(stdout);
        restore_terminal();
        while (installed > 0) { installed--; sigaction(signals[installed], &previous[installed], NULL); }
    }
    mon_plain_output = FALSE;
    if (mon_interrupted == SIGTERM || mon_interrupted == SIGHUP) raise(mon_interrupted);
    return mon_interrupted ? 128 + mon_interrupted : 0;
}