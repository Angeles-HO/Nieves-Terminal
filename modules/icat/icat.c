#define _POSIX_C_SOURCE 200809L

#include "cmd.h"
#include "sixel.h"

#include <gdk-pixbuf/gdk-pixbuf.h>

#include <errno.h>
#include <math.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <sys/un.h>
#include <unistd.h>

typedef struct {
    char *data;
    size_t length;
    size_t capacity;
} IcatBuffer;

static int buffer_append(IcatBuffer *buffer, const char *data, size_t length)
{
    size_t required;

    if (length > SIZE_MAX - buffer->length - 1) {
        errno = EOVERFLOW;
        return 0;
    }
    required = buffer->length + length + 1;
    if (required > buffer->capacity) {
        size_t capacity = buffer->capacity == 0 ? 4096 : buffer->capacity;
        char *resized;

        while (capacity < required) {
            if (capacity > SIZE_MAX / 2) {
                capacity = required;
                break;
            }
            capacity *= 2;
        }
        resized = realloc(buffer->data, capacity);
        if (resized == NULL) {
            return 0;
        }
        buffer->data = resized;
        buffer->capacity = capacity;
    }
    memcpy(buffer->data + buffer->length, data, length);
    buffer->length += length;
    buffer->data[buffer->length] = '\0';
    return 1;
}

static void background_rgb(const Theme *theme, unsigned char color[3])
{
    unsigned int red;
    unsigned int green;
    unsigned int blue;

    if (strlen(theme->terminal_background) == 7 && theme->terminal_background[0] == '#' &&
        sscanf(theme->terminal_background + 1, "%2x%2x%2x", &red, &green, &blue) == 3) {
        color[0] = (unsigned char)red;
        color[1] = (unsigned char)green;
        color[2] = (unsigned char)blue;
        return;
    }
    color[0] = 16;
    color[1] = 16;
    color[2] = 16;
}

static void sample_pixel(const GdkPixbuf *pixbuf, int x, int y,
                         const unsigned char background[3], unsigned char color[3])
{
    int channels = gdk_pixbuf_get_n_channels((GdkPixbuf *)pixbuf);
    int rowstride = gdk_pixbuf_get_rowstride((GdkPixbuf *)pixbuf);
    const guchar *pixel = gdk_pixbuf_read_pixels((GdkPixbuf *)pixbuf) + y * rowstride + x * channels;
    unsigned int alpha = gdk_pixbuf_get_has_alpha((GdkPixbuf *)pixbuf) ? pixel[3] : 255;
    size_t channel;

    for (channel = 0; channel < 3; channel++) {
        color[channel] = (unsigned char)((pixel[channel] * alpha + background[channel] * (255 - alpha) + 127) / 255);
    }
}

static int append_cell(IcatBuffer *buffer, const unsigned char top[3],
                       const unsigned char bottom[3])
{
    char cell[96];
    int length = snprintf(cell, sizeof(cell),
                          "\033[38;2;%u;%u;%um\033[48;2;%u;%u;%um▀",
                          top[0], top[1], top[2], bottom[0], bottom[1], bottom[2]);

    return length > 0 && (size_t)length < sizeof(cell) &&
           buffer_append(buffer, cell, (size_t)length);
}

static int write_all(const char *data, size_t length)
{
    while (length > 0) {
        ssize_t written = write(STDOUT_FILENO, data, length);

        if (written < 0) {
            if (errno == EINTR) {
                continue;
            }
            return 0;
        }
        data += written;
        length -= (size_t)written;
    }
    return 1;
}

static unsigned long long image_sequence;

static int send_image_to_gui(const char *socket_path, const char *image_path, int width, int height)
{
    struct sockaddr_un address = {0};
    struct sockaddr_un local_address = {0};
    struct pollfd input;
    char *directory;
    size_t socket_path_length = strlen(socket_path);
    char clear_request[80];
    g_autofree char *sized_request = NULL;
    unsigned long long sequence = ++image_sequence;
    const char *request;
    if (image_path == NULL) {
        snprintf(clear_request, sizeof(clear_request), "CLEAR_%ld_%llu", (long)getpid(), sequence);
        request = clear_request;
    } else {
        if (width > 0 && height > 0) {
            sized_request = g_strdup_printf("IMAGE_SIZE_%d_%d_%s", width, height, image_path);
            request = sized_request;
        } else request = image_path;
    }
    size_t image_path_length = strlen(request) + 1;
    int socket_fd;
    int rows = 0;
    ssize_t sent;

    if (socket_path_length >= sizeof(address.sun_path)) {
        errno = ENAMETOOLONG;
        return 0;
    }
    socket_fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (socket_fd < 0) {
        return 0;
    }
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path, socket_path, socket_path_length + 1);
    if (image_path == NULL) {
        sent = sendto(socket_fd, request, image_path_length, MSG_DONTWAIT,
                      (struct sockaddr *)&address, sizeof(address));
        close(socket_fd);
        return sent >= 0 && (size_t)sent == image_path_length;
    }
    directory = g_dir_make_tmp("nieves-icat-XXXXXX", NULL);
    if (directory == NULL ||
        snprintf(local_address.sun_path, sizeof(local_address.sun_path), "%s/socket",
                 directory) >= (int)sizeof(local_address.sun_path)) {
        g_free(directory);
        close(socket_fd);
        errno = ENAMETOOLONG;
        return 0;
    }
    local_address.sun_family = AF_UNIX;
    if (bind(socket_fd, (struct sockaddr *)&local_address, sizeof(local_address)) != 0) {
        rmdir(directory);
        g_free(directory);
        close(socket_fd);
        return 0;
    }
    sent = sendto(socket_fd, request, image_path_length, 0,
                  (struct sockaddr *)&address, sizeof(address));
    if (sent >= 0 && (size_t)sent == image_path_length) {
        printf("\033]2;NIEVES_ICAT_%ld_%llu\007", (long)getpid(), sequence);
        fflush(stdout);
        input.fd = socket_fd;
        input.events = POLLIN;
        if (poll(&input, 1, 5000) > 0 &&
            recv(socket_fd, &rows, sizeof(rows), 0) == (ssize_t)sizeof(rows) && rows > 0) {
            int row;

            for (row = 0; row < rows; row++) {
                printf("\n");
            }
            fflush(stdout);
        } else {
            rows = 0;
            errno = EIO;
        }
    }
    unlink(local_address.sun_path);
    rmdir(directory);
    g_free(directory);
    close(socket_fd);
    return rows > 0;
}

int icat_clear_images(const char *socket_path)
{
    return send_image_to_gui(socket_path, NULL, 0, 0);
}

int icat_run(int argc, char **argv, const Theme *theme)
{
    GError *error = NULL;
    GdkPixbuf *source;
    GdkPixbuf *scaled;
    struct winsize terminal_size = {0};
    IcatBuffer output = {0};
    unsigned char background[3];
    int source_width;
    int source_height;
    int output_width;
    int output_height;
    int output_rows;
    int maximum_rows;
    int maximum_width;
    int maximum_height;
    int sixel_mode;
    int requested_width = 0, requested_height = 0;
    const char *image_path = NULL;
    gboolean end_options = FALSE;
    const char *image_socket_path;
    double scale;
    int row;

    for (int index = 1; index < argc; index++) {
        if (!end_options && strcmp(argv[index], "--") == 0) {
            end_options = TRUE;
        } else if (!end_options && (strcmp(argv[index], "-w") == 0 || strcmp(argv[index], "--width") == 0 ||
                                    strcmp(argv[index], "-h") == 0 || strcmp(argv[index], "--height") == 0)) {
            gboolean width_option = strcmp(argv[index], "-w") == 0 || strcmp(argv[index], "--width") == 0;
            char *end = NULL;
            guint64 value;
            if (++index >= argc || !g_ascii_isdigit(argv[index][0])) goto invalid_arguments;
            errno = 0;
            value = g_ascii_strtoull(argv[index], &end, 10);
            if (errno != 0 || *end != '\0' || value == 0 || value > G_MAXINT ||
                (width_option ? requested_width : requested_height) != 0) goto invalid_arguments;
            if (width_option) requested_width = (int)value;
            else requested_height = (int)value;
        } else if (image_path == NULL && (end_options || argv[index][0] != '-')) {
            image_path = argv[index];
        } else goto invalid_arguments;
    }
    if (image_path == NULL) goto invalid_arguments;
    if (!isatty(STDOUT_FILENO)) {
        fprintf(stderr, "icat: la salida debe ser una terminal interactiva\n");
        return 1;
    }
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &terminal_size) != 0 ||
        terminal_size.ws_col == 0 || terminal_size.ws_row == 0) {
        perror("icat: no se pudo consultar el tamaño de la terminal");
        return 1;
    }

    source = gdk_pixbuf_new_from_file(image_path, &error);
    if (source == NULL) {
        fprintf(stderr, "icat: no se pudo abrir '%s': %s\n", image_path, error->message);
        g_clear_error(&error);
        return 1;
    }

    source_width = gdk_pixbuf_get_width(source);
    source_height = gdk_pixbuf_get_height(source);
    if ((requested_width == 0) != (requested_height == 0)) {
        double width = requested_width != 0 ? requested_width :
                       (double)source_width * requested_height / source_height;
        double height = requested_height != 0 ? requested_height :
                        (double)source_height * requested_width / source_width;
        double limit = fmin(1.0, (double)G_MAXINT / fmax(width, height));
        requested_width = (int)fmax(1.0, floor(width * limit));
        requested_height = (int)fmax(1.0, floor(height * limit));
    }
    image_socket_path = g_getenv("NIEVES_IMAGE_SOCKET");
    if (image_socket_path != NULL && image_socket_path[0] != '\0') {
        char *absolute_path = g_canonicalize_filename(image_path, NULL);
        int sent = absolute_path != NULL &&
               send_image_to_gui(image_socket_path, absolute_path, requested_width, requested_height);

        if (!sent) {
            perror("icat: no se pudo enviar la imagen a Nieves");
        }
        g_free(absolute_path);
        g_object_unref(source);
        return sent ? 0 : 1;
    }

    if (requested_width != 0) {
        source_width = requested_width;
        source_height = requested_height;
    }
    maximum_rows = terminal_size.ws_row > 2 ? terminal_size.ws_row - 2 : 1;
    sixel_mode = g_strcmp0(g_getenv("NIEVES_VTE_SIXEL"), "1") == 0;
    maximum_width = terminal_size.ws_col;
    maximum_height = maximum_rows * 2;
    if (sixel_mode) {
        int cell_height = terminal_size.ws_ypixel > 0
            ? (terminal_size.ws_ypixel + terminal_size.ws_row - 1) / terminal_size.ws_row
            : 16;

        maximum_width = terminal_size.ws_xpixel > 0
            ? terminal_size.ws_xpixel : terminal_size.ws_col * 8;
        maximum_height = terminal_size.ws_ypixel > 0
            ? terminal_size.ws_ypixel - 2 * cell_height : maximum_rows * 16;
        if (maximum_height < 1) {
            maximum_height = 1;
        }
    }
    scale = fmin(1.0, fmin((double)maximum_width / source_width,
                          (double)maximum_height / source_height));
    output_width = (int)fmax(1.0, floor(source_width * scale));
    output_height = (int)fmax(1.0, floor(source_height * scale));
    output_rows = (output_height + 1) / 2;

    scaled = gdk_pixbuf_scale_simple(source, output_width, output_height, GDK_INTERP_HYPER);
    g_object_unref(source);
    if (scaled == NULL) {
        fprintf(stderr, "icat: no se pudo ajustar la imagen a la terminal\n");
        return 1;
    }
    background_rgb(theme, background);

    if (sixel_mode) {
        if (!icat_render_sixel(scaled, background)) {
            g_object_unref(scaled);
            return 1;
        }
    } else {
        for (row = 0; row < output_rows; row++) {
            int x;
            int top_y = row * 2;
            int bottom_y = top_y + 1 < output_height ? top_y + 1 : top_y;

            for (x = 0; x < output_width; x++) {
                unsigned char top[3];
                unsigned char bottom[3];

                sample_pixel(scaled, x, top_y, background, top);
                sample_pixel(scaled, x, bottom_y, background, bottom);
                if (!append_cell(&output, top, bottom)) {
                    perror("icat: no se pudo preparar la imagen");
                    free(output.data);
                    g_object_unref(scaled);
                    return 1;
                }
            }
            if (!buffer_append(&output, "\033[0m\n", 5)) {
                perror("icat: no se pudo preparar la imagen");
                free(output.data);
                g_object_unref(scaled);
                return 1;
            }
        }
    }

    g_object_unref(scaled);
    if (!write_all(output.data, output.length)) {
        perror("icat: no se pudo escribir la imagen");
        free(output.data);
        return 1;
    }
    free(output.data);
    return 0;
invalid_arguments:
    fprintf(stderr, "Uso: icat [-w ANCHO|--width ANCHO] [-h ALTO|--height ALTO] [--] <ruta-de-imagen>\n");
    return 2;
}