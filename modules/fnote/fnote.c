#include "cmd.h"
#include "fnote.h"
#include "instance_ipc.h"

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

static gboolean send_graphical_request(const char *request)
{
    int descriptor = -1, acknowledged = 0;
    descriptor = nieves_instance_connect();
    if (descriptor < 0 || nieves_instance_send(descriptor, request, strlen(request), MSG_DONTWAIT, -1) != (ssize_t)strlen(request) ||
        nieves_instance_receive(descriptor, &acknowledged, sizeof(acknowledged), 1500) != (ssize_t)sizeof(acknowledged)) acknowledged = 0;
    if (descriptor >= 0) close(descriptor);
    return acknowledged == 1;
}

static gboolean open_graphical(const char *cwd, const char *path, gboolean capture)
{
    g_autofree char *request = g_strconcat(path != NULL ? (capture ? "note capture=" : "note file=") : "note cwd=", path != NULL ? path : cwd, NULL);
    return send_graphical_request(request);
}

static int edit_external(const char *cwd, const char *path)
{
    gboolean configured_command;
    g_autofree char *editor = fnote_external_editor(&configured_command);
    const char *cache = g_getenv("XDG_CACHE_HOME");
    char *directory = NULL, *draft = NULL, *lock_path = NULL;
    char **command;
    int status = 0, descriptor, lock_fd = -1;
    GError *error = NULL;
    gboolean success;
    if (editor == NULL) {
        g_set_error_literal(&error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "Configura editor_command, VISUAL o EDITOR");
        goto failed;
    }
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
    command = fnote_editor_arguments(editor, path, 1, &error);
    if (!command) goto failed;
    if (configured_command)
        success = g_spawn_async(NULL, command, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL |
                                G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, &error);
    else
        success = g_spawn_sync(NULL, command, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_CHILD_INHERITS_STDIN,
                               NULL, NULL, NULL, NULL, &status, &error);
    g_strfreev(command);
    if (!success || (!configured_command && !g_spawn_check_wait_status(status, &error))) goto failed;
    if (draft != NULL) printf("Borrador: %s\n", draft);
    if (lock_fd >= 0) close(lock_fd);
    g_free(directory);
    g_free(draft);
    g_free(lock_path);
    return 0;
failed:
    fprintf(stderr, "fnote: %s\n", error != NULL ? error->message : "no se pudo abrir el editor");
    if (draft != NULL) fprintf(stderr, "Borrador: %s\n", draft);
    g_clear_error(&error);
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
    char *clean = fnote_sanitize_name(name);
    gboolean valid = clean != NULL;
    g_free(clean);
    return valid;
}

static const char *find_note_by_name(GPtrArray *notes, const char *identifier, guint *matches)
{
    char *expected = fnote_sanitize_name(identifier);
    const char *found = NULL;
    if (matches != NULL) *matches = 0;
    if (expected == NULL) return NULL;
    for (guint index = 0; index < notes->len; index++) {
        const char *path = g_ptr_array_index(notes, index);
        char *name = fnote_note_name(path, NULL);
        char *normalized = fnote_sanitize_name(name);
        if (g_strcmp0(normalized, expected) == 0) {
            if (found == NULL) found = path;
            if (matches != NULL) (*matches)++;
        }
        g_free(normalized);
        g_free(name);
    }
    g_free(expected);
    return found;
}

static const char *find_note(GPtrArray *notes, const char *identifier)
{
    char *end = NULL;
    guint64 number;
    if (identifier == NULL || *identifier == '\0') return NULL;
    errno = 0;
    number = g_ascii_strtoull(identifier, &end, 10);
    if (g_ascii_isdigit(identifier[0]) && *end == '\0')
        return errno == 0 && number > 0 && number <= notes->len ?
            g_ptr_array_index(notes, number - 1) : NULL;
    return find_note_by_name(notes, identifier, NULL);
}

static char *reserve_note(const char *directory, const char *title)
{
    char *name = fnote_sanitize_name(title != NULL ? title : "nota"), *path = NULL;
    gint64 timestamp = g_get_real_time() / 1000;
    if (name == NULL) { errno = EINVAL; return NULL; }
    for (guint attempt = 0; attempt < 10000; attempt++, timestamp++) {
        char *filename = fnote_note_filename(name, timestamp);
        int descriptor;
        path = g_build_filename(directory, filename, NULL);
        g_free(filename);
        descriptor = g_open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
        if (descriptor >= 0) { close(descriptor); break; }
        if (errno != EEXIST) {
            int saved_errno = errno;
            fprintf(stderr, "fnote: no se pudo crear '%s': %s\n", path, g_strerror(saved_errno));
            g_free(path);
            path = NULL;
            errno = saved_errno;
            break;
        }
        g_clear_pointer(&path, g_free);
    }
    g_free(name);
    return path;
}

static gboolean open_saved_note(const char *cwd, const char *path)
{
    FnoteEditorAnalysis analysis;
    g_autoptr(GError) error = NULL;
    g_autofree char *mode = fnote_config_value("nex_edit");
    gboolean configured_command;
    g_autofree char *editor = fnote_external_editor(&configured_command);
    if (!fnote_editor_analyze(path, &analysis, &error)) {
        fprintf(stderr, "fnote: %s\n", error->message);
        return FALSE;
    }
    if (!analysis.safe || (mode && !g_ascii_strcasecmp(mode, "external"))) {
        fprintf(stderr, "fnote: %" G_GUINT64_FORMAT " bytes, línea máxima %" G_GUINT64_FORMAT " caracteres%s\n",
                analysis.size, analysis.longest, analysis.binary ? ", binario" : "");
        if (editor != NULL) return edit_external(cwd, path) == 0;
        if (nieves_instance_available()) {
            g_autofree char *request = g_strconcat("note preview=", path, NULL);
            if (send_graphical_request(request)) return TRUE;
        }
        fprintf(stderr, "fnote: configura editor_command, VISUAL o EDITOR\n");
        return FALSE;
    }
    if (nieves_instance_available()) {
        if (open_graphical(cwd, path, FALSE)) return TRUE;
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
    GPtrArray *notes = NULL;
    guint versions = 0;
    GError *error = NULL;
    int result = 1;
    if (directory == NULL || g_mkdir_with_parents(directory, 0700) != 0) {
        fprintf(stderr, "fnote: no se pudo preparar el directorio de notas\n");
        goto done;
    }
    notes = fnote_list(base, cwd, &error);
    if (notes == NULL) {
        fprintf(stderr, "fnote: %s\n", error != NULL ? error->message : "no se pudieron listar las notas");
        goto done;
    }
    find_note_by_name(notes, title, &versions);
    path = reserve_note(directory, title);
    if (path == NULL) {
        if (errno == EEXIST) fprintf(stderr, "fnote: la nota ya existe\n");
        goto done;
    }
    if (!fnote_write(path, cwd, "", &error)) {
        fprintf(stderr, "fnote: %s\n", error != NULL ? error->message : "no se pudo guardar la nota");
        g_unlink(path);
        goto done;
    }
    fprintf(stderr, "fnote: nota guardada en %s\n", path);
    if (versions > 0) {
        char *name = fnote_sanitize_name(title);
        fprintf(stderr, "nueva versión de %s (hay %u)\n", name, versions + 1);
        g_free(name);
    }
    if (!open_note || open_saved_note(cwd, path)) result = 0;
done:
    g_clear_error(&error);
    if (notes != NULL) g_ptr_array_unref(notes);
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
    gsize line_start = 0;
    gboolean carriage_return = FALSE;
    for (gsize index = 0; index < raw->len; index++) {
        unsigned char character = (unsigned char)raw->str[index];
        if (carriage_return) {
            if (character != '\n') g_string_truncate(clean, line_start);
            carriage_return = FALSE;
        }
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
        } else if (character == '\r') {
            carriage_return = TRUE;
        } else if ((character >= 0x20 && character != 0x7f) || character == '\n' || character == '\t') {
            g_string_append_c(clean, (char)character);
            if (character == '\n') line_start = clean->len;
        }
    }
    if (g_utf8_validate(clean->str, clean->len, NULL)) valid = g_string_free(clean, FALSE);
    else {
        valid = g_utf8_make_valid(clean->str, clean->len);
        g_string_free(clean, TRUE);
    }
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

static volatile sig_atomic_t capture_child = 0;
static volatile sig_atomic_t capture_interrupted = 0;

static void capture_interrupt(int signal_number)
{
    capture_interrupted = 1;
    if (capture_child > 0) kill((pid_t)capture_child, signal_number);
}

static char *capture_output(const GString *raw, const GString *tail, gsize limit,
                            gboolean truncated, guint64 line_count)
{
    GString *head_part, *tail_part;
    gsize head_end = 0, tail_start = tail->len;
    guint64 head_lines = 0, tail_lines = 0, omitted;
    gboolean clipped = FALSE;
    char *head_text, *tail_text, *result;
    if (!truncated) return capture_text(raw, limit, &clipped);
    while (head_end < raw->len && head_lines < 2000 && head_end < limit / 2 - 128) {
        if (raw->str[head_end++] == '\n') head_lines++;
    }
    while (tail_start > 0 && tail_lines < 2000 && tail->len - tail_start < limit / 2 - 128) {
        tail_start--;
        if (tail->str[tail_start] == '\n' && tail_start + 1 < tail->len) tail_lines++;
    }
    if (tail_start > 0 && tail->str[tail_start] != '\n') {
        const char *newline = memchr(tail->str + tail_start, '\n', tail->len - tail_start);
        if (newline != NULL) tail_start = (gsize)(newline - tail->str);
    }
    if (tail_start < tail->len && tail->str[tail_start] == '\n') tail_start++;
    head_part = g_string_new_len(raw->str, head_end);
    tail_part = g_string_new_len(tail->str + tail_start, tail->len - tail_start);
    head_text = capture_text(head_part, limit / 2 - 128, &clipped);
    clipped = FALSE;
    tail_text = capture_text(tail_part, limit / 2 - 128, &clipped);
    omitted = line_count > head_lines + tail_lines ? line_count - head_lines - tail_lines : 0;
    result = g_strdup_printf("%s\n… %" G_GUINT64_FORMAT " líneas omitidas …\n%s", head_text, omitted, tail_text);
    g_free(head_text);
    g_free(tail_text);
    g_string_free(head_part, TRUE);
    g_string_free(tail_part, TRUE);
    return result;
}

static char *capture_automatic_name(const char *command)
{
    char *result;
    if (command == NULL) result = g_strdup("stdin");
    else {
        const char *start = command + strspn(command, " \t\r\n");
        gsize length = strcspn(start, " \t\r\n");
        char **arguments = NULL;
        int count = 0;
        char *word, *valid, *name;
        if (g_shell_parse_argv(command, &count, &arguments, NULL) && count > 0)
            word = g_path_get_basename(arguments[0]);
        else word = g_strndup(start, length);
        valid = g_utf8_make_valid(word, -1);
        if (strlen(valid) > 80) {
            char *end = valid + 80;
            while (end > valid && (((unsigned char)*end & 0xc0) == 0x80)) end--;
            *end = '\0';
        }
        name = fnote_sanitize_name(valid);
        result = g_strdup_printf("run-%s", name != NULL ? name : "comando");
        g_free(name);
        g_free(valid);
        g_free(word);
        g_strfreev(arguments);
    }
    return result;
}

static gboolean capture_snapshot(const char *path, const char *cwd, const char *metadata,
                                 const char *previous_text, const GString *raw, const GString *tail,
                                 gsize limit, gboolean truncated, guint64 line_count, GError **error)
{
    char *captured = capture_output(raw, tail, limit, truncated, line_count);
    const char *parts[] = {previous_text != NULL ? previous_text : "",
                           previous_text != NULL ? "\n\n" : "", metadata,
                           "- estado: capturando\n\n```text\n", captured,
                           captured[0] != '\0' && captured[strlen(captured) - 1] != '\n' ? "\n" : "",
                           "```\n", NULL};
    gboolean result = fnote_write_capture_parts(path, cwd, parts, FNOTE_CAPTURE_ACTIVE, error);
    g_free(captured);
    return result;
}

static int capture_command(const char *command, const char *title, gboolean open_note,
                           gboolean append, gboolean force, gboolean quiet)
{
    char *cwd = g_get_current_dir();
    char *base = fnote_base_directory();
    char *directory = base != NULL ? fnote_project_directory(base, cwd) : NULL;
    char *path = NULL, *metadata = NULL, *previous_text = NULL;
    char *original_cwd = NULL;
    char *automatic_name = NULL;
    GString *raw = NULL, *tail = NULL;
    GError *error = NULL;
    int streams[2][2] = {{-1, -1}, {-1, -1}}, status = 0, result = 1;
    pid_t child;
    gboolean truncated = FALSE, failed = FALSE, saved = FALSE, finished = FALSE;
    gboolean graphical_open = FALSE;
    gsize capture_limit = 0;
    struct sigaction handler = {0}, previous, default_signal = {0};
    gint64 started = g_get_monotonic_time();
    gint64 last_snapshot = started;
    guint64 line_count = 0;
    capture_interrupted = 0;
    open_note = open_note || fnote_run_open();

    if (directory == NULL || g_mkdir_with_parents(directory, 0700) != 0) {
        fprintf(stderr, "fnote: no se pudo preparar el directorio de notas\n");
        goto done;
    }
    if (title == NULL) {
        automatic_name = capture_automatic_name(command);
        title = automatic_name;
    }
    if (title != NULL && (append || force)) {
        GPtrArray *notes = fnote_list(base, cwd, &error);
        const char *existing;
        if (notes == NULL) {
            fprintf(stderr, "fnote: %s\n", error != NULL ? error->message : "no se pudieron listar las notas");
            goto done;
        }
        existing = find_note_by_name(notes, title, NULL);
        if (existing != NULL) path = g_strdup(existing);
        g_ptr_array_unref(notes);
        if (path != NULL) {
            previous_text = fnote_read(path, cwd, &error);
            if (previous_text == NULL) {
                fprintf(stderr, "fnote: %s\n", error != NULL ? error->message : "nota inválida");
                goto done;
            }
            original_cwd = fnote_read_project(path, &error);
            if (original_cwd == NULL) goto done;
        } else path = reserve_note(directory, title);
    } else path = reserve_note(directory, title);
    if (path == NULL) goto done;
    {
        GDateTime *now = g_date_time_new_now_local();
        char *date = g_date_time_format(now, "%Y-%m-%d %H:%M:%S");
        const char *home = g_get_home_dir();
        char *display_cwd = home != NULL && g_str_has_prefix(cwd, home) &&
            (cwd[strlen(home)] == '/' || cwd[strlen(home)] == '\0') ?
            g_strconcat("~", cwd + strlen(home), NULL) : g_strdup(cwd);
        char *note_name = fnote_note_name(path, NULL);
        metadata = g_strdup_printf("%s %s%s%s\n%s%s%s- inicio: %s · cwd: %s%s\n",
                       append && previous_text != NULL ? "##" : "#", note_name,
                       append && previous_text != NULL ? " · " : "",
                       append && previous_text != NULL ? date + 11 : "",
                       command != NULL ? "- comando: " : "", command != NULL ? command : "",
                       command != NULL ? "\n" : "", date, display_cwd,
                       command == NULL ? " · origen: stdin" : "");
        g_free(note_name);
        g_free(display_cwd);
        g_free(date);
        g_date_time_unref(now);
    }
    if (strlen(metadata) >= FNOTE_MAX_BYTES - 128) {
        fprintf(stderr, "fnote: el nombre del proyecto es demasiado largo\n");
        goto done;
    }
    if (append && previous_text != NULL && strlen(previous_text) >= FNOTE_MAX_NOTE_BYTES - FNOTE_MAX_BYTES - strlen(metadata) - 512) {
        fprintf(stderr, "fnote: no queda espacio para añadir una captura\n");
        goto done;
    }
    capture_limit = FNOTE_MAX_BYTES - strlen(metadata) - 256;
    raw = g_string_sized_new(4096);
    tail = g_string_sized_new(4096);
    if (!capture_snapshot(path, original_cwd != NULL ? original_cwd : cwd, metadata, append ? previous_text : NULL, raw, tail, capture_limit, FALSE, 0, &error)) {
        fprintf(stderr, "fnote: %s\n", error != NULL ? error->message : "no se pudo guardar la nota");
        goto done;
    }
    saved = TRUE;
    if (open_note && nieves_instance_available()) {
        graphical_open = open_graphical(cwd, path, TRUE);
        if (!graphical_open) {
            fprintf(stderr, "fnote: no se pudo abrir la captura en la ventana\n");
            failed = TRUE;
        }
    }
    if (command == NULL) {
        streams[0][0] = dup(STDIN_FILENO);
        if (streams[0][0] < 0) { perror("fnote: stdin"); goto done; }
        child = 0;
        goto capture_streams;
    }
    if (pipe(streams[0]) != 0 || pipe(streams[1]) != 0) {
        perror("fnote: pipe");
        goto done;
    }
    handler.sa_handler = capture_interrupt;
    sigemptyset(&handler.sa_mask);
    default_signal.sa_handler = SIG_DFL;
    sigemptyset(&default_signal.sa_mask);
    capture_interrupted = 0;
    if (sigaction(SIGINT, &handler, &previous) != 0) {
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
        char *self = g_file_read_link("/proc/self/exe", NULL);
        char *parent = self != NULL ? g_path_get_dirname(self) : NULL;
        char *shell = parent != NULL ? g_build_filename(parent, "nieves-shell", NULL) : NULL;
        sigaction(SIGINT, &default_signal, NULL);
        close(streams[0][0]);
        close(streams[1][0]);
        if (dup2(streams[0][1], STDOUT_FILENO) < 0 || dup2(streams[1][1], STDERR_FILENO) < 0) _exit(127);
        close(streams[0][1]);
        close(streams[1][1]);
        g_setenv("NIEVES_FNOTE_FORWARD_INT", "1", TRUE);
        if (shell != NULL) execl(shell, shell, "--fnote-external", command, (char *)NULL);
        perror("fnote: no se pudo iniciar la shell");
        _exit(127);
    }
    capture_child = child;
    if (capture_interrupted) kill(child, SIGINT);
    close(streams[0][1]); streams[0][1] = -1;
    close(streams[1][1]); streams[1][1] = -1;
capture_streams:
    while (streams[0][0] >= 0 || streams[1][0] >= 0) {
        struct pollfd inputs[2] = {{streams[0][0], POLLIN, 0}, {streams[1][0], POLLIN, 0}};
        int ready = poll(inputs, 2, 1000);
        if (ready < 0 && errno == EINTR) continue;
        if (ready < 0) { perror("fnote: poll"); failed = TRUE; break; }
        for (int index = 0; index < 2; index++) {
            char buffer[8192];
            ssize_t count;
            FILE *output = index == 0 ? stdout : stderr;
            if (inputs[index].fd < 0 || !(inputs[index].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            count = read(inputs[index].fd, buffer, sizeof(buffer));
            if (count < 0 && errno == EINTR) continue;
            if (count <= 0) {
                if (count < 0) { perror("fnote: lectura"); failed = TRUE; }
                close(streams[index][0]); streams[index][0] = -1;
                continue;
            }
            if (command != NULL && !quiet && (fwrite(buffer, 1, (size_t)count, output) != (size_t)count || fflush(output) != 0)) failed = TRUE;
            for (ssize_t offset = 0; offset < count; offset++) if (buffer[offset] == '\n') line_count++;
            g_string_append_len(tail, buffer, (gsize)count);
            if (tail->len > capture_limit / 2)
                g_string_erase(tail, 0, tail->len - capture_limit / 2);
            if (raw->len < capture_limit) {
                gsize amount = MIN((gsize)count, capture_limit - raw->len);
                g_string_append_len(raw, buffer, amount);
                if (amount < (gsize)count) truncated = TRUE;
            } else truncated = TRUE;
        }
        if (g_get_monotonic_time() - last_snapshot >= G_USEC_PER_SEC) {
            if (!capture_snapshot(path, original_cwd != NULL ? original_cwd : cwd, metadata, append ? previous_text : NULL, raw, tail, capture_limit, truncated, line_count, &error)) {
                fprintf(stderr, "fnote: %s\n", error != NULL ? error->message : "no se pudo actualizar la nota");
                g_clear_error(&error);
                failed = TRUE;
            }
            last_snapshot = g_get_monotonic_time();
        }
    }
    while (child > 0 && waitpid(child, &status, 0) < 0) {
        if (errno == EINTR) continue;
        perror("fnote: waitpid");
        failed = TRUE;
        status = 0;
        break;
    }
    if (child > 0) sigaction(SIGINT, &previous, NULL);
    capture_child = 0;
    result = WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1;
    if (capture_interrupted && result == 0) result = 130;
    if (failed && result == 0) result = 1;
    {
        char *captured = capture_output(raw, tail, capture_limit, truncated, line_count);
        GDateTime *now = g_date_time_new_now_local();
        char *finish = g_date_time_format(now, "%H:%M:%S");
        gint64 elapsed = g_get_monotonic_time() - started;
        gint64 seconds = elapsed / G_USEC_PER_SEC;
        char *duration = elapsed < G_USEC_PER_SEC ? g_strdup_printf("%" G_GINT64_FORMAT " ms", elapsed / 1000) :
                 seconds >= 60 ? g_strdup_printf("%" G_GINT64_FORMAT "m %" G_GINT64_FORMAT "s", seconds / 60, seconds % 60) :
                         g_strdup_printf("%" G_GINT64_FORMAT "s", seconds);
        char *ending = command == NULL ? g_strdup("") :
            capture_interrupted || result == 130 ? g_strdup_printf("- fin: %s · duración: %s · estado: interrumpido (INT)\n", finish, duration) :
            g_strdup_printf("- fin: %s · duración: %s · %s código %d\n", finish, duration, result == 0 ? "✓" : "✗", result);
        const char *parts[] = {append && previous_text != NULL ? previous_text : "",
                               append && previous_text != NULL ? "\n\n" : "", metadata, ending,
                               "\n```text\n", captured, captured[0] != '\0' && captured[strlen(captured) - 1] != '\n' ? "\n" : "",
                               "```\n", NULL};
        gboolean written = fnote_write_capture_parts(path, original_cwd != NULL ? original_cwd : cwd, parts, result, &error);
        g_free(ending);
        g_free(duration);
        g_free(finish);
        g_date_time_unref(now);
        g_free(captured);
        if (!written) {
            fprintf(stderr, "fnote: %s\n", error != NULL ? error->message : "no se pudo guardar la nota");
            failed = TRUE;
        } else {
            saved = TRUE;
            finished = TRUE;
            fprintf(stderr, "fnote: nota guardada en %s%s\n", path, truncated ? " (salida truncada)" : "");
            if (open_note && !graphical_open && !nieves_instance_available()) {
                const char *editor = g_getenv("EDITOR");
                printf("%s\n", path);
                if (editor != NULL && *editor != '\0' && edit_external(cwd, path) != 0) failed = TRUE;
            }
        }
    }
    if (failed && result == 0) result = 1;
done:
    if (saved && !finished && raw != NULL && tail != NULL && metadata != NULL) {
        char *captured = capture_output(raw, tail, capture_limit, truncated, line_count);
        const char *parts[] = {append && previous_text != NULL ? previous_text : "",
                               append && previous_text != NULL ? "\n\n" : "", metadata,
                               "- estado: error de captura\n\n```text\n", captured,
                               captured[0] != '\0' && captured[strlen(captured) - 1] != '\n' ? "\n" : "",
                               "```\n", NULL};
        g_clear_error(&error);
        if (!fnote_write_capture_parts(path, original_cwd != NULL ? original_cwd : cwd, parts, 1, &error))
            fprintf(stderr, "fnote: no se pudo finalizar la nota: %s\n", error != NULL ? error->message : "error de escritura");
        g_free(captured);
    }
    if (path != NULL && !saved && previous_text == NULL) g_unlink(path);
    for (int index = 0; index < 2; index++) {
        if (streams[index][0] >= 0) close(streams[index][0]);
        if (streams[index][1] >= 0) close(streams[index][1]);
    }
    if (raw != NULL) g_string_free(raw, TRUE);
    if (tail != NULL) g_string_free(tail, TRUE);
    g_clear_error(&error);
    g_free(metadata);
    g_free(automatic_name);
    g_free(previous_text);
    g_free(original_cwd);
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
    gboolean listing = argc == 2 && (strcmp(argv[1], "-l") == 0 || strcmp(argv[1], "--list") == 0);
    gboolean opening = argc == 3 && (strcmp(argv[1], "-e") == 0 || strcmp(argv[1], "--edit") == 0);
    gboolean inspecting = argc == 3 && (strcmp(argv[1], "-i") == 0 || strcmp(argv[1], "--info") == 0);
    gboolean removing = (argc == 3 || (argc == 4 && (strcmp(argv[3], "-y") == 0 || strcmp(argv[3], "--yes") == 0))) &&
                        (strcmp(argv[1], "-rm") == 0 || strcmp(argv[1], "--remove") == 0);
    gboolean searching = argc == 3 && (strcmp(argv[1], "-f") == 0 || strcmp(argv[1], "--find") == 0);
    (void)theme;
    if (!isatty(STDIN_FILENO) && (argc == 1 ||
        (argc >= 2 && (strcmp(argv[1], "-c") == 0 || strcmp(argv[1], "--create") == 0 || strcmp(argv[1], "--open") == 0 ||
                       strcmp(argv[1], "--append") == 0 || strcmp(argv[1], "--force") == 0)))) {
        const char *title = NULL;
        gboolean open_note = FALSE, append = FALSE, force = FALSE, is_run = FALSE, invalid = FALSE;
        for (int index = 1; index < argc; index++) {
            if (strcmp(argv[index], "--run") == 0) { is_run = TRUE; break; }
            if ((strcmp(argv[index], "-c") == 0 || strcmp(argv[index], "--create") == 0) && title == NULL && index + 1 < argc) title = argv[++index];
            else if (strcmp(argv[index], "--open") == 0 && !open_note) open_note = TRUE;
            else if (strcmp(argv[index], "--append") == 0 && !append) append = TRUE;
            else if (strcmp(argv[index], "--force") == 0 && !force) force = TRUE;
            else invalid = TRUE;
        }
        if (!is_run) {
            if (invalid || (title != NULL && !valid_note_name(title)) || (append && force) ||
                ((append || force) && title == NULL)) {
                fprintf(stderr, "Uso: comando | fnote [-c NOMBRE] [--open] [--append | --force]\n");
                return 2;
            }
            return capture_command(NULL, title, open_note, append, force, FALSE);
        }
    }
    if (argc >= 2 && (strcmp(argv[1], "-c") == 0 || strcmp(argv[1], "--create") == 0 || strcmp(argv[1], "--run") == 0 ||
                      strcmp(argv[1], "--capture") == 0)) {
        gboolean open_note = FALSE;
        gboolean append = FALSE, force = FALSE, quiet = FALSE;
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
                if ((strcmp(argv[index], "-c") == 0 || strcmp(argv[index], "--create") == 0) && title == NULL && index + 1 < argc)
                    title = argv[++index];
                else if (strcmp(argv[index], "--run") == 0 && capture == NULL && index + 1 < argc)
                    capture = g_strdup(argv[++index]);
                else if (strcmp(argv[index], "--open") == 0 && !open_note)
                    open_note = TRUE;
                else if (strcmp(argv[index], "--append") == 0 && !append)
                    append = TRUE;
                else if (strcmp(argv[index], "--force") == 0 && !force)
                    force = TRUE;
                else if ((strcmp(argv[index], "-q") == 0 || strcmp(argv[index], "--quiet") == 0) && !quiet)
                    quiet = TRUE;
                else { invalid = TRUE; break; }
            }
        }
        if (invalid || (title == NULL && capture == NULL) ||
            (append && force) || ((append || force) && (title == NULL || capture == NULL)) ||
            (quiet && capture == NULL) ||
            (title != NULL && !valid_note_name(title)) ||
            (capture != NULL && strspn(capture, " \t\r\n") == strlen(capture))) {
            fprintf(stderr, "Uso: fnote --run COMANDO [-c NOMBRE] [--open] [--append | --force] [-q]\n");
            g_free(capture);
            return 2;
        }
        result = capture != NULL ? capture_command(capture, title, open_note, append, force, quiet) : create_named_note(title, TRUE);
        g_free(capture);
        return result;
    }
    if (argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
        puts("Uso: fnote | fnote -c NOMBRE | fnote -e NOMBRE|N | fnote -i NOMBRE|N");
        puts("     fnote -l | fnote -f TEXTO | fnote -rm NOMBRE|N [-y]");
        puts("     fnote --run COMANDO [-c NOMBRE] [--open] [--append | --force] [-q]");
        puts("     COMANDO 2>&1 | fnote [-c NOMBRE] [--open] [--append | --force]");
        puts("  -e abre una nota; -i muestra su contenido; -rm elimina una nota");
        puts("  --open abre la captura; --append añade; --force reemplaza; -q silencia --run");
        puts("  -c, --create; -e, --edit; -i, --info; -l, --list; -f, --find; -rm, --remove; -y, --yes; -q, --quiet");
        puts("  --capture [--open] --command COMANDO | --capture [--open] -- ARGUMENTOS...");
        return 0;
    }
    if (argc != 1 && !listing && !opening && !inspecting && !removing && !searching) {
        fprintf(stderr, "fnote: argumentos inválidos; usa fnote --help\n");
        return 2;
    }
    if (searching && (argv[2][0] == '\0' || !g_utf8_validate(argv[2], -1, NULL) ||
                      strchr(argv[2], '\n') != NULL || strchr(argv[2], '\r') != NULL)) {
        fprintf(stderr, "fnote: el texto de búsqueda debe ser UTF-8 y no estar vacío ni contener saltos de línea\n");
        return 2;
    }
    cwd = g_get_current_dir();
    base = fnote_base_directory();
    if (listing || opening || inspecting || removing || searching) {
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
            for (guint index = 0; index < notes->len; index++) {
                const char *note_path = g_ptr_array_index(notes, index);
                gint64 timestamp;
                char *name = fnote_note_name(note_path, &timestamp);
                GDateTime *date;
                char *formatted, *seconds;
                if (timestamp == 0) {
                    struct stat file_status;
                    if (g_stat(note_path, &file_status) == 0) timestamp = (gint64)file_status.st_mtime * 1000;
                }
                date = timestamp > 0 ? g_date_time_new_from_unix_local(timestamp / 1000) : NULL;
                seconds = date != NULL ? g_date_time_format(date, "%Y-%m-%d %H:%M:%S") : NULL;
                formatted = seconds != NULL ? g_strdup_printf("%s.%03" G_GINT64_FORMAT, seconds, timestamp % 1000) : g_strdup("fecha desconocida");
                printf("%u  %s  %s\n", index + 1, name, formatted);
                if (date != NULL) g_date_time_unref(date);
                g_free(seconds);
                g_free(formatted);
                g_free(name);
            }
            result = 0;
            goto done;
        }
        if (searching) {
            result = search_notes(notes, cwd, argv[2]);
            goto done;
        }
        path = find_note(notes, argv[2]);
        if (path == NULL) {
            fprintf(stderr, "fnote: nota no encontrada\n");
            goto done;
        }
        if (inspecting) {
            char *text = fnote_read(path, cwd, &error);
            if (text == NULL) fprintf(stderr, "fnote: %s\n", error->message);
            else { fputs(text, stdout); g_free(text); result = 0; }
            goto done;
        }
        if (removing) {
            if (argc != 4) {
                char answer[32];
                guint versions = 0;
                char *end = NULL;
                g_ascii_strtoull(argv[2], &end, 10);
                if (!g_ascii_isdigit(argv[2][0]) || *end != '\0') find_note_by_name(notes, argv[2], &versions);
                if (!isatty(STDIN_FILENO)) {
                    fprintf(stderr, "fnote: se necesita una terminal para confirmar; usa -y\n");
                    goto done;
                }
                if (versions > 1) fprintf(stderr, "Hay %u versiones; se eliminará la más reciente.\n", versions);
                fprintf(stderr, "¿Eliminar '%s'? [s/N] ", path);
                fflush(stderr);
                if (fgets(answer, sizeof(answer), stdin) == NULL ||
                    (answer[0] != 's' && answer[0] != 'S')) goto done;
            }
            if (g_unlink(path) != 0) perror("fnote: no se pudo eliminar la nota");
            else result = 0;
            goto done;
        }
    }
    if (path != NULL) {
        result = open_saved_note(cwd, path) ? 0 : 1;
        goto done;
    }
    if (nieves_instance_available()) {
        if (open_graphical(cwd, path, FALSE)) result = 0;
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