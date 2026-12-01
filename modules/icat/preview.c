#include "cmd.h"

#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>

int preview_run(int argc, char **argv, const Theme *theme)
{
    const char *input;
    char header[5];
    FILE *file;
    gboolean pdf;
    char *directory;
    char *source;
    char *output;
    char *image;
    char *stderr_text = NULL;
    char *command[13];
    char *image_arguments[3];
    GError *error = NULL;
    int status;
    int result = 1;

    if (argc == 2) input = argv[1];
    else if (argc == 3 && strcmp(argv[1], "--") == 0) input = argv[2];
    else {
        fprintf(stderr, "Uso: preview [--] <imagen-o-pdf>\n");
        return 2;
    }
    file = fopen(input, "rb");
    if (file == NULL) {
        perror("preview");
        return 1;
    }
    pdf = fread(header, 1, sizeof(header), file) == sizeof(header) && memcmp(header, "%PDF-", sizeof(header)) == 0;
    fclose(file);
    if (!pdf) {
        char *arguments[] = {"icat", "--", (char *)input, NULL};
        return icat_run(3, arguments, theme);
    }
    directory = g_dir_make_tmp("nieves-preview-XXXXXX", &error);
    if (directory == NULL) {
        fprintf(stderr, "preview: %s\n", error->message);
        g_clear_error(&error);
        return 1;
    }
    source = g_canonicalize_filename(input, NULL);
    output = g_build_filename(directory, "page", NULL);
    image = g_strconcat(output, ".png", NULL);
    command[0] = "pdftoppm";
    command[1] = "-f";
    command[2] = "1";
    command[3] = "-l";
    command[4] = "1";
    command[5] = "-singlefile";
    command[6] = "-scale-to";
    command[7] = "1600";
    command[8] = "-png";
    command[9] = source;
    command[10] = output;
    command[11] = NULL;
    if (!g_spawn_sync(NULL, command, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &stderr_text, &status, &error) ||
        !g_spawn_check_wait_status(status, &error)) {
        fprintf(stderr, "preview: no se pudo convertir el PDF: %s%s%s\n",
                error != NULL ? error->message : "error desconocido",
                stderr_text != NULL && stderr_text[0] != '\0' ? ": " : "",
                stderr_text != NULL ? stderr_text : "");
        g_clear_error(&error);
    } else {
        image_arguments[0] = "icat";
        image_arguments[1] = image;
        image_arguments[2] = NULL;
        result = icat_run(2, image_arguments, theme);
    }
    g_remove(image);
    g_rmdir(directory);
    g_free(stderr_text);
    g_free(image);
    g_free(output);
    g_free(source);
    g_free(directory);
    return result;
}