#ifndef NIEVES_TODO_COMMENTS_H
#define NIEVES_TODO_COMMENTS_H

typedef struct {
    char *end;
    gboolean strip_tabs;
    gboolean php;
} TodoHeredoc;

typedef struct {
    const TodoLanguage *language;
    char *block_open, *block_close, *string_end;
    guint block_depth;
    gboolean string_multiline, string_raw, string_double, string_visible;
    GQueue *heredocs;
    gboolean python_docstrings, markdown_text;
} TodoCommentContext;

static void todo_heredoc_free(gpointer data)
{
    TodoHeredoc *heredoc = data;
    g_free(heredoc->end); g_free(heredoc);
}

static void todo_comments_clear(TodoCommentContext *context)
{
    g_free(context->block_open); g_free(context->block_close); g_free(context->string_end);
    if (context->heredocs != NULL) g_queue_free_full(context->heredocs, todo_heredoc_free);
}

static void todo_comments_heredoc(TodoCommentContext *context, const char *line, gsize *index)
{
    gsize cursor = *index + 2, start;
    gboolean strip_tabs = FALSE;
    gboolean php = line[cursor] == '<' && !strcmp(context->language->id, "php");
    char quote = '\0';
    if (line[cursor] == '<' && !php) return;
    if (php) cursor++;
    if (line[cursor] == '-') { strip_tabs = TRUE; cursor++; }
    while (line[cursor] == ' ' || line[cursor] == '\t') cursor++;
    if (line[cursor] == '\'' || line[cursor] == '"') quote = line[cursor++];
    start = cursor;
    while (g_ascii_isalnum(line[cursor]) || line[cursor] == '_') cursor++;
    if (start == cursor || (quote && line[cursor] != quote)) return;
    TodoHeredoc *heredoc = g_new0(TodoHeredoc, 1);
    heredoc->end = g_strndup(line + start, cursor - start);
    heredoc->strip_tabs = strip_tabs;
    heredoc->php = php;
    if (context->heredocs == NULL) context->heredocs = g_queue_new();
    g_queue_push_tail(context->heredocs, heredoc);
    *index = quote ? cursor : cursor - 1;
}

static gboolean todo_comments_raw(TodoCommentContext *context, const char *line, gsize *index)
{
    const char *raw = context->language->raw;
    gsize cursor = *index;
    if (strcmp(raw, "go") == 0 && line[cursor] == '`') {
        context->string_end = g_strdup("`"); context->string_multiline = TRUE; context->string_raw = TRUE;
        return TRUE;
    }
    if (strcmp(raw, "csharp") == 0 && line[cursor] == '@' && line[cursor + 1] == '"') {
        context->string_end = g_strdup("\""); context->string_multiline = TRUE;
        context->string_raw = TRUE; context->string_double = TRUE; (*index)++;
        return TRUE;
    }
    if (strcmp(raw, "csharp") == 0 && g_str_has_prefix(line + cursor, "\"\"\"")) {
        gsize start = cursor;
        while (line[cursor] == '"') cursor++;
        context->string_end = g_strnfill(cursor - start, '"');
        context->string_multiline = TRUE; context->string_raw = TRUE; *index = cursor - 1;
        return TRUE;
    }
    if (strcmp(raw, "rust") == 0 && line[cursor] == 'r' &&
        (cursor == 0 || !(g_ascii_isalnum(line[cursor - 1]) || line[cursor - 1] == '_') ||
         (line[cursor - 1] == 'b' && (cursor == 1 ||
          !(g_ascii_isalnum(line[cursor - 2]) || line[cursor - 2] == '_'))))) {
        cursor++;
        while (line[cursor] == '#') cursor++;
        if (line[cursor] == '"') {
            GString *end = g_string_new("\"");
            for (gsize count = *index + 1; count < cursor; count++) g_string_append_c(end, '#');
            context->string_end = g_string_free(end, FALSE);
            context->string_multiline = TRUE; context->string_raw = TRUE; *index = cursor;
            return TRUE;
        }
    }
    if (strcmp(raw, "cpp") == 0 && line[cursor] == 'R' && line[cursor + 1] == '"') {
        gsize start = cursor + 2;
        cursor = start;
        while (line[cursor] && line[cursor] != '(' && cursor - start <= 16 &&
               !g_ascii_isspace(line[cursor]) && line[cursor] != ')' && line[cursor] != '\\') cursor++;
        if (line[cursor] == '(' && cursor - start <= 16) {
            char *delimiter = g_strndup(line + start, cursor - start);
            context->string_end = g_strdup_printf(")%s\"", delimiter);
            g_free(delimiter);
            context->string_multiline = TRUE; context->string_raw = TRUE; *index = cursor;
            return TRUE;
        }
    }
    return FALSE;
}

static char *todo_comments_mask(TodoCommentContext *context, const char *line)
{
    const TodoLanguage *language = context->language;
    gsize length = strlen(line);
    char *comments = g_strnfill(length, ' ');
    gboolean escaped = FALSE, first = TRUE;
    if (context->heredocs != NULL && !g_queue_is_empty(context->heredocs)) {
        TodoHeredoc *heredoc = g_queue_peek_head(context->heredocs);
        const char *content = line;
        if (heredoc->strip_tabs) while (*content == '\t') content++;
        if (heredoc->php) while (*content == ' ' || *content == '\t') content++;
        gsize end_length = strlen(heredoc->end);
        if (!strcmp(content, heredoc->end) ||
            (heredoc->php && !strncmp(content, heredoc->end, end_length) &&
             content[end_length] == ';' && content[end_length + 1] == '\0'))
            todo_heredoc_free(g_queue_pop_head(context->heredocs));
        return comments;
    }
    for (gsize index = 0; index < length; index++) {
        if (context->block_depth) {
            if (g_str_has_prefix(line + index, context->block_close)) {
                index += strlen(context->block_close) - 1;
                if (--context->block_depth == 0) {
                    g_clear_pointer(&context->block_open, g_free); g_clear_pointer(&context->block_close, g_free);
                }
            } else if (language->block_nested && g_str_has_prefix(line + index, context->block_open)) {
                context->block_depth++;
                index += strlen(context->block_open) - 1;
            } else comments[index] = line[index];
            continue;
        }
        if (context->string_end != NULL) {
            if (escaped) { if (context->string_visible) comments[index] = line[index]; escaped = FALSE; continue; }
            if (!context->string_raw && language->escape && line[index] == language->escape) {
                if (context->string_visible) comments[index] = line[index];
                escaped = TRUE; continue;
            }
            if (g_str_has_prefix(line + index, context->string_end)) {
                gsize end_length = strlen(context->string_end);
                if (context->string_double && line[index + end_length] == context->string_end[0]) {
                    index += end_length;
                    continue;
                }
                index += end_length - 1;
                g_clear_pointer(&context->string_end, g_free);
                context->string_multiline = context->string_raw = context->string_double = context->string_visible = FALSE;
            } else if (context->string_visible) comments[index] = line[index];
            continue;
        }
        gboolean matched = FALSE;
        if (language->block_levels && g_str_has_prefix(line + index, "--[")) {
            gsize cursor = index + 3;
            while (line[cursor] == '=') cursor++;
            if (line[cursor] == '[') {
                char *levels = g_strndup(line + index + 3, cursor - index - 3);
                context->block_open = g_strndup(line + index, cursor - index + 1);
                context->block_close = g_strdup_printf("]%s]", levels);
                g_free(levels); context->block_depth = 1; index = cursor; matched = TRUE;
            }
        }
        for (guint block = 0; !matched && language->blocks[block]; block += 2) {
            if (g_str_has_prefix(line + index, language->blocks[block])) {
                context->block_open = g_strdup(language->blocks[block]);
                context->block_close = g_strdup(language->blocks[block + 1]);
                context->block_depth = 1; index += strlen(context->block_open) - 1; matched = TRUE;
            }
        }
        if (matched) { first = FALSE; continue; }
        for (guint marker = 0; language->line[marker]; marker++) {
            if (g_str_has_prefix(line + index, language->line[marker]) &&
                (!language->line_start_only || first) &&
                (!language->line_word_start || index == 0 || line[index - 1] == ' ' || line[index - 1] == '\t')) {
                index += strlen(language->line[marker]);
                memcpy(comments + index, line + index, length - index);
                matched = TRUE; break;
            }
        }
        if (matched) break;
        for (guint triple = 0; language->triples[triple]; triple++) {
            if (g_str_has_prefix(line + index, language->triples[triple])) {
                context->string_end = g_strdup(language->triples[triple]);
                context->string_multiline = TRUE;
                context->string_visible = language->docstrings && context->python_docstrings;
                index += strlen(language->triples[triple]) - 1; matched = TRUE; break;
            }
        }
        if (matched) { first = FALSE; continue; }
        if (todo_comments_raw(context, line, &index)) { first = FALSE; continue; }
        for (guint quote = 0; language->strings[quote]; quote++) {
            if (line[index] == language->strings[quote][0]) {
                context->string_end = g_strdup(language->strings[quote]);
                context->string_double = line[index] == '\'' &&
                    (!strcmp(language->id, "sql") || !strcmp(language->id, "yaml") ||
                     !strcmp(language->id, "pascal") || !strcmp(language->id, "fortran"));
                matched = TRUE; break;
            }
        }
        if (matched) { first = FALSE; continue; }
        if (language->heredoc && line[index] == '<' && line[index + 1] == '<') {
            todo_comments_heredoc(context, line, &index);
            first = FALSE; continue;
        }
        if (language->text && context->markdown_text) comments[index] = line[index];
        if (!g_ascii_isspace(line[index])) first = FALSE;
    }
    if (context->string_end && !context->string_multiline && !escaped) {
        g_clear_pointer(&context->string_end, g_free);
        context->string_double = context->string_visible = FALSE;
    }
    return comments;
}

#endif