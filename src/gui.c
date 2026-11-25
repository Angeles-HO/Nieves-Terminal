#define _POSIX_C_SOURCE 200809L
#include <gtk/gtk.h>
#include <glib-unix.h>
#include <vte/vte.h>
#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>

#include "app_init.h"
#include "preferences.h"
#include "theme.h"

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

typedef struct {
    GtkWidget *picture;
    glong row;
    glong column;
    int rows;
} TerminalImage;

static GtkFixed *image_layer;
static VteTerminal *image_terminal;
static GList *terminal_images;
static glong history_origin;
static GHashTable *image_hiding_processes;
static guint image_visibility_source;
static char *pending_image_path;
static struct sockaddr_un pending_sender;
static socklen_t pending_sender_length;
static gboolean marker_received;
static glong marker_row;
static glong marker_column;
static long marker_pid;
static unsigned long long marker_sequence;
static long last_clear_pid;
static unsigned long long last_clear_sequence;
static char image_socket_path[sizeof(((struct sockaddr_un *)0)->sun_path)];
static int image_socket_fd = -1;
static guint image_socket_source;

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

static gboolean on_terminal_key_pressed(GtkEventControllerKey *controller,
                                        guint keyval, guint keycode,
                                        GdkModifierType state, gpointer user_data)
{
    VteTerminal *terminal = VTE_TERMINAL(user_data);
    GdkModifierType modifiers = state & gtk_accelerator_get_default_mod_mask();
    guint key = gdk_keyval_to_lower(keyval);

    (void)controller;
    (void)keycode;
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
    if ((modifiers == GDK_CONTROL_MASK ||
         modifiers == (GDK_CONTROL_MASK | GDK_SHIFT_MASK)) && key == GDK_KEY_v) {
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
    } else if (strcmp(name, "preferences") == 0) {
        GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(terminal));
        if (GTK_IS_WINDOW(root)) {
            PreferencesState *state = g_object_get_data(G_OBJECT(root), "preferences-state");
            if (state != NULL) preferences_open(GTK_WINDOW(root), terminal, state);
        }
    } else if (strcmp(name, "close") == 0) {
        GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(terminal));

        if (GTK_IS_WINDOW(root)) {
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
    GdkRectangle position = {(int)x, (int)y, 1, 1};

    (void)count;
    g_simple_action_set_enabled(copy_action, vte_terminal_get_has_selection(VTE_TERMINAL(terminal)));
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
    g_menu_append(menu, "Preferencias", "nieves.preferences");
    g_menu_append(menu, "Cerrar", "nieves.close");
    popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
    g_object_unref(menu);
    g_object_set_data_full(G_OBJECT(popover), "copy-action",
                           g_object_ref(g_action_map_lookup_action(G_ACTION_MAP(actions), "copy")),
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

static void position_images(void)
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
    (void)user_data;
    position_images();
}

static void on_image_contents_changed(VteTerminal *terminal, gpointer user_data)
{
    (void)terminal;
    (void)user_data;
    position_images();
}

static void on_char_size_changed(VteTerminal *terminal, guint width, guint height, gpointer user_data)
{
    (void)terminal;
    (void)width;
    (void)height;
    (void)user_data;
    position_images();
}

static void display_pending_image(void)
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
    maximum_width = MIN(320, (int)(vte_terminal_get_column_count(image_terminal) * cell_width));
    maximum_height = MIN(240, (int)(MAX(1, vte_terminal_get_row_count(image_terminal) - 2) * cell_height));
    width = gdk_pixbuf_get_width(pixbuf);
    height = gdk_pixbuf_get_height(pixbuf);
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
    position_images();

reply:
    sendto(image_socket_fd, &rows, sizeof(rows), 0,
           (struct sockaddr *)&pending_sender, pending_sender_length);
    g_clear_pointer(&pending_image_path, g_free);
    marker_received = FALSE;
}

static void clear_terminal_images(void)
{
    GList *item;

    for (item = terminal_images; item != NULL; item = item->next) {
        TerminalImage *image = item->data;
        gtk_fixed_remove(image_layer, image->picture);
    }
    g_list_free_full(terminal_images, g_free);
    terminal_images = NULL;
    history_origin = 0;
    g_clear_pointer(&pending_image_path, g_free);
    marker_received = FALSE;
}

static gboolean recover_image_visibility(gpointer user_data)
{
    GHashTableIter iterator;
    gpointer process;

    (void)user_data;
    g_hash_table_iter_init(&iterator, image_hiding_processes);
    while (g_hash_table_iter_next(&iterator, &process, NULL)) {
        if (kill((pid_t)GPOINTER_TO_INT(process), 0) < 0 && errno == ESRCH)
            g_hash_table_iter_remove(&iterator);
    }
    if (g_hash_table_size(image_hiding_processes) != 0) return G_SOURCE_CONTINUE;
    gtk_widget_set_visible(GTK_WIDGET(image_layer), TRUE);
    position_images();
    image_visibility_source = 0;
    return G_SOURCE_REMOVE;
}

static void set_image_visibility_for_process(long pid, gboolean hidden)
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
        image_visibility_source = g_timeout_add(250, recover_image_visibility, NULL);
    if (!hidden) position_images();
}

static void on_terminal_title_changed(VteTerminal *terminal, gpointer user_data)
{
    const char *title = vte_terminal_get_window_title(terminal);
    long pid;
    unsigned long long sequence;
    char extra;

    (void)user_data;
    if (title == NULL) {
        return;
    }
    if (g_str_has_prefix(title, "NIEVES_CLEAR_")) {
        clear_terminal_images();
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
    display_pending_image();
}

static gboolean receive_image(gint fd, GIOCondition condition, gpointer user_data)
{
    char path[4096];
    ssize_t length;
    struct sockaddr_un sender;
    socklen_t sender_length = sizeof(sender);
    long clear_pid;
    unsigned long long clear_sequence;
    char extra;

    (void)user_data;
    if ((condition & (G_IO_ERR | G_IO_HUP | G_IO_NVAL)) != 0) {
        return G_SOURCE_REMOVE;
    }
    length = recvfrom(fd, path, sizeof(path) - 1, 0,
                      (struct sockaddr *)&sender, &sender_length);
    if (length <= 0) {
        return G_SOURCE_CONTINUE;
    }
    path[length] = '\0';
    if (sscanf(path, "IMAGE_HIDE_%ld%c", &clear_pid, &extra) == 1) {
        set_image_visibility_for_process(clear_pid, TRUE);
        return G_SOURCE_CONTINUE;
    }
    if (sscanf(path, "IMAGE_SHOW_%ld%c", &clear_pid, &extra) == 1) {
        set_image_visibility_for_process(clear_pid, FALSE);
        return G_SOURCE_CONTINUE;
    }
    if (g_str_has_prefix(path, "PROFILE_")) {
        const char *profile = path + strlen("PROFILE_");
        PreferencesState *state = g_object_get_data(G_OBJECT(image_terminal), "preferences-state");

        if (state != NULL && theme_activate_profile(profile)) {
            GtkRoot *root = gtk_widget_get_root(GTK_WIDGET(image_terminal));

            theme_load(&state->theme, "theme.conf");
            g_free(state->profile);
            state->profile = strcmp(profile, "default") == 0 || strcmp(profile, "config") == 0
                ? NULL : g_strdup(profile);
            app_apply_terminal_theme(image_terminal, &state->theme);
            if (GTK_IS_WINDOW(root)) {
                app_apply_window_opacity(GTK_WINDOW(root), &state->theme);
                gtk_window_set_default_size(GTK_WINDOW(root), state->theme.window_width, state->theme.window_height);
            }
        }
        return G_SOURCE_CONTINUE;
    }
    if (sscanf(path, "CLEAR_%ld_%llu%c", &clear_pid, &clear_sequence, &extra) == 2) {
        gboolean preserve_marker = marker_received && marker_pid == clear_pid &&
                                   marker_sequence > clear_sequence;

        clear_terminal_images();
        marker_received = preserve_marker;
        last_clear_pid = clear_pid;
        last_clear_sequence = clear_sequence;
        return G_SOURCE_CONTINUE;
    }
    if (strcmp(path, "CLEAR") == 0) {
        int acknowledged = 1;

        clear_terminal_images();
        sendto(fd, &acknowledged, sizeof(acknowledged), 0,
             (struct sockaddr *)&sender, sender_length);
        return G_SOURCE_CONTINUE;
    }
    g_free(pending_image_path);
    pending_image_path = g_strdup(path);
    pending_sender = sender;
    pending_sender_length = sender_length;
    display_pending_image();
    return G_SOURCE_CONTINUE;
}

static gboolean setup_image_socket(void)
{
    struct sockaddr_un address = {0};
    int length;

    image_socket_fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (image_socket_fd < 0) {
        return FALSE;
    }
    length = snprintf(image_socket_path, sizeof(image_socket_path),
                      "/tmp/nieves-icat-%lu-%ld.sock",
                      (unsigned long)getuid(), (long)getpid());
    if (length < 0 || (size_t)length >= sizeof(image_socket_path)) {
        close(image_socket_fd);
        image_socket_fd = -1;
        image_socket_path[0] = '\0';
        return FALSE;
    }
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path, image_socket_path, (size_t)length + 1);
    unlink(image_socket_path);
    if (bind(image_socket_fd, (struct sockaddr *)&address, sizeof(address)) != 0) {
        close(image_socket_fd);
        image_socket_fd = -1;
        image_socket_path[0] = '\0';
        return FALSE;
    }
    image_socket_source = g_unix_fd_add(image_socket_fd, G_IO_IN, receive_image, NULL);
    return image_socket_source != 0;
}

static gboolean on_window_close_request(GtkWindow *window, gpointer user_data)
{
    GtkWidget *popover = g_object_get_data(G_OBJECT(window), "terminal-menu");

    (void)user_data;
    if (popover != NULL && gtk_widget_get_parent(popover) != NULL) {
        gtk_popover_popdown(GTK_POPOVER(popover));
        gtk_widget_unparent(popover);
        g_object_set_data(G_OBJECT(window), "terminal-menu", NULL);
    }
    return FALSE;
}

static void on_window_destroy(GtkWidget *window, gpointer user_data)
{
    (void)window;
    (void)user_data;
    g_list_free_full(terminal_images, g_free);
    terminal_images = NULL;
    if (image_visibility_source != 0) {
        g_source_remove(image_visibility_source);
        image_visibility_source = 0;
    }
    g_clear_pointer(&image_hiding_processes, g_hash_table_unref);
    g_clear_pointer(&pending_image_path, g_free);
    if (image_socket_source != 0) {
        g_source_remove(image_socket_source);
        image_socket_source = 0;
    }
    if (image_socket_fd >= 0) {
        close(image_socket_fd);
        image_socket_fd = -1;
    }
    if (image_socket_path[0] != '\0') {
        unlink(image_socket_path);
        image_socket_path[0] = '\0';
    }
}

static void on_child_exited(VteTerminal *terminal, int status, gpointer user_data)
{
    GtkWindow *window = GTK_WINDOW(user_data);

    (void)terminal;
    (void)status;
    gtk_window_close(window);
}

static void on_spawn_complete(VteTerminal *terminal, GPid child_pid,
                              GError *error, gpointer user_data)
{
    (void)terminal;
    (void)user_data;

    if (error != NULL) {
        g_printerr("No se pudo iniciar la shell de Nieves: %s\n", error->message);
        g_error_free(error);
        return;
    }
    g_spawn_close_pid(child_pid);
}

static void on_window_map(GtkWidget *window, gpointer user_data)
{
    PreferencesState *state = g_object_get_data(G_OBJECT(window), "preferences-state");

    (void)user_data;
    app_set_window_icon(GTK_WINDOW(window));
    if (state != NULL) app_apply_window_opacity(GTK_WINDOW(window), &state->theme);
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

static void activate(GtkApplication *application, gpointer user_data)
{
    GtkWidget *window;
    GtkWidget *terminal_widget;
    GtkWidget *overlay;
    GtkWidget *content;
    GtkEventController *key_controller;
    VteTerminal *terminal;
    gboolean supports_sixel;
    PreferencesState *preferences_state;
    char *shell_path;
    char *working_directory;
    char *command[2];
    char **environment;

    (void)user_data;

    window = gtk_application_window_new(application);
    preferences_state = g_new0(PreferencesState, 1);
    if (g_getenv("NIEVES_PROFILE") != NULL && g_getenv("NIEVES_PROFILE")[0] != '\0' &&
        strcmp(g_getenv("NIEVES_PROFILE"), "default") != 0 &&
        strcmp(g_getenv("NIEVES_PROFILE"), "config") != 0)
        preferences_state->profile = g_strdup(g_getenv("NIEVES_PROFILE"));
    g_object_set_data_full(G_OBJECT(window), "preferences-state", preferences_state, free_preferences_state);
    terminal_widget = vte_terminal_new();
    g_object_set_data(G_OBJECT(terminal_widget), "preferences-state", preferences_state);
    terminal = VTE_TERMINAL(terminal_widget);
    key_controller = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(key_controller, GTK_PHASE_CAPTURE);
    g_signal_connect(key_controller, "key-pressed", G_CALLBACK(on_terminal_key_pressed), terminal);
    gtk_widget_add_controller(terminal_widget, key_controller);
    g_object_set_data(G_OBJECT(window), "terminal-menu", setup_terminal_menu(terminal));
    supports_sixel = (vte_get_feature_flags() & VTE_FEATURE_FLAG_SIXEL) != 0;
    vte_terminal_set_enable_sixel(terminal, supports_sixel);
    app_initialize_terminal(GTK_WINDOW(window), terminal, &preferences_state->theme);
    overlay = gtk_overlay_new();
    gtk_overlay_set_child(GTK_OVERLAY(overlay), terminal_widget);
    image_terminal = terminal;
    image_layer = GTK_FIXED(gtk_fixed_new());
    gtk_widget_set_can_target(GTK_WIDGET(image_layer), FALSE);
    gtk_widget_set_overflow(GTK_WIDGET(image_layer), GTK_OVERFLOW_HIDDEN);
    gtk_widget_set_halign(GTK_WIDGET(image_layer), GTK_ALIGN_FILL);
    gtk_widget_set_valign(GTK_WIDGET(image_layer), GTK_ALIGN_FILL);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), GTK_WIDGET(image_layer));
    content = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(content), setup_terminal_search(terminal));
    gtk_widget_set_vexpand(overlay, TRUE);
    gtk_box_append(GTK_BOX(content), overlay);
    gtk_window_set_child(GTK_WINDOW(window), content);
    g_signal_connect(terminal, "char-size-changed", G_CALLBACK(on_char_size_changed), NULL);
    g_signal_connect(terminal, "contents-changed", G_CALLBACK(on_image_contents_changed), NULL);
    g_signal_connect(window, "map", G_CALLBACK(on_window_map), NULL);
    g_signal_connect(window, "close-request", G_CALLBACK(on_window_close_request), NULL);
    g_signal_connect(window, "destroy", G_CALLBACK(on_window_destroy), NULL);
    g_signal_connect(terminal, "window-title-changed", G_CALLBACK(on_terminal_title_changed), NULL);
    g_signal_connect(gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(terminal)),
                     "value-changed", G_CALLBACK(on_scroll_changed), NULL);
    g_signal_connect(terminal, "child-exited", G_CALLBACK(on_child_exited), window);

    shell_path = find_shell_path();
    if (shell_path == NULL) {
        g_printerr("No se pudo localizar el ejecutable de la shell.\n");
        on_window_close_request(GTK_WINDOW(window), NULL);
        gtk_window_destroy(GTK_WINDOW(window));
        return;
    }
    working_directory = g_get_current_dir();
    command[0] = shell_path;
    command[1] = NULL;
    g_setenv("NIEVES_VTE_SIXEL", supports_sixel ? "1" : "0", TRUE);
    if (setup_image_socket()) {
        g_setenv("NIEVES_IMAGE_SOCKET", image_socket_path, TRUE);
    } else {
        g_unsetenv("NIEVES_IMAGE_SOCKET");
        g_warning("No se pudo iniciar el canal de imágenes de Nieves.");
    }
    environment = g_get_environ();
    gtk_window_present(GTK_WINDOW(window));
    vte_terminal_spawn_async(terminal, VTE_PTY_DEFAULT, working_directory,
                             command, environment, G_SPAWN_DEFAULT, NULL, NULL, NULL,
                             -1, NULL, on_spawn_complete, NULL);
    g_strfreev(environment);
    g_free(working_directory);
    g_free(shell_path);

    gtk_widget_grab_focus(terminal_widget);
}

int main(int argc, char **argv)
{
    GtkApplication *application;
    int status;
    int option_status = theme_profile_options(argc, argv);

    if (option_status < 0) return 1;
    if (option_status == 1) return 0;
    if (option_status == 0) argc = 1;

    application = gtk_application_new("dev.nieves.terminal", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(application, "activate", G_CALLBACK(activate), NULL);
    status = g_application_run(G_APPLICATION(application), argc, argv);
    g_object_unref(application);
    return status;
}