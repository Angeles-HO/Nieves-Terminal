#ifndef NIEVES_SHELL_PROMPT_H
#define NIEVES_SHELL_PROMPT_H

#include "theme.h"

void shell_prompt_refresh(const Theme *theme);
void shell_prompt_set_result(int status, double seconds);
void shell_prompt_print(const Theme *theme);

#endif
