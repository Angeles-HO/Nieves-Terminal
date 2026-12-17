#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <gtk/gtk.h>
#include <fontconfig/fontconfig.h>
#include <pango/pangofc-fontmap.h>
#include <gtksourceview/gtksource.h>
#include <glib-unix.h>
#include <json-glib/json-glib.h>
#include <vte/vte.h>
#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>

#include "app_init.h"
#include "fnote.h"
#include "preferences.h"
#include "theme.h"
#include "../modules/req/core/rest.h"
#include "../modules/req/core/history.h"

#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#if defined(GDK_WINDOWING_X11)
#include <gdk/x11/gdkx.h>
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#endif

typedef struct {
    GtkWidget *picture;
    glong row;
    glong column;
    int rows;
} TerminalImage;

typedef struct Note Note;
typedef struct {
    double ratio;
    int extent;
    int position;
} SplitRatio;
typedef struct {
    GObject parent;
    GdkPaintable *source;
    GdkPixbufAnimation *animation;
    GdkPixbufAnimationIter *iterator;
    GWeakRef window;
    guint timer;
    char mode[8];
    char animate[8];
    int dim;
    int opacity;
    gboolean pause_on_battery;
} WallpaperPaintable;
typedef struct { GObjectClass parent; } WallpaperPaintableClass;
static void wallpaper_paintable_interface_init(GdkPaintableInterface *interface);
G_DEFINE_TYPE_WITH_CODE(WallpaperPaintable, wallpaper_paintable, G_TYPE_OBJECT,
                        G_IMPLEMENT_INTERFACE(GDK_TYPE_PAINTABLE, wallpaper_paintable_interface_init))

static gboolean wallpaper_detect_battery(const char *base)
{
    GDir *directory;
    const char *entry;
    gboolean on_battery = FALSE;
    directory = g_dir_open(base, 0, NULL);
    if (directory == NULL) return FALSE;
    while ((entry = g_dir_read_name(directory)) != NULL) {
        char *type_path = g_build_filename(base, entry, "type", NULL);
        char *status_path = g_build_filename(base, entry, "status", NULL);
        char *type = NULL, *status = NULL;
        if (g_file_get_contents(type_path, &type, NULL, NULL) && g_str_has_prefix(type, "Battery") &&
            g_file_get_contents(status_path, &status, NULL, NULL) && g_str_has_prefix(status, "Discharging"))
            on_battery = TRUE;
        g_free(type_path); g_free(status_path); g_free(type); g_free(status);
        if (on_battery) break;
    }
    g_dir_close(directory);
    return on_battery;
}

static gboolean wallpaper_on_battery(void)
{
    static gint64 last_check;
    static gboolean on_battery;
    gint64 now = g_get_monotonic_time();
    if (last_check == 0 || now - last_check >= 5 * G_USEC_PER_SEC) {
        last_check = now;
        on_battery = wallpaper_detect_battery("/sys/class/power_supply");
    }
    return on_battery;
}

static gboolean wallpaper_animation_tick(gpointer data)
{
    WallpaperPaintable *wallpaper = data;
    GtkWindow *window = g_weak_ref_get(&wallpaper->window);
    gboolean paused = wallpaper->pause_on_battery && wallpaper_on_battery();
    if (strcmp(wallpaper->animate, "focus") == 0 &&
        (window == NULL || !gtk_window_is_active(window) || !gtk_widget_get_mapped(GTK_WIDGET(window)))) paused = TRUE;
    if (!paused && gdk_pixbuf_animation_iter_advance(wallpaper->iterator, NULL)) {
        GdkTexture *frame = gdk_texture_new_for_pixbuf(gdk_pixbuf_animation_iter_get_pixbuf(wallpaper->iterator));
        g_clear_object(&wallpaper->source);
        wallpaper->source = GDK_PAINTABLE(frame);
        gdk_paintable_invalidate_contents(GDK_PAINTABLE(wallpaper));
    }
    if (window != NULL) g_object_unref(window);
    return G_SOURCE_CONTINUE;
}

static void wallpaper_paintable_snapshot(GdkPaintable *paintable, GdkSnapshot *snapshot, double width, double height)
{
    WallpaperPaintable *wallpaper = (WallpaperPaintable *)paintable;
    GtkSnapshot *gtk_snapshot = GTK_SNAPSHOT(snapshot);
    int source_width = gdk_paintable_get_intrinsic_width(wallpaper->source);
    int source_height = gdk_paintable_get_intrinsic_height(wallpaper->source);
    graphene_rect_t bounds = GRAPHENE_RECT_INIT(0, 0, width, height);
    GdkRGBA dim = {0, 0, 0, wallpaper->dim / 100.0};
    double scale = 1, image_width, image_height;
    if (source_width <= 0 || source_height <= 0 || width <= 0 || height <= 0) return;
    gtk_snapshot_push_clip(gtk_snapshot, &bounds);
    gtk_snapshot_push_opacity(gtk_snapshot, wallpaper->opacity / 100.0);
    if (strcmp(wallpaper->mode, "tile") == 0) {
        graphene_rect_t tile = GRAPHENE_RECT_INIT(0, 0, source_width, source_height);
        gtk_snapshot_push_repeat(gtk_snapshot, &bounds, &tile);
        gdk_paintable_snapshot(wallpaper->source, snapshot, source_width, source_height);
        gtk_snapshot_pop(gtk_snapshot);
    } else {
        if (strcmp(wallpaper->mode, "fill") == 0) scale = MAX(width / source_width, height / source_height);
        else if (strcmp(wallpaper->mode, "fit") == 0) scale = MIN(width / source_width, height / source_height);
        image_width = source_width * scale;
        image_height = source_height * scale;
        gtk_snapshot_save(gtk_snapshot);
        gtk_snapshot_translate(gtk_snapshot, &GRAPHENE_POINT_INIT((width - image_width) / 2, (height - image_height) / 2));
        gdk_paintable_snapshot(wallpaper->source, snapshot, image_width, image_height);
        gtk_snapshot_restore(gtk_snapshot);
    }
    gtk_snapshot_pop(gtk_snapshot);
    if (wallpaper->dim > 0) gtk_snapshot_append_color(gtk_snapshot, &dim, &bounds);
    gtk_snapshot_pop(gtk_snapshot);
}

static void wallpaper_paintable_finalize(GObject *object)
{
    WallpaperPaintable *wallpaper = (WallpaperPaintable *)object;
    if (wallpaper->timer != 0) g_source_remove(wallpaper->timer);
    g_weak_ref_clear(&wallpaper->window);
    g_clear_object(&wallpaper->iterator);
    g_clear_object(&wallpaper->animation);
    g_clear_object(&wallpaper->source);
    G_OBJECT_CLASS(wallpaper_paintable_parent_class)->finalize(object);
}

static void wallpaper_paintable_interface_init(GdkPaintableInterface *interface)
{
    interface->snapshot = wallpaper_paintable_snapshot;
}

static void wallpaper_paintable_class_init(WallpaperPaintableClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = wallpaper_paintable_finalize;
}

static void wallpaper_paintable_init(WallpaperPaintable *wallpaper)
{
    g_strlcpy(wallpaper->mode, "fill", sizeof(wallpaper->mode));
    wallpaper->opacity = 100;
    g_weak_ref_init(&wallpaper->window, NULL);
}

static GdkPaintable *wallpaper_paintable_new(GdkPaintable *source, const Theme *theme,
                                             GdkPixbufAnimation *animation, GtkWindow *window)
{
    WallpaperPaintable *wallpaper = g_object_new(wallpaper_paintable_get_type(), NULL);
    wallpaper->source = g_object_ref(source);
    if (theme != NULL) {
        g_strlcpy(wallpaper->mode, theme->wallpaper_mode, sizeof(wallpaper->mode));
        g_strlcpy(wallpaper->animate, theme->wallpaper_animate, sizeof(wallpaper->animate));
        wallpaper->dim = theme->wallpaper_dim;
        wallpaper->opacity = theme->wallpaper_opacity;
        wallpaper->pause_on_battery = theme->wallpaper_pause_on_battery;
    }
    if (animation != NULL && !gdk_pixbuf_animation_is_static_image(animation)) {
        wallpaper->animation = g_object_ref(animation);
        wallpaper->iterator = gdk_pixbuf_animation_get_iter(animation, NULL);
        g_clear_object(&wallpaper->source);
        wallpaper->source = GDK_PAINTABLE(gdk_texture_new_for_pixbuf(gdk_pixbuf_animation_iter_get_pixbuf(wallpaper->iterator)));
        g_weak_ref_set(&wallpaper->window, window);
        if (theme != NULL && strcmp(theme->wallpaper_animate, "never") != 0)
            wallpaper->timer = g_timeout_add(34, wallpaper_animation_tick, wallpaper);
    }
    return GDK_PAINTABLE(wallpaper);
}

typedef struct {
    char *label;
    char *display;
    char *body;
    char *headers_hidden;
    char *headers_visible;
    char *curl;
    char *request_line;
    char *summary;
    guint status;
    gboolean is_json;
    guint header_count;
    GBytes *binary_body;
} RestRecord;

static void rest_record_free(gpointer data)
{
    RestRecord *record = data;
    g_free(record->label);
    g_free(record->display);
    g_free(record->body);
    g_free(record->headers_hidden);
    g_free(record->headers_visible);
    g_free(record->curl);
    g_free(record->request_line);
    g_free(record->summary);
    g_clear_pointer(&record->binary_body, g_bytes_unref);
    g_free(record);
}

typedef enum { COMMAND_IDLE, COMMAND_RUNNING, COMMAND_OK, COMMAND_ERROR } CommandState;

typedef struct {
    GtkFixed *layer;
    VteTerminal *terminal;
    GtkPicture *wallpaper;
    GtkWidget *focus_widget;
    Note *note;
    Note *rest_owner;
    GList *images;
    glong history_origin;
    GHashTable *hiding_processes;
    guint visibility_source;
    char *pending_path;
    int pending_width;
    int pending_height;
    struct sockaddr_un pending_sender;
    socklen_t pending_sender_length;
    int pending_reply_fd_plus_one;
    guint pending_reply_timeout;
    long clear_wait_pid;
    unsigned long long clear_wait_sequence;
    gboolean marker_received;
    glong marker_row;
    glong marker_column;
    long marker_pid;
    unsigned long long marker_sequence;
    long last_clear_pid;
    unsigned long long last_clear_sequence;
    char *tab_id;
    GtkWindow *window;
    GtkWidget *page;
    GtkWidget *popover;
    GtkNotebook *notebook;
    GPid child_pid;
    CommandState command_state;
    char *command_line;
    char *command_directory;
    gint64 command_started;
    gint64 command_duration;
    gint64 command_finished;
    int command_status;
    gboolean command_received_input;
    GtkWidget *indicator;
    gboolean unseen_output;
    guint indicator_timer;
    guint output_timer;
    glong output_columns;
    glong output_rows;
    gboolean closing;
    GtkWidget *fm_picture;
    pid_t fm_mouse_owner;
    int iav_fd_plus_one;
    int iav_width;
    int iav_height;
    pid_t iav_owner;
    TerminalImage *iav_image;
    gboolean iav_preview;
    guint iav_watch_source;
    pid_t iav_marker_pid;
    unsigned long long iav_marker_sequence;
    glong iav_marker_row;
    glong iav_marker_column;
    pid_t iav_wait_pid;
    unsigned long long iav_wait_sequence;
} ImageSession;

struct Note {
    ImageSession *session;
    GtkTextBuffer *buffer;
    GtkWidget *view;
    GtkWidget *status;
    GtkWidget *search;
    GtkCssProvider *css;
    GdkDisplay *display;
    char *cwd;
    char *path;
    char *planned_path;
    char *draft;
    char *lock_path;
    int lock_fd;
    guint timer;
    gsize bytes;
    gboolean dirty;
    gboolean draft_pending;
    gboolean new_file;
    gboolean is_rest;
    gboolean editor_loading;
    gboolean editor_preview;
    char *file_etag;
    char *note_etag;
    char *file_checksum;
    GFileMonitor *capture_monitor;
    gboolean capture_loading;
    gboolean capturing;
    int capture_status;
    GtkWidget *response_page;
    GtkWidget *response_view;
    GtkWidget *history_selector;
    GtkWidget *headers_view;
    GtkWidget *headers_expander;
    GtkWidget *headers_reveal;
    GtkWidget *save_binary;
    GtkWidget *response_status;
    GtkWidget *response_request;
    GtkWidget *history_list;
    GtkStringList *history_model;
    GPtrArray *history;
    GCancellable *request_cancel;
    GHashTable *responses;
    GHashTable *secrets;
    GHashTable *request_lines;
    gboolean request_lines_dirty;
    GtkWidget *rest_overlay;
    GtkTextTag *rest_link_spacing;
    GPtrArray *rest_links;
    gboolean rest_links_dirty;
    guint rest_links_tick;
    guint sending_line;
    ReqDocument *batch_document;
    GHashTable *batch_dotenv;
    guint batch_index;
};

typedef struct { GtkSourceGutterRendererText parent; } RestGutter;
typedef struct { GtkSourceGutterRendererTextClass parent; } RestGutterClass;
G_DEFINE_TYPE(RestGutter, rest_gutter, GTK_SOURCE_TYPE_GUTTER_RENDERER_TEXT)

static void rest_send_current(Note *note);
static void rest_apply_window_theme(GtkWindow *window, const Theme *theme);
static char *rest_color(const char *value, const char *fallback);

static gboolean rest_line_is_request(Note *note, guint line)
{
    if (note->request_lines_dirty) {
        GtkTextIter start, end;
        char *text;
        ReqDocument *document;
        gtk_text_buffer_get_bounds(note->buffer, &start, &end);
        text = gtk_text_buffer_get_text(note->buffer, &start, &end, FALSE);
        document = req_document_parse(text, NULL);
        g_hash_table_remove_all(note->request_lines);
        if (document != NULL) {
            for (guint index = 0; index < document->requests->len; index++) {
                ReqRequest *request = g_ptr_array_index(document->requests, index);
                g_hash_table_add(note->request_lines, GUINT_TO_POINTER(request->line));
            }
        }
        req_document_free(document);
        g_free(text);
        note->request_lines_dirty = FALSE;
    }
    return g_hash_table_contains(note->request_lines, GUINT_TO_POINTER(line + 1));
}

static void rest_gutter_query(GtkSourceGutterRenderer *renderer, GtkSourceGutterLines *lines, guint line)
{
    Note *note = g_object_get_data(G_OBJECT(renderer), "rest-note");
    PreferencesState *preferences = g_object_get_data(G_OBJECT(note->session->window), "preferences-state");
    char *color = rest_color(preferences != NULL ? preferences->theme.req_colors[REQ_SEND] : "", "#83f28f");
    char *markup = g_markup_printf_escaped("<span foreground=\"%s\">%s</span>", color,
        rest_line_is_request(note, line) ? (note->sending_line == line + 1 ? "…" : "▶") : "");
    (void)lines;
    gtk_source_gutter_renderer_text_set_markup(GTK_SOURCE_GUTTER_RENDERER_TEXT(renderer), markup, -1);
    g_free(markup);
    g_free(color);
}

static gboolean rest_gutter_activatable(GtkSourceGutterRenderer *renderer, GtkTextIter *iter, GdkRectangle *area)
{
    Note *note = g_object_get_data(G_OBJECT(renderer), "rest-note");
    (void)area;
    return rest_line_is_request(note, gtk_text_iter_get_line(iter));
}

static void rest_gutter_activate(GtkSourceGutterRenderer *renderer, GtkTextIter *iter, GdkRectangle *area,
                                 guint button, GdkModifierType state, gint presses)
{
    Note *note = g_object_get_data(G_OBJECT(renderer), "rest-note");
    (void)area;
    (void)state;
    if (button != GDK_BUTTON_PRIMARY || presses != 1 || !rest_line_is_request(note, gtk_text_iter_get_line(iter))) return;
    gtk_text_buffer_place_cursor(note->buffer, iter);
    rest_send_current(note);
}

static void rest_gutter_class_init(RestGutterClass *klass)
{
    GtkSourceGutterRendererClass *renderer = GTK_SOURCE_GUTTER_RENDERER_CLASS(klass);
    renderer->query_data = rest_gutter_query;
    renderer->query_activatable = rest_gutter_activatable;
    renderer->activate = rest_gutter_activate;
}

static void rest_gutter_init(RestGutter *gutter)
{
    gtk_widget_set_size_request(GTK_WIDGET(gutter), 26, -1);
}

static ImageSession default_session = {0};
static ImageSession *session G_GNUC_UNUSED = &default_session;

#define image_layer (session->layer)
#define image_terminal (session->terminal)
#define terminal_images (session->images)
#define history_origin (session->history_origin)
#define image_hiding_processes (session->hiding_processes)
#define image_visibility_source (session->visibility_source)
#define pending_image_path (session->pending_path)
#define pending_sender (session->pending_sender)
#define pending_sender_length (session->pending_sender_length)
#define marker_received (session->marker_received)
#define marker_row (session->marker_row)
#define marker_column (session->marker_column)
#define marker_pid (session->marker_pid)
#define marker_sequence (session->marker_sequence)
#define last_clear_pid (session->last_clear_pid)
#define last_clear_sequence (session->last_clear_sequence)

static gboolean terminal_search_set_text(VteTerminal *terminal, const char *text, GError **error)
{
    char *pattern;
    VteRegex *regex;

    if (text[0] == '\0') {
        vte_terminal_search_set_regex(terminal, NULL, 0);
        return TRUE;
    }
    pattern = g_regex_escape_string(text, -1);
    regex = vte_regex_new_for_search(pattern, -1, PCRE2_MULTILINE, error);
    g_free(pattern);
    if (regex == NULL) {
        vte_terminal_search_set_regex(terminal, NULL, 0);
        return FALSE;
    }
    vte_terminal_search_set_regex(terminal, regex, 0);
    vte_terminal_search_set_wrap_around(terminal, TRUE);
    vte_regex_unref(regex);
    return TRUE;
}

typedef struct {
    VteTerminal *terminal;
    GtkWidget *bar;
    GtkWidget *entry;
    GtkWidget *status;
    GtkWidget *previous;
    GtkWidget *next;
} TerminalSearch;

static void terminal_search_find(TerminalSearch *search, gboolean previous)
{
    const char *text = gtk_editable_get_text(GTK_EDITABLE(search->entry));
    gboolean found;

    if (text[0] == '\0' || vte_terminal_search_get_regex(search->terminal) == NULL) return;
    found = previous ? vte_terminal_search_find_previous(search->terminal)
                     : vte_terminal_search_find_next(search->terminal);
    gtk_label_set_text(GTK_LABEL(search->status), found ? "" : "Sin coincidencias");
}

static void terminal_search_changed(GtkEditable *editable, gpointer data)
{
    TerminalSearch *search = data;
    const char *text = gtk_editable_get_text(editable);
    GError *error = NULL;
    gboolean valid = terminal_search_set_text(search->terminal, text, &error);
    gboolean enabled = valid && text[0] != '\0';

    gtk_widget_set_sensitive(search->previous, enabled);
    gtk_widget_set_sensitive(search->next, enabled);
    gtk_label_set_text(GTK_LABEL(search->status), valid ? "" : "No se pudo buscar");
    if (error != NULL) {
        g_warning("No se pudo preparar la búsqueda: %s", error->message);
        g_error_free(error);
    }
    if (enabled) terminal_search_find(search, TRUE);
}

static void terminal_search_close(TerminalSearch *search)
{
    gtk_widget_set_visible(search->bar, FALSE);
    gtk_widget_grab_focus(GTK_WIDGET(search->terminal));
}

static void terminal_search_open(VteTerminal *terminal)
{
    TerminalSearch *search = g_object_get_data(G_OBJECT(terminal), "terminal-search");

    if (search == NULL) return;
    gtk_widget_set_visible(search->bar, TRUE);
    gtk_widget_grab_focus(search->entry);
    gtk_editable_select_region(GTK_EDITABLE(search->entry), 0, -1);
}

static void search_previous_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    terminal_search_find(data, TRUE);
}

static void search_next_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    terminal_search_find(data, FALSE);
}

static void search_close_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    terminal_search_close(data);
}

static void search_entry_activate(GtkEntry *entry, gpointer data)
{
    (void)entry;
    terminal_search_find(data, FALSE);
}

static gboolean search_key_pressed(GtkEventControllerKey *controller, guint keyval,
                                   guint keycode, GdkModifierType state, gpointer data)
{
    (void)controller;
    (void)keycode;
    if (keyval == GDK_KEY_Escape) {
        terminal_search_close(data);
        return TRUE;
    }
    if ((keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) &&
        (state & gtk_accelerator_get_default_mod_mask()) == GDK_SHIFT_MASK) {
        terminal_search_find(data, TRUE);
        return TRUE;
    }
    return FALSE;
}

static GtkWidget *search_button(const char *icon, const char *label)
{
    GtkWidget *button = gtk_button_new_from_icon_name(icon);
    gtk_widget_set_tooltip_text(button, label);
    gtk_accessible_update_property(GTK_ACCESSIBLE(button), GTK_ACCESSIBLE_PROPERTY_LABEL, label, -1);
    return button;
}

static GtkWidget *setup_terminal_search(VteTerminal *terminal)
{
    TerminalSearch *search = g_new0(TerminalSearch, 1);
    GtkWidget *close;
    GtkEventController *keys = gtk_event_controller_key_new();

    search->terminal = terminal;
    search->bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_widget_set_margin_top(search->bar, 6);
    gtk_widget_set_margin_bottom(search->bar, 6);
    gtk_widget_set_margin_start(search->bar, 6);
    gtk_widget_set_margin_end(search->bar, 6);
    search->entry = gtk_entry_new();
    gtk_widget_set_name(search->entry, "terminal-search-entry");
    gtk_entry_set_placeholder_text(GTK_ENTRY(search->entry), "Buscar en la terminal");
    gtk_editable_set_width_chars(GTK_EDITABLE(search->entry), 8);
    gtk_widget_set_hexpand(search->entry, TRUE);
    search->status = gtk_label_new("");
    gtk_widget_set_name(search->status, "terminal-search-status");
    gtk_label_set_ellipsize(GTK_LABEL(search->status), PANGO_ELLIPSIZE_END);
    search->previous = search_button("go-up-symbolic", "Coincidencia anterior");
    search->next = search_button("go-down-symbolic", "Coincidencia siguiente");
    close = search_button("window-close-symbolic", "Cerrar búsqueda");
    gtk_widget_set_sensitive(search->previous, FALSE);
    gtk_widget_set_sensitive(search->next, FALSE);
    gtk_box_append(GTK_BOX(search->bar), search->entry);
    gtk_box_append(GTK_BOX(search->bar), search->status);
    gtk_box_append(GTK_BOX(search->bar), search->previous);
    gtk_box_append(GTK_BOX(search->bar), search->next);
    gtk_box_append(GTK_BOX(search->bar), close);
    g_signal_connect(search->entry, "changed", G_CALLBACK(terminal_search_changed), search);
    g_signal_connect(search->entry, "activate", G_CALLBACK(search_entry_activate), search);
    g_signal_connect(search->previous, "clicked", G_CALLBACK(search_previous_clicked), search);
    g_signal_connect(search->next, "clicked", G_CALLBACK(search_next_clicked), search);
    g_signal_connect(close, "clicked", G_CALLBACK(search_close_clicked), search);
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(search_key_pressed), search);
    gtk_widget_add_controller(search->bar, keys);
    gtk_widget_set_visible(search->bar, FALSE);
    g_object_set_data_full(G_OBJECT(terminal), "terminal-search", search, g_free);
    return search->bar;
}

static void new_tab_clicked(GtkButton *button, gpointer user_data);
static void new_window_clicked(GtkButton *button, gpointer user_data);
static void request_close_tab(ImageSession *session);
static ImageSession *active_session(GtkWindow *window);
static gboolean move_session_to_other_group(ImageSession *session);
static gboolean move_session_to_group(ImageSession *session, gboolean dragging);
static gboolean move_session_direction(ImageSession *session, guint keyval);
static gboolean move_session_into(ImageSession *session, GtkNotebook *target, gboolean dragging);
static GtkNotebook *create_application_window(GtkApplication *application, const char *directory,
                                               GtkWindow *source_window, gboolean empty);
static GtkNotebook *split_group(GtkWindow *window, GtkNotebook *source, GtkOrientation orientation, gboolean before, gboolean allow_single, ImageSession *incoming);
static gboolean layout_apply(GtkWindow *window, int design);
static void focus_group_direction(GtkWindow *window, guint keyval);
static void set_active_group(GtkWindow *window, GtkNotebook *notebook);
static void set_group_split_drop(GtkNotebook *notebook, gboolean enabled);
static void layout_update_minimum(GtkWindow *window);
static void link_error(GtkWindow *window, const char *message);
static void note_free(Note *note);
static void note_discard_draft(Note *note);
static void close_tab_page(GtkWindow *window, GtkWidget *page);
static gboolean note_request_close(ImageSession *session);
static gboolean note_request_window_close(GtkWindow *window);
static const char *note_directory(Note *note);
static char *note_cache_directory(void);
static char *session_directory(ImageSession *session);
static gboolean open_requested_rest(ImageSession *session, const char *request, uid_t sender_uid);
static void on_confirmation_cancel(GtkButton *button, gpointer user_data);
static gboolean rerun_last_command(ImageSession *session);

static GtkWidget *session_focus_widget(ImageSession *session)
{
    return session->focus_widget != NULL ? session->focus_widget : GTK_WIDGET(session->terminal);
}

static GtkWidget *window_content(GtkWindow *window)
{
    GtkWidget *overlay = g_object_get_data(G_OBJECT(window), "nieves-window-overlay");
    return overlay != NULL ? g_object_get_data(G_OBJECT(overlay), "nieves-window-content") : gtk_window_get_child(window);
}

static void window_set_content(GtkWindow *window, GtkWidget *content)
{
    GtkWidget *overlay = g_object_get_data(G_OBJECT(window), "nieves-window-overlay");
    if (overlay != NULL) {
        GtkWidget *previous = g_object_get_data(G_OBJECT(overlay), "nieves-window-content");
        if (previous != NULL) gtk_overlay_remove_overlay(GTK_OVERLAY(overlay), previous);
        g_object_set_data(G_OBJECT(overlay), "nieves-window-content", content);
        if (content != NULL) {
            gtk_overlay_add_overlay(GTK_OVERLAY(overlay), content);
            gtk_overlay_set_measure_overlay(GTK_OVERLAY(overlay), content, TRUE);
        }
    } else gtk_window_set_child(window, content);
}

static guint layout_slots_in_node(GtkWidget *node, GtkNotebook *group, guint slots)
{
    if (node == GTK_WIDGET(group)) return slots;
    if (GTK_IS_PANED(node)) {
        GtkPaned *paned = GTK_PANED(node);
        gboolean horizontal = gtk_orientable_get_orientation(GTK_ORIENTABLE(paned)) == GTK_ORIENTATION_HORIZONTAL;
        guint first = slots & (horizontal ? 0x5u : 0x3u);
        guint second = slots & (horizontal ? 0xau : 0xcu);
        return layout_slots_in_node(gtk_paned_get_start_child(paned), group, first) |
               layout_slots_in_node(gtk_paned_get_end_child(paned), group, second);
    }
    return 0;
}

static guint layout_slots(GtkWindow *window, GtkNotebook *group)
{
    return group != NULL ? layout_slots_in_node(window_content(window), group, 0xfu) : 0;
}

static guint layout_tab_count(GtkWidget *node)
{
    if (GTK_IS_NOTEBOOK(node)) return (guint)gtk_notebook_get_n_pages(GTK_NOTEBOOK(node));
    if (GTK_IS_PANED(node))
        return layout_tab_count(gtk_paned_get_start_child(GTK_PANED(node))) +
               layout_tab_count(gtk_paned_get_end_child(GTK_PANED(node)));
    return 0;
}

static GtkNotebook *layout_group_at(GtkWidget *node, guint slot)
{
    if (GTK_IS_NOTEBOOK(node)) return GTK_NOTEBOOK(node);
    if (GTK_IS_PANED(node)) {
        GtkPaned *paned = GTK_PANED(node);
        gboolean horizontal = gtk_orientable_get_orientation(GTK_ORIENTABLE(paned)) == GTK_ORIENTATION_HORIZONTAL;
        gboolean second = (slot & (horizontal ? 0xau : 0xcu)) != 0;
        return layout_group_at(second ? gtk_paned_get_end_child(paned) : gtk_paned_get_start_child(paned), slot);
    }
    return NULL;
}

static guint window_groups(GtkWindow *window, GtkNotebook *groups[4])
{
    guint count = 0;
    for (guint slot = 0; slot < 4; slot++) {
        GtkNotebook *group = layout_group_at(window_content(window), 1u << slot);
        gboolean seen = FALSE;
        for (guint index = 0; index < count; index++) if (groups[index] == group) seen = TRUE;
        if (group != NULL && !seen) groups[count++] = group;
    }
    while (count < 4) groups[count++] = NULL;
    for (count = 0; count < 4 && groups[count] != NULL; count++) {}
    return count;
}

static GtkNotebook *window_notebook(GtkWindow *window, gboolean right)
{
    GtkNotebook *groups[4];
    window_groups(window, groups);
    return groups[right ? 1 : 0];
}

static GtkNotebook *active_notebook(GtkWindow *window)
{
    GtkNotebook *active = g_object_get_data(G_OBJECT(window), "nieves-active-notebook");
    return active != NULL && layout_slots(window, active) != 0 ? active : window_notebook(window, FALSE);
}

static guint window_tab_count(GtkWindow *window)
{
    return layout_tab_count(window_content(window));
}

static void layout_status_node(JsonBuilder *builder, GtkWidget *node, guint slots)
{
    json_builder_begin_object(builder);
    json_builder_set_member_name(builder, "slots");
    json_builder_add_int_value(builder, slots);
    if (GTK_IS_PANED(node)) {
        GtkPaned *paned = GTK_PANED(node);
        gboolean horizontal = gtk_orientable_get_orientation(GTK_ORIENTABLE(paned)) == GTK_ORIENTATION_HORIZONTAL;
        SplitRatio *ratio = g_object_get_data(G_OBJECT(node), "nieves-split-ratio");
        json_builder_set_member_name(builder, "orientation");
        json_builder_add_string_value(builder, horizontal ? "horizontal" : "vertical");
        json_builder_set_member_name(builder, "ratio");
        json_builder_add_double_value(builder, ratio != NULL ? ratio->ratio : 0.5);
        json_builder_set_member_name(builder, "children");
        json_builder_begin_array(builder);
        layout_status_node(builder, gtk_paned_get_start_child(paned), slots & (horizontal ? 5u : 3u));
        layout_status_node(builder, gtk_paned_get_end_child(paned), slots & (horizontal ? 10u : 12u));
        json_builder_end_array(builder);
    } else if (GTK_IS_NOTEBOOK(node)) {
        json_builder_set_member_name(builder, "tabs");
        json_builder_add_int_value(builder, gtk_notebook_get_n_pages(GTK_NOTEBOOK(node)));
    }
    json_builder_end_object(builder);
}

static char *layout_status(GtkWindow *window)
{
    JsonBuilder *builder = json_builder_new();
    JsonGenerator *generator = json_generator_new();
    JsonNode *root;
    char *result;
    layout_status_node(builder, window_content(window), 15u);
    root = json_builder_get_root(builder);
    json_generator_set_root(generator, root);
    result = json_generator_to_data(generator, NULL);
    json_node_free(root);
    g_object_unref(generator);
    g_object_unref(builder);
    return result;
}

static void layout_update_minimum(GtkWindow *window)
{
    PreferencesState *state = g_object_get_data(G_OBJECT(window), "preferences-state");
    GtkNotebook *groups[4];
    guint count = window_groups(window, groups);
    int columns = state != NULL && state->theme.pane_min_cols > 0 ? state->theme.pane_min_cols : 20;
    int rows = state != NULL && state->theme.pane_min_rows > 0 ? state->theme.pane_min_rows : 5;
    for (guint group = 0; group < count; group++) {
        int width = 0, height = 0, header = 0;
        for (int index = 0; index < gtk_notebook_get_n_pages(groups[group]); index++) {
            GtkWidget *page = gtk_notebook_get_nth_page(groups[group], index);
            ImageSession *session = g_object_get_data(G_OBJECT(page), "nieves-session");
            GtkWidget *widget;
            int char_width, char_height;
            if (session == NULL) continue;
            widget = session_focus_widget(session);
            if (widget == NULL) continue;
            if (session->terminal != NULL && session->note == NULL && session->rest_owner == NULL) {
                char_width = MAX((int)vte_terminal_get_char_width(session->terminal), 1);
                char_height = MAX((int)vte_terminal_get_char_height(session->terminal), 1);
            } else {
                PangoContext *context = gtk_widget_get_pango_context(widget);
                PangoFontMetrics *metrics = pango_context_get_metrics(context, NULL, NULL);
                char_width = MAX(PANGO_PIXELS_CEIL(pango_font_metrics_get_approximate_char_width(metrics)), 1);
                char_height = MAX(PANGO_PIXELS_CEIL(pango_font_metrics_get_ascent(metrics) + pango_font_metrics_get_descent(metrics)), 1);
                pango_font_metrics_unref(metrics);
            }
            width = MAX(width, columns * char_width + 4);
            height = MAX(height, rows * char_height + 4);
        }
        if (gtk_notebook_get_show_tabs(groups[group])) {
            for (GtkWidget *child = gtk_widget_get_first_child(GTK_WIDGET(groups[group])); child != NULL; child = gtk_widget_get_next_sibling(child)) {
                if (g_strcmp0(gtk_widget_get_css_name(child), "header") == 0) {
                    header = MAX(gtk_widget_get_height(child), 24);
                    break;
                }
            }
        }
        gtk_widget_set_size_request(GTK_WIDGET(groups[group]), width, height + header);
    }
}

static void layout_replace_node(GtkWindow *window, GtkWidget *old, GtkWidget *replacement)
{
    GtkWidget *parent = gtk_widget_get_parent(old);
    if (GTK_IS_PANED(parent)) {
        GtkPaned *paned = GTK_PANED(parent);
        gboolean first = gtk_paned_get_start_child(paned) == old;
        if (first) {
            gtk_paned_set_start_child(paned, NULL);
            gtk_paned_set_start_child(paned, replacement);
        } else {
            gtk_paned_set_end_child(paned, NULL);
            gtk_paned_set_end_child(paned, replacement);
        }
    } else {
        window_set_content(window, NULL);
        window_set_content(window, replacement);
    }
}

static void reconcile_tab_groups(GtkWindow *window)
{
    GtkNotebook *groups[4];
    guint count;
    while ((count = window_groups(window, groups)) > 1) {
        GtkWidget *empty = NULL, *sibling, *parent;
        for (guint index = 0; index < count; index++) {
            if (gtk_notebook_get_n_pages(groups[index]) == 0) {
                empty = GTK_WIDGET(groups[index]);
                break;
            }
        }
        if (empty == NULL) break;
        if (g_object_get_data(G_OBJECT(window), "nieves-active-notebook") == empty)
            g_object_set_data(G_OBJECT(window), "nieves-active-notebook", NULL);
        parent = gtk_widget_get_parent(empty);
        if (!GTK_IS_PANED(parent)) break;
        sibling = gtk_paned_get_start_child(GTK_PANED(parent)) == empty ?
                  gtk_paned_get_end_child(GTK_PANED(parent)) : gtk_paned_get_start_child(GTK_PANED(parent));
        if (sibling == NULL) break;
        if (parent == window_content(window) && gtk_orientable_get_orientation(GTK_ORIENTABLE(parent)) == GTK_ORIENTATION_HORIZONTAL &&
            gtk_widget_get_width(parent) > 1 && gtk_paned_get_position(GTK_PANED(parent)) > 0) {
            double *ratio = g_new(double, 1);
            *ratio = (double)gtk_paned_get_position(GTK_PANED(parent)) / gtk_widget_get_width(parent);
            g_object_set_data_full(G_OBJECT(window), "nieves-split-ratio", ratio, g_free);
        }
        GtkWidget *focused = gtk_window_get_focus(window);
        if (focused != NULL) g_object_ref(focused);
        gtk_window_set_focus(window, NULL);
        g_object_ref(sibling);
        g_object_ref(parent);
        if (gtk_paned_get_start_child(GTK_PANED(parent)) == sibling) gtk_paned_set_start_child(GTK_PANED(parent), NULL);
        else gtk_paned_set_end_child(GTK_PANED(parent), NULL);
        layout_replace_node(window, parent, sibling);
        g_object_unref(parent);
        g_object_unref(sibling);
        if (focused != NULL) {
            if (gtk_widget_get_root(focused) == GTK_ROOT(window)) gtk_widget_grab_focus(focused);
            g_object_unref(focused);
        }
    }
    count = window_groups(window, groups);
    for (guint index = 0; index < count; index++) {
        gtk_notebook_set_show_tabs(groups[index], gtk_notebook_get_n_pages(groups[index]) > 0);
        set_group_split_drop(groups[index], TRUE);
    }
    set_active_group(window, active_notebook(window));
    layout_update_minimum(window);
}

static void finish_tab_removal(GtkWindow *window)
{
    if (window_tab_count(window) == 0) gtk_window_close(window);
    else reconcile_tab_groups(window);
}

static gboolean on_window_key_pressed(GtkEventControllerKey *controller,
                                      guint keyval, guint keycode,
                                      GdkModifierType state, gpointer user_data)
{
    GdkModifierType modifiers = state & gtk_accelerator_get_default_mod_mask();
    ImageSession *session;
    (void)controller;
    (void)keycode;
    if (modifiers == (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) {
        if (gdk_keyval_to_lower(keyval) == GDK_KEY_e) {
            session = active_session(GTK_WINDOW(user_data));
            if (session != NULL) move_session_to_other_group(session);
            return TRUE;
        }
        if (keyval == GDK_KEY_Left || keyval == GDK_KEY_Right || keyval == GDK_KEY_Up || keyval == GDK_KEY_Down) {
            focus_group_direction(GTK_WINDOW(user_data), keyval);
            return TRUE;
        }
    }
    if (modifiers == (GDK_CONTROL_MASK | GDK_SHIFT_MASK | GDK_ALT_MASK) &&
        (keyval == GDK_KEY_Left || keyval == GDK_KEY_Right || keyval == GDK_KEY_Up || keyval == GDK_KEY_Down)) {
        session = active_session(GTK_WINDOW(user_data));
        if (session != NULL) move_session_direction(session, keyval);
        return TRUE;
    }
    if ((modifiers != GDK_CONTROL_MASK && modifiers != (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) ||
        gdk_keyval_to_lower(keyval) != GDK_KEY_w) return FALSE;
    session = active_session(GTK_WINDOW(user_data));
    if (session == NULL) return FALSE;
    request_close_tab(session);
    return TRUE;
}

static gboolean on_terminal_key_pressed(GtkEventControllerKey *controller,
                                        guint keyval, guint keycode,
                                        GdkModifierType state, gpointer user_data)
{
    VteTerminal *terminal = VTE_TERMINAL(user_data);
    GdkModifierType modifiers = state & gtk_accelerator_get_default_mod_mask();
    guint key = gdk_keyval_to_lower(keyval);

    (void)controller;
    (void)keycode;
    if ((modifiers == GDK_CONTROL_MASK || modifiers == (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) &&
        (key == GDK_KEY_plus || key == GDK_KEY_equal || key == GDK_KEY_KP_Add ||
         key == GDK_KEY_minus || key == GDK_KEY_KP_Subtract)) {
        double scale = vte_terminal_get_font_scale(terminal);
        gboolean increase = key == GDK_KEY_plus || key == GDK_KEY_equal || key == GDK_KEY_KP_Add;
        vte_terminal_set_font_scale(terminal, CLAMP(scale * (increase ? 1.1 : 1.0 / 1.1), 0.5, 3.0));
        return TRUE;
    }
    if ((modifiers == GDK_CONTROL_MASK || modifiers == (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) && key == GDK_KEY_w) {
        ImageSession *session = g_object_get_data(G_OBJECT(terminal), "nieves-session");
        if (session != NULL) request_close_tab(session);
        return session != NULL;
    }
    if (modifiers == (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) {
        GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(terminal));
        if (GTK_IS_WINDOW(root) && key == GDK_KEY_t) {
            new_tab_clicked(NULL, root);
            return TRUE;
        }
        if (GTK_IS_WINDOW(root) && key == GDK_KEY_n) {
            new_window_clicked(NULL, root);
            return TRUE;
        }
    }
    if (modifiers == GDK_CONTROL_MASK && (key == GDK_KEY_Page_Up || key == GDK_KEY_Page_Down)) {
        GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(terminal));
        if (GTK_IS_WINDOW(root)) {
            ImageSession *session = g_object_get_data(G_OBJECT(terminal), "nieves-session");
            GtkNotebook *notebook = session != NULL ? session->notebook : active_notebook(GTK_WINDOW(root));
            if (notebook != NULL) {
                GtkWidget *page;
                ImageSession *active;
                if (key == GDK_KEY_Page_Up) gtk_notebook_prev_page(notebook);
                else gtk_notebook_next_page(notebook);
                page = gtk_notebook_get_nth_page(notebook, gtk_notebook_get_current_page(notebook));
                active = page != NULL ? g_object_get_data(G_OBJECT(page), "nieves-session") : NULL;
                if (active != NULL && session_focus_widget(active) != NULL)
                    gtk_widget_grab_focus(session_focus_widget(active));
                return TRUE;
            }
        }
    }
    if (modifiers == (GDK_CONTROL_MASK | GDK_SHIFT_MASK) && key == GDK_KEY_f) {
        terminal_search_open(terminal);
        return TRUE;
    }
    if ((modifiers == GDK_CONTROL_MASK ||
         modifiers == (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) && key == GDK_KEY_c) {
        if (vte_terminal_get_has_selection(terminal)) {
            vte_terminal_copy_clipboard_format(terminal, VTE_FORMAT_TEXT);
            return TRUE;
        }
        return modifiers != GDK_CONTROL_MASK;
    }
    if (modifiers == (GDK_CONTROL_MASK | GDK_SHIFT_MASK) && key == GDK_KEY_v) {
        vte_terminal_paste_clipboard(terminal);
        return TRUE;
    }
    return FALSE;
}

static gboolean close_terminal_window(gpointer user_data)
{
    gtk_window_close(GTK_WINDOW(user_data));
    return G_SOURCE_REMOVE;
}

static void on_terminal_action(GSimpleAction *action, GVariant *parameter, gpointer user_data)
{
    VteTerminal *terminal = VTE_TERMINAL(user_data);
    const char *name = g_action_get_name(G_ACTION(action));

    (void)parameter;
    if (strcmp(name, "copy") == 0) {
        vte_terminal_copy_clipboard_format(terminal, VTE_FORMAT_TEXT);
    } else if (strcmp(name, "paste") == 0) {
        vte_terminal_paste_clipboard(terminal);
    } else if (strcmp(name, "select-all") == 0) {
        vte_terminal_select_all(terminal);
    } else if (strcmp(name, "search") == 0) {
        terminal_search_open(terminal);
    } else if (strcmp(name, "rerun-command") == 0) {
        ImageSession *session = g_object_get_data(G_OBJECT(terminal), "nieves-session");
        if (session != NULL) rerun_last_command(session);
    } else if (strcmp(name, "new-rest") == 0) {
        ImageSession *session = g_object_get_data(G_OBJECT(terminal), "nieves-session");
        if (session != NULL) {
            char *directory = session_directory(session);
            char *request = g_strconcat("cwd=", directory, NULL);
            open_requested_rest(session, request, getuid());
            g_free(request);
            g_free(directory);
        }
    } else if (strcmp(name, "new-tab") == 0 || strcmp(name, "new-window") == 0) {
        GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(terminal));
        if (GTK_IS_WINDOW(root)) {
            if (strcmp(name, "new-tab") == 0) new_tab_clicked(NULL, root);
            else new_window_clicked(NULL, root);
        }
    } else if (strcmp(name, "preferences") == 0) {
        GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(terminal));
        if (GTK_IS_WINDOW(root)) {
            PreferencesState *state = g_object_get_data(G_OBJECT(root), "preferences-state");
            if (state != NULL) preferences_open(GTK_WINDOW(root), terminal, state);
        }
    } else if (strcmp(name, "close") == 0) {
        ImageSession *session = g_object_get_data(G_OBJECT(terminal), "nieves-session");
        GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(terminal));
        if (session != NULL) request_close_tab(session);
        else if (GTK_IS_WINDOW(root)) {
            g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, close_terminal_window,
                            g_object_ref(root), g_object_unref);
        }
    }
}

static void on_terminal_right_click(GtkGestureClick *gesture, int count,
                                    double x, double y, gpointer user_data)
{
    GtkWidget *popover = GTK_WIDGET(user_data);
    GtkWidget *terminal = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
    GSimpleAction *copy_action = g_object_get_data(G_OBJECT(popover), "copy-action");
    GSimpleAction *rerun_action = g_object_get_data(G_OBJECT(popover), "rerun-action");
    ImageSession *session = g_object_get_data(G_OBJECT(terminal), "nieves-session");
    GtkNotebook *groups[4];
    GdkRectangle position = {(int)x, (int)y, 1, 1};

    (void)count;
    g_simple_action_set_enabled(copy_action, vte_terminal_get_has_selection(VTE_TERMINAL(terminal)));
    g_simple_action_set_enabled(rerun_action, session != NULL && !session->closing &&
                                session->command_state != COMMAND_RUNNING && session->command_finished > 0 &&
                                session->command_line != NULL && session->command_directory != NULL &&
                                window_groups(session->window, groups) > 1);
    gtk_popover_set_pointing_to(GTK_POPOVER(popover), &position);
    gtk_popover_popup(GTK_POPOVER(popover));
    gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
}

static GtkWidget *setup_terminal_menu(VteTerminal *terminal)
{
    static const GActionEntry entries[] = {
        {.name = "copy", .activate = on_terminal_action},
        {.name = "paste", .activate = on_terminal_action},
        {.name = "select-all", .activate = on_terminal_action},
        {.name = "search", .activate = on_terminal_action},
        {.name = "rerun-command", .activate = on_terminal_action},
        {.name = "new-tab", .activate = on_terminal_action},
        {.name = "new-rest", .activate = on_terminal_action},
        {.name = "new-window", .activate = on_terminal_action},
        {.name = "preferences", .activate = on_terminal_action},
        {.name = "close", .activate = on_terminal_action}
    };
    GSimpleActionGroup *actions = g_simple_action_group_new();
    GMenu *menu = g_menu_new();
    GtkWidget *popover;
    GtkGesture *click;

    g_action_map_add_action_entries(G_ACTION_MAP(actions), entries, G_N_ELEMENTS(entries), terminal);
    gtk_widget_insert_action_group(GTK_WIDGET(terminal), "nieves", G_ACTION_GROUP(actions));
    g_menu_append(menu, "Copiar", "nieves.copy");
    g_menu_append(menu, "Pegar", "nieves.paste");
    g_menu_append(menu, "Seleccionar todo", "nieves.select-all");
    g_menu_append(menu, "Buscar", "nieves.search");
    g_menu_append(menu, "Repetir último comando en otro grupo", "nieves.rerun-command");
    g_menu_append(menu, "Nueva pestaña", "nieves.new-tab");
    g_menu_append(menu, "Nueva pestaña REST", "nieves.new-rest");
    g_menu_append(menu, "Nueva ventana", "nieves.new-window");
    g_menu_append(menu, "Preferencias", "nieves.preferences");
    g_menu_append(menu, "Cerrar pestaña", "nieves.close");
    popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
    g_object_unref(menu);
    g_object_set_data_full(G_OBJECT(popover), "copy-action",
                           g_object_ref(g_action_map_lookup_action(G_ACTION_MAP(actions), "copy")),
                           g_object_unref);
    g_object_set_data_full(G_OBJECT(popover), "rerun-action",
                           g_object_ref(g_action_map_lookup_action(G_ACTION_MAP(actions), "rerun-command")),
                           g_object_unref);
    g_object_unref(actions);
    gtk_widget_set_parent(popover, GTK_WIDGET(terminal));
    click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), GDK_BUTTON_SECONDARY);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click), GTK_PHASE_CAPTURE);
    g_signal_connect(click, "pressed", G_CALLBACK(on_terminal_right_click), popover);
    gtk_widget_add_controller(GTK_WIDGET(terminal), GTK_EVENT_CONTROLLER(click));
    return popover;
}

static void iav_detach(ImageSession *session)
{
    g_clear_handle_id(&session->iav_watch_source, g_source_remove);
    if (session->iav_fd_plus_one) close(session->iav_fd_plus_one - 1);
    session->iav_fd_plus_one = 0;
    session->iav_owner = 0;
    session->iav_image = NULL;
    session->iav_preview = FALSE;
}

static gboolean iav_watch_owner(gpointer user_data)
{
    ImageSession *session = user_data;
    if (session->iav_owner > 0 && (kill(session->iav_owner, 0) == 0 || errno != ESRCH)) return G_SOURCE_CONTINUE;
    session->iav_watch_source = 0;
    iav_detach(session);
    return G_SOURCE_REMOVE;
}

static void position_images(ImageSession *session)
{
    GtkAdjustment *adjustment = gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(image_terminal));
    double top_row;
    glong cell_height = vte_terminal_get_char_height(image_terminal);
    glong cell_width = vte_terminal_get_char_width(image_terminal);
    double first_row, bottom;
    glong cursor_row;
    GList *item = terminal_images;

    if (item == NULL || !gtk_widget_get_visible(GTK_WIDGET(image_layer))) return;
    vte_terminal_get_cursor_position(image_terminal, NULL, &cursor_row);
    glong limit = vte_terminal_get_scrollback_lines(image_terminal);
    glong upper = (glong)gtk_adjustment_get_upper(adjustment);
    if (limit >= 0 && upper >= MAX(limit, vte_terminal_get_row_count(image_terminal)))
        history_origin = MAX(history_origin, cursor_row + 1 - upper);
    first_row = history_origin + gtk_adjustment_get_lower(adjustment);
    top_row = history_origin + gtk_adjustment_get_value(adjustment);
    bottom = top_row + gtk_adjustment_get_page_size(adjustment);
    while (item != NULL) {
        TerminalImage *image = item->data;
        GList *next = item->next;
        gboolean visible = image->row < bottom && image->row + image->rows > top_row;

        if (image->row + image->rows <= first_row) {
            if (session->iav_image == image) {
                iav_detach(session);
            }
            gtk_fixed_remove(image_layer, image->picture);
            g_free(image);
            terminal_images = g_list_delete_link(terminal_images, item);
        } else {
            gtk_widget_set_visible(image->picture, visible);
            if (visible)
                gtk_fixed_move(image_layer, image->picture,
                               image->column * cell_width, (image->row - top_row) * cell_height);
        }
        item = next;
    }
}

static void on_scroll_changed(GtkAdjustment *adjustment, gpointer user_data)
{
    (void)adjustment;
    position_images(user_data != NULL ? user_data : &default_session);
}

static gboolean command_session_seen(ImageSession *session)
{
    return session->window != NULL && session->notebook != NULL && session->page != NULL &&
           gtk_window_is_active(session->window) &&
           gtk_notebook_get_current_page(session->notebook) == gtk_notebook_page_num(session->notebook, session->page) &&
           gtk_notebook_page_num(session->notebook, session->page) >= 0;
}

static void on_terminal_commit(VteTerminal *terminal, const char *text, guint length, gpointer user_data)
{
    ImageSession *session = user_data;
    (void)terminal;
    (void)text;
    if (!session->closing && session->command_state == COMMAND_RUNNING && length > 0)
        session->command_received_input = TRUE;
}

static char *indicator_duration(gint64 microseconds)
{
    gint64 seconds = MAX(microseconds, 0) / G_USEC_PER_SEC;
    if (seconds >= 3600)
        return g_strdup_printf("%" G_GINT64_FORMAT "h %" G_GINT64_FORMAT "m", seconds / 3600, seconds % 3600 / 60);
    if (seconds >= 60)
        return g_strdup_printf("%" G_GINT64_FORMAT "m %" G_GINT64_FORMAT "s", seconds / 60, seconds % 60);
    return g_strdup_printf("%" G_GINT64_FORMAT " s", seconds);
}

static char *indicator_age(gint64 microseconds)
{
    gint64 seconds = MAX(microseconds, 0) / G_USEC_PER_SEC;
    if (seconds >= 3600) return g_strdup_printf("%" G_GINT64_FORMAT " h", seconds / 3600);
    if (seconds >= 60) return g_strdup_printf("%" G_GINT64_FORMAT " min", seconds / 60);
    return g_strdup_printf("%" G_GINT64_FORMAT " s", seconds);
}

static gboolean update_tab_indicator(gpointer data)
{
    ImageSession *session = data;
    PreferencesState *preferences;
    const Theme *theme;
    const char *symbol = "", *color;
    GdkRGBA rgba;
    double opacity = 0.75;
    gboolean animate = FALSE;
    gint64 now = g_get_monotonic_time();
    char *markup, *tooltip = NULL;
    if (session->closing || session->indicator == NULL || session->window == NULL) return G_SOURCE_REMOVE;
    preferences = g_object_get_data(G_OBJECT(session->window), "preferences-state");
    if (preferences == NULL) return G_SOURCE_REMOVE;
    theme = &preferences->theme;
    if (command_session_seen(session)) {
        session->unseen_output = FALSE;
        if (session->command_state == COMMAND_OK || session->command_state == COMMAND_ERROR)
            session->command_state = COMMAND_IDLE;
    }
    color = theme->tab_indicator_color[0] != '\0' ? theme->tab_indicator_color : theme->terminal_foreground;
    if (session->command_state == COMMAND_ERROR) {
        char *duration = indicator_duration(session->command_duration);
        char *age = indicator_age(now - session->command_finished);
        symbol = "✗";
        color = theme->status_error_color;
        opacity = 1.0;
        animate = now - session->command_finished < 6 * G_USEC_PER_SEC;
        tooltip = g_strdup_printf("✗ código %d · %s · hace %s", session->command_status, duration, age);
        g_free(duration);
        g_free(age);
    } else if (session->command_state == COMMAND_OK) {
        char *duration = indicator_duration(session->command_duration);
        char *age = indicator_age(now - session->command_finished);
        symbol = "✓";
        color = theme->status_ok_color;
        opacity = 1.0;
        animate = now - session->command_finished < 6 * G_USEC_PER_SEC;
        tooltip = g_strdup_printf("✓ código 0 · %s · hace %s", duration, age);
        g_free(duration);
        g_free(age);
    } else if (session->command_state == COMMAND_RUNNING) {
        char *duration = indicator_duration(now - session->command_started);
        symbol = "◌";
        opacity = session->unseen_output ? 0.75 : 0.4;
        animate = session->unseen_output;
        tooltip = g_strdup_printf("%s · ejecutándose %s", session->command_line != NULL ? session->command_line : "", duration);
        g_free(duration);
    } else if (session->unseen_output) {
        symbol = "●";
        tooltip = g_strdup("Salida nueva");
    }
    if (!gdk_rgba_parse(&rgba, color)) gdk_rgba_parse(&rgba, "#e8e8e8");
    markup = g_markup_printf_escaped("<span foreground=\"#%02x%02x%02x\">%s</span>",
                                     (unsigned)(rgba.red * 255), (unsigned)(rgba.green * 255),
                                     (unsigned)(rgba.blue * 255), theme->tab_indicators ? symbol : "");
    gtk_label_set_markup(GTK_LABEL(session->indicator), markup);
    if (theme->tab_indicator_animate && animate)
        opacity *= 0.55 + 0.45 * (0.5 + 0.5 * cos((double)now * G_PI / G_USEC_PER_SEC));
    gtk_widget_set_opacity(session->indicator, opacity);
    gtk_widget_set_tooltip_text(session->indicator, theme->tab_indicators ? tooltip : NULL);
    g_free(markup);
    g_free(tooltip);
    if (session->command_state == COMMAND_RUNNING || (theme->tab_indicator_animate && animate)) return G_SOURCE_CONTINUE;
    return G_SOURCE_REMOVE;
}

static gboolean indicator_tick(gpointer data)
{
    ImageSession *session = data;
    gboolean keep = update_tab_indicator(session);
    if (!keep) session->indicator_timer = 0;
    return keep;
}

static void refresh_tab_indicator(ImageSession *session)
{
    gboolean keep = update_tab_indicator(session);
    if (keep && session->indicator_timer == 0)
        session->indicator_timer = g_timeout_add(200, indicator_tick, session);
    else if (!keep && session->indicator_timer != 0) {
        g_source_remove(session->indicator_timer);
        session->indicator_timer = 0;
    }
}

static gboolean mark_unseen_output(gpointer data)
{
    ImageSession *session = data;
    session->output_timer = 0;
    if (session->closing) return G_SOURCE_REMOVE;
    if (!command_session_seen(session)) session->unseen_output = TRUE;
    refresh_tab_indicator(session);
    return G_SOURCE_REMOVE;
}

static void on_image_contents_changed(VteTerminal *terminal, gpointer user_data)
{
    ImageSession *session = user_data != NULL ? user_data : &default_session;
    glong columns = vte_terminal_get_column_count(terminal), rows = vte_terminal_get_row_count(terminal);
    if (session->closing) return;
    position_images(session);
    if (columns != session->output_columns || rows != session->output_rows) {
        session->output_columns = columns;
        session->output_rows = rows;
        return;
    }
    if (!command_session_seen(session) && session->output_timer == 0)
        session->output_timer = g_timeout_add(300, mark_unseen_output, session);
}

static void on_char_size_changed(VteTerminal *terminal, guint width, guint height, gpointer user_data)
{
    ImageSession *session = user_data != NULL ? user_data : &default_session;
    (void)terminal;
    (void)width;
    (void)height;
    position_images(session);
    if (session->window != NULL) layout_update_minimum(session->window);
}

static ssize_t send_image_reply(int fd, const void *data, size_t length, int flags,
                                const struct sockaddr_un *sender, socklen_t sender_length)
{
    (void)sender;
    (void)sender_length;
    return send(fd, data, length, flags | MSG_NOSIGNAL);
}

static void release_pending_reply(ImageSession *session)
{
    session->clear_wait_pid = 0;
    session->iav_wait_pid = 0;
    g_clear_handle_id(&session->pending_reply_timeout, g_source_remove);
    if (session->pending_reply_fd_plus_one != 0) {
        close(session->pending_reply_fd_plus_one - 1);
        session->pending_reply_fd_plus_one = 0;
    }
}

static gboolean expire_pending_reply(gpointer user_data)
{
    ImageSession *session = user_data;
    session->pending_reply_timeout = 0;
    release_pending_reply(session);
    g_clear_pointer(&pending_image_path, g_free);
    marker_received = FALSE;
    return G_SOURCE_REMOVE;
}

static void display_pending_image(ImageSession *session)
{
    GdkPixbuf *pixbuf;
    GdkPixbuf *scaled;
    GdkTexture *texture;
    GError *error = NULL;
    TerminalImage *image;
    glong cell_height;
    glong cell_width;
    int width;
    int height;
    int maximum_width;
    int maximum_height;
    int rows = 0;
    double scale;

    if (!marker_received || pending_image_path == NULL) {
        return;
    }
    pixbuf = gdk_pixbuf_new_from_file(pending_image_path, &error);
    if (pixbuf == NULL) {
        g_warning("No se pudo mostrar la imagen '%s': %s", pending_image_path, error->message);
        g_clear_error(&error);
        goto reply;
    }
    cell_height = vte_terminal_get_char_height(image_terminal);
    cell_width = vte_terminal_get_char_width(image_terminal);
    if (cell_height <= 0 || cell_width <= 0) {
        g_object_unref(pixbuf);
        goto reply;
    }
    maximum_width = (int)(vte_terminal_get_column_count(image_terminal) * cell_width);
    maximum_height = (int)(MAX(1, vte_terminal_get_row_count(image_terminal) - 2) * cell_height);
    if (session->pending_width == 0) {
        maximum_width = MIN(320, maximum_width);
        maximum_height = MIN(240, maximum_height);
    }
    width = session->pending_width != 0 ? session->pending_width : gdk_pixbuf_get_width(pixbuf);
    height = session->pending_height != 0 ? session->pending_height : gdk_pixbuf_get_height(pixbuf);
    scale = MIN(1.0, MIN((double)maximum_width / width, (double)maximum_height / height));
    width = MAX(1, (int)(width * scale));
    height = MAX(1, (int)(height * scale));
    scaled = gdk_pixbuf_scale_simple(pixbuf, width, height, GDK_INTERP_HYPER);
    g_object_unref(pixbuf);
    if (scaled == NULL) {
        goto reply;
    }
    image = g_new0(TerminalImage, 1);
    image->row = marker_row;
    image->column = marker_column;
    rows = (height + (int)cell_height - 1) / (int)cell_height;
    image->rows = rows;
    texture = gdk_texture_new_for_pixbuf(scaled);
    image->picture = gtk_picture_new_for_paintable(GDK_PAINTABLE(texture));
    g_object_unref(texture);
    g_object_unref(scaled);
    gtk_widget_set_size_request(image->picture, width, height);
    gtk_widget_set_can_target(image->picture, FALSE);
    gtk_fixed_put(image_layer, image->picture, 0, 0);
    terminal_images = g_list_append(terminal_images, image);
    position_images(session);

reply:
    if (session->pending_reply_fd_plus_one != 0)
        send_image_reply(session->pending_reply_fd_plus_one - 1, &rows, sizeof(rows), 0, &pending_sender, pending_sender_length);
    release_pending_reply(session);
    g_clear_pointer(&pending_image_path, g_free);
    marker_received = FALSE;
}

static void clear_terminal_images(ImageSession *session)
{
    GList *item;

    iav_detach(session);
    for (item = terminal_images; item != NULL; item = item->next) {
        TerminalImage *image = item->data;
        gtk_fixed_remove(image_layer, image->picture);
    }
    g_list_free_full(terminal_images, g_free);
    terminal_images = NULL;
    history_origin = 0;
    release_pending_reply(session);
    g_clear_pointer(&pending_image_path, g_free);
    marker_received = FALSE;
}

static gboolean iav_attach_image(ImageSession *session, int descriptor, int width, int height,
                                 pid_t owner, glong row, glong column)
{
    struct stat status;
    int seals, duplicate;
    glong cell_height;
    TerminalImage *image;
    if (!session->terminal || !session->layer || session->closing || owner <= 0 ||
        width < 1 || width > 2048 || height < 1 || height > 2048 || row < 0 || column < 0) return FALSE;
    cell_height = vte_terminal_get_char_height(session->terminal);
    if (cell_height <= 0 || fstat(descriptor, &status) || !S_ISREG(status.st_mode) ||
        status.st_size != (off_t)((gsize)width * height * 4 * 3)) return FALSE;
    seals = fcntl(descriptor, F_GET_SEALS);
    if (seals < 0 || (seals & (F_SEAL_SHRINK | F_SEAL_GROW)) != (F_SEAL_SHRINK | F_SEAL_GROW)) return FALSE;
    duplicate = fcntl(descriptor, F_DUPFD_CLOEXEC, 0);
    if (duplicate < 0) return FALSE;
    iav_detach(session);
    session->iav_fd_plus_one = duplicate + 1;
    session->iav_width = width;
    session->iav_height = height;
    session->iav_owner = owner;
    session->iav_watch_source = g_timeout_add(250, iav_watch_owner, session);
    image = g_new0(TerminalImage, 1);
    image->row = row;
    image->column = column;
    image->rows = (height + cell_height - 1) / cell_height;
    image->picture = gtk_picture_new();
    gtk_picture_set_can_shrink(GTK_PICTURE(image->picture), TRUE);
    gtk_widget_set_size_request(image->picture, width, height);
    gtk_widget_set_can_target(image->picture, FALSE);
    gtk_fixed_put(session->layer, image->picture, 0, 0);
    session->images = g_list_append(session->images, image);
    session->iav_image = image;
    return TRUE;
}

static gboolean iav_update_image(ImageSession *session, int slot, pid_t owner)
{
    gsize length, offset = 0;
    g_autofree guchar *data = NULL;
    GtkWidget *picture = session->iav_preview ? session->fm_picture :
                         session->iav_image ? session->iav_image->picture : NULL;
    if (!picture || !session->iav_fd_plus_one || owner != session->iav_owner || slot < 0 || slot > 2)
        return FALSE;
    length = (gsize)session->iav_width * session->iav_height * 4;
    data = g_malloc(length);
    while (offset < length) {
        ssize_t count = pread(session->iav_fd_plus_one - 1, data + offset, length - offset,
                              (off_t)(slot * length + offset));
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return FALSE;
        offset += count;
    }
    g_autoptr(GBytes) pixels = g_bytes_new_take(g_steal_pointer(&data), length);
    g_autoptr(GdkTexture) texture = gdk_memory_texture_new(session->iav_width, session->iav_height,
                                                           GDK_MEMORY_R8G8B8A8, pixels, session->iav_width * 4);
    gtk_picture_set_paintable(GTK_PICTURE(picture), GDK_PAINTABLE(texture));
    return TRUE;
}

static gboolean recover_image_visibility(gpointer user_data)
{
    ImageSession *session = user_data != NULL ? user_data : &default_session;
    GHashTableIter iterator;
    gpointer process;

    g_hash_table_iter_init(&iterator, image_hiding_processes);
    while (g_hash_table_iter_next(&iterator, &process, NULL)) {
        if (kill((pid_t)GPOINTER_TO_INT(process), 0) < 0 && errno == ESRCH)
            g_hash_table_iter_remove(&iterator);
    }
    if (g_hash_table_size(image_hiding_processes) != 0) return G_SOURCE_CONTINUE;
    gtk_widget_set_visible(GTK_WIDGET(image_layer), TRUE);
    position_images(session);
    image_visibility_source = 0;
    return G_SOURCE_REMOVE;
}

static void set_image_visibility_for_process(ImageSession *session, long pid, gboolean hidden)
{
    gpointer process;

    if (pid <= 0 || pid > G_MAXINT || image_layer == NULL) return;
    if (image_hiding_processes == NULL)
        image_hiding_processes = g_hash_table_new(g_direct_hash, g_direct_equal);
    process = GINT_TO_POINTER((gint)pid);
    if (hidden) g_hash_table_add(image_hiding_processes, process);
    else g_hash_table_remove(image_hiding_processes, process);
    gtk_widget_set_visible(GTK_WIDGET(image_layer), g_hash_table_size(image_hiding_processes) == 0);
    if (hidden && image_visibility_source == 0)
        image_visibility_source = g_timeout_add(250, recover_image_visibility, session);
    if (!hidden) position_images(session);
}

static void on_terminal_title_changed(VteTerminal *terminal, gpointer user_data)
{
    ImageSession *session = user_data != NULL ? user_data : &default_session;
    const char *title = vte_terminal_get_window_title(terminal);
    long pid;
    unsigned long long sequence;
    char extra;

    if (title == NULL) {
        return;
    }
    if (sscanf(title, "NIEVES_IAV_%ld_%llu%c", &pid, &sequence, &extra) == 2 && pid > 0) {
        session->iav_marker_pid = (pid_t)pid;
        session->iav_marker_sequence = sequence;
        vte_terminal_get_cursor_position(terminal, &session->iav_marker_column, &session->iav_marker_row);
        if (session->iav_wait_pid == pid && session->iav_wait_sequence == sequence &&
            session->pending_reply_fd_plus_one) {
            int confirmed = 1;
            send(session->pending_reply_fd_plus_one - 1, &confirmed, sizeof(confirmed), MSG_NOSIGNAL);
            release_pending_reply(session);
        }
        return;
    }
    if (g_str_has_prefix(title, "NIEVES_CLEAR_")) {
        gboolean sequenced = sscanf(title, "NIEVES_CLEAR_%ld_%llu%c", &pid, &sequence, &extra) == 2;
        if (sequenced && pid > 0 && pid == session->clear_wait_pid && sequence == session->clear_wait_sequence &&
            session->pending_reply_fd_plus_one) {
            int confirmed = 1;
            send(session->pending_reply_fd_plus_one - 1, &confirmed, sizeof(confirmed), MSG_NOSIGNAL);
        }
        clear_terminal_images(session);
        vte_terminal_get_cursor_position(terminal, NULL, &history_origin);
        if (sequenced) { last_clear_pid = pid; last_clear_sequence = sequence; }
        return;
    }
    if (!g_str_has_prefix(title, "NIEVES_ICAT_")) {
        return;
    }
    if (sscanf(title, "NIEVES_ICAT_%ld_%llu%c", &pid, &sequence, &extra) == 2) {
        if (pid == last_clear_pid && sequence <= last_clear_sequence) return;
        marker_pid = pid;
        marker_sequence = sequence;
    } else {
        marker_pid = 0;
        marker_sequence = 0;
    }
    vte_terminal_get_cursor_position(terminal, &marker_column, &marker_row);
    marker_received = TRUE;
    display_pending_image(session);
}

static gboolean receive_clipboard(ImageSession *session, int descriptor)
{
    struct stat status;
    char *text;
    size_t offset = 0;
    gboolean success = FALSE;
    if (image_terminal == NULL || fstat(descriptor, &status) != 0 || !S_ISREG(status.st_mode) ||
        status.st_size < 0 || status.st_size > 16 * 1024 * 1024 || lseek(descriptor, 0, SEEK_SET) < 0) return FALSE;
    text = g_malloc((gsize)status.st_size + 1);
    while (offset < (size_t)status.st_size) {
        ssize_t count = read(descriptor, text + offset, (size_t)status.st_size - offset);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) break;
        offset += (size_t)count;
    }
    text[offset] = '\0';
    if (offset == (size_t)status.st_size && strlen(text) == offset && g_utf8_validate(text, offset, NULL)) {
        GdkDisplay *display = gtk_widget_get_display(GTK_WIDGET(image_terminal));
        if (display != NULL) {
            gdk_clipboard_set_text(gdk_display_get_clipboard(display), text);
            success = TRUE;
        }
    }
    g_free(text);
    return success;
}

static void add_terminal_tab(GtkWindow *window, const char *directory);
static GtkWidget *add_terminal_tab_in_group(GtkWindow *window, GtkNotebook *notebook, const char *directory);
static gboolean add_note_tab(GtkWindow *window, const char *cwd, const char *path, const char *text,
                             const char *draft, int lock_fd);
static gboolean add_note_tab_internal(GtkWindow *window, const char *cwd, const char *path, const char *text,
                                      const char *draft, int lock_fd, gboolean is_rest);
static gboolean add_note_tab_with_wrap(GtkWindow *window, const char *cwd, const char *path, const char *text,
                                       const char *draft, int lock_fd, gboolean is_rest, gboolean wrap);
static gboolean note_capture_begin(Note *note);
static void note_title(Note *note);

static void editor_file_changed(GFileMonitor *monitor, GFile *file, GFile *other,
                                GFileMonitorEvent event, gpointer data)
{
    Note *note = data;
    (void)monitor; (void)other; (void)event;
    g_autoptr(GFileInfo) info = g_file_query_info(file, G_FILE_ATTRIBUTE_ETAG_VALUE,
        G_FILE_QUERY_INFO_NONE, NULL, NULL);
    if (!info || g_strcmp0(g_file_info_get_etag(info), note->file_etag ? note->file_etag : note->note_etag) != 0)
        gtk_label_set_text(GTK_LABEL(note->status), "El archivo cambió en disco; vuelve a abrirlo antes de guardar.");
}

#define EDITOR_HARD_MAX_BYTES FNOTE_EDITOR_MAX_BYTES
#define EDITOR_HARD_MAX_LINE FNOTE_EDITOR_MAX_LINE
static const char rest_template[] = "@base = http://localhost:8080\n\n###\nGET {{base}}/\n";

static gboolean editor_content_safe(const char *text, gsize length)
{
    guint line = 0;
    const char *end = text + length;
    if (length > EDITOR_HARD_MAX_BYTES || memchr(text, '\0', length) || !g_utf8_validate(text, length, NULL)) return FALSE;
    for (const char *cursor = text; cursor < end; cursor = g_utf8_next_char(cursor)) {
        if (*cursor == '\n') line = 0;
        else if (++line > EDITOR_HARD_MAX_LINE) return FALSE;
    }
    return TRUE;
}

static gboolean editor_highlight_allowed(gsize length, gsize longest)
{
    return length <= 512 * 1024 && longest <= 1000;
}

typedef struct {
    GtkWidget *caller;
    char *path, *text, *etag, *checksum, *cwd, *preview_error;
    guint64 line;
    gsize length, longest, max_bytes, max_line;
    gboolean is_note, is_rest, new_file, preview, fallback, prefer_external;
    FnoteEditorAnalysis analysis;
} EditorLoad;

static void editor_load_free(gpointer data)
{
    EditorLoad *load = data;
    g_clear_object(&load->caller);
    g_free(load->path);
    g_free(load->text);
    g_free(load->etag);
    g_free(load->checksum);
    g_free(load->cwd);
    g_free(load->preview_error);
    g_free(load);
}

static gboolean editor_read_snapshot(EditorLoad *load)
{
    int descriptor = g_open(load->path, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW, 0);
    struct stat status;
    g_autofree char *fd_path = NULL;
    g_autoptr(GFile) opened = NULL;
    g_autoptr(GFile) file = NULL;
    g_autoptr(GFileInfo) info = NULL;
    g_autoptr(GFileInfo) current = NULL;
    gboolean valid = FALSE;
    if (descriptor < 0) return FALSE;
    if (fstat(descriptor, &status) || !S_ISREG(status.st_mode) || status.st_size < 0 || (guint64)status.st_size > load->max_bytes) goto done;
    fd_path = g_strdup_printf("/proc/self/fd/%d", descriptor);
    opened = g_file_new_for_path(fd_path);
    file = g_file_new_for_path(load->path);
    info = g_file_query_info(opened, G_FILE_ATTRIBUTE_ETAG_VALUE, G_FILE_QUERY_INFO_NONE, NULL, NULL);
    load->text = g_malloc(load->max_bytes + 2);
    while (load->length <= load->max_bytes) {
        ssize_t count = read(descriptor, load->text + load->length, MIN((gsize)65536, load->max_bytes + 1 - load->length));
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) goto done;
        if (!count) break;
        load->length += count;
    }
    current = g_file_query_info(file, G_FILE_ATTRIBUTE_ETAG_VALUE, G_FILE_QUERY_INFO_NONE, NULL, NULL);
    if (!info || !current || !g_file_info_get_etag(info) || g_strcmp0(g_file_info_get_etag(info), g_file_info_get_etag(current)) ||
        load->length > load->max_bytes || !editor_content_safe(load->text, load->length)) goto done;
    gsize line = 0;
    for (const char *cursor = load->text; cursor < load->text + load->length; cursor = g_utf8_next_char(cursor)) {
        if (*cursor == '\n') line = 0;
        else {
            line++;
            load->longest = MAX(load->longest, line);
        }
    }
    if (load->longest > load->max_line) goto done;
    load->text[load->length] = '\0';
    load->etag = g_strdup(g_file_info_get_etag(info));
    load->checksum = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)load->text, load->length);
    valid = TRUE;
done:
    close(descriptor);
    return valid;
}

static gboolean editor_read_preview(EditorLoad *load)
{
    int descriptor = g_open(load->path, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW, 0);
    char buffer[65536];
    struct stat status;
    ssize_t count;
    if (descriptor < 0) return FALSE;
    if (fstat(descriptor, &status) || !S_ISREG(status.st_mode)) { close(descriptor); return FALSE; }
    do count = read(descriptor, buffer, sizeof(buffer)); while (count < 0 && errno == EINTR);
    close(descriptor);
    if (count < 0) return FALSE;
    GString *text = g_string_new(NULL);
    guint line = 0, lines = 0;
    gboolean truncated = FALSE;
    for (gsize offset = 0; offset < (gsize)count;) {
        gunichar character = buffer[offset] ? g_utf8_get_char_validated(buffer + offset, count - (ssize_t)offset) : 0;
        if (character == (gunichar)-1 || character == (gunichar)-2) { character = '.'; offset++; }
        else offset += character ? (gsize)(g_utf8_next_char(buffer + offset) - (buffer + offset)) : 1;
        if (character == '\n') {
            g_string_append_c(text, '\n');
            line = 0;
            truncated = FALSE;
            if (++lines == 200) break;
        } else if (line++ < 200) {
            if (character == '\t' || g_unichar_isprint(character)) g_string_append_unichar(text, character);
            else g_string_append_c(text, '.');
        } else if (!truncated) {
            g_string_append(text, "…");
            truncated = TRUE;
        }
    }
    load->length = text->len;
    load->text = g_string_free(text, FALSE);
    return TRUE;
}

static void editor_analyze(GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
    EditorLoad *load = data;
    (void)source; (void)cancellable;
    struct stat status;
    gboolean missing_rest = load->is_rest && g_lstat(load->path, &status) != 0 && errno == ENOENT;
    gboolean valid;
    if (missing_rest) {
        load->text = g_strdup(rest_template);
        load->length = strlen(load->text);
        load->new_file = valid = TRUE;
    } else valid = load->preview ? fnote_editor_analyze(load->path, &load->analysis, NULL) && editor_read_preview(load) :
                                   !load->prefer_external && editor_read_snapshot(load);
    if (valid && load->is_note) {
        g_autoptr(GFile) file = g_file_new_for_path(load->path);
        load->cwd = fnote_read_project(load->path, NULL);
        char *body = load->cwd ? fnote_read_capture_bounded(load->path, load->cwd, NULL, load->max_bytes, NULL) : NULL;
        g_autoptr(GFileInfo) current = g_file_query_info(file, G_FILE_ATTRIBUTE_ETAG_VALUE, G_FILE_QUERY_INFO_NONE, NULL, NULL);
        valid = body && current && !g_strcmp0(load->etag, g_file_info_get_etag(current)) && g_str_has_suffix(load->text, body);
        if (valid) {
            g_free(load->text);
            load->text = body;
            load->length = strlen(body);
        } else g_free(body);
    }
    if (!valid && !load->preview && fnote_editor_analyze(load->path, &load->analysis, NULL)) {
        g_clear_pointer(&load->text, g_free);
        g_clear_pointer(&load->etag, g_free);
        g_clear_pointer(&load->checksum, g_free);
        load->preview = load->fallback = TRUE;
        load->is_note = FALSE;
        load->is_rest = FALSE;
        valid = editor_read_preview(load);
    }
    if (valid) g_task_return_boolean(task, TRUE);
    else g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED,
                                 "Archivo no disponible o supera los límites del editor integrado");
}

static void editor_loaded(GObject *source, GAsyncResult *result, gpointer data)
{
    GtkWidget *page = data;
    ImageSession *session = g_object_get_data(G_OBJECT(page), "nieves-session");
    g_autoptr(GError) error = NULL;
    gboolean loaded = gtk_source_file_loader_load_finish(GTK_SOURCE_FILE_LOADER(source), result, &error);
    if (session && !session->closing && gtk_widget_get_root(page) && session->note) {
        Note *note = session->note;
        note->editor_loading = !loaded;
        note->capture_loading = FALSE;
        note->dirty = FALSE;
        note->draft_pending = FALSE;
        gtk_text_buffer_set_modified(note->buffer, FALSE);
        gtk_text_view_set_editable(GTK_TEXT_VIEW(note->view), loaded && !note->editor_preview);
        gtk_label_set_text(GTK_LABEL(note->status), loaded ?
            (note->editor_preview ? g_object_get_data(G_OBJECT(page), "editor-preview-message") :
             g_object_get_data(G_OBJECT(page), "editor-no-highlight") ? "Sin resaltado: archivo grande" : "") : error->message);
        if (loaded) {
            GtkTextIter iter;
            guint line = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(page), "editor-line"));
            gtk_text_buffer_get_iter_at_line(note->buffer, &iter, MIN((int)line, gtk_text_buffer_get_line_count(note->buffer)) - 1);
            gtk_text_buffer_place_cursor(note->buffer, &iter);
            gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(note->view), &iter, 0, FALSE, 0, 0);
        }
        note_title(note);
    }
    g_object_unref(page);
}

static void editor_analyzed(GObject *source, GAsyncResult *result, gpointer data)
{
    GTask *task = G_TASK(result);
    EditorLoad *load = g_task_get_task_data(task);
    ImageSession *caller = g_object_get_data(G_OBJECT(load->caller), "nieves-session");
    g_autoptr(GError) error = NULL;
    (void)source; (void)data;
    if (!caller || caller->closing || !caller->window || !gtk_widget_get_root(load->caller)) return;
    if (!g_task_propagate_boolean(task, &error)) {
        link_error(caller->window, error->message);
        return;
    }
    if (load->fallback) {
        gboolean configured;
        g_autofree char *editor = fnote_external_editor(&configured);
        if (editor) {
            g_auto(GStrv) arguments = fnote_editor_arguments(editor, load->path, (guint)load->line, &error);
            if (arguments && configured && g_spawn_async(NULL, arguments, NULL,
                G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                NULL, NULL, NULL, &error)) return;
            if (arguments && !configured && g_object_get_data(G_OBJECT(caller->window), "preferences-state")) {
                g_autofree char *working_directory = g_path_get_dirname(load->path);
                GtkWidget *terminal_page = add_terminal_tab_in_group(caller->window, active_notebook(caller->window), working_directory);
                ImageSession *terminal = g_object_get_data(G_OBJECT(terminal_page), "nieves-session");
                GString *command = g_string_new(NULL);
                for (guint index = 0; arguments[index]; index++) {
                    g_autofree char *quoted = g_shell_quote(arguments[index]);
                    if (index) g_string_append_c(command, ' ');
                    g_string_append(command, quoted);
                }
                g_string_append_c(command, '\n');
                g_object_set_data_full(G_OBJECT(terminal_page), "nieves-initial-command", g_string_free(command, FALSE), g_free);
                gtk_widget_set_sensitive(GTK_WIDGET(terminal->terminal), FALSE);
                return;
            }
            load->preview_error = g_strdup(error ? error->message : "No se pudo abrir el editor externo");
            g_clear_error(&error);
        }
    }
    g_autofree char *directory = load->is_note || load->is_rest ? g_strdup(load->cwd) : g_path_get_dirname(load->path);
    if (!add_note_tab_with_wrap(caller->window, directory, load->path, NULL, NULL, -1, load->is_rest, FALSE)) return;
    GtkNotebook *notebook = active_notebook(caller->window);
    GtkWidget *page = gtk_notebook_get_nth_page(notebook, gtk_notebook_get_current_page(notebook));
    ImageSession *session = g_object_get_data(G_OBJECT(page), "nieves-session");
    Note *note = session->note;
    note->editor_preview = load->preview;
    if (load->is_note || load->is_rest) note->note_etag = g_strdup(load->etag);
    else if (!load->preview) note->file_etag = g_strdup(load->etag);
    note->file_checksum = g_strdup(load->checksum);
    note->new_file = load->new_file;
    note->editor_loading = note->capture_loading = TRUE;
    gtk_text_view_set_editable(GTK_TEXT_VIEW(note->view), FALSE);
    gtk_label_set_text(GTK_LABEL(note->status), "Cargando…");
    g_object_set_data(G_OBJECT(page), "editor-line", GUINT_TO_POINTER((guint)load->line));
    gboolean highlight = !load->preview && editor_highlight_allowed(load->length, load->longest);
    g_object_set_data(G_OBJECT(page), "editor-no-highlight", GINT_TO_POINTER(!highlight));
    if (load->preview) {
        char *message = g_strdup_printf("Vista previa: %" G_GUINT64_FORMAT " bytes · línea de %" G_GUINT64_FORMAT
            " caracteres. %s", load->analysis.size, load->analysis.longest,
            load->preview_error ? load->preview_error : "Configura editor_command, VISUAL o EDITOR.");
        g_object_set_data_full(G_OBJECT(page), "editor-preview-message", message, g_free);
    }
    GtkSourceBuffer *buffer = GTK_SOURCE_BUFFER(note->buffer);
    gtk_source_buffer_set_implicit_trailing_newline(buffer, FALSE);
    gtk_source_buffer_set_highlight_syntax(buffer, FALSE);
    g_autoptr(GFile) file = g_file_new_for_path(load->path);
    if (!load->preview && !load->new_file) {
        note->capture_monitor = g_file_monitor_file(file, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
        if (note->capture_monitor) g_signal_connect(note->capture_monitor, "changed", G_CALLBACK(editor_file_changed), note);
    }
    g_autoptr(GtkSourceFile) source_file = gtk_source_file_new();
    g_autoptr(GInputStream) stream = g_memory_input_stream_new_from_data(g_steal_pointer(&load->text), load->length, g_free);
    g_autoptr(GtkSourceFileLoader) loader = g_object_new(GTK_SOURCE_TYPE_FILE_LOADER,
        "buffer", buffer, "file", source_file, "location", file, "input-stream", stream, NULL);
    g_object_set_data_full(G_OBJECT(loader), "editor-source-file", g_object_ref(source_file), g_object_unref);
    if (highlight && !load->is_rest) {
        GtkSourceLanguage *language = gtk_source_language_manager_guess_language(gtk_source_language_manager_get_default(), load->path, NULL);
        gtk_source_buffer_set_language(buffer, language);
    }
    if (highlight) gtk_source_buffer_set_highlight_syntax(buffer, TRUE);
    note_title(note);
    gtk_source_file_loader_load_async(loader, G_PRIORITY_DEFAULT, NULL, NULL, NULL, NULL, editor_loaded, g_object_ref(page));
}

static gboolean open_editor_async(ImageSession *session, const char *path, guint64 line, gboolean is_note,
                                  gboolean preview, gboolean is_rest, const char *cwd)
{
    EditorLoad *load = g_new0(EditorLoad, 1);
    load->caller = g_object_ref(session->page);
    load->path = g_strdup(path);
    load->line = line;
    load->is_note = is_note;
    load->is_rest = is_rest;
    load->cwd = g_strdup(cwd);
    load->preview = preview;
    g_autofree char *mode = fnote_config_value("nex_edit");
    load->prefer_external = !preview && mode && !g_ascii_strcasecmp(mode, "external");
    load->max_bytes = fnote_editor_limit("editor_max_size", EDITOR_HARD_MAX_BYTES, TRUE);
    load->max_line = fnote_editor_limit("editor_max_line", EDITOR_HARD_MAX_LINE, FALSE);
    GTask *task = g_task_new(NULL, NULL, editor_analyzed, NULL);
    g_task_set_task_data(task, load, editor_load_free);
    g_task_run_in_thread(task, editor_analyze);
    g_object_unref(task);
    return TRUE;
}

static gboolean open_requested_editor(ImageSession *session, const char *request, uid_t sender_uid)
{
    if (sender_uid != getuid() || session->closing || !session->window || !session->page || !g_str_has_prefix(request, "file=")) return FALSE;
    g_auto(GStrv) fields = g_strsplit(request + 5, " line=", 2);
    guint64 line = 1;
    if (fields[1] && !g_ascii_string_to_unsigned(fields[1], 10, 1, G_MAXINT, &line, NULL)) return FALSE;
    g_autofree char *path = g_filename_from_uri(fields[0], NULL, NULL);
    if (!path || !g_path_is_absolute(path)) return FALSE;
    return open_editor_async(session, path, line, FALSE, FALSE, FALSE, NULL);
}

static gboolean open_requested_note(ImageSession *session, const char *request, uid_t sender_uid)
{
    char *cwd = NULL, *text = NULL;
    const char *path = NULL;
    gboolean result = FALSE;
    gboolean capture = g_str_has_prefix(request, "capture=");
    if (sender_uid != getuid() || session->closing || session->window == NULL) return FALSE;
    if (g_str_has_prefix(request, "file=") || g_str_has_prefix(request, "preview=")) {
        gboolean preview = g_str_has_prefix(request, "preview=");
        path = request + (preview ? strlen("preview=") : strlen("file="));
        if (!session->page || !g_path_is_absolute(path) || !g_utf8_validate(path, -1, NULL)) return FALSE;
        return open_editor_async(session, path, 1, !preview, preview, FALSE, NULL);
    }
    if (g_str_has_prefix(request, "cwd=")) {
        cwd = g_strdup(request + 4);
        if (!g_path_is_absolute(cwd) || !g_utf8_validate(cwd, -1, NULL) ||
            strchr(cwd, '\n') != NULL || strchr(cwd, '\r') != NULL || strstr(cwd, "-->") != NULL ||
            !g_file_test(cwd, G_FILE_TEST_IS_DIR) || access(cwd, X_OK) != 0) goto done;
    } else if (capture) {
        struct stat status;
        path = request + (capture ? strlen("capture=") : strlen("file="));
        if (g_stat(path, &status) != 0 || !S_ISREG(status.st_mode) || status.st_size < 0 ||
            status.st_size > EDITOR_HARD_MAX_BYTES) goto done;
        cwd = fnote_read_project(path, NULL);
        if (cwd == NULL) goto done;
        text = fnote_read_capture_bounded(path, cwd, NULL, EDITOR_HARD_MAX_BYTES, NULL);
        if (text == NULL) goto done;
    } else goto done;
    result = add_note_tab(session->window, cwd, path, text, NULL, -1);
    if (result && capture) {
        GtkNotebook *notebook = active_notebook(session->window);
        GtkWidget *page = gtk_notebook_get_nth_page(notebook, gtk_notebook_get_current_page(notebook));
        ImageSession *opened = g_object_get_data(G_OBJECT(page), "nieves-session");
        result = opened != NULL && opened->note != NULL && note_capture_begin(opened->note);
    }
done:
    g_free(cwd);
    g_free(text);
    return result;
}

static gboolean open_requested_rest(ImageSession *session, const char *request, uid_t sender_uid)
{
    char *cwd = NULL, *path = NULL;
    const char *separator;
    gboolean result = FALSE;
    if (sender_uid != getuid() || session->closing || session->window == NULL || !g_str_has_prefix(request, "cwd=")) return FALSE;
    separator = strstr(request + 4, "\nfile=");
    cwd = separator != NULL ? g_strndup(request + 4, separator - request - 4) : g_strdup(request + 4);
    if (!g_path_is_absolute(cwd) || !g_utf8_validate(cwd, -1, NULL) || strpbrk(cwd, "\r\n") != NULL ||
        strstr(cwd, "-->") != NULL || !g_file_test(cwd, G_FILE_TEST_IS_DIR)) goto done;
    if (separator != NULL) {
        path = g_strdup(separator + 6);
        if (!g_path_is_absolute(path) || !g_utf8_validate(path, -1, NULL) || strpbrk(path, "\r\n") != NULL) goto done;
        if (!session->page) goto done;
        result = open_editor_async(session, path, 1, FALSE, FALSE, TRUE, cwd);
    } else result = add_note_tab_internal(session->window, cwd, NULL, rest_template, NULL, -1, TRUE);
done:
    g_free(cwd);
    g_free(path);
    return result;
}

static gboolean open_requested_tab(ImageSession *session, const char *directory, uid_t sender_uid)
{
    if (sender_uid != getuid() || session->closing || session->window == NULL ||
        !g_path_is_absolute(directory) || !g_file_test(directory, G_FILE_TEST_IS_DIR) || access(directory, X_OK) != 0)
        return FALSE;
    add_terminal_tab_in_group(session->window, session->notebook, directory);
    return TRUE;
}

static gboolean request_terminal_reload(ImageSession *session, uid_t sender_uid, pid_t sender_pid);

typedef struct {
    char *path;
    char *cwd;
    char *text;
    char *target;
    gboolean is_rest;
    gboolean new_file;
    int lock_fd;
} NoteRecovery;

static void note_recovery_free(gpointer data)
{
    NoteRecovery *entry = data;
    if (entry->lock_fd >= 0) close(entry->lock_fd);
    g_free(entry->path);
    g_free(entry->cwd);
    g_free(entry->text);
    g_free(entry->target);
    g_free(entry);
}

static char *rest_read_draft(const char *path, const char *cwd)
{
    char *header = g_strdup_printf("<!-- fnote: %s -->\n", cwd);
    gsize capacity = FNOTE_MAX_BYTES + 65536, length = 0;
    char *contents = g_malloc(capacity + 1), *result = NULL;
    struct stat status;
    int descriptor = g_open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW, 0);
    if (descriptor >= 0 && fstat(descriptor, &status) == 0 && S_ISREG(status.st_mode) &&
        status.st_uid == getuid() && status.st_size >= 0 && (guint64)status.st_size < capacity) {
        while (length < capacity) {
            ssize_t count = read(descriptor, contents + length, capacity - length);
            if (count < 0 && errno == EINTR) continue;
            if (count < 0) break;
            if (count == 0) {
                contents[length] = '\0';
                if (memchr(contents, '\0', length) == NULL && g_utf8_validate(contents, length, NULL) &&
                    g_str_has_prefix(contents, header)) result = g_strdup(contents + strlen(header));
                break;
            }
            length += (gsize)count;
        }
    }
    if (descriptor >= 0) close(descriptor);
    g_free(contents);
    g_free(header);
    return result;
}

static GPtrArray *note_find_orphans(void)
{
    GPtrArray *entries = g_ptr_array_new_with_free_func(note_recovery_free);
    char *directory = note_cache_directory();
    GDir *dir = g_dir_open(directory, 0, NULL);
    const char *name;
    if (dir == NULL) {
        g_free(directory);
        return entries;
    }
    while ((name = g_dir_read_name(dir)) != NULL) {
        NoteRecovery *entry;
        char *lock_path;
        struct stat status;
        if (!g_str_has_suffix(name, ".md")) continue;
        entry = g_new0(NoteRecovery, 1);
        entry->lock_fd = -1;
        entry->path = g_build_filename(directory, name, NULL);
        lock_path = g_strconcat(entry->path, ".lock", NULL);
        entry->lock_fd = g_open(lock_path, O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
        g_free(lock_path);
        if (entry->lock_fd < 0 || fstat(entry->lock_fd, &status) != 0 || !S_ISREG(status.st_mode) ||
            status.st_uid != getuid() || flock(entry->lock_fd, LOCK_EX | LOCK_NB) != 0) {
            note_recovery_free(entry);
            continue;
        }
        entry->is_rest = g_str_has_suffix(name, ".rest.md");
        entry->cwd = fnote_read_project(entry->path, NULL);
        if (entry->cwd != NULL) entry->text = entry->is_rest ? rest_read_draft(entry->path, entry->cwd) : fnote_read(entry->path, entry->cwd, NULL);
        if (entry->text != NULL && entry->is_rest) {
            char *line_end = strchr(entry->text, '\n');
            if (line_end != NULL && g_str_has_prefix(entry->text, "REST-DRAFT-1 ") &&
                line_end > entry->text + strlen("REST-DRAFT-1 ") &&
                (entry->text[strlen("REST-DRAFT-1 ")] == '0' || entry->text[strlen("REST-DRAFT-1 ")] == '1') &&
                strlen(line_end + 1) <= FNOTE_MAX_BYTES) {
                char *encoded = g_strndup(entry->text + strlen("REST-DRAFT-1 "),
                                          line_end - entry->text - strlen("REST-DRAFT-1 "));
                gsize length = 0;
                guchar *decoded;
                entry->new_file = encoded[0] == '1';
                decoded = g_base64_decode(encoded + 1, &length);
                if (length > 0 && memchr(decoded, '\0', length) == NULL &&
                    g_utf8_validate((char *)decoded, length, NULL)) {
                    entry->target = g_strndup((char *)decoded, length);
                    if (!g_path_is_absolute(entry->target)) g_clear_pointer(&entry->target, g_free);
                }
                g_free(decoded);
                g_free(encoded);
                memmove(entry->text, line_end + 1, strlen(line_end + 1) + 1);
            } else g_clear_pointer(&entry->text, g_free);
        }
        if (entry->text == NULL) note_recovery_free(entry);
        else g_ptr_array_add(entries, entry);
    }
    g_dir_close(dir);
    g_free(directory);
    return entries;
}

static void note_recover_clicked(GtkButton *button, gpointer data)
{
    GtkWindow *dialog = data, *window = gtk_window_get_transient_for(dialog);
    GPtrArray *entries = g_object_get_data(G_OBJECT(dialog), "note-recovery");
    (void)button;
    for (guint index = 0; index < entries->len; index++) {
        NoteRecovery *entry = g_ptr_array_index(entries, index);
        if (add_note_tab_internal(window, entry->cwd, entry->target, entry->text, entry->path,
                                  entry->lock_fd, entry->is_rest)) {
            GtkNotebook *notebook = active_notebook(window);
            GtkWidget *page = gtk_notebook_get_nth_page(notebook, gtk_notebook_get_current_page(notebook));
            ImageSession *recovered = g_object_get_data(G_OBJECT(page), "nieves-session");
            recovered->note->new_file = entry->new_file;
            entry->lock_fd = -1;
        }
    }
    gtk_window_close(dialog);
}

static gboolean note_recovery_closed(GtkWindow *dialog, gpointer data)
{
    GtkWindow *window = data;
    if (g_object_get_data(G_OBJECT(window), "nieves-recovery-dialog") == dialog)
        g_object_set_data(G_OBJECT(window), "nieves-recovery-dialog", NULL);
    return FALSE;
}

static void note_offer_recovery(GtkWindow *window)
{
    GPtrArray *entries;
    GString *message;
    GtkWidget *dialog, *box, *label, *buttons, *later, *recover;
    dialog = g_object_get_data(G_OBJECT(window), "nieves-recovery-dialog");
    if (dialog != NULL) {
        gtk_window_present(GTK_WINDOW(dialog));
        return;
    }
    entries = note_find_orphans();
    if (entries->len == 0) {
        g_ptr_array_unref(entries);
        return;
    }
    message = g_string_new("Borradores disponibles:");
    for (guint index = 0; index < entries->len; index++) {
        NoteRecovery *entry = g_ptr_array_index(entries, index);
        g_string_append_printf(message, "\n%s", entry->cwd);
    }
    dialog = gtk_window_new();
    box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    label = gtk_label_new(message->str);
    buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    later = gtk_button_new_with_label("Más tarde");
    recover = gtk_button_new_with_label("Recuperar");
    g_string_free(message, TRUE);
    gtk_window_set_title(GTK_WINDOW(dialog), "Recuperar notas");
    gtk_window_set_transient_for(GTK_WINDOW(dialog), window);
    gtk_window_set_destroy_with_parent(GTK_WINDOW(dialog), TRUE);
    gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
    gtk_widget_set_margin_top(box, 18);
    gtk_widget_set_margin_bottom(box, 18);
    gtk_widget_set_margin_start(box, 18);
    gtk_widget_set_margin_end(box, 18);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_box_append(GTK_BOX(box), label);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    gtk_box_append(GTK_BOX(buttons), later);
    gtk_box_append(GTK_BOX(buttons), recover);
    gtk_box_append(GTK_BOX(box), buttons);
    gtk_window_set_child(GTK_WINDOW(dialog), box);
    gtk_window_set_default_widget(GTK_WINDOW(dialog), later);
    g_object_set_data_full(G_OBJECT(dialog), "note-recovery", entries, (GDestroyNotify)g_ptr_array_unref);
    g_object_set_data(G_OBJECT(window), "nieves-recovery-dialog", dialog);
    g_signal_connect(dialog, "close-request", G_CALLBACK(note_recovery_closed), window);
    g_signal_connect(later, "clicked", G_CALLBACK(on_confirmation_cancel), dialog);
    g_signal_connect(recover, "clicked", G_CALLBACK(note_recover_clicked), dialog);
    gtk_window_present(GTK_WINDOW(dialog));
}

static gboolean wallpaper_apply_static(ImageSession *session, const char *path, const Theme *theme)
{
    GdkPixbuf *pixbuf;
    GdkPixbufAnimation *animation;
    GdkTexture *texture;
    GdkPaintable *background = NULL;
    struct stat status;
    int width = 0, height = 0;
    char *expanded = NULL;
    if (session->wallpaper == NULL || session->terminal == NULL) return FALSE;
    if (path == NULL || *path == '\0') {
        gtk_picture_set_paintable(session->wallpaper, NULL);
        g_object_set_data(G_OBJECT(session->terminal), "nieves-wallpaper-active", NULL);
        if (theme != NULL) app_apply_terminal_theme(session->terminal, theme);
        return TRUE;
    }
    if (g_str_has_prefix(path, "~/")) expanded = g_build_filename(g_get_home_dir(), path + 2, NULL);
    else expanded = g_strdup(path);
    if (!g_path_is_absolute(expanded) || g_stat(expanded, &status) != 0 || !S_ISREG(status.st_mode) ||
        status.st_size > 32 * 1024 * 1024 || gdk_pixbuf_get_file_info(expanded, &width, &height) == NULL ||
        width <= 0 || height <= 0 || (gint64)width * height > 64000000) {
        g_free(expanded);
        return FALSE;
    }
    animation = gdk_pixbuf_animation_new_from_file(expanded, NULL);
    pixbuf = animation != NULL && !gdk_pixbuf_animation_is_static_image(animation)
        ? g_object_ref(gdk_pixbuf_animation_get_static_image(animation))
        : gdk_pixbuf_new_from_file_at_scale(expanded, 4096, 4096, TRUE, NULL);
    g_free(expanded);
    if (pixbuf == NULL) { g_clear_object(&animation); return FALSE; }
    texture = gdk_texture_new_for_pixbuf(pixbuf);
    background = wallpaper_paintable_new(GDK_PAINTABLE(texture), theme, animation, session->window);
    gtk_picture_set_paintable(session->wallpaper, background);
    g_object_set_data(G_OBJECT(session->terminal), "nieves-wallpaper-active", GINT_TO_POINTER(1));
    g_object_unref(texture);
    g_object_unref(background);
    g_object_unref(pixbuf);
    g_clear_object(&animation);
    if (theme != NULL) app_apply_terminal_theme(session->terminal, theme);
    return TRUE;
}

static void window_css_free(gpointer data)
{
    GtkCssProvider *provider = data;
    GdkDisplay *display = g_object_get_data(G_OBJECT(provider), "nieves-display");
    if (display != NULL) gtk_style_context_remove_provider_for_display(display, GTK_STYLE_PROVIDER(provider));
    g_object_unref(provider);
}

static void window_apply_background_css(GtkWindow *window, const Theme *theme)
{
    GtkCssProvider *provider = g_object_get_data(G_OBJECT(window), "nieves-window-css");
    const char *name = g_object_get_data(G_OBJECT(window), "nieves-window-css-class");
    GdkRGBA background, accent;
    char *css;
    char alpha[G_ASCII_DTOSTR_BUF_SIZE];
    if (name == NULL) {
        char *created = g_strdup_printf("nieves-window-%p", (void *)window);
        gtk_widget_add_css_class(GTK_WIDGET(window), created);
        g_object_set_data_full(G_OBJECT(window), "nieves-window-css-class", created, g_free);
        name = created;
        provider = gtk_css_provider_new();
        GdkDisplay *display = gtk_widget_get_display(GTK_WIDGET(window));
        gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(provider), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_set_data_full(G_OBJECT(provider), "nieves-display", g_object_ref(display), g_object_unref);
        g_object_set_data_full(G_OBJECT(window), "nieves-window-css", provider, window_css_free);
    }
    if (!gdk_rgba_parse(&background, theme->terminal_background)) gdk_rgba_parse(&background, "#101010");
    if (!gdk_rgba_parse(&accent, theme->prompt_color)) gdk_rgba_parse(&accent, "#e8e8e8");
    g_ascii_dtostr(alpha, sizeof(alpha), theme->tabbar_opacity / 100.0);
    css = g_strdup_printf("window.%s, window.%s notebook, window.%s notebook stack, window.%s paned, window.%s scrolledwindow { background: transparent; background-image: none; } "
                          "window.%s picture.nieves-window-background { background-color: rgb(%u,%u,%u); } "
                          "window.%s notebook header { background-color: rgba(%u,%u,%u,%s); background-image: none; } "
                          "window.%s notebook header tabs, window.%s notebook header tab { background-color: transparent; background-image: none; } "
                          "window.%s notebook.nieves-active-group { outline: 1px solid rgba(%u,%u,%u,0.5); outline-offset: -1px; }",
                          name, name, name, name, name, name,
                          (unsigned)(background.red * 255), (unsigned)(background.green * 255), (unsigned)(background.blue * 255), name,
                          (unsigned)(background.red * 255), (unsigned)(background.green * 255), (unsigned)(background.blue * 255), alpha, name, name,
                          name, (unsigned)(accent.red * 255), (unsigned)(accent.green * 255), (unsigned)(accent.blue * 255));
#if GTK_CHECK_VERSION(4, 12, 0)
    gtk_css_provider_load_from_string(provider, css);
#else
    gtk_css_provider_load_from_data(provider, css, -1);
#endif
    g_free(css);
}

static void wallpaper_refresh_terminals(GtkWindow *window, const Theme *theme)
{
    GtkPicture *shared = g_object_get_data(G_OBJECT(window), "nieves-window-wallpaper");
    GtkNotebook *groups[4];
    if (shared == NULL) return;
    window_groups(window, groups);
    for (int group = 0; group < 4; group++) {
        GtkNotebook *notebook = groups[group];
        if (notebook == NULL) continue;
        for (int index = 0; index < gtk_notebook_get_n_pages(notebook); index++) {
            GtkWidget *page = gtk_notebook_get_nth_page(notebook, index);
            ImageSession *other = g_object_get_data(G_OBJECT(page), "nieves-session");
            if (other == NULL || other->terminal == NULL || other->note != NULL || other->rest_owner != NULL) continue;
            g_object_set_data(G_OBJECT(other->terminal), "nieves-wallpaper-active",
                              gtk_picture_get_paintable(shared) != NULL ? GINT_TO_POINTER(1) : NULL);
            app_apply_terminal_theme(other->terminal, theme);
        }
    }
}

static void wallpaper_apply_window(GtkWindow *window, const Theme *theme)
{
    GtkPicture *shared;
    GtkNotebook *groups[4];
    gboolean loaded = FALSE;
    if (window == NULL) return;
    window_apply_background_css(window, theme);
    app_apply_window_opacity(window, theme);
    shared = g_object_get_data(G_OBJECT(window), "nieves-window-wallpaper");
    window_groups(window, groups);
    for (int group = 0; group < 4; group++) {
        GtkNotebook *notebook = groups[group];
        if (notebook == NULL) continue;
        for (int index = 0; index < gtk_notebook_get_n_pages(notebook); index++) {
            GtkWidget *page = gtk_notebook_get_nth_page(notebook, index);
            ImageSession *other = g_object_get_data(G_OBJECT(page), "nieves-session");
            if (other != NULL && other->indicator != NULL) refresh_tab_indicator(other);
            if (other == NULL || other->note != NULL || other->rest_owner != NULL ||
                other->terminal == NULL || other->wallpaper == NULL) continue;
            if (shared != NULL && loaded) {
                g_object_set_data(G_OBJECT(other->terminal), "nieves-wallpaper-active",
                                  gtk_picture_get_paintable(shared) != NULL ? GINT_TO_POINTER(1) : NULL);
                app_apply_terminal_theme(other->terminal, theme);
                continue;
            }
            if (!wallpaper_apply_static(other, theme->wallpaper_path, theme)) {
                g_printerr("Nieves: no se pudo cargar el fondo del perfil: %s\n", theme->wallpaper_path);
                wallpaper_apply_static(other, "", theme);
            }
            loaded = TRUE;
        }
    }
    layout_update_minimum(window);
}

static char *wallpaper_copy_to_config(const char *source)
{
    const char *config_home = g_getenv("XDG_CONFIG_HOME"), *suffix = strrchr(source, '.');
    char *directory, *hash = NULL, *filename = NULL, *target = NULL;
    GFile *file = NULL;
    GFileInputStream *stream = NULL;
    GByteArray *content = NULL;
    guint8 buffer[65536];
    gssize count;
    struct stat status;
    if (!g_path_is_absolute(source) || !g_utf8_validate(source, -1, NULL) || strpbrk(source, "\r\n") != NULL ||
        g_stat(source, &status) != 0 || !S_ISREG(status.st_mode) || status.st_size < 0 || status.st_size > 32 * 1024 * 1024) goto done;
    file = g_file_new_for_path(source);
    stream = g_file_read(file, NULL, NULL);
    if (stream == NULL) goto done;
    content = g_byte_array_sized_new((guint)status.st_size);
    while ((count = g_input_stream_read(G_INPUT_STREAM(stream), buffer, sizeof(buffer), NULL, NULL)) > 0) {
        if (content->len + (gsize)count > 32 * 1024 * 1024) goto done;
        g_byte_array_append(content, buffer, (guint)count);
    }
    if (count < 0) goto done;
    if (suffix == NULL || strlen(suffix) > 10 || strchr(suffix, '/') != NULL) suffix = "";
    for (const char *cursor = suffix; *cursor != '\0'; cursor++)
        if (*cursor != '.' && !g_ascii_isalnum(*cursor)) { suffix = ""; break; }
    if (config_home != NULL && g_path_is_absolute(config_home))
        directory = g_build_filename(config_home, "nieves-terminal", "wallpapers", NULL);
    else directory = g_build_filename(g_get_home_dir(), ".config", "nieves-terminal", "wallpapers", NULL);
    hash = g_compute_checksum_for_data(G_CHECKSUM_SHA256, content->data, content->len);
    filename = g_strconcat(hash, suffix, NULL);
    target = g_build_filename(directory, filename, NULL);
    if (strlen(target) >= THEME_WALLPAPER_PATH_LENGTH || !g_utf8_validate(target, -1, NULL) || strpbrk(target, "\r\n") != NULL ||
        g_mkdir_with_parents(directory, 0700) != 0 ||
        !g_file_set_contents_full(target, (const char *)content->data, content->len,
                                  G_FILE_SET_CONTENTS_CONSISTENT | G_FILE_SET_CONTENTS_DURABLE, 0600, NULL))
        g_clear_pointer(&target, g_free);
    g_free(directory);
done:
    g_clear_object(&stream);
    g_clear_object(&file);
    g_clear_pointer(&content, g_byte_array_unref);
    g_free(hash);
    g_free(filename);
    return target;
}

static gboolean wallpaper_prepare_profile(Theme *theme)
{
    int width = 0, height = 0;
    GdkPixbuf *pixbuf;
    char *copied;
    if (*theme->wallpaper_path == '\0') return TRUE;
    if (gdk_pixbuf_get_file_info(theme->wallpaper_path, &width, &height) == NULL ||
        width <= 0 || height <= 0 || (gint64)width * height > 64000000) return FALSE;
    pixbuf = gdk_pixbuf_new_from_file_at_scale(theme->wallpaper_path, 4096, 4096, TRUE, NULL);
    if (pixbuf == NULL) return FALSE;
    g_object_unref(pixbuf);
    copied = wallpaper_copy_to_config(theme->wallpaper_path);
    if (copied == NULL) return FALSE;
    g_strlcpy(theme->wallpaper_path, copied, sizeof(theme->wallpaper_path));
    g_free(copied);
    return TRUE;
}

static gboolean wallpaper_preview(GtkPicture *picture, VteTerminal *terminal, const Theme *theme)
{
    ImageSession preview = {.wallpaper = picture, .terminal = terminal};
    return wallpaper_apply_static(&preview, theme->wallpaper_path, theme);
}

static int wallpaper_change(ImageSession *session, const char *path, PreferencesState *state)
{
    GdkPaintable *previous = gtk_picture_get_paintable(session->wallpaper);
    const char *extension = strrchr(path, '.');
    char *copied = NULL;
    Theme updated;
    int result = 0;
    if (extension != NULL && (g_ascii_strcasecmp(extension, ".mp4") == 0 ||
        g_ascii_strcasecmp(extension, ".webm") == 0 || g_ascii_strcasecmp(extension, ".mkv") == 0)) return 3;
    if (previous != NULL) g_object_ref(previous);
    if (!wallpaper_apply_static(session, path, state != NULL ? &state->theme : NULL)) goto done;
    if (*path != '\0') {
        copied = wallpaper_copy_to_config(path);
        if (copied == NULL) goto rollback;
    }
    if (state != NULL) {
        updated = state->theme;
        g_strlcpy(updated.wallpaper_path, copied != NULL ? copied : "", sizeof(updated.wallpaper_path));
        if (state->profile != NULL && !theme_update_profile(&updated, state->profile)) goto rollback;
        state->theme = updated;
        if (session->window != NULL && g_object_get_data(G_OBJECT(session->window), "nieves-window-wallpaper") != NULL)
            wallpaper_refresh_terminals(session->window, &state->theme);
        else wallpaper_apply_window(session->window, &state->theme);
    }
    result = state != NULL && state->profile == NULL ? 2 : 1;
    goto done;
rollback:
    gtk_picture_set_paintable(session->wallpaper, previous);
    g_object_set_data(G_OBJECT(session->terminal), "nieves-wallpaper-active", previous != NULL ? GINT_TO_POINTER(1) : NULL);
    if (state != NULL) app_apply_terminal_theme(session->terminal, &state->theme);
done:
    if (previous != NULL) g_object_unref(previous);
    g_free(copied);
    return result;
}

static int wallpaper_change_option(ImageSession *session, PreferencesState *state, const char *option)
{
    GdkPaintable *current;
    Theme updated;
    char *end;
    long dim;
    if (state == NULL) return 0;
    updated = state->theme;
    if (g_str_has_prefix(option, "mode ")) {
        const char *mode = option + 5;
        if (strcmp(mode, "fill") != 0 && strcmp(mode, "fit") != 0 &&
            strcmp(mode, "center") != 0 && strcmp(mode, "tile") != 0) return 0;
        g_strlcpy(updated.wallpaper_mode, mode, sizeof(updated.wallpaper_mode));
    } else if (g_str_has_prefix(option, "dim ")) {
        const char *value = option + 4;
        if (*value == '\0' || !g_ascii_isdigit(*value)) return 0;
        dim = strtol(value, &end, 10);
        if (*end != '\0' || dim < 0 || dim > 100) return 0;
        updated.wallpaper_dim = (int)dim;
    } else if (g_str_has_prefix(option, "opacity ")) {
        const char *value = option + 8;
        if (*value == '\0' || !g_ascii_isdigit(*value)) return 0;
        dim = strtol(value, &end, 10);
        if (*end != '\0' || dim < 0 || dim > 100) return 0;
        updated.wallpaper_opacity = (int)dim;
    } else if (g_str_has_prefix(option, "animate ")) {
        const char *value = option + 8;
        if (strcmp(value, "focus") != 0 && strcmp(value, "always") != 0 && strcmp(value, "never") != 0) return 0;
        g_strlcpy(updated.wallpaper_animate, value, sizeof(updated.wallpaper_animate));
    } else if (g_str_has_prefix(option, "battery ")) {
        const char *value = option + 8;
        if (strcmp(value, "true") != 0 && strcmp(value, "false") != 0) return 0;
        updated.wallpaper_pause_on_battery = strcmp(value, "true") == 0;
    } else return 0;
    if (state->profile != NULL && !theme_update_profile(&updated, state->profile)) return 0;
    current = gtk_picture_get_paintable(session->wallpaper);
    if (current != NULL && G_TYPE_CHECK_INSTANCE_TYPE(current, wallpaper_paintable_get_type())) {
        WallpaperPaintable *wallpaper = (WallpaperPaintable *)current;
        g_strlcpy(wallpaper->mode, updated.wallpaper_mode, sizeof(wallpaper->mode));
        wallpaper->dim = updated.wallpaper_dim;
        wallpaper->opacity = updated.wallpaper_opacity;
        g_strlcpy(wallpaper->animate, updated.wallpaper_animate, sizeof(wallpaper->animate));
        wallpaper->pause_on_battery = updated.wallpaper_pause_on_battery;
        if (wallpaper->timer != 0 && strcmp(wallpaper->animate, "never") == 0) {
            g_source_remove(wallpaper->timer);
            wallpaper->timer = 0;
        } else if (wallpaper->timer == 0 && wallpaper->iterator != NULL && strcmp(wallpaper->animate, "never") != 0) {
            wallpaper->timer = g_timeout_add(34, wallpaper_animation_tick, wallpaper);
        }
        gdk_paintable_invalidate_contents(current);
    }
    state->theme = updated;
    return state->profile == NULL ? 2 : 1;
}

static void fm_clear_picture(ImageSession *session)
{
    if (session->iav_preview) iav_detach(session);
    if (session->fm_picture) {
        gtk_fixed_remove(session->layer, session->fm_picture);
        session->fm_picture = NULL;
    }
}

static gboolean iav_attach_preview(ImageSession *session, int descriptor, int width, int height,
                                   int column, int row, int columns, int rows, pid_t owner)
{
    struct stat status;
    int seals, duplicate;
    if (!session->terminal || !session->layer || session->closing || owner <= 0 ||
        width < 1 || width > 2048 || height < 1 || height > 2048 ||
        column < 0 || row < 0 || columns < 1 || rows < 1 ||
        column + (gint64)columns > vte_terminal_get_column_count(session->terminal) ||
        row + (gint64)rows > vte_terminal_get_row_count(session->terminal)) return FALSE;
    if (fstat(descriptor, &status) || !S_ISREG(status.st_mode) ||
        status.st_size != (off_t)((gsize)width * height * 4 * 3)) return FALSE;
    seals = fcntl(descriptor, F_GET_SEALS);
    if (seals < 0 || (seals & (F_SEAL_SHRINK | F_SEAL_GROW)) != (F_SEAL_SHRINK | F_SEAL_GROW)) return FALSE;
    duplicate = fcntl(descriptor, F_DUPFD_CLOEXEC, 0);
    if (duplicate < 0) return FALSE;
    iav_detach(session);
    fm_clear_picture(session);
    session->iav_fd_plus_one = duplicate + 1;
    session->iav_width = width;
    session->iav_height = height;
    session->iav_owner = owner;
    session->iav_preview = TRUE;
    session->iav_watch_source = g_timeout_add(250, iav_watch_owner, session);
    int cell_width = MAX(1, vte_terminal_get_char_width(session->terminal));
    int cell_height = MAX(1, vte_terminal_get_char_height(session->terminal));
    double scale = MIN(1., MIN((double)columns * cell_width / width, (double)rows * cell_height / height));
    session->fm_picture = gtk_picture_new();
    gtk_picture_set_can_shrink(GTK_PICTURE(session->fm_picture), TRUE);
    gtk_widget_set_can_target(session->fm_picture, FALSE);
    gtk_widget_set_size_request(session->fm_picture, MAX(1, (int)(width * scale)), MAX(1, (int)(height * scale)));
    gtk_fixed_put(session->layer, session->fm_picture, column * cell_width, row * cell_height);
    return TRUE;
}

static gboolean fm_show_picture(ImageSession *session, const char *request, int descriptor)
{
    int column, row, columns, rows, width, height;
    char extra;
    if (!session->terminal || !session->layer || session->closing ||
        sscanf(request, "%d %d %d %d %d %d%c", &column, &row, &columns, &rows, &width, &height, &extra) != 6 ||
        column < 0 || column > 4096 || row < 0 || row > 4096 || columns < 1 || columns > 4096 ||
        rows < 1 || rows > 4096 || width < 1 || width > 2048 || height < 1 || height > 2048) return FALSE;
    gsize length = (gsize)width * height * 4;
    struct stat status;
    if (fstat(descriptor, &status) || !S_ISREG(status.st_mode) || (gsize)status.st_size != length) return FALSE;
    g_autofree guchar *data = g_malloc(length);
    gsize offset = 0;
    while (offset < length) {
        ssize_t count = pread(descriptor, data + offset, length - offset, offset);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return FALSE;
        offset += count;
    }
    g_autoptr(GBytes) pixels = g_bytes_new_take(g_steal_pointer(&data), length);
    g_autoptr(GdkTexture) texture = gdk_memory_texture_new(width, height, GDK_MEMORY_R8G8B8A8, pixels, width * 4);
    int cell_width = MAX(1, vte_terminal_get_char_width(session->terminal));
    int cell_height = MAX(1, vte_terminal_get_char_height(session->terminal));
    double scale = MIN(1., MIN((double)columns * cell_width / width, (double)rows * cell_height / height));
    fm_clear_picture(session);
    session->fm_picture = gtk_picture_new_for_paintable(GDK_PAINTABLE(texture));
    gtk_picture_set_can_shrink(GTK_PICTURE(session->fm_picture), TRUE);
    gtk_widget_set_can_target(session->fm_picture, FALSE);
    gtk_widget_set_size_request(session->fm_picture, MAX(1, (int)(width * scale)), MAX(1, (int)(height * scale)));
    gtk_fixed_put(session->layer, session->fm_picture, column * cell_width, row * cell_height);
    return TRUE;
}

static gboolean fm_mouse_foreground(ImageSession *session, pid_t owner)
{
    VtePty *pty = session->terminal ? vte_terminal_get_pty(session->terminal) : NULL;
    pid_t group = owner > 0 ? getpgid(owner) : -1;
    return pty && group > 0 && tcgetpgrp(vte_pty_get_fd(pty)) == group;
}

static gboolean load_nex_awesome_font(GtkWidget *terminal);

static gboolean dispatch_image_request(gint fd, ImageSession *session, char *path, ssize_t length,
                                       int descriptors[16], guint descriptor_count,
                                       uid_t sender_uid, pid_t sender_pid,
                                       struct sockaddr_un sender, socklen_t sender_length, gboolean connected)
{
    long clear_pid;
    unsigned long long clear_sequence;
    char extra;

    if (!strcmp(path, "FM_LOAD_FONT")) {
        int acknowledged = 0;
        if (!descriptor_count && strlen(path) == (size_t)length && sender_uid == getuid() &&
            !session->closing && sender_pid > 0 && fm_mouse_foreground(session, sender_pid))
            acknowledged = load_nex_awesome_font(GTK_WIDGET(session->terminal));
        for (guint index = 0; index < descriptor_count; index++) close(descriptors[index]);
        send_image_reply(fd, &acknowledged, sizeof(acknowledged), MSG_DONTWAIT, &sender, sender_length);
        return G_SOURCE_CONTINUE;
    }
    if (g_str_has_prefix(path, "IAV_")) {
        int acknowledged = 0, width, height, slot, column, row, columns, rows;
        unsigned long long sequence;
        gboolean valid = sender_uid == getuid() && sender_pid > 0 && !session->closing &&
                         strlen(path) == (size_t)length;
        if (valid && !descriptor_count &&
            sscanf(path, "IAV_MARK %llu%c", &sequence, &extra) == 1 && sequence > 0 &&
            fm_mouse_foreground(session, sender_pid)) {
            if (session->iav_marker_pid == sender_pid && session->iav_marker_sequence == sequence) {
                acknowledged = 1;
            } else {
                release_pending_reply(session);
                int reply_fd = fcntl(fd, F_DUPFD_CLOEXEC, 0);
                if (reply_fd >= 0) {
                    session->pending_reply_fd_plus_one = reply_fd + 1;
                    session->iav_wait_pid = sender_pid;
                    session->iav_wait_sequence = sequence;
                    session->pending_reply_timeout = g_timeout_add_seconds(6, expire_pending_reply, session);
                    return G_SOURCE_CONTINUE;
                }
            }
         } else if (valid && descriptor_count == 1 &&
                 sscanf(path, "IAV_PREVIEW_BEGIN %d %d %d %d %d %d%c", &width, &height,
                     &column, &row, &columns, &rows, &extra) == 6 &&
                 fm_mouse_foreground(session, sender_pid)) {
             acknowledged = iav_attach_preview(session, descriptors[0], width, height,
                                 column, row, columns, rows, sender_pid);
         } else if (valid && descriptor_count == 1 &&
                   sscanf(path, "IAV_BEGIN %d %d %llu%c", &width, &height, &sequence, &extra) == 3 &&
                   session->iav_marker_pid == sender_pid && session->iav_marker_sequence == sequence &&
                   fm_mouse_foreground(session, sender_pid) &&
                   iav_attach_image(session, descriptors[0], width, height, sender_pid,
                                    session->iav_marker_row, session->iav_marker_column)) {
            session->iav_marker_pid = 0;
            session->iav_marker_sequence = 0;
            position_images(session);
            if (session->iav_image && session->iav_owner == sender_pid)
                acknowledged = session->iav_image->rows;
        } else if (valid && !descriptor_count && sender_pid == session->iav_owner) {
            GtkWidget *picture = session->iav_preview ? session->fm_picture :
                                 session->iav_image ? session->iav_image->picture : NULL;
            gboolean visible = session->page && gtk_widget_get_mapped(session->page) &&
                               picture && gtk_widget_get_visible(picture);
            if (!strcmp(path, "IAV_VISIBLE")) acknowledged = visible ? 1 : 2;
            else if (!strcmp(path, "IAV_END")) { iav_detach(session); acknowledged = 1; }
            else if (sscanf(path, "IAV_FRAME %d%c", &slot, &extra) == 1)
                acknowledged = !visible ? 2 : iav_update_image(session, slot, sender_pid);
        }
        for (guint index = 0; index < descriptor_count; index++) close(descriptors[index]);
        send_image_reply(fd, &acknowledged, sizeof(acknowledged), MSG_DONTWAIT, &sender, sender_length);
        return G_SOURCE_CONTINUE;
    }
    if (!strcmp(path, "FM_MOUSE_ON") || !strcmp(path, "FM_MOUSE_OFF")) {
        int acknowledged = 0;
        if (!descriptor_count && strlen(path) == (size_t)length && sender_uid == getuid() &&
            !session->closing && sender_pid > 0) {
            if (!strcmp(path, "FM_MOUSE_ON") && fm_mouse_foreground(session, sender_pid)) {
                session->fm_mouse_owner = sender_pid;
                acknowledged = 1;
            } else if (!strcmp(path, "FM_MOUSE_OFF") && session->fm_mouse_owner == sender_pid) {
                session->fm_mouse_owner = 0;
                acknowledged = 1;
            }
        }
        for (guint index = 0; index < descriptor_count; index++) close(descriptors[index]);
        send_image_reply(fd, &acknowledged, sizeof(acknowledged), MSG_DONTWAIT, &sender, sender_length);
        return G_SOURCE_CONTINUE;
    }
    if (!strcmp(path, "FM_CLEAR") || g_str_has_prefix(path, "FM_PICTURE ")) {
        int acknowledged = 0;
        if (sender_uid == getuid() && !session->closing && strlen(path) == (size_t)length) {
            if (!strcmp(path, "FM_CLEAR") && !descriptor_count) { fm_clear_picture(session); acknowledged = 1; }
            else if (descriptor_count == 1 && g_str_has_prefix(path, "FM_PICTURE "))
                acknowledged = fm_show_picture(session, path + strlen("FM_PICTURE "), descriptors[0]);
        }
        for (guint index = 0; index < descriptor_count; index++) close(descriptors[index]);
        send_image_reply(fd, &acknowledged, sizeof(acknowledged), MSG_DONTWAIT, &sender, sender_length);
        return G_SOURCE_CONTINUE;
    }
    if (g_str_has_prefix(path, "COMMAND_START ") || g_str_has_prefix(path, "COMMAND_START_DIR ") ||
        g_str_has_prefix(path, "COMMAND_END ")) {
        if (descriptor_count == 0 && strlen(path) == (size_t)length && sender_uid == getuid() &&
            sender_pid > 0 && sender_pid == session->child_pid && !session->closing) {
            fm_clear_picture(session);
            if (g_str_has_prefix(path, "COMMAND_START ") || g_str_has_prefix(path, "COMMAND_START_DIR ")) {
                const char *command = path + strlen("COMMAND_START ");
                g_clear_pointer(&session->command_directory, g_free);
                if (g_str_has_prefix(path, "COMMAND_START_DIR ")) {
                    const char *encoded = path + strlen("COMMAND_START_DIR ");
                    const char *separator = strchr(encoded, ' ');
                    if (separator != NULL) {
                        gsize decoded_length;
                        char *encoded_copy = g_strndup(encoded, separator - encoded);
                        guchar *decoded = g_base64_decode(encoded_copy, &decoded_length);
                        if (decoded_length > 0 && decoded[0] == '/' && memchr(decoded, '\0', decoded_length) == NULL)
                            session->command_directory = g_strndup((const char *)decoded, decoded_length);
                        g_free(decoded);
                        g_free(encoded_copy);
                        command = separator + 1;
                    } else command = "";
                }
                if (*command == '\0') goto command_done;
                g_free(session->command_line);
                session->command_line = g_strdup(command);
                session->command_started = g_get_monotonic_time();
                session->command_duration = 0;
                session->command_finished = 0;
                session->command_received_input = FALSE;
                session->command_state = COMMAND_RUNNING;
                refresh_tab_indicator(session);
            } else if (session->command_state == COMMAND_RUNNING) {
                int status;
                gint64 duration;
                char trailing;
                if (sscanf(path, "COMMAND_END %d %" G_GINT64_FORMAT "%c", &status, &duration, &trailing) == 2 &&
                    status >= 0 && status <= 255 && duration >= 0) {
                    session->command_status = status;
                    session->command_duration = duration;
                    session->command_finished = g_get_monotonic_time();
                    PreferencesState *preferences = session->window != NULL ? g_object_get_data(G_OBJECT(session->window), "preferences-state") : NULL;
                    session->command_state = command_session_seen(session) ||
                        (status == 0 && preferences != NULL && duration < preferences->theme.status_min_duration * G_USEC_PER_SEC) ?
                        COMMAND_IDLE : status == 0 ? COMMAND_OK : COMMAND_ERROR;
                    refresh_tab_indicator(session);
                }
            }
        }
    command_done:
        for (guint index = 0; index < descriptor_count; index++) close(descriptors[index]);
        return G_SOURCE_CONTINUE;
    }
    if (strcmp(path, "LAYOUT_STATUS") == 0) {
        if (descriptor_count == 0 && strlen(path) == (size_t)length && sender_uid == getuid() &&
            !session->closing && session->window != NULL) {
            char *status = layout_status(session->window);
            send_image_reply(fd, status, strlen(status), MSG_DONTWAIT, &sender, sender_length);
            g_free(status);
        }
        for (guint index = 0; index < descriptor_count; index++) close(descriptors[index]);
        return G_SOURCE_CONTINUE;
    }
    if (g_str_has_prefix(path, "PROFILE_CREATE ")) {
        int acknowledged = 0;
        PreferencesState *state = session->terminal != NULL ? g_object_get_data(G_OBJECT(session->terminal), "preferences-state") : NULL;
        const char *name = path + strlen("PROFILE_CREATE ");
        if (descriptor_count == 0 && strlen(path) == (size_t)length && sender_uid == getuid() &&
            !session->closing && state != NULL && theme_save_profile(&state->theme, name)) {
            acknowledged = 2;
            if (theme_select_profile(name)) {
                g_free(state->profile);
                state->profile = g_strdup(name);
                acknowledged = 1;
            }
        }
        for (guint index = 0; index < descriptor_count; index++) close(descriptors[index]);
        send_image_reply(fd, &acknowledged, sizeof(acknowledged), MSG_DONTWAIT, &sender, sender_length);
        return G_SOURCE_CONTINUE;
    }
    if (strcmp(path, "WALLPAPER_STATUS") == 0) {
        PreferencesState *state = session->terminal != NULL ? g_object_get_data(G_OBJECT(session->terminal), "preferences-state") : NULL;
        if (descriptor_count == 0 && strlen(path) == (size_t)length && sender_uid == getuid() &&
            !session->closing && state != NULL) {
            char *status = g_strdup_printf("wallpaper_path=%s\nwallpaper_mode=%s\nwallpaper_dim=%d\nwallpaper_opacity=%d\nwallpaper_animate=%s\nwallpaper_pause_on_battery=%s\n",
                state->theme.wallpaper_path, state->theme.wallpaper_mode, state->theme.wallpaper_dim, state->theme.wallpaper_opacity,
                state->theme.wallpaper_animate, state->theme.wallpaper_pause_on_battery ? "true" : "false");
            send_image_reply(fd, status, strlen(status), MSG_DONTWAIT, &sender, sender_length);
            g_free(status);
        }
        for (guint index = 0; index < descriptor_count; index++) close(descriptors[index]);
        return G_SOURCE_CONTINUE;
    }
    if (g_str_has_prefix(path, "WALLPAPER_OPTION ")) {
        int acknowledged = 0;
        if (descriptor_count == 0 && strlen(path) == (size_t)length && sender_uid == getuid() &&
            !session->closing && session->terminal != NULL && session->wallpaper != NULL) {
            PreferencesState *state = g_object_get_data(G_OBJECT(session->terminal), "preferences-state");
            acknowledged = wallpaper_change_option(session, state, path + strlen("WALLPAPER_OPTION "));
        }
        for (guint index = 0; index < descriptor_count; index++) close(descriptors[index]);
        send_image_reply(fd, &acknowledged, sizeof(acknowledged), MSG_DONTWAIT, &sender, sender_length);
        return G_SOURCE_CONTINUE;
    }
    if (g_str_has_prefix(path, "WALLPAPER ")) {
        int acknowledged = 0;
        const char *image_path = path + strlen("WALLPAPER ");
        if (descriptor_count == 0 && strlen(path) == (size_t)length && sender_uid == getuid() &&
            !session->closing && session->terminal != NULL && session->wallpaper != NULL) {
            PreferencesState *state = g_object_get_data(G_OBJECT(session->terminal), "preferences-state");
            acknowledged = wallpaper_change(session, image_path, state);
        }
        for (guint index = 0; index < descriptor_count; index++) close(descriptors[index]);
        send_image_reply(fd, &acknowledged, sizeof(acknowledged), MSG_DONTWAIT, &sender, sender_length);
        return G_SOURCE_CONTINUE;
    }
    if (strcmp(path, "RELOAD") == 0) {
        int acknowledged = descriptor_count == 0 && strlen(path) == (size_t)length &&
                           request_terminal_reload(session, sender_uid, sender_pid);
        for (guint index = 0; index < descriptor_count; index++) close(descriptors[index]);
        send_image_reply(fd, &acknowledged, sizeof(acknowledged), MSG_DONTWAIT, &sender, sender_length);
        return G_SOURCE_CONTINUE;
    }
    if (g_str_has_prefix(path, "edit ")) {
        int acknowledged = descriptor_count == 0 && strlen(path) == (size_t)length &&
                           open_requested_editor(session, path + strlen("edit "), sender_uid);
        for (guint index = 0; index < descriptor_count; index++) close(descriptors[index]);
        send_image_reply(fd, &acknowledged, sizeof(acknowledged), MSG_DONTWAIT, &sender, sender_length);
        return G_SOURCE_CONTINUE;
    }
    if (g_str_has_prefix(path, "rest ")) {
        int acknowledged = descriptor_count == 0 && strlen(path) == (size_t)length &&
                           open_requested_rest(session, path + strlen("rest "), sender_uid);
        for (guint index = 0; index < descriptor_count; index++) close(descriptors[index]);
        send_image_reply(fd, &acknowledged, sizeof(acknowledged), MSG_DONTWAIT, &sender, sender_length);
        return G_SOURCE_CONTINUE;
    }
    if (g_str_has_prefix(path, "note ")) {
        int acknowledged = descriptor_count == 0 && strlen(path) == (size_t)length &&
                           open_requested_note(session, path + strlen("note "), sender_uid);
        for (guint index = 0; index < descriptor_count; index++) close(descriptors[index]);
        send_image_reply(fd, &acknowledged, sizeof(acknowledged), MSG_DONTWAIT, &sender, sender_length);
        return G_SOURCE_CONTINUE;
    }
    if (g_str_has_prefix(path, "OPEN_TAB:")) {
        int acknowledged = descriptor_count == 0 && strlen(path) == (size_t)length &&
                           open_requested_tab(session, path + strlen("OPEN_TAB:"), sender_uid);
        for (guint index = 0; index < descriptor_count; index++) close(descriptors[index]);
        send_image_reply(fd, &acknowledged, sizeof(acknowledged), MSG_DONTWAIT, &sender, sender_length);
        return G_SOURCE_CONTINUE;
    }
    if (strcmp(path, "CLIPBOARD") == 0) {
        int acknowledged = descriptor_count == 1 && receive_clipboard(session, descriptors[0]);
        for (guint index = 0; index < descriptor_count; index++) close(descriptors[index]);
        send_image_reply(fd, &acknowledged, sizeof(acknowledged), MSG_DONTWAIT, &sender, sender_length);
        return G_SOURCE_CONTINUE;
    }
    for (guint index = 0; index < descriptor_count; index++) close(descriptors[index]);
    if (sscanf(path, "IMAGE_HIDE_%ld%c", &clear_pid, &extra) == 1) {
        set_image_visibility_for_process(session, clear_pid, TRUE);
        return G_SOURCE_CONTINUE;
    }
    if (sscanf(path, "IMAGE_SHOW_%ld%c", &clear_pid, &extra) == 1) {
        set_image_visibility_for_process(session, clear_pid, FALSE);
        return G_SOURCE_CONTINUE;
    }
    if (g_str_has_prefix(path, "PROFILE_") || g_str_has_prefix(path, "PROFILE_REFRESH ")) {
        gboolean refresh_only = g_str_has_prefix(path, "PROFILE_REFRESH ");
        const char *profile = path + strlen(refresh_only ? "PROFILE_REFRESH " : "PROFILE_");
        PreferencesState *state = session->terminal != NULL ? g_object_get_data(G_OBJECT(session->terminal), "preferences-state") : NULL;

        if (descriptor_count == 0 && sender_uid == getuid() && !session->closing &&
            (strlen(path) == (size_t)length || strlen(path) + 1 == (size_t)length) &&
            state != NULL && (!refresh_only || g_strcmp0(state->profile, profile) == 0) && theme_activate_profile(profile)) {
            GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(session->terminal));

            theme_load(&state->theme, "theme.conf");
            g_free(state->profile);
            state->profile = strcmp(profile, "default") == 0 || strcmp(profile, "config") == 0
                ? NULL : g_strdup(profile);
            app_apply_terminal_theme(session->terminal, &state->theme);
            if (GTK_IS_WINDOW(root)) {
                wallpaper_apply_window(GTK_WINDOW(root), &state->theme);
                app_apply_window_opacity(GTK_WINDOW(root), &state->theme);
                rest_apply_window_theme(GTK_WINDOW(root), &state->theme);
                gtk_window_set_default_size(GTK_WINDOW(root), state->theme.window_width, state->theme.window_height);
            }
        }
        return G_SOURCE_CONTINUE;
    }
    if (sscanf(path, "SYNC_CLEAR_%ld_%llu%c", &clear_pid, &clear_sequence, &extra) == 2 && clear_pid > 0) {
        if (last_clear_pid == clear_pid && last_clear_sequence == clear_sequence) {
            int confirmed = 1;
            send(fd, &confirmed, sizeof(confirmed), MSG_NOSIGNAL);
        } else {
            release_pending_reply(session);
            int reply_fd = fcntl(fd, F_DUPFD_CLOEXEC, 0);
            if (reply_fd >= 0) {
                session->pending_reply_fd_plus_one = reply_fd + 1;
                session->clear_wait_pid = clear_pid;
                session->clear_wait_sequence = clear_sequence;
                session->pending_reply_timeout = g_timeout_add_seconds(2, expire_pending_reply, session);
            }
        }
        return G_SOURCE_CONTINUE;
    }
    if (sscanf(path, "CLEAR_%ld_%llu%c", &clear_pid, &clear_sequence, &extra) == 2) {
        gboolean preserve_marker = marker_received && marker_pid == clear_pid &&
                                   marker_sequence > clear_sequence;

        clear_terminal_images(session);
        marker_received = preserve_marker;
        last_clear_pid = clear_pid;
        last_clear_sequence = clear_sequence;
        return G_SOURCE_CONTINUE;
    }
    if (strcmp(path, "CLEAR") == 0) {
        int acknowledged = 1;

        clear_terminal_images(session);
        send_image_reply(fd, &acknowledged, sizeof(acknowledged), 0, &sender, sender_length);
        return G_SOURCE_CONTINUE;
    }
    release_pending_reply(session);
    session->pending_width = 0;
    session->pending_height = 0;
    if (g_str_has_prefix(path, "IMAGE_SIZE_")) {
        char *end;
        const char *value = path + strlen("IMAGE_SIZE_");
        guint64 width, height;
        errno = 0;
        width = g_ascii_strtoull(value, &end, 10);
        if (errno != 0 || end == value || *end != '_' || width == 0 || width > G_MAXINT) return G_SOURCE_CONTINUE;
        value = end + 1;
        errno = 0;
        height = g_ascii_strtoull(value, &end, 10);
        if (errno != 0 || end == value || *end != '_' || height == 0 || height > G_MAXINT || end[1] != '/')
            return G_SOURCE_CONTINUE;
        session->pending_width = (int)width;
        session->pending_height = (int)height;
        g_free(pending_image_path);
        pending_image_path = g_strdup(end + 1);
    } else {
        g_free(pending_image_path);
        pending_image_path = g_strdup(path);
    }
    (void)connected;
    {
        int reply_fd = fcntl(fd, F_DUPFD_CLOEXEC, 0);
        if (reply_fd < 0) {
            g_clear_pointer(&pending_image_path, g_free);
            return G_SOURCE_CONTINUE;
        }
        session->pending_reply_fd_plus_one = reply_fd + 1;
        session->pending_reply_timeout = g_timeout_add_seconds(6, expire_pending_reply, session);
    }
    pending_sender = sender;
    pending_sender_length = sender_length;
    display_pending_image(session);
    return G_SOURCE_CONTINUE;
}

static GHashTable *terminal_sessions;

static ImageSession *find_terminal_session(const char *tab_id)
{
    ImageSession *session = terminal_sessions != NULL && tab_id != NULL ?
        g_hash_table_lookup(terminal_sessions, tab_id) : NULL;
    return session != NULL && !session->closing ? session : NULL;
}

static void register_terminal_session(ImageSession *session)
{
    if (session->tab_id != NULL) return;
    if (terminal_sessions == NULL) terminal_sessions = g_hash_table_new(g_str_hash, g_str_equal);
    do {
        g_free(session->tab_id);
        session->tab_id = g_uuid_string_random();
    } while (g_hash_table_contains(terminal_sessions, session->tab_id));
    g_hash_table_insert(terminal_sessions, session->tab_id, session);
}

static gboolean peer_allowed(uid_t peer_uid, uid_t self_uid)
{
    return peer_uid == self_uid;
}

static gboolean receive_instance_request(gint fd, GIOCondition condition, gpointer user_data)
{
    char buffer[16421];
    union { struct cmsghdr alignment; char bytes[CMSG_SPACE(sizeof(int) * 16)]; } control = {0};
    struct iovec payload = {buffer, sizeof(buffer) - 1};
    struct msghdr message = {0};
    struct ucred credentials;
    socklen_t credentials_length = sizeof(credentials);
    struct sockaddr_un sender = {0};
    int descriptors[16];
    guint descriptor_count = 0;
    ssize_t length;
    char *separator;
    ImageSession *session;
    (void)user_data;
    if (!(condition & G_IO_IN)) return G_SOURCE_REMOVE;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &credentials, &credentials_length) != 0 ||
        credentials_length != sizeof(credentials) || !peer_allowed(credentials.uid, getuid()) || credentials.pid <= 0)
        return G_SOURCE_REMOVE;
    message.msg_iov = &payload;
    message.msg_iovlen = 1;
    message.msg_control = control.bytes;
    message.msg_controllen = sizeof(control.bytes);
    length = recvmsg(fd, &message, MSG_CMSG_CLOEXEC | MSG_DONTWAIT);
    if (length < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) return G_SOURCE_CONTINUE;
    if (length < 0) return G_SOURCE_REMOVE;
    for (struct cmsghdr *header = CMSG_FIRSTHDR(&message); header != NULL; header = CMSG_NXTHDR(&message, header)) {
        if (header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_RIGHTS && header->cmsg_len >= CMSG_LEN(0)) {
            size_t count = (header->cmsg_len - CMSG_LEN(0)) / sizeof(int);
            for (size_t index = 0; index < count && descriptor_count < G_N_ELEMENTS(descriptors); index++)
                memcpy(&descriptors[descriptor_count++], CMSG_DATA(header) + index * sizeof(int), sizeof(int));
        }
    }
    if (length == 0) goto done;
    buffer[length] = '\0';
    separator = memchr(buffer, '\n', (size_t)length);
    if ((message.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) || separator == NULL || separator == buffer ||
        separator == buffer + length - 1 || length - (separator + 1 - buffer) > 16383 ||
        memchr(buffer, '\0', (size_t)(separator - buffer)) != NULL) {
        send(fd, "err invalid_request", sizeof("err invalid_request") - 1, MSG_DONTWAIT | MSG_NOSIGNAL);
        goto done;
    }
    *separator = '\0';
    if (!g_uuid_string_is_valid(buffer)) {
        send(fd, "err invalid_request", sizeof("err invalid_request") - 1, MSG_DONTWAIT | MSG_NOSIGNAL);
        goto done;
    }
    session = find_terminal_session(buffer);
    if (session == NULL) {
        send(fd, "err tab_not_found", sizeof("err tab_not_found") - 1, MSG_DONTWAIT | MSG_NOSIGNAL);
        goto done;
    }
    dispatch_image_request(fd, session, separator + 1, length - (separator + 1 - buffer),
                           descriptors, descriptor_count, credentials.uid, credentials.pid, sender, 0, TRUE);
    return G_SOURCE_REMOVE;
done:
    for (guint index = 0; index < descriptor_count; index++) close(descriptors[index]);
    return G_SOURCE_REMOVE;
}

typedef struct {
    int fd;
    guint source;
    guint timeout;
} InstanceClient;

static int instance_socket_fd = -1;
static guint instance_socket_source;
static char instance_socket_path[sizeof(((struct sockaddr_un *)0)->sun_path)];
static dev_t instance_socket_device;
static ino_t instance_socket_inode;
static GHashTable *instance_clients;

static void free_instance_client(gpointer data)
{
    InstanceClient *client = data;
    if (instance_clients != NULL) g_hash_table_remove(instance_clients, client);
    g_clear_handle_id(&client->timeout, g_source_remove);
    close(client->fd);
    g_free(client);
}

static gboolean expire_instance_client(gpointer data)
{
    InstanceClient *client = data;
    client->timeout = 0;
    g_source_remove(client->source);
    return G_SOURCE_REMOVE;
}

static gboolean accept_instance_client(gint fd, GIOCondition condition, gpointer data)
{
    int accepted;
    (void)data;
    if (!(condition & G_IO_IN)) return G_SOURCE_REMOVE;
    while ((accepted = accept4(fd, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK)) >= 0) {
        InstanceClient *client;
        if (g_hash_table_size(instance_clients) >= 64) { close(accepted); continue; }
        client = g_new0(InstanceClient, 1);
        client->fd = accepted;
        client->source = g_unix_fd_add_full(G_PRIORITY_DEFAULT, accepted, G_IO_IN | G_IO_ERR | G_IO_HUP | G_IO_NVAL,
                                            receive_instance_request, client, free_instance_client);
        if (client->source == 0) { close(accepted); g_free(client); continue; }
        g_hash_table_add(instance_clients, client);
        client->timeout = g_timeout_add_seconds(6, expire_instance_client, client);
    }
    return G_SOURCE_CONTINUE;
}

static void close_instance_socket(void)
{
    struct stat status;
    g_clear_handle_id(&instance_socket_source, g_source_remove);
    if (instance_clients != NULL) {
        while (g_hash_table_size(instance_clients) != 0) {
            GHashTableIter iterator;
            gpointer key;
            g_hash_table_iter_init(&iterator, instance_clients);
            if (!g_hash_table_iter_next(&iterator, &key, NULL)) break;
            g_source_remove(((InstanceClient *)key)->source);
        }
        g_clear_pointer(&instance_clients, g_hash_table_unref);
    }
    if (instance_socket_fd >= 0) { close(instance_socket_fd); instance_socket_fd = -1; }
    if (instance_socket_path[0] != '\0' && lstat(instance_socket_path, &status) == 0 &&
        status.st_dev == instance_socket_device && status.st_ino == instance_socket_inode)
        unlink(instance_socket_path);
    instance_socket_path[0] = '\0';
}

static gboolean setup_instance_socket(const char *runtime)
{
    struct sockaddr_un address = {0};
    struct stat status;
    char *directory, *path;
    gboolean ok = FALSE;
    if (instance_socket_fd >= 0 || runtime == NULL || !g_path_is_absolute(runtime) || lstat(runtime, &status) != 0 ||
        !S_ISDIR(status.st_mode) || status.st_uid != getuid() || (status.st_mode & 077) != 0) return FALSE;
    directory = g_build_filename(runtime, "nieves", NULL);
    if (g_mkdir(directory, 0700) != 0 && errno != EEXIST) goto done;
    if (lstat(directory, &status) != 0 || !S_ISDIR(status.st_mode) ||
        status.st_uid != getuid() || (status.st_mode & 077) != 0) goto done;
    path = g_strdup_printf("%s/app-%ld.sock", directory, (long)getpid());
    if (strlen(path) >= sizeof(address.sun_path)) { g_free(path); goto done; }
    address.sun_family = AF_UNIX;
    g_strlcpy(address.sun_path, path, sizeof(address.sun_path));
    instance_socket_fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (instance_socket_fd < 0) { g_free(path); goto done; }
    if (bind(instance_socket_fd, (struct sockaddr *)&address, sizeof(address)) != 0) { g_free(path); goto done; }
    if (lstat(path, &status) != 0) { g_free(path); goto done; }
    g_strlcpy(instance_socket_path, path, sizeof(instance_socket_path));
    instance_socket_device = status.st_dev;
    instance_socket_inode = status.st_ino;
    g_free(path);
    if (chmod(instance_socket_path, 0600) != 0 || listen(instance_socket_fd, 64) != 0) goto done;
    instance_clients = g_hash_table_new(g_direct_hash, g_direct_equal);
    instance_socket_source = g_unix_fd_add(instance_socket_fd, G_IO_IN | G_IO_ERR | G_IO_HUP | G_IO_NVAL,
                                           accept_instance_client, NULL);
    ok = instance_socket_source != 0;
done:
    if (!ok) close_instance_socket();
    g_free(directory);
    return ok;
}

static gboolean setup_image_socket(ImageSession *session)
{
    register_terminal_session(session);
    return TRUE;
}

static void release_image_channel(ImageSession *session)
{
    release_pending_reply(session);
    if (session->tab_id != NULL) {
        if (find_terminal_session(session->tab_id) == session ||
            (terminal_sessions != NULL && g_hash_table_lookup(terminal_sessions, session->tab_id) == session))
            g_hash_table_remove(terminal_sessions, session->tab_id);
        g_clear_pointer(&session->tab_id, g_free);
    }
    if (image_visibility_source != 0) {
        g_source_remove(image_visibility_source);
        image_visibility_source = 0;
    }
}

static void close_terminal_session(ImageSession *session)
{
    session->closing = TRUE;
    g_clear_handle_id(&session->indicator_timer, g_source_remove);
    g_clear_handle_id(&session->output_timer, g_source_remove);
    if (session->rest_owner != NULL) {
        session->rest_owner->response_page = NULL;
        session->rest_owner->response_view = NULL;
        session->rest_owner->history_selector = NULL;
        session->rest_owner->history_model = NULL;
        session->rest_owner->headers_view = NULL;
        session->rest_owner->headers_expander = NULL;
        session->rest_owner->headers_reveal = NULL;
        session->rest_owner->save_binary = NULL;
        session->rest_owner->response_status = NULL;
        session->rest_owner->response_request = NULL;
        session->rest_owner->history_list = NULL;
        session->rest_owner = NULL;
    }
    if (session->note != NULL) {
        if (session->note->request_cancel != NULL) g_cancellable_cancel(session->note->request_cancel);
        if (session->note->response_page != NULL) {
            GtkWidget *page = session->note->response_page;
            ImageSession *response = g_object_get_data(G_OBJECT(page), "nieves-session");
            session->note->response_page = NULL;
            session->note->response_view = NULL;
            session->note->history_selector = NULL;
            session->note->history_model = NULL;
            session->note->headers_view = NULL;
            session->note->headers_expander = NULL;
            session->note->headers_reveal = NULL;
            session->note->save_binary = NULL;
            session->note->response_status = NULL;
            session->note->response_request = NULL;
            session->note->history_list = NULL;
            response->rest_owner = NULL;
            close_tab_page(response->window, page);
        }
        if (session->note->timer != 0) {
            g_source_remove(session->note->timer);
            session->note->timer = 0;
        }
        note_discard_draft(session->note);
        return;
    }
    release_image_channel(session);
    if (session->child_pid > 0) kill(session->child_pid, SIGHUP);
}

static gboolean on_confirmation_close(GtkWindow *dialog, gpointer user_data)
{
    GtkWindow *window = user_data;
    GtkWidget *page = g_object_get_data(G_OBJECT(dialog), "nieves-page");
    if (g_object_get_data(G_OBJECT(window), "nieves-confirm-close") == dialog)
        g_object_set_data(G_OBJECT(window), "nieves-confirm-close", NULL);
    if (page != NULL && g_object_get_data(G_OBJECT(page), "nieves-confirm-close") == dialog)
        g_object_set_data(G_OBJECT(page), "nieves-confirm-close", NULL);
    return FALSE;
}

static void on_confirmation_cancel(GtkButton *button, gpointer user_data)
{
    (void)button;
    gtk_window_close(GTK_WINDOW(user_data));
}

static void close_tab_page(GtkWindow *window, GtkWidget *page)
{
    ImageSession *page_session = g_object_get_data(G_OBJECT(page), "nieves-session");
    GtkNotebook *notebook = page_session != NULL ? page_session->notebook : NULL;
    GtkWindow *preferences = g_object_get_data(G_OBJECT(window), "preferences-window");
    int index = notebook != NULL ? gtk_notebook_page_num(notebook, page) : -1;
    if (preferences != NULL) gtk_window_close(preferences);
    if (index >= 0) {
        ImageSession *session = g_object_get_data(G_OBJECT(page), "nieves-session");
        close_terminal_session(session);
        gtk_notebook_remove_page(notebook, index);
    }
}

static void on_confirmation_accept(GtkButton *button, gpointer user_data)
{
    GtkWindow *dialog = user_data;
    GtkWindow *window = gtk_window_get_transient_for(dialog);
    GtkWidget *page = g_object_get_data(G_OBJECT(dialog), "nieves-page");
    (void)button;
    if (page == NULL) {
        g_object_set_data(G_OBJECT(window), "nieves-allow-close", GINT_TO_POINTER(1));
        gtk_window_close(dialog);
        gtk_window_close(window);
    } else {
        close_tab_page(window, page);
        gtk_window_close(dialog);
        finish_tab_removal(window);
    }
}

static GtkWidget *create_confirmation(GtkWindow *window, const char *title, const char *message, GtkWidget *page)
{
    GtkWidget *dialog = gtk_window_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *label = gtk_label_new(message);
    GtkWidget *cancel = gtk_button_new_with_label("Cancelar");
    GtkWidget *accept = gtk_button_new_with_label("Cerrar");
    gtk_window_set_title(GTK_WINDOW(dialog), title);
    gtk_window_set_transient_for(GTK_WINDOW(dialog), window);
    gtk_window_set_destroy_with_parent(GTK_WINDOW(dialog), TRUE);
    gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
    gtk_widget_set_margin_top(box, 18);
    gtk_widget_set_margin_bottom(box, 18);
    gtk_widget_set_margin_start(box, 18);
    gtk_widget_set_margin_end(box, 18);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_box_append(GTK_BOX(box), label);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(buttons), accept);
    gtk_box_append(GTK_BOX(box), buttons);
    gtk_window_set_child(GTK_WINDOW(dialog), box);
    if (page != NULL) g_object_set_data_full(G_OBJECT(dialog), "nieves-page", g_object_ref(page), g_object_unref);
    g_signal_connect(dialog, "close-request", G_CALLBACK(on_confirmation_close), window);
    g_signal_connect(cancel, "clicked", G_CALLBACK(on_confirmation_cancel), dialog);
    g_signal_connect(accept, "clicked", G_CALLBACK(on_confirmation_accept), dialog);
    gtk_window_set_default_widget(GTK_WINDOW(dialog), cancel);
    return dialog;
}

static gboolean session_has_active_process(ImageSession *session);

static gboolean on_window_close_request(GtkWindow *window, gpointer user_data)
{
    GtkNotebook *groups[4];
    GtkWidget *dialog;
    gboolean active = FALSE;
    (void)user_data;
    window_groups(window, groups);
    dialog = g_object_get_data(G_OBJECT(window), "nieves-confirm-close");
    if (g_object_get_data(G_OBJECT(window), "nieves-allow-close") == NULL &&
        note_request_window_close(window)) return TRUE;
    if (dialog == NULL && g_object_get_data(G_OBJECT(window), "nieves-allow-close") == NULL) {
        for (guint group = 0; group < G_N_ELEMENTS(groups) && !active; group++) {
            if (groups[group] == NULL) continue;
            for (int index = 0; index < gtk_notebook_get_n_pages(groups[group]); index++) {
                GtkWidget *page = gtk_notebook_get_nth_page(groups[group], index);
                ImageSession *session = g_object_get_data(G_OBJECT(page), "nieves-session");
                if (session_has_active_process(session)) {
                    active = TRUE;
                    break;
                }
            }
        }
    }
    if (window_tab_count(window) == 0 ||
        g_object_get_data(G_OBJECT(window), "nieves-allow-close") != NULL ||
        (dialog == NULL && !active)) {
        g_object_set_data(G_OBJECT(window), "nieves-closing-window", GINT_TO_POINTER(1));
        for (guint group = 0; group < G_N_ELEMENTS(groups); group++) {
            if (groups[group] == NULL) continue;
            while (gtk_notebook_get_n_pages(groups[group]) > 0) {
                GtkWidget *page = gtk_notebook_get_nth_page(groups[group], 0);
                ImageSession *session = g_object_get_data(G_OBJECT(page), "nieves-session");
                close_terminal_session(session);
                gtk_notebook_remove_page(groups[group], 0);
            }
        }
        return FALSE;
    }
    if (dialog == NULL) {
        dialog = create_confirmation(window, "Cerrar ventana",
                                     "¿Cerrar todas las pestañas? Sus procesos pueden terminar.", NULL);
        g_object_set_data(G_OBJECT(window), "nieves-confirm-close", dialog);
    }
    gtk_window_present(GTK_WINDOW(dialog));
    return TRUE;
}

static void free_image_session(gpointer user_data)
{
    ImageSession *session = user_data;
    if (session->indicator_timer != 0) g_source_remove(session->indicator_timer);
    if (session->output_timer != 0) g_source_remove(session->output_timer);
    if (session->note != NULL) {
        note_free(session->note);
        g_free(session);
        return;
    }
    if (image_terminal != NULL) {
        g_signal_handlers_disconnect_by_data(image_terminal, session);
        g_signal_handlers_disconnect_by_data(gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(image_terminal)), session);
    }
    if (session->popover != NULL && gtk_widget_get_parent(session->popover) != NULL)
        gtk_widget_unparent(session->popover);
    iav_detach(session);
    g_list_free_full(terminal_images, g_free);
    terminal_images = NULL;
    release_image_channel(session);
    g_clear_pointer(&image_hiding_processes, g_hash_table_unref);
    g_clear_pointer(&pending_image_path, g_free);
    g_free(session->command_line);
    g_free(session->command_directory);
    if (image_terminal != NULL) g_object_unref(image_terminal);
    g_free(session);
}

static void on_child_exited(VteTerminal *terminal, int status, gpointer user_data)
{
    ImageSession *session = user_data;
    GtkWindow *window;
    GtkNotebook *notebook;
    int page;

    (void)terminal;
    (void)status;
    session->child_pid = 0;
    if (session->closing) return;
    window = session->window;
    notebook = session->notebook;
    page = gtk_notebook_page_num(notebook, session->page);
    {
        GtkWindow *preferences = g_object_get_data(G_OBJECT(window), "preferences-window");
        if (preferences != NULL) gtk_window_close(preferences);
    }
    if (page >= 0) {
        release_image_channel(session);
        gtk_notebook_remove_page(notebook, page);
    }
    finish_tab_removal(window);
}

static void on_spawn_complete(VteTerminal *terminal, GPid child_pid,
                              GError *error, gpointer user_data)
{
    GtkWidget *page = user_data;
    ImageSession *session = g_object_get_data(G_OBJECT(page), "nieves-session");
    const char *pending = g_object_get_data(G_OBJECT(page), "nieves-initial-command");
    (void)terminal;

    if (error != NULL) {
        char *message = g_strdup_printf("No se pudo iniciar la shell de Nieves: %s\r\n", error->message);
        g_printerr("No se pudo iniciar la shell de Nieves: %s\n", error->message);
        if (!session->closing) vte_terminal_feed(terminal, message, -1);
        g_free(message);
    } else {
        session->child_pid = child_pid;
        if (session->closing) kill(child_pid, SIGHUP);
        else if (pending != NULL) vte_terminal_feed_child(terminal, pending, -1);
        g_spawn_close_pid(child_pid);
    }
    if (pending != NULL && !session->closing) {
        g_object_set_data(G_OBJECT(page), "nieves-initial-command", NULL);
        gtk_widget_set_sensitive(GTK_WIDGET(terminal), TRUE);
        if (gtk_window_is_active(session->window) && active_session(session->window) == session)
            gtk_widget_grab_focus(GTK_WIDGET(terminal));
    }
    g_object_unref(page);
}

static void on_window_above_changed(GObject *surface, GParamSpec *property, gpointer user_data);
static gboolean window_set_above(GtkWindow *window, gboolean above);

static void window_above_poll_free(gpointer data)
{
    GWeakRef *reference = data;
    g_weak_ref_clear(reference);
    g_free(reference);
}

static gboolean window_above_poll(gpointer data)
{
    GtkWindow *window = g_weak_ref_get(data);
    GdkSurface *surface;
    if (window == NULL) return G_SOURCE_REMOVE;
    if (!gtk_widget_get_mapped(GTK_WIDGET(window))) {
        g_object_set_data(G_OBJECT(window), "nieves-above-poll", NULL);
        g_object_unref(window);
        return G_SOURCE_REMOVE;
    }
    surface = gtk_native_get_surface(GTK_NATIVE(window));
    if (surface != NULL && !gdk_surface_is_destroyed(surface)) on_window_above_changed(G_OBJECT(surface), NULL, window);
    g_object_unref(window);
    return G_SOURCE_CONTINUE;
}

static gboolean apply_pending_window_above(gpointer data)
{
    GtkWindow *window = data;
    int pending = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(window), "nieves-pending-above"));
    g_object_set_data(G_OBJECT(window), "nieves-pending-above", NULL);
    if (pending != 0 && gtk_widget_get_mapped(GTK_WIDGET(window)))
        window_set_above(window, pending == 1);
    return G_SOURCE_REMOVE;
}

static void on_window_map(GtkWidget *window, gpointer user_data)
{
    PreferencesState *state = g_object_get_data(G_OBJECT(window), "preferences-state");
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(window));

    (void)user_data;
    app_set_window_icon(GTK_WINDOW(window));
    if (state != NULL) app_apply_window_opacity(GTK_WINDOW(window), &state->theme);
    if (surface != NULL && GDK_IS_TOPLEVEL(surface) &&
        g_object_get_data(G_OBJECT(surface), "nieves-above-handler") == NULL) {
        g_signal_connect_object(surface, "notify::state", G_CALLBACK(on_window_above_changed), window, 0);
        g_object_set_data(G_OBJECT(surface), "nieves-above-handler", GINT_TO_POINTER(1));
        on_window_above_changed(G_OBJECT(surface), NULL, window);
    }
#if defined(GDK_WINDOWING_X11)
    if (surface != NULL && GDK_IS_X11_SURFACE(surface) &&
        g_object_get_data(G_OBJECT(window), "nieves-above-poll") == NULL) {
        GWeakRef *reference = g_new0(GWeakRef, 1);
        guint source;
        g_weak_ref_init(reference, window);
        source = g_timeout_add_full(G_PRIORITY_DEFAULT, 200, window_above_poll, reference, window_above_poll_free);
        g_object_set_data(G_OBJECT(window), "nieves-above-poll", GUINT_TO_POINTER(source));
    }
#endif
    if (g_object_get_data(G_OBJECT(window), "nieves-pending-above") != NULL)
        g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, apply_pending_window_above, g_object_ref(window), g_object_unref);
}

static char *find_shell_path(void)
{
    return app_project_file("build/nieves-shell");
}

static void free_preferences_state(gpointer data)
{
    PreferencesState *state = data;
    g_free(state->profile);
    g_free(state);
}

static ImageSession *active_session(GtkWindow *window)
{
    GtkNotebook *notebook = active_notebook(window);
    if (notebook == NULL) return NULL;
    GtkWidget *page = gtk_notebook_get_nth_page(notebook, gtk_notebook_get_current_page(notebook));
    return page != NULL ? g_object_get_data(G_OBJECT(page), "nieves-session") : NULL;
}

static char *session_directory(ImageSession *session)
{
    char *directory = NULL;
    if (session != NULL && session->note != NULL) return g_strdup(note_directory(session->note));
    if (session != NULL && session->child_pid > 0) {
        char *path = g_strdup_printf("/proc/%ld/cwd", (long)session->child_pid);
        directory = g_file_read_link(path, NULL);
        g_free(path);
        if (directory != NULL && !g_file_test(directory, G_FILE_TEST_IS_DIR))
            g_clear_pointer(&directory, g_free);
    }
    return directory != NULL ? directory : g_get_current_dir();
}

static gboolean close_reloaded_window(gpointer data)
{
    g_object_set_data(G_OBJECT(data), "nieves-allow-close", GINT_TO_POINTER(1));
    gtk_window_close(GTK_WINDOW(data));
    return G_SOURCE_REMOVE;
}

static gboolean request_terminal_reload(ImageSession *session, uid_t sender_uid, pid_t sender_pid)
{
    PreferencesState *state;
    char *cwd_path, *directory, *executable;
    char **environment;
    char *arguments[3];
    GError *error = NULL;
    gboolean started;
    if (sender_uid != getuid() || session->closing || session->window == NULL || session->note != NULL ||
        session->child_pid <= 0 || sender_pid != session->child_pid ||
        window_tab_count(session->window) != 1 || session_has_active_process(session)) return FALSE;
    cwd_path = g_strdup_printf("/proc/%ld/cwd", (long)session->child_pid);
    directory = g_file_read_link(cwd_path, NULL);
    g_free(cwd_path);
    if (directory == NULL || !g_path_is_absolute(directory) || !g_file_test(directory, G_FILE_TEST_IS_DIR) || access(directory, X_OK) != 0) {
        g_free(directory);
        return FALSE;
    }
    executable = app_project_file("build/nieves-terminal");
    if (executable == NULL) { g_free(directory); return FALSE; }
    arguments[0] = executable;
    arguments[1] = "--new-instance";
    arguments[2] = NULL;
    state = g_object_get_data(G_OBJECT(session->window), "preferences-state");
    environment = g_get_environ();
    if (state != NULL && state->profile != NULL)
        environment = g_environ_setenv(environment, "NIEVES_PROFILE", state->profile, TRUE);
    started = g_spawn_async(directory, arguments, environment, G_SPAWN_DEFAULT, NULL, NULL, NULL, &error);
    if (started)
        g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, close_reloaded_window, g_object_ref(session->window), g_object_unref);
    else {
        g_warning("No se pudo reiniciar Nieves: %s", error->message);
        g_clear_error(&error);
    }
    g_strfreev(environment);
    g_free(executable);
    g_free(directory);
    return started;
}

static GtkWidget *link_dialog(GtkWindow *window, const char *title, const char *message,
                              const char *accept_label, GCallback accept_callback)
{
    GtkWidget *dialog = gtk_window_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *label = gtk_label_new(message);
    GtkWidget *cancel = gtk_button_new_with_label(accept_callback != NULL ? "Cancelar" : "Cerrar");
    gtk_window_set_title(GTK_WINDOW(dialog), title);
    gtk_window_set_transient_for(GTK_WINDOW(dialog), window);
    gtk_window_set_destroy_with_parent(GTK_WINDOW(dialog), TRUE);
    gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
    gtk_widget_set_margin_top(box, 18);
    gtk_widget_set_margin_bottom(box, 18);
    gtk_widget_set_margin_start(box, 18);
    gtk_widget_set_margin_end(box, 18);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 70);
    gtk_label_set_selectable(GTK_LABEL(label), TRUE);
    gtk_box_append(GTK_BOX(box), label);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    gtk_box_append(GTK_BOX(buttons), cancel);
    g_signal_connect(cancel, "clicked", G_CALLBACK(on_confirmation_cancel), dialog);
    if (accept_callback != NULL) {
        GtkWidget *accept = gtk_button_new_with_label(accept_label);
        gtk_box_append(GTK_BOX(buttons), accept);
        g_signal_connect(accept, "clicked", accept_callback, dialog);
    }
    gtk_box_append(GTK_BOX(box), buttons);
    gtk_window_set_child(GTK_WINDOW(dialog), box);
    gtk_window_set_default_widget(GTK_WINDOW(dialog), cancel);
    return dialog;
}

static void link_error(GtkWindow *window, const char *message)
{
    GtkWidget *dialog = link_dialog(window, "No se pudo abrir", message, NULL, NULL);
    gtk_window_present(GTK_WINDOW(dialog));
}

static const char *note_directory(Note *note)
{
    return note->cwd;
}

static void note_discard_draft(Note *note)
{
    if (note->draft != NULL) g_unlink(note->draft);
    note->draft_pending = FALSE;
}

typedef struct {
    GtkCssProvider *provider;
    GHashTable *rules;
} NoteCssShared;

static void note_css_shared_free(gpointer data)
{
    NoteCssShared *shared = data;
    g_hash_table_unref(shared->rules);
    g_object_unref(shared->provider);
    g_free(shared);
}

static void note_css_rebuild(NoteCssShared *shared)
{
    GString *css = g_string_new(NULL);
    GHashTableIter iterator;
    gpointer rule;
    g_hash_table_iter_init(&iterator, shared->rules);
    while (g_hash_table_iter_next(&iterator, NULL, &rule)) g_string_append(css, rule);
#if GTK_CHECK_VERSION(4, 12, 0)
    gtk_css_provider_load_from_string(shared->provider, css->str);
#else
    gtk_css_provider_load_from_data(shared->provider, css->str, -1);
#endif
    g_string_free(css, TRUE);
}

static void note_css_set(Note *note, const char *css)
{
    NoteCssShared *shared;
    if (note->display == NULL) note->display = g_object_ref(gtk_widget_get_display(note->view));
    shared = g_object_get_data(G_OBJECT(note->display), "nieves-note-css");
    if (shared == NULL) {
        shared = g_new0(NoteCssShared, 1);
        shared->provider = gtk_css_provider_new();
        shared->rules = g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, g_free);
        gtk_style_context_add_provider_for_display(note->display, GTK_STYLE_PROVIDER(shared->provider), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_set_data_full(G_OBJECT(note->display), "nieves-note-css", shared, note_css_shared_free);
    }
    note->css = shared->provider;
    g_hash_table_replace(shared->rules, note, g_strdup(css));
    note_css_rebuild(shared);
}

static void note_free(Note *note)
{
    if (note->timer != 0) g_source_remove(note->timer);
    if (note->capture_monitor != NULL) {
        g_file_monitor_cancel(note->capture_monitor);
        g_clear_object(&note->capture_monitor);
    }
    if (note->rest_links_tick != 0) gtk_widget_remove_tick_callback(note->session->page, note->rest_links_tick);
    if (note->lock_fd >= 0) close(note->lock_fd);
    if (note->css != NULL) {
        NoteCssShared *shared = g_object_get_data(G_OBJECT(note->display), "nieves-note-css");
        if (shared != NULL) {
            g_hash_table_remove(shared->rules, note);
            note_css_rebuild(shared);
        }
        g_object_unref(note->display);
    }
    g_free(note->cwd);
    g_free(note->path);
    g_free(note->file_etag);
    g_free(note->note_etag);
    g_free(note->file_checksum);
    g_free(note->planned_path);
    g_free(note->draft);
    g_free(note->lock_path);
    g_clear_object(&note->request_cancel);
    g_clear_pointer(&note->responses, g_hash_table_unref);
    g_clear_pointer(&note->secrets, g_hash_table_unref);
    g_clear_pointer(&note->request_lines, g_hash_table_unref);
    g_clear_pointer(&note->rest_links, g_ptr_array_unref);
    g_clear_pointer(&note->history, g_ptr_array_unref);
    g_clear_pointer(&note->batch_document, req_document_free);
    g_clear_pointer(&note->batch_dotenv, g_hash_table_unref);
    g_free(note);
}

static char *note_text(Note *note)
{
    GtkTextIter start, end;
    gtk_text_buffer_get_bounds(note->buffer, &start, &end);
    return gtk_text_buffer_get_text(note->buffer, &start, &end, FALSE);
}

static gboolean note_target_taken(Note *note, const char *path)
{
    GtkNotebook *groups[4];
    window_groups(note->session->window, groups);
    if (g_file_test(path, G_FILE_TEST_EXISTS)) return TRUE;
    for (guint group = 0; group < G_N_ELEMENTS(groups); group++) {
        if (groups[group] == NULL) continue;
        for (int index = 0; index < gtk_notebook_get_n_pages(groups[group]); index++) {
            GtkWidget *page = gtk_notebook_get_nth_page(groups[group], index);
            ImageSession *other = g_object_get_data(G_OBJECT(page), "nieves-session");
            if (other != NULL && other->note != NULL && other->note != note &&
                (g_strcmp0(other->note->path, path) == 0 || g_strcmp0(other->note->planned_path, path) == 0))
                return TRUE;
        }
    }
    return FALSE;
}

static char *note_target(Note *note)
{
    char *base, *directory, *filename, *path;
    if (note->path != NULL) return g_strdup(note->path);
    if (note->planned_path != NULL) return g_strdup(note->planned_path);
    if (note->is_rest) {
        path = g_build_filename(note->cwd, "requests.rest", NULL);
        if (note_target_taken(note, path)) {
            g_free(path);
            for (guint index = 1; index < 10000; index++) {
                filename = g_strdup_printf("requests-%u.rest", index);
                path = g_build_filename(note->cwd, filename, NULL);
                g_free(filename);
                if (!note_target_taken(note, path)) break;
                g_clear_pointer(&path, g_free);
            }
        }
        note->planned_path = g_strdup(path);
        return path;
    }
    base = fnote_base_directory();
    directory = base != NULL ? fnote_project_directory(base, note->cwd) : NULL;
    g_free(base);
    if (directory == NULL) return NULL;
    filename = fnote_note_filename("nota", g_get_real_time() / 1000);
    path = g_build_filename(directory, filename, NULL);
    if (note_target_taken(note, path)) {
        char *original = path;
        for (guint index = 1; index < 10000; index++) {
            char *candidate = fnote_note_filename("nota", g_get_real_time() / 1000 + index);
            path = g_build_filename(directory, candidate, NULL);
            g_free(candidate);
            if (!note_target_taken(note, path)) break;
            g_free(path);
            path = NULL;
        }
        g_free(original);
    }
    note->planned_path = g_strdup(path);
    g_free(filename);
    g_free(directory);
    return path;
}

static void note_title(Note *note)
{
    GtkWidget *label = g_object_get_data(G_OBJECT(note->session->page), "nieves-tab-title");
    char *name = note->is_rest && note->path == NULL ? g_strdup("sin guardar") :
                 g_path_get_basename(note->is_rest || note->file_etag || note->editor_preview ? note->path : note->cwd);
    char *title = note->capturing ? g_strdup_printf("%s · capturando… · ◌", name) :
        note->capture_status != 0 ? g_strdup_printf("%s · %s", name, note->capture_status == 1 ? "✓" : "✗") :
        g_strdup_printf(note->file_etag || note->editor_preview ? "%s%s" : note->is_rest ? "REST · %s%s" : "nota · %s%s", name, note->dirty ? " *" : "");
    if (label != NULL && !note->capturing && note->capture_status != 0) {
        PreferencesState *preferences = g_object_get_data(G_OBJECT(note->session->window), "preferences-state");
        GdkRGBA color;
        const char *value = preferences != NULL ? (note->capture_status == 1 ? preferences->theme.status_ok_color :
                                                   preferences->theme.status_error_color) :
                            (note->capture_status == 1 ? "green" : "red");
        if (gdk_rgba_parse(&color, value)) {
            char *markup = g_markup_printf_escaped("%s · <span foreground=\"#%02x%02x%02x\">%s</span>", name,
                (unsigned)(color.red * 255), (unsigned)(color.green * 255), (unsigned)(color.blue * 255),
                note->capture_status == 1 ? "✓" : "✗");
            gtk_label_set_markup(GTK_LABEL(label), markup);
            g_free(markup);
        } else gtk_label_set_text(GTK_LABEL(label), title);
    } else if (label != NULL) gtk_label_set_text(GTK_LABEL(label), title);
    if (note->response_page != NULL) {
        GtkWidget *response_label = g_object_get_data(G_OBJECT(note->response_page), "nieves-tab-title");
        char *response_title = g_strdup_printf("Respuesta · %s", name);
        if (response_label != NULL) gtk_label_set_text(GTK_LABEL(response_label), response_title);
        g_free(response_title);
    }
    g_free(title);
    g_free(name);
}

static void note_capture_refresh(Note *note)
{
    static const char marker[] = "<!-- fnote-capture: active -->\n";
    int status = FNOTE_CAPTURE_NONE;
    char *text = fnote_read_capture_bounded(note->path, note->cwd, &status, EDITOR_HARD_MAX_BYTES, NULL);
    GtkWidget *scroll;
    GtkAdjustment *adjustment;
    gboolean following, active;
    if (text == NULL || !editor_content_safe(text, strlen(text))) {
        gtk_label_set_text(GTK_LABEL(note->status), "Captura demasiado grande o no válida; el contenido sigue en el archivo.");
        g_free(text);
        return;
    }
    active = status == FNOTE_CAPTURE_ACTIVE || g_str_has_suffix(text, marker);
    if (g_str_has_suffix(text, marker)) text[strlen(text) - strlen(marker)] = '\0';
    else if (note->capturing && status == FNOTE_CAPTURE_NONE) {
        char *marker_start = g_strrstr(text, "<!-- fnote-capture: result=");
        if (marker_start != NULL) {
            char *end;
            gint64 parsed = g_ascii_strtoll(marker_start + strlen("<!-- fnote-capture: result="), &end, 10);
            if (parsed >= 0 && parsed <= 255 && strcmp(end, " -->\n") == 0) {
                status = (int)parsed;
                *marker_start = '\0';
            }
        }
    }
    if (status < 0 && !active) status = 0;
    scroll = gtk_widget_get_ancestor(note->view, GTK_TYPE_SCROLLED_WINDOW);
    adjustment = scroll != NULL ? gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll)) : NULL;
    following = adjustment == NULL || gtk_adjustment_get_value(adjustment) + gtk_adjustment_get_page_size(adjustment) >=
        gtk_adjustment_get_upper(adjustment) - 4.0;
    note->capture_loading = TRUE;
    {
        GtkTextIter start, end, next;
        const char *suffix = text;
        gtk_text_buffer_get_bounds(note->buffer, &start, &end);
        while (!gtk_text_iter_is_end(&start) && *suffix != '\0') {
            char *current;
            gsize shared = 0, length;
            next = start;
            gtk_text_iter_forward_chars(&next, 4096);
            current = gtk_text_buffer_get_text(note->buffer, &start, &next, FALSE);
            length = strlen(current);
            while (shared < length && suffix[shared] != '\0' && current[shared] == suffix[shared]) shared++;
            while (shared > 0 && ((unsigned char)suffix[shared] & 0xc0) == 0x80) shared--;
            gtk_text_iter_forward_chars(&start, (int)g_utf8_pointer_to_offset(suffix, suffix + shared));
            suffix += shared;
            g_free(current);
            if (shared < length) break;
        }
        if (!gtk_text_iter_is_end(&start)) gtk_text_buffer_delete(note->buffer, &start, &end);
        if (*suffix != '\0') gtk_text_buffer_insert(note->buffer, &start, suffix, -1);
    }
    note->capture_loading = FALSE;
    note->dirty = FALSE;
    note->draft_pending = FALSE;
    gtk_text_buffer_set_modified(note->buffer, FALSE);
    if (following) {
        GtkTextIter end;
        gtk_text_buffer_get_end_iter(note->buffer, &end);
        gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(note->view), &end, 0.0, FALSE, 0, 0);
    }
    if (!active && note->capturing) {
        note->capturing = FALSE;
        note->capture_status = status == 0 ? 1 : 2;
        gtk_text_view_set_editable(GTK_TEXT_VIEW(note->view), TRUE);
        note->session->command_state = note->capture_status == 1 ? COMMAND_OK : COMMAND_ERROR;
        note->session->command_finished = g_get_monotonic_time();
        note->session->command_duration = note->session->command_finished - note->session->command_started;
        note->session->command_status = status;
        refresh_tab_indicator(note->session);
        if (note->capture_monitor != NULL) g_file_monitor_cancel(note->capture_monitor);
    }
    note_title(note);
    g_free(text);
}

static void note_capture_changed(GFileMonitor *monitor, GFile *file, GFile *other,
                                 GFileMonitorEvent event, gpointer data)
{
    Note *note = data;
    char *path = file != NULL ? g_file_get_path(file) : NULL;
    char *other_path = other != NULL ? g_file_get_path(other) : NULL;
    (void)monitor;
    (void)event;
    if (g_strcmp0(path, note->path) == 0 || g_strcmp0(other_path, note->path) == 0)
        note_capture_refresh(note);
    g_free(path);
    g_free(other_path);
}

static gboolean note_capture_begin(Note *note)
{
    char *directory = g_path_get_dirname(note->path);
    GFile *file = g_file_new_for_path(directory);
    note->capture_monitor = g_file_monitor_directory(file, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL);
    g_object_unref(file);
    g_free(directory);
    if (note->capture_monitor == NULL) return FALSE;
    note->capturing = TRUE;
    gtk_text_view_set_editable(GTK_TEXT_VIEW(note->view), FALSE);
    note->session->command_state = COMMAND_RUNNING;
    note->session->command_started = g_get_monotonic_time();
    g_signal_connect(note->capture_monitor, "changed", G_CALLBACK(note_capture_changed), note);
    note_capture_refresh(note);
    refresh_tab_indicator(note->session);
    return TRUE;
}

static gboolean note_check_contents(Note *note, GFile *file, GError **error)
{
    g_autoptr(GFileInputStream) stream = g_file_read(file, NULL, error);
    g_autoptr(GChecksum) checksum = g_checksum_new(G_CHECKSUM_SHA256);
    guchar buffer[65536];
    gsize total = 0;
    gssize count;
    if (!stream) return FALSE;
    while ((count = g_input_stream_read(G_INPUT_STREAM(stream), buffer, sizeof(buffer), NULL, error)) > 0) {
        total += count;
        if (total > EDITOR_HARD_MAX_BYTES) break;
        g_checksum_update(checksum, buffer, count);
    }
    if (count < 0) return FALSE;
    if (total > EDITOR_HARD_MAX_BYTES || !note->file_checksum ||
        g_strcmp0(g_checksum_get_string(checksum), note->file_checksum) != 0) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_WRONG_ETAG,
                            "El archivo cambió en disco. Tus cambios siguen en el editor; compara ambas versiones antes de guardar.");
        return FALSE;
    }
    return TRUE;
}

static gboolean note_save(Note *note, GError **error)
{
    char *path, *text, *directory;
    if (note->editor_loading) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_PENDING, "El archivo todavía no terminó de cargar");
        return FALSE;
    }
    if (note->editor_preview) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED, "La vista previa es de solo lectura");
        return FALSE;
    }
    if (note->note_etag) {
        g_autoptr(GFile) file = g_file_new_for_path(note->path);
        g_autofree char *body = note_text(note);
        g_autofree char *contents = note->is_rest ? g_strdup(body) : g_strdup_printf("<!-- fnote: %s -->\n%s", note->cwd, body);
        char *new_etag = NULL;
        if (!g_file_test(note->path, G_FILE_TEST_IS_REGULAR)) {
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "El archivo ya no está en disco");
            return FALSE;
        }
        if (!note_check_contents(note, file, error)) return FALSE;
        if (!g_file_replace_contents(file, contents, strlen(contents), note->note_etag, FALSE,
                                     G_FILE_CREATE_NONE, &new_etag, NULL, error)) return FALSE;
        g_free(note->note_etag);
        note->note_etag = new_etag;
        g_free(note->file_checksum);
        note->file_checksum = g_compute_checksum_for_string(G_CHECKSUM_SHA256, contents, -1);
        note->dirty = FALSE;
        gtk_text_buffer_set_modified(note->buffer, FALSE);
        note_discard_draft(note);
        note_title(note);
        return TRUE;
    }
    if (note->file_etag) {
        g_autoptr(GFile) file = g_file_new_for_path(note->path);
        g_autofree char *contents = note_text(note);
        char *new_etag = NULL;
        if (!g_file_test(note->path, G_FILE_TEST_IS_REGULAR)) {
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "El archivo ya no está en disco");
            return FALSE;
        }
        if (!note_check_contents(note, file, error)) return FALSE;
        if (!g_file_replace_contents(file, contents, strlen(contents), note->file_etag, FALSE,
                                     G_FILE_CREATE_NONE, &new_etag, NULL, error)) return FALSE;
        g_free(note->file_etag);
        note->file_etag = new_etag;
        g_free(note->file_checksum);
        note->file_checksum = g_compute_checksum_for_string(G_CHECKSUM_SHA256, contents, -1);
        note->dirty = FALSE;
        gtk_text_buffer_set_modified(note->buffer, FALSE);
        note_title(note);
        return TRUE;
    }
    if (note->capturing) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "La captura sigue en curso");
        return FALSE;
    }
    path = note_target(note);
    gboolean result;
    int reserved = -1;
    if (path == NULL) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "Configura fnote_dir o el directorio Escritorio");
        return FALSE;
    }
    if (note->path == NULL || note->new_file) {
        char *original = g_strdup(path);
        directory = g_path_get_dirname(path);
        if (g_mkdir_with_parents(directory, 0700) != 0) {
            g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s", g_strerror(errno));
            g_free(directory);
            g_free(original);
            g_free(path);
            return FALSE;
        }
        g_free(directory);
        for (guint index = 0; index < 10000; index++) {
            if (index > 0 && note->is_rest) break;
            if (index > 0) {
                g_free(path);
                path = g_strdup_printf("%.*s-%u.md", (int)strlen(original) - 3, original, index);
            }
            reserved = g_open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
            if (reserved >= 0 || errno != EEXIST) break;
        }
        g_free(original);
        if (reserved < 0) {
            g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s", g_strerror(errno));
            g_free(path);
            return FALSE;
        }
        close(reserved);
    }
    text = note_text(note);
    result = note->is_rest ? g_file_set_contents_full(path, text, -1,
        G_FILE_SET_CONTENTS_CONSISTENT | G_FILE_SET_CONTENTS_DURABLE, 0600, error)
        : fnote_write(path, note->cwd, text, error);
    if (result) {
        g_autofree char *contents = note->is_rest ? g_strdup(text) : g_strdup_printf("<!-- fnote: %s -->\n%s", note->cwd, text);
        g_autoptr(GFile) file = g_file_new_for_path(path);
        g_autoptr(GFileInfo) info = g_file_query_info(file, G_FILE_ATTRIBUTE_ETAG_VALUE, G_FILE_QUERY_INFO_NONE, NULL, NULL);
        g_free(note->note_etag);
        note->note_etag = g_strdup(info && g_file_info_get_etag(info) ? g_file_info_get_etag(info) : "");
        g_free(note->file_checksum);
        note->file_checksum = g_compute_checksum_for_string(G_CHECKSUM_SHA256, contents, -1);
    }
    g_free(text);
    if (!result && reserved >= 0) g_unlink(path);
    if (result) {
        g_free(note->path);
        note->path = g_strdup(path);
        g_clear_pointer(&note->planned_path, g_free);
        note->new_file = FALSE;
        note->dirty = FALSE;
        gtk_text_buffer_set_modified(note->buffer, FALSE);
        note_discard_draft(note);
        note_title(note);
    }
    g_free(path);
    return result;
}

static gboolean note_needs_confirmation(Note *note)
{
    return note->dirty && (note->file_etag || note->note_etag || gtk_text_buffer_get_char_count(note->buffer) > 0);
}

static void note_dialog_decide(GtkButton *button, gpointer data)
{
    GtkWindow *dialog = data, *window = gtk_window_get_transient_for(dialog);
    GtkWidget *page = g_object_get_data(G_OBJECT(dialog), "nieves-page");
    gboolean save = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "save"));
    GtkNotebook *groups[4];
    GError *error = NULL;
    window_groups(window, groups);
    for (guint group = 0; group < G_N_ELEMENTS(groups); group++) {
        if (groups[group] == NULL) continue;
        for (int index = 0; index < gtk_notebook_get_n_pages(groups[group]); index++) {
            GtkWidget *candidate = gtk_notebook_get_nth_page(groups[group], index);
            ImageSession *session = g_object_get_data(G_OBJECT(candidate), "nieves-session");
            if ((page != NULL && page != candidate) || session == NULL || session->note == NULL ||
                !note_needs_confirmation(session->note)) continue;
            if (save && !note_save(session->note, &error)) {
                gtk_label_set_text(GTK_LABEL(g_object_get_data(G_OBJECT(dialog), "note-error")), error->message);
                g_clear_error(&error);
                return;
            }
        }
    }
    if (page != NULL) {
        g_object_ref(page);
        gtk_window_close(dialog);
        close_tab_page(window, page);
        g_object_unref(page);
        finish_tab_removal(window);
    } else {
        g_object_set_data(G_OBJECT(window), "nieves-allow-close", GINT_TO_POINTER(1));
        gtk_window_close(dialog);
        gtk_window_close(window);
    }
}

static gboolean note_dialog_closed(GtkWindow *dialog, gpointer data)
{
    GtkWindow *window = data;
    GtkWidget *page = g_object_get_data(G_OBJECT(dialog), "nieves-page");
    if (page != NULL) g_object_set_data(G_OBJECT(page), "nieves-note-dialog", NULL);
    else g_object_set_data(G_OBJECT(window), "nieves-note-dialog", NULL);
    return FALSE;
}

static void note_show_confirmation(GtkWindow *window, GtkWidget *page, const char *message)
{
    GObject *owner = G_OBJECT(page != NULL ? page : GTK_WIDGET(window));
    GtkWidget *dialog = g_object_get_data(owner, "nieves-note-dialog");
    GtkWidget *box, *label, *buttons, *cancel, *discard, *save, *error;
    if (dialog != NULL) {
        gtk_window_present(GTK_WINDOW(dialog));
        return;
    }
    dialog = gtk_window_new();
    box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    label = gtk_label_new(message);
    error = gtk_label_new("");
    buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    cancel = gtk_button_new_with_label("Cancelar");
    discard = gtk_button_new_with_label("Descartar");
    save = gtk_button_new_with_label("Guardar");
    gtk_window_set_title(GTK_WINDOW(dialog), page != NULL ? "Cerrar nota" : "Cerrar ventana");
    gtk_window_set_transient_for(GTK_WINDOW(dialog), window);
    gtk_window_set_destroy_with_parent(GTK_WINDOW(dialog), TRUE);
    gtk_window_set_modal(GTK_WINDOW(dialog), TRUE);
    gtk_widget_set_margin_top(box, 18);
    gtk_widget_set_margin_bottom(box, 18);
    gtk_widget_set_margin_start(box, 18);
    gtk_widget_set_margin_end(box, 18);
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_selectable(GTK_LABEL(label), TRUE);
    gtk_box_append(GTK_BOX(box), label);
    gtk_box_append(GTK_BOX(box), error);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    gtk_box_append(GTK_BOX(buttons), cancel);
    gtk_box_append(GTK_BOX(buttons), discard);
    gtk_box_append(GTK_BOX(buttons), save);
    gtk_box_append(GTK_BOX(box), buttons);
    gtk_window_set_child(GTK_WINDOW(dialog), box);
    gtk_window_set_default_widget(GTK_WINDOW(dialog), cancel);
    g_object_set_data(G_OBJECT(dialog), "note-error", error);
    if (page != NULL) g_object_set_data_full(G_OBJECT(dialog), "nieves-page", g_object_ref(page), g_object_unref);
    g_object_set_data(G_OBJECT(save), "save", GINT_TO_POINTER(1));
    g_object_set_data(owner, "nieves-note-dialog", dialog);
    g_signal_connect(dialog, "close-request", G_CALLBACK(note_dialog_closed), window);
    g_signal_connect(cancel, "clicked", G_CALLBACK(on_confirmation_cancel), dialog);
    g_signal_connect(discard, "clicked", G_CALLBACK(note_dialog_decide), dialog);
    g_signal_connect(save, "clicked", G_CALLBACK(note_dialog_decide), dialog);
    gtk_window_present(GTK_WINDOW(dialog));
}

static gboolean note_request_close(ImageSession *session)
{
    char *path, *message;
    if (!note_needs_confirmation(session->note)) return FALSE;
    path = note_target(session->note);
    message = g_strdup_printf("Guardar cambios en:\n%s", path != NULL ? path : "Destino no configurado");
    note_show_confirmation(session->window, session->page, message);
    g_free(message);
    g_free(path);
    return TRUE;
}

static gboolean note_request_window_close(GtkWindow *window)
{
    GtkNotebook *groups[4];
    GString *message = g_string_new("Notas sin guardar:\n");
    gboolean pending = FALSE, active = FALSE;
    window_groups(window, groups);
    for (guint group = 0; group < G_N_ELEMENTS(groups); group++) {
        if (groups[group] == NULL) continue;
        for (int index = 0; index < gtk_notebook_get_n_pages(groups[group]); index++) {
            GtkWidget *page = gtk_notebook_get_nth_page(groups[group], index);
            ImageSession *session = g_object_get_data(G_OBJECT(page), "nieves-session");
            if (session == NULL) continue;
            if (session->note != NULL && note_needs_confirmation(session->note)) {
                char *path = note_target(session->note);
                g_string_append_printf(message, "\n%s", path != NULL ? path : "Destino no configurado");
                g_free(path);
                pending = TRUE;
            } else if (session->note == NULL && session_has_active_process(session)) active = TRUE;
        }
    }
    if (pending) {
        if (active) g_string_append(message, "\n\nLos procesos de las terminales pueden terminar.");
        note_show_confirmation(window, NULL, message->str);
    }
    g_string_free(message, TRUE);
    return pending;
}

static gboolean valid_web_url(const char *text)
{
    GUri *uri;
    if (strlen(text) > 8192 || !g_utf8_validate(text, -1, NULL)) return FALSE;
    for (const char *character = text; *character; character++)
        if (g_ascii_iscntrl(*character)) return FALSE;
    uri = g_uri_parse(text, G_URI_FLAGS_NONE, NULL);
    gboolean valid = uri != NULL && g_uri_get_scheme(uri) != NULL &&
        (g_ascii_strcasecmp(g_uri_get_scheme(uri), "http") == 0 ||
         g_ascii_strcasecmp(g_uri_get_scheme(uri), "https") == 0) &&
        g_uri_get_host(uri) != NULL && g_uri_get_host(uri)[0] != '\0';
    if (uri != NULL) g_uri_unref(uri);
    return valid;
}

static void web_link_accept(GtkButton *button, gpointer user_data)
{
    GtkWindow *dialog = GTK_WINDOW(user_data);
    GtkWindow *window = gtk_window_get_transient_for(dialog);
    const char *url = g_object_get_data(G_OBJECT(dialog), "nieves-url");
    GError *error = NULL;
    (void)button;
    if (!g_app_info_launch_default_for_uri(url, NULL, &error)) {
        link_error(window, error != NULL ? error->message : "No se pudo abrir el enlace.");
        g_clear_error(&error);
    }
    gtk_window_destroy(dialog);
}

static void confirm_web_link(GtkWindow *window, const char *url)
{
    char *message = g_strdup_printf("¿Abrir este enlace?\n%s", url);
    GtkWidget *dialog = link_dialog(window, "Abrir enlace", message, "Abrir", G_CALLBACK(web_link_accept));
    g_free(message);
    g_object_set_data_full(G_OBJECT(dialog), "nieves-url", g_strdup(url), g_free);
    gtk_window_present(GTK_WINDOW(dialog));
}

static char *resolve_link_directory(ImageSession *session, const char *match)
{
    char *text = g_strdup(match), *base = NULL, *path, *directory = NULL;
    char *suffix;
    if (g_str_has_prefix(text, "~/")) base = g_strdup(g_get_home_dir());
    else if (!g_path_is_absolute(text)) {
        if (session->child_pid > 0) {
            char *cwd_path = g_strdup_printf("/proc/%ld/cwd", (long)session->child_pid);
            base = g_file_read_link(cwd_path, NULL);
            g_free(cwd_path);
        }
        if (base == NULL || !g_path_is_absolute(base)) goto done;
    }
    path = g_canonicalize_filename(g_str_has_prefix(text, "~/") ? text + 2 : text, base);
    if (!g_file_test(path, G_FILE_TEST_EXISTS)) {
        suffix = strrchr(text, ':');
        if (suffix != NULL && suffix[1] != '\0' && strspn(suffix + 1, "0123456789") == strlen(suffix + 1)) {
            *suffix = '\0';
            suffix = strrchr(text, ':');
            if (suffix != NULL && suffix[1] != '\0' && strspn(suffix + 1, "0123456789") == strlen(suffix + 1))
                *suffix = '\0';
            g_free(path);
            path = g_canonicalize_filename(g_str_has_prefix(text, "~/") ? text + 2 : text, base);
        }
    }
    if (g_file_test(path, G_FILE_TEST_EXISTS)) {
        directory = g_file_test(path, G_FILE_TEST_IS_DIR) ? g_strdup(path) : g_path_get_dirname(path);
        if (!g_file_test(directory, G_FILE_TEST_IS_DIR) || access(directory, X_OK) != 0)
            g_clear_pointer(&directory, g_free);
    }
    g_free(path);
done:
    g_free(base);
    g_free(text);
    return directory;
}

static void open_link_directory(ImageSession *session, const char *match)
{
    char *directory = resolve_link_directory(session, match);
    GAppInfo *manager;
    gboolean opened = FALSE;
    if (directory == NULL) {
        link_error(session->window, "La ruta no existe o no es accesible desde esta sesión.");
        return;
    }
    manager = g_app_info_get_default_for_type("inode/directory", FALSE);
    if (manager != NULL) {
        GFile *file = g_file_new_for_path(directory);
        GList *files = g_list_append(NULL, file);
        opened = g_app_info_launch(manager, files, NULL, NULL);
        g_list_free(files);
        g_object_unref(file);
        g_object_unref(manager);
    }
    if (!opened) add_terminal_tab_in_group(session->window, session->notebook, directory);
    g_free(directory);
}

static char *web_match_url(const char *match, gboolean bare_ip)
{
    char *text = g_strdup(match);
    char *url;
    g_strchomp(text);
    while (*text && strchr(".,;:!?)}", text[strlen(text) - 1]) != NULL) text[strlen(text) - 1] = '\0';
    if (*text && text[strlen(text) - 1] == ']' && strchr(text, '[') == NULL) text[strlen(text) - 1] = '\0';
    url = bare_ip ? g_strconcat("http://", text, NULL) : g_strdup(text);
    g_free(text);
    return url;
}

static void on_terminal_link_click(GtkGestureClick *gesture, int count, double x, double y, gpointer user_data)
{
    ImageSession *session = user_data;
    GdkModifierType modifiers = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(gesture));
    char *match;
    int tag = -1;
    (void)count;
    if (!(modifiers & GDK_CONTROL_MASK)) return;
    if (session->fm_mouse_owner) {
        if (fm_mouse_foreground(session, session->fm_mouse_owner)) return;
        session->fm_mouse_owner = 0;
    }
    match = vte_terminal_check_hyperlink_at(session->terminal, x, y);
    if (match != NULL) {
        gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
        if (valid_web_url(match)) confirm_web_link(session->window, match);
        else link_error(session->window, "Solo se pueden abrir enlaces HTTP o HTTPS.");
        g_free(match);
        return;
    }
    match = vte_terminal_check_match_at(session->terminal, x, y, &tag);
    if (match == NULL) return;
    gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
    if (tag == GPOINTER_TO_INT(g_object_get_data(G_OBJECT(session->terminal), "nieves-url-tag")) - 1 ||
        tag == GPOINTER_TO_INT(g_object_get_data(G_OBJECT(session->terminal), "nieves-ip-tag")) - 1) {
        gboolean bare_ip = tag == GPOINTER_TO_INT(g_object_get_data(G_OBJECT(session->terminal), "nieves-ip-tag")) - 1;
        char *url = web_match_url(match, bare_ip);
        if (valid_web_url(url)) confirm_web_link(session->window, url);
        else link_error(session->window, "El enlace no es una URL HTTP o HTTPS válida.");
        g_free(url);
    } else open_link_directory(session, match);
    g_free(match);
}

static void setup_terminal_links(ImageSession *session)
{
    static const char *patterns[] = {
        "https?://[^\\s<>\"'`]+",
        "(?<![[:alnum:]_@./:-])(?:(?:25[0-5]|2[0-4][0-9]|1[0-9]{2}|[1-9]?[0-9])\\.){3}"
        "(?:25[0-5]|2[0-4][0-9]|1[0-9]{2}|[1-9]?[0-9])(?::[0-9]{1,5})?(?:/[^\\s<>\"'`]*)?"
        "(?![[:alnum:]_:-]|\\.[0-9])",
        "(?<![[:alnum:]_@])(?:~?/|\\.{1,2}/|[[:alnum:]_.-]+/)[[:alnum:]_./~+@%-]*(?::[0-9]+(?::[0-9]+)?)?|(?<![[:alnum:]_@/])[[:alnum:]_-]+\\.[[:alnum:]_-]+(?::[0-9]+(?::[0-9]+)?)?"
    };
    GtkGesture *click = gtk_gesture_click_new();
    for (guint index = 0; index < G_N_ELEMENTS(patterns); index++) {
        GError *error = NULL;
        VteRegex *regex = vte_regex_new_for_match(patterns[index], -1, PCRE2_UTF | PCRE2_UCP | PCRE2_MULTILINE, &error);
        if (regex != NULL) {
            int tag = vte_terminal_match_add_regex(session->terminal, regex, 0);
            vte_terminal_match_set_cursor_name(session->terminal, tag, "pointer");
            if (index == 0) g_object_set_data(G_OBJECT(session->terminal), "nieves-url-tag", GINT_TO_POINTER(tag + 1));
            if (index == 1) g_object_set_data(G_OBJECT(session->terminal), "nieves-ip-tag", GINT_TO_POINTER(tag + 1));
            vte_regex_unref(regex);
        } else {
            g_warning("No se pudo preparar la detección de enlaces: %s", error->message);
            g_clear_error(&error);
        }
    }
    vte_terminal_set_allow_hyperlink(session->terminal, TRUE);
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), GDK_BUTTON_PRIMARY);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click), GTK_PHASE_CAPTURE);
    g_signal_connect(click, "pressed", G_CALLBACK(on_terminal_link_click), session);
    gtk_widget_add_controller(GTK_WIDGET(session->terminal), GTK_EVENT_CONTROLLER(click));
}

static gboolean session_has_active_process(ImageSession *session)
{
    char *path, *children = NULL;
    gboolean active;
    if (session->child_pid <= 0) return FALSE;
    if (session->hiding_processes != NULL &&
        g_hash_table_contains(session->hiding_processes, GINT_TO_POINTER(session->child_pid))) return TRUE;
    path = g_strdup_printf("/proc/%ld/task/%ld/children", (long)session->child_pid, (long)session->child_pid);
    if (!g_file_get_contents(path, &children, NULL, NULL)) {
        g_free(path);
        return TRUE;
    }
    active = children[strspn(children, " \t\r\n")] != '\0';
    g_free(children);
    g_free(path);
    return active;
}

static void request_close_tab(ImageSession *session)
{
    GtkWidget *dialog = g_object_get_data(G_OBJECT(session->page), "nieves-confirm-close");
    if (session->note != NULL && note_request_close(session)) return;
    if (dialog == NULL && !session_has_active_process(session)) {
        GtkWindow *window = session->window;
        close_tab_page(window, session->page);
        finish_tab_removal(window);
        return;
    }
    if (dialog == NULL) {
        dialog = create_confirmation(session->window, "Cerrar pestaña",
                                     "¿Cerrar esta pestaña? Sus procesos pueden terminar.", session->page);
        g_object_set_data(G_OBJECT(session->page), "nieves-confirm-close", dialog);
    }
    gtk_window_present(GTK_WINDOW(dialog));
}

static void tab_close_clicked(GtkButton *button, gpointer user_data)
{
    (void)button;
    request_close_tab(user_data);
}

static void set_active_group(GtkWindow *window, GtkNotebook *notebook)
{
    GtkNotebook *groups[4];
    window_groups(window, groups);
    g_object_set_data(G_OBJECT(window), "nieves-active-notebook", notebook);
    for (guint group = 0; group < G_N_ELEMENTS(groups); group++) {
        if (groups[group] == NULL) continue;
        if (groups[1] != NULL && groups[group] == notebook)
            gtk_widget_add_css_class(GTK_WIDGET(groups[group]), "nieves-active-group");
        else gtk_widget_remove_css_class(GTK_WIDGET(groups[group]), "nieves-active-group");
        for (int index = 0; index < gtk_notebook_get_n_pages(groups[group]); index++) {
            GtkWidget *page = gtk_notebook_get_nth_page(groups[group], index);
            ImageSession *session = g_object_get_data(G_OBJECT(page), "nieves-session");
            GtkWidget *label = gtk_notebook_get_tab_label(groups[group], page);
            if (session != NULL && session->indicator != NULL) refresh_tab_indicator(session);
            if (label == NULL) continue;
            if (groups[1] != NULL && groups[group] != notebook && index == gtk_notebook_get_current_page(groups[group]))
                gtk_widget_add_css_class(label, "dim-label");
            else gtk_widget_remove_css_class(label, "dim-label");
        }
    }
}

static void on_window_active_changed(GObject *object, GParamSpec *property, gpointer user_data)
{
    GtkWindow *window = GTK_WINDOW(object);
    GtkNotebook *groups[4];
    (void)property;
    (void)user_data;
    window_groups(window, groups);
    for (guint group = 0; group < G_N_ELEMENTS(groups); group++) {
        if (groups[group] == NULL) continue;
        for (int index = 0; index < gtk_notebook_get_n_pages(groups[group]); index++) {
            GtkWidget *page = gtk_notebook_get_nth_page(groups[group], index);
            ImageSession *session = g_object_get_data(G_OBJECT(page), "nieves-session");
            if (session != NULL && session->indicator != NULL) refresh_tab_indicator(session);
        }
    }
}

static void on_terminal_focus_enter(GtkEventControllerFocus *controller, gpointer user_data)
{
    ImageSession *session = user_data;
    (void)controller;
    if (session->notebook != NULL) set_active_group(session->window, session->notebook);
}

static void install_group_focus(ImageSession *session)
{
    GtkEventController *focus = gtk_event_controller_focus_new();
    g_signal_connect(focus, "enter", G_CALLBACK(on_terminal_focus_enter), session);
    gtk_widget_add_controller(session_focus_widget(session), focus);
}

static ImageSession *split_drop_session(GtkDropTarget *target, GtkWindow *window)
{
    const GValue *value = gtk_drop_target_get_value(target);
    GtkNotebookPage *notebook_page;
    GtkWidget *page;
    ImageSession *source;
    if (value == NULL || !G_VALUE_HOLDS(value, GTK_TYPE_NOTEBOOK_PAGE)) return NULL;
    notebook_page = g_value_get_object(value);
    page = notebook_page != NULL ? gtk_notebook_page_get_child(notebook_page) : NULL;
    source = page != NULL ? g_object_get_data(G_OBJECT(page), "nieves-session") : NULL;
    if (source == NULL || source->notebook == NULL || active_notebook(window) == NULL ||
        g_strcmp0(gtk_notebook_get_group_name(source->notebook),
                  gtk_notebook_get_group_name(active_notebook(window))) != 0)
        return NULL;
    return source;
}

typedef enum { DROP_CENTER, DROP_LEFT, DROP_RIGHT, DROP_UP, DROP_DOWN } SplitDropZone;

static SplitDropZone split_drop_zone(double x, double y, int width, int height)
{
    if (x < width * 0.25) return DROP_LEFT;
    if (x >= width * 0.75) return DROP_RIGHT;
    if (y < height * 0.25) return DROP_UP;
    if (y >= height * 0.75) return DROP_DOWN;
    return DROP_CENTER;
}

static gboolean split_drop_allowed(GtkWindow *window, GtkNotebook *target, ImageSession *source, SplitDropZone zone)
{
    GtkNotebook *groups[4];
    GtkWidget *parent;
    GtkOrientation orientation;
    if (target == NULL || layout_slots(window, target) == 0) return FALSE;
    if (zone == DROP_CENTER) return source == NULL || source->notebook != target;
    if (source != NULL && source->notebook == target && gtk_notebook_get_n_pages(target) < 2) return FALSE;
    if (window_groups(window, groups) >= 4) return FALSE;
    parent = gtk_widget_get_parent(GTK_WIDGET(target));
    orientation = zone == DROP_LEFT || zone == DROP_RIGHT ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL;
    return !GTK_IS_PANED(parent) || gtk_orientable_get_orientation(GTK_ORIENTABLE(parent)) != orientation;
}

static void set_split_indicator(GtkWidget *indicator, gboolean visible, gboolean active)
{
    GtkWidget *fill = gtk_revealer_get_child(GTK_REVEALER(indicator));
    if (active && visible) gtk_widget_add_css_class(fill, "active");
    else gtk_widget_remove_css_class(fill, "active");
    gtk_revealer_set_reveal_child(GTK_REVEALER(indicator), visible);
}

static GdkDragAction split_drop_motion(GtkDropTarget *target, double x, double y, gpointer user_data)
{
    ImageSession *session = user_data;
    GtkWindow *window = session->window;
    GtkWidget *overlay = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target));
    ImageSession *source = split_drop_session(target, window);
    gboolean pending = gtk_drop_target_get_value(target) == NULL;
    gboolean valid;
    SplitDropZone zone;
    if (overlay == NULL) return 0;
    int width = gtk_widget_get_width(overlay), height = gtk_widget_get_height(overlay);
    if (width <= 0 || height <= 0 || x < 0 || y < 0 || x >= width || y >= height) return 0;
    zone = split_drop_zone(x, y, width, height);
    valid = (pending || source != NULL) && split_drop_allowed(window, session->notebook, source, zone);
    for (int index = DROP_CENTER; index <= DROP_DOWN; index++) {
        char key[32];
        GtkWidget *indicator;
        gboolean allowed = (pending || source != NULL) && split_drop_allowed(window, session->notebook, source, index);
        g_snprintf(key, sizeof(key), "nieves-split-zone-%d", index);
        indicator = g_object_get_data(G_OBJECT(overlay), key);
        if (indicator == NULL) continue;
        gtk_widget_set_halign(indicator, index == DROP_LEFT ? GTK_ALIGN_START : index == DROP_RIGHT ? GTK_ALIGN_END : GTK_ALIGN_CENTER);
        gtk_widget_set_valign(indicator, index == DROP_UP ? GTK_ALIGN_START : index == DROP_DOWN ? GTK_ALIGN_END :
                              index == DROP_CENTER ? GTK_ALIGN_CENTER : GTK_ALIGN_FILL);
        gtk_widget_set_size_request(indicator, index == DROP_LEFT || index == DROP_RIGHT ? MAX(width / 4, 1) : MAX(width / 2, 1),
                                    index == DROP_UP || index == DROP_DOWN ? MAX(height / 4, 1) :
                                    index == DROP_CENTER ? MAX(height / 2, 1) : -1);
        set_split_indicator(indicator, allowed, index == (int)zone);
    }
    return valid ? GDK_ACTION_MOVE : 0;
}

static void split_drop_leave(GtkDropTarget *target, gpointer user_data)
{
    ImageSession *destination = user_data;
    GtkWindow *window = destination->window;
    GtkNotebook *groups[4];
    (void)target;
    window_groups(window, groups);
    for (guint group = 0; group < G_N_ELEMENTS(groups); group++) {
        if (groups[group] == NULL) continue;
        for (int index = 0; index < gtk_notebook_get_n_pages(groups[group]); index++) {
            GtkWidget *page = gtk_notebook_get_nth_page(groups[group], index);
            ImageSession *session = g_object_get_data(G_OBJECT(page), "nieves-session");
            GtkWidget *overlay = session != NULL && session->layer != NULL ? gtk_widget_get_parent(GTK_WIDGET(session->layer)) : NULL;
            if (overlay != NULL) for (int zone = DROP_CENTER; zone <= DROP_DOWN; zone++) {
                char key[32];
                GtkWidget *indicator;
                g_snprintf(key, sizeof(key), "nieves-split-zone-%d", zone);
                indicator = g_object_get_data(G_OBJECT(overlay), key);
                if (indicator != NULL) set_split_indicator(indicator, FALSE, FALSE);
            }
        }
    }
}

static void clear_finished_drop(GtkWidget *widget, GdkDrop *drop)
{
    GListModel *controllers = gtk_widget_observe_controllers(widget);
    for (guint index = 0; index < g_list_model_get_n_items(controllers); index++) {
        GtkEventController *controller = g_list_model_get_item(controllers, index);
        if (GTK_IS_DROP_TARGET(controller) && gtk_drop_target_get_current_drop(GTK_DROP_TARGET(controller)) == drop)
            gtk_drop_target_reject(GTK_DROP_TARGET(controller));
        g_object_unref(controller);
    }
    g_object_unref(controllers);
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child != NULL; child = gtk_widget_get_next_sibling(child))
        clear_finished_drop(child, drop);
}

static gboolean apply_split_drop(GtkWindow *window, GtkNotebook *target, ImageSession *session, SplitDropZone zone)
{
    if (!split_drop_allowed(window, target, session, zone)) return FALSE;
    if (zone != DROP_CENTER) {
        GtkOrientation orientation = zone == DROP_LEFT || zone == DROP_RIGHT ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL;
        target = split_group(window, target, orientation, zone == DROP_LEFT || zone == DROP_UP, TRUE, session);
    }
    if (target == NULL) return FALSE;
    if (move_session_into(session, target, TRUE)) return TRUE;
    reconcile_tab_groups(window);
    return FALSE;
}

static gboolean finish_split_drag(gpointer data)
{
    GtkWidget *page = data;
    ImageSession *session = g_object_get_data(G_OBJECT(page), "nieves-session");
    GdkDrop *drop = g_object_get_data(G_OBJECT(page), "nieves-finished-drop");
    GtkNotebook *target = g_object_get_data(G_OBJECT(page), "nieves-drop-target");
    GtkWindow *destination = g_object_get_data(G_OBJECT(page), "nieves-drop-window");
    SplitDropZone zone = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(page), "nieves-drop-zone"));
    if (session != NULL && drop != NULL && destination != NULL && gtk_widget_get_root(page) == GTK_ROOT(session->window)) {
        clear_finished_drop(GTK_WIDGET(session->window), drop);
        if (destination != session->window) clear_finished_drop(GTK_WIDGET(destination), drop);
        apply_split_drop(destination, target, session, zone);
    }
    g_object_set_data(G_OBJECT(page), "nieves-finished-drop", NULL);
    g_object_set_data(G_OBJECT(page), "nieves-drop-target", NULL);
    g_object_set_data(G_OBJECT(page), "nieves-drop-window", NULL);
    return G_SOURCE_REMOVE;
}

static void on_split_drag_finished(GdkDrag *drag, GtkWidget *page)
{
    (void)drag;
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, finish_split_drag, g_object_ref(page), g_object_unref);
}

static gboolean split_drop_received(GtkDropTarget *target, const GValue *value, double x, double y, gpointer user_data)
{
    ImageSession *session = user_data;
    GtkWindow *window = session->window;
    GtkWidget *overlay = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target));
    ImageSession *source = split_drop_session(target, window);
    GdkDrop *drop = gtk_drop_target_get_current_drop(target);
    GdkDrag *drag = drop != NULL ? gdk_drop_get_drag(drop) : NULL;
    SplitDropZone zone;
    (void)value;
    split_drop_leave(target, user_data);
    if (source == NULL || drag == NULL || overlay == NULL || x < 0 || y < 0 ||
        x >= gtk_widget_get_width(overlay) || y >= gtk_widget_get_height(overlay)) return FALSE;
    zone = split_drop_zone(x, y, gtk_widget_get_width(overlay), gtk_widget_get_height(overlay));
    if (!split_drop_allowed(window, session->notebook, source, zone)) return FALSE;
    g_object_set_data_full(G_OBJECT(source->page), "nieves-finished-drop", g_object_ref(drop), g_object_unref);
    g_object_set_data_full(G_OBJECT(source->page), "nieves-drop-target", g_object_ref(session->notebook), g_object_unref);
    g_object_set_data_full(G_OBJECT(source->page), "nieves-drop-window", g_object_ref(window), g_object_unref);
    g_object_set_data(G_OBJECT(source->page), "nieves-drop-zone", GINT_TO_POINTER(zone));
    g_signal_connect_object(drag, "dnd-finished", G_CALLBACK(on_split_drag_finished), source->page, G_CONNECT_AFTER);
    return TRUE;
}

static void setup_split_indicator(GtkWidget *overlay)
{
    for (int zone = DROP_CENTER; zone <= DROP_DOWN; zone++) {
        char key[32];
        GtkWidget *indicator = gtk_revealer_new();
        GtkWidget *fill = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_widget_add_css_class(fill, "nieves-split-indicator");
        gtk_revealer_set_transition_type(GTK_REVEALER(indicator), GTK_REVEALER_TRANSITION_TYPE_CROSSFADE);
        gtk_revealer_set_transition_duration(GTK_REVEALER(indicator), 140);
        gtk_revealer_set_child(GTK_REVEALER(indicator), fill);
        gtk_widget_set_can_target(indicator, FALSE);
        gtk_widget_set_can_target(fill, FALSE);
        gtk_overlay_add_overlay(GTK_OVERLAY(overlay), indicator);
        g_snprintf(key, sizeof(key), "nieves-split-zone-%d", zone);
        g_object_set_data(G_OBJECT(overlay), key, indicator);
    }
}

static void setup_split_drop(GtkWidget *overlay, ImageSession *session)
{
    GtkDropTarget *target = gtk_drop_target_new(GTK_TYPE_NOTEBOOK_PAGE, GDK_ACTION_MOVE);
    gtk_drop_target_set_preload(target, TRUE);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(target), GTK_PHASE_CAPTURE);
    g_signal_connect(target, "enter", G_CALLBACK(split_drop_motion), session);
    g_signal_connect(target, "motion", G_CALLBACK(split_drop_motion), session);
    g_signal_connect(target, "leave", G_CALLBACK(split_drop_leave), session);
    g_signal_connect(target, "drop", G_CALLBACK(split_drop_received), session);
    gtk_widget_add_controller(overlay, GTK_EVENT_CONTROLLER(target));
    g_object_set_data(G_OBJECT(overlay), "nieves-split-drop", target);
}

static void set_group_split_drop(GtkNotebook *notebook, gboolean enabled)
{
    for (int index = 0; index < gtk_notebook_get_n_pages(notebook); index++) {
        GtkWidget *page = gtk_notebook_get_nth_page(notebook, index);
        ImageSession *session = g_object_get_data(G_OBJECT(page), "nieves-session");
        GtkWidget *overlay = session != NULL && session->layer != NULL ? gtk_widget_get_parent(GTK_WIDGET(session->layer)) : NULL;
        GtkEventController *target = overlay != NULL ? g_object_get_data(G_OBJECT(overlay), "nieves-split-drop") : NULL;
        if (overlay == NULL) continue;
        if (!enabled && target != NULL) {
            g_object_set_data(G_OBJECT(overlay), "nieves-split-drop", NULL);
            gtk_widget_remove_controller(overlay, target);
        } else if (enabled && target == NULL) setup_split_drop(overlay, session);
    }
}

static void tab_menu_closed(GtkPopover *popover, gpointer user_data)
{
    (void)user_data;
    gtk_widget_unparent(GTK_WIDGET(popover));
}

static void tab_move_clicked(GtkButton *button, gpointer user_data)
{
    ImageSession *session = user_data;
    GtkWidget *popover = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
    if (popover != NULL) gtk_popover_popdown(GTK_POPOVER(popover));
    move_session_to_other_group(session);
}

static gboolean window_supports_above_display(GdkDisplay *display)
{
#if defined(GDK_WINDOWING_X11)
    return display != NULL && GDK_IS_X11_DISPLAY(display);
#else
    (void)display;
    return FALSE;
#endif
}

static gboolean window_supports_above(GtkWindow *window)
{
    return window_supports_above_display(gtk_widget_get_display(GTK_WIDGET(window)));
}

static gboolean window_set_above(GtkWindow *window, gboolean above)
{
#if defined(GDK_WINDOWING_X11)
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(window));
    if (window_supports_above(window) && !gtk_widget_get_mapped(GTK_WIDGET(window))) {
        g_object_set_data(G_OBJECT(window), "nieves-pending-above", GINT_TO_POINTER(above ? 1 : 2));
        return TRUE;
    }
    if (surface != NULL && GDK_IS_X11_SURFACE(surface)) {
        Display *display = gdk_x11_display_get_xdisplay(gdk_surface_get_display(surface));
        Window xid = gdk_x11_surface_get_xid(surface);
        XWindowAttributes attributes;
        XEvent event = {0};
        if (!XGetWindowAttributes(display, xid, &attributes)) return FALSE;
        event.xclient.type = ClientMessage;
        event.xclient.window = xid;
        event.xclient.message_type = XInternAtom(display, "_NET_WM_STATE", False);
        event.xclient.format = 32;
        event.xclient.data.l[0] = above ? 1 : 0;
        event.xclient.data.l[1] = XInternAtom(display, "_NET_WM_STATE_ABOVE", False);
        event.xclient.data.l[3] = 1;
        if (!XSendEvent(display, RootWindowOfScreen(attributes.screen), False,
                        SubstructureRedirectMask | SubstructureNotifyMask, &event)) return FALSE;
        XFlush(display);
        return TRUE;
    }
#else
    (void)window;
    (void)above;
#endif
    return FALSE;
}

static void on_window_above_changed(GObject *surface, GParamSpec *property, gpointer user_data)
{
    GtkWindow *window = GTK_WINDOW(user_data);
    gboolean above = FALSE;
    const char *base_title = g_object_get_data(G_OBJECT(window), "nieves-base-title");
    char *title;
    (void)property;
    if (!window_supports_above(window)) return;
#if defined(GDK_WINDOWING_X11)
    if (GDK_IS_X11_SURFACE(surface) && !gdk_surface_is_destroyed(GDK_SURFACE(surface))) {
        GdkDisplay *gdk_display = gdk_surface_get_display(GDK_SURFACE(surface));
        Display *display = gdk_x11_display_get_xdisplay(gdk_display);
        Atom actual_type, state = XInternAtom(display, "_NET_WM_STATE", False);
        Atom above_atom = XInternAtom(display, "_NET_WM_STATE_ABOVE", False);
        unsigned long count, remaining;
        unsigned char *values = NULL;
        int format;
        gdk_x11_display_error_trap_push(gdk_display);
        if (XGetWindowProperty(display, gdk_x11_surface_get_xid(GDK_SURFACE(surface)), state,
                               0, 1024, False, XA_ATOM, &actual_type, &format, &count, &remaining,
                               &values) == Success && actual_type == XA_ATOM && format == 32) {
            for (unsigned long index = 0; index < count; index++)
                if (((Atom *)values)[index] == above_atom) above = TRUE;
        }
        if (values != NULL) XFree(values);
        gdk_x11_display_error_trap_pop_ignored(gdk_display);
    }
#else
    (void)surface;
#endif
    if (base_title != NULL && above == (g_object_get_data(G_OBJECT(window), "nieves-window-above") != NULL)) return;
    if (base_title == NULL) {
        base_title = gtk_window_get_title(window);
        g_object_set_data_full(G_OBJECT(window), "nieves-base-title",
                               g_strdup(base_title != NULL ? base_title : "Nieves Terminal"), g_free);
        base_title = g_object_get_data(G_OBJECT(window), "nieves-base-title");
    }
    title = above ? g_strconcat(base_title, " · encima", NULL) : g_strdup(base_title);
    gtk_window_set_title(window, title);
    g_free(title);
    g_object_set_data(G_OBJECT(window), "nieves-window-above", GINT_TO_POINTER(above));
}

static void window_above_toggled(GtkCheckButton *button, gpointer user_data)
{
    GtkWindow *window = user_data;
    if (g_object_get_data(G_OBJECT(button), "nieves-syncing") == NULL)
        window_set_above(window, gtk_check_button_get_active(button));
}

static void window_menu_opened(GtkWidget *popover, gpointer user_data)
{
    GtkCheckButton *button = user_data;
    GtkWindow *window = g_object_get_data(G_OBJECT(button), "nieves-window");
    (void)popover;
    g_object_set_data(G_OBJECT(button), "nieves-syncing", GINT_TO_POINTER(1));
    gtk_check_button_set_active(button, g_object_get_data(G_OBJECT(window), "nieves-window-above") != NULL);
    g_object_set_data(G_OBJECT(button), "nieves-syncing", NULL);
}

static void tab_move_new_window_clicked(GtkButton *button, gpointer user_data)
{
    ImageSession *session = user_data;
    GtkWindow *window = session->window;
    GtkApplication *application = gtk_window_get_application(window);
    GtkWidget *popover = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
    GtkNotebook *target;
    gboolean floating = g_object_get_data(G_OBJECT(button), "nieves-floating") != NULL;
    if (popover != NULL) gtk_popover_popdown(GTK_POPOVER(popover));
    if (application == NULL || (!floating && window_tab_count(window) <= 1)) return;
    target = create_application_window(application, NULL, window, TRUE);
    if (target != NULL) {
        GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(target));
        if (!move_session_into(session, target, FALSE)) {
            if (GTK_IS_WINDOW(root)) gtk_window_close(GTK_WINDOW(root));
        } else if (floating && GTK_IS_WINDOW(root)) {
            gtk_window_set_default_size(GTK_WINDOW(root), 640, 420);
            window_set_above(GTK_WINDOW(root), TRUE);
        }
    }
}

static void tab_move_window_clicked(GtkButton *button, gpointer user_data)
{
    ImageSession *session = user_data;
    GtkWindow *window = g_object_get_data(G_OBJECT(button), "nieves-move-window");
    GtkWidget *popover = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
    if (window == NULL) return;
    g_object_ref(window);
    if (popover != NULL) gtk_popover_popdown(GTK_POPOVER(popover));
    if (gtk_widget_get_visible(GTK_WIDGET(window)) &&
        g_object_get_data(G_OBJECT(window), "nieves-closing-window") == NULL) {
        GtkNotebook *target = active_notebook(window);
        if (target != NULL && move_session_into(session, target, FALSE)) gtk_window_present(window);
    }
    g_object_unref(window);
}

static void tab_layout_clicked(GtkButton *button, gpointer user_data)
{
    ImageSession *session = user_data;
    int design = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "nieves-layout"));
    GtkWidget *popover = gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_POPOVER);
    if (popover != NULL) gtk_popover_popdown(GTK_POPOVER(popover));
    layout_apply(session->window, design);
}

static void on_tab_menu_pressed(GtkGestureClick *gesture, int count, double x, double y, gpointer user_data)
{
    ImageSession *session = user_data;
    GtkWidget *label = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
    GtkWidget *popover = gtk_popover_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *design_menu = gtk_menu_button_new();
    GtkWidget *design_popover = gtk_popover_new();
    GtkWidget *design_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *new_window = gtk_button_new_with_label("Mover a ventana nueva");
    GtkWidget *window_menu = gtk_menu_button_new();
    GtkWidget *window_popover = gtk_popover_new();
    GtkWidget *window_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkApplication *application = gtk_window_get_application(session->window);
    guint window_count = 0;
    GtkNotebook *groups[4];
    guint group_count = window_groups(session->window, groups);
    GtkWidget *button = gtk_button_new_with_label(group_count > 2 ? "Mover al siguiente grupo" :
        session->notebook == window_notebook(session->window, TRUE) ? "Mover a la izquierda" : "Mover a la derecha");
    const char *names[] = {"Un grupo", "Dos columnas", "Dos filas", "Tres: izquierda dividida", "Tres: derecha dividida",
                           "Tres: arriba dividido", "Tres: abajo dividido", "Cuatro grupos"};
    GdkRectangle rectangle = {(int)x, (int)y, 1, 1};
    (void)count;
    gtk_widget_set_sensitive(button, window_notebook(session->window, TRUE) != NULL ||
                                    gtk_notebook_get_n_pages(session->notebook) > 1);
    gtk_box_append(GTK_BOX(box), button);
    gtk_widget_set_sensitive(new_window, application != NULL && window_tab_count(session->window) > 1);
    g_signal_connect(new_window, "clicked", G_CALLBACK(tab_move_new_window_clicked), session);
    gtk_box_append(GTK_BOX(box), new_window);
    if (window_supports_above(session->window)) {
        GtkWidget *floating = gtk_button_new_with_label("Abrir en ventana flotante");
        GtkWidget *above = gtk_check_button_new_with_label("Siempre encima");
        gtk_widget_set_sensitive(floating, application != NULL);
        g_object_set_data(G_OBJECT(floating), "nieves-floating", GINT_TO_POINTER(1));
        g_signal_connect(floating, "clicked", G_CALLBACK(tab_move_new_window_clicked), session);
        gtk_box_append(GTK_BOX(box), floating);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(above),
                                    g_object_get_data(G_OBJECT(session->window), "nieves-window-above") != NULL);
        g_signal_connect(above, "toggled", G_CALLBACK(window_above_toggled), session->window);
        gtk_box_append(GTK_BOX(box), above);
    }
    if (application != NULL) for (GList *item = gtk_application_get_windows(application); item != NULL; item = item->next) {
        GtkWindow *window = GTK_WINDOW(item->data);
        GtkWidget *choice;
        char *title;
        if (window == session->window || active_notebook(window) == NULL ||
            g_object_get_data(G_OBJECT(window), "nieves-closing-window") != NULL) continue;
        title = g_strdup_printf("%s (%u)", gtk_window_get_title(window) != NULL ? gtk_window_get_title(window) : "Nieves Terminal", ++window_count);
        choice = gtk_button_new_with_label(title);
        g_free(title);
        gtk_widget_add_css_class(choice, "flat");
        g_object_set_data_full(G_OBJECT(choice), "nieves-move-window", g_object_ref(window), g_object_unref);
        g_signal_connect(choice, "clicked", G_CALLBACK(tab_move_window_clicked), session);
        gtk_box_append(GTK_BOX(window_box), choice);
    }
    gtk_menu_button_set_label(GTK_MENU_BUTTON(window_menu), "Mover a");
    gtk_popover_set_child(GTK_POPOVER(window_popover), window_box);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(window_menu), window_popover);
    gtk_widget_set_sensitive(window_menu, window_count > 0);
    gtk_box_append(GTK_BOX(box), window_menu);
    gtk_menu_button_set_label(GTK_MENU_BUTTON(design_menu), "Diseño");
    for (int index = 0; index < 8; index++) {
        GtkWidget *choice = gtk_button_new_with_label(names[index]);
        gtk_widget_add_css_class(choice, "flat");
        g_object_set_data(G_OBJECT(choice), "nieves-layout", GINT_TO_POINTER(index));
        g_signal_connect(choice, "clicked", G_CALLBACK(tab_layout_clicked), session);
        gtk_box_append(GTK_BOX(design_box), choice);
    }
    gtk_popover_set_child(GTK_POPOVER(design_popover), design_box);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(design_menu), design_popover);
    gtk_box_append(GTK_BOX(box), design_menu);
    gtk_popover_set_child(GTK_POPOVER(popover), box);
    gtk_widget_set_parent(popover, label);
    gtk_popover_set_pointing_to(GTK_POPOVER(popover), &rectangle);
    g_signal_connect(popover, "closed", G_CALLBACK(tab_menu_closed), NULL);
    g_signal_connect(button, "clicked", G_CALLBACK(tab_move_clicked), session);
    gtk_popover_popup(GTK_POPOVER(popover));
    gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
}

static GtkWidget *create_tab_label(ImageSession *session)
{
    GtkWidget *label = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    GtkWidget *close = search_button("window-close-symbolic", "Cerrar pestaña");
    GtkGesture *menu = gtk_gesture_click_new();
    gtk_widget_add_css_class(close, "flat");
    gtk_widget_set_valign(close, GTK_ALIGN_CENTER);
    gtk_widget_set_focus_on_click(close, FALSE);
    {
        GtkWidget *indicator = gtk_label_new("");
        GtkWidget *title = gtk_label_new("Terminal");
        gtk_widget_set_size_request(indicator, 18, -1);
        gtk_box_append(GTK_BOX(label), indicator);
        if (session->note != NULL || session->rest_owner != NULL) {
            const char *icon_name = session->rest_owner != NULL || session->note->is_rest ?
                "network-transmit-symbolic" : "text-editor-symbolic";
            GtkWidget *icon = gtk_image_new_from_icon_name(icon_name);
            gtk_box_append(GTK_BOX(label), icon);
            g_object_set_data(G_OBJECT(session->page), "nieves-tab-icon", icon);
        }
        gtk_box_append(GTK_BOX(label), title);
        session->indicator = indicator;
        g_object_set_data(G_OBJECT(session->page), "nieves-tab-title", title);
    }
    gtk_box_append(GTK_BOX(label), close);
    g_signal_connect(close, "clicked", G_CALLBACK(tab_close_clicked), session);
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(menu), GDK_BUTTON_SECONDARY);
    g_signal_connect(menu, "pressed", G_CALLBACK(on_tab_menu_pressed), session);
    gtk_widget_add_controller(label, GTK_EVENT_CONTROLLER(menu));
    return label;
}

static gboolean reconcile_groups_idle(gpointer data)
{
    GtkWindow *window = data;
    if (g_object_get_data(G_OBJECT(window), "nieves-closing-window") == NULL &&
        gtk_widget_get_visible(GTK_WIDGET(window))) {
        if (window_tab_count(window) == 0) gtk_window_close(window);
        else reconcile_tab_groups(window);
    }
    return G_SOURCE_REMOVE;
}

static void on_notebook_switch_page(GtkNotebook *notebook, GtkWidget *page, guint page_number, gpointer user_data)
{
    GtkWindow *window = user_data;
    (void)page;
    (void)page_number;
    if (layout_slots(window, notebook) != 0)
        set_active_group(window, notebook);
}

static void on_notebook_pages_changed(GtkNotebook *notebook, GtkWidget *page, guint page_number, gpointer user_data)
{
    ImageSession *session = g_object_get_data(G_OBJECT(page), "nieves-session");
    GtkWindow *window = user_data;
    if (session != NULL && gtk_notebook_page_num(notebook, page) >= 0) {
        if (session->window != window) {
            PreferencesState *preferences = g_object_get_data(G_OBJECT(window), "preferences-state");
            session->window = window;
            session->wallpaper = g_object_get_data(G_OBJECT(window), "nieves-window-wallpaper");
            if (session->terminal != NULL) {
                g_object_set_data(G_OBJECT(session->terminal), "preferences-state", preferences);
                g_object_set_data(G_OBJECT(session->terminal), "nieves-wallpaper-active",
                                  session->wallpaper != NULL && gtk_picture_get_paintable(session->wallpaper) != NULL ? GINT_TO_POINTER(1) : NULL);
                if (preferences != NULL) app_apply_terminal_theme(session->terminal, &preferences->theme);
            }
            if (preferences != NULL) rest_apply_window_theme(window, &preferences->theme);
        }
        session->notebook = notebook;
        gtk_notebook_set_tab_reorderable(notebook, page, TRUE);
        gtk_notebook_set_tab_detachable(notebook, page, TRUE);
    } else if (gtk_notebook_get_n_pages(notebook) == 0 &&
               g_object_get_data(G_OBJECT(window), "nieves-closing-window") == NULL) {
        g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, reconcile_groups_idle, g_object_ref(window), g_object_unref);
    }
    (void)page_number;
    gtk_notebook_set_show_tabs(notebook, gtk_notebook_get_n_pages(notebook) > 0);
    layout_update_minimum(window);
}

static GtkNotebook *on_notebook_create_window(GtkNotebook *notebook, GtkWidget *page, gpointer user_data)
{
    GtkWindow *window = user_data;
    GtkApplication *application = gtk_window_get_application(window);
    GtkNotebook *created;
    if (application == NULL || gtk_notebook_page_num(notebook, page) < 0 || window_tab_count(window) <= 1)
        return NULL;
    created = create_application_window(application, NULL, window, TRUE);
#if defined(GDK_WINDOWING_X11)
    if (created != NULL) {
        GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(created));
        GdkSurface *surface = GTK_IS_NATIVE(root) ? gtk_native_get_surface(GTK_NATIVE(root)) : NULL;
        if (surface != NULL && GDK_IS_X11_SURFACE(surface)) {
            Display *display = gdk_x11_display_get_xdisplay(gdk_surface_get_display(surface));
            Window root_window = DefaultRootWindow(display), returned_root, child;
            int root_x, root_y, local_x, local_y;
            unsigned int mask;
            if (XQueryPointer(display, root_window, &returned_root, &child, &root_x, &root_y,
                              &local_x, &local_y, &mask)) {
                XMoveWindow(display, gdk_x11_surface_get_xid(surface), root_x, root_y);
                XFlush(display);
            }
        }
    }
#endif
    return created;
}

static GtkNotebook *create_tab_group(GtkWindow *window)
{
    GtkNotebook *notebook = GTK_NOTEBOOK(gtk_notebook_new());
    GtkWidget *actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    GtkWidget *new_tab = search_button("list-add-symbolic", "Nueva pestaña");
    GtkWidget *new_window = search_button("window-new-symbolic", "Nueva ventana");
    char *group = g_strdup_printf("nieves-%ld", (long)getpid());
    gtk_notebook_set_group_name(notebook, group);
    g_free(group);
    gtk_notebook_set_scrollable(notebook, TRUE);
    gtk_notebook_set_show_tabs(notebook, FALSE);
    gtk_widget_set_valign(actions, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_start(actions, 4);
    gtk_widget_set_margin_end(actions, 4);
    gtk_widget_add_css_class(new_tab, "flat");
    gtk_widget_add_css_class(new_window, "flat");
    gtk_widget_set_focus_on_click(new_tab, FALSE);
    gtk_widget_set_focus_on_click(new_window, FALSE);
    gtk_box_append(GTK_BOX(actions), new_tab);
    gtk_box_append(GTK_BOX(actions), new_window);
    if (window_supports_above(window)) {
        GtkWidget *menu = gtk_menu_button_new();
        GtkWidget *popover = gtk_popover_new();
        GtkWidget *above = gtk_check_button_new_with_label("Siempre encima");
        gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(menu), "open-menu-symbolic");
        gtk_widget_set_tooltip_text(menu, "Opciones de ventana");
        gtk_widget_add_css_class(menu, "flat");
        gtk_widget_set_margin_start(above, 12);
        gtk_widget_set_margin_end(above, 12);
        gtk_widget_set_margin_top(above, 8);
        gtk_widget_set_margin_bottom(above, 8);
        g_object_set_data(G_OBJECT(above), "nieves-window", window);
        g_signal_connect(above, "toggled", G_CALLBACK(window_above_toggled), window);
        g_signal_connect(popover, "show", G_CALLBACK(window_menu_opened), above);
        gtk_popover_set_child(GTK_POPOVER(popover), above);
        gtk_menu_button_set_popover(GTK_MENU_BUTTON(menu), popover);
        gtk_box_append(GTK_BOX(actions), menu);
    }
    gtk_notebook_set_action_widget(notebook, actions, GTK_PACK_END);
    g_signal_connect(new_tab, "clicked", G_CALLBACK(new_tab_clicked), window);
    g_signal_connect(new_window, "clicked", G_CALLBACK(new_window_clicked), window);
    g_signal_connect(notebook, "page-added", G_CALLBACK(on_notebook_pages_changed), window);
    g_signal_connect(notebook, "page-removed", G_CALLBACK(on_notebook_pages_changed), window);
    g_signal_connect(notebook, "create-window", G_CALLBACK(on_notebook_create_window), window);
    g_signal_connect_after(notebook, "switch-page", G_CALLBACK(on_notebook_switch_page), window);
    return notebook;
}

static gboolean split_ratio_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
    GtkPaned *paned = GTK_PANED(widget);
    SplitRatio *ratio = data;
    int extent = gtk_orientable_get_orientation(GTK_ORIENTABLE(paned)) == GTK_ORIENTATION_HORIZONTAL ?
                 gtk_widget_get_width(widget) : gtk_widget_get_height(widget);
    int position = gtk_paned_get_position(paned);
    (void)clock;
    if (extent <= 1) return G_SOURCE_CONTINUE;
    if (ratio->extent == 0) {
        gtk_paned_set_position(paned, MAX((int)(extent * ratio->ratio), 1));
    } else if (extent != ratio->extent) {
        gtk_paned_set_position(paned, MAX((int)(extent * ratio->ratio), 1));
    } else if (position != ratio->position) {
        int minimum, maximum;
        g_object_get(paned, "min-position", &minimum, "max-position", &maximum, NULL);
        if (position != CLAMP((int)(extent * ratio->ratio), minimum, maximum))
            ratio->ratio = CLAMP((double)position / extent, 0.0, 1.0);
    }
    ratio->extent = extent;
    ratio->position = gtk_paned_get_position(paned);
    return G_SOURCE_CONTINUE;
}

static void split_divider_pressed(GtkGestureClick *gesture, int count, double x, double y, gpointer data)
{
    GtkPaned *paned = data;
    GtkWidget *widget = GTK_WIDGET(paned);
    gboolean horizontal = gtk_orientable_get_orientation(GTK_ORIENTABLE(paned)) == GTK_ORIENTATION_HORIZONTAL;
    int extent = horizontal ? gtk_widget_get_width(widget) : gtk_widget_get_height(widget);
    double coordinate = horizontal ? x : y;
    SplitRatio *ratio = g_object_get_data(G_OBJECT(paned), "nieves-split-ratio");
    if (count != 2 || extent <= 1 || fabs(coordinate - gtk_paned_get_position(paned)) > 8) return;
    ratio->ratio = 0.5;
    gtk_paned_set_position(paned, extent / 2);
    ratio->position = gtk_paned_get_position(paned);
    gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
}

static void setup_split_ratio(GtkPaned *paned, double initial)
{
    SplitRatio *ratio = g_new0(SplitRatio, 1);
    GtkGesture *gesture = gtk_gesture_click_new();
    ratio->ratio = initial;
    g_object_set_data_full(G_OBJECT(paned), "nieves-split-ratio", ratio, g_free);
    gtk_widget_add_tick_callback(GTK_WIDGET(paned), split_ratio_tick, ratio, NULL);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(gesture), GTK_PHASE_CAPTURE);
    g_signal_connect(gesture, "pressed", G_CALLBACK(split_divider_pressed), paned);
    gtk_widget_add_controller(GTK_WIDGET(paned), GTK_EVENT_CONTROLLER(gesture));
}

static GtkNotebook *split_group(GtkWindow *window, GtkNotebook *source, GtkOrientation orientation, gboolean before, gboolean allow_single, ImageSession *incoming)
{
    GtkNotebook *groups[4], *created;
    GtkWidget *paned, *parent;
    int size;
    if (source == NULL || layout_slots(window, source) == 0 || window_groups(window, groups) >= 4 ||
        gtk_notebook_get_n_pages(source) < (allow_single ? 1 : 2)) return NULL;
    parent = gtk_widget_get_parent(GTK_WIDGET(source));
    if (GTK_IS_PANED(parent) && gtk_orientable_get_orientation(GTK_ORIENTABLE(parent)) == orientation) return NULL;
    size = orientation == GTK_ORIENTATION_HORIZONTAL ? gtk_widget_get_width(GTK_WIDGET(source)) : gtk_widget_get_height(GTK_WIDGET(source));
    {
        int minimum_width, minimum_height, incoming_width, incoming_height;
        int width = gtk_widget_get_width(GTK_WIDGET(source)), height = gtk_widget_get_height(GTK_WIDGET(source));
        layout_update_minimum(window);
        gtk_widget_get_size_request(GTK_WIDGET(source), &minimum_width, &minimum_height);
        incoming_width = minimum_width;
        incoming_height = minimum_height;
        if (incoming != NULL && incoming->notebook != NULL && incoming->notebook != source)
            gtk_widget_get_size_request(GTK_WIDGET(incoming->notebook), &incoming_width, &incoming_height);
        if (width > 1 && height > 1 &&
            (orientation == GTK_ORIENTATION_HORIZONTAL ?
             width < minimum_width + incoming_width + 6 || height < MAX(minimum_height, incoming_height) :
             height < minimum_height + incoming_height + 6 || width < MAX(minimum_width, incoming_width))) {
            link_error(window, "No hay espacio suficiente para dividir este grupo con los tamaños mínimos configurados.");
            return NULL;
        }
    }
    created = create_tab_group(window);
    paned = gtk_paned_new(orientation);
    GtkWidget *focused = gtk_window_get_focus(window);
    if (focused != NULL) g_object_ref(focused);
    gtk_window_set_focus(window, NULL);
    g_object_ref(source);
    layout_replace_node(window, GTK_WIDGET(source), paned);
    gtk_paned_set_start_child(GTK_PANED(paned), GTK_WIDGET(before ? created : source));
    gtk_paned_set_end_child(GTK_PANED(paned), GTK_WIDGET(before ? source : created));
    gtk_paned_set_shrink_start_child(GTK_PANED(paned), FALSE);
    gtk_paned_set_shrink_end_child(GTK_PANED(paned), FALSE);
    {
        const double *ratio = g_object_get_data(G_OBJECT(window), "nieves-split-ratio");
        double initial = orientation == GTK_ORIENTATION_HORIZONTAL && parent != NULL && !GTK_IS_PANED(parent) && ratio != NULL ? *ratio : 0.5;
        setup_split_ratio(GTK_PANED(paned), initial);
        gtk_paned_set_position(GTK_PANED(paned), MAX((int)(size * initial), 1));
    }
    gtk_notebook_set_show_tabs(source, TRUE);
    gtk_notebook_set_show_tabs(created, TRUE);
    layout_update_minimum(window);
    if (focused != NULL) {
        if (gtk_widget_get_root(focused) == GTK_ROOT(window)) gtk_widget_grab_focus(focused);
        g_object_unref(focused);
    }
    g_object_unref(source);
    return created;
}

static GtkNotebook *create_split_group_internal(GtkWindow *window, gboolean allow_single)
{
    if (window_notebook(window, TRUE) != NULL) return NULL;
    return split_group(window, window_notebook(window, FALSE), GTK_ORIENTATION_HORIZONTAL, FALSE, allow_single, NULL);
}

static GtkNotebook *create_split_group(GtkWindow *window)
{
    return create_split_group_internal(window, FALSE);
}

typedef struct {
    GtkWidget *page;
    GtkWidget *label;
    guint slots;
    int target;
} LayoutPage;

static void layout_page_free(gpointer data)
{
    LayoutPage *entry = data;
    g_object_unref(entry->page);
    g_object_unref(entry->label);
    g_free(entry);
}

static GtkWidget *layout_make_paned(GtkOrientation orientation, GtkWidget *first, GtkWidget *second)
{
    GtkWidget *paned = gtk_paned_new(orientation);
    gtk_paned_set_shrink_start_child(GTK_PANED(paned), FALSE);
    gtk_paned_set_shrink_end_child(GTK_PANED(paned), FALSE);
    gtk_paned_set_start_child(GTK_PANED(paned), first);
    gtk_paned_set_end_child(GTK_PANED(paned), second);
    setup_split_ratio(GTK_PANED(paned), 0.5);
    return paned;
}

static int layout_distance(guint first, guint second)
{
    int best = 4;
    for (int a = 0; a < 4; a++) for (int b = 0; b < 4; b++) {
        int distance;
        if ((first & (1u << a)) == 0 || (second & (1u << b)) == 0) continue;
        distance = abs(a % 2 - b % 2) + abs(a / 2 - b / 2);
        best = MIN(best, distance);
    }
    return best;
}

static gboolean layout_apply(GtkWindow *window, int design)
{
    static const guint masks[8][4] = {
        {15, 0, 0, 0}, {5, 10, 0, 0}, {3, 12, 0, 0}, {1, 10, 4, 0},
        {5, 2, 8, 0}, {1, 2, 12, 0}, {3, 4, 8, 0}, {1, 2, 4, 8}
    };
    static const int counts[8] = {1, 2, 2, 3, 3, 3, 3, 4};
    GtkNotebook *old_groups[4], *new_groups[4] = {NULL};
    GtkWidget *content, *tree, *selected = NULL;
    ImageSession *active;
    GPtrArray *pages;
    int sizes[4] = {0}, max_width = 0, max_height = 0;
    guint old_count;
    if (design < 0 || design >= 8) return FALSE;
    old_count = window_groups(window, old_groups);
    if (window_tab_count(window) < (guint)counts[design]) {
        link_error(window, "No hay suficientes pestañas para este diseño.");
        return FALSE;
    }
    layout_update_minimum(window);
    content = window_content(window);
    for (guint index = 0; index < old_count; index++) {
        int width, height;
        gtk_widget_get_size_request(GTK_WIDGET(old_groups[index]), &width, &height);
        max_width = MAX(max_width, width);
        max_height = MAX(max_height, height);
    }
    if (gtk_widget_get_width(content) > 1 && gtk_widget_get_height(content) > 1 &&
        ((design != 0 && design != 2 && gtk_widget_get_width(content) < 2 * max_width + 6) ||
         (design != 0 && design != 1 && gtk_widget_get_height(content) < 2 * max_height + 6))) {
        link_error(window, "No hay espacio suficiente para este diseño con los tamaños mínimos configurados.");
        return FALSE;
    }
    active = active_session(window);
    if (active != NULL) selected = active->page;
    pages = g_ptr_array_new_with_free_func(layout_page_free);
    for (guint group = 0; group < old_count; group++) {
        guint slots = layout_slots(window, old_groups[group]);
        for (int index = 0; index < gtk_notebook_get_n_pages(old_groups[group]); index++) {
            LayoutPage *entry = g_new0(LayoutPage, 1);
            int best = 5;
            entry->page = g_object_ref(gtk_notebook_get_nth_page(old_groups[group], index));
            entry->label = g_object_ref(gtk_notebook_get_tab_label(old_groups[group], entry->page));
            entry->slots = slots;
            for (int target = 0; target < counts[design]; target++) {
                int distance = layout_distance(slots, masks[design][target]);
                if (distance < best) { best = distance; entry->target = target; }
            }
            sizes[entry->target]++;
            g_ptr_array_add(pages, entry);
        }
    }
    for (int target = 0; target < counts[design]; target++) {
        LayoutPage *best_entry = NULL;
        int best = 5;
        if (sizes[target] != 0) continue;
        for (guint index = 0; index < pages->len; index++) {
            LayoutPage *entry = g_ptr_array_index(pages, index);
            int distance = layout_distance(entry->slots, masks[design][target]);
            if (sizes[entry->target] > 1 && distance < best) { best = distance; best_entry = entry; }
        }
        if (best_entry == NULL) { g_ptr_array_unref(pages); return FALSE; }
        sizes[best_entry->target]--;
        best_entry->target = target;
        sizes[target]++;
    }
    gtk_window_set_focus(window, NULL);
    g_object_set_data(G_OBJECT(window), "nieves-active-notebook", NULL);
    for (guint group = 0; group < old_count; group++)
        while (gtk_notebook_get_n_pages(old_groups[group]) > 0) gtk_notebook_remove_page(old_groups[group], 0);
    window_set_content(window, NULL);
    for (int index = 0; index < counts[design]; index++) new_groups[index] = create_tab_group(window);
    switch (design) {
    case 0: tree = GTK_WIDGET(new_groups[0]); break;
    case 1: tree = layout_make_paned(GTK_ORIENTATION_HORIZONTAL, GTK_WIDGET(new_groups[0]), GTK_WIDGET(new_groups[1])); break;
    case 2: tree = layout_make_paned(GTK_ORIENTATION_VERTICAL, GTK_WIDGET(new_groups[0]), GTK_WIDGET(new_groups[1])); break;
    case 3: tree = layout_make_paned(GTK_ORIENTATION_HORIZONTAL, layout_make_paned(GTK_ORIENTATION_VERTICAL, GTK_WIDGET(new_groups[0]), GTK_WIDGET(new_groups[2])), GTK_WIDGET(new_groups[1])); break;
    case 4: tree = layout_make_paned(GTK_ORIENTATION_HORIZONTAL, GTK_WIDGET(new_groups[0]), layout_make_paned(GTK_ORIENTATION_VERTICAL, GTK_WIDGET(new_groups[1]), GTK_WIDGET(new_groups[2]))); break;
    case 5: tree = layout_make_paned(GTK_ORIENTATION_VERTICAL, layout_make_paned(GTK_ORIENTATION_HORIZONTAL, GTK_WIDGET(new_groups[0]), GTK_WIDGET(new_groups[1])), GTK_WIDGET(new_groups[2])); break;
    case 6: tree = layout_make_paned(GTK_ORIENTATION_VERTICAL, GTK_WIDGET(new_groups[0]), layout_make_paned(GTK_ORIENTATION_HORIZONTAL, GTK_WIDGET(new_groups[1]), GTK_WIDGET(new_groups[2]))); break;
    default: tree = layout_make_paned(GTK_ORIENTATION_HORIZONTAL, layout_make_paned(GTK_ORIENTATION_VERTICAL, GTK_WIDGET(new_groups[0]), GTK_WIDGET(new_groups[2])), layout_make_paned(GTK_ORIENTATION_VERTICAL, GTK_WIDGET(new_groups[1]), GTK_WIDGET(new_groups[3]))); break;
    }
    window_set_content(window, tree);
    for (guint index = 0; index < pages->len; index++) {
        LayoutPage *entry = g_ptr_array_index(pages, index);
        int position = gtk_notebook_append_page(new_groups[entry->target], entry->page, entry->label);
        if (entry->page == selected) gtk_notebook_set_current_page(new_groups[entry->target], position);
    }
    if (selected != NULL) {
        ImageSession *session = g_object_get_data(G_OBJECT(selected), "nieves-session");
        if (session != NULL) {
            set_active_group(window, session->notebook);
            if (session_focus_widget(session) != NULL) gtk_widget_grab_focus(session_focus_widget(session));
        }
    }
    for (int index = 0; index < counts[design]; index++)
        gtk_notebook_set_show_tabs(new_groups[index], gtk_notebook_get_n_pages(new_groups[index]) > 0);
    layout_update_minimum(window);
    g_ptr_array_unref(pages);
    return TRUE;
}

static char *note_cache_directory(void)
{
    const char *cache = g_getenv("XDG_CACHE_HOME");
    char *base, *directory;
    base = cache != NULL && g_path_is_absolute(cache) ? g_strdup(cache) :
        g_build_filename(g_get_home_dir(), ".cache", NULL);
    directory = g_build_filename(base, "nieves-terminal", "fnote", NULL);
    g_free(base);
    return directory;
}

static gboolean note_prepare_draft(Note *note, GError **error)
{
    char *directory, *id, *name;
    if (note->lock_fd >= 0) return TRUE;
    directory = note_cache_directory();
    if (g_mkdir_with_parents(directory, 0700) != 0) {
        g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s", g_strerror(errno));
        g_free(directory);
        return FALSE;
    }
    id = g_uuid_string_random();
    name = g_strconcat(id, note->is_rest ? ".rest.md" : ".md", NULL);
    note->draft = g_build_filename(directory, name, NULL);
    note->lock_path = g_strconcat(note->draft, ".lock", NULL);
    note->lock_fd = g_open(note->lock_path, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (note->lock_fd < 0 || flock(note->lock_fd, LOCK_EX | LOCK_NB) != 0) {
        g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s", g_strerror(errno));
        if (note->lock_fd >= 0) close(note->lock_fd);
        note->lock_fd = -1;
        g_clear_pointer(&note->draft, g_free);
        g_clear_pointer(&note->lock_path, g_free);
    }
    g_free(name);
    g_free(id);
    g_free(directory);
    return note->lock_fd >= 0;
}

static gboolean note_autosave(gpointer data)
{
    Note *note = data;
    GError *error = NULL;
    char *text;
    if (note->file_etag || !note->draft_pending) return G_SOURCE_CONTINUE;
    if (!note_prepare_draft(note, &error)) goto failed;
    text = note_text(note);
    if (note->is_rest) {
        const char *target = note->path != NULL ? note->path : note->planned_path;
        char *encoded = g_base64_encode((const guchar *)(target != NULL ? target : ""),
                                        target != NULL ? strlen(target) : 0);
        char *wrapped = g_strdup_printf("REST-DRAFT-1 %d%s\n%s", note->new_file, encoded, text);
        g_free(encoded);
        g_free(text);
        text = wrapped;
    }
    if (note->is_rest) {
        char *contents = g_strdup_printf("<!-- fnote: %s -->\n%s", note->cwd, text);
        gboolean written = g_file_set_contents_full(note->draft, contents, -1,
            G_FILE_SET_CONTENTS_CONSISTENT | G_FILE_SET_CONTENTS_DURABLE, 0600, &error);
        g_free(contents);
        if (!written) {
            g_free(text);
            goto failed;
        }
    } else if (!fnote_write(note->draft, note->cwd, text, &error)) {
        g_free(text);
        goto failed;
    }
    g_free(text);
    note->draft_pending = FALSE;
    gtk_label_set_text(GTK_LABEL(note->status), "");
    return G_SOURCE_CONTINUE;
failed:
    {
        char *message = g_strdup_printf("No se pudo guardar el borrador: %s", error->message);
        gtk_label_set_text(GTK_LABEL(note->status), message);
        g_free(message);
    }
    g_clear_error(&error);
    return G_SOURCE_CONTINUE;
}

static void note_changed(GtkTextBuffer *buffer, gpointer data)
{
    Note *note = data;
    (void)buffer;
    if (note->capture_loading) return;
    note->dirty = TRUE;
    note->draft_pending = TRUE;
    if (note->is_rest) {
        note->request_lines_dirty = TRUE;
        note->rest_links_dirty = TRUE;
    }
    note_title(note);
}

static gboolean note_insert_safe(Note *note, const GtkTextIter *start, const GtkTextIter *end,
                                 const char *text, gsize length)
{
    g_autofree char *selected = gtk_text_buffer_get_text(note->buffer, start, end, FALSE);
    gsize remaining = note->bytes - MIN(note->bytes, strlen(selected));
    GtkTextIter line_end = *end;
    gsize current = gtk_text_iter_get_line_offset(start);
    if (remaining > EDITOR_HARD_MAX_BYTES || length > EDITOR_HARD_MAX_BYTES - remaining ||
        memchr(text, '\0', length) || !g_utf8_validate(text, length, NULL)) return FALSE;
    gtk_text_iter_forward_to_line_end(&line_end);
    for (const char *cursor = text; cursor < text + length; cursor = g_utf8_next_char(cursor)) {
        if (*cursor == '\n') current = 0;
        else if (++current > EDITOR_HARD_MAX_LINE) return FALSE;
    }
    current += gtk_text_iter_get_offset(&line_end) - gtk_text_iter_get_offset(end);
    return current <= EDITOR_HARD_MAX_LINE;
}

static void note_insert_text(GtkTextBuffer *buffer, GtkTextIter *location, char *text, int length, gpointer data)
{
    Note *note = data;
    if (length < 0 || (gsize)length > FNOTE_MAX_NOTE_BYTES - note->bytes ||
        (!note->capture_loading && !note_insert_safe(note, location, location, text, (gsize)length))) {
        g_signal_stop_emission_by_name(buffer, "insert-text");
        gtk_label_set_text(GTK_LABEL(note->status), "Límite de tamaño o longitud de línea alcanzado");
        return;
    }
    note->bytes += (gsize)length;
}

static void note_delete_range(GtkTextBuffer *buffer, GtkTextIter *start, GtkTextIter *end, gpointer data)
{
    Note *note = data;
    char *text = gtk_text_buffer_get_text(buffer, start, end, FALSE);
    note->bytes -= MIN(note->bytes, strlen(text));
    g_free(text);
}

static void note_search_next(GtkSearchEntry *entry, gpointer data)
{
    Note *note = data;
    GtkTextIter start, match_start, match_end;
    const char *text = gtk_editable_get_text(GTK_EDITABLE(entry));
    if (*text == '\0') return;
    gtk_text_buffer_get_iter_at_mark(note->buffer, &start, gtk_text_buffer_get_insert(note->buffer));
    if (!gtk_text_iter_forward_search(&start, text, GTK_TEXT_SEARCH_TEXT_ONLY, &match_start, &match_end, NULL)) {
        gtk_text_buffer_get_start_iter(note->buffer, &start);
        if (!gtk_text_iter_forward_search(&start, text, GTK_TEXT_SEARCH_TEXT_ONLY, &match_start, &match_end, NULL)) {
            gtk_label_set_text(GTK_LABEL(note->status), "Sin coincidencias");
            return;
        }
    }
    gtk_label_set_text(GTK_LABEL(note->status), "");
    gtk_text_buffer_select_range(note->buffer, &match_end, &match_start);
    gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(note->view), &match_start, 0.1, FALSE, 0, 0);
}

static void note_paste_received(GObject *source, GAsyncResult *result, gpointer data)
{
    GtkWidget *page = data;
    ImageSession *session = g_object_get_data(G_OBJECT(page), "nieves-session");
    GError *error = NULL;
    char *text = gdk_clipboard_read_text_finish(GDK_CLIPBOARD(source), result, &error);
    if (session != NULL && !session->closing && session->note != NULL && text != NULL &&
        gtk_text_view_get_editable(GTK_TEXT_VIEW(session->note->view))) {
        Note *note = session->note;
        GtkTextIter start, end;
        if (!gtk_text_buffer_get_selection_bounds(note->buffer, &start, &end)) {
            gtk_text_buffer_get_iter_at_mark(note->buffer, &start, gtk_text_buffer_get_insert(note->buffer));
            end = start;
        }
        if (!note_insert_safe(note, &start, &end, text, strlen(text)))
            gtk_label_set_text(GTK_LABEL(note->status), "Límite de tamaño o longitud de línea alcanzado");
        else {
            gtk_text_buffer_begin_user_action(note->buffer);
            gtk_text_buffer_delete_selection(note->buffer, TRUE, TRUE);
            gtk_text_buffer_insert_at_cursor(note->buffer, text, -1);
            gtk_text_buffer_end_user_action(note->buffer);
        }
    }
    g_clear_error(&error);
    g_free(text);
    g_object_unref(page);
}

typedef struct {
    GtkWidget *page;
    char *name;
    char *method;
    char *url;
    char *curl;
    ReqRequest request;
    char *origin;
    gboolean save_history;
} RestPending;

static char *rest_redact(Note *note, const char *input)
{
    GHashTableIter iter;
    gpointer value;
    char *result = g_strdup(input);
    g_hash_table_iter_init(&iter, note->secrets);
    while (g_hash_table_iter_next(&iter, &value, NULL)) {
        const char *secret = value;
        char **parts, *replacement;
        if (*secret == '\0') continue;
        parts = g_strsplit(result, secret, -1);
        replacement = g_strjoinv("[oculto]", parts);
        g_strfreev(parts);
        g_free(result);
        result = replacement;
    }
    return result;
}

static void rest_add_secret(Note *note, const char *secret)
{
    JsonNode *node;
    JsonGenerator *generator;
    char *encoded, *json;
    gsize length;
    if (secret == NULL || *secret == '\0') return;
    g_hash_table_add(note->secrets, g_strdup(secret));
    encoded = g_uri_escape_string(secret, NULL, FALSE);
    if (encoded != NULL && *encoded != '\0') g_hash_table_add(note->secrets, encoded);
    else g_free(encoded);
    node = json_node_new(JSON_NODE_VALUE);
    json_node_set_string(node, secret);
    generator = json_generator_new();
    json_generator_set_root(generator, node);
    json = json_generator_to_data(generator, &length);
    if (json != NULL && length > 2) g_hash_table_add(note->secrets, g_strndup(json + 1, length - 2));
    g_free(json);
    g_object_unref(generator);
    json_node_free(node);
}

static void rest_collect_secrets(Note *note, GHashTable *dotenv, const char *text)
{
    GHashTableIter iter;
    gpointer value;
    GRegex *regex;
    GMatchInfo *match;
    g_hash_table_iter_init(&iter, dotenv);
    while (g_hash_table_iter_next(&iter, NULL, &value))
        rest_add_secret(note, value);
    regex = g_regex_new("\\{\\{\\s*\\$processEnv\\s+([^}[:space:]]+)\\s*\\}\\}", 0, 0, NULL);
    g_regex_match(regex, text, 0, &match);
    while (g_match_info_matches(match)) {
        char *name = g_match_info_fetch(match, 1);
        const char *secret = g_getenv(name);
        rest_add_secret(note, secret);
        g_free(name);
        g_match_info_next(match, NULL);
    }
    g_match_info_free(match);
    g_regex_unref(regex);
}

static void rest_history_selected(GObject *object, GParamSpec *property, gpointer data)
{
    Note *note = data;
    guint index = gtk_drop_down_get_selected(GTK_DROP_DOWN(object));
    (void)property;
    if (index < note->history->len && note->response_view != NULL) {
        RestRecord *record = g_ptr_array_index(note->history, index);
        char *label = g_strdup_printf("Headers (%u)", record->header_count);
        PreferencesState *preferences = g_object_get_data(G_OBJECT(note->session->window), "preferences-state");
        ReqColor category = record->status < 300 ? REQ_STATUS_2XX : record->status < 400 ? REQ_STATUS_3XX :
                    record->status < 500 ? REQ_STATUS_4XX : REQ_STATUS_5XX;
        const char *fallback = category == REQ_STATUS_2XX ? "#83f28f" : category == REQ_STATUS_3XX ? "#70bdff" :
                       category == REQ_STATUS_4XX ? "#ffc45e" : "#ff8189";
        char *color = rest_color(preferences != NULL ? preferences->theme.req_colors[category] : "", fallback);
        char *markup = g_markup_printf_escaped("<span foreground=\"%s\">%s</span>", color, record->summary);
        gtk_source_buffer_set_language(GTK_SOURCE_BUFFER(gtk_text_view_get_buffer(GTK_TEXT_VIEW(note->response_view))),
            record->is_json ? gtk_source_language_manager_get_language(gtk_source_language_manager_get_default(), "json") : NULL);
        gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(note->response_view)), record->display, -1);
        gtk_label_set_text(GTK_LABEL(note->response_request), record->request_line);
        gtk_label_set_markup(GTK_LABEL(note->response_status), markup);
        gtk_expander_set_label(GTK_EXPANDER(note->headers_expander), label);
        gtk_widget_set_visible(note->headers_expander, TRUE);
        gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(note->headers_view)),
            gtk_check_button_get_active(GTK_CHECK_BUTTON(note->headers_reveal)) ? record->headers_visible : record->headers_hidden, -1);
        gtk_widget_set_sensitive(note->save_binary, record->binary_body != NULL);
        g_free(markup);
        g_free(color);
        g_free(label);
    }
}

static void rest_history_activated(GtkListBox *list, GtkListBoxRow *row, gpointer data)
{
    Note *note = data;
    const char *request = g_object_get_data(G_OBJECT(row), "rest-request");
    guint index = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(row), "rest-session-index"));
    GtkWidget *popover = gtk_widget_get_ancestor(GTK_WIDGET(list), GTK_TYPE_POPOVER);
    if (request != NULL) {
        GtkTextIter end;
        gtk_text_buffer_get_end_iter(note->buffer, &end);
        gtk_text_buffer_begin_user_action(note->buffer);
        if (gtk_text_iter_get_offset(&end) > 0) gtk_text_buffer_insert(note->buffer, &end, "\n###\n", -1);
        gtk_text_buffer_insert(note->buffer, &end, request, -1);
        gtk_text_buffer_end_user_action(note->buffer);
    } else if (index > 0) gtk_drop_down_set_selected(GTK_DROP_DOWN(note->history_selector), index - 1);
    if (popover != NULL) gtk_popover_popdown(GTK_POPOVER(popover));
}

static void rest_rebuild_history(Note *note)
{
    GtkWidget *child;
    PreferencesState *preferences = g_object_get_data(G_OBJECT(note->session->window), "preferences-state");
    if (note->history_list == NULL) return;
    while ((child = gtk_widget_get_first_child(note->history_list)) != NULL)
        gtk_list_box_remove(GTK_LIST_BOX(note->history_list), child);
    if (note->history->len > 0) {
        GtkWidget *header = gtk_label_new("Respuestas de sesión");
        GtkWidget *header_row = gtk_list_box_row_new();
        gtk_label_set_xalign(GTK_LABEL(header), 0);
        gtk_widget_set_margin_start(header, 8);
        gtk_widget_set_margin_top(header, 8);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(header_row), header);
        gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(header_row), FALSE);
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(header_row), FALSE);
        gtk_list_box_append(GTK_LIST_BOX(note->history_list), header_row);
    }
    for (guint index = note->history->len; index > 0; index--) {
        RestRecord *record = g_ptr_array_index(note->history, index - 1);
        GtkWidget *label = gtk_label_new(record->label);
        GtkWidget *row = gtk_list_box_row_new();
        g_object_set_data(G_OBJECT(row), "rest-session-index", GUINT_TO_POINTER(index));
        gtk_label_set_xalign(GTK_LABEL(label), 0);
        gtk_widget_set_margin_top(label, 6);
        gtk_widget_set_margin_bottom(label, 6);
        gtk_widget_set_margin_start(label, 8);
        gtk_widget_set_margin_end(label, 8);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), label);
        gtk_list_box_append(GTK_LIST_BOX(note->history_list), row);
    }
    if (preferences != NULL && preferences->theme.req_history) {
        GError *error = NULL;
        GPtrArray *entries = req_history_load(&error);
        const char *origin = note->path != NULL ? note->path : note->cwd;
        gboolean heading = FALSE;
        if (entries != NULL) {
            for (guint index = 0; index < entries->len; index++) {
                ReqHistoryEntry *entry = g_ptr_array_index(entries, index);
                GString *text;
                GtkWidget *label, *row;
                char *title;
                if (g_strcmp0(entry->origin, origin) != 0) continue;
                if (!heading) {
                    GtkWidget *header = gtk_label_new("Historial de peticiones");
                    GtkWidget *header_row = gtk_list_box_row_new();
                    gtk_label_set_xalign(GTK_LABEL(header), 0);
                    gtk_widget_set_margin_start(header, 8);
                    gtk_widget_set_margin_top(header, 8);
                    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(header_row), header);
                    gtk_list_box_row_set_selectable(GTK_LIST_BOX_ROW(header_row), FALSE);
                    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(header_row), FALSE);
                    gtk_list_box_append(GTK_LIST_BOX(note->history_list), header_row);
                    heading = TRUE;
                }
                text = g_string_new(NULL);
                if (entry->name != NULL) g_string_append_printf(text, "# @name %s\n", entry->name);
                g_string_append_printf(text, "%s %s\n", entry->method, entry->url);
                for (guint header = 0; header < entry->headers->len; header++)
                    g_string_append_printf(text, "%s\n", (char *)g_ptr_array_index(entry->headers, header));
                if (entry->body != NULL) g_string_append_printf(text, "\n%s\n", entry->body);
                title = g_strdup_printf("%s %s · %u · ×%u%s", entry->method, entry->url, entry->status, entry->count,
                                        entry->masked ? " · valores ocultos" : "");
                label = gtk_label_new(title);
                row = gtk_list_box_row_new();
                gtk_label_set_xalign(GTK_LABEL(label), 0);
                gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
                gtk_widget_set_margin_start(label, 8);
                gtk_widget_set_margin_top(label, 6);
                gtk_widget_set_margin_bottom(label, 6);
                gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), label);
                g_object_set_data_full(G_OBJECT(row), "rest-request", g_string_free(text, FALSE), g_free);
                gtk_list_box_append(GTK_LIST_BOX(note->history_list), row);
                g_free(title);
            }
            g_ptr_array_unref(entries);
        }
        g_clear_error(&error);
    }
}

static void rest_reveal_headers(GtkCheckButton *button, gpointer data)
{
    Note *note = data;
    (void)button;
    rest_history_selected(G_OBJECT(note->history_selector), NULL, note);
}

static void rest_copy_body(GtkButton *button, gpointer data)
{
    Note *note = data;
    guint index = gtk_drop_down_get_selected(GTK_DROP_DOWN(note->history_selector));
    (void)button;
    if (index < note->history->len) {
        RestRecord *record = g_ptr_array_index(note->history, index);
        gdk_clipboard_set_text(gtk_widget_get_clipboard(note->response_view), record->body);
    }
}

static void rest_copy_curl(GtkButton *button, gpointer data)
{
    Note *note = data;
    guint index = gtk_drop_down_get_selected(GTK_DROP_DOWN(note->history_selector));
    (void)button;
    if (index < note->history->len) {
        RestRecord *record = g_ptr_array_index(note->history, index);
        gdk_clipboard_set_text(gtk_widget_get_clipboard(note->response_view), record->curl);
    }
}

static void rest_save_binary_finished(GObject *source, GAsyncResult *result, gpointer data)
{
    GBytes *bytes = data;
    GError *error = NULL;
    GFile *file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), result, &error);
    if (file != NULL) {
        gsize length;
        const char *contents = g_bytes_get_data(bytes, &length);
        if (!g_file_replace_contents(file, contents, length, NULL, FALSE,
                                     G_FILE_CREATE_PRIVATE | G_FILE_CREATE_REPLACE_DESTINATION,
                                     NULL, NULL, &error))
            g_warning("No se pudo guardar la respuesta: %s", error->message);
        g_object_unref(file);
    }
    g_clear_error(&error);
    g_bytes_unref(bytes);
}

static void rest_save_binary(GtkButton *button, gpointer data)
{
    Note *note = data;
    guint index = gtk_drop_down_get_selected(GTK_DROP_DOWN(note->history_selector));
    (void)button;
    if (index < note->history->len) {
        RestRecord *record = g_ptr_array_index(note->history, index);
        if (record->binary_body != NULL) {
            GtkFileDialog *dialog = gtk_file_dialog_new();
            gtk_file_dialog_set_title(dialog, "Guardar respuesta");
            gtk_file_dialog_set_initial_name(dialog, "respuesta.bin");
            gtk_file_dialog_save(dialog, note->session->window, NULL, rest_save_binary_finished,
                                 g_bytes_ref(record->binary_body));
            g_object_unref(dialog);
        }
    }
}

static void rest_clear_responses(GtkButton *button, gpointer data)
{
    Note *note = data;
    (void)button;
    g_hash_table_remove_all(note->responses);
    g_ptr_array_set_size(note->history, 0);
    gtk_string_list_splice(note->history_model, 0, g_list_model_get_n_items(G_LIST_MODEL(note->history_model)), NULL);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(note->response_view)), "", -1);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(note->headers_view)), "", -1);
    gtk_expander_set_label(GTK_EXPANDER(note->headers_expander), "Headers (0)");
    gtk_widget_set_sensitive(note->save_binary, FALSE);
    gtk_label_set_text(GTK_LABEL(note->response_status), "");
    gtk_label_set_text(GTK_LABEL(note->response_request), "");
    rest_rebuild_history(note);
}

static char *rest_color(const char *value, const char *fallback)
{
    GdkRGBA color;
    if (!gdk_rgba_parse(&color, value != NULL && *value != '\0' ? value : fallback) &&
        !gdk_rgba_parse(&color, fallback)) gdk_rgba_parse(&color, "#e8e8e8");
    return g_strdup_printf("#%02x%02x%02x", (unsigned)(color.red * 255 + 0.5),
                           (unsigned)(color.green * 255 + 0.5), (unsigned)(color.blue * 255 + 0.5));
}

static void rest_apply_window_theme(GtkWindow *window, const Theme *theme)
{
    GtkNotebook *groups[4];
    static const char *const styles[] = {
        "nieves-rest:method", "nieves-rest:url", "nieves-rest:variable", "nieves-rest:header",
        "nieves-rest:comment", "nieves-rest:separator", "", "", "", "", "",
        "json:keyname", "json:string", "json:decimal", "json:boolean"
    };
    char *directory = g_dir_make_tmp("nieves-rest-theme-XXXXXX", NULL);
    char *path = directory != NULL ? g_build_filename(directory, "rest.xml", NULL) : NULL;
    char *foreground = rest_color(theme->terminal_foreground, "#e8e8e8");
    char *background = rest_color(theme->terminal_background, "#101010");
    GString *xml = g_string_new("<?xml version=\"1.0\" encoding=\"UTF-8\"?><style-scheme id=\"nieves-rest-theme\" name=\"REST\" version=\"1.0\">");
    GtkSourceStyleSchemeManager *manager = gtk_source_style_scheme_manager_new();
    GtkSourceStyleScheme *scheme = NULL;
    g_string_append_printf(xml, "<style name=\"text\" foreground=\"%s\"/>", foreground);
    for (int index = 0; index < REQ_COLOR_COUNT; index++) {
        char *color;
        if (*styles[index] == '\0') continue;
        color = rest_color(theme->req_colors[index], foreground);
        g_string_append_printf(xml, "<style name=\"%s\" foreground=\"%s\"/>", styles[index], color);
        if (index == REQ_JSON_NUMBER)
            g_string_append_printf(xml, "<style name=\"json:float\" foreground=\"%s\"/>", color);
        if (index == REQ_JSON_LITERAL)
            g_string_append_printf(xml, "<style name=\"json:null-value\" foreground=\"%s\"/>", color);
        g_free(color);
    }
    g_string_append(xml, "</style-scheme>");
    if (path != NULL && g_file_set_contents(path, xml->str, -1, NULL)) {
        const char *paths[] = {directory, NULL};
        gtk_source_style_scheme_manager_set_search_path(manager, paths);
        scheme = gtk_source_style_scheme_manager_get_scheme(manager, "nieves-rest-theme");
    }
    window_groups(window, groups);
    for (int group = 0; group < 4; group++) {
        GtkNotebook *notebook = groups[group];
        if (notebook == NULL) continue;
        for (int index = 0; index < gtk_notebook_get_n_pages(notebook); index++) {
            GtkWidget *page = gtk_notebook_get_nth_page(notebook, index);
            ImageSession *session = g_object_get_data(G_OBJECT(page), "nieves-session");
            Note *note = session != NULL ? session->note : NULL;
            if (note != NULL) {
                char *class_name = g_strdup_printf("fnote-%p", (void *)note);
                char *family = g_strescape(theme->font_family, NULL);
                char *send_color = rest_color(theme->req_colors[REQ_SEND], "#83f28f");
                GdkRGBA background_color;
                char alpha[G_ASCII_DTOSTR_BUF_SIZE];
                if (!gdk_rgba_parse(&background_color, background)) gdk_rgba_parse(&background_color, "#101010");
                g_ascii_dtostr(alpha, sizeof(alpha), theme->editor_opacity / 100.0);
                char *css = g_strdup_printf("textview.%s { font-family: \"%s\"; font-size: %dpt; color: %s; background-color: transparent; } "
                                            "textview.%s text { background-color: rgba(%u,%u,%u,%s); } "
                                            "button.%s { font-family: \"%s\"; font-size: %dpt; color: %s; }",
                                            class_name, family, MAX(theme->font_size, 1), foreground, class_name,
                                            (unsigned)(background_color.red * 255), (unsigned)(background_color.green * 255),
                                            (unsigned)(background_color.blue * 255), alpha,
                                            class_name, family, MAX(theme->font_size, 1), send_color);
                gtk_widget_add_css_class(note->view, class_name);
                if (note->response_view != NULL) gtk_widget_add_css_class(note->response_view, class_name);
                note_css_set(note, css);
                if (scheme != NULL && note->is_rest) gtk_source_buffer_set_style_scheme(GTK_SOURCE_BUFFER(note->buffer), scheme);
                gtk_widget_queue_draw(note->view);
                if (scheme != NULL && note->response_view != NULL)
                    gtk_source_buffer_set_style_scheme(GTK_SOURCE_BUFFER(gtk_text_view_get_buffer(GTK_TEXT_VIEW(note->response_view))), scheme);
                if (note->response_view != NULL) {
                    GtkTextBuffer *response_buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(note->response_view));
                    GtkTextTag *error_tag = gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(response_buffer), "rest-error");
                    if (error_tag != NULL) {
                        char *error_color = rest_color(theme->req_colors[REQ_STATUS_5XX], "#ff8189");
                        g_object_set(error_tag, "foreground", error_color, NULL);
                        g_free(error_color);
                    }
                    if (note->response_status != NULL && *gtk_label_get_text(GTK_LABEL(note->response_status)) != '\0')
                        rest_history_selected(G_OBJECT(note->history_selector), NULL, note);
                }
                g_free(css);
                g_free(send_color);
                g_free(family);
                g_free(class_name);
            }
        }
    }
    g_object_unref(manager);
    if (path != NULL) g_remove(path);
    if (directory != NULL) g_rmdir(directory);
    g_free(path);
    g_free(directory);
    g_free(foreground);
    g_free(background);
    g_string_free(xml, TRUE);
    layout_update_minimum(window);
}

static void rest_open_panel(Note *note)
{
    GtkWindow *window = note->session->window;
    GtkNotebook *left = window_notebook(window, FALSE), *right = window_notebook(window, TRUE), *target;
    ImageSession *response;
    GtkWidget *page, *view, *scroll, *title, *toolbar, *copy, *curl, *clear, *headers_box, *history, *popover, *history_box, *history_scroll;
    if (note->response_page != NULL) return;
    if (right == NULL) right = create_split_group_internal(window, TRUE);
    if (right == NULL) return;
    target = note->session->notebook == left ? right : left;
    response = g_new0(ImageSession, 1);
    page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    view = gtk_source_view_new();
    scroll = gtk_scrolled_window_new();
    toolbar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    copy = search_button("edit-copy-symbolic", "Copiar cuerpo");
    curl = search_button("utilities-terminal-symbolic", "Copiar como curl");
    clear = search_button("edit-clear-all-symbolic", "Limpiar respuestas");
    note->save_binary = search_button("document-save-symbolic", "Guardar body");
    gtk_widget_set_sensitive(note->save_binary, FALSE);
    note->history_model = gtk_string_list_new(NULL);
    for (guint index = 0; index < note->history->len; index++) {
        RestRecord *record = g_ptr_array_index(note->history, index);
        gtk_string_list_append(note->history_model, record->label);
    }
    note->history_selector = gtk_drop_down_new(G_LIST_MODEL(note->history_model), NULL);
    history = gtk_menu_button_new();
    gtk_menu_button_set_label(GTK_MENU_BUTTON(history), "Historial");
    popover = gtk_popover_new();
    history_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    note->history_list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(note->history_list), GTK_SELECTION_NONE);
    g_signal_connect(note->history_list, "row-activated", G_CALLBACK(rest_history_activated), note);
    history_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(history_scroll), 320);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(history_scroll), TRUE);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(history_scroll), note->history_list);
    gtk_box_append(GTK_BOX(history_box), history_scroll);
    gtk_widget_set_visible(note->history_selector, FALSE);
    gtk_box_append(GTK_BOX(history_box), note->history_selector);
    gtk_popover_set_child(GTK_POPOVER(popover), history_box);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(history), popover);
    note->response_status = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(note->response_status), 0);
    gtk_label_set_ellipsize(GTK_LABEL(note->response_status), PANGO_ELLIPSIZE_END);
    gtk_widget_set_hexpand(note->response_status, TRUE);
    gtk_box_append(GTK_BOX(toolbar), note->response_status);
    gtk_box_append(GTK_BOX(toolbar), history);
    gtk_box_append(GTK_BOX(toolbar), copy);
    gtk_box_append(GTK_BOX(toolbar), curl);
    gtk_box_append(GTK_BOX(toolbar), note->save_binary);
    gtk_box_append(GTK_BOX(toolbar), clear);
    g_signal_connect(note->history_selector, "notify::selected", G_CALLBACK(rest_history_selected), note);
    g_signal_connect(copy, "clicked", G_CALLBACK(rest_copy_body), note);
    g_signal_connect(curl, "clicked", G_CALLBACK(rest_copy_curl), note);
    g_signal_connect(note->save_binary, "clicked", G_CALLBACK(rest_save_binary), note);
    g_signal_connect(clear, "clicked", G_CALLBACK(rest_clear_responses), note);
    gtk_text_view_set_editable(GTK_TEXT_VIEW(view), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(view), TRUE);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(view), 8);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(view), 8);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view), GTK_WRAP_WORD_CHAR);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), view);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_box_append(GTK_BOX(page), toolbar);
    note->response_request = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(note->response_request), 0);
    gtk_label_set_ellipsize(GTK_LABEL(note->response_request), PANGO_ELLIPSIZE_END);
    gtk_widget_add_css_class(note->response_request, "monospace");
    gtk_widget_set_margin_start(note->response_request, 8);
    gtk_widget_set_margin_end(note->response_request, 8);
    gtk_box_append(GTK_BOX(page), note->response_request);
    note->headers_expander = gtk_expander_new("Headers (0)");
    headers_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    note->headers_reveal = gtk_check_button_new_with_label("Mostrar cabeceras sensibles");
    note->headers_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(note->headers_view), FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(note->headers_view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(note->headers_view), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(note->headers_view), GTK_WRAP_WORD_CHAR);
    gtk_box_append(GTK_BOX(headers_box), note->headers_reveal);
    gtk_box_append(GTK_BOX(headers_box), note->headers_view);
    gtk_expander_set_child(GTK_EXPANDER(note->headers_expander), headers_box);
    gtk_box_append(GTK_BOX(page), note->headers_expander);
    g_signal_connect(note->headers_reveal, "toggled", G_CALLBACK(rest_reveal_headers), note);
    gtk_box_append(GTK_BOX(page), scroll);
    response->window = window;
    response->page = page;
    response->focus_widget = view;
    response->rest_owner = note;
    note->response_page = page;
    note->response_view = view;
    rest_rebuild_history(note);
    {
        PreferencesState *preferences = g_object_get_data(G_OBJECT(window), "preferences-state");
        if (preferences != NULL) rest_apply_window_theme(window, &preferences->theme);
    }
    if (note->history->len > 0) {
        gtk_drop_down_set_selected(GTK_DROP_DOWN(note->history_selector), note->history->len - 1);
        rest_history_selected(G_OBJECT(note->history_selector), NULL, note);
    }
    g_object_set_data_full(G_OBJECT(page), "nieves-session", response, free_image_session);
    install_group_focus(response);
    gtk_notebook_append_page(target, page, create_tab_label(response));
    title = g_object_get_data(G_OBJECT(page), "nieves-tab-title");
    gtk_label_set_text(GTK_LABEL(title), "Respuesta REST");
    note_title(note);
    gtk_notebook_set_current_page(target, gtk_notebook_page_num(target, page));
    gtk_widget_grab_focus(note->view);
}

static void rest_show(Note *note, const char *text)
{
    char *safe;
    rest_open_panel(note);
    if (note->response_view == NULL) return;
    safe = rest_redact(note, text);
    gtk_source_buffer_set_language(GTK_SOURCE_BUFFER(gtk_text_view_get_buffer(GTK_TEXT_VIEW(note->response_view))), NULL);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(note->response_view)), safe, -1);
    g_free(safe);
}

static void rest_show_error(Note *note, const char *message)
{
    PreferencesState *preferences = g_object_get_data(G_OBJECT(note->session->window), "preferences-state");
    const char *configured = preferences != NULL ? preferences->theme.req_colors[REQ_STATUS_5XX] : "";
    char *color = rest_color(configured, "#ff8189");
    char *safe = rest_redact(note, message);
    char *text = g_strdup_printf("⚠ %s", safe);
    GtkTextBuffer *buffer;
    GtkTextTag *tag;
    GtkTextIter start, end;
    rest_open_panel(note);
    if (note->response_view != NULL) {
        gtk_widget_set_visible(note->headers_expander, FALSE);
        gtk_label_set_text(GTK_LABEL(note->response_status), "");
        gtk_label_set_text(GTK_LABEL(note->response_request), "");
        buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(note->response_view));
        gtk_source_buffer_set_language(GTK_SOURCE_BUFFER(buffer), NULL);
        gtk_text_buffer_set_text(buffer, text, -1);
        tag = gtk_text_tag_table_lookup(gtk_text_buffer_get_tag_table(buffer), "rest-error");
        if (tag == NULL) tag = gtk_text_buffer_create_tag(buffer, "rest-error", NULL);
        g_object_set(tag, "foreground", color, NULL);
        gtk_text_buffer_get_bounds(buffer, &start, &end);
        gtk_text_buffer_apply_tag(buffer, tag, &start, &end);
    }
    g_free(text);
    g_free(safe);
    g_free(color);
}

static void rest_batch_next(Note *note);

typedef struct {
    GString *hidden;
    GString *visible;
    guint count;
} RestHeaders;

static void rest_header_append(const char *name, const char *value, gpointer data)
{
    RestHeaders *headers = data;
    gboolean sensitive = g_ascii_strcasecmp(name, "Authorization") == 0 ||
                         g_ascii_strcasecmp(name, "Cookie") == 0 || g_ascii_strcasecmp(name, "Set-Cookie") == 0;
    char *valid = g_utf8_make_valid(value, -1);
    g_string_append_printf(headers->hidden, "%s: %s\n", name, sensitive ? "[oculto]" : valid);
    g_string_append_printf(headers->visible, "%s: %s\n", name, valid);
    headers->count++;
    g_free(valid);
}

static void rest_finished(GObject *source, GAsyncResult *result, gpointer data)
{
    RestPending *pending = data;
    ImageSession *session = g_object_get_data(G_OBJECT(pending->page), "nieves-session");
    GError *error = NULL;
    ReqResponse *response = req_http_send_finish(result, &error);
    (void)source;
    if (response != NULL && pending->save_history) {
        GError *history_error = NULL;
        if (!req_history_record(&pending->request, pending->origin, "editor", FALSE, response->status, response->elapsed_us,
                                g_bytes_get_size(response->body), &history_error)) {
            g_warning("No se pudo guardar el historial REST: %s", history_error->message);
            g_clear_error(&history_error);
        }
    }
    if (session != NULL && !session->closing && session->note != NULL) {
        Note *note = session->note;
        g_clear_object(&note->request_cancel);
        note->sending_line = 0;
        gtk_widget_queue_draw(note->view);
        if (response == NULL) {
            rest_show_error(note, error != NULL ? error->message : "Error al enviar la petición");
        } else {
            gsize length;
            const char *body = g_bytes_get_data(response->body, &length);
            char *display, *body_text;
            gboolean is_json = FALSE;
            if (length == 0) body_text = g_strdup("");
            else if (g_utf8_validate(body, length, NULL) && memchr(body, '\0', length) == NULL) {
                JsonParser *parser = json_parser_new();
                if (json_parser_load_from_data(parser, body, length, NULL)) {
                    JsonGenerator *generator = json_generator_new();
                    is_json = TRUE;
                    json_generator_set_root(generator, json_parser_get_root(parser));
                    json_generator_set_pretty(generator, TRUE);
                    body_text = json_generator_to_data(generator, NULL);
                    g_object_unref(generator);
                } else body_text = g_strndup(body, length);
                g_object_unref(parser);
            } else {
                const char *content_type = soup_message_headers_get_content_type(response->headers, NULL);
                body_text = g_strdup_printf("(binario, %zu bytes, %s)", length,
                                            content_type != NULL ? content_type : "application/octet-stream");
            }
            display = g_strdup_printf("%s %s · %u %s · %.1f ms · %zu bytes%s\n\n%s", pending->method, pending->url,
                                      response->status, response->reason != NULL ? response->reason : "", response->elapsed_us / 1000.0, length,
                                      response->truncated ? " · truncada a 2 MB" : "", body_text);
            rest_show(note, display);
            if (note->headers_expander != NULL) gtk_widget_set_visible(note->headers_expander, TRUE);
            {
                RestRecord *record = g_new0(RestRecord, 1);
                RestHeaders headers = {g_string_new(NULL), g_string_new(NULL), 0};
                GDateTime *now = g_date_time_new_now_local();
                char *time = g_date_time_format(now, "%H:%M:%S");
                soup_message_headers_foreach(response->headers, rest_header_append, &headers);
                record->label = g_strdup_printf("%s · %s · %u · %.1f ms", time, pending->method, response->status, response->elapsed_us / 1000.0);
                g_free(time);
                g_date_time_unref(now);
                record->display = rest_redact(note, body_text);
                record->body = rest_redact(note, body_text);
                record->request_line = g_strdup_printf("%s %s", pending->method, pending->url);
                record->summary = g_strdup_printf("%u %s · %.1f ms · %zu bytes%s", response->status,
                                                   response->reason != NULL ? response->reason : "",
                                                   response->elapsed_us / 1000.0, length,
                                                   response->truncated ? " · truncada a 2 MB" : "");
                record->status = response->status;
                record->is_json = is_json;
                record->headers_hidden = rest_redact(note, headers.hidden->str);
                record->headers_visible = rest_redact(note, headers.visible->str);
                record->header_count = headers.count;
                record->curl = g_strdup(pending->curl);
                record->binary_body = g_bytes_ref(response->body);
                g_string_free(headers.hidden, TRUE);
                g_string_free(headers.visible, TRUE);
                if (note->history->len == 20) {
                    g_ptr_array_remove_index(note->history, 0);
                    if (note->history_model != NULL) gtk_string_list_remove(note->history_model, 0);
                }
                g_ptr_array_add(note->history, record);
                rest_rebuild_history(note);
                if (note->history_model != NULL) {
                    gtk_string_list_append(note->history_model, record->label);
                    gtk_drop_down_set_selected(GTK_DROP_DOWN(note->history_selector), note->history->len - 1);
                    rest_history_selected(G_OBJECT(note->history_selector), NULL, note);
                }
            }
            req_response_remember(note->responses, pending->name, response);
            if (pending->name != NULL && length > 0 && !response->truncated) {
                JsonParser *parser = json_parser_new();
                if (json_parser_load_from_data(parser, body, length, NULL))
                    g_hash_table_replace(note->responses, g_strdup(pending->name), json_node_copy(json_parser_get_root(parser)));
                g_object_unref(parser);
            }
            g_free(display);
            g_free(body_text);
        }
        if (note->batch_document != NULL) {
            if (response == NULL || response->status >= 400) {
                g_clear_pointer(&note->batch_document, req_document_free);
                g_clear_pointer(&note->batch_dotenv, g_hash_table_unref);
            } else rest_batch_next(note);
        }
    }
    g_clear_error(&error);
    req_response_free(response);
    g_free(pending->name);
    g_free(pending->method);
    g_free(pending->url);
    g_free(pending->curl);
    g_free(pending->request.name);
    g_free(pending->request.method);
    g_free(pending->request.url);
    g_clear_pointer(&pending->request.headers, g_ptr_array_unref);
    g_free(pending->request.body);
    g_free(pending->origin);
    g_object_unref(pending->page);
    g_free(pending);
}

static void rest_send_request(Note *note, ReqDocument *document, ReqRequest *request, GHashTable *dotenv)
{
    RestPending *pending = g_new0(RestPending, 1);
    PreferencesState *preferences = g_object_get_data(G_OBJECT(note->session->window), "preferences-state");
    char *resolved = req_resolve(document, request->url, note->responses, dotenv, NULL);
    GUri *uri = resolved != NULL ? g_uri_parse(resolved, G_URI_FLAGS_NONE, NULL) : NULL;
    char *url = uri != NULL ? g_uri_to_string_partial(uri, G_URI_HIDE_USERINFO | G_URI_HIDE_QUERY | G_URI_HIDE_FRAGMENT) : g_strdup("(URL)");
    char *safe_url = rest_redact(note, url);
    char **pieces = g_strsplit(safe_url, "[oculto]", -1);
    GString *curl = g_string_new("curl -X ");
    char *quoted = g_shell_quote(request->method);
    g_string_append_printf(curl, "%s ", quoted);
    g_free(quoted);
    for (guint index = 0; pieces[index] != NULL; index++) {
        if (index > 0) g_string_append(curl, "\"${VARIABLE}\"");
        quoted = g_shell_quote(pieces[index]);
        g_string_append(curl, quoted);
        g_free(quoted);
    }
    if (uri != NULL && g_uri_get_query(uri) != NULL) g_string_append(curl, "\"?${QUERY}\"");
    for (guint index = 0; index < request->headers->len; index++) {
        const char *header = g_ptr_array_index(request->headers, index);
        const char *separator = strchr(header, ':');
        if (separator != NULL) {
            char *name = g_strndup(header, separator - header);
            if (req_http_valid_token(name)) {
                char *prefix = g_strconcat(name, ": ", NULL);
                quoted = g_shell_quote(prefix);
                g_string_append_printf(curl, " -H %s\"${HEADER_VALUE}\"", quoted);
                g_free(quoted);
                g_free(prefix);
            }
            g_free(name);
        }
    }
    if (request->body != NULL) g_string_append(curl, " --data-raw \"${REQUEST_BODY}\"");
    pending->url = safe_url;
    pending->curl = g_string_free(curl, FALSE);
    g_strfreev(pieces);
    g_free(resolved);
    g_free(url);
    if (uri != NULL) g_uri_unref(uri);
    rest_show(note, "Enviando...");
    if (note->headers_expander != NULL) gtk_widget_set_visible(note->headers_expander, FALSE);
    if (note->response_status != NULL) gtk_label_set_text(GTK_LABEL(note->response_status), "");
    if (note->response_request != NULL) gtk_label_set_text(GTK_LABEL(note->response_request), "");
    note->request_cancel = g_cancellable_new();
    note->sending_line = request->line;
    gtk_widget_queue_draw(note->view);
    pending->page = g_object_ref(note->session->page);
    pending->name = g_strdup(request->name);
    pending->method = g_strdup(request->method);
    pending->save_history = preferences != NULL && preferences->theme.req_history;
    pending->origin = g_strdup(note->path != NULL ? note->path : note->cwd);
    pending->request.name = g_strdup(request->name);
    pending->request.method = g_strdup(request->method);
    pending->request.url = g_strdup(request->url);
    pending->request.body = g_strdup(request->body);
    pending->request.headers = g_ptr_array_new_with_free_func(g_free);
    for (guint index = 0; index < request->headers->len; index++)
        g_ptr_array_add(pending->request.headers, g_strdup(g_ptr_array_index(request->headers, index)));
    req_request_send_async(document, request, note->responses, dotenv, note->request_cancel, rest_finished, pending);
}

static void rest_batch_next(Note *note)
{
    if (note->batch_index >= note->batch_document->requests->len) {
        g_clear_pointer(&note->batch_document, req_document_free);
        g_clear_pointer(&note->batch_dotenv, g_hash_table_unref);
        return;
    }
    rest_send_request(note, note->batch_document,
                      g_ptr_array_index(note->batch_document->requests, note->batch_index++), note->batch_dotenv);
}

static void rest_run_all(Note *note, gboolean confirmed);

static void rest_confirm_all(GtkButton *button, gpointer data)
{
    GtkWindow *dialog = data;
    GtkWidget *page = g_object_get_data(G_OBJECT(dialog), "rest-page");
    ImageSession *session = g_object_get_data(G_OBJECT(page), "nieves-session");
    (void)button;
    if (session != NULL && !session->closing && session->note != NULL) rest_run_all(session->note, TRUE);
    gtk_window_close(dialog);
}

static void rest_run_all(Note *note, gboolean confirmed)
{
    char *text, *directory;
    ReqDocument *document;
    GHashTable *dotenv;
    GError *error = NULL;
    if (note->request_cancel != NULL || note->batch_document != NULL) return;
    text = note_text(note);
    document = req_document_parse(text, &error);
    if (document == NULL) goto failed;
    if (!confirmed) {
        for (guint index = 0; index < document->requests->len; index++) {
            ReqRequest *request = g_ptr_array_index(document->requests, index);
            if (g_strcmp0(request->method, "GET") != 0 && g_strcmp0(request->method, "HEAD") != 0) {
                GtkWidget *dialog = link_dialog(note->session->window, "Ejecutar peticiones",
                    "Hay peticiones que pueden modificar datos. ¿Ejecutarlas en orden?", "Ejecutar", G_CALLBACK(rest_confirm_all));
                g_object_set_data_full(G_OBJECT(dialog), "rest-page", g_object_ref(note->session->page), g_object_unref);
                gtk_window_present(GTK_WINDOW(dialog));
                req_document_free(document);
                g_free(text);
                return;
            }
        }
    }
    directory = note->path != NULL ? g_path_get_dirname(note->path) : g_strdup(note->cwd);
    document->directory = g_canonicalize_filename(directory, NULL);
    dotenv = req_dotenv_load(directory, &error);
    g_free(directory);
    if (dotenv == NULL) {
        req_document_free(document);
        goto failed;
    }
    rest_collect_secrets(note, dotenv, text);
    note->batch_document = document;
    note->batch_dotenv = dotenv;
    note->batch_index = 0;
    rest_batch_next(note);
    g_free(text);
    return;
failed:
    rest_show(note, error != NULL ? error->message : "No se pudo preparar el archivo");
    g_clear_error(&error);
    g_free(text);
}

static void rest_send_current(Note *note)
{
    GError *error = NULL;
    char *text = note_text(note), *directory;
    ReqDocument *document = req_document_parse(text, &error);
    GHashTable *dotenv = NULL;
    ReqRequest *request = NULL;
    GtkTextIter cursor;
    guint line;
    if (note->request_cancel != NULL) goto done;
    if (document == NULL) goto failed;
    gtk_text_buffer_get_iter_at_mark(note->buffer, &cursor, gtk_text_buffer_get_insert(note->buffer));
    line = gtk_text_iter_get_line(&cursor) + 1;
    for (guint index = 0; index < document->requests->len; index++) {
        ReqRequest *candidate = g_ptr_array_index(document->requests, index);
        if (candidate->line > line) break;
        request = candidate;
    }
    if (request == NULL) {
        g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "No hay petición en esta línea");
        goto failed;
    }
    directory = note->path != NULL ? g_path_get_dirname(note->path) : g_strdup(note->cwd);
    document->directory = g_canonicalize_filename(directory, NULL);
    dotenv = req_dotenv_load(directory, &error);
    g_free(directory);
    if (dotenv == NULL) goto failed;
    rest_collect_secrets(note, dotenv, text);
    rest_send_request(note, document, request, dotenv);
    goto done;
failed:
    rest_show(note, error != NULL ? error->message : "No se pudo preparar la petición");
done:
    g_clear_error(&error);
    if (dotenv != NULL) g_hash_table_unref(dotenv);
    req_document_free(document);
    g_free(text);
}

static void rest_link_clicked(GtkButton *button, gpointer data)
{
    Note *note = data;
    guint line = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "rest-line"));
    GtkTextIter iter;
    if (line == 0) return;
    gtk_text_buffer_get_iter_at_line(note->buffer, &iter, (int)line - 1);
    gtk_text_buffer_place_cursor(note->buffer, &iter);
    rest_send_current(note);
}

static gboolean rest_links_update(GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
    Note *note = data;
    GtkTextIter start, end;
    (void)widget;
    (void)clock;
    if (note->rest_links_dirty) {
        char *text;
        ReqDocument *document;
        gtk_text_buffer_get_bounds(note->buffer, &start, &end);
        text = gtk_text_buffer_get_text(note->buffer, &start, &end, FALSE);
        document = req_document_parse(text, NULL);
        g_free(text);
        gtk_text_buffer_remove_tag(note->buffer, note->rest_link_spacing, &start, &end);
        for (guint index = 0; index < note->rest_links->len; index++)
            gtk_overlay_remove_overlay(GTK_OVERLAY(note->rest_overlay), g_ptr_array_index(note->rest_links, index));
        g_ptr_array_set_size(note->rest_links, 0);
        if (document != NULL) {
            for (guint index = 0; index < document->requests->len; index++) {
                ReqRequest *request = g_ptr_array_index(document->requests, index);
                GtkWidget *button = gtk_button_new_with_label("Enviar solicitud");
                char *class_name = g_strdup_printf("fnote-%p", (void *)note);
                gtk_text_buffer_get_iter_at_line(note->buffer, &start, (int)request->line - 1);
                end = start;
                gtk_text_iter_forward_char(&end);
                gtk_text_buffer_apply_tag(note->buffer, note->rest_link_spacing, &start, &end);
                gtk_widget_add_css_class(button, "link");
                gtk_widget_add_css_class(button, class_name);
                g_free(class_name);
                gtk_widget_set_halign(button, GTK_ALIGN_START);
                gtk_widget_set_valign(button, GTK_ALIGN_START);
                gtk_widget_set_tooltip_text(button, "Enviar esta petición");
                g_object_set_data(G_OBJECT(button), "rest-line", GUINT_TO_POINTER(request->line));
                g_signal_connect(button, "clicked", G_CALLBACK(rest_link_clicked), note);
                gtk_overlay_add_overlay(GTK_OVERLAY(note->rest_overlay), button);
                g_ptr_array_add(note->rest_links, button);
            }
        }
        req_document_free(document);
        note->rest_links_dirty = FALSE;
    }
    for (guint index = 0; index < note->rest_links->len; index++) {
        GtkWidget *button = g_ptr_array_index(note->rest_links, index);
        guint line = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "rest-line"));
        GdkRectangle location;
        graphene_point_t from, to;
        int x, y, height, natural_height, spacing;
        gtk_text_buffer_get_iter_at_line(note->buffer, &start, (int)line - 1);
        gtk_text_view_get_iter_location(GTK_TEXT_VIEW(note->view), &start, &location);
        gtk_text_view_buffer_to_window_coords(GTK_TEXT_VIEW(note->view), GTK_TEXT_WINDOW_WIDGET,
                                              location.x, location.y, &x, &y);
        graphene_point_init(&from, x, y);
        if (!gtk_widget_compute_point(note->view, note->rest_overlay, &from, &to)) continue;
        gtk_widget_measure(button, GTK_ORIENTATION_VERTICAL, -1, &height, &natural_height, NULL, NULL);
        height = MAX(height, natural_height) - gtk_widget_get_margin_top(button) - gtk_widget_get_margin_bottom(button);
        if (height > 0) g_object_set_data(G_OBJECT(button), "rest-height", GINT_TO_POINTER(height));
        else height = MAX(1, GPOINTER_TO_INT(g_object_get_data(G_OBJECT(button), "rest-height")));
        g_object_get(note->rest_link_spacing, "pixels-above-lines", &spacing, NULL);
        if (height > spacing) g_object_set(note->rest_link_spacing, "pixels-above-lines", height, NULL);
        x = MAX(0, (int)to.x);
        y = (int)to.y - height;
        gtk_widget_set_visible(button, y >= 0 && (int)to.y <= gtk_widget_get_height(note->rest_overlay));
        if (gtk_widget_get_margin_start(button) != x) gtk_widget_set_margin_start(button, x);
        if (gtk_widget_get_margin_top(button) != MAX(0, y)) gtk_widget_set_margin_top(button, MAX(0, y));
    }
    return G_SOURCE_CONTINUE;
}

static gboolean note_keys(GtkEventControllerKey *controller, guint keyval, guint keycode,
                          GdkModifierType state, gpointer data)
{
    Note *note = data;
    GdkModifierType modifiers = state & gtk_accelerator_get_default_mod_mask();
    (void)controller;
    (void)keycode;
    if (note->is_rest && modifiers == (GDK_CONTROL_MASK | GDK_SHIFT_MASK) &&
        (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter)) {
        rest_run_all(note, FALSE);
        return TRUE;
    }
    if (note->is_rest && modifiers == GDK_CONTROL_MASK && (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter)) {
        rest_send_current(note);
        return TRUE;
    }
    if (note->is_rest && keyval == GDK_KEY_Escape && note->request_cancel != NULL) {
        g_cancellable_cancel(note->request_cancel);
        return TRUE;
    }
    if (modifiers == GDK_CONTROL_MASK && gdk_keyval_to_lower(keyval) == GDK_KEY_v &&
        gtk_widget_has_focus(note->view)) {
        if (gtk_text_view_get_editable(GTK_TEXT_VIEW(note->view))) {
            GdkClipboard *clipboard = gtk_widget_get_clipboard(note->view);
            gdk_clipboard_read_text_async(clipboard, NULL, note_paste_received, g_object_ref(note->session->page));
        }
        return TRUE;
    }
    if (modifiers == GDK_CONTROL_MASK && gdk_keyval_to_lower(keyval) == GDK_KEY_s) {
        GError *error = NULL;
        if (!note_save(note, &error)) {
            gtk_label_set_text(GTK_LABEL(note->status), error->message);
            g_clear_error(&error);
        } else gtk_label_set_text(GTK_LABEL(note->status), "Guardada");
        return TRUE;
    }
    if (modifiers == GDK_CONTROL_MASK && gdk_keyval_to_lower(keyval) == GDK_KEY_f) {
        gtk_widget_set_visible(note->search, TRUE);
        gtk_widget_grab_focus(note->search);
        return TRUE;
    }
    if (keyval == GDK_KEY_Escape && gtk_widget_get_visible(note->search)) {
        gtk_widget_set_visible(note->search, FALSE);
        gtk_widget_grab_focus(note->view);
        return TRUE;
    }
    if (modifiers == (GDK_CONTROL_MASK | GDK_SHIFT_MASK) && gdk_keyval_to_lower(keyval) == GDK_KEY_t) {
        new_tab_clicked(NULL, note->session->window);
        return TRUE;
    }
    if (modifiers == (GDK_CONTROL_MASK | GDK_SHIFT_MASK) && gdk_keyval_to_lower(keyval) == GDK_KEY_n) {
        new_window_clicked(NULL, note->session->window);
        return TRUE;
    }
    if (modifiers == GDK_CONTROL_MASK && (keyval == GDK_KEY_Page_Up || keyval == GDK_KEY_Page_Down)) {
        GtkNotebook *notebook = note->session->notebook;
        GtkWidget *page;
        ImageSession *active;
        if (keyval == GDK_KEY_Page_Up) gtk_notebook_prev_page(notebook);
        else gtk_notebook_next_page(notebook);
        page = gtk_notebook_get_nth_page(notebook, gtk_notebook_get_current_page(notebook));
        active = page != NULL ? g_object_get_data(G_OBJECT(page), "nieves-session") : NULL;
        if (active != NULL && session_focus_widget(active) != NULL) gtk_widget_grab_focus(session_focus_widget(active));
        return TRUE;
    }
    return FALSE;
}

static gboolean add_note_tab_with_wrap(GtkWindow *window, const char *cwd, const char *path, const char *text,
                                       const char *draft, int lock_fd, gboolean is_rest, gboolean wrap)
{
    if (text != NULL && !editor_content_safe(text, strlen(text))) return FALSE;
    GtkNotebook *notebook = fnote_open_in_tab() ? active_notebook(window) : window_notebook(window, TRUE);
    ImageSession *session = g_new0(ImageSession, 1);
    Note *note = g_new0(Note, 1);
    GtkWidget *content, *view, *scroll, *overlay;
    GtkEventController *keys;
    PreferencesState *preferences = g_object_get_data(G_OBJECT(window), "preferences-state");
    int number;
    if (notebook == NULL) notebook = create_split_group_internal(window, TRUE);
    if (notebook == NULL) {
        g_free(session);
        g_free(note);
        return FALSE;
    }
    content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    view = is_rest || !wrap ? gtk_source_view_new() : gtk_text_view_new();
    scroll = gtk_scrolled_window_new();
    overlay = gtk_overlay_new();
    keys = gtk_event_controller_key_new();
    session->window = window;
    session->page = content;
    session->focus_widget = view;
    session->note = note;
    note->session = session;
    note->is_rest = is_rest;
    if (is_rest) {
        note->responses = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)json_node_free);
        note->secrets = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
        note->request_lines = g_hash_table_new(g_direct_hash, g_direct_equal);
        note->request_lines_dirty = TRUE;
        note->history = g_ptr_array_new_with_free_func(rest_record_free);
        note->rest_links = g_ptr_array_new();
        note->rest_links_dirty = TRUE;
    }
    note->cwd = g_strdup(cwd);
    note->path = g_strdup(path);
    note->draft = g_strdup(draft);
    note->lock_path = draft != NULL ? g_strconcat(draft, ".lock", NULL) : NULL;
    note->lock_fd = lock_fd;
    note->view = view;
    note->buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    if (is_rest) {
        note->rest_overlay = overlay;
        note->rest_link_spacing = gtk_text_buffer_create_tag(note->buffer, "rest-send-spacing", "pixels-above-lines", 36, NULL);
    }
    note->status = gtk_label_new("");
    gtk_label_set_wrap(GTK_LABEL(note->status), TRUE);
    note->search = gtk_search_entry_new();
    gtk_widget_set_visible(note->search, FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(view), TRUE);
    if (is_rest) {
        GtkSourceGutterRenderer *renderer = g_object_new(rest_gutter_get_type(), NULL);
        GtkSourceLanguageManager *manager = gtk_source_language_manager_new();
        const char * const *existing = gtk_source_language_manager_get_search_path(manager);
        guint count = g_strv_length((char **)existing);
        char **paths = g_new0(char *, count + 2);
        for (guint index = 0; index < count; index++) paths[index] = g_strdup(existing[index]);
        paths[count] = g_strdup("resource:///org/nieves/req/language-specs");
        gtk_source_language_manager_set_search_path(manager, (const char * const *)paths);
        gtk_source_buffer_set_language(GTK_SOURCE_BUFFER(note->buffer), gtk_source_language_manager_get_language(manager, "nieves-rest"));
        g_strfreev(paths);
        g_object_unref(manager);
        gtk_source_view_set_show_line_numbers(GTK_SOURCE_VIEW(view), TRUE);
        g_object_set_data(G_OBJECT(renderer), "rest-note", note);
        gtk_widget_set_tooltip_text(GTK_WIDGET(renderer), "Enviar petición");
        gtk_source_gutter_insert(gtk_source_view_get_gutter(GTK_SOURCE_VIEW(view), GTK_TEXT_WINDOW_LEFT), renderer, 0);
        g_object_set_data(G_OBJECT(view), "rest-gutter", renderer);
    }
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view), wrap ? GTK_WRAP_WORD_CHAR : GTK_WRAP_CHAR);
    if (preferences != NULL) {
        char *family = g_strescape(preferences->theme.font_family[0] != '\0' ? preferences->theme.font_family : "monospace", NULL);
        char *class_name = g_strdup_printf("fnote-%p", (void *)note);
        char *css = g_strdup_printf("textview.%s { font-family: \"%s\"; font-size: %dpt; }", class_name, family,
                                    MAX(preferences->theme.font_size, 1));
        gtk_widget_add_css_class(view, class_name);
        note_css_set(note, css);
        g_free(css);
        g_free(class_name);
        g_free(family);
    }
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), view);
    gtk_overlay_set_child(GTK_OVERLAY(overlay), scroll);
    session->layer = GTK_FIXED(gtk_fixed_new());
    gtk_widget_set_can_target(GTK_WIDGET(session->layer), FALSE);
    gtk_widget_set_overflow(GTK_WIDGET(session->layer), GTK_OVERFLOW_HIDDEN);
    gtk_widget_set_halign(GTK_WIDGET(session->layer), GTK_ALIGN_FILL);
    gtk_widget_set_valign(GTK_WIDGET(session->layer), GTK_ALIGN_FILL);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), GTK_WIDGET(session->layer));
    setup_split_indicator(overlay);
    setup_split_drop(overlay, session);
    gtk_widget_set_vexpand(overlay, TRUE);
    gtk_box_append(GTK_BOX(content), note->search);
    gtk_box_append(GTK_BOX(content), overlay);
    gtk_box_append(GTK_BOX(content), note->status);
    g_object_set_data_full(G_OBJECT(content), "nieves-session", session, free_image_session);
    if (is_rest) note->rest_links_tick = gtk_widget_add_tick_callback(content, rest_links_update, note, NULL);
    install_group_focus(session);
    g_signal_connect(note->buffer, "insert-text", G_CALLBACK(note_insert_text), note);
    g_signal_connect(note->buffer, "delete-range", G_CALLBACK(note_delete_range), note);
    g_signal_connect(note->buffer, "changed", G_CALLBACK(note_changed), note);
    if (text != NULL) gtk_text_buffer_set_text(note->buffer, text, -1);
    note->dirty = draft != NULL;
    note->draft_pending = FALSE;
    gtk_text_buffer_set_modified(note->buffer, note->dirty);
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(note_keys), note);
    gtk_widget_add_controller(content, keys);
    g_signal_connect(note->search, "activate", G_CALLBACK(note_search_next), note);
    number = gtk_notebook_append_page(notebook, content, create_tab_label(session));
    note_title(note);
    if (preferences != NULL) rest_apply_window_theme(window, &preferences->theme);
    gtk_notebook_set_current_page(notebook, number);
    set_active_group(window, notebook);
    gtk_widget_grab_focus(view);
    note->timer = g_timeout_add_seconds(2, note_autosave, note);
    return TRUE;
}

static gboolean add_note_tab_internal(GtkWindow *window, const char *cwd, const char *path, const char *text,
                                      const char *draft, int lock_fd, gboolean is_rest)
{
    return add_note_tab_with_wrap(window, cwd, path, text, draft, lock_fd, is_rest, TRUE);
}

static gboolean add_note_tab(GtkWindow *window, const char *cwd, const char *path, const char *text,
                             const char *draft, int lock_fd)
{
    return add_note_tab_internal(window, cwd, path, text, draft, lock_fd, FALSE);
}

static GtkNotebook *layout_neighbor(GtkWindow *window, GtkNotebook *source, guint keyval)
{
    guint slots = layout_slots(window, source);
    for (int slot = 0; slot < 4; slot++) {
        int column = slot % 2, row = slot / 2, neighbor;
        GtkNotebook *target;
        if ((slots & (1u << slot)) == 0) continue;
        if (keyval == GDK_KEY_Left) column--;
        else if (keyval == GDK_KEY_Right) column++;
        else if (keyval == GDK_KEY_Up) row--;
        else if (keyval == GDK_KEY_Down) row++;
        else return NULL;
        if (column < 0 || column > 1 || row < 0 || row > 1) continue;
        neighbor = row * 2 + column;
        target = layout_group_at(window_content(window), 1u << neighbor);
        if (target != NULL && target != source) return target;
    }
    return NULL;
}

static gboolean move_session_into(ImageSession *session, GtkNotebook *target, gboolean dragging)
{
    GtkWindow *window = session->window, *destination;
    GtkNotebook *source = session->notebook;
    GtkWidget *page = session->page, *label;
    GtkRoot *root;
    int position;
    if (source == NULL || target == NULL || source == target) return FALSE;
    root = gtk_widget_get_root(GTK_WIDGET(target));
    if (!GTK_IS_WINDOW(root)) return FALSE;
    destination = GTK_WINDOW(root);
    position = gtk_notebook_page_num(source, page);
    if (position < 0) return FALSE;
    label = gtk_notebook_get_tab_label(source, page);
    g_object_ref(page);
    g_object_ref(label);
    if (dragging) gtk_notebook_detach_tab(source, page);
    else gtk_notebook_remove_page(source, position);
    position = gtk_notebook_append_page(target, page, label);
    gtk_notebook_set_current_page(target, position);
    set_active_group(destination, target);
    if (session_focus_widget(session) != NULL) gtk_widget_grab_focus(session_focus_widget(session));
    g_object_unref(label);
    g_object_unref(page);
    reconcile_tab_groups(window);
    return TRUE;
}

static gboolean move_session_to_group(ImageSession *session, gboolean dragging)
{
    GtkNotebook *groups[4], *target = NULL;
    guint count = window_groups(session->window, groups);
    if (count == 1) target = create_split_group(session->window);
    else for (guint index = 0; index < count; index++) {
        if (groups[index] == session->notebook) {
            target = groups[(index + 1) % count];
            break;
        }
    }
    return move_session_into(session, target, dragging);
}

static gboolean move_session_to_other_group(ImageSession *session)
{
    return move_session_to_group(session, FALSE);
}

static gboolean move_session_direction(ImageSession *session, guint keyval)
{
    GtkNotebook *source = session->notebook;
    GtkNotebook *target = layout_neighbor(session->window, source, keyval);
    if (target == NULL) {
        GtkOrientation orientation = keyval == GDK_KEY_Left || keyval == GDK_KEY_Right ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL;
        target = split_group(session->window, source, orientation, keyval == GDK_KEY_Left || keyval == GDK_KEY_Up, FALSE, session);
    }
    return move_session_into(session, target, FALSE);
}

static void focus_notebook(GtkWindow *window, GtkNotebook *notebook)
{
    GtkWidget *page;
    ImageSession *session;
    if (notebook == NULL) return;
    page = gtk_notebook_get_nth_page(notebook, gtk_notebook_get_current_page(notebook));
    session = page != NULL ? g_object_get_data(G_OBJECT(page), "nieves-session") : NULL;
    if (session == NULL) return;
    set_active_group(window, notebook);
    if (session_focus_widget(session) != NULL) gtk_widget_grab_focus(session_focus_widget(session));
}

static void focus_group_direction(GtkWindow *window, guint keyval)
{
    focus_notebook(window, layout_neighbor(window, active_notebook(window), keyval));
}

static GtkWidget *add_terminal_tab_in_group(GtkWindow *window, GtkNotebook *notebook, const char *directory)
{
    PreferencesState *state = g_object_get_data(G_OBJECT(window), "preferences-state");
    ImageSession *session = g_new0(ImageSession, 1);
    GtkWidget *terminal_widget = vte_terminal_new();
    GtkWidget *overlay = gtk_overlay_new();
    GtkWidget *content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkEventController *keys = gtk_event_controller_key_new();
    char *shell_path = find_shell_path();
    char *command[] = {shell_path, NULL};
    char **environment = g_get_environ();
    gboolean supports_sixel = (vte_get_feature_flags() & VTE_FEATURE_FLAG_SIXEL) != 0;
    int number;
    session->window = window;
    session->page = content;
    session->terminal = g_object_ref_sink(VTE_TERMINAL(terminal_widget));
    install_group_focus(session);
    g_object_set_data_full(G_OBJECT(content), "nieves-session", session, free_image_session);
    g_object_set_data(G_OBJECT(terminal_widget), "nieves-session", session);
    g_object_set_data(G_OBJECT(terminal_widget), "preferences-state", state);
    setup_terminal_links(session);
    gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_terminal_key_pressed), terminal_widget);
    gtk_widget_add_controller(terminal_widget, keys);
    session->popover = setup_terminal_menu(session->terminal);
    vte_terminal_set_enable_sixel(session->terminal, supports_sixel);
    app_apply_terminal_theme(session->terminal, &state->theme);
    session->wallpaper = g_object_get_data(G_OBJECT(window), "nieves-window-wallpaper");
    g_object_set_data(G_OBJECT(terminal_widget), "nieves-wallpaper-active",
                      session->wallpaper != NULL && gtk_picture_get_paintable(session->wallpaper) != NULL ? GINT_TO_POINTER(1) : NULL);
    app_apply_terminal_theme(session->terminal, &state->theme);
    gtk_overlay_set_child(GTK_OVERLAY(overlay), terminal_widget);
    setup_split_indicator(overlay);
    setup_split_drop(overlay, session);
    session->layer = GTK_FIXED(gtk_fixed_new());
    gtk_widget_set_can_target(GTK_WIDGET(session->layer), FALSE);
    gtk_widget_set_overflow(GTK_WIDGET(session->layer), GTK_OVERFLOW_HIDDEN);
    gtk_widget_set_halign(GTK_WIDGET(session->layer), GTK_ALIGN_FILL);
    gtk_widget_set_valign(GTK_WIDGET(session->layer), GTK_ALIGN_FILL);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), GTK_WIDGET(session->layer));
    gtk_box_append(GTK_BOX(content), setup_terminal_search(session->terminal));
    gtk_widget_set_vexpand(overlay, TRUE);
    gtk_box_append(GTK_BOX(content), overlay);
    number = gtk_notebook_append_page(notebook, content, create_tab_label(session));
    gtk_notebook_set_tab_reorderable(notebook, content, TRUE);
    gtk_notebook_set_current_page(notebook, number);
    g_signal_connect(terminal_widget, "char-size-changed", G_CALLBACK(on_char_size_changed), session);
    g_signal_connect(terminal_widget, "contents-changed", G_CALLBACK(on_image_contents_changed), session);
    g_signal_connect(terminal_widget, "commit", G_CALLBACK(on_terminal_commit), session);
    g_signal_connect(terminal_widget, "window-title-changed", G_CALLBACK(on_terminal_title_changed), session);
    g_signal_connect(terminal_widget, "child-exited", G_CALLBACK(on_child_exited), session);
    g_signal_connect(gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(terminal_widget)),
                     "value-changed", G_CALLBACK(on_scroll_changed), session);
    environment = g_environ_setenv(environment, "NIEVES_VTE_SIXEL", supports_sixel ? "1" : "0", TRUE);
    environment = g_environ_setenv(environment, "NIEVES_NATIVE_CLIPBOARD", "1", TRUE);
    if (state->profile != NULL) environment = g_environ_setenv(environment, "NIEVES_PROFILE", state->profile, TRUE);
    if (setup_image_socket(session)) {
        if (instance_socket_path[0] != '\0') environment = g_environ_setenv(environment, "NIEVES_IMAGE_SOCKET", instance_socket_path, TRUE);
        else environment = g_environ_unsetenv(environment, "NIEVES_IMAGE_SOCKET");
        environment = g_environ_setenv(environment, "NIEVES_TAB_ID", session->tab_id, TRUE);
        if (instance_socket_path[0] != '\0') environment = g_environ_setenv(environment, "NIEVES_APP_SOCKET", instance_socket_path, TRUE);
        else environment = g_environ_unsetenv(environment, "NIEVES_APP_SOCKET");
    }
    else {
        environment = g_environ_unsetenv(environment, "NIEVES_IMAGE_SOCKET");
        environment = g_environ_unsetenv(environment, "NIEVES_TAB_ID");
        environment = g_environ_unsetenv(environment, "NIEVES_APP_SOCKET");
    }
    if (shell_path != NULL)
        vte_terminal_spawn_async(session->terminal, VTE_PTY_DEFAULT, directory, command, environment,
                                 G_SPAWN_DEFAULT, NULL, NULL, NULL, -1, NULL,
                                 on_spawn_complete, g_object_ref(content));
    else vte_terminal_feed(session->terminal, "No se pudo localizar la shell de Nieves.\r\n", -1);
    gtk_widget_grab_focus(terminal_widget);
    g_strfreev(environment);
    g_free(shell_path);
    return content;
}

static gboolean rerun_last_command(ImageSession *session)
{
    GtkNotebook *groups[4];
    guint count;
    char *directory;
    char *shell_path;
    GtkWidget *page;
    if (session == NULL || session->closing || session->command_state == COMMAND_RUNNING ||
        session->command_finished == 0 || session->command_line == NULL || session->command_directory == NULL ||
        session->window == NULL || !g_file_test(session->command_directory, G_FILE_TEST_IS_DIR)) return FALSE;
    shell_path = find_shell_path();
    if (shell_path == NULL || !g_file_test(shell_path, G_FILE_TEST_IS_EXECUTABLE)) {
        g_free(shell_path);
        return FALSE;
    }
    g_free(shell_path);
    count = window_groups(session->window, groups);
    for (guint index = 0; index < count; index++) {
        ImageSession *target;
        if (groups[index] == session->notebook) continue;
        directory = g_strdup(session->command_directory);
        page = add_terminal_tab_in_group(session->window, groups[index], directory);
        target = g_object_get_data(G_OBJECT(page), "nieves-session");
        g_object_set_data_full(G_OBJECT(page), "nieves-initial-command",
                               g_strconcat(session->command_line, "\n", NULL), g_free);
        gtk_widget_set_sensitive(GTK_WIDGET(target->terminal), FALSE);
        set_active_group(session->window, groups[index]);
        g_free(directory);
        return TRUE;
    }
    return FALSE;
}

static void add_terminal_tab(GtkWindow *window, const char *directory)
{
    add_terminal_tab_in_group(window, active_notebook(window), directory);
}

static void new_tab_clicked(GtkButton *button, gpointer user_data)
{
    GtkWindow *window = user_data;
    GtkWidget *group = button != NULL ? gtk_widget_get_ancestor(GTK_WIDGET(button), GTK_TYPE_NOTEBOOK) : NULL;
    if (GTK_IS_NOTEBOOK(group)) set_active_group(window, GTK_NOTEBOOK(group));
    char *directory = session_directory(active_session(window));
    (void)button;
    add_terminal_tab(window, directory);
    g_free(directory);
}

static void activate(GtkApplication *application, gpointer user_data);

static void new_window_clicked(GtkButton *button, gpointer user_data)
{
    GtkWindow *window = user_data;
    char *directory = session_directory(active_session(window));
    GtkApplication *application = gtk_window_get_application(window);
    (void)button;
    if (application != NULL) activate(application, directory);
    g_free(directory);
}

static GtkNotebook *create_application_window(GtkApplication *application, const char *directory,
                                               GtkWindow *source_window, gboolean empty)
{
    ImageSession *session = g_new0(ImageSession, 1);
    GtkWidget *window;
    GtkWidget *terminal_widget;
    GtkWidget *overlay;
    GtkWidget *window_overlay;
    GtkWidget *content;
    GtkWidget *notebook;
    GtkEventController *key_controller;
    VteTerminal *terminal;
    gboolean supports_sixel;
    PreferencesState *preferences_state;
    char *shell_path;
    char *working_directory;
    char *command[2];
    char **environment;

    window = gtk_application_window_new(application);
    g_signal_connect(window, "notify::is-active", G_CALLBACK(on_window_active_changed), NULL);
    if (g_object_get_data(G_OBJECT(application), "nieves-split-css") == NULL) {
        GtkCssProvider *provider = gtk_css_provider_new();
    #if GTK_CHECK_VERSION(4, 12, 0)
        gtk_css_provider_load_from_string(provider, ".nieves-split-indicator { background-color: rgba(91, 154, 177, 0.12); transition: background-color 140ms ease-out; } .nieves-split-indicator.active { background-color: rgba(91, 154, 177, 0.35); }");
    #else
        gtk_css_provider_load_from_data(provider, ".nieves-split-indicator { background-color: rgba(91, 154, 177, 0.12); transition: background-color 140ms ease-out; } .nieves-split-indicator.active { background-color: rgba(91, 154, 177, 0.35); }", -1);
    #endif
        gtk_style_context_add_provider_for_display(gtk_widget_get_display(window), GTK_STYLE_PROVIDER(provider), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_set_data_full(G_OBJECT(application), "nieves-split-css", provider, g_object_unref);
    }
    {
        GtkEventController *window_keys = gtk_event_controller_key_new();
        gtk_event_controller_set_propagation_phase(window_keys, GTK_PHASE_CAPTURE);
        g_signal_connect(window_keys, "key-pressed", G_CALLBACK(on_window_key_pressed), window);
        gtk_widget_add_controller(window, window_keys);
    }
    preferences_state = g_new0(PreferencesState, 1);
    if (g_getenv("NIEVES_PROFILE") != NULL && g_getenv("NIEVES_PROFILE")[0] != '\0' &&
        strcmp(g_getenv("NIEVES_PROFILE"), "default") != 0 &&
        strcmp(g_getenv("NIEVES_PROFILE"), "config") != 0)
        preferences_state->profile = g_strdup(g_getenv("NIEVES_PROFILE"));
    g_object_set_data_full(G_OBJECT(window), "preferences-state", preferences_state, free_preferences_state);
    preferences_state->apply_rest_theme = rest_apply_window_theme;
    preferences_state->apply_wallpaper = wallpaper_apply_window;
    preferences_state->prepare_wallpaper = wallpaper_prepare_profile;
    preferences_state->preview_wallpaper = wallpaper_preview;
    terminal_widget = vte_terminal_new();
    g_object_set_data(G_OBJECT(terminal_widget), "preferences-state", preferences_state);
    terminal = VTE_TERMINAL(terminal_widget);
    session->terminal = g_object_ref(terminal);
    session->window = GTK_WINDOW(window);
    install_group_focus(session);
    g_object_set_data(G_OBJECT(terminal_widget), "nieves-session", session);
    setup_terminal_links(session);
    key_controller = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(key_controller, GTK_PHASE_CAPTURE);
    g_signal_connect(key_controller, "key-pressed", G_CALLBACK(on_terminal_key_pressed), terminal);
    gtk_widget_add_controller(terminal_widget, key_controller);
    session->popover = setup_terminal_menu(terminal);
    g_object_set_data(G_OBJECT(window), "terminal-menu", session->popover);
    supports_sixel = (vte_get_feature_flags() & VTE_FEATURE_FLAG_SIXEL) != 0;
    vte_terminal_set_enable_sixel(terminal, supports_sixel);
    app_initialize_terminal(GTK_WINDOW(window), terminal, &preferences_state->theme);
    if (source_window != NULL) {
        PreferencesState *source_state = g_object_get_data(G_OBJECT(source_window), "preferences-state");
        int width = gtk_widget_get_width(GTK_WIDGET(source_window));
        int height = gtk_widget_get_height(GTK_WIDGET(source_window));
        if (source_state != NULL) {
            preferences_state->theme = source_state->theme;
            g_free(preferences_state->profile);
            preferences_state->profile = g_strdup(source_state->profile);
            app_apply_terminal_theme(terminal, &preferences_state->theme);
        }
        if (width <= 1 || height <= 1) gtk_window_get_default_size(source_window, &width, &height);
        if (width > 0 && height > 0) gtk_window_set_default_size(GTK_WINDOW(window), width, height);
    }
    overlay = gtk_overlay_new();
    window_overlay = gtk_overlay_new();
    session->wallpaper = GTK_PICTURE(gtk_picture_new());
    gtk_widget_add_css_class(GTK_WIDGET(session->wallpaper), "nieves-window-background");
    gtk_widget_set_can_target(GTK_WIDGET(session->wallpaper), FALSE);
    gtk_picture_set_can_shrink(session->wallpaper, TRUE);
#if GTK_CHECK_VERSION(4, 8, 0)
    gtk_picture_set_content_fit(session->wallpaper, GTK_CONTENT_FIT_FILL);
#else
    gtk_picture_set_keep_aspect_ratio(session->wallpaper, TRUE);
#endif
    gtk_overlay_set_child(GTK_OVERLAY(window_overlay), GTK_WIDGET(session->wallpaper));
    gtk_overlay_set_child(GTK_OVERLAY(overlay), terminal_widget);
    g_object_set_data(G_OBJECT(window), "nieves-window-overlay", window_overlay);
    g_object_set_data(G_OBJECT(window), "nieves-window-wallpaper", session->wallpaper);
    app_apply_window_opacity(GTK_WINDOW(window), &preferences_state->theme);
    window_apply_background_css(GTK_WINDOW(window), &preferences_state->theme);
    if (!wallpaper_apply_static(session, preferences_state->theme.wallpaper_path, &preferences_state->theme))
        g_printerr("Nieves: no se pudo cargar el fondo del perfil: %s\n", preferences_state->theme.wallpaper_path);
    setup_split_indicator(overlay);
    setup_split_drop(overlay, session);
    image_terminal = terminal;
    image_layer = GTK_FIXED(gtk_fixed_new());
    gtk_widget_set_can_target(GTK_WIDGET(image_layer), FALSE);
    gtk_widget_set_overflow(GTK_WIDGET(image_layer), GTK_OVERFLOW_HIDDEN);
    gtk_widget_set_halign(GTK_WIDGET(image_layer), GTK_ALIGN_FILL);
    gtk_widget_set_valign(GTK_WIDGET(image_layer), GTK_ALIGN_FILL);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), GTK_WIDGET(image_layer));
    content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    session->page = content;
    g_object_set_data_full(G_OBJECT(content), "nieves-session", session, free_image_session);
    gtk_box_append(GTK_BOX(content), setup_terminal_search(terminal));
    gtk_widget_set_vexpand(overlay, TRUE);
    gtk_box_append(GTK_BOX(content), overlay);
    notebook = GTK_WIDGET(create_tab_group(GTK_WINDOW(window)));
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), content, create_tab_label(session));
    gtk_notebook_set_tab_reorderable(GTK_NOTEBOOK(notebook), content, TRUE);
    gtk_window_set_child(GTK_WINDOW(window), window_overlay);
    window_set_content(GTK_WINDOW(window), notebook);
    g_signal_connect(terminal, "char-size-changed", G_CALLBACK(on_char_size_changed), session);
    g_signal_connect(terminal, "contents-changed", G_CALLBACK(on_image_contents_changed), session);
    g_signal_connect(terminal, "commit", G_CALLBACK(on_terminal_commit), session);
    g_signal_connect(window, "map", G_CALLBACK(on_window_map), NULL);
    g_signal_connect(window, "close-request", G_CALLBACK(on_window_close_request), NULL);
    g_signal_connect(terminal, "window-title-changed", G_CALLBACK(on_terminal_title_changed), session);
    g_signal_connect(gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(terminal)),
                     "value-changed", G_CALLBACK(on_scroll_changed), session);
    g_signal_connect(terminal, "child-exited", G_CALLBACK(on_child_exited), session);

    if (empty) {
        g_object_set_data(G_OBJECT(window), "terminal-menu", NULL);
        gtk_notebook_remove_page(GTK_NOTEBOOK(notebook), 0);
        gtk_window_present(GTK_WINDOW(window));
        return GTK_NOTEBOOK(notebook);
    }
    shell_path = find_shell_path();
    if (shell_path == NULL) {
        g_printerr("No se pudo localizar el ejecutable de la shell.\n");
        on_window_close_request(GTK_WINDOW(window), NULL);
        gtk_window_destroy(GTK_WINDOW(window));
        return NULL;
    }
    working_directory = directory != NULL ? g_strdup(directory) : g_get_current_dir();
    command[0] = shell_path;
    command[1] = NULL;
    environment = g_get_environ();
    environment = g_environ_setenv(environment, "NIEVES_VTE_SIXEL", supports_sixel ? "1" : "0", TRUE);
    environment = g_environ_setenv(environment, "NIEVES_NATIVE_CLIPBOARD", "1", TRUE);
    if (setup_image_socket(session)) {
        if (instance_socket_path[0] != '\0') environment = g_environ_setenv(environment, "NIEVES_IMAGE_SOCKET", instance_socket_path, TRUE);
        else environment = g_environ_unsetenv(environment, "NIEVES_IMAGE_SOCKET");
        environment = g_environ_setenv(environment, "NIEVES_TAB_ID", session->tab_id, TRUE);
        if (instance_socket_path[0] != '\0') environment = g_environ_setenv(environment, "NIEVES_APP_SOCKET", instance_socket_path, TRUE);
        else environment = g_environ_unsetenv(environment, "NIEVES_APP_SOCKET");
    } else {
        environment = g_environ_unsetenv(environment, "NIEVES_IMAGE_SOCKET");
        environment = g_environ_unsetenv(environment, "NIEVES_TAB_ID");
        environment = g_environ_unsetenv(environment, "NIEVES_APP_SOCKET");
        g_warning("No se pudo iniciar el canal de imágenes de Nieves.");
    }
    gtk_window_present(GTK_WINDOW(window));
    note_offer_recovery(GTK_WINDOW(window));
    vte_terminal_spawn_async(terminal, VTE_PTY_DEFAULT, working_directory,
                             command, environment, G_SPAWN_DEFAULT, NULL, NULL, NULL,
                             -1, NULL, on_spawn_complete, g_object_ref(content));
    g_strfreev(environment);
    g_free(working_directory);
    g_free(shell_path);

    gtk_widget_grab_focus(terminal_widget);
    return GTK_NOTEBOOK(notebook);
}

static void activate(GtkApplication *application, gpointer user_data)
{
    create_application_window(application, user_data, NULL, FALSE);
}

static int on_application_command_line(GApplication *application, GApplicationCommandLine *command_line, gpointer user_data)
{
    GVariantDict *options = g_application_command_line_get_options_dict(command_line);
    const char *directory = NULL;
    GtkApplication *gtk_application = GTK_APPLICATION(application);
    GtkWindow *window = gtk_application_get_active_window(gtk_application);
    gboolean above = g_variant_dict_contains(options, "above");
    (void)user_data;
    if (instance_socket_path[0] == '\0') {
        g_application_command_line_printerr(command_line, "Nieves: socket de instancia no disponible.\n");
        return 1;
    }
    if (above && !window_supports_above_display(gdk_display_get_default())) {
        g_application_command_line_printerr(command_line, "usa el menú de ventana del compositor (Alt+Espacio)\n");
        return 2;
    }
    if (g_variant_dict_lookup(options, "tab", "&s", &directory)) {
        char *path = g_canonicalize_filename(directory, g_application_command_line_get_cwd(command_line));
        if (!g_file_test(path, G_FILE_TEST_IS_DIR)) {
            g_application_command_line_printerr(command_line, "Nieves: directorio inválido: %s\n", directory);
            g_free(path);
            return 2;
        }
        if (window == NULL) {
            GList *windows = gtk_application_get_windows(gtk_application);
            if (windows != NULL) window = GTK_WINDOW(windows->data);
        }
        if (window != NULL) {
            add_terminal_tab(window, path);
            gtk_window_present(window);
        } else {
            GtkNotebook *notebook = create_application_window(gtk_application, path, NULL, FALSE);
            window = notebook != NULL ? GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(notebook))) : NULL;
        }
        g_free(path);
    } else {
        GtkNotebook *notebook = create_application_window(gtk_application, g_application_command_line_get_cwd(command_line), NULL, FALSE);
        window = notebook != NULL ? GTK_WINDOW(gtk_widget_get_root(GTK_WIDGET(notebook))) : NULL;
    }
    if (above && window != NULL && !window_set_above(window, TRUE)) return 1;
    return 0;
}

static void on_application_startup(GApplication *application, gpointer user_data)
{
    (void)application;
    (void)user_data;
    if (!setup_instance_socket(g_getenv("XDG_RUNTIME_DIR")))
        g_printerr("Nieves: no se pudo iniciar el socket de instancia.\n");
}

static void on_application_shutdown(GApplication *application, gpointer user_data)
{
    (void)application;
    (void)user_data;
    close_instance_socket();
}

static gboolean font_file_matches(const char *path, const char *expected)
{
    g_autofree char *data = NULL;
    g_autofree char *digest = NULL;
    gsize length = 0;
    if (g_file_test(path, G_FILE_TEST_IS_SYMLINK) || !g_file_test(path, G_FILE_TEST_IS_REGULAR) ||
        !g_file_get_contents(path, &data, &length, NULL) || length > 4 * 1024 * 1024) return FALSE;
    digest = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)data, length);
    return g_strcmp0(digest, expected) == 0;
}

static gboolean load_nex_awesome_font(GtkWidget *terminal)
{
    g_autofree char *font = g_build_filename(g_get_user_data_dir(), "nieves-terminal", "fonts",
                                             "FontAwesome-Free-Solid-6.5.1.ttf", NULL);
    g_autofree char *license = g_build_filename(g_get_user_data_dir(), "nieves-terminal", "fonts",
                                                "FontAwesome-Free-6.5.1-LICENSE.txt", NULL);
    FcConfig *config = FcConfigGetCurrent();
    static FcConfig *loaded_config;
    static const char scale_symbols[] =
        "<fontconfig><match target=\"pattern\"><edit name=\"family\" mode=\"append\" binding=\"strong\">"
        "<string>Font Awesome 6 Free</string></edit></match>"
        "<match target=\"font\"><test name=\"family\"><string>Font Awesome 6 Free</string></test>"
        "<edit name=\"pixelsize\" mode=\"assign\"><times><name>pixelsize</name><double>0.45</double></times></edit>"
        "</match></fontconfig>";
    if (!font_file_matches(font, "f1ce0da12a01f7ec15ae69c4ed54999ea875bd236e62fef58ac4ddbcb39b367a") ||
        !font_file_matches(license, "0aa8f86525273b2efa4f40f4272a188e187704252170e979dc06879adf68d43c")) return FALSE;
    if (config != loaded_config) {
        if (!FcConfigAppFontAddFile(config, (const FcChar8 *)font) ||
            !FcConfigParseAndLoadFromMemory(config, (const FcChar8 *)scale_symbols, FcTrue)) return FALSE;
        if (loaded_config) FcConfigDestroy(loaded_config);
        loaded_config = FcConfigReference(config);
    }
    if (terminal) {
        PangoContext *context = gtk_widget_get_pango_context(terminal);
        PangoFontMap *map = pango_context_get_font_map(context);
        if (PANGO_IS_FC_FONT_MAP(map)) {
            pango_fc_font_map_set_config(PANGO_FC_FONT_MAP(map), config);
            pango_fc_font_map_config_changed(PANGO_FC_FONT_MAP(map));
        }
        pango_context_changed(context);
        gtk_widget_queue_draw(terminal);
    }
    return TRUE;
}

static gboolean load_nex_symbols(void)
{
    g_autofree char *binary = g_file_read_link("/proc/self/exe", NULL);
    if (!binary) return FALSE;
    g_autofree char *build = g_path_get_dirname(binary);
    g_autofree char *root = g_path_get_dirname(build);
    const char *relative = "share/nieves-terminal/fonts/SymbolsNerdFontMono-Regular.ttf";
    g_autofree char *source = g_build_filename(root, relative, NULL);
    g_autofree char *installed = g_build_filename(root, "..", "..", relative, NULL);
    g_autofree char *user_font = g_build_filename(g_get_user_data_dir(), "nieves-terminal", "fonts",
                                                   "SymbolsNerdFontMono-Regular.ttf", NULL);
    const char *font = g_file_test(source, G_FILE_TEST_IS_REGULAR) ? source :
                       g_file_test(installed, G_FILE_TEST_IS_REGULAR) ? installed : user_font;
    FcConfig *config = FcConfigGetCurrent();
    static const char scale_symbols[] =
        "<fontconfig><match target=\"font\"><test name=\"family\"><string>Symbols Nerd Font Mono</string></test>"
        "<edit name=\"pixelsize\" mode=\"assign\"><times><name>pixelsize</name><double>0.60</double></times></edit>"
        "</match></fontconfig>";
    return FcConfigAppFontAddFile(config, (const FcChar8 *)font) &&
           FcConfigParseAndLoadFromMemory(config, (const FcChar8 *)scale_symbols, FcTrue);
}

int main(int argc, char **argv)
{
    GtkApplication *application;
    gboolean new_instance = FALSE, tab_option = FALSE, value = FALSE;
    char **arguments = g_new0(char *, argc + 1);
    int status, count = 0, option_status;

    arguments[count++] = argv[0];
    for (int index = 1; index < argc; index++) {
        if (!value && strcmp(argv[index], "--new-instance") == 0) new_instance = TRUE;
        else {
            arguments[count++] = argv[index];
            if (value) value = FALSE;
            else if (strcmp(argv[index], "--tab") == 0) { tab_option = TRUE; value = TRUE; }
            else if (g_str_has_prefix(argv[index], "--tab=")) tab_option = TRUE;
        }
    }
    if (count == 3 && (strcmp(arguments[1], "--profile") == 0 || strcmp(arguments[1], "--p") == 0 ||
                       strcmp(arguments[1], "-p") == 0)) new_instance = TRUE;
    option_status = theme_profile_options(tab_option ? 1 : count, arguments);

    if (option_status < 0) { g_free(arguments); return 1; }
    if (option_status == 1) { g_free(arguments); return 0; }
    if (option_status == 0 && !tab_option) count = 1;

    if (load_nex_symbols()) g_setenv("NIEVES_NERD_ICONS", "1", TRUE);
    else g_unsetenv("NIEVES_NERD_ICONS");
    if (g_strcmp0(g_getenv("NIEVES_NERD_ICONS"), "1") != 0 && load_nex_awesome_font(NULL)) g_setenv("NIEVES_AWESOME_ICONS", "1", TRUE);
    else g_unsetenv("NIEVES_AWESOME_ICONS");
    application = gtk_application_new("dev.nieves.terminal", G_APPLICATION_HANDLES_COMMAND_LINE |
                                      (new_instance ? G_APPLICATION_NON_UNIQUE : G_APPLICATION_DEFAULT_FLAGS));
    g_application_add_main_option(G_APPLICATION(application), "tab", 0, G_OPTION_FLAG_NONE,
                                  G_OPTION_ARG_STRING, "Open a tab in the specified directory", "DIR");
    g_application_add_main_option(G_APPLICATION(application), "above", 0, G_OPTION_FLAG_NONE,
                                  G_OPTION_ARG_NONE, "Keep the window above others (X11)", NULL);
    g_signal_connect(application, "startup", G_CALLBACK(on_application_startup), NULL);
    g_signal_connect(application, "shutdown", G_CALLBACK(on_application_shutdown), NULL);
    g_signal_connect(application, "command-line", G_CALLBACK(on_application_command_line), NULL);
    status = g_application_run(G_APPLICATION(application), count, arguments);
    g_object_unref(application);
    g_free(arguments);
    return status;
}