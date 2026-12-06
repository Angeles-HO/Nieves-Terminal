#define main nieves_application_main
#include "../src/gui.c"
#undef main
#include "instance_ipc.h"
#include "../src/preferences.c"
#include <poll.h>
#include <pty.h>
#include <sys/mman.h>
#include <sys/wait.h>

typedef struct {
    GMainLoop *loop;
    GtkWidget *page;
} PasteTest;

static void test_paste_finished(GObject *source, GAsyncResult *result, gpointer data)
{
    PasteTest *test = data;
    note_paste_received(source, result, g_object_ref(test->page));
    g_main_loop_quit(test->loop);
}

static gboolean test_stop_loop(gpointer data)
{
    g_main_loop_quit(data);
    return G_SOURCE_REMOVE;
}

static void test_source_stream_loaded(GObject *source, GAsyncResult *result, gpointer data)
{
    GMainLoop *loop = data;
    g_autoptr(GError) error = NULL;
    g_assert_true(gtk_source_file_loader_load_finish(GTK_SOURCE_FILE_LOADER(source), result, &error));
    g_assert_no_error(error);
    g_main_loop_quit(loop);
}

static void test_source_stream_loader(void)
{
    const char contents[] = "first line\r\nsecond line\n";
    g_autoptr(GtkSourceBuffer) buffer = gtk_source_buffer_new(NULL);
    g_autoptr(GtkSourceFile) file = gtk_source_file_new();
    g_autoptr(GFile) location = g_file_new_for_path("/tmp/nieves-loader-test.txt");
    g_autoptr(GInputStream) stream = g_memory_input_stream_new_from_data(contents, sizeof contents - 1, NULL);
    g_autoptr(GtkSourceFileLoader) loader = g_object_new(GTK_SOURCE_TYPE_FILE_LOADER,
        "buffer", buffer, "file", file, "location", location, "input-stream", stream, NULL);
    g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
    GtkTextIter start, end;
    gtk_source_buffer_set_implicit_trailing_newline(buffer, FALSE);
    gtk_source_file_loader_load_async(loader, G_PRIORITY_DEFAULT, NULL, NULL, NULL, NULL,
                                      test_source_stream_loaded, loop);
    g_main_loop_run(loop);
    gtk_text_buffer_get_bounds(GTK_TEXT_BUFFER(buffer), &start, &end);
    g_autofree char *text = gtk_text_buffer_get_text(GTK_TEXT_BUFFER(buffer), &start, &end, FALSE);
    g_assert_cmpstr(text, ==, contents);
}

static void test_layout_frame(void)
{
    GMainLoop *loop = g_main_loop_new(NULL, FALSE);
    g_timeout_add(120, test_stop_loop, loop);
    g_main_loop_run(loop);
    g_main_loop_unref(loop);
}

static gboolean test_terminal_text_matches(VteTerminal *terminal, const char *needle, gboolean expected, int seconds)
{
    gint64 deadline = g_get_monotonic_time() + seconds * G_USEC_PER_SEC;
    while (g_get_monotonic_time() < deadline) {
        char *text;
        gboolean found;
        while (g_main_context_iteration(NULL, FALSE));
#if VTE_CHECK_VERSION(0, 76, 0)
        text = vte_terminal_get_text_format(terminal, VTE_FORMAT_TEXT);
#else
        text = vte_terminal_get_text(terminal, NULL, NULL, NULL);
#endif
        found = text != NULL && strstr(text, needle) != NULL;
        g_free(text);
        if (found == expected) return TRUE;
        poll(NULL, 0, 10);
    }
    return FALSE;
}

static GPid test_mon_pid_from_text(const char *text)
{
    const char *selected = text != NULL ? strstr(text, "▶") : NULL;
    const char *start;
    if (selected == NULL) return 0;
    start = selected;
    while (start > text && g_ascii_isdigit(start[-1])) start--;
    if (start == selected) start = selected + strlen("▶");
    return (GPid)g_ascii_strtoll(start, NULL, 10);
}

static void test_mon_pid_formats(void)
{
    g_assert_cmpint(test_mon_pid_from_text("│ ▶  1234 user"), ==, 1234);
    g_assert_cmpint(test_mon_pid_from_text("│ 2241136▶user"), ==, 2241136);
    g_assert_cmpint(test_mon_pid_from_text("│ no selection"), ==, 0);
}

static GPid test_selected_mon_pid(VteTerminal *terminal, GPid previous)
{
    gint64 deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
    while (g_get_monotonic_time() < deadline) {
        char *text;
        GPid pid;
        while (g_main_context_iteration(NULL, FALSE));
#if VTE_CHECK_VERSION(0, 76, 0)
        text = vte_terminal_get_text_format(terminal, VTE_FORMAT_TEXT);
#else
        text = vte_terminal_get_text(terminal, NULL, NULL, NULL);
#endif
        pid = test_mon_pid_from_text(text);
        g_free(text);
        if (pid > 0 && pid != previous) return pid;
        poll(NULL, 0, 10);
    }
    return 0;
}

static void test_rest_link_position(Note *note, guint index)
{
    GtkWidget *button = g_ptr_array_index(note->rest_links, index);
    guint line = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "rest-line"));
    GtkTextIter iter;
    GdkRectangle location;
    graphene_point_t from, to;
    graphene_rect_t bounds;
    int x, y;
    gtk_text_buffer_get_iter_at_line(note->buffer, &iter, (int)line - 1);
    gtk_text_view_get_iter_location(GTK_TEXT_VIEW(note->view), &iter, &location);
    gtk_text_view_buffer_to_window_coords(GTK_TEXT_VIEW(note->view), GTK_TEXT_WINDOW_WIDGET, location.x, location.y, &x, &y);
    graphene_point_init(&from, x, y);
    g_assert_true(gtk_widget_compute_point(note->view, note->rest_overlay, &from, &to));
    g_test_message("link %u line %u visible %d text y %.1f buffer y %d overlay height %d", index, line,
                   gtk_widget_get_visible(button), to.y, location.y, gtk_widget_get_height(note->rest_overlay));
    g_assert_true(gtk_widget_get_visible(button));
    g_assert_true(gtk_widget_compute_bounds(button, note->rest_overlay, &bounds));
    g_assert_cmpfloat(fabsf(bounds.origin.y + bounds.size.height - to.y), <, 3.0f);
}

static void test_shell_request(ImageSession *terminal, const char *command)
{
    char *cwd = g_get_current_dir();
    char *shell_path = g_build_filename(cwd, "build", "nieves-shell", NULL);
    pid_t shell_pid;
    int master, shell_status;
    struct pollfd terminal_input;
    char prompt[4096];
    shell_pid = forkpty(&master, NULL, NULL, NULL);
    g_assert_cmpint(shell_pid, >=, 0);
    if (shell_pid == 0) {
        g_setenv("NIEVES_IMAGE_SOCKET", instance_socket_path, TRUE);
        g_setenv("NIEVES_TAB_ID", terminal->tab_id, TRUE);
        if (instance_socket_path[0] != '\0') g_setenv("NIEVES_APP_SOCKET", instance_socket_path, TRUE);
        else g_unsetenv("NIEVES_APP_SOCKET");
        if (chdir("/tmp") != 0) _exit(127);
        execl(shell_path, shell_path, (char *)NULL);
        _exit(127);
    }
    g_free(shell_path);
    g_free(cwd);
    terminal_input.fd = master;
    terminal_input.events = POLLIN;
    terminal_input.revents = 0;
    g_assert_cmpint(poll(&terminal_input, 1, 5000), >, 0);
    g_assert_cmpint(read(master, prompt, sizeof(prompt)), >, 0);
    g_assert_cmpint(write(master, command, strlen(command)), ==, strlen(command));
    {
        gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
        pid_t finished = 0;
        while (g_get_monotonic_time() < deadline && finished == 0) {
            while (g_main_context_iteration(NULL, FALSE));
            finished = waitpid(shell_pid, &shell_status, WNOHANG);
            if (finished == 0) poll(NULL, 0, 10);
        }
        if (finished == 0) {
            kill(shell_pid, SIGKILL);
            waitpid(shell_pid, &shell_status, 0);
        }
        g_assert_cmpint(finished, ==, shell_pid);
    }
    if (!WIFEXITED(shell_status) || WEXITSTATUS(shell_status) != 0) {
        ssize_t count;
        while ((count = read(master, prompt, sizeof(prompt) - 1)) > 0) {
            prompt[count] = '\0';
            g_test_message("terminal: %s", prompt);
        }
    }
    close(master);
    g_assert_true(WIFEXITED(shell_status));
    g_assert_cmpint(WEXITSTATUS(shell_status), ==, 0);
}

static void test_note_editor(void)
{
    GError *error = NULL;
    char *root = g_dir_make_tmp("nieves-note-gui-XXXXXX", &error);
    char *config_dir, *config_path, *config, *text, *saved, *draft, *lock;
    GtkWidget *window, *page, *dialog, *button;
    GtkNotebook *left, *right;
    ImageSession *terminal, *session;
    PreferencesState preferences = {0};
    GtkTextIter end;
    GPtrArray *orphans;
    g_assert_no_error(error);
    g_assert_true(setup_instance_socket(root));
    config_dir = g_build_filename(root, "nieves-terminal", NULL);
    config_path = g_build_filename(config_dir, "nieves.conf", NULL);
    config = g_strdup_printf("fnote_dir = %s\n", root);
    g_assert_cmpint(g_mkdir_with_parents(config_dir, 0700), ==, 0);
    g_assert_true(g_file_set_contents(config_path, config, -1, &error));
    g_assert_no_error(error);
    g_setenv("XDG_CONFIG_HOME", root, TRUE);
    g_setenv("XDG_CACHE_HOME", root, TRUE);
    g_setenv("XDG_STATE_HOME", root, TRUE);
    window = gtk_window_new();
    g_object_ref_sink(window);
    theme_load(&preferences.theme, "theme.conf");
    g_object_set_data(G_OBJECT(window), "preferences-state", &preferences);
    g_signal_connect(window, "close-request", G_CALLBACK(on_window_close_request), NULL);
    left = create_tab_group(GTK_WINDOW(window));
    gtk_window_set_child(GTK_WINDOW(window), GTK_WIDGET(left));
    terminal = g_new0(ImageSession, 1);
    terminal->window = GTK_WINDOW(window);
    terminal->page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    terminal->terminal = g_object_ref_sink(VTE_TERMINAL(vte_terminal_new()));
    gtk_box_append(GTK_BOX(terminal->page), GTK_WIDGET(terminal->terminal));
    g_object_set_data_full(G_OBJECT(terminal->page), "nieves-session", terminal, free_image_session);
    gtk_notebook_append_page(left, terminal->page, create_tab_label(terminal));
    g_assert_null(g_object_get_data(G_OBJECT(terminal->page), "nieves-tab-icon"));
    {
        GtkWidget *rest_page;
        ImageSession *rest_session;
        GtkTextIter highlight_start, highlight_end;
        char *rest_path = g_build_filename(root, "requests.rest", NULL);
        g_assert_true(add_note_tab_internal(GTK_WINDOW(window), root, NULL, NULL, NULL, -1, TRUE));
        right = window_notebook(GTK_WINDOW(window), TRUE);
        rest_page = gtk_notebook_get_nth_page(right, 0);
        rest_session = g_object_get_data(G_OBJECT(rest_page), "nieves-session");
        g_assert_cmpstr(gtk_image_get_icon_name(GTK_IMAGE(g_object_get_data(G_OBJECT(rest_page), "nieves-tab-icon"))),
                ==, "network-transmit-symbolic");
        g_assert_true(GTK_SOURCE_IS_VIEW(rest_session->note->view));
        g_assert_nonnull(gtk_source_buffer_get_language(GTK_SOURCE_BUFFER(rest_session->note->buffer)));
        {
            GtkWidget *other_window = gtk_window_new();
            GtkWidget *other_note_page, *other_rest_page;
            PreferencesState other_preferences = {0};
            GtkNotebook *other_group;
            ImageSession *other_session, *other_rest;
            NoteCssShared *shared;
            GtkCssProvider *provider;
            Theme source_theme = preferences.theme;
            guint previous_rules;
            g_object_ref_sink(other_window);
            other_preferences.theme = preferences.theme;
            other_preferences.theme.font_size = 27;
            other_preferences.theme.req_history = 0;
            g_object_set_data(G_OBJECT(other_window), "preferences-state", &other_preferences);
            other_group = create_tab_group(GTK_WINDOW(other_window));
            gtk_window_set_child(GTK_WINDOW(other_window), GTK_WIDGET(other_group));
            {
                char *tab_config = g_strconcat(config, "fnote_open = tab\n", NULL);
                g_assert_true(g_file_set_contents(config_path, tab_config, -1, &error));
                g_free(tab_config);
            }
            g_assert_true(add_note_tab_internal(GTK_WINDOW(other_window), root, NULL, NULL, NULL, -1, FALSE));
            g_assert_true(add_note_tab_internal(GTK_WINDOW(other_window), root, NULL, NULL, NULL, -1, FALSE));
            g_assert_true(add_note_tab_internal(GTK_WINDOW(other_window), root, NULL, NULL, NULL, -1, TRUE));
            g_assert_true(g_file_set_contents(config_path, config, -1, &error));
            other_session = g_object_get_data(G_OBJECT(gtk_notebook_get_nth_page(other_group, 0)), "nieves-session");
            other_note_page = gtk_notebook_get_nth_page(other_group, 1);
            other_rest_page = gtk_notebook_get_nth_page(other_group, 2);
            other_rest = g_object_get_data(G_OBJECT(other_rest_page), "nieves-session");
            g_assert_nonnull(other_session);
            g_assert_true(rest_session->note->css == other_session->note->css);
            shared = g_object_get_data(G_OBJECT(rest_session->note->display), "nieves-note-css");
            provider = shared->provider;
            g_object_add_weak_pointer(G_OBJECT(provider), (gpointer *)&provider);
            g_assert_nonnull(strstr(g_hash_table_lookup(shared->rules, other_session->note), "27pt"));
            source_theme.font_size = 13;
            rest_apply_window_theme(GTK_WINDOW(window), &source_theme);
            g_assert_nonnull(strstr(g_hash_table_lookup(shared->rules, rest_session->note), "13pt"));
            g_assert_nonnull(strstr(g_hash_table_lookup(shared->rules, other_session->note), "27pt"));
            close_tab_page(GTK_WINDOW(other_window), other_note_page);
            g_assert_nonnull(provider);
            rest_open_panel(other_rest->note);
            g_assert_nonnull(other_rest->note->response_page);
            close_tab_page(GTK_WINDOW(other_window), other_rest->note->response_page);
            g_assert_nonnull(provider);
            close_tab_page(GTK_WINDOW(other_window), other_rest_page);
            g_assert_nonnull(provider);
            g_assert_nonnull(strstr(g_hash_table_lookup(shared->rules, other_session->note), "27pt"));
            g_assert_nonnull(g_hash_table_lookup(shared->rules, rest_session->note));
            previous_rules = g_hash_table_size(shared->rules);
            gtk_window_destroy(GTK_WINDOW(other_window));
            g_object_unref(other_window);
            while (g_main_context_iteration(NULL, FALSE)) {}
            g_assert_nonnull(provider);
            g_assert_cmpuint(g_hash_table_size(shared->rules), ==, previous_rules - 1);
            g_object_remove_weak_pointer(G_OBJECT(provider), (gpointer *)&provider);
        }
        g_strlcpy(preferences.theme.req_colors[REQ_METHOD], "#123456", THEME_COLOR_LENGTH);
        {
            Theme loaded;
            char *profile_dir = g_build_filename(root, "nieves-terminal", "profiles", NULL);
            char *profile_path = g_build_filename(profile_dir, "rest-test.conf", NULL);
            preferences.theme.req_history = 0;
            g_assert_true(theme_save_profile(&preferences.theme, "rest-test"));
            theme_load(&loaded, profile_path);
            g_assert_cmpstr(loaded.req_colors[REQ_METHOD], ==, "#123456");
            g_assert_cmpstr(loaded.req_colors[REQ_URL], ==, "");
            g_assert_cmpint(loaded.req_history, ==, 0);
            preferences.theme.req_history = 1;
            g_assert_cmpint(g_remove(profile_path), ==, 0);
            g_assert_cmpint(g_rmdir(profile_dir), ==, 0);
            g_free(profile_path);
            g_free(profile_dir);
        }
        rest_apply_window_theme(GTK_WINDOW(window), &preferences.theme);
        {
            GtkSourceStyleScheme *scheme = gtk_source_buffer_get_style_scheme(GTK_SOURCE_BUFFER(rest_session->note->buffer));
            GtkSourceStyle *style;
            char *foreground = NULL;
            g_assert_nonnull(scheme);
            style = gtk_source_style_scheme_get_style(scheme, "nieves-rest:method");
            g_assert_nonnull(style);
            g_object_get(style, "foreground", &foreground, NULL);
            g_assert_cmpstr(foreground, ==, "#123456");
            g_free(foreground);
        }
        gtk_text_buffer_set_text(rest_session->note->buffer, "GET http://localhost/\n", -1);
        gtk_text_buffer_get_bounds(rest_session->note->buffer, &highlight_start, &highlight_end);
        gtk_source_buffer_ensure_highlight(GTK_SOURCE_BUFFER(rest_session->note->buffer), &highlight_start, &highlight_end);
        {
            const char *sample = "@base = https://example.com/a?q=1\n# comment\n// comment\n# @name login\nPOST https://example.com/api?q=1\nContent-Type: application/json\n\n{\"ok\":true,\"count\":3}\n";
            const char *tokens[] = {"@base", "https://example.com/a", "# comment", "// comment", "# @name", "POST", "Content-Type"};
            const char *classes[] = {"rest-variable", "rest-url", "rest-comment", "rest-comment", "rest-comment", "rest-method", "rest-header"};
            gtk_text_buffer_set_text(rest_session->note->buffer, sample, -1);
            gtk_text_buffer_get_bounds(rest_session->note->buffer, &highlight_start, &highlight_end);
            gtk_source_buffer_ensure_highlight(GTK_SOURCE_BUFFER(rest_session->note->buffer), &highlight_start, &highlight_end);
            for (guint index = 0; index < G_N_ELEMENTS(tokens); index++) {
                GtkTextIter iter;
                gtk_text_buffer_get_iter_at_offset(rest_session->note->buffer, &iter, (int)(strstr(sample, tokens[index]) - sample));
                g_assert_true(gtk_source_buffer_iter_has_context_class(GTK_SOURCE_BUFFER(rest_session->note->buffer), &iter, classes[index]));
            }
            {
                GtkTextIter iter;
                GSList *tags;
                gtk_text_buffer_get_iter_at_offset(rest_session->note->buffer, &iter, (int)(strchr(sample, '=') - sample));
                tags = gtk_text_iter_get_tags(&iter);
                g_assert_null(tags);
                gtk_text_buffer_get_iter_at_offset(rest_session->note->buffer, &iter, (int)(strstr(sample, "/a?q") - sample));
                g_assert_true(gtk_source_buffer_iter_has_context_class(GTK_SOURCE_BUFFER(rest_session->note->buffer), &iter, "rest-url"));
                gtk_text_buffer_get_iter_at_offset(rest_session->note->buffer, &iter, (int)(strstr(sample, "\"ok\"") - sample + 1));
                g_assert_true(gtk_source_buffer_iter_has_context_class(GTK_SOURCE_BUFFER(rest_session->note->buffer), &iter, "string"));
            }
            gtk_text_buffer_set_text(rest_session->note->buffer, "GET http://localhost/\n", -1);
        }
        g_assert_true(note_save(rest_session->note, &error));
        g_assert_no_error(error);
        g_assert_true(g_file_get_contents(rest_path, &text, NULL, &error));
        g_assert_no_error(error);
        g_assert_cmpstr(text, ==, "GET http://localhost/\n");
        g_free(text);
        request_close_tab(rest_session);
        g_assert_cmpint(g_remove(rest_path), ==, 0);
        g_free(rest_path);
    }
    g_assert_true(setup_image_socket(terminal));
    test_shell_request(terminal, "fnote --run 'printf captura-grafica' -c node --open\nexit\n");
    test_layout_frame();
    right = window_notebook(GTK_WINDOW(window), TRUE);
    page = gtk_notebook_get_nth_page(right, 0);
    session = g_object_get_data(G_OBJECT(page), "nieves-session");
    g_assert_nonnull(session->note);
    g_assert_cmpstr(gtk_image_get_icon_name(GTK_IMAGE(g_object_get_data(G_OBJECT(page), "nieves-tab-icon"))),
                    ==, "text-editor-symbolic");
    g_assert_null(strstr(gtk_label_get_text(GTK_LABEL(g_object_get_data(G_OBJECT(page), "nieves-tab-title"))), "📝"));
    g_assert_nonnull(session->note->path);
    {
        gint64 timestamp;
        char *name = fnote_note_name(session->note->path, &timestamp);
        g_assert_cmpstr(name, ==, "node");
        g_assert_cmpint(timestamp, >, 0);
        g_free(name);
    }
    text = note_text(session->note);
    g_assert_nonnull(strstr(text, "```text\ncaptura-grafica"));
    g_assert_true(gtk_text_view_get_editable(GTK_TEXT_VIEW(session->note->view)));
    g_free(text);
    saved = g_strdup(session->note->path);
    request_close_tab(session);
    g_assert_cmpint(g_remove(saved), ==, 0);
    g_free(saved);
    {
        char *cwd = g_get_current_dir();
        char *shell = g_build_filename(cwd, "build", "nieves-shell", NULL);
        char *arguments[] = {shell, "--fnote", "--run", "printf FIRST; sleep 2; printf 'SECOND\\n- fin: ✗ código 9'", "-c", "live", NULL};
        char *auto_open_config = g_strconcat(config, "fnote_run_open = true\n", NULL);
        char **environment = g_get_environ();
        GPid child;
        int status;
        gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
        GMainLoop *loop = g_main_loop_new(NULL, FALSE);
        g_assert_true(g_file_set_contents(config_path, auto_open_config, -1, &error));
        g_assert_no_error(error);
        g_free(auto_open_config);
        environment = g_environ_setenv(environment, "NIEVES_IMAGE_SOCKET", instance_socket_path, TRUE);
        environment = g_environ_setenv(environment, "NIEVES_APP_SOCKET", instance_socket_path, TRUE);
        environment = g_environ_setenv(environment, "NIEVES_TAB_ID", terminal->tab_id, TRUE);
        g_assert_true(g_spawn_async("/tmp", arguments, environment,
                                    G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_STDOUT_TO_DEV_NULL,
                                    NULL, NULL, &child, &error));
        g_assert_no_error(error);
        while (g_get_monotonic_time() < deadline) {
            while (g_main_context_iteration(NULL, FALSE));
            right = window_notebook(GTK_WINDOW(window), TRUE);
            if (right != NULL && gtk_notebook_get_n_pages(right) > 0) break;
            poll(NULL, 0, 10);
        }
        right = window_notebook(GTK_WINDOW(window), TRUE);
        g_assert_cmpint(gtk_notebook_get_n_pages(right), >, 0);
        page = gtk_notebook_get_nth_page(right, 0);
        session = g_object_get_data(G_OBJECT(page), "nieves-session");
        g_assert_true(session->note->capturing);
        g_assert_false(gtk_text_view_get_editable(GTK_TEXT_VIEW(session->note->view)));
        {
            GtkTextIter mark_position;
            gtk_text_buffer_get_iter_at_offset(session->note->buffer, &mark_position, 2);
            gtk_text_buffer_create_mark(session->note->buffer, "capture-preserved", &mark_position, TRUE);
        }
        g_timeout_add(1400, test_stop_loop, loop);
        g_main_loop_run(loop);
        text = note_text(session->note);
        g_assert_nonnull(strstr(text, "```text\nFIRST"));
        g_assert_null(strstr(text, "SECOND\n```"));
        {
            GtkTextIter mark_position;
            gtk_text_buffer_get_iter_at_mark(session->note->buffer, &mark_position,
                                             gtk_text_buffer_get_mark(session->note->buffer, "capture-preserved"));
            g_assert_cmpint(gtk_text_iter_get_offset(&mark_position), ==, 2);
        }
        g_free(text);
        g_assert_cmpint(waitpid(child, &status, 0), ==, child);
        g_assert_true(WIFEXITED(status));
        g_assert_cmpint(WEXITSTATUS(status), ==, 0);
        test_layout_frame();
        text = note_text(session->note);
        g_assert_nonnull(strstr(text, "SECOND\n- fin: ✗ código 9"));
        g_assert_false(session->note->capturing);
        g_assert_true(gtk_text_view_get_editable(GTK_TEXT_VIEW(session->note->view)));
        g_assert_cmpint(session->note->capture_status, ==, 1);
        g_assert_cmpint(session->command_status, ==, 0);
        g_assert_null(strstr(text, "<!-- fnote-capture: result="));
        g_free(text);
        session->note->capturing = TRUE;
        g_assert_true(fnote_write(session->note->path, session->note->cwd,
                      "- fin: ✗ código 7\n\n```text\n- fin: ✓ código 0\n```\n<!-- fnote-capture: result=7 -->\n", &error));
        g_assert_no_error(error);
        note_capture_refresh(session->note);
        g_assert_cmpint(session->note->capture_status, ==, 2);
        g_assert_cmpint(session->command_status, ==, 7);
        g_assert_true(gtk_text_view_get_editable(GTK_TEXT_VIEW(session->note->view)));
        saved = g_strdup(session->note->path);
        request_close_tab(session);
        g_assert_cmpint(g_remove(saved), ==, 0);
        g_free(saved);
        g_assert_true(g_file_set_contents(config_path, config, -1, &error));
        g_assert_no_error(error);
        g_main_loop_unref(loop);
        g_strfreev(environment);
        g_free(shell);
        g_free(cwd);
    }
    test_shell_request(terminal, "req -e\nexit\n");
    right = window_notebook(GTK_WINDOW(window), TRUE);
    page = gtk_notebook_get_nth_page(right, 0);
    session = g_object_get_data(G_OBJECT(page), "nieves-session");
    g_assert_true(session->note->is_rest);
    text = note_text(session->note);
    g_assert_nonnull(strstr(text, "GET {{base}}/"));
    g_free(text);
    request_close_tab(session);
    test_shell_request(terminal, "fnote\nexit\n");
    g_assert_false(open_requested_note(terminal, "cwd=/tmp", (uid_t)-1));
    right = window_notebook(GTK_WINDOW(window), TRUE);
    g_assert_nonnull(right);
    page = gtk_notebook_get_nth_page(right, 0);
    session = g_object_get_data(G_OBJECT(page), "nieves-session");
    g_assert_nonnull(session->note);
    gtk_text_buffer_set_text(session->note->buffer, "uno\n\tdos", -1);
    g_assert_true(session->note->dirty);
    g_assert_true(note_autosave(session->note));
    draft = g_strdup(session->note->draft);
    lock = g_strdup(session->note->lock_path);
    text = fnote_read(draft, "/tmp", &error);
    g_assert_no_error(error);
    g_assert_cmpstr(text, ==, "uno\n\tdos");
    g_free(text);
    orphans = note_find_orphans();
    g_assert_cmpuint(orphans->len, ==, 0);
    g_ptr_array_unref(orphans);
    close(session->note->lock_fd);
    session->note->lock_fd = -1;
    gtk_notebook_remove_page(right, 0);
    reconcile_tab_groups(GTK_WINDOW(window));
    orphans = note_find_orphans();
    g_assert_cmpuint(orphans->len, ==, 1);
    {
        NoteRecovery *entry = g_ptr_array_index(orphans, 0);
        g_assert_cmpstr(entry->text, ==, "uno\n\tdos");
    }
    g_ptr_array_unref(orphans);
    note_offer_recovery(GTK_WINDOW(window));
    dialog = g_object_get_data(G_OBJECT(window), "nieves-recovery-dialog");
    g_assert_nonnull(dialog);
    button = gtk_button_new();
    g_object_ref_sink(button);
    note_recover_clicked(GTK_BUTTON(button), dialog);
    g_object_unref(button);
    g_assert_null(g_object_get_data(G_OBJECT(window), "nieves-recovery-dialog"));
    right = window_notebook(GTK_WINDOW(window), TRUE);
    page = gtk_notebook_get_nth_page(right, 0);
    session = g_object_get_data(G_OBJECT(page), "nieves-session");
    g_assert_true(session->note->dirty);
    {
        GMainLoop *loop = g_main_loop_new(NULL, FALSE);
        gtk_window_present(GTK_WINDOW(window));
        gtk_widget_grab_focus(session->note->view);
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_assert_true(gtk_widget_has_focus(session->note->view));
        gtk_text_buffer_get_end_iter(session->note->buffer, &end);
        gtk_text_buffer_place_cursor(session->note->buffer, &end);
        gdk_clipboard_set_text(gtk_widget_get_clipboard(session->note->view), "\n\tpegado");
        g_assert_true(note_keys(NULL, GDK_KEY_v, 0, GDK_CONTROL_MASK, session->note));
        g_timeout_add(200, test_stop_loop, loop);
        g_main_loop_run(loop);
        g_main_loop_unref(loop);
        text = note_text(session->note);
        g_assert_cmpstr(text, ==, "uno\n\tdos\n\tpegado");
        g_free(text);
        gtk_text_buffer_set_text(session->note->buffer, "uno\n\tdos", -1);
    }
    {
        char *maximum = g_strnfill(EDITOR_HARD_MAX_LINE, 'x');
        gtk_text_buffer_set_text(session->note->buffer, maximum, -1);
        gtk_text_buffer_get_end_iter(session->note->buffer, &end);
        gtk_text_buffer_insert(session->note->buffer, &end, "x", -1);
        g_assert_cmpuint(session->note->bytes, ==, EDITOR_HARD_MAX_LINE);
        g_assert_cmpint(gtk_text_buffer_get_char_count(session->note->buffer), ==, EDITOR_HARD_MAX_LINE);
        {
            GtkTextIter start;
            PasteTest paste = {g_main_loop_new(NULL, FALSE), page};
            GdkClipboard *clipboard = gtk_widget_get_clipboard(session->note->view);
            gtk_text_buffer_get_start_iter(session->note->buffer, &start);
            end = start;
            gtk_text_iter_forward_char(&end);
            gtk_text_buffer_select_range(session->note->buffer, &start, &end);
            gdk_clipboard_set_text(clipboard, "xy");
            gdk_clipboard_read_text_async(clipboard, NULL, test_paste_finished, &paste);
            g_main_loop_run(paste.loop);
            g_main_loop_unref(paste.loop);
            g_assert_cmpuint(session->note->bytes, ==, EDITOR_HARD_MAX_LINE);
            g_assert_true(gtk_text_buffer_get_has_selection(session->note->buffer));
        }
        gtk_text_buffer_set_text(session->note->buffer, "uno\n\tdos", -1);
        g_free(maximum);
    }
    gtk_editable_set_text(GTK_EDITABLE(session->note->search), "dos");
    g_assert_true(note_keys(NULL, GDK_KEY_f, 0, GDK_CONTROL_MASK, session->note));
    g_signal_emit_by_name(session->note->search, "activate");
    g_assert_true(gtk_text_buffer_get_has_selection(session->note->buffer));
    g_assert_true(note_keys(NULL, GDK_KEY_s, 0, GDK_CONTROL_MASK, session->note));
    g_assert_nonnull(session->note->path);
    {
        gint64 timestamp;
        char *name = fnote_note_name(session->note->path, &timestamp);
        g_assert_cmpstr(name, ==, "nota");
        g_assert_cmpint(timestamp, >, 0);
        g_free(name);
    }
    saved = g_strdup(session->note->path);
    g_assert_false(g_file_test(draft, G_FILE_TEST_EXISTS));
    g_assert_false(session->note->dirty);
    test_shell_request(terminal, "fnote -e 1\nexit\n");
    {
        GtkWidget *opened_page = gtk_notebook_get_nth_page(right, 1);
        ImageSession *opened = g_object_get_data(G_OBJECT(opened_page), "nieves-session");
        text = note_text(opened->note);
        g_assert_cmpstr(text, ==, "uno\n\tdos");
        g_free(text);
        request_close_tab(opened);
    }
    set_active_group(GTK_WINDOW(window), right);
    gtk_notebook_set_current_page(right, 0);
    g_assert_true(on_window_key_pressed(NULL, GDK_KEY_E, 0, GDK_CONTROL_MASK | GDK_SHIFT_MASK, window));
    g_assert_null(window_notebook(GTK_WINDOW(window), TRUE));
    g_assert_true(on_window_key_pressed(NULL, GDK_KEY_E, 0, GDK_CONTROL_MASK | GDK_SHIFT_MASK, window));
    right = window_notebook(GTK_WINDOW(window), TRUE);
    g_assert_nonnull(right);
    gtk_text_buffer_get_end_iter(session->note->buffer, &end);
    gtk_text_buffer_insert(session->note->buffer, &end, "!", -1);
    g_assert_true(on_window_key_pressed(NULL, GDK_KEY_w, 0, GDK_CONTROL_MASK, window));
    dialog = g_object_get_data(G_OBJECT(page), "nieves-note-dialog");
    g_assert_nonnull(dialog);
    gtk_window_close(GTK_WINDOW(dialog));
    g_assert_true(session->note->dirty);
    request_close_tab(session);
    dialog = g_object_get_data(G_OBJECT(page), "nieves-note-dialog");
    button = gtk_button_new();
    g_object_ref_sink(button);
    g_object_set_data(G_OBJECT(button), "save", GINT_TO_POINTER(1));
    note_dialog_decide(GTK_BUTTON(button), dialog);
    g_object_unref(button);
    g_assert_null(window_notebook(GTK_WINDOW(window), TRUE));
    text = fnote_read(saved, "/tmp", &error);
    g_assert_no_error(error);
    g_assert_cmpstr(text, ==, "uno\n\tdos!");
    g_free(text);
    {
        char *tab_config = g_strdup_printf("fnote_dir = %s\nfnote_open = tab\n", root);
        GtkWidget *tab_page;
        ImageSession *tab_session;
        g_assert_true(g_file_set_contents(config_path, tab_config, -1, &error));
        g_assert_no_error(error);
        g_free(tab_config);
        g_assert_true(add_note_tab(GTK_WINDOW(window), "/tmp", NULL, NULL, NULL, -1));
        g_assert_null(window_notebook(GTK_WINDOW(window), TRUE));
        left = window_notebook(GTK_WINDOW(window), FALSE);
        tab_page = gtk_notebook_get_nth_page(left, 1);
        tab_session = g_object_get_data(G_OBJECT(tab_page), "nieves-session");
        request_close_tab(tab_session);
        g_assert_cmpint(gtk_notebook_get_n_pages(left), ==, 1);
        {
            char *request = g_strconcat("file=", saved, NULL);
            g_assert_true(open_requested_note(terminal, request, getuid()));
            g_free(request);
            gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
            while (gtk_notebook_get_n_pages(left) < 2 && g_get_monotonic_time() < deadline) {
                while (g_main_context_iteration(NULL, FALSE));
                poll(NULL, 0, 10);
            }
            g_assert_cmpint(gtk_notebook_get_n_pages(left), ==, 2);
            tab_page = gtk_notebook_get_nth_page(left, 1);
            tab_session = g_object_get_data(G_OBJECT(tab_page), "nieves-session");
            while (tab_session->note->editor_loading && g_get_monotonic_time() < deadline) {
                while (g_main_context_iteration(NULL, FALSE));
                poll(NULL, 0, 10);
            }
            g_assert_false(tab_session->note->editor_loading);
            text = note_text(tab_session->note);
            g_assert_cmpstr(text, ==, "uno\n\tdos!");
            g_free(text);
            g_assert_false(tab_session->note->dirty);
            request_close_tab(tab_session);
        }
    }
    {
        ImageSession *first, *second;
        GtkWidget *first_page, *second_page, *first_dialog;
        char *drafts[2], *locks[2], *bad_config;
        bad_config = g_strdup_printf("fnote_dir = %s\n", config_path);
        g_assert_true(g_file_set_contents(config_path, bad_config, -1, &error));
        g_assert_no_error(error);
        g_free(bad_config);
        g_assert_true(add_note_tab(GTK_WINDOW(window), "/tmp", NULL, NULL, NULL, -1));
        right = window_notebook(GTK_WINDOW(window), TRUE);
        first_page = gtk_notebook_get_nth_page(right, 0);
        first = g_object_get_data(G_OBJECT(first_page), "nieves-session");
        g_assert_true(add_note_tab(GTK_WINDOW(window), "/tmp", NULL, NULL, NULL, -1));
        second_page = gtk_notebook_get_nth_page(right, 1);
        second = g_object_get_data(G_OBJECT(second_page), "nieves-session");
        gtk_text_buffer_set_text(first->note->buffer, "primera", -1);
        gtk_text_buffer_set_text(second->note->buffer, "segunda", -1);
        note_autosave(first->note);
        note_autosave(second->note);
        drafts[0] = g_strdup(first->note->draft);
        drafts[1] = g_strdup(second->note->draft);
        locks[0] = g_strdup(first->note->lock_path);
        locks[1] = g_strdup(second->note->lock_path);
        gtk_window_present(GTK_WINDOW(window));
        g_assert_true(on_window_close_request(GTK_WINDOW(window), NULL));
        first_dialog = g_object_get_data(G_OBJECT(window), "nieves-note-dialog");
        g_assert_nonnull(first_dialog);
        g_assert_nonnull(first->note->planned_path);
        g_assert_nonnull(second->note->planned_path);
        g_assert_cmpstr(first->note->planned_path, !=, second->note->planned_path);
        g_assert_true(on_window_close_request(GTK_WINDOW(window), NULL));
        g_assert_true(first_dialog == g_object_get_data(G_OBJECT(window), "nieves-note-dialog"));
        button = gtk_button_new();
        g_object_ref_sink(button);
        g_object_set_data(G_OBJECT(button), "save", GINT_TO_POINTER(1));
        note_dialog_decide(GTK_BUTTON(button), first_dialog);
        g_assert_nonnull(g_object_get_data(G_OBJECT(window), "nieves-note-dialog"));
        g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(g_object_get_data(G_OBJECT(first_dialog), "note-error"))), !=, "");
        g_assert_true(g_file_test(drafts[0], G_FILE_TEST_EXISTS));
        g_assert_true(g_file_test(drafts[1], G_FILE_TEST_EXISTS));
        gtk_window_close(GTK_WINDOW(first_dialog));
        g_assert_true(on_window_close_request(GTK_WINDOW(window), NULL));
        dialog = g_object_get_data(G_OBJECT(window), "nieves-note-dialog");
        g_object_set_data(G_OBJECT(button), "save", NULL);
        note_dialog_decide(GTK_BUTTON(button), dialog);
        g_object_unref(button);
        for (guint index = 0; index < 2; index++) {
            g_assert_false(g_file_test(drafts[index], G_FILE_TEST_EXISTS));
            g_assert_cmpint(g_remove(locks[index]), ==, 0);
            g_free(drafts[index]);
            g_free(locks[index]);
        }
    }
    gtk_window_destroy(GTK_WINDOW(window));
    g_object_unref(window);
    g_assert_cmpint(g_remove(saved), ==, 0);
    {
        char *note_dir = g_path_get_dirname(saved);
        char *cache_dir = g_path_get_dirname(draft);
        g_assert_cmpint(g_rmdir(note_dir), ==, 0);
        g_assert_cmpint(g_remove(lock), ==, 0);
        g_assert_cmpint(g_rmdir(cache_dir), ==, 0);
        g_free(note_dir);
        g_free(cache_dir);
    }
    g_assert_cmpint(g_remove(config_path), ==, 0);
    g_assert_cmpint(g_rmdir(config_dir), ==, 0);
    close_instance_socket();
    {
        char *instance_dir = g_build_filename(root, "nieves", NULL);
        g_assert_cmpint(g_rmdir(instance_dir), ==, 0);
        g_free(instance_dir);
    }
    g_assert_cmpint(g_rmdir(root), ==, 0);
    g_free(saved);
    g_free(draft);
    g_free(lock);
    g_free(config);
    g_free(config_path);
    g_free(config_dir);
    g_free(root);
}

typedef struct {
    GMainLoop *loop;
    Note *note;
} RestWait;

static gboolean test_rest_wait(gpointer data)
{
    RestWait *wait = data;
    if (wait->note->request_cancel != NULL) return G_SOURCE_CONTINUE;
    g_main_loop_quit(wait->loop);
    return G_SOURCE_REMOVE;
}

static void test_rest_response(SoupServer *server, SoupServerMessage *message, const char *path,
                               GHashTable *query, gpointer data)
{
    guint *count = data;
    (void)server;
    (void)query;
    (*count)++;
    soup_server_message_set_status(message, SOUP_STATUS_OK, NULL);
    soup_message_headers_append(soup_server_message_get_response_headers(message), "Set-Cookie", "session=secret-value");
    if (g_strcmp0(path, "/fail") == 0)
        soup_server_message_set_status(message, SOUP_STATUS_BAD_REQUEST, NULL);
    else if (g_strcmp0(path, "/binary") == 0)
        soup_server_message_set_response(message, "application/octet-stream", SOUP_MEMORY_STATIC, "\0\1\2", 3);
    else if (g_strcmp0(path, "/login") == 0)
        soup_server_message_set_response(message, "application/json", SOUP_MEMORY_STATIC, "{\"token\":\"secret-value\"}", 24);
    else {
        g_assert_cmpstr(soup_message_headers_get_one(soup_server_message_get_request_headers(message), "Authorization"), ==, "Bearer secret-value");
        soup_server_message_set_response(message, "text/plain", SOUP_MEMORY_STATIC, "secret-value", 12);
    }
}

static void test_rest_editor(void)
{
    GError *error = NULL;
    SoupServer *server = soup_server_new(NULL, NULL);
    GSList *uris;
    char *root = g_dir_make_tmp("nieves-rest-gui-XXXXXX", &error), *env, *url, *source, *text, *saved, *draft, *lock;
    GtkWidget *window = gtk_window_new(), *page;
    GtkNotebook *left, *right;
    ImageSession *terminal, *editor;
    PreferencesState preferences = {0};
    GtkTextIter cursor, start, end;
    guint requests = 0;
    g_assert_no_error(error);
    g_setenv("XDG_CACHE_HOME", root, TRUE);
    g_setenv("XDG_STATE_HOME", root, TRUE);
    env = g_build_filename(root, ".env", NULL);
    g_assert_true(g_file_set_contents(env, "SECRET=secret-value\n", -1, &error));
    g_assert_no_error(error);
    soup_server_add_handler(server, NULL, test_rest_response, &requests, NULL);
    g_assert_true(soup_server_listen_local(server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, &error));
    g_assert_no_error(error);
    uris = soup_server_get_uris(server);
    url = g_uri_to_string(uris->data);
    source = g_strdup_printf("# @name login\nGET %slogin\n\n###\nGET %ssecure\nAuthorization: Bearer {{login.response.body.token}}\nX-Secret: {{$dotenv SECRET}}\n", url, url);
    g_object_ref_sink(window);
    theme_load(&preferences.theme, "theme.conf");
    g_object_set_data(G_OBJECT(window), "preferences-state", &preferences);
    left = create_tab_group(GTK_WINDOW(window));
    gtk_window_set_child(GTK_WINDOW(window), GTK_WIDGET(left));
    terminal = g_new0(ImageSession, 1);
    terminal->window = GTK_WINDOW(window);
    terminal->page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    terminal->focus_widget = gtk_label_new("");
    gtk_box_append(GTK_BOX(terminal->page), terminal->focus_widget);
    g_object_set_data_full(G_OBJECT(terminal->page), "nieves-session", terminal, free_image_session);
    gtk_notebook_append_page(left, terminal->page, create_tab_label(terminal));
    g_assert_true(add_note_tab_internal(GTK_WINDOW(window), root, NULL, source, NULL, -1, TRUE));
    right = window_notebook(GTK_WINDOW(window), TRUE);
    page = gtk_notebook_get_nth_page(right, 0);
    editor = g_object_get_data(G_OBJECT(page), "nieves-session");
    gtk_window_set_default_size(GTK_WINDOW(window), 800, 600);
    gtk_window_present(GTK_WINDOW(window));
    test_layout_frame();
    g_assert_cmpuint(editor->note->rest_links->len, ==, 2);
    test_rest_link_position(editor->note, 0);
    test_rest_link_position(editor->note, 1);
    preferences.theme.font_size = 18;
    rest_apply_window_theme(GTK_WINDOW(window), &preferences.theme);
    test_layout_frame();
    test_rest_link_position(editor->note, 0);
    gtk_text_buffer_get_start_iter(editor->note->buffer, &start);
    gtk_text_buffer_insert(editor->note->buffer, &start, "# línea añadida\n", -1);
    test_layout_frame();
    g_assert_cmpuint(editor->note->rest_links->len, ==, 2);
    test_rest_link_position(editor->note, 1);
    gtk_text_buffer_set_text(editor->note->buffer, source, -1);
    test_layout_frame();
    g_assert_true(move_session_to_group(editor, FALSE));
    test_layout_frame();
    test_rest_link_position(editor->note, 0);
    g_assert_true(move_session_to_group(editor, FALSE));
    right = editor->notebook;
    test_layout_frame();
    test_rest_link_position(editor->note, 0);
    {
        GString *long_source = g_string_new(NULL);
        for (guint index = 0; index < 70; index++) g_string_append(long_source, "# comentario\n");
        g_string_append(long_source, source);
        gtk_text_buffer_set_text(editor->note->buffer, long_source->str, -1);
        test_layout_frame();
        gtk_text_buffer_get_iter_at_line(editor->note->buffer, &cursor, 71);
        gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(editor->note->view), &cursor, 0, TRUE, 0, 0.5);
        test_layout_frame();
        test_layout_frame();
        test_rest_link_position(editor->note, 0);
        gtk_text_buffer_get_start_iter(editor->note->buffer, &start);
        gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(editor->note->view), &start, 0, TRUE, 0, 0);
        test_layout_frame();
        test_layout_frame();
        g_assert_false(gtk_widget_get_visible(g_ptr_array_index(editor->note->rest_links, 0)));
        gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(editor->note->view), &cursor, 0, TRUE, 0, 0.5);
        test_layout_frame();
        test_layout_frame();
        test_rest_link_position(editor->note, 0);
        gtk_text_buffer_set_text(editor->note->buffer, source, -1);
        gtk_text_buffer_get_start_iter(editor->note->buffer, &start);
        gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(editor->note->view), &start, 0, TRUE, 0, 0);
        test_layout_frame();
        g_string_free(long_source, TRUE);
    }
    rest_add_secret(editor->note, "quoted\"secret");
    text = rest_redact(editor->note, "quoted\\\"secret quoted%22secret");
    g_assert_null(strstr(text, "quoted"));
    g_free(text);
    for (guint step = 0; step < 3; step++) {
        RestWait wait = {g_main_loop_new(NULL, FALSE), editor->note};
        guint timeout, watch;
        gtk_text_buffer_get_iter_at_line(editor->note->buffer, &cursor, step == 1 ? 1 : 4);
        gtk_text_buffer_place_cursor(editor->note->buffer, &cursor);
        if (step == 1) {
            GtkSourceGutterRenderer *renderer = g_object_get_data(G_OBJECT(editor->note->view), "rest-gutter");
            GdkRectangle area = {0, 0, 26, 20};
            g_assert_true(gtk_source_gutter_renderer_query_activatable(renderer, &cursor, &area));
            gtk_source_gutter_renderer_activate(renderer, &cursor, &area, GDK_BUTTON_PRIMARY, 0, 1);
        } else if (step == 2) {
            GtkWidget *link = g_ptr_array_index(editor->note->rest_links, 1);
            g_signal_emit_by_name(link, "clicked");
        } else g_assert_true(note_keys(NULL, GDK_KEY_Return, 0, GDK_CONTROL_MASK, editor->note));
        timeout = g_timeout_add_seconds(3, test_stop_loop, wait.loop);
        watch = g_timeout_add(10, test_rest_wait, &wait);
        g_main_loop_run(wait.loop);
        g_assert_null(editor->note->request_cancel);
        g_source_remove(timeout);
        g_main_loop_unref(wait.loop);
        (void)watch;
        g_assert_cmpuint(requests, ==, step);
    }
    g_assert_nonnull(editor->note->response_page);
    g_assert_cmpstr(gtk_image_get_icon_name(GTK_IMAGE(g_object_get_data(G_OBJECT(editor->note->response_page), "nieves-tab-icon"))),
                    ==, "network-transmit-symbolic");
    gtk_text_buffer_get_bounds(gtk_text_view_get_buffer(GTK_TEXT_VIEW(editor->note->response_view)), &start, &end);
    text = gtk_text_buffer_get_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(editor->note->response_view)), &start, &end, FALSE);
    g_assert_null(strstr(text, "secret-value"));
    g_assert_nonnull(strstr(text, "[oculto]"));
    g_free(text);
    g_assert_cmpuint(editor->note->history->len, ==, 2);
    {
        GtkWidget *row = gtk_widget_get_first_child(editor->note->history_list);
        while (row != NULL && g_object_get_data(G_OBJECT(row), "rest-request") == NULL)
            row = gtk_widget_get_next_sibling(row);
        g_assert_nonnull(row);
        rest_history_activated(GTK_LIST_BOX(editor->note->history_list), GTK_LIST_BOX_ROW(row), editor->note);
        text = note_text(editor->note);
        g_assert_nonnull(strstr(text, "\n###\n"));
        g_assert_cmpuint(requests, ==, 2);
        g_free(text);
        gtk_text_buffer_set_text(editor->note->buffer, source, -1);
    }
    {
        char *history_path = g_build_filename(root, "nieves-terminal", "req-history", NULL);
        g_assert_true(g_file_get_contents(history_path, &text, NULL, &error));
        g_assert_no_error(error);
        g_assert_null(strstr(text, "secret-value"));
        g_assert_nonnull(strstr(text, "{{$dotenv SECRET}}"));
        g_free(text);
        g_free(history_path);
    }
    rest_show_error(editor->note, "Error de conexión de prueba");
    g_assert_false(gtk_widget_get_visible(editor->note->headers_expander));
    gtk_drop_down_set_selected(GTK_DROP_DOWN(editor->note->history_selector), 0);
    g_assert_true(gtk_widget_get_visible(editor->note->headers_expander));
    gtk_drop_down_set_selected(GTK_DROP_DOWN(editor->note->history_selector), 1);
    {
        RestRecord *record = g_ptr_array_index(editor->note->history, 1);
        g_assert_nonnull(strstr(record->headers_hidden, "Set-Cookie: [oculto]"));
        g_assert_null(strstr(record->headers_visible, "secret-value"));
        g_assert_null(strstr(record->curl, "secret-value"));
        g_assert_nonnull(strstr(record->curl, "${HEADER_VALUE}"));
    }
    gtk_drop_down_set_selected(GTK_DROP_DOWN(editor->note->history_selector), 0);
    gtk_text_buffer_get_bounds(gtk_text_view_get_buffer(GTK_TEXT_VIEW(editor->note->response_view)), &start, &end);
    text = gtk_text_buffer_get_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(editor->note->response_view)), &start, &end, FALSE);
    g_assert_nonnull(strstr(text, "token"));
    g_assert_null(strstr(text, "secret-value"));
    g_free(text);
    rest_clear_responses(NULL, editor->note);
    g_assert_cmpuint(editor->note->history->len, ==, 0);
    g_assert_cmpuint(g_hash_table_size(editor->note->responses), ==, 0);
    {
        char *mutating = g_strdup_printf("# @name login\nPOST %slogin\n\n###\nGET %ssecure\nAuthorization: Bearer {{login.response.body.token}}\n", url, url);
        GtkWindow *confirmation = NULL;
        GListModel *windows;
        RestWait wait = {g_main_loop_new(NULL, FALSE), editor->note};
        guint timeout;
        gtk_text_buffer_set_text(editor->note->buffer, mutating, -1);
        g_assert_true(note_keys(NULL, GDK_KEY_Return, 0, GDK_CONTROL_MASK | GDK_SHIFT_MASK, editor->note));
        g_assert_cmpuint(requests, ==, 2);
        g_assert_null(editor->note->request_cancel);
        windows = gtk_window_get_toplevels();
        for (guint index = 0; index < g_list_model_get_n_items(windows); index++) {
            GtkWindow *candidate = g_list_model_get_item(windows, index);
            if (g_strcmp0(gtk_window_get_title(candidate), "Ejecutar peticiones") == 0) {
                confirmation = candidate;
                break;
            }
            g_object_unref(candidate);
        }
        g_assert_nonnull(confirmation);
        rest_confirm_all(NULL, confirmation);
        g_object_unref(confirmation);
        timeout = g_timeout_add_seconds(3, test_stop_loop, wait.loop);
        g_timeout_add(10, test_rest_wait, &wait);
        g_main_loop_run(wait.loop);
        g_assert_null(editor->note->request_cancel);
        g_assert_null(editor->note->batch_document);
        g_assert_cmpuint(requests, ==, 4);
        g_source_remove(timeout);
        g_main_loop_unref(wait.loop);
        g_free(mutating);
    }
    {
        char *failing = g_strdup_printf("GET %sfail\n\n###\nGET %slogin\n", url, url);
        RestWait wait = {g_main_loop_new(NULL, FALSE), editor->note};
        guint timeout;
        gtk_text_buffer_set_text(editor->note->buffer, failing, -1);
        g_assert_true(note_keys(NULL, GDK_KEY_Return, 0, GDK_CONTROL_MASK | GDK_SHIFT_MASK, editor->note));
        timeout = g_timeout_add_seconds(3, test_stop_loop, wait.loop);
        g_timeout_add(10, test_rest_wait, &wait);
        g_main_loop_run(wait.loop);
        g_assert_null(editor->note->request_cancel);
        g_assert_null(editor->note->batch_document);
        g_assert_cmpuint(requests, ==, 5);
        g_source_remove(timeout);
        g_main_loop_unref(wait.loop);
        g_free(failing);
    }
    {
        RestWait wait = {g_main_loop_new(NULL, FALSE), editor->note};
        guint timeout;
        gtk_text_buffer_set_text(editor->note->buffer, source, -1);
        g_assert_true(note_keys(NULL, GDK_KEY_Return, 0, GDK_CONTROL_MASK | GDK_SHIFT_MASK, editor->note));
        g_assert_nonnull(editor->note->request_cancel);
        g_assert_true(note_keys(NULL, GDK_KEY_Escape, 0, 0, editor->note));
        timeout = g_timeout_add_seconds(3, test_stop_loop, wait.loop);
        g_timeout_add(10, test_rest_wait, &wait);
        g_main_loop_run(wait.loop);
        g_assert_null(editor->note->request_cancel);
        g_assert_null(editor->note->batch_document);
        g_assert_cmpuint(requests, ==, 5);
        g_source_remove(timeout);
        g_main_loop_unref(wait.loop);
    }
    {
        char *binary = g_strdup_printf("GET %sbinary\n", url);
        RestWait wait = {g_main_loop_new(NULL, FALSE), editor->note};
        guint timeout;
        gtk_text_buffer_set_text(editor->note->buffer, binary, -1);
        gtk_text_buffer_get_start_iter(editor->note->buffer, &cursor);
        gtk_text_buffer_place_cursor(editor->note->buffer, &cursor);
        rest_send_current(editor->note);
        timeout = g_timeout_add_seconds(3, test_stop_loop, wait.loop);
        g_timeout_add(10, test_rest_wait, &wait);
        g_main_loop_run(wait.loop);
        g_assert_null(editor->note->request_cancel);
        {
            RestRecord *record = g_ptr_array_index(editor->note->history, editor->note->history->len - 1);
            g_assert_nonnull(record->binary_body);
            g_assert_cmpuint(g_bytes_get_size(record->binary_body), ==, 3);
            g_assert_nonnull(strstr(record->body, "application/octet-stream"));
            g_assert_true(gtk_widget_get_sensitive(editor->note->save_binary));
        }
        g_source_remove(timeout);
        g_main_loop_unref(wait.loop);
        g_free(binary);
    }
    {
        RestWait wait = {g_main_loop_new(NULL, FALSE), editor->note};
        guint timeout, count = editor->note->history->len;
        gtk_text_buffer_set_text(editor->note->buffer, "GET http://127.0.0.1:1/\n", -1);
        gtk_text_buffer_get_start_iter(editor->note->buffer, &cursor);
        gtk_text_buffer_place_cursor(editor->note->buffer, &cursor);
        rest_send_current(editor->note);
        timeout = g_timeout_add_seconds(3, test_stop_loop, wait.loop);
        g_timeout_add(10, test_rest_wait, &wait);
        g_main_loop_run(wait.loop);
        g_assert_null(editor->note->request_cancel);
        g_assert_cmpuint(editor->note->history->len, ==, count);
        g_assert_false(gtk_widget_get_visible(editor->note->headers_expander));
        g_assert_nonnull(gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(
            gtk_text_view_get_buffer(GTK_TEXT_VIEW(editor->note->response_view))), "rest-error"));
        g_source_remove(timeout);
        g_main_loop_unref(wait.loop);
    }
    gtk_text_buffer_set_text(editor->note->buffer, source, -1);
    g_assert_true(note_save(editor->note, &error));
    g_assert_no_error(error);
    saved = g_strdup(editor->note->path);
    gtk_text_buffer_set_text(editor->note->buffer, "GET http://localhost/recovered\n", -1);
    g_assert_true(note_autosave(editor->note));
    draft = g_strdup(editor->note->draft);
    lock = g_strdup(editor->note->lock_path);
    close(editor->note->lock_fd);
    editor->note->lock_fd = -1;
    close_tab_page(GTK_WINDOW(window), editor->note->response_page);
    gtk_notebook_remove_page(right, gtk_notebook_page_num(right, page));
    reconcile_tab_groups(GTK_WINDOW(window));
    note_offer_recovery(GTK_WINDOW(window));
    {
        GtkWidget *dialog = g_object_get_data(G_OBJECT(window), "nieves-recovery-dialog");
        GtkWidget *button = gtk_button_new();
        g_assert_nonnull(dialog);
        g_object_ref_sink(button);
        note_recover_clicked(GTK_BUTTON(button), dialog);
        g_object_unref(button);
    }
    right = window_notebook(GTK_WINDOW(window), TRUE);
    page = gtk_notebook_get_nth_page(right, 0);
    editor = g_object_get_data(G_OBJECT(page), "nieves-session");
    g_assert_true(editor->note->is_rest);
    g_assert_cmpstr(editor->note->path, ==, saved);
    text = note_text(editor->note);
    g_assert_cmpstr(text, ==, "GET http://localhost/recovered\n");
    g_free(text);
    g_assert_true(note_save(editor->note, &error));
    g_assert_no_error(error);
    gtk_text_buffer_set_text(editor->note->buffer, source, -1);
    g_assert_true(note_save(editor->note, &error));
    g_assert_no_error(error);
    gtk_text_buffer_get_iter_at_line(editor->note->buffer, &cursor, 1);
    gtk_text_buffer_place_cursor(editor->note->buffer, &cursor);
    rest_send_current(editor->note);
    g_assert_nonnull(editor->note->request_cancel);
    request_close_tab(editor);
    {
        GMainLoop *loop = g_main_loop_new(NULL, FALSE);
        g_timeout_add(200, test_stop_loop, loop);
        g_main_loop_run(loop);
        g_main_loop_unref(loop);
    }
    g_assert_cmpint(gtk_notebook_get_n_pages(left), ==, 1);
    gtk_window_destroy(GTK_WINDOW(window));
    g_object_unref(window);
    soup_server_disconnect(server);
    g_object_unref(server);
    g_slist_free_full(uris, (GDestroyNotify)g_uri_unref);
    g_remove(saved);
    g_remove(env);
    g_remove(lock);
    {
        char *history = g_build_filename(root, "nieves-terminal", "req-history", NULL);
        char *history_lock = g_build_filename(root, "nieves-terminal", "req-history.lock", NULL);
        g_remove(history);
        g_remove(history_lock);
        g_free(history);
        g_free(history_lock);
    }
    {
        char *cache = g_path_get_dirname(draft);
        char *parent = g_path_get_dirname(cache);
        g_rmdir(cache);
        g_rmdir(parent);
        g_free(cache);
        g_free(parent);
    }
    g_rmdir(root);
    g_free(saved);
    g_free(env);
    g_free(root);
    g_free(url);
    g_free(source);
    g_free(draft);
    g_free(lock);
}

static void test_terminal_session_ids(void)
{
    ImageSession first = {0}, second = {0};
    char *first_id, *second_id;
    g_assert_true(setup_image_socket(&first));
    g_assert_true(setup_image_socket(&second));
    first_id = g_strdup(first.tab_id);
    second_id = g_strdup(second.tab_id);
    g_assert_cmpstr(first_id, !=, second_id);
    g_assert_true(find_terminal_session(first_id) == &first);
    g_assert_true(find_terminal_session(second_id) == &second);
    for (int attempt = 0; attempt < 2; attempt++) {
        int pair[2];
        char *request = g_strconcat(first_id, "\nCOMMAND_START process", NULL);
        first.child_pid = attempt == 0 ? getpid() + 1 : getpid();
        g_assert_cmpint(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair), ==, 0);
        g_assert_cmpint(send(pair[0], request, strlen(request), 0), ==, strlen(request));
        g_assert_false(receive_instance_request(pair[1], G_IO_IN, NULL));
        g_assert_cmpint(first.command_state, ==, attempt == 0 ? COMMAND_IDLE : COMMAND_RUNNING);
        close(pair[0]); close(pair[1]);
        g_free(request);
    }
    g_clear_pointer(&first.command_line, g_free);
    {
        int pair[2], acknowledged = 0;
        char *request = g_strconcat(first_id, "\nCLEAR", NULL);
        g_assert_cmpint(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair), ==, 0);
        g_assert_cmpint(send(pair[0], request, strlen(request), 0), ==, strlen(request));
        g_assert_false(receive_instance_request(pair[1], G_IO_IN, NULL));
        g_assert_cmpint(recv(pair[0], &acknowledged, sizeof(acknowledged), 0), ==, sizeof(acknowledged));
        g_assert_cmpint(acknowledged, ==, 1);
        close(pair[0]); close(pair[1]);
        g_free(request);
    }
    first.closing = TRUE;
    g_assert_null(find_terminal_session(first_id));
    {
        int pair[2];
        char response[64] = {0};
        char *request = g_strconcat(first_id, "\nCLEAR", NULL);
        g_assert_cmpint(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair), ==, 0);
        g_assert_cmpint(send(pair[0], request, strlen(request), 0), ==, strlen(request));
        g_assert_false(receive_instance_request(pair[1], G_IO_IN, NULL));
        g_assert_cmpint(recv(pair[0], response, sizeof(response) - 1, 0), ==, strlen("err tab_not_found"));
        g_assert_cmpstr(response, ==, "err tab_not_found");
        close(pair[0]); close(pair[1]);
        g_free(request);
    }
    release_image_channel(&first);
    release_image_channel(&second);
    g_assert_null(find_terminal_session(first_id));
    g_assert_null(find_terminal_session(second_id));
    g_free(first_id);
    g_free(second_id);
}

static void test_instance_peer_allowed(void)
{
    g_assert_true(peer_allowed((uid_t)1000, (uid_t)1000));
    g_assert_false(peer_allowed((uid_t)1001, (uid_t)1000));
    g_assert_false(peer_allowed((uid_t)0, (uid_t)1000));
}

static void test_instance_client_errors(void)
{
    int pair[2];
    char response[8];
    g_assert_cmpint(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair), ==, 0);
    errno = 0;
    g_assert_cmpint(nieves_instance_receive(pair[0], response, sizeof(response), 0), ==, -1);
    g_assert_cmpint(errno, ==, ETIMEDOUT);
    g_assert_cmpint(send(pair[1], "err tab_not_found", strlen("err tab_not_found"), 0), ==, strlen("err tab_not_found"));
    g_assert_cmpint(nieves_instance_receive(pair[0], response, sizeof(response), 100), ==, -1);
    g_assert_cmpint(errno, ==, ENOENT);
    g_assert_cmpint(send(pair[1], "err invalid_request", strlen("err invalid_request"), 0), ==, strlen("err invalid_request"));
    g_assert_cmpint(nieves_instance_receive(pair[0], response, sizeof(response), 100), ==, -1);
    g_assert_cmpint(errno, ==, EINVAL);
    g_assert_cmpint(send(pair[1], "123456789", 9, 0), ==, 9);
    g_assert_cmpint(nieves_instance_receive(pair[0], response, sizeof(response), 100), ==, -1);
    g_assert_cmpint(errno, ==, EMSGSIZE);
    close(pair[0]);
    close(pair[1]);
    g_assert_cmpint(nieves_instance_receive(pair[0], response, sizeof(response), 0), ==, -1);
    g_assert_cmpint(errno, ==, EBADF);
}

static void test_instance_socket(void)
{
    ImageSession session = {0};
    char *runtime = g_dir_make_tmp("nieves-instance-XXXXXX", NULL);
    char *directory = g_build_filename(runtime, "nieves", NULL);
    char *occupied = g_strdup_printf("%s/app-%ld.sock", directory, (long)getpid());
    char *socket_path, *tab_id;
    struct sockaddr_un address = {0};
    struct stat status;
    g_assert_nonnull(runtime);
    g_assert_cmpint(g_mkdir(directory, 0700), ==, 0);
    g_assert_true(g_file_set_contents(occupied, "preserve", -1, NULL));
    g_assert_false(setup_instance_socket(runtime));
    {
        char *contents = NULL;
        g_assert_true(g_file_get_contents(occupied, &contents, NULL, NULL));
        g_assert_cmpstr(contents, ==, "preserve");
        g_free(contents);
    }
    g_assert_cmpint(g_remove(occupied), ==, 0);
    g_assert_true(setup_instance_socket(runtime));
    socket_path = g_strdup(instance_socket_path);
    g_assert_cmpint(lstat(socket_path, &status), ==, 0);
    g_assert_true(S_ISSOCK(status.st_mode));
    g_assert_cmpint(status.st_mode & 0777, ==, 0600);
    g_assert_true(setup_image_socket(&session));
    tab_id = g_strdup(session.tab_id);
    address.sun_family = AF_UNIX;
    g_strlcpy(address.sun_path, socket_path, sizeof(address.sun_path));
    for (int attempt = 0; attempt < 2; attempt++) {
        int descriptor = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
        char *request = g_strconcat(tab_id, "\nCLEAR", NULL);
        char response[64] = {0};
        ssize_t received = -1;
        gint64 deadline = g_get_monotonic_time() + 2 * G_USEC_PER_SEC;
        g_assert_cmpint(descriptor, >=, 0);
        g_assert_cmpint(connect(descriptor, (struct sockaddr *)&address, sizeof(address)), ==, 0);
        g_assert_cmpint(send(descriptor, request, strlen(request), 0), ==, strlen(request));
        while (g_get_monotonic_time() < deadline) {
            while (g_main_context_iteration(NULL, FALSE));
            received = recv(descriptor, response, sizeof(response) - 1, MSG_DONTWAIT);
            if (received >= 0 || errno != EAGAIN) break;
        }
        if (attempt == 0) {
            int acknowledged = 0;
            g_assert_cmpint(received, ==, sizeof(acknowledged));
            memcpy(&acknowledged, response, sizeof(acknowledged));
            g_assert_cmpint(acknowledged, ==, 1);
            release_image_channel(&session);
        } else {
            g_assert_cmpint(received, ==, strlen("err tab_not_found"));
            g_assert_cmpstr(response, ==, "err tab_not_found");
        }
        close(descriptor);
        g_free(request);
    }
    {
        char *previous_socket = g_strdup(g_getenv("NIEVES_APP_SOCKET"));
        char *previous_tab = g_strdup(g_getenv("NIEVES_TAB_ID"));
        char response[64];
        int descriptor;
        struct pollfd input;
        gint64 deadline = g_get_monotonic_time() + 2 * G_USEC_PER_SEC;
        g_setenv("NIEVES_APP_SOCKET", socket_path, TRUE);
        g_setenv("NIEVES_TAB_ID", tab_id, TRUE);
        descriptor = nieves_instance_connect();
        g_assert_cmpint(descriptor, >=, 0);
        g_assert_cmpint(nieves_instance_send(descriptor, "CLEAR", 5, 0, -1), ==, 5);
        input = (struct pollfd){descriptor, POLLIN, 0};
        while (g_get_monotonic_time() < deadline && poll(&input, 1, 0) == 0)
            g_main_context_iteration(NULL, FALSE);
        g_assert_cmpint(nieves_instance_receive(descriptor, response, sizeof(response), 100), ==, -1);
        g_assert_cmpint(errno, ==, ENOENT);
        close(descriptor);
        if (previous_socket != NULL) g_setenv("NIEVES_APP_SOCKET", previous_socket, TRUE);
        else g_unsetenv("NIEVES_APP_SOCKET");
        if (previous_tab != NULL) g_setenv("NIEVES_TAB_ID", previous_tab, TRUE);
        else g_unsetenv("NIEVES_TAB_ID");
        g_free(previous_socket);
        g_free(previous_tab);
    }
    close_instance_socket();
    g_assert_false(g_file_test(socket_path, G_FILE_TEST_EXISTS));
    g_assert_cmpint(g_rmdir(directory), ==, 0);
    g_assert_cmpint(g_rmdir(runtime), ==, 0);
    g_free(tab_id);
    g_free(socket_path);
    g_free(occupied);
    g_free(directory);
    g_free(runtime);
}

static void test_move_between_windows(void)
{
    GtkWidget *source_window = gtk_window_new(), *target_window = gtk_window_new();
    GtkNotebook *source, *target;
    ImageSession *session = g_new0(ImageSession, 1);
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    char *tab_id;
    GPid mon_pid;
    char *config_root = g_dir_make_tmp("nieves-move-fnote-XXXXXX", NULL);
    char *previous_config = g_strdup(g_getenv("XDG_CONFIG_HOME"));
    char *config_dir, *config_path, *config_text, *note_dir, *note_path;
    char *runtime_dir;
    PreferencesState source_preferences = {0}, target_preferences = {0};
    g_assert_nonnull(config_root);
    runtime_dir = g_build_filename(config_root, "runtime", NULL);
    g_assert_cmpint(g_mkdir(runtime_dir, 0700), ==, 0);
    g_assert_true(setup_instance_socket(runtime_dir));
    config_dir = g_build_filename(config_root, "nieves-terminal", NULL);
    config_path = g_build_filename(config_dir, "nieves.conf", NULL);
    config_text = g_strdup_printf("fnote_dir = %s\n", config_root);
    note_dir = fnote_project_directory(config_root, "/tmp");
    note_path = NULL;
    g_assert_cmpint(g_mkdir_with_parents(config_dir, 0700), ==, 0);
    g_assert_true(g_file_set_contents(config_path, config_text, -1, NULL));
    g_setenv("XDG_CONFIG_HOME", config_root, TRUE);
    g_object_ref_sink(source_window);
    g_object_ref_sink(target_window);
    g_signal_connect(source_window, "close-request", G_CALLBACK(on_window_close_request), NULL);
    theme_load(&source_preferences.theme, "theme.conf");
    theme_load(&target_preferences.theme, "theme.conf");
    g_object_set_data(G_OBJECT(source_window), "preferences-state", &source_preferences);
    g_object_set_data(G_OBJECT(target_window), "preferences-state", &target_preferences);
    source = create_tab_group(GTK_WINDOW(source_window));
    target = create_tab_group(GTK_WINDOW(target_window));
    g_assert_cmpstr(gtk_notebook_get_group_name(source), ==, gtk_notebook_get_group_name(target));
    gtk_window_set_child(GTK_WINDOW(source_window), GTK_WIDGET(source));
    gtk_window_set_child(GTK_WINDOW(target_window), GTK_WIDGET(target));
    session->window = GTK_WINDOW(source_window);
    session->page = page;
    session->terminal = VTE_TERMINAL(g_object_ref_sink(vte_terminal_new()));
    g_object_set_data(G_OBJECT(session->terminal), "preferences-state", &source_preferences);
    session->focus_widget = GTK_WIDGET(session->terminal);
    gtk_box_append(GTK_BOX(page), session->focus_widget);
    g_object_set_data_full(G_OBJECT(page), "nieves-session", session, free_image_session);
    gtk_notebook_append_page(source, page, create_tab_label(session));
    g_assert_true(setup_image_socket(session));
    tab_id = g_strdup(session->tab_id);
    g_assert_true(find_terminal_session(tab_id) == session);
    {
        char *shell_path = find_shell_path();
        char *command[] = {shell_path, NULL};
        char **environment = g_get_environ();
        gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
        g_assert_nonnull(shell_path);
        environment = g_environ_setenv(environment, "NIEVES_IMAGE_SOCKET", instance_socket_path, TRUE);
        environment = g_environ_setenv(environment, "NIEVES_APP_SOCKET", instance_socket_path, TRUE);
        environment = g_environ_setenv(environment, "NIEVES_TAB_ID", session->tab_id, TRUE);
        gtk_window_set_default_size(GTK_WINDOW(source_window), 1100, 800);
        gtk_window_set_default_size(GTK_WINDOW(target_window), 1100, 800);
        gtk_window_present(GTK_WINDOW(source_window));
        gtk_window_present(GTK_WINDOW(target_window));
        vte_terminal_spawn_async(session->terminal, VTE_PTY_DEFAULT, "/tmp", command, environment,
                                 G_SPAWN_DEFAULT, NULL, NULL, NULL, -1, NULL,
                                 on_spawn_complete, g_object_ref(page));
        while (session->child_pid <= 0 && g_get_monotonic_time() < deadline) {
            while (g_main_context_iteration(NULL, FALSE));
            poll(NULL, 0, 10);
        }
        g_assert_cmpint(session->child_pid, >, 0);
        mon_pid = session->child_pid;
        vte_terminal_feed_child(session->terminal, "mon proc\r", -1);
        g_assert_true(test_terminal_text_matches(session->terminal, "NIEVES MON", TRUE, 10));
        vte_terminal_feed_child(session->terminal, " ", 1);
        g_assert_true(test_terminal_text_matches(session->terminal, "PAUSED", TRUE, 5));
        vte_terminal_feed_child(session->terminal, "\033[B", -1);
        {
            GPid selected = test_selected_mon_pid(session->terminal, 0);
            gboolean accessible = FALSE;
            for (int attempt = 0; attempt < 256 && selected > 0; attempt++) {
                char *link = g_strdup_printf("/proc/%ld/cwd", (long)selected);
                char *directory = g_file_read_link(link, NULL);
                accessible = directory != NULL && g_path_is_absolute(directory) &&
                             g_file_test(directory, G_FILE_TEST_IS_DIR) && access(directory, X_OK) == 0;
                g_free(directory);
                g_free(link);
                if (accessible) break;
                vte_terminal_feed_child(session->terminal, "\033[B", -1);
                selected = test_selected_mon_pid(session->terminal, selected);
            }
            if (!accessible) {
#if VTE_CHECK_VERSION(0, 76, 0)
                g_autofree char *text = vte_terminal_get_text_format(session->terminal, VTE_FORMAT_TEXT);
#else
                g_autofree char *text = vte_terminal_get_text(session->terminal, NULL, NULL, NULL);
#endif
                g_test_message("mon process selection: %s", text != NULL ? text : "(no text)");
            }
            g_assert_true(accessible);
        }
        vte_terminal_feed_child(session->terminal, "\r", 1);
        g_assert_true(test_terminal_text_matches(session->terminal, "Ctrl+G", TRUE, 5));
        g_strfreev(environment);
        g_free(shell_path);
    }
    {
        GtkWidget *label = gtk_notebook_get_tab_label(source, page);
        g_assert_true(gtk_notebook_get_tab_detachable(source, page));
        g_object_ref(page);
        g_object_ref(label);
        gtk_notebook_detach_tab(source, page);
        gtk_notebook_append_page(target, page, label);
        g_object_unref(label);
        g_object_unref(page);
    }
    g_assert_true(session->window == GTK_WINDOW(target_window));
    g_assert_true(session->notebook == target);
    g_assert_true(gtk_notebook_get_nth_page(target, 0) == page);
    g_assert_true(g_object_get_data(G_OBJECT(session->terminal), "preferences-state") == &target_preferences);
    {
        gint64 deadline = g_get_monotonic_time() + 2 * G_USEC_PER_SEC;
        while (g_object_get_data(G_OBJECT(source_window), "nieves-closing-window") == NULL &&
               g_get_monotonic_time() < deadline) g_main_context_iteration(NULL, FALSE);
        g_assert_nonnull(g_object_get_data(G_OBJECT(source_window), "nieves-closing-window"));
        g_assert_false(gtk_widget_get_visible(source_window));
    }
    g_assert_true(find_terminal_session(tab_id) == session);
    g_assert_true(session->window == GTK_WINDOW(target_window));
    g_assert_true(session->terminal == VTE_TERMINAL(session->focus_widget));
    g_assert_cmpint(kill(mon_pid, 0), ==, 0);
    {
        int previous_pages = gtk_notebook_get_n_pages(target);
        gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
        vte_terminal_feed_child(session->terminal, "\007", 1);
        while (gtk_notebook_get_n_pages(target) == previous_pages && g_get_monotonic_time() < deadline) {
            while (g_main_context_iteration(NULL, FALSE));
            poll(NULL, 0, 10);
        }
        if (gtk_notebook_get_n_pages(target) == previous_pages) {
#if VTE_CHECK_VERSION(0, 76, 0)
            char *text = vte_terminal_get_text_format(session->terminal, VTE_FORMAT_TEXT);
#else
            char *text = vte_terminal_get_text(session->terminal, NULL, NULL, NULL);
#endif
            g_test_message("mon: %s", text != NULL ? text : "(sin texto)");
            g_free(text);
        }
        g_assert_cmpint(gtk_notebook_get_n_pages(target), ==, previous_pages + 1);
        g_assert_cmpint(kill(mon_pid, 0), ==, 0);
    }
    {
        vte_terminal_feed_child(session->terminal, "q", 1);
        g_assert_true(test_terminal_text_matches(session->terminal, "NIEVES MON", FALSE, 5));
        vte_terminal_feed_child(session->terminal, "exit\r", -1);
    }
    test_shell_request(session, "fnote --run 'printf moved' -c move-test --open\nexit\n");
    {
        GPtrArray *notes = fnote_list(config_root, "/tmp", NULL);
        char *name;
        g_assert_nonnull(notes);
        g_assert_cmpuint(notes->len, ==, 1);
        note_path = g_strdup(g_ptr_array_index(notes, 0));
        name = fnote_note_name(note_path, NULL);
        g_assert_cmpstr(name, ==, "move-test");
        g_free(name);
        g_ptr_array_unref(notes);
    }
    {
        GtkNotebook *groups[4];
        gboolean found = FALSE;
        window_groups(GTK_WINDOW(target_window), groups);
        for (guint group = 0; group < G_N_ELEMENTS(groups); group++) {
            if (groups[group] == NULL) continue;
            for (int index = 0; index < gtk_notebook_get_n_pages(groups[group]); index++) {
                GtkWidget *candidate = gtk_notebook_get_nth_page(groups[group], index);
                ImageSession *other = g_object_get_data(G_OBJECT(candidate), "nieves-session");
                if (other != NULL && other->note != NULL && !other->note->is_rest &&
                    other->window == GTK_WINDOW(target_window)) found = TRUE;
            }
        }
        g_assert_true(found);
    }
    test_shell_request(session, "req -e\nexit\n");
    {
        GtkNotebook *groups[4];
        gboolean found = FALSE;
        window_groups(GTK_WINDOW(target_window), groups);
        for (guint group = 0; group < G_N_ELEMENTS(groups); group++) {
            if (groups[group] == NULL) continue;
            for (int index = 0; index < gtk_notebook_get_n_pages(groups[group]); index++) {
                GtkWidget *candidate = gtk_notebook_get_nth_page(groups[group], index);
                ImageSession *other = g_object_get_data(G_OBJECT(candidate), "nieves-session");
                if (other != NULL && other->note != NULL && other->note->is_rest &&
                    other->window == GTK_WINDOW(target_window)) found = TRUE;
            }
        }
        g_assert_true(found);
    }
    gtk_window_destroy(GTK_WINDOW(target_window));
    close_instance_socket();
    g_object_unref(source_window);
    g_object_unref(target_window);
    g_assert_null(find_terminal_session(tab_id));
    g_free(tab_id);
    if (previous_config != NULL) g_setenv("XDG_CONFIG_HOME", previous_config, TRUE);
    else g_unsetenv("XDG_CONFIG_HOME");
    g_assert_cmpint(g_remove(note_path), ==, 0);
    g_assert_cmpint(g_rmdir(note_dir), ==, 0);
    g_assert_cmpint(g_remove(config_path), ==, 0);
    g_assert_cmpint(g_rmdir(config_dir), ==, 0);
    {
        char *instance_dir = g_build_filename(runtime_dir, "nieves", NULL);
        g_assert_cmpint(g_rmdir(instance_dir), ==, 0);
        g_free(instance_dir);
    }
    g_assert_cmpint(g_rmdir(runtime_dir), ==, 0);
    g_assert_cmpint(g_rmdir(config_root), ==, 0);
    g_free(runtime_dir);
    g_free(previous_config);
    g_free(note_path);
    g_free(note_dir);
    g_free(config_text);
    g_free(config_path);
    g_free(config_dir);
    g_free(config_root);
}

static gboolean test_count_close(GtkWindow *window, gpointer data)
{
    guint *count = data;
    (void)window;
    (*count)++;
    return TRUE;
}

static ImageSession *test_append_session(GtkWindow *window, GtkNotebook *notebook)
{
    ImageSession *session = g_new0(ImageSession, 1);
    session->window = window;
    session->page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    g_object_set_data_full(G_OBJECT(session->page), "nieves-session", session, free_image_session);
    gtk_notebook_append_page(notebook, session->page, create_tab_label(session));
    register_terminal_session(session);
    return session;
}

static void test_split_drop_between_windows(void)
{
    for (int zone = DROP_CENTER; zone <= DROP_DOWN; zone++) {
        GtkWindow *source_window = GTK_WINDOW(g_object_ref_sink(gtk_window_new()));
        GtkWindow *target_window = GTK_WINDOW(g_object_ref_sink(gtk_window_new()));
        GtkNotebook *source = create_tab_group(source_window), *target = create_tab_group(target_window);
        GtkNotebook *groups[4];
        ImageSession *session;
        char *tab_id;
        guint expected = zone == DROP_LEFT ? 5u : zone == DROP_RIGHT ? 10u : zone == DROP_UP ? 3u : 12u;
        gtk_window_set_child(source_window, GTK_WIDGET(source));
        gtk_window_set_child(target_window, GTK_WIDGET(target));
        session = test_append_session(source_window, source);
        test_append_session(target_window, target);
        tab_id = g_strdup(session->tab_id);
        g_assert_true(apply_split_drop(target_window, target, session, zone));
        g_assert_true(session->window == target_window);
        g_assert_true(find_terminal_session(tab_id) == session);
        g_assert_cmpint(gtk_notebook_get_n_pages(source), ==, 0);
        if (zone == DROP_CENTER) {
            g_assert_true(session->notebook == target);
            g_assert_cmpint(gtk_notebook_get_n_pages(target), ==, 2);
            g_assert_cmpuint(window_groups(target_window, groups), ==, 1);
        } else {
            g_assert_cmpuint(window_groups(target_window, groups), ==, 2);
            g_assert_cmpuint(layout_slots(target_window, session->notebook), ==, expected);
        }
        g_free(tab_id);
        gtk_window_destroy(source_window);
        gtk_window_destroy(target_window);
        g_object_unref(source_window);
        g_object_unref(target_window);
    }
    {
        GtkWindow *source_window = GTK_WINDOW(g_object_ref_sink(gtk_window_new()));
        GtkWindow *target_window = GTK_WINDOW(g_object_ref_sink(gtk_window_new()));
        GtkNotebook *source = create_tab_group(source_window), *target = create_tab_group(target_window), *groups[4];
        ImageSession *session;
        gtk_window_set_child(source_window, GTK_WIDGET(source));
        gtk_window_set_child(target_window, GTK_WIDGET(target));
        session = test_append_session(source_window, source);
        for (int index = 0; index < 4; index++) test_append_session(target_window, target);
        g_assert_true(layout_apply(target_window, 7));
        g_assert_cmpuint(window_groups(target_window, groups), ==, 4);
        target = groups[0];
        for (int zone = DROP_LEFT; zone <= DROP_DOWN; zone++)
            g_assert_false(split_drop_allowed(target_window, target, session, zone));
        g_assert_true(apply_split_drop(target_window, target, session, DROP_CENTER));
        g_assert_cmpuint(window_groups(target_window, groups), ==, 4);
        g_assert_cmpint(gtk_notebook_get_n_pages(target), ==, 2);
        gtk_window_destroy(source_window);
        gtk_window_destroy(target_window);
        g_object_unref(source_window);
        g_object_unref(target_window);
    }
}

static void test_create_window_for_tab(void)
{
    GtkApplication *application = gtk_application_new("org.nieves.Terminal.TestDetach", G_APPLICATION_NON_UNIQUE);
    GtkNotebook *source, *destination = NULL;
    GtkWindow *source_window, *destination_window;
    PreferencesState *source_state, *destination_state;
    ImageSession *sessions[2];
    GtkWidget *pages[2], *label;
    GError *error = NULL;
    g_assert_true(g_application_register(G_APPLICATION(application), NULL, &error));
    g_assert_no_error(error);
    source = create_application_window(application, NULL, NULL, TRUE);
    g_assert_nonnull(source);
    source_window = GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(source)));
    source_state = g_object_get_data(G_OBJECT(source_window), "preferences-state");
    g_free(source_state->profile);
    source_state->profile = g_strdup("test-profile");
    source_state->theme.font_size = 17;
    gtk_window_set_default_size(source_window, 900, 600);
    for (int index = 0; index < 2; index++) {
        sessions[index] = g_new0(ImageSession, 1);
        pages[index] = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        sessions[index]->window = source_window;
        sessions[index]->page = pages[index];
        g_object_set_data_full(G_OBJECT(pages[index]), "nieves-session", sessions[index], free_image_session);
        gtk_notebook_append_page(source, pages[index], create_tab_label(sessions[index]));
        if (index == 0) {
            g_signal_emit_by_name(source, "create-window", pages[index], &destination);
            g_assert_null(destination);
        }
    }
    g_signal_emit_by_name(source, "create-window", pages[1], &destination);
    g_assert_nonnull(destination);
    destination_window = GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(destination)));
    destination_state = g_object_get_data(G_OBJECT(destination_window), "preferences-state");
    g_assert_cmpstr(gtk_notebook_get_group_name(source), ==, gtk_notebook_get_group_name(destination));
    g_assert_cmpstr(destination_state->profile, ==, "test-profile");
    g_assert_cmpint(destination_state->theme.font_size, ==, 17);
    g_assert_cmpint(gtk_notebook_get_n_pages(destination), ==, 0);
    label = gtk_notebook_get_tab_label(source, pages[1]);
    g_object_ref(pages[1]);
    g_object_ref(label);
    gtk_notebook_detach_tab(source, pages[1]);
    gtk_notebook_append_page(destination, pages[1], label);
    g_object_unref(label);
    g_object_unref(pages[1]);
    g_assert_true(sessions[1]->window == destination_window);
    g_assert_true(sessions[1]->notebook == destination);
    g_assert_cmpint(gtk_notebook_get_n_pages(source), ==, 1);
    g_assert_cmpint(gtk_notebook_get_n_pages(destination), ==, 1);
    {
        GtkWidget *button = g_object_ref_sink(gtk_button_new());
        gint64 deadline;
        g_object_ref(destination_window);
        g_object_set_data(G_OBJECT(button), "nieves-move-window", source_window);
        tab_move_window_clicked(GTK_BUTTON(button), sessions[1]);
        g_assert_true(sessions[1]->window == source_window);
        g_assert_cmpint(gtk_notebook_get_n_pages(source), ==, 2);
        deadline = g_get_monotonic_time() + 2 * G_USEC_PER_SEC;
        while (g_object_get_data(G_OBJECT(destination_window), "nieves-closing-window") == NULL &&
               g_get_monotonic_time() < deadline) g_main_context_iteration(NULL, FALSE);
        g_assert_nonnull(g_object_get_data(G_OBJECT(destination_window), "nieves-closing-window"));
        g_object_unref(destination_window);
        tab_move_new_window_clicked(GTK_BUTTON(button), sessions[1]);
        destination_window = sessions[1]->window;
        destination = sessions[1]->notebook;
        g_assert_true(destination_window != source_window);
        g_assert_cmpint(gtk_notebook_get_n_pages(source), ==, 1);
        g_assert_cmpint(gtk_notebook_get_n_pages(destination), ==, 1);
        destination_state = g_object_get_data(G_OBJECT(destination_window), "preferences-state");
        g_assert_cmpstr(destination_state->profile, ==, "test-profile");
        g_object_unref(button);
    }
    gtk_window_destroy(source_window);
    gtk_window_destroy(destination_window);
    g_object_unref(application);
}

static void test_rest_response_between_windows(void)
{
    GtkWidget *source_window = gtk_window_new(), *target_window = gtk_window_new();
    GtkWidget *source_dialog = gtk_window_new(), *target_dialog = gtk_window_new();
    GtkNotebook *source, *target;
    ImageSession *editor, *response;
    PreferencesState source_preferences = {0}, target_preferences = {0};
    guint source_closes = 0, target_closes = 0;
    g_object_ref_sink(source_window);
    g_object_ref_sink(target_window);
    g_object_ref_sink(source_dialog);
    g_object_ref_sink(target_dialog);
    theme_load(&source_preferences.theme, "theme.conf");
    theme_load(&target_preferences.theme, "theme.conf");
    g_object_set_data(G_OBJECT(source_window), "preferences-state", &source_preferences);
    g_object_set_data(G_OBJECT(target_window), "preferences-state", &target_preferences);
    g_object_set_data(G_OBJECT(source_window), "preferences-window", source_dialog);
    g_object_set_data(G_OBJECT(target_window), "preferences-window", target_dialog);
    g_signal_connect(source_dialog, "close-request", G_CALLBACK(test_count_close), &source_closes);
    g_signal_connect(target_dialog, "close-request", G_CALLBACK(test_count_close), &target_closes);
    gtk_window_present(GTK_WINDOW(source_dialog));
    gtk_window_present(GTK_WINDOW(target_dialog));
    source = create_tab_group(GTK_WINDOW(source_window));
    target = create_tab_group(GTK_WINDOW(target_window));
    gtk_window_set_child(GTK_WINDOW(source_window), GTK_WIDGET(source));
    gtk_window_set_child(GTK_WINDOW(target_window), GTK_WIDGET(target));
    gtk_notebook_append_page(source, gtk_label_new("terminal"), gtk_label_new("terminal"));
    g_assert_true(add_note_tab_internal(GTK_WINDOW(source_window), "/tmp", NULL, NULL, NULL, -1, TRUE));
    source = window_notebook(GTK_WINDOW(source_window), TRUE);
    editor = g_object_get_data(G_OBJECT(gtk_notebook_get_nth_page(source, 0)), "nieves-session");
    rest_open_panel(editor->note);
    g_assert_nonnull(editor->note->response_page);
    response = g_object_get_data(G_OBJECT(editor->note->response_page), "nieves-session");
    g_assert_true(move_session_into(response, target, FALSE));
    g_assert_true(response->window == GTK_WINDOW(target_window));
    g_assert_true(response->rest_owner == editor->note);
    g_assert_true(editor->note->response_page == response->page);
    g_assert_true(move_session_into(editor, target, FALSE));
    g_assert_true(editor->window == GTK_WINDOW(target_window));
    g_assert_true(response->rest_owner == editor->note);
    g_assert_true(editor->note->response_page == response->page);
    source = window_notebook(GTK_WINDOW(source_window), FALSE);
    g_assert_nonnull(source);
    g_assert_true(move_session_into(editor, source, FALSE));
    close_tab_page(GTK_WINDOW(source_window), editor->page);
    g_assert_cmpuint(source_closes, ==, 1);
    g_assert_cmpuint(target_closes, ==, 1);
    g_assert_cmpint(gtk_notebook_get_n_pages(target), ==, 0);
    gtk_window_destroy(GTK_WINDOW(source_window));
    gtk_window_destroy(GTK_WINDOW(target_window));
    gtk_window_destroy(GTK_WINDOW(source_dialog));
    gtk_window_destroy(GTK_WINDOW(target_dialog));
    g_object_unref(source_window);
    g_object_unref(target_window);
    g_object_unref(source_dialog);
    g_object_unref(target_dialog);
}

static void test_note_target_name(void)
{
    GError *error = NULL;
    char *root = g_dir_make_tmp("nieves-note-target-XXXXXX", &error);
    char *config_dir = g_build_filename(root, "nieves-terminal", NULL);
    char *config_path = g_build_filename(config_dir, "nieves.conf", NULL);
    char *config = g_strdup_printf("fnote_dir = %s\n", root);
    char *old_config = g_strdup(g_getenv("XDG_CONFIG_HOME"));
    GtkWidget *window = gtk_window_new();
    ImageSession session = {0};
    Note note = {0};
    gint64 timestamp;
    char *path, *name, *directory, *expected;
    g_assert_no_error(error);
    g_assert_cmpint(g_mkdir_with_parents(config_dir, 0700), ==, 0);
    g_assert_true(g_file_set_contents(config_path, config, -1, &error));
    g_assert_no_error(error);
    g_setenv("XDG_CONFIG_HOME", root, TRUE);
    session.window = GTK_WINDOW(window);
    note.session = &session;
    note.cwd = "/tmp";
    path = note_target(&note);
    g_assert_nonnull(path);
    name = fnote_note_name(path, &timestamp);
    g_assert_cmpstr(name, ==, "nota");
    g_assert_cmpint(timestamp, >, 0);
    directory = g_path_get_dirname(path);
    expected = g_build_filename(root, "tmp", NULL);
    g_assert_cmpstr(directory, ==, expected);
    g_free(expected);
    g_free(directory);
    g_free(name);
    g_free(path);
    g_free(note.planned_path);
    gtk_window_destroy(GTK_WINDOW(window));
    if (old_config != NULL) g_setenv("XDG_CONFIG_HOME", old_config, TRUE);
    else g_unsetenv("XDG_CONFIG_HOME");
    g_remove(config_path);
    g_rmdir(config_dir);
    g_rmdir(root);
    g_free(old_config);
    g_free(config);
    g_free(config_path);
    g_free(config_dir);
    g_free(root);
}

static void test_fm_editor(void)
{
    g_autofree char *root = g_dir_make_tmp("nieves-fm-editor-XXXXXX", NULL);
    g_autofree char *path = g_build_filename(root, "file with space.c", NULL);
    g_autofree char *uri = g_filename_to_uri(path, NULL, NULL);
    g_autofree char *request = g_strdup_printf("file=%s line=2", uri);
    GtkWindow *window = GTK_WINDOW(g_object_ref_sink(gtk_window_new()));
    GtkNotebook *left = create_tab_group(window);
    gtk_window_set_child(window, GTK_WIDGET(left));
    ImageSession *caller = test_append_session(window, left);
    g_assert_true(g_file_set_contents(path, "first\nsecond", -1, NULL));
    g_assert_true(open_requested_editor(caller, request, getuid()));
    gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (window_tab_count(window) < 2 && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_assert_cmpuint(window_tab_count(window), ==, 2);
    GtkNotebook *group = active_notebook(window);
    GtkWidget *page = gtk_notebook_get_nth_page(group, gtk_notebook_get_current_page(group));
    Note *note = ((ImageSession *)g_object_get_data(G_OBJECT(page), "nieves-session"))->note;
    while (note->editor_loading && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_assert_false(note->editor_loading);
    g_assert_cmpint(gtk_text_view_get_wrap_mode(GTK_TEXT_VIEW(note->view)), ==, GTK_WRAP_CHAR);
    g_autoptr(GError) error = NULL;
    for (guint index = 0; index < 100; index++) {
        gtk_text_buffer_set_text(note->buffer, "", -1);
        g_assert_true(note_needs_confirmation(note));
        g_assert_true(note_save(note, &error));
        struct stat saved_stat;
        g_assert_cmpint(g_stat(path, &saved_stat), ==, 0);
        if (index == 0) {
            char *external_argv[] = { "/bin/sh", "-c", "printf 'external edit' > \"$1\"", "external-editor", path, NULL };
            int status;
            g_assert_true(g_spawn_sync(NULL, external_argv, NULL, 0, NULL, NULL, NULL, NULL, &status, &error));
            g_assert_true(g_spawn_check_wait_status(status, &error));
        } else g_assert_true(g_file_set_contents(path, "external edit", -1, NULL));
        struct timespec times[] = { saved_stat.st_atim, saved_stat.st_mtim };
        g_assert_cmpint(utimensat(AT_FDCWD, path, times, 0), ==, 0);
        g_autoptr(GFile) file = g_file_new_for_path(path);
        g_autoptr(GFileInfo) info = g_file_query_info(file, G_FILE_ATTRIBUTE_ETAG_VALUE, G_FILE_QUERY_INFO_NONE, NULL, &error);
        g_assert_no_error(error);
        g_assert_cmpstr(g_file_info_get_etag(info), ==, note->file_etag);
        gtk_text_buffer_set_text(note->buffer, "local edit", -1);
        g_assert_false(note_save(note, &error));
        g_assert_error(error, G_IO_ERROR, G_IO_ERROR_WRONG_ETAG);
        g_assert_true(note_needs_confirmation(note));
        g_autofree char *local = note_text(note);
        g_assert_cmpstr(local, ==, "local edit");
        g_autofree char *text = NULL;
        g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
        g_assert_cmpstr(text, ==, "external edit");
        g_clear_error(&error);
        g_assert_true(g_file_set_contents(path, "", -1, NULL));
        g_assert_cmpint(utimensat(AT_FDCWD, path, times, 0), ==, 0);
        g_assert_true(note_save(note, &error));
    }
    g_assert_true(add_note_tab(window, root, NULL, NULL, NULL, -1));
    group = active_notebook(window);
    page = gtk_notebook_get_nth_page(group, gtk_notebook_get_current_page(group));
    note = ((ImageSession *)g_object_get_data(G_OBJECT(page), "nieves-session"))->note;
    g_assert_cmpint(gtk_text_view_get_wrap_mode(GTK_TEXT_VIEW(note->view)), ==, GTK_WRAP_WORD_CHAR);
    gtk_window_destroy(window);
    g_object_unref(window);
    g_remove(path); g_rmdir(root);
}

static void test_fm_editor_hard_limits(void)
{
    g_assert_true(editor_highlight_allowed(512 * 1024, 1000));
    g_assert_false(editor_highlight_allowed(512 * 1024 + 1, 1000));
    g_assert_false(editor_highlight_allowed(512 * 1024, 1001));
    g_autofree char *root = g_dir_make_tmp("nieves-fm-limits-XXXXXX", NULL);
    g_autofree char *path = g_build_filename(root, "file.txt", NULL);
    g_autofree char *line = g_strnfill(200000, 'x');
    EditorLoad load = {.path = path, .max_bytes = EDITOR_HARD_MAX_BYTES, .max_line = EDITOR_HARD_MAX_LINE};
    g_assert_true(g_file_set_contents(path, line, -1, NULL));
    g_assert_false(editor_read_snapshot(&load));
    g_clear_pointer(&load.text, g_free);
    load.length = load.longest = 0;
    g_assert_true(g_file_set_contents(path, "a\0b", 3, NULL));
    g_assert_false(editor_read_snapshot(&load));
    g_clear_pointer(&load.text, g_free);
    load.length = load.longest = 0;
    g_autofree char *allowed = g_strnfill(5000, 'x');
    g_assert_true(g_file_set_contents(path, allowed, -1, NULL));
    g_assert_true(editor_read_snapshot(&load));
    g_assert_cmpuint(load.longest, ==, 5000);
    g_clear_pointer(&load.text, g_free);
    g_clear_pointer(&load.etag, g_free);
    load.length = load.longest = 0;
    load.max_line = 4999;
    g_assert_false(editor_read_snapshot(&load));
    g_clear_pointer(&load.text, g_free);
    g_remove(path); g_rmdir(root);
}

static void test_note_capture_hard_limits(void)
{
    g_autofree char *root = g_dir_make_tmp("nieves-capture-limits-XXXXXX", NULL);
    g_autofree char *path = g_build_filename(root, "capture.md", NULL);
    g_autofree char *line = g_strnfill(200000, 'x');
    GtkWindow *window = GTK_WINDOW(g_object_ref_sink(gtk_window_new()));
    GtkNotebook *group = create_tab_group(window);
    gtk_window_set_child(window, GTK_WIDGET(group));
    test_append_session(window, group);
    g_assert_true(fnote_write(path, root, "safe", NULL));
    g_assert_true(add_note_tab(window, root, path, "safe", NULL, -1));
    GtkNotebook *active = active_notebook(window);
    GtkWidget *page = gtk_notebook_get_nth_page(active, gtk_notebook_get_current_page(active));
    Note *note = ((ImageSession *)g_object_get_data(G_OBJECT(page), "nieves-session"))->note;
    g_assert_true(fnote_write(path, root, line, NULL));
    note_capture_refresh(note);
    g_autofree char *text = note_text(note);
    g_assert_cmpstr(text, ==, "safe");
    g_assert_nonnull(strstr(gtk_label_get_text(GTK_LABEL(note->status)), "archivo"));
    gtk_window_destroy(window);
    g_object_unref(window);
    g_remove(path); g_rmdir(root);
}

static void test_note_async_file(void)
{
    g_autofree char *root = g_dir_make_tmp("nieves-note-async-XXXXXX", NULL);
    g_autofree char *path = g_build_filename(root, "note.md", NULL);
    g_autofree char *request = g_strconcat("file=", path, NULL);
    GtkWindow *window = GTK_WINDOW(g_object_ref_sink(gtk_window_new()));
    GtkNotebook *group = create_tab_group(window);
    gtk_window_set_child(window, GTK_WIDGET(group));
    ImageSession *caller = test_append_session(window, group);
    g_assert_true(fnote_write(path, root, "contenido\n", NULL));
    g_assert_true(open_requested_note(caller, request, getuid()));
    gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (window_tab_count(window) < 2 && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_assert_cmpuint(window_tab_count(window), ==, 2);
    GtkNotebook *active = active_notebook(window);
    GtkWidget *page = gtk_notebook_get_nth_page(active, gtk_notebook_get_current_page(active));
    Note *note = ((ImageSession *)g_object_get_data(G_OBJECT(page), "nieves-session"))->note;
    while (note->editor_loading && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_assert_false(note->editor_loading);
    g_autofree char *original = note_text(note);
    g_assert_cmpstr(original, ==, "contenido\n");
    gtk_text_buffer_set_text(note->buffer, "guardado\n", -1);
    g_assert_true(note_save(note, NULL));
    g_autofree char *saved = fnote_read(path, root, NULL);
    g_assert_cmpstr(saved, ==, "guardado\n");
    g_assert_true(fnote_write(path, root, "externo\n", NULL));
    gtk_text_buffer_set_text(note->buffer, "local\n", -1);
    g_autoptr(GError) error = NULL;
    g_assert_false(note_save(note, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_WRONG_ETAG);
    g_autofree char *external = fnote_read(path, root, NULL);
    g_assert_cmpstr(external, ==, "externo\n");
    gtk_window_destroy(window);
    g_object_unref(window);
    g_remove(path); g_rmdir(root);
}

static void test_rest_async_file(void)
{
    g_autofree char *root = g_dir_make_tmp("nieves-rest-async-XXXXXX", NULL);
    g_autofree char *path = g_build_filename(root, "request.rest", NULL);
    g_autofree char *request = g_strdup_printf("cwd=%s\nfile=%s", root, path);
    GtkWindow *window = GTK_WINDOW(g_object_ref_sink(gtk_window_new()));
    GtkNotebook *group = create_tab_group(window);
    gtk_window_set_child(window, GTK_WIDGET(group));
    ImageSession *caller = test_append_session(window, group);
    g_assert_true(g_file_set_contents(path, "GET http://localhost/\n", -1, NULL));
    g_assert_true(open_requested_rest(caller, request, getuid()));
    gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (window_tab_count(window) < 2 && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_assert_cmpuint(window_tab_count(window), ==, 2);
    GtkNotebook *active = active_notebook(window);
    GtkWidget *page = gtk_notebook_get_nth_page(active, gtk_notebook_get_current_page(active));
    Note *note = ((ImageSession *)g_object_get_data(G_OBJECT(page), "nieves-session"))->note;
    while (note->editor_loading && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_assert_false(note->editor_loading);
    g_assert_true(note->is_rest);
    GtkSourceLanguage *language = gtk_source_buffer_get_language(GTK_SOURCE_BUFFER(note->buffer));
    g_assert_cmpstr(gtk_source_language_get_id(language), ==, "nieves-rest");
    g_autofree char *original = note_text(note);
    g_assert_cmpstr(original, ==, "GET http://localhost/\n");
    gtk_text_buffer_set_text(note->buffer, "POST http://localhost/\n", -1);
    g_assert_true(note_save(note, NULL));
    g_autofree char *saved = NULL;
    g_assert_true(g_file_get_contents(path, &saved, NULL, NULL));
    g_assert_cmpstr(saved, ==, "POST http://localhost/\n");
    g_assert_true(g_file_set_contents(path, "external", -1, NULL));
    gtk_text_buffer_set_text(note->buffer, "local", -1);
    g_autoptr(GError) error = NULL;
    g_assert_false(note_save(note, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_WRONG_ETAG);
    g_autofree char *new_path = g_build_filename(root, "new.rest", NULL);
    g_autofree char *new_request = g_strdup_printf("cwd=%s\nfile=%s", root, new_path);
    g_assert_true(open_requested_rest(caller, new_request, getuid()));
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (window_tab_count(window) < 3 && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_assert_cmpuint(window_tab_count(window), ==, 3);
    active = active_notebook(window);
    page = gtk_notebook_get_nth_page(active, gtk_notebook_get_current_page(active));
    note = ((ImageSession *)g_object_get_data(G_OBJECT(page), "nieves-session"))->note;
    while (note->editor_loading && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_assert_false(note->editor_loading);
    g_assert_true(note->new_file);
    g_assert_true(note_save(note, NULL));
    g_autofree char *created = NULL;
    g_assert_true(g_file_get_contents(new_path, &created, NULL, NULL));
    g_assert_cmpstr(created, ==, rest_template);
    g_assert_true(g_file_set_contents(new_path, "external new", -1, NULL));
    gtk_text_buffer_set_text(note->buffer, "local new", -1);
    g_clear_error(&error);
    g_assert_false(note_save(note, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_WRONG_ETAG);
    g_clear_pointer(&created, g_free);
    g_assert_true(g_file_get_contents(new_path, &created, NULL, NULL));
    g_assert_cmpstr(created, ==, "external new");
    gtk_window_destroy(window);
    g_object_unref(window);
    g_remove(path); g_remove(new_path); g_rmdir(root);
}

static void test_note_readonly_preview(void)
{
    g_autofree char *root = g_dir_make_tmp("nieves-note-preview-XXXXXX", NULL);
    g_autofree char *path = g_build_filename(root, "file.txt", NULL);
    g_autofree char *request = g_strconcat("preview=", path, NULL);
    g_autofree char *line = g_strnfill(200000, 'x');
    GtkWindow *window = GTK_WINDOW(g_object_ref_sink(gtk_window_new()));
    GtkNotebook *group = create_tab_group(window);
    gtk_window_set_child(window, GTK_WIDGET(group));
    ImageSession *caller = test_append_session(window, group);
    g_assert_true(g_file_set_contents(path, line, -1, NULL));
    g_assert_true(open_requested_note(caller, request, getuid()));
    gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (window_tab_count(window) < 2 && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_assert_cmpuint(window_tab_count(window), ==, 2);
    GtkNotebook *active = active_notebook(window);
    GtkWidget *page = gtk_notebook_get_nth_page(active, gtk_notebook_get_current_page(active));
    Note *note = ((ImageSession *)g_object_get_data(G_OBJECT(page), "nieves-session"))->note;
    while (note->editor_loading && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_assert_false(note->editor_loading);
    g_assert_false(gtk_text_view_get_editable(GTK_TEXT_VIEW(note->view)));
    g_assert_cmpint(gtk_text_buffer_get_char_count(note->buffer), ==, 201);
    g_assert_nonnull(strstr(gtk_label_get_text(GTK_LABEL(note->status)), "200000"));
    g_assert_nonnull(strstr(gtk_label_get_text(GTK_LABEL(note->status)), "editor_command"));
    g_autofree char *before = note_text(note);
    PasteTest paste = {g_main_loop_new(NULL, FALSE), page};
    GdkClipboard *clipboard = gtk_widget_get_clipboard(note->view);
    gdk_clipboard_set_text(clipboard, "unexpected");
    gdk_clipboard_read_text_async(clipboard, NULL, test_paste_finished, &paste);
    g_main_loop_run(paste.loop);
    g_main_loop_unref(paste.loop);
    g_autofree char *after = note_text(note);
    g_assert_cmpstr(after, ==, before);
    g_autoptr(GError) error = NULL;
    g_assert_false(note_save(note, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED);
    gtk_window_destroy(window);
    g_object_unref(window);
    g_remove(path); g_rmdir(root);
}

static void test_note_paste_limits(void)
{
    g_autofree char *root = g_dir_make_tmp("nieves-paste-limits-XXXXXX", NULL);
    g_autofree char *large = g_strnfill(200000, 'x');
    GtkWindow *window = GTK_WINDOW(g_object_ref_sink(gtk_window_new()));
    GtkNotebook *group = create_tab_group(window);
    gtk_window_set_child(window, GTK_WIDGET(group));
    test_append_session(window, group);
    g_assert_true(add_note_tab(window, root, NULL, "safe", NULL, -1));
    GtkNotebook *active = active_notebook(window);
    GtkWidget *page = gtk_notebook_get_nth_page(active, gtk_notebook_get_current_page(active));
    Note *note = ((ImageSession *)g_object_get_data(G_OBJECT(page), "nieves-session"))->note;
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(note->buffer, &start, &end);
    gtk_text_buffer_select_range(note->buffer, &start, &end);
    PasteTest paste = {g_main_loop_new(NULL, FALSE), page};
    GdkClipboard *clipboard = gtk_widget_get_clipboard(note->view);
    gdk_clipboard_set_text(clipboard, large);
    gdk_clipboard_read_text_async(clipboard, NULL, test_paste_finished, &paste);
    g_main_loop_run(paste.loop);
    g_main_loop_unref(paste.loop);
    g_autofree char *text = note_text(note);
    g_assert_cmpstr(text, ==, "safe");
    gtk_text_buffer_get_end_iter(note->buffer, &end);
    gtk_text_buffer_insert(note->buffer, &end, large, -1);
    g_assert_cmpint(gtk_text_buffer_get_char_count(note->buffer), ==, 4);
    gtk_window_destroy(window);
    g_object_unref(window);
    g_rmdir(root);
}

static void test_note_cli_preview(void)
{
    g_autofree char *root = g_dir_make_tmp("nieves-note-preview-cli-XXXXXX", NULL);
    g_autofree char *config_dir = g_build_filename(root, "nieves-terminal", NULL);
    g_autofree char *config_path = g_build_filename(config_dir, "nieves.conf", NULL);
    g_autofree char *base = g_build_filename(root, "notes", NULL);
    g_autofree char *notes = g_build_filename(base, "tmp", NULL);
    g_autofree char *path = g_build_filename(notes, "sample-1234567890123.md", NULL);
    g_autofree char *config = g_strdup_printf("fnote_dir=%s\n", base);
    g_autofree char *line = g_strnfill(200000, 'x');
    g_autofree char *old_config = g_strdup(g_getenv("XDG_CONFIG_HOME"));
    g_autofree char *old_visual = g_strdup(g_getenv("VISUAL"));
    g_autofree char *old_editor = g_strdup(g_getenv("EDITOR"));
    GtkWindow *window = GTK_WINDOW(g_object_ref_sink(gtk_window_new()));
    GtkNotebook *group = create_tab_group(window);
    gtk_window_set_child(window, GTK_WIDGET(group));
    ImageSession *terminal = test_append_session(window, group);
    g_assert_cmpint(g_mkdir_with_parents(config_dir, 0700), ==, 0);
    g_assert_true(g_file_set_contents(config_path, config, -1, NULL));
    g_assert_true(fnote_write(path, "/tmp", line, NULL));
    g_setenv("XDG_CONFIG_HOME", root, TRUE);
    g_unsetenv("VISUAL");
    g_unsetenv("EDITOR");
    g_assert_true(setup_instance_socket(root));
    test_shell_request(terminal, "fnote -e sample\nexit\n");
    gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (window_tab_count(window) < 2 && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_assert_cmpuint(window_tab_count(window), ==, 2);
    GtkNotebook *active = active_notebook(window);
    GtkWidget *page = gtk_notebook_get_nth_page(active, gtk_notebook_get_current_page(active));
    Note *note = ((ImageSession *)g_object_get_data(G_OBJECT(page), "nieves-session"))->note;
    while (note->editor_loading && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_assert_false(note->editor_loading);
    g_assert_true(note->editor_preview);
    g_assert_false(gtk_text_view_get_editable(GTK_TEXT_VIEW(note->view)));
    gtk_window_destroy(window);
    g_object_unref(window);
    close_instance_socket();
    if (old_config) g_setenv("XDG_CONFIG_HOME", old_config, TRUE); else g_unsetenv("XDG_CONFIG_HOME");
    if (old_visual) g_setenv("VISUAL", old_visual, TRUE); else g_unsetenv("VISUAL");
    if (old_editor) g_setenv("EDITOR", old_editor, TRUE); else g_unsetenv("EDITOR");
    g_remove(path); g_rmdir(notes); g_rmdir(base);
    g_remove(config_path); g_rmdir(config_dir); g_rmdir(root);
}

static void test_editor_close_during_load(void)
{
    g_autofree char *root = g_dir_make_tmp("nieves-editor-close-XXXXXX", NULL);
    g_autofree char *path = g_build_filename(root, "file.txt", NULL);
    g_autofree char *uri = g_filename_to_uri(path, NULL, NULL);
    g_autofree char *request = g_strdup_printf("file=%s line=1", uri);
    g_autofree char *text = g_malloc(512 * 1024);
    GtkWindow *window = GTK_WINDOW(g_object_ref_sink(gtk_window_new()));
    GtkNotebook *group = create_tab_group(window);
    gtk_window_set_child(window, GTK_WIDGET(group));
    ImageSession *caller = test_append_session(window, group);
    for (gsize index = 0; index < 512 * 1024; index++) text[index] = index % 80 == 79 ? '\n' : 'x';
    g_assert_true(g_file_set_contents(path, text, 512 * 1024, NULL));
    g_assert_true(open_requested_editor(caller, request, getuid()));
    gint64 deadline = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
    while (window_tab_count(window) < 2 && g_get_monotonic_time() < deadline) {
        g_main_context_iteration(NULL, FALSE);
        poll(NULL, 0, 1);
    }
    g_assert_cmpuint(window_tab_count(window), ==, 2);
    GtkNotebook *active = active_notebook(window);
    GtkWidget *page = gtk_notebook_get_nth_page(active, gtk_notebook_get_current_page(active));
    gpointer weak = page;
    g_object_add_weak_pointer(G_OBJECT(page), &weak);
    gtk_window_destroy(window);
    g_object_unref(window);
    while (weak && g_get_monotonic_time() < deadline) {
        g_main_context_iteration(NULL, FALSE);
        poll(NULL, 0, 1);
    }
    g_assert_null(weak);
    g_remove(path); g_rmdir(root);
}

static void test_editor_gui_fallback(void)
{
    g_autofree char *root = g_dir_make_tmp("nieves-gui-fallback-XXXXXX", NULL);
    g_autofree char *config_dir = g_build_filename(root, "nieves-terminal", NULL);
    g_autofree char *config_path = g_build_filename(config_dir, "nieves.conf", NULL);
    g_autofree char *path = g_build_filename(root, "file with space.txt", NULL);
    g_autofree char *uri = g_filename_to_uri(path, NULL, NULL);
    g_autofree char *request = g_strdup_printf("file=%s line=2", uri);
    g_autofree char *line = g_strnfill(200000, 'x');
    g_autofree char *script = g_build_filename(root, "editor.sh", NULL);
    g_autofree char *marker = g_build_filename(root, "result", NULL);
    g_autofree char *quoted_script = g_shell_quote(script);
    g_autofree char *quoted_marker = g_shell_quote(marker);
    g_autofree char *config = g_strdup_printf("nex_edit=external\neditor_command=/bin/sh %s {file} {line} %s\n", quoted_script, quoted_marker);
    g_autofree char *old_config = g_strdup(g_getenv("XDG_CONFIG_HOME"));
    g_autofree char *old_visual = g_strdup(g_getenv("VISUAL"));
    g_autofree char *old_editor = g_strdup(g_getenv("EDITOR"));
    GtkWindow *window = GTK_WINDOW(g_object_ref_sink(gtk_window_new()));
    GtkNotebook *group = create_tab_group(window);
    gtk_window_set_child(window, GTK_WIDGET(group));
    ImageSession *caller = test_append_session(window, group);
    g_assert_cmpint(g_mkdir_with_parents(config_dir, 0700), ==, 0);
    g_setenv("XDG_CONFIG_HOME", root, TRUE);
    g_unsetenv("VISUAL");
    g_unsetenv("EDITOR");
    g_assert_true(g_file_set_contents(path, line, -1, NULL));
    g_assert_true(open_requested_editor(caller, request, getuid()));
    gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (window_tab_count(window) < 2 && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_assert_cmpuint(window_tab_count(window), ==, 2);
    GtkNotebook *active = active_notebook(window);
    GtkWidget *page = gtk_notebook_get_nth_page(active, gtk_notebook_get_current_page(active));
    Note *note = ((ImageSession *)g_object_get_data(G_OBJECT(page), "nieves-session"))->note;
    while (note->editor_loading && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_assert_true(note->editor_preview);
    g_assert_false(note->editor_loading);
    g_assert_true(g_file_set_contents(script, "printf '%s\\n%s\\n' \"$1\" \"$2\" > \"$3\"\n", -1, NULL));
    g_assert_true(g_file_set_contents(config_path, config, -1, NULL));
    g_assert_true(g_file_set_contents(path, "safe\n", -1, NULL));
    g_assert_true(open_requested_editor(caller, request, getuid()));
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (!g_file_test(marker, G_FILE_TEST_EXISTS) && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_autofree char *output = NULL;
    g_assert_true(g_file_get_contents(marker, &output, NULL, NULL));
    g_autofree char *expected = g_strdup_printf("%s\n2\n", path);
    g_assert_cmpstr(output, ==, expected);
    gtk_window_destroy(window);
    g_object_unref(window);
    if (old_config) g_setenv("XDG_CONFIG_HOME", old_config, TRUE); else g_unsetenv("XDG_CONFIG_HOME");
    if (old_visual) g_setenv("VISUAL", old_visual, TRUE); else g_unsetenv("VISUAL");
    if (old_editor) g_setenv("EDITOR", old_editor, TRUE); else g_unsetenv("EDITOR");
    g_remove(marker); g_remove(script); g_remove(path); g_remove(config_path); g_rmdir(config_dir); g_rmdir(root);
}

typedef struct {
    gint64 previous, maximum;
} EditorLatency;

static gboolean test_editor_latency_tick(gpointer data)
{
    EditorLatency *latency = data;
    gint64 now = g_get_monotonic_time();
    latency->maximum = MAX(latency->maximum, now - latency->previous);
    latency->previous = now;
    return G_SOURCE_CONTINUE;
}

static void test_fm_editor_latency(gconstpointer data)
{
    guint scenario = GPOINTER_TO_UINT(data);
    gsize length = scenario == 1 ? 128 * 1024 : scenario == 3 ? 512 * 1024 : EDITOR_HARD_MAX_BYTES;
    g_autofree char *root = g_dir_make_tmp("nieves-fm-latency-XXXXXX", NULL);
    g_autofree char *path = g_build_filename(root, scenario == 3 ? "file.c" : "file.txt", NULL);
    g_autofree char *uri = g_filename_to_uri(path, NULL, NULL);
    g_autofree char *request = g_strdup_printf("file=%s line=1", uri);
    g_autofree char *contents = g_malloc(length);
    g_autofree char *old_config = g_strdup(g_getenv("XDG_CONFIG_HOME"));
    GtkWindow *window = GTK_WINDOW(g_object_ref_sink(gtk_window_new()));
    GtkWindow *other = GTK_WINDOW(g_object_ref_sink(gtk_window_new()));
    GtkNotebook *group = create_tab_group(window);
    gtk_window_set_child(window, GTK_WIDGET(group));
    ImageSession *caller = test_append_session(window, group);
    for (gsize index = 0; index < length; index++) {
        gsize width = scenario == 2 ? 5001 : scenario == 3 ? 1001 : 80;
        contents[index] = scenario == 1 || index % width == width - 1 ? '\n' : 'x';
    }
    g_assert_true(g_file_set_contents(path, contents, length, NULL));
    g_setenv("XDG_CONFIG_HOME", root, TRUE);
    gtk_window_present(window);
    gtk_window_present(other);
    test_layout_frame();
    EditorLatency latency = {.previous = g_get_monotonic_time()};
    guint timer = g_timeout_add(10, test_editor_latency_tick, &latency);
    g_assert_true(open_requested_editor(caller, request, getuid()));
    gint64 deadline = g_get_monotonic_time() + 15 * G_USEC_PER_SEC;
    Note *note = NULL;
    while (g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE));
        if (window_tab_count(window) == 2) {
            GtkNotebook *active = active_notebook(window);
            GtkWidget *page = gtk_notebook_get_nth_page(active, gtk_notebook_get_current_page(active));
            note = ((ImageSession *)g_object_get_data(G_OBJECT(page), "nieves-session"))->note;
            if (!note->editor_loading) break;
        }
        poll(NULL, 0, 1);
    }
    g_assert_nonnull(note);
    g_assert_false(note->editor_loading);
    if (scenario == 3) g_assert_true(gtk_source_buffer_get_highlight_syntax(GTK_SOURCE_BUFFER(note->buffer)));
    test_layout_frame();
    g_source_remove(timer);
    g_test_message("maximum GTK loop interval: %.1f ms", latency.maximum / 1000.0);
    g_assert_cmpint(latency.maximum, <, 100000);
    g_assert_true(gtk_widget_get_visible(GTK_WIDGET(other)));
    g_assert_cmpint(gtk_text_buffer_get_char_count(note->buffer), ==, length);
    gtk_window_destroy(other);
    gtk_window_destroy(window);
    g_object_unref(other);
    g_object_unref(window);
    if (old_config) g_setenv("XDG_CONFIG_HOME", old_config, TRUE);
    else g_unsetenv("XDG_CONFIG_HOME");
    g_remove(path); g_rmdir(root);
}

static void test_fm_external_editor_from_terminal(gconstpointer data)
{
    g_autofree char *root = g_dir_make_tmp("nieves-fm-live-XXXXXX", NULL);
    g_autofree char *state_dir = g_build_filename(root, "state", "nieves-terminal", NULL);
    g_autofree char *state_home = g_path_get_dirname(state_dir);
    g_autofree char *decision = g_build_filename(state_dir, "nex-font-prompt", NULL);
    g_autofree char *folder = g_build_filename(root, "project", NULL);
    g_autofree char *path = g_build_filename(folder, "example.c", NULL);
    g_autofree char *runtime = g_build_filename(root, "runtime", NULL);
    g_autofree char *socket_dir = g_build_filename(runtime, "nieves", NULL);
    g_autofree char *config_dir = g_build_filename(root, "nieves-terminal", NULL);
    g_autofree char *config_path = g_build_filename(config_dir, "nieves.conf", NULL);
    g_autofree char *script = g_build_filename(root, "editor.sh", NULL);
    g_autofree char *marker = g_build_filename(root, "result", NULL);
    g_autofree char *cwd = g_get_current_dir();
    g_autofree char *program = g_build_filename(cwd, "modules", "fm", "fm", NULL);
    gsize length = GPOINTER_TO_UINT(data);
    g_autofree char *long_line = length ? g_strnfill(length, 'x') : NULL;
    char *command[] = {program, folder, NULL};
    char **environment = g_get_environ();
    GtkWindow *window = GTK_WINDOW(g_object_ref_sink(gtk_window_new()));
    GtkNotebook *left = create_tab_group(window);
    ImageSession *terminal = g_new0(ImageSession, 1);
    PreferencesState preferences = {0};
    gint64 deadline;
    g_assert_cmpint(g_mkdir(folder, 0700), ==, 0);
    g_assert_cmpint(g_mkdir(runtime, 0700), ==, 0);
    g_assert_cmpint(g_mkdir_with_parents(state_dir, 0700), ==, 0);
    g_assert_true(g_file_set_contents(decision, "declined\n", -1, NULL));
    g_assert_true(g_file_set_contents(path, long_line ? long_line : "first\nsecond\n", -1, NULL));
    if (length) {
        g_autofree char *quoted_script = g_shell_quote(script);
        g_autofree char *quoted_marker = g_shell_quote(marker);
        g_autofree char *config = g_strdup_printf("editor_command=/bin/sh %s {file} {line} %s\n", quoted_script, quoted_marker);
        g_assert_cmpint(g_mkdir(config_dir, 0700), ==, 0);
        g_assert_true(g_file_set_contents(script, "printf '%s\n%s\n' \"$1\" \"$2\" > \"$3\"\n", -1, NULL));
        g_assert_true(g_file_set_contents(config_path, config, -1, NULL));
    }
    g_assert_true(setup_instance_socket(runtime));
    theme_load(&preferences.theme, "theme.conf");
    g_object_set_data(G_OBJECT(window), "preferences-state", &preferences);
    gtk_window_set_child(window, GTK_WIDGET(left));
    terminal->window = window;
    terminal->page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    terminal->terminal = VTE_TERMINAL(g_object_ref_sink(vte_terminal_new()));
    terminal->focus_widget = GTK_WIDGET(terminal->terminal);
    gtk_box_append(GTK_BOX(terminal->page), terminal->focus_widget);
    g_object_set_data_full(G_OBJECT(terminal->page), "nieves-session", terminal, free_image_session);
    gtk_notebook_append_page(left, terminal->page, create_tab_label(terminal));
    g_assert_true(setup_image_socket(terminal));
    environment = g_environ_setenv(environment, "NIEVES_APP_SOCKET", instance_socket_path, TRUE);
    environment = g_environ_setenv(environment, "NIEVES_TAB_ID", terminal->tab_id, TRUE);
    environment = g_environ_setenv(environment, "XDG_CONFIG_HOME", root, TRUE);
    environment = g_environ_setenv(environment, "XDG_STATE_HOME", state_home, TRUE);
    environment = g_environ_setenv(environment, "NIEVES_PROFILE", "default", TRUE);
    environment = g_environ_setenv(environment, "TERM", "xterm-256color", TRUE);
    environment = g_environ_unsetenv(environment, "VISUAL");
    environment = g_environ_unsetenv(environment, "EDITOR");
    gtk_window_set_default_size(window, 1100, 800);
    gtk_window_present(window);
    vte_terminal_spawn_async(terminal->terminal, VTE_PTY_DEFAULT, folder, command, environment,
                             G_SPAWN_DEFAULT, NULL, NULL, NULL, -1, NULL,
                             on_spawn_complete, g_object_ref(terminal->page));
    g_strfreev(environment);
    g_assert_true(test_terminal_text_matches(terminal->terminal, "example.c", TRUE, 10));
    vte_terminal_feed_child(terminal->terminal, "je", 2);
    if (length) {
        deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
        while (!g_file_test(marker, G_FILE_TEST_EXISTS) && g_get_monotonic_time() < deadline) {
            while (g_main_context_iteration(NULL, FALSE));
            poll(NULL, 0, 10);
        }
        g_autofree char *output = NULL;
        g_autofree char *expected = g_strdup_printf("%s\n1\n", path);
        g_assert_true(g_file_get_contents(marker, &output, NULL, NULL));
        g_assert_cmpstr(output, ==, expected);
    } else {
        g_assert_true(test_terminal_text_matches(terminal->terminal, "Vista previa: configura", TRUE, 5));
        g_assert_true(test_terminal_text_matches(terminal->terminal, "second", TRUE, 5));
    }
    g_assert_cmpuint(window_tab_count(window), ==, 1);
    g_assert_cmpint(kill(terminal->child_pid, 0), ==, 0);
    test_layout_frame();
    vte_terminal_feed_child(terminal->terminal, "/example\r", -1);
    g_assert_true(test_terminal_text_matches(terminal->terminal, "filtro: example", TRUE, 5));
    g_assert_cmpint(kill(terminal->child_pid, 0), ==, 0);
    gtk_window_destroy(window);
    g_object_unref(window);
    close_instance_socket();
    if (length) { g_remove(marker); g_remove(script); g_remove(config_path); g_rmdir(config_dir); }
    g_remove(decision); g_rmdir(state_dir); g_rmdir(state_home);
    g_remove(path); g_rmdir(folder); g_rmdir(socket_dir); g_rmdir(runtime); g_rmdir(root);
}

static void test_fm_picture(void)
{
    ImageSession session = {0};
    session.terminal = VTE_TERMINAL(g_object_ref_sink(vte_terminal_new()));
    session.layer = GTK_FIXED(g_object_ref_sink(gtk_fixed_new()));
    FILE *pixels = tmpfile();
    g_assert_nonnull(pixels);
    const guint8 red[] = {255, 0, 0, 255};
    g_assert_cmpuint(fwrite(red, 1, sizeof(red), pixels), ==, sizeof(red));
    fflush(pixels);
    g_assert_true(fm_show_picture(&session, "30 2 3 2 1 1", fileno(pixels)));
    GdkTexture *texture = GDK_TEXTURE(gtk_picture_get_paintable(GTK_PICTURE(session.fm_picture)));
    guint32 pixel = 0;
    gdk_texture_download(texture, (guchar *)&pixel, sizeof(pixel));
    g_assert_cmphex(pixel, ==, 0xffff0000);
    g_assert_false(fm_show_picture(&session, "30 2 3 2 100 100", fileno(pixels)));
    fm_clear_picture(&session);
    g_assert_null(gtk_widget_get_first_child(GTK_WIDGET(session.layer)));
    fclose(pixels); g_object_unref(session.layer); g_object_unref(session.terminal);
}

static void test_fm_image_preview_from_terminal(void)
{
    g_autofree char *root = g_dir_make_tmp("nieves-fm-images-XXXXXX", NULL);
    g_autofree char *state_dir = g_build_filename(root, "nieves-terminal", NULL);
    g_autofree char *decision = g_build_filename(state_dir, "nex-font-prompt", NULL);
    g_autofree char *folder = g_build_filename(root, "WhatsApp Unknown 2026-10-18 at 10.10.19", NULL);
    g_autofree char *runtime = g_build_filename(root, "runtime", NULL);
    g_autofree char *socket_dir = g_build_filename(runtime, "nieves", NULL);
    g_autofree char *jpeg = g_build_filename(folder, "WhatsApp Image 2026-10-18 at 10.09.19 (1).jpeg", NULL);
    g_autofree char *png = g_build_filename(folder, "imagen_con espacios - 10. x.png", NULL);
    g_autofree char *cwd = g_get_current_dir();
    g_autofree char *program = g_build_filename(cwd, "modules", "fm", "fm", NULL);
    char *command[] = {program, folder, NULL};
    char **environment = g_get_environ();
    GtkWindow *window = GTK_WINDOW(g_object_ref_sink(gtk_window_new()));
    GtkNotebook *group = create_tab_group(window);
    ImageSession *session = g_new0(ImageSession, 1);
    GtkWidget *overlay = gtk_overlay_new();
    g_autoptr(GdkPixbuf) source = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 576, 1280);
    const char *fixture = g_getenv("NIEVES_TEST_FM_IMAGE");
    gdk_pixbuf_fill(source, 0xd02020ff);
    g_assert_cmpint(g_mkdir(folder, 0700), ==, 0);
    g_assert_cmpint(g_mkdir(runtime, 0700), ==, 0);
    g_assert_cmpint(g_mkdir(state_dir, 0700), ==, 0);
    g_assert_true(g_file_set_contents(decision, "declined\n", -1, NULL));
    if (fixture && *fixture) {
        g_autofree char *bytes = NULL;
        gsize length = 0;
        g_assert_true(g_file_get_contents(fixture, &bytes, &length, NULL));
        g_assert_true(g_file_set_contents(jpeg, bytes, length, NULL));
    } else g_assert_true(gdk_pixbuf_save(source, jpeg, "jpeg", NULL, NULL));
    g_assert_true(gdk_pixbuf_save(source, png, "png", NULL, NULL));
    gtk_window_set_child(window, GTK_WIDGET(group));
    session->window = window;
    session->notebook = group;
    session->page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    session->layer = GTK_FIXED(gtk_fixed_new());
    session->terminal = VTE_TERMINAL(g_object_ref_sink(vte_terminal_new()));
    session->focus_widget = GTK_WIDGET(session->terminal);
    gtk_widget_set_size_request(GTK_WIDGET(session->terminal), 1100, 700);
    gtk_overlay_set_child(GTK_OVERLAY(overlay), GTK_WIDGET(session->terminal));
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), GTK_WIDGET(session->layer));
    gtk_box_append(GTK_BOX(session->page), overlay);
    g_object_set_data_full(G_OBJECT(session->page), "nieves-session", session, free_image_session);
    gtk_notebook_append_page(group, session->page, create_tab_label(session));
    g_assert_true(setup_instance_socket(runtime));
    g_assert_true(setup_image_socket(session));
    environment = g_environ_setenv(environment, "NIEVES_APP_SOCKET", instance_socket_path, TRUE);
    environment = g_environ_setenv(environment, "NIEVES_TAB_ID", session->tab_id, TRUE);
    environment = g_environ_setenv(environment, "XDG_STATE_HOME", root, TRUE);
    environment = g_environ_setenv(environment, "TERM", "xterm-256color", TRUE);
    gtk_window_set_default_size(window, 1100, 750);
    gtk_window_present(window);
    vte_terminal_spawn_async(session->terminal, VTE_PTY_DEFAULT, folder, command, environment,
                             G_SPAWN_DEFAULT, NULL, NULL, NULL, -1, NULL,
                             on_spawn_complete, g_object_ref(session->page));
    g_strfreev(environment);
    g_assert_true(test_terminal_text_matches(session->terminal, "imagen_con espacios", TRUE, 10));
    vte_terminal_feed_child(session->terminal, "j", 1);
    gint64 deadline = g_get_monotonic_time() + 8 * G_USEC_PER_SEC;
    while (g_get_monotonic_time() < deadline &&
           (!session->fm_picture || !gtk_widget_get_mapped(session->fm_picture))) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_assert_nonnull(session->fm_picture);
    g_assert_true(gtk_widget_get_mapped(session->fm_picture));
    g_assert_cmpint(gtk_widget_get_width(session->fm_picture), >, 0);
    g_assert_cmpint(gtk_widget_get_height(session->fm_picture), >, 0);
    test_layout_frame();
    if (!fixture || !*fixture) {
        int width = gtk_widget_get_width(overlay), height = gtk_widget_get_height(overlay);
        g_autoptr(GdkPaintable) view = gtk_widget_paintable_new(overlay);
        GtkSnapshot *snapshot = gtk_snapshot_new();
        gdk_paintable_snapshot(view, GDK_SNAPSHOT(snapshot), width, height);
        g_autoptr(GskRenderNode) node = gtk_snapshot_free_to_node(snapshot);
        g_assert_nonnull(node);
        g_autoptr(GdkTexture) rendered = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(window)), node, NULL);
        gsize stride = (gsize)gdk_texture_get_width(rendered) * 4;
        g_autofree guchar *pixels = g_malloc(stride * gdk_texture_get_height(rendered));
        gdk_texture_download(rendered, pixels, stride);
        guint red_pixels = 0;
        for (gsize offset = 0; offset < stride * gdk_texture_get_height(rendered); offset += 4)
            if (pixels[offset + 2] > 150 && pixels[offset + 1] < 100 && pixels[offset] < 100) red_pixels++;
        g_assert_cmpuint(red_pixels, >, 1000);
    }
    GdkPaintable *first = g_object_ref(gtk_picture_get_paintable(GTK_PICTURE(session->fm_picture)));
    g_assert_nonnull(first);
    vte_terminal_feed_child(session->terminal, "j", 1);
    deadline = g_get_monotonic_time() + 8 * G_USEC_PER_SEC;
    while (g_get_monotonic_time() < deadline && (!session->fm_picture ||
           gtk_picture_get_paintable(GTK_PICTURE(session->fm_picture)) == first)) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_assert_nonnull(session->fm_picture);
    g_assert_nonnull(gtk_picture_get_paintable(GTK_PICTURE(session->fm_picture)));
    g_assert_true(gtk_picture_get_paintable(GTK_PICTURE(session->fm_picture)) != first);
    deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
    while (!gtk_widget_get_mapped(session->fm_picture) && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_assert_true(gtk_widget_get_mapped(session->fm_picture));
    g_assert_cmpint(gtk_widget_get_width(session->fm_picture), >, 0);
    g_assert_cmpint(gtk_widget_get_height(session->fm_picture), >, 0);
    g_object_unref(first);
    gtk_window_destroy(window);
    g_object_unref(window);
    close_instance_socket();
    g_remove(decision); g_rmdir(state_dir);
    g_remove(jpeg); g_remove(png); g_rmdir(folder); g_rmdir(socket_dir); g_rmdir(runtime); g_rmdir(root);
}

static void test_iav_shared_frames(void)
{
    ImageSession session = {0};
    session.terminal = VTE_TERMINAL(g_object_ref_sink(vte_terminal_new()));
    session.layer = GTK_FIXED(g_object_ref_sink(gtk_fixed_new()));
    int descriptor = memfd_create("test-iav", MFD_CLOEXEC | MFD_ALLOW_SEALING);
    const guint8 red[] = {255, 0, 0, 255};
    g_assert_cmpint(descriptor, >=, 0);
    g_assert_cmpint(ftruncate(descriptor, 12), ==, 0);
    g_assert_cmpint(pwrite(descriptor, red, sizeof(red), 4), ==, sizeof(red));
    g_assert_false(iav_attach_image(&session, descriptor, 1, 1, getpid(), 0, 0));
    g_assert_false(iav_attach_preview(&session, descriptor, 1, 1, 2, 2, 3, 3, getpid()));
    g_assert_cmpint(fcntl(descriptor, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_SEAL), ==, 0);
    g_assert_true(iav_attach_image(&session, descriptor, 1, 1, getpid(), 0, 0));
    g_assert_false(iav_update_image(&session, 3, getpid()));
    g_assert_false(iav_update_image(&session, 1, getpid() + 1));
    g_assert_true(iav_update_image(&session, 1, getpid()));
    GdkTexture *texture = GDK_TEXTURE(gtk_picture_get_paintable(GTK_PICTURE(session.iav_image->picture)));
    guint32 pixel = 0;
    gdk_texture_download(texture, (guchar *)&pixel, sizeof(pixel));
    g_assert_cmphex(pixel, ==, 0xffff0000);
    clear_terminal_images(&session);
    g_assert_false(iav_attach_preview(&session, descriptor, 1, 1, 4096, 2, 3, 3, getpid()));
    g_assert_true(iav_attach_preview(&session, descriptor, 1, 1, 2, 2, 3, 3, getpid()));
    g_assert_true(iav_update_image(&session, 1, getpid()));
    texture = GDK_TEXTURE(gtk_picture_get_paintable(GTK_PICTURE(session.fm_picture)));
    gdk_texture_download(texture, (guchar *)&pixel, sizeof(pixel));
    g_assert_cmphex(pixel, ==, 0xffff0000);
    fm_clear_picture(&session);
    g_assert_cmpint(session.iav_fd_plus_one, ==, 0);
    close(descriptor);
    g_object_unref(session.layer);
    g_object_unref(session.terminal);
}

static void test_iav_terminal_isolation(void)
{
    g_autofree char *root = g_dir_make_tmp("nieves-iav-live-XXXXXX", NULL);
    g_autofree char *socket_dir = g_build_filename(root, "nieves", NULL);
    g_autofree char *cwd = g_get_current_dir();
    g_autofree char *module = g_build_filename(cwd, "modules", "iav", NULL);
    g_autofree char *escaped = g_strescape(module, NULL);
    g_autofree char *code = g_strdup_printf(
        "import sys,time;sys.path.insert(0,\"%s\");from transport import NativeVideo;"
        "video=NativeVideo(1,1);video.frame(bytes([255,0,0,255]));time.sleep(30)", escaped);
    char *command[] = {"/usr/bin/python3", "-B", "-c", code, NULL};
    char **environment = g_get_environ();
    GtkWindow *window = GTK_WINDOW(g_object_ref_sink(gtk_window_new()));
    GtkNotebook *group = create_tab_group(window);
    ImageSession *session = g_new0(ImageSession, 1);
    gtk_window_set_child(window, GTK_WIDGET(group));
    session->window = window;
    session->notebook = group;
    session->page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    session->layer = GTK_FIXED(gtk_fixed_new());
    session->terminal = VTE_TERMINAL(g_object_ref_sink(vte_terminal_new()));
    session->focus_widget = GTK_WIDGET(session->terminal);
    gtk_widget_set_hexpand(GTK_WIDGET(session->layer), TRUE);
    gtk_widget_set_vexpand(GTK_WIDGET(session->layer), TRUE);
    gtk_widget_set_size_request(GTK_WIDGET(session->terminal), 600, 400);
    gtk_fixed_put(session->layer, GTK_WIDGET(session->terminal), 0, 0);
    gtk_box_append(GTK_BOX(session->page), GTK_WIDGET(session->layer));
    g_object_set_data_full(G_OBJECT(session->page), "nieves-session", session, free_image_session);
    gtk_notebook_append_page(group, session->page, create_tab_label(session));
    g_signal_connect(session->terminal, "window-title-changed", G_CALLBACK(on_terminal_title_changed), session);
    g_assert_true(setup_instance_socket(root));
    g_assert_true(setup_image_socket(session));
    environment = g_environ_setenv(environment, "NIEVES_APP_SOCKET", instance_socket_path, TRUE);
    environment = g_environ_setenv(environment, "NIEVES_TAB_ID", session->tab_id, TRUE);
    gtk_window_set_default_size(window, 800, 600);
    gtk_window_present(window);
    vte_terminal_spawn_async(session->terminal, VTE_PTY_DEFAULT, cwd, command, environment,
                             G_SPAWN_DEFAULT, NULL, NULL, NULL, -1, NULL,
                             on_spawn_complete, g_object_ref(session->page));
    g_strfreev(environment);
    gint64 deadline = g_get_monotonic_time() + 8 * G_USEC_PER_SEC;
    while (g_get_monotonic_time() < deadline &&
           (!session->iav_image || !gtk_picture_get_paintable(GTK_PICTURE(session->iav_image->picture)))) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_assert_nonnull(session->iav_image);
    GdkTexture *texture = GDK_TEXTURE(gtk_picture_get_paintable(GTK_PICTURE(session->iav_image->picture)));
    g_assert_nonnull(texture);
    guint32 pixel = 0;
    gdk_texture_download(texture, (guchar *)&pixel, sizeof(pixel));
    g_assert_cmphex(pixel, ==, 0xffff0000);
    g_assert_cmpint(kill(session->child_pid, SIGKILL), ==, 0);
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (session->iav_fd_plus_one && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_assert_cmpint(session->iav_fd_plus_one, ==, 0);
    g_assert_cmpuint(g_list_length(session->images), ==, 1);
    TerminalImage *image = session->images->data;
    g_assert_nonnull(gtk_picture_get_paintable(GTK_PICTURE(image->picture)));
    gtk_window_destroy(window);
    g_object_unref(window);
    close_instance_socket();
    g_rmdir(socket_dir);
    g_rmdir(root);
}

static void test_nex_iav_playback(void)
{
    g_autofree char *root = g_dir_make_tmp("nieves-nex-iav-XXXXXX", NULL);
    g_autofree char *state_dir = g_build_filename(root, "nieves-terminal", NULL);
    g_autofree char *decision = g_build_filename(state_dir, "nex-font-prompt", NULL);
    g_autofree char *folder = g_build_filename(root, "project", NULL);
    g_autofree char *runtime = g_build_filename(root, "runtime", NULL);
    g_autofree char *socket_dir = g_build_filename(runtime, "nieves", NULL);
    g_autofree char *video = g_build_filename(folder, "video.webm", NULL);
    g_autofree char *location = g_strdup_printf("location=%s", video);
    g_autofree char *cwd = g_get_current_dir();
    g_autofree char *program = g_build_filename(cwd, "modules", "fm", "fm", NULL);
    char *pipeline[] = {"gst-launch-1.0", "-q", "videotestsrc", "pattern=ball", "num-buffers=120", "!",
                        "video/x-raw,width=160,height=120,framerate=10/1", "!", "vp8enc", "!",
                        "webmmux", "!", "filesink", location, NULL};
    char *command[] = {program, folder, NULL};
    char **environment = g_get_environ();
    GtkWindow *window = GTK_WINDOW(g_object_ref_sink(gtk_window_new()));
    GtkNotebook *group = create_tab_group(window);
    ImageSession *session = g_new0(ImageSession, 1);
    int status;
    g_assert_cmpint(g_mkdir(folder, 0700), ==, 0);
    g_assert_cmpint(g_mkdir(runtime, 0700), ==, 0);
    g_assert_cmpint(g_mkdir(state_dir, 0700), ==, 0);
    g_assert_true(g_file_set_contents(decision, "declined\n", -1, NULL));
    g_assert_true(g_spawn_sync(NULL, pipeline, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, &status, NULL));
    g_assert_true(g_spawn_check_wait_status(status, NULL));
    gtk_window_set_child(window, GTK_WIDGET(group));
    session->window = window;
    session->notebook = group;
    session->page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    session->layer = GTK_FIXED(gtk_fixed_new());
    session->terminal = VTE_TERMINAL(g_object_ref_sink(vte_terminal_new()));
    session->focus_widget = GTK_WIDGET(session->terminal);
    gtk_widget_set_size_request(GTK_WIDGET(session->terminal), 1100, 700);
    gtk_fixed_put(session->layer, GTK_WIDGET(session->terminal), 0, 0);
    gtk_box_append(GTK_BOX(session->page), GTK_WIDGET(session->layer));
    g_object_set_data_full(G_OBJECT(session->page), "nieves-session", session, free_image_session);
    gtk_notebook_append_page(group, session->page, create_tab_label(session));
    g_assert_true(setup_instance_socket(runtime));
    g_assert_true(setup_image_socket(session));
    environment = g_environ_setenv(environment, "NIEVES_APP_SOCKET", instance_socket_path, TRUE);
    environment = g_environ_setenv(environment, "NIEVES_TAB_ID", session->tab_id, TRUE);
    environment = g_environ_setenv(environment, "XDG_STATE_HOME", root, TRUE);
    environment = g_environ_setenv(environment, "TERM", "xterm-256color", TRUE);
    environment = g_environ_setenv(environment, "NIEVES_IAV_TEST_SINK", "fakesink", TRUE);
    gtk_window_set_default_size(window, 1100, 750);
    gtk_window_present(window);
    vte_terminal_spawn_async(session->terminal, VTE_PTY_DEFAULT, folder, command, environment,
                             G_SPAWN_DEFAULT, NULL, NULL, NULL, -1, NULL,
                             on_spawn_complete, g_object_ref(session->page));
    g_strfreev(environment);
    g_assert_true(test_terminal_text_matches(session->terminal, "video.webm", TRUE, 10));
    vte_terminal_feed_child(session->terminal, "j", 1);
    g_assert_true(test_terminal_text_matches(session->terminal, "espacio para reproducir", TRUE, 10));
    g_assert_cmpint(session->iav_fd_plus_one, ==, 0);
    vte_terminal_feed_child(session->terminal, "\t ", 2);
    gint64 deadline = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
    while (g_get_monotonic_time() < deadline &&
           (!session->iav_preview || !session->fm_picture ||
            !gtk_picture_get_paintable(GTK_PICTURE(session->fm_picture)))) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_assert_true(session->iav_preview);
    g_assert_nonnull(session->fm_picture);
    g_assert_nonnull(gtk_picture_get_paintable(GTK_PICTURE(session->fm_picture)));
    g_assert_true(test_terminal_text_matches(session->terminal, "vol ¹⁰⁰ %", TRUE, 5));
    g_assert_true(test_terminal_text_matches(session->terminal, "❚❚", TRUE, 5));
    GtkWidget *other_page = gtk_label_new("Otra pestaña");
    gtk_notebook_append_page(group, other_page, gtk_label_new("Otra"));
    gtk_notebook_set_current_page(group, 1);
    deadline = g_get_monotonic_time() + 300 * 1000;
    while (g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    GdkPaintable *hidden_frame = g_object_ref(gtk_picture_get_paintable(GTK_PICTURE(session->fm_picture)));
    deadline = g_get_monotonic_time() + 400 * 1000;
    while (g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_assert_true(hidden_frame == gtk_picture_get_paintable(GTK_PICTURE(session->fm_picture)));
    gtk_notebook_set_current_page(group, 0);
    deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
    while (hidden_frame == gtk_picture_get_paintable(GTK_PICTURE(session->fm_picture)) &&
           g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_assert_true(hidden_frame != gtk_picture_get_paintable(GTK_PICTURE(session->fm_picture)));
    g_object_unref(hidden_frame);
    vte_terminal_feed_child(session->terminal, " ", 1);
    g_assert_true(test_terminal_text_matches(session->terminal, "❚❚", FALSE, 5));
    vte_terminal_feed_child(session->terminal, "\033OC", 3);
    g_assert_true(test_terminal_text_matches(session->terminal, "⁰:⁰⁵", TRUE, 5));
    vte_terminal_feed_child(session->terminal, "\033", 1);
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (session->iav_fd_plus_one && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE));
        poll(NULL, 0, 10);
    }
    g_assert_cmpint(session->iav_fd_plus_one, ==, 0);
    gtk_window_destroy(window);
    g_object_unref(window);
    close_instance_socket();
    g_remove(video); g_remove(decision); g_rmdir(state_dir); g_rmdir(folder); g_rmdir(socket_dir); g_rmdir(runtime); g_rmdir(root);
}

static void test_nex_font_integrity(void)
{
    g_autofree char *folder = g_dir_make_tmp("nex-font-test-XXXXXX", NULL);
    g_autofree char *font = g_build_filename(folder, "font.ttf", NULL);
    g_assert_true(g_file_set_contents(font, "test", 4, NULL));
    g_assert_true(font_file_matches(font, "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08"));
    g_assert_false(font_file_matches(font, "0000000000000000000000000000000000000000000000000000000000000000"));
    g_remove(font);
    g_rmdir(folder);
}

static void test_nex_awesome_font(void)
{
    FcConfig *original = FcConfigReference(FcConfigGetCurrent());
    FcConfig *isolated = FcConfigCreate();
    g_assert_true(FcConfigAppFontAddFile(isolated, (const FcChar8 *)"/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"));
    g_assert_true(FcConfigSetCurrent(isolated));
    if (!load_nex_awesome_font(NULL)) {
        FcConfigSetCurrent(original); FcConfigDestroy(original); FcConfigDestroy(isolated);
        g_test_skip("la fuente opcional verificada no está disponible");
        return;
    }
    g_autoptr(PangoFontMap) map = pango_cairo_font_map_new();
    PangoContext *context = pango_font_map_create_context(map);
    g_autoptr(PangoLayout) layout = pango_layout_new(context);
    g_object_unref(context);
    PangoFontDescription *base = pango_font_description_from_string("DejaVu Sans Mono 14");
    pango_layout_set_font_description(layout, base);
    pango_layout_set_text(layout, "M", -1);
    int cell;
    pango_layout_get_pixel_size(layout, &cell, NULL);
    pango_layout_set_text(layout, "\357\201\273", -1);
    g_assert_cmpint(pango_layout_get_unknown_glyphs_count(layout), ==, 0);
    PangoLayoutIter *iter = pango_layout_get_iter(layout);
    PangoFontDescription *used = pango_font_describe(pango_layout_iter_get_run_readonly(iter)->item->analysis.font);
    g_assert_cmpstr(pango_font_description_get_family(used), ==, "Font Awesome 6 Free");
    PangoRectangle ink;
    pango_layout_get_pixel_extents(layout, &ink, NULL);
    g_assert_cmpint(ink.width, >, 0);
    g_assert_cmpint(ink.width, <=, cell);
    g_autoptr(GKeyFile) rules = g_key_file_new();
    g_assert_true(g_key_file_load_from_file(rules, "share/nieves-terminal/fm/icons.ini", G_KEY_FILE_NONE, NULL));
    gsize key_count = 0;
    g_auto(GStrv) keys = g_key_file_get_keys(rules, "awesome", &key_count, NULL);
    for (gsize index = 0; index < key_count; index++) {
        g_autofree char *glyph = g_key_file_get_string(rules, "awesome", keys[index], NULL);
        pango_layout_set_text(layout, glyph, -1);
        g_assert_cmpint(pango_layout_get_unknown_glyphs_count(layout), ==, 0);
        pango_layout_get_pixel_extents(layout, &ink, NULL);
        g_test_message("%s: %d / %d", keys[index], ink.width, cell);
        g_assert_cmpint(ink.width, >, 0);
        g_assert_cmpint(ink.width, <=, cell);
    }
    pango_font_description_free(used); pango_layout_iter_free(iter); pango_font_description_free(base);
    FcConfigSetCurrent(original); FcConfigDestroy(original); FcConfigDestroy(isolated);
}

static void test_nex_awesome_live(void)
{
    g_autofree char *font = g_build_filename(g_get_user_data_dir(), "nieves-terminal", "fonts",
                                             "FontAwesome-Free-Solid-6.5.1.ttf", NULL);
    g_autofree char *license = g_build_filename(g_get_user_data_dir(), "nieves-terminal", "fonts",
                                                "FontAwesome-Free-6.5.1-LICENSE.txt", NULL);
    if (!font_file_matches(font, "f1ce0da12a01f7ec15ae69c4ed54999ea875bd236e62fef58ac4ddbcb39b367a") ||
        !font_file_matches(license, "0aa8f86525273b2efa4f40f4272a188e187704252170e979dc06879adf68d43c")) {
        g_test_skip("la fuente opcional verificada no está disponible");
        return;
    }
    g_autofree char *root = g_dir_make_tmp("nex-live-font-XXXXXX", NULL);
    g_autofree char *folder = g_build_filename(root, "project", NULL);
    g_autofree char *runtime = g_build_filename(root, "runtime", NULL);
    g_autofree char *socket_dir = g_build_filename(runtime, "nieves", NULL);
    g_autofree char *cwd = g_get_current_dir();
    g_autofree char *program = g_build_filename(cwd, "modules", "fm", "fm", NULL);
    g_autofree char *file = g_build_filename(folder, "example.txt", NULL);
    char *command[] = {program, folder, NULL};
    char **environment = g_get_environ();
    GtkWindow *window = GTK_WINDOW(g_object_ref_sink(gtk_window_new()));
    GtkNotebook *group = create_tab_group(window);
    ImageSession *session = g_new0(ImageSession, 1);
    g_assert_cmpint(g_mkdir(folder, 0700), ==, 0);
    g_assert_cmpint(g_mkdir(runtime, 0700), ==, 0);
    g_assert_true(g_file_set_contents(file, "test", 4, NULL));
    gtk_window_set_child(window, GTK_WIDGET(group));
    session->window = window;
    session->notebook = group;
    session->page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    session->layer = GTK_FIXED(gtk_fixed_new());
    session->terminal = VTE_TERMINAL(g_object_ref_sink(vte_terminal_new()));
    session->focus_widget = GTK_WIDGET(session->terminal);
    gtk_widget_set_size_request(GTK_WIDGET(session->terminal), 900, 600);
    gtk_fixed_put(session->layer, GTK_WIDGET(session->terminal), 0, 0);
    gtk_box_append(GTK_BOX(session->page), GTK_WIDGET(session->layer));
    g_object_set_data_full(G_OBJECT(session->page), "nieves-session", session, free_image_session);
    gtk_notebook_append_page(group, session->page, create_tab_label(session));
    g_assert_true(setup_instance_socket(runtime));
    g_assert_true(setup_image_socket(session));
    environment = g_environ_setenv(environment, "NIEVES_APP_SOCKET", instance_socket_path, TRUE);
    environment = g_environ_setenv(environment, "NIEVES_TAB_ID", session->tab_id, TRUE);
    environment = g_environ_setenv(environment, "XDG_CONFIG_HOME", root, TRUE);
    environment = g_environ_setenv(environment, "XDG_STATE_HOME", root, TRUE);
    environment = g_environ_setenv(environment, "TERM", "xterm-256color", TRUE);
    environment = g_environ_unsetenv(environment, "NIEVES_NERD_ICONS");
    environment = g_environ_unsetenv(environment, "NIEVES_AWESOME_ICONS");
    gtk_window_present(window);
    vte_terminal_spawn_async(session->terminal, VTE_PTY_DEFAULT, folder, command, environment,
                             G_SPAWN_DEFAULT, NULL, NULL, NULL, -1, NULL,
                             on_spawn_complete, g_object_ref(session->page));
    g_strfreev(environment);
    g_assert_true(test_terminal_text_matches(session->terminal, "example.txt", TRUE, 10));
    g_assert_true(test_terminal_text_matches(session->terminal, "\357\201\274", TRUE, 5));
    PangoContext *context = gtk_widget_get_pango_context(GTK_WIDGET(session->terminal));
    g_autoptr(PangoLayout) layout = pango_layout_new(context);
    g_autoptr(PangoFontDescription) base = pango_font_description_from_string("DejaVu Sans Mono 14");
    pango_layout_set_font_description(layout, base);
    pango_layout_set_text(layout, "\357\201\273", -1);
    g_assert_cmpint(pango_layout_get_unknown_glyphs_count(layout), ==, 0);
    PangoLayoutIter *iter = pango_layout_get_iter(layout);
    PangoFontDescription *used = pango_font_describe(pango_layout_iter_get_run_readonly(iter)->item->analysis.font);
    g_assert_cmpstr(pango_font_description_get_family(used), ==, "Font Awesome 6 Free");
    pango_font_description_free(used); pango_layout_iter_free(iter);
    vte_terminal_feed_child(session->terminal, "Q", 1);
    gtk_window_destroy(window);
    g_object_unref(window);
    close_instance_socket();
    g_remove(file); g_rmdir(folder); g_rmdir(socket_dir); g_rmdir(runtime); g_rmdir(root);
}

static void test_nex_font_fallback(void)
{
    FcConfig *original = FcConfigReference(FcConfigGetCurrent());
    FcConfig *isolated = FcConfigCreate();
    g_assert_true(FcConfigAppFontAddFile(isolated, (const FcChar8 *)"/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"));
    g_assert_true(FcConfigSetCurrent(isolated));
    if (!load_nex_symbols()) {
        FcConfigSetCurrent(original); FcConfigDestroy(original); FcConfigDestroy(isolated);
        g_test_skip("la fuente opcional no está disponible");
        return;
    }
    g_autoptr(PangoFontMap) map = pango_cairo_font_map_new();
    PangoContext *context = pango_font_map_create_context(map);
    g_autoptr(PangoLayout) layout = pango_layout_new(context);
    g_object_unref(context);
    PangoFontDescription *base = pango_font_description_from_string("DejaVu Sans Mono 14");
    pango_layout_set_font_description(layout, base);
    pango_layout_set_text(layout, "M", -1);
    int cell;
    pango_layout_get_pixel_size(layout, &cell, NULL);
    pango_layout_set_text(layout, "\357\201\273", -1);
    g_assert_cmpint(pango_layout_get_unknown_glyphs_count(layout), ==, 0);
    PangoLayoutIter *iter = pango_layout_get_iter(layout);
    PangoFontDescription *used = pango_font_describe(pango_layout_iter_get_run_readonly(iter)->item->analysis.font);
    g_assert_cmpstr(pango_font_description_get_family(used), ==, "Symbols Nerd Font Mono");
    PangoRectangle ink;
    pango_layout_get_pixel_extents(layout, &ink, NULL);
    g_assert_cmpint(ink.width, >, 0);
    g_assert_cmpint(ink.width, <=, cell);
    pango_font_description_free(used); pango_layout_iter_free(iter); pango_font_description_free(base);
    FcConfigSetCurrent(original); FcConfigDestroy(original); FcConfigDestroy(isolated);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_setenv("GTK_IM_MODULE", "simple", TRUE);
    if (!gtk_init_check()) return 77;
    g_test_add_func("/fnote/gui/target-name", test_note_target_name);
    g_test_add_func("/fm/gui/editor", test_fm_editor);
    g_test_add_func("/fm/gui/source-stream-loader", test_source_stream_loader);
    g_test_add_func("/fm/gui/editor-hard-limits", test_fm_editor_hard_limits);
    g_test_add_func("/fnote/gui/capture-hard-limits", test_note_capture_hard_limits);
    g_test_add_func("/fnote/gui/async-file", test_note_async_file);
    g_test_add_func("/req/gui/async-file", test_rest_async_file);
    g_test_add_func("/fnote/gui/readonly-preview", test_note_readonly_preview);
    g_test_add_func("/fnote/gui/paste-limits", test_note_paste_limits);
    g_test_add_func("/fnote/gui/cli-preview", test_note_cli_preview);
    g_test_add_func("/fm/gui/editor-close-during-load", test_editor_close_during_load);
    g_test_add_func("/fm/gui/editor-fallback", test_editor_gui_fallback);
    g_test_add_data_func("/fm/gui/editor-latency", GINT_TO_POINTER(0), test_fm_editor_latency);
    g_test_add_data_func("/fm/gui/editor-many-lines", GINT_TO_POINTER(1), test_fm_editor_latency);
    g_test_add_data_func("/fm/gui/editor-max-lines", GINT_TO_POINTER(2), test_fm_editor_latency);
    g_test_add_data_func("/fm/gui/editor-highlight-latency", GINT_TO_POINTER(3), test_fm_editor_latency);
    g_test_add_data_func("/fm/gui/preview-from-terminal", GINT_TO_POINTER(0), test_fm_external_editor_from_terminal);
    g_test_add_data_func("/fm/gui/external-editor-long-line", GUINT_TO_POINTER(5000), test_fm_external_editor_from_terminal);
    g_test_add_func("/fm/gui/picture", test_fm_picture);
    g_test_add_func("/fm/gui/image-preview-from-terminal", test_fm_image_preview_from_terminal);
    g_test_add_func("/iav/gui/shared-frames", test_iav_shared_frames);
    g_test_add_func("/iav/gui/terminal-isolation", test_iav_terminal_isolation);
    g_test_add_func("/iav/gui/nex-playback", test_nex_iav_playback);
    g_test_add_func("/fm/gui/font-integrity", test_nex_font_integrity);
    g_test_add_func("/fm/gui/font-awesome", test_nex_awesome_font);
    g_test_add_func("/fm/gui/font-awesome-live", test_nex_awesome_live);
    g_test_add_func("/fm/gui/font-fallback", test_nex_font_fallback);
    g_test_add_func("/fnote/gui/editor", test_note_editor);
    g_test_add_func("/req/gui/editor", test_rest_editor);
    g_test_add_func("/tabs/gui/mon-pid-formats", test_mon_pid_formats);
    g_test_add_func("/tabs/gui/move-between-windows", test_move_between_windows);
    g_test_add_func("/tabs/gui/session-ids", test_terminal_session_ids);
    g_test_add_func("/tabs/gui/instance-socket", test_instance_socket);
    g_test_add_func("/tabs/gui/instance-client-errors", test_instance_client_errors);
    g_test_add_func("/tabs/gui/instance-peer-allowed", test_instance_peer_allowed);
    g_test_add_func("/tabs/gui/create-window", test_create_window_for_tab);
    g_test_add_func("/tabs/gui/split-drop-between-windows", test_split_drop_between_windows);
    g_test_add_func("/req/gui/response-between-windows", test_rest_response_between_windows);
    return g_test_run();
}