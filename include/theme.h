#ifndef NIEVES_THEME_H
#define NIEVES_THEME_H

#define THEME_COLOR_LENGTH 16
#define THEME_TEXT_LENGTH 128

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
    char autocomplete_color[THEME_COLOR_LENGTH];
    int autocomplete_bold;
    char ls_file_color[THEME_COLOR_LENGTH];
    char ls_directory_color[THEME_COLOR_LENGTH];
    char ls_symlink_color[THEME_COLOR_LENGTH];
    char ls_broken_symlink_color[THEME_COLOR_LENGTH];
    char ls_executable_color[THEME_COLOR_LENGTH];
    char ls_archive_color[THEME_COLOR_LENGTH];
    char ls_old_color[THEME_COLOR_LENGTH];
    int ls_bold;
    char module_color[THEME_COLOR_LENGTH];
    char mon_label_color[THEME_COLOR_LENGTH];
    char mon_ok_color[THEME_COLOR_LENGTH];
    char mon_warn_color[THEME_COLOR_LENGTH];
    char mon_crit_color[THEME_COLOR_LENGTH];
    char terminal_foreground[THEME_TEXT_LENGTH];
    char terminal_background[THEME_TEXT_LENGTH];
    char font_family[THEME_TEXT_LENGTH];
    int font_bold;
    int font_size;
    int section_font_height;
    int window_width;
    int window_height;
    int window_opacity;
} Theme;

void theme_load(Theme *theme, const char *path);
int theme_save_profile(const Theme *theme, const char *name);
int theme_update_profile(const Theme *theme, const char *name);
int theme_activate_profile(const char *name);
int theme_select_profile(const char *name);
int theme_config_profile_available(void);
int theme_list_profiles(void);
int theme_profile_options(int argc, char **argv);
const char *theme_ansi_code(const char *color);

#endif