#define _POSIX_C_SOURCE 200809L

#include "cmd.h"
#include "shell/aliases.h"

#include <glib.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

static char *alias_directory(void)
{
    const char *base = getenv("XDG_CONFIG_HOME");
    const char *home;

    if (base != NULL && base[0] == '/') return g_build_filename(base, "nieves-terminal", NULL);
    home = getenv("HOME");
    if (home == NULL || home[0] != '/') return NULL;
    return g_build_filename(home, ".config", "nieves-terminal", NULL);
}

static int valid_name(const char *name)
{
    const unsigned char *character = (const unsigned char *)name;
    size_t index;

    if (*character == '\0' || strlen(name) > 64) return 0;
    for (; *character != '\0'; character++) {
        if (!((*character >= 'A' && *character <= 'Z') ||
              (*character >= 'a' && *character <= 'z') ||
              (*character >= '0' && *character <= '9') ||
              *character == '_' || *character == '-')) return 0;
    }
    for (index = 0; index < registry_completion_count(); index++) {
        if (strcmp(name, registry_completion_name(index)) == 0) return 0;
    }
    return 1;
}

static int valid_text(const char *text, int empty_allowed)
{
    const unsigned char *character = (const unsigned char *)text;

    if ((!empty_allowed && *character == '\0') || !g_utf8_validate(text, -1, NULL)) return 0;
    for (; *character != '\0'; character++) {
        if (*character < 32 || *character == 127) return 0;
    }
    return 1;
}

static GKeyFile *load_aliases(const char *path)
{
    GKeyFile *aliases = g_key_file_new();
    GError *error = NULL;
    struct stat status;

    if (lstat(path, &status) != 0) {
        if (errno == ENOENT) return aliases;
        fprintf(stderr, "alias: no se pudo abrir %s: %s\n", path, strerror(errno));
    } else if (!S_ISREG(status.st_mode)) {
        fprintf(stderr, "alias: %s no es un archivo regular\n", path);
    } else if (g_key_file_load_from_file(aliases, path, G_KEY_FILE_NONE, &error)) {
        return aliases;
    } else {
        fprintf(stderr, "alias: no se pudo leer %s: %s\n", path, error->message);
        g_error_free(error);
    }
    g_key_file_unref(aliases);
    return NULL;
}

static int save_aliases(GKeyFile *aliases, const char *directory, const char *path)
{
    char *contents;
    char *temporary;
    gsize length;
    gsize written = 0;
    int descriptor;
    int success = 0;

    contents = g_key_file_to_data(aliases, &length, NULL);
    temporary = g_build_filename(directory, ".aliases-XXXXXX", NULL);
    descriptor = g_mkstemp_full(temporary, O_RDWR | O_CLOEXEC, 0600);
    if (descriptor < 0) {
        fprintf(stderr, "alias: no se pudo crear el archivo temporal: %s\n", strerror(errno));
        goto done;
    }
    while (written < length) {
        ssize_t count = write(descriptor, contents + written, length - written);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) break;
        written += (gsize)count;
    }
    if (written != length) {
        fprintf(stderr, "alias: no se pudo escribir el archivo: %s\n", strerror(errno));
        close(descriptor);
    } else if (close(descriptor) != 0) {
        fprintf(stderr, "alias: no se pudo cerrar el archivo: %s\n", strerror(errno));
    } else if (rename(temporary, path) != 0) {
        fprintf(stderr, "alias: no se pudo guardar %s: %s\n", path, strerror(errno));
    } else {
        success = 1;
    }
    unlink(temporary);
done:
    g_free(temporary);
    g_free(contents);
    return success;
}

static int read_alias(GKeyFile *aliases, const char *name, char **value, char **description)
{
    GError *error = NULL;

    *value = g_key_file_get_string(aliases, name, "command", &error);
    if (error == NULL) *description = g_key_file_get_string(aliases, name, "description", &error);
    else *description = NULL;
    if (error != NULL || !valid_text(*value, 0) || !valid_text(*description, 1)) {
        fprintf(stderr, "alias: datos inválidos para '%s'%s%s\n", name,
                error != NULL ? ": " : "", error != NULL ? error->message : "");
        g_clear_error(&error);
        g_clear_pointer(value, g_free);
        g_clear_pointer(description, g_free);
        return 0;
    }
    return 1;
}

static gint compare_names(gconstpointer left, gconstpointer right)
{
    return strcmp(*(const char *const *)left, *(const char *const *)right);
}

static char *table_escape(const char *text)
{
    char **parts = g_strsplit(text, "|", -1);
    char *escaped = g_strjoinv("\\|", parts);
    g_strfreev(parts);
    return escaped;
}

static char *edit_alias_command(const char *value)
{
    const char *editor = getenv("EDITOR");
    char *path = NULL, *contents = NULL;
    char **arguments = NULL, **command = NULL;
    GError *error = NULL;
    gsize length = 0, written = 0;
    int descriptor = -1, argument_count = 0, status;
    gboolean success = FALSE;
    if (editor == NULL || editor[0] == '\0') editor = "vi";
    if (!g_shell_parse_argv(editor, &argument_count, &arguments, &error) || argument_count == 0) goto done;
    descriptor = g_file_open_tmp("nieves-alias-XXXXXX", &path, &error);
    if (descriptor < 0) goto done;
    length = strlen(value);
    while (written < length) {
        ssize_t count = write(descriptor, value + written, length - written);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) goto done;
        written += (gsize)count;
    }
    if (write(descriptor, "\n", 1) != 1) goto done;
    if (close(descriptor) != 0) { descriptor = -1; goto done; }
    descriptor = -1;
    command = g_new0(char *, argument_count + 2);
    for (int index = 0; index < argument_count; index++) command[index] = arguments[index];
    command[argument_count] = path;
    if (!g_spawn_sync(NULL, command, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_CHILD_INHERITS_STDIN,
                      NULL, NULL, NULL, NULL, &status, &error) ||
        !g_spawn_check_wait_status(status, &error)) goto done;
    if (!g_file_get_contents(path, &contents, &length, &error)) goto done;
    if (length > 0 && contents[length - 1] == '\n') contents[--length] = '\0';
    if (length > 0 && contents[length - 1] == '\r') contents[--length] = '\0';
    if (strlen(contents) != length || !valid_text(contents, 0)) {
        fprintf(stderr, "alias: el comando editado debe ser una línea válida y no vacía\n");
        goto done;
    }
    success = TRUE;
done:
    if (error != NULL) { fprintf(stderr, "alias: error del editor: %s\n", error->message); g_error_free(error); }
    if (descriptor >= 0) close(descriptor);
    if (path != NULL) unlink(path);
    g_free(path);
    g_free(command);
    g_strfreev(arguments);
    if (!success) g_clear_pointer(&contents, g_free);
    return contents;
}

int alias_run(int argc, char **argv, const Theme *theme)
{
    char *directory = NULL, *path = NULL, *lock_path = NULL;
    char *value = NULL, *description = NULL;
    GKeyFile *aliases = NULL;
    int lock = -1, success = 0;
    int force = argc >= 5 && (strcmp(argv[1], "-c") == 0 || strcmp(argv[1], "--create") == 0) &&
                strcmp(argv[argc - 1], "--force") == 0;
    if (force) argc--;
    int list = argc == 2 && (strcmp(argv[1], "-l") == 0 || strcmp(argv[1], "--list") == 0);
    int inspect = argc == 3 && (strcmp(argv[1], "-i") == 0 || strcmp(argv[1], "--info") == 0);
    int create = (argc == 4 || argc == 5) && (strcmp(argv[1], "-c") == 0 || strcmp(argv[1], "--create") == 0);
    int edit_value = argc == 4 && (strcmp(argv[1], "-ev") == 0 || strcmp(argv[1], "--edit-value") == 0);
    int edit_editor = argc == 3 && (strcmp(argv[1], "-e") == 0 || strcmp(argv[1], "--edit") == 0);
    int edit_description = argc == 4 && (strcmp(argv[1], "-ed") == 0 || strcmp(argv[1], "--edit-desc") == 0);
    int remove = argc == 3 && (strcmp(argv[1], "-rm") == 0 || strcmp(argv[1], "--remove") == 0);
    int modifying = create || edit_value || edit_editor || edit_description || remove;

    (void)theme;
    if (!list && !inspect && !modifying) {
        fprintf(stderr, "Uso: alias -c NOMBRE COMANDO [DESCRIPCIÓN] | -e NOMBRE | -ev NOMBRE COMANDO | -ed NOMBRE DESCRIPCIÓN | -rm NOMBRE | -l | -i NOMBRE\n");
        return 1;
    }
    if (!list && !valid_name(argv[2])) {
        fprintf(stderr, "alias: nombre inválido o reservado: %s\n", argv[2]);
        return 1;
    }
    if ((create || edit_value) && !valid_text(argv[3], 0)) {
        fprintf(stderr, "alias: el comando no puede estar vacío ni contener caracteres de control\n");
        return 1;
    }
    if ((create && argc == 5 && !valid_text(argv[4], 1)) ||
        (edit_description && !valid_text(argv[3], 1))) {
        fprintf(stderr, "alias: descripción inválida\n");
        return 1;
    }
    directory = alias_directory();
    if (directory == NULL) {
        fprintf(stderr, "alias: no se encontró un directorio de configuración absoluto\n");
        goto done;
    }
    path = g_build_filename(directory, "aliases.conf", NULL);
    if (modifying) {
        if (g_mkdir_with_parents(directory, 0700) != 0) {
            fprintf(stderr, "alias: no se pudo crear %s: %s\n", directory, strerror(errno));
            goto done;
        }
        lock_path = g_build_filename(directory, ".aliases.lock", NULL);
        lock = open(lock_path, O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (lock < 0 || flock(lock, LOCK_EX) != 0) {
            fprintf(stderr, "alias: no se pudo bloquear la configuración: %s\n", strerror(errno));
            goto done;
        }
    }
    aliases = load_aliases(path);
    if (aliases == NULL) goto done;
    if (create && !force && g_key_file_has_group(aliases, argv[2])) {
        fprintf(stderr, "alias: '%s' ya existe; usa --force para reemplazarlo\n", argv[2]);
        goto done;
    }
    if (list) {
        gsize count, index;
        char **names = g_key_file_get_groups(aliases, &count);
        if (count > 1) qsort(names, count, sizeof(*names), compare_names);
        puts("| alias | desc | command |");
        for (index = 0; index < count; index++) {
            if (!valid_name(names[index])) {
                fprintf(stderr, "alias: nombre inválido o reservado en la configuración: %s\n", names[index]);
                g_strfreev(names);
                goto done;
            }
            if (!read_alias(aliases, names[index], &value, &description)) {
                g_strfreev(names);
                goto done;
            }
            {
                char *display_description = table_escape(description[0] != '\0' ? description : "sin descripción");
                char *display_value = table_escape(value);
                printf("| %s | %s | %s |\n", names[index], display_description, display_value);
                g_free(display_description);
                g_free(display_value);
            }
            g_clear_pointer(&value, g_free);
            g_clear_pointer(&description, g_free);
        }
        g_strfreev(names);
        success = 1;
        goto done;
    }
    if (!create && !g_key_file_has_group(aliases, argv[2])) {
        fprintf(stderr, "alias: no existe '%s'\n", argv[2]);
        goto done;
    }
    if (inspect) {
        if (!read_alias(aliases, argv[2], &value, &description)) goto done;
        printf("Alias: %s\nDescripción: %s\nComando: %s\n", argv[2],
               description[0] != '\0' ? description : "sin descripción", value);
        success = 1;
        goto done;
    }
    if (edit_editor) {
        char *edited, *current_value = NULL, *current_description = NULL;
        if (!read_alias(aliases, argv[2], &value, &description)) goto done;
        g_clear_pointer(&aliases, g_key_file_unref);
        close(lock);
        lock = -1;
        edited = edit_alias_command(value);
        if (edited == NULL) goto done;
        lock = open(lock_path, O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (lock < 0 || flock(lock, LOCK_EX) != 0 || (aliases = load_aliases(path)) == NULL ||
            !g_key_file_has_group(aliases, argv[2]) ||
            !read_alias(aliases, argv[2], &current_value, &current_description) ||
            strcmp(current_value, value) != 0) {
            fprintf(stderr, "alias: el alias cambió o no pudo bloquearse; edición no guardada\n");
        } else {
            g_key_file_set_string(aliases, argv[2], "command", edited);
            if (save_aliases(aliases, directory, path)) {
                printf("Alias guardado: %s\n", argv[2]);
                success = 1;
            }
        }
        g_free(current_value);
        g_free(current_description);
        g_free(edited);
        goto done;
    }
    if (create) {
        g_key_file_set_string(aliases, argv[2], "command", argv[3]);
        g_key_file_set_string(aliases, argv[2], "description", argc == 5 ? argv[4] : "");
    } else if (remove) {
        g_key_file_remove_group(aliases, argv[2], NULL);
    } else {
        if (!read_alias(aliases, argv[2], &value, &description)) goto done;
        g_key_file_set_string(aliases, argv[2], edit_value ? "command" : "description", argv[3]);
    }
    if (save_aliases(aliases, directory, path)) {
        printf("Alias %s: %s\n", remove ? "eliminado" : "guardado", argv[2]);
        success = 1;
    }
done:
    g_free(value);
    g_free(description);
    if (aliases != NULL) g_key_file_unref(aliases);
    if (lock >= 0) close(lock);
    g_free(lock_path);
    g_free(path);
    g_free(directory);
    return success ? 0 : 1;
}

char **shell_alias_names(void)
{
    GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
    char *directory = alias_directory();
    char *path;
    GKeyFile *aliases;
    char **groups;
    size_t index;

    if (directory == NULL) goto done;
    path = g_build_filename(directory, "aliases.conf", NULL);
    aliases = load_aliases(path);
    g_free(path);
    g_free(directory);
    if (aliases == NULL) goto done;
    groups = g_key_file_get_groups(aliases, NULL);
    for (index = 0; groups[index] != NULL; index++) {
        char *value = g_key_file_get_string(aliases, groups[index], "command", NULL);
        char *description = g_key_file_get_string(aliases, groups[index], "description", NULL);

        if (valid_name(groups[index]) && value != NULL && description != NULL &&
            valid_text(value, 0) && valid_text(description, 1))
            g_ptr_array_add(names, g_strdup(groups[index]));
        g_free(value);
        g_free(description);
    }
    g_strfreev(groups);
    g_key_file_unref(aliases);
done:
    g_ptr_array_add(names, NULL);
    return (char **)g_ptr_array_free(names, FALSE);
}

int shell_alias_expand(const char *command, char **expanded)
{
    const char *start = command + strspn(command, " \t\r\n");
    char *first = g_strndup(start, strcspn(start, " \t\r\n;|&<>()"));
    char *directory;
    char *path;
    GKeyFile *aliases;
    GHashTable *visited;
    int success = 1;
    int depth;

    *expanded = g_strdup(command);
    if (!valid_name(first)) {
        g_free(first);
        return 1;
    }
    g_free(first);
    directory = alias_directory();
    if (directory == NULL) return 1;
    path = g_build_filename(directory, "aliases.conf", NULL);
    aliases = load_aliases(path);
    g_free(path);
    g_free(directory);
    if (aliases == NULL) return 0;
    visited = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    for (depth = 0; depth < 64; depth++) {
        const char *start = *expanded + strspn(*expanded, " \t\r\n");
        size_t length = strcspn(start, " \t\r\n;|&<>()");
        char *name = g_strndup(start, length);
        char *value = NULL, *description = NULL, *replacement;

        if (!valid_name(name) || !g_key_file_has_group(aliases, name)) {
            g_free(name);
            break;
        }
        if (g_hash_table_contains(visited, name)) {
            fprintf(stderr, "alias: expansión recursiva de '%s'\n", name);
            g_free(name);
            success = 0;
            break;
        }
        g_hash_table_add(visited, name);
        if (!read_alias(aliases, name, &value, &description)) {
            success = 0;
            break;
        }
        replacement = g_strconcat(value, start + length, NULL);
        g_free(value);
        g_free(description);
        g_free(*expanded);
        *expanded = replacement;
    }
    if (depth == 64) {
        fprintf(stderr, "alias: demasiadas expansiones consecutivas\n");
        success = 0;
    }
    g_hash_table_unref(visited);
    g_key_file_unref(aliases);
    return success;
}