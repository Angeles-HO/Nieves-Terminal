#include "cmd.h"
#include "instance_ipc.h"

#include <glib.h>
#include <poll.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

int wallpaper_run(int argc, char **argv, const Theme *theme)
{
    char *expanded = NULL, *absolute = NULL, *request = NULL;
    int descriptor = -1, acknowledged = 0, result = 1;
    gboolean clear, query = argc == 1;
    (void)theme;
    if (argc > 1) {
        const char *replacement = NULL;
        if (strcmp(argv[1], "-c") == 0 || strcmp(argv[1], "--clear") == 0) replacement = "wallpaper -rm";
        else if (strcmp(argv[1], "-o") == 0) replacement = "wallpaper --opacity N";
        else if (strcmp(argv[1], "-fill") == 0 || strcmp(argv[1], "-fit") == 0 ||
                 strcmp(argv[1], "-center") == 0 || strcmp(argv[1], "-tile") == 0) replacement = "wallpaper -m MODO";
        if (replacement != NULL) {
            fprintf(stderr, "wallpaper: opción retirada '%s'; usa '%s'\n", argv[1], replacement);
            return 2;
        }
    }
    if (argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
        puts("Uso: wallpaper [RUTA | OPCIÓN]\n"
             "  -rm, --remove          Quitar el fondo\n"
             "  -m, --mode MODO         Ajuste: fill, fit, center o tile\n"
             "  -d, --dim 0..100        Oscurecimiento\n"
             "  --opacity 0..100        Opacidad de la imagen\n"
             "  -a, --animate MODO      Animación\n"
             "  -b, --battery-pause true|false  Pausar animación con batería\n"
             "Sin argumentos muestra la configuración actual.");
        return 0;
    }
    if ((!query && argc != 2 && argc != 3) || (!query && argv[1][0] == '\0')) {
        fputs("Uso: wallpaper [RUTA | -rm | -m MODO | -d 0..100 | --opacity 0..100 | -a MODO | -b true|false]\n", stderr);
        return 2;
    }
    clear = !query && (strcmp(argv[1], "--remove") == 0 || strcmp(argv[1], "-rm") == 0);
    if (query) request = g_strdup("WALLPAPER_STATUS");
    else if (argc == 3 && (strcmp(argv[1], "-m") == 0 || strcmp(argv[1], "--mode") == 0 ||
                           strcmp(argv[1], "-d") == 0 || strcmp(argv[1], "--dim") == 0 || strcmp(argv[1], "--opacity") == 0 ||
                           strcmp(argv[1], "-a") == 0 || strcmp(argv[1], "--animate") == 0 ||
                           strcmp(argv[1], "-b") == 0 || strcmp(argv[1], "--battery-pause") == 0))
        request = g_strdup_printf("WALLPAPER_OPTION %s %s", strcmp(argv[1], "-m") == 0 || strcmp(argv[1], "--mode") == 0 ? "mode" :
            strcmp(argv[1], "-d") == 0 || strcmp(argv[1], "--dim") == 0 ? "dim" : strcmp(argv[1], "--opacity") == 0 ? "opacity" :
            strcmp(argv[1], "-a") == 0 || strcmp(argv[1], "--animate") == 0 ? "animate" : "battery", argv[2]);
    else if (argc != 2 || (argv[1][0] == '-' && !clear)) {
        fputs("wallpaper: opción inválida\n", stderr);
        return 2;
    } else if (!clear) {
        if (strcmp(argv[1], "~") == 0) expanded = g_strdup(g_get_home_dir());
        else if (g_str_has_prefix(argv[1], "~/")) expanded = g_build_filename(g_get_home_dir(), argv[1] + 2, NULL);
        else expanded = g_strdup(argv[1]);
        absolute = g_canonicalize_filename(expanded, NULL);
    }
    if (request == NULL) request = g_strconcat("WALLPAPER ", clear ? "" : absolute, NULL);
    if (!nieves_instance_available() || strlen(request) >= 4096)
        goto failed;
    descriptor = nieves_instance_connect();
    if (descriptor < 0 || nieves_instance_send(descriptor, request, strlen(request), MSG_DONTWAIT, -1) != (ssize_t)strlen(request)) goto failed;
    if (query) {
        char status[THEME_WALLPAPER_PATH_LENGTH + 256];
        ssize_t length = nieves_instance_receive(descriptor, status, sizeof(status) - 1, 5000);
        if (length <= 0) goto failed;
        status[length] = '\0';
        fputs(status, stdout);
        result = 0;
        goto done;
    }
    if (nieves_instance_receive(descriptor, &acknowledged, sizeof(acknowledged), 5000) != (ssize_t)sizeof(acknowledged)) goto failed;
    if (acknowledged == 3) {
        fputs("wallpaper: los fondos de vídeo todavía no están disponibles\n", stderr);
        goto done;
    }
    if (acknowledged != 1 && acknowledged != 2 && g_str_has_prefix(request, "WALLPAPER_OPTION ")) {
        fputs("wallpaper: valor inválido o no se pudo guardar la opción\n", stderr);
        goto done;
    }
    if (acknowledged != 1 && acknowledged != 2)
        goto failed;
    if (acknowledged == 2)
        fputs("wallpaper: cambio temporal: usa profile -c NOMBRE para guardarlo o selecciona un perfil existente\n", stderr);
    result = 0;
    goto done;
failed:
    fputs("wallpaper: no se pudo aplicar el fondo; comprueba la imagen y la ventana de Nieves\n", stderr);
done:
    if (descriptor >= 0) close(descriptor);
    g_free(request);
    g_free(absolute);
    g_free(expanded);
    return result;
}