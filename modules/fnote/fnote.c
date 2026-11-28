#include "cmd.h"
#include "fnote.h"

#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <poll.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/file.h>
#include <sys/un.h>
#include <sys/wait.h>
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

static gboolean valid_note_name(const char *name)
{
    const char *cursor;
    if (name == NULL || !g_utf8_validate(name, -1, NULL) || strlen(name) > 240 ||
        strspn(name, " \t\r\n") == strlen(name) || strchr(name, '/') != NULL ||
        strcmp(name, ".") == 0 || strcmp(name, "..") == 0) return FALSE;
    for (cursor = name; *cursor != '\0'; cursor = g_utf8_next_char(cursor))
        if (g_unichar_iscntrl(g_utf8_get_char(cursor))) return FALSE;
    return TRUE;
}

static char *reserve_note(const char *directory, const char *title)
{
    char *name, *path;
    int descriptor;
    if (title != NULL) {
        name = g_str_has_suffix(title, ".md") ? g_strdup(title) : g_strconcat(title, ".md", NULL);
    } else {
        GDateTime *now = g_date_time_new_now_local();
        char *date = g_date_time_format(now, "%Y-%m-%d_%H-%M-%S");
        char *id = g_uuid_string_random();
        name = g_strdup_printf("%s-%s.md", date, id);
        g_free(id);
        g_free(date);
        g_date_time_unref(now);
    }
    path = g_build_filename(directory, name, NULL);
    g_free(name);
    descriptor = g_open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (descriptor < 0) {
        fprintf(stderr, "fnote: no se pudo crear '%s': %s\n", path, g_strerror(errno));
        g_free(path);
        return NULL;
    }
    close(descriptor);
    return path;
}

static gboolean open_saved_note(const char *cwd, const char *path)
{
    const char *socket_path = g_getenv("NIEVES_IMAGE_SOCKET");
    if (socket_path != NULL && *socket_path != '\0') {
        if (open_graphical(socket_path, cwd, path)) return TRUE;
        fprintf(stderr, "fnote: no se pudo abrir la nota en la ventana\n");
        return FALSE;
    }
    return edit_external(cwd, path) == 0;
}

static int create_named_note(const char *title, gboolean open_note)
{
    char *cwd = g_get_current_dir();
    char *base = fnote_base_directory();
    char *directory = base != NULL ? fnote_project_directory(base, cwd) : NULL;
    char *path = NULL;
    GError *error = NULL;
    int result = 1;
    if (directory == NULL || g_mkdir_with_parents(directory, 0700) != 0) {
        fprintf(stderr, "fnote: no se pudo preparar el directorio de notas\n");
        goto done;
    }
    path = reserve_note(directory, title);
    if (path == NULL) goto done;
    if (!fnote_write(path, cwd, "", &error)) {
        fprintf(stderr, "fnote: %s\n", error != NULL ? error->message : "no se pudo guardar la nota");
        g_unlink(path);
        goto done;
    }
    fprintf(stderr, "fnote: nota guardada en %s\n", path);
    if (!open_note || open_saved_note(cwd, path)) result = 0;
done:
    g_clear_error(&error);
    g_free(path);
    g_free(directory);
    g_free(base);
    g_free(cwd);
    return result;
}

static char *capture_text(const GString *raw, gsize limit, gboolean *truncated)
{
    GString *clean = g_string_sized_new(raw->len);
    char *valid;
    for (gsize index = 0; index < raw->len; index++) {
        unsigned char character = (unsigned char)raw->str[index];
        if (character == 0x1b && index + 1 < raw->len) {
            unsigned char next = (unsigned char)raw->str[++index];
            if (next == '[') {
                while (index + 1 < raw->len) {
                    character = (unsigned char)raw->str[++index];
                    if (character >= 0x40 && character <= 0x7e) break;
                }
            } else if (next == ']') {
                while (index + 1 < raw->len) {
                    character = (unsigned char)raw->str[++index];
                    if (character == '\a') break;
                    if (character == 0x1b && index + 1 < raw->len && raw->str[index + 1] == '\\') {
                        index++;
                        break;
                    }
                }
            }
        } else if ((character >= 0x20 && character != 0x7f) || character == '\n' || character == '\t') {
            g_string_append_c(clean, (char)character);
        }
    }
    valid = g_utf8_make_valid(clean->str, clean->len);
    g_string_free(clean, TRUE);
    if (strlen(valid) > limit) {
        char *end = valid + limit;
        while (end > valid && (((unsigned char)*end & 0xc0) == 0x80)) end--;
        *end = '\0';
        *truncated = TRUE;
    }
    if (*truncated) {
        char *marked = g_strconcat(valid, "\n[Salida truncada: límite de 10 MB]\n", NULL);
        g_free(valid);
        valid = marked;
    }
    return valid;
}

static int capture_command(const char *command, const char *title, gboolean open_note)
{
    char *cwd = g_get_current_dir();
    char *base = fnote_base_directory();
    char *directory = base != NULL ? fnote_project_directory(base, cwd) : NULL;
    char *path = NULL, *text = NULL, *metadata = NULL;
    GString *raw = NULL;
    GError *error = NULL;
    int streams[2] = {-1, -1}, status = 0, result = 1;
    pid_t child;
    gboolean truncated = FALSE, failed = FALSE, saved = FALSE;
    gsize capture_limit;
    struct sigaction ignored = {0}, previous, default_signal = {0};

    if (directory == NULL || g_mkdir_with_parents(directory, 0700) != 0) {
        fprintf(stderr, "fnote: no se pudo preparar el directorio de notas\n");
        goto done;
    }
    path = reserve_note(directory, title);
    if (path == NULL) goto done;
    {
        GDateTime *now = g_date_time_new_now_local();
        char *date = g_date_time_format(now, "%Y-%m-%d %H:%M:%S");
        char *project = g_path_get_basename(cwd);
        metadata = g_strdup_printf("Proyecto: %s\nFecha: %s\n\n", project, date);
        g_free(project);
        g_free(date);
        g_date_time_unref(now);
    }
    if (strlen(metadata) >= FNOTE_MAX_BYTES - 128) {
        fprintf(stderr, "fnote: el nombre del proyecto es demasiado largo\n");
        goto done;
    }
    capture_limit = FNOTE_MAX_BYTES - strlen(metadata) - 128;
    if (pipe(streams) != 0) {
        perror("fnote: pipe");
        goto done;
    }
    ignored.sa_handler = SIG_IGN;
    sigemptyset(&ignored.sa_mask);
    default_signal.sa_handler = SIG_DFL;
    sigemptyset(&default_signal.sa_mask);
    if (sigaction(SIGINT, &ignored, &previous) != 0) {
        perror("fnote: sigaction");
        goto done;
    }
    fflush(NULL);
    child = fork();
    if (child < 0) {
        perror("fnote: fork");
        sigaction(SIGINT, &previous, NULL);
        goto done;
    }
    if (child == 0) {
        sigaction(SIGINT, &default_signal, NULL);
        close(streams[0]);
        if (dup2(streams[1], STDOUT_FILENO) < 0 || dup2(streams[1], STDERR_FILENO) < 0) _exit(127);
        close(streams[1]);
        execl("/bin/sh", "sh", "-c", command, (char *)NULL);
        perror("/bin/sh");
        _exit(127);
    }
    close(streams[1]);
    streams[1] = -1;
    raw = g_string_sized_new(4096);
    for (;;) {
        char buffer[8192];
        ssize_t count = read(streams[0], buffer, sizeof(buffer));
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) {
            perror("fnote: lectura");
            failed = TRUE;
            break;
        }
        if (count == 0) break;
        if (fwrite(buffer, 1, (size_t)count, stdout) != (size_t)count || fflush(stdout) != 0) failed = TRUE;
        if (raw->len < capture_limit) {
            gsize amount = MIN((gsize)count, capture_limit - raw->len);
            g_string_append_len(raw, buffer, amount);
            if (amount < (gsize)count) truncated = TRUE;
        } else truncated = TRUE;
    }
    close(streams[0]);
    streams[0] = -1;
    while (waitpid(child, &status, 0) < 0) {
        if (errno == EINTR) continue;
        perror("fnote: waitpid");
        failed = TRUE;
        status = 0;
        break;
    }
    sigaction(SIGINT, &previous, NULL);
    result = WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1;
    {
        char *captured = capture_text(raw, capture_limit, &truncated);
        text = g_strconcat(metadata, captured, NULL);
        g_free(captured);
    }
    if (!fnote_write(path, cwd, text, &error)) {
        fprintf(stderr, "fnote: %s\n", error != NULL ? error->message : "no se pudo guardar la nota");
        failed = TRUE;
    } else {
        saved = TRUE;
        fprintf(stderr, "fnote: nota guardada en %s%s\n", path, truncated ? " (salida truncada)" : "");
        if (open_note && !open_saved_note(cwd, path)) failed = TRUE;
    }
    if (failed && result == 0) result = 1;
done:
    if (path != NULL && !saved) g_unlink(path);
    if (streams[0] >= 0) close(streams[0]);
    if (streams[1] >= 0) close(streams[1]);
    if (raw != NULL) g_string_free(raw, TRUE);
    g_clear_error(&error);
    g_free(metadata);
    g_free(text);
    g_free(path);
    g_free(directory);
    g_free(base);
    g_free(cwd);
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
    if (argc >= 2 && (strcmp(argv[1], "-c") == 0 || strcmp(argv[1], "-e") == 0 ||
                      strcmp(argv[1], "--capture") == 0)) {
        gboolean open_note = FALSE;
        char *capture = NULL;
        const char *title = NULL;
        gboolean invalid = FALSE;
        if (strcmp(argv[1], "--capture") == 0) {
            int index = 2;
            if (index < argc && strcmp(argv[index], "--open") == 0) { open_note = TRUE; index++; }
            if (index + 1 < argc && strcmp(argv[index], "--command") == 0) {
                capture = g_strdup(argv[index + 1]);
                index += 2;
            } else if (index + 1 < argc && strcmp(argv[index], "--") == 0) {
                GString *joined = g_string_new(NULL);
                for (index++; index < argc; index++) {
                    char *quoted = g_shell_quote(argv[index]);
                    if (joined->len != 0) g_string_append_c(joined, ' ');
                    g_string_append(joined, quoted);
                    g_free(quoted);
                }
                capture = g_string_free(joined, FALSE);
            }
            if (capture != NULL && index < argc && !open_note && strcmp(argv[index], "--open") == 0) {
                open_note = TRUE;
                index++;
            }
            if (index != argc) g_clear_pointer(&capture, g_free);
        } else {
            for (int index = 1; index < argc; index++) {
                if (strcmp(argv[index], "-c") == 0 && title == NULL && index + 1 < argc)
                    title = argv[++index];
                else if (strcmp(argv[index], "-e") == 0 && capture == NULL && index + 1 < argc)
                    capture = g_strdup(argv[++index]);
                else if (strcmp(argv[index], "--open") == 0 && !open_note)
                    open_note = TRUE;
                else { invalid = TRUE; break; }
            }
        }
        if (invalid || (title == NULL && capture == NULL) ||
            (title != NULL && !valid_note_name(title)) ||
            (capture != NULL && strspn(capture, " \t\r\n") == strlen(capture))) {
            fprintf(stderr, "Uso: fnote [-c NOMBRE] [-e COMANDO] [--open] | fnote --capture [--open] --command COMANDO\n");
            g_free(capture);
            return 2;
        }
        result = capture != NULL ? capture_command(capture, title, open_note) : create_named_note(title, open_note);
        g_free(capture);
        return result;
    }
    if (argc == 2 && strcmp(argv[1], "-h") == 0) {
        puts("Uso: fnote [-l | -o N | -f TEXTO | [-c NOMBRE] [-e COMANDO] [--open] | -h]");
        puts("  fnote       Abrir una nota nueva del proyecto actual");
        puts("  fnote -l    Listar notas guardadas del proyecto");
        puts("  fnote -o N  Abrir la nota N de la lista");
        puts("  fnote -f TEXTO, --find TEXTO  Buscar texto en las notas guardadas");
        puts("  fnote -c NOMBRE  Crear una nota con nombre");
        puts("  fnote [-c NOMBRE] -e COMANDO [--open]  Ejecutar y guardar la salida");
        puts("  fnote --capture [--open] --command COMANDO  Forma explícita de captura");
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