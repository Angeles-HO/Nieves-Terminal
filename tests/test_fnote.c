#include "fnote.h"
#include "cmd.h"

#include <glib/gstdio.h>
#include <fcntl.h>
#include <poll.h>
#include <pty.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

int icat_run(int argc, char **argv, const Theme *theme) { (void)argc; (void)argv; (void)theme; return 0; }
int preview_run(int argc, char **argv, const Theme *theme) { (void)argc; (void)argv; (void)theme; return 0; }
int alias_run(int argc, char **argv, const Theme *theme) { (void)argc; (void)argv; (void)theme; return 0; }
int killport_run(int argc, char **argv, const Theme *theme) { (void)argc; (void)argv; (void)theme; return 0; }
int mon_run(int argc, char **argv, const Theme *theme) { (void)argc; (void)argv; (void)theme; return 0; }
int req_run(int argc, char **argv, const Theme *theme) { (void)argc; (void)argv; (void)theme; return 0; }
int ts_run(int argc, char **argv, const Theme *theme) { (void)argc; (void)argv; (void)theme; return 0; }
int pinfo_run(int argc, char **argv, const Theme *theme) { (void)argc; (void)argv; (void)theme; return 0; }
int todo_run(int argc, char **argv, const Theme *theme) { (void)argc; (void)argv; (void)theme; return 0; }
int wallpaper_run(int argc, char **argv, const Theme *theme) { (void)argc; (void)argv; (void)theme; return 0; }

static char *test_note_path(const char *base, const char *cwd, const char *name, guint version)
{
    GPtrArray *notes = fnote_list(base, cwd, NULL);
    char *result = NULL;
    g_assert_nonnull(notes);
    for (guint index = 0; index < notes->len; index++) {
        const char *path = g_ptr_array_index(notes, index);
        char *actual = fnote_note_name(path, NULL);
        if (strcmp(actual, name) == 0 && version-- == 0) result = g_strdup(path);
        g_free(actual);
        if (result != NULL) break;
    }
    g_ptr_array_unref(notes);
    return result;
}

static char *test_fnote_output(int argc, char **argv, int *result)
{
    int descriptors[2], original = dup(STDOUT_FILENO);
    char buffer[1024];
    ssize_t count;
    GString *output = g_string_new(NULL);
    fflush(stdout);
    g_assert_cmpint(original, >=, 0);
    g_assert_cmpint(pipe(descriptors), ==, 0);
    g_assert_cmpint(dup2(descriptors[1], STDOUT_FILENO), >=, 0);
    close(descriptors[1]);
    *result = fnote_run(argc, argv, NULL);
    fflush(stdout);
    g_assert_cmpint(dup2(original, STDOUT_FILENO), >=, 0);
    close(original);
    while ((count = read(descriptors[0], buffer, sizeof(buffer))) > 0) g_string_append_len(output, buffer, count);
    close(descriptors[0]);
    return g_string_free(output, FALSE);
}

static void remove_test_tree(const char *directory)
{
    GDir *dir = g_dir_open(directory, 0, NULL);
    const char *name;
    g_assert_nonnull(dir);
    while ((name = g_dir_read_name(dir)) != NULL) {
        char *path = g_build_filename(directory, name, NULL);
        if (g_file_test(path, G_FILE_TEST_IS_DIR)) remove_test_tree(path);
        else g_assert_cmpint(g_remove(path), ==, 0);
        g_free(path);
    }
    g_dir_close(dir);
    g_assert_cmpint(g_rmdir(directory), ==, 0);
}

static void test_legacy_notes(void)
{
    GError *error = NULL;
    char *root = g_dir_make_tmp("nieves-fnote-legacy-XXXXXX", &error);
    char *project = g_build_filename(root, "first", "project", NULL);
    char *other = g_build_filename(root, "second", "project", NULL);
    char *subdirectory = g_build_filename(project, "src", NULL);
    char *base = g_build_filename(root, "notes", NULL);
    char *old = g_build_filename(base, "project-fnote", "old.md", NULL);
    char *nested = g_build_filename(base, "src-fnote", "nested.md", NULL);
    char *foreign = g_build_filename(base, "project-fnote", "foreign.md", NULL);
    char *first_git[] = {"git", "-C", project, "init", "-q", "--template=", NULL};
    char *second_git[] = {"git", "-C", other, "init", "-q", "--template=", NULL};
    GPtrArray *notes;
    int status;
    g_assert_no_error(error);
    g_assert_cmpint(g_mkdir_with_parents(subdirectory, 0700), ==, 0);
    g_assert_cmpint(g_mkdir_with_parents(other, 0700), ==, 0);
    g_assert_true(g_spawn_sync(NULL, first_git, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, &status, &error));
    g_assert_true(g_spawn_check_wait_status(status, &error));
    g_assert_true(g_spawn_sync(NULL, second_git, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, &status, &error));
    g_assert_true(g_spawn_check_wait_status(status, &error));
    g_assert_true(fnote_write(old, project, "old", &error));
    g_assert_true(fnote_write(nested, subdirectory, "nested", &error));
    g_assert_true(fnote_write(foreign, other, "foreign", &error));
    notes = fnote_list(base, project, &error);
    g_assert_no_error(error);
    g_assert_cmpuint(notes->len, ==, 2);
    g_assert_cmpstr(g_ptr_array_index(notes, 0), ==, nested);
    g_assert_cmpstr(g_ptr_array_index(notes, 1), ==, old);
    g_ptr_array_unref(notes);
    notes = fnote_list(base, other, &error);
    g_assert_no_error(error);
    g_assert_cmpuint(notes->len, ==, 1);
    g_assert_cmpstr(g_ptr_array_index(notes, 0), ==, foreign);
    g_ptr_array_unref(notes);
    remove_test_tree(root);
    g_free(foreign); g_free(nested); g_free(old); g_free(base);
    g_free(subdirectory); g_free(other); g_free(project); g_free(root);
}

static void test_legacy_desktop(void)
{
    if (g_test_subprocess()) {
        GError *error = NULL;
        char *root = g_dir_make_tmp("nieves-fnote-desktop-XXXXXX", &error);
        char *desktop = g_build_filename(root, "Desktop", NULL);
        char *config = g_build_filename(root, "config", NULL);
        char *user_dirs = g_build_filename(config, "user-dirs.dirs", NULL);
        char *user_dirs_text = g_strdup_printf("XDG_DESKTOP_DIR=\"%s\"\n", desktop);
        char *project = g_build_filename(root, "project", NULL);
        char *old = g_build_filename(desktop, "project-fnote", "old.md", NULL);
        char *base;
        GPtrArray *notes;
        g_assert_no_error(error);
        g_assert_cmpint(g_mkdir_with_parents(config, 0700), ==, 0);
        g_assert_cmpint(g_mkdir_with_parents(project, 0700), ==, 0);
        g_assert_true(g_file_set_contents(user_dirs, user_dirs_text, -1, &error));
        g_setenv("XDG_CONFIG_HOME", config, TRUE);
        g_assert_true(fnote_write(old, project, "desktop", &error));
        base = fnote_base_directory();
        g_assert_nonnull(base);
        notes = fnote_list(base, project, &error);
        g_assert_no_error(error);
        g_assert_cmpuint(notes->len, ==, 1);
        g_assert_cmpstr(g_ptr_array_index(notes, 0), ==, old);
        g_ptr_array_unref(notes);
        remove_test_tree(root);
        g_free(base); g_free(old); g_free(project); g_free(user_dirs_text);
        g_free(user_dirs); g_free(config); g_free(desktop); g_free(root);
        return;
    }
    g_test_trap_subprocess(NULL, 0, 0);
    g_test_trap_assert_passed();
}

static void test_project_versions(void)
{
    if (g_test_subprocess()) {
        GError *error = NULL;
        char *root = g_dir_make_tmp("nieves-fnote-versions-XXXXXX", &error);
        char *original_cwd = g_get_current_dir();
        char *cwd = g_build_filename(root, "first", "project", NULL);
        char *other = g_build_filename(root, "second", "project", NULL);
        char *subdirectory = g_build_filename(cwd, "src", NULL);
        char *config_dir = g_build_filename(root, "nieves-terminal", NULL);
        char *config_path = g_build_filename(config_dir, "nieves.conf", NULL);
        char *base = g_build_filename(root, "notes", NULL);
        char *config = g_strdup_printf("fnote_dir = %s\n", base);
        char *directory, *sub_directory, *old, *newer, *beta, *foreign;
        char *git_first[] = {"git", "-C", cwd, "init", "-q", "--template=", NULL};
        char *git_second[] = {"git", "-C", other, "init", "-q", "--template=", NULL};
        char *listing[] = {"fnote", "-l", NULL};
        char *inspect[] = {"fnote", "-i", "alpha", NULL};
        char *inspect_number[] = {"fnote", "-i", "2", NULL};
        char *remove_args[] = {"fnote", "-rm", "alpha", NULL};
        char *append[] = {"fnote", "--run", "printf appended", "-c", "alpha", "--append", "-q", NULL};
        GPtrArray *notes;
        char *output, *text, *header, *sanitized;
        int result, master, slave, original, status;
        g_assert_no_error(error);
        g_assert_cmpint(g_mkdir_with_parents(subdirectory, 0700), ==, 0);
        g_assert_cmpint(g_mkdir_with_parents(other, 0700), ==, 0);
        g_assert_true(g_spawn_sync(NULL, git_first, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, &status, &error));
        g_assert_no_error(error);
        g_assert_true(g_spawn_check_wait_status(status, &error));
        g_assert_true(g_spawn_sync(NULL, git_second, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL, &status, &error));
        g_assert_no_error(error);
        g_assert_true(g_spawn_check_wait_status(status, &error));
        directory = fnote_project_directory(base, cwd);
        sub_directory = fnote_project_directory(base, subdirectory);
        old = g_build_filename(directory, "alpha-1700000000000.md", NULL);
        newer = g_build_filename(directory, "alpha-1700000001000.md", NULL);
        beta = g_build_filename(directory, "beta-1700000002000.md", NULL);
        foreign = g_build_filename(directory, "alpha-1800000000000.md", NULL);
        g_assert_cmpstr(directory, ==, sub_directory);
        g_assert_true(g_file_test(subdirectory, G_FILE_TEST_IS_DIR));
        g_assert_cmpint(g_mkdir_with_parents(config_dir, 0700), ==, 0);
        g_assert_true(g_file_set_contents(config_path, config, -1, &error));
        g_setenv("XDG_CONFIG_HOME", root, TRUE);
        sanitized = fnote_sanitize_name("notas /rápidas\n");
        g_assert_cmpstr(sanitized, ==, "notas-rápidas");
        g_free(sanitized);
        g_assert_true(fnote_write(old, cwd, "primera", &error));
        g_assert_true(fnote_write(newer, cwd, "segunda", &error));
        g_assert_true(fnote_write(beta, cwd, "tercera", &error));
        g_assert_true(fnote_write(foreign, other, "ajena", &error));
        g_assert_no_error(error);
        notes = fnote_list(base, subdirectory, &error);
        g_assert_no_error(error);
        g_assert_cmpuint(notes->len, ==, 3);
        g_assert_cmpstr(g_ptr_array_index(notes, 0), ==, newer);
        g_assert_cmpstr(g_ptr_array_index(notes, 1), ==, old);
        g_assert_cmpstr(g_ptr_array_index(notes, 2), ==, beta);
        g_ptr_array_unref(notes);
        g_assert_cmpint(g_chdir(subdirectory), ==, 0);
        output = test_fnote_output(2, listing, &result);
        g_assert_cmpint(result, ==, 0);
        g_assert_true(g_str_has_prefix(output, "1  alpha  "));
        g_assert_nonnull(strstr(output, "\n2  alpha  "));
        g_assert_nonnull(strstr(output, "\n3  beta  "));
        g_assert_null(strstr(output, "170000000"));
        g_free(output);
        output = test_fnote_output(3, inspect, &result);
        g_assert_cmpint(result, ==, 0);
        g_assert_cmpstr(output, ==, "segunda");
        g_free(output);
        output = test_fnote_output(3, inspect_number, &result);
        g_assert_cmpint(result, ==, 0);
        g_assert_cmpstr(output, ==, "primera");
        g_free(output);
        original = dup(STDIN_FILENO);
        g_assert_cmpint(openpty(&master, &slave, NULL, NULL, NULL), ==, 0);
        g_assert_cmpint(write(master, "s\n", 2), ==, 2);
        g_assert_cmpint(dup2(slave, STDIN_FILENO), >=, 0);
        g_assert_cmpint(fnote_run(3, remove_args, NULL), ==, 0);
        g_assert_cmpint(dup2(original, STDIN_FILENO), >=, 0);
        close(original); close(slave); close(master);
        g_assert_false(g_file_test(newer, G_FILE_TEST_EXISTS));
        g_assert_true(g_file_test(old, G_FILE_TEST_EXISTS));
        g_assert_true(g_file_test(foreign, G_FILE_TEST_EXISTS));
        g_assert_cmpint(fnote_run(7, append, NULL), ==, 0);
        text = fnote_read(old, subdirectory, &error);
        g_assert_no_error(error);
        g_assert_nonnull(strstr(text, "primera"));
        g_assert_nonnull(strstr(text, "appended"));
        g_free(text);
        header = fnote_read_project(old, &error);
        g_assert_no_error(error);
        g_assert_cmpstr(header, ==, cwd);
        g_free(header);
        g_assert_cmpint(g_chdir(original_cwd), ==, 0);
        g_assert_cmpint(g_remove(old), ==, 0);
        g_assert_cmpint(g_remove(beta), ==, 0);
        g_assert_cmpint(g_remove(foreign), ==, 0);
        g_assert_cmpint(g_rmdir(directory), ==, 0);
        g_assert_cmpint(g_rmdir(base), ==, 0);
        g_assert_cmpint(g_remove(config_path), ==, 0);
        g_assert_cmpint(g_rmdir(config_dir), ==, 0);
        remove_test_tree(root);
        g_free(foreign); g_free(beta); g_free(newer); g_free(old); g_free(other);
        g_free(sub_directory); g_free(directory); g_free(config);
        g_free(base); g_free(config_path); g_free(config_dir); g_free(subdirectory);
        g_free(original_cwd); g_free(cwd); g_free(root);
        return;
    }
    g_test_trap_subprocess(NULL, 15000000, 0);
    g_test_trap_assert_passed();
    g_test_trap_assert_stderr("*se eliminará la más reciente*");
}

static void test_note_registry(void)
{
    gboolean found = FALSE;
    for (size_t index = 0; index < registry_completion_count(); index++)
        if (g_strcmp0(registry_completion_name(index), "fnote") == 0) found = TRUE;
    g_assert_true(found);
}

static void test_note_storage(void)
{
    GError *error = NULL;
    char *root = g_dir_make_tmp("nieves-fnote-XXXXXX", &error);
    char *directory, *path, *text, *oversized;
    GPtrArray *notes;
    g_assert_no_error(error);
    directory = fnote_project_directory(root, "/tmp/proyecto");
    g_assert_nonnull(directory);
    {
        char *expected = g_build_filename(root, "proyecto", NULL);
        g_assert_cmpstr(directory, ==, expected);
        g_free(expected);
    }
    path = g_build_filename(directory, "nota.md", NULL);
    g_assert_false(g_file_test(directory, G_FILE_TEST_EXISTS));
    notes = fnote_list(root, "/tmp/proyecto", &error);
    g_assert_no_error(error);
    g_assert_cmpuint(notes->len, ==, 0);
    g_ptr_array_unref(notes);
    notes = fnote_list(root, "/tmp/proyecto", NULL);
    g_assert_nonnull(notes);
    g_assert_cmpuint(notes->len, ==, 0);
    g_ptr_array_unref(notes);
    g_assert_true(fnote_write(path, "/tmp/proyecto", "Primera\n\tSegunda\n", &error));
    g_assert_no_error(error);
    text = fnote_read(path, "/tmp/proyecto", &error);
    g_assert_no_error(error);
    g_assert_cmpstr(text, ==, "Primera\n\tSegunda\n");
    g_free(text);
    text = fnote_read_project(path, &error);
    g_assert_no_error(error);
    g_assert_cmpstr(text, ==, "/tmp/proyecto");
    g_free(text);
    {
        int capture_status = FNOTE_CAPTURE_NONE;
        char *file_contents = NULL;
        g_assert_true(fnote_write_capture(path, "/tmp/proyecto", "# prueba\n", 7, &error));
        text = fnote_read_capture(path, "/tmp/proyecto", &capture_status, &error);
        g_assert_no_error(error);
        g_assert_cmpint(capture_status, ==, 7);
        g_assert_cmpstr(text, ==, "# prueba\n");
        g_free(text);
        text = fnote_read_project(path, &error);
        g_assert_cmpstr(text, ==, "/tmp/proyecto");
        g_free(text);
        g_assert_true(g_file_get_contents(path, &file_contents, NULL, &error));
        g_assert_true(g_str_has_prefix(file_contents, "<!-- fnote: [capture=7] /tmp/proyecto -->\n"));
        g_assert_null(strstr(file_contents, "fnote-capture:"));
        g_free(file_contents);
    }
    {
        const char *parts[] = {"# fragmentos\n", "salida", "\n", NULL};
        const char *invalid_parts[] = {"\xff", NULL};
        struct stat status;
        g_assert_true(fnote_write_capture_parts(path, "/tmp/proyecto", parts, FNOTE_CAPTURE_ACTIVE, &error));
        g_assert_no_error(error);
        g_assert_cmpint(g_stat(path, &status), ==, 0);
        g_assert_cmpint(status.st_mode & 0777, ==, 0600);
        g_assert_false(fnote_write_capture_parts(path, "/tmp/proyecto", invalid_parts, 0, &error));
        g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
        g_clear_error(&error);
        text = fnote_read(path, "/tmp/proyecto", &error);
        g_assert_no_error(error);
        g_assert_cmpstr(text, ==, "# fragmentos\nsalida\n");
        g_free(text);
        g_assert_false(fnote_write_capture_parts(directory, "/tmp/proyecto", parts, 0, &error));
        g_assert_nonnull(error);
        g_clear_error(&error);
        g_assert_true(g_file_test(directory, G_FILE_TEST_IS_DIR));
    }
    {
        char *fifo = g_build_filename(directory, "fifo.md", NULL);
        char *large = g_build_filename(directory, "grande.md", NULL);
        char *body = g_malloc0(FNOTE_MAX_BYTES + 2);
        char *contents;
        g_assert_cmpint(mkfifo(fifo, 0600), ==, 0);
        g_assert_null(fnote_read(fifo, "/tmp/proyecto", &error));
        g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
        g_clear_error(&error);
        memset(body, 'x', FNOTE_MAX_BYTES + 1);
        contents = g_strconcat("<!-- fnote: /tmp/proyecto -->\n", body, NULL);
        g_assert_true(g_file_set_contents(large, contents, -1, &error));
        g_assert_no_error(error);
        text = fnote_read(large, "/tmp/proyecto", &error);
        g_assert_no_error(error);
        g_assert_cmpuint(strlen(text), ==, FNOTE_MAX_BYTES + 1);
        g_free(text);
        g_assert_cmpint(g_remove(fifo), ==, 0);
        g_assert_cmpint(g_remove(large), ==, 0);
        g_free(contents);
        g_free(body);
        g_free(large);
        g_free(fifo);
    }
    notes = fnote_list(root, "/tmp/proyecto", &error);
    g_assert_no_error(error);
    g_assert_cmpuint(notes->len, ==, 1);
    g_assert_cmpstr(g_ptr_array_index(notes, 0), ==, path);
    g_ptr_array_unref(notes);
    notes = fnote_list(root, "/otro/proyecto", &error);
    g_assert_no_error(error);
    g_assert_cmpuint(notes->len, ==, 0);
    g_ptr_array_unref(notes);
    g_assert_null(fnote_read(path, "/otro/proyecto", &error));
    g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
    g_clear_error(&error);
    oversized = g_malloc0(FNOTE_MAX_BYTES + 2);
    memset(oversized, 'x', FNOTE_MAX_BYTES + 1);
    g_assert_true(fnote_write(path, "/tmp/proyecto", oversized, &error));
    g_assert_no_error(error);
    g_free(oversized);
    g_assert_true(fnote_write(path, "/tmp/proyecto", "Primera\n\tSegunda\n", &error));
    text = fnote_read(path, "/tmp/proyecto", &error);
    g_assert_no_error(error);
    g_assert_cmpstr(text, ==, "Primera\n\tSegunda\n");
    g_free(text);
    g_assert_cmpint(g_remove(path), ==, 0);
    g_assert_cmpint(g_rmdir(directory), ==, 0);
    g_assert_cmpint(g_rmdir(root), ==, 0);
    g_free(path);
    g_free(directory);
    g_free(root);
}

static void test_search(void)
{
    if (g_test_subprocess()) {
        GError *error = NULL;
        char *root = g_dir_make_tmp("nieves-fnote-search-XXXXXX", &error);
        char *cwd = g_get_current_dir();
        char *config_dir = g_build_filename(root, "nieves-terminal", NULL);
        char *config_path = g_build_filename(config_dir, "nieves.conf", NULL);
        char *notes_base = g_build_filename(root, "notes", NULL);
        char *config = g_strdup_printf("fnote_dir = %s\n", notes_base);
        char *directory = fnote_project_directory(notes_base, cwd);
        char *first = g_build_filename(directory, "a.md", NULL);
        char *second = g_build_filename(directory, "b.md", NULL);
        char *other = g_build_filename(directory, "c.md", NULL);
        char *arguments[] = {"fnote", "-f", "café", NULL};
        char *long_option[] = {"fnote", "--find", "ausente", NULL};
        char *empty[] = {"fnote", "-f", "", NULL};
        char *multiline[] = {"fnote", "-f", "uno\ndos", NULL};
        g_assert_no_error(error);
        g_assert_cmpint(g_mkdir_with_parents(config_dir, 0700), ==, 0);
        g_assert_true(g_file_set_contents(config_path, config, -1, &error));
        g_assert_true(fnote_write(first, cwd, "primera\ncafé aquí\notra café\n", &error));
        g_assert_true(fnote_write(second, cwd, "café dos\n", &error));
        g_assert_true(fnote_write(other, "/otro/nieves-terminal", "café ajeno\n", &error));
        g_assert_no_error(error);
        g_setenv("XDG_CONFIG_HOME", root, TRUE);
        g_assert_cmpint(fnote_run(3, arguments, NULL), ==, 0);
        g_assert_cmpint(fnote_run(3, long_option, NULL), ==, 0);
        g_assert_cmpint(fnote_run(3, empty, NULL), ==, 2);
        g_assert_cmpint(fnote_run(3, multiline, NULL), ==, 2);
        g_remove(first);
        g_remove(second);
        g_remove(other);
        g_rmdir(directory);
        g_rmdir(notes_base);
        g_remove(config_path);
        g_rmdir(config_dir);
        g_rmdir(root);
        g_free(other);
        g_free(second);
        g_free(first);
        g_free(directory);
        g_free(notes_base);
        g_free(config);
        g_free(config_path);
        g_free(config_dir);
        g_free(cwd);
        g_free(root);
        return;
    }
    g_test_trap_subprocess(NULL, 0, 0);
    g_test_trap_assert_passed();
    g_test_trap_assert_stdout("*1:2: café aquí\n1:3: otra café\n2:1: café dos\n*");
    g_test_trap_assert_stdout_unmatched("*café ajeno*");
}

static void test_command_external(void)
{
    GError *error = NULL;
    char *root = g_dir_make_tmp("nieves-fnote-command-XXXXXX", &error);
    char *config_dir, *config_path, *config, *draft_dir, *draft_path, *cwd, *text, *base;
    char *note_dir, *note_path, *notes_base;
    char *old_config = g_strdup(g_getenv("XDG_CONFIG_HOME"));
    char *old_cache = g_strdup(g_getenv("XDG_CACHE_HOME"));
    char *old_editor = g_strdup(g_getenv("EDITOR"));
    char *old_visual = g_strdup(g_getenv("VISUAL"));
    char *old_socket = g_strdup(g_getenv("NIEVES_IMAGE_SOCKET"));
    char *old_app_socket = g_strdup(g_getenv("NIEVES_APP_SOCKET"));
    char *old_tab = g_strdup(g_getenv("NIEVES_TAB_ID"));
    char *new_args[] = {"fnote", NULL};
    char *list_args[] = {"fnote", "--list", NULL};
    char *open_args[] = {"fnote", "-e", "1", NULL};
    char *open_name[] = {"fnote", "--edit", "2026-01-01_00-00-00", NULL};
    char *inspect_name[] = {"fnote", "--info", "2026-01-01_00-00-00", NULL};
    char *remove_args[] = {"fnote", "--remove", "1", "--yes", NULL};
    GDir *dir;
    const char *entry;
    g_assert_no_error(error);
    config_dir = g_build_filename(root, "nieves-terminal", NULL);
    config_path = g_build_filename(config_dir, "nieves.conf", NULL);
    notes_base = g_build_filename(root, "notes", NULL);
    config = g_strdup_printf("fnote_dir = %s\nfnote_open = tab\n", notes_base);
    g_assert_cmpint(g_mkdir_with_parents(config_dir, 0700), ==, 0);
    g_assert_true(g_file_set_contents(config_path, config, -1, &error));
    g_assert_no_error(error);
    g_setenv("XDG_CONFIG_HOME", root, TRUE);
    g_setenv("XDG_CACHE_HOME", root, TRUE);
    g_setenv("EDITOR", "/bin/true", TRUE);
    g_setenv("VISUAL", "/bin/true", TRUE);
    g_unsetenv("NIEVES_IMAGE_SOCKET");
    g_unsetenv("NIEVES_APP_SOCKET");
    g_unsetenv("NIEVES_TAB_ID");
    base = fnote_base_directory();
    g_assert_cmpstr(base, ==, notes_base);
    g_assert_true(fnote_open_in_tab());
    g_free(base);
    g_assert_cmpint(fnote_run(2, list_args, NULL), ==, 0);
    g_assert_cmpint(fnote_run(3, open_args, NULL), !=, 0);
    cwd = g_get_current_dir();
    note_dir = fnote_project_directory(notes_base, cwd);
    note_path = g_build_filename(note_dir, "2026-01-01_00-00-00.md", NULL);
    g_assert_true(fnote_write(note_path, cwd, "contenido", &error));
    g_assert_no_error(error);
    g_assert_cmpint(fnote_run(2, list_args, NULL), ==, 0);
    g_assert_cmpint(fnote_run(3, open_args, NULL), ==, 0);
    g_assert_cmpint(fnote_run(3, open_name, NULL), ==, 0);
    g_assert_cmpint(fnote_run(3, inspect_name, NULL), ==, 0);
    {
        int master, slave, original = dup(STDIN_FILENO);
        g_assert_cmpint(original, >=, 0);
        g_assert_cmpint(openpty(&master, &slave, NULL, NULL, NULL), ==, 0);
        g_assert_cmpint(dup2(slave, STDIN_FILENO), >=, 0);
        int result = fnote_run(1, new_args, NULL);
        g_assert_cmpint(dup2(original, STDIN_FILENO), >=, 0);
        close(original);
        close(slave);
        close(master);
        g_assert_cmpint(result, ==, 0);
    }
    draft_dir = g_build_filename(root, "nieves-terminal", "fnote", NULL);
    dir = g_dir_open(draft_dir, 0, &error);
    g_assert_no_error(error);
    draft_path = NULL;
    while ((entry = g_dir_read_name(dir)) != NULL) {
        if (g_str_has_suffix(entry, ".md")) draft_path = g_build_filename(draft_dir, entry, NULL);
    }
    g_assert_nonnull(draft_path);
    text = fnote_read(draft_path, cwd, &error);
    g_assert_no_error(error);
    g_assert_cmpstr(text, ==, "");
    g_free(text);
    g_free(cwd);
    g_dir_close(dir);
    g_assert_cmpint(g_remove(draft_path), ==, 0);
    {
        char *lock = g_strconcat(draft_path, ".lock", NULL);
        g_assert_cmpint(g_remove(lock), ==, 0);
        g_free(lock);
    }
    g_assert_cmpint(g_rmdir(draft_dir), ==, 0);
    g_assert_cmpint(fnote_run(4, remove_args, NULL), ==, 0);
    g_assert_false(g_file_test(note_path, G_FILE_TEST_EXISTS));
    g_assert_cmpint(g_rmdir(note_dir), ==, 0);
    g_assert_cmpint(g_rmdir(notes_base), ==, 0);
    g_assert_cmpint(g_remove(config_path), ==, 0);
    g_assert_cmpint(g_rmdir(config_dir), ==, 0);
    g_assert_cmpint(g_rmdir(root), ==, 0);
    if (old_config != NULL) g_setenv("XDG_CONFIG_HOME", old_config, TRUE); else g_unsetenv("XDG_CONFIG_HOME");
    if (old_cache != NULL) g_setenv("XDG_CACHE_HOME", old_cache, TRUE); else g_unsetenv("XDG_CACHE_HOME");
    if (old_editor != NULL) g_setenv("EDITOR", old_editor, TRUE); else g_unsetenv("EDITOR");
    if (old_visual != NULL) g_setenv("VISUAL", old_visual, TRUE); else g_unsetenv("VISUAL");
    if (old_socket != NULL) g_setenv("NIEVES_IMAGE_SOCKET", old_socket, TRUE); else g_unsetenv("NIEVES_IMAGE_SOCKET");
    if (old_app_socket != NULL) g_setenv("NIEVES_APP_SOCKET", old_app_socket, TRUE); else g_unsetenv("NIEVES_APP_SOCKET");
    if (old_tab != NULL) g_setenv("NIEVES_TAB_ID", old_tab, TRUE); else g_unsetenv("NIEVES_TAB_ID");
    g_free(old_config);
    g_free(old_cache);
    g_free(old_editor);
    g_free(old_visual);
    g_free(old_socket);
    g_free(old_app_socket);
    g_free(old_tab);
    g_free(draft_path);
    g_free(draft_dir);
    g_free(note_path);
    g_free(note_dir);
    g_free(notes_base);
    g_free(config);
    g_free(config_path);
    g_free(config_dir);
    g_free(root);
}

static void test_capture_command(void)
{
    if (g_test_subprocess()) {
        GError *error = NULL;
        char *root = g_dir_make_tmp("nieves-fnote-capture-XXXXXX", &error);
        char *cwd = g_get_current_dir();
        char *config_dir = g_build_filename(root, "nieves-terminal", NULL);
        char *config_path = g_build_filename(config_dir, "nieves.conf", NULL);
        char *notes_base = g_build_filename(root, "notes", NULL);
        char *config = g_strdup_printf("fnote_dir = %s\n", notes_base);
        char *note_dir = fnote_project_directory(notes_base, cwd);
        char *arguments[] = {"fnote", "--run", "printf '\\033[31mRED\\033[0m\\n'; printf 'error\\n' >&2; exit 7", NULL};
        char *explicit_args[] = {"fnote", "--capture", "--command", "printf explicit", "--open", NULL};
        char *argv_args[] = {"fnote", "--capture", "--open", "--", "printf", "%s", "argument with spaces", NULL};
        char *invalid_args[] = {"fnote", "--capture", "--command", "", NULL};
        GPtrArray *notes;
        char *text;
        g_assert_no_error(error);
        g_assert_cmpint(g_mkdir_with_parents(config_dir, 0700), ==, 0);
        g_assert_true(g_file_set_contents(config_path, config, -1, &error));
        g_setenv("XDG_CONFIG_HOME", root, TRUE);
        g_unsetenv("NIEVES_IMAGE_SOCKET");
        g_assert_cmpint(fnote_run(3, arguments, NULL), ==, 7);
        notes = fnote_list(notes_base, cwd, &error);
        g_assert_no_error(error);
        g_assert_cmpuint(notes->len, ==, 1);
        {
            gint64 timestamp;
            char *name = fnote_note_name(g_ptr_array_index(notes, 0), &timestamp);
            g_assert_cmpstr(name, ==, "run-printf");
            g_assert_cmpint(timestamp, >, 0);
            g_free(name);
        }
        text = fnote_read(g_ptr_array_index(notes, 0), cwd, &error);
        g_assert_no_error(error);
        g_assert_nonnull(strstr(text, "RED\n"));
        g_assert_nonnull(strstr(text, "error\n"));
        g_assert_nonnull(strstr(text, "- inicio: "));
        g_assert_nonnull(strstr(text, "✗ código 7"));
        g_assert_nonnull(strstr(text, "```text\n"));
        g_assert_null(strchr(text, '\033'));
        g_free(text);
        g_assert_cmpint(g_remove(g_ptr_array_index(notes, 0)), ==, 0);
        g_ptr_array_unref(notes);
        {
            char *exit_args[] = {"fnote", "--run", "exit 7", "-c", "exit-check", "-q", NULL};
            char *exit_path;
            g_assert_cmpint(fnote_run(6, exit_args, NULL), ==, 7);
            exit_path = test_note_path(notes_base, cwd, "exit-check", 0);
            g_assert_nonnull(exit_path);
            text = fnote_read(exit_path, cwd, &error);
            g_assert_no_error(error);
            g_assert_nonnull(strstr(text, "✗ código 7"));
            g_free(text);
            g_remove(exit_path);
            g_free(exit_path);
        }
        g_setenv("EDITOR", "/bin/true", TRUE);
        g_assert_cmpint(fnote_run(5, explicit_args, NULL), ==, 0);
        g_assert_cmpint(fnote_run(7, argv_args, NULL), ==, 0);
        g_assert_cmpint(fnote_run(4, invalid_args, NULL), ==, 2);
        notes = fnote_list(notes_base, cwd, &error);
        g_assert_no_error(error);
        g_assert_cmpuint(notes->len, ==, 2);
        {
            gboolean found_explicit = FALSE, found_argv = FALSE;
            for (guint index = 0; index < notes->len; index++) {
                text = fnote_read(g_ptr_array_index(notes, index), cwd, &error);
                g_assert_no_error(error);
                if (strstr(text, "```text\nexplicit") != NULL) found_explicit = TRUE;
                if (strstr(text, "```text\nargument with spaces") != NULL) found_argv = TRUE;
                g_free(text);
                g_assert_cmpint(g_remove(g_ptr_array_index(notes, index)), ==, 0);
            }
            g_assert_true(found_explicit);
            g_assert_true(found_argv);
        }
        g_ptr_array_unref(notes);
        g_assert_cmpint(g_rmdir(note_dir), ==, 0);
        g_assert_cmpint(g_rmdir(notes_base), ==, 0);
        g_remove(config_path);
        g_rmdir(config_dir);
        g_rmdir(root);
        g_free(note_dir);
        g_free(notes_base);
        g_free(config);
        g_free(config_path);
        g_free(config_dir);
        g_free(cwd);
        g_free(root);
        return;
    }
    g_test_trap_subprocess(NULL, 0, 0);
    g_test_trap_assert_passed();
    g_test_trap_assert_stdout("*RED*");
    g_test_trap_assert_stdout_unmatched("*error*");
    g_test_trap_assert_stderr("*error*");
}

static void test_named_note_and_capture(void)
{
    if (g_test_subprocess()) {
        GError *error = NULL;
        char *root = g_dir_make_tmp("nieves-fnote-named-XXXXXX", &error);
        char *cwd = g_get_current_dir();
        char *config_dir = g_build_filename(root, "nieves-terminal", NULL);
        char *config_path = g_build_filename(config_dir, "nieves.conf", NULL);
        char *notes_base = g_build_filename(root, "notes", NULL);
        char *config = g_strdup_printf("fnote_dir = %s\n", notes_base);
        char *note_dir = fnote_project_directory(notes_base, cwd);
        char *named = NULL, *capture = NULL, *newest = NULL;
        char *marker = g_build_filename(root, "must-not-run", NULL);
        char *create_args[] = {"fnote", "--create", "notas rapidas", NULL};
        char *capture_args[] = {"fnote", "--create", "node", "--run", "printf node-output", "--open", NULL};
        char *collision_args[] = {"fnote", "-c", "node", "--run", "printf newer", NULL};
        char *append_args[] = {"fnote", "--run", "printf appended", "-c", "node", "--append", "-q", NULL};
        char *force_args[] = {"fnote", "--run", "printf replacement", "-c", "node", "--force", "-q", NULL};
        char *invalid_args[] = {"fnote", "-c", "/\n", NULL};
        char *control_args[] = {"fnote", "-c", "\n", NULL};
        char *empty_args[] = {"fnote", "-c", "   ", NULL};
        char *duplicate_args[] = {"fnote", "-c", "uno", "-c", "dos", NULL};
        char *suffix_args[] = {"fnote", "-c", "node.md", "--run", "printf suffix", NULL};
        char *text;
        g_assert_no_error(error);
        g_assert_cmpint(g_mkdir_with_parents(config_dir, 0700), ==, 0);
        g_assert_true(g_file_set_contents(config_path, config, -1, &error));
        g_setenv("XDG_CONFIG_HOME", root, TRUE);
        g_setenv("EDITOR", "/bin/true", TRUE);
        g_unsetenv("NIEVES_IMAGE_SOCKET");
        {
            int master, slave, original = dup(STDIN_FILENO);
            g_assert_cmpint(original, >=, 0);
            g_assert_cmpint(openpty(&master, &slave, NULL, NULL, NULL), ==, 0);
            g_assert_cmpint(dup2(slave, STDIN_FILENO), >=, 0);
            g_assert_cmpint(fnote_run(3, create_args, NULL), ==, 0);
            g_assert_cmpint(fnote_run(3, create_args, NULL), ==, 0);
            g_assert_cmpint(dup2(original, STDIN_FILENO), >=, 0);
            close(original);
            close(slave);
            close(master);
        }
        named = test_note_path(notes_base, cwd, "notas-rapidas", 0);
        g_assert_nonnull(named);
        {
            char *older = test_note_path(notes_base, cwd, "notas-rapidas", 1);
            g_assert_nonnull(older);
            g_assert_cmpstr(older, !=, named);
            g_free(older);
        }
        text = fnote_read(named, cwd, &error);
        g_assert_no_error(error);
        g_assert_cmpstr(text, ==, "");
        g_free(text);
        gint64 capture_start = g_get_monotonic_time();
        g_assert_cmpint(fnote_run(6, capture_args, NULL), ==, 0);
        capture = test_note_path(notes_base, cwd, "node", 0);
        g_assert_nonnull(capture);
        gint64 capture_elapsed = g_get_monotonic_time() - capture_start;
        text = fnote_read(capture, cwd, &error);
        g_assert_no_error(error);
        g_assert_true(g_str_has_prefix(text, "# node\n- comando: printf node-output\n"));
        if (capture_elapsed < G_USEC_PER_SEC) g_assert_nonnull(strstr(text, " ms · ✓ código 0"));
        else g_assert_nonnull(strstr(text, " · ✓ código 0"));
        g_assert_nonnull(strstr(text, "node-output"));
        g_free(text);
        g_assert_cmpint(fnote_run(5, collision_args, NULL), ==, 0);
        newest = test_note_path(notes_base, cwd, "node", 0);
        g_assert_nonnull(newest);
        g_assert_cmpstr(newest, !=, capture);
        g_assert_false(g_file_test(marker, G_FILE_TEST_EXISTS));
        text = fnote_read(capture, cwd, &error);
        g_assert_no_error(error);
        g_assert_nonnull(strstr(text, "node-output"));
        g_free(text);
        g_assert_cmpint(fnote_run(7, append_args, NULL), ==, 0);
        text = fnote_read(newest, cwd, &error);
        g_assert_no_error(error);
        g_assert_nonnull(strstr(text, "newer"));
        g_assert_nonnull(strstr(text, "appended"));
        g_free(text);
        g_assert_cmpint(fnote_run(7, force_args, NULL), ==, 0);
        text = fnote_read(newest, cwd, &error);
        g_assert_no_error(error);
        g_assert_null(strstr(text, "node-output"));
        g_assert_nonnull(strstr(text, "replacement"));
        g_free(text);
        g_assert_cmpint(fnote_run(3, invalid_args, NULL), ==, 2);
        g_assert_cmpint(fnote_run(3, control_args, NULL), ==, 2);
        g_assert_cmpint(fnote_run(3, empty_args, NULL), ==, 2);
        g_assert_cmpint(fnote_run(5, duplicate_args, NULL), ==, 2);
        g_assert_cmpint(fnote_run(5, suffix_args, NULL), ==, 0);
        g_assert_false(g_file_test(marker, G_FILE_TEST_EXISTS));
        {
            char *shell = g_strdup(g_getenv("NIEVES_TEST_SHELL"));
            char *pipe_path;
            char *pipe_args[] = {shell, "--fnote-command", "printf 'old\\rnew\\n' | fnote -c stream", NULL};
            char *output = NULL;
            int status;
            g_assert_true(g_spawn_sync(cwd, pipe_args, NULL, 0, NULL, NULL, &output, NULL, &status, &error));
            g_assert_no_error(error);
            g_assert_true(g_spawn_check_wait_status(status, &error));
            g_assert_no_error(error);
            g_assert_cmpstr(output, ==, "");
            pipe_path = test_note_path(notes_base, cwd, "stream", 0);
            g_assert_nonnull(pipe_path);
            text = fnote_read(pipe_path, cwd, &error);
            g_assert_no_error(error);
            g_assert_nonnull(strstr(text, "origen: stdin"));
            g_assert_nonnull(strstr(text, "\nnew\n"));
            g_assert_null(strstr(text, "old"));
            g_free(text);
            g_free(output);
            g_remove(pipe_path);
            g_free(pipe_path);
            {
                char *unnamed_args[] = {shell, "--fnote-command", "printf auto | fnote", NULL};
                gint64 timestamp;
                char *name;
                g_assert_true(g_spawn_sync(cwd, unnamed_args, NULL, 0, NULL, NULL, NULL, NULL, &status, &error));
                g_assert_no_error(error);
                g_assert_true(g_spawn_check_wait_status(status, &error));
                pipe_path = test_note_path(notes_base, cwd, "stdin", 0);
                g_assert_nonnull(pipe_path);
                name = fnote_note_name(pipe_path, &timestamp);
                g_assert_cmpstr(name, ==, "stdin");
                g_assert_cmpint(timestamp, >, 0);
                g_free(name);
                g_remove(pipe_path);
                g_free(pipe_path);
            }
            g_free(shell);
        }
        {
            char *shell = g_strdup(g_getenv("NIEVES_TEST_SHELL"));
            char *alias_file = g_build_filename(config_dir, "aliases.conf", NULL);
            char *alias_lock = g_build_filename(config_dir, ".aliases.lock", NULL);
            char *note, *failed_note;
            char *create[] = {shell, "--fnote-command", "alias -c demo 'printf alias-output'", NULL};
            char *run[] = {shell, "--fnote-command", "fnote --run demo -c alias-run -q && printf chain-ok", NULL};
            char *failed_command = g_strdup_printf("fnote --run 'exit 7' -c chain-failed -q && touch '%s'", marker);
            char *failed_run[] = {shell, "--fnote-command", failed_command, NULL};
            char *output = NULL;
            int status;
            g_assert_true(g_spawn_sync(cwd, create, NULL, 0, NULL, NULL, NULL, NULL, &status, &error));
            g_assert_no_error(error);
            g_assert_true(g_spawn_check_wait_status(status, &error));
            g_assert_true(g_spawn_sync(cwd, run, NULL, 0, NULL, NULL, &output, NULL, &status, &error));
            g_assert_no_error(error);
            g_assert_true(g_spawn_check_wait_status(status, &error));
            g_assert_cmpstr(output, ==, "chain-ok");
            note = test_note_path(notes_base, cwd, "alias-run", 0);
            g_assert_nonnull(note);
            text = fnote_read(note, cwd, &error);
            g_assert_no_error(error);
            g_assert_nonnull(strstr(text, "alias-output"));
            g_free(text);
            g_free(output);
            g_assert_true(g_spawn_sync(cwd, failed_run, NULL, 0, NULL, NULL, NULL, NULL, &status, &error));
            g_assert_no_error(error);
            g_assert_true(WIFEXITED(status));
            g_assert_cmpint(WEXITSTATUS(status), ==, 7);
            g_assert_false(g_file_test(marker, G_FILE_TEST_EXISTS));
            failed_note = test_note_path(notes_base, cwd, "chain-failed", 0);
            g_assert_nonnull(failed_note);
            g_remove(failed_note);
            g_free(failed_note);
            g_free(failed_command);
            g_remove(note);
            g_remove(alias_file);
            g_remove(alias_lock);
            g_free(note);
            g_free(alias_file);
            g_free(alias_lock);
            g_free(shell);
        }
        {
            GPtrArray *notes = fnote_list(notes_base, cwd, &error);
            g_assert_no_error(error);
            for (guint index = 0; index < notes->len; index++) g_assert_cmpint(g_remove(g_ptr_array_index(notes, index)), ==, 0);
            g_ptr_array_unref(notes);
        }
        g_rmdir(note_dir);
        g_rmdir(notes_base);
        g_remove(config_path);
        g_rmdir(config_dir);
        g_rmdir(root);
        g_free(marker);
        g_free(newest);
        g_free(capture);
        g_free(named);
        g_free(note_dir);
        g_free(notes_base);
        g_free(config);
        g_free(config_path);
        g_free(config_dir);
        g_free(cwd);
        g_free(root);
        return;
    }
    g_test_trap_subprocess(NULL, 0, 0);
    g_test_trap_assert_passed();
    g_test_trap_assert_stderr("*nueva versión de notas-rapidas (hay 2)*");
}

static void test_capture_limit(void)
{
    if (g_test_subprocess()) {
        GError *error = NULL;
        char *root = g_dir_make_tmp("nieves-fnote-limit-XXXXXX", &error);
        char *cwd = g_get_current_dir();
        char *config_dir = g_build_filename(root, "nieves-terminal", NULL);
        char *config_path = g_build_filename(config_dir, "nieves.conf", NULL);
        char *notes_base = g_build_filename(root, "notes", NULL);
        char *config = g_strdup_printf("fnote_dir = %s\n", notes_base);
        char *note_dir = fnote_project_directory(notes_base, cwd);
        char *arguments[] = {"fnote", "--run", "head -c 11000000 /dev/zero | tr '\\000' x", NULL};
        char *lines_args[] = {"fnote", "--run", "awk 'BEGIN { for (i=1;i<=6000;i++) printf \"%04d %02000d\\n\", i, i }'", "-q", NULL};
        GPtrArray *notes;
        char *text;
        int nullfd;
        g_assert_no_error(error);
        g_assert_cmpint(g_mkdir_with_parents(config_dir, 0700), ==, 0);
        g_assert_true(g_file_set_contents(config_path, config, -1, &error));
        g_setenv("XDG_CONFIG_HOME", root, TRUE);
        nullfd = g_open("/dev/null", O_WRONLY, 0);
        g_assert_cmpint(nullfd, >=, 0);
        g_assert_cmpint(dup2(nullfd, STDOUT_FILENO), >=, 0);
        close(nullfd);
        g_assert_cmpint(fnote_run(3, arguments, NULL), ==, 0);
        notes = fnote_list(notes_base, cwd, &error);
        g_assert_no_error(error);
        g_assert_cmpuint(notes->len, ==, 1);
        text = fnote_read(g_ptr_array_index(notes, 0), cwd, &error);
        g_assert_no_error(error);
        g_assert_cmpuint(strlen(text), <=, FNOTE_MAX_BYTES);
        g_assert_nonnull(strstr(text, "líneas omitidas"));
        g_free(text);
        g_assert_cmpint(g_remove(g_ptr_array_index(notes, 0)), ==, 0);
        g_ptr_array_unref(notes);
        g_assert_cmpint(fnote_run(4, lines_args, NULL), ==, 0);
        notes = fnote_list(notes_base, cwd, &error);
        g_assert_no_error(error);
        g_assert_cmpuint(notes->len, ==, 1);
        text = fnote_read(g_ptr_array_index(notes, 0), cwd, &error);
        g_assert_no_error(error);
        g_assert_nonnull(strstr(text, "0001 "));
        g_assert_nonnull(strstr(text, "2000 líneas omitidas"));
        g_assert_nonnull(strstr(text, "6000 "));
        g_free(text);
        g_assert_cmpint(g_remove(g_ptr_array_index(notes, 0)), ==, 0);
        g_ptr_array_unref(notes);
        {
            char *path = g_build_filename(note_dir, "large-append.md", NULL);
            char *initial = g_malloc0(8 * 1024 * 1024 + 1);
            char *append_args[] = {"fnote", "--run", "head -c 4000000 /dev/zero | tr '\\000' z", "-c", "large-append", "--append", "-q", NULL};
            memset(initial, 'a', 8 * 1024 * 1024);
            g_assert_true(fnote_write(path, cwd, initial, &error));
            g_assert_no_error(error);
            g_free(initial);
            g_assert_cmpint(fnote_run(7, append_args, NULL), ==, 0);
            text = fnote_read(path, cwd, &error);
            g_assert_no_error(error);
            g_assert_cmpuint(strlen(text), >, FNOTE_MAX_BYTES);
            g_assert_nonnull(strstr(text, "## large-append · "));
            g_assert_nonnull(strstr(text, "- comando: head -c"));
            g_assert_nonnull(strstr(text, "zzzzzzzz"));
            g_free(text);
            g_remove(path);
            g_free(path);
        }
        {
            char *interrupted[] = {"fnote", "--run", "printf READY; exec sleep 30", "-c", "interrupted", NULL};
            char *path;
            char *text;
            char buffer[32];
            int signal_output[2], status;
            pid_t child;
            struct pollfd readable = {0};
            g_assert_cmpint(pipe(signal_output), ==, 0);
            child = fork();
            g_assert_cmpint(child, >=, 0);
            if (child == 0) {
                close(signal_output[0]);
                dup2(signal_output[1], STDOUT_FILENO);
                close(signal_output[1]);
                _exit(fnote_run(5, interrupted, NULL));
            }
            close(signal_output[1]);
            readable.fd = signal_output[0];
            readable.events = POLLIN;
            readable.revents = 0;
            g_assert_cmpint(poll(&readable, 1, 5000), >, 0);
            g_assert_cmpint(read(signal_output[0], buffer, sizeof(buffer)), ==, 5);
            g_assert_cmpint(kill(child, SIGINT), ==, 0);
            g_assert_cmpint(waitpid(child, &status, 0), ==, child);
            g_assert_true(WIFEXITED(status));
            g_assert_cmpint(WEXITSTATUS(status), ==, 130);
            path = test_note_path(notes_base, cwd, "interrupted", 0);
            g_assert_nonnull(path);
            text = fnote_read(path, cwd, &error);
            g_assert_no_error(error);
            g_assert_nonnull(strstr(text, "estado: interrumpido (INT)"));
            g_free(text);
            close(signal_output[0]);
            g_remove(path);
            g_free(path);
        }
        g_rmdir(note_dir);
        g_rmdir(notes_base);
        g_remove(config_path);
        g_rmdir(config_dir);
        g_rmdir(root);
        g_free(note_dir);
        g_free(notes_base);
        g_free(config);
        g_free(config_path);
        g_free(config_dir);
        g_free(cwd);
        g_free(root);
        return;
    }
    g_test_trap_subprocess(NULL, 0, 0);
    g_test_trap_assert_passed();
    g_test_trap_assert_stderr("*salida truncada*");
}

static void test_capture_streaming(void)
{
    if (g_test_subprocess()) {
        GError *error = NULL;
        char *root = g_dir_make_tmp("nieves-fnote-stream-XXXXXX", &error);
        char *cwd = g_get_current_dir();
        char *config_dir = g_build_filename(root, "nieves-terminal", NULL);
        char *config_path = g_build_filename(config_dir, "nieves.conf", NULL);
        char *notes_base = g_build_filename(root, "notes", NULL);
        char *config = g_strdup_printf("fnote_dir = %s\n", notes_base);
        char *note_dir = fnote_project_directory(notes_base, cwd);
        char *arguments[] = {"fnote", "--run", "printf READY; IFS= read -r value; printf END", NULL};
        int input[2], output[2], status;
        pid_t child;
        char buffer[32] = {0};
        struct pollfd readable;
        GPtrArray *notes;
        g_assert_no_error(error);
        g_assert_cmpint(g_mkdir_with_parents(config_dir, 0700), ==, 0);
        g_assert_true(g_file_set_contents(config_path, config, -1, &error));
        g_setenv("XDG_CONFIG_HOME", root, TRUE);
        g_assert_cmpint(pipe(input), ==, 0);
        g_assert_cmpint(pipe(output), ==, 0);
        child = fork();
        g_assert_cmpint(child, >=, 0);
        if (child == 0) {
            close(input[1]);
            close(output[0]);
            dup2(input[0], STDIN_FILENO);
            dup2(output[1], STDOUT_FILENO);
            close(input[0]);
            close(output[1]);
            _exit(fnote_run(3, arguments, NULL));
        }
        close(input[0]);
        close(output[1]);
        readable.fd = output[0];
        readable.events = POLLIN;
        readable.revents = 0;
        g_assert_cmpint(poll(&readable, 1, 5000), >, 0);
        g_assert_cmpint(read(output[0], buffer, sizeof(buffer) - 1), ==, 5);
        g_assert_cmpstr(buffer, ==, "READY");
        g_assert_cmpint(write(input[1], "continue\n", 9), ==, 9);
        close(input[1]);
        g_assert_cmpint(waitpid(child, &status, 0), ==, child);
        g_assert_true(WIFEXITED(status));
        g_assert_cmpint(WEXITSTATUS(status), ==, 0);
        close(output[0]);
        notes = fnote_list(notes_base, cwd, &error);
        g_assert_no_error(error);
        g_assert_cmpuint(notes->len, ==, 1);
        g_assert_cmpint(g_remove(g_ptr_array_index(notes, 0)), ==, 0);
        g_ptr_array_unref(notes);
        g_rmdir(note_dir);
        g_rmdir(notes_base);
        g_remove(config_path);
        g_rmdir(config_dir);
        g_rmdir(root);
        g_free(note_dir);
        g_free(notes_base);
        g_free(config);
        g_free(config_path);
        g_free(config_dir);
        g_free(cwd);
        g_free(root);
        return;
    }
    g_test_trap_subprocess(NULL, 10000000, 0);
    g_test_trap_assert_passed();
}

static void test_editor_analysis(void)
{
    g_autofree char *root = g_dir_make_tmp("nieves-editor-analysis-XXXXXX", NULL);
    g_autofree char *path = g_build_filename(root, "file.txt", NULL);
    g_autofree char *text = g_malloc(65537);
    FnoteEditorAnalysis analysis;
    memset(text, 'x', 65535);
    text[65535] = (char)0xc3;
    text[65536] = (char)0xa9;
    g_assert_true(g_file_set_contents(path, text, 65537, NULL));
    g_assert_true(fnote_editor_analyze(path, &analysis, NULL));
    g_assert_cmpuint(analysis.size, ==, 65537);
    g_assert_cmpuint(analysis.longest, ==, 65536);
    g_assert_cmpuint(analysis.lines, ==, 1);
    g_assert_false(analysis.binary);
    g_assert_false(analysis.safe);
    g_assert_true(g_file_set_contents(path, "a\nb\n", 4, NULL));
    g_assert_true(fnote_editor_analyze(path, &analysis, NULL));
    g_assert_cmpuint(analysis.lines, ==, 2);
    g_assert_true(analysis.safe);
    g_assert_true(g_file_set_contents(path, "a\0b", 3, NULL));
    g_assert_true(fnote_editor_analyze(path, &analysis, NULL));
    g_assert_true(analysis.binary);
    g_assert_false(analysis.safe);
    g_remove(path);
    g_rmdir(root);
}

static void test_editor_external_limits(void)
{
    if (g_test_subprocess()) {
        g_autofree char *root = g_dir_make_tmp("nieves-external-editor-XXXXXX", NULL);
        g_autofree char *config_dir = g_build_filename(root, "nieves-terminal", NULL);
        g_autofree char *config_path = g_build_filename(config_dir, "nieves.conf", NULL);
        g_autofree char *base = g_build_filename(root, "notes", NULL);
        g_autofree char *basename = g_path_get_basename(root);
        g_autofree char *directory = g_build_filename(base, basename, NULL);
        g_autofree char *path = g_build_filename(directory, "sample-1234567890123.md", NULL);
        g_autofree char *script = g_build_filename(root, "editor script.sh", NULL);
        g_autofree char *marker = g_build_filename(root, "result", NULL);
        g_autofree char *quoted_script = g_shell_quote(script);
        g_autofree char *quoted_marker = g_shell_quote(marker);
        g_autofree char *config = g_strdup_printf("fnote_dir=%s\nnex_edit=internal\neditor_command=/bin/sh %s {file} {line} %s\n",
                                                   base, quoted_script, quoted_marker);
        g_autofree char *line = g_strnfill(200000, 'x');
        char *arguments[] = {"fnote", "-e", "sample", NULL};
        g_assert_cmpint(g_mkdir_with_parents(config_dir, 0700), ==, 0);
        g_setenv("XDG_CONFIG_HOME", root, TRUE);
        g_setenv("VISUAL", "/bin/false", TRUE);
        g_setenv("EDITOR", "/bin/false", TRUE);
        g_unsetenv("NIEVES_APP_SOCKET");
        g_unsetenv("NIEVES_IMAGE_SOCKET");
        g_assert_cmpint(chdir(root), ==, 0);
        g_assert_true(g_file_set_contents(config_path, config, -1, NULL));
        g_assert_true(g_file_set_contents(script, "printf '%s\\n%s\\n' \"$1\" \"$2\" > \"$3\"\n", -1, NULL));
        g_assert_true(fnote_write(path, root, line, NULL));
        g_assert_cmpint(fnote_run(3, arguments, NULL), ==, 0);
        gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
        while (!g_file_test(marker, G_FILE_TEST_EXISTS) && g_get_monotonic_time() < deadline) poll(NULL, 0, 10);
        g_autofree char *output = NULL;
        g_assert_true(g_file_get_contents(marker, &output, NULL, NULL));
        g_autofree char *expected = g_strdup_printf("%s\n1\n", path);
        g_assert_cmpstr(output, ==, expected);
        remove_test_tree(root);
        return;
    }
    g_test_trap_subprocess(NULL, 10000000, 0);
    g_test_trap_assert_passed();
}

int main(int argc, char **argv)
{
    if (g_getenv("NIEVES_TEST_SHELL") == NULL) {
        char *shell = g_canonicalize_filename("build/nieves-shell", NULL);
        g_setenv("NIEVES_TEST_SHELL", shell, TRUE);
        g_free(shell);
    }
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/fnote/storage", test_note_storage);
    g_test_add_func("/fnote/editor-analysis", test_editor_analysis);
    g_test_add_func("/fnote/editor-external-limits", test_editor_external_limits);
    g_test_add_func("/fnote/legacy-notes", test_legacy_notes);
    g_test_add_func("/fnote/legacy-desktop", test_legacy_desktop);
    g_test_add_func("/fnote/project-versions", test_project_versions);
    g_test_add_func("/fnote/registry", test_note_registry);
    g_test_add_func("/fnote/search", test_search);
    g_test_add_func("/fnote/command-external", test_command_external);
    g_test_add_func("/fnote/capture-command", test_capture_command);
    g_test_add_func("/fnote/named-note-and-capture", test_named_note_and_capture);
    g_test_add_func("/fnote/capture-limit", test_capture_limit);
    g_test_add_func("/fnote/capture-streaming", test_capture_streaming);
    return g_test_run();
}