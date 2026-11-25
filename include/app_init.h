#ifndef NIEVES_APP_INIT_H
#define NIEVES_APP_INIT_H

#include <gtk/gtk.h>
#include <vte/vte.h>

#include "theme.h"

void app_initialize_terminal(GtkWindow *window, VteTerminal *terminal, Theme *theme);
void app_apply_terminal_theme(VteTerminal *terminal, const Theme *theme);
void app_apply_window_opacity(GtkWindow *window, const Theme *theme);
void app_set_window_icon(GtkWindow *window);
char *app_project_file(const char *relative_path);

#endif
