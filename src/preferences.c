#include "preferences.h"

#include <stddef.h>
#include <string.h>

typedef struct Preferences Preferences;

typedef struct {
    Preferences *preferences;
    GtkWidget *color;
    GtkWidget *enabled;
    size_t offset;
    gboolean optional;
} ColorControl;

typedef struct {
    Preferences *preferences;
    GtkWidget *widget;
    size_t offset;
} ValueControl;

struct Preferences {
    GtkWindow *window;
    GtkWindow *parent;
    VteTerminal *terminal;
    VteTerminal *preview;
    PreferencesState *state;
    Theme draft;
    GtkWidget *profile;
    GtkWidget *font;
    GtkWidget *error;
    GtkPicture *wallpaper_preview;
    GtkWidget *wallpaper_file;
    GtkWidget *wallpaper_mode;
    ColorControl colors[16 + REQ_COLOR_COUNT];
    size_t color_count;
    ValueControl values[15];
    size_t value_count;
    gboolean updating;
    gboolean font_valid;
};

static void preview_color(GString *text, const char *color, int bold, const char *sample)
{
    if (color[0] != '\0') g_string_append_printf(text, "\033[%sm", theme_ansi_code(color));
    if (bold) g_string_append(text, "\033[1m");
    g_string_append(text, sample);
    g_string_append(text, "\033[0m");
}

static void refresh_preview(Preferences *preferences)
{
    Theme *theme = &preferences->draft;
    GString *text = g_string_new("\033[H\033[2J");

    if (preferences->state->preview_wallpaper != NULL) {
        if (!preferences->state->preview_wallpaper(preferences->wallpaper_preview, preferences->preview, theme)) {
            gtk_picture_set_paintable(preferences->wallpaper_preview, NULL);
            g_object_set_data(G_OBJECT(preferences->preview), "nieves-wallpaper-active", NULL);
            app_apply_terminal_theme(preferences->preview, theme);
        }
    }
    else app_apply_terminal_theme(preferences->preview, theme);
    gtk_widget_set_opacity(GTK_WIDGET(preferences->wallpaper_preview), (double)theme->window_opacity / 100.0);
    preview_color(text, theme->user_section_color, theme->user_section_bold, "usuario");
    preview_color(text, theme->arroba_section_color, 0, "@");
    preview_color(text, theme->host_section_color, theme->host_section_bold, "equipo");
    g_string_append_c(text, ':');
    preview_color(text, theme->directory_section_color, theme->directory_section_bold, "~/proyecto");
    preview_color(text, theme->symbol_section_color, theme->symbol_section_bold, "$ ");
    g_string_append(text, "ls\r\n");
    preview_color(text, theme->ls_directory_color, theme->ls_bold, "carpeta/  ");
    preview_color(text, theme->ls_file_color, theme->ls_bold, "archivo  ");
    preview_color(text, theme->ls_executable_color, theme->ls_bold, "programa\r\n");
    preview_color(text, theme->ls_symlink_color, theme->ls_bold, "enlace  ");
    preview_color(text, theme->ls_broken_symlink_color, theme->ls_bold, "roto  ");
    preview_color(text, theme->ls_archive_color, theme->ls_bold, "comprimido  ");
    preview_color(text, theme->ls_old_color, theme->ls_bold, "archivo.old\r\n");
    preview_color(text, theme->module_color, 0, "módulo  ");
    preview_color(text, theme->autocomplete_color, theme->autocomplete_bold, "sugerencia");
    vte_terminal_feed(preferences->preview, text->str, (gssize)text->len);
    g_string_free(text, TRUE);
}

static void color_changed(GtkWidget *widget, gpointer data)
{
    ColorControl *control = data;
    Preferences *preferences = control->preferences;
    char *destination = (char *)&preferences->draft + control->offset;
    GdkRGBA color;
    size_t capacity = control->offset == offsetof(Theme, terminal_foreground) ||
                      control->offset == offsetof(Theme, terminal_background)
                      ? THEME_TEXT_LENGTH : THEME_COLOR_LENGTH;

    (void)widget;
    if (preferences->updating) return;
    if (control->optional && !gtk_check_button_get_active(GTK_CHECK_BUTTON(control->enabled))) {
        destination[0] = '\0';
        gtk_widget_set_sensitive(control->color, FALSE);
    } else {
        gtk_widget_set_sensitive(control->color, TRUE);
    #if GTK_CHECK_VERSION(4, 10, 0)
        color = *gtk_color_dialog_button_get_rgba(GTK_COLOR_DIALOG_BUTTON(control->color));
    #else
        gtk_color_chooser_get_rgba(GTK_COLOR_CHOOSER(control->color), &color);
    #endif
        g_snprintf(destination, capacity, "#%02x%02x%02x",
                   (unsigned int)(color.red * 255.0 + 0.5),
                   (unsigned int)(color.green * 255.0 + 0.5),
                   (unsigned int)(color.blue * 255.0 + 0.5));
    }
    refresh_preview(preferences);
}

static void value_changed(GtkWidget *widget, gpointer data)
{
    ValueControl *control = data;
    int *destination = (int *)((char *)&control->preferences->draft + control->offset);

    if (control->preferences->updating) return;
    if (GTK_IS_CHECK_BUTTON(widget))
        *destination = gtk_check_button_get_active(GTK_CHECK_BUTTON(widget));
    else
        *destination = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(widget));
    refresh_preview(control->preferences);
}

static const char *const wallpaper_modes[] = {"fill", "fit", "center", "tile", NULL};

static void wallpaper_file_label(Preferences *preferences)
{
    char *label = *preferences->draft.wallpaper_path ? g_filename_display_basename(preferences->draft.wallpaper_path) : NULL;
    gtk_button_set_label(GTK_BUTTON(preferences->wallpaper_file), label != NULL ? label : "Seleccionar archivo");
    gtk_widget_set_tooltip_text(preferences->wallpaper_file, preferences->draft.wallpaper_path);
    g_free(label);
    if (preferences->draft.tab_opacity < 0) {
        for (size_t index = 0; index < preferences->value_count; index++) {
            ValueControl *control = &preferences->values[index];
            if (control->offset == offsetof(Theme, tab_opacity)) {
                gboolean updating = preferences->updating;
                preferences->updating = TRUE;
                gtk_spin_button_set_value(GTK_SPIN_BUTTON(control->widget), *preferences->draft.wallpaper_path ? 0 : 100);
                preferences->updating = updating;
                break;
            }
        }
    }
}

static void wallpaper_mode_changed(GObject *object, GParamSpec *specification, gpointer data)
{
    Preferences *preferences = data;
    guint selected = gtk_drop_down_get_selected(GTK_DROP_DOWN(object));
    (void)specification;
    if (preferences->updating || selected >= G_N_ELEMENTS(wallpaper_modes) - 1) return;
    g_strlcpy(preferences->draft.wallpaper_mode, wallpaper_modes[selected], sizeof(preferences->draft.wallpaper_mode));
    refresh_preview(preferences);
}

static void wallpaper_file_selected(GtkWindow *window, GFile *file)
{
    Preferences *preferences = g_object_get_data(G_OBJECT(window), "preferences");
    if (preferences != NULL && file != NULL && gtk_widget_get_visible(GTK_WIDGET(window))) {
        char *path = file != NULL ? g_file_get_path(file) : NULL;
        if (path != NULL && g_utf8_validate(path, -1, NULL) && strlen(path) < sizeof(preferences->draft.wallpaper_path) && strpbrk(path, "\r\n") == NULL) {
            g_strlcpy(preferences->draft.wallpaper_path, path, sizeof(preferences->draft.wallpaper_path));
            wallpaper_file_label(preferences);
            refresh_preview(preferences);
        }
        g_free(path);
    }
}

#if GTK_CHECK_VERSION(4, 10, 0)
static void wallpaper_file_response(GObject *source, GAsyncResult *result, gpointer data)
{
    GWeakRef *reference = data;
    GtkWindow *window = g_weak_ref_get(reference);
    GFile *file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), result, NULL);
    if (window != NULL) {
        wallpaper_file_selected(window, file);
        g_object_unref(window);
    }
    g_clear_object(&file);
    g_weak_ref_clear(reference);
    g_free(reference);
}
#else
static void wallpaper_file_response(GtkNativeDialog *dialog, int response, gpointer data)
{
    GtkWindow *window = data;
    GFile *file = response == GTK_RESPONSE_ACCEPT ? gtk_file_chooser_get_file(GTK_FILE_CHOOSER(dialog)) : NULL;
    wallpaper_file_selected(window, file);
    g_clear_object(&file);
    gtk_native_dialog_destroy(dialog);
    g_object_unref(dialog);
}
#endif

static void wallpaper_file_clicked(GtkButton *button, gpointer data)
{
    Preferences *preferences = data;
    (void)button;
#if GTK_CHECK_VERSION(4, 10, 0)
    GtkFileDialog *dialog = gtk_file_dialog_new();
    GWeakRef *reference = g_new0(GWeakRef, 1);
    g_weak_ref_init(reference, preferences->window);
    gtk_file_dialog_set_title(dialog, "Seleccionar fondo");
    gtk_file_dialog_open(dialog, preferences->window, NULL, wallpaper_file_response, reference);
    g_object_unref(dialog);
#else
    GtkFileChooserNative *dialog = gtk_file_chooser_native_new("Seleccionar fondo", preferences->window,
        GTK_FILE_CHOOSER_ACTION_OPEN, "Seleccionar", "Cancelar");
    g_signal_connect_object(dialog, "response", G_CALLBACK(wallpaper_file_response), preferences->window, 0);
    gtk_native_dialog_show(GTK_NATIVE_DIALOG(dialog));
#endif
}

static void wallpaper_clear_clicked(GtkButton *button, gpointer data)
{
    Preferences *preferences = data;
    (void)button;
    preferences->draft.wallpaper_path[0] = '\0';
    wallpaper_file_label(preferences);
    refresh_preview(preferences);
}

static void font_changed(GtkWidget *button, gpointer data)
{
    Preferences *preferences = data;
    PangoFontDescription *font;
    const char *family;
    int size;

    if (preferences->updating) return;
#if GTK_CHECK_VERSION(4, 10, 0)
    font = gtk_font_dialog_button_get_font_desc(GTK_FONT_DIALOG_BUTTON(button));
    if (font != NULL) font = pango_font_description_copy(font);
#else
    font = gtk_font_chooser_get_font_desc(GTK_FONT_CHOOSER(button));
#endif
    if (font == NULL) return;
    family = pango_font_description_get_family(font);
    size = pango_font_description_get_size(font) / PANGO_SCALE;
    if (family != NULL && family[0] != '\0' && strlen(family) < THEME_TEXT_LENGTH &&
        strchr(family, '\n') == NULL && strchr(family, '\r') == NULL && size >= 5 && size <= 96 &&
        pango_font_description_get_style(font) == PANGO_STYLE_NORMAL) {
        g_strlcpy(preferences->draft.font_family, family, sizeof(preferences->draft.font_family));
        preferences->draft.font_size = size;
        preferences->draft.font_bold = pango_font_description_get_weight(font) >= PANGO_WEIGHT_BOLD;
        preferences->font_valid = TRUE;
        gtk_label_set_text(GTK_LABEL(preferences->error), "");
        refresh_preview(preferences);
    } else {
        preferences->font_valid = FALSE;
        gtk_label_set_text(GTK_LABEL(preferences->error), "Elige una fuente sin cursiva de entre 5 y 96 puntos.");
    }
    pango_font_description_free(font);
}

#if GTK_CHECK_VERSION(4, 10, 0)
static void color_notify(GObject *object, GParamSpec *specification, gpointer data)
{
    (void)specification;
    color_changed(GTK_WIDGET(object), data);
}

static void font_notify(GObject *object, GParamSpec *specification, gpointer data)
{
    (void)specification;
    font_changed(GTK_WIDGET(object), data);
}
#endif

static GtkWidget *new_grid(void)
{
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 16);
    gtk_widget_set_margin_top(grid, 12);
    gtk_widget_set_margin_bottom(grid, 12);
    gtk_widget_set_margin_start(grid, 12);
    gtk_widget_set_margin_end(grid, 12);
    return grid;
}

static void add_row(GtkWidget *grid, int row, const char *label, GtkWidget *control)
{
    GtkWidget *caption = gtk_label_new(label);
    gtk_widget_set_halign(caption, GTK_ALIGN_START);
    gtk_label_set_wrap(GTK_LABEL(caption), TRUE);
    gtk_grid_attach(GTK_GRID(grid), caption, 0, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), control, 1, row, 1, 1);
}

static void add_color(Preferences *preferences, GtkWidget *grid, int row,
                      const char *label, size_t offset, gboolean optional)
{
    ColorControl *control = &preferences->colors[preferences->color_count++];
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);

    control->preferences = preferences;
    control->offset = offset;
    control->optional = optional;
#if GTK_CHECK_VERSION(4, 10, 0)
    {
        GtkColorDialog *dialog = gtk_color_dialog_new();
        gtk_color_dialog_set_with_alpha(dialog, FALSE);
        control->color = gtk_color_dialog_button_new(dialog);
    }
#else
    control->color = gtk_color_button_new();
    gtk_color_chooser_set_use_alpha(GTK_COLOR_CHOOSER(control->color), FALSE);
#endif
    if (optional) {
        control->enabled = gtk_check_button_new_with_label("Personalizar");
        gtk_box_append(GTK_BOX(box), control->enabled);
        g_signal_connect(control->enabled, "toggled", G_CALLBACK(color_changed), control);
    }
    gtk_box_append(GTK_BOX(box), control->color);
#if GTK_CHECK_VERSION(4, 10, 0)
    g_signal_connect(control->color, "notify::rgba", G_CALLBACK(color_notify), control);
#else
    g_signal_connect(control->color, "color-set", G_CALLBACK(color_changed), control);
#endif
    add_row(grid, row, label, box);
}

static void add_value(Preferences *preferences, GtkWidget *grid, int row,
                      const char *label, size_t offset, int minimum, int maximum)
{
    ValueControl *control = &preferences->values[preferences->value_count++];
    control->preferences = preferences;
    control->offset = offset;
    control->widget = minimum == maximum ? gtk_check_button_new() :
                      gtk_spin_button_new_with_range(minimum, maximum, 1);
    g_signal_connect(control->widget, minimum == maximum ? "toggled" : "value-changed",
                     G_CALLBACK(value_changed), control);
    add_row(grid, row, label, control->widget);
}

static void sync_controls(Preferences *preferences)
{
    size_t index;
    PangoFontDescription *font = pango_font_description_new();

    preferences->updating = TRUE;
    for (index = 0; index < preferences->color_count; index++) {
        ColorControl *control = &preferences->colors[index];
        const char *value = (const char *)&preferences->draft + control->offset;
        GdkRGBA color;

        if (!gdk_rgba_parse(&color, value)) gdk_rgba_parse(&color, "#e8e8e8");
    #if GTK_CHECK_VERSION(4, 10, 0)
        gtk_color_dialog_button_set_rgba(GTK_COLOR_DIALOG_BUTTON(control->color), &color);
    #else
        gtk_color_chooser_set_rgba(GTK_COLOR_CHOOSER(control->color), &color);
    #endif
        if (control->optional) {
            gtk_check_button_set_active(GTK_CHECK_BUTTON(control->enabled), value[0] != '\0');
            gtk_widget_set_sensitive(control->color, value[0] != '\0');
        }
    }
    for (index = 0; index < preferences->value_count; index++) {
        ValueControl *control = &preferences->values[index];
        int value = *(int *)((char *)&preferences->draft + control->offset);
        if (control->offset == offsetof(Theme, tab_opacity) && value < 0)
            value = preferences->draft.wallpaper_path[0] != '\0' ? 0 : 100;
        if (GTK_IS_CHECK_BUTTON(control->widget))
            gtk_check_button_set_active(GTK_CHECK_BUTTON(control->widget), value);
        else
            gtk_spin_button_set_value(GTK_SPIN_BUTTON(control->widget), value);
    }
    wallpaper_file_label(preferences);
    for (index = 0; wallpaper_modes[index] != NULL; index++)
        if (strcmp(preferences->draft.wallpaper_mode, wallpaper_modes[index]) == 0) break;
    gtk_drop_down_set_selected(GTK_DROP_DOWN(preferences->wallpaper_mode), (guint)index);
    pango_font_description_set_family(font, preferences->draft.font_family);
    pango_font_description_set_size(font, preferences->draft.font_size * PANGO_SCALE);
    pango_font_description_set_weight(font, preferences->draft.font_bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
#if GTK_CHECK_VERSION(4, 10, 0)
    gtk_font_dialog_button_set_font_desc(GTK_FONT_DIALOG_BUTTON(preferences->font), font);
#else
    gtk_font_chooser_set_font_desc(GTK_FONT_CHOOSER(preferences->font), font);
#endif
    pango_font_description_free(font);
    preferences->updating = FALSE;
    preferences->font_valid = TRUE;
    refresh_preview(preferences);
}

static void restore_clicked(GtkButton *button, gpointer data)
{
    Preferences *preferences = data;
    (void)button;
    preferences->draft = preferences->state->theme;
    gtk_label_set_text(GTK_LABEL(preferences->error), "");
    sync_controls(preferences);
}

static void apply_clicked(GtkButton *button, gpointer data)
{
    Preferences *preferences = data;
    const char *name = gtk_editable_get_text(GTK_EDITABLE(preferences->profile));
    int saved;

    (void)button;
    if ((preferences->state->profile == NULL) !=
        gtk_editable_get_editable(GTK_EDITABLE(preferences->profile)) ||
        (preferences->state->profile != NULL && strcmp(name, preferences->state->profile) != 0)) {
        gtk_label_set_text(GTK_LABEL(preferences->error), "El perfil cambió. Cierra y vuelve a abrir Preferencias.");
        return;
    }
    if (!preferences->font_valid) {
        gtk_label_set_text(GTK_LABEL(preferences->error), "Elige una fuente sin cursiva de entre 5 y 96 puntos.");
        return;
    }
    if (preferences->state->prepare_wallpaper != NULL && !preferences->state->prepare_wallpaper(&preferences->draft)) {
        gtk_label_set_text(GTK_LABEL(preferences->error), "No se pudo cargar o copiar el archivo de fondo.");
        return;
    }
    saved = preferences->state->profile != NULL
        ? theme_update_profile(&preferences->draft, preferences->state->profile)
        : theme_save_profile(&preferences->draft, name);
    if (!saved) {
        gtk_label_set_text(GTK_LABEL(preferences->error),
                           "No se pudo guardar el perfil. Comprueba el nombre, si ya existe y los permisos.");
        return;
    }
    if (preferences->state->profile == NULL) {
        preferences->state->profile = g_strdup(name);
        gtk_editable_set_editable(GTK_EDITABLE(preferences->profile), FALSE);
    }
    preferences->state->theme = preferences->draft;
    app_apply_terminal_theme(preferences->terminal, &preferences->draft);
    if (preferences->state->apply_wallpaper != NULL)
        preferences->state->apply_wallpaper(preferences->parent, &preferences->draft);
    app_apply_window_opacity(preferences->parent, &preferences->draft);
    if (preferences->state->apply_rest_theme != NULL)
        preferences->state->apply_rest_theme(preferences->parent, &preferences->draft);
    gtk_window_set_default_size(preferences->parent, preferences->draft.window_width,
                                preferences->draft.window_height);
    gtk_label_set_text(GTK_LABEL(preferences->error), "Perfil guardado.");
}

static void cancel_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    gtk_window_close(GTK_WINDOW(data));
}

static gboolean preferences_closed(GtkWindow *window, gpointer data)
{
    GtkWindow *parent = data;
    (void)window;
    g_object_set_data(G_OBJECT(parent), "preferences-window", NULL);
    return FALSE;
}

void preferences_open(GtkWindow *parent, VteTerminal *terminal, PreferencesState *state)
{
    Preferences *preferences;
    GtkWidget *box, *row, *notebook, *grid, *scroll, *buttons, *button;
    GtkWindow *existing = g_object_get_data(G_OBJECT(parent), "preferences-window");

    if (existing != NULL) {
        gtk_window_present(existing);
        return;
    }
    preferences = g_new0(Preferences, 1);
    preferences->parent = parent;
    preferences->terminal = terminal;
    preferences->state = state;
    preferences->draft = state->theme;
    preferences->window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_title(preferences->window, "Preferencias");
    gtk_window_set_transient_for(preferences->window, parent);
    gtk_window_set_destroy_with_parent(preferences->window, TRUE);
    gtk_window_set_default_size(preferences->window, 580, 720);
    g_object_set_data(G_OBJECT(parent), "preferences-window", preferences->window);
    g_object_set_data_full(G_OBJECT(preferences->window), "preferences", preferences, g_free);
    g_signal_connect(preferences->window, "close-request", G_CALLBACK(preferences_closed), parent);

    box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_margin_top(box, 12);
    gtk_widget_set_margin_bottom(box, 12);
    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);
    gtk_window_set_child(preferences->window, box);
    row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_box_append(GTK_BOX(row), gtk_label_new("Perfil"));
    preferences->profile = gtk_entry_new();
    gtk_widget_set_name(preferences->profile, "profile-name");
    gtk_entry_set_max_length(GTK_ENTRY(preferences->profile), 64);
    gtk_widget_set_hexpand(preferences->profile, TRUE);
    if (state->profile != NULL) {
        gtk_editable_set_text(GTK_EDITABLE(preferences->profile), state->profile);
        gtk_editable_set_editable(GTK_EDITABLE(preferences->profile), FALSE);
    } else {
        gtk_entry_set_placeholder_text(GTK_ENTRY(preferences->profile), "Nombre del nuevo perfil");
    }
    gtk_box_append(GTK_BOX(row), preferences->profile);
    gtk_box_append(GTK_BOX(box), row);

    notebook = gtk_notebook_new();
    gtk_widget_set_vexpand(notebook, TRUE);
    gtk_box_append(GTK_BOX(box), notebook);
    grid = new_grid();
#if GTK_CHECK_VERSION(4, 10, 0)
    preferences->font = gtk_font_dialog_button_new(gtk_font_dialog_new());
#else
    preferences->font = gtk_font_button_new();
#endif
    gtk_widget_set_name(preferences->font, "terminal-font");
#if GTK_CHECK_VERSION(4, 10, 0)
    g_signal_connect(preferences->font, "notify::font-desc", G_CALLBACK(font_notify), preferences);
#else
    g_signal_connect(preferences->font, "font-set", G_CALLBACK(font_changed), preferences);
#endif
    add_row(grid, 0, "Fuente", preferences->font);
    add_color(preferences, grid, 1, "Texto", offsetof(Theme, terminal_foreground), FALSE);
    add_color(preferences, grid, 2, "Fondo", offsetof(Theme, terminal_background), FALSE);
    add_value(preferences, grid, 3, "Ancho inicial", offsetof(Theme, window_width), 320, 16384);
    add_value(preferences, grid, 4, "Alto inicial", offsetof(Theme, window_height), 240, 16384);
    add_value(preferences, grid, 5, "Opacidad (%)", offsetof(Theme, window_opacity), 0, 100);
    gtk_widget_set_name(preferences->values[preferences->value_count - 1].widget, "window-opacity");
    row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    preferences->wallpaper_file = gtk_button_new_with_label("Seleccionar archivo");
    gtk_label_set_ellipsize(GTK_LABEL(gtk_button_get_child(GTK_BUTTON(preferences->wallpaper_file))), PANGO_ELLIPSIZE_MIDDLE);
    gtk_widget_set_size_request(preferences->wallpaper_file, 180, -1);
    gtk_widget_set_name(preferences->wallpaper_file, "wallpaper-file");
    g_signal_connect(preferences->wallpaper_file, "clicked", G_CALLBACK(wallpaper_file_clicked), preferences);
    gtk_box_append(GTK_BOX(row), preferences->wallpaper_file);
    button = gtk_button_new_from_icon_name("edit-clear-symbolic");
    gtk_widget_set_tooltip_text(button, "Quitar fondo");
    g_signal_connect(button, "clicked", G_CALLBACK(wallpaper_clear_clicked), preferences);
    gtk_box_append(GTK_BOX(row), button);
    add_row(grid, 6, "Imagen de fondo", row);
    preferences->wallpaper_mode = gtk_drop_down_new_from_strings(wallpaper_modes);
    gtk_widget_set_name(preferences->wallpaper_mode, "wallpaper-mode");
    g_signal_connect(preferences->wallpaper_mode, "notify::selected", G_CALLBACK(wallpaper_mode_changed), preferences);
    add_row(grid, 7, "Ajuste", preferences->wallpaper_mode);
    add_value(preferences, grid, 8, "Oscurecimiento (%)", offsetof(Theme, wallpaper_dim), 0, 100);
    gtk_widget_set_name(preferences->values[preferences->value_count - 1].widget, "wallpaper-dim");
    add_value(preferences, grid, 9, "Fondo de pestaña (%)", offsetof(Theme, tab_opacity), 0, 100);
    add_value(preferences, grid, 10, "Barra de pestañas (%)", offsetof(Theme, tabbar_opacity), 0, 100);
    add_value(preferences, grid, 11, "Fondo de editor (%)", offsetof(Theme, editor_opacity), 0, 100);
    add_value(preferences, grid, 12, "Opacidad de imagen o vídeo (%)", offsetof(Theme, wallpaper_opacity), 0, 100);
    gtk_widget_set_name(preferences->values[preferences->value_count - 1].widget, "wallpaper-opacity");
    scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), grid);
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), scroll, gtk_label_new("Terminal"));

    grid = new_grid();
    add_color(preferences, grid, 0, "Usuario", offsetof(Theme, user_section_color), FALSE);
    add_value(preferences, grid, 1, "Usuario en negrita", offsetof(Theme, user_section_bold), 0, 0);
    add_color(preferences, grid, 2, "Arroba", offsetof(Theme, arroba_section_color), TRUE);
    add_color(preferences, grid, 3, "Equipo", offsetof(Theme, host_section_color), FALSE);
    add_value(preferences, grid, 4, "Equipo en negrita", offsetof(Theme, host_section_bold), 0, 0);
    add_color(preferences, grid, 5, "Directorio", offsetof(Theme, directory_section_color), FALSE);
    add_value(preferences, grid, 6, "Directorio en negrita", offsetof(Theme, directory_section_bold), 0, 0);
    add_color(preferences, grid, 7, "Símbolo", offsetof(Theme, symbol_section_color), FALSE);
    add_value(preferences, grid, 8, "Símbolo en negrita", offsetof(Theme, symbol_section_bold), 0, 0);
    add_color(preferences, grid, 9, "Sugerencia", offsetof(Theme, autocomplete_color), FALSE);
    add_value(preferences, grid, 10, "Sugerencia en negrita", offsetof(Theme, autocomplete_bold), 0, 0);
    add_color(preferences, grid, 11, "Módulo", offsetof(Theme, module_color), FALSE);
    scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), grid);
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), scroll, gtk_label_new("Prompt"));

    grid = new_grid();
    add_color(preferences, grid, 0, "Archivo", offsetof(Theme, ls_file_color), TRUE);
    add_color(preferences, grid, 1, "Directorio", offsetof(Theme, ls_directory_color), TRUE);
    add_color(preferences, grid, 2, "Enlace", offsetof(Theme, ls_symlink_color), TRUE);
    add_color(preferences, grid, 3, "Enlace roto", offsetof(Theme, ls_broken_symlink_color), TRUE);
    add_color(preferences, grid, 4, "Ejecutable", offsetof(Theme, ls_executable_color), TRUE);
    add_color(preferences, grid, 5, "Archivo comprimido", offsetof(Theme, ls_archive_color), TRUE);
    add_color(preferences, grid, 6, "Archivo .old", offsetof(Theme, ls_old_color), TRUE);
    add_value(preferences, grid, 7, "Negrita", offsetof(Theme, ls_bold), 0, 0);
    scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), grid);
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), scroll, gtk_label_new("ls"));

    grid = new_grid();
    {
        static const char *const labels[REQ_COLOR_COUNT] = {
            "Método", "URL", "Variable", "Cabecera", "Comentario", "Separador", "Enviar",
            "Estado 2xx", "Estado 3xx", "Estado 4xx", "Estado 5xx", "Clave JSON",
            "Texto JSON", "Número JSON", "Literal JSON"
        };
        for (int index = 0; index < REQ_COLOR_COUNT; index++)
            add_color(preferences, grid, index, labels[index],
                      offsetof(Theme, req_colors) + index * THEME_COLOR_LENGTH, TRUE);
        add_value(preferences, grid, REQ_COLOR_COUNT, "Guardar historial de peticiones", offsetof(Theme, req_history), 0, 0);
    }
    scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), grid);
    gtk_notebook_append_page(GTK_NOTEBOOK(notebook), scroll, gtk_label_new("REST"));

    gtk_box_append(GTK_BOX(box), gtk_label_new("Vista previa"));
    preferences->preview = VTE_TERMINAL(vte_terminal_new());
    vte_terminal_set_size(preferences->preview, 45, 4);
    gtk_widget_set_name(GTK_WIDGET(preferences->preview), "theme-preview");
    gtk_widget_set_can_focus(GTK_WIDGET(preferences->preview), FALSE);
    scroll = gtk_scrolled_window_new();
    gtk_widget_set_size_request(scroll, -1, 120);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    {
        GtkWidget *overlay = gtk_overlay_new();
        preferences->wallpaper_preview = GTK_PICTURE(gtk_picture_new());
        gtk_picture_set_can_shrink(preferences->wallpaper_preview, TRUE);
    #if GTK_CHECK_VERSION(4, 8, 0)
        gtk_picture_set_content_fit(preferences->wallpaper_preview, GTK_CONTENT_FIT_FILL);
    #endif
        gtk_overlay_set_child(GTK_OVERLAY(overlay), GTK_WIDGET(preferences->wallpaper_preview));
        gtk_overlay_add_overlay(GTK_OVERLAY(overlay), GTK_WIDGET(preferences->preview));
        gtk_overlay_set_measure_overlay(GTK_OVERLAY(overlay), GTK_WIDGET(preferences->preview), TRUE);
        gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), overlay);
    }
    gtk_box_append(GTK_BOX(box), scroll);
    preferences->error = gtk_label_new("");
    gtk_label_set_wrap(GTK_LABEL(preferences->error), TRUE);
    gtk_widget_set_name(preferences->error, "preferences-status");
    gtk_box_append(GTK_BOX(box), preferences->error);
    buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    button = gtk_button_new_with_label("Restaurar");
    gtk_widget_set_name(button, "preferences-restore");
    g_signal_connect(button, "clicked", G_CALLBACK(restore_clicked), preferences);
    gtk_box_append(GTK_BOX(buttons), button);
    button = gtk_button_new_with_label("Cancelar");
    gtk_widget_set_name(button, "preferences-cancel");
    g_signal_connect(button, "clicked", G_CALLBACK(cancel_clicked), preferences->window);
    gtk_box_append(GTK_BOX(buttons), button);
    button = gtk_button_new_with_label("Aplicar");
    gtk_widget_set_name(button, "preferences-apply");
    gtk_widget_add_css_class(button, "suggested-action");
    g_signal_connect(button, "clicked", G_CALLBACK(apply_clicked), preferences);
    gtk_box_append(GTK_BOX(buttons), button);
    gtk_box_append(GTK_BOX(box), buttons);
    sync_controls(preferences);
    gtk_window_present(preferences->window);
}