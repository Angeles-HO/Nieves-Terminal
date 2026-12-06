#include "../modules/todo/todo.c"

#include <poll.h>
#include <pty.h>
#include <signal.h>
#include <sys/wait.h>

static gboolean read_until(int descriptor, GString *output, const char *expected)
{
    gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (strstr(output->str, expected) == NULL) {
        struct pollfd input = {descriptor, POLLIN, 0};
        char buffer[2048];
        ssize_t length;
        gint64 remaining = deadline - g_get_monotonic_time();
        if (remaining <= 0 || poll(&input, 1, (int)(remaining / 1000)) <= 0) return FALSE;
        length = read(descriptor, buffer, sizeof(buffer));
        if (length <= 0) return FALSE;
        g_string_append_len(output, buffer, length);
    }
    return TRUE;
}

static void test_pagination(void)
{
    GPtrArray *items = g_ptr_array_new_with_free_func(todo_item_free);
    GString *output = g_string_new(NULL);
    int descriptor, status = 0;
    pid_t child;
    gboolean success;
    for (guint index = 0; index < 25; index++) {
        TodoItem *item = g_new0(TodoItem, 1);
        item->type = g_strdup("TODO");
        item->language = g_strdup("Test");
        item->path = g_strdup("file:1");
        item->task = g_strdup_printf("task-%u", index + 1);
        g_ptr_array_add(items, item);
    }
    fflush(NULL);
    child = forkpty(&descriptor, NULL, NULL, NULL);
    g_assert_cmpint(child, >=, 0);
    if (child == 0) { todo_print(items); fflush(stdout); _exit(0); }
    success = read_until(descriptor, output, "< 1/2 >") && write(descriptor, ">\n", 2) == 2 &&
              read_until(descriptor, output, "21 | TODO | Test | file:1 | task-21") &&
              read_until(descriptor, output, "< 2/2 >") && write(descriptor, "q\n", 2) == 2;
    if (!success) kill(child, SIGKILL);
    waitpid(child, &status, 0);
    close(descriptor);
    g_assert_true(success);
    g_assert_true(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    g_string_free(output, TRUE);
    g_ptr_array_unref(items);
}

static void test_excluded_directories(void)
{
    static const char *excluded[] = {
        ".git", "node_modules", "vendor", "target", "build", "dist", "out", "bin", "obj",
        ".gradle", ".mvn", ".venv", "venv", "__pycache__", ".pytest_cache", ".idea", ".vscode",
        ".next", ".nuxt", "coverage", ".cache", ".terraform", "Pods"
    };
    for (guint index = 0; index < G_N_ELEMENTS(excluded); index++)
        g_assert_true(todo_skip_directory(excluded[index], NULL));
    g_assert_false(todo_skip_directory("source", NULL));
    g_assert_false(todo_skip_directory("build-vulkan", NULL));
    char *custom[] = {"build-vulkan", "vendor", NULL};
    g_assert_true(todo_skip_directory("build-vulkan", custom));
    g_assert_true(todo_skip_directory("vendor", custom));
    g_assert_false(todo_skip_directory("node_modules", custom));
}

static void test_included_languages_file(void)
{
    GKeyFile *rules = g_key_file_new();
    GError *error = NULL;
    g_assert_true(g_key_file_load_from_file(rules, "share/nieves-terminal/todo/languages.ini", G_KEY_FILE_NONE, &error));
    g_assert_no_error(error);
    g_assert_true(g_key_file_has_group(rules, "lang.typescript"));
    g_assert_true(g_key_file_has_group(rules, "lang.shell"));
    g_key_file_unref(rules);
    GPtrArray *languages = todo_languages_load("share/nieves-terminal/todo/languages.ini", "/nonexistent", NULL);
    g_assert_cmpuint(languages->len, ==, 38);
    const TodoLanguage *language = todo_language_for_path(languages, "src/test.TS");
    g_assert_nonnull(language);
    g_assert_cmpstr(language->name, ==, "TypeScript");
    language = todo_language_for_path(languages, "Dockerfile");
    g_assert_nonnull(language);
    g_assert_cmpstr(language->id, ==, "dockerfile");
    g_assert_null(todo_language_for_path(languages, "ambiguous.m"));
    g_ptr_array_unref(languages);
}

static void test_language_overrides(void)
{
    GError *error = NULL;
    char *root = g_dir_make_tmp("nieves-todo-languages-XXXXXX", &error);
    char *included = g_build_filename(root, "included.ini", NULL);
    char *user = g_build_filename(root, "user.ini", NULL);
    const char *included_text =
        "[lang.java]\nname=Java\nextensions=java\nline=//\n"
        "[lang.first]\nname=First\nextensions=dup\nline=#\n"
        "[lang.second]\nname=Second\nextensions=dup other\nline=#\n"
        "[lang.badkey]\nname=Bad\nextensions=bad\nunknown=value\n"
        "[lang.badblock]\nname=Bad block\nextensions=bad2\nblock=/* */ | {\n"
        "[lang.badpairs]\nname=Bad pairs\nextensions=bad3\nblock=/* | */ { }\n";
    const char *user_text =
        "[lang.java]\nname=Custom Java\nextensions=java\nline=#\n"
        "[lang.extra]\nname=Extra\nextensions=xyz dup\nnames=Special\nline=;\n";
    g_assert_no_error(error);
    g_assert_true(g_file_set_contents(included, included_text, -1, &error));
    g_assert_true(g_file_set_contents(user, user_text, -1, &error));
    GPtrArray *languages = todo_languages_load(included, user, NULL);
    g_assert_cmpuint(languages->len, ==, 4);
    g_assert_cmpstr(todo_language_for_path(languages, "test.java")->name, ==, "Custom Java");
    g_assert_cmpstr(todo_language_for_path(languages, "test.dup")->name, ==, "Extra");
    g_assert_cmpstr(todo_language_for_path(languages, "test.other")->name, ==, "Second");
    g_assert_cmpstr(todo_language_for_path(languages, "Special")->name, ==, "Extra");
    g_assert_null(todo_language_for_path(languages, "test.bad"));
    g_assert_null(todo_language_for_path(languages, "test.bad2"));
    g_assert_null(todo_language_for_path(languages, "test.bad3"));
    g_ptr_array_unref(languages);
    languages = todo_languages_load(included, "/nonexistent", NULL);
    g_assert_cmpstr(todo_language_for_path(languages, "test.dup")->name, ==, "First");
    g_ptr_array_unref(languages);
    g_remove(included); g_remove(user); g_rmdir(root);
    g_free(included); g_free(user); g_free(root);
}

static void test_comment_masks(void)
{
    static const struct { const char *path, *source; gboolean visible; } cases[] = {
        {"test.sh", "echo \"ERROR: not a task\" # TODO: actual", TRUE},
        {"test.sh", "echo value#ERROR: not a comment", FALSE},
        {"test.py", "x = 'TODO: not a task'", FALSE},
        {"test.py", "x = 1 # TODO: actual", TRUE},
        {"test.c", "char *s = \"// TODO: not a task\";", FALSE},
        {"test.c", "int x; /* TODO: actual */", TRUE},
        {"test.sql", "SELECT 'TODO: not a task';", FALSE},
        {"test.html", "<p>TODO: not a task</p>", FALSE},
        {"test.html", "<!-- TODO: actual -->", TRUE},
        {"test.ini", "x=# TODO: not a comment", FALSE}
    };
    GPtrArray *languages = todo_languages_load("share/nieves-terminal/todo/languages.ini", "/nonexistent", NULL);
    for (guint index = 0; index < G_N_ELEMENTS(cases); index++) {
        TodoCommentContext context = {0};
        context.language = todo_language_for_path(languages, cases[index].path);
        g_assert_nonnull(context.language);
        char *mask = todo_comments_mask(&context, cases[index].source);
        g_assert_cmpint(strstr(mask, "TODO:") != NULL, ==, cases[index].visible);
        g_free(mask); todo_comments_clear(&context);
    }
    TodoCommentContext shell = {0};
    shell.language = todo_language_for_path(languages, "test.sh");
    char *mask = todo_comments_mask(&shell, "cat <<-'END' # TODO: actual");
    g_assert_nonnull(strstr(mask, "TODO:")); g_free(mask);
    mask = todo_comments_mask(&shell, "# TODO: heredoc text");
    g_assert_null(strstr(mask, "TODO:")); g_free(mask);
    mask = todo_comments_mask(&shell, "\tEND"); g_free(mask);
    mask = todo_comments_mask(&shell, "# TODO: after heredoc");
    g_assert_nonnull(strstr(mask, "TODO:")); g_free(mask); todo_comments_clear(&shell);
    TodoCommentContext php = {0};
    php.language = todo_language_for_path(languages, "test.php");
    mask = todo_comments_mask(&php, "$text = <<<'END'"); g_free(mask);
    mask = todo_comments_mask(&php, "// TODO: heredoc text");
    g_assert_null(strstr(mask, "TODO:")); g_free(mask);
    mask = todo_comments_mask(&php, "END;"); g_free(mask);
    mask = todo_comments_mask(&php, "// TODO: after heredoc");
    g_assert_nonnull(strstr(mask, "TODO:")); g_free(mask); todo_comments_clear(&php);
    TodoCommentContext python = {0};
    python.language = todo_language_for_path(languages, "test.py");
    mask = todo_comments_mask(&python, "\"\"\"TODO: documentation\"\"\"");
    g_assert_null(strstr(mask, "TODO:")); g_free(mask);
    python.python_docstrings = TRUE;
    mask = todo_comments_mask(&python, "\"\"\"TODO: documentation\"\"\"");
    g_assert_nonnull(strstr(mask, "TODO:")); g_free(mask); todo_comments_clear(&python);
    TodoCommentContext markdown = {0};
    markdown.language = todo_language_for_path(languages, "test.md");
    mask = todo_comments_mask(&markdown, "TODO: text");
    g_assert_null(strstr(mask, "TODO:")); g_free(mask);
    markdown.markdown_text = TRUE;
    mask = todo_comments_mask(&markdown, "TODO: text");
    g_assert_nonnull(strstr(mask, "TODO:")); g_free(mask); todo_comments_clear(&markdown);
    TodoCommentContext lua = {0};
    lua.language = todo_language_for_path(languages, "test.lua");
    mask = todo_comments_mask(&lua, "--[==[ TODO: level");
    g_assert_nonnull(strstr(mask, "TODO:")); g_free(mask);
    mask = todo_comments_mask(&lua, "still comment ]==] local text = 'TODO: hidden'");
    g_assert_null(strstr(mask, "TODO:")); g_free(mask); todo_comments_clear(&lua);
    static const struct { const char *path, *source; } raw_cases[] = {
        {"test.cpp", "auto x = R\"tag(\" // TODO: fake )tag\"; // BUG: real"},
        {"test.rs", "let x = br##\"\" // TODO: fake \"##; // BUG: real"},
        {"test.cs", "var x = \"\"\"text \" // TODO: fake \"\"\"; // BUG: real"},
        {"test.kt", "/* outer /* nested */ TODO: real */"}
    };
    for (guint index = 0; index < G_N_ELEMENTS(raw_cases); index++) {
        TodoCommentContext raw = {0};
        raw.language = todo_language_for_path(languages, raw_cases[index].path);
        mask = todo_comments_mask(&raw, raw_cases[index].source);
        if (index < 3) { g_assert_null(strstr(mask, "TODO:")); g_assert_nonnull(strstr(mask, "BUG:")); }
        else g_assert_nonnull(strstr(mask, "TODO:"));
        g_free(mask); todo_comments_clear(&raw);
    }
    g_ptr_array_unref(languages);
}

static void test_keyword_formats(void)
{
    static const char *accepted[] = {"TODO: text", "TODO:text", "TODO text", "TODO(name): text",
        "TODO - text", "@todo text", "FIXME: text", "BUG: text", "ERROR: text", "FIX: text"};
    static const char *rejected[] = {"todo: text", "NOTTODO: text", "FIXED: text", "bug: text"};
    GError *error = NULL;
    GRegex *pattern = todo_keyword_pattern(NULL, &error);
    g_assert_no_error(error);
    for (guint index = 0; index < G_N_ELEMENTS(accepted); index++)
        g_assert_true(g_regex_match(pattern, accepted[index], 0, NULL));
    for (guint index = 0; index < G_N_ELEMENTS(rejected); index++)
        g_assert_false(g_regex_match(pattern, rejected[index], 0, NULL));
    g_regex_unref(pattern);
    pattern = todo_keyword_pattern("NOTE,BUG", &error);
    g_assert_no_error(error);
    g_assert_true(g_regex_match(pattern, "NOTE: text", 0, NULL));
    g_assert_false(g_regex_match(pattern, "TODO: text", 0, NULL));
    g_assert_false(g_regex_match(pattern, "@todo text", 0, NULL));
    g_regex_unref(pattern);
    pattern = todo_keyword_pattern("bad", &error);
    g_assert_null(pattern); g_assert_error(error, G_OPTION_ERROR, G_OPTION_ERROR_BAD_VALUE); g_clear_error(&error);
}

static JsonNode *test_todo_command(const char *project, const char *state, const char *config,
                                   const char *const *options, int expected)
{
    GSubprocessLauncher *launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE);
    GPtrArray *arguments = g_ptr_array_new();
    GError *error = NULL;
    g_subprocess_launcher_set_cwd(launcher, project);
    g_subprocess_launcher_setenv(launcher, "XDG_STATE_HOME", state, TRUE);
    g_subprocess_launcher_setenv(launcher, "XDG_CONFIG_HOME", config, TRUE);
    g_ptr_array_add(arguments, (gpointer)g_getenv("NIEVES_TEST_SHELL"));
    g_ptr_array_add(arguments, "--internal"); g_ptr_array_add(arguments, "todo"); g_ptr_array_add(arguments, "--json");
    for (guint index = 0; options != NULL && options[index]; index++) g_ptr_array_add(arguments, (gpointer)options[index]);
    g_ptr_array_add(arguments, NULL);
    GSubprocess *process = g_subprocess_launcher_spawnv(launcher, (const char *const *)arguments->pdata, &error);
    g_assert_no_error(error); g_assert_nonnull(process);
    char *output = NULL, *stderr_text = NULL;
    g_assert_true(g_subprocess_communicate_utf8(process, NULL, NULL, &output, &stderr_text, &error));
    g_assert_no_error(error); g_assert_cmpint(g_subprocess_get_exit_status(process), ==, expected);
    JsonParser *parser = json_parser_new();
    g_assert_true(json_parser_load_from_data(parser, output, -1, &error)); g_assert_no_error(error);
    JsonNode *node = json_node_copy(json_parser_get_root(parser));
    g_free(output); g_free(stderr_text); g_object_unref(parser); g_object_unref(process);
    g_object_unref(launcher); g_ptr_array_unref(arguments);
    return node;
}

static gboolean test_todo_has_path(JsonNode *node, const char *path)
{
    JsonArray *items = json_object_get_array_member(json_node_get_object(node), "items");
    for (guint index = 0; index < json_array_get_length(items); index++) {
        JsonObject *item = json_array_get_object_element(items, index);
        if (g_str_has_prefix(json_object_get_string_member(item, "path"), path)) return TRUE;
    }
    return FALSE;
}

static void test_remove_tree(const char *path)
{
    GDir *directory = g_dir_open(path, 0, NULL);
    if (directory == NULL) { g_remove(path); return; }
    const char *name;
    while ((name = g_dir_read_name(directory)) != NULL) {
        char *child = g_build_filename(path, name, NULL);
        struct stat status;
        if (g_lstat(child, &status) == 0 && S_ISDIR(status.st_mode)) test_remove_tree(child);
        else g_remove(child);
        g_free(child);
    }
    g_dir_close(directory); g_rmdir(path);
}

static void test_traversal_options(void)
{
    GError *error = NULL;
    char *root = g_dir_make_tmp("nieves-todo-traversal-XXXXXX", &error);
    char *project = g_build_filename(root, "project", NULL);
    char *state = g_build_filename(root, "state", NULL);
    char *config = g_build_filename(root, "config", NULL);
    const char *directories[] = {"src/legacy", "dist", "node_modules/paquete"};
    const char *files[] = {"src/current.c", "src/ignored.c", "src/legacy/old.c", "dist/generated.c", "node_modules/paquete/code.c"};
    g_assert_no_error(error);
    for (guint index = 0; index < G_N_ELEMENTS(directories); index++) {
        char *path = g_build_filename(project, directories[index], NULL);
        g_assert_cmpint(g_mkdir_with_parents(path, 0700), ==, 0); g_free(path);
    }
    for (guint index = 0; index < G_N_ELEMENTS(files); index++) {
        char *path = g_build_filename(project, files[index], NULL);
        g_assert_true(g_file_set_contents(path, "// TODO: task\n", -1, &error)); g_free(path);
    }
    JsonNode *node = test_todo_command(project, state, config, NULL, 0);
    g_assert_true(test_todo_has_path(node, "src/current.c:"));
    g_assert_false(test_todo_has_path(node, "node_modules/"));
    g_assert_false(test_todo_has_path(node, "dist/")); json_node_free(node);
    const char *selected[] = {"--include", "node_modules/paquete", "--exclude", "src/legacy", NULL};
    node = test_todo_command(project, state, config, selected, 0);
    g_assert_true(test_todo_has_path(node, "node_modules/paquete/code.c:"));
    g_assert_false(test_todo_has_path(node, "src/legacy/")); json_node_free(node);
    char *outside_file = g_build_filename(root, "outside", NULL);
    char *link = g_build_filename(project, "linked", NULL);
    g_assert_true(g_file_set_contents(outside_file, "// TODO: outside\n", -1, &error));
    g_assert_cmpint(symlink(outside_file, link), ==, 0);
    const char *outside[] = {"--include", "../outside", NULL};
    node = test_todo_command(project, state, config, outside, 2); json_node_free(node);
    const char *linked[] = {"--include", "linked", NULL};
    node = test_todo_command(project, state, config, linked, 2); json_node_free(node);
    char *git = g_find_program_in_path("git");
    if (git != NULL) {
        const char *arguments[] = {git, "-C", project, "init", "-q", NULL};
        GSubprocess *process = g_subprocess_newv(arguments, G_SUBPROCESS_FLAGS_STDERR_PIPE, &error);
        g_assert_no_error(error); g_assert_true(g_subprocess_wait_check(process, NULL, &error));
        g_assert_no_error(error); g_object_unref(process);
        char *ignore = g_build_filename(project, ".gitignore", NULL);
        char *git_source = g_build_filename(project, ".git", "private.c", NULL);
        g_assert_true(g_file_set_contents(git_source, "// TODO: internal\n", -1, &error));
        g_assert_true(g_file_set_contents(ignore, "dist/\nnode_modules/\nsrc/ignored.c\n", -1, &error));
        node = test_todo_command(project, state, config, NULL, 0);
        g_assert_true(test_todo_has_path(node, "src/current.c:"));
        g_assert_false(test_todo_has_path(node, "dist/"));
        g_assert_false(test_todo_has_path(node, "src/ignored.c:")); json_node_free(node);
        const char *no_ignore[] = {"--no-gitignore", NULL};
        node = test_todo_command(project, state, config, no_ignore, 0);
        g_assert_true(test_todo_has_path(node, "src/ignored.c:"));
        g_assert_false(test_todo_has_path(node, "dist/")); json_node_free(node);
        const char *include_dist[] = {"--include", "dist", NULL};
        node = test_todo_command(project, state, config, include_dist, 0);
        g_assert_true(test_todo_has_path(node, "dist/generated.c:")); json_node_free(node);
        const char *include_all[] = {"--include", ".", NULL};
        node = test_todo_command(project, state, config, include_all, 0);
        g_assert_false(test_todo_has_path(node, ".git/private.c:")); json_node_free(node);
        const char *include_git[] = {"--include", ".git", NULL};
        node = test_todo_command(project, state, config, include_git, 0);
        g_assert_false(test_todo_has_path(node, ".git/private.c:")); json_node_free(node);
        g_free(git_source); g_free(ignore); g_free(git);
    } else g_test_message("Git not available; Git traversal not tested");
    test_remove_tree(root);
    g_free(link); g_free(outside_file); g_free(config); g_free(state); g_free(project); g_free(root);
}

static void test_cache_stats(JsonNode *node, guint opened, guint analyzed, guint cached)
{
    JsonObject *object = json_node_get_object(node);
    g_assert_cmpint(json_object_get_int_member(object, "opened"), ==, opened);
    g_assert_cmpint(json_object_get_int_member(object, "analyzed"), ==, analyzed);
    g_assert_cmpint(json_object_get_int_member(object, "cached"), ==, cached);
}

static void test_task_formats(void)
{
    GError *error = NULL;
    char *root = g_dir_make_tmp("nieves-todo-formats-XXXXXX", &error);
    char *project = g_build_filename(root, "project", NULL);
    char *state = g_build_filename(root, "state", NULL);
    char *config = g_build_filename(root, "config", NULL);
    char *source = g_build_filename(project, "source.c", NULL);
    g_assert_no_error(error); g_assert_cmpint(g_mkdir_with_parents(project, 0700), ==, 0);
    g_assert_true(g_file_set_contents(source, "//TODO:no space\n// TODO: spaced\n//TODO(owner): owned\n"
        "//TODO - dash\n// @todo document\nconst char *text = \"TODO: not a task\";\n"
        "// todo: lowercase\n// NOTTODO: ignored\n", -1, &error));
    JsonNode *node = test_todo_command(project, state, config, NULL, 0);
    JsonArray *items = json_object_get_array_member(json_node_get_object(node), "items");
    g_assert_cmpuint(json_array_get_length(items), ==, 5);
    g_assert_cmpstr(json_object_get_string_member(json_array_get_object_element(items, 4), "type"), ==, "TODO");
    json_node_free(node);
    char *config_dir = g_build_filename(config, "nieves-terminal", "todo", NULL);
    char *rules = g_build_filename(config_dir, "languages.ini", NULL);
    char *javascript = g_build_filename(project, "custom.js", NULL);
    g_assert_cmpint(g_mkdir_with_parents(config_dir, 0700), ==, 0);
    g_assert_true(g_file_set_contents(rules, "[lang.javascript]\nname=Custom JS\nextensions=js\n"
        "line=#\nblock=/* */\nstrings=\" '\ntemplate_strings=`\nescape=\\\n", -1, &error));
    g_assert_true(g_file_set_contents(javascript, "const text = `# TODO: fake ${'`'}`; # TODO: actual\n", -1, &error));
    node = test_todo_command(project, state, config, NULL, 0);
    test_cache_stats(node, 2, 2, 0);
    items = json_object_get_array_member(json_node_get_object(node), "items");
    g_assert_cmpuint(json_array_get_length(items), ==, 6);
    g_assert_true(test_todo_has_path(node, "custom.js:1"));
    json_node_free(node); test_remove_tree(root);
    g_free(javascript); g_free(rules); g_free(config_dir);
    g_free(source); g_free(config); g_free(state); g_free(project); g_free(root);
}

static void test_incremental_cache(void)
{
    GError *error = NULL;
    char *root = g_dir_make_tmp("nieves-todo-cache-XXXXXX", &error);
    char *project = g_build_filename(root, "project", NULL);
    char *state = g_build_filename(root, "state", NULL);
    char *config = g_build_filename(root, "config", NULL);
    char *first = g_build_filename(project, "first.c", NULL);
    char *second = g_build_filename(project, "second.c", NULL);
    char *third = g_build_filename(project, "third.c", NULL);
    g_assert_no_error(error);
    g_assert_cmpint(g_mkdir_with_parents(project, 0700), ==, 0);
    g_assert_true(g_file_set_contents(first, "// TODO: first\n", -1, &error));
    g_assert_true(g_file_set_contents(second, "// TODO: second\n", -1, &error));
    JsonNode *node = test_todo_command(project, state, config, NULL, 0);
    test_cache_stats(node, 2, 2, 0); json_node_free(node);
    node = test_todo_command(project, state, config, NULL, 0);
    test_cache_stats(node, 0, 0, 2); json_node_free(node);
    struct stat status;
    g_assert_cmpint(g_stat(first, &status), ==, 0);
    struct timespec times[] = {status.st_atim, status.st_mtim};
    times[1].tv_sec++;
    g_assert_cmpint(utimensat(AT_FDCWD, first, times, 0), ==, 0);
    node = test_todo_command(project, state, config, NULL, 0);
    test_cache_stats(node, 1, 0, 2); json_node_free(node);
    g_assert_true(g_file_set_contents(first, "// TODO: changed\n", -1, &error));
    node = test_todo_command(project, state, config, NULL, 0);
    test_cache_stats(node, 1, 1, 1); json_node_free(node);
    g_assert_cmpint(g_remove(second), ==, 0);
    g_assert_true(g_file_set_contents(third, "// TODO: third\n", -1, &error));
    node = test_todo_command(project, state, config, NULL, 0);
    test_cache_stats(node, 1, 1, 1); json_node_free(node);
    char *hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, project, -1);
    char *cache_name = g_strconcat(hash, ".cache", NULL);
    char *cache_path = g_build_filename(state, "nieves-terminal", "todo", cache_name, NULL);
    g_assert_cmpint(g_stat(cache_path, &status), ==, 0);
    g_assert_cmpint(status.st_mode & 0777, ==, 0600);
    GKeyFile *cache = g_key_file_new();
    g_assert_true(g_key_file_load_from_file(cache, cache_path, G_KEY_FILE_NONE, &error));
    char *deleted_group = todo_cache_group("second.c");
    g_assert_false(g_key_file_has_group(cache, deleted_group));
    g_free(deleted_group); g_key_file_unref(cache);
    char *config_dir = g_build_filename(config, "nieves-terminal", NULL);
    char *config_file = g_build_filename(config_dir, "nieves.conf", NULL);
    g_assert_cmpint(g_mkdir_with_parents(config_dir, 0700), ==, 0);
    g_assert_true(g_file_set_contents(config_file, "todo_keywords=BUG\n", -1, &error));
    node = test_todo_command(project, state, config, NULL, 0);
    test_cache_stats(node, 2, 2, 0); json_node_free(node);
    const char *force[] = {"--force", NULL};
    node = test_todo_command(project, state, config, force, 0);
    test_cache_stats(node, 2, 2, 0); json_node_free(node);
    test_remove_tree(root);
    g_free(config_file); g_free(config_dir); g_free(cache_path); g_free(cache_name); g_free(hash);
    g_free(third); g_free(second); g_free(first); g_free(config); g_free(state); g_free(project); g_free(root);
}

static void test_discarded_task(void)
{
    GError *error = NULL;
    char *root = g_dir_make_tmp("nieves-todo-discard-XXXXXX", &error);
    char *project = g_build_filename(root, "project", NULL);
    char *state = g_build_filename(root, "state", NULL);
    char *config = g_build_filename(root, "config", NULL);
    char *source = g_build_filename(project, "source.c", NULL);
    g_assert_no_error(error);
    g_assert_cmpint(g_mkdir_with_parents(project, 0700), ==, 0);
    g_assert_true(g_file_set_contents(source, "// TODO: dismissed\nint x = 1;\n// BUG: visible\n", -1, &error));
    JsonNode *node = test_todo_command(project, state, config, NULL, 0);
    g_assert_cmpuint(json_array_get_length(json_object_get_array_member(json_node_get_object(node), "items")), ==, 2);
    json_node_free(node);
    GSubprocessLauncher *launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_PIPE);
    g_subprocess_launcher_set_cwd(launcher, project);
    g_subprocess_launcher_setenv(launcher, "XDG_STATE_HOME", state, TRUE);
    g_subprocess_launcher_setenv(launcher, "XDG_CONFIG_HOME", config, TRUE);
    GSubprocess *process = g_subprocess_launcher_spawn(launcher, &error, g_getenv("NIEVES_TEST_SHELL"),
                                                       "--internal", "todo", "-rm", "1", NULL);
    g_assert_no_error(error); g_assert_true(g_subprocess_wait_check(process, NULL, &error));
    g_assert_no_error(error); g_object_unref(process); g_object_unref(launcher);
    node = test_todo_command(project, state, config, NULL, 0);
    test_cache_stats(node, 0, 0, 1);
    g_assert_cmpuint(json_array_get_length(json_object_get_array_member(json_node_get_object(node), "items")), ==, 1);
    json_node_free(node);
    g_assert_true(g_file_set_contents(source, "// TODO: dismissed\nint x = 2;\n// BUG: visible\n", -1, &error));
    node = test_todo_command(project, state, config, NULL, 0);
    test_cache_stats(node, 1, 1, 0);
    g_assert_cmpuint(json_array_get_length(json_object_get_array_member(json_node_get_object(node), "items")), ==, 1);
    json_node_free(node);
    g_assert_true(g_file_set_contents(source, "// TODO: changed\nint x = 2;\n// BUG: visible\n", -1, &error));
    node = test_todo_command(project, state, config, NULL, 0);
    g_assert_cmpuint(json_array_get_length(json_object_get_array_member(json_node_get_object(node), "items")), ==, 2);
    json_node_free(node);
    char *long_text = g_strnfill(520, 'x');
    char *long_source = g_strdup_printf("// TODO: %s\nint x = 1;\n", long_text);
    g_assert_true(g_file_set_contents(source, long_source, -1, &error));
    node = test_todo_command(project, state, config, NULL, 3); json_node_free(node);
    launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_PIPE);
    g_subprocess_launcher_set_cwd(launcher, project);
    g_subprocess_launcher_setenv(launcher, "XDG_STATE_HOME", state, TRUE);
    g_subprocess_launcher_setenv(launcher, "XDG_CONFIG_HOME", config, TRUE);
    process = g_subprocess_launcher_spawn(launcher, &error, g_getenv("NIEVES_TEST_SHELL"),
                                          "--internal", "todo", "-rm", "1", NULL);
    g_assert_no_error(error); g_assert_true(g_subprocess_wait_check(process, NULL, &error));
    g_assert_no_error(error); g_object_unref(process); g_object_unref(launcher);
    node = test_todo_command(project, state, config, NULL, 0);
    test_cache_stats(node, 0, 0, 1); json_node_free(node);
    g_free(long_source);
    long_source = g_strdup_printf("// TODO: %s\nint x = 2;\n", long_text);
    g_assert_true(g_file_set_contents(source, long_source, -1, &error));
    node = test_todo_command(project, state, config, NULL, 0);
    test_cache_stats(node, 1, 1, 0); json_node_free(node);
    g_free(long_source); g_free(long_text);
    test_remove_tree(root);
    g_free(source); g_free(config); g_free(state); g_free(project); g_free(root);
}

static void test_excluded_config(void)
{
    GError *error = NULL;
    char *root = g_dir_make_tmp("nieves-todo-exclude-XXXXXX", &error);
    char *original = g_get_current_dir();
    char *old_config = g_strdup(g_getenv("XDG_CONFIG_HOME"));
    char *old_state = g_strdup(g_getenv("XDG_STATE_HOME"));
    char *project = g_build_filename(root, "project", NULL);
    char *config_home = g_build_filename(root, "config", NULL);
    char *config_dir = g_build_filename(config_home, "nieves-terminal", NULL);
    char *config = g_build_filename(config_dir, "nieves.conf", NULL);
    char *state = g_build_filename(root, "state", NULL);
    char *excluded = g_build_filename(project, "custom", NULL);
    char *included = g_build_filename(project, "node_modules", NULL);
    char *excluded_file = g_build_filename(excluded, "file.js", NULL);
    char *included_file = g_build_filename(included, "file.js", NULL);
    char *scan_args[] = {"todo", NULL};
    g_assert_no_error(error);
    g_assert_cmpint(g_mkdir_with_parents(config_dir, 0700), ==, 0);
    g_assert_cmpint(g_mkdir_with_parents(excluded, 0700), ==, 0);
    g_assert_cmpint(g_mkdir_with_parents(included, 0700), ==, 0);
    g_assert_true(g_file_set_contents(config, "todo_exclude=custom\n", -1, &error));
    g_assert_true(g_file_set_contents(excluded_file, "// TODO: excluded\n", -1, &error));
    g_assert_true(g_file_set_contents(included_file, "// TODO: included\n", -1, &error));
    g_setenv("XDG_CONFIG_HOME", config_home, TRUE);
    g_setenv("XDG_STATE_HOME", state, TRUE);
    g_assert_cmpint(g_chdir(project), ==, 0);
    g_assert_cmpint(todo_run(1, scan_args, NULL), ==, 0);
    char *hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, project, -1);
    char *state_dir = g_build_filename(state, "nieves-terminal", "todo", NULL);
    char *state_parent = g_build_filename(state, "nieves-terminal", NULL);
    char *snapshot = g_build_filename(state_dir, hash, NULL);
    char *lock = g_strconcat(snapshot, ".lock", NULL);
    GPtrArray *items = g_ptr_array_new_with_free_func(todo_item_free);
    g_assert_true(todo_load(snapshot, items, NULL, &error));
    g_assert_cmpuint(items->len, ==, 1);
    g_assert_cmpstr(((TodoItem *)g_ptr_array_index(items, 0))->task, ==, "TODO: included");
    g_assert_cmpint(g_chdir(original), ==, 0);
    if (old_config != NULL) g_setenv("XDG_CONFIG_HOME", old_config, TRUE); else g_unsetenv("XDG_CONFIG_HOME");
    if (old_state != NULL) g_setenv("XDG_STATE_HOME", old_state, TRUE); else g_unsetenv("XDG_STATE_HOME");
    g_remove(snapshot); g_remove(lock); g_rmdir(state_dir); g_rmdir(state_parent); g_rmdir(state);
    g_remove(excluded_file); g_remove(included_file); g_rmdir(excluded); g_rmdir(included); g_rmdir(project);
    g_remove(config); g_rmdir(config_dir); g_rmdir(config_home); g_rmdir(root);
    g_ptr_array_unref(items);
    g_free(lock); g_free(snapshot); g_free(state_parent); g_free(state_dir); g_free(hash);
    g_free(included_file); g_free(excluded_file); g_free(included); g_free(excluded); g_free(state);
    g_free(config); g_free(config_dir); g_free(config_home); g_free(project); g_free(old_state);
    g_free(old_config); g_free(original); g_free(root);
}

static void test_typescript_comments(void)
{
    const char *source = "const status = { ERROR: {}, BUG: true };\n"
        "const message = 'TODO: not a task';\n"
        "const url = \"https://example.com/ERROR: not a task\";\n"
        "const template = `text\n// FIX: not a task\n`;\n"
        "const nested = `text ${'```'}\n// ERROR: still template text\n${'```'}`;\n"
        "const interpolated = `text ${ {value: `nested ${1 /* TODO: interpolation task */}`} }`;\n"
        "const pattern = /[//] ERROR: not a task/;\n"
        "function regex() { return /[//] BUG: not a task/; }\n"
        "const calculate = () => /[//] FIX: not a task/;\n"
        "const result = \"number\" / 2; // FIX: division task\n"
        "const value = 1; // TODO: real task\n"
        "/*\n * ERROR: real issue\n */ const other = { BUG: false };\n"
        "// BUG: another task\n";
    GError *error = NULL;
    char *root = g_dir_make_tmp("nieves-todo-js-XXXXXX", &error);
    char *path = g_build_filename(root, "sample.ts", NULL);
    TodoScan scan = {0};
    scan.queue = g_async_queue_new();
    scan.pattern = g_regex_new("(?i)\\b(?<type>TODO|FIX|ERROR|BUG): +[^\\r\\n]*", 0, 0, &error);
    g_assert_no_error(error);
    g_assert_true(g_file_set_contents(path, source, -1, &error));
    todo_scan_file(&scan, path, "sample.ts");
    g_assert_cmpuint(scan.count, ==, 5);
    const char *types[] = {"TODO", "FIX", "TODO", "ERROR", "BUG"};
    const char *tasks[] = {"TODO: interpolation task", "FIX: division task", "TODO: real task", "ERROR: real issue", "BUG: another task"};
    for (guint index = 0; index < G_N_ELEMENTS(types); index++) {
        TodoItem *item = g_async_queue_try_pop(scan.queue);
        g_assert_nonnull(item);
        g_assert_cmpstr(item->type, ==, types[index]);
        g_assert_cmpstr(item->task, ==, tasks[index]);
        todo_item_free(item);
    }
    g_regex_unref(scan.pattern);
    g_async_queue_unref(scan.queue);
    g_remove(path);
    g_rmdir(root);
    g_free(path);
    g_free(root);
}

static void test_comments_across_languages(void)
{
    static const struct {
        const char *name;
        const char *source;
        gboolean filters_code;
    } cases[] = {
        {"sample.ts", "const text = 'ERROR: not a task';\n// TODO: line task\n/* BUG: block task */\n", TRUE},
        {"sample.tsx", "const text = 'ERROR: not a task';\n// TODO: line task\n/* BUG: block task */\n", TRUE},
        {"sample.js", "const text = 'ERROR: not a task';\n// TODO: line task\n/* BUG: block task */\n", TRUE},
        {"sample.jsx", "const text = 'ERROR: not a task';\n// TODO: line task\n/* BUG: block task */\n", TRUE},
        {"sample.mjs", "const text = 'ERROR: not a task';\n// TODO: line task\n/* BUG: block task */\n", TRUE},
        {"sample.cjs", "const text = 'ERROR: not a task';\n// TODO: line task\n/* BUG: block task */\n", TRUE},
        {"sample.mts", "const text = 'ERROR: not a task';\n// TODO: line task\n/* BUG: block task */\n", TRUE},
        {"sample.cts", "const text = 'ERROR: not a task';\n// TODO: line task\n/* BUG: block task */\n", TRUE},
        {"sample.py", "text = 'ERROR: not a task'\n# TODO: line task\nvalue = 1  # BUG: inline task\n", FALSE},
        {"sample.sh", "text='ERROR: not a task'\n# TODO: line task\nvalue=1 # BUG: inline task\n", FALSE},
        {"sample.c", "char *text = \"ERROR: not a task\";\n// TODO: line task\n/* BUG: block task */\n", FALSE},
        {"sample.cpp", "const char *text = \"ERROR: not a task\";\n// TODO: line task\n/* BUG: block task */\n", FALSE},
        {"sample.java", "String text = \"ERROR: not a task\";\n// TODO: line task\n/* BUG: block task */\n", FALSE},
        {"sample.kt", "val text = \"ERROR: not a task\"\n// TODO: line task\n/* BUG: block task */\n", FALSE},
        {"sample.sql", "SELECT 'ERROR: not a task';\n-- TODO: line task\n/* BUG: block task */\n", FALSE},
        {"sample.html", "<p>ERROR: not a task</p>\n<!-- TODO: line task -->\n<!-- BUG: block task -->\n", FALSE},
        {"sample.css", "p { content: 'ERROR: not a task'; }\n/* TODO: line task */\n/* BUG: block task */\n", FALSE},
        {"sample.yaml", "text: 'ERROR: not a task'\n# TODO: line task\nvalue: 1 # BUG: inline task\n", FALSE},
    };
    GError *error = NULL;
    char *root = g_dir_make_tmp("nieves-todo-languages-XXXXXX", &error);
    GPtrArray *languages = todo_languages_load("share/nieves-terminal/todo/languages.ini", "/nonexistent", NULL);
    GRegex *pattern = g_regex_new("(?i)\\b(?<type>TODO|FIX|ERROR|BUG): +[^\\r\\n]*", 0, 0, &error);
    g_assert_no_error(error);
    for (guint index = 0; index < G_N_ELEMENTS(cases); index++) {
        char *path = g_build_filename(root, cases[index].name, NULL);
        TodoScan scan = {0};
        gboolean found_todo = FALSE, found_bug = FALSE;
        guint false_positives = 0;
        scan.queue = g_async_queue_new();
        scan.languages = languages;
        scan.pattern = pattern;
        g_assert_true(g_file_set_contents(path, cases[index].source, -1, &error));
        todo_scan_file(&scan, path, cases[index].name);
        TodoItem *item;
        while ((item = g_async_queue_try_pop(scan.queue)) != NULL) {
            if (strcmp(item->type, "TODO") == 0 || strcmp(item->type, "BUG") == 0) {
                char *expected_path = g_strdup_printf("%s:%d", cases[index].name,
                                                      strcmp(item->type, "TODO") == 0 ? 2 : 3);
                g_assert_cmpstr(item->path, ==, expected_path);
                g_free(expected_path);
            }
            found_todo |= strcmp(item->type, "TODO") == 0 && strstr(item->task, "line task") != NULL;
            found_bug |= strcmp(item->type, "BUG") == 0 && strstr(item->task, "task") != NULL;
            false_positives += strcmp(item->type, "ERROR") == 0;
            todo_item_free(item);
        }
        g_test_message("%s: comments %s, false positives %u", cases[index].name,
                       found_todo && found_bug ? "found" : "missing", false_positives);
        g_assert_true(found_todo);
        g_assert_true(found_bug);
        g_assert_cmpuint(false_positives, ==, 0);
        g_async_queue_unref(scan.queue);
        g_remove(path);
        g_free(path);
    }
    g_regex_unref(pattern);
    g_ptr_array_unref(languages);
    g_rmdir(root);
    g_free(root);
}

static void test_scan_and_persistence(void)
{
    const char *source_text = "// TODO: first\n// FIX: second\n/* ERROR: third */\n"
        "// BUG: fourth\n// TODO:  keyword\n// FIXME: sixth\n"
        "// todo: lowercase\n// XXX: ignored\n// notTODO: ignored\n";
    GError *error = NULL;
    char *root = g_dir_make_tmp("nieves-todo-XXXXXX", &error);
    char *original = g_get_current_dir();
    char *project = g_build_filename(root, "project", NULL);
    char *state = g_build_filename(root, "state", NULL);
    char *source = g_build_filename(project, "source.c", NULL);
    char *ignored = g_build_filename(project, "node_modules", NULL);
    char *ignored_file = g_build_filename(ignored, "ignored.js", NULL);
    char *link = g_build_filename(project, "link.c", NULL);
    char *hash, *snapshot, *lock, *state_dir, *state_parent, *contents = NULL;
    GPtrArray *items = g_ptr_array_new_with_free_func(todo_item_free);
    char *scan_args[] = {"todo", NULL};
    char *list_args[] = {"todo", "-l", NULL};
    char *list_long_args[] = {"todo", "--list", NULL};
    char *delete_args[] = {"todo", "-rm", "1", NULL};
    char *delete_long_args[] = {"todo", "--remove", "1", NULL};
    char *retired_args[] = {"todo", "-d", "1", NULL};
    g_assert_no_error(error);
    g_assert_cmpint(g_mkdir_with_parents(ignored, 0700), ==, 0);
    g_assert_true(g_file_set_contents(source, source_text, -1, &error));
    g_assert_true(g_file_set_contents(ignored_file, "// TODO: ignored\n", -1, &error));
    g_assert_cmpint(symlink(source, link), ==, 0);
    g_assert_cmpint(g_chdir(project), ==, 0);
    g_setenv("XDG_STATE_HOME", state, TRUE);
    g_assert_cmpint(todo_run(2, list_args, NULL), ==, 0);
    g_assert_cmpint(todo_run(3, delete_args, NULL), ==, 2);
    g_assert_cmpint(todo_run(1, scan_args, NULL), ==, 0);
    hash = g_compute_checksum_for_string(G_CHECKSUM_SHA256, project, -1);
    state_parent = g_build_filename(state, "nieves-terminal", NULL);
    state_dir = g_build_filename(state_parent, "todo", NULL);
    snapshot = g_build_filename(state_dir, hash, NULL);
    lock = g_strconcat(snapshot, ".lock", NULL);
    g_assert_true(todo_load(snapshot, items, NULL, &error));
    g_assert_cmpuint(items->len, ==, 6);
    {
        char *before = NULL, *after = NULL;
        g_assert_true(g_file_get_contents(snapshot, &before, NULL, &error));
        g_assert_cmpint(todo_run(3, retired_args, NULL), ==, 2);
        g_assert_true(g_file_get_contents(snapshot, &after, NULL, &error));
        g_assert_cmpstr(before, ==, after);
        g_free(before); g_free(after);
    }
    g_assert_cmpstr(((TodoItem *)g_ptr_array_index(items, 0))->type, ==, "TODO");
    g_assert_cmpstr(((TodoItem *)g_ptr_array_index(items, 1))->type, ==, "FIX");
    g_assert_cmpstr(((TodoItem *)g_ptr_array_index(items, 2))->type, ==, "ERROR");
    g_assert_cmpstr(((TodoItem *)g_ptr_array_index(items, 3))->type, ==, "BUG");
    g_assert_cmpstr(((TodoItem *)g_ptr_array_index(items, 4))->type, ==, "TODO");
    g_assert_cmpstr(((TodoItem *)g_ptr_array_index(items, 5))->type, ==, "FIXME");
    {
        GSubprocessLauncher *launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                                                   G_SUBPROCESS_FLAGS_STDERR_PIPE);
        char *large_path = g_build_filename(project, "large.c", NULL);
        char *large_text = g_strnfill(TODO_MAX_FILE + 1, 'a');
        g_subprocess_launcher_set_cwd(launcher, project);
        g_subprocess_launcher_setenv(launcher, "XDG_STATE_HOME", state, TRUE);
        g_subprocess_launcher_unsetenv(launcher, "NIEVES_PROFILE");
        for (int attempt = 0; attempt < 2; attempt++) {
            GSubprocess *process;
            JsonParser *parser = json_parser_new();
            JsonObject *object;
            char *output = NULL;
            if (attempt == 1) g_assert_true(g_file_set_contents(large_path, large_text, TODO_MAX_FILE + 1, &error));
            process = g_subprocess_launcher_spawn(launcher, &error, g_getenv("NIEVES_TEST_SHELL"), NULL);
            g_assert_no_error(error);
            g_assert_true(g_subprocess_communicate_utf8(process, "todo --json\n", NULL, &output, NULL, &error));
            g_assert_no_error(error);
            g_assert_cmpint(g_subprocess_get_exit_status(process), ==, attempt == 0 ? 0 : 3);
            g_assert_true(json_parser_load_from_data(parser, output, -1, &error));
            object = json_node_get_object(json_parser_get_root(parser));
            g_assert_cmpint(json_object_get_int_member(object, "version"), ==, 1);
            if (attempt == 1) {
                g_assert_cmpint(json_object_get_int_member(object, "code"), ==, 3);
                g_assert_nonnull(json_object_get_string_member(object, "error"));
            }
            g_assert_cmpint(json_object_get_int_member(object, "errors"), ==, 0);
            g_assert_cmpint(json_object_get_int_member(object, "skipped_files"), ==, attempt);
            g_assert_false(json_object_get_boolean_member(object, "truncated"));
            g_assert_cmpuint(json_array_get_length(json_object_get_array_member(object, "items")), ==, 6);
            g_free(output);
            g_object_unref(parser);
            g_object_unref(process);
        }
        {
            GSubprocess *process = g_subprocess_launcher_spawn(launcher, &error, g_getenv("NIEVES_TEST_SHELL"), NULL);
            char *output = NULL, *errors = NULL;
            g_assert_no_error(error);
            g_assert_true(g_subprocess_communicate_utf8(process, "todo\n", NULL, &output, &errors, &error));
            g_assert_no_error(error);
            g_assert_cmpint(g_subprocess_get_exit_status(process), ==, 3);
            g_assert_nonnull(strstr(errors, "omitidos por tamaño"));
            g_free(output); g_free(errors); g_object_unref(process);
        }
        {
            GSubprocess *process;
            JsonParser *parser = json_parser_new();
            JsonObject *object;
            char *output = NULL, *errors = NULL;
            g_subprocess_launcher_setenv(launcher, "XDG_STATE_HOME", source, TRUE);
            process = g_subprocess_launcher_spawn(launcher, &error, g_getenv("NIEVES_TEST_SHELL"), "--internal", "todo", "--json", NULL);
            g_assert_no_error(error);
            g_assert_true(g_subprocess_communicate_utf8(process, NULL, NULL, &output, &errors, &error));
            g_assert_no_error(error);
            g_assert_cmpint(g_subprocess_get_exit_status(process), ==, 1);
            g_assert_cmpstr(errors, ==, "");
            g_assert_true(json_parser_load_from_data(parser, output, -1, &error));
            object = json_node_get_object(json_parser_get_root(parser));
            g_assert_cmpint(json_object_get_int_member(object, "version"), ==, 1);
            g_assert_cmpint(json_object_get_int_member(object, "code"), ==, 1);
            g_assert_nonnull(json_object_get_string_member(object, "error"));
            g_free(output); g_free(errors); g_object_unref(process); g_object_unref(parser);
        }
        g_remove(large_path);
        g_free(large_path); g_free(large_text);
        g_object_unref(launcher);
    }
    g_assert_cmpint(todo_run(2, list_long_args, NULL), ==, 0);
    g_assert_cmpint(todo_run(3, delete_long_args, NULL), ==, 0);
    g_ptr_array_set_size(items, 0);
    g_assert_true(todo_load(snapshot, items, NULL, &error));
    g_assert_cmpuint(items->len, ==, 5);
    g_assert_cmpstr(((TodoItem *)g_ptr_array_index(items, 0))->type, ==, "FIX");
    g_assert_true(g_file_get_contents(source, &contents, NULL, &error));
    g_assert_cmpstr(contents, ==, source_text);
    for (guint index = 0; index < 5; index++) g_assert_cmpint(todo_run(3, delete_args, NULL), ==, 0);
    g_assert_cmpint(todo_run(2, list_args, NULL), ==, 0);
    g_assert_no_error(error);
    g_assert_cmpint(g_chdir(original), ==, 0);
    g_unsetenv("XDG_STATE_HOME");
    g_remove(link); g_remove(source); g_remove(ignored_file); g_rmdir(ignored); g_rmdir(project);
    g_remove(snapshot); g_remove(lock); g_rmdir(state_dir); g_rmdir(state_parent); g_rmdir(state); g_rmdir(root);
    g_ptr_array_unref(items);
    g_free(contents); g_free(lock); g_free(snapshot); g_free(hash); g_free(state_dir); g_free(state_parent);
    g_free(link); g_free(ignored_file); g_free(ignored); g_free(source); g_free(state); g_free(project); g_free(original); g_free(root);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/todo/scan-and-persistence", test_scan_and_persistence);
    g_test_add_func("/todo/pagination", test_pagination);
    g_test_add_func("/todo/excluded-directories", test_excluded_directories);
    g_test_add_func("/todo/included-languages-file", test_included_languages_file);
    g_test_add_func("/todo/language-overrides", test_language_overrides);
    g_test_add_func("/todo/comment-masks", test_comment_masks);
    g_test_add_func("/todo/keyword-formats", test_keyword_formats);
    g_test_add_func("/todo/traversal-options", test_traversal_options);
    g_test_add_func("/todo/incremental-cache", test_incremental_cache);
    g_test_add_func("/todo/task-formats", test_task_formats);
    g_test_add_func("/todo/discarded-task", test_discarded_task);
    g_test_add_func("/todo/excluded-config", test_excluded_config);
    g_test_add_func("/todo/typescript-comments", test_typescript_comments);
    g_test_add_func("/todo/comments-across-languages", test_comments_across_languages);
    return g_test_run();
}