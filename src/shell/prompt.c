#define _POSIX_C_SOURCE 200809L

#include "shell/prompt.h"

#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define PATH_BUFFER_SIZE 4096

static char *git_branch;

void shell_prompt_refresh(void)
{
    char *arguments[] = {"git", "symbolic-ref", "--quiet", "--short", "HEAD", NULL};
    char *output = NULL;
    int status;
    const char *character;

    g_clear_pointer(&git_branch, g_free);
    if (!g_spawn_sync(NULL, arguments, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
                      NULL, NULL, &output, NULL, &status, NULL) ||
        !g_spawn_check_wait_status(status, NULL)) {
        g_free(output);
        return;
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
        printf("(%s)\033[0m ", git_branch);
    }
    printf("\033[%sm", theme_ansi_code(theme->symbol_section_color));
    if (theme->symbol_section_bold) {
        printf("\033[1m");
    }
    printf("%c\033[0m ", getuid() == 0 ? '#' : '$');
    fflush(stdout);
}
