#define _GNU_SOURCE
#include "fnote.h"

#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static gboolean valid_project(const char *cwd)
{
    return cwd != NULL && g_path_is_absolute(cwd) && g_utf8_validate(cwd, -1, NULL) &&
           strchr(cwd, '\n') == NULL && strchr(cwd, '\r') == NULL && strstr(cwd, "-->") == NULL;
}

char *fnote_project_root(const char *cwd)
{
    char *repository = NULL;
    char *arguments[] = {"git", "-C", (char *)cwd, "rev-parse", "--show-toplevel", NULL};
    int status = 0;
    if (!valid_project(cwd)) return NULL;
    if (!g_spawn_sync(NULL, arguments, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
                      NULL, NULL, &repository, NULL, &status, NULL) ||
        !g_spawn_check_wait_status(status, NULL)) g_clear_pointer(&repository, g_free);
    if (repository != NULL) {
        gsize length = strlen(repository);
        if (length > 0 && repository[length - 1] == '\n') repository[length - 1] = '\0';
        if (!valid_project(repository)) g_clear_pointer(&repository, g_free);
    }
    return repository != NULL ? repository : g_canonicalize_filename(cwd, NULL);
}

char *fnote_project_directory(const char *base, const char *cwd)
{
    char *name, *repository, *result;
    if (base == NULL || !g_path_is_absolute(base) || !valid_project(cwd)) return NULL;
    repository = fnote_project_root(cwd);
    if (repository == NULL) return NULL;
    name = g_path_get_basename(repository);
    result = g_build_filename(base, name, NULL);
    g_free(repository);
    g_free(name);
    return result;
}

char *fnote_sanitize_name(const char *name)
{
    GString *clean;
    char *result;
    if (name == NULL || !g_utf8_validate(name, -1, NULL)) return NULL;
    clean = g_string_new(NULL);
    for (const char *cursor = name; *cursor != '\0'; cursor = g_utf8_next_char(cursor)) {
        gunichar character = g_utf8_get_char(cursor);
        if (character == '/' || g_unichar_iscntrl(character)) continue;
        if (g_unichar_isspace(character)) g_string_append_c(clean, '-');
        else g_string_append_unichar(clean, character);
    }
    if (g_str_has_suffix(clean->str, ".md")) g_string_truncate(clean, clean->len - 3);
    if (clean->len == 0 || clean->len > 230 || strspn(clean->str, "-") == clean->len ||
        strcmp(clean->str, ".") == 0 || strcmp(clean->str, "..") == 0) {
        g_string_free(clean, TRUE);
        return NULL;
    }
    result = g_string_free(clean, FALSE);
    return result;
}

char *fnote_note_name(const char *path, gint64 *timestamp)
{
    char *name = g_path_get_basename(path), *separator;
    if (timestamp != NULL) *timestamp = 0;
    if (g_str_has_suffix(name, ".md")) name[strlen(name) - 3] = '\0';
    separator = strrchr(name, '-');
    if (separator != NULL && strlen(separator + 1) >= 12 && strlen(separator + 1) <= 19 &&
        strspn(separator + 1, "0123456789") == strlen(separator + 1)) {
        char *end;
        gint64 value;
        errno = 0;
        value = g_ascii_strtoll(separator + 1, &end, 10);
        if (errno == 0 && *end == '\0' && value > 0) {
            *separator = '\0';
            if (timestamp != NULL) *timestamp = value;
        }
    }
    return name;
}

char *fnote_note_filename(const char *name, gint64 timestamp)
{
    return g_strdup_printf("%s-%" G_GINT64_FORMAT ".md", name, timestamp);
}

char *fnote_config_value(const char *key)
{
    const char *config_home = g_getenv("XDG_CONFIG_HOME");
    char *config_dir, *path, *contents = NULL, *result = NULL;
    if (config_home != NULL && g_path_is_absolute(config_home)) config_dir = g_strdup(config_home);
    else config_dir = g_build_filename(g_get_home_dir(), ".config", NULL);
    path = g_build_filename(config_dir, "nieves-terminal", "nieves.conf", NULL);
    if (g_file_get_contents(path, &contents, NULL, NULL)) {
        char **lines = g_strsplit(contents, "\n", -1);
        for (guint index = 0; lines[index] != NULL; index++) {
            char *line = g_strstrip(lines[index]);
            char *separator = strchr(line, '=');
            if (separator == NULL || *line == '#') continue;
            *separator = '\0';
            if (strcmp(g_strstrip(line), key) == 0) {
                char *value = g_strstrip(separator + 1);
                g_free(result);
                result = g_strdup(value);
            }
        }
        g_strfreev(lines);
    }
    g_free(contents);
    g_free(path);
    g_free(config_dir);
    return result;
}

gsize fnote_editor_limit(const char *key, gsize fallback, gboolean size)
{
    g_autofree char *value = fnote_config_value(key);
    char *end;
    guint64 number, factor = 1;
    if (!value || !g_ascii_isdigit(*value)) return fallback;
    errno = 0;
    number = g_ascii_strtoull(value, &end, 10);
    while (g_ascii_isspace(*end)) end++;
    if (size && !g_ascii_strcasecmp(end, "kb")) factor = 1024;
    else if (size && !g_ascii_strcasecmp(end, "mb")) factor = 1024 * 1024;
    else if (*end && (!size || g_ascii_strcasecmp(end, "b"))) return fallback;
    if (errno || number > fallback / factor) return fallback;
    return MAX((gsize)(number * factor), 1);
}

char *fnote_external_editor(gboolean *configured_command)
{
    char *editor = fnote_config_value("editor_command");
    *configured_command = editor && *editor;
    if (*configured_command) return editor;
    g_free(editor);
    const char *value = g_getenv("VISUAL");
    if (!value || !*value) value = g_getenv("EDITOR");
    return value && *value ? g_strdup(value) : NULL;
}

char **fnote_editor_arguments(const char *editor, const char *path, guint line, GError **error)
{
    int count;
    g_auto(GStrv) parsed = NULL;
    if (!g_shell_parse_argv(editor, &count, &parsed, error)) return NULL;
    g_autofree char *line_text = g_strdup_printf("%u", line);
    char **arguments = g_new0(char *, count + 2);
    for (int index = 0; index < count; index++) {
        g_auto(GStrv) pieces = g_strsplit(parsed[index], "{line}", -1);
        g_autofree char *with_line = g_strjoinv(line_text, pieces);
        g_auto(GStrv) path_pieces = g_strsplit(with_line, "{file}", -1);
        arguments[index] = g_strjoinv(path, path_pieces);
    }
    if (!strstr(editor, "{file}")) arguments[count] = g_strdup(path);
    return arguments;
}

gboolean fnote_editor_analyze(const char *path, FnoteEditorAnalysis *analysis, GError **error)
{
    int descriptor = g_open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOFOLLOW, 0);
    struct stat status;
    char buffer[65540];
    gsize pending = 0;
    guint64 current = 0;
    gboolean last_newline = FALSE;
    memset(analysis, 0, sizeof(*analysis));
    if (descriptor < 0) goto io_error;
    if (fstat(descriptor, &status) != 0) goto io_error;
    if (!S_ISREG(status.st_mode)) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "El archivo no es regular");
        close(descriptor);
        return FALSE;
    }
    for (;;) {
        ssize_t count = read(descriptor, buffer + pending, 65536);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) goto io_error;
        analysis->size += (guint64)count;
        gsize length = pending + (gsize)count, offset = 0;
        while (offset < length) {
            gunichar character;
            if (buffer[offset] == '\0') {
                analysis->binary = TRUE;
                character = 0;
            } else character = g_utf8_get_char_validated(buffer + offset, length - offset);
            if (character == (gunichar)-2 && count > 0) break;
            if (character == (gunichar)-1 || character == (gunichar)-2) {
                analysis->binary = TRUE;
                offset++;
                current++;
                last_newline = FALSE;
                continue;
            }
            offset += character == 0 ? 1 : (gsize)(g_utf8_next_char(buffer + offset) - (buffer + offset));
            if (character == '\n') {
                analysis->longest = MAX(analysis->longest, current);
                analysis->lines++;
                current = 0;
                last_newline = TRUE;
            } else {
                current++;
                last_newline = FALSE;
            }
        }
        pending = length - offset;
        memmove(buffer, buffer + offset, pending);
        if (!count) break;
    }
    close(descriptor);
    analysis->longest = MAX(analysis->longest, current);
    if (analysis->size && !last_newline) analysis->lines++;
    analysis->safe = !analysis->binary &&
        analysis->size <= fnote_editor_limit("editor_max_size", FNOTE_EDITOR_MAX_BYTES, TRUE) &&
        analysis->longest <= fnote_editor_limit("editor_max_line", FNOTE_EDITOR_MAX_LINE, FALSE);
    return TRUE;
io_error:
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s", g_strerror(errno));
    if (descriptor >= 0) close(descriptor);
    return FALSE;
}

char *fnote_base_directory(void)
{
    char *result = fnote_config_value("fnote_dir");
    const char *desktop = g_get_user_special_dir(G_USER_DIRECTORY_DESKTOP);
    if (result != NULL && !g_path_is_absolute(result)) g_clear_pointer(&result, g_free);
    if (result == NULL && desktop != NULL) result = g_build_filename(desktop, "fnote", NULL);
    return result;
}

gboolean fnote_open_in_tab(void)
{
    char *value = fnote_config_value("fnote_open");
    gboolean result = g_strcmp0(value, "tab") == 0;
    g_free(value);
    return result;
}

gboolean fnote_run_open(void)
{
    char *value = fnote_config_value("fnote_run_open");
    gboolean result = g_strcmp0(value, "true") == 0;
    g_free(value);
    return result;
}

static gint compare_paths(gconstpointer first, gconstpointer second)
{
    const char *left = *(char * const *)first, *right = *(char * const *)second;
    gint64 left_time, right_time;
    char *left_name = fnote_note_name(left, &left_time), *right_name = fnote_note_name(right, &right_time);
    int result = g_strcmp0(left_name, right_name);
    if (result == 0) result = left_time > right_time ? -1 : left_time < right_time ? 1 : g_strcmp0(left, right);
    g_free(left_name);
    g_free(right_name);
    return result;
}

static void fnote_add_legacy_notes(GPtrArray *notes, const char *base, const char *cwd, const char *current)
{
    GDir *root = g_dir_open(base, 0, NULL);
    const char *name;
    if (root == NULL) return;
    while ((name = g_dir_read_name(root)) != NULL) {
        char *directory;
        GDir *dir;
        const char *entry;
        if (!g_str_has_suffix(name, "-fnote")) continue;
        directory = g_build_filename(base, name, NULL);
        if (g_strcmp0(directory, current) == 0 || g_file_test(directory, G_FILE_TEST_IS_SYMLINK)) {
            g_free(directory);
            continue;
        }
        dir = g_dir_open(directory, 0, NULL);
        if (dir != NULL) {
            while ((entry = g_dir_read_name(dir)) != NULL) {
                char *path, *text;
                if (!g_str_has_suffix(entry, ".md")) continue;
                path = g_build_filename(directory, entry, NULL);
                text = fnote_read(path, cwd, NULL);
                if (text != NULL) g_ptr_array_add(notes, path);
                else g_free(path);
                g_free(text);
            }
            g_dir_close(dir);
        }
        g_free(directory);
    }
    g_dir_close(root);
}

GPtrArray *fnote_list(const char *base, const char *cwd, GError **error)
{
    GPtrArray *notes = g_ptr_array_new_with_free_func(g_free);
    char *directory = fnote_project_directory(base, cwd);
    GDir *dir;
    GError *local_error = NULL;
    const char *name;
    if (directory == NULL) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "Directorio o proyecto inválido");
        g_ptr_array_unref(notes);
        return NULL;
    }
    dir = g_dir_open(directory, 0, &local_error);
    if (dir == NULL) {
        if (g_error_matches(local_error, G_FILE_ERROR, G_FILE_ERROR_NOENT))
            g_clear_error(&local_error);
        else {
            g_propagate_error(error, local_error);
            g_ptr_array_unref(notes);
            g_free(directory);
            return NULL;
        }
    }
    while (dir != NULL && (name = g_dir_read_name(dir)) != NULL) {
        if (g_str_has_suffix(name, ".md")) {
            char *path = g_build_filename(directory, name, NULL);
            char *text = fnote_read(path, cwd, NULL);
            if (text != NULL) g_ptr_array_add(notes, path);
            else g_free(path);
            g_free(text);
        }
    }
    if (dir != NULL) g_dir_close(dir);
    fnote_add_legacy_notes(notes, base, cwd, directory);
    {
        const char *desktop = g_get_user_special_dir(G_USER_DIRECTORY_DESKTOP);
        char *default_base = desktop != NULL ? g_build_filename(desktop, "fnote", NULL) : NULL;
        if (g_strcmp0(base, default_base) == 0) fnote_add_legacy_notes(notes, desktop, cwd, directory);
        g_free(default_base);
    }
    g_free(directory);
    g_ptr_array_sort(notes, compare_paths);
    return notes;
}

gboolean fnote_write_capture(const char *path, const char *cwd, const char *text, int capture_status, GError **error)
{
    char *directory, *contents, *header;
    gboolean result;
    gsize header_length, text_length;
    if (path == NULL || !g_path_is_absolute(path) || !valid_project(cwd) || text == NULL ||
        !g_utf8_validate(text, -1, NULL) || strlen(text) > FNOTE_MAX_NOTE_BYTES ||
        capture_status < FNOTE_CAPTURE_NONE || capture_status > 255) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "Nota o proyecto inválido, o nota demasiado grande");
        return FALSE;
    }
    directory = g_path_get_dirname(path);
    if (g_mkdir_with_parents(directory, 0700) != 0) {
        g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s", g_strerror(errno));
        g_free(directory);
        return FALSE;
    }
    g_free(directory);
    header = capture_status == FNOTE_CAPTURE_NONE ? g_strdup_printf("<!-- fnote: %s -->\n", cwd) :
        capture_status == FNOTE_CAPTURE_ACTIVE ? g_strdup_printf("<!-- fnote: [capture=active] %s -->\n", cwd) :
        g_strdup_printf("<!-- fnote: [capture=%d] %s -->\n", capture_status, cwd);
    header_length = strlen(header);
    text_length = strlen(text);
    contents = g_try_malloc(header_length + text_length + 1);
    if (contents == NULL) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_NOMEM, "No hay memoria para guardar la nota");
        g_free(header);
        return FALSE;
    }
    memcpy(contents, header, header_length);
    g_free(header);
    memcpy(contents + header_length, text, text_length + 1);
    result = g_file_set_contents_full(path, contents, -1,
        G_FILE_SET_CONTENTS_CONSISTENT | G_FILE_SET_CONTENTS_DURABLE, 0600, error);
    g_free(contents);
    return result;
}

gboolean fnote_write(const char *path, const char *cwd, const char *text, GError **error)
{
    return fnote_write_capture(path, cwd, text, FNOTE_CAPTURE_NONE, error);
}

gboolean fnote_write_capture_parts(const char *path, const char *cwd, const char *const *parts, int capture_status, GError **error)
{
    char *directory = NULL, *temporary = NULL, *header = NULL;
    gsize total = 0;
    int descriptor = -1, directory_fd = -1, saved_errno = 0;
    gboolean created = FALSE, renamed = FALSE, result = FALSE;
    if (path == NULL || !g_path_is_absolute(path) || !valid_project(cwd) || parts == NULL ||
        capture_status < FNOTE_CAPTURE_NONE || capture_status > 255) goto invalid;
    for (guint index = 0; parts[index] != NULL; index++) {
        gsize length = strlen(parts[index]);
        if (!g_utf8_validate(parts[index], length, NULL) || length > FNOTE_MAX_NOTE_BYTES - total) goto invalid;
        total += length;
    }
    directory = g_path_get_dirname(path);
    if (g_mkdir_with_parents(directory, 0700) != 0) goto io_error;
    temporary = g_strconcat(path, ".XXXXXX", NULL);
    descriptor = g_mkstemp_full(temporary, O_RDWR | O_CLOEXEC, 0600);
    if (descriptor < 0) goto io_error;
    created = TRUE;
    header = capture_status == FNOTE_CAPTURE_NONE ? g_strdup_printf("<!-- fnote: %s -->\n", cwd) :
        capture_status == FNOTE_CAPTURE_ACTIVE ? g_strdup_printf("<!-- fnote: [capture=active] %s -->\n", cwd) :
        g_strdup_printf("<!-- fnote: [capture=%d] %s -->\n", capture_status, cwd);
    for (gsize index = 0;; index++) {
        const char *part = index == 0 ? header : parts[index - 1];
        gsize remaining;
        if (part == NULL) break;
        remaining = strlen(part);
        while (remaining > 0) {
            ssize_t count = write(descriptor, part, remaining);
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) { if (count == 0) errno = EIO; goto io_error; }
            part += count;
            remaining -= (gsize)count;
        }
    }
    if (fsync(descriptor) != 0) goto io_error;
    if (close(descriptor) != 0) { descriptor = -1; goto io_error; }
    descriptor = -1;
    if (g_rename(temporary, path) != 0) goto io_error;
    renamed = TRUE;
    directory_fd = g_open(directory, O_RDONLY | O_DIRECTORY | O_CLOEXEC, 0);
    if (directory_fd < 0 || fsync(directory_fd) != 0) goto io_error;
    result = TRUE;
    goto done;
invalid:
    g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "Nota o proyecto inválido, o nota demasiado grande");
    goto done;
io_error:
    saved_errno = errno;
    g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(saved_errno), "%s", g_strerror(saved_errno));
done:
    if (descriptor >= 0) close(descriptor);
    if (directory_fd >= 0) close(directory_fd);
    if (created && !renamed) g_unlink(temporary);
    g_free(header);
    g_free(temporary);
    g_free(directory);
    return result;
}

char *fnote_read_capture_bounded(const char *path, const char *cwd, int *capture_status, gsize max_bytes, GError **error)
{
    char *contents = NULL, *header, *text = NULL, *project = NULL;
    int descriptor;
    struct stat status;
    gsize length = 0, capacity;
    if (path == NULL || !g_path_is_absolute(path) || !valid_project(cwd)) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "Ruta o proyecto inválido");
        return NULL;
    }
    header = g_strdup_printf("<!-- fnote: %s -->\n", cwd);
    if (capture_status != NULL) *capture_status = FNOTE_CAPTURE_NONE;
    descriptor = g_open(path, O_RDONLY | O_NONBLOCK, 0);
    if (descriptor < 0) {
        g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s", g_strerror(errno));
        g_free(header);
        return NULL;
    }
    if (fstat(descriptor, &status) != 0 || !S_ISREG(status.st_mode)) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "La nota no es un archivo regular");
        close(descriptor);
        g_free(header);
        return NULL;
    }
    if (status.st_size < 0 || (guint64)status.st_size > max_bytes || (guint64)status.st_size > 8192 + (guint64)FNOTE_MAX_NOTE_BYTES) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "Nota demasiado grande");
        close(descriptor);
        g_free(header);
        return NULL;
    }
    capacity = (gsize)status.st_size + 1;
    contents = g_try_malloc(capacity + 1);
    if (contents == NULL) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_NOMEM, "No hay memoria para leer la nota");
        close(descriptor);
        g_free(header);
        return NULL;
    }
    while (length < capacity) {
        ssize_t count = read(descriptor, contents + length, capacity - length);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) {
            g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s", g_strerror(errno));
            close(descriptor);
            g_free(contents);
            g_free(header);
            return NULL;
        }
        if (count == 0) break;
        length += (gsize)count;
    }
    close(descriptor);
    contents[length] = '\0';
    project = fnote_read_project(path, NULL);
    if (project != NULL && strcmp(project, cwd) != 0) {
        char *expected_root = fnote_project_root(cwd);
        char *actual_root = fnote_project_root(project);
        if (g_strcmp0(expected_root, actual_root) != 0 || expected_root == NULL)
            g_clear_pointer(&project, g_free);
        g_free(expected_root);
        g_free(actual_root);
    }
    if (project != NULL) {
        g_free(header);
        header = g_strdup_printf("<!-- fnote: %s -->\n", project);
    }
    if (g_str_has_prefix(contents, "<!-- fnote: [capture=")) {
        const char *value = contents + strlen("<!-- fnote: [capture=");
        const char *separator = strstr(value, "] ");
        int parsed = FNOTE_CAPTURE_NONE;
        if (separator != NULL) {
            if (separator - value == 6 && strncmp(value, "active", 6) == 0) parsed = FNOTE_CAPTURE_ACTIVE;
            else {
                char *end;
                gint64 number = g_ascii_strtoll(value, &end, 10);
                if (end == separator && end != value && number >= 0 && number <= 255) parsed = (int)number;
            }
            if (parsed != FNOTE_CAPTURE_NONE) {
                g_free(header);
                header = g_strdup_printf("<!-- fnote: [capture=%.*s] %s -->\n", (int)(separator - value), value,
                                         project != NULL ? project : cwd);
                if (capture_status != NULL) *capture_status = parsed;
            }
        }
    }
    if (project == NULL || length < strlen(header) || length > (gsize)status.st_size || length - strlen(header) > FNOTE_MAX_NOTE_BYTES ||
        memchr(contents, '\0', length) != NULL || !g_utf8_validate(contents, length, NULL) ||
        !g_str_has_prefix(contents, header)) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "Nota inválida o de otro proyecto");
    } else {
        memmove(contents, contents + strlen(header), length - strlen(header) + 1);
        text = contents;
        contents = NULL;
    }
    g_free(project);
    g_free(header);
    g_free(contents);
    return text;
}

char *fnote_read_capture(const char *path, const char *cwd, int *capture_status, GError **error)
{
    return fnote_read_capture_bounded(path, cwd, capture_status, G_MAXSIZE, error);
}

char *fnote_read(const char *path, const char *cwd, GError **error)
{
    return fnote_read_capture(path, cwd, NULL, error);
}

char *fnote_read_project(const char *path, GError **error)
{
    static const char prefix[] = "<!-- fnote: ";
    char header[8192], *end, *project = NULL;
    struct stat status;
    ssize_t count;
    int descriptor;
    if (path == NULL || !g_path_is_absolute(path)) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "Ruta de nota inválida");
        return NULL;
    }
    descriptor = g_open(path, O_RDONLY | O_NONBLOCK, 0);
    if (descriptor < 0) {
        g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s", g_strerror(errno));
        return NULL;
    }
    if (fstat(descriptor, &status) != 0 || !S_ISREG(status.st_mode)) {
        close(descriptor);
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "La nota no es un archivo regular");
        return NULL;
    }
    do count = read(descriptor, header, sizeof(header) - 1); while (count < 0 && errno == EINTR);
    close(descriptor);
    if (count < 0) {
        g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s", g_strerror(errno));
        return NULL;
    }
    header[count] = '\0';
    end = strchr(header, '\n');
    if (end != NULL && g_str_has_prefix(header, prefix) && end - header >= (gssize)sizeof(prefix) + 3 &&
        memcmp(end - 4, " -->", 4) == 0 && memchr(header, '\0', end - header) == NULL) {
        const char *start = header + sizeof(prefix) - 1;
        if (g_str_has_prefix(start, "[capture=")) {
            const char *separator = strstr(start, "] ");
            if (separator != NULL && separator < end) start = separator + 2;
        }
        project = g_strndup(start, (end - 4) - start);
        if (!valid_project(project)) g_clear_pointer(&project, g_free);
    }
    if (project == NULL) g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "Encabezado de nota inválido");
    return project;
}