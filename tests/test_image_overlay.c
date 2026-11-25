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
    if (!gdk_pixbuf_save(pixbuf, path, "png", NULL, NULL) || !setup_image_socket()) goto done;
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
        clear_terminal_images();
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
    if (test->stage == 4) ready = test->exited;
    if (test->stage == 5)
        ready = pango_font_description_get_size(vte_terminal_get_font(test->terminal)) == 17 * PANGO_SCALE;
    if (test->stage == 6 || test->stage == 8) {
#if VTE_CHECK_VERSION(0, 76, 0)
        char *text = vte_terminal_get_text_format(test->terminal, VTE_FORMAT_TEXT);
#else
        char *text = vte_terminal_get_text(test->terminal, NULL, NULL, NULL);
#endif
        ready = text != NULL && strstr(text, test->stage == 6 ? "TUI_TEST" : "Tasks:") != NULL &&
                terminal_images != NULL && !gtk_widget_get_visible(GTK_WIDGET(image_layer));
        g_free(text);
    }
    if (test->stage == 7)
        ready = terminal_images != NULL && gtk_widget_get_visible(GTK_WIDGET(image_layer)) && column > 0;
    if (test->stage == 9 && terminal_images != NULL) {
        TerminalImage *latest = g_list_last(terminal_images)->data;
        ready = latest->row >= test->target_row && row > latest->row && column > 0;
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
    timeout = g_timeout_add(5000, stop_loop, test->loop);
    g_main_loop_run(test->loop);
    success = g_main_context_find_source_by_id(NULL, check) == NULL && !test->failed;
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
    if (g_mkdir_with_parents(profile_directory, 0700) != 0 ||
        !g_file_set_contents(profile_path, "normal_text_font_size=17\nwindow_opacity=45\n", -1, NULL)) goto done;
    g_setenv("XDG_CONFIG_HOME", config_home, TRUE);
    g_unsetenv("NIEVES_PROFILE");
    if (!setup_image_socket()) goto done;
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
    set_image_visibility_for_process((long)getpid(), TRUE);
    set_image_visibility_for_process(G_MAXINT, TRUE);
    if (!recover_image_visibility(NULL) || gtk_widget_get_visible(GTK_WIDGET(image_layer))) goto done;
    set_image_visibility_for_process((long)getpid(), FALSE);
    set_image_visibility_for_process(G_MAXINT, TRUE);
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
    if (image_layer != NULL) clear_terminal_images();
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
    if (test_opacity_config() != 0) return 1;
    if (test_clear_and_image_ordering() != 0) return 1;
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

        if (sender < 0 || !setup_image_socket()) return 1;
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