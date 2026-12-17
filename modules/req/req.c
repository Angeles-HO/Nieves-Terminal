#include "cmd.h"
#include "core/http.h"
#include "core/rest.h"
#include "core/history.h"
#include "structured_json.h"
#include "instance_ipc.h"

#include <stdio.h>
#include <string.h>
#include <poll.h>
#include <stddef.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <glib/gstdio.h>

typedef struct {
    GMainLoop *loop;
    ReqResponse *response;
    GError *error;
} CliResult;

static int edit_request(const char *file)
{
    char *cwd = g_get_current_dir();
    char *path = file != NULL ? g_canonicalize_filename(file, cwd) : NULL;
    int result = 1;
    if (strpbrk(cwd, "\r\n") != NULL || (path != NULL && strpbrk(path, "\r\n") != NULL)) {
        fprintf(stderr, "req: ruta no válida\n");
    } else if (nieves_instance_available()) {
        char *request = path != NULL ? g_strdup_printf("rest cwd=%s\nfile=%s", cwd, path)
                                     : g_strdup_printf("rest cwd=%s", cwd);
        int descriptor = -1, acknowledged = 0;
        if (strlen(request) < 4096) {
            descriptor = nieves_instance_connect();
            if (descriptor >= 0 && nieves_instance_send(descriptor, request, strlen(request), MSG_DONTWAIT, -1) == (ssize_t)strlen(request) &&
                nieves_instance_receive(descriptor, &acknowledged, sizeof(acknowledged), 1500) != (ssize_t)sizeof(acknowledged)) acknowledged = 0;
        }
        if (descriptor >= 0) close(descriptor);
        g_free(request);
        if (acknowledged == 1) result = 0;
        else fprintf(stderr, "req: no se pudo abrir el editor REST en la ventana\n");
    } else {
        const char *editor = g_getenv("EDITOR");
        char **arguments = NULL, **command;
        GError *error = NULL;
        int count, status = 0;
        if (editor == NULL || *editor == '\0') editor = "nano";
        if (path == NULL) {
            int descriptor = g_file_open_tmp("nieves-req-XXXXXX.rest", &path, &error);
            if (descriptor >= 0) close(descriptor);
        }
        if (error == NULL && g_shell_parse_argv(editor, &count, &arguments, &error)) {
            command = g_new0(char *, count + 2);
            for (int index = 0; index < count; index++) command[index] = arguments[index];
            command[count] = path;
            if (g_spawn_sync(NULL, command, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_CHILD_INHERITS_STDIN,
                             NULL, NULL, NULL, NULL, &status, &error) && g_spawn_check_wait_status(status, &error)) {
                printf("Archivo: %s\nEjecutar con: req -r ARCHIVO --all\n", path);
                result = 0;
            }
            g_free(command);
        }
        if (error != NULL) fprintf(stderr, "req: %s\n", error->message);
        g_clear_error(&error);
        g_strfreev(arguments);
    }
    g_free(path);
    g_free(cwd);
    return result;
}

static void on_response(GObject *source, GAsyncResult *result, gpointer data)
{
    CliResult *state = data;
    (void)source;
    state->response = req_http_send_finish(result, &state->error);
    g_main_loop_quit(state->loop);
}

static void print_colored(FILE *stream, const char *text, gsize length, const Theme *theme, ReqColor color)
{
    const char *value = theme != NULL ? theme->req_colors[color] : "";
    if (*value != '\0') fprintf(stream, "\033[%sm", theme_ansi_code(value));
    fwrite(text, 1, length, stream);
    if (*value != '\0') fputs("\033[0m", stream);
}

static void print_json(const char *text, gsize length, const Theme *theme)
{
    gsize cursor = 0;
    while (cursor < length) {
        gsize start = cursor, end;
        ReqColor color;
        if (text[cursor] == '"') {
            cursor++;
            while (cursor < length && text[cursor] != '"') {
                if (text[cursor] == '\\' && cursor + 1 < length) cursor++;
                cursor++;
            }
            if (cursor < length) cursor++;
            end = cursor;
            while (end < length && g_ascii_isspace(text[end])) end++;
            color = end < length && text[end] == ':' ? REQ_JSON_KEY : REQ_JSON_STRING;
        } else if (text[cursor] == '-' || g_ascii_isdigit(text[cursor])) {
            cursor++;
            while (cursor < length && strchr("0123456789.eE+-", text[cursor]) != NULL) cursor++;
            color = REQ_JSON_NUMBER;
        } else if (g_ascii_isalpha(text[cursor])) {
            while (cursor < length && g_ascii_isalpha(text[cursor])) cursor++;
            color = REQ_JSON_LITERAL;
        } else {
            putchar(text[cursor++]);
            continue;
        }
        print_colored(stdout, text + start, cursor - start, theme, color);
    }
}

static void print_uncolored_body(const char *text, gsize length)
{
    for (gsize index = 0; index < length; index++) {
        if (text[index] != '\033') {
            putchar(text[index]);
        } else if (index + 1 < length && text[index + 1] == '[') {
            index += 2;
            while (index < length && (unsigned char)text[index] < 0x40) index++;
        } else if (index + 1 < length && text[index + 1] == ']') {
            index += 2;
            while (index < length && text[index] != '\a' &&
                   !(text[index] == '\033' && index + 1 < length && text[index + 1] == '\\')) index++;
            if (index < length && text[index] == '\033') index++;
        }
    }
}

static void print_response_json(const ReqResponse *response, const char *history_error, int code)
{
    JsonBuilder *builder = json_builder_new();
    JsonGenerator *generator = json_generator_new();
    JsonNode *root;
    gsize length;
    const char *data = g_bytes_get_data(response->body, &length);
    if (length == 0) data = "";
    gboolean utf8 = g_utf8_validate(data, length, NULL) && memchr(data, '\0', length) == NULL;
    char *body = utf8 ? g_strndup(data, length) : g_base64_encode((const guchar *)data, length);
    char *text;
    json_builder_begin_object(builder);
    json_builder_set_member_name(builder, "version"); json_builder_add_int_value(builder, 1);
    if (code != 0) {
        json_builder_set_member_name(builder, "error");
        json_builder_add_string_value(builder, response->truncated ? "Response truncated" : "HTTP error");
        json_builder_set_member_name(builder, "code"); json_builder_add_int_value(builder, code);
    }
    json_builder_set_member_name(builder, "status"); json_builder_add_int_value(builder, response->status);
    json_builder_set_member_name(builder, "truncated"); json_builder_add_boolean_value(builder, response->truncated);
    json_builder_set_member_name(builder, "bytes"); json_builder_add_int_value(builder, length);
    json_builder_set_member_name(builder, "body_encoding"); json_builder_add_string_value(builder, utf8 ? "utf-8" : "base64");
    json_builder_set_member_name(builder, "body"); json_builder_add_string_value(builder, body);
    if (history_error != NULL) {
        char *valid = g_utf8_make_valid(history_error, -1);
        json_builder_set_member_name(builder, "history_error"); json_builder_add_string_value(builder, valid);
        g_free(valid);
    }
    json_builder_end_object(builder);
    root = json_builder_get_root(builder);
    json_generator_set_root(generator, root);
    text = json_generator_to_data(generator, NULL);
    puts(text);
    g_free(body); g_free(text); json_node_free(root); g_object_unref(generator); g_object_unref(builder);
}

static int send_request(const ReqDocument *document, ReqRequest *request,
                        GHashTable *responses, GHashTable *dotenv, const Theme *theme,
                        const char *origin, const char *source, gboolean direct, gboolean metadata_json, gboolean json)
{
    GError *error = NULL;
    char *url = req_resolve(document, request->url, responses, dotenv, &error);
    CliResult state = {0};
    int status = 1;
    if (url == NULL) goto done;
    state.loop = g_main_loop_new(NULL, FALSE);
    req_request_send_async(document, request, responses, dotenv, NULL, on_response, &state);
    g_main_loop_run(state.loop);
    if (state.error != NULL) {
        error = state.error;
        goto done;
    }
    {
        gsize length;
        char *history_warning = NULL;
        const char *data = g_bytes_get_data(state.response->body, &length);
        if (theme != NULL && theme->req_history) {
            GError *history_error = NULL;
            if (!req_history_record(request, origin, source, direct, state.response->status, state.response->elapsed_us, length, &history_error)) {
                if (json) history_warning = g_strdup(history_error->message);
                else fprintf(stderr, "req: no se pudo guardar el historial: %s\n", history_error->message);
                g_clear_error(&history_error);
            }
        }
        status = state.response->truncated ? 3 : state.response->status >= 400 ? 1 : 0;
        if (json) {
            print_response_json(state.response, history_warning, status);
            g_free(history_warning);
            goto done;
        }
        gboolean terminal = isatty(STDOUT_FILENO);
        gboolean color = terminal && g_getenv("NO_COLOR") == NULL;
        gboolean metadata_color = color && isatty(STDERR_FILENO);
        FILE *metadata = stderr;
        GUri *uri = g_uri_parse(url, G_URI_FLAGS_NONE, NULL);
        char *safe_url = uri != NULL ? g_uri_to_string_partial(uri, G_URI_HIDE_USERINFO | G_URI_HIDE_QUERY | G_URI_HIDE_FRAGMENT) : g_strdup("(URL)");
        ReqColor status_color = state.response->status < 300 ? REQ_STATUS_2XX : state.response->status < 400 ? REQ_STATUS_3XX :
                    state.response->status < 500 ? REQ_STATUS_4XX : REQ_STATUS_5XX;
        char *status_text = g_strdup_printf("%u %s", state.response->status,
                            state.response->reason != NULL ? state.response->reason : "");
        if (metadata_json) {
            JsonBuilder *builder = json_builder_new();
            JsonGenerator *generator = json_generator_new();
            JsonNode *root;
            char *text;
            json_builder_begin_object(builder);
            json_builder_set_member_name(builder, "version"); json_builder_add_int_value(builder, 1);
            json_builder_set_member_name(builder, "status"); json_builder_add_int_value(builder, state.response->status);
            json_builder_set_member_name(builder, "truncated"); json_builder_add_boolean_value(builder, state.response->truncated);
            json_builder_set_member_name(builder, "bytes"); json_builder_add_int_value(builder, length);
            json_builder_end_object(builder);
            root = json_builder_get_root(builder);
            json_generator_set_root(generator, root);
            text = json_generator_to_data(generator, NULL);
            fprintf(metadata, "%s\n", text);
            g_free(text); json_node_free(root); g_object_unref(generator); g_object_unref(builder);
        } else {
            if (metadata_color) print_colored(metadata, request->method, strlen(request->method), theme, REQ_METHOD);
            else fputs(request->method, metadata);
            fputc(' ', metadata);
            if (metadata_color) print_colored(metadata, safe_url, strlen(safe_url), theme, REQ_URL);
            else fputs(safe_url, metadata);
            fputs("  ", metadata);
            if (metadata_color) print_colored(metadata, status_text, strlen(status_text), theme, status_color);
            else fputs(status_text, metadata);
            fprintf(metadata, "  %.1f ms\n", state.response->elapsed_us / 1000.0);
        }
        g_free(status_text);
        if (uri != NULL) g_uri_unref(uri);
        g_free(safe_url);
        fflush(metadata);
        if (length > 0) {
            if (g_utf8_validate(data, length, NULL) && memchr(data, '\0', length) == NULL) {
                JsonParser *parser = terminal && !state.response->truncated ? json_parser_new() : NULL;
                gboolean formatted_json = FALSE;
                if (parser != NULL && json_parser_load_from_data(parser, data, length, NULL)) {
                    JsonGenerator *generator = json_generator_new();
                    char *formatted;
                    json_generator_set_root(generator, json_parser_get_root(parser));
                    json_generator_set_pretty(generator, TRUE);
                    json_generator_set_indent(generator, 2);
                    formatted = json_generator_to_data(generator, NULL);
                    if (color) print_json(formatted, strlen(formatted), theme);
                    else print_uncolored_body(formatted, strlen(formatted));
                    formatted_json = TRUE;
                    g_free(formatted);
                    g_object_unref(generator);
                } else if (!color) print_uncolored_body(data, length);
                else fwrite(data, 1, length, stdout);
                if (parser != NULL) g_object_unref(parser);
                if (terminal && (formatted_json || data[length - 1] != '\n')) putchar('\n');
                fflush(stdout);
            } else if (!metadata_json) fprintf(metadata, "(binario, %zu bytes)\n", length);
        }
        if (state.response->truncated && !metadata_json) fputs("(respuesta truncada a 2 MB)\n", metadata);
        req_response_remember(responses, request->name, state.response);
        if (request->name != NULL && length > 0 && !state.response->truncated) {
            JsonParser *parser = json_parser_new();
            if (json_parser_load_from_data(parser, data, length, NULL))
                g_hash_table_replace(responses, g_strdup(request->name), json_node_copy(json_parser_get_root(parser)));
            g_object_unref(parser);
        }
    }
done:
    if (error != NULL) {
        if (json) structured_json_error(error->message, status);
        else fprintf(stderr, "req: %s\n", error->message);
        g_clear_error(&error);
    }
    req_response_free(state.response);
    if (state.loop != NULL) g_main_loop_unref(state.loop);
    g_free(url);
    return status;
}

static int run_document(const char *path, const char *mode, const char *name, const Theme *theme)
{
    GError *error = NULL;
    char *contents = NULL, *directory = NULL, *origin = NULL;
    gsize length = 0;
    ReqDocument *document = NULL;
    GHashTable *responses = NULL, *dotenv = NULL;
    int result = 1;
    if (!g_file_get_contents(path, &contents, &length, &error)) goto done;
    if (length > 10 * 1024 * 1024 || !g_utf8_validate(contents, length, NULL) || memchr(contents, '\0', length) != NULL) {
        g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Archivo REST inválido o mayor de 10 MB");
        goto done;
    }
    document = req_document_parse(contents, &error);
    if (document == NULL) goto done;
    if (strcmp(mode, "--list") == 0) {
        for (guint index = 0; index < document->requests->len; index++) {
            ReqRequest *request = g_ptr_array_index(document->requests, index);
            printf("%u  %s  %s  %s\n", request->line, request->name != NULL ? request->name : "(sin nombre)",
                   request->method, request->url);
        }
        result = 0;
        goto done;
    }
    directory = g_path_get_dirname(path);
    document->directory = g_canonicalize_filename(directory, NULL);
    origin = g_canonicalize_filename(path, NULL);
    dotenv = req_dotenv_load(directory, &error);
    if (dotenv == NULL) goto done;
    responses = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)json_node_free);
    result = strcmp(mode, "--all") == 0 ? 0 : 1;
    for (guint index = 0; index < document->requests->len; index++) {
        ReqRequest *request = g_ptr_array_index(document->requests, index);
        if (name != NULL && g_strcmp0(name, request->name) != 0) continue;
        result = send_request(document, request, responses, dotenv, theme, origin, "file", FALSE, FALSE, FALSE);
        if (result != 0 || name != NULL) break;
    }
done:
    if (error != NULL) {
        fprintf(stderr, "req: %s\n", error->message);
        g_clear_error(&error);
    }
    if (responses != NULL) g_hash_table_unref(responses);
    if (dotenv != NULL) g_hash_table_unref(dotenv);
    req_document_free(document);
    g_free(contents);
    g_free(directory);
    g_free(origin);
    return result;
}

static gboolean confirm_history(const char *question)
{
    char answer[32];
    fprintf(stderr, "%s [s/N] ", question);
    return fgets(answer, sizeof(answer), stdin) != NULL &&
           (g_ascii_strcasecmp(g_strstrip(answer), "s") == 0 || g_ascii_strcasecmp(answer, "si") == 0);
}

static char *history_time(gint64 timestamp)
{
    GDateTime *date = g_date_time_new_from_unix_local(timestamp / G_USEC_PER_SEC);
    char *result = date != NULL ? g_date_time_format(date, "%Y-%m-%d %H:%M:%S") : g_strdup("-");
    if (date != NULL) g_date_time_unref(date);
    return result;
}

static int run_history(int argc, char **argv, const Theme *theme)
{
    GError *error = NULL;
    GPtrArray *entries;
    ReqHistoryEntry *selected = NULL;
    int result = 0;
    guint limit = 20;
    const char *id = NULL;
    gboolean send = FALSE;
    if (argc == 3 && strcmp(argv[2], "--clear") == 0) {
        if (!confirm_history("¿Borrar todo el historial REST?")) return 1;
        if (!req_history_clear(&error)) goto failed;
        return 0;
    }
    if (argc == 4 && (strcmp(argv[2], "-n") == 0 || strcmp(argv[2], "--count") == 0)) {
        char *end;
        guint64 parsed = g_ascii_strtoull(argv[3], &end, 10);
        if (*argv[3] == '\0' || *end != '\0' || parsed == 0 || parsed > 200) return 2;
        limit = (guint)parsed;
    } else if (argc == 3 || (argc == 4 && (strcmp(argv[3], "-s") == 0 || strcmp(argv[3], "--send") == 0))) {
        id = argv[2];
        send = argc == 4;
        if (strlen(id) < 8) return 2;
    } else if (argc != 2) return 2;
    entries = req_history_load(&error);
    if (entries == NULL) goto failed;
    if (id == NULL) {
        for (guint index = 0; index < entries->len && index < limit; index++) {
            ReqHistoryEntry *entry = g_ptr_array_index(entries, index);
            char *time = history_time(entry->last);
            printf("%.12s  %s  %s  %s  %u  ×%u\n", entry->id, time, entry->method, entry->url, entry->status, entry->count);
            g_free(time);
        }
    } else {
        for (guint index = 0; index < entries->len; index++) {
            ReqHistoryEntry *entry = g_ptr_array_index(entries, index);
            if (!g_str_has_prefix(entry->id, id)) continue;
            if (selected != NULL) {
                fprintf(stderr, "req: ID ambiguo\n");
                result = 1;
                goto done;
            }
            selected = entry;
        }
        if (selected == NULL) {
            fprintf(stderr, "req: no se encontró el ID\n");
            result = 1;
        } else if (send) {
            if (selected->masked) {
                fprintf(stderr, "req: no se puede reenviar una petición con valores ocultos\n");
                result = 1;
            } else if (!confirm_history("¿Reenviar esta petición?")) result = 1;
            else {
                ReqRequest request = {0};
                ReqDocument *document = NULL;
                GHashTable *responses = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)json_node_free);
                GHashTable *dotenv = NULL;
                request.method = selected->method;
                request.url = selected->url;
                request.headers = selected->headers;
                request.body = selected->body;
                if (selected->origin != NULL && strcmp(selected->origin, "cli") != 0) {
                    gboolean is_file = g_file_test(selected->origin, G_FILE_TEST_IS_REGULAR);
                    char *directory = is_file ? g_path_get_dirname(selected->origin) : g_strdup(selected->origin);
                    if (is_file) {
                        char *contents = NULL;
                        gsize length = 0;
                        if (g_file_get_contents(selected->origin, &contents, &length, &error)) {
                            if (length > 10 * 1024 * 1024 || !g_utf8_validate(contents, length, NULL) || memchr(contents, '\0', length) != NULL)
                                g_set_error_literal(&error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Archivo REST inválido o mayor de 10 MB");
                            else document = req_document_parse(contents, &error);
                        }
                        g_free(contents);
                    }
                    if (document != NULL) document->directory = g_canonicalize_filename(directory, NULL);
                    if (error == NULL) dotenv = req_dotenv_load(directory, &error);
                    g_free(directory);
                }
                if (document == NULL && error == NULL) document = req_document_parse("", &error);
                if (error == NULL) result = send_request(document, &request, responses, dotenv, theme, selected->origin, selected->source,
                                                         g_strcmp0(selected->origin, "cli") == 0, FALSE, FALSE);
                else result = 1;
                if (dotenv != NULL) g_hash_table_unref(dotenv);
                g_hash_table_unref(responses);
                req_document_free(document);
            }
        } else {
            char *time = history_time(selected->last);
            printf("%s %s\n", selected->method, selected->url);
            for (guint index = 0; index < selected->headers->len; index++)
                printf("%s\n", (char *)g_ptr_array_index(selected->headers, index));
            if (selected->body != NULL) printf("\n%s\n", selected->body);
                     printf("\nÚltimo envío: %s · origen: %s (%s) · estado: %u · %.1f ms · %zu bytes · ×%u%s\n",
                         time, selected->source != NULL ? selected->source : "cli", selected->origin != NULL ? selected->origin : "cli", selected->status,
                   selected->elapsed_us / 1000.0, selected->size, selected->count,
                   selected->masked ? " · valores ocultos" : "");
                     g_free(time);
        }
    }
done:
    g_ptr_array_unref(entries);
    if (error == NULL) return result;
failed:
    fprintf(stderr, "req: historial: %s\n", error != NULL ? error->message : "error");
    g_clear_error(&error);
    return 1;
}

static int req_run_options(int argc, char **argv, const Theme *theme, gboolean json)
{
    int offset = 1;
    gboolean metadata_json = FALSE;
    while (offset < argc && strcmp(argv[offset], "--metadata-json") == 0) {
        if (metadata_json) goto usage;
        metadata_json = TRUE;
        offset++;
    }
    if (offset < argc && strcmp(argv[offset], "-s") == 0) {
        fprintf(stderr, "req: opción directa retirada '-s'; usa 'req MÉTODO URL'\n");
        if (json) structured_json_error("Direct -s was removed; use req METHOD URL", 2);
        return 2;
    }
    if (json && (metadata_json || offset >= argc || argv[offset][0] == '-')) goto usage;
    if (argc >= 2 && (strcmp(argv[1], "-l") == 0 || strcmp(argv[1], "--list") == 0 || strcmp(argv[1], "--history") == 0))
        return run_history(argc, argv, theme);
    if (argc >= 2 && (strcmp(argv[1], "-e") == 0 || strcmp(argv[1], "--edit") == 0)) {
        if (argc == 2 || argc == 3) return edit_request(argc == 3 ? argv[2] : NULL);
        goto usage;
    }
    if (argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
        puts("Uso: req MÉTODO URL [-H CABECERA] [-d CUERPO] | req -r ARCHIVO [--list | --all | --request NOMBRE] | req -e [ARCHIVO] | req -l [-n N | ID [-s] | --clear]");
        puts("  -H, --header CABECERA; -d, --data CUERPO; -r, --file ARCHIVO; -e, --edit [ARCHIVO]");
        puts("  -l, --list, --history; -n, --count N; ID -s, --send; --clear; --json; --metadata-json");
        return 0;
    }
    if (argc >= 3 && (strcmp(argv[1], "-r") == 0 || strcmp(argv[1], "--file") == 0)) {
        if (argc == 3) return run_document(argv[2], "--list", NULL, theme);
        if (argc == 4 && (strcmp(argv[3], "-l") == 0 || strcmp(argv[3], "--list") == 0 || strcmp(argv[3], "--all") == 0))
            return run_document(argv[2], strcmp(argv[3], "-l") == 0 ? "--list" : argv[3], NULL, theme);
        if (argc == 5 && strcmp(argv[3], "--request") == 0) return run_document(argv[2], argv[3], argv[4], theme);
        goto usage;
    }
    if (argc >= offset + 2) {
        ReqDocument *document = req_document_parse("", NULL);
        ReqRequest request = {0};
        GHashTable *responses = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)json_node_free);
        int result = 2;
        request.method = argv[offset];
        request.url = argv[offset + 1];
        request.headers = g_ptr_array_new_with_free_func(g_free);
        for (int index = offset + 2; index < argc; index++) {
            if ((strcmp(argv[index], "-H") == 0 || strcmp(argv[index], "--header") == 0) && index + 1 < argc)
                g_ptr_array_add(request.headers, g_strdup(argv[++index]));
            else if ((strcmp(argv[index], "-d") == 0 || strcmp(argv[index], "--data") == 0) && index + 1 < argc && request.body == NULL)
                request.body = argv[++index];
            else if (strcmp(argv[index], "-s") == 0) {
                fprintf(stderr, "req: opción directa retirada '-s'; usa 'req MÉTODO URL'\n");
                goto direct_done;
            }
            else goto direct_done;
        }
        result = send_request(document, &request, responses, NULL, theme, "cli", "cli", TRUE, metadata_json, json);
direct_done:
        if (json && result == 2) structured_json_error("Invalid req arguments", 2);
        g_ptr_array_unref(request.headers);
        g_hash_table_unref(responses);
        req_document_free(document);
        return result;
    }
usage:
    if (json) structured_json_error("Invalid req arguments", 2);
    else fprintf(stderr, "Uso: req MÉTODO URL [-H CABECERA] [-d CUERPO] | req -r ARCHIVO [--list | --all | --request NOMBRE] | req -e [ARCHIVO] | req -l [-n N | ID [-s] | --clear]\n");
    return 2;
}

int req_run(int argc, char **argv, const Theme *theme)
{
    char **filtered = g_new0(char *, argc + 1);
    gboolean json = FALSE, value = FALSE, duplicate = FALSE;
    int count = 0, result;
    filtered[count++] = argv[0];
    for (int index = 1; index < argc; index++) {
        if (!value && strcmp(argv[index], "--json") == 0) {
            if (json) duplicate = TRUE;
            json = TRUE;
        } else {
            filtered[count++] = argv[index];
            if (value) value = FALSE;
            else value = strcmp(argv[index], "-H") == 0 || strcmp(argv[index], "--header") == 0 ||
                         strcmp(argv[index], "-d") == 0 || strcmp(argv[index], "--data") == 0;
        }
    }
    result = duplicate ? structured_json_error("Duplicate --json option", 2) : req_run_options(count, filtered, theme, json);
    g_free(filtered);
    return result;
}