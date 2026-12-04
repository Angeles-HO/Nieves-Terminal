#include "cmd.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <gio/gio.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    const char *short_name;
    const char *long_name;
    const char *description;
} ReservedOption;

static const ReservedOption reserved[] = {
    {"-h", "--help", "Ayuda"}, {"-l", "--list", "Listar"},
    {"-i", "--info", "Ver detalle"}, {"-c", "--create", "Crear"},
    {"-e", "--edit", "Abrir en editor"}, {"-rm", "--remove", "Eliminar"},
    {"-f", "--find", "Buscar texto"}, {"-o", "--output", "Escribir salida en archivo"},
    {"-n", "--count", "Cantidad"}, {"-y", "--yes", "No pedir confirmación"},
    {"-v", "--verbose", "Más detalle"}, {NULL, "--force", "Sobrescribir o forzar"},
    {NULL, "--json", "Salida estructurada"}
};

static gboolean contains_option(const char *text, const char *option)
{
    const char *found = text;
    size_t length = strlen(option);
    while ((found = strstr(found, option)) != NULL) {
        char before = found == text ? '\0' : found[-1];
        char after = found[length];
        if (!(g_ascii_isalnum(before) || before == '-' || before == '_') &&
            !(g_ascii_isalnum(after) || after == '-' || after == '_')) return TRUE;
        found++;
    }
    return FALSE;
}

static gboolean contains_reserved_row(const char *text, const ReservedOption *option)
{
    char **lines = g_strsplit(text, "\n", -1);
    char *short_name = option->short_name != NULL ? g_strdup_printf("`%s`", option->short_name) : g_strdup("—");
    char *long_name = g_strdup_printf("`%s`", option->long_name);
    gboolean found = FALSE;
    for (guint index = 0; lines[index] != NULL && !found; index++) {
        char **cells = g_strsplit(lines[index], "|", -1);
        if (g_strv_length(cells) == 5 && *cells[0] == '\0' && *cells[4] == '\0' &&
            strcmp(g_strstrip(cells[1]), short_name) == 0 &&
            strcmp(g_strstrip(cells[2]), long_name) == 0 &&
            strcmp(g_strstrip(cells[3]), option->description) == 0) found = TRUE;
        g_strfreev(cells);
    }
    g_free(short_name);
    g_free(long_name);
    g_strfreev(lines);
    return found;
}

static gboolean has_command_documentation(const char *documentation, const char *name)
{
    static const char *grouped[] = {"cd", "exit", "help", "reload", "nt"};
    char *heading = g_strdup_printf("## %s", name);
    char **lines = g_strsplit(documentation, "\n", -1);
    gboolean found = FALSE;
    for (guint index = 0; lines[index] != NULL && !found; index++) {
        size_t length = strlen(heading);
        if (g_str_has_prefix(lines[index], heading) && (lines[index][length] == '\0' || lines[index][length] == ' '))
            found = TRUE;
    }
    for (size_t index = 0; index < G_N_ELEMENTS(grouped) && !found; index++) {
        if (strcmp(name, grouped[index]) == 0) {
            char *token = g_strdup_printf("`%s`", name);
            found = strstr(documentation, token) != NULL;
            g_free(token);
        }
    }
    g_strfreev(lines);
    g_free(heading);
    return found;
}

static gint compare_names(gconstpointer left, gconstpointer right)
{
    return g_strcmp0(*(char * const *)left, *(char * const *)right);
}

static void snapshot_tree(GChecksum *checksum, const char *directory)
{
    GDir *dir = g_dir_open(directory, 0, NULL);
    GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
    const char *name;
    g_assert_nonnull(dir);
    while ((name = g_dir_read_name(dir)) != NULL) g_ptr_array_add(names, g_strdup(name));
    g_dir_close(dir);
    g_ptr_array_sort(names, compare_names);
    for (guint index = 0; index < names->len; index++) {
        const char *entry = g_ptr_array_index(names, index);
        char *path = g_build_filename(directory, entry, NULL);
        g_checksum_update(checksum, (const guchar *)entry, strlen(entry) + 1);
        if (g_file_test(path, G_FILE_TEST_IS_DIR)) snapshot_tree(checksum, path);
        else {
            char *contents = NULL;
            gsize length = 0;
            g_assert_true(g_file_get_contents(path, &contents, &length, NULL));
            g_checksum_update(checksum, (const guchar *)contents, length);
            g_free(contents);
        }
        g_free(path);
    }
    g_ptr_array_unref(names);
}

static char *tree_hash(const char *directory)
{
    GChecksum *checksum = g_checksum_new(G_CHECKSUM_SHA256);
    char *result;
    snapshot_tree(checksum, directory);
    result = g_strdup(g_checksum_get_string(checksum));
    g_checksum_free(checksum);
    return result;
}

static void remove_tree(const char *directory)
{
    GDir *dir = g_dir_open(directory, 0, NULL);
    const char *name;
    g_assert_nonnull(dir);
    while ((name = g_dir_read_name(dir)) != NULL) {
        char *path = g_build_filename(directory, name, NULL);
        if (g_file_test(path, G_FILE_TEST_IS_DIR)) remove_tree(path);
        else g_assert_cmpint(g_remove(path), ==, 0);
        g_free(path);
    }
    g_dir_close(dir);
    g_assert_cmpint(g_rmdir(directory), ==, 0);
}

static void test_retired_options(void)
{
    static const struct { const char *command; const char *suggestion; } cases[] = {
        {"profile -d", "profile default"}, {"profile -d extra", "profile default"},
        {"req -s GET http://127.0.0.1:1/", "req MÉTODO URL"},
        {"req GET http://127.0.0.1:1/ -s", "req MÉTODO URL"},
        {"icat -h 10 image.png", "icat -H ALTO RUTA"},
        {"z -o 1", "z N"}, {"todo -d 1", "todo -rm N"},
        {"wallpaper -c", "wallpaper -rm"}, {"wallpaper --clear", "wallpaper -rm"},
        {"wallpaper -o 40", "wallpaper --opacity N"},
        {"wallpaper -fill", "wallpaper -m MODO"}, {"wallpaper -fit", "wallpaper -m MODO"},
        {"wallpaper -center", "wallpaper -m MODO"}, {"wallpaper -tile", "wallpaper -m MODO"},
        {"mon -h -n", "mon --keys"}, {"mon --help -n", "mon --keys"}
    };
    static const char *files[] = {
        "config/nieves-terminal/selected-profile", "config/nieves-terminal/profiles/work.conf",
        "state/nieves-terminal/directories", "state/nieves-terminal/todo/snapshot",
        "state/nieves-terminal/req-history", "notes/project/note.md", "project/source.txt"
    };
    char *root = g_dir_make_tmp("nieves-options-XXXXXX", NULL);
    char *config = g_build_filename(root, "config", NULL);
    char *state = g_build_filename(root, "state", NULL);
    char *project = g_build_filename(root, "project", NULL);
    GSubprocessLauncher *launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDIN_PIPE |
        G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE);
    char *before;
    g_assert_nonnull(root);
    for (size_t index = 0; index < G_N_ELEMENTS(files); index++) {
        char *path = g_build_filename(root, files[index], NULL);
        char *parent = g_path_get_dirname(path);
        g_assert_cmpint(g_mkdir_with_parents(parent, 0700), ==, 0);
        g_assert_true(g_file_set_contents(path, index == 0 ? "default" : "preserve\n", -1, NULL));
        g_free(parent);
        g_free(path);
    }
    g_subprocess_launcher_set_cwd(launcher, project);
    g_subprocess_launcher_setenv(launcher, "HOME", root, TRUE);
    g_subprocess_launcher_setenv(launcher, "XDG_CONFIG_HOME", config, TRUE);
    g_subprocess_launcher_setenv(launcher, "XDG_STATE_HOME", state, TRUE);
    g_subprocess_launcher_unsetenv(launcher, "NIEVES_PROFILE");
    g_subprocess_launcher_unsetenv(launcher, "NIEVES_APP_SOCKET");
    g_subprocess_launcher_unsetenv(launcher, "NIEVES_IMAGE_SOCKET");
    before = tree_hash(root);
    for (size_t index = 0; index < G_N_ELEMENTS(cases); index++) {
        GSubprocess *process = g_subprocess_launcher_spawn(launcher, NULL, g_getenv("NIEVES_TEST_SHELL"), NULL);
        char *input = g_strconcat(cases[index].command, "\n", NULL);
        char *output = NULL, *errors = NULL, *after;
        g_assert_nonnull(process);
        g_assert_true(g_subprocess_communicate_utf8(process, input, NULL, &output, &errors, NULL));
        if (g_subprocess_get_exit_status(process) != 2 || strstr(errors, cases[index].suggestion) == NULL)
            g_error("La opción retirada no se rechazó correctamente: %s (%s)", cases[index].command, errors);
        after = tree_hash(root);
        if (strcmp(before, after) != 0) g_error("La opción retirada modificó archivos: %s", cases[index].command);
        g_free(after); g_free(input); g_free(output); g_free(errors);
        g_object_unref(process);
    }
    {
        size_t option_count;
        const CommandOption *catalog = registry_options(&option_count);
        for (size_t command = 0; command < registry_completion_count(); command++) {
            const char *name = registry_completion_name(command);
            for (size_t item = 0; item < G_N_ELEMENTS(reserved); item++) {
                for (int form = 0; form < 2; form++) {
                    const char *option = form == 0 ? reserved[item].short_name : reserved[item].long_name;
                    gboolean supported = FALSE;
                    GSubprocess *process;
                    char *input, *output = NULL, *errors = NULL, *after;
                    if (option == NULL) continue;
                    for (size_t index = 0; index < option_count; index++)
                        if (strcmp(name, catalog[index].command) == 0 &&
                            (g_strcmp0(option, catalog[index].short_name) == 0 || strcmp(option, catalog[index].long_name) == 0))
                            supported = TRUE;
                    if (supported || (strcmp(name, "z") == 0 && strcmp(option, "-o") == 0) ||
                        (strcmp(name, "wallpaper") == 0 && (strcmp(option, "-c") == 0 || strcmp(option, "-o") == 0))) continue;
                    process = g_subprocess_launcher_spawn(launcher, NULL, g_getenv("NIEVES_TEST_SHELL"), NULL);
                    g_assert_nonnull(process);
                    input = g_strdup_printf("%s %s\n", name, option);
                    g_assert_true(g_subprocess_communicate_utf8(process, input, NULL, &output, &errors, NULL));
                    if (g_subprocess_get_exit_status(process) != 2 || strstr(errors, "opción reservada no admitida") == NULL)
                        g_error("La opción reservada no admitida no se rechazó: %s %s (%s)", name, option, errors);
                    after = tree_hash(root);
                    if (strcmp(before, after) != 0) g_error("Una opción reservada no admitida modificó archivos: %s %s", name, option);
                    g_free(after); g_free(input); g_free(output); g_free(errors);
                    g_object_unref(process);
                }
            }
        }
    }
    g_object_unref(launcher);
    g_free(before);
    remove_tree(root);
    g_free(project); g_free(state); g_free(config); g_free(root);
}

static void test_retired_help(void)
{
    static const struct { const char *command; const char *option; } retired[] = {
        {"profile", "-d"}, {"z", "-o"}, {"todo", "-d"},
        {"wallpaper", "-c"}, {"wallpaper", "--clear"}, {"wallpaper", "-o"},
        {"wallpaper", "-fill"}, {"wallpaper", "-fit"},
        {"wallpaper", "-center"}, {"wallpaper", "-tile"}, {"mon", "-n"}
    };
    for (size_t index = 0; index < G_N_ELEMENTS(retired); index++) {
        char *path = g_strdup_printf("lang/en/%s.ini", retired[index].command);
        GKeyFile *file = g_key_file_new();
        char *text;
        g_assert_true(g_key_file_load_from_file(file, path, G_KEY_FILE_NONE, NULL));
        text = g_key_file_get_string(file, "help", "text", NULL);
        if (text == NULL || contains_option(text, retired[index].option))
            g_error("La ayuda %s documenta la opción retirada %s", path, retired[index].option);
        g_free(text); g_key_file_unref(file); g_free(path);
    }
    {
        static const struct { const char *path; const char *pattern; } contextual[] = {
            {"lang/en/req.ini", "req [-s]"}, {"lang/en/req.ini", "req -s"},
            {"lang/en/mon.ini", "-h -n"}, {"lang/en/mon.ini", "--help -n"}
        };
        for (size_t index = 0; index < G_N_ELEMENTS(contextual); index++) {
            char *text = NULL;
            g_assert_true(g_file_get_contents(contextual[index].path, &text, NULL, NULL));
            if (strstr(text, contextual[index].pattern) != NULL)
                g_error("La ayuda %s documenta la forma retirada %s", contextual[index].path, contextual[index].pattern);
            g_free(text);
        }
    }
    {
        GKeyFile *file = g_key_file_new();
        const char *occurrence;
        char *text;
        g_assert_true(g_key_file_load_from_file(file, "lang/en/icat.ini", G_KEY_FILE_NONE, NULL));
        text = g_key_file_get_string(file, "help", "text", NULL);
        g_assert_nonnull(text);
        occurrence = text;
        while ((occurrence = strstr(occurrence, "-h")) != NULL) {
            if ((occurrence == text || occurrence[-1] != '-') && !g_str_has_prefix(occurrence, "-h, --help"))
                g_error("La ayuda de icat documenta -h fuera de la opción de ayuda");
            occurrence += 2;
        }
        g_free(text);
        g_key_file_unref(file);
    }
}

int main(void)
{
    size_t count;
    const CommandOption *options = registry_options(&count);
    char *documentation = NULL;
    g_assert_true(g_file_get_contents("Docs/commands.md", &documentation, NULL, NULL));
    for (size_t index = 0; index < G_N_ELEMENTS(reserved); index++) {
        if (!contains_reserved_row(documentation, &reserved[index]))
            g_error("Falta la fila de documentación: %s", reserved[index].long_name);
    }
    {
        GKeyFile *help = g_key_file_new();
        char *text;
        g_assert_true(g_key_file_load_from_file(help, "lang/en/help.ini", G_KEY_FILE_NONE, NULL));
        text = g_key_file_get_string(help, "help", "text", NULL);
        g_assert_nonnull(text);
        for (size_t command = 0; command < registry_completion_count(); command++) {
            const char *name = registry_completion_name(command);
            if (!has_command_documentation(documentation, name)) g_error("Falta documentación para %s", name);
            if (!contains_option(text, name)) g_error("Falta %s en la lista de help", name);
        }
        g_free(text);
        g_key_file_unref(help);
    }
    g_free(documentation);
    for (size_t index = 0; index < count; index++) {
        const CommandOption *option = &options[index];
        gboolean known = FALSE, is_reserved = FALSE;
        char *path = g_strdup_printf("lang/en/%s.ini", option->command);
        GKeyFile *file = g_key_file_new();
        char *text;
        g_assert_nonnull(option->long_name);
        g_assert_true(g_str_has_prefix(option->long_name, "--"));
        g_assert_false(option->destructive && option->short_name != NULL);
        for (size_t command = 0; command < registry_completion_count(); command++)
            if (strcmp(option->command, registry_completion_name(command)) == 0) known = TRUE;
        g_assert_true(known);
        for (size_t item = 0; item < G_N_ELEMENTS(reserved); item++) {
            if ((option->short_name != NULL && g_strcmp0(option->short_name, reserved[item].short_name) == 0) ||
                strcmp(option->long_name, reserved[item].long_name) == 0) {
                g_assert_cmpstr(option->short_name, ==, reserved[item].short_name);
                g_assert_cmpstr(option->long_name, ==, reserved[item].long_name);
                is_reserved = TRUE;
            }
        }
        g_assert_cmpint(option->reserved, ==, is_reserved);
        for (size_t other = 0; other < index; other++) {
            if (strcmp(option->command, options[other].command) != 0) continue;
            g_assert_cmpstr(option->long_name, !=, options[other].long_name);
            if (option->short_name != NULL && options[other].short_name != NULL)
                g_assert_cmpstr(option->short_name, !=, options[other].short_name);
        }
        if (!g_key_file_load_from_file(file, path, G_KEY_FILE_NONE, NULL)) g_error("No se pudo leer %s", path);
        text = g_key_file_get_string(file, "help", option->help_key, NULL);
        if (text == NULL || !contains_option(text, option->long_name) ||
            (option->short_name != NULL && !contains_option(text, option->short_name)))
            g_error("La ayuda %s no documenta %s / %s", path,
                    option->short_name != NULL ? option->short_name : "", option->long_name);
        g_free(text);
        g_key_file_unref(file);
        g_free(path);
    }
    for (size_t command = 0; command < registry_completion_count(); command++) {
        gboolean found = FALSE;
        for (size_t index = 0; index < count; index++)
            if (strcmp(registry_completion_name(command), options[index].command) == 0) found = TRUE;
        g_assert_true(found);
    }
    test_retired_help();
    test_retired_options();
    return 0;
}