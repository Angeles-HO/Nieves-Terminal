#include "rest.h"

#include <string.h>

static void req_request_free(ReqRequest *request)
{
    g_free(request->name);
    g_free(request->method);
    g_free(request->url);
    g_ptr_array_unref(request->headers);
    g_free(request->body);
    g_free(request);
}

void req_document_free(ReqDocument *document)
{
    if (document == NULL) return;
    g_ptr_array_unref(document->requests);
    g_hash_table_unref(document->variables);
    g_free(document->directory);
    g_free(document);
}

ReqDocument *req_document_parse(const char *text, GError **error)
{
    ReqDocument *document = g_new0(ReqDocument, 1);
    GHashTable *names = g_hash_table_new(g_str_hash, g_str_equal);
    char **lines = g_strsplit(text, "\n", -1);
    char *pending_name = NULL;
    ReqRequest *request = NULL;
    GString *body = NULL;
    gboolean in_body = FALSE;
    guint body_lines = 0;
    document->requests = g_ptr_array_new_with_free_func((GDestroyNotify)req_request_free);
    document->variables = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    for (guint index = 0; lines[index] != NULL; index++) {
        char *line;
        if (in_body) {
            const char *separator = lines[index];
            while (*separator == ' ' || *separator == '\t') separator++;
            if (!g_str_has_prefix(separator, "###")) {
                if (body_lines++ > 0) g_string_append_c(body, '\n');
                g_string_append(body, lines[index]);
                continue;
            }
        }
        line = g_strstrip(lines[index]);
        if (g_str_has_prefix(line, "###")) {
            if (request != NULL && body != NULL) request->body = g_string_free(g_steal_pointer(&body), FALSE);
            request = NULL;
            in_body = FALSE;
            body_lines = 0;
            g_clear_pointer(&pending_name, g_free);
            continue;
        }
        if (request != NULL) {
            if (*line == '\0') {
                in_body = TRUE;
                body = g_string_new(NULL);
            } else if (strchr(line, ':') != NULL) g_ptr_array_add(request->headers, g_strdup(line));
            else goto invalid;
            continue;
        }
        if (g_str_has_prefix(line, "# @name ")) {
            g_free(pending_name);
            pending_name = g_strdup(g_strstrip(line + strlen("# @name ")));
            if (*pending_name == '\0') goto invalid;
        } else if (*line == '\0' || *line == '#' || g_str_has_prefix(line, "//")) continue;
        else if (*line == '@') {
            char *separator = strchr(line + 1, '=');
            char *name;
            if (separator == NULL) goto invalid;
            *separator = '\0';
            name = g_strstrip(line + 1);
            if (*name == '\0' || g_hash_table_contains(document->variables, name)) goto invalid;
            g_hash_table_insert(document->variables, g_strdup(name), g_strdup(g_strstrip(separator + 1)));
        } else {
            char *separator = strpbrk(line, " \t");
            if (separator == NULL) goto invalid;
            *separator++ = '\0';
            separator = g_strstrip(separator);
            if (*separator == '\0' || strpbrk(separator, " \t") != NULL) goto invalid;
            for (const char *character = line; *character; character++)
                if (!g_ascii_isupper(*character) && *character != '-') goto invalid;
            if (pending_name != NULL && g_hash_table_contains(names, pending_name)) goto invalid;
            request = g_new0(ReqRequest, 1);
            request->name = g_steal_pointer(&pending_name);
            request->method = g_strdup(line);
            request->url = g_strdup(separator);
            request->headers = g_ptr_array_new_with_free_func(g_free);
            request->line = index + 1;
            if (request->name != NULL) g_hash_table_add(names, request->name);
            g_ptr_array_add(document->requests, request);
        }
        continue;
invalid:
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Sintaxis REST inválida en línea %u", index + 1);
        if (body != NULL) g_string_free(body, TRUE);
        g_free(pending_name);
        g_strfreev(lines);
        g_hash_table_unref(names);
        req_document_free(document);
        return NULL;
    }
    if (request != NULL && body != NULL) request->body = g_string_free(body, FALSE);
    g_free(pending_name);
    g_strfreev(lines);
    g_hash_table_unref(names);
    return document;
}

static char *resolve_inner(const ReqDocument *document, const char *input, GHashTable *responses,
                           GHashTable *dotenv, guint depth, GError **error)
{
    GString *output = g_string_new(NULL);
    const char *cursor = input;
    if (depth > 16) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Ciclo de variables REST");
        g_string_free(output, TRUE);
        return NULL;
    }
    while (*cursor != '\0') {
        const char *start = strstr(cursor, "{{"), *end, *value = NULL;
        char *key, *expanded = NULL;
        gboolean response_reference = FALSE;
        if (start == NULL) { g_string_append(output, cursor); break; }
        g_string_append_len(output, cursor, start - cursor);
        end = strstr(start + 2, "}}");
        if (end == NULL) {
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Variable REST sin cerrar");
            goto failed;
        }
        key = g_strndup(start + 2, end - start - 2);
        g_strstrip(key);
        if (g_str_has_prefix(key, "$processEnv ")) value = g_getenv(g_strstrip(key + 12));
        else if (g_str_has_prefix(key, "$dotenv ")) value = dotenv != NULL ? g_hash_table_lookup(dotenv, g_strstrip(key + 8)) : NULL;
        else if (strstr(key, ".response.cookies.") != NULL) {
            char *separator = strstr(key, ".response.cookies.");
            char *lookup = g_strndup(key, separator - key);
            char *cookie_key = g_strconcat(lookup, ".cookies", NULL);
            JsonNode *node = responses != NULL ? g_hash_table_lookup(responses, cookie_key) : NULL;
            JsonObject *object = node != NULL && JSON_NODE_HOLDS_OBJECT(node) ? json_node_get_object(node) : NULL;
            const char *cookie = separator + strlen(".response.cookies.");
            JsonNode *member = object != NULL ? json_object_get_member(object, cookie) : NULL;
            response_reference = TRUE;
            if (member != NULL && JSON_NODE_HOLDS_VALUE(member) && json_node_get_value_type(member) == G_TYPE_STRING)
                value = json_node_get_string(member);
            g_free(cookie_key);
            g_free(lookup);
        }
        else if (strstr(key, ".response.body.") != NULL) {
            char *separator = strstr(key, ".response.body.");
            JsonNode *node;
            char **fields;
            response_reference = TRUE;
            *separator = '\0';
            node = responses != NULL ? g_hash_table_lookup(responses, key) : NULL;
            fields = g_strsplit(separator + strlen(".response.body."), ".", -1);
            for (guint index = 0; node != NULL && fields[index] != NULL; index++) {
                JsonObject *object = JSON_NODE_HOLDS_OBJECT(node) ? json_node_get_object(node) : NULL;
                node = object != NULL ? json_object_get_member(object, fields[index]) : NULL;
            }
            if (node != NULL && JSON_NODE_HOLDS_VALUE(node) && json_node_get_value_type(node) == G_TYPE_STRING)
                value = json_node_get_string(node);
            g_strfreev(fields);
        } else value = g_hash_table_lookup(document->variables, key);
        if (value == NULL) {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "Variable no resuelta: %s", key);
            g_free(key);
            goto failed;
        }
        if (key[0] != '$' && !response_reference && g_hash_table_contains(document->variables, key))
            expanded = resolve_inner(document, value, responses, dotenv, depth + 1, error);
        else expanded = g_strdup(value);
        g_free(key);
        if (expanded == NULL) goto failed;
        g_string_append(output, expanded);
        g_free(expanded);
        cursor = end + 2;
    }
    return g_string_free(output, FALSE);
failed:
    g_string_free(output, TRUE);
    return NULL;
}

char *req_resolve(const ReqDocument *document, const char *input, GHashTable *responses,
                  GHashTable *dotenv, GError **error)
{
    return resolve_inner(document, input, responses, dotenv, 0, error);
}

GHashTable *req_dotenv_load(const char *directory, GError **error)
{
    char *path = g_build_filename(directory, ".env", NULL), *contents = NULL;
    GHashTable *values = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    GError *local_error = NULL;
    if (!g_file_get_contents(path, &contents, NULL, &local_error)) {
        g_free(path);
        if (g_error_matches(local_error, G_FILE_ERROR, G_FILE_ERROR_NOENT)) {
            g_clear_error(&local_error);
            return values;
        }
        g_propagate_error(error, local_error);
        g_hash_table_unref(values);
        return NULL;
    }
    g_free(path);
    char **lines = g_strsplit(contents, "\n", -1);
    for (guint index = 0; lines[index] != NULL; index++) {
        char *line = g_strstrip(lines[index]), *separator = strchr(line, '=');
        if (*line == '\0' || *line == '#') continue;
        if (separator == NULL) {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, ".env inválido en línea %u", index + 1);
            g_strfreev(lines);
            g_free(contents);
            g_hash_table_unref(values);
            return NULL;
        }
        *separator = '\0';
        g_hash_table_replace(values, g_strdup(g_strstrip(line)), g_strdup(g_strstrip(separator + 1)));
    }
    g_strfreev(lines);
    g_free(contents);
    return values;
}

GBytes *req_multipart_body(const char *text, const char *directory, GError **error)
{
    GByteArray *body = g_byte_array_new();
    char **lines = g_strsplit(text, "\n", -1);
    for (guint index = 0; lines[index] != NULL; index++) {
        gsize length = strlen(lines[index]);
        if (length > 0 && lines[index][length - 1] == '\r') lines[index][--length] = '\0';
        if (g_str_has_prefix(lines[index], "< ")) {
            char *path = g_canonicalize_filename(g_strstrip(lines[index] + 2), directory);
            char *contents = NULL;
            gsize size = 0;
            if (!g_file_get_contents(path, &contents, &size, error)) {
                g_free(path);
                g_strfreev(lines);
                g_byte_array_unref(body);
                return NULL;
            }
            g_byte_array_append(body, (const guint8 *)contents, size);
            g_free(contents);
            g_free(path);
        } else {
            g_byte_array_append(body, (const guint8 *)lines[index], length);
        }
        if (lines[index + 1] != NULL) g_byte_array_append(body, (const guint8 *)"\r\n", 2);
    }
    g_strfreev(lines);
    return g_byte_array_free_to_bytes(body);
}

void req_response_remember(GHashTable *responses, const char *name, const ReqResponse *response)
{
    SoupMessageHeadersIter iterator;
    const char *header, *value;
    JsonObject *cookies;
    JsonNode *node;
    char *key;
    if (responses == NULL || name == NULL || response == NULL || response->headers == NULL) return;
    cookies = json_object_new();
    soup_message_headers_iter_init(&iterator, response->headers);
    while (soup_message_headers_iter_next(&iterator, &header, &value)) {
        if (g_ascii_strcasecmp(header, "Set-Cookie") == 0) {
            char *pair = g_strdup(value);
            char *end = strchr(pair, ';');
            char *separator;
            if (end != NULL) *end = '\0';
            separator = strchr(pair, '=');
            if (separator != NULL) {
                *separator++ = '\0';
                if (*g_strstrip(pair) != '\0') json_object_set_string_member(cookies, pair, g_strstrip(separator));
            }
            g_free(pair);
        }
    }
    node = json_node_new(JSON_NODE_OBJECT);
    json_node_take_object(node, cookies);
    key = g_strconcat(name, ".cookies", NULL);
    g_hash_table_replace(responses, key, node);
}

static void req_request_finished(GObject *source, GAsyncResult *result, gpointer data)
{
    GTask *task = G_TASK(data);
    GError *error = NULL;
    ReqResponse *response = req_http_send_finish(result, &error);
    (void)source;
    if (response == NULL) g_task_return_error(task, error);
    else g_task_return_pointer(task, response, (GDestroyNotify)req_response_free);
    g_object_unref(task);
}

void req_request_send_async(const ReqDocument *document, const ReqRequest *request,
                            GHashTable *responses, GHashTable *dotenv, GCancellable *cancellable,
                            GAsyncReadyCallback callback, gpointer user_data)
{
    GTask *task = g_task_new(NULL, cancellable, callback, user_data);
    GError *error = NULL;
    SoupMessageHeaders *headers = soup_message_headers_new(SOUP_MESSAGE_HEADERS_REQUEST);
    GBytes *body = NULL;
    char *url = req_resolve(document, request->url, responses, dotenv, &error);
    char *text = NULL;
    if (url == NULL) goto done;
    for (guint index = 0; index < request->headers->len; index++) {
        char *header = req_resolve(document, g_ptr_array_index(request->headers, index), responses, dotenv, &error);
        char *separator;
        if (header == NULL) goto done;
        separator = strchr(header, ':');
        if (separator == NULL || separator == header || strchr(header, '\n') != NULL || strchr(header, '\r') != NULL) {
            g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Cabecera HTTP inválida");
            g_free(header);
            goto done;
        }
        *separator = '\0';
        if (!req_http_valid_token(header)) {
            g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Cabecera HTTP inválida");
            g_free(header);
            goto done;
        }
        soup_message_headers_append(headers, header, g_strstrip(separator + 1));
        g_free(header);
    }
    if (request->body != NULL) {
        text = req_resolve(document, request->body, responses, dotenv, &error);
        if (text == NULL) goto done;
        const char *content_type = soup_message_headers_get_one(headers, "Content-Type");
        if (content_type != NULL && g_ascii_strncasecmp(content_type, "multipart/form-data", 19) == 0) {
            body = req_multipart_body(text, document->directory, &error);
            if (body == NULL) goto done;
        } else {
            gsize length = strlen(text);
            if (content_type != NULL && g_ascii_strncasecmp(content_type, "application/x-www-form-urlencoded", 33) == 0) {
                while (length > 0 && (text[length - 1] == '\n' || text[length - 1] == '\r')) length--;
            }
            body = g_bytes_new(text, length);
        }
    }
    req_http_send_async(request->method, url, headers, body, cancellable, req_request_finished, task);
done:
    if (error != NULL) {
        g_task_return_error(task, error);
        g_object_unref(task);
    }
    g_clear_pointer(&body, g_bytes_unref);
    soup_message_headers_unref(headers);
    g_free(url);
    g_free(text);
}