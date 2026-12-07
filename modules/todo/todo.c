#define _GNU_SOURCE
#include "cmd.h"
#include "fnote.h"
#include "structured_json.h"

#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include "languages.h"
#include "comments.h"

#define TODO_MAX_FILE (1024 * 1024)
#define TODO_MAX_RESULTS 10000
#define TODO_MAX_DEPTH 64
#define TODO_PAGE_SIZE 20

typedef struct {
    char *type;
    char *path;
    char *task;
    char *language;
    char *identity;
    gboolean shortened;
} TodoItem;

typedef struct {
    const char *root;
    GAsyncQueue *queue;
    GRegex *pattern;
    guint count;
    guint errors;
    guint skipped_files;
    guint skipped_directories;
    guint shortened_tasks;
    char **excluded;
    GPtrArray *languages;
    gboolean python_docstrings, markdown_text;
    GPtrArray *includes, *excludes;
    GHashTable *visited;
    gboolean no_gitignore, force;
    GKeyFile *cache_old, *cache_new;
    GHashTable *discarded;
    guint files_total, files_opened, files_analyzed, files_cached;
} TodoScan;

static void todo_item_free(gpointer data)
{
    TodoItem *item = data;
    g_free(item->type);
    g_free(item->path);
    g_free(item->task);
    g_free(item->language);
    g_free(item->identity);
    g_free(item);
}

static char *todo_safe_text(const char *text)
{
    char *valid = g_utf8_make_valid(text, -1);
    for (char *cursor = valid; *cursor != '\0'; cursor = g_utf8_next_char(cursor)) {
        if ((guchar)*cursor < 32 || *cursor == 127) *cursor = ' ';
    }
    return valid;
}

static char *todo_task_identity(const char *relative, const char *task)
{
    GChecksum *checksum = g_checksum_new(G_CHECKSUM_SHA256);
    char *task_hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, task, -1);
    g_checksum_update(checksum, (const guchar *)relative, strlen(relative) + 1);
    g_checksum_update(checksum, (const guchar *)task_hash, strlen(task_hash));
    char *identity = g_strdup(g_checksum_get_string(checksum));
    g_checksum_free(checksum); g_free(task_hash);
    return identity;
}

static GRegex *todo_keyword_pattern(const char *configured, GError **error)
{
    char **keywords = todo_language_words(configured != NULL ? configured : "TODO FIX FIXME BUG ERROR", ", \t");
    GString *alternatives = g_string_new(NULL);
    gboolean annotation = FALSE;
    for (guint index = 0; keywords[index]; index++) {
        const char *keyword = keywords[index];
        if (!g_ascii_isupper(*keyword)) {
            g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE, "palabra clave inválida: %s", keyword);
            g_string_free(alternatives, TRUE); g_strfreev(keywords); return NULL;
        }
        for (const char *cursor = keyword; *cursor; cursor++) {
            if (!g_ascii_isupper(*cursor) && !g_ascii_isdigit(*cursor) && *cursor != '_') {
                g_set_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE, "palabra clave inválida: %s", keyword);
                g_string_free(alternatives, TRUE); g_strfreev(keywords); return NULL;
            }
        }
        if (alternatives->len) g_string_append_c(alternatives, '|');
        g_string_append(alternatives, keyword);
        if (strcmp(keyword, "TODO") == 0) annotation = TRUE;
    }
    if (!alternatives->len) g_string_append(alternatives, "(?!)");
    char *pattern = g_strdup_printf("(?<![A-Za-z0-9_])(?:(?<type>%s)%s)(?![A-Za-z0-9_])"
        "(?:\\([^()\\r\\n]*\\))?(?:[ \\t]*[:-][ \\t]*|[ \\t]+|$)[^\\r\\n]*",
        alternatives->str, annotation ? "|@(?<annotation>todo)" : "");
    GRegex *regex = g_regex_new(pattern, 0, 0, error);
    g_free(pattern); g_string_free(alternatives, TRUE); g_strfreev(keywords);
    return regex;
}

typedef enum {
    TODO_CODE, TODO_BLOCK_COMMENT, TODO_SINGLE_QUOTE, TODO_DOUBLE_QUOTE, TODO_TEMPLATE, TODO_REGEX
} TodoJsState;

typedef struct {
    TodoJsState state;
    guint braces;
    const char *block_open, *block_close;
    guint block_depth;
} TodoJsFrame;

typedef struct {
    GArray *frames;
    gboolean regex_class;
} TodoJsContext;

static void todo_js_push(TodoJsContext *context, TodoJsState state, guint braces)
{
    TodoJsFrame frame = {state, braces, NULL, NULL, 0};
    g_array_append_val(context->frames, frame);
}

static void todo_js_pop(TodoJsContext *context)
{
    g_array_set_size(context->frames, context->frames->len - 1);
}

static gboolean todo_js_regex_start(const char *line, gsize index, char previous)
{
    static const char *keywords[] = {"return", "throw", "case", "yield", "await", "typeof", "void", "delete", "in", "of", NULL};
    gsize end = index, start;
    if (previous == '\0' || strchr("=(:,[!&|?{;>", previous) != NULL) return TRUE;
    while (end > 0 && g_ascii_isspace(line[end - 1])) end--;
    start = end;
    while (start > 0 && (g_ascii_isalnum(line[start - 1]) || line[start - 1] == '_' || line[start - 1] == '$')) start--;
    for (guint keyword = 0; keywords[keyword] != NULL; keyword++) {
        if (strlen(keywords[keyword]) == end - start && strncmp(line + start, keywords[keyword], end - start) == 0) return TRUE;
    }
    return FALSE;
}

static char *todo_js_comments(const char *line, TodoJsContext *context, const TodoLanguage *language)
{
    gsize length = strlen(line);
    char *comments = g_strnfill(length, ' ');
    char previous = '\0';
    gboolean escaped = FALSE;
    for (gsize index = 0; index < length; index++) {
        char current = line[index], next = index + 1 < length ? line[index + 1] : '\0';
        TodoJsFrame *frame = &g_array_index(context->frames, TodoJsFrame, context->frames->len - 1);
        if (frame->state == TODO_BLOCK_COMMENT) {
            if (g_str_has_prefix(line + index, frame->block_close)) {
                index += strlen(frame->block_close) - 1;
                if (--frame->block_depth == 0) todo_js_pop(context);
            } else if (language != NULL && language->block_nested && g_str_has_prefix(line + index, frame->block_open)) {
                frame->block_depth++; index += strlen(frame->block_open) - 1;
            }
            else comments[index] = current;
        } else if (frame->state != TODO_CODE) {
            if (escaped) escaped = FALSE;
            else if (current == (language != NULL ? language->escape : '\\') && current != '\0') escaped = TRUE;
            else if (frame->state == TODO_TEMPLATE && current == '$' && next == '{') {
                todo_js_push(context, TODO_CODE, 1);
                index++;
            } else if (frame->state == TODO_REGEX && current == '[') context->regex_class = TRUE;
            else if (frame->state == TODO_REGEX && current == ']') context->regex_class = FALSE;
            else if ((frame->state == TODO_SINGLE_QUOTE && current == '\'') ||
                     (frame->state == TODO_DOUBLE_QUOTE && current == '"') ||
                     (frame->state == TODO_TEMPLATE && current == (language != NULL ? language->template_character : '`')) ||
                     (frame->state == TODO_REGEX && current == '/' && !context->regex_class)) {
                todo_js_pop(context);
                previous = 'v';
            }
        } else {
            const char *default_lines[] = {"//", NULL};
            const char *default_blocks[] = {"/*", "*/", NULL};
            const char *const *line_markers = language != NULL ? (const char *const *)language->line : default_lines;
            const char *const *blocks = language != NULL ? (const char *const *)language->blocks : default_blocks;
            gboolean matched = FALSE;
            for (guint block = 0; blocks[block]; block += 2) {
                if (g_str_has_prefix(line + index, blocks[block])) {
                    todo_js_push(context, TODO_BLOCK_COMMENT, 0);
                    TodoJsFrame *opened = &g_array_index(context->frames, TodoJsFrame, context->frames->len - 1);
                    opened->block_open = blocks[block]; opened->block_close = blocks[block + 1]; opened->block_depth = 1;
                    index += strlen(blocks[block]) - 1; matched = TRUE; break;
                }
            }
            if (matched) continue;
            for (guint marker = 0; line_markers[marker]; marker++) {
                if (g_str_has_prefix(line + index, line_markers[marker]) &&
                    (language == NULL || !language->line_start_only || strspn(line, " \t") == index) &&
                    (language == NULL || !language->line_word_start || index == 0 || line[index - 1] == ' ' || line[index - 1] == '\t')) {
                    gsize start = index + strlen(line_markers[marker]);
                    memcpy(comments + start, line + start, length - start);
                    matched = TRUE; break;
                }
            }
            if (matched) break;
            gboolean quoted = language == NULL && (current == '\'' || current == '"');
            if (language != NULL) for (guint quote = 0; language->strings[quote]; quote++)
                if (language->strings[quote][0] == current) quoted = TRUE;
            if (current == (language != NULL ? language->template_character : '`') && current != '\0')
                todo_js_push(context, TODO_TEMPLATE, 0);
            else if (quoted) todo_js_push(context, current == '\'' ? TODO_SINGLE_QUOTE : TODO_DOUBLE_QUOTE, 0);
            else if (current == '/' && todo_js_regex_start(line, index, previous)) {
                todo_js_push(context, TODO_REGEX, 0); context->regex_class = FALSE;
            } else if (frame->braces && current == '{') { frame->braces++; previous = current; }
            else if (frame->braces && current == '}') {
                if (--frame->braces == 0) todo_js_pop(context);
                previous = current;
            } else if (!g_ascii_isspace(current)) previous = current;
        }
    }
    TodoJsFrame *frame = &g_array_index(context->frames, TodoJsFrame, context->frames->len - 1);
    if (frame->state == TODO_REGEX ||
        ((frame->state == TODO_SINGLE_QUOTE || frame->state == TODO_DOUBLE_QUOTE) && !escaped)) todo_js_pop(context);
    return comments;
}

static char *todo_cache_group(const char *relative)
{
    char *encoded = g_base64_encode((const guchar *)relative, strlen(relative));
    char *group = g_strconcat("file-", encoded, NULL);
    g_free(encoded);
    return group;
}

static gboolean todo_cache_same_stat(GKeyFile *cache, const char *group, const struct stat *status)
{
    if (cache == NULL || !g_key_file_has_group(cache, group)) return FALSE;
    GError *error = NULL;
    guint64 size = g_key_file_get_uint64(cache, group, "size", &error);
    if (error != NULL) { g_clear_error(&error); return FALSE; }
    guint64 inode = g_key_file_get_uint64(cache, group, "inode", &error);
    if (error != NULL) { g_clear_error(&error); return FALSE; }
    gint64 seconds = g_key_file_get_int64(cache, group, "mtime_seconds", &error);
    if (error != NULL) { g_clear_error(&error); return FALSE; }
    gint64 nanoseconds = g_key_file_get_int64(cache, group, "mtime_nanoseconds", &error);
    if (error != NULL) { g_clear_error(&error); return FALSE; }
    return size == (guint64)status->st_size && inode == (guint64)status->st_ino &&
        seconds == status->st_mtim.tv_sec && nanoseconds == status->st_mtim.tv_nsec;
}

static void todo_cache_set_stat(GKeyFile *cache, const char *group, const struct stat *status,
                                const char *relative, const TodoLanguage *language, const char *digest)
{
    if (cache == NULL) return;
    g_key_file_set_string(cache, group, "path", relative);
    g_key_file_set_uint64(cache, group, "size", (guint64)status->st_size);
    g_key_file_set_uint64(cache, group, "inode", (guint64)status->st_ino);
    g_key_file_set_int64(cache, group, "mtime_seconds", status->st_mtim.tv_sec);
    g_key_file_set_int64(cache, group, "mtime_nanoseconds", status->st_mtim.tv_nsec);
    g_key_file_set_string(cache, group, "language", language != NULL ? language->id : "");
    g_key_file_set_string(cache, group, "sha256", digest);
}

static gboolean todo_cache_restore(TodoScan *scan, const char *group, const struct stat *status,
                                   const char *relative, const TodoLanguage *language)
{
    if (scan->cache_old == NULL || scan->cache_new == NULL) return FALSE;
    GError *error = NULL;
    char *stored_path = g_key_file_get_string(scan->cache_old, group, "path", NULL);
    char *stored_language = g_key_file_get_string(scan->cache_old, group, "language", NULL);
    char *digest = g_key_file_get_string(scan->cache_old, group, "sha256", NULL);
    gint64 count = g_key_file_get_int64(scan->cache_old, group, "count", &error);
    if (error != NULL || count < 0 || count > TODO_MAX_RESULTS || digest == NULL || strlen(digest) != 64 ||
        g_strcmp0(stored_path, relative) != 0 || g_strcmp0(stored_language, language != NULL ? language->id : "") != 0) {
        g_clear_error(&error); g_free(stored_path); g_free(stored_language); g_free(digest); return FALSE;
    }
    GPtrArray *cached = g_ptr_array_new_with_free_func(todo_item_free);
    for (gint64 index = 0; index < count; index++) {
        TodoItem *item = g_new0(TodoItem, 1);
        char *type = g_strdup_printf("type-%" G_GINT64_FORMAT, index);
        char *path = g_strdup_printf("path-%" G_GINT64_FORMAT, index);
        char *task = g_strdup_printf("task-%" G_GINT64_FORMAT, index);
        char *identity = g_strdup_printf("identity-%" G_GINT64_FORMAT, index);
        char *shortened = g_strdup_printf("shortened-%" G_GINT64_FORMAT, index);
        item->type = g_key_file_get_string(scan->cache_old, group, type, NULL);
        item->path = g_key_file_get_string(scan->cache_old, group, path, NULL);
        item->task = g_key_file_get_string(scan->cache_old, group, task, NULL);
        item->identity = g_key_file_get_string(scan->cache_old, group, identity, NULL);
        item->shortened = g_key_file_get_boolean(scan->cache_old, group, shortened, NULL);
        item->language = g_strdup(language != NULL ? language->name : "");
        g_free(type); g_free(path); g_free(task); g_free(identity); g_free(shortened);
        if (item->type == NULL || item->path == NULL || item->task == NULL || item->identity == NULL) {
            todo_item_free(item); g_ptr_array_unref(cached);
            g_free(stored_path); g_free(stored_language); g_free(digest); return FALSE;
        }
        g_ptr_array_add(cached, item);
    }
    gsize key_count = 0;
    char **keys = g_key_file_get_keys(scan->cache_old, group, &key_count, NULL);
    for (gsize index = 0; index < key_count; index++) {
        char *value = g_key_file_get_value(scan->cache_old, group, keys[index], NULL);
        if (value != NULL) g_key_file_set_value(scan->cache_new, group, keys[index], value);
        g_free(value);
    }
    g_strfreev(keys);
    todo_cache_set_stat(scan->cache_new, group, status, relative, language, digest);
    while (cached->len && scan->count < TODO_MAX_RESULTS) {
        TodoItem *item = g_ptr_array_steal_index(cached, 0);
        if (scan->discarded != NULL && g_hash_table_contains(scan->discarded, item->identity)) todo_item_free(item);
        else { if (item->shortened) scan->shortened_tasks++; g_async_queue_push(scan->queue, item); scan->count++; }
    }
    scan->files_cached++;
    g_ptr_array_unref(cached); g_free(stored_path); g_free(stored_language); g_free(digest);
    return TRUE;
}

static void todo_scan_file(TodoScan *scan, const char *path, const char *relative)
{
    const TodoLanguage *language = scan->languages != NULL ? todo_language_for_path(scan->languages, relative) : NULL;
    if (scan->languages != NULL && language == NULL) return;
    struct stat status, after;
    g_autofree char *group = todo_cache_group(relative);
    g_autofree char *digest = NULL;
    if (g_lstat(path, &status) != 0) { scan->errors++; return; }
    if (!S_ISREG(status.st_mode)) return;
    scan->files_total++;
    if (status.st_size > TODO_MAX_FILE) { scan->skipped_files++; return; }
    if (!scan->force && todo_cache_same_stat(scan->cache_old, group, &status) &&
        todo_cache_restore(scan, group, &status, relative, language)) return;
    int descriptor = g_open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW, 0);
    char *contents, **lines;
    gsize length = 0;
    gboolean javascript = language != NULL ? language->template_character != '\0' :
                          g_str_has_suffix(path, ".ts") || g_str_has_suffix(path, ".tsx") ||
                          g_str_has_suffix(path, ".js") || g_str_has_suffix(path, ".jsx") ||
                          g_str_has_suffix(path, ".mjs") || g_str_has_suffix(path, ".cjs") ||
                          g_str_has_suffix(path, ".mts") || g_str_has_suffix(path, ".cts");
    TodoJsContext context = {0};
    TodoCommentContext comments = {0};
    comments.language = language;
    comments.python_docstrings = scan->python_docstrings;
    comments.markdown_text = scan->markdown_text;
    if (descriptor < 0) { scan->errors++; return; }
    scan->files_opened++;
    if (fstat(descriptor, &status) != 0) {
        scan->errors++;
        close(descriptor);
        return;
    }
    if (!S_ISREG(status.st_mode) || status.st_size > TODO_MAX_FILE) {
        if (S_ISREG(status.st_mode)) scan->skipped_files++;
        close(descriptor);
        return;
    }
    contents = g_malloc(TODO_MAX_FILE + 2);
    while (length < TODO_MAX_FILE + 1) {
        ssize_t count = read(descriptor, contents + length, TODO_MAX_FILE + 1 - length);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) { scan->errors++; g_free(contents); close(descriptor); return; }
        if (count == 0) break;
        length += (gsize)count;
    }
    gboolean stable = fstat(descriptor, &after) == 0 && status.st_dev == after.st_dev &&
        status.st_ino == after.st_ino && status.st_size == after.st_size &&
        status.st_mtim.tv_sec == after.st_mtim.tv_sec && status.st_mtim.tv_nsec == after.st_mtim.tv_nsec;
    close(descriptor);
    if (!stable) scan->errors++;
    if (length > TODO_MAX_FILE || memchr(contents, '\0', length) != NULL) {
        if (length > TODO_MAX_FILE) scan->skipped_files++;
        else if (stable && scan->cache_new != NULL) {
            digest = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)contents, length);
            todo_cache_set_stat(scan->cache_new, group, &status, relative, language, digest);
            g_key_file_set_int64(scan->cache_new, group, "count", 0);
            g_key_file_set_uint64(scan->cache_new, group, "shortened", 0);
            scan->files_analyzed++;
        }
        g_free(contents);
        return;
    }
    contents[length] = '\0';
    digest = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)contents, length);
    if (!scan->force && stable && scan->cache_old != NULL) {
        char *old_digest = g_key_file_get_string(scan->cache_old, group, "sha256", NULL);
        gboolean same = g_strcmp0(old_digest, digest) == 0;
        g_free(old_digest);
        if (same && todo_cache_restore(scan, group, &status, relative, language)) { g_free(contents); return; }
    }
    scan->files_analyzed++;
    guint file_count = 0, shortened_before = scan->shortened_tasks;
    if (stable && scan->cache_new != NULL) todo_cache_set_stat(scan->cache_new, group, &status, relative, language, digest);
    context.frames = g_array_new(FALSE, FALSE, sizeof(TodoJsFrame));
    todo_js_push(&context, TODO_CODE, 0);
    lines = g_strsplit(contents, "\n", -1);
    for (guint index = 0; lines[index] != NULL && scan->count < TODO_MAX_RESULTS; index++) {
        GMatchInfo *match = NULL;
        char *valid;
        valid = g_utf8_make_valid(lines[index], -1);
        gsize valid_length = strlen(valid);
        if (valid_length > 0 && valid[valid_length - 1] == '\r') valid[valid_length - 1] = '\0';
        char *search = javascript ? todo_js_comments(valid, &context, language) :
            language != NULL ? todo_comments_mask(&comments, valid) : g_strdup(valid);
        if (g_regex_match(scan->pattern, search, 0, &match)) {
            TodoItem *item = g_new0(TodoItem, 1);
            char *matched = g_match_info_fetch(match, 0);
            char *text = todo_safe_text(matched);
            char *type = g_match_info_fetch_named(match, "type");
            char *display_path = todo_safe_text(relative);
            g_strstrip(text);
            item->identity = todo_task_identity(relative, text);
            item->shortened = g_utf8_strlen(text, -1) > 512;
            char *end = g_utf8_offset_to_pointer(text, MIN(g_utf8_strlen(text, -1), 512));
            *end = '\0';
            item->type = type != NULL && *type != '\0' ? g_strdup(type) : g_strdup("TODO");
            item->path = g_strdup_printf("%s:%u", display_path, index + 1);
            item->task = g_strdup(g_strstrip(text));
            item->language = g_strdup(language != NULL ? language->name : "");
            if (stable && scan->cache_new != NULL) {
                char *type_key = g_strdup_printf("type-%u", file_count);
                char *path_key = g_strdup_printf("path-%u", file_count);
                char *task_key = g_strdup_printf("task-%u", file_count);
                char *identity_key = g_strdup_printf("identity-%u", file_count);
                char *shortened_key = g_strdup_printf("shortened-%u", file_count);
                g_key_file_set_string(scan->cache_new, group, type_key, item->type);
                g_key_file_set_string(scan->cache_new, group, path_key, item->path);
                g_key_file_set_string(scan->cache_new, group, task_key, item->task);
                g_key_file_set_string(scan->cache_new, group, identity_key, item->identity);
                g_key_file_set_boolean(scan->cache_new, group, shortened_key, item->shortened);
                g_free(type_key); g_free(path_key); g_free(task_key); g_free(identity_key); g_free(shortened_key);
            }
            file_count++;
            g_free(type);
            g_free(display_path);
            g_free(text);
            g_free(matched);
            if (scan->discarded != NULL && g_hash_table_contains(scan->discarded, item->identity)) todo_item_free(item);
            else { if (item->shortened) scan->shortened_tasks++; g_async_queue_push(scan->queue, item); scan->count++; }
        }
        if (match != NULL) g_match_info_free(match);
        g_free(search);
        g_free(valid);
    }
    g_strfreev(lines);
    g_array_unref(context.frames);
    todo_comments_clear(&comments);
    if (stable && scan->cache_new != NULL) {
        if (scan->count == TODO_MAX_RESULTS || file_count > TODO_MAX_RESULTS) g_key_file_remove_group(scan->cache_new, group, NULL);
        else {
            g_key_file_set_int64(scan->cache_new, group, "count", file_count);
            g_key_file_set_uint64(scan->cache_new, group, "shortened", scan->shortened_tasks - shortened_before);
        }
    }
    g_free(contents);
}

static gboolean todo_skip_directory(const char *name, char **configured)
{
    static const char *excluded[] = {
        ".git", "node_modules", "vendor", "target", "build", "dist", "out", "bin", "obj",
        ".gradle", ".mvn", ".venv", "venv", "__pycache__", ".pytest_cache", ".idea", ".vscode",
        ".next", ".nuxt", "coverage", ".cache", ".terraform", "Pods", NULL
    };
    const char *const *names = configured != NULL ? (const char *const *)configured : excluded;
    for (guint index = 0; names[index] != NULL; index++)
        if (strcmp(name, names[index]) == 0) return TRUE;
    return FALSE;
}

static gboolean todo_path_within(const char *path, const char *parent)
{
    gsize length = strlen(parent);
    return !strcmp(parent, ".") || (!strncmp(path, parent, length) && (path[length] == '\0' || path[length] == '/'));
}

static gboolean todo_path_in_list(const char *path, GPtrArray *list, gboolean ancestors)
{
    if (list == NULL) return FALSE;
    for (guint index = 0; index < list->len; index++) {
        const char *entry = g_ptr_array_index(list, index);
        if (todo_path_within(path, entry) || (ancestors && todo_path_within(entry, path))) return TRUE;
    }
    return FALSE;
}

static gboolean todo_path_excluded(TodoScan *scan, const char *path, gboolean ancestors)
{
    return !todo_path_in_list(path, scan->includes, ancestors) && todo_path_in_list(path, scan->excludes, FALSE);
}

static gboolean todo_path_is_git(const char *path)
{
    char **components = g_strsplit(path, "/", -1);
    gboolean found = FALSE;
    for (guint index = 0; components[index]; index++)
        if (!strcmp(components[index], ".git")) { found = TRUE; break; }
    g_strfreev(components);
    return found;
}

static char *todo_validate_path(const char *root, const char *input)
{
    if (!input || !*input || g_path_is_absolute(input)) return NULL;
    char *absolute = g_canonicalize_filename(input, root);
    gsize root_length = strlen(root);
    gboolean inside = !strcmp(root, "/") || (!strncmp(absolute, root, root_length) &&
        (absolute[root_length] == '\0' || absolute[root_length] == '/'));
    if (!inside) { g_free(absolute); return NULL; }
    const char *suffix = absolute + (!strcmp(root, "/") ? 1 : root_length);
    if (*suffix == '/') suffix++;
    char *relative = g_strdup(*suffix ? suffix : ".");
    char **components = g_strsplit(relative, "/", -1);
    char *current = g_strdup(root);
    for (guint index = 0; components[index]; index++) {
        if (!strcmp(components[index], ".")) continue;
        char *next = g_build_filename(current, components[index], NULL);
        struct stat status;
        g_free(current); current = next;
        if (g_lstat(current, &status) != 0 || S_ISLNK(status.st_mode)) {
            g_free(relative); relative = NULL; break;
        }
    }
    g_free(current); g_strfreev(components); g_free(absolute);
    return relative;
}

static gboolean todo_safe_relative(const char *root, const char *relative)
{
    char *validated = todo_validate_path(root, relative);
    gboolean safe = validated != NULL && !strcmp(validated, relative);
    g_free(validated);
    return safe;
}

static void todo_scan_selected_file(TodoScan *scan, const char *relative)
{
    if (todo_path_is_git(relative) || todo_path_excluded(scan, relative, FALSE) ||
        (scan->visited != NULL && g_hash_table_contains(scan->visited, relative))) return;
    if (scan->visited != NULL) g_hash_table_add(scan->visited, g_strdup(relative));
    char *path = g_build_filename(scan->root, relative, NULL);
    struct stat status;
    if (g_lstat(path, &status) != 0) scan->errors++;
    else if (S_ISREG(status.st_mode)) todo_scan_file(scan, path, relative);
    g_free(path);
}

static void todo_scan_directory(TodoScan *scan, const char *relative, guint depth)
{
    if (todo_path_is_git(relative)) return;
    char *path = g_build_filename(scan->root, relative, NULL);
    GError *error = NULL;
    GDir *directory = g_dir_open(path, 0, &error);
    const char *name;
    if (directory == NULL) { scan->errors++; g_clear_error(&error); g_free(path); return; }
    while (scan->count < TODO_MAX_RESULTS && (name = g_dir_read_name(directory)) != NULL) {
        char *child_relative = *relative ? g_build_filename(relative, name, NULL) : g_strdup(name);
        char *child = g_build_filename(scan->root, child_relative, NULL);
        struct stat status;
        if (g_lstat(child, &status) != 0) scan->errors++;
        else if (S_ISDIR(status.st_mode) && !todo_path_excluded(scan, child_relative, TRUE) &&
                 (!todo_skip_directory(name, scan->excluded) || todo_path_in_list(child_relative, scan->includes, TRUE))) {
            if (depth < TODO_MAX_DEPTH) todo_scan_directory(scan, child_relative, depth + 1);
            else scan->skipped_directories++;
        }
        else if (S_ISREG(status.st_mode)) todo_scan_selected_file(scan, child_relative);
        g_free(child);
        g_free(child_relative);
    }
    g_dir_close(directory);
    g_free(path);
}

static gboolean todo_git_scan(TodoScan *scan)
{
    GError *error = NULL;
    const char *check[] = {"git", "-C", scan->root, "rev-parse", "--is-inside-work-tree", NULL};
    GSubprocess *process = g_subprocess_newv(check, G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, &error);
    if (process == NULL) { g_clear_error(&error); return FALSE; }
    char *output = NULL;
    gboolean success = g_subprocess_communicate_utf8(process, NULL, NULL, &output, NULL, &error) &&
        g_subprocess_get_successful(process) && g_strcmp0(output, "true\n") == 0;
    g_free(output); g_clear_error(&error); g_object_unref(process);
    if (!success) return FALSE;
    const char *list[] = {"git", "-C", scan->root, "ls-files", "--cached", "--others", "--exclude-standard", "-z", NULL};
    process = g_subprocess_newv(list, G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, &error);
    GBytes *bytes = NULL;
    if (process == NULL || !g_subprocess_communicate(process, NULL, NULL, &bytes, NULL, &error) ||
        !g_subprocess_get_successful(process)) {
        scan->errors++;
        g_clear_error(&error);
        if (bytes != NULL) g_bytes_unref(bytes);
        if (process != NULL) g_object_unref(process);
        return TRUE;
    }
    gsize length = 0;
    const char *data = g_bytes_get_data(bytes, &length);
    for (gsize offset = 0; offset < length && scan->count < TODO_MAX_RESULTS;) {
        const char *end = memchr(data + offset, '\0', length - offset);
        if (end == NULL) { scan->errors++; break; }
        const char *relative = data + offset;
        guint depth = 0;
        for (const char *cursor = relative; cursor < end; cursor++) if (*cursor == '/') depth++;
        if (depth > TODO_MAX_DEPTH) scan->skipped_directories++;
        else if (todo_safe_relative(scan->root, relative)) todo_scan_selected_file(scan, relative);
        offset = (gsize)(end - data) + 1;
    }
    g_bytes_unref(bytes); g_object_unref(process);
    return TRUE;
}

static gpointer todo_scan_thread(gpointer data)
{
    TodoScan *scan = data;
    gboolean git = !scan->no_gitignore && todo_git_scan(scan);
    if (!git) todo_scan_directory(scan, "", 0);
    else for (guint index = 0; scan->includes != NULL && index < scan->includes->len && scan->count < TODO_MAX_RESULTS; index++) {
        const char *relative = g_ptr_array_index(scan->includes, index);
        if (!todo_safe_relative(scan->root, relative) && strcmp(relative, ".")) { scan->errors++; continue; }
        char *path = g_build_filename(scan->root, relative, NULL);
        struct stat status;
        if (g_lstat(path, &status) != 0) scan->errors++;
        else if (S_ISDIR(status.st_mode)) {
            guint depth = 0;
            for (const char *cursor = relative; *cursor; cursor++) if (*cursor == '/') depth++;
            if (depth <= TODO_MAX_DEPTH) todo_scan_directory(scan, !strcmp(relative, ".") ? "" : relative, depth);
            else scan->skipped_directories++;
        } else if (S_ISREG(status.st_mode)) todo_scan_selected_file(scan, relative);
        g_free(path);
    }
    g_async_queue_push(scan->queue, scan);
    return NULL;
}

static void todo_print_page(GPtrArray *items, guint page)
{
    guint start = page * TODO_PAGE_SIZE;
    puts("N  | TYPE | LANG | PATH | TASK");
    for (guint index = start; index < items->len && index < start + TODO_PAGE_SIZE; index++) {
        TodoItem *item = g_ptr_array_index(items, index);
        printf("%u | %s | %s | %s | %s\n", index + 1, item->type, item->language != NULL ? item->language : "", item->path, item->task);
    }
}

static void todo_print(GPtrArray *items)
{
    guint page = 0, pages = MAX(1, (items->len + TODO_PAGE_SIZE - 1) / TODO_PAGE_SIZE);
    char input[64];
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        puts("N  | TYPE | LANG | PATH | TASK");
        for (guint index = 0; index < items->len; index++) {
            TodoItem *item = g_ptr_array_index(items, index);
            printf("%u | %s | %s | %s | %s\n", index + 1, item->type, item->language != NULL ? item->language : "", item->path, item->task);
        }
        return;
    }
    do {
        char *end;
        guint64 selected;
        todo_print_page(items, page);
        if (pages <= 1) break;
        printf("< %u/%u > (número, <, >, q): ", page + 1, pages);
        fflush(stdout);
        if (fgets(input, sizeof(input), stdin) == NULL) break;
        g_strstrip(input);
        if (strcmp(input, "q") == 0) break;
        if (strcmp(input, "<") == 0) { if (page > 0) page--; continue; }
        if (strcmp(input, ">") == 0) { if (page + 1 < pages) page++; continue; }
        errno = 0;
        selected = g_ascii_strtoull(input, &end, 10);
        if (!errno && g_ascii_isdigit(input[0]) && *end == '\0' && selected > 0 && selected <= pages)
            page = (guint)selected - 1;
    } while (TRUE);
}

static void todo_print_json(GPtrArray *items, const TodoScan *scan, int result)
{
    JsonBuilder *builder = json_builder_new();
    JsonGenerator *generator = json_generator_new();
    JsonNode *root;
    char *text;
    json_builder_begin_object(builder);
    json_builder_set_member_name(builder, "version"); json_builder_add_int_value(builder, 1);
    if (result != 0) {
        json_builder_set_member_name(builder, "error"); json_builder_add_string_value(builder, "Incomplete scan");
        json_builder_set_member_name(builder, "code"); json_builder_add_int_value(builder, result);
    }
    json_builder_set_member_name(builder, "errors"); json_builder_add_int_value(builder, scan->errors);
    json_builder_set_member_name(builder, "truncated"); json_builder_add_boolean_value(builder, scan->count == TODO_MAX_RESULTS);
    json_builder_set_member_name(builder, "skipped_files"); json_builder_add_int_value(builder, scan->skipped_files);
    json_builder_set_member_name(builder, "skipped_directories"); json_builder_add_int_value(builder, scan->skipped_directories);
    json_builder_set_member_name(builder, "shortened_tasks"); json_builder_add_int_value(builder, scan->shortened_tasks);
    json_builder_set_member_name(builder, "files"); json_builder_add_int_value(builder, scan->files_total);
    json_builder_set_member_name(builder, "opened"); json_builder_add_int_value(builder, scan->files_opened);
    json_builder_set_member_name(builder, "analyzed"); json_builder_add_int_value(builder, scan->files_analyzed);
    json_builder_set_member_name(builder, "cached"); json_builder_add_int_value(builder, scan->files_cached);
    json_builder_set_member_name(builder, "items"); json_builder_begin_array(builder);
    for (guint index = 0; index < items->len; index++) {
        TodoItem *item = g_ptr_array_index(items, index);
        json_builder_begin_object(builder);
        json_builder_set_member_name(builder, "type"); json_builder_add_string_value(builder, item->type);
        json_builder_set_member_name(builder, "path"); json_builder_add_string_value(builder, item->path);
        json_builder_set_member_name(builder, "task"); json_builder_add_string_value(builder, item->task);
        json_builder_set_member_name(builder, "lang"); json_builder_add_string_value(builder, item->language != NULL ? item->language : "");
        json_builder_end_object(builder);
    }
    json_builder_end_array(builder);
    json_builder_end_object(builder);
    root = json_builder_get_root(builder);
    json_generator_set_root(generator, root);
    text = json_generator_to_data(generator, NULL);
    puts(text);
    g_free(text);
    json_node_free(root);
    g_object_unref(generator);
    g_object_unref(builder);
}

static gboolean todo_save(const char *path, GPtrArray *items, GHashTable *discarded, GError **error)
{
    GKeyFile *keyfile = g_key_file_new();
    char *contents;
    gboolean result;
    for (guint index = 0; index < items->len; index++) {
        TodoItem *item = g_ptr_array_index(items, index);
        char *group = g_strdup_printf("%u", index + 1);
        g_key_file_set_string(keyfile, group, "type", item->type);
        g_key_file_set_string(keyfile, group, "path", item->path);
        g_key_file_set_string(keyfile, group, "task", item->task);
        if (item->language != NULL) g_key_file_set_string(keyfile, group, "language", item->language);
        if (item->identity != NULL) g_key_file_set_string(keyfile, group, "identity", item->identity);
        g_free(group);
    }
    if (discarded != NULL) {
        GHashTableIter iterator;
        gpointer key;
        g_hash_table_iter_init(&iterator, discarded);
        while (g_hash_table_iter_next(&iterator, &key, NULL)) g_key_file_set_boolean(keyfile, "discarded", key, TRUE);
    }
    contents = g_key_file_to_data(keyfile, NULL, NULL);
    result = g_file_set_contents_full(path, contents, -1, G_FILE_SET_CONTENTS_CONSISTENT | G_FILE_SET_CONTENTS_DURABLE, 0600, error);
    g_free(contents);
    g_key_file_unref(keyfile);
    return result;
}

static gboolean todo_load(const char *path, GPtrArray *items, GHashTable *discarded, GError **error)
{
    GKeyFile *keyfile = g_key_file_new();
    char **groups;
    gsize length;
    if (!g_key_file_load_from_file(keyfile, path, G_KEY_FILE_NONE, error)) {
        g_key_file_unref(keyfile);
        return FALSE;
    }
    groups = g_key_file_get_groups(keyfile, &length);
    for (gsize index = 0; index < length; index++) {
        if (!strcmp(groups[index], "discarded")) {
            if (discarded != NULL) {
                char **keys = g_key_file_get_keys(keyfile, "discarded", NULL, NULL);
                for (guint key = 0; keys != NULL && keys[key]; key++)
                    if (g_key_file_get_boolean(keyfile, "discarded", keys[key], NULL)) g_hash_table_add(discarded, g_strdup(keys[key]));
                g_strfreev(keys);
            }
            continue;
        }
        TodoItem *item = g_new0(TodoItem, 1);
        item->type = g_key_file_get_string(keyfile, groups[index], "type", NULL);
        item->path = g_key_file_get_string(keyfile, groups[index], "path", NULL);
        item->task = g_key_file_get_string(keyfile, groups[index], "task", NULL);
        item->language = g_key_file_get_string(keyfile, groups[index], "language", NULL);
        item->identity = g_key_file_get_string(keyfile, groups[index], "identity", NULL);
        if (item->type == NULL || item->path == NULL || item->task == NULL) {
            todo_item_free(item);
            g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "instantánea de tareas inválida");
            g_strfreev(groups);
            g_key_file_unref(keyfile);
            return FALSE;
        }
        if (item->identity == NULL) {
            char *relative = g_strdup(item->path);
            char *separator = strrchr(relative, ':');
            if (separator != NULL) *separator = '\0';
            item->identity = todo_task_identity(relative, item->task);
            g_free(relative);
        }
        g_ptr_array_add(items, item);
    }
    g_strfreev(groups);
    g_key_file_unref(keyfile);
    return TRUE;
}

static void todo_fingerprint_value(GChecksum *checksum, const char *value)
{
    const char *text = value != NULL ? value : "";
    g_checksum_update(checksum, (const guchar *)text, strlen(text) + 1);
}

static gboolean todo_cache_save(GKeyFile *cache, const char *path, GError **error)
{
    gsize length = 0;
    char *contents = g_key_file_to_data(cache, &length, error);
    if (contents == NULL) return FALSE;
    gboolean result = g_file_set_contents_full(path, contents, length,
        G_FILE_SET_CONTENTS_CONSISTENT | G_FILE_SET_CONTENTS_DURABLE, 0600, error);
    g_free(contents);
    return result;
}

static void todo_summary(const TodoScan *scan, GPtrArray *items, gint64 started)
{
    GHashTable *counts = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    for (guint index = 0; index < items->len; index++) {
        TodoItem *item = g_ptr_array_index(items, index);
        if (item->language == NULL || !*item->language) continue;
        guint count = GPOINTER_TO_UINT(g_hash_table_lookup(counts, item->language));
        g_hash_table_replace(counts, g_strdup(item->language), GUINT_TO_POINTER(count + 1));
    }
    printf("%u archivos · %u analizados · %u desde caché · %u tareas",
           scan->files_total, scan->files_analyzed, scan->files_cached, items->len);
    GList *names = g_hash_table_get_keys(counts);
    names = g_list_sort(names, (GCompareFunc)g_strcmp0);
    for (GList *entry = names; entry != NULL; entry = entry->next)
        printf("%s%s %u", entry == names ? " (" : ", ", (char *)entry->data,
               GPOINTER_TO_UINT(g_hash_table_lookup(counts, entry->data)));
    if (names != NULL) putchar(')');
    printf(" · %.2f s\n", (g_get_monotonic_time() - started) / (double)G_TIME_SPAN_SECOND);
    g_list_free(names); g_hash_table_unref(counts);
}

int todo_run(int argc, char **argv, const Theme *theme)
{
    const char *state_home = g_getenv("XDG_STATE_HOME");
    char *cwd = g_get_current_dir(), *hash, *directory, *path, *lock_path, *cache_path = NULL;
    GPtrArray *items = g_ptr_array_new_with_free_func(todo_item_free);
    GError *error = NULL;
    int lock_fd = -1, result = 1;
    gboolean listing = argc == 2 && (strcmp(argv[1], "-l") == 0 || strcmp(argv[1], "--list") == 0);
    gboolean deleting = argc == 3 && (strcmp(argv[1], "-rm") == 0 || strcmp(argv[1], "--remove") == 0);
    gboolean json = structured_json_requested(argc, argv);
    TodoScan scan = {0};
    scan.discarded = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    gint64 started = g_get_monotonic_time();
    scan.includes = g_ptr_array_new_with_free_func(g_free);
    scan.excludes = g_ptr_array_new_with_free_func(g_free);
    (void)theme;
    if (argc > 1 && strcmp(argv[1], "-d") == 0) {
        fputs("todo: opción retirada '-d'; usa 'todo -rm N'\n", stderr);
        result = 2;
        goto done_early;
    }
    if (argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
        puts("Uso: todo [--json] [--force] [--no-gitignore] [--include RUTA] [--exclude RUTA]\n  todo -l, --list  Listar la última instantánea\n  todo -rm, --remove N  Eliminar una entrada guardada, sin editar el archivo");
        result = 0;
        goto done_early;
    }
    if (!listing && !deleting) {
        gboolean seen_json = FALSE;
        for (int index = 1; index < argc; index++) {
            if (!strcmp(argv[index], "--json") && !seen_json) seen_json = TRUE;
            else if (!strcmp(argv[index], "--force") && !scan.force) scan.force = TRUE;
            else if (!strcmp(argv[index], "--no-gitignore") && !scan.no_gitignore) scan.no_gitignore = TRUE;
            else if ((!strcmp(argv[index], "--include") || !strcmp(argv[index], "--exclude")) && index + 1 < argc) {
                gboolean include = !strcmp(argv[index], "--include");
                char *relative = todo_validate_path(cwd, argv[++index]);
                if (relative == NULL) goto invalid_arguments;
                g_ptr_array_add(include ? scan.includes : scan.excludes, relative);
            } else goto invalid_arguments;
        }
    }
    if (state_home != NULL && g_path_is_absolute(state_home)) directory = g_build_filename(state_home, "nieves-terminal", "todo", NULL);
    else directory = g_build_filename(g_get_home_dir(), ".local", "state", "nieves-terminal", "todo", NULL);
    hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, cwd, -1);
    path = g_build_filename(directory, hash, NULL);
    lock_path = g_strconcat(path, ".lock", NULL);
    if (g_mkdir_with_parents(directory, 0700) != 0 ||
        (lock_fd = g_open(lock_path, O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600)) < 0 || flock(lock_fd, LOCK_EX) != 0) {
        if (json) structured_json_error(g_strerror(errno), 1);
        else fprintf(stderr, "todo: %s\n", g_strerror(errno));
        goto done;
    }
    if (!todo_load(path, items, scan.discarded, &error)) {
        if (g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_NOENT)) g_clear_error(&error);
        else goto failed;
    }
    if (listing || deleting) {
        if (listing) { todo_print(items); result = 0; goto done; }
        {
            char *end;
            guint64 number;
            errno = 0;
            number = g_ascii_strtoull(argv[2], &end, 10);
            if (errno || !g_ascii_isdigit(argv[2][0]) || *end != '\0' || number == 0 || number > items->len) {
                fputs("todo: número de tarea inválido\n", stderr);
                result = 2;
                goto done;
            }
            TodoItem *item = g_ptr_array_index(items, (guint)number - 1);
            g_hash_table_add(scan.discarded, g_strdup(item->identity));
            g_ptr_array_remove_index(items, (guint)number - 1);
        }
    } else {
        g_ptr_array_set_size(items, 0);
        GThread *thread;
        GChecksum *fingerprint = g_checksum_new(G_CHECKSUM_SHA256);
        todo_fingerprint_value(fingerprint, "todo-cache-v3");
        char *included = NULL, *user = NULL;
        if (!todo_language_paths(&included, &user)) {
            g_set_error_literal(&error, G_FILE_ERROR, G_FILE_ERROR_NOENT, "no se encontraron las reglas de lenguaje de todo");
            g_free(included); g_free(user);
            g_checksum_free(fingerprint);
            goto failed;
        }
        scan.languages = todo_languages_load(included, user, fingerprint);
        g_free(included); g_free(user);
        char *docstrings = fnote_config_value("todo_python_docstrings");
        char *markdown = fnote_config_value("todo_markdown_text");
        todo_fingerprint_value(fingerprint, docstrings); todo_fingerprint_value(fingerprint, markdown);
        scan.python_docstrings = g_strcmp0(docstrings, "true") == 0;
        scan.markdown_text = g_strcmp0(markdown, "true") == 0;
        g_free(docstrings); g_free(markdown);
        char *exclude_config = fnote_config_value("todo_exclude");
        todo_fingerprint_value(fingerprint, exclude_config != NULL ? exclude_config : "<default>");
        if (exclude_config != NULL) scan.excluded = g_strsplit_set(exclude_config, ", \t", -1);
        g_free(exclude_config);
        scan.root = cwd;
        scan.visited = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
        scan.queue = g_async_queue_new();
        char *keywords = fnote_config_value("todo_keywords");
        todo_fingerprint_value(fingerprint, keywords != NULL ? keywords : "<default>");
        scan.pattern = todo_keyword_pattern(keywords, &error);
        g_free(keywords);
        if (scan.pattern == NULL) { g_checksum_free(fingerprint); g_async_queue_unref(scan.queue); g_strfreev(scan.excluded); g_ptr_array_unref(scan.languages); g_hash_table_unref(scan.visited); goto failed; }
        todo_fingerprint_value(fingerprint, scan.no_gitignore ? "no-gitignore" : "gitignore");
        for (guint index = 0; index < scan.includes->len; index++) todo_fingerprint_value(fingerprint, g_ptr_array_index(scan.includes, index));
        todo_fingerprint_value(fingerprint, "<excludes>");
        for (guint index = 0; index < scan.excludes->len; index++) todo_fingerprint_value(fingerprint, g_ptr_array_index(scan.excludes, index));
        cache_path = g_strconcat(path, ".cache", NULL);
        scan.cache_new = g_key_file_new();
        g_key_file_set_string(scan.cache_new, "metadata", "fingerprint", g_checksum_get_string(fingerprint));
        if (!scan.force) {
            scan.cache_old = g_key_file_new();
            if (g_key_file_load_from_file(scan.cache_old, cache_path, G_KEY_FILE_NONE, NULL)) {
                char *previous = g_key_file_get_string(scan.cache_old, "metadata", "fingerprint", NULL);
                if (g_strcmp0(previous, g_checksum_get_string(fingerprint)) != 0) g_clear_pointer(&scan.cache_old, g_key_file_unref);
                g_free(previous);
            } else g_clear_pointer(&scan.cache_old, g_key_file_unref);
        }
        g_checksum_free(fingerprint);
        thread = g_thread_new("todo-scan", todo_scan_thread, &scan);
        if (!json) { puts("N  | TYPE | LANG | PATH | TASK"); fflush(stdout); }
        for (;;) {
            gpointer entry = g_async_queue_pop(scan.queue);
            TodoItem *item;
            if (entry == &scan) break;
            item = entry;
            g_ptr_array_add(items, item);
            if (!json) { printf("%u | %s | %s | %s | %s\n", items->len, item->type, item->language != NULL ? item->language : "", item->path, item->task); fflush(stdout); }
        }
        g_thread_join(thread);
        if (!json) {
            if (scan.errors) fprintf(stderr, "todo: %u archivos o directorios no se pudieron leer\n", scan.errors);
            if (scan.count == TODO_MAX_RESULTS) fputs("todo: límite de resultados alcanzado\n", stderr);
            if (scan.skipped_files) fprintf(stderr, "todo: %u archivos omitidos por tamaño\n", scan.skipped_files);
            if (scan.skipped_directories) fprintf(stderr, "todo: %u directorios omitidos por profundidad\n", scan.skipped_directories);
            if (scan.shortened_tasks) fprintf(stderr, "todo: %u tareas recortadas\n", scan.shortened_tasks);
        }
        g_regex_unref(scan.pattern);
        g_async_queue_unref(scan.queue);
        g_strfreev(scan.excluded);
        g_ptr_array_unref(scan.languages);
        g_hash_table_unref(scan.visited);
    }
    if (scan.cache_new != NULL && !todo_cache_save(scan.cache_new, cache_path, &error)) goto failed;
    if (!todo_save(path, items, scan.discarded, &error)) goto failed;
    result = scan.errors || scan.count == TODO_MAX_RESULTS || scan.skipped_files ||
             scan.skipped_directories || scan.shortened_tasks ? 3 : 0;
    if (json) {
        todo_print_json(items, &scan, result);
        goto done;
    }
    if (!deleting) todo_summary(&scan, items, started);
    if (!deleting && isatty(STDIN_FILENO) && isatty(STDOUT_FILENO) && items->len > TODO_PAGE_SIZE) todo_print(items);
    goto done;
invalid_arguments:
    if (json) structured_json_error("Invalid todo arguments", 2);
    else fputs("Uso: todo [--json] [--force] [--no-gitignore] [--include RUTA] [--exclude RUTA]\n", stderr);
    result = 2;
    goto done_early;
failed:
    if (json) structured_json_error(error != NULL ? error->message : "Unknown error", 1);
    else fprintf(stderr, "todo: %s\n", error != NULL ? error->message : "error desconocido");
    g_clear_error(&error);
done:
    if (lock_fd >= 0) close(lock_fd);
    g_clear_pointer(&scan.cache_old, g_key_file_unref);
    g_clear_pointer(&scan.cache_new, g_key_file_unref);
    g_free(cache_path);
    g_free(lock_path);
    g_free(path);
    g_free(hash);
    g_free(directory);
done_early:
    g_hash_table_unref(scan.discarded);
    g_ptr_array_unref(scan.includes);
    g_ptr_array_unref(scan.excludes);
    g_ptr_array_unref(items);
    g_free(cwd);
    return result;
}