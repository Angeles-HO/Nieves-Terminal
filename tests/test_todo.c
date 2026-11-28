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
        item->path = g_strdup("file:1");
        item->task = g_strdup_printf("task-%u", index + 1);
        g_ptr_array_add(items, item);
    }
    fflush(NULL);
    child = forkpty(&descriptor, NULL, NULL, NULL);
    g_assert_cmpint(child, >=, 0);
    if (child == 0) { todo_print(items); fflush(stdout); _exit(0); }
    success = read_until(descriptor, output, "< 1/2 >") && write(descriptor, ">\n", 2) == 2 &&
              read_until(descriptor, output, "21 | TODO | file:1 | task-21") &&
              read_until(descriptor, output, "< 2/2 >") && write(descriptor, "q\n", 2) == 2;
    if (!success) kill(child, SIGKILL);
    waitpid(child, &status, 0);
    close(descriptor);
    g_assert_true(success);
    g_assert_true(WIFEXITED(status) && WEXITSTATUS(status) == 0);
    g_string_free(output, TRUE);
    g_ptr_array_unref(items);
}

static void test_scan_and_persistence(void)
{
    const char *source_text = "// TODO: first\n-- FIX: second\n<!-- ERROR: third -->\n"
        "// BUG: fourth\nmessage TODO:  keyword\n// todo: lowercase\n"
        "// TODO without colon\n// TODO : spaced\n// FIXME: ignored\n"
        "// XXX: ignored\n// notTODO: ignored\n"
        "// TODO:no space\n// FIX:no space\n// ERROR:no space\n// BUG:no space\n"
        "// TODO:\tno literal space\n";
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
    char *delete_args[] = {"todo", "-d", "1", NULL};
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
    g_assert_true(todo_load(snapshot, items, &error));
    g_assert_cmpuint(items->len, ==, 6);
    g_assert_cmpstr(((TodoItem *)g_ptr_array_index(items, 0))->type, ==, "TODO");
    g_assert_cmpstr(((TodoItem *)g_ptr_array_index(items, 1))->type, ==, "FIX");
    g_assert_cmpstr(((TodoItem *)g_ptr_array_index(items, 2))->type, ==, "ERROR");
    g_assert_cmpstr(((TodoItem *)g_ptr_array_index(items, 3))->type, ==, "BUG");
    g_assert_cmpstr(((TodoItem *)g_ptr_array_index(items, 4))->type, ==, "TODO");
    g_assert_cmpstr(((TodoItem *)g_ptr_array_index(items, 5))->type, ==, "TODO");
    g_assert_cmpint(todo_run(2, list_args, NULL), ==, 0);
    g_assert_cmpint(todo_run(3, delete_args, NULL), ==, 0);
    g_ptr_array_set_size(items, 0);
    g_assert_true(todo_load(snapshot, items, &error));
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
    return g_test_run();
}