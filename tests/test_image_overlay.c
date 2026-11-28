#define main nieves_application_main
#include "../src/gui.c"
#undef main
#include "../src/preferences.c"

#include <glib/gstdio.h>
#include <signal.h>
#if defined(GDK_WINDOWING_X11)
#include <gdk/x11/gdkx.h>
#include <X11/Xatom.h>
#endif

static gboolean stop_loop(gpointer data)
{
    g_main_loop_quit(data);
    return G_SOURCE_REMOVE;
}

typedef struct {
    GMainLoop *loop;
    char *text;
} ClipboardTest;

static void clipboard_read_finished(GObject *source, GAsyncResult *result, gpointer data)
{
    ClipboardTest *test = data;
    test->text = gdk_clipboard_read_text_finish(GDK_CLIPBOARD(source), result, NULL);
    g_main_loop_quit(test->loop);
}

static guint count_descriptors(void)
{
    GDir *directory = g_dir_open("/proc/self/fd", 0, NULL);
    guint count = 0;
    if (directory == NULL) return 0;
    while (g_dir_read_name(directory) != NULL) count++;
    g_dir_close(directory);
    return count;
}

static int test_native_clipboard(void)
{
    const char expected[] = "'program' 'argument with spaces'\nsegunda línea";
    GtkWidget *terminal = vte_terminal_new();
    FILE *source = tmpfile();
    struct sockaddr_un destination = {0};
    struct iovec payload = {(void *)"CLIPBOARD", sizeof("CLIPBOARD")};
    union { struct cmsghdr alignment; char bytes[CMSG_SPACE(sizeof(int))]; } control = {0};
    struct msghdr message = {0};
    struct cmsghdr *header;
    int sender = -1, descriptor, result = 1;
    ClipboardTest test = {0};
    guint timeout;
    g_object_ref_sink(terminal);
    if (source == NULL || fwrite(expected, 1, sizeof(expected) - 1, source) != sizeof(expected) - 1 ||
        fflush(source) != 0 || !setup_image_socket(session)) goto done;
    image_terminal = VTE_TERMINAL(terminal);
    sender = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (sender < 0) goto done;
    destination.sun_family = AF_UNIX;
    g_strlcpy(destination.sun_path, image_socket_path, sizeof(destination.sun_path));
    message.msg_name = &destination;
    message.msg_namelen = sizeof(destination);
    message.msg_iov = &payload;
    message.msg_iovlen = 1;
    message.msg_control = control.bytes;
    message.msg_controllen = sizeof(control.bytes);
    header = CMSG_FIRSTHDR(&message);
    header->cmsg_level = SOL_SOCKET;
    header->cmsg_type = SCM_RIGHTS;
    header->cmsg_len = CMSG_LEN(sizeof(descriptor));
    descriptor = fileno(source);
    memcpy(CMSG_DATA(header), &descriptor, sizeof(descriptor));
    if (sendmsg(sender, &message, 0) < 0 || !receive_image(image_socket_fd, G_IO_IN, NULL)) goto done;
    test.loop = g_main_loop_new(NULL, FALSE);
    gdk_clipboard_read_text_async(gdk_display_get_clipboard(gtk_widget_get_display(terminal)),
                                  NULL, clipboard_read_finished, &test);
    timeout = g_timeout_add(2000, stop_loop, test.loop);
    g_main_loop_run(test.loop);
    if (test.text != NULL) g_source_remove(timeout);
    if (g_strcmp0(test.text, expected) == 0) result = 0;
    g_main_loop_unref(test.loop);
    g_free(test.text);
    if (result == 0) {
        guint before = count_descriptors();
        payload.iov_len = 0;
        if (before == 0 || sendmsg(sender, &message, 0) < 0 ||
            !receive_image(image_socket_fd, G_IO_IN, NULL) || count_descriptors() != before) result = 1;
    }
done:
    if (result != 0) g_printerr("La copia nativa al portapapeles falló\n");
    image_terminal = NULL;
    if (sender >= 0) close(sender);
    if (source != NULL) fclose(source);
    if (image_socket_source != 0) g_source_remove(image_socket_source);
    image_socket_source = 0;
    if (image_socket_fd >= 0) close(image_socket_fd);
    image_socket_fd = -1;
    if (image_socket_path[0] != '\0') unlink(image_socket_path);
    image_socket_path[0] = '\0';
    g_object_unref(terminal);
    return result;
}

static int test_session_image_isolation(void)
{
    ImageSession first = {.socket_fd = -1}, second = {.socket_fd = -1};
    ImageSession *sessions[] = {&first, &second};
    int sender = socket(AF_UNIX, SOCK_DGRAM, 0), result = 1;
    struct sockaddr_un destination = {0};
    if (sender < 0) return 1;
    for (guint index = 0; index < G_N_ELEMENTS(sessions); index++) {
        ImageSession *current = sessions[index];
        TerminalImage *image = g_new0(TerminalImage, 1);
        current->layer = GTK_FIXED(gtk_fixed_new());
        g_object_ref_sink(current->layer);
        image->picture = gtk_picture_new();
        gtk_fixed_put(current->layer, image->picture, 0, 0);
        current->images = g_list_append(NULL, image);
        if (!setup_image_socket(current)) goto done;
    }
    if (strcmp(first.socket_path, second.socket_path) == 0) goto done;
    destination.sun_family = AF_UNIX;
    g_strlcpy(destination.sun_path, first.socket_path, sizeof(destination.sun_path));
    if (sendto(sender, "CLEAR", 6, 0, (struct sockaddr *)&destination, sizeof(destination)) != 6 ||
        !receive_image(first.socket_fd, G_IO_IN, &first)) goto done;
    if (first.images != NULL || second.images == NULL) goto done;
    result = 0;
done:
    for (guint index = 0; index < G_N_ELEMENTS(sessions); index++) {
        ImageSession *current = sessions[index];
        if (current->layer != NULL) {
            clear_terminal_images(current);
            g_object_unref(current->layer);
        }
        if (current->socket_source != 0) g_source_remove(current->socket_source);
        if (current->socket_fd >= 0) close(current->socket_fd);
        if (current->socket_path[0] != '\0') unlink(current->socket_path);
    }
    close(sender);
    if (result != 0) g_printerr("Las imágenes de las sesiones no están aisladas\n");
    return result;
}

static gboolean session_has_own_socket(ImageSession *session)
{
    char *path = g_strdup_printf("/proc/%ld/environ", (long)session->child_pid);
    char *contents = NULL;
    char *expected = g_strdup_printf("NIEVES_IMAGE_SOCKET=%s", session->socket_path);
    gsize length = 0;
    gboolean found = FALSE;
    if (g_file_get_contents(path, &contents, &length, NULL)) {
        for (gsize offset = 0; offset < length;) {
            gsize remaining = length - offset;
            char *end = memchr(contents + offset, '\0', remaining);
            if (end == NULL) break;
            if (strcmp(contents + offset, expected) == 0) found = TRUE;
            offset = (gsize)(end - contents) + 1;
        }
    }
    g_free(path);
    g_free(contents);
    g_free(expected);
    return found;
}

static int send_test_tab_request(ImageSession *session, const char *request, size_t length)
{
    struct sockaddr_un destination = {0}, local = {0};
    int sender = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0), acknowledged = -1;
    if (sender < 0) return -1;
    local.sun_family = AF_UNIX;
    destination.sun_family = AF_UNIX;
    g_strlcpy(destination.sun_path, session->socket_path, sizeof(destination.sun_path));
    if (bind(sender, (struct sockaddr *)&local, offsetof(struct sockaddr_un, sun_path)) == 0 &&
        sendto(sender, request, length, 0, (struct sockaddr *)&destination, sizeof(destination)) == (ssize_t)length &&
        receive_image(session->socket_fd, G_IO_IN, session))
        recv(sender, &acknowledged, sizeof(acknowledged), MSG_DONTWAIT);
    close(sender);
    return acknowledged;
}

static gboolean test_process_running(GPid pid)
{
    char *path = g_strdup_printf("/proc/%ld/stat", (long)pid);
    char *contents = NULL;
    char *end;
    gboolean running = FALSE;
    if (g_file_get_contents(path, &contents, NULL, NULL)) {
        end = strrchr(contents, ')');
        running = end == NULL || end[1] != ' ' || (end[2] != 'Z' && end[2] != 'X');
    }
    g_free(contents);
    g_free(path);
    return running;
}

static GPid find_reload_process(const char *marker, const char *executable)
{
    GDir *directory = g_dir_open("/proc", 0, NULL);
    const char *name;
    GPid found = 0;
    if (directory == NULL) return 0;
    while ((name = g_dir_read_name(directory)) != NULL) {
        char *path, *actual, *environment = NULL;
        gsize length = 0;
        if (!g_ascii_isdigit(name[0]) || strspn(name, "0123456789") != strlen(name)) continue;
        path = g_build_filename("/proc", name, "exe", NULL);
        actual = g_file_read_link(path, NULL);
        g_free(path);
        if (g_strcmp0(actual, executable) != 0) { g_free(actual); continue; }
        g_free(actual);
        path = g_build_filename("/proc", name, "environ", NULL);
        if (g_file_get_contents(path, &environment, &length, NULL)) {
            for (gsize offset = 0; offset < length;) {
                gsize size = strnlen(environment + offset, length - offset);
                if (size == strlen(marker) && memcmp(environment + offset, marker, size) == 0) {
                    found = (GPid)g_ascii_strtoll(name, NULL, 10);
                    break;
                }
                offset += size + 1;
            }
        }
        g_free(environment);
        g_free(path);
        if (found != 0) break;
    }
    g_dir_close(directory);
    return found;
}

static int test_terminal_reload(void)
{
    GtkApplication *application = gtk_application_new("dev.nieves.terminal.reloadtest", G_APPLICATION_NON_UNIQUE);
    GtkWindow *window = NULL;
    ImageSession *session;
    GtkNotebook *notebook;
    char *directory = g_dir_make_tmp("nieves reload-XXXXXX", NULL);
    char *token = g_uuid_string_random();
    char *marker = g_strdup_printf("NIEVES_TEST_RELOAD_MARKER=%s", token);
    char *executable = app_project_file("build/nieves-terminal");
    char *cwd_path = NULL, *actual = NULL, *children_path = NULL, *children = NULL;
    GPid original = 0, replacement = 0, new_shell = 0;
    gint64 deadline;
    int result = 1, stage = 0;
    if (directory == NULL || executable == NULL || !g_application_register(G_APPLICATION(application), NULL, NULL)) goto done;
    g_setenv("NIEVES_TEST_RELOAD_MARKER", token, TRUE);
    activate(application, NULL);
    window = gtk_application_get_active_window(application);
    if (window == NULL) goto done;
    g_object_ref(window);
    notebook = window_notebook(window, FALSE);
    session = g_object_get_data(G_OBJECT(gtk_notebook_get_nth_page(notebook, 0)), "nieves-session");
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while ((session->child_pid <= 0 || session_has_active_process(session)) && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
    if (session->child_pid <= 0 || session_has_active_process(session)) goto done;
    original = session->child_pid;
    stage = 1;
    if (request_terminal_reload(session, getuid() + 1, original) ||
        request_terminal_reload(session, getuid(), getpid()) ||
        send_test_tab_request(session, "RELOAD", strlen("RELOAD")) != 0) goto done;
    {
        char *quoted = g_shell_quote(directory);
        char *command = g_strdup_printf("cd %s\n", quoted);
        vte_terminal_feed_child(session->terminal, command, -1);
        g_free(command);
        g_free(quoted);
    }
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_clear_pointer(&actual, g_free);
        actual = session_directory(session);
        if (g_strcmp0(actual, directory) == 0) break;
        g_usleep(1000);
    }
    if (g_strcmp0(actual, directory) != 0) goto done;
    stage = 2;
    vte_terminal_feed_child(session->terminal, "sleep 30\n", -1);
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (g_get_monotonic_time() < deadline) {
        char *text;
        gboolean started;
        while (g_main_context_iteration(NULL, FALSE)) {}
    #if VTE_CHECK_VERSION(0, 76, 0)
        text = vte_terminal_get_text_format(session->terminal, VTE_FORMAT_TEXT);
    #else
        text = vte_terminal_get_text(session->terminal, NULL, NULL, NULL);
    #endif
        started = text != NULL && strstr(text, "sleep 30") != NULL && session_has_active_process(session);
        g_free(text);
        if (started) break;
        g_usleep(1000);
    }
    if (!session_has_active_process(session) || request_terminal_reload(session, getuid(), original)) goto done;
    stage = 3;
    vte_terminal_feed_child(session->terminal, "\003", 1);
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (session_has_active_process(session) && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
    if (session_has_active_process(session)) goto done;
    stage = 4;
    vte_terminal_feed_child(session->terminal, "nt --reload\n", -1);
    deadline = g_get_monotonic_time() + 8 * G_USEC_PER_SEC;
    while (g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        if (replacement == 0) replacement = find_reload_process(marker, executable);
        if (replacement != 0 && !test_process_running(original)) {
            g_free(children_path);
            children_path = g_strdup_printf("/proc/%ld/task/%ld/children", (long)replacement, (long)replacement);
            g_clear_pointer(&children, g_free);
            if (g_file_get_contents(children_path, &children, NULL, NULL))
                new_shell = (GPid)g_ascii_strtoll(children, NULL, 10);
            if (new_shell > 0) {
                g_free(cwd_path);
                cwd_path = g_strdup_printf("/proc/%ld/cwd", (long)new_shell);
                g_clear_pointer(&actual, g_free);
                actual = g_file_read_link(cwd_path, NULL);
                if (g_strcmp0(actual, directory) == 0) { result = 0; break; }
            }
        }
        g_usleep(1000);
    }
done:
    if (result != 0) g_printerr("La recarga falló (etapa %d, original %ld vivo %d, reemplazo %ld, shell %ld, ruta %s)\n",
                                stage, (long)original, test_process_running(original), (long)replacement,
                                (long)new_shell, actual != NULL ? actual : "-");
    if (replacement == 0 && executable != NULL) replacement = find_reload_process(marker, executable);
    if (replacement > 0) kill(replacement, SIGTERM);
    if (new_shell > 0) kill(new_shell, SIGHUP);
    if (window != NULL) {
        gtk_window_destroy(window);
        g_object_unref(window);
    }
    g_unsetenv("NIEVES_TEST_RELOAD_MARKER");
    g_clear_object(&application);
    if (directory != NULL) g_rmdir(directory);
    g_free(directory);
    g_free(token);
    g_free(marker);
    g_free(executable);
    g_free(cwd_path);
    g_free(actual);
    g_free(children_path);
    g_free(children);
    return result;
}

static int test_tab_sessions(void)
{
    GtkApplication *application = gtk_application_new("dev.nieves.terminal.test", G_APPLICATION_NON_UNIQUE);
    GtkWindow *window;
    GtkNotebook *notebook;
    GtkWidget *first_page, *second_page;
    ImageSession *first, *second;
    char *directory = g_dir_make_tmp("nieves tab-XXXXXX", NULL);
    char *first_socket, *second_socket, *actual;
    GtkWidget *dialog;
    GPid first_pid, second_pid, command_pid;
    gint64 deadline;
    int result = 1;
    int stage = 0;
    if (directory == NULL || !g_application_register(G_APPLICATION(application), NULL, NULL)) goto done;
    activate(application, NULL);
    window = gtk_application_get_active_window(application);
    if (window == NULL) goto done;
    g_object_ref(window);
    notebook = GTK_NOTEBOOK(gtk_window_get_child(window));
    if (gtk_notebook_get_show_tabs(notebook)) goto cleanup_window;
    first_page = gtk_notebook_get_nth_page(notebook, 0);
    first = g_object_get_data(G_OBJECT(first_page), "nieves-session");
    add_terminal_tab(window, directory);
    if (!gtk_notebook_get_show_tabs(notebook)) goto cleanup_window;
    second_page = gtk_notebook_get_nth_page(notebook, 1);
    second = g_object_get_data(G_OBJECT(second_page), "nieves-session");
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while ((first->child_pid <= 0 || second->child_pid <= 0) && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
    first_socket = g_strdup(first->socket_path);
    second_socket = g_strdup(second->socket_path);
    actual = session_directory(second);
    if (first->child_pid <= 0 || second->child_pid <= 0 || first->child_pid == second->child_pid ||
        strcmp(first_socket, second_socket) == 0 || strcmp(actual, directory) != 0 ||
        !session_has_own_socket(first) || !session_has_own_socket(second)) goto cleanup;
    stage = 1;
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (session_has_active_process(second) && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
    if (session_has_active_process(second)) goto cleanup;
    if (request_terminal_reload(second, getuid(), second->child_pid)) goto cleanup;
    vte_terminal_feed_child(second->terminal, "sleep 30\n", -1);
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (!session_has_active_process(second) && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
    if (!session_has_active_process(second)) goto cleanup;
    {
        GPid original_pid = second->child_pid;
        GtkNotebook *right;
        if (!move_session_to_other_group(second)) goto cleanup;
        right = window_notebook(window, TRUE);
        if (right == NULL || second->notebook != right || second->child_pid != original_pid ||
            !session_has_active_process(second) || !gtk_notebook_get_show_tabs(notebook) ||
            !gtk_notebook_get_show_tabs(right)) goto cleanup;
        stage = 20;
        if (!on_window_key_pressed(NULL, GDK_KEY_Left, 0, GDK_CONTROL_MASK | GDK_SHIFT_MASK, window) ||
            active_notebook(window) != notebook || !gtk_widget_has_focus(GTK_WIDGET(first->terminal))) goto cleanup;
        stage = 21;
        if (!on_window_key_pressed(NULL, GDK_KEY_Right, 0, GDK_CONTROL_MASK | GDK_SHIFT_MASK, window) ||
            active_notebook(window) != right || !gtk_widget_has_focus(GTK_WIDGET(second->terminal))) goto cleanup;
        stage = 22;
        if (!open_requested_tab(second, directory, getuid()) || gtk_notebook_get_n_pages(right) != 2 ||
            gtk_notebook_get_n_pages(notebook) != 1) goto cleanup;
        {
            GtkWidget *opened_page = gtk_notebook_get_nth_page(right, 1);
            ImageSession *opened = g_object_get_data(G_OBJECT(opened_page), "nieves-session");
            if (opened == NULL || opened->notebook != right) goto cleanup;
            deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
            while ((opened->child_pid <= 0 || session_has_active_process(opened)) && g_get_monotonic_time() < deadline) {
                while (g_main_context_iteration(NULL, FALSE)) {}
                g_usleep(1000);
            }
            if (opened->child_pid <= 0 || session_has_active_process(opened)) goto cleanup;
            close_tab_page(window, opened_page);
        }
        gtk_window_close(window);
        dialog = g_object_get_data(G_OBJECT(window), "nieves-confirm-close");
        if (dialog == NULL) goto cleanup;
        gtk_window_close(GTK_WINDOW(dialog));
        gtk_window_present(window);
        stage = 23;
        if (!move_session_to_other_group(second)) goto cleanup;
        stage = 24;
        if (window_notebook(window, TRUE) != NULL ||
            second->notebook != notebook || second->child_pid != original_pid ||
            !session_has_active_process(second)) goto cleanup;
    }
    vte_terminal_feed_child(second->terminal, "\003", 1);
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (session_has_active_process(second) && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
    if (session_has_active_process(second)) goto cleanup;
    on_terminal_key_pressed(NULL, GDK_KEY_Page_Up, 0, GDK_CONTROL_MASK, second->terminal);
    if (gtk_notebook_get_current_page(notebook) != 0 ||
        !gtk_widget_has_focus(GTK_WIDGET(first->terminal))) goto cleanup;
    on_terminal_key_pressed(NULL, GDK_KEY_Page_Down, 0, GDK_CONTROL_MASK, first->terminal);
    if (gtk_notebook_get_current_page(notebook) != 1 ||
        !gtk_widget_has_focus(GTK_WIDGET(second->terminal))) goto cleanup;
    vte_terminal_feed_child(second->terminal, "mon\n", -1);
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (g_get_monotonic_time() < deadline) {
        char *text;
        gboolean ready;
        while (g_main_context_iteration(NULL, FALSE)) {}
    #if VTE_CHECK_VERSION(0, 76, 0)
        text = vte_terminal_get_text_format(second->terminal, VTE_FORMAT_TEXT);
    #else
        text = vte_terminal_get_text(second->terminal, NULL, NULL, NULL);
    #endif
        ready = second->hiding_processes != NULL &&
                g_hash_table_contains(second->hiding_processes, GINT_TO_POINTER(second->child_pid)) &&
                text != NULL && strstr(text, "NIEVES MON") != NULL;
        g_free(text);
        if (ready) break;
        g_usleep(1000);
    }
    if (second->hiding_processes == NULL ||
        !g_hash_table_contains(second->hiding_processes, GINT_TO_POINTER(second->child_pid)) ||
        !on_terminal_key_pressed(NULL, GDK_KEY_w, 0, GDK_CONTROL_MASK, second->terminal)) goto cleanup;
    dialog = g_object_get_data(G_OBJECT(second_page), "nieves-confirm-close");
    if (dialog == NULL) goto cleanup;
    gtk_window_close(GTK_WINDOW(dialog));
    vte_terminal_feed_child(second->terminal, "q", 1);
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (session_has_active_process(second) && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
    if (session_has_active_process(second)) goto cleanup;
    {
        const char invalid[] = "OPEN_TAB:/tmp\0extra";
        char *request = g_strconcat("OPEN_TAB:", directory, NULL);
        GtkWidget *page;
        ImageSession *opened;
        char *opened_directory;
        GPid opened_pid;
        if (open_requested_tab(first, directory, getuid() + 1) ||
            send_test_tab_request(first, invalid, sizeof(invalid) - 1) != 0 ||
            send_test_tab_request(first, "OPEN_TAB:/no-such-nieves-directory", strlen("OPEN_TAB:/no-such-nieves-directory")) != 0 ||
            send_test_tab_request(first, request, strlen(request)) != 1) {
            g_free(request);
            goto cleanup;
        }
        g_free(request);
        stage = 11;
        if (gtk_notebook_get_n_pages(notebook) != 3) goto cleanup;
        page = gtk_notebook_get_nth_page(notebook, 2);
        g_object_ref(page);
        opened = g_object_get_data(G_OBJECT(page), "nieves-session");
        deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
        while ((opened->child_pid <= 0 || session_has_active_process(opened)) && g_get_monotonic_time() < deadline) {
            while (g_main_context_iteration(NULL, FALSE)) {}
            g_usleep(1000);
        }
        opened_directory = session_directory(opened);
        if (opened->child_pid <= 0 || session_has_active_process(opened) || strcmp(opened_directory, directory) != 0) {
            g_free(opened_directory);
            g_object_unref(page);
            goto cleanup;
        }
        g_free(opened_directory);
        stage = 12;
        opened_pid = opened->child_pid;
        if (!on_window_key_pressed(NULL, GDK_KEY_w, 0, GDK_CONTROL_MASK, window)) {
            g_object_unref(page);
            goto cleanup;
        }
        dialog = g_object_get_data(G_OBJECT(page), "nieves-confirm-close");
        if (dialog != NULL) { g_object_unref(page); goto cleanup; }
        deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
        while (kill(opened_pid, 0) == 0 && g_get_monotonic_time() < deadline) {
            while (g_main_context_iteration(NULL, FALSE)) {}
            g_usleep(1000);
        }
        g_object_unref(page);
        if (kill(opened_pid, 0) == 0 || gtk_notebook_get_n_pages(notebook) != 2) goto cleanup;
        stage = 13;
        gtk_notebook_set_current_page(notebook, 1);
    }
    {
        GtkWindow *other = NULL;
        ImageSession *other_session;
        char *other_directory;
        new_window_clicked(NULL, window);
        for (GList *item = gtk_application_get_windows(application); item != NULL; item = item->next)
            if (item->data != window) other = item->data;
        if (other == NULL) goto cleanup;
        g_object_ref(other);
        other_session = active_session(other);
        deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
        while (other_session->child_pid <= 0 && g_get_monotonic_time() < deadline) {
            while (g_main_context_iteration(NULL, FALSE)) {}
            g_usleep(1000);
        }
        stage = 2;
        other_directory = session_directory(other_session);
        if (other_session->child_pid <= 0 || strcmp(other_directory, directory) != 0 || !session_has_own_socket(other_session) ||
            strcmp(other_session->socket_path, second_socket) == 0) {
            g_free(other_directory);
            gtk_window_destroy(other);
            g_object_unref(other);
            goto cleanup;
        }
        g_free(other_directory);
        stage = 3;
        deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
        while (session_has_active_process(other_session) && g_get_monotonic_time() < deadline) {
            while (g_main_context_iteration(NULL, FALSE)) {}
            g_usleep(1000);
        }
        if (session_has_active_process(other_session) ||
            !on_terminal_key_pressed(NULL, GDK_KEY_w, 0, GDK_CONTROL_MASK, other_session->terminal)) {
            gtk_window_destroy(other);
            g_object_unref(other);
            goto cleanup;
        }
        deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
        while (g_list_length(gtk_application_get_windows(application)) != 1 &&
               g_get_monotonic_time() < deadline) {
            while (g_main_context_iteration(NULL, FALSE)) {}
            g_usleep(1000);
        }
        if (g_list_length(gtk_application_get_windows(application)) != 1) {
            gtk_window_destroy(other);
            g_object_unref(other);
            goto cleanup;
        }
        g_object_unref(other);
    }
    stage = 4;
    {
        GtkWindow *other = NULL;
        GtkNotebook *other_notebook;
        ImageSession *other_first, *other_second;
        new_window_clicked(NULL, window);
        for (GList *item = gtk_application_get_windows(application); item != NULL; item = item->next)
            if (item->data != window) other = item->data;
        if (other == NULL) goto cleanup;
        g_object_ref(other);
        other_notebook = GTK_NOTEBOOK(gtk_window_get_child(other));
        other_first = active_session(other);
        add_terminal_tab(other, directory);
        other_second = active_session(other);
        deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
        while ((other_first->child_pid <= 0 || other_second->child_pid <= 0 ||
                session_has_active_process(other_first) || session_has_active_process(other_second)) &&
               g_get_monotonic_time() < deadline) {
            while (g_main_context_iteration(NULL, FALSE)) {}
            g_usleep(1000);
        }
        if (other_first->child_pid <= 0 || other_second->child_pid <= 0 ||
            session_has_active_process(other_first) || session_has_active_process(other_second) ||
            gtk_notebook_get_n_pages(other_notebook) != 2) {
            gtk_window_destroy(other);
            g_object_unref(other);
            goto cleanup;
        }
        gtk_window_close(other);
        dialog = g_object_get_data(G_OBJECT(other), "nieves-confirm-close");
        if (dialog != NULL || g_list_length(gtk_application_get_windows(application)) != 1) {
            gtk_window_destroy(other);
            g_object_unref(other);
            goto cleanup;
        }
        g_object_unref(other);
    }
    stage = 5;
    vte_terminal_feed_child(second->terminal, "while :; do sleep 1; done\n", -1);
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (!session_has_active_process(second) && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
    if (!session_has_active_process(second)) goto cleanup;
    gtk_notebook_set_current_page(notebook, 0);
    gtk_window_close(window);
    dialog = g_object_get_data(G_OBJECT(window), "nieves-confirm-close");
    if (dialog == NULL) goto cleanup;
    gtk_window_close(GTK_WINDOW(dialog));
    gtk_notebook_set_current_page(notebook, 1);
    if (gtk_notebook_get_n_pages(notebook) != 2 ||
        !on_terminal_key_pressed(NULL, GDK_KEY_w, 0, GDK_CONTROL_MASK, second->terminal)) goto cleanup;
    {
        char *path = g_strdup_printf("/proc/%ld/task/%ld/children", (long)second->child_pid, (long)second->child_pid);
        char *children = NULL;
        if (!g_file_get_contents(path, &children, NULL, NULL)) { g_free(path); goto cleanup; }
        command_pid = (GPid)g_ascii_strtoll(children, NULL, 10);
        g_free(children);
        g_free(path);
        if (command_pid <= 0) goto cleanup;
    }
    dialog = g_object_get_data(G_OBJECT(second_page), "nieves-confirm-close");
    if (dialog == NULL) goto cleanup;
    gtk_window_close(GTK_WINDOW(dialog));
    if (gtk_notebook_get_n_pages(notebook) != 2) goto cleanup;
    stage = 6;
    second_pid = second->child_pid;
    if (!on_terminal_key_pressed(NULL, GDK_KEY_w, 0, GDK_CONTROL_MASK, second->terminal)) goto cleanup;
    dialog = g_object_get_data(G_OBJECT(second_page), "nieves-confirm-close");
    if (dialog == NULL) goto cleanup;
    on_confirmation_accept(NULL, dialog);
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while ((gtk_notebook_get_n_pages(notebook) != 1 || kill(second_pid, 0) == 0 || test_process_running(command_pid)) &&
           g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
    if (gtk_notebook_get_n_pages(notebook) != 1 || kill(second_pid, 0) == 0 ||
        test_process_running(command_pid) || kill(first->child_pid, 0) != 0 ||
        gtk_notebook_get_show_tabs(notebook)) goto cleanup;
    stage = 7;
    first_pid = first->child_pid;
    gtk_window_close(window);
    dialog = g_object_get_data(G_OBJECT(window), "nieves-confirm-close");
    if (dialog != NULL) goto cleanup;
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while ((gtk_application_get_windows(application) != NULL ||
            g_file_test(first_socket, G_FILE_TEST_EXISTS) || g_file_test(second_socket, G_FILE_TEST_EXISTS) ||
            kill(first_pid, 0) == 0) &&
           g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
    if (gtk_application_get_windows(application) != NULL ||
        g_file_test(first_socket, G_FILE_TEST_EXISTS) || g_file_test(second_socket, G_FILE_TEST_EXISTS) || kill(first_pid, 0) == 0) {
        g_printerr("Ventanas: %u, sockets restantes: %d %d\n", g_list_length(gtk_application_get_windows(application)),
                   g_file_test(first_socket, G_FILE_TEST_EXISTS), g_file_test(second_socket, G_FILE_TEST_EXISTS));
        goto cleanup;
    }
    result = 0;
cleanup:
    g_free(actual);
    g_free(first_socket);
    g_free(second_socket);
cleanup_window:
    if (gtk_application_get_windows(application) != NULL) gtk_window_destroy(window);
    g_object_unref(window);
done:
    if (directory != NULL) g_rmdir(directory);
    g_free(directory);
    g_object_unref(application);
    if (result != 0) g_printerr("Falló el ciclo de vida de las pestañas (etapa %d)\n", stage);
    return result;
}

static gboolean window_opacity_matches(GtkWidget *window, double opacity)
{
#if defined(GDK_WINDOWING_X11)
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(window));
    GdkDisplay *display = gtk_widget_get_display(window);

    if (GDK_IS_X11_DISPLAY(display)) {
        Display *xdisplay = gdk_x11_display_get_xdisplay(display);
        Atom property = XInternAtom(xdisplay, "_NET_WM_WINDOW_OPACITY", False);
        Atom type;
        int format;
        unsigned long count, remaining;
        unsigned char *data = NULL;
        gboolean valid;
        int status;

        if (surface == NULL) return FALSE;
        status = XGetWindowProperty(xdisplay, gdk_x11_surface_get_xid(surface), property,
                                    0, 1, False, XA_CARDINAL, &type, &format,
                                    &count, &remaining, &data);
        valid = status == Success && type == XA_CARDINAL && format == 32 && count == 1 &&
            fabs((double)(*(unsigned long *)data & 0xffffffffUL) / 4294967295.0 - opacity) < 0.01;
        if (data != NULL) XFree(data);
        return valid;
    }
#endif
    return fabs(gtk_widget_get_opacity(window) - opacity) < 0.005;
}

static int test_opacity_config(void)
{
    char *directory = g_dir_make_tmp("nieves-opacity-test-XXXXXX", NULL);
    char *path = g_build_filename(directory, "theme.conf", NULL);
    char *previous_profile = g_strdup(g_getenv("NIEVES_PROFILE"));
    Theme theme;
    int result = 1;

    g_unsetenv("NIEVES_PROFILE");
    if (!g_file_set_contents(path, "window_opacity=0\n", -1, NULL)) goto done;
    theme_load(&theme, path);
    if (theme.window_opacity != 0) goto done;
    if (!g_file_set_contents(path, "window_opacity=100\nwindow_opacity=101\nwindow_opacity=-1\n", -1, NULL)) goto done;
    theme_load(&theme, path);
    if (theme.window_opacity != 100) goto done;
    if (!g_file_set_contents(path, "window_width=1000\n", -1, NULL)) goto done;
    theme_load(&theme, path);
    if (theme.window_opacity != 100) goto done;
    result = 0;
done:
    if (previous_profile != NULL) g_setenv("NIEVES_PROFILE", previous_profile, TRUE);
    else g_unsetenv("NIEVES_PROFILE");
    if (result != 0) g_printerr("La configuración de opacidad no se cargó correctamente\n");
    g_remove(path);
    g_rmdir(directory);
    g_free(previous_profile);
    g_free(path);
    g_free(directory);
    return result;
}

static void feed_title(VteTerminal *terminal, const char *sequence)
{
    GMainLoop *loop = g_main_loop_new(NULL, FALSE);

    vte_terminal_feed(terminal, sequence, -1);
    g_timeout_add(100, stop_loop, loop);
    g_main_loop_run(loop);
    g_main_loop_unref(loop);
}

static int test_clear_and_image_ordering(void)
{
    char *directory = g_dir_make_tmp("nieves-image-order-XXXXXX", NULL);
    char *path = g_build_filename(directory, "image.png", NULL);
    GdkPixbuf *pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 8, 8);
    GtkWidget *window = gtk_window_new();
    GtkWidget *terminal = vte_terminal_new();
    struct sockaddr_un destination = {0};
    int sender = -1;
    int result = 1;

    g_object_ref_sink(window);
    gtk_window_set_child(GTK_WINDOW(window), terminal);
    gtk_window_present(GTK_WINDOW(window));
    gdk_pixbuf_fill(pixbuf, 0xff0000ff);
    if (!gdk_pixbuf_save(pixbuf, path, "png", NULL, NULL) || !setup_image_socket(session)) goto done;
    image_terminal = VTE_TERMINAL(terminal);
    image_layer = GTK_FIXED(gtk_fixed_new());
    g_object_ref_sink(image_layer);
    last_clear_pid = 0;
    last_clear_sequence = 0;
    marker_received = FALSE;
    g_signal_connect(terminal, "window-title-changed", G_CALLBACK(on_terminal_title_changed), NULL);
    sender = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (sender < 0) goto done;
    destination.sun_family = AF_UNIX;
    g_strlcpy(destination.sun_path, image_socket_path, sizeof(destination.sun_path));
    feed_title(image_terminal, "\033]2;NIEVES_ICAT_123_2\007");
    if (!marker_received ||
        sendto(sender, "CLEAR_123_1", sizeof("CLEAR_123_1"), 0,
               (struct sockaddr *)&destination, sizeof(destination)) < 0 ||
        !receive_image(image_socket_fd, G_IO_IN, NULL) || !marker_received) goto done;
    if (sendto(sender, path, strlen(path) + 1, 0,
               (struct sockaddr *)&destination, sizeof(destination)) < 0 ||
        !receive_image(image_socket_fd, G_IO_IN, NULL) || terminal_images == NULL) goto done;
    if (sendto(sender, "CLEAR_123_3", sizeof("CLEAR_123_3"), 0,
               (struct sockaddr *)&destination, sizeof(destination)) < 0 ||
        !receive_image(image_socket_fd, G_IO_IN, NULL) || terminal_images != NULL) goto done;
    feed_title(image_terminal, "\033]2;NIEVES_ICAT_123_1\007");
    if (marker_received) goto done;
    feed_title(image_terminal, "\033]2;NIEVES_ICAT_123_4\007");
    if (!marker_received) goto done;
    result = 0;
done:
    if (result != 0) g_printerr("La limpieza no respetó el orden de las imágenes\n");
    if (image_layer != NULL) {
        clear_terminal_images(session);
        g_object_unref(image_layer);
    }
    image_layer = NULL;
    image_terminal = NULL;
    if (sender >= 0) close(sender);
    if (image_socket_source != 0) g_source_remove(image_socket_source);
    image_socket_source = 0;
    if (image_socket_fd >= 0) close(image_socket_fd);
    image_socket_fd = -1;
    if (image_socket_path[0] != '\0') unlink(image_socket_path);
    image_socket_path[0] = '\0';
    gtk_window_destroy(GTK_WINDOW(window));
    g_object_unref(window);
    g_object_unref(pixbuf);
    g_remove(path);
    g_rmdir(directory);
    g_free(path);
    g_free(directory);
    return result;
}

static int test_terminal_links(void)
{
    GtkWidget *window = gtk_window_new();
    VteTerminal *terminal = VTE_TERMINAL(vte_terminal_new());
    ImageSession session = {0};
    char *directory = g_dir_make_tmp("nieves-links-XXXXXX", NULL);
    char *file = NULL, *with_line = NULL, *resolved = NULL;
    gboolean found_url = FALSE, found_path = FALSE, found_file = FALSE;
    int result = 1;
    g_object_ref_sink(window);
    session.window = GTK_WINDOW(window);
    session.terminal = terminal;
    session.child_pid = getpid();
    gtk_window_set_default_size(GTK_WINDOW(window), 800, 200);
    gtk_window_set_child(GTK_WINDOW(window), GTK_WIDGET(terminal));
    setup_terminal_links(&session);
    gtk_window_present(GTK_WINDOW(window));
    if (directory == NULL) goto done;
    file = g_build_filename(directory, "example.c", NULL);
    if (!g_file_set_contents(file, "test", -1, NULL)) goto done;
    with_line = g_strconcat(file, ":42:7", NULL);
    resolved = resolve_link_directory(&session, with_line);
    if (g_strcmp0(resolved, directory) != 0) goto done;
    g_clear_pointer(&resolved, g_free);
    resolved = resolve_link_directory(&session, "src/gui.c:42");
    if (resolved == NULL || !g_str_has_suffix(resolved, "/nieves-terminal/src")) goto done;
    g_clear_pointer(&resolved, g_free);
    if (resolve_link_directory(&session, "/no-such-nieves-link/file.c:42") != NULL ||
        !valid_web_url("https://example.com/a?b=1") || !valid_web_url("http://example.com") ||
        valid_web_url("file:///etc/passwd") || valid_web_url("javascript:alert(1)") ||
        valid_web_url("https://example.com\nunsafe")) goto done;
    feed_title(terminal, "https://example.com/test src/gui.c:42 test.txt\r\n");
    for (int x = 1; x < gtk_widget_get_width(GTK_WIDGET(terminal)); x += 3) {
        int tag = -1;
        char *match = vte_terminal_check_match_at(terminal, x, vte_terminal_get_char_height(terminal) / 2, &tag);
        if (g_strcmp0(match, "https://example.com/test") == 0 &&
            tag == GPOINTER_TO_INT(g_object_get_data(G_OBJECT(terminal), "nieves-url-tag")) - 1) found_url = TRUE;
        if (g_strcmp0(match, "src/gui.c:42") == 0) found_path = TRUE;
        if (g_strcmp0(match, "test.txt") == 0) found_file = TRUE;
        g_free(match);
    }
    if (!found_url || !found_path || !found_file) goto done;
    {
        const char *addresses[] = {"192.168.20.157:42629", "https://192.168.20.157:8443/path"};
        char *normalized = web_match_url("192.168.20.157:42629,", TRUE);
        if (g_strcmp0(normalized, "http://192.168.20.157:42629") != 0 || !valid_web_url(normalized)) {
            g_free(normalized);
            goto done;
        }
        g_free(normalized);
        normalized = web_match_url("http://[::1]:8080/", FALSE);
        if (g_strcmp0(normalized, "http://[::1]:8080/") != 0 || !valid_web_url(normalized)) {
            g_free(normalized);
            goto done;
        }
        g_free(normalized);
        feed_title(terminal, "192.168.20.157:42629\r\nhttps://192.168.20.157:8443/path\r\n");
        for (guint row = 0; row < G_N_ELEMENTS(addresses); row++) {
            for (guint column = 0; column < strlen(addresses[row]); column++) {
                int tag = -1;
                int x = (int)((column + 0.5) * vte_terminal_get_char_width(terminal));
                int y = (int)((row + 1.5) * vte_terminal_get_char_height(terminal));
                char *match = vte_terminal_check_match_at(terminal, x, y, &tag);
                int expected = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(terminal), row == 0 ? "nieves-ip-tag" : "nieves-url-tag")) - 1;
                gboolean correct = g_strcmp0(match, addresses[row]) == 0 && tag == expected;
                g_free(match);
                if (!correct) goto done;
            }
        }
    }
    confirm_web_link(GTK_WINDOW(window), "https://example.com/test");
    {
        GListModel *windows = gtk_window_get_toplevels();
        gboolean found_dialog = FALSE;
        for (guint index = 0; index < g_list_model_get_n_items(windows); index++) {
            GtkWindow *dialog = g_list_model_get_item(windows, index);
            if (gtk_window_get_transient_for(dialog) == GTK_WINDOW(window) &&
                g_strcmp0(g_object_get_data(G_OBJECT(dialog), "nieves-url"), "https://example.com/test") == 0) {
                found_dialog = TRUE;
                gtk_window_close(dialog);
            }
            g_object_unref(dialog);
        }
        if (!found_dialog) goto done;
    }
    result = 0;
done:
    if (result != 0) g_printerr("Falló la detección o resolución de enlaces y rutas\n");
    g_free(resolved);
    g_free(with_line);
    if (file != NULL) g_remove(file);
    g_free(file);
    if (directory != NULL) g_rmdir(directory);
    g_free(directory);
    gtk_window_destroy(GTK_WINDOW(window));
    g_object_unref(window);
    return result;
}

static int test_terminal_shortcuts(void)
{
    GtkWidget *window = gtk_window_new();
    VteTerminal *terminal = VTE_TERMINAL(vte_terminal_new());
    int result = 1;
    g_object_ref_sink(window);
    gtk_window_set_child(GTK_WINDOW(window), GTK_WIDGET(terminal));
    gtk_window_present(GTK_WINDOW(window));
    if (!on_terminal_key_pressed(NULL, GDK_KEY_plus, 0, GDK_CONTROL_MASK | GDK_SHIFT_MASK, terminal) ||
        vte_terminal_get_font_scale(terminal) <= 1.0 ||
        !on_terminal_key_pressed(NULL, GDK_KEY_minus, 0, GDK_CONTROL_MASK, terminal) ||
        vte_terminal_get_font_scale(terminal) < 0.999 || vte_terminal_get_font_scale(terminal) > 1.001 ||
        on_terminal_key_pressed(NULL, GDK_KEY_v, 0, GDK_CONTROL_MASK, terminal) ||
        !on_terminal_key_pressed(NULL, GDK_KEY_v, 0, GDK_CONTROL_MASK | GDK_SHIFT_MASK, terminal)) goto done;
    for (int index = 0; index < 40; index++)
        on_terminal_key_pressed(NULL, GDK_KEY_plus, 0, GDK_CONTROL_MASK, terminal);
    if (vte_terminal_get_font_scale(terminal) > 3.0) goto done;
    for (int index = 0; index < 60; index++)
        on_terminal_key_pressed(NULL, GDK_KEY_minus, 0, GDK_CONTROL_MASK, terminal);
    if (vte_terminal_get_font_scale(terminal) < 0.5) goto done;
    result = 0;
done:
    if (result != 0) g_printerr("Fallaron los atajos de zoom o pegado\n");
    gtk_window_destroy(GTK_WINDOW(window));
    g_object_unref(window);
    return result;
}

static int test_terminal_search(void)
{
    GtkWidget *window = gtk_window_new();
    VteTerminal *terminal = VTE_TERMINAL(vte_terminal_new());
    GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *menu;
    TerminalSearch *search;
    GtkAdjustment *adjustment;
    GString *text = g_string_new(NULL);
    GError *error = NULL;
    double previous_position, earlier_position, next_position;
    int index;
    int result = 1;

    g_object_ref_sink(window);
    gtk_window_set_default_size(GTK_WINDOW(window), 600, 180);
    menu = setup_terminal_menu(terminal);
    gtk_box_append(GTK_BOX(content), setup_terminal_search(terminal));
    gtk_widget_set_vexpand(GTK_WIDGET(terminal), TRUE);
    gtk_box_append(GTK_BOX(content), GTK_WIDGET(terminal));
    gtk_window_set_child(GTK_WINDOW(window), content);
    search = g_object_get_data(G_OBJECT(terminal), "terminal-search");
    gtk_window_present(GTK_WINDOW(window));
    vte_terminal_set_scrollback_lines(terminal, 1000);
    for (index = 0; index < 70; index++) {
        if (index == 5 || index == 55) g_string_append(text, "café literal.*[x]\r\n");
        else g_string_append_printf(text, "fila %d literalZZx\r\n", index);
    }
    feed_title(terminal, text->str);
    if (!terminal_search_set_text(terminal, "literal.*[x]", &error) ||
        !vte_terminal_search_find_previous(terminal)) goto done;
    feed_title(terminal, "");
    adjustment = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(terminal));
    previous_position = gtk_adjustment_get_value(adjustment);
    if (!vte_terminal_search_find_previous(terminal)) goto done;
    feed_title(terminal, "");
    earlier_position = gtk_adjustment_get_value(adjustment);
    if (earlier_position >= previous_position) goto done;
    if (!vte_terminal_search_find_next(terminal)) goto done;
    feed_title(terminal, "");
    next_position = gtk_adjustment_get_value(adjustment);
    if (next_position <= earlier_position) goto done;
    if (!vte_terminal_search_find_next(terminal)) goto done;
    feed_title(terminal, "");
    if (gtk_adjustment_get_value(adjustment) >= next_position) goto done;
    if (!vte_terminal_search_find_previous(terminal)) goto done;
    feed_title(terminal, "");
    if (gtk_adjustment_get_value(adjustment) <= earlier_position) goto done;
    if (!terminal_search_set_text(terminal, "no existe", &error) ||
        vte_terminal_search_find_next(terminal)) goto done;
    if (!terminal_search_set_text(terminal, "", &error) ||
        vte_terminal_search_get_regex(terminal) != NULL) goto done;
    if (!on_terminal_key_pressed(NULL, GDK_KEY_F, 0, GDK_CONTROL_MASK | GDK_SHIFT_MASK, terminal) ||
        !gtk_widget_get_visible(search->bar)) goto done;
    gtk_editable_set_text(GTK_EDITABLE(search->entry), "literal.*[x]");
    if (!gtk_widget_get_sensitive(search->previous) || !gtk_widget_get_sensitive(search->next) ||
        strcmp(gtk_label_get_text(GTK_LABEL(search->status)), "") != 0) goto done;
    g_signal_emit_by_name(search->previous, "clicked");
    g_signal_emit_by_name(search->next, "clicked");
    gtk_editable_set_text(GTK_EDITABLE(search->entry), "no existe");
    if (strcmp(gtk_label_get_text(GTK_LABEL(search->status)), "Sin coincidencias") != 0) goto done;
    gtk_editable_set_text(GTK_EDITABLE(search->entry), "café");
    if (strcmp(gtk_label_get_text(GTK_LABEL(search->status)), "") != 0) goto done;
    gtk_editable_set_text(GTK_EDITABLE(search->entry), "");
    if (gtk_widget_get_sensitive(search->next) || vte_terminal_search_get_regex(terminal) != NULL) goto done;
    if (!search_key_pressed(NULL, GDK_KEY_Escape, 0, 0, search) ||
        gtk_widget_get_visible(search->bar) || gtk_window_get_focus(GTK_WINDOW(window)) != GTK_WIDGET(terminal)) goto done;
    if (!gtk_widget_activate_action(GTK_WIDGET(terminal), "nieves.search", NULL) ||
        !gtk_widget_get_visible(search->bar)) goto done;
    if (!search_key_pressed(NULL, GDK_KEY_Return, 0, GDK_SHIFT_MASK, search)) goto done;
    result = 0;
done:
    if (result != 0) g_printerr("La búsqueda de VTE en el historial falló: %s\n", error != NULL ? error->message : "resultado inesperado");
    g_clear_error(&error);
    g_string_free(text, TRUE);
    if (gtk_widget_get_parent(menu) != NULL) gtk_widget_unparent(menu);
    gtk_window_destroy(GTK_WINDOW(window));
    g_object_unref(window);
    return result;
}

static int test_profile_in_window(void)
{
    char *root = g_dir_make_tmp("nieves-profile-test-XXXXXX", NULL);
    char *directory;
    char *path;
    GtkWidget *window;
    GtkWidget *terminal;
    const PangoFontDescription *font;
    Theme theme;
    int width, height;
    int result = 1;

    if (root == NULL) return 1;
    directory = g_build_filename(root, "nieves-terminal", "profiles", NULL);
    path = g_build_filename(directory, "gui-test.conf", NULL);
    if (g_mkdir_with_parents(directory, 0700) != 0 ||
        !g_file_set_contents(path, "normal_text_font_family=DejaVu Sans Mono\n"
                             "normal_text_font_size=15\nterminal_background=#123456\n"
                             "window_width=1234\nwindow_height=700\nwindow_opacity=65\n", -1, NULL)) goto done;
    g_setenv("XDG_CONFIG_HOME", root, TRUE);
    g_unsetenv("NIEVES_PROFILE");
    {
        char *selection = g_build_filename(root, "nieves-terminal", "selected-profile", NULL);
        char *arguments[] = {"nieves-terminal", NULL};
        int selected = g_file_set_contents(selection, "gui-test", -1, NULL) &&
                       theme_profile_options(1, arguments) == 0;
        g_remove(selection);
        g_free(selection);
        if (!selected) goto done;
    }
    window = gtk_window_new();
    g_object_ref_sink(window);
    terminal = vte_terminal_new();
    g_object_ref_sink(terminal);
    app_initialize_terminal(GTK_WINDOW(window), VTE_TERMINAL(terminal), &theme);
    gtk_widget_realize(window);
    app_apply_window_opacity(GTK_WINDOW(window), &theme);
    gtk_window_get_default_size(GTK_WINDOW(window), &width, &height);
    font = vte_terminal_get_font(VTE_TERMINAL(terminal));
    if (width == 1234 && height == 700 && theme.window_opacity == 65 &&
        window_opacity_matches(window, 0.65) &&
        strcmp(theme.terminal_background, "#123456") == 0 &&
        strcmp(pango_font_description_get_family(font), "DejaVu Sans Mono") == 0 &&
        pango_font_description_get_size(font) == 15 * PANGO_SCALE) {
        result = 0;
    } else {
        g_printerr("La ventana no aplicó los ajustes del perfil\n");
    }
    g_object_unref(terminal);
    gtk_window_destroy(GTK_WINDOW(window));
    g_object_unref(window);
done:
    g_remove(path);
    g_rmdir(directory);
    {
        char *parent = g_path_get_dirname(directory);
        g_rmdir(parent);
        g_free(parent);
    }
    g_rmdir(root);
    g_free(path);
    g_free(directory);
    g_free(root);
    return result;
}

static void set_preview_font(Preferences *preferences, int size)
{
    PangoFontDescription *font = pango_font_description_new();
    pango_font_description_set_family(font, "Monospace");
    pango_font_description_set_size(font, size * PANGO_SCALE);
#if GTK_CHECK_VERSION(4, 10, 0)
    gtk_font_dialog_button_set_font_desc(GTK_FONT_DIALOG_BUTTON(preferences->font), font);
#else
    gtk_font_chooser_set_font_desc(GTK_FONT_CHOOSER(preferences->font), font);
    g_signal_emit_by_name(preferences->font, "font-set");
#endif
    pango_font_description_free(font);
}

static int test_preferences_draft(void)
{
    char *root = g_dir_make_tmp("nieves-preferences-test-XXXXXX", NULL);
    char *directory = g_build_filename(root, "nieves-terminal", "profiles", NULL);
    char *path = g_build_filename(directory, "work.conf", NULL);
    char *other = g_build_filename(directory, "other.conf", NULL);
    GtkWidget *window = gtk_window_new();
    GtkWidget *terminal = vte_terminal_new();
    PreferencesState state = {0};
    Preferences *preferences;
    Theme loaded;
    char *contents = NULL;
    GdkRGBA color;
    int original_size;
    int result = 1;

    g_object_ref_sink(window);
    gtk_window_set_child(GTK_WINDOW(window), terminal);
    g_setenv("XDG_CONFIG_HOME", root, TRUE);
    g_unsetenv("NIEVES_PROFILE");
    app_initialize_terminal(GTK_WINDOW(window), VTE_TERMINAL(terminal), &state.theme);
    gtk_widget_realize(window);
    app_apply_window_opacity(GTK_WINDOW(window), &state.theme);
    original_size = state.theme.font_size;
    preferences_open(GTK_WINDOW(window), VTE_TERMINAL(terminal), &state);
    preferences = g_object_get_data(G_OBJECT(g_object_get_data(G_OBJECT(window), "preferences-window")), "preferences");
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(preferences->values[2].widget), 60);
    if (state.theme.window_opacity != 100 || preferences->draft.window_opacity != 60 ||
        fabs(gtk_widget_get_opacity(window) - 1.0) > 0.005 ||
        fabs(gtk_widget_get_opacity(GTK_WIDGET(preferences->preview)) - 0.60) > 0.005) goto done;
    gdk_rgba_parse(&color, "#123456");
#if GTK_CHECK_VERSION(4, 10, 0)
    gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(preferences->colors[1].color), &color);
#else
    gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(preferences->colors[1].color), &color);
    g_signal_emit_by_name(preferences->colors[1].color, "color-set");
#endif
    if (strcmp(preferences->draft.terminal_background, "#123456") != 0 ||
        strcmp(state.theme.terminal_background, "#123456") == 0) goto done;
    set_preview_font(preferences, 17);
    if (state.theme.font_size != original_size || g_file_test(path, G_FILE_TEST_EXISTS) ||
        pango_font_description_get_size(vte_terminal_get_font(VTE_TERMINAL(terminal))) != original_size * PANGO_SCALE ||
        pango_font_description_get_size(vte_terminal_get_font(preferences->preview)) != 17 * PANGO_SCALE) goto done;
    restore_clicked(NULL, preferences);
    if (preferences->draft.font_size != original_size || preferences->draft.window_opacity != 100 ||
        strcmp(preferences->draft.terminal_background, state.theme.terminal_background) != 0) goto done;
    set_preview_font(preferences, 18);
    apply_clicked(NULL, preferences);
    if (state.theme.font_size != original_size || g_file_test(path, G_FILE_TEST_EXISTS)) goto done;
    if (g_mkdir_with_parents(directory, 0700) != 0 || !g_file_set_contents(other, "unchanged", -1, NULL)) goto done;
    gtk_editable_set_text(GTK_EDITABLE(preferences->profile), "other");
    apply_clicked(NULL, preferences);
    if (state.profile != NULL || !g_file_get_contents(other, &contents, NULL, NULL) || strcmp(contents, "unchanged") != 0) goto done;
    g_clear_pointer(&contents, g_free);
    gtk_editable_set_text(GTK_EDITABLE(preferences->profile), "work");
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(preferences->values[2].widget), 70);
    apply_clicked(NULL, preferences);
    if (state.profile == NULL || strcmp(state.profile, "work") != 0 || state.theme.font_size != 18 ||
        state.theme.window_opacity != 70 || !window_opacity_matches(window, 0.70) ||
        pango_font_description_get_size(vte_terminal_get_font(VTE_TERMINAL(terminal))) != 18 * PANGO_SCALE) goto done;
    set_preview_font(preferences, 19);
    apply_clicked(NULL, preferences);
    if (state.theme.font_size != 19) goto done;
    g_setenv("NIEVES_PROFILE", "work", TRUE);
    theme_load(&loaded, "theme.conf");
    if (loaded.font_size != 19 || loaded.window_opacity != 70) goto done;
    set_preview_font(preferences, 20);
    gtk_window_close(preferences->window);
    if (state.theme.font_size != 19 || g_object_get_data(G_OBJECT(window), "preferences-window") != NULL) goto done;
    theme_load(&loaded, "theme.conf");
    if (loaded.font_size != 19 ||
        pango_font_description_get_size(vte_terminal_get_font(VTE_TERMINAL(terminal))) != 19 * PANGO_SCALE) goto done;
    preferences_open(GTK_WINDOW(window), VTE_TERMINAL(terminal), &state);
    preferences = g_object_get_data(G_OBJECT(g_object_get_data(G_OBJECT(window), "preferences-window")), "preferences");
    if (preferences->draft.font_size != 19) goto done;
    g_free(state.profile);
    state.profile = g_strdup("other");
    apply_clicked(NULL, preferences);
    if (strstr(gtk_label_get_text(GTK_LABEL(preferences->error)), "perfil cambió") == NULL) goto done;
    g_free(state.profile);
    state.profile = g_strdup("work");
    set_preview_font(preferences, 21);
    if (g_remove(path) != 0) goto done;
    apply_clicked(NULL, preferences);
    if (state.theme.font_size != 19 || g_file_test(path, G_FILE_TEST_EXISTS) ||
        pango_font_description_get_size(vte_terminal_get_font(VTE_TERMINAL(terminal))) != 19 * PANGO_SCALE) goto done;
    gtk_window_close(preferences->window);
    result = 0;
done:
    if (result != 0) g_printerr("La vista previa o la aplicación del perfil falló\n");
    g_free(contents);
    gtk_window_destroy(GTK_WINDOW(window));
    g_object_unref(window);
    g_free(state.profile);
    g_unsetenv("NIEVES_PROFILE");
    g_remove(path);
    g_remove(other);
    g_rmdir(directory);
    {
        char *parent = g_path_get_dirname(directory);
        g_rmdir(parent);
        g_free(parent);
    }
    g_rmdir(root);
    g_free(other);
    g_free(path);
    g_free(directory);
    g_free(root);
    return result;
}

typedef struct {
    GMainLoop *loop;
    VteTerminal *terminal;
    gboolean spawned;
    gboolean failed;
    gboolean exited;
    GPid pid;
    int stage;
    glong target_row;
} ImageTest;

static void image_test_spawned(VteTerminal *terminal, GPid pid, GError *error, gpointer data)
{
    ImageTest *test = data;
    (void)terminal;
    if (error != NULL) {
        g_printerr("No se pudo iniciar la shell de prueba: %s\n", error->message);
        test->failed = TRUE;
    } else {
        test->pid = pid;
        test->spawned = TRUE;
    }
}

static void image_test_exited(VteTerminal *terminal, int status, gpointer data)
{
    ImageTest *test = data;
    (void)terminal;
    (void)status;
    test->exited = TRUE;
}

static gboolean image_test_ready(gpointer data)
{
    ImageTest *test = data;
    glong column, row;
    gboolean ready = FALSE;

    vte_terminal_get_cursor_position(test->terminal, &column, &row);
    if (test->stage == 0) ready = test->spawned && column > 0;
    if (test->stage == 1 && terminal_images != NULL) {
        TerminalImage *image = terminal_images->data;
        ready = row > image->row && column > 0;
    }
    if (test->stage == 15 && g_list_length(terminal_images) >= (guint)test->target_row) {
        TerminalImage *image = g_list_last(terminal_images)->data;
        ready = row > image->row && column > 0;
    }
    if (test->stage == 16) {
        PreferencesState *state = g_object_get_data(G_OBJECT(test->terminal), "preferences-state");
        ready = state != NULL && (test->target_row == 0 ? state->profile == NULL :
                                 g_strcmp0(state->profile, "work") == 0);
    }
        if (test->stage == 2 && terminal_images == NULL && column > 0) {
    #if VTE_CHECK_VERSION(0, 76, 0)
        char *text = vte_terminal_get_text_format(test->terminal, VTE_FORMAT_TEXT);
    #else
        char *text = vte_terminal_get_text(test->terminal, NULL, NULL, NULL);
    #endif
        ready = text != NULL && strstr(text, "CLEAR_DONE") != NULL && strstr(text, "icat first.png") == NULL &&
            strstr(text, "clear") == NULL && strstr(text, "log-line-8000") == NULL;
        g_free(text);
        }
    if (test->stage == 3) ready = row >= test->target_row && column > 0;
    if (test->stage == 13)
        ready = g_strcmp0(vte_terminal_get_window_title(test->terminal), "LARGE_LOG_DONE") == 0;
    if (test->stage == 4) ready = test->exited;
    if (test->stage == 5)
        ready = pango_font_description_get_size(vte_terminal_get_font(test->terminal)) == 17 * PANGO_SCALE;
    if (test->stage == 6 || test->stage == 8 || test->stage == 14) {
#if VTE_CHECK_VERSION(0, 76, 0)
        char *text = vte_terminal_get_text_format(test->terminal, VTE_FORMAT_TEXT);
#else
        char *text = vte_terminal_get_text(test->terminal, NULL, NULL, NULL);
#endif
        ready = text != NULL && strstr(text, test->stage == 6 ? "TUI_TEST" :
                           test->stage == 8 ? "Tasks:" : "GPU") != NULL &&
                terminal_images != NULL && !gtk_widget_get_visible(GTK_WIDGET(image_layer));
        g_free(text);
    }
    if (test->stage == 7)
        ready = terminal_images != NULL && gtk_widget_get_visible(GTK_WIDGET(image_layer)) && column > 0;
    if (test->stage == 9 && terminal_images != NULL) {
        TerminalImage *latest = g_list_last(terminal_images)->data;
        ready = latest->row >= test->target_row && row > latest->row && column > 0;
    }
    if (test->stage == 10 || test->stage == 11 || test->stage == 12) {
#if VTE_CHECK_VERSION(0, 76, 0)
        char *text = vte_terminal_get_text_format(test->terminal, VTE_FORMAT_TEXT);
#else
        char *text = vte_terminal_get_text(test->terminal, NULL, NULL, NULL);
#endif
        const char *marker = test->stage == 10 ? "XWRAPENDZ" :
            test->stage == 11 ? "WRAPSYNC" : "XWRAPSTARTQ";
        ready = text != NULL && strstr(text, marker) != NULL;
        if (ready && (test->stage == 10 || test->stage == 12)) {
            const char *first = strstr(text, "XWRAPSTART");
            if (first == NULL || strstr(first + 1, "XWRAPSTART") != NULL) {
                g_printerr("La línea larga dejó copias en la pantalla\n");
                test->failed = TRUE;
            }
        }
        g_free(text);
    }
    if (ready || test->failed) {
        g_main_loop_quit(test->loop);
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static gboolean wait_for_image_test(ImageTest *test, int stage)
{
    guint check;
    guint timeout;
    gboolean success;

    test->stage = stage;
    test->loop = g_main_loop_new(NULL, FALSE);
    check = g_timeout_add(10, image_test_ready, test);
    timeout = g_timeout_add(stage == 13 ? 30000 : 5000, stop_loop, test->loop);
    g_main_loop_run(test->loop);
    success = g_main_context_find_source_by_id(NULL, check) == NULL && !test->failed;
    if (!success) {
        glong column, row;
        vte_terminal_get_cursor_position(test->terminal, &column, &row);
        g_printerr("La etapa %d no terminó (fila %ld, columna %ld, objetivo %ld)\n",
                   stage, row, column, test->target_row);
    }
    if (g_main_context_find_source_by_id(NULL, check) != NULL) g_source_remove(check);
    if (g_main_context_find_source_by_id(NULL, timeout) != NULL) g_source_remove(timeout);
    g_main_loop_unref(test->loop);
    return success;
}

static int test_real_image_commands(void)
{
    char *directory = g_dir_make_tmp("nieves-image-test-XXXXXX", NULL);
    char *first = g_build_filename(directory, "first.png", NULL);
    char *second = g_build_filename(directory, "second.png", NULL);
    char *log_path = g_build_filename(directory, "log.txt", NULL);
    char *large_log_path = g_build_filename(directory, "large-log.txt", NULL);
    char *bashrc = g_build_filename(directory, ".bashrc_nt", NULL);
    char *profile_directory = g_build_filename(directory, ".config", "nieves-terminal", "profiles", NULL);
    char *profile_path = g_build_filename(profile_directory, "work.conf", NULL);
    char *selection_path = g_build_filename(directory, ".config", "nieves-terminal", "selected-profile", NULL);
    char *config_home = g_build_filename(directory, ".config", NULL);
    char *previous_config_home = g_strdup(g_getenv("XDG_CONFIG_HOME"));
    char *previous_profile = g_strdup(g_getenv("NIEVES_PROFILE"));
    char *history = g_build_filename(directory, ".nieves_history", NULL);
    char *current = g_get_current_dir();
    char *shell = g_build_filename(current, "build", "nieves-shell", NULL);
    char *htop = g_find_program_in_path("htop");
    char *command[] = {shell, NULL};
    char **environment = g_get_environ();
    GdkPixbuf *pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 60, 160);
    GtkWidget *window = gtk_window_new();
    GtkWidget *overlay = gtk_overlay_new();
    GtkWidget *terminal = vte_terminal_new();
    ImageTest test = {0};
    PreferencesState profile_state = {0};
    TerminalImage *image;
    glong column, initial_row;
    guchar first_pixels[60 * 160 * 4] = {0}, second_pixels[60 * 160 * 4] = {0};
    GString *log = g_string_new(NULL);
    gint64 started;
    int index;
    int result = 1;

    g_object_ref_sink(window);
    gdk_pixbuf_fill(pixbuf, 0xff0000ff);
    if (!gdk_pixbuf_save(pixbuf, first, "png", NULL, NULL)) goto done;
    gdk_pixbuf_fill(pixbuf, 0x0000ffff);
    if (!gdk_pixbuf_save(pixbuf, second, "png", NULL, NULL)) goto done;
    for (index = 1; index <= 8000; index++) g_string_append_printf(log, "log-line-%d\n", index);
    if (!g_file_set_contents(log_path, log->str, (gssize)log->len, NULL)) goto done;
    g_string_truncate(log, 0);
    for (index = 1; index <= 100000; index++)
        g_string_append_printf(log, "large-log-line-%06d abcdefghijklmnopqrstuvwxyz ABCDEFGHIJKLMNOPQRSTUVWXYZ 0123456789\n", index);
    if (!g_file_set_contents(large_log_path, log->str, (gssize)log->len, NULL)) goto done;
    if (g_mkdir_with_parents(profile_directory, 0700) != 0 ||
        !g_file_set_contents(profile_path, "normal_text_font_size=17\nwindow_opacity=45\n", -1, NULL)) goto done;
    g_setenv("XDG_CONFIG_HOME", config_home, TRUE);
    g_unsetenv("NIEVES_PROFILE");
    if (!setup_image_socket(session)) goto done;
    image_terminal = VTE_TERMINAL(terminal);
    profile_state.theme.window_opacity = 100;
    g_object_set_data(G_OBJECT(window), "preferences-state", &profile_state);
    g_object_set_data(G_OBJECT(terminal), "preferences-state", &profile_state);
    image_layer = GTK_FIXED(gtk_fixed_new());
    gtk_widget_set_can_target(GTK_WIDGET(image_layer), FALSE);
    gtk_widget_set_overflow(GTK_WIDGET(image_layer), GTK_OVERFLOW_HIDDEN);
    gtk_overlay_set_child(GTK_OVERLAY(overlay), terminal);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), GTK_WIDGET(image_layer));
    gtk_window_set_default_size(GTK_WINDOW(window), 900, 280);
    gtk_window_set_child(GTK_WINDOW(window), overlay);
    g_signal_connect(terminal, "window-title-changed", G_CALLBACK(on_terminal_title_changed), NULL);
    g_signal_connect(window, "map", G_CALLBACK(on_window_map), NULL);
    g_signal_connect(terminal, "child-exited", G_CALLBACK(image_test_exited), &test);
    g_signal_connect(terminal, "contents-changed", G_CALLBACK(on_image_contents_changed), NULL);
    g_signal_connect(gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(terminal)),
                     "value-changed", G_CALLBACK(on_scroll_changed), NULL);
    gtk_window_present(GTK_WINDOW(window));
    environment = g_environ_setenv(environment, "HOME", directory, TRUE);
    environment = g_environ_setenv(environment, "TERM", "xterm-256color", TRUE);
    environment = g_environ_setenv(environment, "NIEVES_IMAGE_SOCKET", image_socket_path, TRUE);
    environment = g_environ_unsetenv(environment, "NIEVES_PROFILE");
    environment = g_environ_unsetenv(environment, "XDG_CONFIG_HOME");
    test.terminal = VTE_TERMINAL(terminal);
    vte_terminal_spawn_async(test.terminal, VTE_PTY_DEFAULT, directory, command, environment,
                             G_SPAWN_DEFAULT, NULL, NULL, NULL, -1, NULL, image_test_spawned, &test);
    if (!wait_for_image_test(&test, 0)) goto done;
    vte_terminal_feed_child(test.terminal, "profile -p work\r", -1);
    if (!wait_for_image_test(&test, 5) || g_strcmp0(profile_state.profile, "work") != 0 ||
        !g_file_test(selection_path, G_FILE_TEST_EXISTS) || !window_opacity_matches(window, 0.45)) goto done;
    if (g_getenv("NIEVES_TEST_IMAGE_SIZES_ONLY") != NULL) {
        const char *commands[] = {"icat -w 30 first.png\r", "icat --height 80 ~/first.png\r",
                                  "icat --width 42 -h 31 first.png\r", "icat --width 2147483647 first.png\r"};
        const int widths[] = {30, 30, 42, 0};
        const int heights[] = {80, 80, 31, 0};
        test.target_row = 0;
        vte_terminal_feed_child(test.terminal, "profile default\r", -1);
        if (!wait_for_image_test(&test, 16)) goto done;
        test.target_row = 1;
        vte_terminal_feed_child(test.terminal, "profile work\r", -1);
        if (!wait_for_image_test(&test, 16)) goto done;
        for (guint size_index = 0; size_index < G_N_ELEMENTS(commands); size_index++) {
            GdkPaintable *paintable;
            test.target_row = size_index + 1;
            vte_terminal_feed_child(test.terminal, commands[size_index], -1);
            if (!wait_for_image_test(&test, 15)) goto done;
            image = g_list_last(terminal_images)->data;
            paintable = gtk_picture_get_paintable(GTK_PICTURE(image->picture));
            int width = gdk_paintable_get_intrinsic_width(paintable);
            int height = gdk_paintable_get_intrinsic_height(paintable);
            if ((widths[size_index] != 0 && (width != widths[size_index] || height != heights[size_index])) ||
                (widths[size_index] == 0 && abs(width * 160 - height * 60) > 160)) {
                g_printerr("La imagen no respetó las dimensiones solicitadas\n");
                goto done;
            }
        }
        vte_terminal_feed_child(test.terminal, "clear\rprintf '\\103LEAR_DONE\\n'\r", -1);
        if (!wait_for_image_test(&test, 2)) goto done;
        result = 0;
        goto done;
    }
    vte_terminal_feed_child(test.terminal,
                            "/bin/echo XWRAPSTART abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz"
                            "abcdefghijklmnopqrstuvwxyzabcdefghijklmnopqrstuvwxyz XWRAPEND"
                            "\001\033[3;5~\005\033[3;5~Z", -1);
        if (!wait_for_image_test(&test, 10)) {
    #if VTE_CHECK_VERSION(0, 76, 0)
        char *text = vte_terminal_get_text_format(test.terminal, VTE_FORMAT_TEXT);
    #else
        char *text = vte_terminal_get_text(test.terminal, NULL, NULL, NULL);
    #endif
        g_printerr("La línea no alcanzó el marcador: %s\n", text != NULL ? text : "(sin texto)");
        g_free(text);
        goto done;
        }
    vte_terminal_feed_child(test.terminal,
                            "\001\033[C\033[C\033[C\033[C\033[C\033[C"
                            "\033[C\033[C\033[C\033[C\033[CQ", -1);
    if (!wait_for_image_test(&test, 12)) goto done;
    vte_terminal_feed_child(test.terminal, "\025printf '\\127RAPSYNC\\n'\r", -1);
    if (!wait_for_image_test(&test, 11)) goto done;
    vte_terminal_get_cursor_position(test.terminal, &column, &initial_row);
    test.target_row = initial_row + 20;
    vte_terminal_feed_child(test.terminal, "\r\r\r\r\r\r\r\r\r\r\r\r\r\r\r\r\r\r\r\r", -1);
    if (!wait_for_image_test(&test, 3)) goto done;
    vte_terminal_get_cursor_position(test.terminal, &column, &initial_row);
    vte_terminal_feed_child(test.terminal, "icat first.png\r", -1);
    if (!wait_for_image_test(&test, 1)) goto done;
    image = terminal_images->data;
    {
        double x, y;
        graphene_rect_t picture_bounds, terminal_bounds;
        GtkAdjustment *adjustment = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(terminal));
        gtk_fixed_get_child_position(image_layer, image->picture, &x, &y);
        if (!gtk_widget_compute_bounds(image->picture, overlay, &picture_bounds) ||
            !gtk_widget_compute_bounds(terminal, overlay, &terminal_bounds) || x != 0 ||
            y != (initial_row + 1 - gtk_adjustment_get_value(adjustment)) *
                 vte_terminal_get_char_height(test.terminal) ||
            picture_bounds.origin.y - terminal_bounds.origin.y != (float)y) {
            g_printerr("La imagen no quedó alineada con la línea siguiente al comando\n");
            goto done;
        }
    }
    if (image->row != initial_row + 1 || image->column != 0) {
        g_printerr("La primera imagen está en fila %ld columna %ld; se esperaba %ld, 0\n",
                   image->row, image->column, initial_row + 1);
        goto done;
    }
    gdk_texture_download(GDK_TEXTURE(gtk_picture_get_paintable(GTK_PICTURE(image->picture))), first_pixels, 60 * 4);
    vte_terminal_feed_child(test.terminal,
                            "printf '\\033[?1049h\\033[2J\\033[HTUI_TEST'; read reply; printf '\\033[?1049l'\r", -1);
    if (!wait_for_image_test(&test, 6)) {
        g_printerr("La imagen se superpuso a la pantalla alternativa\n");
        goto done;
    }
    vte_terminal_feed_child(test.terminal, "q\r", -1);
    if (!wait_for_image_test(&test, 7)) {
        g_printerr("La imagen no volvió al salir de la pantalla alternativa\n");
        goto done;
    }
    vte_terminal_feed_child(test.terminal, "mon gpu\r", -1);
    if (!wait_for_image_test(&test, 14)) {
        g_printerr("La imagen se superpuso a mon\n");
        goto done;
    }
    vte_terminal_feed_child(test.terminal, "\003", -1);
    if (!wait_for_image_test(&test, 7)) {
        g_printerr("La imagen no volvió al salir de mon\n");
        goto done;
    }
    if (htop != NULL) {
        vte_terminal_feed_child(test.terminal, "LC_ALL=C htop\r", -1);
        if (!wait_for_image_test(&test, 8)) {
            g_printerr("La imagen se superpuso a htop\n");
            goto done;
        }
        vte_terminal_feed_child(test.terminal, "q", -1);
        if (!wait_for_image_test(&test, 7)) {
            g_printerr("La imagen no volvió al salir de htop\n");
            goto done;
        }
    }
    set_image_visibility_for_process(session, (long)getpid(), TRUE);
    set_image_visibility_for_process(session, G_MAXINT, TRUE);
    if (!recover_image_visibility(NULL) || gtk_widget_get_visible(GTK_WIDGET(image_layer))) goto done;
    set_image_visibility_for_process(session, (long)getpid(), FALSE);
    set_image_visibility_for_process(session, G_MAXINT, TRUE);
    if (!wait_for_image_test(&test, 7)) {
        g_printerr("No se recuperó la imagen tras perder el mensaje de salida\n");
        goto done;
    }
    vte_terminal_feed_child(test.terminal, "clear\rprintf '\\103LEAR_DONE\\n'\r", -1);
    if (!wait_for_image_test(&test, 2)) goto done;
    vte_terminal_get_cursor_position(test.terminal, &column, &initial_row);
    vte_terminal_feed_child(test.terminal, "icat second.png\r", -1);
    if (!wait_for_image_test(&test, 1)) goto done;
    image = terminal_images->data;
    if (g_list_length(terminal_images) != 1 || image->row != initial_row + 1 || image->column != 0) {
        g_printerr("La segunda imagen está en fila %ld columna %ld; se esperaba %ld, 0\n",
                   image->row, image->column, initial_row + 1);
        goto done;
    }
    gdk_texture_download(GDK_TEXTURE(gtk_picture_get_paintable(GTK_PICTURE(image->picture))), second_pixels, 60 * 4);
    if (memcmp(first_pixels, second_pixels, sizeof(first_pixels)) == 0) {
        g_printerr("La segunda imagen repitió los píxeles de la primera\n");
        goto done;
    }
    vte_terminal_set_scrollback_lines(test.terminal, 40);
    {
        glong height = vte_terminal_get_char_height(test.terminal);
        int reserved = (160 + height - 1) / height;
        test.target_row = image->row + 24 * (reserved + 1);
        for (index = 0; index < 24; index++)
            vte_terminal_feed_child(test.terminal, "icat first.png\r", -1);
        if (!wait_for_image_test(&test, 9)) {
            g_printerr("La ráfaga no reservó filas independientes para las 24 imágenes\n");
            goto done;
        }
        GtkAdjustment *bounds = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(terminal));
        glong rows = vte_terminal_get_row_count(test.terminal);
        glong cursor;
        vte_terminal_get_cursor_position(test.terminal, NULL, &cursor);
        for (int view = 0; view < 2; view++) {
            double offset = view ? gtk_adjustment_get_upper(bounds) - rows : 0;
            double top = cursor + 1 - gtk_adjustment_get_upper(bounds) + offset;
            guint visible = 0;
            gtk_adjustment_set_value(bounds, offset);
            for (GList *item = terminal_images; item != NULL; item = item->next) {
                TerminalImage *entry = item->data;
                double y = (entry->row - top) * height;
                gboolean expected = y < rows * height && y + reserved * height > 0;
                if (entry->row + reserved <= cursor + 1 - gtk_adjustment_get_upper(bounds) ||
                    gtk_widget_get_visible(entry->picture) != expected ||
                    (item->next && ((TerminalImage *)item->next->data)->row != entry->row + reserved + 1)) {
                    g_printerr("Las imágenes no respetan sus filas en la vista %d\n", view);
                    goto done;
                }
                if (expected) {
                    GskTransform *transform = gtk_fixed_get_child_transform(image_layer, entry->picture);
                    float left = 0, position = 0;
                    if (transform != NULL) gsk_transform_to_translate(transform, &left, &position);
                    if (left != 0 || position != y) {
                        g_printerr("Imagen en %.0f en lugar de %.0f tras desplazar el historial\n", position, y);
                        goto done;
                    }
                    visible++;
                }
            }
            if (visible < 2) goto done;
        }
    }
    vte_terminal_get_cursor_position(test.terminal, &column, &initial_row);
    test.target_row = initial_row + 8000;
    vte_terminal_feed_child(test.terminal, "/bin/cat log.txt\r", -1);
    if (!wait_for_image_test(&test, 3)) goto done;
    if (!g_file_set_contents(bashrc, "if [[ $2 == clear ]]; then /bin/sleep 1; fi\n", -1, NULL)) goto done;
    started = g_get_monotonic_time();
    vte_terminal_feed_child(test.terminal, "clear\rprintf '\\103LEAR_DONE\\n'\r", -1);
    if (!wait_for_image_test(&test, 2)) goto done;
    gint64 clear_ms = (g_get_monotonic_time() - started) / 1000;
    g_print("clear tras 8000 líneas: %" G_GINT64_FORMAT " ms\n", clear_ms);
    if (clear_ms >= 750) {
        g_printerr("La limpieza de la ventana esperó al arranque de Bash\n");
        goto done;
    }
    vte_terminal_set_scrollback_lines(test.terminal, 10000);
    started = g_get_monotonic_time();
    vte_terminal_feed_child(test.terminal,
                            "/bin/cat large-log.txt; printf '\\033]2;LARGE_LOG_DONE\\007'\r", -1);
    if (!wait_for_image_test(&test, 13)) goto done;
    g_print("cat 100000 líneas: %" G_GINT64_FORMAT " ms\n", (g_get_monotonic_time() - started) / 1000);
    {
#if VTE_CHECK_VERSION(0, 76, 0)
        char *text = vte_terminal_get_text_format(test.terminal, VTE_FORMAT_TEXT);
#else
        char *text = vte_terminal_get_text(test.terminal, NULL, NULL, NULL);
#endif
        gboolean has_last_line = text != NULL && strstr(text, "large-log-line-100000") != NULL;
        g_free(text);
        if (!has_last_line) {
            g_printerr("La salida de cat no llegó a la última línea\n");
            goto done;
        }
    }
    result = 0;
done:
    if (result != 0) g_printerr("Falló la prueba integrada de icat y clear\n");
    if (test.spawned) {
        vte_terminal_feed_child(test.terminal, "exit\r", -1);
        if (!wait_for_image_test(&test, 4)) {
            kill(test.pid, SIGTERM);
            if (!wait_for_image_test(&test, 4)) result = 1;
        }
        g_spawn_close_pid(test.pid);
    }
    if (image_layer != NULL) clear_terminal_images(session);
    if (image_visibility_source != 0) g_source_remove(image_visibility_source);
    image_visibility_source = 0;
    g_clear_pointer(&image_hiding_processes, g_hash_table_unref);
    if (image_socket_source != 0) g_source_remove(image_socket_source);
    image_socket_source = 0;
    if (image_socket_fd >= 0) close(image_socket_fd);
    image_socket_fd = -1;
    if (image_socket_path[0] != '\0') unlink(image_socket_path);
    image_socket_path[0] = '\0';
    gtk_window_destroy(GTK_WINDOW(window));
    g_object_unref(window);
    image_layer = NULL;
    image_terminal = NULL;
    g_object_unref(pixbuf);
    g_strfreev(environment);
    g_free(profile_state.profile);
    if (previous_config_home != NULL) g_setenv("XDG_CONFIG_HOME", previous_config_home, TRUE);
    else g_unsetenv("XDG_CONFIG_HOME");
    if (previous_profile != NULL) g_setenv("NIEVES_PROFILE", previous_profile, TRUE);
    else g_unsetenv("NIEVES_PROFILE");
    g_free(previous_config_home);
    g_free(previous_profile);
    g_free(htop);
    g_string_free(log, TRUE);
    g_remove(first);
    g_remove(second);
    g_remove(log_path);
    g_remove(large_log_path);
    g_remove(bashrc);
    g_free(bashrc);
    g_remove(profile_path);
    g_remove(selection_path);
    g_rmdir(profile_directory);
    {
        char *parent = g_path_get_dirname(profile_directory);
        char *config = g_path_get_dirname(parent);
        g_rmdir(parent);
        g_rmdir(config);
        g_free(parent);
        g_free(config);
    }
    g_remove(history);
    g_rmdir(directory);
    g_free(shell);
    g_free(current);
    g_free(history);
    g_free(first);
    g_free(second);
    g_free(log_path);
    g_free(large_log_path);
    g_free(profile_directory);
    g_free(profile_path);
    g_free(selection_path);
    g_free(config_home);
    g_free(directory);
    return result;
}

int main(void)
{
    GtkWidget *terminal_widget;
    TerminalImage *image;

    g_set_prgname("nieves-image-test");
    if (!gtk_init_check()) {
        g_printerr("SKIP: no hay sesión gráfica disponible\n");
        return 77;
    }
    if (g_getenv("NIEVES_TEST_LINKS_ONLY") != NULL) return test_terminal_links();
    if (g_getenv("NIEVES_TEST_SHORTCUTS_ONLY") != NULL) return test_terminal_shortcuts();
    if (g_getenv("NIEVES_TEST_CLIPBOARD_ONLY") != NULL) return test_native_clipboard();
    if (g_getenv("NIEVES_TEST_SESSIONS_ONLY") != NULL) return test_session_image_isolation();
    if (g_getenv("NIEVES_TEST_TABS_ONLY") != NULL) return test_tab_sessions();
    if (g_getenv("NIEVES_TEST_RELOAD_ONLY") != NULL) return test_terminal_reload();
    if (g_getenv("NIEVES_TEST_IMAGES_ONLY") != NULL || g_getenv("NIEVES_TEST_IMAGE_SIZES_ONLY") != NULL)
        return test_real_image_commands();
    if (test_tab_sessions() != 0) return 1;
    if (test_session_image_isolation() != 0) return 1;
    if (test_native_clipboard() != 0) return 1;
    if (test_opacity_config() != 0) return 1;
    if (test_clear_and_image_ordering() != 0) return 1;
    if (test_terminal_links() != 0) return 1;
    if (test_terminal_shortcuts() != 0) return 1;
    if (test_terminal_search() != 0) return 1;
    if (test_profile_in_window() != 0) return 1;
    if (test_preferences_draft() != 0) return 1;
    if (test_real_image_commands() != 0) return 1;
    terminal_widget = vte_terminal_new();
    g_object_ref_sink(terminal_widget);
    image_layer = GTK_FIXED(gtk_fixed_new());
    g_object_ref_sink(image_layer);
    image = g_new0(TerminalImage, 1);
    image->picture = gtk_picture_new();
    gtk_fixed_put(image_layer, image->picture, 0, 0);
    terminal_images = g_list_append(NULL, image);
    g_signal_connect(terminal_widget, "window-title-changed",
                     G_CALLBACK(on_terminal_title_changed), NULL);

    feed_title(VTE_TERMINAL(terminal_widget), "\033]2;otro título\007");
    if (g_list_length(terminal_images) != 1 ||
        gtk_widget_get_first_child(GTK_WIDGET(image_layer)) == NULL) {
        g_printerr("Un título normal eliminó la imagen\n");
        return 1;
    }
    feed_title(VTE_TERMINAL(terminal_widget), "\033]2;NIEVES_CLEAR_test_1\007");
    if (terminal_images != NULL || gtk_widget_get_first_child(GTK_WIDGET(image_layer)) != NULL) {
        g_printerr("La limpieza no eliminó la imagen\n");
        return 1;
    }
    image = g_new0(TerminalImage, 1);
    image->picture = gtk_picture_new();
    gtk_fixed_put(image_layer, image->picture, 0, 0);
    terminal_images = g_list_append(terminal_images, image);
    {
        int sender = socket(AF_UNIX, SOCK_DGRAM, 0);
        struct sockaddr_un destination = {0};

        if (sender < 0 || !setup_image_socket(session)) return 1;
        destination.sun_family = AF_UNIX;
        g_strlcpy(destination.sun_path, image_socket_path, sizeof(destination.sun_path));
        if (sendto(sender, "CLEAR", 6, 0, (struct sockaddr *)&destination, sizeof(destination)) != 6 ||
            !receive_image(image_socket_fd, G_IO_IN, NULL)) return 1;
        close(sender);
        g_source_remove(image_socket_source);
        image_socket_source = 0;
        close(image_socket_fd);
        image_socket_fd = -1;
        unlink(image_socket_path);
        image_socket_path[0] = '\0';
    }
    feed_title(VTE_TERMINAL(terminal_widget), "\033]2;NIEVES_ICAT_test_1\007");
    if (terminal_images != NULL) {
        g_printerr("Una limpieza agrupada con otro marcador conservó la imagen anterior\n");
        return 1;
    }
    g_object_unref(image_layer);
    g_object_unref(terminal_widget);
    return 0;
}