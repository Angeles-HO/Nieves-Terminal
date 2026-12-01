#include "http.h"

#include <string.h>

gboolean req_http_valid_token(const char *token)
{
    if (token == NULL || *token == '\0') return FALSE;
    for (const char *character = token; *character != '\0'; character++)
        if (!g_ascii_isalnum(*character) && strchr("!#$%&'*+-.^_`|~", *character) == NULL) return FALSE;
    return TRUE;
}

typedef struct {
    SoupSession *session;
    SoupMessage *message;
    GInputStream *stream;
    GByteArray *body;
    gint64 started;
} ReqHttpOperation;

static void req_http_operation_free(ReqHttpOperation *operation)
{
    g_clear_object(&operation->stream);
    g_clear_object(&operation->message);
    g_clear_object(&operation->session);
    g_clear_pointer(&operation->body, g_byte_array_unref);
    g_free(operation);
}

void req_response_free(ReqResponse *response)
{
    if (response == NULL) return;
    g_free(response->reason);
    g_clear_pointer(&response->headers, soup_message_headers_unref);
    g_clear_pointer(&response->body, g_bytes_unref);
    g_free(response);
}

static void req_http_read_next(GTask *task);

static void req_http_read_done(GObject *source, GAsyncResult *result, gpointer user_data)
{
    GTask *task = G_TASK(user_data);
    ReqHttpOperation *operation = g_task_get_task_data(task);
    GError *error = NULL;
    GBytes *chunk = g_input_stream_read_bytes_finish(G_INPUT_STREAM(source), result, &error);
    gsize length;
    const guint8 *data;
    if (chunk == NULL) {
        g_task_return_error(task, error);
        g_object_unref(task);
        return;
    }
    data = g_bytes_get_data(chunk, &length);
    if (length > 0) g_byte_array_append(operation->body, data, length);
    g_bytes_unref(chunk);
    if (length == 0 || operation->body->len > REQ_RESPONSE_LIMIT) {
        ReqResponse *response = g_new0(ReqResponse, 1);
        response->status = soup_message_get_status(operation->message);
        response->reason = g_strdup(soup_message_get_reason_phrase(operation->message));
        response->headers = soup_message_headers_ref(soup_message_get_response_headers(operation->message));
        response->truncated = operation->body->len > REQ_RESPONSE_LIMIT;
        if (response->truncated) g_byte_array_set_size(operation->body, REQ_RESPONSE_LIMIT);
        response->body = g_byte_array_free_to_bytes(g_steal_pointer(&operation->body));
        response->elapsed_us = g_get_monotonic_time() - operation->started;
        g_task_return_pointer(task, response, (GDestroyNotify)req_response_free);
        g_object_unref(task);
        return;
    }
    req_http_read_next(task);
}

static void req_http_read_next(GTask *task)
{
    ReqHttpOperation *operation = g_task_get_task_data(task);
    gsize count = MIN((gsize)8192, REQ_RESPONSE_LIMIT + 1 - operation->body->len);
    g_input_stream_read_bytes_async(operation->stream, count, G_PRIORITY_DEFAULT,
                                    g_task_get_cancellable(task), req_http_read_done, task);
}

static void req_http_sent(GObject *source, GAsyncResult *result, gpointer user_data)
{
    GTask *task = G_TASK(user_data);
    ReqHttpOperation *operation = g_task_get_task_data(task);
    GError *error = NULL;
    operation->stream = soup_session_send_finish(SOUP_SESSION(source), result, &error);
    if (operation->stream == NULL) {
        g_task_return_error(task, error);
        g_object_unref(task);
        return;
    }
    req_http_read_next(task);
}

static void copy_header(const char *name, const char *value, gpointer user_data)
{
    soup_message_headers_append(user_data, name, value);
}

void req_http_send_async(const char *method, const char *url, SoupMessageHeaders *headers,
                         GBytes *body, GCancellable *cancellable, GAsyncReadyCallback callback,
                         gpointer user_data)
{
    GTask *task = g_task_new(NULL, cancellable, callback, user_data);
    ReqHttpOperation *operation = g_new0(ReqHttpOperation, 1);
    GUri *uri = url != NULL ? g_uri_parse(url, G_URI_FLAGS_NONE, NULL) : NULL;
    const char *scheme = uri != NULL ? g_uri_get_scheme(uri) : NULL;
    g_task_set_task_data(task, operation, (GDestroyNotify)req_http_operation_free);
    if (!req_http_valid_token(method) || uri == NULL || g_uri_get_host(uri) == NULL ||
        (g_strcmp0(scheme, "http") != 0 && g_strcmp0(scheme, "https") != 0)) {
        if (uri != NULL) g_uri_unref(uri);
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "Método o URL HTTP no válido");
        g_object_unref(task);
        return;
    }
    g_uri_unref(uri);
    operation->message = soup_message_new(method, url);
    if (operation->message == NULL) {
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT, "No se pudo crear la solicitud HTTP");
        g_object_unref(task);
        return;
    }
    soup_message_set_flags(operation->message, SOUP_MESSAGE_NO_REDIRECT);
    if (headers != NULL) soup_message_headers_foreach(headers, copy_header, soup_message_get_request_headers(operation->message));
    if (body != NULL) soup_message_set_request_body_from_bytes(operation->message, NULL, body);
    operation->session = soup_session_new_with_options("timeout", 30, NULL);
    operation->body = g_byte_array_new();
    operation->started = g_get_monotonic_time();
    soup_session_send_async(operation->session, operation->message, G_PRIORITY_DEFAULT,
                            cancellable, req_http_sent, task);
}

ReqResponse *req_http_send_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_pointer(G_TASK(result), error);
}