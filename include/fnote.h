#ifndef NIEVES_FNOTE_H
#define NIEVES_FNOTE_H

#include <glib.h>

#define FNOTE_MAX_BYTES (10 * 1024 * 1024)

char *fnote_project_directory(const char *base, const char *cwd);
char *fnote_base_directory(void);
gboolean fnote_open_in_tab(void);
GPtrArray *fnote_list(const char *base, const char *cwd, GError **error);
gboolean fnote_write(const char *path, const char *cwd, const char *text, GError **error);
char *fnote_read(const char *path, const char *cwd, GError **error);
char *fnote_read_project(const char *path, GError **error);

#endif