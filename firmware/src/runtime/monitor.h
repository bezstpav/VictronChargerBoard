#ifndef VCB_MONITOR_H
#define VCB_MONITOR_H

#include <zephyr/kernel.h>

extern struct k_mutex rt_lock;
void cli_monitor_init(void);

#endif
