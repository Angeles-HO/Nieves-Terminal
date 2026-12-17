#include "../modules/req/core/http.h"
#include "../modules/req/core/rest.h"
#include "../modules/req/core/history.h"
#include "cmd.h"

#include <glib/gstdio.h>
#include <fcntl.h>
#include <pty.h>
#include <sys/stat.h>
#include <termios.h>
#include <unistd.h>

typedef struct {
    GMainLoop *loop;
    ReqResponse *response;
    GError *error;
} TestResult;

static void respond(SoupServer *server, SoupServerMessage *message, const char *path,
                    GHashTable *query, gpointer user_data)
{
    (void)server;
    (void)query;
    (void)user_data;
    soup_server_message_set_status(message, SOUP_STATUS_OK, NULL);
    if (g_strcmp0(path, "/missing") == 0) {
        soup_server_message_set_status(message, SOUP_STATUS_NOT_FOUND, NULL);
        soup_server_message_set_response(message, "text/plain", SOUP_MEMORY_STATIC, "missing", 7);
    } else if (g_strcmp0(path, "/binary") == 0) {
        static const char bytes[] = {'A', '\0', '\033', (char)0xff};
        soup_server_message_set_response(message, "application/octet-stream", SOUP_MEMORY_STATIC, bytes, sizeof(bytes));
    } else if (g_strcmp0(path, "/empty") == 0) {
        soup_server_message_set_response(message, "text/plain", SOUP_MEMORY_STATIC, "", 0);
    } else if (g_strcmp0(path, "/json-newline") == 0) {
        soup_server_message_set_response(message, "application/json", SOUP_MEMORY_STATIC, "{\"ok\":true}\n", 12);
    } else if (g_strcmp0(path, "/large") == 0) {
        char *data = g_malloc0(REQ_RESPONSE_LIMIT + 10);
        memset(data, 'x', REQ_RESPONSE_LIMIT + 9);
        soup_server_message_set_response(message, "text/plain", SOUP_MEMORY_TAKE, data, REQ_RESPONSE_LIMIT + 9);
    } else if (g_strcmp0(path, "/login") == 0) {
        SoupMessageBody *request_body = soup_server_message_get_request_body(message);
        const char *expected = "grant_type=password&password=example";
        g_assert_cmpmem(request_body->data, request_body->length, expected, strlen(expected));
        soup_server_message_set_response(message, "application/json", SOUP_MEMORY_STATIC,
                                         "{\"access_token\":\"secret\"}", 25);
    } else if (g_strcmp0(path, "/csrf") == 0) {
        SoupMessageHeaders *headers = soup_server_message_get_response_headers(message);
        soup_message_headers_append(headers, "Set-Cookie", "OTHER=other; Path=/");
        soup_message_headers_append(headers, "Set-Cookie", "XSRF-TOKEN=csrf-value; Path=/; SameSite=Lax");
    } else if (g_strcmp0(path, "/upload") == 0) {
        SoupMessageHeaders *headers = soup_server_message_get_request_headers(message);
        SoupMessageBody *request_body = soup_server_message_get_request_body(message);
        const char expected[] = "--boundary\r\nContent-Disposition: form-data; name=\"files\"; filename=\"archivo.pdf\"\r\n"
                                "Content-Type: application/pdf\r\n\r\nP\0\xff" "F\r\n--boundary--\r\n";
        g_assert_cmpstr(soup_message_headers_get_one(headers, "X-XSRF-TOKEN"), ==, "csrf-value");
        g_assert_cmpstr(soup_message_headers_get_one(headers, "Cookie"), ==, "XSRF-TOKEN=csrf-value");
        g_assert_cmpstr(soup_message_headers_get_one(headers, "Authorization"), ==, "Bearer secret");
        g_assert_cmpmem(request_body->data, request_body->length, expected, sizeof(expected) - 1);
    } else if (g_strcmp0(path, "/escape") == 0) {
        const char *content = "plain \033[31mred\033[0m";
        soup_server_message_set_response(message, "text/plain", SOUP_MEMORY_STATIC, content, strlen(content));
    } else {
        if (g_strcmp0(path, "/secure") == 0)
            g_assert_cmpstr(soup_message_headers_get_one(soup_server_message_get_request_headers(message), "Authorization"), ==, "Bearer secret");
        soup_server_message_set_response(message, "application/json", SOUP_MEMORY_STATIC, "{\"ok\":true}", 11);
    }
}

static void finished(GObject *source, GAsyncResult *result, gpointer user_data)
{
    TestResult *test = user_data;
    (void)source;
    test->response = req_http_send_finish(result, &test->error);
    g_main_loop_quit(test->loop);
}

static void test_http(void)
{
    SoupServer *server = soup_server_new(NULL, NULL);
    GError *error = NULL;
    GSList *uris;
    char *url;
    gsize length;
    const char *body;
    TestResult test = {0};
    soup_server_add_handler(server, NULL, respond, NULL, NULL);
    g_assert_true(soup_server_listen_local(server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, &error));
    g_assert_no_error(error);
    uris = soup_server_get_uris(server);
    url = g_uri_to_string(uris->data);
    test.loop = g_main_loop_new(NULL, FALSE);
    req_http_send_async("GET", url, NULL, NULL, NULL, finished, &test);
    g_main_loop_run(test.loop);
    g_assert_no_error(test.error);
    g_assert_nonnull(test.response);
    g_assert_cmpuint(test.response->status, ==, 200);
    body = g_bytes_get_data(test.response->body, &length);
    g_assert_cmpmem(body, length, "{\"ok\":true}", 11);
    g_assert_false(test.response->truncated);
    req_response_free(test.response);
    test.response = NULL;
    {
        char *large = g_strconcat(url, "large", NULL);
        req_http_send_async("GET", large, NULL, NULL, NULL, finished, &test);
        g_main_loop_run(test.loop);
        g_assert_no_error(test.error);
        g_assert_nonnull(test.response);
        g_assert_true(test.response->truncated);
        g_assert_cmpuint(g_bytes_get_size(test.response->body), ==, REQ_RESPONSE_LIMIT);
        req_response_free(test.response);
        test.response = NULL;
        g_free(large);
    }
    {
        GCancellable *cancellable = g_cancellable_new();
        g_cancellable_cancel(cancellable);
        req_http_send_async("GET", url, NULL, NULL, cancellable, finished, &test);
        g_main_loop_run(test.loop);
        g_assert_null(test.response);
        g_assert_error(test.error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
        g_clear_error(&test.error);
        g_object_unref(cancellable);
    }
    g_main_loop_unref(test.loop);
    g_free(url);
    g_slist_free_full(uris, (GDestroyNotify)g_uri_unref);
    soup_server_disconnect(server);
    g_object_unref(server);
}

static void test_rest(void)
{
    const char *text = "@base = http://localhost:8080\n@login = another-value\n### login\n# @name login\n"
        "POST {{base}}/login\nContent-Type: application/json\n\n{\n  \"name\": \"user\"\n}\n"
        "### perfil\n@token = {{login.response.body.access_token}}\n# @name perfil\n"
        "GET {{base}}/me\nAuthorization: Bearer {{token}}\n";
    GError *error = NULL;
    ReqDocument *document = req_document_parse(text, &error);
    ReqRequest *login, *perfil;
    GHashTable *responses = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)json_node_free);
    JsonParser *parser = json_parser_new();
    char *value;
    g_assert_no_error(error);
    g_assert_nonnull(document);
    g_assert_cmpuint(document->requests->len, ==, 2);
    login = g_ptr_array_index(document->requests, 0);
    perfil = g_ptr_array_index(document->requests, 1);
    g_assert_cmpstr(login->name, ==, "login");
    g_assert_cmpstr(login->body, ==, "{\n  \"name\": \"user\"\n}");
    g_assert_cmpstr(perfil->name, ==, "perfil");
    value = req_resolve(document, perfil->url, responses, NULL, &error);
    g_assert_no_error(error);
    g_assert_cmpstr(value, ==, "http://localhost:8080/me");
    g_free(value);
    value = req_resolve(document, g_ptr_array_index(perfil->headers, 0), responses, NULL, &error);
    g_assert_null(value);
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
    g_clear_error(&error);
    g_assert_true(json_parser_load_from_data(parser, "{\"access_token\":\"{{base}}\"}", -1, &error));
    g_assert_no_error(error);
    g_hash_table_insert(responses, g_strdup("login"), json_node_copy(json_parser_get_root(parser)));
    value = req_resolve(document, g_ptr_array_index(perfil->headers, 0), responses, NULL, &error);
    g_assert_no_error(error);
    g_assert_cmpstr(value, ==, "Authorization: Bearer {{base}}");
    g_free(value);
    g_object_unref(parser);
    g_hash_table_unref(responses);
    req_document_free(document);
}

static void test_rest_blank_body_lines(void)
{
    GError *error = NULL;
    ReqDocument *document = req_document_parse("POST http://localhost/\nContent-Type: text/plain\n\n\n\nhello\n", &error);
    ReqRequest *request;
    g_assert_no_error(error);
    g_assert_nonnull(document);
    g_assert_cmpuint(document->requests->len, ==, 1);
    request = g_ptr_array_index(document->requests, 0);
    g_assert_cmpstr(request->body, ==, "\n\nhello\n");
    req_document_free(document);
}

static void test_multipart_binary(void)
{
    GError *error = NULL;
    char *directory = g_dir_make_tmp("nieves-multipart-XXXXXX", &error);
    char *path = g_build_filename(directory, "archivo.pdf", NULL);
    const char contents[] = {'P', '\0', (char)0xff, 'F'};
    const char expected[] = "--limite\r\nContent-Type: application/pdf\r\n\r\nP\0\xff" "F\r\n--limite--";
    GBytes *body;
    gsize length;
    const void *data;
    g_assert_no_error(error);
    g_assert_true(g_file_set_contents(path, contents, sizeof(contents), &error));
    g_assert_no_error(error);
    body = req_multipart_body("--limite\nContent-Type: application/pdf\n\n< archivo.pdf\n--limite--", directory, &error);
    g_assert_no_error(error);
    g_assert_nonnull(body);
    data = g_bytes_get_data(body, &length);
    g_assert_cmpmem(data, length, expected, sizeof(expected) - 1);
    g_bytes_unref(body);
    body = req_multipart_body("< inexistente.pdf", directory, &error);
    g_assert_null(body);
    g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_NOENT);
    g_clear_error(&error);
    g_remove(path);
    g_rmdir(directory);
    g_free(path);
    g_free(directory);
}

static void test_unresolved_request(void)
{
    GError *error = NULL;
    ReqDocument *document = req_document_parse("# @name login\nPOST http://127.0.0.1:1/login\n\n{}\n"
                                              "###\nGET http://127.0.0.1:1/secure\n"
                                              "Authorization: Bearer {{login.response.body.token}}\n", &error);
    TestResult test = {0};
    g_assert_no_error(error);
    g_assert_nonnull(document);
    test.loop = g_main_loop_new(NULL, FALSE);
    req_request_send_async(document, g_ptr_array_index(document->requests, 1), NULL, NULL, NULL, finished, &test);
    g_main_loop_run(test.loop);
    g_assert_null(test.response);
    g_assert_error(test.error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND);
    g_clear_error(&test.error);
    g_main_loop_unref(test.loop);
    req_document_free(document);
}

static void test_http_tokens(void)
{
    g_assert_true(req_http_valid_token("X-Custom_Header"));
    g_assert_true(req_http_valid_token("GET"));
    g_assert_false(req_http_valid_token(""));
    g_assert_false(req_http_valid_token("Bad Header"));
    g_assert_false(req_http_valid_token("GET\r\nInjected"));
    g_assert_false(req_http_valid_token("Header:Value"));
}

static void test_history(void)
{
    GError *error = NULL;
    char *directory = g_dir_make_tmp("nieves-history-XXXXXX", &error);
    char *path = g_build_filename(directory, "nieves-terminal", "req-history", NULL);
    char *lock = g_build_filename(directory, "nieves-terminal", "req-history.lock", NULL);
    char *parent = g_path_get_dirname(path), *contents = NULL;
    const char *previous = g_getenv("XDG_STATE_HOME");
    char *saved = g_strdup(previous);
    struct stat status;
    mode_t old_umask;
    ReqRequest request = {0};
    GPtrArray *entries;
    g_assert_no_error(error);
    g_setenv("XDG_STATE_HOME", directory, TRUE);
    old_umask = umask(0);
    request.method = "GET";
    request.url = "http://localhost/?token=querysecret&ok=1";
    request.headers = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(request.headers, g_strdup("Authorization: Bearer abc"));
    for (guint index = 0; index < 5; index++)
        g_assert_true(req_history_record(&request, "cli", "cli", TRUE, 200, 1000, 10, &error));
    g_assert_no_error(error);
    g_assert_cmpint(g_stat(path, &status), ==, 0);
    g_assert_cmpint(status.st_mode & 0777, ==, 0600);
    g_assert_true(g_file_get_contents(path, &contents, NULL, &error));
    g_assert_no_error(error);
    g_assert_null(strstr(contents, "Bearer abc"));
    g_assert_null(strstr(contents, "querysecret"));
    g_free(contents);
    entries = req_history_load(&error);
    g_assert_no_error(error);
    g_assert_cmpuint(entries->len, ==, 1);
    ReqHistoryEntry *entry = g_ptr_array_index(entries, 0);
    g_assert_cmpuint(entry->count, ==, 5);
    g_assert_true(entry->masked);
    {
        char *arguments[] = {"req", "-l", entry->id, "-s", NULL};
        char *count[] = {"req", "--list", "--count", "1", NULL};
        char *invalid_count[] = {"req", "--list", "--count", "0", NULL};
        g_assert_cmpint(req_run(4, arguments, NULL), ==, 1);
        g_assert_cmpint(req_run(4, count, NULL), ==, 0);
        g_assert_cmpint(req_run(4, invalid_count, NULL), ==, 2);
    }
    g_ptr_array_unref(entries);
    g_assert_cmpint(g_chmod(path, 0644), ==, 0);
    g_assert_true(req_history_record(&request, "cli", "cli", TRUE, 200, 1000, 10, &error));
    g_assert_cmpint(g_stat(path, &status), ==, 0);
    g_assert_cmpint(status.st_mode & 0777, ==, 0600);
    g_ptr_array_add(request.headers, g_strdup("X-Other: changed"));
    g_assert_true(req_history_record(&request, "cli", "cli", TRUE, 200, 1000, 10, &error));
    request.url = "http://localhost/{{\u0024dotenv PASSWORD}}";
    g_assert_true(req_history_record(&request, "file", "file", FALSE, 200, 1000, 10, &error));
    entries = req_history_load(&error);
    g_assert_no_error(error);
    g_assert_cmpuint(entries->len, ==, 3);
    g_ptr_array_unref(entries);
    g_assert_true(g_file_get_contents(path, &contents, NULL, &error));
    g_assert_nonnull(strstr(contents, "{{$dotenv PASSWORD}}"));
    g_free(contents);
    g_assert_true(req_history_clear(&error));
    g_assert_no_error(error);
    entries = req_history_load(&error);
    g_assert_no_error(error);
    g_assert_cmpuint(entries->len, ==, 0);
    g_ptr_array_unref(entries);
    for (guint index = 0; index < 201; index++) {
        char *url = g_strdup_printf("http://localhost/%u", index);
        request.url = url;
        g_assert_true(req_history_record(&request, "cli", "cli", TRUE, 200, 1000, 10, &error));
        g_free(url);
    }
    entries = req_history_load(&error);
    g_assert_no_error(error);
    g_assert_cmpuint(entries->len, ==, 200);
    g_ptr_array_unref(entries);
    umask(old_umask);
    if (saved != NULL) g_setenv("XDG_STATE_HOME", saved, TRUE);
    else g_unsetenv("XDG_STATE_HOME");
    g_ptr_array_unref(request.headers);
    g_remove(path);
    g_remove(lock);
    g_rmdir(parent);
    g_rmdir(directory);
    g_free(saved);
    g_free(parent);
    g_free(lock);
    g_free(path);
    g_free(directory);
}

typedef struct {
    GMainLoop *loop;
    char *output;
    char *errors;
    GError *error;
} ShellResult;

static void shell_finished(GObject *source, GAsyncResult *result, gpointer data)
{
    ShellResult *state = data;
    g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), result, &state->output, &state->errors, &state->error);
    g_main_loop_quit(state->loop);
}

static void test_cli_pipe(void)
{
    GError *error = NULL;
    SoupServer *server = soup_server_new(NULL, NULL);
    GSubprocessLauncher *launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDIN_PIPE |
        G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE);
    GSList *uris;
    char *directory = g_dir_make_tmp("nieves-pipe-XXXXXX", &error);
    char *url, *path, *lock, *parent, *jq = g_find_program_in_path("jq");
    JsonParser *parser = json_parser_new();
    g_assert_no_error(error);
    soup_server_add_handler(server, NULL, respond, NULL, NULL);
    g_assert_true(soup_server_listen_local(server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, &error));
    g_assert_no_error(error);
    uris = soup_server_get_uris(server);
    url = g_uri_to_string(uris->data);
    g_subprocess_launcher_setenv(launcher, "XDG_STATE_HOME", directory, TRUE);
    for (guint variant = 0; variant < 3; variant++) {
        ShellResult state = {0};
        GSubprocess *process;
        char *command = variant == 0 ? g_strdup_printf("req GET %s | %s\nexit\n", url, jq != NULL ? "jq -c ." : "cat") :
                variant == 1 ? g_strdup_printf("req GET %sescape | cat\nexit\n", url) :
                           g_strdup_printf("req GET %s --header 'Authorization: Bearer abc' | cat\nexit\n", url);
        process = g_subprocess_launcher_spawn(launcher, &error, g_getenv("NIEVES_TEST_SHELL"), NULL);
        g_assert_no_error(error);
        state.loop = g_main_loop_new(NULL, FALSE);
        g_subprocess_communicate_utf8_async(process, command, NULL, shell_finished, &state);
        g_main_loop_run(state.loop);
        g_assert_no_error(state.error);
        g_assert_true(g_subprocess_get_successful(process));
        g_assert_null(strchr(state.output, '\033'));
        if (variant == 0) {
            g_assert_cmpstr(state.output, ==, jq != NULL ? "{\"ok\":true}\n" : "{\"ok\":true}");
            g_assert_true(json_parser_load_from_data(parser, state.output, -1, &error));
            g_assert_no_error(error);
        } else if (variant == 1) g_assert_cmpstr(state.output, ==, "plain red");
        else g_assert_cmpstr(state.output, ==, "{\"ok\":true}");
        g_assert_nonnull(strstr(state.errors, "200"));
        g_free(command);
        g_free(state.output);
        g_free(state.errors);
        g_main_loop_unref(state.loop);
        g_object_unref(process);
    }
    for (guint variant = 0; variant < 3; variant++) {
        const char *suffix = variant == 0 ? "" : variant == 1 ? "large" : "missing";
        char *target = g_strconcat(url, suffix, NULL);
        ShellResult state = {0};
        GSubprocess *process = g_subprocess_launcher_spawn(launcher, &error, g_getenv("NIEVES_TEST_SHELL"),
                                                            "--req", "--metadata-json", "GET", target, NULL);
        JsonObject *metadata;
        g_assert_no_error(error);
        state.loop = g_main_loop_new(NULL, FALSE);
        g_subprocess_communicate_utf8_async(process, NULL, NULL, shell_finished, &state);
        g_main_loop_run(state.loop);
        g_assert_no_error(state.error);
        g_assert_cmpint(g_subprocess_get_exit_status(process), ==, variant == 0 ? 0 : variant == 1 ? 3 : 1);
        g_assert_true(json_parser_load_from_data(parser, state.errors, -1, &error));
        g_assert_no_error(error);
        metadata = json_node_get_object(json_parser_get_root(parser));
        g_assert_cmpint(json_object_get_int_member(metadata, "status"), ==, variant == 2 ? 404 : 200);
        g_assert_cmpint(json_object_get_boolean_member(metadata, "truncated"), ==, variant == 1);
        g_assert_cmpuint(strlen(state.output), ==, variant == 0 ? 11 : variant == 1 ? REQ_RESPONSE_LIMIT : 7);
        g_free(target); g_free(state.output); g_free(state.errors);
        g_main_loop_unref(state.loop); g_object_unref(process);
    }
    for (guint variant = 0; variant < 7; variant++) {
        const char *suffixes[] = {"", "large", "missing", "binary", "escape", "empty", ""};
        char *target = g_strconcat(url, suffixes[variant], NULL);
        ShellResult state = {0};
        GSubprocess *process;
        if (variant == 6) process = g_subprocess_launcher_spawn(launcher, &error, g_getenv("NIEVES_TEST_SHELL"),
                                      "--req", "POST", target, "--data", "--json", "--json", NULL);
        else process = g_subprocess_launcher_spawn(launcher, &error, g_getenv("NIEVES_TEST_SHELL"),
                               "--req", "GET", target, "--json", NULL);
        JsonObject *object;
        g_assert_no_error(error);
        state.loop = g_main_loop_new(NULL, FALSE);
        g_subprocess_communicate_utf8_async(process, NULL, NULL, shell_finished, &state);
        g_main_loop_run(state.loop);
        g_assert_no_error(state.error);
        g_assert_cmpint(g_subprocess_get_exit_status(process), ==, variant == 1 ? 3 : variant == 2 ? 1 : 0);
        g_assert_cmpstr(state.errors, ==, "");
        g_assert_null(strchr(state.output, '\033'));
        g_assert_true(json_parser_load_from_data(parser, state.output, -1, &error));
        g_assert_no_error(error);
        object = json_node_get_object(json_parser_get_root(parser));
        g_assert_cmpint(json_object_get_int_member(object, "version"), ==, 1);
        g_assert_cmpint(json_object_get_int_member(object, "status"), ==, variant == 2 ? 404 : 200);
        g_assert_cmpint(json_object_get_boolean_member(object, "truncated"), ==, variant == 1);
        if (variant == 1 || variant == 2)
            g_assert_cmpint(json_object_get_int_member(object, "code"), ==, variant == 1 ? 3 : 1);
        if (variant == 3) {
            g_assert_cmpstr(json_object_get_string_member(object, "body_encoding"), ==, "base64");
            g_assert_cmpstr(json_object_get_string_member(object, "body"), ==, "QQAb/w==");
        } else {
            g_assert_cmpstr(json_object_get_string_member(object, "body_encoding"), ==, "utf-8");
            if (variant == 4) g_assert_cmpstr(json_object_get_string_member(object, "body"), ==, "plain \033[31mred\033[0m");
            if (variant == 5) g_assert_cmpstr(json_object_get_string_member(object, "body"), ==, "");
        }
        g_free(target); g_free(state.output); g_free(state.errors);
        g_main_loop_unref(state.loop); g_object_unref(process);
    }
    {
        const char *inputs[] = {"req --json\n", "req --json -r missing\n", "req --json --json GET x\n",
                    "req --json GET http://127.0.0.1:1\n", "todo --json -l\n"};
        for (guint index = 0; index < G_N_ELEMENTS(inputs); index++) {
            char *output = NULL, *errors = NULL;
            GSubprocess *process = g_subprocess_launcher_spawn(launcher, &error, g_getenv("NIEVES_TEST_SHELL"), NULL);
            JsonObject *object;
            g_assert_no_error(error);
            g_assert_true(g_subprocess_communicate_utf8(process, inputs[index], NULL, &output, &errors, &error));
            g_assert_no_error(error);
            g_assert_cmpint(g_subprocess_get_exit_status(process), ==, index == 3 ? 1 : 2);
            g_assert_cmpstr(errors, ==, "");
            g_assert_true(json_parser_load_from_data(parser, output, -1, &error));
            object = json_node_get_object(json_parser_get_root(parser));
            g_assert_cmpint(json_object_get_int_member(object, "version"), ==, 1);
            g_assert_cmpint(json_object_get_int_member(object, "code"), ==, index == 3 ? 1 : 2);
            g_assert_nonnull(json_object_get_string_member(object, "error"));
            g_free(output); g_free(errors); g_object_unref(process);
        }
    }
    {
        char *rest_path = g_build_filename(directory, "request.rest", NULL);
        char *document = g_strdup_printf("@base = %s\nGET {{base}}\n", url);
        ShellResult state = {0};
        GSubprocess *process;
        g_assert_true(g_file_set_contents(rest_path, document, -1, &error));
        g_assert_no_error(error);
        {
            char *short_output = NULL, *long_output = NULL;
            GSubprocess *short_list = g_subprocess_launcher_spawn(launcher, &error, g_getenv("NIEVES_TEST_SHELL"),
                                                                   "--req", "--file", rest_path, "-l", NULL);
            g_assert_no_error(error);
            g_assert_true(g_subprocess_communicate_utf8(short_list, NULL, NULL, &short_output, NULL, &error));
            g_assert_true(g_subprocess_get_successful(short_list));
            GSubprocess *long_list = g_subprocess_launcher_spawn(launcher, &error, g_getenv("NIEVES_TEST_SHELL"),
                                                                  "--req", "--file", rest_path, "--list", NULL);
            g_assert_no_error(error);
            g_assert_true(g_subprocess_communicate_utf8(long_list, NULL, NULL, &long_output, NULL, &error));
            g_assert_true(g_subprocess_get_successful(long_list));
            g_assert_cmpstr(short_output, ==, long_output);
            g_assert_nonnull(strstr(short_output, "GET"));
            g_free(short_output); g_free(long_output);
            g_object_unref(short_list); g_object_unref(long_list);
        }
        process = g_subprocess_launcher_spawn(launcher, &error, g_getenv("NIEVES_TEST_SHELL"), "--req", "--file", rest_path, "--all", NULL);
        g_assert_no_error(error);
        state.loop = g_main_loop_new(NULL, FALSE);
        g_subprocess_communicate_utf8_async(process, NULL, NULL, shell_finished, &state);
        g_main_loop_run(state.loop);
        g_assert_no_error(state.error);
        g_assert_true(g_subprocess_get_successful(process));
        g_assert_cmpstr(state.output, ==, "{\"ok\":true}");
        g_free(state.output);
        g_free(state.errors);
        g_main_loop_unref(state.loop);
        g_object_unref(process);
        g_free(document);
        g_free(rest_path);
    }
    path = g_build_filename(directory, "nieves-terminal", "req-history", NULL);
    lock = g_build_filename(directory, "nieves-terminal", "req-history.lock", NULL);
    parent = g_path_get_dirname(path);
    {
        GKeyFile *file = g_key_file_new();
        char *contents, **groups, *masked_id = NULL, *file_id = NULL;
        gsize count;
        GSubprocess *process;
        char *output = NULL, *errors = NULL;
        g_assert_true(g_file_get_contents(path, &contents, NULL, &error));
        g_assert_no_error(error);
        g_assert_null(strstr(contents, "Bearer abc"));
        g_assert_true(g_key_file_load_from_data(file, contents, -1, G_KEY_FILE_NONE, &error));
        groups = g_key_file_get_groups(file, &count);
        for (gsize index = 0; index < count; index++) {
            char *source = g_key_file_get_string(file, groups[index], "source", NULL);
            if (g_key_file_get_boolean(file, groups[index], "masked", NULL)) masked_id = groups[index];
            if (g_strcmp0(source, "file") == 0) file_id = groups[index];
            g_free(source);
        }
        g_assert_nonnull(masked_id);
        g_assert_nonnull(file_id);
        {
            ShellResult state = {0};
            process = g_subprocess_launcher_spawn(launcher, &error, g_getenv("NIEVES_TEST_SHELL"), "--req", "--list", file_id, "--send", NULL);
            g_assert_no_error(error);
            state.loop = g_main_loop_new(NULL, FALSE);
            g_subprocess_communicate_utf8_async(process, "s\n", NULL, shell_finished, &state);
            g_main_loop_run(state.loop);
            g_assert_no_error(state.error);
            g_assert_true(g_subprocess_get_successful(process));
            g_assert_cmpstr(state.output, ==, "{\"ok\":true}");
            g_free(state.output);
            g_free(state.errors);
            g_main_loop_unref(state.loop);
            g_object_unref(process);
        }
        process = g_subprocess_launcher_spawn(launcher, &error, g_getenv("NIEVES_TEST_SHELL"), "--req", "-l", masked_id, "-s", NULL);
        g_assert_no_error(error);
        g_assert_true(g_subprocess_communicate_utf8(process, "s\n", NULL, &output, &errors, &error));
        g_assert_no_error(error);
        g_assert_cmpint(g_subprocess_get_exit_status(process), ==, 1);
        g_assert_nonnull(strstr(errors, "valores ocultos"));
        g_free(output);
        g_free(errors);
        g_object_unref(process);
        for (guint confirm = 0; confirm < 2; confirm++) {
            process = g_subprocess_launcher_spawn(launcher, &error, g_getenv("NIEVES_TEST_SHELL"), "--req", "-l", "--clear", NULL);
            g_assert_no_error(error);
            output = errors = NULL;
            g_assert_true(g_subprocess_communicate_utf8(process, confirm == 0 ? "n\n" : "s\n", NULL, &output, &errors, &error));
            g_assert_no_error(error);
            g_assert_cmpint(g_subprocess_get_exit_status(process), ==, confirm == 0 ? 1 : 0);
            g_free(output);
            g_free(errors);
            g_object_unref(process);
        }
        g_assert_true(g_file_get_contents(path, &output, NULL, &error));
        g_assert_no_error(error);
        g_assert_cmpstr(output, ==, "");
        g_free(output);
        g_free(contents);
        g_strfreev(groups);
        g_key_file_unref(file);
    }
    g_remove(path);
    g_remove(lock);
    {
        char *rest_path = g_build_filename(directory, "request.rest", NULL);
        g_remove(rest_path);
        g_free(rest_path);
    }
    g_rmdir(parent);
    g_rmdir(directory);
    g_free(parent);
    g_free(lock);
    g_free(path);
    g_free(jq);
    g_free(url);
    g_free(directory);
    g_object_unref(parser);
    g_object_unref(launcher);
    g_slist_free_full(uris, (GDestroyNotify)g_uri_unref);
    soup_server_disconnect(server);
    g_object_unref(server);
}

static void test_cli_tty(void)
{
    GError *error = NULL;
    SoupServer *server = soup_server_new(NULL, NULL);
    GSList *uris;
    char *directory = g_dir_make_tmp("nieves-tty-XXXXXX", &error);
    char *config_dir = g_build_filename(directory, "nieves-terminal", NULL);
    char *config_path = g_build_filename(config_dir, "theme.conf", NULL);
    char *url;
    g_assert_no_error(error);
    g_assert_cmpint(g_mkdir_with_parents(config_dir, 0700), ==, 0);
    g_assert_true(g_file_set_contents(config_path, "req_history=false\nreq_json_key_color=red\nreq_json_literal_color=green\nreq_status_2xx_color=green\n", -1, &error));
    g_assert_no_error(error);
    soup_server_add_handler(server, NULL, respond, NULL, NULL);
    g_assert_true(soup_server_listen_local(server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, &error));
    uris = soup_server_get_uris(server);
    url = g_uri_to_string(uris->data);
    for (guint variant = 0; variant < 5; variant++) {
        int master, slave;
        struct termios terminal;
        GSubprocessLauncher *launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDERR_PIPE);
        GSubprocess *process;
        ShellResult state = {0};
        GString *output = g_string_new(NULL), *stripped = g_string_new(NULL);
        char buffer[256];
        ssize_t count;
        g_assert_cmpint(openpty(&master, &slave, NULL, NULL, NULL), ==, 0);
        g_assert_cmpint(tcgetattr(slave, &terminal), ==, 0);
        terminal.c_oflag &= ~OPOST;
        g_assert_cmpint(tcsetattr(slave, TCSANOW, &terminal), ==, 0);
        g_subprocess_launcher_take_stdout_fd(launcher, slave);
        g_subprocess_launcher_setenv(launcher, "XDG_CONFIG_HOME", directory, TRUE);
        g_subprocess_launcher_setenv(launcher, "XDG_STATE_HOME", directory, TRUE);
        g_subprocess_launcher_setenv(launcher, "NIEVES_PROFILE", "config", TRUE);
        if (variant != 1) g_subprocess_launcher_unsetenv(launcher, "NO_COLOR");
        else g_subprocess_launcher_setenv(launcher, "NO_COLOR", "", TRUE);
        g_subprocess_launcher_set_cwd(launcher, directory);
        if (variant < 2) {
            char *target = variant == 1 ? g_strconcat(url, "json-newline", NULL) : g_strdup(url);
            process = g_subprocess_launcher_spawn(launcher, &error, g_getenv("NIEVES_TEST_SHELL"), "--req", "GET", target, NULL);
            g_free(target);
        }
        else if (variant == 2) process = g_subprocess_launcher_spawn(launcher, &error, g_getenv("NIEVES_TEST_SHELL"), "--req", "--json", "GET", url, NULL);
        else process = g_subprocess_launcher_spawn(launcher, &error, g_getenv("NIEVES_TEST_SHELL"), "--internal", variant == 3 ? "mon" : "todo", "--json", NULL);
        g_assert_no_error(error);
        state.loop = g_main_loop_new(NULL, FALSE);
        g_subprocess_communicate_utf8_async(process, NULL, NULL, shell_finished, &state);
        g_main_loop_run(state.loop);
        g_assert_no_error(state.error);
        g_assert_true(g_subprocess_get_successful(process));
        g_assert_null(strchr(state.errors, '\033'));
        g_assert_cmpint(fcntl(master, F_SETFL, O_NONBLOCK), ==, 0);
        while ((count = read(master, buffer, sizeof(buffer))) > 0) g_string_append_len(output, buffer, count);
        close(master);
        if (variant == 0) g_assert_nonnull(strchr(output->str, '\033'));
        else g_assert_null(strchr(output->str, '\033'));
        for (gsize index = 0; index < output->len; index++) {
            if (output->str[index] == '\033' && index + 1 < output->len && output->str[index + 1] == '[') {
                index += 2;
                while (index < output->len && output->str[index] != 'm') index++;
            } else g_string_append_c(stripped, output->str[index]);
        }
        if (variant < 2) {
            JsonParser *parser = json_parser_new();
            g_assert_nonnull(strchr(stripped->str, '\n'));
            g_assert_true(g_str_has_suffix(stripped->str, "\n"));
            g_assert_true(json_parser_load_from_data(parser, stripped->str, -1, &error));
            g_assert_no_error(error);
            g_assert_true(json_object_get_boolean_member(json_node_get_object(json_parser_get_root(parser)), "ok"));
            g_object_unref(parser);
        }
        else {
            JsonParser *parser = json_parser_new();
            g_assert_true(json_parser_load_from_data(parser, output->str, -1, &error));
            g_assert_no_error(error);
            g_assert_cmpint(json_object_get_int_member(json_node_get_object(json_parser_get_root(parser)), "version"), ==, 1);
            g_object_unref(parser);
        }
        g_string_free(stripped, TRUE);
        g_string_free(output, TRUE);
        g_free(state.output);
        g_free(state.errors);
        g_main_loop_unref(state.loop);
        g_object_unref(process);
        g_object_unref(launcher);
    }
    {
        char *history = g_build_filename(config_dir, "req-history", NULL);
        g_assert_false(g_file_test(history, G_FILE_TEST_EXISTS));
        g_free(history);
    }
    {
        char *state_dir = g_build_filename(config_dir, "todo", NULL);
        GDir *dir = g_dir_open(state_dir, 0, NULL);
        if (dir != NULL) {
            const char *name;
            while ((name = g_dir_read_name(dir)) != NULL) {
                char *path = g_build_filename(state_dir, name, NULL);
                g_remove(path); g_free(path);
            }
            g_dir_close(dir); g_rmdir(state_dir);
        }
        g_free(state_dir);
    }
    g_remove(config_path);
    g_rmdir(config_dir);
    g_rmdir(directory);
    g_free(config_path);
    g_free(config_dir);
    g_free(directory);
    g_free(url);
    g_slist_free_full(uris, (GDestroyNotify)g_uri_unref);
    soup_server_disconnect(server);
    g_object_unref(server);
}

static void test_cli(void)
{
    SoupServer *server = soup_server_new(NULL, NULL);
    GError *error = NULL;
    GSList *uris;
    char *url, *directory, *path, *pdf, *document;
    const char contents[] = {'P', '\0', (char)0xff, 'F'};
    char *arguments[] = {"req", "-r", NULL, "--all", NULL};
    soup_server_add_handler(server, NULL, respond, NULL, NULL);
    g_assert_true(soup_server_listen_local(server, 0, SOUP_SERVER_LISTEN_IPV4_ONLY, &error));
    g_assert_no_error(error);
    uris = soup_server_get_uris(server);
    url = g_uri_to_string(uris->data);
    directory = g_dir_make_tmp("nieves-req-XXXXXX", &error);
    g_assert_no_error(error);
    path = g_build_filename(directory, "test.rest", NULL);
    pdf = g_build_filename(directory, "archivo.pdf", NULL);
    g_assert_true(g_file_set_contents(pdf, contents, sizeof(contents), &error));
    g_assert_no_error(error);
    document = g_strdup_printf("@base = %s\n###\n# @name login\nPOST {{base}}login\n"
                               "Content-Type: application/x-www-form-urlencoded\n\ngrant_type=password&password=example\n\n"
                               "###\n# @name secure\nGET {{base}}secure\nAuthorization: Bearer {{login.response.body.access_token}}\n"
                               "###\n# @name csrf\nGET {{base}}csrf\n"
                               "###\nPOST {{base}}upload\nContent-Type: multipart/form-data; boundary=boundary\n"
                               "Authorization: Bearer {{login.response.body.access_token}}\n"
                               "Cookie: XSRF-TOKEN={{csrf.response.cookies.XSRF-TOKEN}}\n"
                               "X-XSRF-TOKEN: {{csrf.response.cookies.XSRF-TOKEN}}\n\n"
                               "--boundary\nContent-Disposition: form-data; name=\"files\"; filename=\"archivo.pdf\"\n"
                               "Content-Type: application/pdf\n\n< ./archivo.pdf\n--boundary--\n", url);
    g_assert_true(g_file_set_contents(path, document, -1, &error));
    g_assert_no_error(error);
    arguments[2] = path;
    g_assert_cmpint(req_run(4, arguments, NULL), ==, 0);
    g_remove(path);
    g_remove(pdf);
    g_rmdir(directory);
    g_free(document);
    g_free(path);
    g_free(pdf);
    g_free(directory);
    g_free(url);
    g_slist_free_full(uris, (GDestroyNotify)g_uri_unref);
    soup_server_disconnect(server);
    g_object_unref(server);
}

int main(int argc, char **argv)
{
    if (g_getenv("NIEVES_TEST_SHELL") == NULL) {
        char *shell = g_canonicalize_filename("build/nieves-shell", NULL);
        g_setenv("NIEVES_TEST_SHELL", shell, TRUE);
        g_free(shell);
    }
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/req/http", test_http);
    g_test_add_func("/req/rest", test_rest);
    g_test_add_func("/req/rest-blank-body-lines", test_rest_blank_body_lines);
    g_test_add_func("/req/multipart-binary", test_multipart_binary);
    g_test_add_func("/req/unresolved-request", test_unresolved_request);
    g_test_add_func("/req/http-tokens", test_http_tokens);
    g_test_add_func("/req/history", test_history);
    g_test_add_func("/req/cli-pipe", test_cli_pipe);
    g_test_add_func("/req/cli-tty", test_cli_tty);
    g_test_add_func("/req/cli", test_cli);
    return g_test_run();
}