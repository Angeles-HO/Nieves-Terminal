#ifndef NIEVES_THEME_H
#define NIEVES_THEME_H

#define THEME_COLOR_LENGTH 16
#define THEME_TEXT_LENGTH 128
#define THEME_WALLPAPER_PATH_LENGTH 4096

typedef enum {
    REQ_METHOD, REQ_URL, REQ_VARIABLE, REQ_HEADER, REQ_COMMENT, REQ_SEPARATOR, REQ_SEND,
    REQ_STATUS_2XX, REQ_STATUS_3XX, REQ_STATUS_4XX, REQ_STATUS_5XX,
    REQ_JSON_KEY, REQ_JSON_STRING, REQ_JSON_NUMBER, REQ_JSON_LITERAL, REQ_COLOR_COUNT
} ReqColor;

extern const char *const req_color_keys[REQ_COLOR_COUNT];

typedef struct {
    char prompt_color[THEME_COLOR_LENGTH];
    char user_section_color[THEME_COLOR_LENGTH];
    char host_section_color[THEME_COLOR_LENGTH];
    char arroba_section_color[THEME_COLOR_LENGTH];
    char directory_section_color[THEME_COLOR_LENGTH];
    char symbol_section_color[THEME_COLOR_LENGTH];
    char git_branch_color[THEME_COLOR_LENGTH];
    char git_ahead_color[THEME_COLOR_LENGTH];
    char git_behind_color[THEME_COLOR_LENGTH];
    int user_section_bold;
    int host_section_bold;
    int directory_section_bold;
    int symbol_section_bold;
    int git_branch_bold;
    int git_show_dirty;
    int git_show_ahead_behind;
    char status_ok_color[THEME_COLOR_LENGTH];
    char status_error_color[THEME_COLOR_LENGTH];
    double status_min_duration;
    int status_show;
    char tab_indicator_color[THEME_COLOR_LENGTH];
    int tab_indicators;
    int tab_indicator_animate;
    double notify_min_duration;
    int notify_unfocused;
    char autocomplete_color[THEME_COLOR_LENGTH];
    int autocomplete_bold;
    char ls_file_color[THEME_COLOR_LENGTH];
    char ls_directory_color[THEME_COLOR_LENGTH];
    char ls_symlink_color[THEME_COLOR_LENGTH];
    char ls_broken_symlink_color[THEME_COLOR_LENGTH];
    char ls_executable_color[THEME_COLOR_LENGTH];
    char ls_archive_color[THEME_COLOR_LENGTH];
    char ls_old_color[THEME_COLOR_LENGTH];
    char fm_icons[16];
    int ls_bold;
    char module_color[THEME_COLOR_LENGTH];
    char mon_label_color[THEME_COLOR_LENGTH];
    char mon_command_background[THEME_COLOR_LENGTH];
    char mon_command_exe_color[THEME_COLOR_LENGTH];
    char mon_command_option_color[THEME_COLOR_LENGTH];
    char mon_command_value_color[THEME_COLOR_LENGTH];
    char mon_metadata_color[THEME_COLOR_LENGTH];
    char mon_ok_color[THEME_COLOR_LENGTH];
    char mon_warn_color[THEME_COLOR_LENGTH];
    char mon_crit_color[THEME_COLOR_LENGTH];
    char req_colors[REQ_COLOR_COUNT][THEME_COLOR_LENGTH];
    int req_history;
    char terminal_foreground[THEME_TEXT_LENGTH];
    char terminal_background[THEME_TEXT_LENGTH];
    char font_family[THEME_TEXT_LENGTH];
    int font_bold;
    int font_size;
    int scrollback_lines;
    int section_font_height;
    int window_width;
    int window_height;
    int pane_min_cols;
    int pane_min_rows;
    int window_opacity;
    int tab_opacity;
    int tabbar_opacity;
    int editor_opacity;
    char wallpaper_path[THEME_WALLPAPER_PATH_LENGTH];
    char wallpaper_mode[8];
    int wallpaper_dim;
    int wallpaper_opacity;
    char wallpaper_animate[8];
    int wallpaper_pause_on_battery;
} Theme;

void theme_load(Theme *theme, const char *path);
int theme_save_profile(const Theme *theme, const char *name);
int theme_update_profile(const Theme *theme, const char *name);
char *theme_profile_edit_path(const char *name);
int theme_activate_profile(const char *name);
int theme_select_profile(const char *name);
int theme_delete_profile(const char *name);
int theme_config_profile_available(void);
int theme_list_profiles(void);
int theme_profile_options(int argc, char **argv);
const char *theme_ansi_code(const char *color);

#endif