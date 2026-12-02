#define _GNU_SOURCE

#include "shell/visits.h"

#include <gio/gio.h>
#include <gio/gdesktopappinfo.h>
#include <glib.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <termios.h>
#include <unistd.h>

static GPtrArray *last_listing;

static char *visit_path(void)
{
    return g_build_filename(g_get_user_state_dir(), "nieves-terminal", "directories", NULL);
}

static int write_record(int descriptor, const char *record)
{
    size_t remaining = strlen(record);
    while (remaining > 0) {
        ssize_t written = write(descriptor, record, remaining);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) {
            if (written == 0) errno = EIO;
            return 0;
        }
        record += written;
        remaining -= (size_t)written;
    }
    return 1;
}

static int visit_prune(time_t now)
{
    char *path = visit_path();
    int descriptor = open(path, O_RDWR | O_NOFOLLOW | O_CLOEXEC);
    FILE *file;
    char *line = NULL;
    size_t capacity = 0;
    ssize_t length;
    off_t offset = 0;
    gboolean removed = FALSE;
    int result = 0;

    g_free(path);
    if (descriptor < 0) {
        if (errno == ENOENT) return 0;
        fprintf(stderr, "z: no se pudo limpiar el historial: %s\n", strerror(errno));
        return 1;
    }
    file = fdopen(descriptor, "r");
    if (file == NULL || flock(descriptor, LOCK_EX) != 0) {
        fprintf(stderr, "z: no se pudo bloquear el historial: %s\n", strerror(errno));
        if (file != NULL) fclose(file); else close(descriptor);
        return 1;
    }
    while ((length = getline(&line, &capacity, file)) >= 0) {
        char *end;
        gint64 timestamp;
        errno = 0;
        timestamp = g_ascii_strtoll(line, &end, 10);
        if (errno != ERANGE && end != line && *end == ' ' && timestamp >= 0 &&
            timestamp <= now && now - timestamp > 24 * 60 * 60) {
            removed = TRUE;
            continue;
        }
        if (removed) {
            ssize_t written = 0;
            while (written < length) {
                ssize_t count = pwrite(descriptor, line + written, (size_t)(length - written), offset + written);
                if (count < 0 && errno == EINTR) continue;
                if (count <= 0) {
                    if (count == 0) errno = EIO;
                    result = 1;
                    break;
                }
                written += count;
            }
            if (result != 0) break;
        }
        offset += length;
    }
    if (ferror(file)) result = 1;
    if (result == 0 && removed && ftruncate(descriptor, offset) != 0) result = 1;
    if (result != 0) fprintf(stderr, "z: no se pudo limpiar el historial: %s\n", strerror(errno));
    free(line);
    fclose(file);
    return result;
}

void shell_visit_record(void)
{
    g_autofree char *directory = g_get_current_dir();
    shell_visit_record_path(directory);
}

void shell_visit_record_path(const char *directory)
{
    char *path = visit_path();
    char *parent = g_path_get_dirname(path);
    char *encoded = g_base64_encode((const guchar *)directory, strlen(directory));
    char *record = g_strdup_printf("%lld %s\n", (long long)time(NULL), encoded);
    int descriptor = -1;

    if (g_mkdir_with_parents(parent, 0700) == 0)
        descriptor = open(path, O_WRONLY | O_APPEND | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (descriptor < 0 || fchmod(descriptor, 0600) != 0 || flock(descriptor, LOCK_EX) != 0 ||
        !write_record(descriptor, record))
        fprintf(stderr, "z: no se pudo guardar la visita: %s\n", strerror(errno));
    if (descriptor >= 0) close(descriptor);
    g_free(record);
    g_free(encoded);
    g_free(parent);
    g_free(path);
}

static int visit_compare(gconstpointer first, gconstpointer second, gpointer data)
{
    GHashTable *counts = data;
    const char *first_path = *(char *const *)first;
    const char *second_path = *(char *const *)second;
    guint first_count = GPOINTER_TO_UINT(g_hash_table_lookup(counts, first_path));
    guint second_count = GPOINTER_TO_UINT(g_hash_table_lookup(counts, second_path));
    if (first_count != second_count) return first_count > second_count ? -1 : 1;
    return strcmp(first_path, second_path);
}

static int visit_matches(const char *path, const char *query)
{
    while (*path != '\0' && *query != '\0') {
        if (g_ascii_tolower(*path) == g_ascii_tolower(*query)) query++;
        path++;
    }
    return *query == '\0';
}

static int visit_open_number(GPtrArray *paths, guint number)
{
    const char *directory;
    if (number == 0 || number > paths->len) {
        fprintf(stderr, "z: número fuera de la lista (1-%u)\n", paths->len);
        return 1;
    }
    directory = g_ptr_array_index(paths, number - 1);
    if (chdir(directory) != 0) {
        fprintf(stderr, "z: no se pudo abrir '%s': %s\n", directory, strerror(errno));
        return 1;
    }
    printf("%s\n", directory);
    shell_visit_record();
    return 0;
}

static int visit_open_folder(const char *directory, char **message)
{
    g_autoptr(GFile) folder = g_file_new_for_path(directory);
    g_autofree char *uri = g_file_get_uri(folder);
    g_autoptr(GAppInfo) manager = g_app_info_get_default_for_type("inode/directory", FALSE);
    g_autoptr(GError) error = NULL;
    GList uris = { .data = uri };
    if (!G_IS_DESKTOP_APP_INFO(manager)) {
        *message = g_strdup("z: no hay un administrador de archivos predeterminado disponible");
        return 1;
    }
    if (!g_desktop_app_info_launch_uris_as_manager(G_DESKTOP_APP_INFO(manager), &uris, NULL,
            G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, &error)) {
        *message = g_strdup_printf("z: no se pudo abrir el administrador de archivos: %s", error ? error->message : "error desconocido");
        return 1;
    }
    return 0;
}

static int visit_key(int timeout)
{
    struct pollfd input = {STDIN_FILENO, POLLIN, 0};
    unsigned char key;
    return poll(&input, 1, timeout) > 0 && read(STDIN_FILENO, &key, 1) == 1 ? key : -1;
}

static void visit_print_line(const char *text, guint width, gboolean selected)
{
    g_autofree char *display = g_utf8_make_valid(text, -1);
    guint occupied = 0;
    if (selected) fputs("\033[7m", stdout);
    for (const char *position = display; *position; position = g_utf8_next_char(position)) {
        gunichar character = g_utf8_get_char(position);
        guint cells;
        if (g_unichar_iscntrl(character)) character = '?';
        cells = g_unichar_iszerowidth(character) || g_unichar_combining_class(character) ? 0 :
                g_unichar_iswide(character) ? 2 : 1;
        if (occupied + cells > width) break;
        char encoded[7];
        int length = g_unichar_to_utf8(character, encoded);
        fwrite(encoded, 1, (size_t)length, stdout);
        occupied += cells;
    }
    if (selected) fputs("\033[0m", stdout);
}

static int visit_choose(GPtrArray *paths)
{
    struct termios original, mode;
    if (!paths->len) { puts("z: no hay directorios registrados"); return 0; }
    if (!isatty(STDOUT_FILENO) || tcgetattr(STDIN_FILENO, &original) != 0) {
        fputs("z --interactive: se necesita una terminal interactiva\n", stderr);
        return 1;
    }
    mode = original;
    mode.c_lflag &= ~(ICANON | ECHO | ISIG);
    mode.c_cc[VMIN] = 1;
    mode.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSANOW, &mode) != 0) { perror("z"); return 1; }
    guint selected = 0;
    guint offset = 0;
    guint selection = 0;
    int result = 0;
    g_autofree char *message = NULL;
    g_autoptr(GString) number = g_string_new(NULL);
    fputs("\033[?1049h\033[?25l", stdout);
    for (;;) {
        struct winsize size = {0};
        guint columns = 80, rows = 24;
        if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0) {
            if (size.ws_col) columns = size.ws_col;
            if (size.ws_row) rows = size.ws_row;
        }
        guint visible = rows > 2 ? rows - 2 : 1;
        if (selected < offset) offset = selected;
        if (selected - offset >= visible) offset = selected - visible + 1;
        g_autofree char *header = message ? g_strdup(message) :
            g_strdup_printf("Directorios visitados  %u/%u", selected + 1, paths->len);
        fputs("\033[H\033[2J", stdout);
        visit_print_line(header, columns, FALSE);
        fputs("\r\n", stdout);
        for (guint index = offset; index < paths->len && index - offset < visible; index++) {
            g_autofree char *display = g_filename_display_name(g_ptr_array_index(paths, index));
            g_autofree char *row = g_strdup_printf("%c %u  %s", index == selected ? '>' : ' ', index + 1, display);
            visit_print_line(row, columns, index == selected);
            fputs("\r\n", stdout);
        }
        g_autofree char *footer = number->len ?
            g_strdup_printf("Número: %s · Enter ir · Backspace borrar · q/Esc salir", number->str) :
            g_strdup("↑/↓ seleccionar · Enter abrir · número + Enter ir · q/Esc salir");
        visit_print_line(footer, columns, FALSE);
        fflush(stdout);
        int key = visit_key(-1);
        if (key == '\r' || key == '\n') {
            g_clear_pointer(&message, g_free);
            if (number->len) {
                char *end;
                errno = 0;
                guint64 value = g_ascii_strtoull(number->str, &end, 10);
                if (errno == ERANGE || *end != '\0' || value == 0 || value > paths->len) {
                    message = g_strdup_printf("z: número fuera de la lista (1-%u)", paths->len);
                    continue;
                }
                selection = (guint)value;
                break;
            }
            result = visit_open_folder(g_ptr_array_index(paths, selected), &message);
            continue;
        }
        if (key < 0 || key == 3 || key == 4 || key == 'q' || key == 'Q') break;
        if (key >= '0' && key <= '9') {
            g_string_append_c(number, (char)key);
            g_clear_pointer(&message, g_free);
            continue;
        }
        if ((key == 127 || key == 8) && number->len) {
            g_string_truncate(number, number->len - 1);
            g_clear_pointer(&message, g_free);
            continue;
        }
        if (key != 27) continue;
        int prefix = visit_key(100);
        if (prefix != '[' && prefix != 'O') break;
        int arrow = visit_key(100);
        if (arrow == 'B' && selected + 1 < paths->len) selected++;
        if (arrow == 'A' && selected > 0) selected--;
    }
    fputs("\033[?25h\033[?1049l", stdout); fflush(stdout);
    if (tcsetattr(STDIN_FILENO, TCSANOW, &original) != 0) { perror("z"); return 1; }
    if (selection) return visit_open_number(paths, selection);
    if (message != NULL) fprintf(stderr, "%s\n", message);
    return result;
}

int shell_visit_run(int argc, char **argv)
{
    char *path;
    FILE *file;
    int descriptor;
    GHashTable *counts;
    GPtrArray *paths;
    char *line = NULL;
    size_t capacity = 0;
    time_t now = time(NULL);
    gint64 interval = G_MAXINT64;
    const char *query = NULL;
    const char *argument = NULL;
    guint selection = 0;
    gboolean list = TRUE;
    gboolean interactive = (argc == 1 && isatty(STDIN_FILENO) && isatty(STDOUT_FILENO)) ||
                           (argc == 2 && !strcmp(argv[1], "--interactive"));
    int result = 0;

    if (argc > 1 && strcmp(argv[1], "-o") == 0) {
        fprintf(stderr, "z: opción retirada '-o'; usa 'z N'\n");
        return 2;
    }
    if (now == (time_t)-1) {
        fprintf(stderr, "z: no se pudo obtener la hora actual\n");
        return 1;
    }
    if (visit_prune(now) != 0) return 1;
    if (argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
           puts("Uso: z [-l [tiempo]] | z tiempo | z texto | z número | z -- texto\n"
               "  z -l, z --list  Listar directorios por frecuencia\n"
             "  z 1h           Listar los visitados en la última hora (m, h, d, w)\n"
             "  z número       Cambiar al directorio de la última lista\n"
             "  z              Elegir con flechas y abrir con Enter (sin terminal: listar)\n"
             "  z --interactive  Solicitar el selector explícitamente\n"
             "  z texto        Saltar por coincidencia difusa\n"
             "  z -- texto     Buscar texto numérico o que empiece por '-'");
        return 0;
    }
    if (interactive) {
        list = FALSE;
    } else if (argc == 2 && (strcmp(argv[1], "-l") == 0 || strcmp(argv[1], "--list") == 0)) {
        argument = NULL;
    } else if (argc == 3 && (strcmp(argv[1], "-l") == 0 || strcmp(argv[1], "--list") == 0)) {
        argument = argv[2];
    } else if (argc == 3 && strcmp(argv[1], "--") == 0) {
        query = argv[2];
        list = FALSE;
    } else if (argc == 2) {
        argument = argv[1];
    } else if (argc != 1) {
        fprintf(stderr, "Uso: z [-l [tiempo]] | z tiempo | z texto | z número\n");
        return 2;
    }
    if (argument != NULL) {
        char *end;
        guint64 value;
        errno = 0;
        value = g_ascii_strtoull(argument, &end, 10);
        if (g_ascii_isdigit(argument[0]) && *end == '\0') {
            if (argc == 3 && (strcmp(argv[1], "-l") == 0 || strcmp(argv[1], "--list") == 0)) {
                fprintf(stderr, "z: indica un intervalo como 1h o 30m\n");
                return 2;
            }
            if (errno == ERANGE || value == 0 || value > G_MAXUINT) {
                fprintf(stderr, "z: el número debe ser un entero positivo\n");
                return 2;
            }
            selection = (guint)value;
            list = FALSE;
        } else if (list && g_ascii_isdigit(argument[0]) && *end != '\0' && end[1] == '\0' &&
                   strchr("mhdw", *end) != NULL) {
            gint64 factor = *end == 'm' ? 60 : *end == 'h' ? 3600 : *end == 'd' ? 86400 : 604800;
            if (errno == ERANGE || value == 0 || value > G_MAXINT64 / (guint64)factor) {
                fprintf(stderr, "z: intervalo inválido\n");
                return 2;
            }
            interval = (gint64)value * factor;
        } else if (argc == 3 || argument[0] == '-') {
            fprintf(stderr, "z: opción o argumento inválido; usa z -h\n");
            return 2;
        } else {
            query = argument;
            list = FALSE;
        }
    }
    if (query != NULL && query[0] == '\0') {
        fprintf(stderr, "z: la búsqueda no puede estar vacía\n");
        return 2;
    }
    if (selection != 0 && last_listing != NULL && selection > last_listing->len)
        return visit_open_number(last_listing, selection);
    if (list || interactive) {
        if (last_listing != NULL) g_ptr_array_free(last_listing, TRUE);
        last_listing = g_ptr_array_new_with_free_func(g_free);
    }
    path = visit_path();
    descriptor = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    g_free(path);
    if (descriptor < 0) {
        if (errno == ENOENT && (list || interactive)) {
            puts("z: no hay directorios registrados");
            return 0;
        }
        fprintf(stderr, "z: no hay historial disponible\n");
        return 1;
    }
    file = fdopen(descriptor, "r");
    if (file == NULL || flock(descriptor, LOCK_SH) != 0) {
        if (file != NULL) fclose(file); else close(descriptor);
        fprintf(stderr, "z: no se pudo leer el historial\n");
        return 1;
    }
    counts = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    while (getline(&line, &capacity, file) >= 0) {
        char *end;
        gint64 timestamp = g_ascii_strtoll(line, &end, 10);
        gsize length;
        guchar *decoded;
        guint count;
        if (end == line || *end != ' ' || timestamp < 0 || timestamp > now || now - timestamp > interval) continue;
        g_strchomp(++end);
        decoded = g_base64_decode(end, &length);
        if (length == 0 || decoded[0] != '/' || memchr(decoded, '\0', length) != NULL) {
            g_free(decoded);
            continue;
        }
        decoded = g_realloc(decoded, length + 1);
        decoded[length] = '\0';
        count = GPOINTER_TO_UINT(g_hash_table_lookup(counts, decoded));
        g_hash_table_replace(counts, decoded, GUINT_TO_POINTER(count == G_MAXUINT ? count : count + 1));
    }
    free(line);
    fclose(file);
    paths = g_ptr_array_new();
    GHashTableIter iterator;
    gpointer key;
    g_hash_table_iter_init(&iterator, counts);
    while (g_hash_table_iter_next(&iterator, &key, NULL)) g_ptr_array_add(paths, key);
    g_ptr_array_sort_with_data(paths, visit_compare, counts);
    if (interactive) {
        for (guint index = 0; index < paths->len; index++)
            g_ptr_array_add(last_listing, g_strdup(g_ptr_array_index(paths, index)));
        result = visit_choose(paths);
    } else if (list) {
        for (guint index = 0; index < paths->len; index++) {
            const char *directory = g_ptr_array_index(paths, index);
            guint count = GPOINTER_TO_UINT(g_hash_table_lookup(counts, directory));
            g_ptr_array_add(last_listing, g_strdup(directory));
            printf("%u  (%u visita%s)  %s\n", index + 1, count, count == 1 ? "" : "s", directory);
        }
        if (paths->len == 0) puts("z: no hay directorios registrados en ese intervalo");
    } else if (selection != 0) {
        if (last_listing != NULL &&
            !g_hash_table_contains(counts, g_ptr_array_index(last_listing, selection - 1))) {
            fprintf(stderr, "z: la entrada ya no está en el historial vigente\n");
            result = 1;
        } else {
            result = visit_open_number(last_listing != NULL ? last_listing : paths, selection);
        }
    } else {
        result = 1;
        for (guint index = 0; index < paths->len; index++) {
            const char *directory = g_ptr_array_index(paths, index);
            if (visit_matches(directory, query) && chdir(directory) == 0) {
                printf("%s\n", directory);
                shell_visit_record();
                result = 0;
                break;
            }
        }
        if (result != 0) fprintf(stderr, "z: no se encontró un directorio para '%s'\n", query);
    }
    g_ptr_array_free(paths, TRUE);
    g_hash_table_destroy(counts);
    return result;
}