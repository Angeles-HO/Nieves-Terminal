#ifndef NIEVES_SHELL_PROMPT_H
#define NIEVES_SHELL_PROMPT_H

#include "theme.h"

void shell_prompt_refresh(void);
void shell_prompt_print(const Theme *theme);

#endif
