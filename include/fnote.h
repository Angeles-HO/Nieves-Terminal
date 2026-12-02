#ifndef NIEVES_FNOTE_H
#define NIEVES_FNOTE_H

#include <glib.h>

#define FNOTE_MAX_BYTES (10 * 1024 * 1024)
#define FNOTE_MAX_NOTE_BYTES (G_MAXINT - 8192)
#define FNOTE_CAPTURE_NONE (-2)
#define FNOTE_CAPTURE_ACTIVE (-1)
#define FNOTE_EDITOR_MAX_BYTES (2 * 1024 * 1024)
#define FNOTE_EDITOR_MAX_LINE 5000

typedef struct {
	guint64 size, lines, longest;
	gboolean binary, safe;
} FnoteEditorAnalysis;

char *fnote_project_directory(const char *base, const char *cwd);
char *fnote_project_root(const char *cwd);
char *fnote_sanitize_name(const char *name);
char *fnote_note_name(const char *path, gint64 *timestamp);
char *fnote_note_filename(const char *name, gint64 timestamp);
char *fnote_base_directory(void);
char *fnote_config_value(const char *key);
gsize fnote_editor_limit(const char *key, gsize fallback, gboolean size);
gboolean fnote_editor_analyze(const char *path, FnoteEditorAnalysis *analysis, GError **error);
char *fnote_external_editor(gboolean *configured_command);
char **fnote_editor_arguments(const char *editor, const char *path, guint line, GError **error);
gboolean fnote_open_in_tab(void);
gboolean fnote_run_open(void);
GPtrArray *fnote_list(const char *base, const char *cwd, GError **error);
gboolean fnote_write(const char *path, const char *cwd, const char *text, GError **error);
gboolean fnote_write_capture(const char *path, const char *cwd, const char *text, int capture_status, GError **error);
gboolean fnote_write_capture_parts(const char *path, const char *cwd, const char *const *parts, int capture_status, GError **error);
char *fnote_read(const char *path, const char *cwd, GError **error);
char *fnote_read_capture(const char *path, const char *cwd, int *capture_status, GError **error);
char *fnote_read_capture_bounded(const char *path, const char *cwd, int *capture_status, gsize max_bytes, GError **error);
char *fnote_read_project(const char *path, GError **error);

#endif