#include "cmd.h"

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
    size_t index;

    puts("Comandos internos:");
    for (index = 0; index < sizeof(commands) / sizeof(commands[0]); index++) {
        printf("  %-12s %s\n", commands[index].name, commands[index].description);
    }
    puts("  help         Mostrar esta ayuda");
    puts("  profile      Listar o seleccionar perfiles visuales");
    puts("  reload       Reiniciar Nieves en el directorio actual (también nt --reload)");
    puts("  z            Buscar directorios visitados o listar por frecuencia");
    puts("  exit         Cerrar Nieves Terminal");
    puts("Los demás comandos se ejecutan mediante /bin/sh o ~/.bashrc_nt.");
}

int registry_run(int argc, char **argv, const Theme *theme)
{
    size_t index;

    if (argc == 0) {
        return 1;
    }
    if (strcmp(argv[0], "help") == 0) {
        registry_print_help();
        return 0;
    }

    for (index = 0; index < sizeof(commands) / sizeof(commands[0]); index++) {
        if (strcmp(argv[0], commands[index].name) == 0) {
            return commands[index].handler(argc, argv, theme);
        }
    }
    return 127;
}
