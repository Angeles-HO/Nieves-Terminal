#define _POSIX_C_SOURCE 200809L

#include "shell/commands.h"
#include "shell/aliases.h"

#include "cmd.h"

#include <glib.h>
#include <ctype.h>
#include <errno.h>
#include <signal.h>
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
    ignore_interrupt.sa_handler = SIG_IGN;
    sigemptyset(&ignore_interrupt.sa_mask);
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
    if (WIFEXITED(status)) {
        return WEXITSTATUS(status);
    }
    if (WIFSIGNALED(status)) {
        *term_signal = WTERMSIG(status);
        return 128 + *term_signal;
    }
    return 1;
}

static void notify_profile_changed(const char *name)
{
    const char *socket_path = getenv("NIEVES_IMAGE_SOCKET");
    struct sockaddr_un address = {0};
    char request[80];
    int descriptor;

    if (socket_path == NULL || socket_path[0] == '\0') return;
    if (strlen(socket_path) >= sizeof(address.sun_path)) {
        fprintf(stderr, "Nieves: no se pudo actualizar la ventana.\n");
        return;
    }
    descriptor = socket(AF_UNIX, SOCK_DGRAM, 0);
    address.sun_family = AF_UNIX;
    snprintf(address.sun_path, sizeof(address.sun_path), "%s", socket_path);
    snprintf(request, sizeof(request), "PROFILE_%s", name);
    if (descriptor < 0 || sendto(descriptor, request, strlen(request) + 1, MSG_DONTWAIT,
                                 (struct sockaddr *)&address, sizeof(address)) < 0) {
        fprintf(stderr, "Nieves: no se pudo actualizar la ventana; el perfil se guardó para la próxima.\n");
    }
    if (descriptor >= 0) close(descriptor);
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
    if (strcmp(arguments[0], "exit") == 0) {
        g_strfreev(arguments);
        free(command);
        g_free(line);
        return 0;
    }
    if (strcmp(arguments[0], "profile") == 0) {
        *exit_status = 0;
        if (argument_count == 2 && strcmp(arguments[1], "-l") == 0) {
            puts("default");
            if (theme_config_profile_available()) puts("config");
            if (!theme_list_profiles()) *exit_status = 1;
        } else if (argument_count == 3 && strcmp(arguments[1], "-p") == 0) {
            if (theme_select_profile(arguments[2])) {
                theme_load(theme, "theme.conf");
                notify_profile_changed(arguments[2]);
                printf("Perfil seleccionado: %s\n", arguments[2]);
            } else *exit_status = 1;
        } else {
            fprintf(stderr, "Uso: profile -l | profile -p NOMBRE\n");
            *exit_status = 2;
        }
        fflush(stdout);
        g_strfreev(arguments);
        free(command);
        g_free(line);
        return 1;
    }
    if (strcmp(arguments[0], "cd") == 0 || strcmp(arguments[0], "icat") == 0) {
        const char *path = command;

        path += strspn(path, " \t\r\n");
        path += strcspn(path, " \t\r\n");
        path += strspn(path, " \t\r\n");
        if (argument_count >= 2 && path[0] == '~' &&
            (path[1] == '/' || path[1] == '\0' || isspace((unsigned char)path[1]))) {
            const char *home = getenv("HOME");

            if (home != NULL && home[0] != '\0') {
                char *expanded = arguments[1][1] == '/'
                    ? g_build_filename(home, arguments[1] + 2, NULL) : g_strdup(home);
                g_free(arguments[1]);
                arguments[1] = expanded;
            }
        }
    }
    if (strcmp(arguments[0], "cd") == 0) {
        *exit_status = change_directory(argument_count, arguments);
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
