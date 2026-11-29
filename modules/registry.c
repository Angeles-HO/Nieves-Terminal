#include "cmd.h"

#include <glib.h>
#include <stdio.h>
#include <string.h>

static const InternalCommand commands[] = {
    {"icat", "Mostrar una imagen en la terminal", icat_run},
    {"preview", "Previsualizar una imagen o la primera página de un PDF", preview_run},
    {"alias", "Administrar alias de comandos", alias_run},
    {"mon", "Mostrar métricas del sistema", mon_run},
    {"killport", "Finalizar el dueño de un puerto con confirmación", killport_run},
    {"fnote", "Administrar notas del proyecto", fnote_run},
    {"req", "Solicitudes HTTP y archivos REST", req_run},
    {"ts", "Convertir timestamps en milisegundos", ts_run},
    {"todo", "Buscar tareas del proyecto", todo_run},
    {"wallpaper", "Cambiar el fondo de la pestaña", wallpaper_run}
};
static const char *shell_commands[] = {"cd", "exit", "help", "profile", "reload", "nt", "z"};

int registry_print_command_help(const char *command, const char *key)
{
    GError *error = NULL;
    GKeyFile *file = g_key_file_new();
    char *executable = g_file_read_link("/proc/self/exe", &error);
    char *binary_directory = executable != NULL ? g_path_get_dirname(executable) : NULL;
    char *root = binary_directory != NULL ? g_path_get_dirname(binary_directory) : NULL;
    char *name = g_strconcat(command, ".ini", NULL);
    char *path = root != NULL ? g_build_filename(root, "lang", "en", name, NULL) : NULL;
    char *text = NULL;
    int result = 1;
    if (path != NULL && g_key_file_load_from_file(file, path, G_KEY_FILE_NONE, &error))
        text = g_key_file_get_string(file, "help", key, &error);
    if (text != NULL && *text != '\0') {
        fputs(text, stdout);
        if (!g_str_has_suffix(text, "\n")) fputc('\n', stdout);
        result = 0;
    } else fprintf(stderr, "%s: help unavailable%s%s\n", command, error != NULL ? ": " : "", error != NULL ? error->message : "");
    g_clear_error(&error);
    g_free(text);
    g_free(path);
    g_free(name);
    g_free(root);
    g_free(binary_directory);
    g_free(executable);
    g_key_file_unref(file);
    return result;
}

int registry_command_help(int argc, char **argv)
{
    const char *key = "text";
    gboolean known = FALSE;
    if (argc < 2 || (strcmp(argv[1], "-h") != 0 && strcmp(argv[1], "--help") != 0)) return -1;
    if (argc == 3 && strcmp(argv[0], "mon") == 0 && strcmp(argv[2], "-n") == 0) key = "navigation";
    else if (argc != 2) return -1;
    for (size_t index = 0; index < registry_completion_count(); index++)
        if (strcmp(argv[0], registry_completion_name(index)) == 0) { known = TRUE; break; }
    if (known && strcmp(argv[0], "mon") == 0 && g_getenv("NIEVES_MON_LANGUAGE_FILE") != NULL &&
        *g_getenv("NIEVES_MON_LANGUAGE_FILE") != '\0') return mon_run(argc, argv, NULL);
    return known ? registry_print_command_help(argv[0], key) : -1;
}

size_t registry_completion_count(void)
{
    return sizeof(shell_commands) / sizeof(shell_commands[0]) +
           sizeof(commands) / sizeof(commands[0]);
}

const char *registry_completion_name(size_t index)
{
    if (index < sizeof(shell_commands) / sizeof(shell_commands[0])) {
        return shell_commands[index];
    }
    index -= sizeof(shell_commands) / sizeof(shell_commands[0]);
    return index < sizeof(commands) / sizeof(commands[0]) ? commands[index].name : NULL;
}

void registry_print_help(void)
{
    registry_print_command_help("help", "text");
}

int registry_run(int argc, char **argv, const Theme *theme)
{
    size_t index;

    if (argc == 0) {
        return 1;
    }
    {
        int help = registry_command_help(argc, argv);
        if (help >= 0) return help;
    }
    if (strcmp(argv[0], "help") == 0) {
        return registry_print_command_help("help", "text");
    }

    for (index = 0; index < sizeof(commands) / sizeof(commands[0]); index++) {
        if (strcmp(argv[0], commands[index].name) == 0) {
            return commands[index].handler(argc, argv, theme);
        }
    }
    return 127;
}
