#define _POSIX_C_SOURCE 200809L

#include "shell/prompt.h"

#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define PATH_BUFFER_SIZE 4096

static char *git_branch;
static int git_dirty;
static int last_status = -1;
static double last_seconds;

void shell_prompt_set_result(int status, double seconds)
{
    last_status = status;
    last_seconds = seconds;
}

void shell_prompt_refresh(const Theme *theme)
{
    char *arguments[] = {"git", "symbolic-ref", "--quiet", "--short", "HEAD", NULL};
    char *detached_arguments[] = {"git", "rev-parse", "--verify", "HEAD", NULL};
    char *output = NULL;
    int status;
    gboolean spawned;
    const char *character;

    g_clear_pointer(&git_branch, g_free);
    git_dirty = 0;
    spawned = g_spawn_sync(NULL, arguments, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
                           NULL, NULL, &output, NULL, &status, NULL);
    if (!spawned || !g_spawn_check_wait_status(status, NULL)) {
        g_clear_pointer(&output, g_free);
        if (!spawned || !WIFEXITED(status) || WEXITSTATUS(status) != 1) return;
        if (!g_spawn_sync(NULL, detached_arguments, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
                          NULL, NULL, &output, NULL, &status, NULL) ||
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

        if (g_spawn_sync(NULL, dirty_arguments, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
                         NULL, NULL, &changes, NULL, &status, NULL) &&
            g_spawn_check_wait_status(status, NULL))
            git_dirty = changes != NULL && changes[0] != '\0';
        g_free(changes);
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
    if (git_branch != NULL) {
        printf(" \033[%sm", theme_ansi_code(theme->git_branch_color));
        if (theme->git_branch_bold) printf("\033[1m");
        printf("(%s%s)\033[0m ", git_branch, git_dirty ? "*" : "");
    }
    if (last_status >= 0)
         printf("%s[%s %d · %.1fs] ", git_branch == NULL ? " " : "",
             last_status == 0 ? "✓" : "✗", last_status, last_seconds);
    printf("\033[%sm", theme_ansi_code(theme->symbol_section_color));
    if (theme->symbol_section_bold) {
        printf("\033[1m");
    }
    printf("%c\033[0m ", getuid() == 0 ? '#' : '$');
    fflush(stdout);
}
