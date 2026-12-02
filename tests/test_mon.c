#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#define _XOPEN_SOURCE 700
#include <glib.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

static char *test_proc_root;
static char *test_sys_root;
#define MON_PROC_ROOT test_proc_root
#define MON_SYS_ROOT test_sys_root
#include "../modules/mon/mon.c"

static char *root;
static Theme theme;

static void fixture(const char *base, const char *relative, const char *contents)
{
    char *path = g_build_filename(base, relative, NULL);
    char *directory = g_path_get_dirname(path);
    g_assert_cmpint(g_mkdir_with_parents(directory, 0700), ==, 0);
    g_assert_true(g_file_set_contents(path, contents, -1, NULL));
    g_free(directory);
    g_free(path);
}

static void remove_tree(const char *path)
{
    GDir *directory = g_dir_open(path, 0, NULL);
    const char *name;
    if (directory != NULL) {
        while ((name = g_dir_read_name(directory)) != NULL) {
            char *child = g_build_filename(path, name, NULL);
            if (!g_file_test(child, G_FILE_TEST_IS_SYMLINK) && g_file_test(child, G_FILE_TEST_IS_DIR))
                remove_tree(child);
            else g_assert_cmpint(g_remove(child), ==, 0);
            g_free(child);
        }
        g_dir_close(directory);
    }
    g_assert_cmpint(g_rmdir(path), ==, 0);
}

static FILE *capture_start(int *saved)
{
    FILE *file = tmpfile();
    g_assert_nonnull(file);
    fflush(stdout);
    *saved = dup(STDOUT_FILENO);
    g_assert_cmpint(*saved, >=, 0);
    g_assert_cmpint(dup2(fileno(file), STDOUT_FILENO), >=, 0);
    return file;
}

static char *capture_end(FILE *file, int saved)
{
    long length;
    char *result;
    fflush(stdout);
    g_assert_cmpint(dup2(saved, STDOUT_FILENO), >=, 0);
    close(saved);
    g_assert_cmpint(fseek(file, 0, SEEK_END), ==, 0);
    length = ftell(file);
    g_assert_cmpint(length, >=, 0);
    rewind(file);
    result = g_malloc((gsize)length + 1);
    g_assert_cmpuint(fread(result, 1, (size_t)length, file), ==, (size_t)length);
    result[length] = '\0';
    fclose(file);
    return result;
}

static void test_socket_tables(void)
{
    GPtrArray *sockets;
    MonSocket *socket;
    MonFdSnapshot *snapshot;
    Process process = {.pid = "12345", .started = 987};
    char *fd_directory = g_build_filename(test_proc_root, process.pid, "fd", NULL);
    char *fd_path;
    fixture(test_proc_root, "net/tcp", " 0: 0100007F:1F90 00000000:0000 0A 00000000:00000000 00:00000000 00000000 1000 0 123\n"
            " 1: 00000000:0050 00000000:0000 01 00000000:00000000 00:00000000 00000000 1000 0 124\n");
    fixture(test_proc_root, "net/udp6", " 0: 00000000000000000000000001000000:0035 00000000000000000000000000000000:0000 07 00000000:00000000 00:00000000 00000000 1000 0 125\n");
    sockets = read_mon_sockets();
    g_assert_cmpuint(sockets->len, ==, 2);
    socket = g_ptr_array_index(sockets, 0);
    g_assert_cmpuint(socket->inode, ==, 123);
    g_assert_cmpuint(socket->port, ==, 8080);
    g_assert_cmpstr(socket->address, ==, "127.0.0.1");
    socket = g_ptr_array_index(sockets, 1);
    g_assert_true(socket->udp && socket->ipv6);
    g_assert_cmpstr(socket->address, ==, "::1");
    g_ptr_array_unref(sockets);
    g_assert_cmpint(g_mkdir_with_parents(fd_directory, 0700), ==, 0);
    fd_path = g_build_filename(fd_directory, "4", NULL);
    g_assert_cmpint(symlink("socket:[123]", fd_path), ==, 0);
    g_free(fd_path);
    fd_path = g_build_filename(fd_directory, "5", NULL);
    g_assert_cmpint(symlink("socket:[invalid]", fd_path), ==, 0);
    g_free(fd_path);
    snapshot = read_process_sockets(&process);
    g_assert_false(snapshot->denied);
    g_assert_cmpuint(snapshot->started, ==, 987);
    g_assert_cmpuint(snapshot->inodes->len, ==, 1);
    g_assert_cmpuint(g_array_index(snapshot->inodes, guint64, 0), ==, 123);
    free_fd_snapshot(snapshot);
    g_free(fd_directory);
}

static void test_port_format(void)
{
    GArray *ports = g_array_new(FALSE, FALSE, sizeof(MonPort));
    MonPort values[] = {{8080, FALSE, TRUE}, {80, FALSE, FALSE}, {53, TRUE, FALSE},
                        {8080, FALSE, FALSE}, {9999, FALSE, TRUE}};
    char *text;
    g_array_append_vals(ports, values, G_N_ELEMENTS(values));
    text = format_mon_ports(ports, FALSE, 40);
    g_assert_cmpstr(text, ==, "[u:53,:80,:8080,*:9999]");
    g_free(text);
    text = format_mon_ports(ports, FALSE, 14);
    g_assert_cmpstr(text, ==, "[u:53,:80,+2]");
    g_free(text);
    text = format_mon_ports(ports, TRUE, 18);
    g_assert_cmpstr(text, ==, "?");
    g_free(text);
    g_array_unref(ports);
}

static void test_live_ports(void)
{
    char *saved_root = test_proc_root;
    char *pid = g_strdup_printf("%ld", (long)getpid());
    MonView view = {0};
    Process *process;
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t address_length = sizeof(address);
    int tcp = socket(AF_INET, SOCK_STREAM, 0);
    int udp = socket(AF_INET, SOCK_DGRAM, 0);
    char *tcp_detail, *udp_detail;
    g_assert_cmpint(tcp, >=, 0);
    g_assert_cmpint(udp, >=, 0);
    g_assert_cmpint(bind(tcp, (struct sockaddr *)&address, sizeof(address)), ==, 0);
    g_assert_cmpint(listen(tcp, 1), ==, 0);
    g_assert_cmpint(getsockname(tcp, (struct sockaddr *)&address, &address_length), ==, 0);
    tcp_detail = g_strdup_printf("tcp 127.0.0.1:%u", ntohs(address.sin_port));
    address.sin_port = 0;
    g_assert_cmpint(bind(udp, (struct sockaddr *)&address, sizeof(address)), ==, 0);
    g_assert_cmpint(getsockname(udp, (struct sockaddr *)&address, &address_length), ==, 0);
    udp_detail = g_strdup_printf("udp 127.0.0.1:%u", ntohs(address.sin_port));
    test_proc_root = "/proc";
    {
        gboolean complete;
        guint socket_count;
        GPtrArray *owners = find_port_owners(ntohs(address.sin_port), &complete, &socket_count);
        gboolean found = FALSE;
        for (guint index = 0; index < owners->len; index++) {
            Process *owner = g_ptr_array_index(owners, index);
            if (strcmp(owner->pid, pid) == 0) found = TRUE;
        }
        g_assert_true(found);
        g_assert_true(complete);
        g_assert_cmpuint(socket_count, >, 0);
        g_ptr_array_unref(owners);
    }
    process = read_process(pid);
    g_assert_nonnull(process);
    view.processes = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, free_process);
    g_hash_table_insert(view.processes, process->pid, process);
    populate_process_ports(&view, process);
    g_assert_nonnull(strstr(process->ports_detail, tcp_detail));
    g_assert_nonnull(strstr(process->ports_detail, udp_detail));
    view_free(&view);
    test_proc_root = saved_root;
    close(tcp);
    close(udp);
    g_free(tcp_detail);
    g_free(udp_detail);
    g_free(pid);
}

static void test_live_tcp_traffic(void)
{
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t address_length = sizeof(address);
    int listener = socket(AF_INET, SOCK_STREAM, 0);
    int client = socket(AF_INET, SOCK_STREAM, 0);
    int server;
    char buffer[8];
    GHashTable *samples;
    GHashTableIter iterator;
    gpointer value;
    gboolean found = FALSE;
    MonView view = {.panel = PANEL_PORT};
    g_assert_cmpint(listener, >=, 0);
    g_assert_cmpint(client, >=, 0);
    g_assert_cmpint(bind(listener, (struct sockaddr *)&address, sizeof(address)), ==, 0);
    g_assert_cmpint(listen(listener, 1), ==, 0);
    g_assert_cmpint(getsockname(listener, (struct sockaddr *)&address, &address_length), ==, 0);
    g_assert_cmpint(connect(client, (struct sockaddr *)&address, sizeof(address)), ==, 0);
    server = accept(listener, NULL, NULL);
    g_assert_cmpint(server, >=, 0);
    sample_ports(&view);
    g_assert_cmpint(write(client, "traffic", 7), ==, 7);
    g_assert_cmpint(read(server, buffer, sizeof(buffer)), ==, 7);
    samples = read_tcp_traffic();
    g_assert_nonnull(samples);
    g_hash_table_iter_init(&iterator, samples);
    while (g_hash_table_iter_next(&iterator, NULL, &value)) {
        MonTcpTraffic *sample = value;
        if (sample->port == ntohs(address.sin_port) && sample->received >= 7) found = TRUE;
    }
    g_assert_true(found);
    g_hash_table_unref(samples);
    sample_ports(&view);
    found = FALSE;
    for (guint index = 0; index < view.extra_lines->len; index++) {
        guint port;
        double received, acknowledged;
        const char *line = g_ptr_array_index(view.extra_lines, index);
        if (sscanf(line, "%u %lf %lf", &port, &received, &acknowledged) == 3 &&
            port == ntohs(address.sin_port) && received > 0) found = TRUE;
    }
    g_assert_true(found);
    view_free(&view);
    close(server);
    close(client);
    close(listener);
}

static void add_tcp_traffic_fixture(GHashTable *samples, const char *identity, guint port, guint64 received, guint64 acknowledged)
{
    MonTcpTraffic *sample = g_new0(MonTcpTraffic, 1);
    sample->port = port;
    sample->received = received;
    sample->acknowledged = acknowledged;
    g_hash_table_insert(samples, g_strdup(identity), sample);
}

static GHashTable *tcp_traffic_fixture(void)
{
    return g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
}

static void test_tcp_traffic_rates(void)
{
    MonView view = {0};
    GHashTable *samples = tcp_traffic_fixture();
    char *expected;
    view.extra_lines = g_ptr_array_new_with_free_func(g_free);
    add_tcp_traffic_fixture(samples, "first", 8080, 100, 200);
    add_tcp_traffic_fixture(samples, "second", 8080, 50, 20);
    add_tcp_traffic_fixture(samples, "closed", 8080, 5000, 5000);
    append_tcp_traffic(&view, samples, G_USEC_PER_SEC);
    expected = g_strdup_printf("%-12u %14s %14s", 8080, "-", "-");
    g_assert_cmpstr(g_ptr_array_index(view.extra_lines, 2), ==, expected);
    g_free(expected);
    g_ptr_array_set_size(view.extra_lines, 0);
    samples = tcp_traffic_fixture();
    add_tcp_traffic_fixture(samples, "first", 8080, 140, 280);
    add_tcp_traffic_fixture(samples, "second", 8080, 90, 80);
    add_tcp_traffic_fixture(samples, "new", 8080, 900, 900);
    add_tcp_traffic_fixture(samples, "fresh", 9000, 500, 500);
    append_tcp_traffic(&view, samples, 3 * G_USEC_PER_SEC);
    expected = g_strdup_printf("%-12u %14.0f %14.0f", 8080, 40.0, 70.0);
    g_assert_cmpstr(g_ptr_array_index(view.extra_lines, 2), ==, expected);
    g_free(expected);
    expected = g_strdup_printf("%-12u %14s %14s", 9000, "-", "-");
    g_assert_cmpstr(g_ptr_array_index(view.extra_lines, 3), ==, expected);
    g_free(expected);
    g_ptr_array_set_size(view.extra_lines, 0);
    samples = tcp_traffic_fixture();
    add_tcp_traffic_fixture(samples, "first", 8080, 1, 1);
    append_tcp_traffic(&view, samples, 4 * G_USEC_PER_SEC);
    expected = g_strdup_printf("%-12u %14s %14s", 8080, "-", "-");
    g_assert_cmpstr(g_ptr_array_index(view.extra_lines, 2), ==, expected);
    g_free(expected);
    g_ptr_array_set_size(view.extra_lines, 0);
    append_tcp_traffic(&view, NULL, 4 * G_USEC_PER_SEC);
    g_assert_nonnull(strstr(g_ptr_array_index(view.extra_lines, 1), "unavailable"));
    g_assert_null(view.tcp_previous);
    g_ptr_array_set_size(view.extra_lines, 0);
    samples = tcp_traffic_fixture();
    add_tcp_traffic_fixture(samples, "first", 8080, 150, 300);
    append_tcp_traffic(&view, samples, 5 * G_USEC_PER_SEC);
    expected = g_strdup_printf("%-12u %14s %14s", 8080, "-", "-");
    g_assert_cmpstr(g_ptr_array_index(view.extra_lines, 2), ==, expected);
    g_free(expected);
    view_free(&view);
}

static void test_process_ports(void)
{
    MonView view = {0};
    Process parent = {.pid = "900", .name = "parent", .started = 7};
    Process child = {.pid = "901", .name = "child", .started = 8, .parent = 900};
    char *directory = g_build_filename(test_proc_root, "901", "fd", NULL);
    char *fd = g_build_filename(directory, "3", NULL);
    fixture(test_proc_root, "net/tcp", " 0: 00000000:0BB8 00000000:0000 0A 00000000:00000000 00:00000000 00000000 1000 0 777\n");
    g_assert_cmpint(g_mkdir_with_parents(directory, 0700), ==, 0);
    g_assert_cmpint(symlink("socket:[777]", fd), ==, 0);
    g_free(fd);
    fd = g_build_filename(directory, "4", NULL);
    g_assert_cmpint(symlink("socket:[777]", fd), ==, 0);
    g_free(fd);
    g_free(directory);
    directory = g_build_filename(test_proc_root, "900", "fd", NULL);
    g_assert_cmpint(g_mkdir_with_parents(directory, 0700), ==, 0);
    g_free(directory);
    view.processes = g_hash_table_new(g_str_hash, g_str_equal);
    g_hash_table_insert(view.processes, parent.pid, &parent);
    g_hash_table_insert(view.processes, child.pid, &child);
    populate_process_ports(&view, &parent);
    g_assert_nonnull(strstr(parent.ports, "*:3000"));
    g_assert_nonnull(strstr(parent.ports_detail, "tcp 0.0.0.0:3000 (child 901 child)"));
    g_assert_null(strstr(parent.ports_detail, " · "));
    g_assert_cmpuint(parent.first_port, ==, 3000);
    {
        Process display = {.pid = "900", .command = "parent", .ports_detail =
            "tcp 0.0.0.0:3000 (child 901 child) · udp 127.0.0.1:53"};
        MonView detail_view = {.detailed = TRUE};
        Theme palette = {0};
        theme_load(&palette, "theme.conf");
        GPtrArray *details = process_details(&detail_view, &display, &palette, 80);
        gboolean found = FALSE;
        for (guint index = 0; index + 2 < details->len; index++) {
            if (strstr(g_ptr_array_index(details, index), "ports") != NULL &&
                strstr(g_ptr_array_index(details, index + 1), "tcp 0.0.0.0:3000") != NULL &&
                strstr(g_ptr_array_index(details, index + 2), "udp 127.0.0.1:53") != NULL)
                found = TRUE;
        }
        g_assert_true(found);
        g_ptr_array_unref(details);
        details = process_details(&detail_view, &display, &palette, 24);
        for (guint index = 0; index < details->len; index++) {
            const char *line = g_ptr_array_index(details, index);
            g_assert_cmpuint(visible_width(line), <=, 24);
        }
        g_ptr_array_unref(details);
        details = g_ptr_array_new_with_free_func(g_free);
        add_wrapped_detail(details, "  udp 192.168.20.157:42629 (child 901 child)", 24, FALSE, NULL);
        g_assert_cmpuint(details->len, >=, 2);
        g_assert_nonnull(strstr(g_ptr_array_index(details, 1), "192.168.20.157:42629"));
        g_ptr_array_unref(details);
    }
    g_free(parent.ports);
    g_free(parent.ports_detail);
    parent.ports = NULL;
    parent.ports_detail = NULL;
    fixture(test_proc_root, "900/stat", "900 (parent) S 1 0 0 0 0 0 0 0 0 0 1 0 0 0 0 0 1 0 7 0 0\n");
    fixture(test_proc_root, "901/stat", "901 (child) S 900 0 0 0 0 0 0 0 0 0 1 0 0 0 0 0 1 0 8 0 0\n");
    view.detailed = TRUE;
    view.sort_column = COLUMN_PORTS;
    start_port_scan(&view);
    g_assert_nonnull(view.port_scan);
    g_assert_false(view.port_sort_ready);
    g_thread_join(view.port_scan->thread);
    view.port_scan->thread = NULL;
    finish_port_scan(&view, FALSE);
    g_assert_true(view.port_sort_ready);
    populate_process_ports(&view, &parent);
    g_assert_cmpstr(parent.ports, ==, "[*:3000]");
    g_assert_cmpuint(g_hash_table_size(view.port_fds), ==, 2);
    view.port_generation = view.port_last_generation + 2;
    view.port_last_scan = g_get_monotonic_time() - 4 * G_USEC_PER_SEC;
    start_port_scan(&view);
    g_assert_null(view.port_scan);
    view.port_generation++;
    view.port_last_scan = g_get_monotonic_time();
    start_port_scan(&view);
    g_assert_null(view.port_scan);
    view.port_last_scan -= 4 * G_USEC_PER_SEC;
    start_port_scan(&view);
    g_assert_nonnull(view.port_scan);
    g_thread_join(view.port_scan->thread);
    view.port_scan->thread = NULL;
    view.port_scan->elapsed = 300001;
    finish_port_scan(&view, FALSE);
    g_assert_cmpint(view.port_scan_interval, ==, 6 * G_USEC_PER_SEC);
    view.port_generation += 3;
    view.port_last_scan -= 7 * G_USEC_PER_SEC;
    start_port_scan(&view);
    g_assert_nonnull(view.port_scan);
    g_thread_join(view.port_scan->thread);
    view.port_scan->thread = NULL;
    view.port_scan->elapsed = 300001;
    finish_port_scan(&view, FALSE);
    g_assert_cmpint(view.port_scan_interval, ==, 10 * G_USEC_PER_SEC);
    g_free(parent.ports);
    g_free(parent.ports_detail);
    parent.ports = NULL;
    parent.ports_detail = NULL;
    child.started++;
    populate_process_ports(&view, &parent);
    g_assert_cmpstr(parent.ports, ==, "?");
    g_free(parent.ports);
    g_free(parent.ports_detail);
    view_free(&view);
    directory = g_build_filename(test_proc_root, "900", NULL);
    remove_tree(directory);
    g_free(directory);
    directory = g_build_filename(test_proc_root, "901", NULL);
    remove_tree(directory);
    g_free(directory);
}

static void test_cpu_and_memory(void)
{
    GHashTable *first, *second;
    double percent;
    FILE *output;
    int saved;
    char *text;
    fixture(test_proc_root, "stat", "cpu 100 0 0 100 0 0 0 0\ncpu0 100 0 0 100 0 0 0 0\n");
    first = read_cpu_times();
    fixture(test_proc_root, "stat", "cpu 115 0 0 105 0 0 0 0\ncpu0 115 0 0 105 0 0 0 0\n");
    second = read_cpu_times();
    g_assert_true(cpu_percent(first, second, "cpu", &percent));
    g_assert_cmpfloat(percent, ==, 75.0);
    fixture(test_proc_root, "cpuinfo", "model name : Test CPU\ncpu MHz : 2500.000\n");
    fixture(test_sys_root, "devices/system/cpu/cpu0/topology/physical_package_id", "0\n");
    fixture(test_sys_root, "devices/system/cpu/cpu0/topology/core_id", "1\n");
    output = capture_start(&saved);
    print_cpu(&theme, first, second, TRUE);
    text = capture_end(output, saved);
    g_assert_nonnull(strstr(text, "Test CPU"));
    g_assert_nonnull(strstr(text, "1 cores / 1 threads"));
    g_assert_nonnull(strstr(text, "75.0%"));
    g_assert_nonnull(strstr(text, "2.50 GHz"));
    g_free(text);
    output = capture_start(&saved);
    print_cpu(&theme, first, first, FALSE);
    text = capture_end(output, saved);
    g_assert_null(strchr(text, '%'));
    g_assert_nonnull(strstr(text, "2.50 GHz"));
    g_free(text);
    fixture(test_proc_root, "meminfo", "MemTotal: 1048576 kB\nMemAvailable: 524288 kB\nSwapTotal: 0 kB\nCached: 1024 kB\nBuffers: 512 kB\n");
    {
        Memory memory = read_memory();
        g_assert_true(memory.has_cached && memory.has_buffers);
        g_assert_cmpuint(memory.cached + memory.buffers, ==, 1536 * 1024);
    }
    output = capture_start(&saved);
    print_memory(&theme, TRUE);
    text = capture_end(output, saved);
    g_assert_nonnull(strstr(text, "50%"));
    g_assert_nonnull(strstr(text, "no swap"));
    g_assert_null(strchr(text, '\033'));
    g_free(text);
    fixture(test_proc_root, "meminfo", "MemTotal: 1048576 kB\nSwapTotal: 0 kB\n");
    output = capture_start(&saved);
    print_memory(&theme, TRUE);
    text = capture_end(output, saved);
    g_assert_null(strstr(text, "RAM"));
    g_free(text);
    g_hash_table_unref(first);
    g_hash_table_unref(second);
}

static void test_gpu(void)
{
    FILE *output;
    int saved;
    char *text, *driver;
    output = capture_start(&saved);
    print_gpus(&theme, FALSE);
    text = capture_end(output, saved);
    g_assert_nonnull(strstr(text, "GPU not detected"));
    g_free(text);
    fixture(test_sys_root, "class/drm/card0/device/gpu_busy_percent", "70\n");
    fixture(test_sys_root, "class/drm/card0/device/mem_info_vram_used", "536870912\n");
    fixture(test_sys_root, "class/drm/card0/device/mem_info_vram_total", "1073741824\n");
    fixture(test_sys_root, "class/drm/card0/device/pp_dpm_sclk", "0: 400Mhz\n1: 1200Mhz *\n");
    fixture(test_sys_root, "class/drm/card0/device/hwmon/hwmon3/temp1_input", "52000\n");
    fixture(test_sys_root, "class/drm/card1/gt_cur_freq_mhz", "500\n");
    fixture(test_sys_root, "class/drm/card1/gt_max_freq_mhz", "1200\n");
    fixture(test_sys_root, "class/drm/card1/device/hwmon/hwmon4/power1_input", "12500000\n");
    fixture(test_sys_root, "class/drm/card0-DP-1/status", "connected\n");
    driver = g_build_filename(test_sys_root, "class/drm/card0/device/driver", NULL);
    g_assert_cmpint(symlink("/drivers/amdgpu", driver), ==, 0);
    g_free(driver);
    driver = g_build_filename(test_sys_root, "class/drm/card1/device/driver", NULL);
    {
        char *directory = g_path_get_dirname(driver);
        g_assert_cmpint(g_mkdir_with_parents(directory, 0700), ==, 0);
        g_free(directory);
    }
    g_assert_cmpint(symlink("/drivers/i915", driver), ==, 0);
    g_free(driver);
    output = capture_start(&saved);
    print_gpus(&theme, FALSE);
    text = capture_end(output, saved);
    g_assert_nonnull(strstr(text, "card0 amdgpu"));
    g_assert_nonnull(strstr(text, "70%"));
    g_assert_nonnull(strstr(text, "VRAM  50%"));
    g_assert_nonnull(strstr(text, "1200 MHz"));
    g_assert_nonnull(strstr(text, "52 °C"));
    g_assert_nonnull(strstr(text, "card1 i915  500 / 1200 MHz"));
    g_assert_null(strstr(text, "DP-1"));
    g_free(text);
    output = capture_start(&saved);
    print_gpus(&theme, TRUE);
    text = capture_end(output, saved);
    g_assert_nonnull(strstr(text, "VRAM card0"));
    g_assert_null(strstr(text, "card1"));
    g_free(text);
    {
        MonView view = {0};
        GPtrArray *lines;
        view.gpus = read_gpus();
        lines = mock_gpu_lines(&view, &theme);
        g_assert_cmpuint(view.gpus->len, ==, 2);
        g_assert_true(((MonGpu *)g_ptr_array_index(view.gpus, 1))->has_power);
        g_assert_cmpuint(((MonGpu *)g_ptr_array_index(view.gpus, 1))->power, ==, 12500000);
        g_assert_nonnull(strstr(g_ptr_array_index(lines, lines->len - 1), "12.5 W"));
        g_ptr_array_free(lines, TRUE);
        g_ptr_array_free(view.gpus, TRUE);
    }
}

static void process_stat(const char *pid, const char *name, guint parent, guint user, guint start)
{
    char *path = g_strdup_printf("%s/stat", pid);
    char *text = g_strdup_printf("%s (%s) S %u 0 0 0 0 0 0 0 0 0 %u 5 0 0 0 0 1 0 %u 100000 20\n",
                                 pid, name, parent, user, start);
    fixture(test_proc_root, path, text);
    g_free(text);
    g_free(path);
}

static void test_processes(void)
{
    GHashTable *first, *second;
    Process *process;
    FILE *output;
    int saved;
    char *text;
    process_stat("10", "name (with) spaces", 1, 10, 123);
    process_stat("11", "child", 10, 10, 456);
    process_stat("12", "reused", 1, 10, 789);
    process_stat("13", "gone", 1, 10, 990);
    fixture(test_proc_root, "14/stat", "14 (kernel worker) D 1 0 0 0 0 2097152 0 0 0 0 10 5 0 0 20 -5 1 0 222 100000 20\n");
    fixture(test_proc_root, "10/status", "Name:\ttest\nThreads:\t3\nUid:\t0\t0\t0\t0\n");
    fixture(test_proc_root, "10/statm", "100 20 7\n");
    {
        char *path = g_build_filename(test_proc_root, "10/cmdline", NULL);
        const char command[] = "/usr/bin/test\0--flag\0name with 'quotes'\0\0";
        g_assert_true(g_file_set_contents(path, command, sizeof(command) - 1, NULL));
        g_free(path);
    }
    fixture(test_proc_root, "11/status", "Threads:\t1\n");
    first = read_processes();
    process = g_hash_table_lookup(first, "10");
    g_assert_nonnull(process);
    g_assert_cmpstr(process->name, ==, "name (with) spaces");
    g_assert_cmpuint(process->parent, ==, 1);
    g_assert_cmpuint(process->ticks, ==, 15);
    g_assert_cmpstr(process->owner, ==, "root");
    g_assert_cmpstr(process->command, ==, "/usr/bin/test --flag name with 'quotes'");
    g_assert_cmpstr(process->command_quoted, ==, "'/usr/bin/test' '--flag' 'name with '\\''quotes'\\''' ''");
    g_assert_cmpuint(process->shared_pages, ==, 7);
    g_assert_cmpuint(process->virtual_bytes, ==, 100000);
    g_assert_cmpint(process->state, ==, 'S');
    process = g_hash_table_lookup(first, "11");
    g_assert_cmpstr(process->command, ==, "[child]");
    process_stat("10", "name (with) spaces", 1, 30, 123);
    process_stat("11", "child", 10, 11, 456);
    process_stat("12", "reused", 1, 30, 790);
    fixture(test_proc_root, "14/stat", "14 (kernel worker) D 1 0 0 0 0 2097152 0 0 0 0 30 5 0 0 20 -5 1 0 222 100000 20\n");
    {
        char *path = g_build_filename(test_proc_root, "13/stat", NULL);
        g_assert_cmpint(g_remove(path), ==, 0);
        g_free(path);
    }
    second = read_processes();
    output = capture_start(&saved);
    print_top(&theme, first, second, 1.0, 10);
    text = capture_end(output, saved);
    g_assert_nonnull(strstr(text, "name (with) spaces"));
    g_assert_nonnull(strstr(text, "child"));
    g_assert_null(strstr(text, "reused"));
    g_assert_null(strstr(text, "gone"));
    g_assert_true(strstr(text, "name (with) spaces") < strstr(text, "child"));
    g_assert_nonnull(strstr(text, "     3      1"));
    g_free(text);
    {
        MonView view = {0};
        GPtrArray *lines = g_ptr_array_new_with_free_func(g_free);
        GString *joined = g_string_new(NULL);
        view.before_processes = first;
        view.processes = second;
        view.sample_time = G_USEC_PER_SEC;
        view.limit = 20;
        view.detailed = TRUE;
        add_mock_processes(lines, &view, &theme, 160, 20);
        for (guint index = 0; index < lines->len; index++) g_string_append(joined, g_ptr_array_index(lines, index));
        g_assert_nonnull(strstr(joined->str, "TIME"));
        g_assert_nonnull(strstr(joined->str, "CPU%"));
        g_assert_nonnull(strstr(joined->str, "/usr/bin/test --flag"));
        g_assert_null(strstr(joined->str, "kernel worker"));
        g_ptr_array_set_size(lines, 0);
        add_mock_processes(lines, &view, &theme, 160, 1);
        g_assert_cmpuint(view.process_max_offset, ==, 1);
        g_assert_nonnull(strstr(g_ptr_array_index(lines, 1), "name (with)"));
        view.process_header_row = 3;
        view.paused = TRUE;
        g_assert_true(handle_mon_sequence(&view, "\033[B"));
        g_assert_cmpstr(view.selected_pid, ==, "10");
        g_assert_true(handle_mon_sequence(&view, "\033[B"));
        add_mock_processes(lines, &view, &theme, 160, 1);
        g_assert_cmpuint(view.process_offset, ==, 1);
        g_assert_nonnull(strstr(g_ptr_array_index(lines, 3), "child"));
        g_assert_true(handle_mon_sequence(&view, "\033[B"));
        g_assert_cmpuint(view.process_offset, ==, 1);
        g_assert_true(handle_mon_sequence(&view, "\033[A"));
        g_ptr_array_set_size(lines, 0);
        add_mock_processes(lines, &view, &theme, 160, 1);
        g_assert_cmpuint(view.process_offset, ==, 0);
        g_assert_true(handle_mon_sequence(&view, "\033[A"));
        g_assert_cmpuint(view.process_offset, ==, 0);
        g_assert_true(handle_mon_sequence(&view, "\033[B"));
        clear_process_selection(&view);
        apply_process_sort(&view, COLUMN_PID);
        g_assert_cmpuint(view.process_offset, ==, 0);
        view.paused = FALSE;
        g_string_truncate(joined, 0);
        g_ptr_array_set_size(lines, 0);
        view.show_kernel = TRUE;
        add_mock_processes(lines, &view, &theme, 160, 20);
        for (guint index = 0; index < lines->len; index++) g_string_append(joined, g_ptr_array_index(lines, index));
        g_assert_nonnull(strstr(joined->str, "kernel worker"));
        g_assert_nonnull(strstr(joined->str, "\033[31mD\033[0m"));
        g_assert_nonnull(strstr(joined->str, "[kernel worker]"));
        g_string_truncate(joined, 0);
        g_ptr_array_set_size(lines, 0);
        add_mock_processes(lines, &view, &theme, 135, 20);
        for (guint index = 0; index < lines->len; index++) g_string_append(joined, g_ptr_array_index(lines, index));
        g_assert_nonnull(strstr(joined->str, "…"));
        {
            char *bar_text = mock_bar(&theme, 500.0, 10);
            g_assert_nonnull(strstr(bar_text, "██████████"));
            g_assert_null(strstr(bar_text, "░"));
            g_free(bar_text);
        }
        {
            gboolean quit = FALSE;
            gint64 next_update = 0;
            Process *selected;
            char *cwd_path = g_build_filename(test_proc_root, "10", "cwd", NULL);
            char *exe_path = g_build_filename(test_proc_root, "10", "exe", NULL);
            g_assert_cmpint(symlink("/tmp/project folder", cwd_path), ==, 0);
            g_assert_cmpint(symlink("/tmp/program", exe_path), ==, 0);
            g_free(cwd_path);
            g_free(exe_path);
            view.show_kernel = FALSE;
            view.sort_column = COLUMN_PID;
            view.sort_ascending = TRUE;
            view.process_offset = 0;
            view.process_header_row = 3;
            view.process_header_x = 3;
            view.process_header_width = 160;
            g_ptr_array_set_size(lines, 0);
            add_mock_processes(lines, &view, &theme, 160, 1);
            view.selected_column = COLUMN_COMMAND + 1;
            g_assert_true(handle_mon_key(&view, '\t', &quit, &next_update));
            g_assert_cmpstr(view.selected_pid, ==, "10");
            g_assert_cmpuint(view.selected_column, ==, 0);
            g_ptr_array_set_size(lines, 0);
            add_mock_processes(lines, &view, &theme, 160, 1);
            g_assert_nonnull(strstr(g_ptr_array_index(lines, 1), "\033[7m"));
            g_assert_true(handle_mon_sequence(&view, "\033[B"));
            g_assert_cmpstr(view.selected_pid, ==, "11");
            g_ptr_array_set_size(lines, 0);
            add_mock_processes(lines, &view, &theme, 160, 1);
            g_assert_cmpuint(view.process_offset, ==, 1);
            g_assert_nonnull(strstr(g_ptr_array_index(lines, 1), "child"));
            view.paused = TRUE;
            g_assert_true(handle_mon_sequence(&view, "\033[A"));
            g_assert_cmpstr(view.selected_pid, ==, "10");
            g_ptr_array_set_size(lines, 0);
            add_mock_processes(lines, &view, &theme, 160, 1);
            g_assert_cmpuint(view.process_offset, ==, 0);
            g_assert_false(process_mouse_click(&view, 3, 5));
            g_assert_true(process_mouse_click(&view, 3, 4));
            g_assert_cmpstr(view.selected_pid, ==, "10");
            g_assert_true(handle_mon_sequence(&view, "\033[Z"));
            g_assert_null(view.selected_pid);
            g_assert_cmpuint(view.selected_column, ==, COLUMN_COMMAND + 1);
            g_assert_true(handle_mon_key(&view, '\t', &quit, &next_update));
            g_assert_true(handle_mon_key(&view, '\t', &quit, &next_update));
            g_assert_null(view.selected_pid);
            g_assert_cmpuint(view.selected_column, ==, COLUMN_PID + 1);
            g_assert_true(process_mouse_click(&view, 3, 4));
            selected = g_hash_table_lookup(second, "10");
            g_assert_true(handle_mon_key(&view, '\r', &quit, &next_update));
            g_assert_true(view.expanded);
            view.sort_ascending = FALSE;
            g_ptr_array_set_size(lines, 0);
            add_mock_processes(lines, &view, &theme, 160, 10);
            g_assert_cmpstr(((Process *)g_ptr_array_index(view.ranked_processes, 0))->pid, ==, "10");
            g_assert_nonnull(strstr(g_ptr_array_index(lines, 1), "▶"));
            g_assert_nonnull(strstr(g_ptr_array_index(lines, 2), "PROCESS DETAILS · PID 10"));
            g_assert_nonnull(strstr(g_ptr_array_index(lines, 3), "COMMAND"));
            g_assert_nonnull(strstr(g_ptr_array_index(lines, 4), "/usr/bin/test"));
            g_assert_nonnull(strstr(g_ptr_array_index(lines, 5), "--flag"));
            g_assert_nonnull(strstr(g_ptr_array_index(lines, 6), "PROCESS METADATA"));
            g_assert_nonnull(strstr(g_ptr_array_index(lines, 7), "/tmp/project folder"));
            g_assert_true(g_str_has_prefix(g_ptr_array_index(lines, 2), "┊     PROCESS DETAILS"));
            g_assert_true(g_str_has_prefix(g_ptr_array_index(lines, 3), "┊     COMMAND"));
            g_assert_true(g_str_has_prefix(g_ptr_array_index(lines, 4), "┊     \033["));
            g_assert_true(g_str_has_prefix(g_ptr_array_index(lines, 6), "┊ PROCESS METADATA"));
            g_assert_true(g_str_has_prefix(g_ptr_array_index(lines, 7), "┊     \033["));
            g_assert_true(g_str_has_suffix(g_ptr_array_index(lines, 7), "\033[0m"));
            g_assert_nonnull(strstr(g_ptr_array_index(lines, 8), "/tmp/program"));
            selected->ticks += 100;
            g_ptr_array_set_size(lines, 0);
            add_mock_processes(lines, &view, &theme, 160, 10);
            g_assert_cmpstr(((Process *)g_ptr_array_index(view.ranked_processes, 0))->pid, ==, "10");
            g_assert_cmpfloat(((Process *)g_ptr_array_index(view.ranked_processes, 0))->percent, >, 0.0);
            g_assert_false(process_mouse_click(&view, 3, 5));
            g_assert_false(process_mouse_click(&view, 3, 3));
            g_assert_true(handle_mon_sequence(&view, "\033[6~"));
            g_assert_cmpuint(view.detail_offset, ==, 1);
            g_assert_true(handle_mon_sequence(&view, "\033[5~"));
            g_assert_cmpuint(view.detail_offset, ==, 0);
            selected->state = 'Z';
            g_ptr_array_set_size(lines, 0);
            add_mock_processes(lines, &view, &theme, 160, 10);
            g_assert_true(view.selected_ended);
            g_assert_cmpuint(view.ranked_processes->len, ==, 2);
            g_assert_nonnull(strstr(g_ptr_array_index(lines, 1), "ended"));
            selected->state = 'S';
            selected->started++;
            g_ptr_array_set_size(lines, 0);
            add_mock_processes(lines, &view, &theme, 160, 10);
            g_assert_cmpstr(view.selected_pid, ==, "10");
            g_assert_true(view.selected_ended);
            g_assert_nonnull(strstr(g_ptr_array_index(lines, 1), "ended"));
            g_assert_nonnull(strstr(g_ptr_array_index(lines, 1), "\033[7;90m"));
            g_assert_true(handle_mon_key(&view, 27, &quit, &next_update));
            g_assert_false(view.expanded);
            g_assert_cmpstr(view.selected_pid, ==, "10");
            g_assert_true(handle_mon_sequence(&view, "\033[B"));
            g_assert_cmpstr(view.selected_pid, ==, "11");
            selected->started--;
            clear_process_selection(&view);
            g_clear_pointer(&view.ranked_processes, g_ptr_array_unref);
            g_clear_pointer(&view.process_row_indices, g_array_unref);
        }
        g_string_free(joined, TRUE);
        g_ptr_array_free(lines, TRUE);
        view.before_processes = NULL;
        view.processes = NULL;
        view_free(&view);
    }
    g_hash_table_unref(first);
    g_hash_table_unref(second);
}

static pid_t start_action_child(void)
{
    pid_t child = fork();
    g_assert_cmpint(child, >=, 0);
    if (child == 0) {
        if (prctl(PR_SET_PDEATHSIG, SIGKILL) != 0 || getppid() == 1) _exit(125);
        for (;;) pause();
    }
    return child;
}

static void select_action_child(MonView *view, pid_t child)
{
    char *pid = g_strdup_printf("%ld", (long)child);
    Process *process = read_process(pid);
    g_assert_nonnull(process);
    clear_process_selection(view);
    view->selected_pid = pid;
    view->selected_started = process->started;
    view->selected_snapshot = process;
    view->expanded = TRUE;
}

static void test_process_actions(void)
{
    char *previous_root = test_proc_root;
    MonView view = {0};
    gboolean quit = FALSE;
    gint64 next_update = 0;
    pid_t child = start_action_child();
    int status;
    test_proc_root = "/proc";
    select_action_child(&view, child);
    {
        char *cwd = selected_process_directory(&view, FALSE);
        char *executable_directory = selected_process_directory(&view, TRUE);
        char *expected = g_get_current_dir();
        g_assert_cmpstr(cwd, ==, expected);
        g_assert_true(g_file_test(executable_directory, G_FILE_TEST_IS_DIR));
        g_free(cwd);
        g_free(executable_directory);
        g_free(expected);
        view.selected_started++;
        g_assert_null(selected_process_directory(&view, FALSE));
        g_assert_nonnull(strstr(view.action_message, "reused"));
        g_assert_true(handle_mon_key(&view, 1, &quit, &next_update));
        g_assert_nonnull(strstr(view.action_message, "reused"));
        {
            char *previous_socket = g_strdup(g_getenv("NIEVES_APP_SOCKET"));
            char *previous_tab = g_strdup(g_getenv("NIEVES_TAB_ID"));
            g_setenv("NIEVES_APP_SOCKET", "/tmp/nieves-test-unused.sock", TRUE);
            g_setenv("NIEVES_TAB_ID", "01234567-89ab-4cde-8fab-0123456789ab", TRUE);
            g_assert_true(handle_mon_key(&view, 7, &quit, &next_update));
            g_assert_nonnull(strstr(view.action_message, "reused"));
            if (previous_socket != NULL) g_setenv("NIEVES_APP_SOCKET", previous_socket, TRUE);
            else g_unsetenv("NIEVES_APP_SOCKET");
            if (previous_tab != NULL) g_setenv("NIEVES_TAB_ID", previous_tab, TRUE);
            else g_unsetenv("NIEVES_TAB_ID");
            g_free(previous_socket);
            g_free(previous_tab);
        }
        view.selected_started--;
    }
    g_assert_true(handle_mon_key(&view, 20, &quit, &next_update));
    g_assert_cmpint(view.pending_signal, ==, SIGTERM);
    g_assert_true(handle_mon_key(&view, 'n', &quit, &next_update));
    g_assert_cmpint(kill(child, 0), ==, 0);
    view.selected_started++;
    g_assert_true(handle_mon_key(&view, 20, &quit, &next_update));
    g_assert_true(handle_mon_key(&view, 'y', &quit, &next_update));
    g_assert_nonnull(strstr(view.action_message, "reused"));
    g_assert_cmpint(kill(child, 0), ==, 0);
    view.selected_started--;
    g_assert_true(handle_mon_key(&view, 19, &quit, &next_update));
    g_assert_cmpint(waitpid(child, &status, WUNTRACED), ==, child);
    g_assert_true(WIFSTOPPED(status));
    g_assert_true(handle_mon_key(&view, 19, &quit, &next_update));
    g_assert_cmpint(waitpid(child, &status, WCONTINUED), ==, child);
    g_assert_true(WIFCONTINUED(status));
    g_assert_true(handle_mon_key(&view, 20, &quit, &next_update));
    g_assert_true(handle_mon_key(&view, 's', &quit, &next_update));
    g_assert_cmpint(waitpid(child, &status, 0), ==, child);
    g_assert_true(WIFSIGNALED(status));
    g_assert_cmpint(WTERMSIG(status), ==, SIGTERM);
    clear_process_selection(&view);
    child = start_action_child();
    select_action_child(&view, child);
    g_assert_true(handle_mon_key(&view, 11, &quit, &next_update));
    g_assert_cmpint(view.pending_signal, ==, SIGKILL);
    g_assert_true(handle_mon_key(&view, 's', &quit, &next_update));
    g_assert_cmpint(waitpid(child, &status, 0), ==, child);
    g_assert_true(WIFSIGNALED(status));
    g_assert_cmpint(WTERMSIG(status), ==, SIGKILL);
    clear_process_selection(&view);
    view.selected_pid = g_strdup("1");
    g_assert_false(signal_selected_process(&view, SIGKILL));
    g_assert_nonnull(strstr(view.action_message, "Protected"));
    g_free(view.selected_pid);
    view.selected_pid = g_strdup_printf("%ld", (long)getpid());
    g_assert_false(signal_selected_process(&view, SIGTERM));
    g_assert_nonnull(strstr(view.action_message, "Protected"));
    clear_process_selection(&view);
    g_free(view.action_message);
    test_proc_root = previous_root;
}

static void test_process_open_executable(void)
{
    char *data = g_build_filename(root, "open-data", NULL);
    char *config = g_build_filename(root, "open-config", NULL);
    char *script = g_build_filename(root, "open-handler", NULL);
    char *output = g_build_filename(root, "open-output", NULL);
    char *desktop = g_strdup_printf("[Desktop Entry]\nType=Application\nName=Test\nExec=/bin/sh %s %%u\nMimeType=inode/directory;\n", script);
    char *previous_root = test_proc_root;
    MonView view = {0};
    pid_t target = start_action_child(), tester;
    int status;
    fixture(root, "open-handler", "#!/bin/sh\nprintf '%s' \"$1\" > \"$NIEVES_TEST_OPEN_OUTPUT\"\n");
    fixture(data, "applications/nieves-test.desktop", desktop);
    fixture(config, "mimeapps.list", "[Default Applications]\ninode/directory=nieves-test.desktop\n");
    test_proc_root = "/proc";
    select_action_child(&view, target);
    tester = fork();
    g_assert_cmpint(tester, >=, 0);
    if (tester == 0) {
        gboolean quit = FALSE;
        gint64 next_update = 0;
        char *directory, *actual = NULL;
        GFile *file;
        gboolean matched = FALSE;
        g_setenv("XDG_DATA_HOME", data, TRUE);
        g_setenv("XDG_CONFIG_HOME", config, TRUE);
        g_setenv("XDG_DATA_DIRS", data, TRUE);
        g_setenv("XDG_CONFIG_DIRS", config, TRUE);
        g_setenv("NIEVES_TEST_OPEN_OUTPUT", output, TRUE);
        directory = selected_process_directory(&view, TRUE);
        if (directory == NULL) _exit(1);
        file = g_file_new_for_path(directory);
        if (!handle_mon_key(&view, 1, &quit, &next_update) || quit ||
            g_strcmp0(view.action_message, "Executable folder opened.") != 0) _exit(2);
        for (int attempt = 0; attempt < 500 && !matched; attempt++) {
            if (g_file_get_contents(output, &actual, NULL, NULL) && actual[0] != '\0') {
                GFile *received = g_file_new_for_commandline_arg(actual);
                matched = g_file_equal(file, received);
                g_object_unref(received);
            }
            g_clear_pointer(&actual, g_free);
            if (!matched) g_usleep(10000);
        }
        if (!matched) _exit(3);
        _exit(0);
    }
    g_assert_cmpint(waitpid(tester, &status, 0), ==, tester);
    g_assert_true(WIFEXITED(status));
    g_assert_cmpint(WEXITSTATUS(status), ==, 0);
    kill(target, SIGKILL);
    g_assert_cmpint(waitpid(target, &status, 0), ==, target);
    clear_process_selection(&view);
    g_free(view.action_message);
    g_free(data); g_free(config); g_free(script); g_free(output); g_free(desktop);
    test_proc_root = previous_root;
}

static void test_process_open_tab(void)
{
    char *previous_root = test_proc_root;
    char *previous_socket = g_strdup(g_getenv("NIEVES_APP_SOCKET"));
    char *previous_tab = g_strdup(g_getenv("NIEVES_TAB_ID"));
    const char *tab = "01234567-89ab-4cde-8fab-0123456789ab";
    char *directory = g_build_filename(root, "directorio con espacios", NULL);
    char *socket_path = g_build_filename(root, "open-tab.sock", NULL);
    char *expected = g_strconcat(tab, "\nOPEN_TAB:", directory, NULL);
    char *cwd = g_get_current_dir();
    struct sockaddr_un address = {0};
    MonView view = {0};
    gboolean quit = FALSE;
    gint64 next_update = 0;
    int server, status;
    pid_t target, receiver;
    g_assert_cmpint(g_mkdir(directory, 0700), ==, 0);
    g_assert_cmpint(chdir(directory), ==, 0);
    target = start_action_child();
    g_assert_cmpint(chdir(cwd), ==, 0);
    test_proc_root = "/proc";
    select_action_child(&view, target);
    g_unsetenv("NIEVES_IMAGE_SOCKET");
    g_unsetenv("NIEVES_APP_SOCKET");
    g_unsetenv("NIEVES_TAB_ID");
    g_assert_true(handle_mon_key(&view, 7, &quit, &next_update));
    g_assert_nonnull(strstr(view.action_message, "only available"));
    server = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    g_assert_cmpint(server, >=, 0);
    address.sun_family = AF_UNIX;
    g_assert_cmpuint(strlen(socket_path), <, sizeof(address.sun_path));
    g_strlcpy(address.sun_path, socket_path, sizeof(address.sun_path));
    g_assert_cmpint(bind(server, (struct sockaddr *)&address, sizeof(address)), ==, 0);
    g_assert_cmpint(listen(server, 4), ==, 0);
    receiver = fork();
    g_assert_cmpint(receiver, >=, 0);
    if (receiver == 0) {
        if (prctl(PR_SET_PDEATHSIG, SIGKILL) != 0 || getppid() == 1) _exit(125);
        for (int attempt = 0; attempt < 2; attempt++) {
            char packet[4096];
            struct pollfd input = {server, POLLIN, 0};
            int acknowledged = attempt == 0;
            int connection;
            ssize_t count;
            if (poll(&input, 1, 5000) <= 0) _exit(1);
            connection = accept(server, NULL, NULL);
            if (connection < 0) _exit(1);
            count = recv(connection, packet, sizeof(packet), 0);
            if (count != (ssize_t)strlen(expected) || memcmp(packet, expected, (size_t)count) != 0) _exit(2);
            if (send(connection, &acknowledged, sizeof(acknowledged), 0) != (ssize_t)sizeof(acknowledged)) _exit(3);
            close(connection);
        }
        _exit(0);
    }
    close(server);
    g_setenv("NIEVES_APP_SOCKET", socket_path, TRUE);
    g_setenv("NIEVES_TAB_ID", tab, TRUE);
    g_assert_true(handle_mon_key(&view, 7, &quit, &next_update));
    g_assert_nonnull(strstr(view.action_message, "sent"));
    g_assert_true(handle_mon_key(&view, 7, &quit, &next_update));
    g_assert_nonnull(strstr(view.action_message, "Could not"));
    g_assert_false(quit);
    g_assert_cmpint(waitpid(receiver, &status, 0), ==, receiver);
    g_assert_true(WIFEXITED(status));
    g_assert_cmpint(WEXITSTATUS(status), ==, 0);
    kill(target, SIGKILL);
    g_assert_cmpint(waitpid(target, &status, 0), ==, target);
    clear_process_selection(&view);
    g_free(view.action_message);
    if (previous_socket != NULL) g_setenv("NIEVES_APP_SOCKET", previous_socket, TRUE);
    else g_unsetenv("NIEVES_APP_SOCKET");
    if (previous_tab != NULL) g_setenv("NIEVES_TAB_ID", previous_tab, TRUE);
    else g_unsetenv("NIEVES_TAB_ID");
    g_unlink(socket_path);
    g_rmdir(directory);
    g_free(previous_socket);
    g_free(previous_tab);
    g_free(directory);
    g_free(socket_path);
    g_free(expected);
    g_free(cwd);
    test_proc_root = previous_root;
}

static pid_t start_clipboard_receiver(const char *path, const char *first, const char *second)
{
    int server = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    struct sockaddr_un address = {0};
    pid_t child;
    g_assert_cmpint(server, >=, 0);
    address.sun_family = AF_UNIX;
    g_assert_cmpuint(strlen(path), <, sizeof(address.sun_path));
    g_strlcpy(address.sun_path, path, sizeof(address.sun_path));
    g_assert_cmpint(bind(server, (struct sockaddr *)&address, sizeof(address)), ==, 0);
    g_assert_cmpint(listen(server, 4), ==, 0);
    child = fork();
    g_assert_cmpint(child, >=, 0);
    if (child == 0) {
        const char *expected[] = {first, second};
        if (prctl(PR_SET_PDEATHSIG, SIGKILL) != 0 || getppid() == 1) _exit(125);
        for (guint index = 0; index < G_N_ELEMENTS(expected); index++) {
            char packet[64], text[8192];
            union { struct cmsghdr alignment; char bytes[CMSG_SPACE(sizeof(int))]; } control = {0};
            struct iovec payload = {packet, sizeof(packet)};
            struct msghdr message = {0};
            struct cmsghdr *header;
            struct pollfd input = {server, POLLIN, 0};
            int descriptor = -1, acknowledged = 1, connection;
            ssize_t count;
            message.msg_iov = &payload;
            message.msg_iovlen = 1;
            message.msg_control = control.bytes;
            message.msg_controllen = sizeof(control.bytes);
            if (poll(&input, 1, 5000) <= 0 || (connection = accept(server, NULL, NULL)) < 0 ||
                recvmsg(connection, &message, 0) != (ssize_t)(37 + sizeof("CLIPBOARD")) ||
                memcmp(packet, "01234567-89ab-4cde-8fab-0123456789ab\nCLIPBOARD", 37 + sizeof("CLIPBOARD")) != 0) _exit(1);
            header = CMSG_FIRSTHDR(&message);
            if (header == NULL || header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS ||
                header->cmsg_len != CMSG_LEN(sizeof(descriptor))) _exit(2);
            memcpy(&descriptor, CMSG_DATA(header), sizeof(descriptor));
            if (lseek(descriptor, 0, SEEK_SET) < 0) _exit(3);
            count = read(descriptor, text, sizeof(text) - 1);
            close(descriptor);
            if (count < 0) _exit(4);
            text[count] = '\0';
            if (strcmp(text, expected[index]) != 0) _exit(5);
            if (send(connection, &acknowledged, sizeof(acknowledged), 0) != (ssize_t)sizeof(acknowledged)) _exit(6);
            close(connection);
        }
        close(server);
        _exit(0);
    }
    close(server);
    return child;
}

static void test_process_clipboard(void)
{
    char *previous_root = test_proc_root;
    char *previous_path = g_strdup(g_getenv("PATH"));
    char *directory = g_build_filename(root, "clipboard-bin", NULL);
    char *program = g_build_filename(directory, "wl-copy", NULL);
    char *output = g_build_filename(root, "clipboard-output", NULL);
    char *socket_path = g_build_filename(root, "clipboard.sock", NULL);
    char *previous_socket = g_strdup(g_getenv("NIEVES_APP_SOCKET"));
    char *previous_tab = g_strdup(g_getenv("NIEVES_TAB_ID"));
    char *previous_native = g_strdup(g_getenv("NIEVES_NATIVE_CLIPBOARD"));
    char *copied = NULL;
    MonView view = {0};
    pid_t child = start_action_child();
    int status;
    fixture(root, "clipboard-bin/wl-copy", "#!/bin/sh\n/bin/cat > \"$NIEVES_TEST_CLIPBOARD\"\n");
    g_assert_cmpint(g_chmod(program, 0700), ==, 0);
    test_proc_root = "/proc";
    select_action_child(&view, child);
    g_setenv("PATH", directory, TRUE);
    g_setenv("NIEVES_TEST_CLIPBOARD", output, TRUE);
    {
        pid_t receiver = start_clipboard_receiver(socket_path, view.selected_pid, view.selected_snapshot->command_quoted);
        g_setenv("NIEVES_APP_SOCKET", socket_path, TRUE);
        g_setenv("NIEVES_TAB_ID", "01234567-89ab-4cde-8fab-0123456789ab", TRUE);
        g_setenv("NIEVES_NATIVE_CLIPBOARD", "1", TRUE);
        g_assert_true(copy_process_text(&view, FALSE));
        g_assert_true(copy_process_text(&view, TRUE));
        g_assert_cmpint(waitpid(receiver, &status, 0), ==, receiver);
        g_assert_true(WIFEXITED(status));
        g_assert_cmpint(WEXITSTATUS(status), ==, 0);
        g_assert_cmpint(g_unlink(socket_path), ==, 0);
        g_unsetenv("NIEVES_NATIVE_CLIPBOARD");
    }
    g_assert_true(copy_process_text(&view, FALSE));
    g_assert_true(g_file_get_contents(output, &copied, NULL, NULL));
    g_assert_cmpstr(copied, ==, view.selected_pid);
    g_clear_pointer(&copied, g_free);
    g_assert_true(copy_process_text(&view, TRUE));
    g_assert_true(g_file_get_contents(output, &copied, NULL, NULL));
    g_assert_cmpstr(copied, ==, view.selected_snapshot->command_quoted);
    g_free(copied);
    view.selected_started++;
    g_assert_false(copy_process_text(&view, TRUE));
    g_assert_nonnull(strstr(view.action_message, "reused"));
    view.selected_started--;
    g_assert_cmpint(g_remove(program), ==, 0);
    g_assert_false(copy_process_text(&view, FALSE));
    g_assert_nonnull(strstr(view.action_message, "No clipboard tool"));
    g_assert_cmpint(kill(child, SIGTERM), ==, 0);
    g_assert_cmpint(waitpid(child, &status, 0), ==, child);
    clear_process_selection(&view);
    g_free(view.action_message);
    if (previous_path != NULL) g_setenv("PATH", previous_path, TRUE);
    else g_unsetenv("PATH");
    g_unsetenv("NIEVES_TEST_CLIPBOARD");
    if (previous_socket != NULL) g_setenv("NIEVES_APP_SOCKET", previous_socket, TRUE);
    else g_unsetenv("NIEVES_APP_SOCKET");
    if (previous_tab != NULL) g_setenv("NIEVES_TAB_ID", previous_tab, TRUE);
    else g_unsetenv("NIEVES_TAB_ID");
    if (previous_native != NULL) g_setenv("NIEVES_NATIVE_CLIPBOARD", previous_native, TRUE);
    else g_unsetenv("NIEVES_NATIVE_CLIPBOARD");
    test_proc_root = previous_root;
    g_free(previous_socket); g_free(previous_tab); g_free(previous_native); g_free(socket_path);
    g_free(previous_path); g_free(directory); g_free(program); g_free(output);
}

static guint visible_offset(const char *text, const char *part)
{
    char *prefix;
    guint width;
    g_assert_nonnull(part);
    prefix = g_strndup(text, part - text);
    width = visible_width(prefix);
    g_free(prefix);
    return width;
}

static void test_process_column_sort(void)
{
    MonView view = {0};
    Process first = {.pid = "10", .owner = "ALPHA", .name = "界alpha", .command = "Alpha command",
                     .percent = 10, .rss_pages = 10, .threads = 1, .ticks = 10, .priority = -1,
                     .nice = -2, .virtual_bytes = 10, .shared_pages = 10, .state = 'D', .has_threads = TRUE};
    Process second = {.pid = "20", .owner = "beta", .name = "界beta", .command = "beta command",
                      .percent = 20, .rss_pages = 20, .threads = 2, .ticks = 20, .priority = 1,
                      .nice = 2, .virtual_bytes = 20, .shared_pages = 20, .state = 'R', .has_threads = TRUE};
    Process *first_pointer = &first, *second_pointer = &second;
    GHashTable *children = g_hash_table_new(g_str_hash, g_str_equal);
    ProcessSort sort = {&view, children};
    char *header, *row;
    g_hash_table_insert(children, first.pid, GUINT_TO_POINTER(1));
    g_hash_table_insert(children, second.pid, GUINT_TO_POINTER(2));
    for (guint column = COLUMN_CPU; column <= COLUMN_STATE; column++) {
        view.sort_column = (ProcessColumn)column;
        view.sort_ascending = TRUE;
        g_assert_cmpint(compare_process_column(&first_pointer, &second_pointer, &sort), <, 0);
        view.sort_ascending = FALSE;
        g_assert_cmpint(compare_process_column(&first_pointer, &second_pointer, &sort), >, 0);
    }
    view.sort_column = COLUMN_PORTS;
    first.first_port = 80;
    second.first_port = 8080;
    view.sort_ascending = TRUE;
    g_assert_cmpint(compare_process_column(&first_pointer, &second_pointer, &sort), <, 0);
    view.sort_ascending = FALSE;
    g_assert_cmpint(compare_process_column(&first_pointer, &second_pointer, &sort), >, 0);
    second.first_port = 0;
    g_assert_cmpint(compare_process_column(&first_pointer, &second_pointer, &sort), <, 0);
    second.first_port = 8080;
    second.ports_denied = TRUE;
    g_assert_cmpint(compare_process_column(&first_pointer, &second_pointer, &sort), <, 0);
    view.sort_ascending = TRUE;
    g_assert_cmpint(compare_process_column(&first_pointer, &second_pointer, &sort), <, 0);
    second.ports_denied = FALSE;
    view.sort_column = COLUMN_CPU;
    second.percent = first.percent;
    g_assert_cmpint(compare_process_column(&first_pointer, &second_pointer, &sort), <, 0);
    second.percent = 20;
    view.sort_column = COLUMN_USER;
    second.owner = "alpha";
    g_assert_cmpint(compare_process_column(&first_pointer, &second_pointer, &sort), <, 0);
    second.owner = "beta";
    apply_process_sort(&view, COLUMN_NAME);
    g_assert_true(view.sort_ascending);
    apply_process_sort(&view, COLUMN_NAME);
    g_assert_false(view.sort_ascending);
    apply_process_sort(&view, COLUMN_RAM);
    g_assert_false(view.sort_ascending);
    view.sort_column = COLUMN_CPU;
    move_process_selection(&view, -1, FALSE);
    g_assert_cmpuint(view.selected_column, ==, COLUMN_CPU + 1);
    move_process_selection(&view, -1, FALSE);
    g_assert_cmpuint(view.selected_column, ==, COLUMN_NAME + 1);
    view.selected_column = COLUMN_PID + 1;
    move_process_selection(&view, -1, FALSE);
    g_assert_cmpuint(view.selected_column, ==, COLUMN_PID + 1);
    move_process_selection(&view, -1, TRUE);
    g_assert_cmpuint(view.selected_column, ==, COLUMN_COMMAND + 1);
    move_process_selection(&view, 1, FALSE);
    g_assert_cmpuint(view.selected_column, ==, COLUMN_COMMAND + 1);
    move_process_selection(&view, 1, TRUE);
    g_assert_cmpuint(view.selected_column, ==, COLUMN_PID + 1);
    view.selected_column = 0;
    header = process_row(&view, &theme, 160, NULL, 0, 100, 4096);
    row = process_row(&view, &theme, 160, &first, 1, 100, 4096);
    g_assert_cmpuint(visible_width(header), ==, 160);
    g_assert_cmpuint(visible_width(row), ==, 160);
    g_assert_cmpuint(visible_offset(header, strstr(header, "NAME")), ==, 17);
    g_assert_cmpuint(visible_offset(row, strstr(row, "界alpha")), ==, 17);
    g_assert_cmpuint(visible_offset(header, strstr(header, "CPU▼")), ==, 32);
    g_assert_cmpuint(visible_offset(row, strstr(row, "█")), ==, 32);
    g_assert_cmpuint(visible_offset(header, strstr(header, "COMMAND")), ==, 81);
    g_assert_cmpuint(visible_offset(row, strstr(row, "Alpha command")), ==, 81);
    g_free(header); g_free(row);
    view.sort_column = COLUMN_CHILDREN;
    header = process_row(&view, &theme, 160, NULL, 0, 100, 4096);
    g_assert_nonnull(strstr(header, "CHILDREN\033[0m▼"));
    g_free(header);
    view.process_header_row = 3;
    view.process_header_x = 3;
    view.process_header_width = 116;
    g_assert_false(process_mouse_click(&view, 3, 4));
    g_assert_false(process_mouse_click(&view, 10, 3));
    g_assert_true(process_mouse_click(&view, 3, 3));
    g_assert_cmpint(view.sort_column, ==, COLUMN_PID);
    g_assert_true(view.sort_ascending);
    g_assert_true(process_mouse_click(&view, 3, 3));
    g_assert_false(view.sort_ascending);
    view.sort_column = COLUMN_CHILDREN;
    g_assert_true(process_mouse_click(&view, 83, 3));
    g_assert_cmpint(view.sort_column, ==, COLUMN_CHILDREN);
    g_assert_true(view.sort_ascending);
    view.selected_column = 0;
    g_assert_false(handle_mon_sequence(&view, "\033[A"));
    g_assert_false(handle_mon_sequence(&view, "\033[B"));
    g_assert_cmpuint(view.selected_column, ==, 0);
    g_assert_true(handle_mon_sequence(&view, "\033[Z"));
    g_assert_cmpuint(view.selected_column, ==, COLUMN_CHILDREN + 1);
    g_assert_true(handle_mon_sequence(&view, "\033[Z"));
    g_assert_cmpuint(view.selected_column, ==, COLUMN_THREADS + 1);
    {
        gboolean quit = FALSE;
        gint64 next_update = 0;
        view.selected_column = 0;
        g_assert_true(handle_mon_key(&view, '\t', &quit, &next_update));
        g_assert_cmpuint(view.selected_column, ==, COLUMN_PID + 1);
        g_assert_false(handle_mon_key(&view, 'o', &quit, &next_update));
        g_assert_true(handle_mon_key(&view, 27, &quit, &next_update));
        g_assert_false(quit);
        g_assert_cmpuint(view.selected_column, ==, 0);
        g_assert_false(handle_mon_key(&view, 27, &quit, &next_update));
        g_assert_true(quit);
    }
    view.selected_column = COLUMN_CPU + 1;
    view.sort_column = COLUMN_CPU;
    toggle_process_detail(&view);
    g_assert_cmpint(view.sort_column, ==, COLUMN_CPU_PERCENT);
    g_assert_cmpuint(view.selected_column, ==, COLUMN_CPU_PERCENT + 1);
    toggle_process_detail(&view);
    g_assert_cmpint(view.sort_column, ==, COLUMN_CPU);
    g_assert_cmpuint(view.selected_column, ==, COLUMN_CPU + 1);
    g_hash_table_unref(children);
}

static void test_theme_and_tty(void)
{
    int master, slave, saved;
    char buffer[1024];
    ssize_t length;
    Theme loaded;
    char *config = g_build_filename(root, "colors.conf", NULL);
    g_assert_true(g_file_set_contents(config, "mon_label_color=blue\nmon_ok_color=cyan\n"
                                     "mon_warn_color=magenta\nmon_crit_color=red\nmon_command_background=blue\n"
                                     "mon_command_exe_color=white\nmon_command_option_color=cyan\nmon_command_value_color=yellow\n"
                                     "mon_metadata_color=magenta\n", -1, NULL));
    theme_load(&loaded, config);
    g_assert_cmpstr(loaded.mon_label_color, ==, "blue");
    g_assert_cmpstr(loaded.mon_ok_color, ==, "cyan");
    g_assert_true(theme_save_profile(&loaded, "monitor"));
    g_setenv("NIEVES_PROFILE", "monitor", TRUE);
    theme_load(&loaded, config);
    g_unsetenv("NIEVES_PROFILE");
    g_assert_cmpstr(loaded.mon_warn_color, ==, "magenta");
    g_assert_cmpstr(loaded.mon_crit_color, ==, "red");
    g_assert_cmpstr(loaded.mon_command_background, ==, "blue");
    g_assert_cmpstr(loaded.mon_command_exe_color, ==, "white");
    g_assert_cmpstr(loaded.mon_command_option_color, ==, "cyan");
    g_assert_cmpstr(loaded.mon_command_value_color, ==, "yellow");
    g_assert_cmpstr(loaded.mon_metadata_color, ==, "magenta");
    {
        Process display = {.command_quoted = "'/path to/bin' '--lang=en-US-0123456789'"};
        g_autoptr(GPtrArray) rows = g_ptr_array_new_with_free_func(g_free);
        add_command_rows(rows, &display, &loaded, 24);
        g_assert_cmpuint(rows->len, ==, 3);
        g_assert_nonnull(strstr(g_ptr_array_index(rows, 0), "\033[37m/path to/bin"));
        g_assert_nonnull(strstr(g_ptr_array_index(rows, 1), "\033[36m--lang\033[33m=en-US"));
        for (guint index = 0; index < rows->len; index++) {
            const char *row = g_ptr_array_index(rows, index);
            g_assert_true(g_str_has_prefix(row, "┊     \033[44m"));
            g_assert_true(g_str_has_suffix(row, "\033[0m"));
            g_assert_cmpuint(visible_width(row), <=, 24);
        }
        g_ptr_array_set_size(rows, 0);
        add_wrapped_detail(rows, "CWD      /long/path/with spaces", 16, TRUE, loaded.mon_metadata_color);
        g_assert_cmpuint(rows->len, >, 1);
        for (guint index = 0; index < rows->len; index++) {
            const char *row = g_ptr_array_index(rows, index);
            g_assert_true(g_str_has_prefix(row, "┊     \033[35m"));
            g_assert_true(g_str_has_suffix(row, "\033[0m"));
            g_assert_cmpuint(visible_width(row), <=, 16);
        }
    }
    master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0 || grantpt(master) != 0 || unlockpt(master) != 0) {
        if (master >= 0) close(master);
        g_test_skip("No hay pseudoterminal disponible");
        g_free(config);
        return;
    }
    slave = open(ptsname(master), O_RDWR | O_NOCTTY);
    g_assert_cmpint(slave, >=, 0);
    fflush(stdout);
    saved = dup(STDOUT_FILENO);
    g_assert_cmpint(dup2(slave, STDOUT_FILENO), >=, 0);
    label(&loaded, "CPU");
    bar(&loaded, 59.9, TRUE);
    bar(&loaded, 60.0, TRUE);
    bar(&loaded, 60.1, TRUE);
    bar(&loaded, 85.0, TRUE);
    bar(&loaded, 85.1, TRUE);
    fflush(stdout);
    g_assert_cmpint(dup2(saved, STDOUT_FILENO), >=, 0);
    close(saved);
    close(slave);
    length = read(master, buffer, sizeof(buffer) - 1);
    g_assert_cmpint(length, >, 0);
    buffer[length] = '\0';
    g_assert_nonnull(strstr(buffer, "\033[34mCPU"));
    g_assert_nonnull(strstr(buffer, "\033[36m 59.9%"));
    g_assert_nonnull(strstr(buffer, "\033[36m 60.0%"));
    g_assert_nonnull(strstr(buffer, "\033[35m 60.1%"));
    g_assert_nonnull(strstr(buffer, "\033[35m 85.0%"));
    g_assert_nonnull(strstr(buffer, "\033[31m 85.1%"));
    g_assert_cmpstr(temperature_color(&loaded, 74.9), ==, "36");
    g_assert_cmpstr(temperature_color(&loaded, 75.0), ==, "35");
    g_assert_cmpstr(temperature_color(&loaded, 85.0), ==, "35");
    g_assert_cmpstr(temperature_color(&loaded, 85.1), ==, "31");
    close(master);
    g_free(config);
}

static void test_json(void)
{
    Memory memory = {.total = 2048, .has_total = TRUE};
    MonGpu gpu = {.name = "card0", .busy = 42, .has_busy = TRUE};
    GPtrArray *gpus = g_ptr_array_new();
    JsonParser *parser = json_parser_new();
    JsonObject *root_object, *memory_object, *gpu_object;
    FILE *output;
    char *text;
    int saved;
    g_ptr_array_add(gpus, &gpu);
    output = capture_start(&saved);
    mon_json_print(FALSE, 0, &memory, gpus);
    text = capture_end(output, saved);
    g_assert_true(json_parser_load_from_data(parser, text, -1, NULL));
    root_object = json_node_get_object(json_parser_get_root(parser));
    g_assert_cmpint(json_object_get_int_member(root_object, "version"), ==, 1);
    g_assert_true(JSON_NODE_HOLDS_NULL(json_object_get_member(root_object, "cpu_percent")));
    memory_object = json_object_get_object_member(root_object, "memory");
    g_assert_cmpint(json_object_get_int_member(memory_object, "total_bytes"), ==, 2048);
    g_assert_true(JSON_NODE_HOLDS_NULL(json_object_get_member(memory_object, "available_bytes")));
    gpu_object = json_array_get_object_element(json_object_get_array_member(root_object, "gpus"), 0);
    g_assert_cmpint(json_object_get_int_member(gpu_object, "busy_percent"), ==, 42);
    g_assert_true(JSON_NODE_HOLDS_NULL(json_object_get_member(gpu_object, "temperature_celsius")));
    g_free(text); g_object_unref(parser); g_ptr_array_unref(gpus);
    {
        char *empty = g_dir_make_tmp("nieves-mon-json-XXXXXX", NULL);
        char *original_proc = test_proc_root, *original_sys = test_sys_root;
        char *arguments[] = {"mon", "--json", NULL};
        g_assert_nonnull(empty);
        test_proc_root = empty; test_sys_root = empty;
        output = capture_start(&saved);
        g_assert_cmpint(mon_run(2, arguments, &theme), ==, 0);
        text = capture_end(output, saved);
        parser = json_parser_new();
        g_assert_true(json_parser_load_from_data(parser, text, -1, NULL));
        root_object = json_node_get_object(json_parser_get_root(parser));
        g_assert_true(JSON_NODE_HOLDS_NULL(json_object_get_member(root_object, "cpu_percent")));
        g_assert_true(JSON_NODE_HOLDS_NULL(json_object_get_member(root_object, "gpus")));
        memory_object = json_object_get_object_member(root_object, "memory");
        g_assert_true(JSON_NODE_HOLDS_NULL(json_object_get_member(memory_object, "total_bytes")));
        test_proc_root = original_proc; test_sys_root = original_sys;
        g_object_unref(parser); g_free(text); g_rmdir(empty); g_free(empty);
    }
    {
        char *arguments[] = {"mon", "--json", "cpu", NULL};
        output = capture_start(&saved);
        g_assert_cmpint(mon_run(3, arguments, &theme), ==, 2);
        text = capture_end(output, saved);
        parser = json_parser_new();
        g_assert_true(json_parser_load_from_data(parser, text, -1, NULL));
        root_object = json_node_get_object(json_parser_get_root(parser));
        g_assert_cmpint(json_object_get_int_member(root_object, "version"), ==, 1);
        g_assert_cmpint(json_object_get_int_member(root_object, "code"), ==, 2);
        g_assert_nonnull(json_object_get_string_member(root_object, "error"));
        g_object_unref(parser); g_free(text);
    }
}

static void test_arguments(void)
{
    char *unknown[] = {"mon", "unknown", NULL};
    char *invalid[] = {"mon", "-t", "-1", NULL};
    char *extra[] = {"mon", "cpu", "extra", NULL};
    char *proc_extra[] = {"mon", "proc", "extra", NULL};
    char *help[] = {"mon", "-h", NULL};
    char *navigation[] = {"mon", "--keys", NULL};
    char *retired[] = {"mon", "-h", "-n", NULL};
    char *once[] = {"mon", "-1", NULL};
    char *once_long[] = {"mon", "--once", NULL};
    FILE *output;
    int saved;
    char *text;
    g_assert_cmpint(mon_run(2, unknown, &theme), ==, 2);
    g_assert_cmpint(mon_run(3, invalid, &theme), ==, 2);
    g_assert_cmpint(mon_run(3, extra, &theme), ==, 2);
    g_assert_cmpint(mon_run(3, proc_extra, &theme), ==, 2);
    output = capture_start(&saved);
    g_assert_cmpint(mon_run(2, help, &theme), ==, 0);
    text = capture_end(output, saved);
    g_assert_nonnull(strstr(text, "mon cpu"));
    g_assert_nonnull(strstr(text, "mon --keys"));
    g_assert_nonnull(strstr(text, "proc"));
    g_assert_null(strstr(text, "Ctrl+T"));
    g_free(text);
    output = capture_start(&saved);
    g_assert_cmpint(mon_run(2, navigation, &theme), ==, 0);
    text = capture_end(output, saved);
    g_assert_nonnull(strstr(text, "Ctrl+T"));
    g_free(text);
    g_assert_cmpint(mon_run(3, retired, &theme), ==, 2);
    output = capture_start(&saved);
    g_assert_cmpint(mon_run(2, once, &theme), ==, 0);
    text = capture_end(output, saved);
    g_assert_null(strchr(text, '\033'));
    g_free(text);
    output = capture_start(&saved);
    g_assert_cmpint(mon_run(2, once_long, &theme), ==, 0);
    text = capture_end(output, saved);
    g_assert_null(strchr(text, '\033'));
    g_free(text);
}

static void test_network(void)
{
    MonView view = {.panel = PANEL_NET};
    char *arguments[] = {"mon", "net", NULL};
    FILE *output;
    int saved;
    char *text;
    fixture(test_proc_root, "net/dev", "Inter-| Receive | Transmit\n eth0: 1000 2 3 0 0 0 0 0 2000 4 5 0 0 0 0 0\n");
    fixture(test_proc_root, "net/tcp", " 0: 0100007F:1F90 0100007F:0035 01\n");
    fixture(test_proc_root, "net/tcp6", "");
    fixture(test_sys_root, "class/net/eth0/operstate", "up\n");
    sample_network(&view);
    g_assert_cmpuint(view.extra_lines->len, ==, 3);
    g_assert_nonnull(strstr(g_ptr_array_index(view.extra_lines, 1), "eth0"));
    g_assert_nonnull(strstr(g_ptr_array_index(view.extra_lines, 1), "up"));
    g_assert_nonnull(strstr(g_ptr_array_index(view.extra_lines, 2), "TCP established: 1"));
    view.extra_time -= G_USEC_PER_SEC;
    fixture(test_proc_root, "net/dev", "eth0: 2000 2 3 0 0 0 0 0 4000 4 5 0 0 0 0 0\n");
    sample_network(&view);
    text = g_ptr_array_index(view.extra_lines, 1);
    g_assert_null(strstr(text, "          -"));
    view_free(&view);
    output = capture_start(&saved);
    g_assert_cmpint(mon_run(2, arguments, &theme), ==, 0);
    text = capture_end(output, saved);
    g_assert_nonnull(strstr(text, "eth0"));
    g_assert_null(strchr(text, '\033'));
    g_free(text);
}

static void test_language(void)
{
    char *path = g_build_filename(test_proc_root, "mon-language.ini", NULL);
    char *help[] = {"mon", "-h", NULL};
    FILE *output;
    int saved;
    char *text;
    fixture(test_proc_root, "mon-language.ini", "[mon]\nhelp=Ayuda personalizada\\nSegunda línea\nnet_title=Red\n");
    g_setenv("NIEVES_MON_LANGUAGE_FILE", path, TRUE);
    output = capture_start(&saved);
    g_assert_cmpint(mon_run(2, help, &theme), ==, 0);
    text = capture_end(output, saved);
    g_assert_nonnull(strstr(text, "Ayuda personalizada\nSegunda línea"));
    g_assert_cmpstr(MON_TEXT_NET_TITLE, ==, "Red");
    g_assert_cmpstr(MON_TEXT_DISK_TITLE, ==, "Disks and filesystems");
    g_free(text);
    g_unsetenv("NIEVES_MON_LANGUAGE_FILE");
    mon_language_load();
    g_free(path);
}

static void test_extra_views(void)
{
    MonView view = {.panel = PANEL_DISK};
    char *fd_directory, *fd_path, *text;
    char *disk[] = {"mon", "disk", NULL};
    char *temp[] = {"mon", "temp", NULL};
    char *port[] = {"mon", "port", NULL};
    FILE *output;
    int saved;
    gboolean found = FALSE;
    fixture(test_proc_root, "diskstats", "8 0 sda 10 0 100 50 20 0 200 100 0 0 0\n");
    fixture(test_proc_root, "self/mounts", "/dev/sda /tmp ext4 rw 0 0\n");
    sample_disk(&view);
    view.extra_time -= G_USEC_PER_SEC;
    fixture(test_proc_root, "diskstats", "8 0 sda 20 0 120 70 30 0 240 130 0 0 0\n");
    sample_disk(&view);
    g_assert_nonnull(strstr(g_ptr_array_index(view.extra_lines, 1), "sda"));
    g_assert_nonnull(strstr(g_ptr_array_index(view.extra_lines, 1), "2.0"));
    g_assert_nonnull(strstr(g_ptr_array_index(view.extra_lines, 1), "3.0"));
    g_assert_nonnull(strstr(g_ptr_array_index(view.extra_lines, 3), "/tmp"));
    view_free(&view);
    memset(&view, 0, sizeof(view));
    view.panel = PANEL_TEMP;
    fixture(test_sys_root, "class/hwmon/hwmon98/name", "test-sensors\n");
    fixture(test_sys_root, "class/hwmon/hwmon98/temp1_input", "-5000\n");
    fixture(test_sys_root, "class/hwmon/hwmon98/fan1_input", "1234\n");
    fixture(test_sys_root, "class/thermal/thermal_zone98/type", "test-zone\n");
    fixture(test_sys_root, "class/thermal/thermal_zone98/temp", "43000\n");
    sample_temperature(&view);
    for (guint index = 0; index < view.extra_lines->len; index++) {
        const char *line = g_ptr_array_index(view.extra_lines, index);
        if (strstr(line, "test-sensors temp1: -5.0 C")) found = TRUE;
    }
    g_assert_true(found);
    text = render_frame(&view, &theme, 80, 24);
    g_assert_nonnull(strstr(text, "test-sensors"));
    g_assert_nonnull(strstr(text, "NIEVES MON"));
    g_assert_nonnull(strstr(text, "╭─ Temperatures"));
    g_assert_nonnull(strstr(text, "╰"));
    g_free(text);
    {
        const guint widths[] = {40, 60, 80, 120};
        for (guint panel = PANEL_NET; panel <= PANEL_PORT; panel++) {
            view.panel = panel;
            for (guint width_index = 0; width_index < G_N_ELEMENTS(widths); width_index++) {
                char **rows;
                guint width = widths[width_index];
                text = render_frame(&view, &theme, width, 24);
                rows = g_strsplit(text + strlen("\033[H"), "\r\n", -1);
                g_assert_cmpuint(g_strv_length(rows), ==, 24);
                for (guint row = 0; row < 24; row++) g_assert_cmpuint(visible_width(rows[row]), ==, width);
                if (width >= 60) {
                    g_assert_nonnull(strstr(text, "╭"));
                    g_assert_nonnull(strstr(text, "╰"));
                } else g_assert_null(strstr(text, "╭"));
                g_strfreev(rows);
                g_free(text);
            }
        }
    }
    view_free(&view);
    process_stat("17890", "port-owner", 1, 10, 123);
    fixture(test_proc_root, "net/tcp", " 0: 0100007F:1F90 00000000:0000 0A 00000000:00000000 00:00000000 00000000 1000 0 987654\n");
    fd_directory = g_build_filename(test_proc_root, "17890", "fd", NULL);
    g_assert_cmpint(g_mkdir_with_parents(fd_directory, 0700), ==, 0);
    fd_path = g_build_filename(fd_directory, "4", NULL);
    g_assert_cmpint(symlink("socket:[987654]", fd_path), ==, 0);
    g_free(fd_path);
    fd_path = g_build_filename(fd_directory, "5", NULL);
    g_assert_cmpint(symlink("socket:[987654]", fd_path), ==, 0);
    g_free(fd_path); g_free(fd_directory);
    for (guint index = 0; index < 3; index++) {
        char **arguments = index == 0 ? disk : index == 1 ? temp : port;
        output = capture_start(&saved);
        g_assert_cmpint(mon_run(2, arguments, &theme), ==, 0);
        text = capture_end(output, saved);
        g_assert_null(strchr(text, '\033'));
        if (index == 0) g_assert_nonnull(strstr(text, "sda"));
        if (index == 1) g_assert_nonnull(strstr(text, "test-sensors"));
        if (index == 2) {
            g_assert_nonnull(strstr(text, "127.0.0.1:8080"));
            g_assert_nonnull(strstr(text, "17890 port-owner"));
            g_assert_null(strstr(text, "17890 port-owner, 17890 port-owner"));
            g_assert_nonnull(strstr(text, "TCP traffic (approximate); UDP: unavailable"));
        }
        g_free(text);
    }
}

static void test_system_and_top(void)
{
    char *top[] = {"mon", "--top", "1", NULL};
    char *top_default[] = {"mon", "-t", NULL};
    char *proc[] = {"mon", "proc", NULL};
    FILE *output;
    int saved;
    char *text, **lines;
    fixture(test_proc_root, "uptime", "273600.00 0.00\n");
    process_stat("10", "parent", 1, 10, 123);
    process_stat("11", "child", 10, 10, 456);
    for (guint index = 0; index < 12; index++) {
        char *pid = g_strdup_printf("%u", 20000 + index);
        process_stat(pid, "extra-process", 1, 10, 123);
        g_free(pid);
    }
    fixture(test_proc_root, "10/status", "Threads:\t2\n");
    fixture(test_proc_root, "11/status", "Threads:\t1\n");
    output = capture_start(&saved);
    print_system(&theme);
    text = capture_end(output, saved);
    g_assert_nonnull(strstr(text, "uptime 3d 4h 0m"));
    g_assert_nonnull(strstr(text, "processes"));
    g_free(text);
    output = capture_start(&saved);
    g_assert_cmpint(mon_run(3, top, &theme), ==, 0);
    text = capture_end(output, saved);
    lines = g_strsplit(text, "\n", -1);
    g_assert_cmpuint(g_strv_length(lines), ==, 3);
    g_assert_null(strchr(text, '\033'));
    g_strfreev(lines);
    g_free(text);
    output = capture_start(&saved);
    g_assert_cmpint(mon_run(2, proc, &theme), ==, 0);
    text = capture_end(output, saved);
    g_assert_nonnull(strstr(text, "parent"));
    g_assert_nonnull(strstr(text, "child"));
    g_assert_null(strchr(text, '\033'));
    lines = g_strsplit(text, "\n", -1);
    g_assert_cmpuint(g_strv_length(lines), >=, 16);
    g_strfreev(lines);
    g_free(text);
    output = capture_start(&saved);
    g_assert_cmpint(mon_run(2, top_default, &theme), ==, 0);
    text = capture_end(output, saved);
    g_assert_nonnull(strstr(text, "NAME"));
    g_assert_nonnull(strstr(text, "child"));
    g_free(text);
}

static char *read_until(int descriptor, const char *marker, gint64 timeout)
{
    GString *output = g_string_new(NULL);
    gint64 deadline = g_get_monotonic_time() + timeout;
    while (strstr(output->str, marker) == NULL) {
        gint64 remaining = deadline - g_get_monotonic_time();
        struct pollfd poll_descriptor = {descriptor, POLLIN, 0};
        char buffer[4096];
        ssize_t length;
        if (remaining <= 0 || poll(&poll_descriptor, 1, (int)((remaining + 999) / 1000)) <= 0) break;
        length = read(descriptor, buffer, sizeof(buffer));
        if (length <= 0) break;
        g_string_append_len(output, buffer, length);
    }
    return g_string_free(output, FALSE);
}

static void test_killport(void)
{
    struct sockaddr_in address = {.sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK)};
    socklen_t address_length = sizeof(address);
    char *saved_root = test_proc_root;
    char *port;
    int listener = socket(AF_INET, SOCK_STREAM, 0), status;
    pid_t service, second_service;
    g_assert_cmpint(listener, >=, 0);
    g_assert_cmpint(bind(listener, (struct sockaddr *)&address, sizeof(address)), ==, 0);
    g_assert_cmpint(listen(listener, 1), ==, 0);
    g_assert_cmpint(getsockname(listener, (struct sockaddr *)&address, &address_length), ==, 0);
    port = g_strdup_printf("%u", ntohs(address.sin_port));
    service = fork();
    g_assert_cmpint(service, >=, 0);
    if (service == 0) {
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        for (;;) pause();
    }
    second_service = fork();
    g_assert_cmpint(second_service, >=, 0);
    if (second_service == 0) {
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        for (;;) pause();
    }
    close(listener);
    test_proc_root = "/proc";
    for (guint attempt = 0; attempt < 3; attempt++) {
        int master = posix_openpt(O_RDWR | O_NOCTTY), slave;
        pid_t command;
        char *text;
        g_assert_cmpint(master, >=, 0);
        g_assert_cmpint(grantpt(master), ==, 0);
        g_assert_cmpint(unlockpt(master), ==, 0);
        slave = open(ptsname(master), O_RDWR | O_NOCTTY);
        g_assert_cmpint(slave, >=, 0);
        command = fork();
        g_assert_cmpint(command, >=, 0);
        if (command == 0) {
            char *arguments[] = {"killport", port, NULL};
            int result;
            close(master);
            if (dup2(slave, STDIN_FILENO) < 0 || dup2(slave, STDOUT_FILENO) < 0 || dup2(slave, STDERR_FILENO) < 0) _exit(125);
            close(slave);
            result = killport_run(2, arguments, &theme);
            _exit(result);
        }
        close(slave);
        text = read_until(master, attempt == 0 ? "varios procesos" : "[s/N]", 8000000);
        g_assert_nonnull(strstr(text, attempt == 0 ? "varios procesos" : "[s/N]"));
        g_free(text);
        if (attempt != 0) g_assert_cmpint(write(master, attempt == 1 ? "n\n" : "s\n", 2), ==, 2);
        g_assert_cmpint(waitpid(command, &status, 0), ==, command);
        g_assert_true(WIFEXITED(status));
        g_assert_cmpint(WEXITSTATUS(status), ==, attempt == 0 ? 1 : 0);
        close(master);
        if (attempt == 0) {
            g_assert_cmpint(kill(second_service, SIGTERM), ==, 0);
            g_assert_cmpint(waitpid(second_service, &status, 0), ==, second_service);
        }
        if (attempt < 2) g_assert_cmpint(waitpid(service, &status, WNOHANG), ==, 0);
    }
    g_assert_cmpint(waitpid(service, &status, 0), ==, service);
    g_assert_true(WIFSIGNALED(status));
    g_assert_cmpint(WTERMSIG(status), ==, SIGTERM);
    test_proc_root = saved_root;
    g_free(port);
}

static void test_interactive_refresh(void)
{
    const char *commands[] = {"mon\r", "mon cpu\r", "mon gpu\r", "mon mm\r", "mon -t 2\r"};
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    int slave;
    pid_t child;
    char *text;
    guint index;
    struct winsize size = {30, 120, 0, 0};
    g_assert_cmpint(master, >=, 0);
    g_assert_cmpint(grantpt(master), ==, 0);
    g_assert_cmpint(unlockpt(master), ==, 0);
    slave = open(ptsname(master), O_RDWR | O_NOCTTY);
    g_assert_cmpint(slave, >=, 0);
    g_assert_cmpint(ioctl(slave, TIOCSWINSZ, &size), ==, 0);
    child = fork();
    g_assert_cmpint(child, >=, 0);
    if (child == 0) {
        close(master);
        if (setsid() < 0 || ioctl(slave, TIOCSCTTY, 0) < 0 || tcsetpgrp(slave, getpgrp()) < 0 ||
            dup2(slave, STDIN_FILENO) < 0 || dup2(slave, STDOUT_FILENO) < 0 ||
            dup2(slave, STDERR_FILENO) < 0) _exit(125);
        if (slave > STDERR_FILENO) close(slave);
        execl(g_getenv("NIEVES_TEST_SHELL"), "nieves-shell", (char *)NULL);
        _exit(127);
    }
    close(slave);
    text = read_until(master, "\033[?2004h", 5000000);
    g_assert_nonnull(strstr(text, "\033[?2004h"));
    g_free(text);
    for (index = 0; index < G_N_ELEMENTS(commands); index++) {
        gint64 started, elapsed;
        g_assert_cmpint(write(master, commands[index], strlen(commands[index])), ==, (ssize_t)strlen(commands[index]));
        text = read_until(master, "\033[H", 5000000);
        g_assert_nonnull(strstr(text, "\033[?1049h"));
        g_assert_null(strstr(text, "\033[2J"));
        g_free(text);
        started = g_get_monotonic_time();
        text = read_until(master, "\033[H", 3000000);
        elapsed = g_get_monotonic_time() - started;
        g_assert_nonnull(strstr(text, "\033[H"));
        g_assert_null(strstr(text, "\033[2J"));
        g_assert_cmpint(elapsed, >=, 500000);
        g_assert_cmpint(elapsed, <, 2500000);
        g_free(text);
        g_assert_cmpint(write(master, "\003", 1), ==, 1);
        text = read_until(master, "\033[?2004h", 5000000);
        g_assert_nonnull(strstr(text, "\033[?25h\033[?1049l"));
        g_assert_nonnull(strstr(text, "\033[?2004h"));
        g_free(text);
    }
    g_assert_cmpint(write(master, "help\r", 5), ==, 5);
    text = read_until(master, "Comandos internos:", 5000000);
    g_assert_nonnull(strstr(text, "Nieves shell commands:"));
    g_free(text);
    g_assert_cmpint(write(master, "exit\r", 5), ==, 5);
    close(master);
    g_assert_cmpint(waitpid(child, NULL, 0), ==, child);
}

static void test_extra_interactive(void)
{
    static const char *names[] = {"net", "disk", "temp", "port", "proc"};
    static const char *titles[] = {"Network interfaces", "Disks and filesystems",
                                   "Temperatures, fans and batteries", "Ports and TCP traffic", "Processes"};
    for (guint index = 0; index < G_N_ELEMENTS(names); index++) {
        int master = posix_openpt(O_RDWR | O_NOCTTY), slave, status;
        struct winsize size = {24, 80, 0, 0};
        pid_t child;
        char *text;
        g_assert_cmpint(master, >=, 0);
        g_assert_cmpint(grantpt(master), ==, 0);
        g_assert_cmpint(unlockpt(master), ==, 0);
        slave = open(ptsname(master), O_RDWR | O_NOCTTY);
        g_assert_cmpint(slave, >=, 0);
        g_assert_cmpint(ioctl(slave, TIOCSWINSZ, &size), ==, 0);
        child = fork();
        g_assert_cmpint(child, >=, 0);
        if (child == 0) {
            char *arguments[] = {"mon", (char *)names[index], NULL};
            int result;
            close(master);
            if (dup2(slave, STDIN_FILENO) < 0 || dup2(slave, STDOUT_FILENO) < 0) _exit(125);
            if (slave > STDERR_FILENO) close(slave);
            result = mon_run(2, arguments, &theme);
            _exit(result);
        }
        close(slave);
        text = read_until(master, index + 1 == G_N_ELEMENTS(names) ? "Processes" : "interval", 5000000);
        g_assert_nonnull(strstr(text, titles[index]));
        g_assert_nonnull(strstr(text, "\033[?1049h"));
        g_free(text);
        g_assert_cmpint(write(master, "\033[B q", 5), ==, 5);
        text = read_until(master, "\033[?1049l", 5000000);
        g_assert_nonnull(strstr(text, "\033[?25h\033[?1049l"));
        g_free(text);
        g_assert_cmpint(waitpid(child, &status, 0), ==, child);
        g_assert_true(WIFEXITED(status));
        g_assert_cmpint(WEXITSTATUS(status), ==, 0);
        close(master);
    }
}

static void test_live_data(void)
{
    char *arguments[] = {"mon", "mm", NULL};
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    int slave, status;
    pid_t child;
    char *text;
    fixture(test_proc_root, "meminfo", "MemTotal: 1000 kB\nMemAvailable: 500 kB\nSwapTotal: 0 kB\n");
    g_assert_cmpint(master, >=, 0);
    g_assert_cmpint(grantpt(master), ==, 0);
    g_assert_cmpint(unlockpt(master), ==, 0);
    slave = open(ptsname(master), O_RDWR | O_NOCTTY);
    g_assert_cmpint(slave, >=, 0);
    child = fork();
    g_assert_cmpint(child, >=, 0);
    if (child == 0) {
        int result;
        close(master);
        if (dup2(slave, STDIN_FILENO) < 0 || dup2(slave, STDOUT_FILENO) < 0) _exit(125);
        if (slave > STDERR_FILENO) close(slave);
        result = mon_run(2, arguments, &theme);
        _exit(result);
    }
    close(slave);
    text = read_until(master, "50%", 3000000);
    g_assert_nonnull(strstr(text, "50%"));
    g_free(text);
    fixture(test_proc_root, "meminfo", "MemTotal: 1000 kB\nMemAvailable: 250 kB\nSwapTotal: 0 kB\n");
    text = read_until(master, "75%", 3000000);
    g_assert_nonnull(strstr(text, "75%"));
    g_free(text);
    g_assert_cmpint(kill(child, SIGINT), ==, 0);
    text = read_until(master, "\033[?1049l", 3000000);
    g_assert_nonnull(strstr(text, "\033[?1049l"));
    g_assert_nonnull(strstr(text, "\033[?1000l\033[?1006l"));
    g_free(text);
    g_assert_cmpint(waitpid(child, &status, 0), ==, child);
    g_assert_true(WIFEXITED(status));
    g_assert_cmpint(WEXITSTATUS(status), ==, 130);
    close(master);
}

static void test_sensors_and_frame(void)
{
    MonView view = {0};
    GString *statistics = g_string_new("cpu 100 0 0 100 0 0 0 0\n");
    GPtrArray *batteries;
    FILE *output;
    int saved;
    char *once[] = {"mon", "-1", NULL};
    double temperature;
    char *frame, *path;
    guint index;
    fixture(test_sys_root, "class/drm/card0/device/gpu_busy_percent", "70\n");
    fixture(test_sys_root, "class/drm/card0/device/mem_info_vram_used", "536870912\n");
    fixture(test_sys_root, "class/drm/card0/device/mem_info_vram_total", "1073741824\n");
    path = g_build_filename(test_sys_root, "class/drm/card0/device/driver", NULL);
    if (!g_file_test(path, G_FILE_TEST_IS_SYMLINK)) g_assert_cmpint(symlink("/drivers/amdgpu", path), ==, 0);
    g_free(path);
    g_assert_true(cpu_list_contains("0-3,8-11\n", 10));
    g_assert_false(cpu_list_contains("0-3,8-11\n", 7));
    fixture(test_sys_root, "devices/cpu_core/cpus", "0-3\n");
    fixture(test_sys_root, "devices/cpu_atom/cpus", "4-11\n");
    for (index = 0; index < 12; index++) {
        char *relative, *value;
        g_string_append_printf(statistics, "cpu%u 100 0 0 100 0 0 0 0\n", index);
        relative = g_strdup_printf("devices/system/cpu/cpu%u/topology/physical_package_id", index);
        fixture(test_sys_root, relative, "0\n"); g_free(relative);
        relative = g_strdup_printf("devices/system/cpu/cpu%u/topology/core_id", index);
        value = g_strdup_printf("%u\n", index < 4 ? index / 2 : index - 2);
        fixture(test_sys_root, relative, value); g_free(value); g_free(relative);
        relative = g_strdup_printf("devices/system/cpu/cpu%u/cpufreq/scaling_cur_freq", index);
        value = g_strdup_printf("%u\n", (index + 1) * 1000000);
        fixture(test_sys_root, relative, value); g_free(value); g_free(relative);
        relative = g_strdup_printf("devices/system/cpu/cpu%u/cpufreq/cpuinfo_max_freq", index);
        fixture(test_sys_root, relative, "13000000\n"); g_free(relative);
    }
    fixture(test_proc_root, "stat", statistics->str);
    g_string_free(statistics, TRUE);
    fixture(test_proc_root, "loadavg", "1.25 0.75 0.50 1/100 10\n");
    fixture(test_sys_root, "class/thermal/thermal_zone0/type", "x86_pkg_temp\n");
    fixture(test_sys_root, "class/thermal/thermal_zone0/temp", "43000\n");
    g_assert_true(cpu_temperature(&temperature));
    g_assert_cmpfloat(temperature, ==, 43.0);
    fixture(test_sys_root, "class/hwmon/hwmon0/name", "coretemp\n");
    fixture(test_sys_root, "class/hwmon/hwmon0/temp1_label", "Package id 0\n");
    fixture(test_sys_root, "class/hwmon/hwmon0/temp1_input", "55000\n");
    g_assert_true(cpu_temperature(&temperature));
    g_assert_cmpfloat(temperature, ==, 55.0);
    fixture(test_sys_root, "class/hwmon/hwmon0/name", "k10temp\n");
    fixture(test_sys_root, "class/hwmon/hwmon0/temp1_label", "Tctl\n");
    g_assert_true(cpu_temperature(&temperature));
    g_assert_cmpfloat(temperature, ==, 55.0);
    batteries = read_batteries();
    g_assert_cmpuint(batteries->len, ==, 0);
    g_ptr_array_free(batteries, TRUE);
    fixture(test_sys_root, "class/power_supply/BAT0/capacity", "80\n");
    fixture(test_sys_root, "class/power_supply/BAT0/status", "Charging\n");
    fixture(test_sys_root, "class/power_supply/BAT0/power_now", "12000000\n");
    fixture(test_sys_root, "class/power_supply/BAT1/capacity", "50\n");
    fixture(test_sys_root, "class/power_supply/BAT1/status", "Discharging\n");
    fixture(test_sys_root, "class/power_supply/BAT1/current_now", "2000000\n");
    fixture(test_sys_root, "class/power_supply/BAT1/voltage_now", "5000000\n");
    batteries = read_batteries();
    g_assert_cmpuint(batteries->len, ==, 2);
    for (index = 0; index < batteries->len; index++) {
        Battery *battery = g_ptr_array_index(batteries, index);
        g_assert_true(battery->has_power);
        g_assert_cmpfloat(battery->power, ==, g_strcmp0(battery->name, "BAT0") == 0 ? 12.0 : 10.0);
    }
    g_ptr_array_free(batteries, TRUE);
    view.panel = PANEL_ALL;
    view.interval = 1.0;
    view.limit = 10;
    view.model = g_strdup("Test CPU");
    view_sample(&view);
    g_assert_cmpuint(view.performance_cores, ==, 2);
    g_assert_cmpuint(view.efficiency_cores, ==, 8);
    g_assert_cmpfloat(view.frequency_average, ==, 6.5);
    g_assert_cmpfloat(view.frequency_peak, ==, 12.0);
    g_assert_cmpfloat(view.frequency_maximum, ==, 13.0);
    g_assert_cmpstr(view.load, ==, "1.25  0.75  0.50");
    fixture(test_proc_root, "meminfo", "MemTotal: 1000 kB\nMemAvailable: 500 kB\nSwapTotal: 0 kB\nCached: 100 kB\nBuffers: 50 kB\n");
    output = capture_start(&saved);
    g_assert_cmpint(mon_run(2, once, &theme), ==, 0);
    frame = capture_end(output, saved);
    g_assert_null(strchr(frame, '\033'));
    g_assert_nonnull(strstr(frame, "2P + 8E"));
    g_assert_nonnull(strstr(frame, "6.50 GHz avg"));
    g_assert_nonnull(strstr(frame, "1.25  0.75  0.50"));
    g_assert_nonnull(strstr(frame, "CACHE"));
    g_assert_nonnull(strstr(frame, "BAT0"));
    g_free(frame);
    statistics = g_string_new("cpu 115 0 0 105 0 0 0 0\n");
    for (index = 0; index < 12; index++) g_string_append_printf(statistics, "cpu%u 115 0 0 105 0 0 0 0\n", index);
    fixture(test_proc_root, "stat", statistics->str);
    g_string_free(statistics, TRUE);
    view_sample(&view);
    g_free(view.model);
    view.model = g_strdup("An exceptionally long processor model name for testing");
    frame = render_frame(&view, &theme, 120, 40);
    {
        GString *header = g_string_new("\033[HNIEVES MON · ");
        const char *username = g_get_user_name();
        if (visible_width(username) > 20) append_command(header, username, visible_width(header->str) + 20);
        else g_string_append(header, username);
        g_assert_true(g_str_has_prefix(frame, header->str));
        g_string_free(header, TRUE);
    }
    g_assert_nonnull(strstr(frame, "╭"));
    g_assert_nonnull(strstr(frame, "╭─ Memory"));
    g_assert_nonnull(strstr(frame, "╭─ GPU"));
    g_assert_nonnull(strstr(frame, "╭─ Processes"));
    g_assert_nonnull(strstr(frame, "▇"));
    g_assert_nonnull(strstr(frame, "2P + 8E"));
    g_assert_nonnull(strstr(frame, "12 threads"));
    g_assert_nonnull(strstr(frame, "55 °C"));
    g_assert_nonnull(strstr(frame, "P      "));
    g_assert_nonnull(strstr(frame, "E      "));
    g_assert_true(strstr(frame, "▲") != NULL || strstr(frame, "▼") != NULL);
    g_assert_nonnull(strstr(frame, "VRAM"));
    g_free(frame);
    {
        const guint widths[] = {120, 160, 200};
        for (guint width_index = 0; width_index < G_N_ELEMENTS(widths); width_index++) {
            char **rows;
            frame = render_frame(&view, &theme, widths[width_index], 24);
            rows = g_strsplit(frame + strlen("\033[H"), "\r\n", -1);
            g_assert_cmpuint(g_strv_length(rows), ==, 24);
            for (guint row = 0; row < 24; row++) g_assert_cmpuint(visible_width(rows[row]), ==, widths[width_index]);
            g_assert_nonnull(strstr(frame, "Processes"));
            if (widths[width_index] >= 160) {
                g_assert_nonnull(strstr(frame, "▲"));
                g_assert_nonnull(strstr(frame, "▼"));
            }
            g_strfreev(rows);
            g_free(frame);
        }
    }
    frame = render_frame(&view, &theme, 40, 20);
    {
        char *header = g_strdup_printf("\033[HMON %.8s ", g_get_user_name());
        g_assert_true(g_str_has_prefix(frame, header));
        g_free(header);
    }
    g_assert_null(strstr(frame, "╭"));
    g_assert_null(strstr(frame, "▇"));
    g_assert_null(strstr(frame, "NUCLEOS"));
    g_free(frame);
    view.pending_signal = SIGTERM;
    set_action_message(&view, "Terminate PID 4194304? [y] Yes  [n] No · process");
    frame = render_frame(&view, &theme, 40, 20);
    g_assert_nonnull(strstr(frame, "\033[1;30;103m"));
    g_assert_nonnull(strstr(frame, "PID 4194304"));
    g_assert_nonnull(strstr(frame, "[y] Yes"));
    g_assert_nonnull(strstr(frame, "[n] No"));
    g_free(frame);
    view.pending_signal = 0;
    g_clear_pointer(&view.action_message, g_free);
    view.panel = PANEL_MEMORY;
    frame = render_frame(&view, &theme, 80, 20);
    {
        char *header = g_strdup_printf("NIEVES MON  %-24.24s", g_get_user_name());
        g_assert_nonnull(strstr(frame, header));
        g_free(header);
    }
    g_assert_nonnull(strstr(frame, "VRAM card0"));
    g_free(frame);
    for (index = 0; index < 65; index++) {
        char *values = g_strdup_printf("cpu %u 0 0 %u 0 0 0 0\ncpu0 %u 0 0 %u 0 0 0 0\n",
                                       125 + index * 10, 115 + index * 10,
                                       125 + index * 10, 115 + index * 10);
        fixture(test_proc_root, "stat", values);
        g_free(values);
        view_sample(&view);
    }
    g_assert_cmpuint(view.history_count, ==, 60);
    g_assert_cmpuint(view.history_start, ==, 6);
    frame = display_bar(&theme, 100.0 / 96.0, TRUE);
    g_assert_nonnull(strstr(frame, "▕▏"));
    g_free(frame);
    view_free(&view);
    path = g_build_filename(test_sys_root, "class/hwmon/hwmon0/temp1_input", NULL);
    g_assert_cmpint(g_remove(path), ==, 0);
    g_free(path);
    g_assert_true(cpu_temperature(&temperature));
    g_assert_cmpfloat(temperature, ==, 43.0);
}

static void test_history_and_thresholds(void)
{
    MonView view = {0};
    GPtrArray *lines;
    const char *history;
    char *expected;
    view.model = "Test CPU";
    lines = mock_cpu_lines(&view, &theme, 60);
    g_assert_cmpuint(lines->len, ==, 2);
    g_assert_nonnull(strstr(g_ptr_array_index(lines, 1), "Hist"));
    g_ptr_array_free(lines, TRUE);
    view.history_start = 58;
    view.history_count = 4;
    view.history[58] = 0;
    view.history[59] = 60;
    view.history[0] = 75;
    view.history[1] = 95;
    view.has_temperature = TRUE;
    view.temperature = 75;
    lines = mock_cpu_lines(&view, &theme, 60);
    expected = g_strdup_printf("\033[%sm75 °C", theme_ansi_code(theme.mon_warn_color));
    g_assert_nonnull(strstr(g_ptr_array_index(lines, 0), expected));
    g_free(expected);
    history = g_ptr_array_index(lines, 1);
    expected = g_strdup_printf("\033[%sm▁\033[0m\033[%sm▅\033[0m\033[%sm▇\033[0m\033[%sm█",
                               theme_ansi_code(theme.mon_ok_color), theme_ansi_code(theme.mon_ok_color),
                               theme_ansi_code(theme.mon_warn_color), theme_ansi_code(theme.mon_crit_color));
    g_assert_nonnull(strstr(history, expected));
    g_free(expected);
    g_ptr_array_free(lines, TRUE);
    view.memory.has_total = view.memory.has_available = TRUE;
    view.memory.total = 100;
    view.memory.available = 39;
    lines = mock_memory_lines(&view, &theme);
    expected = g_strdup_printf("\033[%sm 61%%", theme_ansi_code(theme.mon_warn_color));
    g_assert_nonnull(strstr(g_ptr_array_index(lines, 0), expected));
    g_free(expected);
    g_ptr_array_free(lines, TRUE);
}

static void test_interactive_controls(void)
{
    char *arguments[] = {"mon", "mm", NULL};
    struct winsize size = {30, 120, 0, 0};
    struct termios before, after;
    int master = posix_openpt(O_RDWR | O_NOCTTY), slave, status;
    pid_t child;
    char *text;
    fixture(test_proc_root, "meminfo", "MemTotal: 1000 kB\nMemAvailable: 500 kB\nSwapTotal: 0 kB\n");
    for (guint index = 0; index < 40; index++) {
        char *pid = g_strdup_printf("%u", 200 + index);
        char *name = g_strdup_printf("scroll-%02u", index);
        process_stat(pid, name, 1, 10, 123);
        g_free(pid);
        g_free(name);
    }
    g_assert_cmpint(master, >=, 0);
    g_assert_cmpint(grantpt(master), ==, 0);
    g_assert_cmpint(unlockpt(master), ==, 0);
    slave = open(ptsname(master), O_RDWR | O_NOCTTY);
    g_assert_cmpint(slave, >=, 0);
    g_assert_cmpint(ioctl(slave, TIOCSWINSZ, &size), ==, 0);
    g_assert_cmpint(tcgetattr(slave, &before), ==, 0);
    child = fork();
    g_assert_cmpint(child, >=, 0);
    if (child == 0) {
        int result;
        close(master);
        if (setsid() < 0 || ioctl(slave, TIOCSCTTY, 0) < 0 || tcsetpgrp(slave, getpgrp()) < 0 ||
            dup2(slave, STDIN_FILENO) < 0 || dup2(slave, STDOUT_FILENO) < 0) _exit(125);
        if (slave > STDERR_FILENO) close(slave);
        result = mon_run(2, arguments, &theme);
        _exit(result);
    }
    text = read_until(master, "interval", 3000000);
    g_assert_nonnull(strstr(text, "50%"));
    g_assert_nonnull(strstr(text, "\033[?1000h\033[?1006h"));
    g_assert_cmpint(tcgetattr(slave, &after), ==, 0);
    g_assert_cmpuint(after.c_iflag & IXON, ==, 0);
    g_free(text);
    g_assert_cmpint(write(master, " ", 1), ==, 1);
    text = read_until(master, "interval", 3000000);
    g_assert_nonnull(strstr(text, "PAUSED"));
    g_free(text);
    fixture(test_proc_root, "meminfo", "MemTotal: 1000 kB\nMemAvailable: 250 kB\nSwapTotal: 0 kB\n");
    g_assert_cmpint(write(master, "+", 1), ==, 1);
    text = read_until(master, "interval", 3000000);
    g_assert_nonnull(strstr(text, "1.5s"));
    g_assert_nonnull(strstr(text, "50%"));
    g_assert_null(strstr(text, "75%"));
    g_free(text);
    g_assert_cmpint(write(master, "-", 1), ==, 1);
    text = read_until(master, "interval", 3000000);
    g_assert_nonnull(strstr(text, "1.0s"));
    g_free(text);
    g_assert_cmpint(write(master, "----------", 10), ==, 10);
    text = read_until(master, "interval", 3000000);
    g_assert_nonnull(strstr(text, "0.5s"));
    g_free(text);
    g_assert_cmpint(write(master, "++++++++++", 10), ==, 10);
    text = read_until(master, "interval", 3000000);
    g_assert_nonnull(strstr(text, "5.0s"));
    g_free(text);
    g_assert_cmpint(write(master, "c", 1), ==, 1);
    text = read_until(master, "interval", 3000000);
    g_assert_nonnull(strstr(text, "CPU"));
    g_assert_null(strstr(text, "╭─ Memory"));
    g_free(text);
    g_assert_cmpint(write(master, "c", 1), ==, 1);
    text = read_until(master, "interval", 3000000);
    g_assert_nonnull(strstr(text, "╭─ Memory"));
    g_free(text);
    g_assert_cmpint(write(master, "g", 1), ==, 1);
    text = read_until(master, "interval", 3000000);
    g_assert_nonnull(strstr(text, "card0"));
    g_free(text);
    g_assert_cmpint(write(master, "p", 1), ==, 1);
    text = read_until(master, "interval", 3000000);
    g_assert_nonnull(strstr(text, "Processes"));
    g_assert_nonnull(strstr(text, "scroll-00"));
    g_assert_null(strstr(text, "scroll-39"));
    g_free(text);
    text = NULL;
    for (guint index = 0; index < 45; index++) {
        g_free(text);
        g_assert_cmpint(write(master, "\033[B", 3), ==, 3);
        text = read_until(master, "interval", 3000000);
        if (strstr(text, "scroll-39") != NULL) break;
    }
    g_assert_nonnull(strstr(text, "PAUSED"));
    g_assert_nonnull(strstr(text, "scroll-39"));
    g_assert_null(strstr(text, "scroll-00"));
    g_free(text);
    {
        const char keys[] = "\t\033[C\033[C\033[C\033[C\r";
        g_assert_cmpint(write(master, keys, sizeof(keys) - 1), ==, sizeof(keys) - 1);
    }
    text = read_until(master, "interval", 3000000);
    g_assert_nonnull(strstr(text, "sort: RAM ▼"));
    g_assert_nonnull(strstr(text, "\033[7mRAM▼"));
    g_assert_nonnull(strstr(text, "scroll-00"));
    g_free(text);
    g_assert_cmpint(write(master, "\033", 1), ==, 1);
    g_assert_cmpint(write(master, "[D", 2), ==, 2);
    text = read_until(master, "interval", 3000000);
    g_assert_nonnull(strstr(text, "\033[7mCPU"));
    g_free(text);
    g_assert_cmpint(write(master, "\033", 1), ==, 1);
    text = read_until(master, "interval", 3000000);
    g_assert_null(strstr(text, "\033[7m"));
    g_free(text);
    g_assert_cmpint(write(master, "\033[<0;3;3M", 9), ==, 9);
    text = read_until(master, "interval", 3000000);
    g_assert_nonnull(strstr(text, "sort: PID ▲"));
    g_assert_nonnull(strstr(text, "\033[7mPID▲"));
    g_free(text);
    g_assert_cmpint(write(master, "d", 1), ==, 1);
    text = read_until(master, "interval", 3000000);
    g_assert_nonnull(strstr(text, "TIME"));
    g_assert_nonnull(strstr(text, "CPU%"));
    g_free(text);
    g_assert_cmpint(write(master, "\033[<0;35;3M", 10), ==, 10);
    text = read_until(master, "interval", 3000000);
    g_assert_nonnull(strstr(text, "sort: TIME ▼"));
    g_free(text);
    g_assert_cmpint(write(master, "\033[<0;3;4M", 9), ==, 9);
    text = read_until(master, "interval", 3000000);
    g_assert_nonnull(strstr(text, "PAUSED"));
    g_assert_nonnull(strstr(text, "\033[7m"));
    g_free(text);
    g_assert_cmpint(write(master, "\033[B", 3), ==, 3);
    text = read_until(master, "interval", 3000000);
    g_assert_nonnull(strstr(text, "\033[7m"));
    g_free(text);
    g_assert_cmpint(write(master, "\r", 1), ==, 1);
    text = read_until(master, "interval", 3000000);
    g_assert_nonnull(strstr(text, "PROCESS DETAILS"));
    g_free(text);
    g_assert_cmpint(write(master, "\024", 1), ==, 1);
    text = read_until(master, "interval", 3000000);
    g_assert_nonnull(strstr(text, "Terminate"));
    g_assert_nonnull(strstr(text, "\033[1;30;103m"));
    g_assert_nonnull(strstr(text, "[y] Yes"));
    g_free(text);
    g_assert_cmpint(write(master, "n", 1), ==, 1);
    text = read_until(master, "interval", 3000000);
    g_assert_nonnull(strstr(text, "Action cancelled"));
    g_free(text);
    g_assert_cmpint(write(master, "\033", 1), ==, 1);
    text = read_until(master, "interval", 3000000);
    g_assert_nonnull(strstr(text, "\033[7m"));
    g_free(text);
    g_assert_cmpint(write(master, "\033", 1), ==, 1);
    text = read_until(master, "interval", 3000000);
    g_assert_null(strstr(text, "\033[7m"));
    g_free(text);
    g_assert_cmpint(write(master, "k", 1), ==, 1);
    text = read_until(master, "interval", 3000000);
    g_assert_nonnull(strstr(text, "kernel: shown"));
    g_free(text);
    size.ws_col = 40;
    g_assert_cmpint(ioctl(slave, TIOCSWINSZ, &size), ==, 0);
    text = read_until(master, "espacio pausa", 3000000);
    g_assert_nonnull(strstr(text, "PAUSED"));
    g_assert_null(strstr(text, "╭"));
    g_free(text);
    size.ws_col = 120;
    g_assert_cmpint(ioctl(slave, TIOCSWINSZ, &size), ==, 0);
    text = read_until(master, "interval", 3000000);
    g_assert_nonnull(strstr(text, "╭"));
    g_free(text);
    g_assert_cmpint(write(master, "m ", 2), ==, 2);
    text = read_until(master, "75%", 3000000);
    g_assert_nonnull(strstr(text, "75%"));
    g_free(text);
    g_assert_cmpint(write(master, "q", 1), ==, 1);
    text = read_until(master, "\033[?1049l", 3000000);
    g_assert_nonnull(strstr(text, "\033[?1000l\033[?1006l"));
    g_assert_nonnull(strstr(text, "\033[?25h\033[?1049l"));
    g_free(text);
    g_assert_cmpint(waitpid(child, &status, 0), ==, child);
    g_assert_true(WIFEXITED(status));
    g_assert_cmpint(WEXITSTATUS(status), ==, 0);
    g_assert_cmpint(tcgetattr(slave, &after), ==, 0);
    g_assert_cmpuint(after.c_lflag, ==, before.c_lflag);
    g_assert_cmpuint(after.c_iflag, ==, before.c_iflag);
    g_assert_cmpint(after.c_cc[VMIN], ==, before.c_cc[VMIN]);
    g_assert_cmpint(after.c_cc[VTIME], ==, before.c_cc[VTIME]);
    close(slave);
    close(master);
}

static void test_terminal_atexit(void)
{
    int master = posix_openpt(O_RDWR | O_NOCTTY), slave, status;
    struct termios before, after;
    pid_t child;
    char *text;
    g_assert_cmpint(master, >=, 0);
    g_assert_cmpint(grantpt(master), ==, 0);
    g_assert_cmpint(unlockpt(master), ==, 0);
    slave = open(ptsname(master), O_RDWR | O_NOCTTY);
    g_assert_cmpint(slave, >=, 0);
    g_assert_cmpint(tcgetattr(slave, &before), ==, 0);
    child = fork();
    g_assert_cmpint(child, >=, 0);
    if (child == 0) {
        struct termios raw;
        close(master);
        if (dup2(slave, STDIN_FILENO) < 0 || dup2(slave, STDOUT_FILENO) < 0) _exit(125);
        if (slave > STDERR_FILENO) close(slave);
        if (tcgetattr(STDIN_FILENO, &mon_saved_terminal) != 0) _exit(125);
        raw = mon_saved_terminal;
        raw.c_lflag &= (tcflag_t)~(ICANON | ECHO);
        if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) != 0 || atexit(restore_terminal) != 0) _exit(125);
        mon_terminal_active = TRUE;
        exit(0);
    }
    text = read_until(master, "\033[?1049l", 3000000);
    g_assert_nonnull(strstr(text, "\033[?1000l\033[?1006l"));
    g_free(text);
    g_assert_cmpint(waitpid(child, &status, 0), ==, child);
    g_assert_true(WIFEXITED(status));
    g_assert_cmpint(WEXITSTATUS(status), ==, 0);
    g_assert_cmpint(tcgetattr(slave, &after), ==, 0);
    g_assert_cmpuint(after.c_lflag, ==, before.c_lflag);
    close(slave);
    close(master);
}

static void test_terminal_exit_modes(void)
{
    const int modes[] = {0, 27, SIGTERM, SIGHUP, -1};
    fixture(test_proc_root, "cpuinfo", "model name : Test CPU\ncpu MHz : 2500.000\n");
    fixture(test_proc_root, "stat", "cpu 100 0 0 100 0 0 0 0\ncpu0 100 0 0 100 0 0 0 0\n");
    for (guint index = 0; index < G_N_ELEMENTS(modes); index++) {
        int master = posix_openpt(O_RDWR | O_NOCTTY), slave, status;
        struct winsize size = {30, 120, 0, 0};
        struct termios before, after;
        pid_t child;
        char *text;
        g_assert_cmpint(master, >=, 0);
        g_assert_cmpint(grantpt(master), ==, 0);
        g_assert_cmpint(unlockpt(master), ==, 0);
        slave = open(ptsname(master), O_RDWR | O_NOCTTY);
        g_assert_cmpint(slave, >=, 0);
        g_assert_cmpint(ioctl(slave, TIOCSWINSZ, &size), ==, 0);
        g_assert_cmpint(tcgetattr(slave, &before), ==, 0);
        child = fork();
        g_assert_cmpint(child, >=, 0);
        if (child == 0) {
            char *once[] = {"mon", "-1", NULL};
            char *interactive[] = {"mon", "mm", NULL};
            int result;
            close(master);
            if (setsid() < 0 || ioctl(slave, TIOCSCTTY, 0) < 0 || tcsetpgrp(slave, getpgrp()) < 0 ||
                dup2(slave, STDIN_FILENO) < 0 || dup2(slave, STDOUT_FILENO) < 0) _exit(125);
            if (slave > STDERR_FILENO) close(slave);
            result = mon_run(2, modes[index] == 0 ? once : interactive, &theme);
            _exit(result);
        }
        if (modes[index] == 0) {
            text = read_until(master, "SYS", 3000000);
            g_assert_nonnull(strstr(text, "CPU"));
            g_assert_null(strchr(text, '\033'));
            g_free(text);
        } else {
            text = read_until(master, "interval", 3000000);
            g_assert_nonnull(strstr(text, "\033[?1049h"));
            g_assert_nonnull(strstr(text, "\033[?1000h\033[?1006h"));
            g_free(text);
            if (modes[index] == 27) g_assert_cmpint(write(master, "\033", 1), ==, 1);
            else if (modes[index] == -1) g_assert_cmpint(write(master, "\033q", 2), ==, 2);
            else g_assert_cmpint(kill(child, modes[index]), ==, 0);
            text = read_until(master, "\033[?1049l", 3000000);
            g_assert_nonnull(strstr(text, "\033[?1000l\033[?1006l"));
            g_assert_nonnull(strstr(text, "\033[?25h\033[?1049l"));
            g_free(text);
        }
        g_assert_cmpint(waitpid(child, &status, 0), ==, child);
        if (modes[index] == SIGTERM || modes[index] == SIGHUP) {
            g_assert_true(WIFSIGNALED(status));
            g_assert_cmpint(WTERMSIG(status), ==, modes[index]);
        } else {
            g_assert_true(WIFEXITED(status));
            g_assert_cmpint(WEXITSTATUS(status), ==, 0);
        }
        g_assert_cmpint(tcgetattr(slave, &after), ==, 0);
        g_assert_cmpuint(after.c_lflag, ==, before.c_lflag);
        g_assert_cmpint(after.c_cc[VMIN], ==, before.c_cc[VMIN]);
        g_assert_cmpint(after.c_cc[VTIME], ==, before.c_cc[VTIME]);
        close(slave);
        close(master);
    }
}

int main(int argc, char **argv)
{
    int result;
    if (g_getenv("NIEVES_TEST_SHELL") == NULL) {
        char *shell = g_canonicalize_filename("build/nieves-shell", NULL);
        g_setenv("NIEVES_TEST_SHELL", shell, TRUE);
        g_free(shell);
    }
    g_test_init(&argc, &argv, NULL);
    root = g_dir_make_tmp("nieves-mon-test-XXXXXX", NULL);
    g_assert_nonnull(root);
    test_proc_root = g_build_filename(root, "proc", NULL);
    test_sys_root = g_build_filename(root, "sys", NULL);
    g_assert_cmpint(g_mkdir_with_parents(test_proc_root, 0700), ==, 0);
    g_assert_cmpint(g_mkdir_with_parents(test_sys_root, 0700), ==, 0);
    g_unsetenv("NIEVES_PROFILE");
    g_setenv("HOME", root, TRUE);
    g_unsetenv("XDG_CONFIG_HOME");
    theme_load(&theme, "/nonexistent-nieves-theme");
    g_test_add_func("/mon/cpu-memory", test_cpu_and_memory);
    g_test_add_func("/mon/socket-tables", test_socket_tables);
    g_test_add_func("/mon/port-format", test_port_format);
    g_test_add_func("/mon/live-ports", test_live_ports);
    g_test_add_func("/mon/killport", test_killport);
    g_test_add_func("/mon/live-tcp-traffic", test_live_tcp_traffic);
    g_test_add_func("/mon/tcp-traffic-rates", test_tcp_traffic_rates);
    g_test_add_func("/mon/process-ports", test_process_ports);
    g_test_add_func("/mon/gpu", test_gpu);
    g_test_add_func("/mon/processes", test_processes);
    g_test_add_func("/mon/process-actions", test_process_actions);
    g_test_add_func("/mon/process-open-executable", test_process_open_executable);
    g_test_add_func("/mon/process-open-tab", test_process_open_tab);
    g_test_add_func("/mon/process-column-sort", test_process_column_sort);
    g_test_add_func("/mon/theme-tty", test_theme_and_tty);
    g_test_add_func("/mon/arguments", test_arguments);
    g_test_add_func("/mon/json", test_json);
    g_test_add_func("/mon/network", test_network);
    g_test_add_func("/mon/language", test_language);
    g_test_add_func("/mon/extra-views", test_extra_views);
    g_test_add_func("/mon/system-top", test_system_and_top);
    g_test_add_func("/mon/interactive-refresh", test_interactive_refresh);
    g_test_add_func("/mon/live-data", test_live_data);
    g_test_add_func("/mon/extra-interactive", test_extra_interactive);
    g_test_add_func("/mon/sensors-frame", test_sensors_and_frame);
    g_test_add_func("/mon/history-thresholds", test_history_and_thresholds);
    g_test_add_func("/mon/interactive-controls", test_interactive_controls);
    g_test_add_func("/mon/terminal-exit-modes", test_terminal_exit_modes);
    g_test_add_func("/mon/terminal-atexit", test_terminal_atexit);
    g_test_add_func("/mon/process-clipboard", test_process_clipboard);
    result = g_test_run();
    remove_tree(root);
    g_free(test_proc_root);
    g_free(test_sys_root);
    g_free(root);
    return result;
}