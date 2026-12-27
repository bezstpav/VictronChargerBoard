#ifndef VCB_RT_MODBUS_H
#define VCB_RT_MODBUS_H

#include "runtime.h"

enum rt_mb_result {
    RT_MB_OK = 0,
    RT_MB_FUNCTION = 1,
    RT_MB_ADDRESS = 2,
    RT_MB_VALUE = 3,
    RT_MB_FAILURE = 4,
};

enum rt_mb_result rt_mb_access(uint8_t fc, uint16_t address,
                               uint16_t quantity, uint16_t *words);
void rt_transport_poll(uint64_t now_ms);
void rt_transport_start(void);

#endif
