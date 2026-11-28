#include "cmd.h"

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
    const char *socket_path = g_getenv("NIEVES_IMAGE_SOCKET");
    struct sockaddr_un destination = {0}, local = {0};
    struct pollfd input;
    char *expanded = NULL, *absolute = NULL, *request = NULL;
    int descriptor = -1, acknowledged = 0, result = 1;
    gboolean clear, query = argc == 1;
    (void)theme;
    if (argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
        puts("Uso: wallpaper [RUTA | OPCIÓN]\n"
             "  -rm, -c, --clear       Quitar el fondo\n"
             "  -m MODO                Ajuste: fill, fit, center o tile\n"
             "  -fill|-fit|-center|-tile  Atajos de ajuste\n"
             "  -d 0..100              Oscurecimiento\n"
             "  -o 0..100              Opacidad de la imagen\n"
             "  -a focus|always|never   Animación\n"
             "  -b true|false          Pausar animación con batería\n"
             "Sin argumentos muestra la configuración actual.");
        return 0;
    }
    if ((!query && argc != 2 && argc != 3) || (!query && argv[1][0] == '\0')) {
        fputs("Uso: wallpaper [RUTA | -rm | -m fill|fit|center|tile | -fill|-fit|-center|-tile | -d 0..100 | -o 0..100 | -a focus|always|never | -b true|false]\n", stderr);
        return 2;
    }
    clear = !query && (strcmp(argv[1], "--clear") == 0 || strcmp(argv[1], "-c") == 0 || strcmp(argv[1], "-rm") == 0);
    if (query) request = g_strdup("WALLPAPER_STATUS");
    else if (argc == 3 && (strcmp(argv[1], "-m") == 0 || strcmp(argv[1], "-d") == 0 || strcmp(argv[1], "-o") == 0 ||
                           strcmp(argv[1], "-a") == 0 || strcmp(argv[1], "-b") == 0))
        request = g_strdup_printf("WALLPAPER_OPTION %s %s", strcmp(argv[1], "-m") == 0 ? "mode" :
            strcmp(argv[1], "-d") == 0 ? "dim" : strcmp(argv[1], "-o") == 0 ? "opacity" :
            strcmp(argv[1], "-a") == 0 ? "animate" : "battery", argv[2]);
    else if (argc == 2 && (strcmp(argv[1], "-fill") == 0 || strcmp(argv[1], "-fit") == 0 ||
                           strcmp(argv[1], "-center") == 0 || strcmp(argv[1], "-tile") == 0))
        request = g_strdup_printf("WALLPAPER_OPTION mode %s", argv[1] + 1);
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
    if (socket_path == NULL || *socket_path == '\0' || strlen(socket_path) >= sizeof(destination.sun_path) || strlen(request) >= 4096)
        goto failed;
    descriptor = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (descriptor < 0) goto failed;
    local.sun_family = AF_UNIX;
    if (bind(descriptor, (struct sockaddr *)&local, offsetof(struct sockaddr_un, sun_path)) != 0) goto failed;
    destination.sun_family = AF_UNIX;
    g_strlcpy(destination.sun_path, socket_path, sizeof(destination.sun_path));
    if (connect(descriptor, (struct sockaddr *)&destination, sizeof(destination)) != 0 ||
        send(descriptor, request, strlen(request), MSG_DONTWAIT) != (ssize_t)strlen(request)) goto failed;
    input.fd = descriptor;
    input.events = POLLIN;
    input.revents = 0;
    if (poll(&input, 1, 5000) <= 0) goto failed;
    if (query) {
        char status[THEME_WALLPAPER_PATH_LENGTH + 256];
        ssize_t length = recv(descriptor, status, sizeof(status) - 1, 0);
        if (length <= 0) goto failed;
        status[length] = '\0';
        fputs(status, stdout);
        result = 0;
        goto done;
    }
    if (recv(descriptor, &acknowledged, sizeof(acknowledged), 0) != (ssize_t)sizeof(acknowledged)) goto failed;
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