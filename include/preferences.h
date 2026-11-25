#ifndef NIEVES_PREFERENCES_H
#define NIEVES_PREFERENCES_H

#include "app_init.h"

typedef struct {
    Theme theme;
    char *profile;
} PreferencesState;

void preferences_open(GtkWindow *parent, VteTerminal *terminal, PreferencesState *state);

#endif