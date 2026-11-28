#include "cmd.h"
#include "fnote.h"

#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/file.h>
#include <sys/un.h>
#include <unistd.h>

static gboolean open_graphical(const char *socket_path, const char *cwd, const char *path)
{
    struct sockaddr_un destination = {0}, local = {0};
    struct pollfd input;
    char *request = g_strconcat(path != NULL ? "note file=" : "note cwd=", path != NULL ? path : cwd, NULL);
    int descriptor = -1, acknowledged = 0;
    if (strlen(socket_path) >= sizeof(destination.sun_path) || strlen(request) >= 4096) goto done;
    descriptor = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (descriptor < 0) goto done;
    local.sun_family = AF_UNIX;
    if (bind(descriptor, (struct sockaddr *)&local, offsetof(struct sockaddr_un, sun_path)) != 0) goto done;
    destination.sun_family = AF_UNIX;
    g_strlcpy(destination.sun_path, socket_path, sizeof(destination.sun_path));
    if (connect(descriptor, (struct sockaddr *)&destination, sizeof(destination)) != 0 ||
        send(descriptor, request, strlen(request), MSG_DONTWAIT) != (ssize_t)strlen(request)) goto done;
    input.fd = descriptor;
    input.events = POLLIN;
    input.revents = 0;
    if (poll(&input, 1, 1500) <= 0 ||
        recv(descriptor, &acknowledged, sizeof(acknowledged), 0) != (ssize_t)sizeof(acknowledged)) acknowledged = 0;
done:
    if (descriptor >= 0) close(descriptor);
    g_free(request);
    return acknowledged == 1;
}

static int edit_external(const char *cwd, const char *path)
{
    const char *editor = g_getenv("EDITOR");
    const char *cache = g_getenv("XDG_CACHE_HOME");
    char *directory = NULL, *draft = NULL, *lock_path = NULL;
    char **arguments = NULL, **command;
    int count, status = 0, descriptor, lock_fd = -1;
    GError *error = NULL;
    gboolean success;
    if (editor == NULL || *editor == '\0') editor = "nano";
    if (!g_shell_parse_argv(editor, &count, &arguments, &error)) goto failed;
    if (path == NULL) {
        if (cache != NULL && g_path_is_absolute(cache)) directory = g_build_filename(cache, "nieves-terminal", "fnote", NULL);
        else directory = g_build_filename(g_get_home_dir(), ".cache", "nieves-terminal", "fnote", NULL);
        if (g_mkdir_with_parents(directory, 0700) != 0) {
            g_set_error(&error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s", g_strerror(errno));
            goto failed;
        }
        {
            char *id = g_uuid_string_random();
            char *name = g_strdup_printf("external-%s.md", id);
            draft = g_build_filename(directory, name, NULL);
            g_free(name);
            g_free(id);
        }
        lock_path = g_strconcat(draft, ".lock", NULL);
        lock_fd = g_open(lock_path, O_RDWR | O_CREAT | O_EXCL, 0600);
        if (lock_fd < 0 || flock(lock_fd, LOCK_EX | LOCK_NB) != 0) {
            g_set_error(&error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s", g_strerror(errno));
            goto failed;
        }
        descriptor = g_open(draft, O_WRONLY | O_CREAT | O_EXCL, 0600);
        if (descriptor < 0) {
            g_set_error(&error, G_FILE_ERROR, g_file_error_from_errno(errno), "%s", g_strerror(errno));
            goto failed;
        }
        close(descriptor);
        if (!fnote_write(draft, cwd, "", &error)) goto failed;
        path = draft;
    }
    command = g_new0(char *, count + 2);
    for (int index = 0; index < count; index++) command[index] = arguments[index];
    command[count] = (char *)path;
    success = g_spawn_sync(NULL, command, NULL,
                           G_SPAWN_SEARCH_PATH | G_SPAWN_CHILD_INHERITS_STDIN,
                           NULL, NULL, NULL, NULL, &status, &error);
    g_free(command);
    if (!success || !g_spawn_check_wait_status(status, &error)) goto failed;
    if (draft != NULL) printf("Borrador: %s\n", draft);
    g_strfreev(arguments);
    if (lock_fd >= 0) close(lock_fd);
    g_free(directory);
    g_free(draft);
    g_free(lock_path);
    return 0;
failed:
    fprintf(stderr, "fnote: %s\n", error != NULL ? error->message : "no se pudo abrir el editor");
    if (draft != NULL) fprintf(stderr, "Borrador: %s\n", draft);
    g_clear_error(&error);
    g_strfreev(arguments);
    if (lock_fd >= 0) close(lock_fd);
    g_free(directory);
    g_free(draft);
    g_free(lock_path);
    return 1;
}

static int search_notes(GPtrArray *notes, const char *cwd, const char *query)
{
    int result = 0;
    for (guint index = 0; index < notes->len; index++) {
        GError *error = NULL;
        char *text = fnote_read(g_ptr_array_index(notes, index), cwd, &error);
        const char *line;
        guint line_number = 1;
        if (text == NULL) {
            fprintf(stderr, "fnote: %s: %s\n", (char *)g_ptr_array_index(notes, index), error->message);
            g_clear_error(&error);
            result = 1;
            continue;
        }
        line = text;
        while (*line != '\0') {
            const char *end = strchr(line, '\n');
            const char *match, *start, *cursor;
            GString *fragment;
            if (end == NULL) end = line + strlen(line);
            match = g_strstr_len(line, end - line, query);
            if (match != NULL) {
                start = match;
                for (int count = 0; count < 60 && start > line; count++)
                    start = g_utf8_find_prev_char(line, start);
                fragment = g_string_new(start > line ? "..." : "");
                cursor = start;
                for (int count = 0; count < 160 && cursor < end; count++) {
                    gunichar character = g_utf8_get_char(cursor);
                    if (g_unichar_iscntrl(character)) g_string_append_c(fragment, ' ');
                    else g_string_append_unichar(fragment, character);
                    cursor = g_utf8_next_char(cursor);
                }
                if (cursor < end) g_string_append(fragment, "...");
                printf("%u:%u: %s\n", index + 1, line_number, fragment->str);
                g_string_free(fragment, TRUE);
            }
            if (*end == '\0') break;
            line = end + 1;
            line_number++;
        }
        g_free(text);
    }
    return result;
}

int fnote_run(int argc, char **argv, const Theme *theme)
{
    char *cwd = NULL, *base = NULL;
    GPtrArray *notes = NULL;
    GError *error = NULL;
    const char *path = NULL;
    int result = 1;
    gboolean listing = argc == 2 && strcmp(argv[1], "-l") == 0;
    gboolean opening = argc == 3 && strcmp(argv[1], "-o") == 0;
    gboolean searching = argc == 3 && (strcmp(argv[1], "-f") == 0 || strcmp(argv[1], "--find") == 0);
    (void)theme;
    if (argc == 2 && strcmp(argv[1], "-h") == 0) {
        puts("Uso: fnote [-l | -o N | -f TEXTO | -h]");
        puts("  fnote       Abrir una nota nueva del proyecto actual");
        puts("  fnote -l    Listar notas guardadas del proyecto");
        puts("  fnote -o N  Abrir la nota N de la lista");
        puts("  fnote -f TEXTO, --find TEXTO  Buscar texto en las notas guardadas");
        puts("  fnote -h    Mostrar esta ayuda");
        return 0;
    }
    if (argc != 1 && !listing && !opening && !searching) {
        fprintf(stderr, "Uso: fnote [-l | -o N | -f TEXTO | -h]\n");
        return 2;
    }
    if (searching && (argv[2][0] == '\0' || !g_utf8_validate(argv[2], -1, NULL) ||
                      strchr(argv[2], '\n') != NULL || strchr(argv[2], '\r') != NULL)) {
        fprintf(stderr, "fnote: el texto de búsqueda debe ser UTF-8 y no estar vacío ni contener saltos de línea\n");
        return 2;
    }
    cwd = g_get_current_dir();
    base = fnote_base_directory();
    if (listing || opening || searching) {
        if (base == NULL) {
            fprintf(stderr, "fnote: configura fnote_dir o el directorio Escritorio\n");
            goto done;
        }
        notes = fnote_list(base, cwd, &error);
        if (notes == NULL) {
            fprintf(stderr, "fnote: %s\n", error->message);
            goto done;
        }
        if (listing) {
            for (guint index = 0; index < notes->len; index++)
                printf("%u  %s\n", index + 1, (char *)g_ptr_array_index(notes, index));
            result = 0;
            goto done;
        }
        if (searching) {
            result = search_notes(notes, cwd, argv[2]);
            goto done;
        }
        {
            char *end = NULL;
            guint64 number;
            errno = 0;
            number = g_ascii_strtoull(argv[2], &end, 10);
            if (errno != 0 || !g_ascii_isdigit(argv[2][0]) || *end != '\0' || number == 0 || number > notes->len) {
                fprintf(stderr, "fnote: número de nota inválido\n");
                goto done;
            }
            path = g_ptr_array_index(notes, number - 1);
        }
    }
    if (g_getenv("NIEVES_IMAGE_SOCKET") != NULL && *g_getenv("NIEVES_IMAGE_SOCKET") != '\0') {
        if (open_graphical(g_getenv("NIEVES_IMAGE_SOCKET"), cwd, path)) result = 0;
        else fprintf(stderr, "fnote: no se pudo abrir la nota en la ventana\n");
        goto done;
    }
    result = edit_external(cwd, path);
done:
    g_clear_error(&error);
    if (notes != NULL) g_ptr_array_unref(notes);
    g_free(base);
    g_free(cwd);
    return result;
}