#ifndef NIEVES_TODO_LANGUAGES_H
#define NIEVES_TODO_LANGUAGES_H

typedef struct {
    char *id, *name, *origin;
    char **extensions, **names, **line, **blocks, **strings, **triples;
    char *raw;
    char escape, template_character;
    gboolean line_word_start, line_start_only, block_nested, block_levels;
    gboolean heredoc, docstrings, text, user;
    guint line_number;
} TodoLanguage;

static void todo_language_free(gpointer data)
{
    TodoLanguage *language = data;
    g_free(language->id); g_free(language->name); g_free(language->origin);
    g_strfreev(language->extensions); g_strfreev(language->names); g_strfreev(language->line);
    g_strfreev(language->blocks); g_strfreev(language->strings); g_strfreev(language->triples);
    g_free(language->raw); g_free(language);
}

static char **todo_language_words(const char *value, const char *separators)
{
    char **parts = g_strsplit_set(value != NULL ? value : "", separators, -1);
    GPtrArray *words = g_ptr_array_new_with_free_func(g_free);
    for (guint index = 0; parts[index] != NULL; index++)
        if (*parts[index] != '\0') g_ptr_array_add(words, g_strdup(parts[index]));
    g_strfreev(parts);
    g_ptr_array_add(words, NULL);
    return (char **)g_ptr_array_free(words, FALSE);
}

static gboolean todo_language_boolean(GHashTable *values, const char *key, gboolean *result)
{
    const char *value = g_hash_table_lookup(values, key);
    if (value == NULL || strcmp(value, "false") == 0) { *result = FALSE; return TRUE; }
    if (strcmp(value, "true") == 0) { *result = TRUE; return TRUE; }
    return FALSE;
}

static void todo_language_add(GPtrArray *languages, const char *origin, guint section_line,
                              const char *id, GHashTable *values, gboolean user, gboolean invalid)
{
    TodoLanguage *language;
    const char *value;
    if (id == NULL) return;
    language = g_new0(TodoLanguage, 1);
    language->id = g_strdup(id); language->origin = g_strdup(origin);
    language->user = user; language->line_number = section_line;
    language->name = g_strdup(g_hash_table_lookup(values, "name"));
    language->extensions = todo_language_words(g_hash_table_lookup(values, "extensions"), " \t");
    language->names = todo_language_words(g_hash_table_lookup(values, "names"), " \t");
    language->line = todo_language_words(g_hash_table_lookup(values, "line"), " \t");
    language->blocks = todo_language_words(g_hash_table_lookup(values, "block"), " \t|");
    value = g_hash_table_lookup(values, "block");
    if (value != NULL && *value) {
        char **pairs = g_strsplit(value, "|", -1);
        for (guint index = 0; pairs[index]; index++) {
            char **tokens = todo_language_words(pairs[index], " \t");
            if (g_strv_length(tokens) != 2) invalid = TRUE;
            g_strfreev(tokens);
        }
        g_strfreev(pairs);
    }
    language->strings = todo_language_words(g_hash_table_lookup(values, "strings"), " \t");
    language->triples = todo_language_words(g_hash_table_lookup(values, "triple_strings"), " \t");
    value = g_hash_table_lookup(values, "raw");
    language->raw = g_strdup(value != NULL ? value : "none");
    if (strcmp(language->raw, "none") && strcmp(language->raw, "rust") && strcmp(language->raw, "cpp") &&
        strcmp(language->raw, "go") && strcmp(language->raw, "csharp")) invalid = TRUE;
    value = g_hash_table_lookup(values, "escape");
    if (value != NULL && strlen(value) != 1) invalid = TRUE;
    else if (value != NULL) language->escape = *value;
    value = g_hash_table_lookup(values, "template_strings");
    if (value != NULL && strlen(value) != 1) invalid = TRUE;
    else if (value != NULL) language->template_character = *value;
    if (!todo_language_boolean(values, "line_word_start", &language->line_word_start) ||
        !todo_language_boolean(values, "line_start_only", &language->line_start_only) ||
        !todo_language_boolean(values, "block_nested", &language->block_nested) ||
        !todo_language_boolean(values, "block_levels", &language->block_levels) ||
        !todo_language_boolean(values, "heredoc", &language->heredoc) ||
        !todo_language_boolean(values, "docstrings", &language->docstrings) ||
        !todo_language_boolean(values, "text", &language->text)) invalid = TRUE;
    if (language->name == NULL || !*language->name ||
        (!language->extensions[0] && !language->names[0]) || g_strv_length(language->blocks) % 2) invalid = TRUE;
    for (guint index = 0; language->strings[index]; index++)
        if (strlen(language->strings[index]) != 1) invalid = TRUE;
    for (guint index = 0; language->triples[index]; index++)
        if (strlen(language->triples[index]) != 3 || language->triples[index][0] != language->triples[index][1] ||
            language->triples[index][1] != language->triples[index][2]) invalid = TRUE;
    for (guint index = 0; language->extensions[index]; index++) {
        char *lower = g_ascii_strdown(language->extensions[index], -1);
        if (strchr(lower, '.')) invalid = TRUE;
        g_free(language->extensions[index]); language->extensions[index] = lower;
    }
    if (invalid) {
        fprintf(stderr, "todo: %s:%u: sección de lenguaje inválida [%s]\n", origin, section_line, id);
        todo_language_free(language);
        return;
    }
    for (guint index = 0; index < languages->len; index++) {
        TodoLanguage *previous = g_ptr_array_index(languages, index);
        if (strcmp(previous->id, id) == 0) {
            if (user && !previous->user) { g_ptr_array_remove_index(languages, index); break; }
            fprintf(stderr, "todo: %s:%u: lenguaje duplicado [%s]\n", origin, section_line, id);
            todo_language_free(language);
            return;
        }
    }
    g_ptr_array_add(languages, language);
}

static void todo_languages_load_file(GPtrArray *languages, const char *path, gboolean user, GChecksum *fingerprint)
{
    static const char *valid_keys[] = {"name", "extensions", "names", "line", "line_word_start", "line_start_only",
        "block", "block_nested", "block_levels", "strings", "triple_strings", "template_strings", "raw", "escape",
        "heredoc", "docstrings", "text", NULL};
    char *contents = NULL, *id = NULL;
    char **lines;
    guint section_line = 0;
    gboolean invalid = FALSE;
    GHashTable *values = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    if (!g_file_get_contents(path, &contents, NULL, NULL)) { g_hash_table_unref(values); return; }
    if (fingerprint != NULL) g_checksum_update(fingerprint, (const guchar *)contents, strlen(contents) + 1);
    lines = g_strsplit(contents, "\n", -1);
    for (guint index = 0; lines[index]; index++) {
        char *line = g_strstrip(lines[index]);
        if (!*line || *line == '#' || *line == ';') continue;
        if (*line == '[') {
            todo_language_add(languages, path, section_line, id, values, user, invalid);
            g_clear_pointer(&id, g_free); g_hash_table_remove_all(values); invalid = FALSE;
            section_line = index + 1;
            gsize length = strlen(line);
            if (length < 8 || line[length - 1] != ']' || !g_str_has_prefix(line, "[lang.")) {
                fprintf(stderr, "todo: %s:%u: sección inválida\n", path, section_line);
                continue;
            }
            id = g_strndup(line + 6, length - 7);
            for (const char *cursor = id; *cursor; cursor++)
                if (!g_ascii_islower(*cursor) && !g_ascii_isdigit(*cursor) && *cursor != '-') invalid = TRUE;
            if (!*id) invalid = TRUE;
            continue;
        }
        char *separator = strchr(line, '=');
        if (id == NULL || separator == NULL) {
            fprintf(stderr, "todo: %s:%u: regla inválida\n", path, index + 1);
            invalid = TRUE; continue;
        }
        *separator = '\0';
        char *key = g_strstrip(line), *value = g_strstrip(separator + 1);
        gboolean known = FALSE;
        for (guint candidate = 0; valid_keys[candidate]; candidate++)
            if (strcmp(key, valid_keys[candidate]) == 0) { known = TRUE; break; }
        if (!known || g_hash_table_contains(values, key)) {
            fprintf(stderr, "todo: %s:%u: clave inválida o duplicada: %s\n", path, index + 1, key);
            invalid = TRUE;
        } else g_hash_table_insert(values, g_strdup(key), g_strdup(value));
    }
    todo_language_add(languages, path, section_line, id, values, user, invalid);
    g_free(id); g_strfreev(lines); g_free(contents); g_hash_table_unref(values);
}

static void todo_languages_warn_duplicates(GPtrArray *languages)
{
    GHashTable *extensions[2] = {g_hash_table_new(g_str_hash, g_str_equal), g_hash_table_new(g_str_hash, g_str_equal)};
    GHashTable *names[2] = {g_hash_table_new(g_str_hash, g_str_equal), g_hash_table_new(g_str_hash, g_str_equal)};
    for (guint index = 0; index < languages->len; index++) {
        TodoLanguage *language = g_ptr_array_index(languages, index);
        for (guint kind = 0; kind < 2; kind++) {
            char **tokens = kind ? language->names : language->extensions;
            GHashTable *seen = kind ? names[language->user] : extensions[language->user];
            for (guint token = 0; tokens[token]; token++) {
                if (g_hash_table_contains(seen, tokens[token]))
                    fprintf(stderr, "todo: %s:%u: %s duplicado: %s\n", language->origin, language->line_number,
                            kind ? "nombre" : "extensión", tokens[token]);
                else g_hash_table_add(seen, tokens[token]);
            }
        }
    }
    for (guint index = 0; index < 2; index++) { g_hash_table_unref(extensions[index]); g_hash_table_unref(names[index]); }
}

static GPtrArray *todo_languages_load(const char *included, const char *user, GChecksum *fingerprint)
{
    GPtrArray *languages = g_ptr_array_new_with_free_func(todo_language_free);
    todo_languages_load_file(languages, included, FALSE, fingerprint);
    todo_languages_load_file(languages, user, TRUE, fingerprint);
    todo_languages_warn_duplicates(languages);
    return languages;
}

static const TodoLanguage *todo_language_for_path(GPtrArray *languages, const char *path)
{
    char *basename = g_path_get_basename(path);
    const char *dot = strrchr(basename, '.');
    char *extension = dot != NULL ? g_ascii_strdown(dot + 1, -1) : NULL;
    const TodoLanguage *result = NULL;
    for (gint priority = 1; priority >= 0 && result == NULL; priority--) {
        for (guint kind = 0; kind < 2 && result == NULL; kind++) {
            for (guint index = 0; index < languages->len && result == NULL; index++) {
                TodoLanguage *language = g_ptr_array_index(languages, index);
                if (language->user != (gboolean)priority) continue;
                char **tokens = kind ? language->extensions : language->names;
                const char *target = kind ? extension : basename;
                for (guint token = 0; target && tokens[token]; token++)
                    if (strcmp(tokens[token], target) == 0) { result = language; break; }
            }
        }
    }
    g_free(extension); g_free(basename);
    return result;
}

static gboolean todo_language_paths(char **included, char **user)
{
    char *executable = g_file_read_link("/proc/self/exe", NULL);
    if (executable == NULL) return FALSE;
    char *binary = g_path_get_dirname(executable);
    char *base = g_path_get_dirname(binary);
    *included = g_build_filename(base, "share", "nieves-terminal", "todo", "languages.ini", NULL);
    if (!g_file_test(*included, G_FILE_TEST_IS_REGULAR)) {
        char *library = g_path_get_dirname(base);
        char *prefix = g_path_get_dirname(library);
        g_free(*included);
        *included = g_build_filename(prefix, "share", "nieves-terminal", "todo", "languages.ini", NULL);
        g_free(prefix); g_free(library);
    }
    const char *config_home = g_getenv("XDG_CONFIG_HOME");
    char *config = config_home != NULL && g_path_is_absolute(config_home) ?
        g_strdup(config_home) : g_build_filename(g_get_home_dir(), ".config", NULL);
    *user = g_build_filename(config, "nieves-terminal", "todo", "languages.ini", NULL);
    gboolean found = g_file_test(*included, G_FILE_TEST_IS_REGULAR);
    g_free(config); g_free(base); g_free(binary); g_free(executable);
    return found;
}

#endif