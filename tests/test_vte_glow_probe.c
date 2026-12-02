#include <gtk/gtk.h>
#include <vte/vte.h>
#include <string.h>

typedef struct {
    GtkWidget *window;
    GtkWidget *terminal;
    GMainLoop *loop;
    unsigned int stage;
    gboolean failed;
} Probe;

static GskRenderNode *text_nodes(GskRenderNode *node)
{
    GskRenderNode *child;
    GskRenderNode *result;

    switch (gsk_render_node_get_node_type(node)) {
    case GSK_TEXT_NODE:
        return gsk_render_node_ref(node);
    case GSK_CONTAINER_NODE: {
        GPtrArray *children = g_ptr_array_new_with_free_func((GDestroyNotify)gsk_render_node_unref);
        for (guint index = 0; index < gsk_container_node_get_n_children(node); index++) {
            child = text_nodes(gsk_container_node_get_child(node, index));
            if (child != NULL) g_ptr_array_add(children, child);
        }
        result = children->len > 0 ? gsk_container_node_new((GskRenderNode **)children->pdata, children->len) : NULL;
        g_ptr_array_unref(children);
        return result;
    }
    case GSK_TRANSFORM_NODE:
        child = text_nodes(gsk_transform_node_get_child(node));
        if (child == NULL) return NULL;
        result = gsk_transform_node_new(child, gsk_transform_node_get_transform(node));
        gsk_render_node_unref(child);
        return result;
    default:
        return NULL;
    }
}

static gboolean compare_glow(Probe *probe, GskRenderNode *node)
{
    GskRenderNode *text = text_nodes(node);
    GskRenderer *renderer = gtk_native_get_renderer(GTK_NATIVE(probe->window));
    GtkSnapshot *snapshot;
    GskRenderNode *composite;
    GdkTexture *original;
    GdkTexture *with_glow;
    graphene_rect_t bounds = GRAPHENE_RECT_INIT(0, 0, gtk_widget_get_width(probe->terminal),
                                                  gtk_widget_get_height(probe->terminal));
    gsize stride = (gsize)bounds.size.width * 4;
    gsize size = stride * (gsize)bounds.size.height;
    guchar *original_pixels = g_malloc(size);
    guchar *glow_pixels = g_malloc(size);
    gsize changed = 0;
    const char *name = probe->stage == 0 ? "opaque" : probe->stage == 2 ? "transparent" : "dense-opaque";
    char *original_path = g_strdup_printf("build/vte-glow-%s-original.png", name);
    char *glow_path = g_strdup_printf("build/vte-glow-%s-behind.png", name);
    gboolean success = FALSE;

    if (text == NULL) {
        g_printerr("No se encontraron nodos de texto para %s\n", name);
        goto done;
    }
    snapshot = gtk_snapshot_new();
    gtk_snapshot_push_opacity(snapshot, 0.15);
    gtk_snapshot_push_blur(snapshot, 2.0);
    gtk_snapshot_append_node(snapshot, text);
    gtk_snapshot_pop(snapshot);
    gtk_snapshot_pop(snapshot);
    gtk_snapshot_append_node(snapshot, node);
    composite = gtk_snapshot_free_to_node(snapshot);
    original = gsk_renderer_render_texture(renderer, node, &bounds);
    with_glow = gsk_renderer_render_texture(renderer, composite, &bounds);
    gdk_texture_download(original, original_pixels, stride);
    gdk_texture_download(with_glow, glow_pixels, stride);
    for (gsize index = 0; index < size; index += 4) {
        if (memcmp(original_pixels + index, glow_pixels + index, 4) != 0) changed++;
    }
    g_print("COMPARISON %s changed_pixels=%" G_GSIZE_FORMAT " total_pixels=%" G_GSIZE_FORMAT "\n",
            name, changed, size / 4);
    if (probe->stage == 4) {
        gint64 elapsed[2];
        for (int pass = 0; pass < 2; pass++) {
            gint64 start = g_get_monotonic_time();
            for (int iteration = 0; iteration < 40; iteration++) {
                GdkTexture *frame = gsk_renderer_render_texture(renderer, pass == 0 ? node : composite, &bounds);
                gdk_texture_download(frame, glow_pixels, stride);
                g_object_unref(frame);
            }
            elapsed[pass] = g_get_monotonic_time() - start;
        }
        g_print("PERF offscreen_dense frames=40 original_ms=%.2f glow_ms=%.2f\n",
                elapsed[0] / 1000.0, elapsed[1] / 1000.0);
    }
    success = gdk_texture_save_to_png(original, original_path) && gdk_texture_save_to_png(with_glow, glow_path);
    if (!success)
        g_printerr("No se pudieron guardar las imágenes de %s\n", name);
    g_object_unref(original);
    g_object_unref(with_glow);
    gsk_render_node_unref(composite);
    gsk_render_node_unref(text);
done:
    g_free(original_path);
    g_free(glow_path);
    g_free(original_pixels);
    g_free(glow_pixels);
    return success;
}

static gboolean inspect_terminal(gpointer data)
{
    Probe *probe = data;
    GtkSnapshot *snapshot = gtk_snapshot_new();
    GdkPaintable *paintable = gtk_widget_paintable_new(probe->terminal);
    GskRenderNode *node;
    GBytes *serialized;
    const char *contents;
    gsize length;
    static const char *names[] = {"text-and-background", "selection", "transparent", "sixel", "dense-opaque"};

    gdk_paintable_snapshot(paintable, GDK_SNAPSHOT(snapshot),
                           gtk_widget_get_width(probe->terminal),
                           gtk_widget_get_height(probe->terminal));
    node = gtk_snapshot_free_to_node(snapshot);
    g_object_unref(paintable);
    if (node == NULL) {
        g_printerr("No se pudo capturar el renderizado de VTE\n");
        g_main_loop_quit(probe->loop);
        return G_SOURCE_REMOVE;
    }
    serialized = gsk_render_node_serialize(node);
    contents = g_bytes_get_data(serialized, &length);
    g_print("\n--- %s ---\n%.*s\n", names[probe->stage], (int)length, contents);
    if ((probe->stage == 0 || probe->stage == 2 || probe->stage == 4) && !compare_glow(probe, node))
        probe->failed = TRUE;
    if (probe->stage == 1 && !vte_terminal_get_has_selection(VTE_TERMINAL(probe->terminal))) {
        g_printerr("La selección de VTE no se pudo activar\n");
        probe->failed = TRUE;
    }
    g_bytes_unref(serialized);
    gsk_render_node_unref(node);

    probe->stage++;
    if (probe->stage == 1) {
        vte_terminal_select_all(VTE_TERMINAL(probe->terminal));
    } else if (probe->stage == 2) {
        GdkRGBA foreground = {0.95, 0.95, 0.95, 1.0};
        GdkRGBA background = {0.05, 0.07, 0.08, 0.0};
        vte_terminal_unselect_all(VTE_TERMINAL(probe->terminal));
        vte_terminal_set_colors(VTE_TERMINAL(probe->terminal), &foreground, &background, NULL, 0);
    } else if (probe->stage == 3) {
        vte_terminal_feed(VTE_TERMINAL(probe->terminal),
                          "\r\n\033Pq\"1;1;4;4#0;2;100;0;0#0~~~~\033\\", -1);
    } else if (probe->stage == 4) {
        GdkRGBA foreground = {0.95, 0.95, 0.95, 1.0};
        GdkRGBA background = {0.05, 0.07, 0.08, 1.0};
        GString *output = g_string_new("\033[2J\033[H");
        vte_terminal_set_colors(VTE_TERMINAL(probe->terminal), &foreground, &background, NULL, 0);
        for (int line = 0; line < 200; line++) {
            g_string_append_printf(output, "\033[38;5;%dmLine %03d: normal bold ANSI truecolor 0123456789\033[0m\r\n",
                                   16 + line % 216, line);
        }
        vte_terminal_feed(VTE_TERMINAL(probe->terminal), output->str, output->len);
        g_string_free(output, TRUE);
    } else {
        g_main_loop_quit(probe->loop);
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

int main(void)
{
    Probe probe = {0};
    GdkRGBA foreground = {0.95, 0.95, 0.95, 1.0};
    GdkRGBA background = {0.05, 0.07, 0.08, 1.0};
    GskRenderer *renderer;
    GtkCssProvider *provider;

    if (!gtk_init_check()) {
        g_printerr("No hay una pantalla gráfica disponible\n");
        return 77;
    }
    probe.window = gtk_window_new();
    probe.terminal = vte_terminal_new();
    provider = gtk_css_provider_new();
#if GTK_CHECK_VERSION(4, 12, 0)
    gtk_css_provider_load_from_string(provider, "vte-terminal.glow-probe { background-color: transparent; }");
#else
    gtk_css_provider_load_from_data(provider, "vte-terminal.glow-probe { background-color: transparent; }", -1);
#endif
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(provider),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    gtk_widget_add_css_class(probe.terminal, "glow-probe");
    g_object_unref(provider);
    probe.loop = g_main_loop_new(NULL, FALSE);
    gtk_window_set_default_size(GTK_WINDOW(probe.window), 640, 200);
    gtk_window_set_child(GTK_WINDOW(probe.window), probe.terminal);
    vte_terminal_set_colors(VTE_TERMINAL(probe.terminal), &foreground, &background, NULL, 0);
    vte_terminal_set_enable_sixel(VTE_TERMINAL(probe.terminal),
                                  (vte_get_feature_flags() & VTE_FEATURE_FLAG_SIXEL) != 0);
    gtk_window_present(GTK_WINDOW(probe.window));
    gtk_widget_grab_focus(probe.terminal);
    renderer = gtk_native_get_renderer(GTK_NATIVE(probe.window));
    g_print("GTK %u.%u.%u VTE %u.%u.%u display=%s renderer=%s sixel=%s\n",
            gtk_get_major_version(), gtk_get_minor_version(), gtk_get_micro_version(),
            vte_get_major_version(), vte_get_minor_version(), vte_get_micro_version(),
            G_OBJECT_TYPE_NAME(gdk_display_get_default()),
            renderer != NULL ? G_OBJECT_TYPE_NAME(renderer) : "unavailable",
            (vte_get_feature_flags() & VTE_FEATURE_FLAG_SIXEL) != 0 ? "yes" : "no");
    vte_terminal_feed(VTE_TERMINAL(probe.terminal),
                      "Normal \033[1mBold\033[0m \033[31mANSI\033[0m "
                      "\033[38;2;12;200;90mTrueColor\033[0m \033[38;5;202m256\033[0m "
                      "\033[44;37mBackground\033[0m \342\224\200\342\224\202\033[1;3H", -1);
    g_timeout_add(500, inspect_terminal, &probe);
    g_main_loop_run(probe.loop);
    gtk_window_destroy(GTK_WINDOW(probe.window));
    g_main_loop_unref(probe.loop);
    return probe.stage == 5 && !probe.failed ? 0 : 1;
}