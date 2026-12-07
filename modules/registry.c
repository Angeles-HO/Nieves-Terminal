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
    {"pinfo", "Detectar tipos de proyecto", pinfo_run},
    {"req", "Solicitudes HTTP y archivos REST", req_run},
    {"ts", "Convertir timestamps en milisegundos", ts_run},
    {"todo", "Buscar tareas del proyecto", todo_run},
    {"wallpaper", "Cambiar el fondo de la pestaña", wallpaper_run}
};
static const char *shell_commands[] = {"cd", "exit", "help", "profile", "reload", "nt", "z", "nex", "iav"};

#define HELP(command) {command, "-h", "--help", 1, 0, "text"}
#define OPTION(command, short_name, long_name, reserved, destructive) \
    {command, short_name, long_name, reserved, destructive, "text"}
static const CommandOption options[] = {
    HELP("cd"), HELP("exit"), HELP("help"), HELP("reload"),
    HELP("nt"), OPTION("nt", NULL, "--reload", 0, 0),
    HELP("z"), OPTION("z", "-l", "--list", 1, 0),
    HELP("nex"), OPTION("nex", NULL, "--pick", 0, 0), OPTION("nex", NULL, "--hidden", 0, 0),
    OPTION("nex", NULL, "--install-font", 0, 0), OPTION("nex", NULL, "--font-status", 0, 0),
    OPTION("nex", NULL, "--remove-font", 0, 0),
    OPTION("nex", NULL, "--no-preview", 0, 0),
    HELP("iav"), OPTION("iav", "-i", "--info", 1, 0), OPTION("iav", "-w", "--width", 0, 0),
    OPTION("iav", "-H", "--height", 0, 0), OPTION("iav", NULL, "--start", 0, 0),
    OPTION("iav", NULL, "--volume", 0, 0), OPTION("iav", NULL, "--mute", 0, 0),
    OPTION("iav", NULL, "--loop", 0, 0), OPTION("iav", NULL, "--no-video", 0, 0),
    OPTION("iav", NULL, "--json", 1, 0),
    HELP("profile"), OPTION("profile", "-l", "--list", 1, 0),
    OPTION("profile", "-c", "--create", 1, 0), OPTION("profile", "-e", "--edit", 1, 0),
    OPTION("profile", "-rm", "--remove", 1, 0), OPTION("profile", "-p", "--pick", 0, 0),
    HELP("alias"), OPTION("alias", "-l", "--list", 1, 0), OPTION("alias", "-i", "--info", 1, 0),
    OPTION("alias", "-c", "--create", 1, 0), OPTION("alias", "-e", "--edit", 1, 0),
    OPTION("alias", "-rm", "--remove", 1, 0), OPTION("alias", "-ev", "--edit-value", 0, 0),
    OPTION("alias", "-ed", "--edit-desc", 0, 0), OPTION("alias", NULL, "--force", 1, 1),
    HELP("icat"), OPTION("icat", "-w", "--width", 0, 0), OPTION("icat", "-H", "--height", 0, 0),
    HELP("preview"), HELP("killport"),
    HELP("mon"), OPTION("mon", "-t", "--top", 0, 0), OPTION("mon", "-1", "--once", 0, 0),
    OPTION("mon", NULL, "--keys", 0, 0), OPTION("mon", NULL, "--json", 1, 0),
    HELP("fnote"), OPTION("fnote", "-c", "--create", 1, 0), OPTION("fnote", "-e", "--edit", 1, 0),
    OPTION("fnote", "-i", "--info", 1, 0), OPTION("fnote", "-l", "--list", 1, 0),
    OPTION("fnote", "-f", "--find", 1, 0), OPTION("fnote", "-rm", "--remove", 1, 0),
    OPTION("fnote", "-y", "--yes", 1, 0), OPTION("fnote", "-q", "--quiet", 0, 0),
    OPTION("fnote", NULL, "--run", 0, 0), OPTION("fnote", NULL, "--open", 0, 0),
    OPTION("fnote", NULL, "--append", 0, 0), OPTION("fnote", NULL, "--force", 1, 1),
    OPTION("fnote", NULL, "--capture", 0, 0), OPTION("fnote", NULL, "--command", 0, 0),
    HELP("pinfo"), OPTION("pinfo", "-l", "--list", 1, 0),
    OPTION("pinfo", "-v", "--verbose", 1, 0),
    OPTION("pinfo", "-i", "--info", 1, 0), OPTION("pinfo", NULL, "--json", 1, 0),
    OPTION("pinfo", NULL, "--depth", 0, 0),
    HELP("req"), OPTION("req", "-l", "--list", 1, 0), OPTION("req", "-n", "--count", 1, 0),
    OPTION("req", "-e", "--edit", 1, 0), OPTION("req", "-r", "--file", 0, 0),
    OPTION("req", "-H", "--header", 0, 0), OPTION("req", "-d", "--data", 0, 0),
    OPTION("req", "-s", "--send", 0, 0), OPTION("req", NULL, "--history", 0, 0),
    OPTION("req", NULL, "--all", 0, 0), OPTION("req", NULL, "--request", 0, 0),
    OPTION("req", NULL, "--metadata-json", 0, 0), OPTION("req", NULL, "--json", 1, 0),
    OPTION("req", NULL, "--clear", 0, 1),
    HELP("todo"), OPTION("todo", "-l", "--list", 1, 0), OPTION("todo", "-rm", "--remove", 1, 0),
    OPTION("todo", NULL, "--json", 1, 0), OPTION("todo", NULL, "--force", 1, 0),
    OPTION("todo", NULL, "--include", 0, 0), OPTION("todo", NULL, "--exclude", 0, 0),
    OPTION("todo", NULL, "--no-gitignore", 0, 0), HELP("ts"),
    HELP("wallpaper"), OPTION("wallpaper", "-rm", "--remove", 1, 0),
    OPTION("wallpaper", "-m", "--mode", 0, 0), OPTION("wallpaper", "-d", "--dim", 0, 0),
    OPTION("wallpaper", NULL, "--opacity", 0, 0), OPTION("wallpaper", "-a", "--animate", 0, 0),
    OPTION("wallpaper", "-b", "--battery-pause", 0, 0)
};
#undef OPTION
#undef HELP

const CommandOption *registry_options(size_t *count)
{
    if (count != NULL) *count = sizeof(options) / sizeof(options[0]);
    return options;
}

int registry_is_reserved_option(const char *name)
{
    static const char *names[] = {
        "-h", "--help", "-l", "--list", "-i", "--info", "-c", "--create",
        "-e", "--edit", "-rm", "--remove", "-f", "--find", "-o", "--output",
        "-n", "--count", "-y", "--yes", "-v", "--verbose", "--force", "--json"
    };
    for (size_t index = 0; index < G_N_ELEMENTS(names); index++)
        if (strcmp(name, names[index]) == 0) return 1;
    return 0;
}

int registry_check_reserved(int argc, char **argv)
{
    if (argc < 2) return 0;
    if ((strcmp(argv[0], "z") == 0 && strcmp(argv[1], "-o") == 0) ||
        (strcmp(argv[0], "wallpaper") == 0 &&
         (strcmp(argv[1], "-c") == 0 || strcmp(argv[1], "-o") == 0))) return 0;
    if (!registry_is_reserved_option(argv[1])) return 0;
    for (size_t index = 0; index < G_N_ELEMENTS(options); index++)
        if (strcmp(argv[0], options[index].command) == 0 &&
            (g_strcmp0(argv[1], options[index].short_name) == 0 || strcmp(argv[1], options[index].long_name) == 0))
            return 0;
    fprintf(stderr, "%s: opción reservada no admitida: %s\n", argv[0], argv[1]);
    return 2;
}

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
    if (argc == 2 && strcmp(argv[0], "mon") == 0 && strcmp(argv[1], "--keys") == 0) key = "navigation";
    else if (argc != 2 || (strcmp(argv[1], "-h") != 0 && strcmp(argv[1], "--help") != 0)) return -1;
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
    if (registry_check_reserved(argc, argv) != 0) return 2;
    {
        int help = registry_command_help(argc, argv);
        if (help >= 0) return help;
    }
    if (strcmp(argv[0], "help") == 0) {
        return argc == 1 ? registry_print_command_help("help", "text") : 2;
    }

    for (index = 0; index < sizeof(commands) / sizeof(commands[0]); index++) {
        if (strcmp(argv[0], commands[index].name) == 0) {
            return commands[index].handler(argc, argv, theme);
        }
    }
    return 127;
}
