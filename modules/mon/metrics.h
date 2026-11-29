#ifndef NIEVES_MON_METRICS_H
#define NIEVES_MON_METRICS_H

#include <glib.h>

typedef struct {
    guint64 total, available, swap_total, swap_free, cached, buffers;
    gboolean has_total, has_available, has_swap_total, has_swap_free, has_cached, has_buffers;
} Memory;

typedef struct {
    char *name, *driver;
    guint64 busy, used, total, current, maximum, temperature, power;
    gboolean has_busy, has_vram, has_current, has_maximum, has_temperature, has_power;
    double clock;
} MonGpu;

void mon_json_print(gboolean has_cpu, double cpu, const Memory *memory, GPtrArray *gpus);

#endif