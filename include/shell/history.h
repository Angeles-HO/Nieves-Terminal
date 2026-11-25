#ifndef NIEVES_SHELL_HISTORY_H
#define NIEVES_SHELL_HISTORY_H

#include <stddef.h>

void shell_history_load(void);
void shell_history_save(void);
void shell_history_free(void);
void shell_history_add(const char *command);
size_t shell_history_count(void);
const char *shell_history_get(size_t position);
const char *shell_history_find_prefix(const char *prefix, size_t length);

#endif
