#include "fnote.h"
#include "cmd.h"

#include <glib/gstdio.h>
#include <fcntl.h>
#include <poll.h>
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
int todo_run(int argc, char **argv, const Theme *theme) { (void)argc; (void)argv; (void)theme; return 0; }
int wallpaper_run(int argc, char **argv, const Theme *theme) { (void)argc; (void)argv; (void)theme; return 0; }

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
        g_assert_null(fnote_read(large, "/tmp/proyecto", &error));
        g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
        g_clear_error(&error);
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
    g_assert_false(fnote_write(path, "/tmp/proyecto", oversized, &error));
    g_assert_error(error, G_FILE_ERROR, G_FILE_ERROR_INVAL);
    g_clear_error(&error);
    g_free(oversized);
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
        char *config = g_strdup_printf("fnote_dir = %s\n", root);
        char *directory = fnote_project_directory(root, cwd);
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
        g_remove(config_path);
        g_rmdir(config_dir);
        g_rmdir(root);
        g_free(other);
        g_free(second);
        g_free(first);
        g_free(directory);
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
    char *note_dir, *note_path;
    char *old_config = g_strdup(g_getenv("XDG_CONFIG_HOME"));
    char *old_cache = g_strdup(g_getenv("XDG_CACHE_HOME"));
    char *old_editor = g_strdup(g_getenv("EDITOR"));
    char *old_socket = g_strdup(g_getenv("NIEVES_IMAGE_SOCKET"));
    char *new_args[] = {"fnote", NULL};
    char *list_args[] = {"fnote", "-l", NULL};
    char *open_args[] = {"fnote", "-o", "1", NULL};
    GDir *dir;
    const char *entry;
    g_assert_no_error(error);
    config_dir = g_build_filename(root, "nieves-terminal", NULL);
    config_path = g_build_filename(config_dir, "nieves.conf", NULL);
    config = g_strdup_printf("fnote_dir = %s\nfnote_open = tab\n", root);
    g_assert_cmpint(g_mkdir_with_parents(config_dir, 0700), ==, 0);
    g_assert_true(g_file_set_contents(config_path, config, -1, &error));
    g_assert_no_error(error);
    g_setenv("XDG_CONFIG_HOME", root, TRUE);
    g_setenv("XDG_CACHE_HOME", root, TRUE);
    g_setenv("EDITOR", "true", TRUE);
    g_unsetenv("NIEVES_IMAGE_SOCKET");
    base = fnote_base_directory();
    g_assert_cmpstr(base, ==, root);
    g_assert_true(fnote_open_in_tab());
    g_free(base);
    g_assert_cmpint(fnote_run(2, list_args, NULL), ==, 0);
    g_assert_cmpint(fnote_run(3, open_args, NULL), !=, 0);
    cwd = g_get_current_dir();
    note_dir = fnote_project_directory(root, cwd);
    note_path = g_build_filename(note_dir, "2026-01-01_00-00-00.md", NULL);
    g_assert_true(fnote_write(note_path, cwd, "contenido", &error));
    g_assert_no_error(error);
    g_assert_cmpint(fnote_run(2, list_args, NULL), ==, 0);
    g_assert_cmpint(fnote_run(3, open_args, NULL), ==, 0);
    g_assert_cmpint(fnote_run(1, new_args, NULL), ==, 0);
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
    g_assert_cmpint(g_remove(note_path), ==, 0);
    g_assert_cmpint(g_rmdir(note_dir), ==, 0);
    g_assert_cmpint(g_remove(config_path), ==, 0);
    g_assert_cmpint(g_rmdir(config_dir), ==, 0);
    g_assert_cmpint(g_rmdir(root), ==, 0);
    if (old_config != NULL) g_setenv("XDG_CONFIG_HOME", old_config, TRUE); else g_unsetenv("XDG_CONFIG_HOME");
    if (old_cache != NULL) g_setenv("XDG_CACHE_HOME", old_cache, TRUE); else g_unsetenv("XDG_CACHE_HOME");
    if (old_editor != NULL) g_setenv("EDITOR", old_editor, TRUE); else g_unsetenv("EDITOR");
    if (old_socket != NULL) g_setenv("NIEVES_IMAGE_SOCKET", old_socket, TRUE); else g_unsetenv("NIEVES_IMAGE_SOCKET");
    g_free(old_config);
    g_free(old_cache);
    g_free(old_editor);
    g_free(old_socket);
    g_free(draft_path);
    g_free(draft_dir);
    g_free(note_path);
    g_free(note_dir);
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
        char *config = g_strdup_printf("fnote_dir = %s\n", root);
        char *note_dir = fnote_project_directory(root, cwd);
        char *arguments[] = {"fnote", "-e", "printf '\\033[31mRED\\033[0m\\n'; printf 'error\\n' >&2; exit 7", NULL};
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
        notes = fnote_list(root, cwd, &error);
        g_assert_no_error(error);
        g_assert_cmpuint(notes->len, ==, 1);
        text = fnote_read(g_ptr_array_index(notes, 0), cwd, &error);
        g_assert_no_error(error);
        g_assert_nonnull(strstr(text, "RED\n"));
        g_assert_nonnull(strstr(text, "error\n"));
        g_assert_nonnull(strstr(text, "Proyecto: "));
        g_assert_nonnull(strstr(text, "Fecha: "));
        g_assert_null(strchr(text, '\033'));
        g_free(text);
        g_assert_cmpint(g_remove(g_ptr_array_index(notes, 0)), ==, 0);
        g_ptr_array_unref(notes);
        g_setenv("EDITOR", "/bin/true", TRUE);
        g_assert_cmpint(fnote_run(5, explicit_args, NULL), ==, 0);
        g_assert_cmpint(fnote_run(7, argv_args, NULL), ==, 0);
        g_assert_cmpint(fnote_run(4, invalid_args, NULL), ==, 2);
        notes = fnote_list(root, cwd, &error);
        g_assert_no_error(error);
        g_assert_cmpuint(notes->len, ==, 2);
        {
            gboolean found_explicit = FALSE, found_argv = FALSE;
            for (guint index = 0; index < notes->len; index++) {
                text = fnote_read(g_ptr_array_index(notes, index), cwd, &error);
                g_assert_no_error(error);
                if (strstr(text, "\n\nexplicit") != NULL) found_explicit = TRUE;
                if (strstr(text, "\n\nargument with spaces") != NULL) found_argv = TRUE;
                g_free(text);
                g_assert_cmpint(g_remove(g_ptr_array_index(notes, index)), ==, 0);
            }
            g_assert_true(found_explicit);
            g_assert_true(found_argv);
        }
        g_ptr_array_unref(notes);
        g_assert_cmpint(g_rmdir(note_dir), ==, 0);
        g_remove(config_path);
        g_rmdir(config_dir);
        g_rmdir(root);
        g_free(note_dir);
        g_free(config);
        g_free(config_path);
        g_free(config_dir);
        g_free(cwd);
        g_free(root);
        return;
    }
    g_test_trap_subprocess(NULL, 0, 0);
    g_test_trap_assert_passed();
    g_test_trap_assert_stdout("*RED*error*");
}

static void test_named_note_and_capture(void)
{
    if (g_test_subprocess()) {
        GError *error = NULL;
        char *root = g_dir_make_tmp("nieves-fnote-named-XXXXXX", &error);
        char *cwd = g_get_current_dir();
        char *config_dir = g_build_filename(root, "nieves-terminal", NULL);
        char *config_path = g_build_filename(config_dir, "nieves.conf", NULL);
        char *config = g_strdup_printf("fnote_dir = %s\n", root);
        char *note_dir = fnote_project_directory(root, cwd);
        char *named = g_build_filename(note_dir, "notas rapidas.md", NULL);
        char *capture = g_build_filename(note_dir, "node.md", NULL);
        char *marker = g_build_filename(root, "must-not-run", NULL);
        char *command = g_strdup_printf("touch '%s'", marker);
        char *create_args[] = {"fnote", "-c", "notas rapidas", NULL};
        char *capture_args[] = {"fnote", "-c", "node", "-e", "printf node-output", "--open", NULL};
        char *collision_args[] = {"fnote", "-c", "node", "-e", command, NULL};
        char *invalid_args[] = {"fnote", "-c", "../escape", NULL};
        char *control_args[] = {"fnote", "-c", "invalid\nname", NULL};
        char *empty_args[] = {"fnote", "-c", "   ", NULL};
        char *duplicate_args[] = {"fnote", "-c", "uno", "-c", "dos", NULL};
        char *suffix_args[] = {"fnote", "-c", "node.md", "-e", command, NULL};
        char *text;
        g_assert_no_error(error);
        g_assert_cmpint(g_mkdir_with_parents(config_dir, 0700), ==, 0);
        g_assert_true(g_file_set_contents(config_path, config, -1, &error));
        g_setenv("XDG_CONFIG_HOME", root, TRUE);
        g_setenv("EDITOR", "/bin/true", TRUE);
        g_unsetenv("NIEVES_IMAGE_SOCKET");
        g_assert_cmpint(fnote_run(3, create_args, NULL), ==, 0);
        text = fnote_read(named, cwd, &error);
        g_assert_no_error(error);
        g_assert_cmpstr(text, ==, "");
        g_free(text);
        g_assert_cmpint(fnote_run(6, capture_args, NULL), ==, 0);
        text = fnote_read(capture, cwd, &error);
        g_assert_no_error(error);
        g_assert_nonnull(strstr(text, "node-output"));
        g_free(text);
        g_assert_cmpint(fnote_run(5, collision_args, NULL), !=, 0);
        g_assert_false(g_file_test(marker, G_FILE_TEST_EXISTS));
        text = fnote_read(capture, cwd, &error);
        g_assert_no_error(error);
        g_assert_nonnull(strstr(text, "node-output"));
        g_free(text);
        g_assert_cmpint(fnote_run(3, invalid_args, NULL), ==, 2);
        g_assert_cmpint(fnote_run(3, control_args, NULL), ==, 2);
        g_assert_cmpint(fnote_run(3, empty_args, NULL), ==, 2);
        g_assert_cmpint(fnote_run(5, duplicate_args, NULL), ==, 2);
        g_assert_cmpint(fnote_run(5, suffix_args, NULL), !=, 0);
        g_assert_false(g_file_test(marker, G_FILE_TEST_EXISTS));
        g_remove(named);
        g_remove(capture);
        g_rmdir(note_dir);
        g_remove(config_path);
        g_rmdir(config_dir);
        g_rmdir(root);
        g_free(command);
        g_free(marker);
        g_free(capture);
        g_free(named);
        g_free(note_dir);
        g_free(config);
        g_free(config_path);
        g_free(config_dir);
        g_free(cwd);
        g_free(root);
        return;
    }
    g_test_trap_subprocess(NULL, 0, 0);
    g_test_trap_assert_passed();
}

static void test_capture_limit(void)
{
    if (g_test_subprocess()) {
        GError *error = NULL;
        char *root = g_dir_make_tmp("nieves-fnote-limit-XXXXXX", &error);
        char *cwd = g_get_current_dir();
        char *config_dir = g_build_filename(root, "nieves-terminal", NULL);
        char *config_path = g_build_filename(config_dir, "nieves.conf", NULL);
        char *config = g_strdup_printf("fnote_dir = %s\n", root);
        char *note_dir = fnote_project_directory(root, cwd);
        char *arguments[] = {"fnote", "-e", "head -c 11000000 /dev/zero | tr '\\000' x", NULL};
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
        notes = fnote_list(root, cwd, &error);
        g_assert_no_error(error);
        g_assert_cmpuint(notes->len, ==, 1);
        text = fnote_read(g_ptr_array_index(notes, 0), cwd, &error);
        g_assert_no_error(error);
        g_assert_cmpuint(strlen(text), <=, FNOTE_MAX_BYTES);
        g_assert_nonnull(strstr(text, "[Salida truncada:"));
        g_free(text);
        g_assert_cmpint(g_remove(g_ptr_array_index(notes, 0)), ==, 0);
        g_ptr_array_unref(notes);
        g_rmdir(note_dir);
        g_remove(config_path);
        g_rmdir(config_dir);
        g_rmdir(root);
        g_free(note_dir);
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
        char *config = g_strdup_printf("fnote_dir = %s\n", root);
        char *note_dir = fnote_project_directory(root, cwd);
        char *arguments[] = {"fnote", "-e", "printf READY; IFS= read -r value; printf END", NULL};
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
        notes = fnote_list(root, cwd, &error);
        g_assert_no_error(error);
        g_assert_cmpuint(notes->len, ==, 1);
        g_assert_cmpint(g_remove(g_ptr_array_index(notes, 0)), ==, 0);
        g_ptr_array_unref(notes);
        g_rmdir(note_dir);
        g_remove(config_path);
        g_rmdir(config_dir);
        g_rmdir(root);
        g_free(note_dir);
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

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/fnote/storage", test_note_storage);
    g_test_add_func("/fnote/registry", test_note_registry);
    g_test_add_func("/fnote/search", test_search);
    g_test_add_func("/fnote/command-external", test_command_external);
    g_test_add_func("/fnote/capture-command", test_capture_command);
    g_test_add_func("/fnote/named-note-and-capture", test_named_note_and_capture);
    g_test_add_func("/fnote/capture-limit", test_capture_limit);
    g_test_add_func("/fnote/capture-streaming", test_capture_streaming);
    return g_test_run();
}