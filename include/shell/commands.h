#ifndef NIEVES_SHELL_COMMANDS_H
#define NIEVES_SHELL_COMMANDS_H

#include "theme.h"

int shell_command_execute(char *line, Theme *theme, int *exit_status, int *term_signal);
int shell_execute_external(const char *line, const Theme *theme);

#endif
