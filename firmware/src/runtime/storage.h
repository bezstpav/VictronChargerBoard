#ifndef VCB_RT_STORAGE_H
#define VCB_RT_STORAGE_H

#include <stdio.h>
#include "runtime.h"

int rt_config_write(FILE *file, const struct rt_config *cfg);
int rt_config_save(void);
int rt_config_save_cycle_end(void);
int rt_config_restore(void);
const char *rt_config_path(void);

/* Config commands shared by the shell and startup file. */
const char *rt_config_command(size_t argc, char **argv);

#endif
