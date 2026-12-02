#define _POSIX_C_SOURCE 200809L
#include "cmd.h"
#include "structured_json.h"

#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PINFO_MAX_DEPTH 64
#define PINFO_MAX_MANIFEST (2 * 1024 * 1024)

typedef struct {
    char *id;
    char *name;
    char **patterns;
    char **json_paths;
    char **json_version_paths;
    char *json_object;
    char **maven_coordinates;
    char *maven_version_property;
    GHashTable *extractors;
    GHashTable *java_compat;
    char *origin;
    gboolean user_rule;
} PinfoRule;

typedef struct {
    char *key;
    char *value;
    char *path;
    char *selector;
    char *specification;
    char *compatibility;
    guint line;
} ExtractedValue;

typedef struct {
    char *id;
    char *name;
    char *path;
    char *declared_version;
    guint line;
    GPtrArray *values;
    GPtrArray *copies;
} PinfoDetection;

static void extracted_value_free(gpointer data)
{
    ExtractedValue *value = data;
    g_free(value->key); g_free(value->value); g_free(value->path); g_free(value->selector);
    g_free(value->specification); g_free(value->compatibility); g_free(value);
}

static void rule_free(gpointer data)
{
    PinfoRule *rule = data;
    g_free(rule->id);
    g_free(rule->name);
    g_strfreev(rule->patterns);
    g_strfreev(rule->json_paths);
    g_strfreev(rule->json_version_paths);
    g_free(rule->json_object);
    g_strfreev(rule->maven_coordinates);
    g_free(rule->maven_version_property);
    if (rule->extractors != NULL) g_hash_table_unref(rule->extractors);
    if (rule->java_compat != NULL) g_hash_table_unref(rule->java_compat);
    g_free(rule->origin);
    g_free(rule);
}

static void detection_free(gpointer data)
{
    PinfoDetection *detection = data;
    g_free(detection->id);
    g_free(detection->name);
    g_free(detection->path);
    g_free(detection->declared_version);
    if (detection->values != NULL) g_ptr_array_unref(detection->values);
    if (detection->copies != NULL) g_ptr_array_unref(detection->copies);
    g_free(detection);
}

static gint compare_strings(gconstpointer first, gconstpointer second)
{
    return g_strcmp0(*(char * const *)first, *(char * const *)second);
}

static char **split_extractors(const char *text)
{
    GPtrArray *parts = g_ptr_array_new_with_free_func(g_free);
    const char *start = text;
    for (const char *cursor = text; *cursor != '\0'; cursor++) {
        if (*cursor != '|') continue;
        const char *next = cursor + 1;
        while (g_ascii_isspace(*next)) next++;
        if (!g_str_has_prefix(next, "xml:") && !g_str_has_prefix(next, "json:") &&
            !g_str_has_prefix(next, "properties:") && !g_str_has_prefix(next, "regex:")) continue;
        guint slashes = 0;
        for (const char *previous = cursor; previous > start && previous[-1] == '\\'; previous--) slashes++;
        if (slashes % 2 != 0) continue;
        g_ptr_array_add(parts, g_strndup(start, cursor - start));
        start = cursor + 1;
    }
    g_ptr_array_add(parts, g_strdup(start));
    g_ptr_array_add(parts, NULL);
    return (char **)g_ptr_array_free(parts, FALSE);
}

static gboolean valid_extractor(const char *text)
{
    char **alternatives = split_extractors(text);
    gboolean valid = TRUE;
    for (guint index = 0; alternatives[index] != NULL && valid; index++) {
        char **parts = g_strsplit(g_strstrip(alternatives[index]), ":", 3);
        if (g_strv_length(parts) != 3 || *parts[1] == '\0' || *parts[2] == '\0' ||
            g_path_is_absolute(parts[1])) valid = FALSE;
        else {
            char **components = g_strsplit(parts[1], "/", -1);
            for (guint item = 0; components[item] != NULL; item++)
                if (*components[item] == '\0' || strcmp(components[item], ".") == 0 ||
                    strcmp(components[item], "..") == 0) valid = FALSE;
            g_strfreev(components);
            if (strcmp(parts[0], "xml") == 0) valid = valid && parts[2][0] == '/';
            else if (strcmp(parts[0], "regex") == 0) {
                GRegex *regex = g_regex_new(parts[2], G_REGEX_MULTILINE, 0, NULL);
                valid = valid && regex != NULL && g_regex_get_capture_count(regex) > 0;
                if (regex != NULL) g_regex_unref(regex);
            } else if (strcmp(parts[0], "json") != 0 && strcmp(parts[0], "properties") != 0)
                valid = FALSE;
        }
        g_strfreev(parts);
    }
    g_strfreev(alternatives);
    return valid;
}

static void load_rules(GHashTable *rules, GPtrArray *warnings, const char *directory, gboolean user_rule)
{
    GError *error = NULL;
    GDir *dir = g_dir_open(directory, 0, &error);
    GPtrArray *names;
    const char *entry;
    if (dir == NULL) {
        if (!g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_NOENT))
            g_ptr_array_add(warnings, g_strdup_printf("%s: %s", directory, error->message));
        g_clear_error(&error);
        return;
    }
    names = g_ptr_array_new_with_free_func(g_free);
    while ((entry = g_dir_read_name(dir)) != NULL)
        if (g_str_has_suffix(entry, ".ini")) g_ptr_array_add(names, g_strdup(entry));
    g_dir_close(dir);
    g_ptr_array_sort(names, compare_strings);
    for (guint index = 0; index < names->len; index++) {
        char *path = g_build_filename(directory, g_ptr_array_index(names, index), NULL);
        GKeyFile *file = g_key_file_new();
        PinfoRule *rule = g_new0(PinfoRule, 1);
        rule->origin = g_strdup(path);
        rule->user_rule = user_rule;
        char *detect = NULL, *json_has = NULL, *json_version = NULL, *maven = NULL;
        gboolean valid = g_key_file_load_from_file(file, path, G_KEY_FILE_NONE, &error);
        if (valid) {
            rule->id = g_key_file_get_string(file, "rule", "id", NULL);
            rule->name = g_key_file_get_string(file, "rule", "name", NULL);
            detect = g_key_file_get_string(file, "rule", "detect", NULL);
            json_has = g_key_file_get_string(file, "rule", "json_has", NULL);
            json_version = g_key_file_get_string(file, "rule", "json_version", NULL);
            rule->json_object = g_key_file_get_string(file, "rule", "json_object", NULL);
            maven = g_key_file_get_string(file, "rule", "xml_maven", NULL);
            rule->maven_version_property = g_key_file_get_string(file, "rule", "xml_version_property", NULL);
            valid = rule->id != NULL && *rule->id != '\0' && rule->name != NULL &&
                    *rule->name != '\0' && detect != NULL && *detect != '\0' && error == NULL;
        }
        if (valid) {
            rule->patterns = g_strsplit(detect, ";", -1);
            for (guint part = 0; rule->patterns[part] != NULL; part++) {
                g_strstrip(rule->patterns[part]);
                if (*rule->patterns[part] == '\0' || strchr(rule->patterns[part], '/') != NULL)
                    valid = FALSE;
            }
        }
        if (valid && json_has != NULL) {
            rule->json_paths = g_strsplit(json_has, ";", -1);
            for (guint part = 0; rule->json_paths[part] != NULL; part++) {
                g_strstrip(rule->json_paths[part]);
                if (*rule->json_paths[part] == '\0') valid = FALSE;
            }
        }
        if (valid && json_version != NULL) {
            rule->json_version_paths = g_strsplit(json_version, ";", -1);
            for (guint part = 0; rule->json_version_paths[part] != NULL; part++) {
                g_strstrip(rule->json_version_paths[part]);
                if (*rule->json_version_paths[part] == '\0') valid = FALSE;
            }
        }
        if (valid && maven != NULL) {
            if (json_has != NULL || json_version != NULL || rule->json_object != NULL) valid = FALSE;
            rule->maven_coordinates = g_strsplit(maven, ";", -1);
            for (guint part = 0; rule->maven_coordinates[part] != NULL; part++) {
                char *separator;
                g_strstrip(rule->maven_coordinates[part]);
                separator = strchr(rule->maven_coordinates[part], ':');
                if (separator == NULL || separator == rule->maven_coordinates[part] || separator[1] == '\0' ||
                    strchr(separator + 1, ':') != NULL) valid = FALSE;
            }
        }
        if (valid && rule->maven_version_property != NULL &&
            (maven == NULL || *rule->maven_version_property == '\0')) valid = FALSE;
        if (valid && rule->json_object != NULL && *rule->json_object == '\0') valid = FALSE;
        if (valid && g_key_file_has_group(file, "extract")) {
            gsize count = 0;
            char **keys = g_key_file_get_keys(file, "extract", &count, &error);
            rule->extractors = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
            for (gsize index = 0; keys != NULL && index < count; index++) {
                char *value = g_key_file_get_value(file, "extract", keys[index], NULL);
                const char *type = strrchr(keys[index], '.');
                if (value == NULL || !valid_extractor(value) || type == NULL || type == keys[index] ||
                    (strcmp(type + 1, "declared") != 0 && strcmp(type + 1, "default") != 0 &&
                     strcmp(type + 1, "wrapper") != 0 && strcmp(type + 1, "effective") != 0)) {
                    g_free(value);
                    valid = FALSE;
                    break;
                }
                g_hash_table_replace(rule->extractors, g_strdup(keys[index]), value);
            }
            if (error != NULL) valid = FALSE;
            g_strfreev(keys);
        }
        if (valid && g_key_file_has_group(file, "compat.java")) {
            gsize count = 0;
            char **keys = g_key_file_get_keys(file, "compat.java", &count, &error);
            rule->java_compat = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
            for (gsize index = 0; keys != NULL && index < count; index++) {
                char *value = g_key_file_get_string(file, "compat.java", keys[index], NULL);
                if (value == NULL || strstr(value, "..") == NULL) { g_free(value); valid = FALSE; break; }
                g_hash_table_replace(rule->java_compat, g_strdup(keys[index]), value);
            }
            if (error != NULL) valid = FALSE;
            g_strfreev(keys);
        }
        if (valid) g_hash_table_replace(rules, g_strdup(rule->id), rule);
        else {
            g_ptr_array_add(warnings, g_strdup_printf("%s: %s", path,
                            error != NULL ? error->message : "regla inválida"));
            rule_free(rule);
        }
        g_clear_error(&error);
        g_free(detect);
        g_free(json_has);
        g_free(json_version);
        g_free(maven);
        g_key_file_unref(file);
        g_free(path);
    }
    g_ptr_array_unref(names);
}

static gboolean skip_directory(const char *name)
{
    static const char *excluded[] = {".git", ".hg", ".svn", "node_modules", "build", "dist", "target", "out", ".venv", "__pycache__", NULL};
    for (guint index = 0; excluded[index] != NULL; index++)
        if (strcmp(name, excluded[index]) == 0) return TRUE;
    return FALSE;
}

static char *read_manifest_descriptor(int descriptor, const char *path, GPtrArray *warnings, gsize *size)
{
    struct stat status;
    char *contents;
    gsize length = 0;
    if (descriptor < 0 || fstat(descriptor, &status) != 0 || !S_ISREG(status.st_mode) ||
        status.st_size < 0 || status.st_size > PINFO_MAX_MANIFEST) {
        g_ptr_array_add(warnings, g_strdup_printf("%s: manifiesto inaccesible o demasiado grande", path));
        if (descriptor >= 0) close(descriptor);
        return NULL;
    }
    contents = g_malloc(PINFO_MAX_MANIFEST + 1);
    while (length < PINFO_MAX_MANIFEST + 1) {
        ssize_t count = read(descriptor, contents + length, PINFO_MAX_MANIFEST + 1 - length);
        if (count < 0 && errno == EINTR) continue;
        if (count < 0) break;
        if (count == 0) {
            contents[length] = '\0';
            *size = length;
            close(descriptor);
            return contents;
        }
        length += (gsize)count;
    }
    g_ptr_array_add(warnings, g_strdup_printf("%s: manifiesto ilegible o demasiado grande", path));
    g_free(contents);
    close(descriptor);
    return NULL;
}

static char *read_manifest(const char *path, GPtrArray *warnings, gsize *size)
{
    return read_manifest_descriptor(g_open(path, O_RDONLY | O_NONBLOCK | O_NOFOLLOW, 0), path, warnings, size);
}

static JsonParser *read_json_manifest(const char *path, GPtrArray *warnings)
{
    gsize length;
    char *contents = read_manifest(path, warnings, &length);
    JsonParser *parser;
    GError *error = NULL;
    if (contents == NULL) return NULL;
    parser = json_parser_new();
    if (!json_parser_load_from_data(parser, contents, (gssize)length, &error)) {
        g_ptr_array_add(warnings, g_strdup_printf("%s: %s", path, error->message));
        g_clear_error(&error);
        g_clear_object(&parser);
    }
    g_free(contents);
    return parser;
}

static JsonNode *json_node_at(JsonParser *parser, const char *path)
{
    JsonNode *node = json_parser_get_root(parser);
    char **parts = g_strsplit(path, ".", -1);
    for (guint index = 0; parts[index] != NULL; index++) {
        JsonObject *object;
        if (*parts[index] == '\0' || node == NULL || !JSON_NODE_HOLDS_OBJECT(node)) {
            node = NULL;
            break;
        }
        object = json_node_get_object(node);
        node = json_object_get_member(object, parts[index]);
    }
    g_strfreev(parts);
    return node;
}

static const char *json_string_at(JsonParser *parser, const char *path)
{
    JsonNode *node = json_node_at(parser, path);
    const char *result = NULL;
    if (node != NULL && JSON_NODE_HOLDS_VALUE(node) && json_node_get_value_type(node) == G_TYPE_STRING)
        result = json_node_get_string(node);
    return result != NULL && *result != '\0' ? result : NULL;
}

typedef struct {
    guint depth;
    char *group;
    char *artifact;
    char *version;
    guint version_line;
    GString *text;
} MavenElement;

typedef struct {
    guint depth;
    GPtrArray *elements;
    char **coordinates;
    gboolean found;
    char *version;
    guint version_line;
    GHashTable *properties;
    gboolean in_project_properties;
    char *property_name;
    GString *property_text;
} MavenScan;

static void maven_element_free(gpointer data)
{
    MavenElement *element = data;
    g_free(element->group);
    g_free(element->artifact);
    g_free(element->version);
    g_string_free(element->text, TRUE);
    g_free(element);
}

static const char *xml_local_name(const char *name)
{
    const char *separator = strrchr(name, ':');
    return separator != NULL ? separator + 1 : name;
}

static void maven_start(GMarkupParseContext *context, const char *name,
                        const char **attribute_names, const char **attribute_values,
                        gpointer data, GError **error)
{
    MavenScan *scan = data;
    const char *local = xml_local_name(name);
    (void)context; (void)attribute_names; (void)attribute_values; (void)error;
    scan->depth++;
    if (scan->depth == 2 && strcmp(local, "properties") == 0) scan->in_project_properties = TRUE;
    else if (scan->depth == 3 && scan->in_project_properties) {
        g_free(scan->property_name);
        scan->property_name = g_strdup(local);
        g_string_truncate(scan->property_text, 0);
    }
    if (strcmp(local, "parent") == 0 || strcmp(local, "dependency") == 0 || strcmp(local, "plugin") == 0) {
        MavenElement *element = g_new0(MavenElement, 1);
        element->depth = scan->depth;
        element->text = g_string_new(NULL);
        g_ptr_array_add(scan->elements, element);
    } else if (scan->elements->len > 0) {
        MavenElement *element = g_ptr_array_index(scan->elements, scan->elements->len - 1);
        if (scan->depth == element->depth + 1) {
            g_string_truncate(element->text, 0);
            if (strcmp(local, "version") == 0) {
                gint line = 0;
                g_markup_parse_context_get_position(context, &line, NULL);
                element->version_line = (guint)line;
            }
        }
    }
}

static void maven_text(GMarkupParseContext *context, const char *text, gsize length,
                       gpointer data, GError **error)
{
    MavenScan *scan = data;
    (void)context; (void)error;
    if (scan->depth == 3 && scan->in_project_properties && scan->property_name != NULL)
        g_string_append_len(scan->property_text, text, length);
    if (scan->elements->len > 0) {
        MavenElement *element = g_ptr_array_index(scan->elements, scan->elements->len - 1);
        if (scan->depth == element->depth + 1) g_string_append_len(element->text, text, length);
    }
}

static void maven_end(GMarkupParseContext *context, const char *name, gpointer data, GError **error)
{
    MavenScan *scan = data;
    const char *local = xml_local_name(name);
    (void)context; (void)error;
    if (scan->depth == 3 && scan->in_project_properties && scan->property_name != NULL) {
        g_hash_table_replace(scan->properties, g_strdup(scan->property_name),
                             g_strdup(g_strstrip(scan->property_text->str)));
        g_clear_pointer(&scan->property_name, g_free);
    } else if (scan->depth == 2 && strcmp(local, "properties") == 0) scan->in_project_properties = FALSE;
    if (scan->elements->len > 0) {
        MavenElement *element = g_ptr_array_index(scan->elements, scan->elements->len - 1);
        if (scan->depth == element->depth + 1) {
            char **field = strcmp(local, "groupId") == 0 ? &element->group :
                           strcmp(local, "artifactId") == 0 ? &element->artifact :
                           strcmp(local, "version") == 0 ? &element->version : NULL;
            if (field != NULL) {
                g_free(*field);
                *field = g_strdup(g_strstrip(element->text->str));
            }
        } else if (scan->depth == element->depth) {
            if (scan->depth == 2 && strcmp(local, "parent") == 0 && element->version != NULL)
                g_hash_table_replace(scan->properties, g_strdup("project.parent.version"), g_strdup(element->version));
            if (element->group != NULL && element->artifact != NULL) {
                for (guint index = 0; scan->coordinates != NULL && scan->coordinates[index] != NULL; index++) {
                    char **parts = g_strsplit(scan->coordinates[index], ":", 2);
                    if (strcmp(parts[0], element->group) == 0 && g_pattern_match_simple(parts[1], element->artifact)) {
                        scan->found = TRUE;
                        if (scan->version == NULL && element->version != NULL && *element->version != '\0') {
                            scan->version = g_strdup(element->version);
                            scan->version_line = element->version_line;
                        }
                    }
                    g_strfreev(parts);
                }
            }
            g_ptr_array_remove_index(scan->elements, scan->elements->len - 1);
        }
    }
    scan->depth--;
}

static char *resolve_maven_version(const char *version, GHashTable *properties)
{
    char *resolved = g_strdup(version);
    GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    for (guint depth = 0; depth < 16; depth++) {
        if (g_hash_table_contains(seen, resolved)) break;
        g_hash_table_add(seen, g_strdup(resolved));
        GString *expanded = g_string_new(NULL);
        const char *cursor = resolved;
        gboolean changed = FALSE, oversized = FALSE;
        while (*cursor != '\0') {
            const char *start = strstr(cursor, "${");
            if (start == NULL) { g_string_append(expanded, cursor); break; }
            g_string_append_len(expanded, cursor, start - cursor);
            const char *end = strchr(start + 2, '}');
            if (end == NULL) { g_string_append(expanded, start); break; }
            char *key = g_strndup(start + 2, end - start - 2);
            const char *value = g_hash_table_lookup(properties, key);
            if (value != NULL && *value != '\0') {
                if (expanded->len + strlen(value) > PINFO_MAX_MANIFEST) oversized = TRUE;
                else { g_string_append(expanded, value); changed = TRUE; }
            } else g_string_append_len(expanded, start, end - start + 1);
            g_free(key);
            if (oversized) break;
            cursor = end + 1;
        }
        if (oversized || expanded->len > PINFO_MAX_MANIFEST || !changed || strcmp(expanded->str, resolved) == 0) {
            g_string_free(expanded, TRUE);
            break;
        }
        g_free(resolved);
        resolved = g_string_free(expanded, FALSE);
    }
    g_hash_table_unref(seen);
    return resolved;
}

static gboolean matches_maven(const char *path, char **coordinates, const char *version_property,
                              GPtrArray *warnings, char **version, guint *line)
{
    static const GMarkupParser parser = {maven_start, maven_end, maven_text, NULL, NULL};
    MavenScan scan = {0};
    gsize length;
    char *contents = read_manifest(path, warnings, &length);
    GMarkupParseContext *context;
    GError *error = NULL;
    gboolean valid;
    scan.elements = g_ptr_array_new_with_free_func(maven_element_free);
    scan.coordinates = coordinates;
    scan.properties = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    scan.property_text = g_string_new(NULL);
    if (contents == NULL) {
        g_ptr_array_unref(scan.elements); g_hash_table_unref(scan.properties); g_string_free(scan.property_text, TRUE);
        return FALSE;
    }
    context = g_markup_parse_context_new(&parser, G_MARKUP_TREAT_CDATA_AS_TEXT, &scan, NULL);
    valid = g_markup_parse_context_parse(context, contents, (gssize)length, &error) &&
            g_markup_parse_context_end_parse(context, &error);
    if (!valid) g_ptr_array_add(warnings, g_strdup_printf("%s: %s", path, error->message));
    g_clear_error(&error);
    g_markup_parse_context_free(context);
    g_ptr_array_unref(scan.elements);
    g_free(contents);
    if (valid && scan.found && scan.version != NULL) *version = resolve_maven_version(scan.version, scan.properties);
    if (valid && scan.found && scan.version != NULL) *line = scan.version_line;
    if (valid && scan.found && *version != NULL && strstr(*version, "${") != NULL)
        g_ptr_array_add(warnings, g_strdup_printf("%s: propiedad Maven no resuelta (%s)", path, *version));
    if (valid && scan.found && *version != NULL && version_property != NULL) {
        const char *property = g_hash_table_lookup(scan.properties, version_property);
        if (property != NULL && *property != '\0') {
            char *resolved = resolve_maven_version(property, scan.properties);
            if (strcmp(*version, resolved) != 0 && !g_str_has_prefix(*version, "${") &&
                !g_str_has_prefix(resolved, "${"))
                g_ptr_array_add(warnings, g_strdup_printf("%s: versiones declaradas diferentes (%s y %s=%s)",
                                                         path, *version, version_property, resolved));
            g_free(resolved);
        }
    }
    g_free(scan.version);
    g_hash_table_unref(scan.properties);
    g_free(scan.property_name);
    g_string_free(scan.property_text, TRUE);
    return valid && scan.found;
}

typedef struct {
    char *name;
    GString *text;
    guint line;
    GPtrArray *children;
} XmlNode;

typedef struct {
    XmlNode *root;
    GPtrArray *stack;
} XmlTree;

static void xml_node_free(gpointer data)
{
    XmlNode *node = data;
    g_free(node->name); g_string_free(node->text, TRUE); g_ptr_array_unref(node->children); g_free(node);
}

static void tree_start(GMarkupParseContext *context, const char *name, const char **names,
                       const char **values, gpointer data, GError **error)
{
    XmlTree *tree = data;
    XmlNode *node;
    gint line = 0;
    (void)names; (void)values;
    if (tree->stack->len >= 128 || (tree->stack->len == 0 && tree->root != NULL)) {
        g_set_error_literal(error, G_MARKUP_ERROR, G_MARKUP_ERROR_INVALID_CONTENT, "XML inválido o demasiado profundo");
        return;
    }
    node = g_new0(XmlNode, 1);
    g_markup_parse_context_get_position(context, &line, NULL);
    node->line = (guint)line;
    node->name = g_strdup(xml_local_name(name));
    node->text = g_string_new(NULL);
    node->children = g_ptr_array_new_with_free_func(xml_node_free);
    if (tree->stack->len > 0) {
        XmlNode *parent = g_ptr_array_index(tree->stack, tree->stack->len - 1);
        g_ptr_array_add(parent->children, node);
    } else tree->root = node;
    g_ptr_array_add(tree->stack, node);
}

static void tree_text(GMarkupParseContext *context, const char *text, gsize length, gpointer data, GError **error)
{
    XmlTree *tree = data;
    (void)context; (void)error;
    if (tree->stack->len > 0) {
        XmlNode *node = g_ptr_array_index(tree->stack, tree->stack->len - 1);
        g_string_append_len(node->text, text, length);
    }
}

static void tree_end(GMarkupParseContext *context, const char *name, gpointer data, GError **error)
{
    XmlTree *tree = data;
    (void)context; (void)name; (void)error;
    if (tree->stack->len > 0) g_ptr_array_set_size(tree->stack, tree->stack->len - 1);
}

static gboolean xml_step_matches(XmlNode *node, const char *step)
{
    const char *bracket = strchr(step, '[');
    if (bracket == NULL) return strcmp(node->name, step) == 0;
    if ((gsize)(bracket - step) != strlen(node->name) || strncmp(node->name, step, bracket - step) != 0)
        return FALSE;
    const char *equal = strchr(bracket + 1, '=');
    if (equal == NULL || (equal[1] != '\'' && equal[1] != '"')) return FALSE;
    const char *end = strchr(equal + 2, equal[1]);
    if (end == NULL || strcmp(end + 1, "]") != 0) return FALSE;
    char *child_name = g_strndup(bracket + 1, equal - bracket - 1);
    char *expected = g_strndup(equal + 2, end - equal - 2);
    gboolean found = FALSE;
    for (guint index = 0; index < node->children->len; index++) {
        XmlNode *child = g_ptr_array_index(node->children, index);
        if (strcmp(child->name, child_name) == 0 && strcmp(g_strstrip(child->text->str), expected) == 0) found = TRUE;
    }
    g_free(child_name); g_free(expected);
    return found;
}

static XmlNode *xml_find(XmlNode *node, char **steps, guint index, gboolean descendant)
{
    if (node == NULL || steps[index] == NULL) return NULL;
    if (*steps[index] == '\0') return xml_find(node, steps, index + 1, TRUE);
    if (xml_step_matches(node, steps[index])) {
        guint next = index + 1;
        if (steps[next] == NULL) return node;
        gboolean deep = *steps[next] == '\0';
        if (deep) next++;
        for (guint child = 0; child < node->children->len; child++) {
            XmlNode *match = xml_find(g_ptr_array_index(node->children, child), steps, next, deep);
            if (match != NULL) return match;
        }
    }
    if (descendant) for (guint child = 0; child < node->children->len; child++) {
        XmlNode *match = xml_find(g_ptr_array_index(node->children, child), steps, index, TRUE);
        if (match != NULL) return match;
    }
    return NULL;
}

static char *read_relative_manifest(const char *directory, const char *relative, GPtrArray *warnings, gsize *length)
{
    int parent = g_open(directory, O_RDONLY | O_DIRECTORY | O_NOFOLLOW, 0);
    char **components = g_strsplit(relative, "/", -1);
    int descriptor = -1;
    if (parent >= 0) for (guint index = 0; components[index] != NULL; index++) {
        gboolean last = components[index + 1] == NULL;
        descriptor = openat(parent, components[index], O_RDONLY | O_NOFOLLOW | (last ? O_NONBLOCK : O_DIRECTORY));
        close(parent);
        parent = -1;
        if (descriptor < 0) break;
        if (!last) { parent = descriptor; descriptor = -1; }
    }
    if (parent >= 0) close(parent);
    g_strfreev(components);
    if (descriptor < 0) return NULL;
    char *full = g_build_filename(directory, relative, NULL);
    char *contents = read_manifest_descriptor(descriptor, full, warnings, length);
    g_free(full);
    return contents;
}

static guint line_at(const char *contents, const char *position)
{
    guint line = 1;
    for (const char *cursor = contents; cursor < position; cursor++) if (*cursor == '\n') line++;
    return line;
}

static void json_whitespace(const char **cursor)
{
    while (g_ascii_isspace(**cursor)) (*cursor)++;
}

static char *json_read_string(const char **cursor)
{
    const char *start = *cursor;
    if (**cursor != '"') return NULL;
    (*cursor)++;
    while (**cursor != '\0' && **cursor != '"') {
        if (**cursor == '\\' && (*cursor)[1] != '\0') (*cursor)++;
        (*cursor)++;
    }
    if (**cursor != '"') return NULL;
    (*cursor)++;
    char *wrapped = g_strdup_printf("[%.*s]", (int)(*cursor - start), start);
    JsonParser *parser = json_parser_new();
    char *result = NULL;
    if (json_parser_load_from_data(parser, wrapped, -1, NULL)) {
        JsonArray *array = json_node_get_array(json_parser_get_root(parser));
        result = g_strdup(json_array_get_string_element(array, 0));
    }
    g_object_unref(parser); g_free(wrapped);
    return result;
}

static void json_skip_value(const char **cursor, guint depth)
{
    json_whitespace(cursor);
    if (depth > 128) { *cursor += strlen(*cursor); return; }
    if (**cursor == '\0') return;
    if (**cursor == '"') { char *text = json_read_string(cursor); g_free(text); return; }
    if (**cursor == '{' || **cursor == '[') {
        char end = **cursor == '{' ? '}' : ']';
        (*cursor)++;
        while (**cursor != '\0') {
            json_whitespace(cursor);
            if (**cursor == end) { (*cursor)++; return; }
            if (**cursor == ',' || **cursor == ':') { (*cursor)++; continue; }
            json_skip_value(cursor, depth + 1);
        }
        return;
    }
    while (**cursor != '\0' && !strchr(",}] \t\r\n", **cursor)) (*cursor)++;
}

static guint json_path_line(const char *contents, const char **cursor, char **parts, guint index, guint depth)
{
    guint found = 0;
    json_whitespace(cursor);
    if (depth > 128 || **cursor != '{') { json_skip_value(cursor, depth); return 0; }
    (*cursor)++;
    while (**cursor != '\0') {
        json_whitespace(cursor);
        if (**cursor == '}') { (*cursor)++; break; }
        if (**cursor == ',') { (*cursor)++; continue; }
        char *key = json_read_string(cursor);
        if (key == NULL) break;
        json_whitespace(cursor);
        if (**cursor != ':') { g_free(key); break; }
        (*cursor)++;
        json_whitespace(cursor);
        if (strcmp(key, parts[index]) == 0) {
            if (parts[index + 1] == NULL) {
                found = line_at(contents, *cursor);
                json_skip_value(cursor, depth + 1);
            } else found = json_path_line(contents, cursor, parts, index + 1, depth + 1);
        } else json_skip_value(cursor, depth + 1);
        g_free(key);
    }
    return found;
}

static char *jsonc_normalize(const char *contents, gsize length, GError **error)
{
    char *result = g_malloc(length + 1);
    memcpy(result, contents, length);
    result[length] = '\0';
    gboolean quoted = FALSE, escaped = FALSE, line_comment = FALSE, block_comment = FALSE;
    for (gsize index = 0; index < length; index++) {
        char current = contents[index];
        if (line_comment || block_comment) {
            if (line_comment && (current == '\n' || current == '\r')) line_comment = FALSE;
            else if (block_comment && current == '*' && index + 1 < length && contents[index + 1] == '/') {
                result[index] = ' '; result[++index] = ' '; block_comment = FALSE;
                continue;
            }
            if (current != '\n' && current != '\r') result[index] = ' ';
        } else if (quoted) {
            if (escaped) escaped = FALSE;
            else if (current == '\\') escaped = TRUE;
            else if (current == '"') quoted = FALSE;
        } else if (current == '"') quoted = TRUE;
        else if (current == '/' && index + 1 < length && (contents[index + 1] == '/' || contents[index + 1] == '*')) {
            line_comment = contents[index + 1] == '/';
            block_comment = !line_comment;
            result[index] = ' '; result[++index] = ' ';
        }
    }
    if (block_comment) {
        g_set_error_literal(error, G_FILE_ERROR, G_FILE_ERROR_INVAL, "comentario JSON sin cerrar");
        g_free(result);
        return NULL;
    }
    quoted = FALSE; escaped = FALSE;
    for (gsize index = 0; index < length; index++) {
        if (quoted) {
            if (escaped) escaped = FALSE;
            else if (result[index] == '\\') escaped = TRUE;
            else if (result[index] == '"') quoted = FALSE;
        } else if (result[index] == '"') quoted = TRUE;
        else if (result[index] == ',') {
            gsize next = index + 1;
            while (next < length && g_ascii_isspace(result[next])) next++;
            if (next < length && (result[next] == '}' || result[next] == ']')) result[index] = ' ';
        }
    }
    return result;
}

static char *properties_unescape(const char *text)
{
    GString *result = g_string_new(NULL);
    for (const char *cursor = text; *cursor != '\0'; cursor++) {
        if (*cursor != '\\' || cursor[1] == '\0') { g_string_append_c(result, *cursor); continue; }
        cursor++;
        if (*cursor == 'u' && strlen(cursor + 1) >= 4 && g_ascii_isxdigit(cursor[1]) &&
            g_ascii_isxdigit(cursor[2]) && g_ascii_isxdigit(cursor[3]) && g_ascii_isxdigit(cursor[4])) {
            char hex[] = {cursor[1], cursor[2], cursor[3], cursor[4], '\0'};
            gunichar character = (gunichar)g_ascii_strtoull(hex, NULL, 16);
            if (g_unichar_validate(character)) g_string_append_unichar(result, character);
            cursor += 4;
        } else if (*cursor == 't') g_string_append_c(result, '\t');
        else if (*cursor == 'n') g_string_append_c(result, '\n');
        else if (*cursor == 'r') g_string_append_c(result, '\r');
        else if (*cursor == 'f') g_string_append_c(result, '\f');
        else g_string_append_c(result, *cursor);
    }
    return g_string_free(result, FALSE);
}

static char *properties_value(const char *contents, const char *key, guint *line)
{
    char **lines = g_strsplit(contents, "\n", -1);
    char *result = NULL;
    GString *logical = g_string_new(NULL);
    guint first_line = 1;
    gboolean continued = FALSE;
    for (guint index = 0; lines[index] != NULL; index++) {
        char *text = lines[index];
        gsize text_length = strlen(text);
        if (text_length > 0 && text[text_length - 1] == '\r') text[text_length - 1] = '\0';
        if (!continued) { g_string_truncate(logical, 0); first_line = index + 1; }
        while (*text == ' ' || *text == '\t' || *text == '\f') text++;
        if (!continued && (*text == '#' || *text == '!')) continue;
        g_string_append(logical, text);
        guint slashes = 0;
        for (gsize position = logical->len; position > 0 && logical->str[position - 1] == '\\'; position--) slashes++;
        continued = slashes % 2 != 0;
        if (continued) { g_string_truncate(logical, logical->len - 1); continue; }
        char *separator = logical->str;
        gboolean escaped = FALSE;
        while (*separator != '\0') {
            if (!escaped && (*separator == '=' || *separator == ':' || g_ascii_isspace(*separator))) break;
            if (!escaped && *separator == '\\') escaped = TRUE;
            else escaped = FALSE;
            separator++;
        }
        char *raw_key = g_strndup(logical->str, separator - logical->str);
        char *decoded_key = properties_unescape(raw_key);
        while (g_ascii_isspace(*separator)) separator++;
        if (*separator == '=' || *separator == ':') separator++;
        while (g_ascii_isspace(*separator)) separator++;
        if (strcmp(decoded_key, key) == 0) {
            g_free(result); result = properties_unescape(separator); *line = first_line;
        }
        g_free(raw_key); g_free(decoded_key);
    }
    g_string_free(logical, TRUE); g_strfreev(lines);
    return result;
}

static ExtractedValue *extract_one(const char *root, const char *relative, const char *key,
                                   const char *specification, GPtrArray *warnings)
{
    char **parts = g_strsplit(specification, ":", 3);
    gsize length = 0;
    char *root_relative = g_build_filename(relative, parts[1], NULL);
    char *contents = read_relative_manifest(root, root_relative, warnings, &length);
    g_free(root_relative);
    ExtractedValue *result = NULL;
    char *value = NULL;
    guint line = 1;
    if (contents == NULL) { g_strfreev(parts); return NULL; }
    if (strcmp(parts[0], "regex") == 0) {
        if (memchr(contents, '\0', length) != NULL || !g_utf8_validate(contents, (gssize)length, NULL)) {
            char *path = g_build_filename(relative, parts[1], NULL);
            g_ptr_array_add(warnings, g_strdup_printf("%s: no es texto UTF-8", path));
            g_free(path); g_free(contents); g_strfreev(parts); return NULL;
        }
        GRegex *regex = g_regex_new(parts[2], G_REGEX_MULTILINE, 0, NULL);
        GMatchInfo *match = NULL;
        if (g_regex_match(regex, contents, 0, &match)) {
            gint start = 0;
            value = g_match_info_fetch(match, 1);
            if (g_match_info_fetch_pos(match, 1, &start, NULL) && start >= 0) line = line_at(contents, contents + start);
        }
        g_match_info_free(match); g_regex_unref(regex);
    } else if (strcmp(parts[0], "properties") == 0) {
        value = properties_value(contents, parts[2], &line);
    } else if (strcmp(parts[0], "json") == 0) {
        JsonParser *parser = json_parser_new();
        GError *error = NULL;
        char *basename = g_path_get_basename(parts[1]);
        char *normalized = strcmp(basename, "devcontainer.json") == 0 ? jsonc_normalize(contents, length, &error) : NULL;
        const char *json_contents = normalized != NULL ? normalized : contents;
        if (error == NULL && json_parser_load_from_data(parser, json_contents, (gssize)length, &error)) {
            JsonNode *node = json_node_at(parser, parts[2]);
            if (node != NULL && JSON_NODE_HOLDS_VALUE(node)) {
                if (json_node_get_value_type(node) == G_TYPE_STRING) value = g_strdup(json_node_get_string(node));
                else value = json_to_string(node, FALSE);
                char **json_parts = g_strsplit(parts[2], ".", -1);
                const char *cursor = json_contents;
                line = json_path_line(json_contents, &cursor, json_parts, 0, 0);
                g_strfreev(json_parts);
            }
        } else {
            char *path = g_build_filename(relative, parts[1], NULL);
            g_ptr_array_add(warnings, g_strdup_printf("%s: %s", path, error->message));
            g_free(path); g_clear_error(&error);
        }
        g_free(normalized); g_free(basename);
        g_object_unref(parser);
    } else if (strcmp(parts[0], "xml") == 0) {
        static const GMarkupParser parser = {tree_start, tree_end, tree_text, NULL, NULL};
        XmlTree tree = {0};
        GError *error = NULL;
        tree.stack = g_ptr_array_new();
        GMarkupParseContext *context = g_markup_parse_context_new(&parser, G_MARKUP_TREAT_CDATA_AS_TEXT, &tree, NULL);
        if (g_markup_parse_context_parse(context, contents, (gssize)length, &error) &&
            g_markup_parse_context_end_parse(context, &error)) {
            char **steps = g_strsplit(parts[2] + 1, "/", -1);
            XmlNode *node = xml_find(tree.root, steps, 0, FALSE);
            if (node != NULL && *g_strstrip(node->text->str) != '\0') {
                GHashTable *properties = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
                char *property_steps[] = {"project", "properties", NULL};
                XmlNode *property_node = xml_find(tree.root, property_steps, 0, FALSE);
                if (property_node != NULL) for (guint index = 0; index < property_node->children->len; index++) {
                    XmlNode *child = g_ptr_array_index(property_node->children, index);
                    g_hash_table_replace(properties, g_strdup(child->name), g_strdup(g_strstrip(child->text->str)));
                }
                value = resolve_maven_version(node->text->str, properties);
                if (strstr(value, "${") != NULL) {
                    char *path = g_build_filename(relative, parts[1], NULL);
                    g_ptr_array_add(warnings, g_strdup_printf("%s: propiedad Maven no resuelta (%s)", path, value));
                    g_free(path);
                }
                line = node->line;
                g_hash_table_unref(properties);
            }
            g_strfreev(steps);
        } else {
            char *path = g_build_filename(relative, parts[1], NULL);
            g_ptr_array_add(warnings, g_strdup_printf("%s: %s", path, error->message));
            g_free(path); g_clear_error(&error);
        }
        g_markup_parse_context_free(context);
        if (tree.root != NULL) xml_node_free(tree.root);
        g_ptr_array_unref(tree.stack);
    }
    if (value != NULL && (*value != '\0' || strcmp(parts[0], "json") == 0)) {
        result = g_new0(ExtractedValue, 1);
        result->key = g_strdup(key); result->value = value;
        result->path = g_build_filename(relative, parts[1], NULL);
        result->selector = g_strdup(parts[2]); result->specification = g_strdup(specification); result->line = line;
    } else g_free(value);
    g_free(contents); g_strfreev(parts);
    return result;
}

static void extract_rule(PinfoRule *rule, const char *root, const char *relative,
                         PinfoDetection *detection, GPtrArray *warnings)
{
    if (rule->extractors == NULL) return;
    detection->values = g_ptr_array_new_with_free_func(extracted_value_free);
    GHashTableIter iterator;
    gpointer key, specification;
    g_hash_table_iter_init(&iterator, rule->extractors);
    while (g_hash_table_iter_next(&iterator, &key, &specification)) {
        char **alternatives = split_extractors(specification);
        for (guint index = 0; alternatives[index] != NULL; index++) {
            ExtractedValue *value = extract_one(root, relative, key, g_strstrip(alternatives[index]), warnings);
            if (value != NULL) { g_ptr_array_add(detection->values, value); break; }
        }
        g_strfreev(alternatives);
    }
    ExtractedValue *source = NULL, *target = NULL;
    for (guint index = 0; index < detection->values->len; index++) {
        ExtractedValue *value = g_ptr_array_index(detection->values, index);
        if (g_str_has_prefix(value->key, "java.") && rule->java_compat != NULL)
            value->compatibility = g_strdup(g_hash_table_lookup(rule->java_compat, value->value));
        if (strcmp(value->key, "java.source.declared") == 0) source = value;
        if (strcmp(value->key, "java.target.declared") == 0) target = value;
        if (strcmp(value->key, "java.declared") != 0) continue;
        if (g_hash_table_contains(rule->extractors, "java.source.declared") ||
            g_hash_table_contains(rule->extractors, "java.target.declared")) continue;
        const char *suffix = g_str_has_suffix(value->selector, "/source") || g_str_has_suffix(value->selector, ".source") ? "source" :
                             g_str_has_suffix(value->selector, "/target") || g_str_has_suffix(value->selector, ".target") ? "target" : NULL;
        if (suffix != NULL) {
            char *prefix = g_strndup(value->specification, strlen(value->specification) - strlen(suffix));
            char *other = g_strconcat(prefix, strcmp(suffix, "source") == 0 ? "target" : "source", NULL);
            ExtractedValue *peer = extract_one(root, relative,
                strcmp(suffix, "source") == 0 ? "java.target.declared" : "java.source.declared", other, warnings);
            if (peer != NULL) {
                if (strcmp(suffix, "source") == 0) { source = value; target = peer; }
                else { source = peer; target = value; }
                g_ptr_array_add(detection->values, peer);
            }
            g_free(prefix); g_free(other);
        }
    }
    if (source != NULL && target != NULL && strcmp(source->value, target->value) != 0)
        g_ptr_array_add(warnings, g_strdup_printf("%s: source=%s y target=%s difieren", source->path, source->value, target->value));
}

static void classpath_start(GMarkupParseContext *context, const char *name, const char **names,
                            const char **values, gpointer data, GError **error)
{
    GPtrArray *outputs = data;
    const char *kind = NULL, *path = NULL;
    (void)context; (void)error;
    if (strcmp(xml_local_name(name), "classpathentry") != 0) return;
    for (guint index = 0; names[index] != NULL; index++) {
        if (strcmp(names[index], "kind") == 0) kind = values[index];
        if (strcmp(names[index], "path") == 0) path = values[index];
    }
    if (g_strcmp0(kind, "output") != 0 || path == NULL || *path == '\0' || g_path_is_absolute(path)) return;
    char **components = g_strsplit(path, "/", -1);
    gboolean valid = TRUE;
    for (guint index = 0; components[index] != NULL; index++)
        if (*components[index] == '\0' || strcmp(components[index], ".") == 0 || strcmp(components[index], "..") == 0) valid = FALSE;
    if (valid) g_ptr_array_add(outputs, g_strdup(path));
    g_strfreev(components);
}

static void classpath_outputs(const char *root, const char *relative, GHashTable *outputs, GPtrArray *warnings)
{
    static const GMarkupParser parser = {classpath_start, NULL, NULL, NULL, NULL};
    gsize length = 0;
    char *path = g_build_filename(relative, ".classpath", NULL);
    char *contents = read_relative_manifest(root, path, warnings, &length);
    g_free(path);
    if (contents == NULL) return;
    GPtrArray *paths = g_ptr_array_new_with_free_func(g_free);
    GMarkupParseContext *context = g_markup_parse_context_new(&parser, 0, paths, NULL);
    if (g_markup_parse_context_parse(context, contents, (gssize)length, NULL) &&
        g_markup_parse_context_end_parse(context, NULL)) {
        for (guint index = 0; index < paths->len; index++) {
            char *path = g_build_filename(relative, g_ptr_array_index(paths, index), NULL);
            g_hash_table_replace(outputs, path, g_strdup(relative));
        }
    }
    g_markup_parse_context_free(context); g_ptr_array_unref(paths); g_free(contents);
}

static gboolean scan_directory(const char *root, const char *relative, guint depth, guint maximum,
                           GHashTable *rules, GPtrArray *detections, GPtrArray *warnings, GHashTable *outputs)
{
    char *path = g_build_filename(root, relative, NULL);
    GError *error = NULL;
    GDir *dir = g_dir_open(path, 0, &error);
    GPtrArray *names;
    const char *entry;
    if (dir == NULL) {
        g_ptr_array_add(warnings, g_strdup_printf("%s: %s", path, error->message));
        g_clear_error(&error);
        g_free(path);
        return FALSE;
    }
    names = g_ptr_array_new_with_free_func(g_free);
    while ((entry = g_dir_read_name(dir)) != NULL) g_ptr_array_add(names, g_strdup(entry));
    g_dir_close(dir);
    g_ptr_array_sort(names, compare_strings);
    classpath_outputs(root, relative, outputs, warnings);
    for (guint index = 0; index < names->len; index++) {
        const char *name = g_ptr_array_index(names, index);
        char *child_relative = *relative != '\0' ? g_build_filename(relative, name, NULL) : g_strdup(name);
        char *child = g_build_filename(root, child_relative, NULL);
        struct stat status;
        if (g_lstat(child, &status) != 0)
            g_ptr_array_add(warnings, g_strdup_printf("%s: %s", child, g_strerror(errno)));
        else if (S_ISDIR(status.st_mode) && depth < maximum && !skip_directory(name) &&
                 !g_hash_table_contains(outputs, child_relative))
            scan_directory(root, child_relative, depth + 1, maximum, rules, detections, warnings, outputs);
        else if (S_ISREG(status.st_mode)) {
            GHashTableIter iterator;
            gpointer value;
            JsonParser *parser = NULL;
            gboolean json_attempted = FALSE;
            g_hash_table_iter_init(&iterator, rules);
            while (g_hash_table_iter_next(&iterator, NULL, &value)) {
                PinfoRule *rule = value;
                for (guint pattern = 0; rule->patterns[pattern] != NULL; pattern++) {
                    if (g_pattern_match_simple(rule->patterns[pattern], name)) {
                        const char *declared_version = NULL;
                        const char *declared_json_path = NULL;
                        char *maven_version = NULL;
                        guint evidence_line = 1;
                        if (rule->json_paths != NULL || rule->json_version_paths != NULL || rule->json_object != NULL) {
                            if (!json_attempted) {
                                parser = read_json_manifest(child, warnings);
                                json_attempted = TRUE;
                            }
                            if (rule->json_object != NULL) {
                                JsonNode *node = parser != NULL ? json_node_at(parser, rule->json_object) : NULL;
                                if (node == NULL || !JSON_NODE_HOLDS_OBJECT(node)) break;
                            }
                            if (rule->json_paths != NULL) {
                                if (parser != NULL) for (guint item = 0; rule->json_paths[item] != NULL; item++) {
                                    declared_version = json_string_at(parser, rule->json_paths[item]);
                                    if (declared_version != NULL) { declared_json_path = rule->json_paths[item]; break; }
                                }
                                if (declared_version == NULL) break;
                            }
                            if (parser != NULL && rule->json_version_paths != NULL)
                                for (guint item = 0; rule->json_version_paths[item] != NULL; item++) {
                                    const char *value = json_string_at(parser, rule->json_version_paths[item]);
                                    if (value != NULL) { declared_version = value; declared_json_path = rule->json_version_paths[item]; break; }
                                }
                        }
                        if (rule->maven_coordinates != NULL &&
                            !matches_maven(child, rule->maven_coordinates, rule->maven_version_property,
                                           warnings, &maven_version, &evidence_line)) break;
                        if (declared_json_path != NULL) {
                            gsize length = 0;
                            char *contents = read_relative_manifest(path, name, warnings, &length);
                            if (contents != NULL) {
                                const char *cursor = contents;
                                char **parts = g_strsplit(declared_json_path, ".", -1);
                                evidence_line = json_path_line(contents, &cursor, parts, 0, 0);
                                g_strfreev(parts); g_free(contents);
                            }
                        }
                        PinfoDetection *detection = g_new0(PinfoDetection, 1);
                        detection->id = g_strdup(rule->id);
                        detection->name = g_strdup(rule->name);
                        detection->path = g_strdup(child_relative);
                        detection->line = evidence_line;
                        detection->declared_version = maven_version != NULL ? maven_version : g_strdup(declared_version);
                        extract_rule(rule, root, relative, detection, warnings);
                        g_ptr_array_add(detections, detection);
                        break;
                    }
                }
            }
            g_clear_object(&parser);
        }
        g_free(child);
        g_free(child_relative);
    }
    g_ptr_array_unref(names);
    g_free(path);
    return TRUE;
}

static gint compare_detections(gconstpointer first, gconstpointer second)
{
    const PinfoDetection *left = *(PinfoDetection * const *)first;
    const PinfoDetection *right = *(PinfoDetection * const *)second;
    char *left_dir = g_path_get_dirname(left->path), *right_dir = g_path_get_dirname(right->path);
    guint left_depth = 0, right_depth = 0;
    for (const char *cursor = left_dir; *cursor != '\0'; cursor++) if (*cursor == '/') left_depth++;
    for (const char *cursor = right_dir; *cursor != '\0'; cursor++) if (*cursor == '/') right_depth++;
    if (strcmp(left_dir, ".") != 0) left_depth++;
    if (strcmp(right_dir, ".") != 0) right_depth++;
    int result = left_depth < right_depth ? -1 : left_depth > right_depth ? 1 : g_strcmp0(left_dir, right_dir);
    g_free(left_dir); g_free(right_dir);
    if (result == 0) result = g_strcmp0(left->path, right->path);
    return result != 0 ? result : g_strcmp0(left->id, right->id);
}

static gint compare_rules(gconstpointer first, gconstpointer second)
{
    const PinfoRule *left = *(PinfoRule * const *)first, *right = *(PinfoRule * const *)second;
    return g_strcmp0(left->id, right->id);
}

static gint compare_values(gconstpointer first, gconstpointer second)
{
    const ExtractedValue *left = *(ExtractedValue * const *)first, *right = *(ExtractedValue * const *)second;
    return g_strcmp0(left->key, right->key);
}

static void add_copy(PinfoDetection *detection, const char *path)
{
    if (detection->copies == NULL) detection->copies = g_ptr_array_new_with_free_func(g_free);
    for (guint index = 0; index < detection->copies->len; index++)
        if (strcmp(g_ptr_array_index(detection->copies, index), path) == 0) return;
    g_ptr_array_add(detection->copies, g_strdup(path));
}

static void deduplicate_warnings(GPtrArray *warnings)
{
    GHashTable *seen = g_hash_table_new(g_str_hash, g_str_equal);
    for (guint index = 0; index < warnings->len;) {
        char *warning = g_ptr_array_index(warnings, index);
        if (g_hash_table_contains(seen, warning)) g_ptr_array_remove_index(warnings, index);
        else { g_hash_table_add(seen, warning); index++; }
    }
    g_hash_table_unref(seen);
}

static void deduplicate_detections(const char *root, GPtrArray *detections, GPtrArray *warnings, GHashTable *outputs)
{
    GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    for (guint index = 0; index < detections->len;) {
        PinfoDetection *first = g_ptr_array_index(detections, index);
        gsize first_length = 0;
        char *first_contents = read_relative_manifest(root, first->path, warnings, &first_length);
        if (first_contents == NULL) { index++; continue; }
        char *checksum = g_compute_checksum_for_data(G_CHECKSUM_SHA256, (const guchar *)first_contents, first_length);
        char *key = g_strdup_printf("%s:%s", first->id, checksum);
        PinfoDetection *original = g_hash_table_lookup(seen, key);
        g_free(checksum);
        if (original != NULL) {
            gsize original_length = 0;
            char *original_contents = read_relative_manifest(root, original->path, warnings, &original_length);
            gboolean identical = original_contents != NULL && first_length == original_length &&
                                 memcmp(first_contents, original_contents, first_length) == 0;
            g_free(original_contents);
            if (identical) {
                add_copy(original, first->path);
                char *absolute = g_build_filename(root, first->path, NULL);
                char *relative_prefix = g_strconcat(first->path, ":", NULL);
                char *absolute_prefix = g_strconcat(absolute, ":", NULL);
                for (guint warning = 0; warning < warnings->len;) {
                    const char *message = g_ptr_array_index(warnings, warning);
                    if (g_str_has_prefix(message, relative_prefix) || g_str_has_prefix(message, absolute_prefix))
                        g_ptr_array_remove_index(warnings, warning);
                    else warning++;
                }
                g_free(absolute_prefix); g_free(relative_prefix); g_free(absolute);
                g_ptr_array_remove_index(detections, index);
                g_free(first_contents); g_free(key);
                continue;
            }
        }
        g_hash_table_replace(seen, key, first);
        GHashTableIter iterator;
        gpointer output, owner;
        char *project = g_path_get_dirname(first->path), *basename = g_path_get_basename(first->path);
        g_hash_table_iter_init(&iterator, outputs);
        while (g_hash_table_iter_next(&iterator, &output, &owner)) {
            const char *normalized_owner = *(const char *)owner == '\0' ? "." : owner;
            if (strcmp(project, normalized_owner) != 0) continue;
            char *copy = g_build_filename(output, basename, NULL);
            gsize copy_length = 0;
            char *contents = read_relative_manifest(root, copy, warnings, &copy_length);
            if (contents != NULL && first_length == copy_length && memcmp(first_contents, contents, first_length) == 0)
                add_copy(first, copy);
            g_free(contents); g_free(copy);
        }
        g_free(project); g_free(basename); g_free(first_contents);
        index++;
    }
    g_hash_table_unref(seen);
}

static char *safe_text(const char *text)
{
    char *result = g_utf8_make_valid(text, -1);
    for (char *cursor = result; *cursor != '\0'; cursor++)
        if ((guchar)*cursor < 32 || (guchar)*cursor == 127) *cursor = '?';
    return result;
}

static int fail(const char *message, int code, gboolean json)
{
    if (json) return structured_json_error(message, code);
    fprintf(stderr, "pinfo: %s\n", message);
    return code;
}

static void print_json(const char *root, GPtrArray *detections, GPtrArray *warnings, gboolean verbose)
{
    JsonBuilder *builder = json_builder_new();
    JsonGenerator *generator = json_generator_new();
    JsonNode *node;
    char *text, *valid;
    json_builder_begin_object(builder);
    json_builder_set_member_name(builder, "version"); json_builder_add_int_value(builder, 1);
    valid = g_utf8_make_valid(root, -1);
    json_builder_set_member_name(builder, "directory"); json_builder_add_string_value(builder, valid);
    g_free(valid);
    json_builder_set_member_name(builder, "verification"); json_builder_add_string_value(builder, "not_implemented");
    json_builder_set_member_name(builder, "detections"); json_builder_begin_array(builder);
    for (guint index = 0; index < detections->len; index++) {
        PinfoDetection *detection = g_ptr_array_index(detections, index);
        json_builder_begin_object(builder);
        valid = g_utf8_make_valid(detection->id, -1);
        json_builder_set_member_name(builder, "id"); json_builder_add_string_value(builder, valid); g_free(valid);
        valid = g_utf8_make_valid(detection->name, -1);
        json_builder_set_member_name(builder, "name"); json_builder_add_string_value(builder, valid); g_free(valid);
        valid = g_utf8_make_valid(detection->path, -1);
        json_builder_set_member_name(builder, "evidence"); json_builder_add_string_value(builder, valid); g_free(valid);
        if (detection->declared_version != NULL) {
            valid = g_utf8_make_valid(detection->declared_version, -1);
            json_builder_set_member_name(builder, "declared_version"); json_builder_add_string_value(builder, valid); g_free(valid);
        }
        if (verbose && detection->copies != NULL) {
            json_builder_set_member_name(builder, "identical_copies"); json_builder_begin_array(builder);
            for (guint item = 0; item < detection->copies->len; item++) {
                valid = g_utf8_make_valid(g_ptr_array_index(detection->copies, item), -1);
                json_builder_add_string_value(builder, valid); g_free(valid);
            }
            json_builder_end_array(builder);
        }
        if (detection->values != NULL) {
            json_builder_set_member_name(builder, "values"); json_builder_begin_array(builder);
            for (guint item = 0; item < detection->values->len; item++) {
                ExtractedValue *value = g_ptr_array_index(detection->values, item);
                const char *separator = strrchr(value->key, '.');
                char *name = g_strndup(value->key, separator - value->key);
                json_builder_begin_object(builder);
                valid = g_utf8_make_valid(name, -1);
                json_builder_set_member_name(builder, "name"); json_builder_add_string_value(builder, valid); g_free(valid); g_free(name);
                json_builder_set_member_name(builder, "type"); json_builder_add_string_value(builder, separator + 1);
                valid = g_utf8_make_valid(value->value, -1);
                json_builder_set_member_name(builder, "value"); json_builder_add_string_value(builder, valid); g_free(valid);
                valid = g_utf8_make_valid(value->path, -1);
                json_builder_set_member_name(builder, "evidence"); json_builder_add_string_value(builder, valid); g_free(valid);
                json_builder_set_member_name(builder, "line"); json_builder_add_int_value(builder, value->line);
                valid = g_utf8_make_valid(value->selector, -1);
                json_builder_set_member_name(builder, "selector"); json_builder_add_string_value(builder, valid); g_free(valid);
                if (value->compatibility != NULL) {
                    valid = g_utf8_make_valid(value->compatibility, -1);
                    json_builder_set_member_name(builder, "jdk_range"); json_builder_add_string_value(builder, valid); g_free(valid);
                }
                json_builder_end_object(builder);
            }
            json_builder_end_array(builder);
        }
        if (verbose && detection->line != 0) {
            json_builder_set_member_name(builder, "line"); json_builder_add_int_value(builder, detection->line);
        }
        json_builder_end_object(builder);
    }
    json_builder_end_array(builder);
    json_builder_set_member_name(builder, "projects"); json_builder_begin_array(builder);
    for (guint index = 0; index < detections->len;) {
        PinfoDetection *first = g_ptr_array_index(detections, index);
        char *project = g_path_get_dirname(first->path);
        valid = g_utf8_make_valid(project, -1);
        json_builder_begin_object(builder);
        json_builder_set_member_name(builder, "root"); json_builder_add_string_value(builder, valid); g_free(valid);
        json_builder_set_member_name(builder, "detection_indexes"); json_builder_begin_array(builder);
        while (index < detections->len) {
            PinfoDetection *detection = g_ptr_array_index(detections, index);
            char *current = g_path_get_dirname(detection->path);
            gboolean same = strcmp(project, current) == 0;
            g_free(current);
            if (!same) break;
            json_builder_add_int_value(builder, index++);
        }
        json_builder_end_array(builder); json_builder_end_object(builder); g_free(project);
    }
    json_builder_end_array(builder);
    json_builder_set_member_name(builder, "warnings"); json_builder_begin_array(builder);
    for (guint index = 0; index < warnings->len; index++) {
        valid = g_utf8_make_valid(g_ptr_array_index(warnings, index), -1);
        json_builder_add_string_value(builder, valid);
        g_free(valid);
    }
    json_builder_end_array(builder);
    json_builder_end_object(builder);
    node = json_builder_get_root(builder);
    json_generator_set_root(generator, node);
    text = json_generator_to_data(generator, NULL);
    puts(text);
    g_free(text); json_node_free(node); g_object_unref(generator); g_object_unref(builder);
}

typedef enum { FRAMEWORK, FRONTEND, BACKEND, RUNTIME, BUILD, OTHER, ENVIRONMENT } ReportSection;
typedef struct {
    ReportSection section;
    char *label, *version, *status;
    GString *notes;
} ReportRow;

static void report_row_free(gpointer data)
{
    ReportRow *row = data;
    g_free(row->label); g_free(row->version); g_free(row->status); g_string_free(row->notes, TRUE); g_free(row);
}

static ReportRow *report_row(GPtrArray *rows, ReportSection section, const char *label, const char *version, const char *status)
{
    g_autofree char *display_label = safe_text(label);
    g_autofree char *display_version = safe_text(version == NULL ? "—" : *version ? version : "(sin valor)");
    g_autofree char *display_status = g_ascii_strup(status, -1);
    for (guint index = 0; index < rows->len; index++) {
        ReportRow *existing = g_ptr_array_index(rows, index);
        if (existing->section == section && !strcmp(existing->label, display_label) &&
            !strcmp(existing->version, display_version) && !strcmp(existing->status, display_status))
            return existing;
    }
    ReportRow *row = g_new0(ReportRow, 1);
    row->section = section;
    row->label = g_steal_pointer(&display_label);
    row->version = g_steal_pointer(&display_version);
    row->status = g_steal_pointer(&display_status);
    row->notes = g_string_new(NULL);
    g_ptr_array_add(rows, row);
    return row;
}

static void report_evidence(ReportRow *row, const char *prefix, const char *path, guint line)
{
    g_autofree char *display = safe_text(path);
    g_string_append_printf(row->notes, "      %s%s", prefix, display);
    if (line) g_string_append_printf(row->notes, ":%u", line);
    g_string_append_c(row->notes, '\n');
}

static ReportSection section_for(const char *id)
{
    if (!strcmp(id,"jhipster")) return FRAMEWORK;
    if (!strcmp(id,"react") || !strcmp(id,"angular")) return FRONTEND;
    if (!strcmp(id,"spring-boot")) return BACKEND;
    if (!strcmp(id,"python") || !strcmp(id,"node")) return RUNTIME;
    if (!strcmp(id,"java-gradle") || !strcmp(id,"c-make") || !strcmp(id,"java-maven")) return BUILD;
    if (!strcmp(id,"docker-compose")) return ENVIRONMENT;
    return OTHER;
}

static ExtractedValue *find_value(PinfoDetection *det, const char *key)
{
    for (guint index = 0; det->values && index < det->values->len; index++) {
        ExtractedValue *value = g_ptr_array_index(det->values, index);
        if (!strcmp(value->key,key)) return value;
    }
    return NULL;
}

static void collect_rows(GPtrArray *rows, PinfoDetection *det, const char *env, gboolean verbose)
{
    gboolean maven = !strcmp(det->id, "java-maven");
    ReportSection section = env ? ENVIRONMENT : section_for(det->id);
    g_autofree char *label = env ? g_strdup_printf("%s / %s", env, det->name) : NULL;
    ReportRow *first = NULL;
    if (!maven || det->declared_version || env || !(find_value(det,"maven.declared") || find_value(det,"maven.default") || find_value(det,"maven.wrapper")))
        first = report_row(rows, section, label ? label : maven ? "Maven" : det->name, det->declared_version, "declared");
    ExtractedValue *primary = find_value(det,"java.declared"), *source = find_value(det,"java.source.declared"), *target = find_value(det,"java.target.declared");
    if (det->values) g_ptr_array_sort(det->values, compare_values);
    for (guint index = 0; det->values && index < det->values->len; index++) {
        ExtractedValue *value = g_ptr_array_index(det->values,index);
        ReportSection group = section;
        const char *separator = strrchr(value->key, '.');
        g_autofree char *value_name = g_strndup(value->key, separator - value->key);
        const char *name = value_name;
        ExtractedValue *peer = NULL;
        if (value == primary) {
            gboolean from_source = g_str_has_suffix(value->selector,"source"), from_target = g_str_has_suffix(value->selector,"target");
            if (from_source && target && !strcmp(value->value,target->value)) peer = target;
            if (from_target && source && !strcmp(value->value,source->value)) peer = source;
            name = peer ? "Java source/target" : from_source ? "Java source" : from_target ? "Java target" :
                   g_str_has_suffix(value->selector,"release") ? "Java release" : "Java";
            group = BACKEND;
        } else if (value == source || value == target) {
            if (primary && (!strcmp(primary->selector,value->selector) ||
                (!strcmp(primary->value,value->value) && (!source || !target || !strcmp(source->value,target->value))))) continue;
            name = value == source ? "Java source" : "Java target";
            group = BACKEND;
        } else if (!strcmp(value->key,"maven.declared")) { name = "Maven declarado"; group = BUILD; }
        else if (!strcmp(value->key,"maven.wrapper")) { name = "Maven Wrapper"; group = BUILD; }
        else if (!strcmp(value->key,"maven.default")) { name = "Maven predeterminado"; group = BUILD; }
        ReportRow *row = report_row(rows, env ? ENVIRONMENT : group, name, value->value, separator + 1);
        if (!first) first = row;
        if (value->compatibility) {
            g_autofree char *range = safe_text(value->compatibility);
            g_auto(GStrv) bounds = g_strsplit(range,"..",2);
            if (bounds[1]) g_string_append_printf(row->notes,"      └ Requisito: JDK %s%s%s\n",bounds[0],
                    *bounds[1] ? "–" : " o posterior",bounds[1]);
        }
        if (verbose) {
            report_evidence(row,"",value->path,value->line);
            if (peer) report_evidence(row,"",peer->path,peer->line);
        }
    }
    if (verbose && first) {
        report_evidence(first,"Manifiesto: ",det->path,det->line);
        for (guint index = 0; det->copies && index < det->copies->len; index++)
            report_evidence(first,"copia idéntica: ",g_ptr_array_index(det->copies,index),0);
    }
}

static int report_width(const char *text)
{
    int width = 0;
    for (; *text; text = g_utf8_next_char(text)) {
        gunichar character = g_utf8_get_char(text);
        width += g_unichar_iszerowidth(character) ? 0 : g_unichar_iswide(character) ? 2 : 1;
    }
    return width;
}

static void print_report(const char *root, GPtrArray *detections, guint warnings, gboolean verbose)
{
    static const char *sections[] = {"FRAMEWORK","FRONTEND","BACKEND","RUNTIME","BUILD TOOLS","OTROS COMPONENTES","ENTORNO DE DESARROLLO"};
    gboolean color = isatty(STDOUT_FILENO) && !g_getenv("NO_COLOR") && g_strcmp0(g_getenv("TERM"),"dumb");
    const char *reset = color ? "\033[0m" : "", *title = color ? "\033[38;2;228;230;234m" : "",
        *name = color ? "\033[38;2;183;190;201m" : "", *white = color ? "\033[38;2;255;255;255m" : "",
        *heading = color ? "\033[38;2;143;169;204m" : "", *muted = color ? "\033[38;2;133;141;154m" : "",
        *pending = color ? "\033[38;2;209;183;138m" : "";
    g_autoptr(GHashTable) projects = g_hash_table_new_full(g_str_hash,g_str_equal,g_free,(GDestroyNotify)g_ptr_array_unref);
    for (guint index = 0; index < detections->len; index++) {
        PinfoDetection *det = g_ptr_array_index(detections,index);
        g_autofree char *dir = g_path_get_dirname(det->path);
        const char *env = NULL;
        for (char *part = dir; part; ) {
            if (!strncmp(part,".devcontainer",13) && (!part[13] || part[13]=='/')) { env = part; break; }
            part = strchr(part,'/'); if (part) part++;
        }
        g_autofree char *project = !env ? g_strdup(dir) : env == dir ? g_strdup(".") : g_strndup(dir,env-dir-1);
        GPtrArray *rows = g_hash_table_lookup(projects,project);
        if (!rows) { rows = g_ptr_array_new_with_free_func(report_row_free); g_hash_table_insert(projects,g_strdup(project),rows); }
        collect_rows(rows,det,env,verbose);
    }
    g_autoptr(GList) keys = g_list_sort(g_hash_table_get_keys(projects),(GCompareFunc)g_strcmp0);
    for (GList *item = keys; item; item = item->next) {
        const char *project = item->data;
        g_autofree char *base = g_path_get_basename(!strcmp(project,".") ? root : project);
        g_autofree char *display = safe_text(base), *path = safe_text(project);
        printf("%s╭─ PROJECT INFO%s  %s%s%s\n   %sROOT%s  %s/\n",heading,reset,title,display,reset,muted,reset,!strcmp(path,"/") ? "" : path);
        GPtrArray *rows = g_hash_table_lookup(projects,project);
        gboolean stack = FALSE;
        for (guint group=0; group<G_N_ELEMENTS(sections); group++) {
            gboolean shown = FALSE;
            int names = 0, versions = 0;
            for (guint index=0; index<rows->len; index++) {
                ReportRow *row = g_ptr_array_index(rows,index);
                if (row->section != group) continue;
                names=MIN(26,MAX(names,report_width(row->label)));
                versions=MIN(20,MAX(versions,report_width(row->version)));
            }
            for (guint index=0; index<rows->len; index++) {
                ReportRow *row = g_ptr_array_index(rows,index);
                if (row->section != group) continue;
                if (!stack && group != ENVIRONMENT) { printf("\n%sSTACK DECLARADO%s\n",title,reset); stack=TRUE; }
                if (!shown) { printf("\n%s%s%s\n",heading,sections[group],reset); shown=TRUE; }
                  printf("  %s%s%s%*s  %s%s%s%*s  %s%s%s\n",name,row->label,reset,MAX(0,names-report_width(row->label)),"",
                      white,row->version,reset,MAX(0,versions-report_width(row->version)),"",muted,row->status,reset);
                if (row->notes->len) printf("%s%s%s",muted,row->notes->str,reset);
            }
        }
        putchar('\n');
    }
    if (!keys) puts("No se reconoció ningún proyecto.\n");
    printf("%sVALIDACIONES%s\n  %sPENDING%s  Comprobación de dependencias pendiente de implementación.\n\n",heading,reset,pending,reset);
        guint count = g_hash_table_size(projects);
        printf("%s╰─ PINFO · PROJECT INSPECTOR%s  %u %s · %u %s · %u %s\n%sREPORT END%s\n",
            title, reset, count, count == 1 ? "proyecto" : "proyectos", detections->len,
            detections->len == 1 ? "detección" : "detecciones", warnings, warnings == 1 ? "aviso" : "avisos", muted, reset);
}

int pinfo_run(int argc, char **argv, const Theme *theme)
{
    gboolean json = structured_json_requested(argc, argv), list = FALSE, verbose = FALSE, depth_set = FALSE;
    const char *directory = NULL, *info = NULL;
    guint depth = 1;
    char *root, *executable, *binary, *base, *included, *config, *user;
    GHashTable *rules;
    GHashTable *outputs;
    GPtrArray *detections, *warnings;
    int result = 0;
    (void)theme;
    for (int index = 1; index < argc; index++) {
        if (strcmp(argv[index], "--json") == 0) continue;
        if (strcmp(argv[index], "-h") == 0 || strcmp(argv[index], "--help") == 0) {
            if (argc != 2) return fail("opciones incompatibles", 2, json);
            puts("Usage: pinfo [-v|--verbose] [--json] [--depth N] [DIR]\n       pinfo -l|--list [--json]\n       pinfo -i|--info RULE\n  -h, --help  Show this help.");
            return 0;
        }
        if (strcmp(argv[index], "-l") == 0 || strcmp(argv[index], "--list") == 0) {
            if (list) return fail("opción duplicada", 2, json);
            list = TRUE;
        } else if (strcmp(argv[index], "-v") == 0 || strcmp(argv[index], "--verbose") == 0) {
            if (verbose) return fail("opción duplicada", 2, json);
            verbose = TRUE;
        } else if (strcmp(argv[index], "--depth") == 0) {
            char *end;
            guint64 parsed;
            if (depth_set || ++index >= argc || !g_ascii_isdigit(argv[index][0]))
                return fail("profundidad inválida", 2, json);
            errno = 0;
            parsed = g_ascii_strtoull(argv[index], &end, 10);
            if (errno == ERANGE || *end != '\0' || parsed > PINFO_MAX_DEPTH)
                return fail("profundidad inválida", 2, json);
            depth = (guint)parsed;
            depth_set = TRUE;
        } else if (strcmp(argv[index], "-i") == 0 || strcmp(argv[index], "--info") == 0) {
            if (info != NULL || ++index >= argc || argv[index][0] == '-') return fail("falta la regla", 2, json);
            info = argv[index];
        } else if (argv[index][0] == '-' || directory != NULL) return fail("argumentos inválidos", 2, json);
        else directory = argv[index];
    }
    if (list && directory != NULL) return fail("-l ahora lista reglas; usa -v para ver evidencias", 2, json);
    if ((info != NULL && (directory != NULL || list || depth_set || json || verbose)) ||
        (list && (directory != NULL || depth_set || verbose)))
        return fail("opciones incompatibles", 2, json);
    root = g_canonicalize_filename(directory != NULL ? directory : ".", NULL);
    if (info == NULL && !list && !g_file_test(root, G_FILE_TEST_IS_DIR)) {
        g_free(root);
        return fail("directorio inexistente o inaccesible", 1, json);
    }
    executable = g_file_read_link("/proc/self/exe", NULL);
    binary = executable != NULL ? g_path_get_dirname(executable) : NULL;
    base = binary != NULL ? g_path_get_dirname(binary) : g_get_current_dir();
    included = g_build_filename(base, "share", "nieves-terminal", "pinfo", NULL);
    if (!g_file_test(included, G_FILE_TEST_IS_DIR)) {
        char *library = g_path_get_dirname(base);
        char *prefix = g_path_get_dirname(library);
        g_free(included);
        included = g_build_filename(prefix, "share", "nieves-terminal", "pinfo", NULL);
        g_free(library);
        g_free(prefix);
    }
    config = g_strdup(g_getenv("XDG_CONFIG_HOME"));
    if (config == NULL || !g_path_is_absolute(config)) {
        g_free(config);
        config = g_build_filename(g_get_home_dir(), ".config", NULL);
    }
    user = g_build_filename(config, "nieves-terminal", "pinfo", NULL);
    rules = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, rule_free);
    warnings = g_ptr_array_new_with_free_func(g_free);
    detections = g_ptr_array_new_with_free_func(detection_free);
    outputs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    load_rules(rules, warnings, included, FALSE);
    load_rules(rules, warnings, user, TRUE);
    if (list) {
        GPtrArray *ordered = g_ptr_array_new();
        GHashTableIter iterator;
        gpointer value;
        g_hash_table_iter_init(&iterator, rules);
        while (g_hash_table_iter_next(&iterator, NULL, &value)) g_ptr_array_add(ordered, value);
        g_ptr_array_sort(ordered, compare_rules);
        if (json) {
            JsonBuilder *builder = json_builder_new();
            JsonGenerator *generator = json_generator_new();
            json_builder_begin_object(builder);
            json_builder_set_member_name(builder, "version"); json_builder_add_int_value(builder, 1);
            json_builder_set_member_name(builder, "rules"); json_builder_begin_array(builder);
            for (guint index = 0; index < ordered->len; index++) {
                PinfoRule *rule = g_ptr_array_index(ordered, index);
                char *id = g_utf8_make_valid(rule->id, -1), *name = g_utf8_make_valid(rule->name, -1);
                char *origin = g_utf8_make_valid(rule->origin, -1);
                json_builder_begin_object(builder);
                json_builder_set_member_name(builder, "id"); json_builder_add_string_value(builder, id);
                json_builder_set_member_name(builder, "name"); json_builder_add_string_value(builder, name);
                json_builder_set_member_name(builder, "origin"); json_builder_add_string_value(builder, rule->user_rule ? "user" : "included");
                json_builder_set_member_name(builder, "file"); json_builder_add_string_value(builder, origin);
                json_builder_end_object(builder);
                g_free(id); g_free(name); g_free(origin);
            }
            json_builder_end_array(builder);
            json_builder_set_member_name(builder, "warnings"); json_builder_begin_array(builder);
            for (guint index = 0; index < warnings->len; index++) {
                char *warning = g_utf8_make_valid(g_ptr_array_index(warnings, index), -1);
                json_builder_add_string_value(builder, warning); g_free(warning);
            }
            json_builder_end_array(builder); json_builder_end_object(builder);
            JsonNode *node = json_builder_get_root(builder);
            json_generator_set_root(generator, node);
            char *text = json_generator_to_data(generator, NULL);
            puts(text); g_free(text); json_node_free(node); g_object_unref(generator); g_object_unref(builder);
        } else for (guint index = 0; index < ordered->len; index++) {
            PinfoRule *rule = g_ptr_array_index(ordered, index);
            char *id = safe_text(rule->id), *name = safe_text(rule->name), *origin = safe_text(rule->origin);
            printf("%s · %s · %s · %s\n", id, name, rule->user_rule ? "usuario" : "incluida", origin);
            g_free(id); g_free(name); g_free(origin);
        }
        g_ptr_array_unref(ordered);
    } else if (info != NULL) {
        PinfoRule *rule = g_hash_table_lookup(rules, info);
        if (rule == NULL) result = fail("regla no encontrada", 1, FALSE);
        else {
            char *name = safe_text(rule->name), *id = safe_text(rule->id);
            printf("%s (%s)\n", name, id);
            g_free(name); g_free(id);
            for (guint index = 0; rule->patterns[index] != NULL; index++) {
                char *pattern = safe_text(rule->patterns[index]);
                printf("  %s\n", pattern);
                g_free(pattern);
            }
            if (rule->json_paths != NULL) for (guint index = 0; rule->json_paths[index] != NULL; index++) {
                char *path = safe_text(rule->json_paths[index]);
                printf("  JSON: %s\n", path);
                g_free(path);
            }
            if (rule->json_version_paths != NULL) for (guint index = 0; rule->json_version_paths[index] != NULL; index++) {
                char *path = safe_text(rule->json_version_paths[index]);
                printf("  Versión JSON: %s\n", path);
                g_free(path);
            }
            if (rule->json_object != NULL) {
                char *path = safe_text(rule->json_object);
                printf("  Objeto JSON: %s\n", path);
                g_free(path);
            }
            if (rule->maven_coordinates != NULL) for (guint index = 0; rule->maven_coordinates[index] != NULL; index++) {
                char *coordinate = safe_text(rule->maven_coordinates[index]);
                printf("  Maven: %s\n", coordinate);
                g_free(coordinate);
            }
            if (rule->extractors != NULL) {
                GList *keys = g_hash_table_get_keys(rule->extractors);
                keys = g_list_sort(keys, (GCompareFunc)g_strcmp0);
                for (GList *item = keys; item != NULL; item = item->next) {
                    char *key = safe_text(item->data), *spec = safe_text(g_hash_table_lookup(rule->extractors, item->data));
                    printf("  %s: %s\n", key, spec); g_free(key); g_free(spec);
                }
                g_list_free(keys);
            }
            puts("Comprobación de dependencias pendiente de implementación.");
        }
    } else {
        gboolean scanned = scan_directory(root, "", 0, depth, rules, detections, warnings, outputs);
        g_ptr_array_sort(detections, compare_detections);
        if (scanned) deduplicate_detections(root, detections, warnings, outputs);
        deduplicate_warnings(warnings);
        if (!scanned) result = fail("no se pudo leer el directorio", 1, json);
        else if (json) print_json(root, detections, warnings, verbose);
        else print_report(root, detections, warnings->len, verbose);
    }
    if (!json) for (guint index = 0; index < warnings->len; index++) {
        char *warning = safe_text(g_ptr_array_index(warnings, index));
        fprintf(stderr, "pinfo: %s\n", warning);
        g_free(warning);
    }
    g_ptr_array_unref(detections); g_ptr_array_unref(warnings); g_hash_table_unref(rules); g_hash_table_unref(outputs);
    g_free(user); g_free(config); g_free(included); g_free(base); g_free(binary); g_free(executable); g_free(root);
    return result;
}