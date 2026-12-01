#include "metrics.h"

#include <json-glib/json-glib.h>
#include <stdio.h>

static void number(JsonBuilder *builder, const char *name, gboolean available, double value)
{
    json_builder_set_member_name(builder, name);
    if (available) json_builder_add_double_value(builder, value);
    else json_builder_add_null_value(builder);
}

static void integer(JsonBuilder *builder, const char *name, gboolean available, guint64 value)
{
    json_builder_set_member_name(builder, name);
    if (available && value <= G_MAXINT64) json_builder_add_int_value(builder, (gint64)value);
    else json_builder_add_null_value(builder);
}

void mon_json_print(gboolean has_cpu, double cpu, const Memory *memory, GPtrArray *gpus)
{
    JsonBuilder *builder = json_builder_new();
    JsonGenerator *generator = json_generator_new();
    JsonNode *root;
    char *text;
    json_builder_begin_object(builder);
    json_builder_set_member_name(builder, "version"); json_builder_add_int_value(builder, 1);
    number(builder, "cpu_percent", has_cpu, cpu);
    json_builder_set_member_name(builder, "memory"); json_builder_begin_object(builder);
    integer(builder, "total_bytes", memory->has_total, memory->total);
    integer(builder, "available_bytes", memory->has_available, memory->available);
    integer(builder, "swap_total_bytes", memory->has_swap_total, memory->swap_total);
    integer(builder, "swap_free_bytes", memory->has_swap_free, memory->swap_free);
    integer(builder, "cached_bytes", memory->has_cached, memory->cached);
    integer(builder, "buffers_bytes", memory->has_buffers, memory->buffers);
    json_builder_end_object(builder);
    json_builder_set_member_name(builder, "gpus");
    if (gpus == NULL) json_builder_add_null_value(builder);
    else {
        json_builder_begin_array(builder);
        for (guint index = 0; index < gpus->len; index++) {
            MonGpu *gpu = g_ptr_array_index(gpus, index);
            json_builder_begin_object(builder);
            json_builder_set_member_name(builder, "name"); json_builder_add_string_value(builder, gpu->name);
            json_builder_set_member_name(builder, "driver");
            if (gpu->driver != NULL) json_builder_add_string_value(builder, gpu->driver);
            else json_builder_add_null_value(builder);
            integer(builder, "busy_percent", gpu->has_busy, gpu->busy);
            integer(builder, "vram_used_bytes", gpu->has_vram, gpu->used);
            integer(builder, "vram_total_bytes", gpu->has_vram, gpu->total);
                 number(builder, "frequency_mhz", gpu->has_current || gpu->clock > 0,
                     gpu->has_current ? (double)gpu->current : gpu->clock);
            integer(builder, "max_frequency_mhz", gpu->has_maximum, gpu->maximum);
            number(builder, "temperature_celsius", gpu->has_temperature, gpu->temperature / 1000.0);
            number(builder, "power_watts", gpu->has_power, gpu->power / 1000000.0);
            json_builder_end_object(builder);
        }
        json_builder_end_array(builder);
    }
    json_builder_end_object(builder);
    root = json_builder_get_root(builder);
    json_generator_set_root(generator, root);
    text = json_generator_to_data(generator, NULL);
    puts(text);
    g_free(text); json_node_free(root); g_object_unref(generator); g_object_unref(builder);
}