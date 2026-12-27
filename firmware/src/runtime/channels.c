#include "channels.h"

#include <string.h>
#include <zephyr/device.h>
#include <zephyr/sys/util.h>

struct channel {
    const char *name;
    const struct device *device;
    enum rt_channel_type type;
    uint32_t baudrate;
    enum rt_mode mode;
    char owner[RT_NAME];
};

static struct channel channels[] = {
    {
        .name = "uart1",
        .device = DEVICE_DT_GET(DT_NODELABEL(uart1)),
        .type = RT_CHANNEL_UART,
        .baudrate = 19200,
        .mode = RT_RTU_8N1,
    },
    {
        .name = "uart2",
        .device = DEVICE_DT_GET(DT_NODELABEL(mb_uart2)),
        .type = RT_CHANNEL_RS485,
        .baudrate = 19200,
        .mode = RT_RTU_8N1,
    },
    {
        .name = "uart6",
        .device = DEVICE_DT_GET(DT_NODELABEL(mb_uart6)),
        .type = RT_CHANNEL_RS485,
        .baudrate = 19200,
        .mode = RT_RTU_8N1,
    },
};

unsigned rt_channel_count(void)
{
    return ARRAY_SIZE(channels);
}

static struct channel *channel_at(unsigned index)
{
    return index < ARRAY_SIZE(channels) ? &channels[index] : NULL;
}

const char *rt_channel_name(unsigned index)
{
    struct channel *channel = channel_at(index);
    return channel ? channel->name : NULL;
}

enum rt_channel_type rt_channel_type_get(unsigned index)
{
    struct channel *channel = channel_at(index);
    return channel ? channel->type : 0;
}

bool rt_channel_type_supports(unsigned index, enum rt_channel_type type)
{
    struct channel *channel = channel_at(index);
    return channel && type && (channel->type & type) != 0;
}

const char *rt_channel_owner(unsigned index)
{
    struct channel *channel = channel_at(index);
    return channel && channel->owner[0] ? channel->owner : NULL;
}

bool rt_channel_claim(unsigned index, const char *owner)
{
    struct channel *channel = channel_at(index);
    if (!channel || !owner || !*owner) {
        return false;
    }
    if (channel->owner[0] && strcmp(channel->owner, owner)) {
        return false;
    }
    strncpy(channel->owner, owner, sizeof(channel->owner) - 1);
    channel->owner[sizeof(channel->owner) - 1] = '\0';
    return true;
}

void rt_channel_free(unsigned index)
{
    struct channel *channel = channel_at(index);
    if (channel) {
        channel->owner[0] = '\0';
    }
}

bool rt_channel_uart_get(unsigned index, uint32_t *baudrate, enum rt_mode *mode)
{
    struct channel *channel = channel_at(index);
    const enum rt_channel_type serial =
        RT_CHANNEL_UART | RT_CHANNEL_RS232 | RT_CHANNEL_RS485;
    if (!channel || !baudrate || !mode || !(channel->type & serial)) {
        return false;
    }
    *baudrate = channel->baudrate;
    *mode = channel->mode;
    return true;
}

bool rt_channel_uart_set(unsigned index, uint32_t baudrate, enum rt_mode mode)
{
    struct channel *channel = channel_at(index);
    const enum rt_channel_type serial =
        RT_CHANNEL_UART | RT_CHANNEL_RS232 | RT_CHANNEL_RS485;
    if (!channel || !(channel->type & serial)
        || !rt_is_baudrate(baudrate) || mode > RT_RTU_8N2) {
        return false;
    }
    channel->baudrate = baudrate;
    channel->mode = mode;
    return true;
}

const struct device *rt_channel_device(unsigned index)
{
    struct channel *channel = channel_at(index);
    return channel ? channel->device : NULL;
}
