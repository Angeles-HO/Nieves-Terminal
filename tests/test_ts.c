#include <gio/gio.h>
#include <glib.h>

static void check_command(const char *command, int expected_status, const char *expected_output)
{
    GSubprocessLauncher *launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDIN_PIPE |
        G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE);
    GError *error = NULL;
    GSubprocess *process;
    char *output = NULL, *diagnostic = NULL;
    g_subprocess_launcher_setenv(launcher, "TZ", "UTC", TRUE);
    g_subprocess_launcher_setenv(launcher, "HOME", "/nonexistent-nieves-test-home", TRUE);
    g_subprocess_launcher_unsetenv(launcher, "NIEVES_PROFILE");
    g_subprocess_launcher_unsetenv(launcher, "NIEVES_IMAGE_SOCKET");
    process = g_subprocess_launcher_spawn(launcher, &error, g_getenv("NIEVES_TEST_SHELL"), NULL);
    g_assert_no_error(error);
    g_assert_true(g_subprocess_communicate_utf8(process, command, NULL, &output, &diagnostic, &error));
    g_assert_no_error(error);
    g_assert_true(g_subprocess_get_if_exited(process));
    g_assert_cmpint(g_subprocess_get_exit_status(process), ==, expected_status);
    if (expected_output != NULL) g_assert_nonnull(strstr(output, expected_output));
    g_free(output);
    g_free(diagnostic);
    g_object_unref(process);
    g_object_unref(launcher);
}

static void test_timestamps(void)
{
    check_command("ts 0\n", 0, "0  1970-01-01 00:00:00.000000 +0000");
    check_command("ts -1\n", 0, "-1  1969-12-31 23:59:59.999000 +0000");
    check_command("ts 4102444800000\n", 0, "2100-01-01 00:00:00.000000 +0000 (dentro de");
    check_command("ts\n", 0, " (hace ");
    check_command("ts abc\n", 2, NULL);
    check_command("ts 999999999999999999999\n", 2, NULL);
    check_command("ts 9223372036854775807\n", 2, NULL);
}

int main(int argc, char **argv)
{
    if (g_getenv("NIEVES_TEST_SHELL") == NULL) {
        char *shell = g_canonicalize_filename("build/nieves-shell", NULL);
        g_setenv("NIEVES_TEST_SHELL", shell, TRUE);
        g_free(shell);
    }
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/ts/timestamps", test_timestamps);
    return g_test_run();
}