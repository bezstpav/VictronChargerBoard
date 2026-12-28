#include "module.h"
#include "../channels.h"

#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>

enum {
    ARG_CHANNEL,
    ARG_MAX_DC_U,
    ARG_MAX_DC_I,
    ARG_ADDRESS,
    IN_ENABLE,
    IN_SP_DC_U,
    IN_SP_DC_I,
    IN_AC_IN_LIMIT,
    OUT_ENABLE,
    OUT_AC_IN_U,
    OUT_AC_IN_I,
    OUT_AC_IN_P,
    OUT_AC_IN_F,
    OUT_AC_OUT_U,
    OUT_AC_OUT_I,
    OUT_AC_OUT_P,
    OUT_AC_OUT_F,
    OUT_DC_U,
    OUT_DC_I,
    OUT_DC_P,
    OUT_DC_SOC,
    OUT_TEMP,
    OUT_STATE,
    OUT_VALID,
    OUT_ALARM,
    OUT_STANDBY,
};

static const struct rt_field fields[] = {
    [ARG_CHANNEL] = PARAM("channel.index", RT_U16, 0, RT_CHANNELS - 1, 1),
    [ARG_MAX_DC_U] = PARAM("max.dc_u_mV", RT_U32, 0, UINT32_MAX, 52400),
    [ARG_MAX_DC_I] = PARAM("max.dc_i_ma", RT_U32, 0, UINT32_MAX, 60000),
    [ARG_ADDRESS] = PARAM("address", RT_U16, 0, UINT16_MAX, 0x8383),
    [IN_ENABLE] = INPUT("enable", RT_BOOL),
    [IN_SP_DC_U] = INPUT("setpoint.dc_u_mV", RT_U32),
    [IN_SP_DC_I] = INPUT("setpoint.dc_i_ma", RT_U32),
    [IN_AC_IN_LIMIT] = INPUT("ac_in.limit_i_ma", RT_U32),
    [OUT_ENABLE] = OUTPUT("enable", RT_BOOL),
    [OUT_AC_IN_U] = OUTPUT("ac_in.u_mV", RT_U32),
    [OUT_AC_IN_I] = OUTPUT("ac_in.i_ma", RT_U32),
    [OUT_AC_IN_P] = OUTPUT("ac_in.p_w", RT_U32),
    [OUT_AC_IN_F] = OUTPUT("ac_in.f_mhz", RT_U32),
    [OUT_AC_OUT_U] = OUTPUT("ac_out.u_mV", RT_U32),
    [OUT_AC_OUT_I] = OUTPUT("ac_out.i_ma", RT_U32),
    [OUT_AC_OUT_P] = OUTPUT("ac_out.p_w", RT_U32),
    [OUT_AC_OUT_F] = OUTPUT("ac_out.f_mhz", RT_U32),
    [OUT_DC_U] = OUTPUT("dc.u_mV", RT_U32),
    [OUT_DC_I] = OUTPUT("dc.i_ma", RT_I32),
    [OUT_DC_P] = OUTPUT("dc.p_w", RT_I32),
    [OUT_DC_SOC] = OUTPUT("dc.soc_permille", RT_U32),
    [OUT_TEMP] = OUTPUT("temp_mc", RT_I32),
    [OUT_STATE] = OUTPUT("state", RT_U32),
    [OUT_VALID] = OUTPUT("valid", RT_BOOL),
    [OUT_ALARM] = OUTPUT("alarm", RT_U32),
    [OUT_STANDBY] = OUTPUT("standby", RT_BOOL),
};

static struct k_thread worker_thread;
K_THREAD_STACK_DEFINE(worker_stack, 4096);
static struct rt_node *worker_node;
static const struct device *worker_uart;
static bool worker_started;
static uint8_t rx_buffer[256];
static size_t rx_length;
static uint8_t bus_counter;
static int64_t last_sync;
static int64_t last_resend;
static int64_t last_read;
static uint8_t read_batch;
static uint8_t pending_batch;
static int pending_counter = -1;

static void stuff(uint8_t *frame, size_t *length, uint8_t byte)
{
    if (byte >= 0xFA) {
        frame[(*length)++] = 0xFA;
        frame[(*length)++] = byte - 0x80;
    } else {
        frame[(*length)++] = byte;
    }
}

static size_t build_write(uint8_t *frame, uint16_t address, uint8_t setting, uint16_t value)
{
    uint8_t raw[] = {
        address >> 8, address & 0xFF, 0xFE, (bus_counter + 1) & 0x7F,
        0x00, 0xE6, 0x37, 0x03, setting, value & 0xFF, value >> 8,
    };
    size_t length = 4;
    frame[0] = raw[0];
    frame[1] = raw[1];
    frame[2] = raw[2];
    frame[3] = raw[3];
    for (unsigned i = 4; i < sizeof(raw); i++) {
        stuff(frame, &length, raw[i]);
    }
    uint8_t checksum = 1;
    for (unsigned i = 2; i < length; i++) {
        checksum -= frame[i];
    }
    if (checksum >= 0xFB) {
        frame[length++] = 0xFA;
        checksum = 1;
        for (unsigned i = 2; i < length; i++) {
            checksum -= frame[i];
        }
    }
    frame[length++] = checksum;
    frame[length++] = 0xFF;
    return length;
}

static size_t build_read(uint8_t *frame, uint16_t address, const uint8_t *ids,
                          unsigned count)
{
    uint8_t raw[32] = {
        address >> 8, address & 0xFF, 0xFE, (bus_counter + 1) & 0x7F,
        0x00, 0xE6, 0x30,
    };
    unsigned raw_len = 7;
    for (unsigned i = 0; i < count; i++) {
        raw[raw_len++] = ids[i];
    }
    size_t length = 4;
    frame[0] = raw[0];
    frame[1] = raw[1];
    frame[2] = raw[2];
    frame[3] = raw[3];
    for (unsigned i = 4; i < raw_len; i++) {
        stuff(frame, &length, raw[i]);
    }
    uint8_t checksum = 1;
    for (unsigned i = 2; i < length; i++) {
        checksum -= frame[i];
    }
    frame[length++] = checksum;
    frame[length++] = 0xFF;
    return length;
}

static void send_setting(struct rt_vebus_data *data, const struct rt_node *node,
                         uint8_t setting, uint32_t value)
{
    uint8_t frame[32];
    size_t length = build_write(frame, rt_parameter(node, ARG_ADDRESS), setting,
                                value);
    for (size_t i = 0; i < length; i++) {
        uart_poll_out(worker_uart, frame[i]);
    }
    data->sync_counter = bus_counter;
}

/* The checksum covers the stuffed bytes, including any adjustment marker. */
static bool decode_read_reply(const uint8_t *frame, size_t length, uint16_t values[6])
{
    const size_t header_size = 7;
    uint8_t payload[12];
    if (length < header_size + sizeof(payload) + 2
        || frame[4] != 0x00 || frame[5] != 0xE6 || frame[6] != 0x85) {
        return false;
    }

    const size_t checksum_pos = length - 2;
    uint8_t checksum = 1;
    for (size_t i = 2; i < checksum_pos; i++) {
        checksum -= frame[i];
    }
    if (checksum != frame[checksum_pos]) {
        return false;
    }

    size_t read_pos = header_size;
    for (size_t i = 0; i < sizeof(payload); i++) {
        if (read_pos == checksum_pos) {
            return false;
        }
        uint8_t byte = frame[read_pos++];
        if (byte == 0xFA) {
            if (read_pos == checksum_pos || frame[read_pos] < 0x7A
                || frame[read_pos] > 0x7F) {
                return false;
            }
            byte = frame[read_pos++] + 0x80;
        }
        payload[i] = byte;
    }
    if (read_pos != checksum_pos
        && (read_pos + 1 != checksum_pos || frame[read_pos] != 0xFA)) {
        return false;
    }

    for (size_t i = 0; i < sizeof(payload) / 2; i++) {
        values[i] = payload[i * 2] | ((uint16_t)payload[i * 2 + 1] << 8);
    }
    return true;
}

static void process_frame(struct rt_node *node)
{
    struct rt_vebus_data *data = node->instance_data;
    if (rx_length < 4) {
        return;
    }
    if (rx_buffer[2] == 0xFD) {
        bus_counter = rx_buffer[3];
        last_sync = k_uptime_get();
        if (!*data->enable) {
            return;
        }
        uint32_t u = MIN(*data->setpoint_u, rt_parameter(node, ARG_MAX_DC_U));
        uint32_t i = MIN(*data->setpoint_i, rt_parameter(node, ARG_MAX_DC_I));
        uint32_t ac = *data->ac_in_limit;
        if (data->dirty_u) {
            send_setting(data, node, 2, (u + 5) / 10);
            data->sent_u = u;
            data->dirty_u = false;
        } else if (data->dirty_i) {
            send_setting(data, node, 4, (i + 500) / 1000);
            data->sent_i = i;
            data->dirty_i = false;
        } else if (data->dirty_ac) {
            send_setting(data, node, 6, (ac + 50) / 100);
            data->sent_ac = ac;
            data->dirty_ac = false;
        } else if (k_uptime_get() - last_read >= 500) {
            static const uint8_t ids0[] = {0, 1, 2, 3, 4, 5};
            static const uint8_t ids1[] = {15, 14, 8, 7, 13, 4};
            uint8_t frame[32];
            const uint8_t *ids = read_batch ? ids1 : ids0;
            pending_batch = read_batch;
            size_t length = build_read(frame, rt_parameter(node, ARG_ADDRESS), ids, 6);
            pending_counter = frame[3];
            for (size_t i = 0; i < length; i++) {
                uart_poll_out(worker_uart, frame[i]);
            }
            read_batch ^= 1;
            last_read = k_uptime_get();
        }
    } else if (rx_buffer[2] == 0xFE && rx_buffer[3] == pending_counter) {
        uint16_t v[6];
        if (!decode_read_reply(rx_buffer, rx_length, v)) {
            return;
        }
        pending_counter = -1;
        if (pending_batch) {
            *data->ac_in_p = v[0];
            *data->ac_out_p = v[1];
            *data->ac_in_f = v[2] ? 100000000U / v[2] : 0;
            *data->ac_out_f = v[3] ? 100000000U / v[3] : 0;
            *data->soc = v[4] * 5U;
            *data->dc_u = v[5] * 10;
        } else {
            *data->ac_in_u = v[0] * 10;
            *data->ac_in_i = v[1] * 10;
            *data->ac_out_u = v[2] * 10;
            *data->ac_out_i = v[3] * 10;
            *data->dc_u = v[4] * 10;
            *data->dc_i = (int16_t)v[5] * 100;
        }
        *data->dc_p = (int32_t)(((int64_t)*data->dc_u * *data->dc_i) / 1000000);
    }
}

static void worker(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);
    for (;;) {
        if (runtime.active && worker_node && worker_node->instance_data
            && worker_uart) {
            struct rt_vebus_data *data = worker_node->instance_data;
            bool enabled = *data->enable;
            *data->out_enable = enabled;
            *data->standby = !enabled;

            uint8_t byte;
            while (uart_poll_in(worker_uart, &byte) == 0) {
                if (rx_length == sizeof(rx_buffer)) {
                    rx_length = 0;
                    (*data->alarm)++;
                }
                rx_buffer[rx_length++] = byte;
                if (byte == 0xFF) {
                    process_frame(worker_node);
                    rx_length = 0;
                }
            }

            uint32_t set_u = MIN(*data->setpoint_u, rt_parameter(worker_node, ARG_MAX_DC_U));
            uint32_t set_i = MIN(*data->setpoint_i, rt_parameter(worker_node, ARG_MAX_DC_I));
            uint32_t set_ac = *data->ac_in_limit;
            if (set_u != data->sent_u) {
                data->dirty_u = true;
            }
            if (set_i != data->sent_i) {
                data->dirty_i = true;
            }
            if (set_ac != data->sent_ac) {
                data->dirty_ac = true;
            }
            if (k_uptime_get() - last_resend >= 1000) {
                data->dirty_u = true;
                data->dirty_i = true;
                data->dirty_ac = true;
                last_resend = k_uptime_get();
            }

            bool synced = last_sync && k_uptime_get() - last_sync < 500;
            *data->valid = synced;
            *data->state = !enabled ? 0 : synced ? 1 : 2;
        }
        k_sleep(K_MSEC(20));
    }
}

static enum rt_status init(struct rt_node *node, struct rt_state *state,
                           struct rt_runtime *runtime)
{
    ARG_UNUSED(runtime);
    struct rt_vebus_data *data = node->instance_data;
    data->enable = rt_typed_io(node, state, IN_ENABLE, RT_IN, RT_BOOL);
    data->setpoint_u = rt_typed_io(node, state, IN_SP_DC_U, RT_IN, RT_U32);
    data->setpoint_i = rt_typed_io(node, state, IN_SP_DC_I, RT_IN, RT_U32);
    data->ac_in_limit = rt_typed_io(node, state, IN_AC_IN_LIMIT, RT_IN, RT_U32);
    data->out_enable = rt_typed_io(node, state, OUT_ENABLE, RT_OUT, RT_BOOL);
    data->ac_in_u = rt_typed_io(node, state, OUT_AC_IN_U, RT_OUT, RT_U32);
    data->ac_in_i = rt_typed_io(node, state, OUT_AC_IN_I, RT_OUT, RT_U32);
    data->ac_in_p = rt_typed_io(node, state, OUT_AC_IN_P, RT_OUT, RT_U32);
    data->ac_in_f = rt_typed_io(node, state, OUT_AC_IN_F, RT_OUT, RT_U32);
    data->ac_out_u = rt_typed_io(node, state, OUT_AC_OUT_U, RT_OUT, RT_U32);
    data->ac_out_i = rt_typed_io(node, state, OUT_AC_OUT_I, RT_OUT, RT_U32);
    data->ac_out_p = rt_typed_io(node, state, OUT_AC_OUT_P, RT_OUT, RT_U32);
    data->ac_out_f = rt_typed_io(node, state, OUT_AC_OUT_F, RT_OUT, RT_U32);
    data->dc_u = rt_typed_io(node, state, OUT_DC_U, RT_OUT, RT_U32);
    data->dc_i = rt_typed_io(node, state, OUT_DC_I, RT_OUT, RT_I32);
    data->dc_p = rt_typed_io(node, state, OUT_DC_P, RT_OUT, RT_I32);
    data->soc = rt_typed_io(node, state, OUT_DC_SOC, RT_OUT, RT_U32);
    data->temp = rt_typed_io(node, state, OUT_TEMP, RT_OUT, RT_I32);
    data->state = rt_typed_io(node, state, OUT_STATE, RT_OUT, RT_U32);
    data->valid = rt_typed_io(node, state, OUT_VALID, RT_OUT, RT_BOOL);
    data->alarm = rt_typed_io(node, state, OUT_ALARM, RT_OUT, RT_U32);
    data->standby = rt_typed_io(node, state, OUT_STANDBY, RT_OUT, RT_BOOL);
    if (!data->enable || !data->setpoint_u || !data->setpoint_i
        || !data->ac_in_limit || !data->out_enable || !data->ac_in_u
        || !data->ac_in_i || !data->ac_in_p || !data->ac_in_f
        || !data->ac_out_u || !data->ac_out_i || !data->ac_out_p
        || !data->ac_out_f || !data->dc_u || !data->dc_i || !data->dc_p
        || !data->soc || !data->temp || !data->state || !data->valid
        || !data->alarm || !data->standby) {
        return RT_INVALID_MAPPING;
    }
    data->sent_u = UINT32_MAX;
    data->sent_i = UINT32_MAX;
    data->sent_ac = UINT32_MAX;

    unsigned channel = rt_parameter(node, ARG_CHANNEL);
    if (!rt_channel_claim(channel, "vebus")) {
        return RT_INVALID_MAPPING;
    }
    worker_uart = rt_channel_device(channel);
    if (!worker_uart || !rt_channel_type_supports(channel, RT_CHANNEL_RS485)
        || !rt_channel_uart_set(channel, 256000, RT_RTU_8N1)) {
        rt_channel_free(channel);
        return RT_INVALID_DATA;
    }
    rx_length = 0;
    last_read = 0;
    last_sync = 0;
    read_batch = 0;
    pending_counter = -1;
    worker_node = node;
    if (!worker_started) {
        k_thread_create(&worker_thread, worker_stack,
                        K_THREAD_STACK_SIZEOF(worker_stack), worker,
                        NULL, NULL, NULL, K_PRIO_PREEMPT(7), 0, K_NO_WAIT);
        worker_started = true;
    }
    return RT_OK;
}

const struct rt_kind module_vebus_multiplus = {
    .name = "vebus_multiplus",
    .fields = fields, .field_count = ARRAY_SIZE(fields),
    .data_size = sizeof(struct rt_vebus_data), .init = init,
};
