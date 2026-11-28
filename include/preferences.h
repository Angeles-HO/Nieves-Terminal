#ifndef NIEVES_PREFERENCES_H
#define NIEVES_PREFERENCES_H

#include "app_init.h"

typedef struct {
    Theme theme;
    char *profile;
    void (*apply_rest_theme)(GtkWindow *window, const Theme *theme);
    void (*apply_wallpaper)(GtkWindow *window, const Theme *theme);
    gboolean (*prepare_wallpaper)(Theme *theme);
    gboolean (*preview_wallpaper)(GtkPicture *picture, VteTerminal *terminal, const Theme *theme);
} PreferencesState;

void preferences_open(GtkWindow *parent, VteTerminal *terminal, PreferencesState *state);

#endif