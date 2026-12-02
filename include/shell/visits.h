#ifndef NIEVES_SHELL_VISITS_H
#define NIEVES_SHELL_VISITS_H

void shell_visit_record(void);
void shell_visit_record_path(const char *directory);
int shell_visit_run(int argc, char **argv);

#endif