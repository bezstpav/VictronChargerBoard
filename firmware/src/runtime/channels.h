#ifndef VCB_CHANNELS_H
#define VCB_CHANNELS_H

#include "runtime.h"

struct device;

enum rt_channel_type {
    RT_CHANNEL_UART = 1U << 0,
    RT_CHANNEL_RS232 = 1U << 1,
    RT_CHANNEL_RS485 = 1U << 2,
    RT_CHANNEL_CAN = 1U << 3,
};

unsigned rt_channel_count(void);
const char *rt_channel_name(unsigned index);
enum rt_channel_type rt_channel_type_get(unsigned index);
bool rt_channel_type_supports(unsigned index, enum rt_channel_type type);
const char *rt_channel_owner(unsigned index);
bool rt_channel_claim(unsigned index, const char *owner);
void rt_channel_free(unsigned index);
bool rt_channel_uart_get(unsigned index, uint32_t *baudrate, enum rt_mode *mode);
bool rt_channel_uart_set(unsigned index, uint32_t baudrate, enum rt_mode mode);
const struct device *rt_channel_device(unsigned index);

#endif
