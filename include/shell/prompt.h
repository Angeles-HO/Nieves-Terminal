#ifndef NIEVES_SHELL_PROMPT_H
#define NIEVES_SHELL_PROMPT_H

#include "theme.h"
#include <stddef.h>

void shell_prompt_refresh(const Theme *theme);
void shell_prompt_set_result(int status, int term_signal, double seconds);
void shell_prompt_print(const Theme *theme);
size_t shell_prompt_columns(void);
size_t shell_text_columns(const char *text, size_t length);

#endif
