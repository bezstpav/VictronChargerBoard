#include "modbus.h"
#include "channels.h"

#include <string.h>
#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/util.h>

struct wire {
    const struct device *uart;
    char server[RT_NAME];
    uint8_t slave_id;
    uint32_t baudrate;
    uint8_t rx[256];
    uint16_t length;
    uint64_t last_byte;
    bool overflow;
};

static struct wire wires[RT_CHANNELS];

static uint16_t rtu_crc(const uint8_t *bytes, size_t count)
{
    uint16_t crc = 0xffff;
    for (size_t i = 0; i < count; i++) {
        crc ^= bytes[i];
        for (unsigned j = 0; j < 8; j++) {
            crc = crc & 1 ? (crc >> 1) ^ 0xa001 : crc >> 1;
        }
    }
    return crc;
}

static void transmit(struct wire *wire, uint8_t *frame, unsigned length)
{
    sys_put_le16(rtu_crc(frame, length), frame + length);
    for (unsigned i = 0; i < length + 2; i++) {
        uart_poll_out(wire->uart, frame[i]);
    }
}

static void process_frame(struct wire *wire)
{
    const uint8_t *rx = wire->rx;
    unsigned length = wire->length;
    if (wire->overflow || length < 4 || rx[0] != wire->slave_id
        || rtu_crc(rx, length - 2) != sys_get_le16(rx + length - 2)) {
        return;
    }
    uint8_t fc = rx[1];
    uint8_t reply[256] = {wire->slave_id, fc};
    unsigned size = 0;
    uint16_t words[125];
    enum rt_mb_result result = RT_MB_VALUE;

    if ((fc == 3 || fc == 4 || fc == 6) && length == 8) {
        uint16_t address = sys_get_be16(rx + 2);
        uint16_t count = fc == 6 ? 1 : sys_get_be16(rx + 4);
        if (fc == 6) {
            words[0] = sys_get_be16(rx + 4);
        }
        result = rt_mb_access(fc, address, count, words);
        if (result == RT_MB_OK) {
            if (fc == 6) {
                memcpy(reply + 2, rx + 2, 4);
                size = 6;
            } else {
                reply[2] = count * 2;
                for (unsigned i = 0; i < count; i++) {
                    sys_put_be16(words[i], reply + 3 + i * 2);
                }
                size = 3 + count * 2;
            }
        }
    } else if (fc == 16 && length >= 9) {
        uint16_t address = sys_get_be16(rx + 2);
        uint16_t count = sys_get_be16(rx + 4);
        if (count && count <= 123 && rx[6] == 2U * count && length == 9U + rx[6]) {
            for (unsigned i = 0; i < count; i++) {
                words[i] = sys_get_be16(rx + 7 + i * 2);
            }
            result = rt_mb_access(fc, address, count, words);
            if (result == RT_MB_OK) {
                memcpy(reply + 2, rx + 2, 4);
                size = 6;
            }
        }
    } else if (fc != 3 && fc != 4 && fc != 6 && fc != 16) {
        result = RT_MB_FUNCTION;
    }

    if (result != RT_MB_OK) {
        reply[1] = fc | 0x80;
        reply[2] = result;
        size = 3;
    }
    transmit(wire, reply, size);
}

void rt_transport_start(void)
{
    for (unsigned i = 0; i < draft.server_count; i++) {
        const struct rt_server *server = &draft.servers[i];
        bool started = false;
        for (unsigned j = 0; j < ARRAY_SIZE(wires); j++) {
            if (!strcmp(wires[j].server, server->name)) {
                started = true;
                break;
            }
        }
        if (started) {
            continue;
        }
        unsigned index = server->channel_index;
        if (!rt_channel_claim(index, server->name)) {
            continue;
        }
        const struct device *uart = rt_channel_device(index);
        if (!uart || !device_is_ready(uart)) {
            rt_channel_free(index);
            continue;
        }
        rt_channel_uart_set(index, 19200, RT_RTU_8N1);
        struct wire *w = &wires[index];
        if (*w->server) {
            continue;
        }
        w->uart = uart;
        w->slave_id = server->slave_id;
        w->baudrate = 19200;
        strcpy(w->server, server->name);
    }
}

void rt_transport_poll(uint64_t now_ms)
{
    for (unsigned i = 0; i < ARRAY_SIZE(wires); i++) {
        struct wire *w = &wires[i];
        int index = *w->server ? rt_server_find(&draft, w->server) : -1;
        if (index < 0 || !device_is_ready(w->uart)) {
            continue;
        }

        // At least 3.5 character times. UART framing is virtual on native PTYs.
        unsigned gap = MAX(2U, DIV_ROUND_UP(38500U, w->baudrate));
        if ((w->length || w->overflow) && now_ms - w->last_byte >= gap) {
            process_frame(w);
            w->length = 0;
            w->overflow = false;
        }
        uint8_t value;
        while (uart_poll_in(w->uart, &value) == 0) {
            w->last_byte = now_ms;
            if (w->length == sizeof(w->rx)) {
                w->overflow = true;
            } else {
                w->rx[w->length++] = value;
            }
        }
    }
}
