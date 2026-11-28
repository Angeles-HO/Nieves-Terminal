#include "cmd.h"

#include <errno.h>
#include <glib.h>
#include <stdio.h>
#include <string.h>

int ts_run(int argc, char **argv, const Theme *theme)
{
    gint64 milliseconds, seconds, remainder;
    double difference, magnitude;
    const char *unit;
    char *end, *formatted;
    GDateTime *date, *with_milliseconds;
    (void)theme;

    if (argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
        puts("Uso: ts [MILISEGUNDOS]");
        return 0;
    }
    if (argc > 2) {
        fputs("Uso: ts [MILISEGUNDOS]\n", stderr);
        return 2;
    }
    if (argc == 1) {
        milliseconds = g_get_real_time() / 1000;
    } else {
        errno = 0;
        milliseconds = g_ascii_strtoll(argv[1], &end, 10);
        if (errno == ERANGE || end == argv[1] || *end != '\0' ||
            g_ascii_isspace((guchar)argv[1][0])) {
            fputs("ts: timestamp inválido\n", stderr);
            return 2;
        }
    }
    seconds = milliseconds / 1000;
    remainder = milliseconds % 1000;
    if (remainder < 0) { seconds--; remainder += 1000; }
    date = g_date_time_new_from_unix_local(seconds);
    if (date == NULL) {
        fputs("ts: fecha fuera de rango\n", stderr);
        return 2;
    }
    with_milliseconds = g_date_time_add(date, remainder * G_TIME_SPAN_MILLISECOND);
    g_date_time_unref(date);
    if (with_milliseconds == NULL) {
        fputs("ts: fecha fuera de rango\n", stderr);
        return 2;
    }
    formatted = g_date_time_format(with_milliseconds, "%Y-%m-%d %H:%M:%S.%f %z");
    g_date_time_unref(with_milliseconds);
    if (formatted == NULL) return 1;
    difference = (double)g_get_real_time() / 1000000.0 - (double)milliseconds / 1000.0;
    magnitude = difference < 0 ? -difference : difference;
    unit = "segundos";
    if (magnitude >= 86400) { magnitude /= 86400; unit = "días"; }
    else if (magnitude >= 3600) { magnitude /= 3600; unit = "horas"; }
    else if (magnitude >= 60) { magnitude /= 60; unit = "minutos"; }
    printf("%" G_GINT64_FORMAT "  %s (%s %.0f %s)\n", milliseconds, formatted, difference < 0 ? "dentro de" : "hace", magnitude, unit);
    g_free(formatted);
    return 0;
}