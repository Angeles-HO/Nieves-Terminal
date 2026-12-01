#define _POSIX_C_SOURCE 200809L

#include "shell/input.h"

#include "cmd.h"
#include "shell/aliases.h"
#include "shell/history.h"
#include "shell/prompt.h"

#include <glib.h>
#include <ctype.h>
#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

static size_t rendered_cells;
static size_t rendered_cursor;
static int input_rendered;

static size_t input_columns(void)
{
    struct winsize size = {0};

    return ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col > 0 ? size.ws_col : 80;
}

static size_t cursor_row(size_t cursor, size_t total, size_t columns)
{
    if (cursor == total && cursor > 0 && cursor % columns == 0) return (cursor - 1) / columns;
    return cursor / columns;
}

static int accept_history_suggestion(char *buffer, size_t capacity,
                                     size_t *length, size_t *cursor)
{
    const char *candidate;
    size_t candidate_length;

    if (*cursor != *length) {
        return 0;
    }
    candidate = shell_history_find_prefix(buffer, *length);
    if (candidate == NULL) {
        return 0;
    }
    candidate_length = strlen(candidate);
    if (candidate_length >= capacity) {
        return 0;
    }

    memcpy(buffer, candidate, candidate_length + 1);
    *length = candidate_length;
    *cursor = candidate_length;
    return 1;
}

static void redraw_input(const Theme *theme, const char *buffer, size_t length, size_t cursor,
                         int show_suggestion)
{
    const char *suggestion = show_suggestion && cursor == length
        ? shell_history_find_prefix(buffer, length)
        : NULL;
    size_t suggestion_length = suggestion != NULL ? strlen(suggestion) - length : 0;
    size_t columns = input_columns();
    size_t old_row = input_rendered ? cursor_row(rendered_cursor, rendered_cells, columns) : 0;
    size_t end_row;
    size_t target_row;
    size_t target_column;

    printf("\r");
    if (old_row > 0) printf("\033[%zuA", old_row);
    printf("\033[2K\033[J");
    shell_prompt_print(theme);
    fwrite(buffer, 1, length, stdout);
    if (suggestion_length > 0) {
        printf("\033[%s;%sm%s\033[0m",
               theme->autocomplete_bold ? "1" : "2",
               theme_ansi_code(theme->autocomplete_color), suggestion + length);
    }
    rendered_cells = shell_prompt_columns() + shell_text_columns(buffer, length) +
        (suggestion_length > 0 ? shell_text_columns(suggestion + length, suggestion_length) : 0);
    rendered_cursor = shell_prompt_columns() + shell_text_columns(buffer, cursor);
    end_row = cursor_row(rendered_cells, rendered_cells, columns);
    target_row = cursor_row(rendered_cursor, rendered_cells, columns);
    target_column = rendered_cursor % columns;
    if (rendered_cursor == rendered_cells && rendered_cursor > 0 && target_column == 0)
        target_column = columns - 1;
    if (rendered_cursor != rendered_cells) {
        printf("\r");
        if (end_row > target_row) printf("\033[%zuA", end_row - target_row);
        if (target_column > 0) printf("\033[%zuC", target_column);
    }
    input_rendered = 1;
    fflush(stdout);
}

static int completion_name_safe(const char *name)
{
    const char *character = name;

    if (!g_utf8_validate(name, -1, NULL)) {
        return 0;
    }
    for (; *character != '\0'; character = g_utf8_next_char(character)) {
        if (g_unichar_iscntrl(g_utf8_get_char(character))) {
            return 0;
        }
    }
    return 1;
}

static void add_completion(GPtrArray *matches, GHashTable *seen, const char *candidate)
{
    if (!g_hash_table_contains(seen, candidate)) {
        char *copy = g_strdup(candidate);

        g_ptr_array_add(matches, copy);
        g_hash_table_add(seen, copy);
    }
}

static void collect_directory_matches(GPtrArray *matches, GHashTable *seen,
                                      const char *directory, const char *display_directory,
                                      const char *prefix, int executables_only)
{
    GDir *dir = g_dir_open(directory, 0, NULL);
    const char *name;

    if (dir == NULL) {
        return;
    }
    while ((name = g_dir_read_name(dir)) != NULL) {
        char *path;
        char *candidate;
        int is_directory;

        if (!g_str_has_prefix(name, prefix) ||
            (name[0] == '.' && prefix[0] != '.') || !completion_name_safe(name)) {
            continue;
        }
        path = g_build_filename(directory, name, NULL);
        is_directory = g_file_test(path, G_FILE_TEST_IS_DIR);
        if (executables_only && (is_directory || !g_file_test(path, G_FILE_TEST_IS_EXECUTABLE))) {
            g_free(path);
            continue;
        }
        candidate = g_strconcat(display_directory, name, is_directory ? "/" : "", NULL);
        add_completion(matches, seen, candidate);
        g_free(candidate);
        g_free(path);
    }
    g_dir_close(dir);
}

static gint compare_completions(gconstpointer left, gconstpointer right)
{
    return strcmp(*(const char *const *)left, *(const char *const *)right);
}

static GPtrArray *collect_completions(const char *word, int command_word, int expand_home)
{
    GPtrArray *matches = g_ptr_array_new_with_free_func(g_free);
    GHashTable *seen = g_hash_table_new(g_str_hash, g_str_equal);
    const char *slash = strrchr(word, '/');

    if (command_word && slash == NULL) {
        const char *path = g_getenv("PATH");
        char **directories = g_strsplit(path != NULL ? path : "", ":", -1);
        char **aliases = shell_alias_names();
        size_t index;

        for (index = 0; aliases[index] != NULL; index++) {
            if (g_str_has_prefix(aliases[index], word)) {
                add_completion(matches, seen, aliases[index]);
            }
        }
        g_strfreev(aliases);
        for (index = 0; index < registry_completion_count(); index++) {
            const char *name = registry_completion_name(index);

            if (g_str_has_prefix(name, word)) {
                add_completion(matches, seen, name);
            }
        }
        for (index = 0; directories[index] != NULL; index++) {
            collect_directory_matches(matches, seen,
                                      directories[index][0] != '\0' ? directories[index] : ".",
                                      "", word, 1);
        }
        g_strfreev(directories);
    } else {
        char *display_directory = slash != NULL ? g_strndup(word, slash - word + 1) : g_strdup("");
        const char *prefix = slash != NULL ? slash + 1 : word;
        char *directory;

        if (expand_home && g_str_has_prefix(display_directory, "~/")) {
            directory = g_build_filename(g_get_home_dir(), display_directory + 2, NULL);
        } else {
            directory = g_strdup(display_directory[0] != '\0' ? display_directory : ".");
        }
        collect_directory_matches(matches, seen, directory, display_directory, prefix, 0);
        g_free(directory);
        g_free(display_directory);
    }
    g_hash_table_destroy(seen);
    g_ptr_array_sort(matches, compare_completions);
    return matches;
}

static char *completion_word(const char *buffer, size_t cursor, int *command_word,
                             char *quote, int *expand_home)
{
    GString *word = g_string_new(NULL);
    size_t index;
    int in_word = 0;
    int unsafe = 0;

    *command_word = 1;
    *quote = '\0';
    *expand_home = 0;
    for (index = 0; index < cursor; index++) {
        char character = buffer[index];

        if (*quote != '\'' && character == '\\') {
            if (index + 1 >= cursor) {
                g_string_free(word, TRUE);
                return NULL;
            }
            character = buffer[++index];
            if (*quote == '"' && strchr("$`\"\\\n", character) == NULL) {
                g_string_append_c(word, '\\');
            }
            g_string_append_c(word, character);
            in_word = 1;
        } else if (*quote != '\0' && character == *quote) {
            *quote = '\0';
        } else if (*quote == '\0' && (character == '\'' || character == '"')) {
            *quote = character;
            in_word = 1;
        } else if (*quote == '\0' && (isspace((unsigned char)character) ||
                   strchr(";|&<>()", character) != NULL)) {
            if (in_word) {
                *command_word = 0;
            }
            if (strchr(";|&()", character) != NULL) {
                *command_word = 1;
            }
            g_string_truncate(word, 0);
            in_word = 0;
            unsafe = 0;
            *expand_home = 0;
        } else {
            if (word->len == 0 && !in_word && *quote == '\0' && character == '~') {
                *expand_home = 1;
            }
            if ((*quote != '\'' && strchr("$`", character) != NULL) ||
                (*quote == '\0' && strchr("*?[]{}!", character) != NULL)) {
                unsafe = 1;
            }
            g_string_append_c(word, character);
            in_word = 1;
        }
    }
    if (unsafe) {
        g_string_free(word, TRUE);
        return NULL;
    }
    return g_string_free(word, FALSE);
}

static char *escape_completion(const char *text, size_t length, char quote)
{
    GString *escaped = g_string_new(NULL);
    size_t index;

    for (index = 0; index < length; index++) {
        unsigned char character = (unsigned char)text[index];

        if (quote == '\'' && character == '\'') {
            g_string_append(escaped, "'\\''");
        } else {
            if ((quote == '"' && strchr("\\\"$`", character) != NULL) ||
                (quote == '\0' && (isspace(character) ||
                 strchr("\\\"'`$;|&<>*?()[]{}!#~", character) != NULL))) {
                g_string_append_c(escaped, '\\');
            }
            g_string_append_c(escaped, (char)character);
        }
    }
    return g_string_free(escaped, FALSE);
}

static void complete_input(const Theme *theme, char *buffer, size_t capacity,
                           size_t *length, size_t *cursor, int *tab_streak)
{
    size_t prefix_length;
    size_t common_length;
    size_t index;
    int command_word;
    int expand_home;
    char quote;
    char *word;
    GPtrArray *matches;

    word = completion_word(buffer, *cursor, &command_word, &quote, &expand_home);
    if (word == NULL || (*cursor < *length && !isspace((unsigned char)buffer[*cursor]) &&
                         (quote == '\0' || buffer[*cursor] != quote))) {
        *tab_streak = 0;
        g_free(word);
        return;
    }
    matches = collect_completions(word, command_word, expand_home);
    prefix_length = strlen(word);
    common_length = matches->len > 0 ? strlen(g_ptr_array_index(matches, 0)) : 0;
    for (index = 1; index < matches->len; index++) {
        const char *first = g_ptr_array_index(matches, 0);
        const char *candidate = g_ptr_array_index(matches, index);
        size_t position = 0;

        while (position < common_length && candidate[position] != '\0' &&
               first[position] == candidate[position]) {
            position++;
        }
        common_length = position;
    }
    if (matches->len > 0) {
        const char *first = g_ptr_array_index(matches, 0);
        const char *valid_end;

        if (!g_utf8_validate(first, common_length, &valid_end)) {
            common_length = (size_t)(valid_end - first);
        }
    }
    if (common_length > prefix_length) {
        const char *first = g_ptr_array_index(matches, 0);
        char *escaped = escape_completion(first + prefix_length, common_length - prefix_length, quote);
        size_t added = strlen(escaped);

        if (*length + added < capacity) {
            memmove(buffer + *cursor + added, buffer + *cursor, *length - *cursor + 1);
            memcpy(buffer + *cursor, escaped, added);
            *cursor += added;
            *length += added;
            *tab_streak = matches->len > 1 ? 1 : 0;
            redraw_input(theme, buffer, *length, *cursor, 1);
        }
        g_free(escaped);
    } else if (matches->len > 1 && ++*tab_streak >= 2) {
        redraw_input(theme, buffer, *length, *cursor, 0);
        printf("\r\n");
        for (index = 0; index < matches->len; index++) {
            printf("  %s\r\n", (const char *)g_ptr_array_index(matches, index));
        }
        *tab_streak = 0;
        input_rendered = 0;
        redraw_input(theme, buffer, *length, *cursor, 1);
    } else if (matches->len <= 1) {
        *tab_streak = 0;
    }
    g_ptr_array_free(matches, TRUE);
    g_free(word);
}

static int read_escape_byte(char *value)
{
    struct pollfd input = {STDIN_FILENO, POLLIN, 0};

    if (poll(&input, 1, 100) <= 0) {
        return 0;
    }
    return read(STDIN_FILENO, value, 1) == 1;
}

static void move_word(const char *buffer, size_t length, size_t *cursor, char direction)
{
    if (direction == 'D') {
        while (*cursor > 0 && isspace((unsigned char)buffer[*cursor - 1])) (*cursor)--;
        while (*cursor > 0 && !isspace((unsigned char)buffer[*cursor - 1])) (*cursor)--;
    } else if (direction == 'C') {
        while (*cursor < length && isspace((unsigned char)buffer[*cursor])) (*cursor)++;
        while (*cursor < length && !isspace((unsigned char)buffer[*cursor])) (*cursor)++;
    }
}

static int read_bracketed_paste(char *buffer, size_t capacity,
                                size_t *length, size_t *cursor)
{
    static const char end_sequence[] = "\033[201~";
    size_t matched = 0;
    int pending_space = 0;

    for (;;) {
        unsigned char input;
        ssize_t bytes_read = read(STDIN_FILENO, &input, 1);

        if (bytes_read < 0 && errno == EINTR) {
            continue;
        }
        if (bytes_read != 1) {
            return 0;
        }
        if (input == (unsigned char)end_sequence[matched]) {
            matched++;
            if (matched == sizeof(end_sequence) - 1) {
                return 1;
            }
            continue;
        }
        matched = input == (unsigned char)end_sequence[0] ? 1 : 0;
        if (matched != 0) {
            continue;
        }
        if (input == '\r' || input == '\n' || input == '\t') {
            pending_space = 1;
            continue;
        }
        if (input < 32 || input == 127) {
            continue;
        }
        if (pending_space && *cursor > 0 && buffer[*cursor - 1] != ' ' &&
            *length + 1 < capacity) {
            memmove(buffer + *cursor + 1, buffer + *cursor, *length - *cursor + 1);
            buffer[(*cursor)++] = ' ';
            (*length)++;
        }
        pending_space = 0;
        if (*length + 1 < capacity) {
            memmove(buffer + *cursor + 1, buffer + *cursor, *length - *cursor + 1);
            buffer[(*cursor)++] = (char)input;
            (*length)++;
        }
    }
}

static void finish_input(const struct termios *original)
{
    printf("\033[?2004l");
    fflush(stdout);
    tcsetattr(STDIN_FILENO, TCSANOW, original);
}

int shell_input_read_line(const Theme *theme, char *buffer, size_t capacity)
{
    struct termios original;
    struct termios raw;
    size_t length = 0;
    size_t cursor = 0;
    size_t history_position = shell_history_count();
    int tab_streak = 0;

    if (tcgetattr(STDIN_FILENO, &original) != 0) {
        return -1;
    }
    raw = original;
    raw.c_lflag &= (tcflag_t)~(ICANON | ECHO | ISIG);
    raw.c_iflag &= (tcflag_t)~(IXON | ICRNL);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) != 0) {
        return -1;
    }

    buffer[0] = '\0';
    shell_prompt_refresh(theme);
    printf("\033[?2004h");
    shell_prompt_print(theme);
    rendered_cells = rendered_cursor = shell_prompt_columns();
    input_rendered = 1;

    for (;;) {
        char input;
        ssize_t bytes_read = read(STDIN_FILENO, &input, 1);

        if (bytes_read < 0 && errno == EINTR) {
            continue;
        }
        if (bytes_read != 1) {
            finish_input(&original);
            return -1;
        }

        if (input != '\t') {
            tab_streak = 0;
        }

        if (input == '\r' || input == '\n') {
            buffer[length] = '\0';
            redraw_input(theme, buffer, length, length, 0);
            printf("\r\n");
            finish_input(&original);
            return 1;
        }
        if (input == 3) {
            printf("^C\r\n");
            finish_input(&original);
            return 2;
        }
        if (input == 4) {
            if (length == 0) {
                finish_input(&original);
                return 0;
            }
            if (cursor < length) {
                memmove(buffer + cursor, buffer + cursor + 1, length - cursor - 1);
                length--;
                buffer[length] = '\0';
                redraw_input(theme, buffer, length, cursor, 1);
            }
            continue;
        }
        if (input == '\t') {
            complete_input(theme, buffer, capacity, &length, &cursor, &tab_streak);
            continue;
        }
        if (input == 27) {
            char bracket;
            char key;

            if (!read_escape_byte(&bracket) || bracket != '[' || !read_escape_byte(&key)) {
                continue;
            }
            if (key == '2') {
                char first;
                char second;
                char terminator;

                if (read_escape_byte(&first) && first == '0' &&
                    read_escape_byte(&second) && second == '0' &&
                    read_escape_byte(&terminator) && terminator == '~') {
                    if (!read_bracketed_paste(buffer, capacity, &length, &cursor)) {
                        finish_input(&original);
                        return -1;
                    }
                }
            } else if (key == 'A' && history_position > 0) {
                const char *entry;
                history_position--;
                entry = shell_history_get(history_position);
                snprintf(buffer, capacity, "%s", entry != NULL ? entry : "");
                length = cursor = strlen(buffer);
            } else if (key == 'B') {
                if (history_position < shell_history_count()) {
                    const char *entry;
                    history_position++;
                    if (history_position == shell_history_count()) {
                        length = cursor = 0;
                        buffer[0] = '\0';
                    } else {
                        entry = shell_history_get(history_position);
                        snprintf(buffer, capacity, "%s", entry != NULL ? entry : "");
                        length = cursor = strlen(buffer);
                    }
                }
            } else if (key == 'C' && cursor < length) {
                cursor++;
            } else if (key == 'C') {
                accept_history_suggestion(buffer, capacity, &length, &cursor);
            } else if (key == 'D' && cursor > 0) {
                cursor--;
            } else if (key == 'H') {
                cursor = 0;
            } else if (key == '1' || key == '5') {
                char next;
                if (!read_escape_byte(&next)) continue;
                if (key == '1' && next == '~') {
                    cursor = 0;
                } else if (key == '1' && next == ';') {
                    char modifier;
                    char direction;
                    if (read_escape_byte(&modifier) && read_escape_byte(&direction) && modifier == '5')
                        move_word(buffer, length, &cursor, direction);
                } else if (key == '5') {
                    move_word(buffer, length, &cursor, next);
                }
            } else if (key == 'F' || key == '4') {
                if (key == '4') {
                    char terminator;
                    if (!read_escape_byte(&terminator) || terminator != '~') {
                        continue;
                    }
                }
                cursor = length;
            } else if (key == '3') {
                char terminator;
                if (read_escape_byte(&terminator)) {
                    if (terminator == '~' && cursor < length) {
                        memmove(buffer + cursor, buffer + cursor + 1, length - cursor);
                        length--;
                    } else if (terminator == ';') {
                        char modifier;
                        char end;

                        if (read_escape_byte(&modifier) && read_escape_byte(&end) &&
                            modifier == '5' && end == '~') {
                            size_t next = cursor;

                            while (next < length && isspace((unsigned char)buffer[next])) next++;
                            while (next < length && !isspace((unsigned char)buffer[next])) next++;
                            memmove(buffer + cursor, buffer + next, length - next + 1);
                            length -= next - cursor;
                        }
                    }
                }
            }
            redraw_input(theme, buffer, length, cursor, 1);
            continue;
        }
        if (input == (original.c_cc[VERASE] == 8 ? 8 : 127)) {
            if (cursor > 0) {
                memmove(buffer + cursor - 1, buffer + cursor, length - cursor);
                length--;
                cursor--;
                buffer[length] = '\0';
                redraw_input(theme, buffer, length, cursor, 1);
            }
            continue;
        }
        if (input == 1) {
            cursor = 0;
            redraw_input(theme, buffer, length, cursor, 1);
            continue;
        }
        if (input == 5) {
            cursor = length;
            redraw_input(theme, buffer, length, cursor, 1);
            continue;
        }
        if (input == 21) {
            length = cursor = 0;
            buffer[0] = '\0';
            redraw_input(theme, buffer, length, cursor, 1);
            continue;
        }
        if (input == 23 || input == (original.c_cc[VERASE] == 8 ? 127 : 8)) {
            size_t start = cursor;

            while (start > 0 && isspace((unsigned char)buffer[start - 1])) start--;
            while (start > 0 && !isspace((unsigned char)buffer[start - 1])) start--;
            memmove(buffer + start, buffer + cursor, length - cursor + 1);
            length -= cursor - start;
            cursor = start;
            redraw_input(theme, buffer, length, cursor, 1);
            continue;
        }
        if (input == 12) {
            printf("\033[2J\033[H");
            input_rendered = 0;
            redraw_input(theme, buffer, length, cursor, 1);
            continue;
        }
        if ((unsigned char)input >= 32 && length + 1 < capacity) {
            memmove(buffer + cursor + 1, buffer + cursor, length - cursor + 1);
            buffer[cursor++] = input;
            length++;
            redraw_input(theme, buffer, length, cursor, 1);
        }
    }
}
