#define _GNU_SOURCE
#include "cmd.h"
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

#define TODO_MAX_FILE (1024 * 1024)
#define TODO_MAX_RESULTS 10000
#define TODO_MAX_DEPTH 64
#define TODO_PAGE_SIZE 20

typedef struct {
    char *type;
    char *path;
    char *task;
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
} TodoScan;

static void todo_item_free(gpointer data)
{
    TodoItem *item = data;
    g_free(item->type);
    g_free(item->path);
    g_free(item->task);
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

typedef enum {
    TODO_CODE, TODO_BLOCK_COMMENT, TODO_SINGLE_QUOTE, TODO_DOUBLE_QUOTE, TODO_TEMPLATE, TODO_REGEX
} TodoJsState;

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

static char *todo_js_comments(const char *line, TodoJsState *state, gboolean *regex_class)
{
    gsize length = strlen(line);
    char *comments = g_strnfill(length, ' ');
    char previous = '\0';
    gboolean escaped = FALSE;
    for (gsize index = 0; index < length; index++) {
        char current = line[index], next = index + 1 < length ? line[index + 1] : '\0';
        if (*state == TODO_BLOCK_COMMENT) {
            if (current == '*' && next == '/') { *state = TODO_CODE; index++; }
            else comments[index] = current;
        } else if (*state != TODO_CODE) {
            if (escaped) escaped = FALSE;
            else if (current == '\\') escaped = TRUE;
            else if (*state == TODO_REGEX && current == '[') *regex_class = TRUE;
            else if (*state == TODO_REGEX && current == ']') *regex_class = FALSE;
            else if ((*state == TODO_SINGLE_QUOTE && current == '\'') ||
                     (*state == TODO_DOUBLE_QUOTE && current == '"') ||
                     (*state == TODO_TEMPLATE && current == '`') ||
                     (*state == TODO_REGEX && current == '/' && !*regex_class)) {
                *state = TODO_CODE;
                previous = 'v';
            }
        } else if (current == '/' && next == '/') {
            memcpy(comments + index + 2, line + index + 2, length - index - 2);
            break;
        } else if (current == '/' && next == '*') {
            *state = TODO_BLOCK_COMMENT;
            index++;
        } else if (current == '\'' || current == '"' || current == '`') {
            *state = current == '\'' ? TODO_SINGLE_QUOTE : current == '"' ? TODO_DOUBLE_QUOTE : TODO_TEMPLATE;
        } else if (current == '/' && todo_js_regex_start(line, index, previous)) {
            *state = TODO_REGEX;
            *regex_class = FALSE;
        } else if (!g_ascii_isspace(current)) previous = current;
    }
    if (*state == TODO_SINGLE_QUOTE || *state == TODO_DOUBLE_QUOTE || *state == TODO_REGEX) *state = TODO_CODE;
    return comments;
}

static void todo_scan_file(TodoScan *scan, const char *path, const char *relative)
{
    int descriptor = g_open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW, 0);
    struct stat status;
    char *contents, **lines;
    gsize length = 0;
    gboolean javascript = g_str_has_suffix(path, ".ts") || g_str_has_suffix(path, ".tsx") ||
                          g_str_has_suffix(path, ".js") || g_str_has_suffix(path, ".jsx") ||
                          g_str_has_suffix(path, ".mjs") || g_str_has_suffix(path, ".cjs") ||
                          g_str_has_suffix(path, ".mts") || g_str_has_suffix(path, ".cts");
    TodoJsState state = TODO_CODE;
    gboolean regex_class = FALSE;
    if (descriptor < 0) { scan->errors++; return; }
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
    close(descriptor);
    if (length > TODO_MAX_FILE || memchr(contents, '\0', length) != NULL) {
        if (length > TODO_MAX_FILE) scan->skipped_files++;
        g_free(contents);
        return;
    }
    contents[length] = '\0';
    lines = g_strsplit(contents, "\n", -1);
    for (guint index = 0; lines[index] != NULL && scan->count < TODO_MAX_RESULTS; index++) {
        GMatchInfo *match = NULL;
        char *valid;
        valid = g_utf8_make_valid(lines[index], -1);
        char *search = javascript ? todo_js_comments(valid, &state, &regex_class) : g_strdup(valid);
        if (g_regex_match(scan->pattern, search, 0, &match)) {
            TodoItem *item = g_new0(TodoItem, 1);
            char *matched = g_match_info_fetch(match, 0);
            char *text = todo_safe_text(matched);
            char *type = g_match_info_fetch_named(match, "type");
            char *display_path = todo_safe_text(relative);
            if (g_utf8_strlen(text, -1) > 512) scan->shortened_tasks++;
            char *end = g_utf8_offset_to_pointer(text, MIN(g_utf8_strlen(text, -1), 512));
            *end = '\0';
            item->type = g_ascii_strup(type, -1);
            item->path = g_strdup_printf("%s:%u", display_path, index + 1);
            item->task = g_strdup(g_strstrip(text));
            g_free(type);
            g_free(display_path);
            g_free(text);
            g_free(matched);
            g_async_queue_push(scan->queue, item);
            scan->count++;
        }
        if (match != NULL) g_match_info_free(match);
        g_free(search);
        g_free(valid);
    }
    g_strfreev(lines);
    g_free(contents);
}

static gboolean todo_skip_directory(const char *name)
{
    static const char *excluded[] = {".git", ".hg", ".svn", "node_modules", "build", "dist", "target", ".venv", "__pycache__", NULL};
    for (guint index = 0; excluded[index] != NULL; index++)
        if (strcmp(name, excluded[index]) == 0) return TRUE;
    return FALSE;
}

static void todo_scan_directory(TodoScan *scan, const char *relative, guint depth)
{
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
        else if (S_ISDIR(status.st_mode) && !todo_skip_directory(name)) {
            if (depth < TODO_MAX_DEPTH) todo_scan_directory(scan, child_relative, depth + 1);
            else scan->skipped_directories++;
        }
        else if (S_ISREG(status.st_mode)) todo_scan_file(scan, child, child_relative);
        g_free(child);
        g_free(child_relative);
    }
    g_dir_close(directory);
    g_free(path);
}

static gpointer todo_scan_thread(gpointer data)
{
    TodoScan *scan = data;
    todo_scan_directory(scan, "", 0);
    g_async_queue_push(scan->queue, scan);
    return NULL;
}

static void todo_print_page(GPtrArray *items, guint page)
{
    guint start = page * TODO_PAGE_SIZE;
    puts("N  | TYPE | PATH | TASK");
    for (guint index = start; index < items->len && index < start + TODO_PAGE_SIZE; index++) {
        TodoItem *item = g_ptr_array_index(items, index);
        printf("%u | %s | %s | %s\n", index + 1, item->type, item->path, item->task);
    }
}

static void todo_print(GPtrArray *items)
{
    guint page = 0, pages = MAX(1, (items->len + TODO_PAGE_SIZE - 1) / TODO_PAGE_SIZE);
    char input[64];
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        puts("N  | TYPE | PATH | TASK");
        for (guint index = 0; index < items->len; index++) {
            TodoItem *item = g_ptr_array_index(items, index);
            printf("%u | %s | %s | %s\n", index + 1, item->type, item->path, item->task);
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
    json_builder_set_member_name(builder, "items"); json_builder_begin_array(builder);
    for (guint index = 0; index < items->len; index++) {
        TodoItem *item = g_ptr_array_index(items, index);
        json_builder_begin_object(builder);
        json_builder_set_member_name(builder, "type"); json_builder_add_string_value(builder, item->type);
        json_builder_set_member_name(builder, "path"); json_builder_add_string_value(builder, item->path);
        json_builder_set_member_name(builder, "task"); json_builder_add_string_value(builder, item->task);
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

static gboolean todo_save(const char *path, GPtrArray *items, GError **error)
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
        g_free(group);
    }
    contents = g_key_file_to_data(keyfile, NULL, NULL);
    result = g_file_set_contents_full(path, contents, -1, G_FILE_SET_CONTENTS_CONSISTENT | G_FILE_SET_CONTENTS_DURABLE, 0600, error);
    g_free(contents);
    g_key_file_unref(keyfile);
    return result;
}

static gboolean todo_load(const char *path, GPtrArray *items, GError **error)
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
        TodoItem *item = g_new0(TodoItem, 1);
        item->type = g_key_file_get_string(keyfile, groups[index], "type", NULL);
        item->path = g_key_file_get_string(keyfile, groups[index], "path", NULL);
        item->task = g_key_file_get_string(keyfile, groups[index], "task", NULL);
        if (item->type == NULL || item->path == NULL || item->task == NULL) {
            todo_item_free(item);
            g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "instantánea de tareas inválida");
            g_strfreev(groups);
            g_key_file_unref(keyfile);
            return FALSE;
        }
        g_ptr_array_add(items, item);
    }
    g_strfreev(groups);
    g_key_file_unref(keyfile);
    return TRUE;
}

int todo_run(int argc, char **argv, const Theme *theme)
{
    const char *state_home = g_getenv("XDG_STATE_HOME");
    char *cwd = g_get_current_dir(), *hash, *directory, *path, *lock_path;
    GPtrArray *items = g_ptr_array_new_with_free_func(todo_item_free);
    GError *error = NULL;
    int lock_fd = -1, result = 1;
    gboolean listing = argc == 2 && (strcmp(argv[1], "-l") == 0 || strcmp(argv[1], "--list") == 0);
    gboolean deleting = argc == 3 && (strcmp(argv[1], "-rm") == 0 || strcmp(argv[1], "--remove") == 0);
    gboolean json = structured_json_requested(argc, argv);
    TodoScan scan = {0};
    (void)theme;
    if (argc > 1 && strcmp(argv[1], "-d") == 0) {
        fputs("todo: opción retirada '-d'; usa 'todo -rm N'\n", stderr);
        result = 2;
        goto done_early;
    }
    if (argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
        puts("Uso: todo [-l | --list | -rm N | --remove N | -h]\n  todo     Escanear el directorio actual\n  todo -l, --list  Listar la última instantánea\n  todo -rm, --remove N  Eliminar una entrada guardada, sin editar el archivo");
        result = 0;
        goto done_early;
    }
    if ((json && (argc != 2 || strcmp(argv[1], "--json") != 0)) ||
        (argc != 1 && !listing && !deleting && !json)) {
        if (json) structured_json_error("Invalid todo arguments", 2);
        else fputs("Uso: todo [-l | --list | -rm N | --remove N | -h]\n", stderr);
        result = 2;
        goto done_early;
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
    if (listing || deleting) {
        if (!todo_load(path, items, &error)) {
            if (g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_NOENT)) g_clear_error(&error);
            else goto failed;
        }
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
            g_ptr_array_remove_index(items, (guint)number - 1);
        }
    } else {
        GThread *thread;
        scan.root = cwd;
        scan.queue = g_async_queue_new();
        scan.pattern = g_regex_new("(?i)\\b(?<type>TODO|FIX|ERROR|BUG): +[^\\r\\n]*", 0, 0, &error);
        if (scan.pattern == NULL) { g_async_queue_unref(scan.queue); goto failed; }
        thread = g_thread_new("todo-scan", todo_scan_thread, &scan);
        if (!json) { puts("N  | TYPE | PATH | TASK"); fflush(stdout); }
        for (;;) {
            gpointer entry = g_async_queue_pop(scan.queue);
            TodoItem *item;
            if (entry == &scan) break;
            item = entry;
            g_ptr_array_add(items, item);
            if (!json) { printf("%u | %s | %s | %s\n", items->len, item->type, item->path, item->task); fflush(stdout); }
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
    }
    if (!todo_save(path, items, &error)) goto failed;
    result = scan.errors || scan.count == TODO_MAX_RESULTS || scan.skipped_files ||
             scan.skipped_directories || scan.shortened_tasks ? 3 : 0;
    if (json) {
        todo_print_json(items, &scan, result);
        goto done;
    }
    if (!deleting && isatty(STDIN_FILENO) && isatty(STDOUT_FILENO) && items->len > TODO_PAGE_SIZE) todo_print(items);
    goto done;
failed:
    if (json) structured_json_error(error != NULL ? error->message : "Unknown error", 1);
    else fprintf(stderr, "todo: %s\n", error != NULL ? error->message : "error desconocido");
    g_clear_error(&error);
done:
    if (lock_fd >= 0) close(lock_fd);
    g_free(lock_path);
    g_free(path);
    g_free(hash);
    g_free(directory);
done_early:
    g_ptr_array_unref(items);
    g_free(cwd);
    return result;
}