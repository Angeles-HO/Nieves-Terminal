#ifndef NIEVES_SHELL_ALIASES_H
#define NIEVES_SHELL_ALIASES_H

int shell_alias_expand(const char *command, char **expanded);
char **shell_alias_names(void);

#endif