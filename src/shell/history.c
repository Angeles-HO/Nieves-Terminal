#define _POSIX_C_SOURCE 200809L

#include "shell/history.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define INPUT_BUFFER_SIZE 4096
#define HISTORY_LIMIT 100
#define HISTORY_PATH_SIZE 4096

static char *command_history[HISTORY_LIMIT];
static size_t history_start;
static size_t history_count;
static char history_path[HISTORY_PATH_SIZE];

void shell_history_add(const char *command)
{
    size_t index;
    size_t length = strcspn(command, "\r\n");
    char *copy;

    while (length > 0 && isspace((unsigned char)command[length - 1])) {
        length--;
    }
    if (length == 0) {
        return;
    }

    if (history_count > 0) {
        index = (history_start + history_count - 1) % HISTORY_LIMIT;
        if (strlen(command_history[index]) == length &&
            strncmp(command_history[index], command, length) == 0) {
            return;
        }
    }

    copy = strndup(command, length);
    if (copy == NULL) {
        return;
    }

    if (history_count < HISTORY_LIMIT) {
        index = (history_start + history_count) % HISTORY_LIMIT;
        history_count++;
    } else {
        index = history_start;
        free(command_history[index]);
        history_start = (history_start + 1) % HISTORY_LIMIT;
    }
    command_history[index] = copy;
}

void shell_history_load(void)
{
    const char *home = getenv("HOME");
    char line[INPUT_BUFFER_SIZE];
    FILE *file;

    if (home == NULL || snprintf(history_path, sizeof(history_path), "%s/.nieves_history", home) >=
                            (int)sizeof(history_path)) {
        history_path[0] = '\0';
        return;
    }

    file = fopen(history_path, "r");
    if (file == NULL) {
        return;
    }
    while (fgets(line, sizeof(line), file) != NULL) {
        line[strcspn(line, "\r\n")] = '\0';
        shell_history_add(line);
    }
    fclose(file);
}

void shell_history_save(void)
{
    FILE *file;
    size_t index;

    if (history_path[0] == '\0') {
        return;
    }
    file = fopen(history_path, "w");
    if (file == NULL) {
        return;
    }
    for (index = 0; index < history_count; index++) {
        size_t entry = (history_start + index) % HISTORY_LIMIT;
        fprintf(file, "%s\n", command_history[entry]);
    }
    fclose(file);
    chmod(history_path, S_IRUSR | S_IWUSR);
}

void shell_history_free(void)
{
    size_t index;

    for (index = 0; index < history_count; index++) {
        free(command_history[(history_start + index) % HISTORY_LIMIT]);
    }
}

size_t shell_history_count(void)
{
    return history_count;
}

const char *shell_history_get(size_t position)
{
    if (position >= history_count) {
        return NULL;
    }
    return command_history[(history_start + position) % HISTORY_LIMIT];
}

const char *shell_history_find_prefix(const char *prefix, size_t length)
{
    size_t offset;

    if (length < 2) {
        return NULL;
    }
    for (offset = 0; offset < history_count; offset++) {
        size_t index = (history_start + history_count - 1 - offset) % HISTORY_LIMIT;
        const char *candidate = command_history[index];

        if (strlen(candidate) > length && strncmp(candidate, prefix, length) == 0) {
            return candidate;
        }
    }
    return NULL;
}
