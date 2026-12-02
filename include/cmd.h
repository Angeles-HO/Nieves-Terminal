#ifndef NIEVES_CMD_H
#define NIEVES_CMD_H

#include <stddef.h>

#include "theme.h"

typedef int (*CommandHandler)(int argc, char **argv, const Theme *theme);

typedef struct {
    const char *name;
    const char *description;
    CommandHandler handler;
} InternalCommand;

typedef struct {
    const char *command;
    const char *short_name;
    const char *long_name;
    int reserved;
    int destructive;
    const char *help_key;
} CommandOption;

const CommandOption *registry_options(size_t *count);
int registry_is_reserved_option(const char *name);
int registry_check_reserved(int argc, char **argv);
int registry_run(int argc, char **argv, const Theme *theme);
int registry_command_help(int argc, char **argv);
int registry_print_command_help(const char *command, const char *key);
void registry_print_help(void);
size_t registry_completion_count(void);
const char *registry_completion_name(size_t index);
int icat_run(int argc, char **argv, const Theme *theme);
int preview_run(int argc, char **argv, const Theme *theme);
int alias_run(int argc, char **argv, const Theme *theme);
int mon_run(int argc, char **argv, const Theme *theme);
int killport_run(int argc, char **argv, const Theme *theme);
int fnote_run(int argc, char **argv, const Theme *theme);
int pinfo_run(int argc, char **argv, const Theme *theme);
int req_run(int argc, char **argv, const Theme *theme);
int ts_run(int argc, char **argv, const Theme *theme);
int todo_run(int argc, char **argv, const Theme *theme);
int wallpaper_run(int argc, char **argv, const Theme *theme);
int icat_clear_images(const char *socket_path);

#endif