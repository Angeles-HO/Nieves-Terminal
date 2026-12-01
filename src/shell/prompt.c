#define _POSIX_C_SOURCE 200809L

#include "shell/prompt.h"

#include <glib.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define PATH_BUFFER_SIZE 4096

static char *git_branch;
static int git_dirty;
static guint64 git_ahead, git_behind;
static int last_status = -1;
static int last_signal;
static double last_seconds;
static size_t prompt_columns;

static char *format_duration(double seconds)
{
    guint64 whole = (guint64)seconds;

    if (whole >= 3600)
        return g_strdup_printf("%" G_GUINT64_FORMAT "h %02" G_GUINT64_FORMAT "m", whole / 3600, (whole / 60) % 60);
    if (whole >= 60)
        return g_strdup_printf("%" G_GUINT64_FORMAT "m %02" G_GUINT64_FORMAT "s", whole / 60, whole % 60);
    return g_strdup_printf("%.1fs", seconds);
}

size_t shell_text_columns(const char *text, size_t length)
{
    size_t columns = 0;
    size_t offset = 0;

    while (offset < length) {
        gunichar character = g_utf8_get_char_validated(text + offset, (gssize)(length - offset));
        if (character == (gunichar)-1 || character == (gunichar)-2) {
            offset++;
            columns++;
        } else {
            offset = (size_t)(g_utf8_next_char(text + offset) - text);
            if (!g_unichar_iszerowidth(character) && g_unichar_combining_class(character) == 0)
                columns += g_unichar_iswide(character) ? 2 : 1;
        }
    }
    return columns;
}

size_t shell_prompt_columns(void)
{
    return prompt_columns;
}

void shell_prompt_set_result(int status, int term_signal, double seconds)
{
    last_status = status;
    last_signal = term_signal;
    last_seconds = seconds;
}

static void git_child_setup(gpointer data)
{
    (void)data;
    setpgid(0, 0);
}

static gboolean git_query(char **arguments, gint64 deadline, char **output, int *status)
{
    GPid pid;
    int descriptor;
    gboolean ended = FALSE, eof = FALSE, success = FALSE;
    GString *text = g_string_new(NULL);
    *output = NULL;
    if (g_get_monotonic_time() >= deadline ||
        !g_spawn_async_with_pipes(NULL, arguments, NULL,
            G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL | G_SPAWN_DO_NOT_REAP_CHILD,
            git_child_setup, NULL, &pid, NULL, &descriptor, NULL, NULL)) {
        g_string_free(text, TRUE);
        return FALSE;
    }
    int flags = fcntl(descriptor, F_GETFL);
    if (flags < 0 || fcntl(descriptor, F_SETFL, flags | O_NONBLOCK) < 0) goto cleanup;
    while (!ended || !eof) {
        char buffer[4096];
        ssize_t count;
        while (!eof && (count = read(descriptor, buffer, sizeof(buffer))) > 0) {
            if (text->len + (gsize)count > 65536) goto cleanup;
            g_string_append_len(text, buffer, count);
        }
        if (!eof && count == 0) eof = TRUE;
        else if (!eof && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) goto cleanup;
        if (!ended) {
            pid_t result = waitpid(pid, status, WNOHANG);
            if (result == pid) ended = TRUE;
            else if (result < 0 && errno != EINTR) goto cleanup;
        }
        if (ended && eof) break;
        gint64 remaining = deadline - g_get_monotonic_time();
        if (remaining <= 0) goto cleanup;
        struct pollfd poll_descriptor = {descriptor, POLLIN | POLLHUP, 0};
        int timeout = (int)MIN((remaining + 999) / 1000, eof ? 10 : G_MAXINT);
        if (poll(eof ? NULL : &poll_descriptor, eof ? 0 : 1, timeout) < 0 && errno != EINTR) goto cleanup;
    }
    *output = g_string_free(text, FALSE);
    text = NULL;
    success = TRUE;
cleanup:
    if (!success) kill(-pid, SIGKILL);
    if (!ended) {
        if (!success) kill(pid, SIGKILL);
        while (waitpid(pid, status, 0) < 0 && errno == EINTR) {}
    }
    close(descriptor);
    g_spawn_close_pid(pid);
    if (text != NULL) g_string_free(text, TRUE);
    return success;
}

void shell_prompt_refresh(const Theme *theme)
{
    char *arguments[] = {"git", "symbolic-ref", "--quiet", "--short", "HEAD", NULL};
    char *detached_arguments[] = {"git", "rev-parse", "--verify", "HEAD", NULL};
    char *output = NULL;
    int status;
    gboolean spawned;
    gboolean detached = FALSE;
    const char *character;
    gint64 deadline = g_get_monotonic_time() + 200 * G_TIME_SPAN_MILLISECOND;

    g_clear_pointer(&git_branch, g_free);
    git_dirty = 0;
    git_ahead = git_behind = 0;
    spawned = git_query(arguments, deadline, &output, &status);
    if (!spawned || !g_spawn_check_wait_status(status, NULL)) {
        g_clear_pointer(&output, g_free);
        if (!spawned || !WIFEXITED(status) || WEXITSTATUS(status) != 1) return;
        detached = TRUE;
        if (!git_query(detached_arguments, deadline, &output, &status) ||
            !g_spawn_check_wait_status(status, NULL)) {
            g_free(output);
            return;
        }
        g_strchomp(output);
        if (strlen(output) < 7 || strspn(output, "0123456789abcdef") != strlen(output)) {
            g_free(output);
            return;
        }
        output[7] = '\0';
    }
    g_strchomp(output);
    if (output[0] == '\0' || !g_utf8_validate(output, -1, NULL)) {
        g_free(output);
        return;
    }
    for (character = output; *character != '\0'; character = g_utf8_next_char(character)) {
        if (g_unichar_iscntrl(g_utf8_get_char(character))) {
            g_free(output);
            return;
        }
    }
    git_branch = output;
    if (theme->git_show_dirty) {
        char *dirty_arguments[] = {"git", "--no-optional-locks", "status", "--porcelain", "--untracked-files=normal", NULL};
        char *changes = NULL;

        if (git_query(dirty_arguments, deadline, &changes, &status) &&
            g_spawn_check_wait_status(status, NULL))
            git_dirty = changes != NULL && changes[0] != '\0';
        g_free(changes);
    }
    if (!detached && theme->git_show_ahead_behind) {
        char *count_arguments[] = {"git", "rev-list", "--left-right", "--count", "HEAD...@{upstream}", NULL};
        char *counts = NULL;
        if (git_query(count_arguments, deadline, &counts, &status) && g_spawn_check_wait_status(status, NULL)) {
            char *end;
            errno = 0;
            if (g_ascii_isdigit(counts[0])) {
                guint64 ahead = g_ascii_strtoull(counts, &end, 10);
                if (errno == 0 && (*end == '\t' || *end == ' ')) {
                    while (*end == '\t' || *end == ' ') end++;
                    if (g_ascii_isdigit(*end)) {
                        char *last;
                        guint64 behind = g_ascii_strtoull(end, &last, 10);
                        while (*last == '\n' || *last == '\r' || *last == ' ' || *last == '\t') last++;
                        if (errno == 0 && *last == '\0') {
                            git_ahead = ahead;
                            git_behind = behind;
                        }
                    }
                }
            }
        }
        g_free(counts);
    }
}

void shell_prompt_print(const Theme *theme)
{
    char hostname[256] = "pc";
    char working_directory[PATH_BUFFER_SIZE] = "?";
    char abbreviated_directory[PATH_BUFFER_SIZE];
    const char *username = getenv("USER");
    const char *home = getenv("HOME");
    const char *display_directory = working_directory;

    if (username == NULL || username[0] == '\0') {
        username = "usuario";
    }
    if (gethostname(hostname, sizeof(hostname)) != 0) {
        snprintf(hostname, sizeof(hostname), "%s", "pc");
    }
    hostname[sizeof(hostname) - 1] = '\0';

    if (getcwd(working_directory, sizeof(working_directory)) != NULL &&
        home != NULL && home[0] != '\0') {
        size_t home_length = strlen(home);
        if (strncmp(working_directory, home, home_length) == 0 &&
            (working_directory[home_length] == '\0' || working_directory[home_length] == '/')) {
            snprintf(abbreviated_directory, sizeof(abbreviated_directory), "~%s",
                     working_directory + home_length);
            display_directory = abbreviated_directory;
        }
    }

    printf("\033[%sm", theme_ansi_code(theme->user_section_color));
    if (theme->user_section_bold) {
        printf("\033[1m");
    }
    printf("%s\033[0m", username);
    if (theme->arroba_section_color[0] != '\0') {
        printf("\033[%sm", theme_ansi_code(theme->arroba_section_color));
    }
    printf("@");
    if (theme->arroba_section_color[0] != '\0') {
        printf("\033[0m");
    }
    printf("\033[%sm", theme_ansi_code(theme->host_section_color));
    if (theme->host_section_bold) {
        printf("\033[1m");
    }
    printf("%s\033[0m:", hostname);
    printf("\033[%sm", theme_ansi_code(theme->directory_section_color));
    if (theme->directory_section_bold) {
        printf("\033[1m");
    }
    printf("%s\033[0m", display_directory);
    prompt_columns = shell_text_columns(username, strlen(username)) +
        shell_text_columns(hostname, strlen(hostname)) +
        shell_text_columns(display_directory, strlen(display_directory)) + 2;
    if (git_branch != NULL) {
        printf(" \033[%sm", theme_ansi_code(theme->git_branch_color));
        if (theme->git_branch_bold) printf("\033[1m");
        printf("(%s%s", git_branch, git_dirty ? "*" : "");
        if (git_ahead > 0) {
            char *indicator = g_strdup_printf(" ↑%" G_GUINT64_FORMAT, git_ahead);
            printf("\033[%sm%s", theme_ansi_code(theme->git_ahead_color), indicator);
            prompt_columns += shell_text_columns(indicator, strlen(indicator));
            g_free(indicator);
        }
        if (git_behind > 0) {
            char *indicator = g_strdup_printf(" ↓%" G_GUINT64_FORMAT, git_behind);
            printf("\033[%sm%s", theme_ansi_code(theme->git_behind_color), indicator);
            prompt_columns += shell_text_columns(indicator, strlen(indicator));
            g_free(indicator);
        }
        if (git_ahead > 0 || git_behind > 0) printf("\033[%sm", theme_ansi_code(theme->git_branch_color));
        printf(")\033[0m ");
        prompt_columns += shell_text_columns(git_branch, strlen(git_branch)) + 4 + (git_dirty ? 1 : 0);
    }
    if (theme->status_show && last_status >= 0 &&
        (last_status != 0 || last_seconds >= theme->status_min_duration)) {
        char signal_text[24];
        const char *signal_name = NULL;
        char *duration = last_seconds >= theme->status_min_duration ? format_duration(last_seconds) : NULL;
        char *detail;
        char *result;

        switch (last_signal) {
        case SIGINT: signal_name = "INT"; break;
        case SIGTERM: signal_name = "TERM"; break;
        case SIGSEGV: signal_name = "SEGV"; break;
        case SIGKILL: signal_name = "KILL"; break;
        case 0: break;
        default:
            snprintf(signal_text, sizeof(signal_text), "SIG%d", last_signal);
            signal_name = signal_text;
        }
        if (last_status == 0)
            detail = g_strdup_printf("✓ %s", duration);
        else if (signal_name != NULL)
            detail = g_strdup_printf("✗ %s", signal_name);
        else
            detail = g_strdup_printf("✗ %d", last_status);
        if (last_status != 0 && duration != NULL) {
            char *with_duration = g_strdup_printf("%s · %s", detail, duration);
            g_free(detail);
            detail = with_duration;
        }
        result = g_strdup_printf("%s[%s] ", git_branch == NULL ? " " : "", detail);
        printf("\033[%sm%s\033[0m", theme_ansi_code(last_status == 0 ? theme->status_ok_color : theme->status_error_color), result);
        prompt_columns += shell_text_columns(result, strlen(result));
        g_free(duration);
        g_free(detail);
        g_free(result);
    }
    printf("\033[%sm", theme_ansi_code(theme->symbol_section_color));
    if (theme->symbol_section_bold) {
        printf("\033[1m");
    }
    printf("%c\033[0m ", getuid() == 0 ? '#' : '$');
    prompt_columns += 2;
    fflush(stdout);
}
