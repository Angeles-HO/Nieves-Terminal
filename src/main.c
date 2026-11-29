#define _POSIX_C_SOURCE 200809L

#include "cmd.h"
#include "shell/commands.h"
#include "shell/history.h"
#include "shell/input.h"
#include "shell/prompt.h"

#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define VERSION "0.1.0"
#define INPUT_BUFFER_SIZE 4096

static void send_command_event(const char *event)
{
    const char *path = getenv("NIEVES_IMAGE_SOCKET");
    struct sockaddr_un address = {0};
    int descriptor;
    if (path == NULL || *path == '\0' || strlen(path) >= sizeof(address.sun_path)) return;
    descriptor = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (descriptor < 0) return;
    address.sun_family = AF_UNIX;
    snprintf(address.sun_path, sizeof(address.sun_path), "%s", path);
    sendto(descriptor, event, strlen(event), MSG_DONTWAIT, (struct sockaddr *)&address, sizeof(address));
    close(descriptor);
}

static int print_help(const char *program_name)
{
    (void)program_name;
    printf("Nieves Terminal %s\n", VERSION);
    return registry_print_command_help("shell", "text");
}

static int parse_options(int argc, char **argv)
{
    if (argc == 1) {
        return 0;
    }
    if (argc == 2 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
        return 1;
    }
    if (argc == 2 && strcmp(argv[1], "--version") == 0) {
        printf("Nieves Terminal %s\n", VERSION);
        return 2;
    }
    fprintf(stderr, "Opción desconocida: %s\nUse --help para ver las opciones.\n", argv[1]);
    return -1;
}

int main(int argc, char **argv)
{
    Theme theme;
    char *pipe_line = NULL;
    size_t pipe_capacity = 0;
    int interactive = isatty(STDIN_FILENO);
    int running = 1;
    int option_status;
    int last_status = EXIT_SUCCESS;

    if (argc >= 3 && strcmp(argv[1], "--internal") == 0) {
        int status = 0, signal_number = 0;
        gboolean known = FALSE;
        GString *command;
        for (size_t index = 0; index < registry_completion_count(); index++)
            if (strcmp(argv[2], registry_completion_name(index)) == 0) known = TRUE;
        if (!known || strcmp(argv[2], "cd") == 0 || strcmp(argv[2], "exit") == 0 || strcmp(argv[2], "nt") == 0)
            return 2;
        command = g_string_new(argv[2]);
        for (int index = 3; index < argc; index++) {
            char *quoted = g_shell_quote(argv[index]);
            g_string_append_c(command, ' ');
            g_string_append(command, quoted);
            g_free(quoted);
        }
        theme_load(&theme, "theme.conf");
        shell_command_execute(command->str, &theme, &status, &signal_number);
        g_string_free(command, TRUE);
        return status < 0 ? 0 : status;
    }
    if (argc >= 2 && strcmp(argv[1], "--req") == 0) {
        if (argc == 3 && (strcmp(argv[2], "-h") == 0 || strcmp(argv[2], "--help") == 0))
            return registry_print_command_help("req", "text");
        theme_load(&theme, "theme.conf");
        return req_run(argc - 1, argv + 1, &theme);
    }
    if (argc >= 2 && strcmp(argv[1], "--fnote") == 0) {
        if (argc == 3 && (strcmp(argv[2], "-h") == 0 || strcmp(argv[2], "--help") == 0))
            return registry_print_command_help("fnote", "text");
        theme_load(&theme, "theme.conf");
        return fnote_run(argc - 1, argv + 1, &theme);
    }
    if (argc == 3 && strcmp(argv[1], "--fnote-command") == 0) {
        int status = 0, signal_number = 0;
        theme_load(&theme, "theme.conf");
        shell_command_execute(argv[2], &theme, &status, &signal_number);
        return status < 0 ? 0 : status;
    }
    if (argc == 3 && strcmp(argv[1], "--fnote-external") == 0) {
        theme_load(&theme, "theme.conf");
        return shell_execute_external(argv[2], &theme);
    }
    option_status = theme_profile_options(argc, argv);

    if (option_status < 0) return EXIT_FAILURE;
    if (option_status == 1) return EXIT_SUCCESS;
    if (option_status == 2) option_status = parse_options(argc, argv);
    if (option_status == 1) {
        return print_help(argv[0]);
    }
    if (option_status == 2) {
        return EXIT_SUCCESS;
    }
    if (option_status < 0) {
        return EXIT_FAILURE;
    }

    theme_load(&theme, "theme.conf");
    if (interactive) {
        shell_history_load();
    }

    while (running) {
        int command_status;
        int term_signal;
        if (interactive) {
            char input[INPUT_BUFFER_SIZE];
            int has_command;
            if (isatty(STDOUT_FILENO)) {
                fputs("\033]133;A\007", stdout);
                fflush(stdout);
            }
            int input_status = shell_input_read_line(&theme, input, sizeof(input));

            if (input_status == 0) {
                break;
            }
            if (input_status == 2) {
                continue;
            }
            if (input_status < 0) {
                perror("lectura de terminal");
                break;
            }
            shell_history_add(input);
            shell_history_save();
            has_command = strspn(input, " \t\r\n") != strlen(input);
            if (has_command && isatty(STDOUT_FILENO)) {
                char *directory = getcwd(NULL, 0);
                char *encoded = directory != NULL ? g_base64_encode((const guchar *)directory, strlen(directory)) : NULL;
                char *event = encoded != NULL ? g_strdup_printf("COMMAND_START_DIR %s %s", encoded, input) :
                                                g_strdup_printf("COMMAND_START %s", input);
                send_command_event(event);
                g_free(event);
                g_free(encoded);
                free(directory);
                fputs("\033]133;C\007", stdout);
                fflush(stdout);
            }
            gint64 started = g_get_monotonic_time();
            running = shell_command_execute(input, &theme, &command_status, &term_signal);
            if (has_command && command_status >= 0 && isatty(STDOUT_FILENO)) {
                char *event = g_strdup_printf("COMMAND_END %d %" G_GINT64_FORMAT, command_status,
                                              g_get_monotonic_time() - started);
                send_command_event(event);
                g_free(event);
                printf("\033]133;D;%d\007", command_status);
                fflush(stdout);
            }
            shell_prompt_set_result(command_status, term_signal, (g_get_monotonic_time() - started) / 1000000.0);
        } else {
            if (getline(&pipe_line, &pipe_capacity, stdin) < 0) {
                break;
            }
            running = shell_command_execute(pipe_line, &theme, &command_status, &term_signal);
        }
        if (command_status >= 0) last_status = command_status;
    }

    if (interactive) {
        shell_history_save();
        shell_history_free();
    }
    free(pipe_line);
    return last_status;
}
