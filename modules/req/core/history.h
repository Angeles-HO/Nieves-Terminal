#ifndef NIEVES_REQ_HISTORY_H
#define NIEVES_REQ_HISTORY_H

#include "rest.h"

typedef struct {
    char *id;
    char *method;
    char *url;
    GPtrArray *headers;
    char *body;
    char *origin;
    char *source;
    char *name;
    gint64 last;
    guint count;
    guint status;
    gint64 elapsed_us;
    gsize size;
    gboolean masked;
} ReqHistoryEntry;

void req_history_entry_free(gpointer data);
GPtrArray *req_history_load(GError **error);
gboolean req_history_record(const ReqRequest *request, const char *origin, const char *source, gboolean direct,
                            guint status, gint64 elapsed_us, gsize size, GError **error);
gboolean req_history_clear(GError **error);

#endif