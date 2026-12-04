#define main nieves_application_main
#include "../src/gui.c"
#undef main
#include "../src/preferences.c"

#include <glib/gstdio.h>
#include <cairo-pdf.h>
#include <signal.h>
#include <sys/resource.h>
#if defined(__GLIBC__)
#include <malloc.h>
#endif
#if defined(GDK_WINDOWING_X11)
#include <gdk/x11/gdkx.h>
#include <X11/Xatom.h>
#include <X11/keysym.h>
#include <dlfcn.h>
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

static ssize_t test_instance_request(ImageSession *current, const void *request, size_t length,
                                     int passed_fd, void *response, size_t capacity)
{
    int pair[2];
    char *prefix = g_strconcat(current->tab_id, "\n", NULL);
    struct iovec parts[] = {{prefix, strlen(prefix)}, {(void *)request, length}};
    union { struct cmsghdr alignment; char bytes[CMSG_SPACE(sizeof(int))]; } control = {0};
    struct msghdr message = {0};
    ssize_t received = -1;
    if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair) != 0) { g_free(prefix); return -1; }
    message.msg_iov = parts; message.msg_iovlen = G_N_ELEMENTS(parts);
    if (passed_fd >= 0) {
        struct cmsghdr *header;
        message.msg_control = control.bytes; message.msg_controllen = sizeof(control.bytes);
        header = CMSG_FIRSTHDR(&message);
        header->cmsg_level = SOL_SOCKET; header->cmsg_type = SCM_RIGHTS; header->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(header), &passed_fd, sizeof(passed_fd));
    }
    if (sendmsg(pair[0], &message, 0) == (ssize_t)(strlen(prefix) + length) &&
        !receive_instance_request(pair[1], G_IO_IN, NULL)) {
        if (response != NULL) received = recv(pair[0], response, capacity, MSG_DONTWAIT);
        else received = 0;
    }
    close(pair[0]); close(pair[1]);
    g_free(prefix);
    return received;
}

#if defined(GDK_WINDOWING_X11)
static void drag_dispatch(void)
{
    gint64 deadline = g_get_monotonic_time() + 30000;
    while (g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
}

static int test_real_split_drag_check(GtkWindow *window, ImageSession *session, ImageSession *destination,
                                      SplitDropZone zone, gboolean expect_rejection)
{
    void *library = dlopen("libXtst.so.6", RTLD_NOW | RTLD_LOCAL), *symbol;
    int (*motion)(Display *, int, int, int, unsigned long) = NULL;
    int (*button)(Display *, unsigned int, Bool, unsigned long) = NULL;
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(window));
    GdkSurface *source_surface = gtk_native_get_surface(GTK_NATIVE(session->window));
    GtkWidget *label = gtk_notebook_get_tab_label(session->notebook, session->page);
    GtkWidget *overlay = gtk_widget_get_parent(GTK_WIDGET(destination->layer));
    graphene_rect_t label_bounds, overlay_bounds;
    Display *display;
    Window ignored;
    int origin_x, origin_y, source_x, source_y, start_x, start_y, end_x, end_y;
    guint expected_slots = layout_slots(window, destination->notebook) &
        (zone == DROP_LEFT ? 5u : zone == DROP_RIGHT ? 10u : zone == DROP_UP ? 3u : 12u);
    int result = 0;
    if (library == NULL) {
        g_printerr("SKIP: XTest no está disponible para probar el arrastre\n");
        return -1;
    }
    if (!GDK_IS_X11_SURFACE(surface) || !GDK_IS_X11_SURFACE(source_surface)) goto done;
    symbol = dlsym(library, "XTestFakeMotionEvent");
    memcpy(&motion, &symbol, sizeof(motion));
    symbol = dlsym(library, "XTestFakeButtonEvent");
    memcpy(&button, &symbol, sizeof(button));
    if (motion == NULL || button == NULL || label == NULL || overlay == NULL ||
        !gtk_widget_compute_bounds(label, GTK_WIDGET(session->window), &label_bounds) ||
        !gtk_widget_compute_bounds(overlay, GTK_WIDGET(window), &overlay_bounds)) goto done;
    display = gdk_x11_display_get_xdisplay(gtk_widget_get_display(GTK_WIDGET(window)));
    if (!XTranslateCoordinates(display, gdk_x11_surface_get_xid(surface), DefaultRootWindow(display),
                               0, 0, &origin_x, &origin_y, &ignored) ||
        !XTranslateCoordinates(display, gdk_x11_surface_get_xid(source_surface), DefaultRootWindow(display),
                               0, 0, &source_x, &source_y, &ignored)) goto done;
    start_x = source_x + (int)(label_bounds.origin.x + MIN(label_bounds.size.width / 3, 20));
    start_y = source_y + (int)(label_bounds.origin.y + label_bounds.size.height / 2);
    end_x = origin_x + (int)(overlay_bounds.origin.x + overlay_bounds.size.width *
                             (zone == DROP_LEFT ? 0.1 : zone == DROP_RIGHT ? 0.9 : 0.5));
    end_y = origin_y + (int)(overlay_bounds.origin.y + overlay_bounds.size.height *
                             (zone == DROP_UP ? 0.1 : zone == DROP_DOWN ? 0.9 : 0.5));
    motion(display, -1, start_x, start_y, CurrentTime);
    XFlush(display);
    drag_dispatch();
    button(display, 1, True, CurrentTime);
    XFlush(display);
    drag_dispatch();
    for (int step = 1; step <= 20; step++) {
        motion(display, -1, start_x + (end_x - start_x) * step / 20,
               start_y + (end_y - start_y) * step / 20, CurrentTime);
        XFlush(display);
        drag_dispatch();
    }
    button(display, 1, False, CurrentTime);
    XFlush(display);
    for (int step = 0; step < 20; step++) {
        drag_dispatch();
        if (zone == DROP_CENTER ? session->notebook == destination->notebook : window_notebook(window, TRUE) != NULL) break;
    }
    result = zone == DROP_CENTER ? session->notebook == destination->notebook && window_notebook(window, TRUE) == NULL :
             window_notebook(window, TRUE) != NULL && layout_slots(window, session->notebook) == expected_slots;
done:
    if (library != NULL) dlclose(library);
    if (!result && !expect_rejection) g_printerr("Falló el arrastre real de pestaña\n");
    return result;
}

static int test_real_split_drag(GtkWindow *window, ImageSession *session, ImageSession *destination, SplitDropZone zone)
{
    return test_real_split_drag_check(window, session, destination, zone, FALSE);
}

static gboolean test_real_drag_designs(GtkWindow *window, ImageSession *first, ImageSession *second, const char *directory)
{
    static const struct { int source, target; SplitDropZone zone; } steps[8][3] = {
        {{-1, -1, DROP_CENTER}},
        {{0, 0, DROP_RIGHT}, {-1, -1, DROP_CENTER}},
        {{0, 0, DROP_DOWN}, {-1, -1, DROP_CENTER}},
        {{0, 0, DROP_RIGHT}, {0, 0, DROP_DOWN}, {-1, -1, DROP_CENTER}},
        {{0, 0, DROP_RIGHT}, {0, 1, DROP_DOWN}, {-1, -1, DROP_CENTER}},
        {{0, 0, DROP_DOWN}, {0, 0, DROP_RIGHT}, {-1, -1, DROP_CENTER}},
        {{0, 0, DROP_DOWN}, {0, 2, DROP_RIGHT}, {-1, -1, DROP_CENTER}},
        {{0, 0, DROP_RIGHT}, {0, 0, DROP_DOWN}, {0, 1, DROP_DOWN}}
    };
    static const guint masks[8][4] = {
        {15, 0, 0, 0}, {5, 10, 0, 0}, {3, 12, 0, 0}, {1, 10, 4, 0},
        {5, 2, 8, 0}, {1, 2, 12, 0}, {3, 4, 8, 0}, {1, 2, 4, 8}
    };
    GtkWidget *extra[2];
    GPid original_pid = second->child_pid;
    gboolean result = TRUE;
    add_terminal_tab_in_group(window, first->notebook, directory);
    extra[0] = gtk_notebook_get_nth_page(first->notebook, 2);
    add_terminal_tab_in_group(window, first->notebook, directory);
    extra[1] = gtk_notebook_get_nth_page(first->notebook, 3);
    for (int design = 0; design < 8 && result; design++) {
        GtkNotebook *groups[4];
        guint count;
        if (!layout_apply(window, 0)) { result = FALSE; break; }
        drag_dispatch();
        for (int step = 0; step < 3 && steps[design][step].source >= 0; step++) {
            GtkNotebook *source_group = layout_group_at(window_content(window), 1u << steps[design][step].source);
            GtkNotebook *target_group = layout_group_at(window_content(window), 1u << steps[design][step].target);
            GtkWidget *source_page = gtk_notebook_get_nth_page(source_group, gtk_notebook_get_n_pages(source_group) - 1);
            ImageSession *source = g_object_get_data(G_OBJECT(source_page), "nieves-session");
            ImageSession *destination;
            if (source_group == target_group) {
                gtk_notebook_set_current_page(source_group, gtk_notebook_page_num(source_group, source_page));
                destination = source;
            } else {
                GtkWidget *target_page = gtk_notebook_get_nth_page(target_group, gtk_notebook_get_current_page(target_group));
                destination = g_object_get_data(G_OBJECT(target_page), "nieves-session");
            }
            drag_dispatch();
            if (test_real_split_drag(window, source, destination, steps[design][step].zone) != 1) { result = FALSE; break; }
        }
        count = window_groups(window, groups);
        for (guint index = 0; index < count; index++)
            if (layout_slots(window, groups[index]) != masks[design][index]) result = FALSE;
        if ((count < 4 && masks[design][count] != 0) || window_tab_count(window) != 4 ||
            second->child_pid != original_pid || !session_has_active_process(second)) result = FALSE;
    }
    if (!layout_apply(window, 0)) result = FALSE;
    close_tab_page(window, extra[0]);
    close_tab_page(window, extra[1]);
    gtk_notebook_reorder_child(first->notebook, first->page, 0);
    gtk_notebook_reorder_child(first->notebook, second->page, 1);
    gtk_notebook_set_current_page(first->notebook, 1);
    drag_dispatch();
    if (!result) g_printerr("Falló la creación de los ocho diseños por arrastre\n");
    return result;
}
#endif

static int send_wallpaper_test(ImageSession *current, int sender, const char *request)
{
    int acknowledged = -1;
    (void)sender;
    if (test_instance_request(current, request, strlen(request), -1, &acknowledged, sizeof(acknowledged)) != sizeof(acknowledged)) return -1;
    return acknowledged;
}

static gboolean wallpaper_pixels_visible(ImageSession *current)
{
    GtkWidget *window = gtk_window_new(), *overlay = gtk_overlay_new();
    GtkWidget *notebook = gtk_notebook_new();
    PreferencesState *state = g_object_get_data(G_OBJECT(current->terminal), "preferences-state");
    GMainLoop *loop = g_main_loop_new(NULL, FALSE);
    GdkPaintable *paintable;
    GtkSnapshot *snapshot;
    GskRenderNode *node;
    GdkTexture *texture = NULL;
    gboolean visible = FALSE;
    gboolean opaque_text = FALSE;
    gtk_window_set_default_size(GTK_WINDOW(window), 480, 240);
    gtk_widget_add_css_class(GTK_WIDGET(current->wallpaper), "nieves-window-background");
    gtk_picture_set_can_shrink(current->wallpaper, TRUE);
    gtk_overlay_set_child(GTK_OVERLAY(overlay), GTK_WIDGET(current->wallpaper));
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), GTK_WIDGET(current->terminal), NULL);
    gtk_notebook_set_show_tabs(GTK_NOTEBOOK(notebook), FALSE);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), notebook);
    gtk_overlay_set_measure_overlay(GTK_OVERLAY(overlay), notebook, TRUE);
    gtk_window_set_child(GTK_WINDOW(window), overlay);
    window_apply_background_css(GTK_WINDOW(window), &state->theme);
    vte_terminal_feed(current->terminal, "\033[?25l\033[38;2;0;255;0mMMMMMMMM", -1);
    gtk_window_present(GTK_WINDOW(window));
    g_timeout_add(200, stop_loop, loop);
    g_main_loop_run(loop);
    paintable = gtk_widget_paintable_new(overlay);
    snapshot = gtk_snapshot_new();
    gdk_paintable_snapshot(paintable, GDK_SNAPSHOT(snapshot), gtk_widget_get_width(overlay), gtk_widget_get_height(overlay));
    node = gtk_snapshot_free_to_node(snapshot);
    if (node != NULL) {
        texture = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(window)), node, NULL);
        if (texture != NULL) {
            int width = gdk_texture_get_width(texture), height = gdk_texture_get_height(texture);
            gsize stride = (gsize)width * 4;
            guchar *pixels = g_malloc(stride * height);
            const guchar *pixel;
            guint red, green, blue;
            GdkRGBA base;
            double opacity = state->theme.wallpaper_opacity / 100.0;
            gdk_texture_download(texture, pixels, stride);
            pixel = pixels + (height / 2) * stride + (width / 2) * 4;
#if G_BYTE_ORDER == G_LITTLE_ENDIAN
            red = pixel[2]; green = pixel[1]; blue = pixel[0];
#else
            red = pixel[1]; green = pixel[2]; blue = pixel[3];
#endif
            if (!gdk_rgba_parse(&base, state->theme.terminal_background)) gdk_rgba_parse(&base, "#101010");
            visible = abs((int)red - (int)(255 * (opacity + base.red * (1 - opacity)))) <= 5 &&
                      abs((int)green - (int)(255 * base.green * (1 - opacity))) <= 5 &&
                      abs((int)blue - (int)(255 * base.blue * (1 - opacity))) <= 5;
            for (gsize index = 0; index < (gsize)width * height; index++) {
                const guchar *sample = pixels + index * 4;
#if G_BYTE_ORDER == G_LITTLE_ENDIAN
                if (sample[1] > 245 && sample[2] < 10 && sample[0] < 10) opaque_text = TRUE;
#else
                if (sample[2] > 245 && sample[1] < 10 && sample[3] < 10) opaque_text = TRUE;
#endif
            }
            if (!visible) g_printerr("Píxel del fondo: %u,%u,%u (%dx%d)\n", red, green, blue, width, height);
            g_free(pixels);
        }
        gsk_render_node_unref(node);
    }
    else g_printerr("No se pudo capturar el fondo: %dx%d\n", gtk_widget_get_width(overlay), gtk_widget_get_height(overlay));
    g_clear_object(&texture);
    g_object_unref(paintable);
    gtk_window_destroy(GTK_WINDOW(window));
    g_main_loop_unref(loop);
    return visible && opaque_text;
}

typedef struct {
    GMainLoop *loop;
    gboolean completed;
    gboolean success;
    char *output;
} WallpaperCommandTest;

static void wallpaper_command_finished(GObject *source, GAsyncResult *result, gpointer data)
{
    WallpaperCommandTest *test = data;
    GError *error = NULL;
    test->success = g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), result, &test->output, NULL, &error) &&
                    g_subprocess_get_successful(G_SUBPROCESS(source));
    g_clear_error(&error);
    test->completed = TRUE;
    g_main_loop_quit(test->loop);
}

static gboolean shell_command_test(ImageSession *current, const char *prefix, const char *command, const char *expected, gboolean successful)
{
    GSubprocessLauncher *launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDIN_PIPE |
        G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE);
    GSubprocess *process;
    WallpaperCommandTest test = {0};
    char *input = g_strdup_printf("%s %s\n", prefix, command);
    guint timeout;
    gboolean passed;
    if (current != NULL) {
        g_subprocess_launcher_setenv(launcher, "NIEVES_IMAGE_SOCKET", instance_socket_path, TRUE);
        g_subprocess_launcher_setenv(launcher, "NIEVES_APP_SOCKET", instance_socket_path, TRUE);
        g_subprocess_launcher_setenv(launcher, "NIEVES_TAB_ID", current->tab_id, TRUE);
    } else {
        g_subprocess_launcher_unsetenv(launcher, "NIEVES_IMAGE_SOCKET");
        g_subprocess_launcher_unsetenv(launcher, "NIEVES_APP_SOCKET");
        g_subprocess_launcher_unsetenv(launcher, "NIEVES_TAB_ID");
    }
    g_subprocess_launcher_setenv(launcher, "HOME", "/nonexistent-nieves-test-home", TRUE);
    g_subprocess_launcher_unsetenv(launcher, "NIEVES_PROFILE");
    process = g_subprocess_launcher_spawn(launcher, NULL, "./build/nieves-shell", NULL);
    g_object_unref(launcher);
    if (process == NULL) { g_free(input); return FALSE; }
    test.loop = g_main_loop_new(NULL, FALSE);
    g_subprocess_communicate_utf8_async(process, input, NULL, wallpaper_command_finished, &test);
    timeout = g_timeout_add(5000, stop_loop, test.loop);
    g_main_loop_run(test.loop);
    if (!test.completed) {
        g_subprocess_force_exit(process);
        g_main_loop_run(test.loop);
    } else g_source_remove(timeout);
    g_main_loop_unref(test.loop);
    g_object_unref(process);
    g_free(input);
    passed = test.completed && test.success == successful && (expected == NULL ||
             (test.output != NULL && strstr(test.output, expected) != NULL));
    g_free(test.output);
    return passed;
}

static gboolean wallpaper_shell_command(ImageSession *current, const char *command, const char *expected, gboolean successful)
{
    return shell_command_test(current, "wallpaper", command, expected, successful);
}

static gboolean wallpaper_window_test(const Theme *theme)
{
    GtkWidget *window = gtk_window_new(), *notebook = gtk_notebook_new();
    GtkWidget *terminal_page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *note_page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    Note note = {0};
    ImageSession terminal = {0}, editor = {.note = &note};
    Theme missing = *theme;
    gboolean passed;
    g_object_ref_sink(window);
    terminal.terminal = VTE_TERMINAL(g_object_ref_sink(vte_terminal_new()));
    terminal.wallpaper = GTK_PICTURE(g_object_ref_sink(gtk_picture_new()));
    editor.terminal = VTE_TERMINAL(g_object_ref_sink(vte_terminal_new()));
    editor.wallpaper = GTK_PICTURE(g_object_ref_sink(gtk_picture_new()));
    g_object_set_data(G_OBJECT(terminal_page), "nieves-session", &terminal);
    g_object_set_data(G_OBJECT(note_page), "nieves-session", &editor);
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), terminal_page, NULL);
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), note_page, NULL);
    gtk_window_set_child(GTK_WINDOW(window), notebook);
    wallpaper_apply_window(GTK_WINDOW(window), theme);
    passed = gtk_picture_get_paintable(terminal.wallpaper) != NULL && gtk_picture_get_paintable(editor.wallpaper) == NULL;
    g_strlcpy(missing.wallpaper_path, "/no-such-nieves-image", sizeof(missing.wallpaper_path));
    wallpaper_apply_window(GTK_WINDOW(window), &missing);
    passed = passed && gtk_picture_get_paintable(terminal.wallpaper) == NULL;
    gtk_window_destroy(GTK_WINDOW(window));
    g_object_unref(window);
    g_object_unref(terminal.terminal); g_object_unref(terminal.wallpaper);
    g_object_unref(editor.terminal); g_object_unref(editor.wallpaper);
    return passed;
}

static gboolean wallpaper_transparency_test(const Theme *base)
{
    static const guint8 gif[] = {
        'G','I','F','8','9','a', 1,0,1,0,0x80,0,0, 0,0,0, 255,0,0,
        0x21,0xf9,4,0,5,0,0,0, 0x2c,0,0,0,0,1,0,1,0,0, 2,2,0x44,1,0, 0x3b
    };
    GtkWidget *window = gtk_window_new(), *overlay = gtk_overlay_new();
    GtkWidget *picture = gtk_picture_new(), *terminal = vte_terminal_new();
    ImageSession session = {.wallpaper = GTK_PICTURE(picture), .terminal = VTE_TERMINAL(terminal)};
    Theme theme = *base;
    GMainLoop *loop = g_main_loop_new(NULL, FALSE);
    char *path = NULL;
    int descriptor = g_file_open_tmp("nieves-transparency-XXXXXX.gif", &path, NULL);
    gboolean passed = descriptor >= 0;
    if (descriptor >= 0) close(descriptor);
    if (passed) passed = g_file_set_contents(path, (const char *)gif, sizeof(gif), NULL);
    theme.window_opacity = 50;
    theme.tab_opacity = -1;
    g_strlcpy(theme.terminal_background, "#000000", sizeof(theme.terminal_background));
    gtk_widget_add_css_class(picture, "nieves-window-background");
    gtk_overlay_set_child(GTK_OVERLAY(overlay), picture);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), terminal);
    gtk_window_set_child(GTK_WINDOW(window), overlay);
    g_object_set_data(G_OBJECT(window), "nieves-window-wallpaper", picture);
    window_apply_background_css(GTK_WINDOW(window), &theme);
    app_apply_window_opacity(GTK_WINDOW(window), &theme);
    gtk_window_set_default_size(GTK_WINDOW(window), 480, 240);
    gtk_window_present(GTK_WINDOW(window));
    if (passed) passed = wallpaper_apply_static(&session, path, &theme) &&
                         wallpaper_apply_static(&session, "", &theme);
    vte_terminal_feed(VTE_TERMINAL(terminal), "\033[?25l\033[38;2;0;255;0mMMMMMMMM", -1);
    g_timeout_add(200, stop_loop, loop);
    g_main_loop_run(loop);
    for (int explicit_opacity = 0; explicit_opacity <= 100 && passed; explicit_opacity += 100) {
        GdkPaintable *paintable;
        GtkSnapshot *snapshot;
        GskRenderNode *node;
        GdkTexture *texture;
        guchar *pixels;
        int width, height;
        guint alpha;
        gboolean opaque_text = FALSE;
        if (explicit_opacity == 100) {
            theme.tab_opacity = 100;
            app_apply_terminal_theme(VTE_TERMINAL(terminal), &theme);
            while (g_main_context_iteration(NULL, FALSE)) {}
        }
        paintable = gtk_widget_paintable_new(overlay);
        snapshot = gtk_snapshot_new();
        gdk_paintable_snapshot(paintable, GDK_SNAPSHOT(snapshot), gtk_widget_get_width(overlay), gtk_widget_get_height(overlay));
        node = gtk_snapshot_free_to_node(snapshot);
        texture = node != NULL ? gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(window)), node, NULL) : NULL;
        if (texture == NULL) { if (node != NULL) gsk_render_node_unref(node); g_object_unref(paintable); passed = FALSE; break; }
        width = gdk_texture_get_width(texture); height = gdk_texture_get_height(texture);
        pixels = g_malloc((gsize)width * height * 4);
        gdk_texture_download(texture, pixels, (gsize)width * 4);
#if G_BYTE_ORDER == G_LITTLE_ENDIAN
        alpha = pixels[((gsize)(height / 2) * width + width / 2) * 4 + 3];
        for (gsize index = 0; index < (gsize)width * height; index++)
            if (pixels[index * 4 + 1] > 245 && pixels[index * 4 + 3] > 245) opaque_text = TRUE;
#else
        alpha = pixels[((gsize)(height / 2) * width + width / 2) * 4];
        for (gsize index = 0; index < (gsize)width * height; index++)
            if (pixels[index * 4 + 2] > 245 && pixels[index * 4] > 245) opaque_text = TRUE;
#endif
        passed = opaque_text && (explicit_opacity == 0 ? alpha >= 120 && alpha <= 135 : alpha >= 250);
        if (!passed) g_printerr("Transparencia tras quitar GIF: alpha=%u, texto opaco=%d, tab=%d\n", alpha, opaque_text, theme.tab_opacity);
        g_free(pixels); g_object_unref(texture); gsk_render_node_unref(node); g_object_unref(paintable);
    }
    gtk_window_destroy(GTK_WINDOW(window));
    if (path != NULL) g_remove(path);
    g_free(path);
    g_main_loop_unref(loop);
    return passed;
}

static gboolean wallpaper_render_test(void)
{
    static const char *const modes[] = {"fill", "fit", "center", "tile"};
    GtkWidget *window = gtk_window_new();
    GdkPixbuf *pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 4, 4);
    GdkTexture *source;
    Theme theme = {0};
    gboolean passed = TRUE;
    theme.wallpaper_opacity = 100;
    g_object_ref_sink(window);
    gtk_widget_realize(window);
    gdk_pixbuf_fill(pixbuf, 0xff0000ff);
    source = gdk_texture_new_for_pixbuf(pixbuf);
    for (guint index = 0; index < G_N_ELEMENTS(modes) + 3; index++) {
        GtkSnapshot *snapshot = gtk_snapshot_new();
        GskRenderNode *node;
        GdkTexture *rendered;
        GdkPaintable *background;
        guchar pixels[16 * 8 * 4];
        g_strlcpy(theme.wallpaper_mode, index < G_N_ELEMENTS(modes) ? modes[index] : "fill", sizeof(theme.wallpaper_mode));
        theme.wallpaper_dim = index == G_N_ELEMENTS(modes) ? 100 : 0;
        theme.wallpaper_opacity = index == G_N_ELEMENTS(modes) + 1 ? 50 : index == G_N_ELEMENTS(modes) + 2 ? 0 : 100;
        background = wallpaper_paintable_new(GDK_PAINTABLE(source), &theme, NULL, NULL);
        gdk_paintable_snapshot(background, GDK_SNAPSHOT(snapshot), 16, 8);
        node = gtk_snapshot_free_to_node(snapshot);
        rendered = node != NULL ? gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(window)), node,
                        &GRAPHENE_RECT_INIT(0, 0, 16, 8)) : NULL;
        if (rendered == NULL) passed = FALSE;
        else {
            guint edge, center;
            gdk_texture_download(rendered, pixels, 16 * 4);
#if G_BYTE_ORDER == G_LITTLE_ENDIAN
            edge = pixels[2]; center = pixels[(4 * 16 + 8) * 4 + 2];
#else
            edge = pixels[1]; center = pixels[(4 * 16 + 8) * 4 + 1];
#endif
            if (index == G_N_ELEMENTS(modes) + 1) passed = passed && center >= 120 && center <= 135;
            else if (index == G_N_ELEMENTS(modes) + 2) passed = passed && center == 0;
            else if (index == 1 || index == 2) passed = passed && edge == 0 && center > 200;
            else if (index == G_N_ELEMENTS(modes)) passed = passed && edge == 0 && center == 0;
            else passed = passed && edge > 200 && center > 200;
            g_object_unref(rendered);
        }
        if (node != NULL) gsk_render_node_unref(node);
        g_object_unref(background);
    }
    g_object_unref(source); g_object_unref(pixbuf);
    gtk_window_destroy(GTK_WINDOW(window)); g_object_unref(window);
    return passed;
}

static gboolean editor_opacity_pixels_test(const Theme *base)
{
    gboolean passed = TRUE;
    for (int kind = 0; kind < 3 && passed; kind++) {
        Theme theme = *base;
        Note note = {0};
        ImageSession session = {.note = &note};
        GtkWidget *window = gtk_window_new(), *overlay = gtk_overlay_new(), *notebook = gtk_notebook_new();
        GtkWidget *view = kind == 0 ? gtk_text_view_new() : gtk_source_view_new();
        GtkWidget *picture = gtk_picture_new();
        GdkPixbuf *pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 4, 4);
        GdkTexture *image, *rendered = NULL;
        GdkPaintable *widget_paintable;
        GtkSnapshot *snapshot;
        GskRenderNode *node;
        GMainLoop *loop = g_main_loop_new(NULL, FALSE);
        g_object_ref_sink(window);
        gdk_pixbuf_fill(pixbuf, 0xff0000ff);
        image = gdk_texture_new_for_pixbuf(pixbuf);
        gtk_picture_set_paintable(GTK_PICTURE(picture), GDK_PAINTABLE(image));
        gtk_picture_set_can_shrink(GTK_PICTURE(picture), TRUE);
        gtk_overlay_set_child(GTK_OVERLAY(overlay), picture);
        gtk_window_set_child(GTK_WINDOW(window), overlay);
        g_object_set_data(G_OBJECT(window), "nieves-window-overlay", overlay);
        window_set_content(GTK_WINDOW(window), notebook);
        note.is_rest = kind != 0;
        note.view = kind == 2 ? gtk_source_view_new() : view;
        if (kind == 2) g_object_ref_sink(note.view);
        note.buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(note.view));
        if (kind == 2) note.response_view = view;
        g_object_set_data(G_OBJECT(view), "nieves-session", &session);
        gtk_notebook_append_page(GTK_NOTEBOOK(notebook), view, NULL);
        gtk_notebook_set_show_tabs(GTK_NOTEBOOK(notebook), FALSE);
        gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(view)), "MMMMMMMM", -1);
        g_strlcpy(theme.terminal_background, "#000000", sizeof(theme.terminal_background));
        g_strlcpy(theme.terminal_foreground, "#00ff00", sizeof(theme.terminal_foreground));
        theme.editor_opacity = 50;
        theme.font_size = 24;
        window_apply_background_css(GTK_WINDOW(window), &theme);
        rest_apply_window_theme(GTK_WINDOW(window), &theme);
        gtk_window_set_default_size(GTK_WINDOW(window), 480, 240);
        gtk_window_present(GTK_WINDOW(window));
        g_timeout_add(200, stop_loop, loop);
        g_main_loop_run(loop);
        widget_paintable = gtk_widget_paintable_new(overlay);
        snapshot = gtk_snapshot_new();
        gdk_paintable_snapshot(widget_paintable, GDK_SNAPSHOT(snapshot), gtk_widget_get_width(overlay), gtk_widget_get_height(overlay));
        node = gtk_snapshot_free_to_node(snapshot);
        if (node != NULL) rendered = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(window)), node, NULL);
        if (rendered != NULL) {
            int width = gdk_texture_get_width(rendered), height = gdk_texture_get_height(rendered);
            gsize stride = (gsize)width * 4;
            guchar *pixels = g_malloc(stride * height);
            gboolean green_text = FALSE;
            guint red;
            gdk_texture_download(rendered, pixels, stride);
#if G_BYTE_ORDER == G_LITTLE_ENDIAN
            red = pixels[(height / 2) * stride + (width / 2) * 4 + 2];
            for (gsize index = 0; index < (gsize)width * height; index++)
                if (pixels[index * 4 + 1] > 245 && pixels[index * 4 + 2] < 10 && pixels[index * 4] < 10) green_text = TRUE;
#else
            red = pixels[(height / 2) * stride + (width / 2) * 4 + 1];
            for (gsize index = 0; index < (gsize)width * height; index++)
                if (pixels[index * 4 + 2] > 245 && pixels[index * 4 + 1] < 10 && pixels[index * 4 + 3] < 10) green_text = TRUE;
#endif
            passed = red >= 115 && red <= 140 && green_text;
            if (!passed) g_printerr("Editor %d: fondo rojo=%u, texto opaco=%d\n", kind, red, green_text);
            g_free(pixels);
        } else passed = FALSE;
        g_clear_object(&rendered);
        if (node != NULL) gsk_render_node_unref(node);
        g_object_unref(widget_paintable);
        gtk_window_destroy(GTK_WINDOW(window));
        g_object_unref(window);
        if (note.css != NULL) {
            NoteCssShared *shared = g_object_get_data(G_OBJECT(note.display), "nieves-note-css");
            g_hash_table_remove(shared->rules, &note);
            note_css_rebuild(shared);
            g_object_unref(note.display);
        }
        if (kind == 2) g_object_unref(note.view);
        g_object_unref(image);
        g_object_unref(pixbuf);
        g_main_loop_unref(loop);
    }
    return passed;
}

static void wallpaper_frame_changed(GdkPaintable *paintable, gpointer data)
{
    guint *count = data;
    (void)paintable;
    (*count)++;
}

static gboolean wallpaper_battery_test(void)
{
    char *root = g_dir_make_tmp("nieves-power-XXXXXX", NULL);
    char *battery = g_build_filename(root, "BAT0", NULL);
    char *type = g_build_filename(battery, "type", NULL);
    char *status = g_build_filename(battery, "status", NULL);
    gboolean passed = g_mkdir(battery, 0700) == 0 && g_file_set_contents(type, "Battery\n", -1, NULL) &&
        g_file_set_contents(status, "Charging\n", -1, NULL) && !wallpaper_detect_battery(root) &&
        g_file_set_contents(status, "Discharging\n", -1, NULL) && wallpaper_detect_battery(root);
    g_remove(status); g_remove(type); g_rmdir(battery); g_rmdir(root);
    g_free(status); g_free(type); g_free(battery); g_free(root);
    return passed;
}

static gboolean wallpaper_animation_test(const Theme *base)
{
    static const guint8 gif[] = {
        'G','I','F','8','9','a', 1,0,1,0,0x80,0,0, 0,0,0, 255,0,0,
        0x21,0xff,11,'N','E','T','S','C','A','P','E','2','.','0',3,1,0,0,0,
        0x21,0xf9,4,0,5,0,0,0, 0x2c,0,0,0,0,1,0,1,0,0, 2,2,0x44,1,0,
        0x21,0xf9,4,0,5,0,0,0, 0x2c,0,0,0,0,1,0,1,0,0, 2,2,0x4c,1,0, 0x3b
    };
    const char *modes[] = {"always", "focus", "never"};
    ImageSession sessions[3] = {0};
    guint counts[3] = {0};
    Theme theme = *base;
    GMainLoop *loop = g_main_loop_new(NULL, FALSE);
    char *path = NULL;
    int descriptor = g_file_open_tmp("nieves-animated-XXXXXX.gif", &path, NULL);
    gboolean passed = descriptor >= 0;
    if (descriptor >= 0) close(descriptor);
    if (passed) passed = g_file_set_contents(path, (const char *)gif, sizeof(gif), NULL);
    theme.wallpaper_pause_on_battery = FALSE;
    for (guint index = 0; index < G_N_ELEMENTS(sessions) && passed; index++) {
        WallpaperPaintable *paintable;
        sessions[index].terminal = VTE_TERMINAL(g_object_ref_sink(vte_terminal_new()));
        sessions[index].wallpaper = GTK_PICTURE(g_object_ref_sink(gtk_picture_new()));
        g_strlcpy(theme.wallpaper_animate, modes[index], sizeof(theme.wallpaper_animate));
        passed = wallpaper_apply_static(&sessions[index], path, &theme);
        if (!passed) break;
        paintable = (WallpaperPaintable *)gtk_picture_get_paintable(sessions[index].wallpaper);
        passed = paintable->iterator != NULL && (index != 2 || paintable->timer == 0);
        g_signal_connect(paintable, "invalidate-contents", G_CALLBACK(wallpaper_frame_changed), &counts[index]);
    }
    if (passed) {
        g_timeout_add(260, stop_loop, loop);
        g_main_loop_run(loop);
        passed = counts[0] > 0 && counts[0] <= 7 && counts[1] == 0 && counts[2] == 0;
    }
    for (guint index = 0; index < G_N_ELEMENTS(sessions); index++) {
        g_clear_object(&sessions[index].wallpaper);
        g_clear_object(&sessions[index].terminal);
    }
    if (path != NULL) g_remove(path);
    g_free(path);
    g_main_loop_unref(loop);
    return passed;
}

static int test_wallpaper(void)
{
    ImageSession current = {0};
    PreferencesState state = {0};
    GdkPixbuf *pixbuf = NULL;
    char *path = NULL, *request = NULL, *quoted = NULL, *config = g_dir_make_tmp("nieves-wallpaper-config-XXXXXX", NULL);
    char *previous_config = g_strdup(g_getenv("XDG_CONFIG_HOME"));
    char *wallpaper_dir, *config_parent, *profiles, *profile_path, *copied = NULL;
    char *previous_profile = g_strdup(g_getenv("NIEVES_PROFILE"));
    char *previous_editor = g_strdup(g_getenv("EDITOR"));
    char *previous_visual = g_strdup(g_getenv("VISUAL"));
    Theme reloaded;
    int sender = -1, temporary = -1, result = 1;
    current.terminal = VTE_TERMINAL(g_object_ref_sink(vte_terminal_new()));
    current.wallpaper = GTK_PICTURE(g_object_ref_sink(gtk_picture_new()));
    theme_load(&state.theme, "theme.conf");
    state.theme.wallpaper_dim = 0;
    state.theme.tab_opacity = 0;
    state.theme.tabbar_opacity = 45;
    state.theme.editor_opacity = 85;
    g_object_set_data(G_OBJECT(current.terminal), "preferences-state", &state);
    if (config == NULL) goto done;
    g_setenv("XDG_CONFIG_HOME", config, TRUE);
    temporary = g_file_open_tmp("nieves-wallpaper-XXXXXX.png", &path, NULL);
    if (temporary < 0) goto done;
    close(temporary);
    temporary = -1;
    pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 4, 4);
    gdk_pixbuf_fill(pixbuf, 0xff0000ff);
    if (!gdk_pixbuf_save(pixbuf, path, "png", NULL, NULL) || !setup_image_socket(&current)) goto done;
    request = g_strconcat("WALLPAPER ", path, NULL);
    quoted = g_shell_quote(path);
    if (!wallpaper_shell_command(&current, quoted, NULL, TRUE) ||
        !wallpaper_shell_command(&current, "--mode center", NULL, TRUE) ||
        !wallpaper_shell_command(&current, "", "wallpaper_mode=center", TRUE) ||
        !wallpaper_shell_command(&current, "-a never", NULL, TRUE) ||
        !wallpaper_shell_command(&current, "-b false", NULL, TRUE) ||
        !wallpaper_shell_command(&current, "", "wallpaper_animate=never\nwallpaper_pause_on_battery=false", TRUE) ||
        !wallpaper_shell_command(&current, "-a invalid", NULL, FALSE) ||
        !wallpaper_shell_command(&current, "-b invalid", NULL, FALSE) ||
        !wallpaper_shell_command(&current, "-m fit", NULL, TRUE) ||
        !wallpaper_shell_command(&current, "-d 42", NULL, TRUE) ||
        !wallpaper_shell_command(&current, "--opacity 45", NULL, TRUE) ||
        !wallpaper_shell_command(&current, "--opacity 101", NULL, FALSE) ||
        !wallpaper_shell_command(&current, "--opacity 100", NULL, TRUE) ||
        !wallpaper_shell_command(&current, "", "wallpaper_mode=fit\nwallpaper_dim=42", TRUE) ||
        !wallpaper_shell_command(&current, "-d 101", NULL, FALSE) ||
        !wallpaper_shell_command(&current, "-d 0", NULL, TRUE) ||
        !wallpaper_shell_command(&current, "-rm", NULL, TRUE)) goto done;
    if (send_wallpaper_test(&current, sender, request) != 2 ||
        gtk_picture_get_paintable(current.wallpaper) == NULL ||
        g_object_get_data(G_OBJECT(current.terminal), "nieves-wallpaper-active") == NULL) goto done;
    copied = g_strdup(state.theme.wallpaper_path);
    if (!g_file_test(copied, G_FILE_TEST_IS_REGULAR) || !wallpaper_render_test() || !editor_opacity_pixels_test(&state.theme) || !wallpaper_window_test(&state.theme) || !wallpaper_transparency_test(&state.theme) ||
        !wallpaper_animation_test(&state.theme) || !wallpaper_battery_test()) goto done;
    if (!wallpaper_pixels_visible(&current) ||
        send_wallpaper_test(&current, sender, "WALLPAPER_OPTION opacity 50") != 2 ||
        !wallpaper_pixels_visible(&current) ||
        send_wallpaper_test(&current, sender, "WALLPAPER_OPTION opacity 100") != 2) goto done;
    if (send_wallpaper_test(&current, sender, "WALLPAPER /no-such-nieves-image") != 0 ||
        send_wallpaper_test(&current, sender, "WALLPAPER /no-such-nieves-video.mp4") != 3 ||
        gtk_picture_get_paintable(current.wallpaper) == NULL) goto done;
    app_apply_terminal_theme(current.terminal, &state.theme);
    if (g_object_get_data(G_OBJECT(current.terminal), "nieves-wallpaper-active") == NULL ||
        send_wallpaper_test(&current, sender, "WALLPAPER ") != 2 ||
        gtk_picture_get_paintable(current.wallpaper) != NULL ||
        g_object_get_data(G_OBJECT(current.terminal), "nieves-wallpaper-active") != NULL) goto done;
    if (send_wallpaper_test(&current, sender, request) != 2 ||
        !shell_command_test(&current, "profile", "-c wallpaper-test", "Perfil creado y seleccionado", TRUE) ||
        g_strcmp0(state.profile, "wallpaper-test") != 0 ||
        !shell_command_test(&current, "profile", "-c wallpaper-test", NULL, FALSE)) goto done;
    g_setenv("NIEVES_PROFILE", "wallpaper-test", TRUE);
    theme_load(&reloaded, "theme.conf");
    if (strcmp(reloaded.wallpaper_path, copied) != 0 || reloaded.wallpaper_opacity != 100 ||
        strcmp(reloaded.wallpaper_animate, "never") != 0 || reloaded.wallpaper_pause_on_battery != 0) goto done;
    if (!theme_save_profile(&state.theme, "other")) goto done;
    g_setenv("EDITOR", "/usr/bin/sed -i s/^wallpaper_opacity=.*/wallpaper_opacity=31/", TRUE);
    g_unsetenv("VISUAL");
    if (!shell_command_test(&current, "profile", "-e wallpaper-test", NULL, TRUE)) goto done;
    while (g_main_context_iteration(NULL, FALSE)) {}
    if (state.theme.wallpaper_opacity != 31 ||
        !shell_command_test(&current, "profile", "-e other", NULL, TRUE) ||
        !shell_command_test(&current, "profile", "-e missing", NULL, FALSE) ||
        !shell_command_test(&current, "profile", "-e ../outside", NULL, FALSE) ||
        !shell_command_test(&current, "profile", "-e default", NULL, FALSE)) goto done;
    while (g_main_context_iteration(NULL, FALSE)) {}
    if (g_strcmp0(state.profile, "wallpaper-test") != 0 || state.theme.wallpaper_opacity != 31) goto done;
    g_setenv("EDITOR", "/bin/false", TRUE);
    if (!shell_command_test(&current, "profile", "-e wallpaper-test", NULL, FALSE) ||
        state.theme.wallpaper_opacity != 31) goto done;
    if (send_wallpaper_test(&current, sender, request) != 1 || g_remove(path) != 0) goto done;
    if (send_wallpaper_test(&current, sender, "WALLPAPER_OPTION mode tile") != 1 ||
        send_wallpaper_test(&current, sender, "WALLPAPER_OPTION dim 42") != 1 ||
        send_wallpaper_test(&current, sender, "WALLPAPER_OPTION opacity 67") != 1 ||
        send_wallpaper_test(&current, sender, "WALLPAPER_OPTION animate always") != 1 ||
        send_wallpaper_test(&current, sender, "WALLPAPER_OPTION battery true") != 1 ||
        send_wallpaper_test(&current, sender, "WALLPAPER_OPTION dim 101") != 0 ||
        send_wallpaper_test(&current, sender, "WALLPAPER_OPTION mode invalid") != 0) goto done;
    g_setenv("NIEVES_PROFILE", "wallpaper-test", TRUE);
    theme_load(&reloaded, "theme.conf");
    if (strcmp(reloaded.wallpaper_path, copied) != 0 || strcmp(reloaded.wallpaper_mode, "tile") != 0 ||
        reloaded.wallpaper_dim != 42 || reloaded.tab_opacity != 0 || reloaded.tabbar_opacity != 45 ||
        reloaded.editor_opacity != 85 || reloaded.wallpaper_opacity != 67 ||
        strcmp(reloaded.wallpaper_animate, "always") != 0 || !reloaded.wallpaper_pause_on_battery ||
        !wallpaper_apply_static(&current, reloaded.wallpaper_path, &reloaded) ||
        gtk_picture_get_paintable(current.wallpaper) == NULL) goto done;
    if (send_wallpaper_test(&current, sender, "WALLPAPER ") != 1 || !g_file_test(copied, G_FILE_TEST_IS_REGULAR)) goto done;
    {
        char *copied_request = g_strconcat("WALLPAPER ", copied, NULL);
        char *missing_profile = g_build_filename(config, "nieves-terminal", "profiles", "wallpaper-test.conf", NULL);
        GdkPaintable *previous;
        if (send_wallpaper_test(&current, sender, copied_request) != 1) { g_free(copied_request); g_free(missing_profile); goto done; }
        previous = gtk_picture_get_paintable(current.wallpaper);
        g_object_ref(previous);
        if (g_remove(missing_profile) != 0 || send_wallpaper_test(&current, sender, "WALLPAPER ") != 0 ||
            gtk_picture_get_paintable(current.wallpaper) != previous || strcmp(state.theme.wallpaper_path, copied) != 0) {
            g_object_unref(previous); g_free(copied_request); g_free(missing_profile); goto done;
        }
        g_object_unref(previous); g_free(copied_request); g_free(missing_profile);
    }
    if (!shell_command_test(NULL, "profile", "-c standalone", "Perfil creado y seleccionado", TRUE) ||
        !shell_command_test(NULL, "profile", "-c standalone", NULL, FALSE)) goto done;
    result = 0;
done:
    if (result != 0) g_printerr("La aplicación del fondo falló\n");
    if (temporary >= 0) close(temporary);
    if (sender >= 0) close(sender);
    release_image_channel(&current);
    if (pixbuf != NULL) g_object_unref(pixbuf);
    if (path != NULL) g_remove(path);
    if (previous_config != NULL) g_setenv("XDG_CONFIG_HOME", previous_config, TRUE); else g_unsetenv("XDG_CONFIG_HOME");
    if (previous_profile != NULL) g_setenv("NIEVES_PROFILE", previous_profile, TRUE); else g_unsetenv("NIEVES_PROFILE");
    if (previous_editor != NULL) g_setenv("EDITOR", previous_editor, TRUE); else g_unsetenv("EDITOR");
    if (previous_visual != NULL) g_setenv("VISUAL", previous_visual, TRUE); else g_unsetenv("VISUAL");
    if (copied != NULL) g_remove(copied);
    if (config != NULL) {
        wallpaper_dir = g_build_filename(config, "nieves-terminal", "wallpapers", NULL);
        config_parent = g_build_filename(config, "nieves-terminal", NULL);
        profiles = g_build_filename(config_parent, "profiles", NULL);
        profile_path = g_build_filename(profiles, "wallpaper-test.conf", NULL);
        g_remove(profile_path);
        g_free(profile_path);
        profile_path = g_build_filename(profiles, "other.conf", NULL);
        g_remove(profile_path);
        g_free(profile_path);
        profile_path = g_build_filename(profiles, "standalone.conf", NULL);
        g_remove(profile_path); g_rmdir(profiles);
        g_free(profile_path);
        profile_path = g_build_filename(config_parent, "selected-profile", NULL);
        g_remove(profile_path);
        g_rmdir(wallpaper_dir); g_rmdir(config_parent); g_rmdir(config);
        g_free(profile_path); g_free(profiles);
        g_free(wallpaper_dir); g_free(config_parent);
    }
    g_free(state.profile); g_free(copied); g_free(config); g_free(previous_config); g_free(previous_profile);
    g_free(previous_editor); g_free(previous_visual);
    g_free(path);
    g_free(quoted);
    g_free(request);
    g_object_unref(current.wallpaper);
    g_object_unref(current.terminal);
    return result;
}

static int test_native_clipboard(void)
{
    const char expected[] = "'program' 'argument with spaces'\nsegunda línea";
    GtkWidget *terminal = vte_terminal_new();
    FILE *source = tmpfile();
    int descriptor, acknowledged = 0, result = 1;
    ClipboardTest test = {0};
    guint timeout;
    g_object_ref_sink(terminal);
    if (source == NULL || fwrite(expected, 1, sizeof(expected) - 1, source) != sizeof(expected) - 1 ||
        fflush(source) != 0 || !setup_image_socket(session)) goto done;
    image_terminal = VTE_TERMINAL(terminal);
    descriptor = fileno(source);
    if (test_instance_request(session, "CLIPBOARD", sizeof("CLIPBOARD"), descriptor,
                              &acknowledged, sizeof(acknowledged)) != sizeof(acknowledged) || acknowledged != 1) goto done;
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
        char response[64];
        if (before == 0 || test_instance_request(session, "", 0, descriptor, response, sizeof(response)) !=
                           (ssize_t)strlen("err invalid_request") || count_descriptors() != before) result = 1;
    }
    if (result == 0) {
        int pair[2];
        guint before = count_descriptors();
        union { struct cmsghdr alignment; char bytes[CMSG_SPACE(sizeof(int))]; } control = {0};
        struct msghdr message = {0};
        struct cmsghdr *header;
        if (socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair) != 0) goto done;
        message.msg_control = control.bytes;
        message.msg_controllen = sizeof(control.bytes);
        header = CMSG_FIRSTHDR(&message);
        header->cmsg_level = SOL_SOCKET;
        header->cmsg_type = SCM_RIGHTS;
        header->cmsg_len = CMSG_LEN(sizeof(descriptor));
        memcpy(CMSG_DATA(header), &descriptor, sizeof(descriptor));
        if (sendmsg(pair[0], &message, 0) != 0 || receive_instance_request(pair[1], G_IO_IN, NULL)) result = 1;
        close(pair[0]);
        close(pair[1]);
        if (count_descriptors() != before) result = 1;
    }
done:
    if (result != 0) g_printerr("La copia nativa al portapapeles falló\n");
    image_terminal = NULL;
    if (source != NULL) fclose(source);
    release_image_channel(session);
    g_object_unref(terminal);
    return result;
}

static int test_session_image_isolation(void)
{
    ImageSession first = {0}, second = {0};
    ImageSession *sessions[] = {&first, &second};
    int acknowledged = 0, result = 1;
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
    if (g_strcmp0(first.tab_id, second.tab_id) == 0 ||
        test_instance_request(&first, "CLEAR", 6, -1, &acknowledged, sizeof(acknowledged)) != sizeof(acknowledged) ||
        acknowledged != 1) goto done;
    if (first.images != NULL || second.images == NULL) goto done;
    result = 0;
done:
    for (guint index = 0; index < G_N_ELEMENTS(sessions); index++) {
        ImageSession *current = sessions[index];
        if (current->layer != NULL) {
            clear_terminal_images(current);
            g_object_unref(current->layer);
        }
        release_image_channel(current);
    }
    if (result != 0) g_printerr("Las imágenes de las sesiones no están aisladas\n");
    return result;
}

static gboolean session_has_instance_socket(ImageSession *session)
{
    char *path = g_strdup_printf("/proc/%ld/environ", (long)session->child_pid);
    char *contents = NULL;
    char *expected = g_strdup_printf("NIEVES_APP_SOCKET=%s", instance_socket_path);
    char *expected_id = g_strdup_printf("NIEVES_TAB_ID=%s", session->tab_id != NULL ? session->tab_id : "");
    gsize length = 0;
    gboolean found = FALSE, found_id = FALSE;
    if (g_file_get_contents(path, &contents, &length, NULL)) {
        for (gsize offset = 0; offset < length;) {
            gsize remaining = length - offset;
            char *end = memchr(contents + offset, '\0', remaining);
            if (end == NULL) break;
            if (strcmp(contents + offset, expected) == 0) found = TRUE;
            if (strcmp(contents + offset, expected_id) == 0) found_id = TRUE;
            offset = (gsize)(end - contents) + 1;
        }
    }
    g_free(path);
    g_free(contents);
    g_free(expected);
    g_free(expected_id);
    return found && found_id && session->tab_id != NULL;
}

static int send_test_tab_request(ImageSession *session, const char *request, size_t length)
{
    int acknowledged = -1;
    test_instance_request(session, request, length, -1, &acknowledged, sizeof(acknowledged));
    return acknowledged;
}

static gboolean test_layout_socket(ImageSession *session)
{
    char response[4096];
    ssize_t length;
    JsonParser *parser = json_parser_new();
    gboolean result = FALSE;
    length = test_instance_request(session, "LAYOUT_STATUS", strlen("LAYOUT_STATUS"), -1, response, sizeof(response) - 1);
    if (length <= 0) goto done;
    response[length] = '\0';
    if (json_parser_load_from_data(parser, response, length, NULL)) {
        JsonObject *root = json_node_get_object(json_parser_get_root(parser));
        result = json_object_get_int_member(root, "slots") == 15 &&
                 json_object_has_member(root, "ratio") &&
                 json_array_get_length(json_object_get_array_member(root, "children")) == 2;
    }
done:
    g_object_unref(parser);
    if (!result) g_printerr("Falló la consulta de diseño por socket\n");
    return result;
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
    static const guint8 gif[] = {
        'G','I','F','8','9','a', 1,0,1,0,0x80,0,0, 0,0,0, 255,0,0,
        0x21,0xff,11,'N','E','T','S','C','A','P','E','2','.','0',3,1,0,0,0,
        0x21,0xf9,4,0,5,0,0,0, 0x2c,0,0,0,0,1,0,1,0,0, 2,2,0x44,1,0,
        0x21,0xf9,4,0,5,0,0,0, 0x2c,0,0,0,0,1,0,1,0,0, 2,2,0x4c,1,0, 0x3b
    };
    GtkApplication *application = gtk_application_new("dev.nieves.terminal.test", G_APPLICATION_NON_UNIQUE);
    GtkWindow *window;
    GtkNotebook *notebook;
    GtkWidget *first_page, *second_page;
    ImageSession *first, *second;
    GdkPaintable *animation = NULL;
    guint frames = 0;
    char *gif_path = NULL;
    int gif_fd;
    char *directory = g_dir_make_tmp("nieves tab-XXXXXX", NULL);
    char *first_id, *second_id, *actual;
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
    notebook = window_notebook(window, FALSE);
    if (!gtk_notebook_get_show_tabs(notebook)) goto cleanup_window;
    first_page = gtk_notebook_get_nth_page(notebook, 0);
    first = g_object_get_data(G_OBJECT(first_page), "nieves-session");
    gif_fd = g_file_open_tmp("nieves-shared-XXXXXX.gif", &gif_path, NULL);
    if (gif_fd < 0) goto cleanup_window;
    close(gif_fd);
    if (!g_file_set_contents(gif_path, (const char *)gif, sizeof(gif), NULL)) goto cleanup_window;
    {
        PreferencesState *state = g_object_get_data(G_OBJECT(window), "preferences-state");
        g_strlcpy(state->theme.wallpaper_animate, "always", sizeof(state->theme.wallpaper_animate));
        state->theme.wallpaper_pause_on_battery = FALSE;
        if (!wallpaper_apply_static(first, gif_path, &state->theme)) goto cleanup_window;
        animation = gtk_picture_get_paintable(first->wallpaper);
        g_signal_connect(animation, "invalidate-contents", G_CALLBACK(wallpaper_frame_changed), &frames);
        if (wallpaper_change_option(first, state, "opacity 55") != 2 ||
            gtk_picture_get_paintable(first->wallpaper) != animation ||
            ((WallpaperPaintable *)animation)->opacity != 55) goto cleanup_window;
        if (wallpaper_change_option(first, state, "animate never") != 2 ||
            ((WallpaperPaintable *)animation)->timer != 0 ||
            wallpaper_change_option(first, state, "animate always") != 2 ||
            ((WallpaperPaintable *)animation)->timer == 0 ||
            wallpaper_change_option(first, state, "battery true") != 2 ||
            !((WallpaperPaintable *)animation)->pause_on_battery ||
            wallpaper_change_option(first, state, "battery false") != 2 ||
            ((WallpaperPaintable *)animation)->pause_on_battery ||
            gtk_picture_get_paintable(first->wallpaper) != animation) goto cleanup_window;
    }
    add_terminal_tab(window, directory);
    if (!gtk_notebook_get_show_tabs(notebook)) goto cleanup_window;
    second_page = gtk_notebook_get_nth_page(notebook, 1);
    second = g_object_get_data(G_OBJECT(second_page), "nieves-session");
    if (first->wallpaper != second->wallpaper || gtk_picture_get_paintable(second->wallpaper) != animation ||
        !((WallpaperPaintable *)animation)->timer) goto cleanup_window;
    gtk_notebook_set_current_page(notebook, 0);
    gtk_notebook_set_current_page(notebook, 1);
    if (gtk_picture_get_paintable(first->wallpaper) != animation) goto cleanup_window;
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while ((first->child_pid <= 0 || second->child_pid <= 0) && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
    first_id = g_strdup(first->tab_id);
    second_id = g_strdup(second->tab_id);
    actual = session_directory(second);
    if (first->child_pid <= 0 || second->child_pid <= 0 || first->child_pid == second->child_pid ||
        g_strcmp0(first_id, second_id) == 0 || strcmp(actual, directory) != 0 ||
        !session_has_instance_socket(first) || !session_has_instance_socket(second)) goto cleanup;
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
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (second->command_state != COMMAND_RUNNING && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
    if (second->command_state != COMMAND_RUNNING || g_strcmp0(second->command_line, "sleep 30") != 0 ||
        g_strcmp0(second->command_directory, directory) != 0 || rerun_last_command(second)) goto cleanup;
    send_test_tab_request(second, "COMMAND_START falso", strlen("COMMAND_START falso"));
    if (g_strcmp0(second->command_line, "sleep 30") != 0) goto cleanup;
#if defined(GDK_WINDOWING_X11)
    if (GDK_IS_X11_DISPLAY(gtk_widget_get_display(GTK_WIDGET(window)))) {
        GPid original_pid = second->child_pid;
        const SplitDropZone zones[] = {DROP_RIGHT, DROP_LEFT, DROP_UP, DROP_DOWN};
        for (guint index = 0; index < G_N_ELEMENTS(zones); index++) {
            int dragged = test_real_split_drag(window, second, second, zones[index]);
            if (dragged == 0) goto cleanup;
            if (dragged < 0) break;
            if (second->child_pid != original_pid || !session_has_active_process(second) ||
                !test_layout_socket(second) || !move_session_to_other_group(second)) goto cleanup;
            drag_dispatch();
        }
        if (window_notebook(window, TRUE) == NULL) {
            int dragged = test_real_split_drag(window, second, second, DROP_RIGHT);
            if (dragged == 0) goto cleanup;
            if (dragged > 0 && (test_real_split_drag(window, second, first, DROP_CENTER) != 1 ||
                second->child_pid != original_pid || !session_has_active_process(second))) goto cleanup;
            if (dragged > 0 && !test_real_drag_designs(window, first, second, directory)) goto cleanup;
            notebook = first->notebook;
        }
    }
#endif
    deadline = g_get_monotonic_time() + G_USEC_PER_SEC;
    while (frames == 0 && g_get_monotonic_time() < deadline) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    {
        GPid original_pid = second->child_pid;
        GtkNotebook *right;
        if (!move_session_to_other_group(second)) goto cleanup;
        right = window_notebook(window, TRUE);
        if (right == NULL || second->notebook != right || second->child_pid != original_pid ||
            !session_has_active_process(second) || !gtk_notebook_get_show_tabs(notebook) ||
            !gtk_notebook_get_show_tabs(right) || first->wallpaper != second->wallpaper ||
            gtk_picture_get_paintable(first->wallpaper) != animation || frames == 0) goto cleanup;
        {
            const char *command = "/bin/printf NIEVES_REPEAT_TEST";
            char *original_directory = session_directory(first);
            GtkWidget *repeated_page;
            ImageSession *repeated;
            vte_terminal_feed_child(first->terminal, "/bin/printf NIEVES_REPEAT_TEST\n", -1);
            deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
            while ((first->command_finished == 0 || g_strcmp0(first->command_line, command) != 0) &&
                   g_get_monotonic_time() < deadline) {
                while (g_main_context_iteration(NULL, FALSE)) {}
                g_usleep(1000);
            }
            if (first->command_finished == 0 || g_strcmp0(first->command_line, command) != 0 ||
                g_strcmp0(first->command_directory, original_directory) != 0 ||
                !gtk_widget_activate_action(GTK_WIDGET(first->terminal), "nieves.rerun-command", NULL)) {
                g_free(original_directory);
                goto cleanup;
            }
            repeated_page = gtk_notebook_get_nth_page(right, 1);
            repeated = g_object_get_data(G_OBJECT(repeated_page), "nieves-session");
            if (gtk_widget_get_sensitive(GTK_WIDGET(repeated->terminal))) {
                g_free(original_directory);
                goto cleanup;
            }
            deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
            while ((repeated->command_finished == 0 || g_strcmp0(repeated->command_line, command) != 0) &&
                   g_get_monotonic_time() < deadline) {
                while (g_main_context_iteration(NULL, FALSE)) {}
                g_usleep(1000);
            }
            if (repeated->command_finished == 0 || repeated->command_status != 0 ||
                g_strcmp0(repeated->command_line, command) != 0 ||
                g_strcmp0(repeated->command_directory, original_directory) != 0 ||
                !gtk_widget_get_sensitive(GTK_WIDGET(repeated->terminal))) {
                g_free(original_directory);
                goto cleanup;
            }
            g_free(original_directory);
            close_tab_page(window, repeated_page);
        }
        {
            int before_width, after_width;
            double scale = vte_terminal_get_font_scale(second->terminal);
            gtk_widget_get_size_request(GTK_WIDGET(right), &before_width, NULL);
            vte_terminal_set_font_scale(second->terminal, scale * 1.5);
            gtk_widget_get_size_request(GTK_WIDGET(right), &after_width, NULL);
            if (after_width <= before_width || after_width < 20 * vte_terminal_get_char_width(second->terminal)) goto cleanup;
            vte_terminal_set_font_scale(second->terminal, scale);
        }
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
            stage = 221;
            if (opened == NULL || opened->notebook != right) goto cleanup;
            deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
            while ((opened->child_pid <= 0 || session_has_active_process(opened)) && g_get_monotonic_time() < deadline) {
                while (g_main_context_iteration(NULL, FALSE)) {}
                g_usleep(1000);
            }
            if (opened->child_pid <= 0 || session_has_active_process(opened)) goto cleanup;
            {
                GPid opened_pid = opened->child_pid;
                GtkNotebook *groups[4];
                GtkWidget *left_page;
                ImageSession *left_session;
                add_terminal_tab_in_group(window, notebook, directory);
                left_page = gtk_notebook_get_nth_page(notebook, 1);
                left_session = g_object_get_data(G_OBJECT(left_page), "nieves-session");
                stage = 222;
                if (left_session == NULL || !move_session_direction(opened, GDK_KEY_Down)) goto cleanup;
                stage = 223;
                if (!move_session_direction(left_session, GDK_KEY_Down) || window_groups(window, groups) != 4 ||
                    layout_slots(window, opened->notebook) != 8 || layout_slots(window, left_session->notebook) != 4 ||
                    layout_neighbor(window, opened->notebook, GDK_KEY_Left) != left_session->notebook ||
                    opened->child_pid != opened_pid || second->child_pid != original_pid || !session_has_active_process(second)) goto cleanup;
                stage = 224;
                if (!move_session_direction(opened, GDK_KEY_Up) || !move_session_direction(left_session, GDK_KEY_Up) ||
                    window_groups(window, groups) != 2 || opened->child_pid != opened_pid ||
                    second->child_pid != original_pid || !session_has_active_process(second)) goto cleanup;
                close_tab_page(window, left_page);
            }
            close_tab_page(window, opened_page);
        }
        gtk_window_close(window);
        dialog = g_object_get_data(G_OBJECT(window), "nieves-confirm-close");
        if (dialog == NULL) goto cleanup;
        gtk_window_close(GTK_WINDOW(dialog));
        gtk_window_present(window);
    #if defined(GDK_WINDOWING_X11)
        if (GDK_IS_X11_DISPLAY(gtk_widget_get_display(GTK_WIDGET(window)))) {
            GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(window));
            Display *display = gdk_x11_display_get_xdisplay(gtk_widget_get_display(GTK_WIDGET(window)));
            XSetInputFocus(display, gdk_x11_surface_get_xid(surface), RevertToParent, CurrentTime);
            XFlush(display);
            drag_dispatch();
        }
    #endif
        stage = 23;
        if (!move_session_to_other_group(second)) goto cleanup;
        stage = 24;
        if (window_notebook(window, TRUE) != NULL ||
            second->notebook != notebook || second->child_pid != original_pid ||
            !session_has_active_process(second)) {
            g_printerr("Recomposición: segundo grupo=%d, grupo original=%d, PID=%d, proceso=%d\n",
                       window_notebook(window, TRUE) != NULL, second->notebook == notebook,
                       second->child_pid == original_pid, session_has_active_process(second));
            goto cleanup;
        }
    }
    stage = 241;
    vte_terminal_feed_child(second->terminal, "\003", 1);
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (session_has_active_process(second) && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
    if (session_has_active_process(second)) goto cleanup;
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (second->command_state == COMMAND_RUNNING && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
    if ((second->command_state != COMMAND_ERROR && second->command_state != COMMAND_IDLE) || second->command_status != 130 ||
        second->command_duration <= 0) goto cleanup;
    stage = 242;
    on_terminal_key_pressed(NULL, GDK_KEY_Page_Up, 0, GDK_CONTROL_MASK, second->terminal);
    if (gtk_notebook_get_current_page(notebook) != 0 ||
        !gtk_widget_has_focus(GTK_WIDGET(first->terminal))) {
        g_printerr("Página anterior: actual=%d, primera=%d, segunda=%d, foco=%d, mapeado=%d, sensible=%d, ventana activa=%d, foco ventana=%d\n",
                   gtk_notebook_get_current_page(notebook), gtk_notebook_page_num(notebook, first_page),
               gtk_notebook_page_num(notebook, second_page), gtk_widget_has_focus(GTK_WIDGET(first->terminal)),
               gtk_widget_get_mapped(GTK_WIDGET(first->terminal)), gtk_widget_is_sensitive(GTK_WIDGET(first->terminal)),
               gtk_window_is_active(window), gtk_window_get_focus(window) == GTK_WIDGET(first->terminal));
        goto cleanup;
    }
    on_terminal_key_pressed(NULL, GDK_KEY_Page_Down, 0, GDK_CONTROL_MASK, first->terminal);
    if (gtk_notebook_get_current_page(notebook) != 1 ||
        !gtk_widget_has_focus(GTK_WIDGET(second->terminal))) goto cleanup;
    stage = 243;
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
        g_clear_handle_id(&opened->output_timer, g_source_remove);
        opened->output_timer = g_timeout_add(300, mark_unseen_output, opened);
        if (!on_window_key_pressed(NULL, GDK_KEY_w, 0, GDK_CONTROL_MASK, window)) {
            g_object_unref(page);
            goto cleanup;
        }
        if (opened->output_timer != 0) { g_object_unref(page); goto cleanup; }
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
        if (other_session->child_pid <= 0 || strcmp(other_directory, directory) != 0 || !session_has_instance_socket(other_session) ||
            g_strcmp0(other_session->tab_id, second_id) == 0) {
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
        other_notebook = window_notebook(other, FALSE);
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
        !gtk_notebook_get_show_tabs(notebook)) goto cleanup;
    stage = 7;
    first_pid = first->child_pid;
    gtk_window_close(window);
    dialog = g_object_get_data(G_OBJECT(window), "nieves-confirm-close");
    if (dialog != NULL) goto cleanup;
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
        while ((gtk_application_get_windows(application) != NULL || find_terminal_session(first_id) != NULL ||
            find_terminal_session(second_id) != NULL || kill(first_pid, 0) == 0) &&
           g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
    if (gtk_application_get_windows(application) != NULL || find_terminal_session(first_id) != NULL ||
        find_terminal_session(second_id) != NULL || !g_file_test(instance_socket_path, G_FILE_TEST_EXISTS) || kill(first_pid, 0) == 0) {
        g_printerr("Ventanas: %u, sesiones restantes: %d %d\n", g_list_length(gtk_application_get_windows(application)),
                   find_terminal_session(first_id) != NULL, find_terminal_session(second_id) != NULL);
        goto cleanup;
    }
    result = 0;
cleanup:
    g_free(actual);
    g_free(first_id);
    g_free(second_id);
cleanup_window:
    if (gtk_application_get_windows(application) != NULL) gtk_window_destroy(window);
    g_object_unref(window);
done:
    if (gif_path != NULL) g_remove(gif_path);
    g_free(gif_path);
    if (directory != NULL) g_rmdir(directory);
    g_free(directory);
    g_object_unref(application);
    if (result != 0) g_printerr("Falló el ciclo de vida de las pestañas (etapa %d)\n", stage);
    return result;
}

static gboolean window_opacity_matches(GtkWidget *window, double opacity)
{
    GtkWidget *background = g_object_get_data(G_OBJECT(window), "nieves-window-wallpaper");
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
        valid = status == Success && type == None && count == 0;
        if (data != NULL) XFree(data);
        if (!valid) return FALSE;
    }
#endif
    return fabs(gtk_widget_get_opacity(window) - 1.0) < 0.005 &&
        (background == NULL || fabs(gtk_widget_get_opacity(background) - opacity) < 0.005);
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
    if (theme.window_opacity != 100 || theme.tab_opacity != -1 || theme.tabbar_opacity != 60 || theme.editor_opacity != 70) goto done;
    if (!g_file_set_contents(path, "tab_opacity=25\ntabbar_opacity=60\neditor_opacity=70\ntab_opacity=101\n", -1, NULL)) goto done;
    theme_load(&theme, path);
    if (theme.tab_opacity != 25 || theme.tabbar_opacity != 60 || theme.editor_opacity != 70) goto done;
    if (!g_file_set_contents(path, "scrollback_lines=0\n", -1, NULL)) goto done;
    theme_load(&theme, path);
    if (theme.scrollback_lines != 0) goto done;
    {
        GtkWidget *widget = vte_terminal_new();
        g_object_ref_sink(widget);
        app_apply_terminal_theme(VTE_TERMINAL(widget), &theme);
        if (vte_terminal_get_scrollback_lines(VTE_TERMINAL(widget)) != 0) { g_object_unref(widget); goto done; }
        if (!g_file_set_contents(path, "scrollback_lines=321\nscrollback_lines=-1\n", -1, NULL)) { g_object_unref(widget); goto done; }
        theme_load(&theme, path);
        app_apply_terminal_theme(VTE_TERMINAL(widget), &theme);
        if (theme.scrollback_lines != 321 || vte_terminal_get_scrollback_lines(VTE_TERMINAL(widget)) != 321) { g_object_unref(widget); goto done; }
        g_object_unref(widget);
    }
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
    int connected[2] = {-1, -1};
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
    feed_title(image_terminal, "\033]2;NIEVES_ICAT_123_2\007");
    if (!marker_received ||
        test_instance_request(session, "CLEAR_123_1", sizeof("CLEAR_123_1"), -1, NULL, 0) != 0 || !marker_received) goto done;
    if (test_instance_request(session, path, strlen(path) + 1, -1, NULL, 0) != 0 || terminal_images == NULL) goto done;
    if (test_instance_request(session, "CLEAR_123_3", sizeof("CLEAR_123_3"), -1, NULL, 0) != 0 || terminal_images != NULL) goto done;
    feed_title(image_terminal, "\033]2;NIEVES_ICAT_123_1\007");
    if (marker_received) goto done;
    feed_title(image_terminal, "\033]2;NIEVES_ICAT_123_4\007");
    if (!marker_received) goto done;
    marker_received = FALSE;
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, connected) != 0) goto done;
    {
        int descriptors[16], rows = 0;
        struct sockaddr_un peer = {0};
        dispatch_image_request(connected[0], session, path, strlen(path) + 1, descriptors, 0,
                               getuid(), getpid(), peer, 0, TRUE);
        close(connected[0]);
        connected[0] = -1;
        if (recv(connected[1], &rows, sizeof(rows), MSG_DONTWAIT) >= 0 || errno != EAGAIN) goto done;
        feed_title(image_terminal, "\033]2;NIEVES_ICAT_123_5\007");
        if (recv(connected[1], &rows, sizeof(rows), MSG_DONTWAIT) != sizeof(rows) || rows <= 0) goto done;
    }
    result = 0;
done:
    if (result != 0) g_printerr("La limpieza no respetó el orden de las imágenes\n");
    if (image_layer != NULL) {
        clear_terminal_images(session);
        g_object_unref(image_layer);
    }
    image_layer = NULL;
    image_terminal = NULL;
    if (connected[0] >= 0) close(connected[0]);
    if (connected[1] >= 0) close(connected[1]);
    release_image_channel(session);
    gtk_window_destroy(GTK_WINDOW(window));
    g_object_unref(window);
    g_object_unref(pixbuf);
    g_remove(path);
    g_rmdir(directory);
    g_free(path);
    g_free(directory);
    return result;
}

#if defined(GDK_WINDOWING_X11)
static void diagnose_nex_spawned(VteTerminal *terminal, GPid pid, GError *error, gpointer data)
{
    (void)terminal;
    if (!error) *(GPid *)data = pid;
}

static int diagnose_nex_mouse_click(void)
{
    g_autofree char *directory = g_dir_make_tmp("nieves-nex-mouse-XXXXXX", NULL);
    g_autofree char *cwd = g_get_current_dir();
    g_autofree char *program = g_build_filename(cwd, "modules", "fm", "fm", NULL);
    g_autofree char *long_name = g_strconcat("cortado.txt_", "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx", NULL);
    g_autofree char *long_path = g_build_filename(directory, long_name, NULL);
    g_autofree char *space_path = g_build_filename(directory, "nombre con espacios.txt", NULL);
    char *command[] = {program, directory, NULL};
    g_auto(GStrv) environment = g_get_environ();
    GtkWidget *window = g_object_ref_sink(gtk_window_new());
    VteTerminal *terminal = VTE_TERMINAL(vte_terminal_new());
    ImageSession session = {0};
    void *library = dlopen("libXtst.so.6", RTLD_NOW | RTLD_LOCAL), *symbol;
    int (*motion)(Display *, int, int, int, unsigned long) = NULL;
    int (*button)(Display *, unsigned int, Bool, unsigned long) = NULL;
    int (*key)(Display *, unsigned int, Bool, unsigned long) = NULL;
    GPid pid = 0;
    int result = 1;
    if (!directory || !library || !GDK_IS_X11_DISPLAY(gdk_display_get_default()) ||
        !g_file_set_contents(long_path, "x", -1, NULL) || !g_file_set_contents(space_path, "x", -1, NULL)) goto done;
    symbol = dlsym(library, "XTestFakeMotionEvent"); memcpy(&motion, &symbol, sizeof(motion));
    symbol = dlsym(library, "XTestFakeButtonEvent"); memcpy(&button, &symbol, sizeof(button));
    symbol = dlsym(library, "XTestFakeKeyEvent"); memcpy(&key, &symbol, sizeof(key));
    if (!motion || !button || !key) goto done;
    session.window = GTK_WINDOW(window);
    session.terminal = terminal;
    register_terminal_session(&session);
    gtk_window_set_default_size(GTK_WINDOW(window), 650, 400);
    gtk_window_set_child(GTK_WINDOW(window), GTK_WIDGET(terminal));
    setup_terminal_links(&session);
    gtk_window_present(GTK_WINDOW(window));
    environment = g_environ_setenv(g_steal_pointer(&environment), "TERM", "xterm-256color", TRUE);
    environment = g_environ_setenv(g_steal_pointer(&environment), "NIEVES_APP_SOCKET", instance_socket_path, TRUE);
    environment = g_environ_setenv(g_steal_pointer(&environment), "NIEVES_TAB_ID", session.tab_id, TRUE);
    environment = g_environ_setenv(g_steal_pointer(&environment), "DISPLAY", "", TRUE);
    environment = g_environ_setenv(g_steal_pointer(&environment), "WAYLAND_DISPLAY", "", TRUE);
    vte_terminal_spawn_async(terminal, VTE_PTY_DEFAULT, directory, command, environment, G_SPAWN_DEFAULT,
                             NULL, NULL, NULL, -1, NULL, diagnose_nex_spawned, &pid);
    gint64 deadline = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
    gboolean found[2] = {FALSE, FALSE};
    while ((!pid || !found[0] || !found[1]) && g_get_monotonic_time() < deadline) {
        drag_dispatch();
        for (glong row = 0; row < vte_terminal_get_row_count(terminal); row++) {
            for (glong column = 0; column < vte_terminal_get_column_count(terminal); column++) {
                char *match = vte_terminal_check_match_at(terminal,
                    (column + .5) * vte_terminal_get_char_width(terminal),
                    (row + .5) * vte_terminal_get_char_height(terminal), NULL);
                if (match && g_str_has_prefix(match, "cortado.txt_")) found[0] = TRUE;
                if (match && strcmp(match, "espacios.txt") == 0) found[1] = TRUE;
                g_free(match);
            }
        }
    }
    if (!pid || !found[0] || !found[1] || session.fm_mouse_owner != pid) goto done;
    int reply = -1;
    if (test_instance_request(&session, "FM_MOUSE_OFF", strlen("FM_MOUSE_OFF"), -1, &reply, sizeof(reply)) != sizeof(reply) ||
        reply != 0 || session.fm_mouse_owner != pid) goto done;
    if (test_instance_request(&session, "FM_MOUSE_ON", strlen("FM_MOUSE_ON"), -1, &reply, sizeof(reply)) != sizeof(reply) ||
        reply != 0 || session.fm_mouse_owner != pid) goto done;
    session.child_pid = pid;
    Display *display = gdk_x11_display_get_xdisplay(gtk_widget_get_display(window));
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(window));
    Window ignored;
    int origin_x, origin_y, last_x = 0, last_y = 0;
    if (!XTranslateCoordinates(display, gdk_x11_surface_get_xid(surface), DefaultRootWindow(display),
                               0, 0, &origin_x, &origin_y, &ignored)) goto done;
    for (guint target = 0; target < 2; target++) {
        gboolean clicked = FALSE, dialog_found = FALSE;
        for (glong row = 0; !clicked && row < vte_terminal_get_row_count(terminal); row++) {
            for (glong column = 0; !clicked && column < vte_terminal_get_column_count(terminal); column++) {
                int x = (int)((column + .5) * vte_terminal_get_char_width(terminal));
                int y = (int)((row + .5) * vte_terminal_get_char_height(terminal));
                char *match = vte_terminal_check_match_at(terminal, x, y, NULL);
                if (match && (target == 0 ? g_str_has_prefix(match, "cortado.txt_") : strcmp(match, "espacios.txt") == 0)) {
                    g_print("Diagnóstico Nex %s: texto reconocido por la ventana: %s\n", target ? "con espacios" : "recortado", match);
                    XRaiseWindow(display, gdk_x11_surface_get_xid(surface));
                    XSetInputFocus(display, gdk_x11_surface_get_xid(surface), RevertToParent, CurrentTime);
                    motion(display, -1, origin_x + x, origin_y + y, CurrentTime);
                    XFlush(display); drag_dispatch();
                    key(display, XKeysymToKeycode(display, XK_Control_L), True, CurrentTime);
                    XFlush(display); drag_dispatch();
                    button(display, 1, True, CurrentTime); button(display, 1, False, CurrentTime);
                    XFlush(display); drag_dispatch();
                    key(display, XKeysymToKeycode(display, XK_Control_L), False, CurrentTime);
                    XFlush(display);
                    drag_dispatch();
                    last_x = x;
                    last_y = y;
                    clicked = TRUE;
                }
                g_free(match);
            }
        }
        GListModel *windows = gtk_window_get_toplevels();
        for (guint index = 0; index < g_list_model_get_n_items(windows); index++) {
            GtkWindow *dialog = g_list_model_get_item(windows, index);
            if (gtk_window_get_transient_for(dialog) == GTK_WINDOW(window)) {
                dialog_found = TRUE;
                gtk_window_destroy(dialog);
            }
            g_object_unref(dialog);
        }
        g_print("Diagnóstico Nex %s: %s diálogo de la ventana\n", target ? "con espacios" : "recortado", dialog_found ? "apareció" : "no apareció");
        if (dialog_found) goto done;
        g_autofree char *text = NULL;
        for (guint attempt = 0; attempt < 20; attempt++) {
            g_free(text);
            text = vte_terminal_get_text_format(terminal, VTE_FORMAT_TEXT);
            if (strstr(text, "No hay entorno gráfico")) break;
            drag_dispatch();
        }
        if (!strstr(text, "No hay entorno gráfico")) {
            g_printerr("Nex no confirmó el clic: %s\n", text);
            goto done;
        }
    }
    motion(display, -1, origin_x + last_x, origin_y + last_y, CurrentTime);
    XFlush(display); drag_dispatch();
    for (guint click = 0; click < 2; click++) {
        button(display, 1, True, CurrentTime); button(display, 1, False, CurrentTime);
        XFlush(display); drag_dispatch();
        g_autofree char *text = vte_terminal_get_text_format(terminal, VTE_FORMAT_TEXT);
        gboolean preview = strstr(text, "línea ") != NULL;
        if (preview != (click == 1)) goto done;
    }
    g_print("Diagnóstico Nex: clic selecciona y doble clic abre la vista previa\n");
    vte_terminal_feed_child(terminal, "Q", 1);
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while ((session.fm_mouse_owner || kill(pid, 0) == 0) && g_get_monotonic_time() < deadline) drag_dispatch();
    if (session.fm_mouse_owner || kill(pid, 0) == 0) goto done;
    pid = 0;
    feed_title(terminal, "\033[2J\033[Hhttps://example.com/nex-after-exit");
    XSetInputFocus(display, gdk_x11_surface_get_xid(surface), RevertToParent, CurrentTime);
    motion(display, -1, origin_x + vte_terminal_get_char_width(terminal) * 4,
           origin_y + vte_terminal_get_char_height(terminal) / 2, CurrentTime);
    XFlush(display); drag_dispatch();
    key(display, XKeysymToKeycode(display, XK_Control_L), True, CurrentTime);
    XFlush(display); drag_dispatch();
    button(display, 1, True, CurrentTime); button(display, 1, False, CurrentTime);
    XFlush(display); drag_dispatch();
    key(display, XKeysymToKeycode(display, XK_Control_L), False, CurrentTime);
    XFlush(display); drag_dispatch();
    gboolean restored = FALSE;
    GListModel *windows = gtk_window_get_toplevels();
    for (guint index = 0; index < g_list_model_get_n_items(windows); index++) {
        GtkWindow *dialog = g_list_model_get_item(windows, index);
        if (gtk_window_get_transient_for(dialog) == GTK_WINDOW(window) &&
            g_strcmp0(g_object_get_data(G_OBJECT(dialog), "nieves-url"), "https://example.com/nex-after-exit") == 0) {
            restored = TRUE;
            gtk_window_destroy(dialog);
        }
        g_object_unref(dialog);
    }
    g_print("Diagnóstico Nex: enlaces normales %s al salir\n", restored ? "restaurados" : "no restaurados");
    if (!restored) goto done;
    result = 0;
done:
    if (pid) kill(pid, SIGTERM);
    if (session.tab_id) {
        g_hash_table_remove(terminal_sessions, session.tab_id);
        g_free(session.tab_id);
    }
    gtk_window_destroy(GTK_WINDOW(window));
    g_object_unref(window);
    if (library) dlclose(library);
    if (directory) { g_remove(long_path); g_remove(space_path); g_rmdir(directory); }
    return result;
}

static int diagnose_terminal_mouse_click(void)
{
    GtkWidget *window = gtk_window_new();
    VteTerminal *terminal = VTE_TERMINAL(vte_terminal_new());
    ImageSession session = {0};
    g_autoptr(VtePty) pty = NULL;
    void *library = dlopen("libXtst.so.6", RTLD_NOW | RTLD_LOCAL), *symbol;
    int (*motion)(Display *, int, int, int, unsigned long) = NULL;
    int (*button)(Display *, unsigned int, Bool, unsigned long) = NULL;
    int (*key)(Display *, unsigned int, Bool, unsigned long) = NULL;
    Display *display;
    GdkSurface *surface;
    Window ignored;
    int origin_x, origin_y, result = 1;
    gboolean dialog_found = FALSE;
    g_object_ref_sink(window);
    if (!library || !GDK_IS_X11_DISPLAY(gdk_display_get_default())) goto done;
    symbol = dlsym(library, "XTestFakeMotionEvent"); memcpy(&motion, &symbol, sizeof(motion));
    symbol = dlsym(library, "XTestFakeButtonEvent"); memcpy(&button, &symbol, sizeof(button));
    symbol = dlsym(library, "XTestFakeKeyEvent"); memcpy(&key, &symbol, sizeof(key));
    if (!motion || !button || !key) goto done;
    session.window = GTK_WINDOW(window);
    session.terminal = terminal;
    gtk_window_set_default_size(GTK_WINDOW(window), 800, 200);
    gtk_window_set_child(GTK_WINDOW(window), GTK_WIDGET(terminal));
    pty = vte_pty_new_sync(VTE_PTY_DEFAULT, NULL, NULL);
    if (!pty) goto done;
    vte_terminal_set_pty(terminal, pty);
    setup_terminal_links(&session);
    gtk_window_present(GTK_WINDOW(window));
    feed_title(terminal, "\033[?1000hhttps://example.com/test\r\n");
    drag_dispatch();
    surface = gtk_native_get_surface(GTK_NATIVE(window));
    display = gdk_x11_display_get_xdisplay(gtk_widget_get_display(window));
    if (!surface || !XTranslateCoordinates(display, gdk_x11_surface_get_xid(surface), DefaultRootWindow(display),
                                           0, 0, &origin_x, &origin_y, &ignored)) goto done;
    motion(display, -1, origin_x + vte_terminal_get_char_width(terminal) * 4,
           origin_y + vte_terminal_get_char_height(terminal) / 2, CurrentTime);
    XFlush(display);
    drag_dispatch();
    GdkCursor *cursor = gtk_widget_get_cursor(GTK_WIDGET(terminal));
    g_print("Diagnóstico: cursor con mouse activo: %s\n", cursor ? gdk_cursor_get_name(cursor) : "(sin cursor)");
        motion(display, -1, origin_x + vte_terminal_get_char_width(terminal) * 70,
            origin_y + vte_terminal_get_char_height(terminal) / 2, CurrentTime);
        XFlush(display);
        drag_dispatch();
        cursor = gtk_widget_get_cursor(GTK_WIDGET(terminal));
        g_print("Diagnóstico: cursor fuera del enlace con mouse activo: %s\n", cursor ? gdk_cursor_get_name(cursor) : "(sin cursor)");
        feed_title(terminal, "\033[?1000l");
        cursor = gtk_widget_get_cursor(GTK_WIDGET(terminal));
        g_print("Diagnóstico: cursor fuera del enlace con mouse inactivo: %s\n", cursor ? gdk_cursor_get_name(cursor) : "(sin cursor)");
        feed_title(terminal, "\033[?1000h");
        motion(display, -1, origin_x + vte_terminal_get_char_width(terminal) * 4,
            origin_y + vte_terminal_get_char_height(terminal) / 2, CurrentTime);
        XFlush(display);
        drag_dispatch();
    key(display, XKeysymToKeycode(display, XK_Control_L), True, CurrentTime);
    button(display, 1, True, CurrentTime);
    button(display, 1, False, CurrentTime);
    key(display, XKeysymToKeycode(display, XK_Control_L), False, CurrentTime);
    XFlush(display);
    drag_dispatch();
    GListModel *windows = gtk_window_get_toplevels();
    for (guint index = 0; index < g_list_model_get_n_items(windows); index++) {
        GtkWindow *dialog = g_list_model_get_item(windows, index);
        if (gtk_window_get_transient_for(dialog) == GTK_WINDOW(window) &&
            g_object_get_data(G_OBJECT(dialog), "nieves-url")) {
            dialog_found = TRUE;
            gtk_window_destroy(dialog);
        }
        g_object_unref(dialog);
    }
    g_print("Diagnóstico: Ctrl+clic con ?1000h %s diálogo de la ventana\n", dialog_found ? "abrió" : "no abrió");
    result = dialog_found ? 0 : 1;
done:
    gtk_window_destroy(GTK_WINDOW(window));
    g_object_unref(window);
    if (library) dlclose(library);
    return result;
}
#endif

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
    char *image = g_build_filename(root, "preview.png", NULL);
    char *copied = NULL;
    GtkWidget *window = gtk_window_new();
    GtkWidget *terminal = vte_terminal_new();
    PreferencesState state = {0};
    Preferences *preferences;
    Theme loaded;
    char *contents = NULL;
    GdkRGBA color;
    int original_size, original_opacity;
    int result = 1;
    GdkPixbuf *pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 8, 8);

    g_object_ref_sink(window);
    gtk_window_set_child(GTK_WINDOW(window), terminal);
    g_setenv("XDG_CONFIG_HOME", root, TRUE);
    g_unsetenv("NIEVES_PROFILE");
    app_initialize_terminal(GTK_WINDOW(window), VTE_TERMINAL(terminal), &state.theme);
    gtk_widget_realize(window);
    app_apply_window_opacity(GTK_WINDOW(window), &state.theme);
    state.preview_wallpaper = wallpaper_preview;
    state.prepare_wallpaper = wallpaper_prepare_profile;
    gdk_pixbuf_fill(pixbuf, 0xff0000ff);
    if (!gdk_pixbuf_save(pixbuf, image, "png", NULL, NULL)) goto done;
    original_size = state.theme.font_size;
    original_opacity = state.theme.window_opacity;
    preferences_open(GTK_WINDOW(window), VTE_TERMINAL(terminal), &state);
    preferences = g_object_get_data(G_OBJECT(g_object_get_data(G_OBJECT(window), "preferences-window")), "preferences");
    {
        GFile *file = g_file_new_for_path(image);
        wallpaper_file_selected(preferences->window, file);
        g_object_unref(file);
    }
    gtk_drop_down_set_selected(GTK_DROP_DOWN(preferences->wallpaper_mode), 3);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(preferences->values[3].widget), 43);
    if (strcmp(preferences->draft.wallpaper_path, image) != 0 || strcmp(preferences->draft.wallpaper_mode, "tile") != 0 ||
        preferences->draft.wallpaper_dim != 43 || gtk_picture_get_paintable(preferences->wallpaper_preview) == NULL ||
        *state.theme.wallpaper_path != '\0') goto done;
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(preferences->values[2].widget), 60);
    if (state.theme.window_opacity != original_opacity || preferences->draft.window_opacity != 60 ||
        fabs(gtk_widget_get_opacity(window) - 1.0) > 0.005 ||
        fabs(gtk_widget_get_opacity(GTK_WIDGET(preferences->preview)) - 1.0) > 0.005 ||
        fabs(gtk_widget_get_opacity(GTK_WIDGET(preferences->wallpaper_preview)) - 0.60) > 0.005) goto done;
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
    if (preferences->draft.font_size != original_size || preferences->draft.window_opacity != original_opacity ||
        strcmp(preferences->draft.terminal_background, state.theme.terminal_background) != 0) goto done;
    {
        GFile *file = g_file_new_for_path(image);
        wallpaper_file_selected(preferences->window, file);
        g_object_unref(file);
    }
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
    copied = g_strdup(state.theme.wallpaper_path);
    if (!g_file_test(copied, G_FILE_TEST_IS_REGULAR) || strcmp(copied, image) == 0) goto done;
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
    g_object_unref(pixbuf);
    gtk_window_destroy(GTK_WINDOW(window));
    g_object_unref(window);
    g_free(state.profile);
    g_unsetenv("NIEVES_PROFILE");
    g_remove(path);
    g_remove(other);
    g_remove(image);
    if (copied != NULL) {
        char *wallpapers = g_path_get_dirname(copied);
        g_remove(copied);
        g_rmdir(wallpapers);
        g_free(wallpapers);
    }
    g_rmdir(directory);
    {
        char *parent = g_path_get_dirname(directory);
        g_rmdir(parent);
        g_free(parent);
    }
    g_rmdir(root);
    g_free(other);
    g_free(copied);
    g_free(image);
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

static gboolean preview_pixel(GtkWidget *window, GtkWidget *overlay, GtkWidget *picture, guint32 expected)
{
    graphene_rect_t bounds;
    if (!gtk_widget_get_visible(picture) || !gtk_widget_compute_bounds(picture, overlay, &bounds)) return FALSE;
    GtkSnapshot *snapshot = gtk_snapshot_new();
    gtk_widget_snapshot_child(window, overlay, snapshot);
    GskRenderNode *node = gtk_snapshot_free_to_node(snapshot);
    if (!node) return FALSE;
    g_autoptr(GdkTexture) frame = gsk_renderer_render_texture(gtk_native_get_renderer(GTK_NATIVE(window)), node, NULL);
    gsk_render_node_unref(node);
    int width = gdk_texture_get_width(frame), height = gdk_texture_get_height(frame);
    int column = MAX(0, (int)bounds.origin.x) + 5, row = MAX(0, (int)bounds.origin.y) + 5;
    if (column >= width || row >= height) return FALSE;
    g_autofree guint32 *pixels = g_new(guint32, (gsize)width * height);
    gdk_texture_download(frame, (guchar *)pixels, (gsize)width * 4);
    return (pixels[(gsize)row * width + column] & 0xffffff) == expected;
}

static int test_real_image_commands(void)
{
    char *directory = g_dir_make_tmp("nieves-image-test-XXXXXX", NULL);
    char *first = g_build_filename(directory, "first.png", NULL);
    char *second = g_build_filename(directory, "second.png", NULL);
    g_autofree char *pdf = g_build_filename(directory, "second.pdf", NULL);
    g_autofree char *converter = g_find_program_in_path("pdftoppm");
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
    if (converter) {
        cairo_surface_t *surface = cairo_pdf_surface_create(pdf, 60, 160);
        cairo_t *context = cairo_create(surface);
        cairo_set_source_rgb(context, 0, 0, 1);
        cairo_paint(context); cairo_show_page(context); cairo_destroy(context); cairo_surface_destroy(surface);
    }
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
    environment = g_environ_setenv(environment, "NIEVES_IMAGE_SOCKET", instance_socket_path, TRUE);
    environment = g_environ_setenv(environment, "NIEVES_APP_SOCKET", instance_socket_path, TRUE);
    environment = g_environ_setenv(environment, "NIEVES_TAB_ID", session->tab_id, TRUE);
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
                                  "icat --width 42 -H 31 first.png\r", "icat --width 2147483647 first.png\r"};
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
    vte_terminal_feed_child(test.terminal, "preview first.png\r", -1);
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
        if (!preview_pixel(window, overlay, image->picture, 0xff0000)) {
            g_printerr("preview reservó filas sin pintar la imagen\n");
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
    vte_terminal_feed_child(test.terminal, converter ? "preview second.pdf\r" : "preview second.png\r", -1);
    if (!wait_for_image_test(&test, 1)) goto done;
    image = terminal_images->data;
    if (!preview_pixel(window, overlay, image->picture, 0x0000ff)) {
        g_printerr("preview no pintó tras borrar el historial: marcador %ld, origen %ld\n", image->row, history_origin);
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
    g_remove(pdf);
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
    release_image_channel(session);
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

static int test_layout_slots(void)
{
    GtkWidget *window = gtk_window_new();
    GtkWidget *horizontal = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    GtkWidget *left = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    GtkWidget *right = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    GtkWidget *groups[4];
    int result = 0;
    g_object_ref_sink(window);
    for (int index = 0; index < 4; index++) {
        groups[index] = gtk_notebook_new();
        gtk_notebook_append_page(GTK_NOTEBOOK(groups[index]), gtk_label_new("page"), NULL);
    }
    gtk_paned_set_start_child(GTK_PANED(left), groups[0]);
    gtk_paned_set_end_child(GTK_PANED(left), groups[2]);
    gtk_paned_set_start_child(GTK_PANED(right), groups[1]);
    gtk_paned_set_end_child(GTK_PANED(right), groups[3]);
    gtk_paned_set_start_child(GTK_PANED(horizontal), left);
    gtk_paned_set_end_child(GTK_PANED(horizontal), right);
    gtk_window_set_child(GTK_WINDOW(window), horizontal);
    for (int index = 0; index < 4; index++)
        if (layout_slots(GTK_WINDOW(window), GTK_NOTEBOOK(groups[index])) != (1u << index)) result = 1;
    if (window_tab_count(GTK_WINDOW(window)) != 4) result = 1;
    g_object_set_data(G_OBJECT(window), "nieves-active-notebook", groups[3]);
    if (active_notebook(GTK_WINDOW(window)) != GTK_NOTEBOOK(groups[3])) result = 1;
    gtk_window_destroy(GTK_WINDOW(window));
    g_object_unref(window);
    if (result != 0) g_printerr("Falló el cálculo de casillas del árbol de pestañas\n");
    return result;
}

#if defined(GDK_WINDOWING_X11)
static gboolean test_window_stacked_above(GtkWindow *upper, GtkWindow *lower)
{
    GdkSurface *upper_surface = gtk_native_get_surface(GTK_NATIVE(upper));
    GdkSurface *lower_surface = gtk_native_get_surface(GTK_NATIVE(lower));
    Display *display = gdk_x11_display_get_xdisplay(gdk_surface_get_display(upper_surface));
    Atom actual_type;
    unsigned long count, remaining;
    unsigned char *values = NULL;
    int format, upper_index = -1, lower_index = -1;
    if (XGetWindowProperty(display, DefaultRootWindow(display), XInternAtom(display, "_NET_CLIENT_LIST_STACKING", False),
                           0, 4096, False, XA_WINDOW, &actual_type, &format, &count, &remaining,
                           &values) == Success && actual_type == XA_WINDOW && format == 32) {
        for (unsigned long index = 0; index < count; index++) {
            if (((Window *)values)[index] == gdk_x11_surface_get_xid(upper_surface)) upper_index = (int)index;
            if (((Window *)values)[index] == gdk_x11_surface_get_xid(lower_surface)) lower_index = (int)index;
        }
    }
    if (values != NULL) XFree(values);
    return lower_index >= 0 && upper_index > lower_index;
}
#endif

static int test_floating_window(void)
{
#if defined(GDK_WINDOWING_X11)
    GtkApplication *application = gtk_application_new("dev.nieves.terminal.floatingtest", G_APPLICATION_NON_UNIQUE);
    GtkWindow *window = NULL, *floating = NULL;
    GtkNotebook *source;
    GtkWidget *page, *button = NULL;
    ImageSession *session, *destination;
    gint64 deadline;
    int width, height, dragged;
    int result = 1;
    int stage = 0;
    if (!window_supports_above_display(gdk_display_get_default())) {
        g_object_unref(application);
        return 0;
    }
    if (!g_application_register(G_APPLICATION(application), NULL, NULL)) goto done;
    stage = 1;
    source = create_application_window(application, NULL, NULL, FALSE);
    if (source == NULL) goto done;
    window = GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(source)));
    g_object_ref(window);
    destination = g_object_get_data(G_OBJECT(gtk_notebook_get_nth_page(source, 0)), "nieves-session");
    add_terminal_tab(window, NULL);
    page = gtk_notebook_get_nth_page(source, 1);
    session = g_object_get_data(G_OBJECT(page), "nieves-session");
    if (session == NULL || destination == NULL) goto done;
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while ((session->child_pid <= 0 || destination->child_pid <= 0) && g_get_monotonic_time() < deadline) drag_dispatch();
    if (session->child_pid <= 0 || destination->child_pid <= 0) goto done;
    stage = 2;
    button = gtk_button_new();
    g_object_ref_sink(button);
    g_object_set_data(G_OBJECT(button), "nieves-floating", GINT_TO_POINTER(1));
    tab_move_new_window_clicked(GTK_BUTTON(button), session);
    floating = session->window;
    if (floating == window) { floating = NULL; goto done; }
    g_object_ref(floating);
    stage = 3;
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (g_object_get_data(G_OBJECT(floating), "nieves-window-above") == NULL && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
    if (g_object_get_data(G_OBJECT(floating), "nieves-window-above") == NULL ||
        !g_str_has_suffix(gtk_window_get_title(floating), " · encima")) goto done;
    stage = 4;
    gtk_window_present(window);
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while ((!gtk_window_is_active(window) || !test_window_stacked_above(floating, window)) &&
           g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
    if (!gtk_window_is_active(window) || !test_window_stacked_above(floating, window)) goto done;
    gtk_window_get_default_size(floating, &width, &height);
    if (width != 640 || height != 420 || gtk_widget_get_width(GTK_WIDGET(floating)) > 768 ||
        gtk_widget_get_height(GTK_WIDGET(floating)) > 540) goto done;
    stage = 5;
    if (!window_set_above(floating, FALSE)) goto done;
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (g_object_get_data(G_OBJECT(floating), "nieves-window-above") != NULL && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(1000);
    }
    if (g_object_get_data(G_OBJECT(floating), "nieves-window-above") != NULL ||
        g_str_has_suffix(gtk_window_get_title(floating), " · encima")) goto done;
    {
        Display *display = gdk_x11_display_get_xdisplay(gtk_widget_get_display(GTK_WIDGET(window)));
        XMoveResizeWindow(display, gdk_x11_surface_get_xid(gtk_native_get_surface(GTK_NATIVE(floating))), 30, 40, 480, 400);
        XMoveResizeWindow(display, gdk_x11_surface_get_xid(gtk_native_get_surface(GTK_NATIVE(window))), 650, 40, 480, 400);
        XFlush(display);
        gtk_window_present(floating);
        drag_dispatch();
    }
    stage = 6;
    dragged = test_real_split_drag(window, session, destination, DROP_CENTER);
    if (dragged < 0) {
        if (!move_session_into(session, source, FALSE)) goto done;
    } else if (dragged != 1) goto done;
    if (session->window != window) goto done;
    result = 0;
done:
    if (button != NULL) g_object_unref(button);
    if (floating != NULL) { gtk_window_destroy(floating); g_object_unref(floating); }
    if (window != NULL) { gtk_window_destroy(window); g_object_unref(window); }
    g_object_unref(application);
    if (result != 0) g_printerr("Falló la ventana flotante X11 en la etapa %d\n", stage);
    return result;
#else
    return 0;
#endif
}

static int test_tab_indicators(void)
{
    GtkWindow *window = GTK_WINDOW(gtk_window_new());
    GtkNotebook *notebook = create_tab_group(window);
    PreferencesState preferences = {0};
    ImageSession sessions[2] = {0};
    int result = 0;
    theme_load(&preferences.theme, "/nonexistent-nieves-test-theme");
    g_object_ref_sink(window);
    g_object_set_data(G_OBJECT(window), "preferences-state", &preferences);
    gtk_window_set_child(window, GTK_WIDGET(notebook));
    for (int index = 0; index < 2; index++) {
        sessions[index].window = window;
        sessions[index].page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        sessions[index].notebook = notebook;
        g_object_set_data(G_OBJECT(sessions[index].page), "nieves-session", &sessions[index]);
        gtk_notebook_append_page(notebook, sessions[index].page, create_tab_label(&sessions[index]));
    }
    gtk_window_present(window);
#if defined(GDK_WINDOWING_X11)
    if (GDK_IS_X11_DISPLAY(gtk_widget_get_display(GTK_WIDGET(window)))) {
        GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(window));
        Display *display = gdk_x11_display_get_xdisplay(gtk_widget_get_display(GTK_WIDGET(window)));
        XSetInputFocus(display, gdk_x11_surface_get_xid(surface), RevertToParent, CurrentTime);
        XFlush(display);
        drag_dispatch();
    }
#endif
    gtk_notebook_set_current_page(notebook, 0);
    sessions[1].command_state = COMMAND_RUNNING;
    sessions[1].command_started = g_get_monotonic_time() - 134 * G_USEC_PER_SEC;
    sessions[1].command_line = g_strdup("make test");
    {
        GtkWidget *terminal = vte_terminal_new();
        g_object_ref_sink(terminal);
        g_signal_connect(terminal, "commit", G_CALLBACK(on_terminal_commit), &sessions[1]);
        g_signal_emit_by_name(terminal, "commit", "x", 1u);
        if (!sessions[1].command_received_input) result = 1;
        sessions[1].command_received_input = FALSE;
        sessions[1].command_state = COMMAND_IDLE;
        g_signal_emit_by_name(terminal, "commit", "x", 1u);
        if (sessions[1].command_received_input) result = 1;
        sessions[1].command_state = COMMAND_RUNNING;
        g_object_unref(terminal);
    }
    refresh_tab_indicator(&sessions[1]);
    if (g_strcmp0(gtk_label_get_text(GTK_LABEL(sessions[1].indicator)), "◌") != 0 || sessions[1].indicator_timer == 0) result = 1;
    if (g_strcmp0(gtk_widget_get_tooltip_text(sessions[1].indicator), "make test · ejecutándose 2m 14s") != 0) result = 1;
    {
        guint timer = sessions[1].indicator_timer;
        mark_unseen_output(&sessions[1]);
        refresh_tab_indicator(&sessions[1]);
        if (!sessions[1].unseen_output || sessions[1].indicator_timer != timer) result = 1;
    }
    sessions[1].command_state = COMMAND_ERROR;
    sessions[1].command_status = 2;
    sessions[1].command_finished = g_get_monotonic_time();
    refresh_tab_indicator(&sessions[1]);
    if (g_strcmp0(gtk_label_get_text(GTK_LABEL(sessions[1].indicator)), "✗") != 0) result = 1;
    preferences.theme.tab_indicator_animate = 0;
    refresh_tab_indicator(&sessions[1]);
    if (sessions[1].indicator_timer != 0 || gtk_widget_get_opacity(sessions[1].indicator) != 1.0) result = 1;
    gtk_notebook_set_current_page(notebook, 1);
    refresh_tab_indicator(&sessions[1]);
    if (gtk_window_is_active(window) && (sessions[1].command_state != COMMAND_IDLE || sessions[1].unseen_output)) result = 1;
    sessions[0].unseen_output = TRUE;
    refresh_tab_indicator(&sessions[0]);
    if (g_strcmp0(gtk_label_get_text(GTK_LABEL(sessions[0].indicator)), "●") != 0) result = 1;
    preferences.theme.tab_indicators = 0;
    wallpaper_apply_window(window, &preferences.theme);
    if (g_strcmp0(gtk_label_get_text(GTK_LABEL(sessions[0].indicator)), "") != 0) result = 1;
    for (int index = 0; index < 2; index++) {
        if (sessions[index].indicator_timer != 0) g_source_remove(sessions[index].indicator_timer);
        g_free(sessions[index].command_line);
    }
    g_object_set_data(G_OBJECT(window), "nieves-closing-window", GINT_TO_POINTER(1));
    gtk_window_destroy(window);
    while (g_main_context_iteration(NULL, FALSE)) {}
    g_object_unref(window);
    if (result != 0) g_printerr("Falló la matriz básica de indicadores\n");
    return result;
}

typedef struct {
    guint parent;
    guint64 rss_kib;
} PerfProcess;

static guint64 perf_process_tree_rss(guint64 *own_rss, guint *process_count)
{
    GHashTable *processes = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
    GDir *directory = g_dir_open("/proc", 0, NULL);
    const char *entry;
    GHashTableIter iterator;
    gpointer key, value;
    guint64 total = 0;
    *own_rss = 0;
    *process_count = 0;
    if (directory == NULL) { g_hash_table_unref(processes); return 0; }
    while ((entry = g_dir_read_name(directory)) != NULL) {
        char *path, *contents = NULL;
        PerfProcess *process;
        guint pid;
        if (!g_ascii_isdigit(entry[0]) || strspn(entry, "0123456789") != strlen(entry)) continue;
        pid = (guint)g_ascii_strtoull(entry, NULL, 10);
        path = g_build_filename("/proc", entry, "status", NULL);
        if (!g_file_get_contents(path, &contents, NULL, NULL)) { g_free(path); continue; }
        process = g_new0(PerfProcess, 1);
        {
            char **lines = g_strsplit(contents, "\n", -1);
            for (guint index = 0; lines[index] != NULL; index++) {
                guint64 rss;
                if (sscanf(lines[index], "PPid: %u", &process->parent) == 1) continue;
                if (sscanf(lines[index], "VmRSS: %" G_GUINT64_FORMAT, &rss) == 1) process->rss_kib = rss;
            }
            g_strfreev(lines);
        }
        g_hash_table_insert(processes, GUINT_TO_POINTER(pid), process);
        g_free(contents);
        g_free(path);
    }
    g_dir_close(directory);
    g_hash_table_iter_init(&iterator, processes);
    while (g_hash_table_iter_next(&iterator, &key, &value)) {
        guint ancestor = GPOINTER_TO_UINT(key);
        PerfProcess *process = value;
        for (guint depth = 0; ancestor != 0 && depth < 64; depth++) {
            PerfProcess *parent;
            if (ancestor == (guint)getpid()) {
                total += process->rss_kib;
                (*process_count)++;
                if (key == GUINT_TO_POINTER((guint)getpid())) *own_rss = process->rss_kib;
                break;
            }
            parent = g_hash_table_lookup(processes, GUINT_TO_POINTER(ancestor));
            if (parent == NULL || parent->parent == ancestor) break;
            ancestor = parent->parent;
        }
    }
    g_hash_table_unref(processes);
    return total;
}

static guint64 perf_snapshot(const char *phase)
{
    guint64 own, total;
    guint processes;
    total = perf_process_tree_rss(&own, &processes);
    g_print("PERF %s gui_rss_kib=%" G_GUINT64_FORMAT " tree_rss_kib=%" G_GUINT64_FORMAT " processes=%u fds=%u\n",
            phase, own, total, processes, count_descriptors());
    return own;
}

static void perf_http_response(SoupServer *server, SoupServerMessage *message, const char *path,
                               GHashTable *query, gpointer data)
{
    guint *requests = data;
    (void)server; (void)path; (void)query;
    (*requests)++;
    soup_server_message_set_status(message, SOUP_STATUS_OK, NULL);
    soup_server_message_set_response(message, "text/plain", SOUP_MEMORY_STATIC, "performance-ok", 14);
}

static int test_multitasking_performance(GtkApplication *application, guint64 *closed_rss)
{
    GtkWindow *windows[2] = {NULL, NULL};
    ImageSession *terminals[8] = {NULL};
    Note *rest_notes[2] = {NULL};
    SoupServer *server = soup_server_new(NULL, NULL);
    GError *error = NULL;
    char *directory = g_dir_make_tmp("nieves-performance-XXXXXX", &error);
    char *source = NULL, *source_path = NULL, *request = NULL, *config_dir = NULL, *config_path = NULL, *config = NULL;
    guint requests = 0, port = 0;
    GSList *uris = NULL;
    gint64 started = g_get_monotonic_time(), workload_start, deadline;
    gint64 longest_dispatch = 0;
    guint64 peak_own = 0, peak_tree = 0;
    guint peak_processes = 0;
    struct rusage usage, initial_usage;
    int result = 1;
    if (directory == NULL) goto done;
    g_setenv("XDG_CONFIG_HOME", directory, TRUE);
    g_setenv("XDG_CACHE_HOME", directory, TRUE);
    g_setenv("XDG_STATE_HOME", directory, TRUE);
    g_setenv("HOME", directory, TRUE);
    config_dir = g_build_filename(directory, "nieves-terminal", NULL);
    config_path = g_build_filename(config_dir, "nieves.conf", NULL);
    config = g_strdup_printf("fnote_dir = %s\n", directory);
    if (g_mkdir_with_parents(config_dir, 0700) != 0 || !g_file_set_contents(config_path, config, -1, &error)) goto done;
    soup_server_add_handler(server, NULL, perf_http_response, &requests, NULL);
    if (!soup_server_listen_local(server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, &error)) goto done;
    uris = soup_server_get_uris(server);
    if (uris == NULL) goto done;
    port = g_uri_get_port(uris->data);
    request = g_strdup_printf("GET http://127.0.0.1:%u/\n", port);
    source_path = g_build_filename(directory, "workload.c", NULL);
    {
        GString *builder = g_string_new("#include <stdint.h>\n");
        for (guint index = 0; index < 1200; index++)
            g_string_append_printf(builder, "uint64_t function_%u(uint64_t value) { return (value * %u + %u) ^ (value >> 3); }\n", index, index + 3, index);
        source = g_string_free(builder, FALSE);
    }
    if (!g_file_set_contents(source_path, source, -1, &error)) goto done;
    perf_snapshot("baseline");
    getrusage(RUSAGE_SELF, &initial_usage);
    for (guint window_index = 0; window_index < 2; window_index++) {
        GtkNotebook *group;
        activate(application, directory);
        windows[window_index] = gtk_application_get_active_window(application);
        if (windows[window_index] == NULL) goto done;
        g_object_ref(windows[window_index]);
        group = window_notebook(windows[window_index], FALSE);
        terminals[window_index * 4] = g_object_get_data(G_OBJECT(gtk_notebook_get_nth_page(group, 0)), "nieves-session");
        for (guint index = 1; index < 4; index++) {
            GtkWidget *page = add_terminal_tab_in_group(windows[window_index], group, directory);
            terminals[window_index * 4 + index] = g_object_get_data(G_OBJECT(page), "nieves-session");
        }
        if (!add_note_tab_internal(windows[window_index], directory, NULL, source, NULL, -1, FALSE) ||
            !add_note_tab_internal(windows[window_index], directory, NULL, request, NULL, -1, TRUE)) goto done;
        rest_notes[window_index] = active_session(windows[window_index])->note;
        if (rest_notes[window_index] == NULL || !rest_notes[window_index]->is_rest || !layout_apply(windows[window_index], 7)) goto done;
        {
            GtkNotebook *groups[4];
            if (window_groups(windows[window_index], groups) != 4) goto done;
        }
    }
    deadline = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
    for (;;) {
        gboolean ready = TRUE;
        while (g_main_context_iteration(NULL, FALSE)) {}
        for (guint index = 0; index < 8; index++)
            if (terminals[index]->child_pid <= 0 || session_has_active_process(terminals[index])) ready = FALSE;
        if (ready) break;
        if (g_get_monotonic_time() >= deadline) goto done;
        g_usleep(1000);
    }
    perf_snapshot("windows_ready");
    workload_start = g_get_monotonic_time();
    for (guint index = 0; index < 8; index++) {
        char *command = (index == 0 || index == 4) ? g_strdup_printf("cc -O2 -c workload.c -o build-%u.o\n", index) :
            (index == 2 || index == 6) ? g_strdup_printf("fnote --run 'seq 1 8000' -c capture-%u --open -q\n", index) :
                                         g_strdup("seq 1 8000\n");
        vte_terminal_feed_child(terminals[index]->terminal, command, -1);
        g_free(command);
    }
    for (guint index = 0; index < 2; index++) rest_send_current(rest_notes[index]);
    deadline = g_get_monotonic_time() + 45 * G_USEC_PER_SEC;
    for (;;) {
        gboolean complete = requests == 2;
        guint64 own, tree;
        guint processes;
        gint64 dispatch_start = g_get_monotonic_time();
        while (g_main_context_iteration(NULL, FALSE)) {}
        longest_dispatch = MAX(longest_dispatch, g_get_monotonic_time() - dispatch_start);
        for (guint index = 0; index < 8; index++)
            if (terminals[index]->command_finished < workload_start) complete = FALSE;
        for (guint index = 0; index < 2; index++)
            if (rest_notes[index]->request_cancel != NULL) complete = FALSE;
        tree = perf_process_tree_rss(&own, &processes);
        peak_own = MAX(peak_own, own);
        peak_tree = MAX(peak_tree, tree);
        peak_processes = MAX(peak_processes, processes);
        if (complete) break;
        if (g_get_monotonic_time() >= deadline) goto done;
        g_usleep(100000);
    }
    for (guint index = 0; index < 8; index++) if (terminals[index]->command_status != 0) goto done;
    for (guint index = 0; index < 2; index++) {
        GtkTextIter start, end;
        GtkTextBuffer *buffer;
        char *response, *prefix, *capture = NULL;
        GPtrArray *notes;
        if (rest_notes[index]->response_view == NULL) goto done;
        buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(rest_notes[index]->response_view));
        gtk_text_buffer_get_bounds(buffer, &start, &end);
        response = gtk_text_buffer_get_text(buffer, &start, &end, FALSE);
        if (strstr(response, "performance-ok") == NULL) { g_free(response); goto done; }
        g_free(response);
        notes = fnote_list(directory, directory, &error);
        if (notes == NULL) goto done;
        prefix = g_strdup_printf("capture-%u-", index == 0 ? 2 : 6);
        for (guint item = 0; item < notes->len; item++) {
            const char *path = g_ptr_array_index(notes, item);
            char *name = g_path_get_basename(path);
            gboolean matches = g_str_has_prefix(name, prefix);
            g_free(name);
            if (matches) {
                capture = fnote_read(path, directory, &error);
                break;
            }
        }
        g_free(prefix);
        g_ptr_array_unref(notes);
        if (capture == NULL) goto done;
        if (strstr(capture, "8000\n") == NULL) { g_free(capture); goto done; }
        g_free(capture);
    }
    getrusage(RUSAGE_SELF, &usage);
        g_print("PERF workload windows=2 groups=8 terminals=8 notes=2 captures=2 rest=2 requests=%u compilations=2 elapsed_ms=%" G_GINT64_FORMAT
            " peak_gui_rss_kib=%" G_GUINT64_FORMAT " peak_tree_rss_kib=%" G_GUINT64_FORMAT " peak_processes=%u gui_setup_and_work_cpu_ms=%ld max_dispatch_ms=%" G_GINT64_FORMAT "\n",
            requests, (g_get_monotonic_time() - workload_start) / 1000, peak_own, peak_tree, peak_processes,
            (long)((usage.ru_utime.tv_sec - initial_usage.ru_utime.tv_sec + usage.ru_stime.tv_sec - initial_usage.ru_stime.tv_sec) * 1000 +
               (usage.ru_utime.tv_usec - initial_usage.ru_utime.tv_usec + usage.ru_stime.tv_usec - initial_usage.ru_stime.tv_usec) / 1000),
            longest_dispatch / 1000);
    perf_snapshot("work_complete");
    result = 0;
done:
    if (error != NULL) { g_printerr("PERF error: %s\n", error->message); g_clear_error(&error); }
    if (result != 0) g_printerr("PERF fallo o tiempo agotado: requests=%u\n", requests);
    for (guint index = 0; index < 2; index++) if (windows[index] != NULL) {
        g_object_set_data(G_OBJECT(windows[index]), "nieves-closing-window", GINT_TO_POINTER(1));
        gtk_window_destroy(windows[index]);
        g_object_unref(windows[index]);
    }
    while (g_main_context_iteration(NULL, FALSE)) {}
    *closed_rss = perf_snapshot("windows_closed");
#if defined(__GLIBC__)
    malloc_trim(0);
    perf_snapshot("windows_trimmed");
#endif
    g_print("PERF total_ms=%" G_GINT64_FORMAT " artifacts=%s\n", (g_get_monotonic_time() - started) / 1000, directory != NULL ? directory : "none");
    soup_server_disconnect(server);
    g_object_unref(server);
    g_slist_free_full(uris, (GDestroyNotify)g_uri_unref);
    g_free(request);
    g_free(config);
    g_free(config_path);
    g_free(config_dir);
    g_free(source);
    g_free(source_path);
    g_free(directory);
    return result;
}

static int test_layout_designs(void)
{
    static const guint masks[8][4] = {
        {15, 0, 0, 0}, {5, 10, 0, 0}, {3, 12, 0, 0}, {1, 10, 4, 0},
        {5, 2, 8, 0}, {1, 2, 12, 0}, {3, 4, 8, 0}, {1, 2, 4, 8}
    };
    GtkWindow *window = GTK_WINDOW(gtk_window_new());
    GtkNotebook *notebook = create_tab_group(window), *groups[4];
    ImageSession sessions[4] = {0};
    GtkWidget *pages[4];
    int result = 0;
    g_object_ref_sink(window);
    gtk_window_set_child(window, GTK_WIDGET(notebook));
    for (int index = 0; index < 4; index++) {
        pages[index] = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        sessions[index].window = window;
        sessions[index].page = pages[index];
        sessions[index].focus_widget = pages[index];
        g_object_set_data(G_OBJECT(pages[index]), "nieves-session", &sessions[index]);
        gtk_notebook_append_page(notebook, pages[index], gtk_label_new("test"));
    }
    set_active_group(window, notebook);
    for (int design = 0; design < 8 && result == 0; design++) {
        guint count;
        GtkWidget *choice = gtk_button_new();
        g_object_ref_sink(choice);
        g_object_set_data(G_OBJECT(choice), "nieves-layout", GINT_TO_POINTER(design));
        tab_layout_clicked(GTK_BUTTON(choice), &sessions[0]);
        g_object_unref(choice);
        if (window_tab_count(window) != 4) { result = 1; break; }
        count = window_groups(window, groups);
        for (guint index = 0; index < count; index++)
            if (layout_slots(window, groups[index]) != masks[design][index] || gtk_notebook_get_n_pages(groups[index]) == 0) result = 1;
        if (count < 4 && masks[design][count] != 0) result = 1;
        for (int index = 0; index < 4; index++)
            if (sessions[index].page != pages[index] || gtk_notebook_page_num(sessions[index].notebook, pages[index]) < 0) result = 1;
    }
    for (int slot = 0; slot < 4 && result == 0; slot++) {
        GtkNotebook *removed_group;
        GtkWidget *removed_page, *label;
        if (!layout_apply(window, 7)) { result = 1; break; }
        removed_group = layout_group_at(window_content(window), 1u << slot);
        removed_page = gtk_notebook_get_nth_page(removed_group, 0);
        label = gtk_notebook_get_tab_label(removed_group, removed_page);
        g_object_ref(removed_page);
        g_object_ref(label);
        gtk_notebook_remove_page(removed_group, 0);
        reconcile_tab_groups(window);
        if (window_groups(window, groups) != 3 || window_tab_count(window) != 3) result = 1;
        gtk_notebook_append_page(groups[0], removed_page, label);
        g_object_unref(label);
        g_object_unref(removed_page);
        if (window_tab_count(window) != 4) result = 1;
    }
    g_object_set_data(G_OBJECT(window), "nieves-closing-window", GINT_TO_POINTER(1));
    gtk_window_destroy(window);
    while (g_main_context_iteration(NULL, FALSE)) {}
    g_object_unref(window);
    if (result != 0) g_printerr("Falló la aplicación de los ocho diseños\n");
    return result;
}

static int test_layout_ratios(void)
{
    GtkWindow *window = GTK_WINDOW(gtk_window_new());
    GtkWidget *paned = layout_make_paned(GTK_ORIENTATION_HORIZONTAL, gtk_notebook_new(), gtk_notebook_new());
    SplitRatio *ratio = g_object_get_data(G_OBJECT(paned), "nieves-split-ratio");
    GtkGesture *gesture = gtk_gesture_click_new();
    JsonParser *parser = json_parser_new();
    char *status;
    int result = 0;
    g_object_ref_sink(window);
    gtk_window_set_child(window, paned);
    gtk_widget_add_controller(paned, GTK_EVENT_CONTROLLER(gesture));
    gtk_widget_allocate(paned, 400, 200, -1, NULL);
    split_ratio_tick(paned, NULL, ratio);
    gtk_paned_set_position(GTK_PANED(paned), 100);
    split_ratio_tick(paned, NULL, ratio);
    if (fabs(ratio->ratio - 0.25) > 0.01) result = 1;
    gtk_widget_allocate(paned, 800, 200, -1, NULL);
    split_ratio_tick(paned, NULL, ratio);
    if (abs(gtk_paned_get_position(GTK_PANED(paned)) - 200) > 2) result = 1;
    status = layout_status(window);
    if (!json_parser_load_from_data(parser, status, -1, NULL) ||
        fabs(json_object_get_double_member(json_node_get_object(json_parser_get_root(parser)), "ratio") - 0.25) > 0.01)
        result = 1;
    g_free(status);
    split_divider_pressed(GTK_GESTURE_CLICK(gesture), 2, 200, 30, paned);
    if (fabs(ratio->ratio - 0.5) > 0.01 || abs(gtk_paned_get_position(GTK_PANED(paned)) - 400) > 2) result = 1;
    gtk_paned_set_shrink_start_child(GTK_PANED(paned), FALSE);
    gtk_paned_set_shrink_end_child(GTK_PANED(paned), FALSE);
    gtk_widget_set_size_request(gtk_paned_get_start_child(GTK_PANED(paned)), 200, -1);
    gtk_widget_set_size_request(gtk_paned_get_end_child(GTK_PANED(paned)), 200, -1);
    gtk_paned_set_position(GTK_PANED(paned), 600);
    split_ratio_tick(paned, NULL, ratio);
    gtk_widget_allocate(paned, 450, 200, -1, NULL);
    split_ratio_tick(paned, NULL, ratio);
    gtk_widget_allocate(paned, 450, 200, -1, NULL);
    split_ratio_tick(paned, NULL, ratio);
    gtk_widget_allocate(paned, 800, 200, -1, NULL);
    split_ratio_tick(paned, NULL, ratio);
    if (fabs(ratio->ratio - 0.75) > 0.01 || abs(gtk_paned_get_position(GTK_PANED(paned)) - 600) > 2) result = 1;
    g_object_unref(parser);
    gtk_window_destroy(window);
    g_object_unref(window);
    if (result != 0) g_printerr("Falló el mantenimiento de proporciones del divisor\n");
    return result;
}

#if defined(GDK_WINDOWING_X11)
static gboolean test_drag_outside(ImageSession *session, int end_x, int end_y)
{
    void *library = dlopen("libXtst.so.6", RTLD_NOW | RTLD_LOCAL), *symbol;
    int (*motion)(Display *, int, int, int, unsigned long) = NULL;
    int (*button)(Display *, unsigned int, Bool, unsigned long) = NULL;
    GtkWindow *window = session->window;
    GtkWidget *label = gtk_notebook_get_tab_label(session->notebook, session->page);
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(window));
    graphene_rect_t bounds;
    Display *display;
    Window ignored;
    int origin_x, origin_y, start_x, start_y;
    gboolean detached = FALSE;
    if (library == NULL) return FALSE;
    symbol = dlsym(library, "XTestFakeMotionEvent"); memcpy(&motion, &symbol, sizeof(motion));
    symbol = dlsym(library, "XTestFakeButtonEvent"); memcpy(&button, &symbol, sizeof(button));
    if (motion == NULL || button == NULL || !GDK_IS_X11_SURFACE(surface) || label == NULL ||
        !gtk_widget_compute_bounds(label, GTK_WIDGET(window), &bounds)) goto done;
    display = gdk_x11_display_get_xdisplay(gdk_surface_get_display(surface));
    if (!XTranslateCoordinates(display, gdk_x11_surface_get_xid(surface), DefaultRootWindow(display),
                               0, 0, &origin_x, &origin_y, &ignored)) goto done;
    start_x = origin_x + (int)(bounds.origin.x + MIN(bounds.size.width / 3, 20));
    start_y = origin_y + (int)(bounds.origin.y + bounds.size.height / 2);
    motion(display, -1, start_x, start_y, CurrentTime); XFlush(display); drag_dispatch();
    button(display, 1, True, CurrentTime); XFlush(display); drag_dispatch();
    for (int step = 1; step <= 20; step++) {
        motion(display, -1, start_x + (end_x - start_x) * step / 20,
               start_y + (end_y - start_y) * step / 20, CurrentTime);
        XFlush(display); drag_dispatch();
    }
    button(display, 1, False, CurrentTime); XFlush(display);
    for (int step = 0; step < 30 && session->window == window; step++) drag_dispatch();
    detached = session->window != window;
done:
    dlclose(library);
    return detached;
}

static int test_cross_window_drag(void)
{
    GtkApplication *application = gtk_application_new("dev.nieves.terminal.dragtest", G_APPLICATION_NON_UNIQUE);
    GtkWindow *source = NULL, *destination = NULL, *separated = NULL;
    GtkNotebook *source_group, *destination_group, *new_group = NULL;
    ImageSession *moving, *staying;
    Display *display;
    GPid moving_pid = 0, staying_pid = 0;
    gint64 deadline;
    int result = 1, dragged;
    if (!g_application_register(G_APPLICATION(application), NULL, NULL)) goto done;
    activate(application, NULL);
    source = gtk_application_get_active_window(application);
    if (source == NULL) goto done;
    g_object_ref(source);
    activate(application, NULL);
    destination = gtk_application_get_active_window(application);
    if (destination == NULL || destination == source) goto done;
    g_object_ref(destination);
    if (!GDK_IS_X11_DISPLAY(gtk_widget_get_display(GTK_WIDGET(source)))) {
        g_printerr("SKIP: el arrastre entre ventanas requiere X11 y XTest\n");
        result = 0;
        goto done;
    }
    display = gdk_x11_display_get_xdisplay(gtk_widget_get_display(GTK_WIDGET(source)));
    XMoveResizeWindow(display, gdk_x11_surface_get_xid(gtk_native_get_surface(GTK_NATIVE(source))), 30, 40, 480, 400);
    XMoveResizeWindow(display, gdk_x11_surface_get_xid(gtk_native_get_surface(GTK_NATIVE(destination))), 650, 40, 480, 400);
    XFlush(display);
    source_group = window_notebook(source, FALSE);
    destination_group = window_notebook(destination, FALSE);
    moving = g_object_get_data(G_OBJECT(gtk_notebook_get_nth_page(source_group, 0)), "nieves-session");
    staying = g_object_get_data(G_OBJECT(gtk_notebook_get_nth_page(destination_group, 0)), "nieves-session");
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while ((moving->child_pid <= 0 || staying->child_pid <= 0) && g_get_monotonic_time() < deadline) drag_dispatch();
    moving_pid = moving->child_pid;
    staying_pid = staying->child_pid;
    if (moving_pid <= 0 || staying_pid <= 0) goto done;
    drag_dispatch();
    {
        char *group = g_strdup(gtk_notebook_get_group_name(source_group));
        gtk_notebook_set_group_name(source_group, "nieves-foreign-instance");
        dragged = test_real_split_drag_check(destination, moving, staying, DROP_CENTER, TRUE);
        gtk_notebook_set_group_name(source_group, group);
        g_free(group);
        if (dragged < 0) { result = 0; goto done; }
        if (dragged != 0 || moving->window != source || gtk_notebook_get_n_pages(destination_group) != 1) goto done;
    }
    dragged = test_real_split_drag(destination, moving, staying, DROP_CENTER);
    if (dragged < 0) { result = 0; goto done; }
    if (dragged != 1 || moving->window != destination || gtk_notebook_get_n_pages(destination_group) != 2 ||
        g_object_get_data(G_OBJECT(source), "nieves-closing-window") == NULL ||
        kill(moving_pid, 0) != 0 || kill(staying_pid, 0) != 0) goto done;
    {
        int width, height;
        gtk_widget_set_size_request(GTK_WIDGET(destination_group), -1, -1);
        g_signal_emit_by_name(moving->terminal, "char-size-changed", 10u, 20u);
        gtk_widget_get_size_request(GTK_WIDGET(destination_group), &width, &height);
        if (width <= 0 || height <= 0) goto done;
    }
    if (test_drag_outside(moving, 550, 700)) {
        Window ignored;
        int x, y;
        separated = g_object_ref(moving->window);
        new_group = moving->notebook;
        if (!XTranslateCoordinates(display, gdk_x11_surface_get_xid(gtk_native_get_surface(GTK_NATIVE(separated))),
                                   DefaultRootWindow(display), 0, 0, &x, &y, &ignored) || x != 550 || y != 700) goto done;
        g_print("XTest: fusión, desprendimiento y refusión con procesos intactos\n");
    } else {
        g_printerr("SKIP: el desprendimiento XTest fuera de la ventana requiere verificación manual\n");
        g_signal_emit_by_name(destination_group, "create-window", moving->page, &new_group);
        if (new_group == NULL) goto done;
        separated = GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(new_group)));
        g_object_ref(separated);
        {
            GtkWidget *page = moving->page, *label = gtk_notebook_get_tab_label(destination_group, page);
            g_object_ref(page); g_object_ref(label);
            gtk_notebook_detach_tab(destination_group, page);
            gtk_notebook_append_page(new_group, page, label);
            g_object_unref(label); g_object_unref(page);
        }
    }
    XMoveResizeWindow(display, gdk_x11_surface_get_xid(gtk_native_get_surface(GTK_NATIVE(separated))), 30, 40, 480, 400);
    XFlush(display);
    drag_dispatch();
    if (test_real_split_drag(destination, moving, staying, DROP_CENTER) != 1 || moving->window != destination ||
        gtk_notebook_get_n_pages(destination_group) != 2 ||
        g_object_get_data(G_OBJECT(separated), "nieves-closing-window") == NULL ||
        moving->child_pid != moving_pid || staying->child_pid != staying_pid ||
        kill(moving_pid, 0) != 0 || kill(staying_pid, 0) != 0) goto done;
    result = 0;
done:
    if (source != NULL) { g_object_set_data(G_OBJECT(source), "nieves-allow-close", GINT_TO_POINTER(1)); gtk_window_close(source); g_object_unref(source); }
    if (separated != NULL) { g_object_set_data(G_OBJECT(separated), "nieves-allow-close", GINT_TO_POINTER(1)); gtk_window_close(separated); g_object_unref(separated); }
    if (destination != NULL) { g_object_set_data(G_OBJECT(destination), "nieves-allow-close", GINT_TO_POINTER(1)); gtk_window_close(destination); g_object_unref(destination); }
    deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (g_get_monotonic_time() < deadline &&
           ((moving_pid > 0 && kill(moving_pid, 0) == 0) || (staying_pid > 0 && kill(staying_pid, 0) == 0))) drag_dispatch();
    g_object_unref(application);
    if (result != 0) g_printerr("Falló el ciclo de arrastre entre ventanas\n");
    return result;
}
#endif

static int test_split_indicator_transitions(void)
{
    GtkWidget *overlay = gtk_overlay_new();
    GtkWindow *window = GTK_WINDOW(gtk_window_new());
    GtkSettings *settings = gtk_settings_get_default();
    GtkWidget *indicator;
    gboolean animations;
    gint64 deadline;
    int result = 0;
    g_object_ref_sink(overlay);
    g_object_ref_sink(window);
    setup_split_indicator(overlay);
    for (int zone = DROP_CENTER; zone <= DROP_DOWN; zone++) {
        char key[32];
        GtkWidget *indicator, *fill;
        g_snprintf(key, sizeof(key), "nieves-split-zone-%d", zone);
        indicator = g_object_get_data(G_OBJECT(overlay), key);
        if (!GTK_IS_REVEALER(indicator)) { result = 1; break; }
        fill = gtk_revealer_get_child(GTK_REVEALER(indicator));
        if (gtk_widget_get_can_target(indicator) || gtk_widget_get_can_target(fill) ||
            gtk_revealer_get_reveal_child(GTK_REVEALER(indicator)) ||
            gtk_revealer_get_transition_type(GTK_REVEALER(indicator)) != GTK_REVEALER_TRANSITION_TYPE_CROSSFADE ||
            gtk_revealer_get_transition_duration(GTK_REVEALER(indicator)) != 140) { result = 1; break; }
        set_split_indicator(indicator, TRUE, TRUE);
        if (!gtk_revealer_get_reveal_child(GTK_REVEALER(indicator)) || !gtk_widget_has_css_class(fill, "active")) { result = 1; break; }
        set_split_indicator(indicator, TRUE, FALSE);
        if (!gtk_revealer_get_reveal_child(GTK_REVEALER(indicator)) || gtk_widget_has_css_class(fill, "active")) { result = 1; break; }
        set_split_indicator(indicator, FALSE, FALSE);
        if (gtk_revealer_get_reveal_child(GTK_REVEALER(indicator))) { result = 1; break; }
    }
    g_object_get(settings, "gtk-enable-animations", &animations, NULL);
    g_object_set(settings, "gtk-enable-animations", TRUE, NULL);
    gtk_overlay_set_child(GTK_OVERLAY(overlay), gtk_box_new(GTK_ORIENTATION_VERTICAL, 0));
    indicator = g_object_get_data(G_OBJECT(overlay), "nieves-split-zone-0");
    gtk_widget_set_size_request(indicator, 100, 100);
    gtk_window_set_default_size(window, 300, 200);
    gtk_window_set_child(window, overlay);
    gtk_window_present(window);
    deadline = g_get_monotonic_time() + 200 * G_TIME_SPAN_MILLISECOND;
    while (g_get_monotonic_time() < deadline) { while (g_main_context_iteration(NULL, FALSE)) {} g_usleep(1000); }
    set_split_indicator(indicator, TRUE, TRUE);
    if (gtk_revealer_get_child_revealed(GTK_REVEALER(indicator))) result = 1;
    deadline = g_get_monotonic_time() + 400 * G_TIME_SPAN_MILLISECOND;
    while (g_get_monotonic_time() < deadline) { while (g_main_context_iteration(NULL, FALSE)) {} g_usleep(1000); }
    if (!gtk_revealer_get_child_revealed(GTK_REVEALER(indicator))) result = 1;
    g_object_set(settings, "gtk-enable-animations", FALSE, NULL);
    set_split_indicator(indicator, FALSE, FALSE);
    deadline = g_get_monotonic_time() + 80 * G_TIME_SPAN_MILLISECOND;
    while (g_get_monotonic_time() < deadline) { while (g_main_context_iteration(NULL, FALSE)) {} g_usleep(1000); }
    if (gtk_revealer_get_child_revealed(GTK_REVEALER(indicator))) result = 1;
    g_object_set(settings, "gtk-enable-animations", animations, NULL);
    gtk_window_destroy(window);
    g_object_unref(window);
    g_object_unref(overlay);
    if (result != 0) g_printerr("Falló la transición de las zonas de arrastre\n");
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
    if (!setup_instance_socket(g_getenv("XDG_RUNTIME_DIR"))) return 1;
    atexit(close_instance_socket);
    if (test_split_indicator_transitions() != 0) return 1;
    if (g_getenv("NIEVES_TEST_PERF") != NULL) {
        GtkApplication *application = gtk_application_new("dev.nieves.terminal.performance", G_APPLICATION_NON_UNIQUE);
        GError *error = NULL;
        guint64 closed_rss[3] = {0, 0, 0};
        if (!g_application_register(G_APPLICATION(application), NULL, &error)) {
            g_printerr("PERF error: %s\n", error->message);
            g_clear_error(&error);
            g_object_unref(application);
            return 1;
        }
        for (guint round = 1; round <= 3; round++) {
            g_print("PERF round=%u\n", round);
            if (test_multitasking_performance(application, &closed_rss[round - 1]) != 0) {
                g_object_unref(application);
                return 1;
            }
        }
        g_print("PERF round_growth closed_1_kib=%" G_GUINT64_FORMAT " closed_3_kib=%" G_GUINT64_FORMAT " delta_kib=%" G_GINT64_FORMAT "\n",
            closed_rss[0], closed_rss[2], (gint64)closed_rss[2] - (gint64)closed_rss[0]);
        g_object_unref(application);
        return 0;
    }
    if (g_getenv("NIEVES_TEST_FLOATING_ONLY") != NULL) return test_floating_window();
    if (g_getenv("NIEVES_TEST_LAYOUT_ONLY") != NULL) return test_layout_slots() || test_layout_designs() || test_layout_ratios() || test_tab_indicators();
    if (g_getenv("NIEVES_TEST_CONFIG_ONLY") != NULL) return test_opacity_config();
    if (g_getenv("NIEVES_TEST_LINKS_ONLY") != NULL) return test_terminal_links();
#if defined(GDK_WINDOWING_X11)
    if (g_getenv("NIEVES_TEST_MOUSE_DIAGNOSE") != NULL) return diagnose_terminal_mouse_click();
    if (g_getenv("NIEVES_TEST_NEX_MOUSE_DIAGNOSE") != NULL) return diagnose_nex_mouse_click();
#endif
    if (g_getenv("NIEVES_TEST_SHORTCUTS_ONLY") != NULL) return test_terminal_shortcuts();
    if (g_getenv("NIEVES_TEST_CLIPBOARD_ONLY") != NULL) return test_native_clipboard();
    if (g_getenv("NIEVES_TEST_SESSIONS_ONLY") != NULL) return test_session_image_isolation();
    if (g_getenv("NIEVES_TEST_WALLPAPER_ONLY") != NULL) return test_wallpaper();
    if (g_getenv("NIEVES_TEST_PREFERENCES_ONLY") != NULL) return test_preferences_draft();
    if (g_getenv("NIEVES_TEST_TABS_ONLY") != NULL) return test_tab_sessions();
#if defined(GDK_WINDOWING_X11)
    if (g_getenv("NIEVES_TEST_CROSS_DRAG_ONLY") != NULL) return test_cross_window_drag();
#endif
    if (g_getenv("NIEVES_TEST_RELOAD_ONLY") != NULL) return test_terminal_reload();
    if (g_getenv("NIEVES_TEST_IMAGES_ONLY") != NULL || g_getenv("NIEVES_TEST_IMAGE_SIZES_ONLY") != NULL)
        return test_real_image_commands();
    if (test_layout_slots() != 0 || test_layout_designs() != 0 || test_layout_ratios() != 0 || test_tab_indicators() != 0 || test_tab_sessions() != 0) return 1;
#if defined(GDK_WINDOWING_X11)
    if (test_cross_window_drag() != 0) return 1;
#endif
    if (test_session_image_isolation() != 0) return 1;
    if (test_wallpaper() != 0) return 1;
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
        int acknowledged = 0;
        if (!setup_image_socket(session) ||
            test_instance_request(session, "CLEAR", 6, -1, &acknowledged, sizeof(acknowledged)) != sizeof(acknowledged) ||
            acknowledged != 1) return 1;
        release_image_channel(session);
    }
    feed_title(VTE_TERMINAL(terminal_widget), "\033]2;NIEVES_ICAT_test_1\007");
    if (terminal_images != NULL) {
        g_printerr("Una limpieza agrupada con otro marcador conservó la imagen anterior\n");
        return 1;
    }
    g_object_unref(image_layer);
    g_object_unref(terminal_widget);
    if (terminal_sessions != NULL && g_hash_table_size(terminal_sessions) != 0) {
        g_printerr("Quedaron sesiones registradas después de cerrar las pruebas\n");
        return 1;
    }
    return 0;
}