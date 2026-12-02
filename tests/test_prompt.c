#include "shell/prompt.h"

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int check_prompt(Theme *theme, int status, double seconds, const char *expected)
{
    FILE *capture = tmpfile();
    int saved_stdout = dup(STDOUT_FILENO);
    char output[4096];
    size_t length;
    int matches;

    if (capture == NULL || saved_stdout < 0 || dup2(fileno(capture), STDOUT_FILENO) < 0) return 0;
    shell_prompt_set_result(status, 0, seconds);
    shell_prompt_print(theme);
    dup2(saved_stdout, STDOUT_FILENO);
    close(saved_stdout);
    rewind(capture);
    length = fread(output, 1, sizeof(output) - 1, capture);
    output[length] = '\0';
    fclose(capture);
    matches = expected == NULL ? strstr(output, "[✓") == NULL && strstr(output, "[✗") == NULL
                               : strstr(output, expected) != NULL;
    if (!matches) fprintf(stderr, "Prompt inesperado: %s\n", output);
    return matches;
}

static int check_shell_status(const char *input, int expected)
{
    GSubprocessLauncher *launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDIN_PIPE |
                                                              G_SUBPROCESS_FLAGS_STDOUT_SILENCE |
                                                              G_SUBPROCESS_FLAGS_STDERR_SILENCE);
    GError *error = NULL;
    GSubprocess *process;
    int matches;

    g_subprocess_launcher_setenv(launcher, "HOME", "/nonexistent-nieves-test-home", TRUE);
    g_subprocess_launcher_unsetenv(launcher, "NIEVES_PROFILE");
    g_subprocess_launcher_unsetenv(launcher, "NIEVES_IMAGE_SOCKET");
    process = g_subprocess_launcher_spawn(launcher, &error, g_getenv("NIEVES_TEST_SHELL"), NULL);
    g_object_unref(launcher);
    if (process == NULL) {
        fprintf(stderr, "No se pudo iniciar la shell: %s\n", error->message);
        g_error_free(error);
        return 0;
    }
    matches = g_subprocess_communicate_utf8(process, input, NULL, NULL, NULL, &error) &&
              g_subprocess_get_if_exited(process) && g_subprocess_get_exit_status(process) == expected;
    if (!matches) fprintf(stderr, "Estado inesperado para: %s%s\n", input, error != NULL ? error->message : "");
    g_clear_error(&error);
    g_object_unref(process);
    return matches;
}

static int help_run(const char *input, const char *direct_option, const char *flag, char **output)
{
    GSubprocessLauncher *launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDIN_PIPE |
                                                              G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                                              G_SUBPROCESS_FLAGS_STDERR_PIPE);
    GSubprocess *process;
    GError *error = NULL;
    char *stderr_text = NULL;
    int success;
    g_subprocess_launcher_set_cwd(launcher, "/");
    g_subprocess_launcher_setenv(launcher, "HOME", "/nonexistent-nieves-test-home", TRUE);
    g_subprocess_launcher_unsetenv(launcher, "NIEVES_PROFILE");
    g_subprocess_launcher_unsetenv(launcher, "NIEVES_IMAGE_SOCKET");
    g_subprocess_launcher_unsetenv(launcher, "NIEVES_MON_LANGUAGE_FILE");
    if (direct_option != NULL)
        process = g_subprocess_launcher_spawn(launcher, &error, g_getenv("NIEVES_TEST_SHELL"), direct_option, flag, NULL);
    else process = g_subprocess_launcher_spawn(launcher, &error, g_getenv("NIEVES_TEST_SHELL"), NULL);
    g_object_unref(launcher);
    success = process != NULL && g_subprocess_communicate_utf8(process, input, NULL, output, &stderr_text, &error) &&
              g_subprocess_get_if_exited(process) && g_subprocess_get_exit_status(process) == 0;
    if (!success) fprintf(stderr, "Help failed: %s %s\n", input != NULL ? input : direct_option,
                          error != NULL ? error->message : stderr_text != NULL ? stderr_text : "");
    g_clear_error(&error);
    g_free(stderr_text);
    if (process != NULL) g_object_unref(process);
    return success;
}

static int check_command_help(void)
{
    static const struct { const char *command; const char *detail; } cases[] = {
        {"icat", "--height"}, {"preview", "pdftoppm"}, {"alias", "-ed"}, {"mon", "--top"},
        {"killport", "SIGTERM"}, {"fnote", "--append"}, {"req", "--history"}, {"ts", "MILLISECONDS"},
        {"todo", "--remove"}, {"wallpaper", "--remove"}, {"cd", "HOME"}, {"exit", "status"},
        {"help", "killport"}, {"profile", "-c"}, {"reload", "--reload"}, {"nt", "--reload"}, {"z", "--list"}
    };
    int success = 1;
    for (size_t index = 0; index < G_N_ELEMENTS(cases); index++) {
        char *short_input = g_strdup_printf("%s -h\n", cases[index].command);
        char *long_input = g_strdup_printf("%s --help\n", cases[index].command);
        char *short_output = NULL, *long_output = NULL;
        if (!help_run(short_input, NULL, NULL, &short_output) || !help_run(long_input, NULL, NULL, &long_output) ||
            g_strcmp0(short_output, long_output) != 0 || !g_str_has_prefix(short_output, "Usage:") ||
            strstr(short_output, cases[index].detail) == NULL) {
            fprintf(stderr, "Invalid help for %s\n", cases[index].command);
            success = 0;
        }
        g_free(short_input); g_free(long_input); g_free(short_output); g_free(long_output);
    }
    {
        const char *direct[] = {"--req", "--fnote"};
        for (size_t index = 0; index < G_N_ELEMENTS(direct); index++) {
            char *short_output = NULL, *long_output = NULL;
            if (!help_run(NULL, direct[index], "-h", &short_output) ||
                !help_run(NULL, direct[index], "--help", &long_output) ||
                g_strcmp0(short_output, long_output) != 0 || !g_str_has_prefix(short_output, "Usage:")) success = 0;
            g_free(short_output); g_free(long_output);
        }
    }
    {
        char *output = NULL;
        if (!help_run("exit -h\nnt   --help\nmon --keys\n", NULL, NULL, &output) ||
            strstr(output, "Usage: nt") == NULL || strstr(output, "Ctrl+T") == NULL) success = 0;
        g_free(output);
    }
    return success;
}

static int run_alias_editor_test(const char *directory, const char *editor, const char *shell,
                                 const char *mode, const char *input, int expected)
{
    GSubprocessLauncher *launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDIN_PIPE |
                                                              G_SUBPROCESS_FLAGS_STDOUT_SILENCE |
                                                              G_SUBPROCESS_FLAGS_STDERR_SILENCE);
    GError *error = NULL;
    GSubprocess *process;
    int matches;
    g_subprocess_launcher_setenv(launcher, "XDG_CONFIG_HOME", directory, TRUE);
    g_subprocess_launcher_setenv(launcher, "EDITOR", editor, TRUE);
    g_subprocess_launcher_setenv(launcher, "NIEVES_TEST_EDITOR_MODE", mode, TRUE);
    g_subprocess_launcher_setenv(launcher, "NIEVES_TEST_SHELL", shell, TRUE);
    g_subprocess_launcher_unsetenv(launcher, "NIEVES_PROFILE");
    process = g_subprocess_launcher_spawn(launcher, &error, shell, NULL);
    g_object_unref(launcher);
    if (process == NULL) { g_clear_error(&error); return 0; }
    matches = g_subprocess_communicate_utf8(process, input, NULL, NULL, NULL, &error) &&
              g_subprocess_get_if_exited(process) && g_subprocess_get_exit_status(process) == expected;
    g_clear_error(&error);
    g_object_unref(process);
    return matches;
}

static int check_alias_editor(void)
{
    const char script[] = "#!/bin/sh\ncase \"$NIEVES_TEST_EDITOR_MODE\" in\n"
        "ok) printf '%s\\n' 'echo editado' > \"$1\";;\n"
        "empty) : > \"$1\";;\n"
        "fail) exit 7;;\n"
        "conflict) printf '%s\\n' 'alias -ev demo concurrente' | \"$NIEVES_TEST_SHELL\" >/dev/null; printf '%s\\n' editado > \"$1\";;\n"
        "esac\n";
    char *directory = g_dir_make_tmp("nieves-alias-test-XXXXXX", NULL);
    char *editor, *shell, *cwd, *config, *path, *lock, *value = NULL, *description = NULL;
    GKeyFile *aliases = g_key_file_new();
    int success = 0;
    if (directory == NULL) { g_key_file_unref(aliases); return 0; }
    editor = g_build_filename(directory, "editor", NULL);
    cwd = g_get_current_dir();
    shell = g_strdup(g_getenv("NIEVES_TEST_SHELL"));
    g_free(cwd);
    config = g_build_filename(directory, "nieves-terminal", NULL);
    path = g_build_filename(config, "aliases.conf", NULL);
    lock = g_build_filename(config, ".aliases.lock", NULL);
    if (!g_file_set_contents(editor, script, -1, NULL) || chmod(editor, 0700) != 0 ||
        !run_alias_editor_test(directory, editor, shell, "ok", "alias -c demo original descripcion\nalias -e demo\n", 0) ||
        !run_alias_editor_test(directory, editor, shell, "empty", "alias -e demo\n", 1) ||
        !run_alias_editor_test(directory, editor, shell, "fail", "alias -e demo\n", 1) ||
        !g_key_file_load_from_file(aliases, path, G_KEY_FILE_NONE, NULL)) goto done;
    value = g_key_file_get_string(aliases, "demo", "command", NULL);
    description = g_key_file_get_string(aliases, "demo", "description", NULL);
    if (g_strcmp0(value, "echo editado") != 0 || g_strcmp0(description, "descripcion") != 0 ||
        !run_alias_editor_test(directory, editor, shell, "conflict", "alias -e demo\n", 1) ||
        !g_key_file_load_from_file(aliases, path, G_KEY_FILE_NONE, NULL)) goto done;
    g_free(value);
    value = g_key_file_get_string(aliases, "demo", "command", NULL);
    success = g_strcmp0(value, "concurrente") == 0;
done:
    if (!success) fprintf(stderr, "Falló la prueba de edición de alias\n");
    g_key_file_unref(aliases);
    g_remove(lock);
    g_remove(path);
    g_rmdir(config);
    g_remove(editor);
    g_rmdir(directory);
    g_free(value);
    g_free(description);
    g_free(lock);
    g_free(path);
    g_free(config);
    g_free(shell);
    g_free(editor);
    g_free(directory);
    return success;
}

static int check_bash_pipeline(void)
{
    char *directory = g_dir_make_tmp("nieves-bash-pipeline-XXXXXX", NULL);
    char *bashrc, *output = NULL, *errors = NULL;
    GSubprocessLauncher *launcher;
    GSubprocess *process;
    int success = 0;
    if (directory == NULL) return 0;
    bashrc = g_build_filename(directory, ".bashrc_nt", NULL);
    if (!g_file_set_contents(bashrc, "alias habitual='printf bash-alias'\nalias ts='printf wrong-command'\n", -1, NULL)) goto done;
    launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_PIPE |
                                         G_SUBPROCESS_FLAGS_STDERR_PIPE);
    g_subprocess_launcher_setenv(launcher, "HOME", directory, TRUE);
    g_subprocess_launcher_unsetenv(launcher, "XDG_CONFIG_HOME");
    g_subprocess_launcher_unsetenv(launcher, "NIEVES_PROFILE");
    g_subprocess_launcher_unsetenv(launcher, "NIEVES_IMAGE_SOCKET");
    process = g_subprocess_launcher_spawn(launcher, NULL, g_getenv("NIEVES_TEST_SHELL"), NULL);
    if (process != NULL) {
        success = g_subprocess_communicate_utf8(process, "habitual | cat\nts 0 | cat\n", NULL, &output, &errors, NULL) &&
                  g_subprocess_get_if_exited(process) && g_subprocess_get_exit_status(process) == 0 &&
                  strstr(output, "bash-alias") != NULL && strstr(output, "0  ") != NULL &&
                  strstr(output, "wrong-command") == NULL;
        g_object_unref(process);
    }
    g_object_unref(launcher);
done:
    if (!success) fprintf(stderr, "Falló la tubería con Bash: %s\n", errors != NULL ? errors : "");
    g_remove(bashrc); g_rmdir(directory);
    g_free(output); g_free(errors); g_free(bashrc); g_free(directory);
    return success;
}

static int check_profile_management(void)
{
    char *directory = g_dir_make_tmp("nieves-profile-management-XXXXXX", NULL);
    char *parent, *profiles, *path, *selection_path, *selection = NULL;
    GSubprocessLauncher *launcher;
    GSubprocess *process;
    int success = 0;
    if (directory == NULL) return 0;
    parent = g_build_filename(directory, "nieves-terminal", NULL);
    profiles = g_build_filename(parent, "profiles", NULL);
    path = g_build_filename(profiles, "work.conf", NULL);
    selection_path = g_build_filename(parent, "selected-profile", NULL);
    launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDIN_PIPE | G_SUBPROCESS_FLAGS_STDOUT_SILENCE |
                                         G_SUBPROCESS_FLAGS_STDERR_SILENCE);
    g_subprocess_launcher_setenv(launcher, "XDG_CONFIG_HOME", directory, TRUE);
    g_subprocess_launcher_unsetenv(launcher, "NIEVES_PROFILE");
    g_subprocess_launcher_unsetenv(launcher, "NIEVES_IMAGE_SOCKET");
    process = g_subprocess_launcher_spawn(launcher, NULL, g_getenv("NIEVES_TEST_SHELL"), NULL);
    if (process != NULL) {
        success = g_subprocess_communicate_utf8(process, "profile --create work\nprofile --remove work\n", NULL, NULL, NULL, NULL) &&
                  g_subprocess_get_if_exited(process) && g_subprocess_get_exit_status(process) == 1 &&
                  g_file_test(path, G_FILE_TEST_IS_REGULAR);
        g_object_unref(process);
    }
    process = g_subprocess_launcher_spawn(launcher, NULL, g_getenv("NIEVES_TEST_SHELL"), NULL);
    if (process != NULL) {
        success = success && g_subprocess_communicate_utf8(process, "profile --pick default\nprofile --remove work\n", NULL, NULL, NULL, NULL) &&
                  g_subprocess_get_if_exited(process) && g_subprocess_get_exit_status(process) == 0 &&
                  !g_file_test(path, G_FILE_TEST_EXISTS) &&
                  g_file_get_contents(selection_path, &selection, NULL, NULL) && g_strcmp0(selection, "default") == 0;
        g_object_unref(process);
    } else success = 0;
    g_object_unref(launcher);
    g_remove(path); g_remove(selection_path); g_rmdir(profiles); g_rmdir(parent); g_rmdir(directory);
    g_free(selection); g_free(selection_path); g_free(path); g_free(profiles); g_free(parent); g_free(directory);
    if (!success) fputs("Falló la gestión de perfiles\n", stderr);
    return success;
}

static int check_wallpaper_profile(void)
{
    char *directory = g_dir_make_tmp("nieves-wallpaper-profile-XXXXXX", NULL);
    char *previous_config = g_strdup(g_getenv("XDG_CONFIG_HOME"));
    char *previous_profile = g_strdup(g_getenv("NIEVES_PROFILE"));
    char *parent, *profiles, *path;
    Theme original, loaded;
    int success;
    if (directory == NULL) return 0;
    g_setenv("XDG_CONFIG_HOME", directory, TRUE);
    g_unsetenv("NIEVES_PROFILE");
    theme_load(&original, "/nonexistent-nieves-test-theme");
    success = original.wallpaper_path[0] == '\0' && strcmp(original.wallpaper_mode, "fill") == 0 &&
              original.wallpaper_dim == 30 && strcmp(original.wallpaper_animate, "focus") == 0 &&
              original.wallpaper_pause_on_battery == 1 && original.pane_min_cols == 20 && original.pane_min_rows == 5 &&
              original.scrollback_lines == 10000;
    g_strlcpy(original.wallpaper_path, "/tmp/image.png", sizeof(original.wallpaper_path));
    g_strlcpy(original.wallpaper_mode, "tile", sizeof(original.wallpaper_mode));
    g_strlcpy(original.wallpaper_animate, "never", sizeof(original.wallpaper_animate));
    original.wallpaper_dim = 42;
    original.wallpaper_pause_on_battery = 0;
    original.pane_min_cols = 37;
    original.pane_min_rows = 9;
    original.scrollback_lines = 0;
    g_strlcpy(original.tab_indicator_color, "#123456", sizeof(original.tab_indicator_color));
    original.tab_indicators = 0;
    original.tab_indicator_animate = 0;
    original.notify_min_duration = 23.5;
    original.notify_unfocused = 0;
    success = success && theme_save_profile(&original, "wallpaper-test");
    g_setenv("NIEVES_PROFILE", "wallpaper-test", TRUE);
    theme_load(&loaded, "/nonexistent-nieves-test-theme");
    success = success && strcmp(loaded.wallpaper_path, original.wallpaper_path) == 0 &&
              strcmp(loaded.wallpaper_mode, "tile") == 0 && loaded.wallpaper_dim == 42 &&
              strcmp(loaded.wallpaper_animate, "never") == 0 && loaded.wallpaper_pause_on_battery == 0 &&
              loaded.pane_min_cols == 37 && loaded.pane_min_rows == 9 && loaded.scrollback_lines == 0 &&
              strcmp(loaded.tab_indicator_color, "#123456") == 0 && !loaded.tab_indicators &&
              !loaded.tab_indicator_animate && loaded.notify_min_duration == 23.5 && !loaded.notify_unfocused;
    if (previous_config != NULL) g_setenv("XDG_CONFIG_HOME", previous_config, TRUE); else g_unsetenv("XDG_CONFIG_HOME");
    if (previous_profile != NULL) g_setenv("NIEVES_PROFILE", previous_profile, TRUE); else g_unsetenv("NIEVES_PROFILE");
    parent = g_build_filename(directory, "nieves-terminal", NULL);
    profiles = g_build_filename(parent, "profiles", NULL);
    path = g_build_filename(profiles, "wallpaper-test.conf", NULL);
    g_remove(path); g_rmdir(profiles); g_rmdir(parent); g_rmdir(directory);
    g_free(path); g_free(profiles); g_free(parent); g_free(directory);
    g_free(previous_config); g_free(previous_profile);
    if (!success) fputs("Falló el perfil de fondo\n", stderr);
    return success;
}

int main(void)
{
    Theme theme;

    if (g_getenv("NIEVES_TEST_SHELL") == NULL) {
        char *shell = g_canonicalize_filename("build/nieves-shell", NULL);
        g_setenv("NIEVES_TEST_SHELL", shell, TRUE);
        g_free(shell);
    }
    theme_load(&theme, "/nonexistent-nieves-test-theme");
    return !(check_prompt(&theme, 0, 0.2, NULL) &&
             check_prompt(&theme, 0, 2.4, "[✓ 2.4s]") &&
             check_prompt(&theme, 1, 0.3, "[✗ 1]") &&
             check_prompt(&theme, 1, 754.2, "[✗ 1 · 12m 34s]") &&
             check_prompt(&theme, 0, 3720, "[✓ 1h 02m]") &&
             check_alias_editor() && check_wallpaper_profile() && check_bash_pipeline() &&
             check_profile_management() && check_command_help() &&
             check_shell_status("", 0) &&
             check_shell_status("false\n", 1) &&
             check_shell_status("true\nfalse\n\nexit\n", 1) &&
             check_shell_status("false\ntrue\n", 0) &&
             check_shell_status("false\nhelp\n", 0) &&
             check_shell_status("ts 0 | cat\n", 0) &&
             check_shell_status("printf ignored | ts 0\n", 0) &&
             check_shell_status("help | cat\n", 0) &&
             check_shell_status("true | ts invalid\n", 2) &&
             check_shell_status("profile -rm\n", 2) &&
             check_shell_status("sh -c 'exit 42'\n", 42) &&
             check_shell_status("kill -TERM $$\n", 143) &&
             check_shell_status("reload extra\n", 2) &&
             check_shell_status("nt --reload\n", 1) &&
             check_shell_status("killport 0\n", 2) &&
             check_shell_status("killport 8080\n", 1) &&
             check_shell_status("cd /nonexistent-nieves-test-directory\n", 1));
}