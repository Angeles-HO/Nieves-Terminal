#define _GNU_SOURCE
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
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

typedef struct {
    GtkWidget *picture;
    glong row;
    glong column;
    int rows;
} TerminalImage;

typedef struct {
    GtkFixed *layer;
    VteTerminal *terminal;
    GList *images;
    glong history_origin;
    GHashTable *hiding_processes;
    guint visibility_source;
    char *pending_path;
    struct sockaddr_un pending_sender;
    socklen_t pending_sender_length;
    gboolean marker_received;
    glong marker_row;
    glong marker_column;
    long marker_pid;
    unsigned long long marker_sequence;
    long last_clear_pid;
    unsigned long long last_clear_sequence;
    char socket_path[sizeof(((struct sockaddr_un *)0)->sun_path)];
    int socket_fd;
    guint socket_source;
    GtkWindow *window;
    GtkWidget *page;
    GtkWidget *popover;
    GtkNotebook *notebook;
    GPid child_pid;
    gboolean closing;
} ImageSession;

static ImageSession default_session = {.socket_fd = -1};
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
#define image_socket_path (session->socket_path)
#define image_socket_fd (session->socket_fd)
#define image_socket_source (session->socket_source)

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
static void focus_tab_group(GtkWindow *window, gboolean right);
static void set_active_group(GtkWindow *window, GtkNotebook *notebook);
static void set_group_split_drop(GtkNotebook *notebook, gboolean enabled);

static GtkNotebook *window_notebook(GtkWindow *window, gboolean right)
{
    GtkWidget *child = gtk_window_get_child(window);
    if (GTK_IS_NOTEBOOK(child)) return right ? NULL : GTK_NOTEBOOK(child);
    if (GTK_IS_PANED(child)) {
        GtkWidget *group = right ? gtk_paned_get_end_child(GTK_PANED(child)) : gtk_paned_get_start_child(GTK_PANED(child));
        return GTK_IS_NOTEBOOK(group) ? GTK_NOTEBOOK(group) : NULL;
    }
    return NULL;
}

static GtkNotebook *active_notebook(GtkWindow *window)
{
    GtkNotebook *active = g_object_get_data(G_OBJECT(window), "nieves-active-notebook");
    GtkNotebook *left = window_notebook(window, FALSE), *right = window_notebook(window, TRUE);
    return active != NULL && (active == left || active == right) ? active : left;
}

static guint window_tab_count(GtkWindow *window)
{
    GtkNotebook *left = window_notebook(window, FALSE), *right = window_notebook(window, TRUE);
    return (left ? gtk_notebook_get_n_pages(left) : 0) + (right ? gtk_notebook_get_n_pages(right) : 0);
}

static void reconcile_tab_groups(GtkWindow *window)
{
    GtkWidget *child = gtk_window_get_child(window);
    GtkNotebook *left = window_notebook(window, FALSE), *right = window_notebook(window, TRUE);
    GtkNotebook *remaining;
    if (!GTK_IS_PANED(child) || left == NULL || right == NULL) return;
    if (gtk_notebook_get_n_pages(left) > 0 && gtk_notebook_get_n_pages(right) > 0) return;
    if (gtk_widget_get_width(child) > 1 && gtk_paned_get_position(GTK_PANED(child)) > 0) {
        double *ratio = g_new(double, 1);
        *ratio = (double)gtk_paned_get_position(GTK_PANED(child)) / gtk_widget_get_width(child);
        g_object_set_data_full(G_OBJECT(window), "nieves-split-ratio", ratio, g_free);
    }
    remaining = gtk_notebook_get_n_pages(left) > 0 ? left : right;
    g_object_ref(remaining);
    if (remaining == left) gtk_paned_set_start_child(GTK_PANED(child), NULL);
    else gtk_paned_set_end_child(GTK_PANED(child), NULL);
    gtk_window_set_child(window, NULL);
    gtk_window_set_child(window, GTK_WIDGET(remaining));
    set_active_group(window, remaining);
    gtk_widget_set_size_request(GTK_WIDGET(remaining), -1, -1);
    gtk_notebook_set_show_tabs(remaining, gtk_notebook_get_n_pages(remaining) > 1);
    set_group_split_drop(remaining, TRUE);
    g_object_unref(remaining);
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
        if (keyval == GDK_KEY_Left || keyval == GDK_KEY_Right) {
            focus_tab_group(GTK_WINDOW(user_data), keyval == GDK_KEY_Right);
            return TRUE;
        }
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
                if (active != NULL) gtk_widget_grab_focus(GTK_WIDGET(active->terminal));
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
        {.name = "new-tab", .activate = on_terminal_action},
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
    g_menu_append(menu, "Nueva pestaña", "nieves.new-tab");
    g_menu_append(menu, "Nueva ventana", "nieves.new-window");
    g_menu_append(menu, "Preferencias", "nieves.preferences");
    g_menu_append(menu, "Cerrar pestaña", "nieves.close");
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

static void on_image_contents_changed(VteTerminal *terminal, gpointer user_data)
{
    (void)terminal;
    position_images(user_data != NULL ? user_data : &default_session);
}

static void on_char_size_changed(VteTerminal *terminal, guint width, guint height, gpointer user_data)
{
    (void)terminal;
    (void)width;
    (void)height;
    position_images(user_data != NULL ? user_data : &default_session);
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
    position_images(session);

reply:
    sendto(image_socket_fd, &rows, sizeof(rows), 0,
           (struct sockaddr *)&pending_sender, pending_sender_length);
    g_clear_pointer(&pending_image_path, g_free);
    marker_received = FALSE;
}

static void clear_terminal_images(ImageSession *session)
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
    if (g_str_has_prefix(title, "NIEVES_CLEAR_")) {
        clear_terminal_images(session);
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
static void add_terminal_tab_in_group(GtkWindow *window, GtkNotebook *notebook, const char *directory);

static gboolean open_requested_tab(ImageSession *session, const char *directory, uid_t sender_uid)
{
    if (sender_uid != getuid() || session->closing || session->window == NULL ||
        !g_path_is_absolute(directory) || !g_file_test(directory, G_FILE_TEST_IS_DIR) || access(directory, X_OK) != 0)
        return FALSE;
    add_terminal_tab_in_group(session->window, session->notebook, directory);
    return TRUE;
}

static gboolean receive_image(gint fd, GIOCondition condition, gpointer user_data)
{
    ImageSession *session = user_data != NULL ? user_data : &default_session;
    char path[4096];
    union { struct cmsghdr alignment; char bytes[CMSG_SPACE(sizeof(int) * 16) + CMSG_SPACE(sizeof(struct ucred))]; } control = {0};
    ssize_t length;
    struct sockaddr_un sender = {0};
    struct iovec payload = {path, sizeof(path) - 1};
    struct msghdr message = {0};
    int descriptors[16];
    guint descriptor_count = 0;
    uid_t sender_uid = (uid_t)-1;
    socklen_t sender_length;
    long clear_pid;
    unsigned long long clear_sequence;
    char extra;

    if ((condition & (G_IO_ERR | G_IO_HUP | G_IO_NVAL)) != 0) {
        return G_SOURCE_REMOVE;
    }
    message.msg_name = &sender;
    message.msg_namelen = sizeof(sender);
    message.msg_iov = &payload;
    message.msg_iovlen = 1;
    message.msg_control = control.bytes;
    message.msg_controllen = sizeof(control.bytes);
    length = recvmsg(fd, &message, MSG_CMSG_CLOEXEC);
    if (length < 0) {
        return G_SOURCE_CONTINUE;
    }
    sender_length = message.msg_namelen;
    for (struct cmsghdr *header = CMSG_FIRSTHDR(&message); header != NULL; header = CMSG_NXTHDR(&message, header)) {
        if (header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_CREDENTIALS &&
            header->cmsg_len == CMSG_LEN(sizeof(struct ucred))) {
            struct ucred credentials;
            memcpy(&credentials, CMSG_DATA(header), sizeof(credentials));
            sender_uid = credentials.uid;
        }
        if (header->cmsg_level == SOL_SOCKET && header->cmsg_type == SCM_RIGHTS && header->cmsg_len >= CMSG_LEN(0)) {
            size_t count = (header->cmsg_len - CMSG_LEN(0)) / sizeof(int);
            for (size_t index = 0; index < count && descriptor_count < G_N_ELEMENTS(descriptors); index++)
                memcpy(&descriptors[descriptor_count++], CMSG_DATA(header) + index * sizeof(int), sizeof(int));
        }
    }
    if (length == 0 || message.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) {
        for (guint index = 0; index < descriptor_count; index++) close(descriptors[index]);
        return G_SOURCE_CONTINUE;
    }
    path[length] = '\0';
    if (g_str_has_prefix(path, "OPEN_TAB:")) {
        int acknowledged = descriptor_count == 0 && strlen(path) == (size_t)length &&
                           open_requested_tab(session, path + strlen("OPEN_TAB:"), sender_uid);
        for (guint index = 0; index < descriptor_count; index++) close(descriptors[index]);
        sendto(fd, &acknowledged, sizeof(acknowledged), MSG_DONTWAIT,
               (struct sockaddr *)&sender, sender_length);
        return G_SOURCE_CONTINUE;
    }
    if (strcmp(path, "CLIPBOARD") == 0) {
        int acknowledged = descriptor_count == 1 && receive_clipboard(session, descriptors[0]);
        for (guint index = 0; index < descriptor_count; index++) close(descriptors[index]);
        sendto(fd, &acknowledged, sizeof(acknowledged), MSG_DONTWAIT,
               (struct sockaddr *)&sender, sender_length);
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

        clear_terminal_images(session);
        marker_received = preserve_marker;
        last_clear_pid = clear_pid;
        last_clear_sequence = clear_sequence;
        return G_SOURCE_CONTINUE;
    }
    if (strcmp(path, "CLEAR") == 0) {
        int acknowledged = 1;

        clear_terminal_images(session);
        sendto(fd, &acknowledged, sizeof(acknowledged), 0,
             (struct sockaddr *)&sender, sender_length);
        return G_SOURCE_CONTINUE;
    }
    g_free(pending_image_path);
    pending_image_path = g_strdup(path);
    pending_sender = sender;
    pending_sender_length = sender_length;
    display_pending_image(session);
    return G_SOURCE_CONTINUE;
}

static gboolean setup_image_socket(ImageSession *session)
{
    struct sockaddr_un address = {0};
    int length, passcred = 1;
    static guint serial;

    image_socket_fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (image_socket_fd < 0) {
        return FALSE;
    }
    if (setsockopt(image_socket_fd, SOL_SOCKET, SO_PASSCRED, &passcred, sizeof(passcred)) != 0) {
        close(image_socket_fd);
        image_socket_fd = -1;
        return FALSE;
    }
    length = snprintf(image_socket_path, sizeof(image_socket_path),
                      "/tmp/nieves-icat-%lu-%ld-%u.sock",
                      (unsigned long)getuid(), (long)getpid(), ++serial);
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
    image_socket_source = g_unix_fd_add(image_socket_fd, G_IO_IN, receive_image, session);
    return image_socket_source != 0;
}

static void release_image_channel(ImageSession *session)
{
    if (image_visibility_source != 0) {
        g_source_remove(image_visibility_source);
        image_visibility_source = 0;
    }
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

static void close_terminal_session(ImageSession *session)
{
    session->closing = TRUE;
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
    GtkNotebook *groups[] = {window_notebook(window, FALSE), window_notebook(window, TRUE)};
    GtkWidget *dialog;
    gboolean active = FALSE;
    (void)user_data;
    dialog = g_object_get_data(G_OBJECT(window), "nieves-confirm-close");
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
    if (image_terminal != NULL) {
        g_signal_handlers_disconnect_by_data(image_terminal, session);
        g_signal_handlers_disconnect_by_data(gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(image_terminal)), session);
    }
    if (session->popover != NULL && gtk_widget_get_parent(session->popover) != NULL)
        gtk_widget_unparent(session->popover);
    g_list_free_full(terminal_images, g_free);
    terminal_images = NULL;
    release_image_channel(session);
    g_clear_pointer(&image_hiding_processes, g_hash_table_unref);
    g_clear_pointer(&pending_image_path, g_free);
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
    (void)terminal;

    if (error != NULL) {
        char *message = g_strdup_printf("No se pudo iniciar la shell de Nieves: %s\r\n", error->message);
        g_printerr("No se pudo iniciar la shell de Nieves: %s\n", error->message);
        if (!session->closing) vte_terminal_feed(terminal, message, -1);
        g_free(message);
    } else {
        session->child_pid = child_pid;
        if (session->closing) kill(child_pid, SIGHUP);
        g_spawn_close_pid(child_pid);
    }
    g_object_unref(page);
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
    if (session != NULL && session->child_pid > 0) {
        char *path = g_strdup_printf("/proc/%ld/cwd", (long)session->child_pid);
        directory = g_file_read_link(path, NULL);
        g_free(path);
        if (directory != NULL && !g_file_test(directory, G_FILE_TEST_IS_DIR))
            g_clear_pointer(&directory, g_free);
    }
    return directory != NULL ? directory : g_get_current_dir();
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
    GtkNotebook *groups[] = {window_notebook(window, FALSE), window_notebook(window, TRUE)};
    g_object_set_data(G_OBJECT(window), "nieves-active-notebook", notebook);
    for (guint group = 0; group < G_N_ELEMENTS(groups); group++) {
        if (groups[group] == NULL) continue;
        for (int index = 0; index < gtk_notebook_get_n_pages(groups[group]); index++) {
            GtkWidget *page = gtk_notebook_get_nth_page(groups[group], index);
            GtkWidget *label = gtk_notebook_get_tab_label(groups[group], page);
            if (label == NULL) continue;
            if (groups[1] != NULL && groups[group] != notebook && index == gtk_notebook_get_current_page(groups[group]))
                gtk_widget_add_css_class(label, "dim-label");
            else gtk_widget_remove_css_class(label, "dim-label");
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
    gtk_widget_add_controller(GTK_WIDGET(session->terminal), focus);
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
    if (source == NULL || source->window != window || source->notebook == NULL ||
        window_notebook(source->window, TRUE) != NULL || gtk_notebook_get_n_pages(source->notebook) < 2)
        return NULL;
    return source;
}

static GdkDragAction split_drop_motion(GtkDropTarget *target, double x, double y, gpointer user_data)
{
    ImageSession *session = user_data;
    GtkWindow *window = session->window;
    GtkWidget *overlay = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target));
    GtkWidget *indicator = overlay != NULL ? g_object_get_data(G_OBJECT(overlay), "nieves-split-indicator") : NULL;
    GtkNotebook *left = window_notebook(window, FALSE);
    gboolean pending = gtk_drop_target_get_value(target) == NULL;
    gboolean valid = split_drop_session(target, window) != NULL ||
                     (pending && left != NULL && window_notebook(window, TRUE) == NULL &&
                      gtk_notebook_get_n_pages(left) >= 2);
    if (overlay == NULL || indicator == NULL) return 0;
    int width = gtk_widget_get_width(overlay);
    gtk_widget_set_size_request(indicator, MAX(width / 2, 1), -1);
    gtk_widget_set_visible(indicator, valid);
    return valid && x >= width / 2.0 && y >= 0 && y < gtk_widget_get_height(overlay) ? GDK_ACTION_MOVE : 0;
}

static void split_drop_leave(GtkDropTarget *target, gpointer user_data)
{
    ImageSession *destination = user_data;
    GtkWindow *window = destination->window;
    GtkNotebook *groups[] = {window_notebook(window, FALSE), window_notebook(window, TRUE)};
    (void)target;
    for (guint group = 0; group < G_N_ELEMENTS(groups); group++) {
        if (groups[group] == NULL) continue;
        for (int index = 0; index < gtk_notebook_get_n_pages(groups[group]); index++) {
            GtkWidget *page = gtk_notebook_get_nth_page(groups[group], index);
            ImageSession *session = g_object_get_data(G_OBJECT(page), "nieves-session");
            GtkWidget *overlay = session != NULL ? gtk_widget_get_parent(GTK_WIDGET(session->layer)) : NULL;
            GtkWidget *indicator = overlay != NULL ? g_object_get_data(G_OBJECT(overlay), "nieves-split-indicator") : NULL;
            if (indicator != NULL) gtk_widget_set_visible(indicator, FALSE);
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

static gboolean finish_split_drag(gpointer data)
{
    GtkWidget *page = data;
    ImageSession *session = g_object_get_data(G_OBJECT(page), "nieves-session");
    GdkDrop *drop = g_object_get_data(G_OBJECT(page), "nieves-finished-drop");
    if (session != NULL && drop != NULL && gtk_widget_get_root(page) == GTK_ROOT(session->window)) {
        clear_finished_drop(GTK_WIDGET(session->window), drop);
        move_session_to_other_group(session);
    }
    g_object_set_data(G_OBJECT(page), "nieves-finished-drop", NULL);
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
    (void)value;
    split_drop_leave(target, user_data);
    if (source == NULL || drag == NULL || overlay == NULL || x < gtk_widget_get_width(overlay) / 2.0 ||
        y < 0 || y >= gtk_widget_get_height(overlay)) return FALSE;
    g_object_set_data_full(G_OBJECT(source->page), "nieves-finished-drop", g_object_ref(drop), g_object_unref);
    g_signal_connect_object(drag, "dnd-finished", G_CALLBACK(on_split_drag_finished), source->page, G_CONNECT_AFTER);
    return TRUE;
}

static void setup_split_indicator(GtkWidget *overlay)
{
    GtkWidget *indicator = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(indicator, "nieves-split-indicator");
    gtk_widget_set_opacity(indicator, 0.3);
    gtk_widget_set_halign(indicator, GTK_ALIGN_END);
    gtk_widget_set_valign(indicator, GTK_ALIGN_FILL);
    gtk_widget_set_can_target(indicator, FALSE);
    gtk_widget_set_visible(indicator, FALSE);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), indicator);
    g_object_set_data(G_OBJECT(overlay), "nieves-split-indicator", indicator);
}

static void setup_split_drop(GtkWidget *overlay, ImageSession *session)
{
    if (window_notebook(session->window, TRUE) != NULL) return;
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
        GtkWidget *overlay = session != NULL ? gtk_widget_get_parent(GTK_WIDGET(session->layer)) : NULL;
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

static void on_tab_menu_pressed(GtkGestureClick *gesture, int count, double x, double y, gpointer user_data)
{
    ImageSession *session = user_data;
    GtkWidget *label = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));
    GtkWidget *popover = gtk_popover_new();
    GtkWidget *button = gtk_button_new_with_label(session->notebook == window_notebook(session->window, TRUE) ? "Mover a la izquierda" : "Mover a la derecha");
    GdkRectangle rectangle = {(int)x, (int)y, 1, 1};
    (void)count;
    gtk_widget_set_sensitive(button, window_notebook(session->window, TRUE) != NULL ||
                                    gtk_notebook_get_n_pages(session->notebook) > 1);
    gtk_popover_set_child(GTK_POPOVER(popover), button);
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
    gtk_box_append(GTK_BOX(label), gtk_label_new("Terminal"));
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
    if (g_object_get_data(G_OBJECT(window), "nieves-closing-window") == NULL)
        reconcile_tab_groups(window);
    return G_SOURCE_REMOVE;
}

static void on_notebook_switch_page(GtkNotebook *notebook, GtkWidget *page, guint page_number, gpointer user_data)
{
    GtkWindow *window = user_data;
    (void)page;
    (void)page_number;
    if (notebook == window_notebook(window, FALSE) || notebook == window_notebook(window, TRUE))
        set_active_group(window, notebook);
}

static void on_notebook_pages_changed(GtkNotebook *notebook, GtkWidget *page, guint page_number, gpointer user_data)
{
    ImageSession *session = g_object_get_data(G_OBJECT(page), "nieves-session");
    GtkWindow *window = user_data;
    if (session != NULL && gtk_notebook_page_num(notebook, page) >= 0) {
        session->notebook = notebook;
        gtk_notebook_set_tab_reorderable(notebook, page, TRUE);
        gtk_notebook_set_tab_detachable(notebook, page, TRUE);
    } else if (window_notebook(window, TRUE) != NULL && gtk_notebook_get_n_pages(notebook) == 0 &&
               g_object_get_data(G_OBJECT(window), "nieves-closing-window") == NULL) {
        g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, reconcile_groups_idle, g_object_ref(window), g_object_unref);
    }
    (void)page_number;
    gtk_notebook_set_show_tabs(notebook, window_notebook(window, TRUE) != NULL || gtk_notebook_get_n_pages(notebook) > 1);
}

static GtkNotebook *create_tab_group(GtkWindow *window)
{
    GtkNotebook *notebook = GTK_NOTEBOOK(gtk_notebook_new());
    GtkWidget *actions = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    GtkWidget *new_tab = search_button("list-add-symbolic", "Nueva pestaña");
    GtkWidget *new_window = search_button("window-new-symbolic", "Nueva ventana");
    const char *group = g_object_get_data(G_OBJECT(window), "nieves-group-name");
    if (group == NULL) {
        char *name = g_strdup_printf("nieves-%p", (void *)window);
        g_object_set_data_full(G_OBJECT(window), "nieves-group-name", name, g_free);
        group = name;
    }
    gtk_notebook_set_group_name(notebook, group);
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
    gtk_notebook_set_action_widget(notebook, actions, GTK_PACK_END);
    g_signal_connect(new_tab, "clicked", G_CALLBACK(new_tab_clicked), window);
    g_signal_connect(new_window, "clicked", G_CALLBACK(new_window_clicked), window);
    g_signal_connect(notebook, "page-added", G_CALLBACK(on_notebook_pages_changed), window);
    g_signal_connect(notebook, "page-removed", G_CALLBACK(on_notebook_pages_changed), window);
    g_signal_connect_after(notebook, "switch-page", G_CALLBACK(on_notebook_switch_page), window);
    return notebook;
}

static GtkNotebook *create_split_group(GtkWindow *window)
{
    GtkNotebook *left = window_notebook(window, FALSE), *right;
    GtkWidget *paned;
    int width;
    if (left == NULL || window_notebook(window, TRUE) != NULL || gtk_notebook_get_n_pages(left) < 2) return NULL;
    width = gtk_widget_get_width(GTK_WIDGET(left));
    set_group_split_drop(left, FALSE);
    right = create_tab_group(window);
    paned = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
    g_object_ref(left);
    gtk_window_set_child(window, NULL);
    gtk_paned_set_start_child(GTK_PANED(paned), GTK_WIDGET(left));
    gtk_paned_set_end_child(GTK_PANED(paned), GTK_WIDGET(right));
    gtk_paned_set_shrink_start_child(GTK_PANED(paned), FALSE);
    gtk_paned_set_shrink_end_child(GTK_PANED(paned), FALSE);
    gtk_window_set_child(window, paned);
    {
        const double *ratio = g_object_get_data(G_OBJECT(window), "nieves-split-ratio");
        gtk_paned_set_position(GTK_PANED(paned), MAX((int)(width * (ratio != NULL ? *ratio : 0.5)), 1));
    }
    gtk_notebook_set_show_tabs(left, TRUE);
    gtk_notebook_set_show_tabs(right, TRUE);
    {
        ImageSession *active = active_session(window);
        int minimum = active != NULL ? MAX((int)vte_terminal_get_char_width(active->terminal), 1) * 20 : 160;
        gtk_widget_set_size_request(GTK_WIDGET(left), minimum, -1);
        gtk_widget_set_size_request(GTK_WIDGET(right), minimum, -1);
    }
    g_object_unref(left);
    return right;
}

static gboolean move_session_to_group(ImageSession *session, gboolean dragging)
{
    GtkWindow *window = session->window;
    GtkNotebook *source = session->notebook, *left = window_notebook(window, FALSE);
    GtkNotebook *right = window_notebook(window, TRUE), *target;
    GtkWidget *page = session->page, *label;
    int position;
    if (source == NULL || left == NULL) return FALSE;
    if (right == NULL) right = create_split_group(window);
    if (right == NULL) return FALSE;
    target = source == left ? right : left;
    position = gtk_notebook_page_num(source, page);
    if (position < 0) return FALSE;
    label = gtk_notebook_get_tab_label(source, page);
    g_object_ref(page);
    g_object_ref(label);
    if (dragging) gtk_notebook_detach_tab(source, page);
    else gtk_notebook_remove_page(source, position);
    position = gtk_notebook_append_page(target, page, label);
    gtk_notebook_set_current_page(target, position);
    set_active_group(window, target);
    gtk_widget_grab_focus(GTK_WIDGET(session->terminal));
    g_object_unref(label);
    g_object_unref(page);
    reconcile_tab_groups(window);
    return TRUE;
}

static gboolean move_session_to_other_group(ImageSession *session)
{
    return move_session_to_group(session, FALSE);
}

static void focus_tab_group(GtkWindow *window, gboolean right)
{
    GtkNotebook *notebook = window_notebook(window, right);
    GtkWidget *page;
    ImageSession *session;
    if (notebook == NULL) return;
    page = gtk_notebook_get_nth_page(notebook, gtk_notebook_get_current_page(notebook));
    session = page != NULL ? g_object_get_data(G_OBJECT(page), "nieves-session") : NULL;
    if (session == NULL) return;
    set_active_group(window, notebook);
    gtk_widget_grab_focus(GTK_WIDGET(session->terminal));
}

static void add_terminal_tab_in_group(GtkWindow *window, GtkNotebook *notebook, const char *directory)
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
    session->socket_fd = -1;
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
    vte_terminal_set_scrollback_lines(session->terminal, 10000);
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
    g_signal_connect(terminal_widget, "window-title-changed", G_CALLBACK(on_terminal_title_changed), session);
    g_signal_connect(terminal_widget, "child-exited", G_CALLBACK(on_child_exited), session);
    g_signal_connect(gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(terminal_widget)),
                     "value-changed", G_CALLBACK(on_scroll_changed), session);
    environment = g_environ_setenv(environment, "NIEVES_VTE_SIXEL", supports_sixel ? "1" : "0", TRUE);
    environment = g_environ_setenv(environment, "NIEVES_NATIVE_CLIPBOARD", "1", TRUE);
    if (state->profile != NULL) environment = g_environ_setenv(environment, "NIEVES_PROFILE", state->profile, TRUE);
    if (setup_image_socket(session)) environment = g_environ_setenv(environment, "NIEVES_IMAGE_SOCKET", image_socket_path, TRUE);
    else environment = g_environ_unsetenv(environment, "NIEVES_IMAGE_SOCKET");
    if (shell_path != NULL)
        vte_terminal_spawn_async(session->terminal, VTE_PTY_DEFAULT, directory, command, environment,
                                 G_SPAWN_DEFAULT, NULL, NULL, NULL, -1, NULL,
                                 on_spawn_complete, g_object_ref(content));
    else vte_terminal_feed(session->terminal, "No se pudo localizar la shell de Nieves.\r\n", -1);
    gtk_widget_grab_focus(terminal_widget);
    g_strfreev(environment);
    g_free(shell_path);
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

static void activate(GtkApplication *application, gpointer user_data)
{
    ImageSession *session = g_new0(ImageSession, 1);
    GtkWidget *window;
    GtkWidget *terminal_widget;
    GtkWidget *overlay;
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

    session->socket_fd = -1;
    window = gtk_application_window_new(application);
    if (g_object_get_data(G_OBJECT(application), "nieves-split-css") == NULL) {
        GtkCssProvider *provider = gtk_css_provider_new();
    #if GTK_CHECK_VERSION(4, 12, 0)
        gtk_css_provider_load_from_string(provider, ".nieves-split-indicator { background-color: #5b9ab1; }");
    #else
        gtk_css_provider_load_from_data(provider, ".nieves-split-indicator { background-color: #5b9ab1; }", -1);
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
    overlay = gtk_overlay_new();
    gtk_overlay_set_child(GTK_OVERLAY(overlay), terminal_widget);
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
    gtk_window_set_child(GTK_WINDOW(window), notebook);
    g_signal_connect(terminal, "char-size-changed", G_CALLBACK(on_char_size_changed), session);
    g_signal_connect(terminal, "contents-changed", G_CALLBACK(on_image_contents_changed), session);
    g_signal_connect(window, "map", G_CALLBACK(on_window_map), NULL);
    g_signal_connect(window, "close-request", G_CALLBACK(on_window_close_request), NULL);
    g_signal_connect(terminal, "window-title-changed", G_CALLBACK(on_terminal_title_changed), session);
    g_signal_connect(gtk_scrollable_get_vadjustment(GTK_SCROLLABLE(terminal)),
                     "value-changed", G_CALLBACK(on_scroll_changed), session);
    g_signal_connect(terminal, "child-exited", G_CALLBACK(on_child_exited), session);

    shell_path = find_shell_path();
    if (shell_path == NULL) {
        g_printerr("No se pudo localizar el ejecutable de la shell.\n");
        on_window_close_request(GTK_WINDOW(window), NULL);
        gtk_window_destroy(GTK_WINDOW(window));
        return;
    }
    working_directory = user_data != NULL ? g_strdup(user_data) : g_get_current_dir();
    command[0] = shell_path;
    command[1] = NULL;
    environment = g_get_environ();
    environment = g_environ_setenv(environment, "NIEVES_VTE_SIXEL", supports_sixel ? "1" : "0", TRUE);
    environment = g_environ_setenv(environment, "NIEVES_NATIVE_CLIPBOARD", "1", TRUE);
    if (setup_image_socket(session)) {
        environment = g_environ_setenv(environment, "NIEVES_IMAGE_SOCKET", image_socket_path, TRUE);
    } else {
        environment = g_environ_unsetenv(environment, "NIEVES_IMAGE_SOCKET");
        g_warning("No se pudo iniciar el canal de imágenes de Nieves.");
    }
    gtk_window_present(GTK_WINDOW(window));
    vte_terminal_spawn_async(terminal, VTE_PTY_DEFAULT, working_directory,
                             command, environment, G_SPAWN_DEFAULT, NULL, NULL, NULL,
                             -1, NULL, on_spawn_complete, g_object_ref(content));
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