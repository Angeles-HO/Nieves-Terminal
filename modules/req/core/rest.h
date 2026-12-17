#ifndef NIEVES_REQ_REST_H
#define NIEVES_REQ_REST_H

#include <glib.h>
#include <json-glib/json-glib.h>
#include "http.h"

typedef struct {
    char *name;
    char *method;
    char *url;
    GPtrArray *headers;
    char *body;
    guint line;
} ReqRequest;

typedef struct {
    GPtrArray *requests;
    GHashTable *variables;
    char *directory;
} ReqDocument;

ReqDocument *req_document_parse(const char *text, GError **error);
void req_document_free(ReqDocument *document);
char *req_resolve(const ReqDocument *document, const char *input, GHashTable *responses,
                  GHashTable *dotenv, GError **error);
GHashTable *req_dotenv_load(const char *directory, GError **error);
GBytes *req_multipart_body(const char *text, const char *directory, GError **error);
void req_response_remember(GHashTable *responses, const char *name, const ReqResponse *response);
void req_request_send_async(const ReqDocument *document, const ReqRequest *request,
                            GHashTable *responses, GHashTable *dotenv, GCancellable *cancellable,
                            GAsyncReadyCallback callback, gpointer user_data);

#endif