#define _POSIX_C_SOURCE 200809L

#include "shell/commands.h"
#include "shell/aliases.h"
#include "shell/visits.h"

#include "cmd.h"

#include <glib.h>
#include <ctype.h>
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#define PATH_BUFFER_SIZE 4096
#define LS_COLORS_BUFFER_SIZE 1024

static void ls_color_overrides(const Theme *theme, char *buffer, size_t capacity)
{
    const struct {
        const char *indicator;
        const char *color;
    } rules[] = {
        {"fi", theme->ls_file_color},
        {"di", theme->ls_directory_color},
        {"ln", theme->ls_symlink_color},
        {"or", theme->ls_broken_symlink_color},
        {"ex", theme->ls_executable_color},
        {"*.gz", theme->ls_archive_color},
        {"*.tgz", theme->ls_archive_color},
        {"*.tar", theme->ls_archive_color},
        {"*.zip", theme->ls_archive_color},
        {"*.xz", theme->ls_archive_color},
        {"*.bz2", theme->ls_archive_color},
        {"*.zst", theme->ls_archive_color},
        {"*.7z", theme->ls_archive_color},
        {"*.rar", theme->ls_archive_color},
        {"*.old", theme->ls_old_color}
    };
    size_t index;
    size_t length = 0;

    buffer[0] = '\0';
    for (index = 0; index < sizeof(rules) / sizeof(rules[0]); index++) {
        int written;

        if (rules[index].color[0] == '\0') {
            continue;
        }
        written = snprintf(buffer + length, capacity - length, "%s%s=%s%s",
                           length == 0 ? "" : ":", rules[index].indicator,
                           theme->ls_bold ? "01;" : "00;", theme_ansi_code(rules[index].color));
        if (written < 0 || (size_t)written >= capacity - length) {
            buffer[0] = '\0';
            return;
        }
        length += (size_t)written;
    }
}

static void apply_ls_colors(const char *overrides)
{
    const char *current = getenv("LS_COLORS");
    char *combined;
    size_t length;

    if (overrides[0] == '\0') {
        return;
    }
    length = (current != NULL ? strlen(current) + 1 : 0) + strlen(overrides) + 1;
    combined = malloc(length);
    if (combined == NULL) {
        perror("LS_COLORS");
        return;
    }
    snprintf(combined, length, "%s%s%s", current != NULL ? current : "",
             current != NULL && current[0] != '\0' ? ":" : "", overrides);
    if (setenv("LS_COLORS", combined, 1) != 0) {
        perror("LS_COLORS");
    }
    free(combined);
}

static int change_directory(int argc, char **argv)
{
    const char *path = argc < 2 ? getenv("HOME") : argv[1];

    if (path == NULL || path[0] == '\0') {
        fprintf(stderr, "cd: no se encontró el directorio HOME\n");
        return 1;
    }
    if (chdir(path) != 0) {
        perror("cd");
        return 1;
    }
    return 0;
}

static int notify_image_visibility(const char *socket_path, pid_t process, int visible);

static volatile sig_atomic_t forwarded_child = 0;
static volatile sig_atomic_t forwarded_interrupt = 0;

static void forward_interrupt(int signal_number)
{
    forwarded_interrupt = 1;
    if (forwarded_child > 0) kill((pid_t)forwarded_child, signal_number);
}

static int run_external_command(const char *command, const Theme *theme, pid_t *hidden_child, int *term_signal)
{
    static const char bash_wrapper[] =
        "shopt -s expand_aliases; "
        "if source \"$1\"; then "
        "if [ -n \"$3\" ]; then export LS_COLORS=\"${LS_COLORS:+$LS_COLORS:}$3\"; fi; "
        "eval \"$2\"; "
        "else "
        "status=$?; "
        "printf 'Nieves: no se pudo cargar %s (código %d); se usará /bin/sh\\n' \"$1\" \"$status\" >&2; "
        "if [ -n \"$3\" ]; then export LS_COLORS=\"${LS_COLORS:+$LS_COLORS:}$3\"; fi; "
        "exec /bin/sh -c \"$2\"; "
        "fi";
    struct sigaction ignore_interrupt;
    struct sigaction previous_interrupt;
    const char *home = getenv("HOME");
    char bashrc_path[PATH_BUFFER_SIZE];
    char ls_overrides[LS_COLORS_BUFFER_SIZE];
    int bashrc_path_length = home != NULL
        ? snprintf(bashrc_path, sizeof(bashrc_path), "%s/.bashrc_nt", home)
        : -1;
    int use_bashrc = bashrc_path_length >= 0 &&
        (size_t)bashrc_path_length < sizeof(bashrc_path) &&
        access(bashrc_path, R_OK) == 0 && access("/bin/bash", X_OK) == 0;
    pid_t child;
    int status;

    *hidden_child = 0;
    ls_color_overrides(theme, ls_overrides, sizeof(ls_overrides));
    memset(&ignore_interrupt, 0, sizeof(ignore_interrupt));
    ignore_interrupt.sa_handler = getenv("NIEVES_FNOTE_FORWARD_INT") != NULL ? forward_interrupt : SIG_IGN;
    sigemptyset(&ignore_interrupt.sa_mask);
    forwarded_interrupt = 0;
    sigaction(SIGINT, &ignore_interrupt, &previous_interrupt);
    child = fork();

    if (child < 0) {
        sigaction(SIGINT, &previous_interrupt, NULL);
        perror("fork");
        return 1;
    }
    if (child == 0) {
        struct sigaction default_interrupt;
        memset(&default_interrupt, 0, sizeof(default_interrupt));
        default_interrupt.sa_handler = SIG_DFL;
        sigemptyset(&default_interrupt.sa_mask);
        sigaction(SIGINT, &default_interrupt, NULL);
        if (use_bashrc) {
            execl("/bin/bash", "bash", "--noprofile", "--norc", "-i", "-c",
                  bash_wrapper, "nieves-bash", bashrc_path, command, ls_overrides, (char *)NULL);
            perror("/bin/bash");
        }
        apply_ls_colors(ls_overrides);
        execl("/bin/sh", "sh", "-c", command, (char *)NULL);
        perror("/bin/sh");
        _exit(127);
    }

    forwarded_child = child;
    if (forwarded_interrupt) kill(child, SIGINT);

    if (isatty(STDOUT_FILENO) && notify_image_visibility(getenv("NIEVES_IMAGE_SOCKET"), child, 0))
        *hidden_child = child;
    while (waitpid(child, &status, 0) < 0) {
        if (errno != EINTR) {
            perror("waitpid");
            sigaction(SIGINT, &previous_interrupt, NULL);
            return 1;
        }
    }
    sigaction(SIGINT, &previous_interrupt, NULL);
    forwarded_child = 0;
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        *term_signal = WTERMSIG(status);
        return 128 + *term_signal;
    }
    return 1;
}

int shell_execute_external(const char *line, const Theme *theme)
{
    char *expanded = NULL;
    pid_t hidden_child = 0;
    int term_signal = 0, status;
    if (!shell_alias_expand(line, &expanded)) {
        g_free(expanded);
        return 1;
    }
    status = run_external_command(expanded, theme, &hidden_child, &term_signal);
    if (hidden_child != 0) notify_image_visibility(getenv("NIEVES_IMAGE_SOCKET"), hidden_child, 1);
    g_free(expanded);
    return status;
}

static void notify_profile_changed(const char *name, int refresh_only)
{
    const char *socket_path = getenv("NIEVES_IMAGE_SOCKET");
    struct sockaddr_un address = {0};
    char request[96];
    int descriptor;

    if (socket_path == NULL || socket_path[0] == '\0') return;
    if (strlen(socket_path) >= sizeof(address.sun_path)) {
        fprintf(stderr, "Nieves: no se pudo actualizar la ventana.\n");
        return;
    }
    descriptor = socket(AF_UNIX, SOCK_DGRAM, 0);
    address.sun_family = AF_UNIX;
    snprintf(address.sun_path, sizeof(address.sun_path), "%s", socket_path);
    snprintf(request, sizeof(request), refresh_only ? "PROFILE_REFRESH %s" : "PROFILE_%s", name);
    if (descriptor < 0 || sendto(descriptor, request, strlen(request) + 1, MSG_DONTWAIT,
                                 (struct sockaddr *)&address, sizeof(address)) < 0) {
        fprintf(stderr, "Nieves: no se pudo actualizar la ventana; el perfil se guardó para la próxima.\n");
    }
    if (descriptor >= 0) close(descriptor);
}

static int create_profile(const char *name, Theme *theme)
{
    const char *socket_path = getenv("NIEVES_IMAGE_SOCKET");
    int saved = 0;
    if (socket_path != NULL && *socket_path != '\0') {
        struct sockaddr_un destination = {0}, local = {0};
        struct pollfd input = {0};
        char *request = g_strconcat("PROFILE_CREATE ", name, NULL);
        int descriptor = -1;
        if (strlen(socket_path) < sizeof(destination.sun_path) && strlen(request) < 4096) {
            descriptor = socket(AF_UNIX, SOCK_DGRAM, 0);
            local.sun_family = AF_UNIX;
            destination.sun_family = AF_UNIX;
            snprintf(destination.sun_path, sizeof(destination.sun_path), "%s", socket_path);
            if (descriptor >= 0 && bind(descriptor, (struct sockaddr *)&local, offsetof(struct sockaddr_un, sun_path)) == 0 &&
                connect(descriptor, (struct sockaddr *)&destination, sizeof(destination)) == 0 &&
                send(descriptor, request, strlen(request), MSG_DONTWAIT) == (ssize_t)strlen(request)) {
                input.fd = descriptor;
                input.events = POLLIN;
                if (poll(&input, 1, 2000) <= 0 || recv(descriptor, &saved, sizeof(saved), 0) != sizeof(saved)) saved = 0;
            }
        }
        if (descriptor >= 0) close(descriptor);
        g_free(request);
        if (saved == 1 && theme_activate_profile(name)) {
            theme_load(theme, "theme.conf");
            return 0;
        }
        fprintf(stderr, saved == 2 ? "profile: perfil creado, pero no se pudo seleccionar\n" :
                                   "profile: no se pudo crear el perfil en la ventana\n");
        return 1;
    }
    if (!theme_save_profile(theme, name)) return 1;
    if (!theme_select_profile(name)) {
        fprintf(stderr, "profile: perfil creado, pero no se pudo seleccionar\n");
        return 1;
    }
    theme_load(theme, "theme.conf");
    return 0;
}

static int edit_profile(const char *name, Theme *theme, int *term_signal)
{
    const char *editor = getenv("VISUAL");
    char *path = theme_profile_edit_path(name), **arguments = NULL;
    char *quoted;
    GString *command;
    GError *error = NULL;
    pid_t hidden_child = 0;
    int count = 0, result;
    if (path == NULL) return 1;
    if (editor == NULL || *editor == '\0') editor = getenv("EDITOR");
    if (editor == NULL || *editor == '\0') editor = "vi";
    if (!g_shell_parse_argv(editor, &count, &arguments, &error) || count == 0) {
        fprintf(stderr, "profile: editor inválido: %s\n", error != NULL ? error->message : editor);
        g_clear_error(&error);
        free(path);
        return 1;
    }
    command = g_string_new(NULL);
    for (int index = 0; index < count; index++) {
        quoted = g_shell_quote(arguments[index]);
        if (index != 0) g_string_append_c(command, ' ');
        g_string_append(command, quoted);
        g_free(quoted);
    }
    quoted = g_shell_quote(path);
    g_string_append_c(command, ' ');
    g_string_append(command, quoted);
    result = run_external_command(command->str, theme, &hidden_child, term_signal);
    if (hidden_child != 0) notify_image_visibility(getenv("NIEVES_IMAGE_SOCKET"), hidden_child, 1);
    if (result == 0) {
        if (g_strcmp0(getenv("NIEVES_PROFILE"), name) == 0) {
            if (theme_activate_profile(name)) theme_load(theme, "theme.conf");
            else result = 1;
        }
        if (result == 0) notify_profile_changed(name, 1);
    }
    g_free(quoted);
    g_string_free(command, TRUE);
    g_strfreev(arguments);
    free(path);
    return result;
}

static int reload_terminal(void)
{
    const char *socket_path = getenv("NIEVES_IMAGE_SOCKET");
    struct sockaddr_un destination = {0}, local = {0};
    struct pollfd input = {0};
    int descriptor = -1, result = 0;
    if (socket_path == NULL || socket_path[0] == '\0' || strlen(socket_path) >= sizeof(destination.sun_path)) {
        fprintf(stderr, "reload: disponible solo dentro de Nieves Terminal\n");
        return 1;
    }
    descriptor = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (descriptor < 0) goto done;
    local.sun_family = AF_UNIX;
    destination.sun_family = AF_UNIX;
    snprintf(destination.sun_path, sizeof(destination.sun_path), "%s", socket_path);
    if (bind(descriptor, (struct sockaddr *)&local, offsetof(struct sockaddr_un, sun_path)) != 0 ||
        connect(descriptor, (struct sockaddr *)&destination, sizeof(destination)) != 0 ||
        send(descriptor, "RELOAD", sizeof("RELOAD") - 1, MSG_DONTWAIT) != sizeof("RELOAD") - 1) goto done;
    input.fd = descriptor;
    input.events = POLLIN;
    if (poll(&input, 1, 2000) <= 0 || recv(descriptor, &result, sizeof(result), 0) != sizeof(result)) result = 0;
done:
    if (descriptor >= 0) close(descriptor);
    if (result != 1) fprintf(stderr, "reload: no se pudo reiniciar; cierra otras pestañas y procesos activos\n");
    return result == 1 ? 0 : 1;
}

static int notify_image_visibility(const char *socket_path, pid_t process, int visible)
{
    struct sockaddr_un address = {0};
    char request[80];
    int descriptor;
    int sent;

    if (socket_path == NULL || socket_path[0] == '\0' ||
        strlen(socket_path) >= sizeof(address.sun_path)) return 0;
    descriptor = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (descriptor < 0) return 0;
    address.sun_family = AF_UNIX;
    snprintf(address.sun_path, sizeof(address.sun_path), "%s", socket_path);
    snprintf(request, sizeof(request), "IMAGE_%s_%ld", visible ? "SHOW" : "HIDE", (long)process);
    sent = sendto(descriptor, request, strlen(request) + 1, MSG_DONTWAIT,
                  (struct sockaddr *)&address, sizeof(address)) >= 0;
    close(descriptor);
    return sent;
}

static int has_shell_operator(const char *text)
{
    char quote = '\0';
    for (const char *cursor = text; *cursor != '\0'; cursor++) {
        if (*cursor == '\\' && quote != '\'' && cursor[1] != '\0') {
            cursor++;
        } else if (quote != '\0') {
            if (*cursor == quote) quote = '\0';
        } else if (*cursor == '\'' || *cursor == '"') quote = *cursor;
        else if (strchr("|<>;&", *cursor) != NULL) return 1;
    }
    return 0;
}

int shell_command_execute(char *line, Theme *theme, int *exit_status, int *term_signal)
{
    char **arguments = NULL;
    char *command = NULL;
    char *save_pointer = NULL;
    char *token;
    int argument_count = 0;
    int internal = 0;
    size_t index;

    *exit_status = -1;
    *term_signal = 0;
    if (!shell_alias_expand(line, &command)) {
        *exit_status = 1;
        g_free(command);
        return 1;
    }

    line = g_strdup(command);
    token = strtok_r(line, " \t\r\n", &save_pointer);
    if (token == NULL) {
        free(command);
        g_free(line);
        return 1;
    }
    for (index = 0; index < registry_completion_count(); index++) {
        if (strcmp(token, registry_completion_name(index)) == 0) {
            internal = 1;
            break;
        }
    }
    if (strcmp(token, "nt") == 0) {
        const char *remainder = g_strstrip(save_pointer);
        if (strcmp(remainder, "--reload") != 0 && strcmp(remainder, "-h") != 0 && strcmp(remainder, "--help") != 0)
            internal = 0;
    }
    if (has_shell_operator(command)) {
        char *executable = g_file_read_link("/proc/self/exe", NULL);
        if (executable != NULL) {
            char *quoted = g_shell_quote(executable);
            GString *wrapped = g_string_new(NULL);
            pid_t hidden_child = 0;
            for (index = 0; index < registry_completion_count(); index++) {
                const char *name = registry_completion_name(index);
                if (strcmp(name, "cd") == 0 || strcmp(name, "exit") == 0 || strcmp(name, "nt") == 0) continue;
                g_string_append_printf(wrapped, "command unalias %s 2>/dev/null || :\n", name);
                g_string_append_printf(wrapped, "%s() { %s --internal %s \"$@\"; }\n", name, quoted, name);
            }
            g_string_append(wrapped, command);
            *exit_status = run_external_command(wrapped->str, theme, &hidden_child, term_signal);
            if (hidden_child != 0) notify_image_visibility(getenv("NIEVES_IMAGE_SOCKET"), hidden_child, 1);
            g_string_free(wrapped, TRUE);
            g_free(quoted);
            g_free(executable);
        } else {
            fprintf(stderr, "Nieves: no se pudo localizar la shell para el comando compuesto\n");
            *exit_status = 1;
        }
        free(command);
        g_free(line);
        return 1;
    }
    if (!internal) {
        int is_clear = strcmp(token, "clear") == 0 &&
            strspn(save_pointer, " \t\r\n") == strlen(save_pointer);
        const char *image_socket = getenv("NIEVES_IMAGE_SOCKET");
        pid_t hidden_child = 0;
        int graphical = image_socket != NULL && image_socket[0] != '\0' && isatty(STDOUT_FILENO);
        int status;

        if (is_clear && graphical && isatty(STDIN_FILENO)) {
            status = fputs("\033[H\033[2J\033[3J", stdout) == EOF || fflush(stdout) == EOF;
        } else {
            status = run_external_command(command, theme, &hidden_child, term_signal);
        }

        if (is_clear && status == 0 && graphical) {
            static unsigned int sequence;

            if (!icat_clear_images(image_socket)) {
                printf("\033]2;NIEVES_CLEAR_%ld_%u\007", (long)getpid(), ++sequence);
                fflush(stdout);
            }
        }
        if (hidden_child != 0) notify_image_visibility(image_socket, hidden_child, 1);
        *exit_status = status;
        free(command);
        g_free(line);
        return 1;
    }
    {
        GError *error = NULL;

        if (!g_shell_parse_argv(command, &argument_count, &arguments, &error)) {
            *exit_status = 2;
            fprintf(stderr, "Nieves: argumentos no válidos: %s\n", error->message);
            g_error_free(error);
            free(command);
            g_free(line);
            return 1;
        }
    }
    {
        int help = registry_command_help(argument_count, arguments);
        if (help >= 0) {
            *exit_status = help;
            g_strfreev(arguments);
            free(command);
            g_free(line);
            return 1;
        }
    }
    if (strcmp(arguments[0], "exit") == 0) {
        g_strfreev(arguments);
        free(command);
        g_free(line);
        return 0;
    }
    if (strcmp(arguments[0], "reload") == 0 || strcmp(arguments[0], "nt") == 0) {
        if ((strcmp(arguments[0], "reload") == 0 && argument_count == 1) ||
            (strcmp(arguments[0], "nt") == 0 && argument_count == 2 && strcmp(arguments[1], "--reload") == 0))
            *exit_status = reload_terminal();
        else {
            fprintf(stderr, "Uso: reload | nt --reload\n");
            *exit_status = 2;
        }
        g_strfreev(arguments);
        free(command);
        g_free(line);
        return 1;
    }
    if (strcmp(arguments[0], "profile") == 0) {
        *exit_status = 0;
        if (argument_count == 2 && (strcmp(arguments[1], "-h") == 0 || strcmp(arguments[1], "--help") == 0)) {
            puts("Uso: profile -l | profile -c NOMBRE | profile -e NOMBRE | profile [-p] NOMBRE\n"
                 "  -l          Listar perfiles\n"
                 "  -c NOMBRE   Crear y seleccionar un perfil con la configuración actual\n"
                 "  -e NOMBRE   Editar un perfil guardado con VISUAL o EDITOR\n"
                 "  -p NOMBRE   Seleccionar un perfil existente");
        } else if (argument_count == 2 && strcmp(arguments[1], "-l") == 0) {
            puts("default");
            if (theme_config_profile_available()) puts("config");
            if (!theme_list_profiles()) *exit_status = 1;
        } else if (argument_count == 3 && strcmp(arguments[1], "-c") == 0) {
            *exit_status = create_profile(arguments[2], theme);
            if (*exit_status == 0) printf("Perfil creado y seleccionado: %s\n", arguments[2]);
        } else if (argument_count == 3 && strcmp(arguments[1], "-e") == 0) {
            *exit_status = edit_profile(arguments[2], theme, term_signal);
        } else if (argument_count == 2 && strcmp(arguments[1], "-d") == 0) {
            if (theme_select_profile("default")) {
                theme_load(theme, "theme.conf");
                notify_profile_changed("default", 0);
                puts("Perfil desactivado; seleccionado: default");
            } else *exit_status = 1;
        } else if (argument_count == 3 && strcmp(arguments[1], "-rm") == 0) {
            *exit_status = theme_delete_profile(arguments[2]) ? 0 : 1;
        } else if ((argument_count == 2 && arguments[1][0] != '-') ||
                   (argument_count == 3 && strcmp(arguments[1], "-p") == 0)) {
            const char *name = arguments[argument_count - 1];
            if (theme_select_profile(name)) {
                theme_load(theme, "theme.conf");
                notify_profile_changed(name, 0);
                printf("Perfil seleccionado: %s\n", name);
            } else *exit_status = 1;
        } else {
            fprintf(stderr, "Uso: profile -l | profile -c NOMBRE | profile -e NOMBRE | profile [-p] NOMBRE\n");
            *exit_status = 2;
        }
        fflush(stdout);
        g_strfreev(arguments);
        free(command);
        g_free(line);
        return 1;
    }
    if (strcmp(arguments[0], "cd") == 0 || strcmp(arguments[0], "icat") == 0 ||
        strcmp(arguments[0], "preview") == 0) {
        const char *path = command;
        int path_index = 1;

        path += strspn(path, " \t\r\n");
        path += strcspn(path, " \t\r\n");
        path += strspn(path, " \t\r\n");
        if (strcmp(arguments[0], "icat") == 0 || strcmp(arguments[0], "preview") == 0) {
            while (path_index < argument_count &&
                   (strcmp(arguments[path_index], "-w") == 0 || strcmp(arguments[path_index], "--width") == 0 ||
                    strcmp(arguments[path_index], "-h") == 0 || strcmp(arguments[path_index], "--height") == 0)) {
                for (int skipped = 0; skipped < 2 && path_index < argument_count; skipped++, path_index++) {
                    path += strcspn(path, " \t\r\n");
                    path += strspn(path, " \t\r\n");
                }
            }
            if (path_index < argument_count && strcmp(arguments[path_index], "--") == 0) {
                path += strcspn(path, " \t\r\n");
                path += strspn(path, " \t\r\n");
                path_index++;
            }
        }
        if (argument_count > path_index && path[0] == '~' &&
            (path[1] == '/' || path[1] == '\0' || isspace((unsigned char)path[1]))) {
            const char *home = getenv("HOME");

            if (home != NULL && home[0] != '\0') {
                char *expanded = arguments[path_index][1] == '/'
                    ? g_build_filename(home, arguments[path_index] + 2, NULL) : g_strdup(home);
                g_free(arguments[path_index]);
                arguments[path_index] = expanded;
            }
        }
    }
    if (strcmp(arguments[0], "cd") == 0) {
        *exit_status = change_directory(argument_count, arguments);
        if (*exit_status == 0 && argument_count == 2 && isatty(STDIN_FILENO)) shell_visit_record();
    } else if (strcmp(arguments[0], "z") == 0) {
        *exit_status = shell_visit_run(argument_count, arguments);
    } else {
        const char *image_socket = getenv("NIEVES_IMAGE_SOCKET");
        int image_hidden = strcmp(arguments[0], "mon") == 0 && isatty(STDOUT_FILENO) &&
            notify_image_visibility(image_socket, getpid(), 0);
        *exit_status = registry_run(argument_count, arguments, theme);
        if (image_hidden) notify_image_visibility(image_socket, getpid(), 1);
    }
    g_strfreev(arguments);
    free(command);
    g_free(line);
    return 1;
}
