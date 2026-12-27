#ifndef VCB_VEDIRECT_DEMO_H
#define VCB_VEDIRECT_DEMO_H

#include <stdbool.h>
#include <stdint.h>

/* Synthetic measurements for the native_sim Venus OS bench. */
void vedirect_demo_start(void);
void vedirect_demo_sample(long current_ma);
void vedirect_demo_snapshot(long current_ma, uint32_t voltage_mv, bool valid,
                            uint32_t current_limit_ma, uint32_t voltage_limit_mv);
void vedirect_demo_reset(void);
void vedirect_demo_control_limits(uint32_t *milliamps, uint32_t *millivolts);

#endif
