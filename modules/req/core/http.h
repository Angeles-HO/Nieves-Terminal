#ifndef NIEVES_REQ_HTTP_H
#define NIEVES_REQ_HTTP_H

#include <libsoup/soup.h>

#define REQ_RESPONSE_LIMIT (2 * 1024 * 1024)

gboolean req_http_valid_token(const char *token);

typedef struct {
    guint status;
    char *reason;
    SoupMessageHeaders *headers;
    GBytes *body;
    gboolean truncated;
    gint64 elapsed_us;
} ReqResponse;

void req_http_send_async(const char *method, const char *url, SoupMessageHeaders *headers,
                         GBytes *body, GCancellable *cancellable, GAsyncReadyCallback callback,
                         gpointer user_data);
ReqResponse *req_http_send_finish(GAsyncResult *result, GError **error);
void req_response_free(ReqResponse *response);

#endif