#include "vedirect_demo.h"
#include <zephyr/device.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>
#include <string.h>

#define DEMO_PRODUCT_ID 0xa058 /* SmartSolar MPPT 150/35 */
#define DEMO_FIRMWARE 0x4164 /* Application v1.64 */
#define REG_GROUP_ID 0x0104
#define REG_CAPABILITIES 0x0140
#define REG_DEVICE_MODE 0x0200
#define REG_DEVICE_STATE 0x0201
#define REG_DEVICE_OFF_REASON 0x0207
#define REG_WARNINGS 0x031c
#define REG_CHARGER_VOLTAGE 0xedd5
#define REG_CHARGER_CURRENT 0xedd7
#define REG_CHARGER_MAX_CURRENT 0xeddf
#define REG_BMS_PRESENT 0xede8
#define REG_BATTERY_MAX_CURRENT 0xedf0
#define REG_LINK_VOLTAGE 0x2001
#define REG_NETWORK_MODE 0x200e
#define REG_NETWORK_STATUS 0x200f
#define REG_LINK_CURRENT_LIMIT 0x2015
#define CAP_EXTERNAL_CONTROL BIT(15)
#define CAP_BMS_CURRENT_CONTROL BIT(14)
#define CAP_NETWORK_CONTROL BIT(16)
#define MODE_EXTERNAL_CONTROL BIT(2)
#define MODE_BMS_CONTROL BIT(3)
#define CONTROL_MODES (MODE_EXTERNAL_CONTROL | MODE_BMS_CONTROL)
#define DEMO_MAX_DECIA 300U
#define CONTROL_TIMEOUT_MS 60000

static const struct device *const demo_uart = DEVICE_DT_GET(DT_NODELABEL(uart1));
static struct k_spinlock control_lock;
static struct {
    uint8_t mode;
    uint16_t current_decia;
    uint16_t voltage_centiv;
    int64_t current_expires;
    int64_t voltage_expires;
} control;
static struct {
    int32_t current_mA;
    uint32_t voltage_mV;
    uint32_t current_limit_mA;
    uint32_t voltage_limit_mV;
    bool valid;
} sample;
static void publish(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(telemetry, publish);

static void send_hex(const char *body, uint8_t sum)
{
    char reply[32];
    int len = snprintk(reply, sizeof(reply), ":%s%02X\n", body,
                       (unsigned)(uint8_t)(0x55 - sum));

    for (int i = 0; i < len; ++i) {
        uart_poll_out(demo_uart, reply[i]);
    }
}

static void send_identity(uint8_t reply, uint16_t identity)
{
    uint8_t low = identity & 0xff, high = identity >> 8;
    char body[6];
    snprintk(body, sizeof(body), "%X%02X%02X", reply, low, high);
    send_hex(body, (uint8_t)(reply + low + high));
}

static bool externally_controlled(void)
{
    return (control.mode & CONTROL_MODES) != 0;
}

static uint32_t current_limit_locked(int64_t now)
{
    if (!externally_controlled()) {
        return UINT32_MAX;
    }
    return control.current_expires > now
        ? MIN(control.current_decia, DEMO_MAX_DECIA) * 100U : 0;
}

static uint32_t voltage_limit_locked(int64_t now)
{
    if (!externally_controlled() || !control.voltage_expires) {
        return UINT32_MAX;
    }
    return control.voltage_expires > now ? control.voltage_centiv * 10U : 0;
}

static uint8_t device_state_locked(int64_t now)
{
    if (externally_controlled() && control.voltage_expires > now) {
        return 252;
    }
    return sample.valid && sample.current_mA > 0 ? 3 : 0;
}

static unsigned register_response(uint16_t address, uint8_t command, const uint8_t *request,
                                  size_t request_len, uint8_t *data, uint8_t *flags)
{
    unsigned width;
    uint32_t value;
    bool writable = address == REG_NETWORK_MODE || address == REG_LINK_CURRENT_LIMIT
                 || address == REG_LINK_VOLTAGE;
    k_spinlock_key_t key = k_spin_lock(&control_lock);
    int64_t now = k_uptime_get();

    switch (address) {
    case REG_GROUP_ID: width = 1; value = 0; break;
    case REG_CAPABILITIES:
        width = 4;
        value = CAP_EXTERNAL_CONTROL | CAP_BMS_CURRENT_CONTROL | CAP_NETWORK_CONTROL;
        break;
    case REG_DEVICE_MODE: width = 1; value = 1; break; /* Charger on. */
    case REG_DEVICE_STATE: width = 1; value = device_state_locked(now); break;
    case REG_DEVICE_OFF_REASON: width = 4; value = 0; break;
    case REG_WARNINGS: width = 2; value = 0; break;
    case REG_CHARGER_VOLTAGE:
        width = 2;
        value = sample.valid ? MIN(sample.voltage_mV / 10U, (uint32_t)UINT16_MAX) : 0;
        break;
    case REG_CHARGER_CURRENT:
        width = 2;
        value = sample.valid && sample.current_mA > 0
            ? MIN((uint32_t)sample.current_mA / 100U, (uint32_t)UINT16_MAX) : 0;
        break;
    case REG_BMS_PRESENT: width = 1; value = !!(control.mode & MODE_BMS_CONTROL); break;
    case REG_CHARGER_MAX_CURRENT:
    case REG_BATTERY_MAX_CURRENT: width = 2; value = DEMO_MAX_DECIA; break;
    case REG_NETWORK_MODE: width = 1; value = control.mode; break;
    case REG_NETWORK_STATUS: width = 1; value = externally_controlled() ? 0 : 4; break;
    case REG_LINK_VOLTAGE:
        width = 2;
        value = MIN(sample.voltage_limit_mV / 10U, (uint32_t)UINT16_MAX);
        break;
    case REG_LINK_CURRENT_LIMIT:
        width = 2;
        value = MIN(sample.current_limit_mA / 100U, DEMO_MAX_DECIA);
        break;
    default:
        *flags = 1; /* Unknown register. */
        k_spin_unlock(&control_lock, key);
        return 0;
    }

    if (command == 8) {
        if (!writable) {
            *flags = 2; /* Read only. */
        } else if (request_len != width) {
            *flags = 4; /* Invalid parameter. */
        } else if (address == REG_NETWORK_MODE) {
            control.mode = value = request[0];
            if (!externally_controlled()) {
                control.current_expires = 0;
                control.voltage_expires = 0;
            }
        } else if (address == REG_LINK_CURRENT_LIMIT) {
            control.current_decia = sys_get_le16(request);
            control.current_expires = now + CONTROL_TIMEOUT_MS;
            value = MIN(control.current_decia, DEMO_MAX_DECIA);
        } else {
            control.voltage_centiv = sys_get_le16(request);
            control.voltage_expires = now + CONTROL_TIMEOUT_MS;
            value = control.voltage_centiv;
        }
    }
    k_spin_unlock(&control_lock, key);

    sys_put_le32(value, data);
    return *flags ? 0 : width;
}

static void send_register(uint8_t command, uint16_t address, uint8_t flags,
                          const uint8_t *data, unsigned width)
{
    char body[16];
    uint8_t low = address & 0xff, high = address >> 8;
    int length = snprintk(body, sizeof(body), "%X%02X%02X%02X", command, low, high, flags);
    uint8_t sum = command + low + high + flags;
    for (unsigned i = 0; i < width; i++) {
        length += snprintk(body + length, sizeof(body) - length, "%02X", data[i]);
        sum += data[i];
    }
    send_hex(body, sum);
}

static void reply_to_register(const char *line)
{
    size_t chars = strlen(line + 2);
    uint8_t bytes[10];
    size_t count = hex2bin(line + 2, chars, bytes, sizeof(bytes));
    uint8_t command = line[1] - '0';
    if (count < 4 || (command == 7 && count != 4) || chars != 2 * count) {
        return;
    }
    uint8_t sum = command;
    for (size_t i = 0; i < count; ++i) {
        sum += bytes[i];
    }
    if (sum != 0x55 || bytes[2] != 0) {
        return;
    }

    uint16_t address = sys_get_le16(bytes);
    uint8_t data[4], flags = 0;
    unsigned width = register_response(address, command, bytes + 3, count - 4, data, &flags);
    send_register(command, address, flags, data, width);

}

static void poll_hex(void)
{
    static char line[24];
    static size_t length;
    uint8_t byte;

    while (uart_poll_in(demo_uart, &byte) == 0) {
        if (byte == ':') {
            length = 1;
            line[0] = ':';
        } else if (byte == '\n') {
            line[length] = '\0';
            if (!strcmp(line, ":154")) {
                send_identity(5, DEMO_FIRMWARE);
            } else if (!strcmp(line, ":352")) {
                send_identity(1, DEMO_FIRMWARE);
            } else if (!strcmp(line, ":451")) {
                send_identity(1, DEMO_PRODUCT_ID);
            } else if (length >= 10 && (line[1] == '7' || line[1] == '8')) {
                reply_to_register(line);
            }
            length = 0;
        } else if (length && length < sizeof(line) - 1) {
            line[length++] = byte;
        } else {
            length = 0;
        }
    }
}

static void publish(struct k_work *work)
{
    ARG_UNUSED(work);
    static int64_t next_frame;
    poll_hex();
    int64_t now = k_uptime_get();
    if (now < next_frame) {
        k_work_schedule(&telemetry, K_MSEC(50));
        return;
    }
    next_frame = now + 1000;
    k_spinlock_key_t key = k_spin_lock(&control_lock);
    bool voltage_control = externally_controlled() && control.voltage_expires > now;
    long current = sample.valid && sample.current_mA > 0 ? sample.current_mA : 0;
    uint32_t voltage = sample.valid ? sample.voltage_mV : 0;
    k_spin_unlock(&control_lock, key);

    int state = voltage_control ? 252 : current ? 3 : 0;
    uint32_t power = (uint32_t)((uint64_t)(uint32_t)current * voltage / 1000000U);
    char frame[200];
    int len = snprintk(frame, sizeof(frame),
                       "\r\nPID\t0x%04X\r\nFW\t%03X\r\nSER#\tVCBSIM0001"
                       "\r\nV\t%u\r\nI\t%ld\r\nVPV\t64000\r\nPPV\t%u"
                       "\r\nCS\t%d\r\nMPPT\t%d\r\nERR\t0\r\nLOAD\tOFF"
                       "\r\nH19\t0\r\nH20\t0\r\nH21\t0\r\nH22\t0\r\nH23\t0"
                       "\r\nHSDS\t0\r\nChecksum\t", DEMO_PRODUCT_ID, DEMO_FIRMWARE & 0x3fff,
                       voltage, current, power, state, current ? 2 : 0);

    if (len > 0 && (size_t)len < sizeof(frame)) {
        uint8_t sum = 0;
        for (int i = 0; i < len; ++i) {
            uint8_t byte = (uint8_t)frame[i];
            sum += byte;
            uart_poll_out(demo_uart, byte);
        }
        uart_poll_out(demo_uart, (uint8_t)(0U - sum));
    }
    k_work_schedule(&telemetry, K_MSEC(50));
}

void vedirect_demo_start(void)
{
    if (device_is_ready(demo_uart)) {
        k_work_schedule(&telemetry, K_SECONDS(1));
    }
}

void vedirect_demo_snapshot(long current_ma, uint32_t voltage_mv, bool valid,
                            uint32_t current_limit_ma, uint32_t voltage_limit_mv)
{
    k_spinlock_key_t key = k_spin_lock(&control_lock);
    sample.current_mA = valid && current_ma > 0 ? (int32_t)MIN(current_ma, (long)INT32_MAX) : 0;
    sample.voltage_mV = valid ? voltage_mv : 0;
    sample.current_limit_mA = current_limit_ma;
    sample.voltage_limit_mV = voltage_limit_mv;
    sample.valid = valid;
    k_spin_unlock(&control_lock, key);
}

void vedirect_demo_sample(long current_ma)
{
    vedirect_demo_snapshot(current_ma, 52800, true, DEMO_MAX_DECIA * 100U, 52800);
}

void vedirect_demo_reset(void)
{
    k_spinlock_key_t key = k_spin_lock(&control_lock);
    memset(&sample, 0, sizeof(sample));
    k_spin_unlock(&control_lock, key);
}

void vedirect_demo_control_limits(uint32_t *milliamps, uint32_t *millivolts)
{
    k_spinlock_key_t key = k_spin_lock(&control_lock);
    int64_t now = k_uptime_get();
    // A stale external current command inhibits charging. Voltage is optional
    // until first commanded, so current-only DVCC keeps the local voltage limit.
    *milliamps = current_limit_locked(now);
    *millivolts = voltage_limit_locked(now);
    k_spin_unlock(&control_lock, key);
}
