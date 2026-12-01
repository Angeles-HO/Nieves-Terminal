#ifndef NIEVES_STRUCTURED_JSON_H
#define NIEVES_STRUCTURED_JSON_H

#include <json-glib/json-glib.h>
#include <stdio.h>
#include <string.h>

static inline gboolean structured_json_requested(int argc, char **argv)
{
    for (int index = 1; index < argc; index++)
        if (strcmp(argv[index], "--json") == 0) return TRUE;
    return FALSE;
}

static inline int structured_json_error(const char *message, int code)
{
    JsonBuilder *builder = json_builder_new();
    JsonGenerator *generator = json_generator_new();
    JsonNode *root;
    char *text, *valid = g_utf8_make_valid(message, -1);
    json_builder_begin_object(builder);
    json_builder_set_member_name(builder, "version"); json_builder_add_int_value(builder, 1);
    json_builder_set_member_name(builder, "error"); json_builder_add_string_value(builder, valid);
    json_builder_set_member_name(builder, "code"); json_builder_add_int_value(builder, code);
    json_builder_end_object(builder);
    root = json_builder_get_root(builder);
    json_generator_set_root(generator, root);
    text = json_generator_to_data(generator, NULL);
    puts(text);
    g_free(valid); g_free(text); json_node_free(root); g_object_unref(generator); g_object_unref(builder);
    return code;
}

#endif