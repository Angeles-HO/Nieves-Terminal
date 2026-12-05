#define _POSIX_C_SOURCE 200809L

#include "shell/commands.h"
#include "shell/aliases.h"
#include "shell/visits.h"

#include "cmd.h"
#include "instance_ipc.h"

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

static void fm_reset_interrupt(gpointer data)
{
    struct sigaction action = {0};
    (void)data;
    action.sa_handler = SIG_DFL;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, NULL);
}

static int run_fm(char **arguments)
{
    g_autofree char *exe = g_file_read_link("/proc/self/exe", NULL);
    if (!exe) return 1;
    g_autofree char *build = g_path_get_dirname(exe);
    g_autofree char *root = g_path_get_dirname(build);
    g_autofree char *script = g_build_filename(root, "modules", "fm", "fm", NULL);
    g_auto(GStrv) args = g_strdupv(arguments);
    g_free(args[0]);
    args[0] = g_strdup(script);
    g_auto(GStrv) env = g_environ_setenv(g_get_environ(), "NIEVES_FM_INTERNAL", "1", TRUE);
    g_autoptr(GError) error = NULL;
    g_autofree char *output = NULL;
    struct sigaction ignore_interrupt = {0}, previous_interrupt;
    gboolean spawned;
    int status;
    ignore_interrupt.sa_handler = SIG_IGN;
    sigemptyset(&ignore_interrupt.sa_mask);
    if (sigaction(SIGINT, &ignore_interrupt, &previous_interrupt) != 0) {
        perror("nex");
        return 1;
    }
    spawned = g_spawn_sync(NULL, args, env, G_SPAWN_CHILD_INHERITS_STDIN, fm_reset_interrupt, NULL,
                           &output, NULL, &status, &error);
    sigaction(SIGINT, &previous_interrupt, NULL);
    if (!spawned) {
        fprintf(stderr, "nex: %s\n", error->message);
        return 1;
    }
    g_auto(GStrv) records = g_strsplit(output, "\n", -1);
    for (guint index = 0; records[index]; index++) {
        char *space = strchr(records[index], ' ');
        if (!space) continue;
        *space++ = '\0';
        gsize length;
        g_autofree guchar *bytes = g_base64_decode(space, &length);
        if (!length || bytes[0] != '/' || memchr(bytes, 0, length)) continue;
        g_autofree char *path = g_strndup((char *)bytes, length);
        if (!strcmp(records[index], "visit")) shell_visit_record_path(path);
        else if (!strcmp(records[index], "pick")) puts(path);
        else if (!strcmp(records[index], "cd") && isatty(STDIN_FILENO) && isatty(STDOUT_FILENO) && chdir(path) != 0) {
            perror("nex"); return 1;
        }
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}

static int run_iav(int argument_count, char **arguments, const Theme *theme)
{
    g_autofree char *exe = g_file_read_link("/proc/self/exe", NULL);
    if (!exe) return 1;
    g_autofree char *build = g_path_get_dirname(exe);
    g_autofree char *root = g_path_get_dirname(build);
    g_autofree char *script = g_build_filename(root, "modules", "iav", "iav.py", NULL);
    g_auto(GStrv) args = g_new0(char *, argument_count + 3);
    args[0] = g_strdup("/usr/bin/python3");
    args[1] = g_strdup("-B");
    args[2] = g_strdup(script);
    for (int index = 1; index < argument_count; index++) args[index + 2] = g_strdup(arguments[index]);
    g_auto(GStrv) environment = g_get_environ();
    if (theme) {
        environment = g_environ_setenv(environment, "NIEVES_IAV_PROGRESS_COLOR", theme_ansi_code(theme->prompt_color), TRUE);
        environment = g_environ_setenv(environment, "NIEVES_IAV_TEXT_COLOR", theme_ansi_code(theme->terminal_foreground), TRUE);
    }
    g_autoptr(GError) error = NULL;
    int status;
    if (!g_spawn_sync(NULL, args, environment, G_SPAWN_CHILD_INHERITS_STDIN, NULL, NULL,
                      NULL, NULL, &status, &error)) {
        fprintf(stderr, "iav: %s\n", error->message);
        return 1;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : WIFSIGNALED(status) ? 128 + WTERMSIG(status) : 1;
}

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
    int path_index = argc > 1 && strcmp(argv[1], "--") == 0 ? 2 : 1;
    const char *path;

    if (argc > path_index + 1 || (argc > path_index && path_index == 1 && argv[path_index][0] == '-')) {
        fputs("Uso: cd [--] [DIRECTORIO]\n", stderr);
        return 2;
    }
    path = argc <= path_index ? getenv("HOME") : argv[path_index];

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
    char request[96];
    int descriptor;
    if (!nieves_instance_available()) return;
    snprintf(request, sizeof(request), refresh_only ? "PROFILE_REFRESH %s" : "PROFILE_%s", name);
    descriptor = nieves_instance_connect();
    if (descriptor < 0 || nieves_instance_send(descriptor, request, strlen(request) + 1, MSG_DONTWAIT, -1) < 0) {
        fprintf(stderr, "Nieves: no se pudo actualizar la ventana; el perfil se guardó para la próxima.\n");
    }
    if (descriptor >= 0) close(descriptor);
}

static int create_profile(const char *name, Theme *theme)
{
    int saved = 0;
    if (nieves_instance_available()) {
        char *request = g_strconcat("PROFILE_CREATE ", name, NULL);
        int descriptor = -1;
        if (strlen(request) < 4096) {
            descriptor = nieves_instance_connect();
            if (descriptor >= 0 && nieves_instance_send(descriptor, request, strlen(request), MSG_DONTWAIT, -1) == (ssize_t)strlen(request) &&
                nieves_instance_receive(descriptor, &saved, sizeof(saved), 2000) != sizeof(saved)) saved = 0;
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
    int descriptor = -1, result = 0;
    if (!nieves_instance_available()) {
        fprintf(stderr, "reload: disponible solo dentro de Nieves Terminal\n");
        return 1;
    }
    descriptor = nieves_instance_connect();
    if (descriptor >= 0 && nieves_instance_send(descriptor, "RELOAD", sizeof("RELOAD") - 1, MSG_DONTWAIT, -1) == sizeof("RELOAD") - 1 &&
        nieves_instance_receive(descriptor, &result, sizeof(result), 2000) != sizeof(result)) result = 0;
    if (descriptor >= 0) close(descriptor);
    if (result != 1) fprintf(stderr, "reload: no se pudo reiniciar; cierra otras pestañas y procesos activos\n");
    return result == 1 ? 0 : 1;
}

static int notify_image_visibility(const char *socket_path, pid_t process, int visible)
{
    char request[80];
    int descriptor;
    int sent;
    (void)socket_path;
    if (!nieves_instance_available()) return 0;
    descriptor = nieves_instance_connect();
    if (descriptor < 0) return 0;
    snprintf(request, sizeof(request), "IMAGE_%s_%ld", visible ? "SHOW" : "HIDE", (long)process);
    sent = nieves_instance_send(descriptor, request, strlen(request) + 1, MSG_DONTWAIT, -1) >= 0;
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
        char **nt_arguments = NULL;
        int nt_count = 0;
        gboolean reserved = g_shell_parse_argv(remainder, &nt_count, &nt_arguments, NULL) &&
                            nt_count > 0 && registry_is_reserved_option(nt_arguments[0]);
        g_strfreev(nt_arguments);
        if (strcmp(remainder, "--reload") != 0 && !reserved)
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
        int graphical = nieves_instance_available() && isatty(STDOUT_FILENO);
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
        if (registry_check_reserved(argument_count, arguments) != 0) {
            *exit_status = 2;
            g_strfreev(arguments);
            free(command);
            g_free(line);
            return 1;
        }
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
        if (argument_count != 1) {
            fputs("Uso: exit\n", stderr);
            *exit_status = 2;
            g_strfreev(arguments);
            free(command);
            g_free(line);
            return 1;
        }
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
        if (argument_count > 1 && strcmp(arguments[1], "-d") == 0) {
            fputs("profile: opción retirada '-d'; usa 'profile default'\n", stderr);
            *exit_status = 2;
        } else if (argument_count == 2 && (strcmp(arguments[1], "-h") == 0 || strcmp(arguments[1], "--help") == 0)) {
            puts("Uso: profile -l | profile -c NOMBRE | profile -e NOMBRE | profile [-p] NOMBRE\n"
                 "  -l          Listar perfiles\n"
                 "  -c NOMBRE   Crear y seleccionar un perfil con la configuración actual\n"
                 "  -e NOMBRE   Editar un perfil guardado con VISUAL o EDITOR\n"
                 "  -p NOMBRE   Seleccionar un perfil existente");
        } else if (argument_count == 2 && (strcmp(arguments[1], "-l") == 0 || strcmp(arguments[1], "--list") == 0)) {
            puts("default");
            if (theme_config_profile_available()) puts("config");
            if (!theme_list_profiles()) *exit_status = 1;
        } else if (argument_count == 3 && (strcmp(arguments[1], "-c") == 0 || strcmp(arguments[1], "--create") == 0)) {
            *exit_status = create_profile(arguments[2], theme);
            if (*exit_status == 0) printf("Perfil creado y seleccionado: %s\n", arguments[2]);
        } else if (argument_count == 3 && (strcmp(arguments[1], "-e") == 0 || strcmp(arguments[1], "--edit") == 0)) {
            *exit_status = edit_profile(arguments[2], theme, term_signal);
        } else if (argument_count == 3 && (strcmp(arguments[1], "-rm") == 0 || strcmp(arguments[1], "--remove") == 0)) {
            *exit_status = theme_delete_profile(arguments[2]) ? 0 : 1;
        } else if ((argument_count == 2 && arguments[1][0] != '-') ||
                   (argument_count == 3 && (strcmp(arguments[1], "-p") == 0 || strcmp(arguments[1], "--pick") == 0))) {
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
        if (strcmp(arguments[0], "cd") == 0 && path_index < argument_count && strcmp(arguments[path_index], "--") == 0) {
            path += strcspn(path, " \t\r\n");
            path += strspn(path, " \t\r\n");
            path_index++;
        }
        path += strcspn(path, " \t\r\n");
        path += strspn(path, " \t\r\n");
        if (strcmp(arguments[0], "icat") == 0 || strcmp(arguments[0], "preview") == 0) {
            while (path_index < argument_count &&
                   (strcmp(arguments[path_index], "-w") == 0 || strcmp(arguments[path_index], "--width") == 0 ||
                    strcmp(arguments[path_index], "-H") == 0 || strcmp(arguments[path_index], "--height") == 0)) {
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
        if (*exit_status == 0 && isatty(STDIN_FILENO) &&
            ((argument_count == 2 && strcmp(arguments[1], "--") != 0) ||
             (argument_count == 3 && strcmp(arguments[1], "--") == 0))) shell_visit_record();
    } else if (strcmp(arguments[0], "z") == 0) {
        *exit_status = shell_visit_run(argument_count, arguments);
    } else if (strcmp(arguments[0], "nex") == 0) {
        *exit_status = run_fm(arguments);
    } else if (strcmp(arguments[0], "iav") == 0) {
        *exit_status = run_iav(argument_count, arguments, theme);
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
