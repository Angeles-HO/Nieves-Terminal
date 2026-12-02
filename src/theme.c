#define _POSIX_C_SOURCE 200809L

#include "theme.h"

#include <glib.h>
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    const char *name;
    const char *code;
} Color;

static const Color colors[] = {
    {"black", "30"}, {"red", "31"}, {"green", "32"}, {"yellow", "33"},
    {"blue", "34"}, {"magenta", "35"}, {"cyan", "36"}, {"white", "37"}
};

const char *const req_color_keys[REQ_COLOR_COUNT] = {
    "req_method_color", "req_url_color", "req_variable_color", "req_header_color",
    "req_comment_color", "req_separator_color", "req_send_color", "req_status_2xx_color",
    "req_status_3xx_color", "req_status_4xx_color", "req_status_5xx_color", "req_json_key_color",
    "req_json_string_color", "req_json_number_color", "req_json_literal_color"
};

static void trim(char *text)
{
    char *start = text;
    size_t length;

    while (isspace((unsigned char)*start)) {
        start++;
    }
    if (start != text) {
        memmove(text, start, strlen(start) + 1);
    }

    length = strlen(text);
    while (length > 0 && isspace((unsigned char)text[length - 1])) {
        text[--length] = '\0';
    }
}

static int set_color(char *destination, const char *value)
{
    size_t index;

    if (strlen(value) == 7 && value[0] == '#') {
        for (index = 1; index < 7; index++) {
            if (!isxdigit((unsigned char)value[index])) {
                return 0;
            }
        }
        snprintf(destination, THEME_COLOR_LENGTH, "%s", value);
        return 1;
    }

    for (index = 0; index < sizeof(colors) / sizeof(colors[0]); index++) {
        if (strcmp(value, colors[index].name) == 0) {
            snprintf(destination, THEME_COLOR_LENGTH, "%s", value);
            return 1;
        }
    }
    return 0;
}

static int color_rgb(const char *color, int components[3])
{
    static const char *names[] = {"black", "red", "green", "yellow", "blue", "magenta", "cyan", "white"};
    static const int values[][3] = {
        {0, 0, 0}, {255, 0, 0}, {0, 128, 0}, {255, 255, 0},
        {0, 0, 255}, {255, 0, 255}, {0, 255, 255}, {255, 255, 255}
    };
    unsigned int red, green, blue;
    if (strlen(color) == 7 && color[0] == '#' &&
        sscanf(color + 1, "%2x%2x%2x", &red, &green, &blue) == 3) {
        components[0] = (int)red;
        components[1] = (int)green;
        components[2] = (int)blue;
        return 1;
    }
    for (size_t index = 0; index < sizeof(names) / sizeof(names[0]); index++) {
        if (strcmp(color, names[index]) == 0) {
            memcpy(components, values[index], sizeof(values[index]));
            return 1;
        }
    }
    return 0;
}

static void warn_similar_indicator_color(const Theme *theme)
{
    const char *indicator = theme->tab_indicator_color[0] != '\0' ? theme->tab_indicator_color : theme->terminal_foreground;
    const char *results[] = {theme->status_ok_color, theme->status_error_color};
    const char *keys[] = {"status_ok_color", "status_error_color"};
    int activity[3], result[3];
    if (!color_rgb(indicator, activity)) return;
    for (size_t index = 0; index < 2; index++) {
        int distance = 0;
        if (!color_rgb(results[index], result)) continue;
        for (size_t channel = 0; channel < 3; channel++) {
            int difference = activity[channel] - result[channel];
            distance += difference * difference;
        }
        if (distance <= 45 * 45)
            fprintf(stderr, "Nieves: tab_indicator_color es similar a %s.\n", keys[index]);
    }
}

static int set_font_weight(int *is_bold, const char *value)
{
    if (strcmp(value, "bold") == 0) {
        *is_bold = 1;
        return 1;
    } else if (strcmp(value, "normal") == 0) {
        *is_bold = 0;
        return 1;
    }
    return 0;
}

static int set_text(char *destination, size_t capacity, const char *value)
{
    if (value[0] != '\0' && strlen(value) < capacity) {
        snprintf(destination, capacity, "%s", value);
        return 1;
    }
    return 0;
}

static int set_integer(int *destination, const char *value, int minimum, int maximum)
{
    char *end;
    long parsed_value = strtol(value, &end, 10);

    if (end == value || *end != '\0' || parsed_value < minimum || parsed_value > maximum) {
        return 0;
    }
    *destination = (int)parsed_value;
    return 1;
}

static int set_duration(double *destination, const char *value)
{
    char *end;
    double parsed_value = g_ascii_strtod(value, &end);

    if (end == value || *end != '\0' || !isfinite(parsed_value) || parsed_value < 0 || parsed_value > 1000000000)
        return 0;
    *destination = parsed_value;
    return 1;
}

static void set_prompt_color_defaults(Theme *theme)
{
    if (theme->user_section_color[0] == '\0') {
        snprintf(theme->user_section_color, sizeof(theme->user_section_color), "%s", theme->prompt_color);
    }
    if (theme->host_section_color[0] == '\0') {
        snprintf(theme->host_section_color, sizeof(theme->host_section_color), "%s", theme->prompt_color);
    }
    if (theme->directory_section_color[0] == '\0') {
        snprintf(theme->directory_section_color, sizeof(theme->directory_section_color), "%s", theme->prompt_color);
    }
    if (theme->symbol_section_color[0] == '\0') {
        snprintf(theme->symbol_section_color, sizeof(theme->symbol_section_color), "%s", theme->prompt_color);
    }
    if (theme->git_branch_color[0] == '\0') {
        snprintf(theme->git_branch_color, sizeof(theme->git_branch_color), "%s", theme->prompt_color);
    }
    if (theme->git_ahead_color[0] == '\0')
        snprintf(theme->git_ahead_color, sizeof(theme->git_ahead_color), "%s", theme->git_branch_color);
    if (theme->git_behind_color[0] == '\0')
        snprintf(theme->git_behind_color, sizeof(theme->git_behind_color), "%s", theme->git_branch_color);
}

static FILE *open_theme_file(const char *path)
{
    struct stat status;

    if (stat(path, &status) != 0) {
        return NULL;
    }
    if (!S_ISREG(status.st_mode)) {
        errno = EINVAL;
        return NULL;
    }
    return fopen(path, "r");
}

static int valid_profile_name(const char *name)
{
    const unsigned char *character = (const unsigned char *)name;

    if (*character == '\0' || strlen(name) > 64) return 0;
    for (; *character != '\0'; character++) {
        if (!((*character >= 'a' && *character <= 'z') ||
              (*character >= 'A' && *character <= 'Z') ||
              (*character >= '0' && *character <= '9') ||
              *character == '-' || *character == '_')) return 0;
    }
    return 1;
}

static char *user_config_path(const char *suffix)
{
    const char *config_home = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    const char *base_suffix = "/nieves-terminal/";
    size_t length;
    char *result;

    if (config_home == NULL || config_home[0] != '/') {
        if (home == NULL || home[0] != '/') return NULL;
        config_home = home;
        base_suffix = "/.config/nieves-terminal/";
    }
    length = strlen(config_home) + strlen(base_suffix) + strlen(suffix) + 1;
    result = malloc(length);
    if (result != NULL) snprintf(result, length, "%s%s%s", config_home, base_suffix, suffix);
    return result;
}

static char *project_theme_path(void)
{
    char *executable = g_file_read_link("/proc/self/exe", NULL);
    char *build_directory;
    char *project_directory;
    char *path;

    if (executable == NULL) return NULL;
    build_directory = g_path_get_dirname(executable);
    project_directory = g_path_get_dirname(build_directory);
    path = g_build_filename(project_directory, "theme.conf", NULL);
    g_free(project_directory);
    g_free(build_directory);
    g_free(executable);
    return path;
}

static FILE *open_theme(const char *local_path, char **user_path, const char **selected_path)
{
    const char *profile = getenv("NIEVES_PROFILE");
    FILE *file;

    *user_path = NULL;
    *selected_path = local_path;
    if (profile != NULL && profile[0] != '\0') {
        char suffix[80];

        if (!valid_profile_name(profile)) {
            fprintf(stderr, "Nieves: nombre de perfil inválido: %s\n", profile);
            return NULL;
        }
        if (strcmp(profile, "default") == 0) {
            *user_path = project_theme_path();
        } else if (strcmp(profile, "config") == 0) {
            *user_path = user_config_path("theme.conf");
        } else {
            snprintf(suffix, sizeof(suffix), "profiles/%s.conf", profile);
            *user_path = user_config_path(suffix);
        }
        if (*user_path == NULL) {
            fprintf(stderr, "Nieves: no se pudo preparar la ruta del perfil.\n");
            return NULL;
        }
        file = open_theme_file(*user_path);
        if (file == NULL) {
            fprintf(stderr, "Nieves: no se pudo abrir el perfil %s: %s\n", *user_path, strerror(errno));
            return NULL;
        }
        *selected_path = *user_path;
        return file;
    }
    file = open_theme_file(local_path);
    if (file == NULL && errno != ENOENT) {
        fprintf(stderr, "Nieves: no se pudo abrir el tema %s: %s\n", local_path, strerror(errno));
    }
    if (file == NULL && strcmp(local_path, "theme.conf") == 0) {
        free(*user_path);
        *user_path = project_theme_path();
        if (*user_path != NULL) {
            file = open_theme_file(*user_path);
            if (file != NULL) *selected_path = *user_path;
        }
    }
    return file;
}

void theme_load(Theme *theme, const char *path)
{
    char line[THEME_WALLPAPER_PATH_LENGTH + 32];
    char *user_path;
    const char *selected_path;
    size_t line_number = 0;
    int has_nex_icons = 0;
    FILE *file;

    snprintf(theme->prompt_color, sizeof(theme->prompt_color), "%s", "green");
    theme->user_section_color[0] = '\0';
    theme->host_section_color[0] = '\0';
    theme->arroba_section_color[0] = '\0';
    theme->directory_section_color[0] = '\0';
    theme->symbol_section_color[0] = '\0';
    theme->git_branch_color[0] = '\0';
    theme->git_ahead_color[0] = '\0';
    theme->git_behind_color[0] = '\0';
    theme->user_section_bold = 0;
    theme->host_section_bold = 0;
    theme->directory_section_bold = 0;
    theme->symbol_section_bold = 0;
    theme->git_branch_bold = 0;
    theme->git_show_dirty = 0;
    theme->git_show_ahead_behind = 1;
    snprintf(theme->status_ok_color, sizeof(theme->status_ok_color), "%s", "green");
    snprintf(theme->status_error_color, sizeof(theme->status_error_color), "%s", "red");
    theme->status_min_duration = 1.0;
    theme->status_show = 1;
    theme->tab_indicator_color[0] = '\0';
    theme->tab_indicators = 1;
    theme->tab_indicator_animate = 1;
    theme->notify_min_duration = 10.0;
    theme->notify_unfocused = 1;
    snprintf(theme->autocomplete_color, sizeof(theme->autocomplete_color), "%s", "#888888");
    theme->autocomplete_bold = 0;
    theme->ls_file_color[0] = '\0';
    theme->ls_directory_color[0] = '\0';
    theme->ls_symlink_color[0] = '\0';
    theme->ls_broken_symlink_color[0] = '\0';
    theme->ls_executable_color[0] = '\0';
    theme->ls_archive_color[0] = '\0';
    theme->ls_old_color[0] = '\0';
    g_strlcpy(theme->fm_icons, "auto", sizeof(theme->fm_icons));
    theme->ls_bold = 0;
    snprintf(theme->module_color, sizeof(theme->module_color), "%s", "cyan");
    snprintf(theme->mon_label_color, sizeof(theme->mon_label_color), "%s", "cyan");
    set_color(theme->mon_command_background, "#24282E");
    set_color(theme->mon_command_exe_color, "#FFFFFF");
    set_color(theme->mon_command_option_color, "#9FAFC4");
    set_color(theme->mon_command_value_color, "#D3D7DD");
    set_color(theme->mon_metadata_color, "#D3D7DD");
    snprintf(theme->mon_ok_color, sizeof(theme->mon_ok_color), "%s", "green");
    snprintf(theme->mon_warn_color, sizeof(theme->mon_warn_color), "%s", "yellow");
    snprintf(theme->mon_crit_color, sizeof(theme->mon_crit_color), "%s", "red");
    memset(theme->req_colors, 0, sizeof(theme->req_colors));
    theme->req_history = 1;
    snprintf(theme->terminal_foreground, sizeof(theme->terminal_foreground), "%s", "#e8e8e8");
    snprintf(theme->terminal_background, sizeof(theme->terminal_background), "%s", "#101010");
    snprintf(theme->font_family, sizeof(theme->font_family), "%s", "Monospace");
    theme->font_bold = 0;
    theme->font_size = 11;
    theme->scrollback_lines = 10000;
    theme->section_font_height = 11;
    theme->window_width = 1000;
    theme->window_height = 650;
    theme->pane_min_cols = 20;
    theme->pane_min_rows = 5;
    theme->window_opacity = 100;
    theme->tab_opacity = -1;
    theme->tabbar_opacity = 60;
    theme->editor_opacity = 70;
    theme->wallpaper_path[0] = '\0';
    snprintf(theme->wallpaper_mode, sizeof(theme->wallpaper_mode), "%s", "fill");
    theme->wallpaper_dim = 30;
    theme->wallpaper_opacity = 100;
    snprintf(theme->wallpaper_animate, sizeof(theme->wallpaper_animate), "%s", "focus");
    theme->wallpaper_pause_on_battery = 1;

    file = open_theme(path, &user_path, &selected_path);
    if (file == NULL) {
        free(user_path);
        set_prompt_color_defaults(theme);
        return;
    }

    while (fgets(line, sizeof(line), file) != NULL) {
        char *separator;
        char *key;
        char *value;
        int valid = 1;
        const char *expected = "";

        line_number++;
        if (strchr(line, '\n') == NULL && !feof(file)) {
            int character = fgetc(file);

            if (character != EOF && character != '\n') {
                while (character != '\n' && character != EOF) character = fgetc(file);
                fprintf(stderr, "Nieves: %s:%zu: línea demasiado larga.\n", selected_path, line_number);
                continue;
            }
        }
        trim(line);
        if (line[0] == '\0' || line[0] == '#') {
            continue;
        }

        separator = strchr(line, '=');
        if (separator == NULL) {
            fprintf(stderr, "Nieves: %s:%zu: se esperaba clave=valor.\n", selected_path, line_number);
            continue;
        }
        *separator = '\0';
        key = line;
        value = separator + 1;
        trim(key);
        trim(value);

        {
            int index;
            for (index = 0; index < REQ_COLOR_COUNT; index++) {
                if (strcmp(key, req_color_keys[index]) != 0) continue;
                if (value[0] == '\0') theme->req_colors[index][0] = '\0';
                else if (!set_color(theme->req_colors[index], value))
                    fprintf(stderr, "Nieves: %s:%zu: color inválido para %s: '%s'.\n", selected_path, line_number, key, value);
                break;
            }
            if (index < REQ_COLOR_COUNT) continue;
        }
        if (strcmp(key, "terminal_foreground") != 0 && strcmp(key, "normal_text_color") != 0 &&
            strcmp(key, "terminal_background") != 0 &&
            strlen(key) >= 6 && strcmp(key + strlen(key) - 6, "_color") == 0) {
            char ignored[THEME_COLOR_LENGTH];

            if (strncmp(key, "ls_", 3) != 0 || value[0] != '\0') {
                valid = set_color(ignored, value);
                expected = "un color admitido o #RRGGBB";
            }
        } else if (strlen(key) >= 7 && strcmp(key + strlen(key) - 7, "_weight") == 0) {
            int ignored;

            valid = set_font_weight(&ignored, value);
            expected = "normal o bold";
        } else if (strcmp(key, "font_size") == 0 || strcmp(key, "normal_text_font_size") == 0 ||
                   strcmp(key, "section_font_height") == 0) {
            int ignored;

            valid = set_integer(&ignored, value, 5, 96);
            expected = "un entero entre 5 y 96";
        } else if (strcmp(key, "scrollback_lines") == 0) {
            int ignored;
            valid = set_integer(&ignored, value, 0, 10000000);
            expected = "un entero entre 0 y 10000000";
        } else if (strcmp(key, "git_show_dirty") == 0 || strcmp(key, "git_show_ahead_behind") == 0 || strcmp(key, "status_show") == 0 || strcmp(key, "req_history") == 0 || strcmp(key, "wallpaper_pause_on_battery") == 0 || strcmp(key, "tab_indicators") == 0 || strcmp(key, "tab_indicator_animate") == 0) {
            valid = strcmp(value, "true") == 0 || strcmp(value, "false") == 0;
            expected = "true o false";
        } else if (strcmp(key, "status_min_duration") == 0 || strcmp(key, "notify_min_duration") == 0) {
            double ignored;

            valid = set_duration(&ignored, value);
            expected = "un número entre 0 y 1000000000";
        } else if (strcmp(key, "notify") == 0) {
            valid = strcmp(value, "unfocused") == 0 || strcmp(value, "never") == 0;
            expected = "unfocused o never";
        } else if (strcmp(key, "window_opacity") == 0 || strcmp(key, "wallpaper_dim") == 0 || strcmp(key, "wallpaper_opacity") == 0 ||
               strcmp(key, "tab_opacity") == 0 || strcmp(key, "tabbar_opacity") == 0 || strcmp(key, "editor_opacity") == 0) {
            int ignored;

            valid = set_integer(&ignored, value, 0, 100);
            expected = "un entero entre 0 y 100";
        } else if (strcmp(key, "wallpaper_path") == 0) {
            valid = strlen(value) < sizeof(theme->wallpaper_path) && g_utf8_validate(value, -1, NULL);
            expected = "una ruta UTF-8 de menos de 4096 bytes";
        } else if (strcmp(key, "wallpaper_mode") == 0) {
            valid = strcmp(value, "fill") == 0 || strcmp(value, "fit") == 0 || strcmp(value, "center") == 0 || strcmp(value, "tile") == 0;
            expected = "fill, fit, center o tile";
        } else if (strcmp(key, "wallpaper_animate") == 0) {
            valid = strcmp(value, "focus") == 0 || strcmp(value, "always") == 0 || strcmp(value, "never") == 0;
            expected = "focus, always o never";
        } else if (strcmp(key, "pane_min_cols") == 0 || strcmp(key, "pane_min_rows") == 0) {
            int ignored;
            valid = set_integer(&ignored, value, 1, 1000);
            expected = "un entero entre 1 y 1000";
        } else if (strcmp(key, "window_width") == 0 || strcmp(key, "window_height") == 0) {
            int ignored;

            valid = set_integer(&ignored, value, strcmp(key, "window_width") == 0 ? 320 : 240, 16384);
            expected = strcmp(key, "window_width") == 0
                ? "un entero entre 320 y 16384" : "un entero entre 240 y 16384";
        } else if (strcmp(key, "terminal_foreground") == 0 || strcmp(key, "normal_text_color") == 0 ||
                   strcmp(key, "terminal_background") == 0 || strcmp(key, "font_family") == 0 ||
                   strcmp(key, "normal_text_font_family") == 0) {
            valid = value[0] != '\0' && strlen(value) < THEME_TEXT_LENGTH;
            expected = "texto no vacío de menos de 128 bytes";
        }
        if (!valid) {
            fprintf(stderr, "Nieves: %s:%zu: valor inválido para %s: '%s' (se esperaba %s).\n",
                    selected_path, line_number, key, value, expected);
            continue;
        }
        if (strcmp(key, "prompt_color") == 0) {
            set_color(theme->prompt_color, value);
        } else if (strcmp(key, "user_section_color") == 0) {
            set_color(theme->user_section_color, value);
        } else if (strcmp(key, "host_section_color") == 0) {
            set_color(theme->host_section_color, value);
        } else if (strcmp(key, "arroba_section_color") == 0) {
            set_color(theme->arroba_section_color, value);
        } else if (strcmp(key, "directory_section_color") == 0) {
            set_color(theme->directory_section_color, value);
        } else if (strcmp(key, "dir_section_color") == 0) {
            set_color(theme->directory_section_color, value);
        } else if (strcmp(key, "symbol_section_color") == 0) {
            set_color(theme->symbol_section_color, value);
        } else if (strcmp(key, "git_branch_color") == 0 || strcmp(key, "git_section_color") == 0) {
            set_color(theme->git_branch_color, value);
        } else if (strcmp(key, "git_ahead_color") == 0) {
            set_color(theme->git_ahead_color, value);
        } else if (strcmp(key, "git_behind_color") == 0) {
            set_color(theme->git_behind_color, value);
        } else if (strcmp(key, "git_show_dirty") == 0) {
            theme->git_show_dirty = strcmp(value, "true") == 0;
        } else if (strcmp(key, "git_show_ahead_behind") == 0) {
            theme->git_show_ahead_behind = strcmp(value, "true") == 0;
        } else if (strcmp(key, "status_ok_color") == 0) {
            set_color(theme->status_ok_color, value);
        } else if (strcmp(key, "status_error_color") == 0) {
            set_color(theme->status_error_color, value);
        } else if (strcmp(key, "status_show") == 0) {
            theme->status_show = strcmp(value, "true") == 0;
        } else if (strcmp(key, "req_history") == 0) {
            theme->req_history = strcmp(value, "true") == 0;
        } else if (strcmp(key, "status_min_duration") == 0) {
            set_duration(&theme->status_min_duration, value);
        } else if (strcmp(key, "tab_indicator_color") == 0) {
            set_color(theme->tab_indicator_color, value);
        } else if (strcmp(key, "tab_indicators") == 0) {
            theme->tab_indicators = strcmp(value, "true") == 0;
        } else if (strcmp(key, "tab_indicator_animate") == 0) {
            theme->tab_indicator_animate = strcmp(value, "true") == 0;
        } else if (strcmp(key, "notify_min_duration") == 0) {
            set_duration(&theme->notify_min_duration, value);
        } else if (strcmp(key, "notify") == 0) {
            theme->notify_unfocused = strcmp(value, "unfocused") == 0;
        } else if (strcmp(key, "user_section_font_weight") == 0) {
            set_font_weight(&theme->user_section_bold, value);
        } else if (strcmp(key, "host_section_font_weight") == 0) {
            set_font_weight(&theme->host_section_bold, value);
        } else if (strcmp(key, "directory_section_font_weight") == 0) {
            set_font_weight(&theme->directory_section_bold, value);
        } else if (strcmp(key, "symbol_section_font_weight") == 0) {
            set_font_weight(&theme->symbol_section_bold, value);
        } else if (strcmp(key, "git_branch_font_weight") == 0) {
            set_font_weight(&theme->git_branch_bold, value);
        } else if (strcmp(key, "autocomplete_color") == 0 ||
                   strcmp(key, "autosuggestion_color") == 0) {
            set_color(theme->autocomplete_color, value);
        } else if (strcmp(key, "autocomplete_font_weight") == 0 ||
                   strcmp(key, "autosuggestion_font_weight") == 0) {
            set_font_weight(&theme->autocomplete_bold, value);
        } else if (strcmp(key, "ls_color") == 0 || strcmp(key, "ls_file_color") == 0) {
            set_color(theme->ls_file_color, value);
        } else if (strcmp(key, "ls_directory_color") == 0) {
            set_color(theme->ls_directory_color, value);
        } else if (strcmp(key, "ls_symlink_color") == 0) {
            set_color(theme->ls_symlink_color, value);
        } else if (strcmp(key, "ls_broken_symlink_color") == 0) {
            set_color(theme->ls_broken_symlink_color, value);
        } else if (strcmp(key, "ls_executable_color") == 0) {
            set_color(theme->ls_executable_color, value);
        } else if (strcmp(key, "ls_archive_color") == 0) {
            set_color(theme->ls_archive_color, value);
        } else if (strcmp(key, "ls_old_color") == 0) {
            set_color(theme->ls_old_color, value);
        } else if (!strcmp(key, "nex_icons") || (!has_nex_icons && !strcmp(key, "fm_icons"))) {
            if (!strcmp(value, "auto") || !strcmp(value, "nerd") || !strcmp(value, "unicode") || !strcmp(value, "none")) {
                g_strlcpy(theme->fm_icons, value, sizeof(theme->fm_icons));
                has_nex_icons = !strcmp(key, "nex_icons");
            }
        } else if (strcmp(key, "ls_font_weight") == 0) {
            set_font_weight(&theme->ls_bold, value);
        } else if (strcmp(key, "module_color") == 0) {
            set_color(theme->module_color, value);
        } else if (strcmp(key, "mon_label_color") == 0) {
            set_color(theme->mon_label_color, value);
        } else if (strcmp(key, "mon_command_background") == 0) {
            set_color(theme->mon_command_background, value);
        } else if (strcmp(key, "mon_command_exe_color") == 0) {
            set_color(theme->mon_command_exe_color, value);
        } else if (strcmp(key, "mon_command_option_color") == 0) {
            set_color(theme->mon_command_option_color, value);
        } else if (strcmp(key, "mon_command_value_color") == 0) {
            set_color(theme->mon_command_value_color, value);
        } else if (strcmp(key, "mon_metadata_color") == 0) {
            set_color(theme->mon_metadata_color, value);
        } else if (strcmp(key, "mon_ok_color") == 0) {
            set_color(theme->mon_ok_color, value);
        } else if (strcmp(key, "mon_warn_color") == 0) {
            set_color(theme->mon_warn_color, value);
        } else if (strcmp(key, "mon_crit_color") == 0) {
            set_color(theme->mon_crit_color, value);
        } else if (strcmp(key, "terminal_foreground") == 0) {
            set_text(theme->terminal_foreground, sizeof(theme->terminal_foreground), value);
        } else if (strcmp(key, "normal_text_color") == 0) {
            set_text(theme->terminal_foreground, sizeof(theme->terminal_foreground), value);
        } else if (strcmp(key, "terminal_background") == 0) {
            set_text(theme->terminal_background, sizeof(theme->terminal_background), value);
        } else if (strcmp(key, "font_family") == 0) {
            set_text(theme->font_family, sizeof(theme->font_family), value);
        } else if (strcmp(key, "normal_text_font_family") == 0) {
            set_text(theme->font_family, sizeof(theme->font_family), value);
        } else if (strcmp(key, "font_weight") == 0) {
            set_font_weight(&theme->font_bold, value);
        } else if (strcmp(key, "normal_text_font_weight") == 0) {
            set_font_weight(&theme->font_bold, value);
        } else if (strcmp(key, "font_size") == 0) {
            set_integer(&theme->font_size, value, 5, 96);
        } else if (strcmp(key, "scrollback_lines") == 0) {
            set_integer(&theme->scrollback_lines, value, 0, 10000000);
        } else if (strcmp(key, "normal_text_font_size") == 0) {
            set_integer(&theme->font_size, value, 5, 96);
        } else if (strcmp(key, "section_font_height") == 0) {
            set_integer(&theme->section_font_height, value, 5, 96);
        } else if (strcmp(key, "window_width") == 0) {
            set_integer(&theme->window_width, value, 320, 16384);
        } else if (strcmp(key, "window_height") == 0) {
            set_integer(&theme->window_height, value, 240, 16384);
        } else if (strcmp(key, "pane_min_cols") == 0) {
            set_integer(&theme->pane_min_cols, value, 1, 1000);
        } else if (strcmp(key, "pane_min_rows") == 0) {
            set_integer(&theme->pane_min_rows, value, 1, 1000);
        } else if (strcmp(key, "window_opacity") == 0) {
            set_integer(&theme->window_opacity, value, 0, 100);
        } else if (strcmp(key, "tab_opacity") == 0) {
            set_integer(&theme->tab_opacity, value, 0, 100);
        } else if (strcmp(key, "tabbar_opacity") == 0) {
            set_integer(&theme->tabbar_opacity, value, 0, 100);
        } else if (strcmp(key, "editor_opacity") == 0) {
            set_integer(&theme->editor_opacity, value, 0, 100);
        } else if (strcmp(key, "wallpaper_path") == 0) {
            g_strlcpy(theme->wallpaper_path, value, sizeof(theme->wallpaper_path));
        } else if (strcmp(key, "wallpaper_mode") == 0) {
            g_strlcpy(theme->wallpaper_mode, value, sizeof(theme->wallpaper_mode));
        } else if (strcmp(key, "wallpaper_dim") == 0) {
            set_integer(&theme->wallpaper_dim, value, 0, 100);
        } else if (strcmp(key, "wallpaper_opacity") == 0) {
            set_integer(&theme->wallpaper_opacity, value, 0, 100);
        } else if (strcmp(key, "wallpaper_animate") == 0) {
            g_strlcpy(theme->wallpaper_animate, value, sizeof(theme->wallpaper_animate));
        } else if (strcmp(key, "wallpaper_pause_on_battery") == 0) {
            theme->wallpaper_pause_on_battery = strcmp(value, "true") == 0;
        } else {
            fprintf(stderr, "Nieves: %s:%zu: opción desconocida: %s.\n", selected_path, line_number, key);
        }
    }

    if (ferror(file)) {
        fprintf(stderr, "Nieves: no se pudo leer el tema %s: %s\n", selected_path, strerror(errno));
    }
    fclose(file);
    free(user_path);
    set_prompt_color_defaults(theme);
    warn_similar_indicator_color(theme);
}

static int write_profile(const Theme *theme, const char *name, int replace)
{
    char suffix[80];
    char *directory;
    char *path;
    char *temporary;
    FILE *file;
    int descriptor;
    int success = 0;

    if (!valid_profile_name(name) || strcmp(name, "default") == 0 || strcmp(name, "config") == 0) {
        fprintf(stderr, "Nieves: nombre de perfil inválido: %s\n", name);
        return 0;
    }
    directory = user_config_path("profiles");
    snprintf(suffix, sizeof(suffix), "profiles/%s.conf", name);
    path = user_config_path(suffix);
    if (directory == NULL || path == NULL) {
        fprintf(stderr, "Nieves: no se pudo preparar la ruta del perfil.\n");
        free(directory);
        free(path);
        return 0;
    }
    if (g_mkdir_with_parents(directory, 0700) != 0) {
        fprintf(stderr, "Nieves: no se pudo crear %s: %s\n", directory, strerror(errno));
        goto done;
    }
    temporary = g_strdup_printf("%s/.profile-XXXXXX", directory);
    descriptor = mkstemp(temporary);
    if (descriptor < 0) {
        fprintf(stderr, "Nieves: no se pudo guardar el perfil: %s\n", strerror(errno));
        g_free(temporary);
        goto done;
    }
    file = fdopen(descriptor, "w");
    if (file == NULL) {
        fprintf(stderr, "Nieves: no se pudo guardar el perfil: %s\n", strerror(errno));
        close(descriptor);
    } else {
        char duration[G_ASCII_DTOSTR_BUF_SIZE];

        g_ascii_dtostr(duration, sizeof(duration), theme->status_min_duration);
        fprintf(file,
                "prompt_color=%s\nuser_section_color=%s\nhost_section_color=%s\n"
                "directory_section_color=%s\nsymbol_section_color=%s\n"
                "user_section_font_weight=%s\nhost_section_font_weight=%s\n"
                "directory_section_font_weight=%s\nsymbol_section_font_weight=%s\n"
                "git_branch_color=%s\ngit_branch_font_weight=%s\ngit_show_dirty=%s\n"
                "git_show_ahead_behind=%s\ngit_ahead_color=%s\ngit_behind_color=%s\n"
                "status_ok_color=%s\nstatus_error_color=%s\nstatus_min_duration=%s\nstatus_show=%s\n"
                "autocomplete_color=%s\nautocomplete_font_weight=%s\n"
                "ls_color=%s\nls_directory_color=%s\nls_symlink_color=%s\n"
                "ls_broken_symlink_color=%s\nls_executable_color=%s\n"
                "ls_archive_color=%s\nls_old_color=%s\nls_font_weight=%s\nnex_icons=%s\n"
                "module_color=%s\nmon_label_color=%s\nmon_ok_color=%s\nmon_warn_color=%s\nmon_crit_color=%s\n"
                "mon_command_background=%s\nmon_command_exe_color=%s\nmon_command_option_color=%s\nmon_command_value_color=%s\n"
                "mon_metadata_color=%s\n"
                "normal_text_color=%s\nterminal_background=%s\n"
                "normal_text_font_family=%s\nnormal_text_font_weight=%s\n"
                "normal_text_font_size=%d\nsection_font_height=%d\nwindow_width=%d\nwindow_height=%d\n"
                "window_opacity=%d\n",
                theme->prompt_color, theme->user_section_color, theme->host_section_color,
                theme->directory_section_color, theme->symbol_section_color,
                theme->user_section_bold ? "bold" : "normal", theme->host_section_bold ? "bold" : "normal",
                theme->directory_section_bold ? "bold" : "normal", theme->symbol_section_bold ? "bold" : "normal",
                theme->git_branch_color, theme->git_branch_bold ? "bold" : "normal",
                theme->git_show_dirty ? "true" : "false",
                theme->git_show_ahead_behind ? "true" : "false", theme->git_ahead_color, theme->git_behind_color,
                theme->status_ok_color, theme->status_error_color, duration,
                theme->status_show ? "true" : "false",
                theme->autocomplete_color, theme->autocomplete_bold ? "bold" : "normal",
                theme->ls_file_color, theme->ls_directory_color, theme->ls_symlink_color,
                theme->ls_broken_symlink_color, theme->ls_executable_color,
                theme->ls_archive_color, theme->ls_old_color, theme->ls_bold ? "bold" : "normal",
                theme->fm_icons,
                theme->module_color, theme->mon_label_color, theme->mon_ok_color,
                theme->mon_warn_color, theme->mon_crit_color, theme->mon_command_background,
                theme->mon_command_exe_color, theme->mon_command_option_color, theme->mon_command_value_color,
                theme->mon_metadata_color,
                theme->terminal_foreground, theme->terminal_background,
                theme->font_family, theme->font_bold ? "bold" : "normal",
                theme->font_size, theme->section_font_height, theme->window_width, theme->window_height,
                theme->window_opacity);
        for (int index = 0; index < REQ_COLOR_COUNT; index++)
            fprintf(file, "%s=%s\n", req_color_keys[index], theme->req_colors[index]);
        fprintf(file, "req_history=%s\n", theme->req_history ? "true" : "false");
        if (theme->tab_opacity >= 0) fprintf(file, "tab_opacity=%d\n", theme->tab_opacity);
        fprintf(file, "tabbar_opacity=%d\neditor_opacity=%d\n", theme->tabbar_opacity, theme->editor_opacity);
        fprintf(file, "pane_min_cols=%d\npane_min_rows=%d\n", theme->pane_min_cols, theme->pane_min_rows);
        fprintf(file, "scrollback_lines=%d\n", theme->scrollback_lines);
        if (theme->tab_indicator_color[0] != '\0') fprintf(file, "tab_indicator_color=%s\n", theme->tab_indicator_color);
        g_ascii_dtostr(duration, sizeof(duration), theme->notify_min_duration);
        fprintf(file, "tab_indicators=%s\ntab_indicator_animate=%s\nnotify_min_duration=%s\nnotify=%s\n",
            theme->tab_indicators ? "true" : "false", theme->tab_indicator_animate ? "true" : "false",
            duration, theme->notify_unfocused ? "unfocused" : "never");
        fprintf(file, "wallpaper_path=%s\nwallpaper_mode=%s\nwallpaper_dim=%d\nwallpaper_opacity=%d\nwallpaper_animate=%s\nwallpaper_pause_on_battery=%s\n",
            theme->wallpaper_path, theme->wallpaper_mode, theme->wallpaper_dim, theme->wallpaper_opacity,
            theme->wallpaper_animate, theme->wallpaper_pause_on_battery ? "true" : "false");
        if (theme->arroba_section_color[0] != '\0') {
            fprintf(file, "arroba_section_color=%s\n", theme->arroba_section_color);
        }
        if (ferror(file)) {
            fprintf(stderr, "Nieves: no se pudo escribir el perfil %s.\n", path);
            fclose(file);
        } else if (fclose(file) != 0) {
            fprintf(stderr, "Nieves: no se pudo guardar el perfil %s: %s\n", path, strerror(errno));
        } else if (replace) {
            struct stat status;

            if (lstat(path, &status) != 0) {
                fprintf(stderr, "Nieves: no se pudo actualizar el perfil %s: %s\n", path, strerror(errno));
            } else if (!S_ISREG(status.st_mode)) {
                fprintf(stderr, "Nieves: el perfil %s no es un archivo regular.\n", path);
            } else if (rename(temporary, path) != 0) {
                fprintf(stderr, "Nieves: no se pudo actualizar el perfil %s: %s\n", path, strerror(errno));
            } else {
                success = 1;
            }
        } else if (link(temporary, path) != 0) {
            fprintf(stderr, "Nieves: no se pudo guardar el perfil %s: %s\n", path, strerror(errno));
        } else {
            success = 1;
        }
    }
    unlink(temporary);
    g_free(temporary);
done:
    free(directory);
    free(path);
    return success;
}

int theme_save_profile(const Theme *theme, const char *name)
{
    return write_profile(theme, name, 0);
}

int theme_update_profile(const Theme *theme, const char *name)
{
    return write_profile(theme, name, 1);
}

char *theme_profile_edit_path(const char *name)
{
    char suffix[80];
    char *path;
    struct stat status;
    if (!valid_profile_name(name) || strcmp(name, "default") == 0 || strcmp(name, "config") == 0) {
        fprintf(stderr, "profile: nombre de perfil editable inválido: %s\n", name);
        return NULL;
    }
    snprintf(suffix, sizeof(suffix), "profiles/%s.conf", name);
    path = user_config_path(suffix);
    if (path == NULL || lstat(path, &status) != 0 || !S_ISREG(status.st_mode)) {
        fprintf(stderr, "profile: el perfil no existe o no es un archivo regular: %s (crea uno con profile -c)\n", name);
        free(path);
        return NULL;
    }
    return path;
}

static int selected_profile_available(void)
{
    const char *profile = getenv("NIEVES_PROFILE");
    const char *selected_path;
    char *user_path;
    FILE *file;

    if (profile == NULL || profile[0] == '\0') return 1;
    file = open_theme("theme.conf", &user_path, &selected_path);
    free(user_path);
    if (file == NULL) return 0;
    fclose(file);
    return 1;
}

int theme_activate_profile(const char *name)
{
    char *previous = g_strdup(getenv("NIEVES_PROFILE"));
    int success = 0;

    if (!valid_profile_name(name)) {
        fprintf(stderr, "Nieves: nombre de perfil inválido: %s\n", name);
    } else if (g_setenv("NIEVES_PROFILE", name, TRUE) && selected_profile_available()) {
        success = 1;
    }
    if (!success) {
        if (previous != NULL) g_setenv("NIEVES_PROFILE", previous, TRUE);
        else g_unsetenv("NIEVES_PROFILE");
    }
    g_free(previous);
    return success;
}

int theme_select_profile(const char *name)
{
    char *previous = g_strdup(getenv("NIEVES_PROFILE"));
    char *directory = NULL;
    char *path = NULL;
    GError *error = NULL;
    int success = 0;

    if (!theme_activate_profile(name)) goto done;
    directory = user_config_path("");
    path = user_config_path("selected-profile");
    if (directory == NULL || path == NULL || g_mkdir_with_parents(directory, 0700) != 0) {
        fprintf(stderr, "Nieves: no se pudo preparar la selección del perfil.\n");
        goto done;
    }
    if (!g_file_set_contents_full(path, name, -1, G_FILE_SET_CONTENTS_CONSISTENT, 0600, &error)) {
        fprintf(stderr, "Nieves: no se pudo guardar la selección: %s\n", error->message);
        g_clear_error(&error);
        goto done;
    }
    success = 1;
done:
    if (!success) {
        if (previous != NULL) g_setenv("NIEVES_PROFILE", previous, TRUE);
        else g_unsetenv("NIEVES_PROFILE");
    }
    g_free(previous);
    free(directory);
    free(path);
    return success;
}

static void restore_selected_profile(void)
{
    char *path;
    char *name = NULL;

    if (getenv("NIEVES_PROFILE") != NULL && getenv("NIEVES_PROFILE")[0] != '\0') return;
    path = user_config_path("selected-profile");
    if (path != NULL && g_file_get_contents(path, &name, NULL, NULL)) {
        g_strstrip(name);
        if (!valid_profile_name(name) || !g_setenv("NIEVES_PROFILE", name, TRUE) ||
            !selected_profile_available()) {
            fprintf(stderr, "Nieves: se ignoró la selección de perfil guardada.\n");
            g_unsetenv("NIEVES_PROFILE");
        }
    }
    g_free(name);
    free(path);
}

static gint compare_profile_names(gconstpointer left, gconstpointer right)
{
    return strcmp(*(const char *const *)left, *(const char *const *)right);
}

int theme_config_profile_available(void)
{
    char *path = user_config_path("theme.conf");
    FILE *file = path != NULL ? open_theme_file(path) : NULL;

    free(path);
    if (file == NULL) return 0;
    fclose(file);
    return 1;
}

int theme_list_profiles(void)
{
    char *directory = user_config_path("profiles");
    GError *error = NULL;
    GDir *dir;
    const char *entry;
    GPtrArray *names;
    size_t index;

    if (directory == NULL) {
        fprintf(stderr, "Nieves: no se pudo preparar la ruta de perfiles.\n");
        return 0;
    }
    dir = g_dir_open(directory, 0, &error);
    if (dir == NULL) {
        if (error->code != G_FILE_ERROR_NOENT) {
            fprintf(stderr, "Nieves: no se pudo listar %s: %s\n", directory, error->message);
            g_error_free(error);
            free(directory);
            return 0;
        }
        g_error_free(error);
        free(directory);
        return 1;
    }
    names = g_ptr_array_new_with_free_func(g_free);
    while ((entry = g_dir_read_name(dir)) != NULL) {
        size_t length = strlen(entry);
        char *name;
        char *path;

        if (length <= 5 || strcmp(entry + length - 5, ".conf") != 0) continue;
        name = g_strndup(entry, length - 5);
        path = g_build_filename(directory, entry, NULL);
        if (valid_profile_name(name) && g_file_test(path, G_FILE_TEST_IS_REGULAR)) {
            g_ptr_array_add(names, name);
        } else {
            g_free(name);
        }
        g_free(path);
    }
    g_dir_close(dir);
    g_ptr_array_sort(names, compare_profile_names);
    for (index = 0; index < names->len; index++) puts(g_ptr_array_index(names, index));
    g_ptr_array_free(names, TRUE);
    free(directory);
    return 1;
}

int theme_delete_profile(const char *name)
{
    char suffix[80];
    char *path;
    char *selection_path;
    char *selection = NULL;
    GError *error = NULL;
    int result;

    if (!valid_profile_name(name) || strcmp(name, "default") == 0 || strcmp(name, "config") == 0) {
        fprintf(stderr, "Nieves: nombre de perfil inválido: %s\n", name);
        return 0;
    }
    selection_path = user_config_path("selected-profile");
    if (selection_path == NULL ||
        (!g_file_get_contents(selection_path, &selection, NULL, &error) &&
         !g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_NOENT))) {
        fprintf(stderr, "profile: no se pudo comprobar el perfil seleccionado%s%s\n",
                error != NULL ? ": " : "", error != NULL ? error->message : "");
        g_clear_error(&error);
        free(selection_path);
        return 0;
    }
    g_clear_error(&error);
    free(selection_path);
    if ((selection != NULL && strcmp(g_strstrip(selection), name) == 0) ||
        g_strcmp0(getenv("NIEVES_PROFILE"), name) == 0) {
        fprintf(stderr, "profile: desactiva el perfil seleccionado antes de eliminarlo\n");
        g_free(selection);
        return 0;
    }
    g_free(selection);
    snprintf(suffix, sizeof(suffix), "profiles/%s.conf", name);
    path = user_config_path(suffix);
    if (path == NULL) {
        fprintf(stderr, "Nieves: no se pudo preparar la ruta del perfil.\n");
        return 0;
    }
    result = unlink(path);
    if (result != 0) {
        fprintf(stderr, "Nieves: no se pudo eliminar el perfil %s: %s\n", path, strerror(errno));
    } else {
        printf("Perfil eliminado: %s\n", name);
    }
    free(path);
    return result == 0;
}

int theme_profile_options(int argc, char **argv)
{
    if (argc == 2 && (strcmp(argv[1], "--list-profiles") == 0 || strcmp(argv[1], "--lp") == 0)) {
        return theme_list_profiles() ? 1 : -1;
    }
    if (argc == 3 && (strcmp(argv[1], "--delete-profile") == 0 || strcmp(argv[1], "--dp") == 0)) {
        return theme_delete_profile(argv[2]) ? 1 : -1;
    }
    if (argc == 3 && (strcmp(argv[1], "--profile") == 0 || strcmp(argv[1], "--p") == 0 ||
                      strcmp(argv[1], "-p") == 0)) {
        if (!valid_profile_name(argv[2])) {
            fprintf(stderr, "Nieves: nombre de perfil inválido: %s\n", argv[2]);
            return -1;
        }
        if (!g_setenv("NIEVES_PROFILE", argv[2], TRUE)) {
            fprintf(stderr, "Nieves: no se pudo seleccionar el perfil.\n");
            return -1;
        }
        return selected_profile_available() ? 0 : -1;
    }
    if (argc == 3 && (strcmp(argv[1], "--save-profile") == 0 || strcmp(argv[1], "--sp") == 0)) {
        Theme theme;

        restore_selected_profile();
        if (!selected_profile_available()) return -1;
        theme_load(&theme, "theme.conf");
        if (!theme_save_profile(&theme, argv[2])) return -1;
        printf("Perfil guardado: %s\n", argv[2]);
        return 1;
    }
    if (argc == 1) {
        restore_selected_profile();
        return selected_profile_available() ? 0 : -1;
    }
    return 2;
}

const char *theme_ansi_code(const char *color)
{
    size_t index;
    static char true_color_code[32];

    for (index = 0; index < sizeof(colors) / sizeof(colors[0]); index++) {
        if (strcmp(color, colors[index].name) == 0) {
            return colors[index].code;
        }
    }

    if (strlen(color) == 7 && color[0] == '#') {
        unsigned int red;
        unsigned int green;
        unsigned int blue;

        if (sscanf(color + 1, "%2x%2x%2x", &red, &green, &blue) == 3) {
            snprintf(true_color_code, sizeof(true_color_code), "38;2;%u;%u;%u",
                     red, green, blue);
            return true_color_code;
        }
    }
    return "0";
}