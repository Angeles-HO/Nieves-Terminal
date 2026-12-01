#define _GNU_SOURCE
#include "history.h"

#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#define HISTORY_LIMIT 200
#define HISTORY_MAX_BYTES (16 * 1024 * 1024)

void req_history_entry_free(gpointer data)
{
    ReqHistoryEntry *entry = data;
    g_free(entry->id);
    g_free(entry->method);
    g_free(entry->url);
    g_clear_pointer(&entry->headers, g_ptr_array_unref);
    g_free(entry->body);
    g_free(entry->origin);
    g_free(entry->source);
    g_free(entry->name);
    g_free(entry);
}

static gboolean sensitive_name(const char *name)
{
    char *lower = g_ascii_strdown(name, -1);
    gboolean sensitive = strstr(lower, "token") != NULL || strstr(lower, "password") != NULL ||
                         strstr(lower, "passwd") != NULL || strstr(lower, "passphrase") != NULL ||
                         strstr(lower, "credential") != NULL || strstr(lower, "secret") != NULL ||
                         strstr(lower, "key") != NULL || strstr(lower, "auth") != NULL ||
                         strstr(lower, "cookie") != NULL || strstr(lower, "session") != NULL ||
                         strcmp(lower, "pass") == 0 || strcmp(lower, "pwd") == 0;
    g_free(lower);
    return sensitive;
}

static char *mask_pairs(const char *input, gboolean *masked)
{
    char **parts = g_strsplit(input, "&", -1);
    GString *result = g_string_new(NULL);
    for (guint index = 0; parts[index] != NULL; index++) {
        char *separator = strchr(parts[index], '=');
        char *raw_name = separator != NULL ? g_strndup(parts[index], separator - parts[index]) : g_strdup(parts[index]);
        char *name = g_uri_unescape_string(raw_name, NULL);
        if (index > 0) g_string_append_c(result, '&');
        if (name == NULL || sensitive_name(name)) {
            g_string_append_printf(result, "%s=[oculto]", raw_name);
            *masked = TRUE;
        } else g_string_append(result, parts[index]);
        g_free(raw_name);
        g_free(name);
    }
    g_strfreev(parts);
    return g_string_free(result, FALSE);
}

static char *mask_url(const char *url, gboolean *masked)
{
    GUri *uri = g_uri_parse(url, G_URI_FLAGS_ENCODED, NULL);
    char *query, *result;
    if (uri == NULL) {
        *masked = TRUE;
        return g_strdup("[URL oculta]");
    }
    query = g_uri_get_query(uri) != NULL ? mask_pairs(g_uri_get_query(uri), masked) : NULL;
    if (g_uri_get_userinfo(uri) != NULL) *masked = TRUE;
    result = g_uri_join(G_URI_FLAGS_ENCODED, g_uri_get_scheme(uri),
                        g_uri_get_userinfo(uri) != NULL ? "[oculto]" : NULL,
                        g_uri_get_host(uri), g_uri_get_port(uri), g_uri_get_path(uri), query, NULL);
    g_free(query);
    g_uri_unref(uri);
    return result;
}

static void mask_json(JsonNode *node, gboolean *masked)
{
    if (JSON_NODE_HOLDS_OBJECT(node)) {
        JsonObject *object = json_node_get_object(node);
        GList *members = json_object_get_members(object);
        for (GList *item = members; item != NULL; item = item->next) {
            const char *name = item->data;
            if (sensitive_name(name)) {
                json_object_set_string_member(object, name, "[oculto]");
                *masked = TRUE;
            } else mask_json(json_object_get_member(object, name), masked);
        }
        g_list_free(members);
    } else if (JSON_NODE_HOLDS_ARRAY(node)) {
        JsonArray *array = json_node_get_array(node);
        for (guint index = 0; index < json_array_get_length(array); index++)
            mask_json(json_array_get_element(array, index), masked);
    }
}

static char *mask_body(const char *body, gboolean form, gboolean *masked)
{
    JsonParser *parser;
    char *result;
    gboolean body_masked = FALSE;
    if (body == NULL) return NULL;
    parser = json_parser_new();
    if (json_parser_load_from_data(parser, body, -1, NULL) &&
        (JSON_NODE_HOLDS_OBJECT(json_parser_get_root(parser)) || JSON_NODE_HOLDS_ARRAY(json_parser_get_root(parser)))) {
        JsonGenerator *generator = json_generator_new();
        mask_json(json_parser_get_root(parser), &body_masked);
        if (body_masked) {
            json_generator_set_root(generator, json_parser_get_root(parser));
            result = json_generator_to_data(generator, NULL);
        } else result = g_strdup(body);
        *masked |= body_masked;
        g_object_unref(generator);
    } else if (form) result = mask_pairs(body, masked);
    else {
        *masked = TRUE;
        result = g_strdup("[cuerpo oculto]");
    }
    g_object_unref(parser);
    return result;
}

static char *history_directory(void)
{
    const char *state = g_getenv("XDG_STATE_HOME");
    if (state != NULL && g_path_is_absolute(state)) return g_build_filename(state, "nieves-terminal", NULL);
    return g_build_filename(g_get_home_dir(), ".local", "state", "nieves-terminal", NULL);
}

static int history_lock(char **path, GError **error)
{
    char *directory = history_directory();
    char *lock = g_build_filename(directory, "req-history.lock", NULL);
    struct stat status;
    int descriptor = -1;
    if (g_mkdir_with_parents(directory, 0700) == 0 && g_lstat(directory, &status) == 0 &&
        S_ISDIR(status.st_mode) && status.st_uid == getuid() && g_chmod(directory, 0700) == 0)
        descriptor = g_open(lock, O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (descriptor >= 0 && (fstat(descriptor, &status) != 0 || !S_ISREG(status.st_mode) ||
                            status.st_uid != getuid() || fchmod(descriptor, 0600) != 0 || flock(descriptor, LOCK_EX) != 0)) {
        close(descriptor);
        descriptor = -1;
    }
    if (descriptor < 0)
        g_set_error(error, G_FILE_ERROR, g_file_error_from_errno(errno), "Historial: %s", g_strerror(errno));
    *path = g_build_filename(directory, "req-history", NULL);
    g_free(lock);
    g_free(directory);
    return descriptor;
}

static GKeyFile *history_read(const char *path, GError **error)
{
    GKeyFile *file = g_key_file_new();
    struct stat status;
    int descriptor = g_open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0);
    GString *contents = g_string_new(NULL);
    if (descriptor < 0 && errno == ENOENT) {
        g_string_free(contents, TRUE);
        return file;
    }
    if (descriptor < 0 || fstat(descriptor, &status) != 0 || !S_ISREG(status.st_mode) ||
        status.st_uid != getuid() || status.st_size < 0 || status.st_size > HISTORY_MAX_BYTES) goto fail;
    for (;;) {
        char buffer[8192];
        ssize_t count = read(descriptor, buffer, sizeof(buffer));
        if (count < 0 && errno == EINTR) continue;
        if (count < 0 || contents->len + (gsize)count > HISTORY_MAX_BYTES) goto fail;
        if (count == 0) break;
        g_string_append_len(contents, buffer, count);
    }
    close(descriptor);
    if (!g_key_file_load_from_data(file, contents->str, contents->len, G_KEY_FILE_NONE, error)) {
        g_key_file_unref(file);
        file = NULL;
    }
    g_string_free(contents, TRUE);
    return file;
fail:
    if (descriptor >= 0) close(descriptor);
    g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_FAILED, "No se pudo leer el historial de forma segura");
    g_key_file_unref(file);
    g_string_free(contents, TRUE);
    return NULL;
}

static gboolean history_write(GKeyFile *file, const char *path, GError **error)
{
    gsize length;
    char *data = g_key_file_to_data(file, &length, error);
    gboolean result = data != NULL && g_file_set_contents_full(path, data, length,
        G_FILE_SET_CONTENTS_CONSISTENT | G_FILE_SET_CONTENTS_DURABLE, 0600, error);
    g_free(data);
    return result;
}

static gint compare_entries(gconstpointer first, gconstpointer second)
{
    const ReqHistoryEntry *left = *(ReqHistoryEntry *const *)first;
    const ReqHistoryEntry *right = *(ReqHistoryEntry *const *)second;
    return left->last < right->last ? 1 : left->last > right->last ? -1 : g_strcmp0(left->id, right->id);
}

static GPtrArray *history_entries(GKeyFile *file)
{
    GPtrArray *entries = g_ptr_array_new_with_free_func(req_history_entry_free);
    gsize count;
    char **groups = g_key_file_get_groups(file, &count);
    for (gsize index = 0; index < count; index++) {
        ReqHistoryEntry *entry = g_new0(ReqHistoryEntry, 1);
        gsize headers_count = 0;
        char **headers = g_key_file_get_string_list(file, groups[index], "headers", &headers_count, NULL);
        entry->id = g_strdup(groups[index]);
        entry->method = g_key_file_get_string(file, groups[index], "method", NULL);
        entry->url = g_key_file_get_string(file, groups[index], "url", NULL);
        entry->body = g_key_file_get_string(file, groups[index], "body", NULL);
        entry->origin = g_key_file_get_string(file, groups[index], "origin", NULL);
        entry->source = g_key_file_get_string(file, groups[index], "source", NULL);
        entry->name = g_key_file_get_string(file, groups[index], "name", NULL);
        entry->headers = g_ptr_array_new_with_free_func(g_free);
        for (gsize header = 0; header < headers_count; header++) g_ptr_array_add(entry->headers, g_strdup(headers[header]));
        g_strfreev(headers);
        entry->last = g_key_file_get_int64(file, groups[index], "last", NULL);
        entry->count = g_key_file_get_integer(file, groups[index], "count", NULL);
        entry->status = g_key_file_get_integer(file, groups[index], "status", NULL);
        entry->elapsed_us = g_key_file_get_int64(file, groups[index], "elapsed_us", NULL);
        entry->size = g_key_file_get_uint64(file, groups[index], "size", NULL);
        entry->masked = g_key_file_get_boolean(file, groups[index], "masked", NULL);
        if (entry->method == NULL || entry->url == NULL) req_history_entry_free(entry);
        else g_ptr_array_add(entries, entry);
    }
    g_strfreev(groups);
    g_ptr_array_sort(entries, compare_entries);
    return entries;
}

GPtrArray *req_history_load(GError **error)
{
    char *path;
    int lock = history_lock(&path, error);
    GKeyFile *file = lock >= 0 ? history_read(path, error) : NULL;
    GPtrArray *entries = file != NULL ? history_entries(file) : NULL;
    if (file != NULL) g_key_file_unref(file);
    if (lock >= 0) close(lock);
    g_free(path);
    return entries;
}

static gint compare_strings(gconstpointer first, gconstpointer second)
{
    return g_strcmp0(*(char *const *)first, *(char *const *)second);
}

gboolean req_history_record(const ReqRequest *request, const char *origin, const char *source, gboolean direct,
                            guint status, gint64 elapsed_us, gsize size, GError **error)
{
    char *path, *id, *url, *body;
    GPtrArray *sorted = g_ptr_array_new_with_free_func(g_free), *safe = g_ptr_array_new_with_free_func(g_free);
    GChecksum *hash = g_checksum_new(G_CHECKSUM_SHA256);
    gboolean masked = FALSE, result = FALSE, form = FALSE;
    int lock;
    GKeyFile *file;
    GPtrArray *entries;
    for (guint index = 0; index < request->headers->len; index++)
        g_ptr_array_add(sorted, g_strdup(g_ptr_array_index(request->headers, index)));
    g_ptr_array_sort(sorted, compare_strings);
    g_checksum_update(hash, (const guchar *)request->method, strlen(request->method) + 1);
    g_checksum_update(hash, (const guchar *)request->url, strlen(request->url) + 1);
    g_checksum_update(hash, (const guchar *)"headers", sizeof("headers"));
    for (guint index = 0; index < sorted->len; index++) {
        const char *header = g_ptr_array_index(sorted, index);
        const char *colon = strchr(header, ':');
        char *name = colon != NULL ? g_strndup(header, colon - header) : g_strdup(header);
        if (colon != NULL && g_ascii_strcasecmp(name, "Content-Type") == 0) {
            const char *value = colon + 1;
            while (g_ascii_isspace(*value)) value++;
            form = g_ascii_strncasecmp(value, "application/x-www-form-urlencoded", 33) == 0 &&
                   (value[33] == '\0' || value[33] == ';' || g_ascii_isspace(value[33]));
        }
        g_checksum_update(hash, (const guchar *)header, strlen(header) + 1);
        if (direct && sensitive_name(name)) {
            g_ptr_array_add(safe, g_strdup_printf("%s: [oculto]", name));
            masked = TRUE;
        } else g_ptr_array_add(safe, g_strdup(header));
        g_free(name);
    }
    g_checksum_update(hash, (const guchar *)"body", sizeof("body"));
    if (request->body != NULL) g_checksum_update(hash, (const guchar *)request->body, strlen(request->body) + 1);
    id = g_strdup(g_checksum_get_string(hash));
    g_checksum_free(hash);
    url = direct ? mask_url(request->url, &masked) : g_strdup(request->url);
    body = direct ? mask_body(request->body, form, &masked) : g_strdup(request->body);
    lock = history_lock(&path, error);
    file = lock >= 0 ? history_read(path, error) : NULL;
    if (file == NULL) goto done;
    g_key_file_set_string(file, id, "method", request->method);
    g_key_file_set_string(file, id, "url", url);
    g_key_file_set_string_list(file, id, "headers", (const char *const *)safe->pdata, safe->len);
    if (body != NULL) g_key_file_set_string(file, id, "body", body);
    else g_key_file_remove_key(file, id, "body", NULL);
    g_key_file_set_string(file, id, "origin", origin != NULL ? origin : "cli");
    g_key_file_set_string(file, id, "source", source != NULL ? source : "cli");
    if (request->name != NULL) g_key_file_set_string(file, id, "name", request->name);
    else g_key_file_remove_key(file, id, "name", NULL);
    g_key_file_set_int64(file, id, "last", g_get_real_time());
    g_key_file_set_integer(file, id, "count", g_key_file_get_integer(file, id, "count", NULL) + 1);
    g_key_file_set_integer(file, id, "status", status);
    g_key_file_set_int64(file, id, "elapsed_us", elapsed_us);
    g_key_file_set_uint64(file, id, "size", size);
    g_key_file_set_boolean(file, id, "masked", masked);
    entries = history_entries(file);
    for (guint index = HISTORY_LIMIT; index < entries->len; index++) {
        ReqHistoryEntry *entry = g_ptr_array_index(entries, index);
        g_key_file_remove_group(file, entry->id, NULL);
    }
    g_ptr_array_unref(entries);
    result = history_write(file, path, error);
    g_key_file_unref(file);
done:
    if (lock >= 0) close(lock);
    g_free(path);
    g_free(url);
    g_free(body);
    g_free(id);
    g_ptr_array_unref(sorted);
    g_ptr_array_unref(safe);
    return result;
}

gboolean req_history_clear(GError **error)
{
    char *path;
    int lock = history_lock(&path, error);
    GKeyFile *file = g_key_file_new();
    gboolean result = lock >= 0 && history_write(file, path, error);
    g_key_file_unref(file);
    if (lock >= 0) close(lock);
    g_free(path);
    return result;
}