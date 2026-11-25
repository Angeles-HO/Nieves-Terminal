#ifndef NIEVES_SHELL_INPUT_H
#define NIEVES_SHELL_INPUT_H

#include <stddef.h>

#include "theme.h"

int shell_input_read_line(const Theme *theme, char *buffer, size_t capacity);

#endif
