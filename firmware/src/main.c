/* Native simulation only. No relay outputs or wire protocols. */
#include <zephyr/shell/shell.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "modbus_policy.h"
#include "vedirect_demo.h"

enum kind { MULTI, MEANWELL, GROUP, SIM_CHARGER, MPPT, MANAGER, SERVER, KIND_COUNT };
static const char *const types[] = {
    "device.multiplus", "device.meanwell", "block.charge_group",
    "device.sim_charger", "service.victron_mppt", "block.charge_manager", "service.modbus_server"
};

/* Keep the established holding words at +0..3. Configuration references are
 * published separately as read-only numeric handles. Zero means unbound. */
#define CHARGER_WORDS \
    {"status", "uint16", 0, 1, MB_READ}, \
    {"measurement", "int32", 1, 2, MB_READ}, \
    {"requested_setting", "uint16", 3, 1, MB_READ | MB_WRITE}
#define OFFSET_WORD {"modbus.offset", "uint16", 24, 1, MB_READ}
static const struct mb_field multi_fields[] = {
    CHARGER_WORDS,
    {"channel", "uint16", 16, 1, MB_READ},
    {"enable", "uint16", 17, 1, MB_READ},
    OFFSET_WORD,
};
static const struct mb_field aux_fields[] = {
    CHARGER_WORDS,
    {"enable", "uint16", 17, 1, MB_READ},
    OFFSET_WORD,
};
static const struct mb_field group_fields[] = {
    CHARGER_WORDS,
    {"chargers", "uint16[4]", 16, 4, MB_READ},
    OFFSET_WORD,
};
static const struct mb_field sim_fields[] = {
    CHARGER_WORDS,
    OFFSET_WORD,
};
static const struct mb_field mppt_fields[] = {
    {"status", "uint16", 0, 1, MB_READ},
    {"measurement", "int32", 1, 2, MB_READ},
    {"channel", "uint16", 16, 1, MB_READ},
    OFFSET_WORD,
};
static const struct mb_field manager_fields[] = {
    {"status", "uint16", 0, 1, MB_READ},
    {"measurement", "int32", 1, 2, MB_READ},
    {"charger", "uint16", 16, 1, MB_READ},
    OFFSET_WORD,
};
static const struct mb_field server_fields[] = {
    {"status", "uint16", 0, 1, MB_READ},
    {"slave_id", "uint16", 16, 1, MB_READ},
    OFFSET_WORD,
};
static const struct mb_map layouts[] = {
    [MULTI] = {multi_fields, ARRAY_SIZE(multi_fields)},
    [MEANWELL] = {aux_fields, ARRAY_SIZE(aux_fields)},
    [GROUP] = {group_fields, ARRAY_SIZE(group_fields)},
    [SIM_CHARGER] = {sim_fields, ARRAY_SIZE(sim_fields)},
    [MPPT] = {mppt_fields, ARRAY_SIZE(mppt_fields)},
    [MANAGER] = {manager_fields, ARRAY_SIZE(manager_fields)},
    [SERVER] = {server_fields, ARRAY_SIZE(server_fields)},
};

struct object {
    struct mb_map map;
    struct mb_acl acl;
    enum kind kind;
    uint8_t slave_id;
    bool slave_id_set;
    uint16_t requested_setting;
    bool requested_setting_set;
    char name[24];
    const char *channel;
    const char *enable;
    bool feedback;
    bool current;
    struct object *hall_source;
    uint16_t hall_ma;
    struct object *limits;
    struct object *telemetry;
    struct object *charger;
    struct object *members[4];
    size_t count;
};

static struct object objects[16];
static size_t used;
static bool active;
static K_MUTEX_DEFINE(site_lock);
static struct {
    bool valid;
    long enable, ready, limit, hall;
    const char *state;
} last_sample;

static struct object *find(const char *name)
{
    for (size_t i = 0; i < used; i++) {
        if (!strcmp(objects[i].name, name)) {
            return &objects[i];
        }
    }
    return NULL;
}

static bool create(const char *type, const char *name)
{
    if (used == ARRAY_SIZE(objects) || !*name || strlen(name) >= sizeof(objects[0].name)
        || strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789_") != strlen(name)
        || !strcmp(name, "sensor") || find(name)) {
        return false;
    }
    for (int i = 0; i < KIND_COUNT; i++) {
        if (!strcmp(types[i], type)) {
            struct object *o = &objects[used++];
            o->kind = i;
            o->map = layouts[i];
            if (i == SERVER) {
                o->slave_id = 1;
            }
            strcpy(o->name, name);
            return true;
        }
    }
    return false;
}

/* References point into a fixed pool. Shell argument buffers are temporary. */
static struct object *endpoint(char *arg, const char **port)
{
    char *dot = strchr(arg, '.');

    if (!dot) {
        return NULL;
    }
    *dot = '\0';
    *port = dot + 1;
    return find(arg);
}

static bool number(const char *arg, long max, long *out);

/* Share the uint16 argument validation with the draft setter. */
static bool set_requested_setting(struct object *o, const char *value)
{
    long parsed;
    if (!number(value, UINT16_MAX, &parsed)) {
        return false;
    }
    o->requested_setting = parsed;
    o->requested_setting_set = true;
    return true;
}

static bool bind_port(const char *op, char *a, char *b)
{
    bool link = !strcmp(op, "link");
    char *value = link ? a : b;
    const char *key = NULL;
    const char *out = NULL;
    struct object *o = endpoint(link ? b : a, &key);

    if (!o) {
        return false;
    }
    if (link) {
        if (o->kind == MANAGER && !strcmp(key, "enable") && !strcmp(value, "sensor.enable")) {
            o->enable = "sensor.enable";
            return true;
        }
        if (o->kind == MANAGER && !strcmp(key, "current") && !strcmp(value, "sensor.hall1")) {
            o->current = true;
            o->hall_source = NULL;
            return true;
        }
        if (o->kind == MEANWELL && !strcmp(key, "feedback") && !strcmp(value, "sensor.dc_ok")) {
            o->feedback = true;
            return true;
        }
        struct object *src = endpoint(value, &out);
        if (src && src->kind == SIM_CHARGER && o->kind == MANAGER
            && !strcmp(out, "hall") && !strcmp(key, "current")) {
            o->hall_source = src;
            o->current = true;
            return true;
        }
        if (!src || strcmp(key, out)) {
            return false;
        }
        if (o->kind == MANAGER && src->kind == MPPT && !strcmp(key, "limits")) {
            o->limits = src;
            return true;
        }
        if (o->kind == MPPT && src->kind == MANAGER && !strcmp(key, "telemetry")) {
            o->telemetry = src;
            return true;
        }
        return false;
    }
    if (!strcmp(op, "set")) {
        long parsed;
        if (o->kind == SERVER && !strcmp(key, "slave_id")) {
            if (!number(value, 247, &parsed) || parsed < 1) {
                return false;
            }
            o->slave_id = parsed;
            o->slave_id_set = true;
            return true;
        }
        if (o->kind <= SIM_CHARGER && !strcmp(key, "requested_setting")) {
            return set_requested_setting(o, value);
        }
        if (!strcmp(value, "null")) {
            if (!strcmp(key, "channel") && (o->kind == MULTI || o->kind == MPPT)) {
                o->channel = NULL;
                return true;
            }
            if (!strcmp(key, "enable") && (o->kind == MULTI || o->kind == MEANWELL)) {
                o->enable = NULL;
                return true;
            }
            if (!strcmp(key, "charger") && o->kind == MANAGER) {
                o->charger = NULL;
                return true;
            }
        }
        if (!strcmp(key, "channel")) {
            if (o->kind == MULTI && !strcmp(value, "uart2")) {
                o->channel = "uart2";
                return true;
            }
            if (o->kind == MPPT && !strcmp(value, "uart1")) {
                o->channel = "uart1";
                return true;
            }
        }
        if (!strcmp(key, "enable")) {
            if (o->kind == MULTI && !strcmp(value, "relay1")) {
                o->enable = "relay1";
                return true;
            }
            if (o->kind == MEANWELL && !strcmp(value, "relay4")) {
                o->enable = "relay4";
                return true;
            }
        }
        if (o->kind == MANAGER && !strcmp(key, "charger")) {
            struct object *src = endpoint(value, &out);
            if (src && src->kind == GROUP && !strcmp(out, "charger")) {
                o->charger = src;
                return true;
            }
        }
    }
    if (!strcmp(op, "add") && o->kind == GROUP && !strcmp(key, "chargers")
        && o->count < ARRAY_SIZE(o->members)) {
        struct object *src = endpoint(value, &out);
        if (src && (src->kind == MULTI || src->kind == MEANWELL || src->kind == SIM_CHARGER)
            && !strcmp(out, "charger")) {
            o->members[o->count++] = src;
            return true;
        }
    }
    return false;
}

/* Validate the v0.1 site with its optional simulated current source. */
static struct object *site(void)
{
    struct object *m = NULL;
    size_t devices = 0;
    for (size_t i = 0; i < used; i++) {
        devices += objects[i].kind != SERVER;
    }
    if (devices != 5 && devices != 6) {
        return NULL;
    }
    for (size_t i = 0; i < used; i++) {
        if (objects[i].kind == MANAGER) {
            m = &objects[i];
        }
    }
    if (!m || !m->current || !m->enable || !m->limits || !m->limits->channel
        || m->limits->telemetry != m || !m->charger || m->charger->count != (m->hall_source ? 3U : 2U)) {
        return NULL;
    }
    if ((m->hall_source && m->charger->members[2] != m->hall_source)
        || devices != (m->hall_source ? 6U : 5U)) {
        return NULL;
    }
    struct object *first = m->charger->members[0];
    struct object *second = m->charger->members[1];

    return first->kind == MULTI && first->channel && first->enable &&
           second->kind == MEANWELL && second->enable && second->feedback ? m : NULL;
}

static bool number(const char *arg, long max, long *out)
{
    char *end;
    errno = 0;
    *out = strtol(arg, &end, 10);
    return !errno && end != arg && !*end && *out >= 0 && *out <= max;
}

static bool set_offset(char *name, const char *value)
{
    const char *port = NULL;
    struct object *o = find(name);
    if (!o) {
        o = endpoint(name, &port);
    }
    if (!o || !o->map.count || (o->kind <= SIM_CHARGER
        ? (!port || strcmp(port, "charger")) : port != NULL)) {
        return false;
    }
    if (!strcmp(value, "off")) {
        o->map.exposed = false;
        return true;
    }
    long offset;
    if (!number(value, UINT16_MAX, &offset)) {
        return false;
    }
    struct mb_map candidate = o->map;
    candidate.offset = offset;
    candidate.exposed = true;
    uint32_t end = mb_end(&candidate);
    if (end > 65536U) {
        return false;
    }
    for (size_t i = 0; i < used; i++) {
        const struct mb_map *other = &objects[i].map;
        if (other != &o->map && other->exposed && candidate.offset < mb_end(other)
            && other->offset < end) {
            return false;
        }
    }
    o->map = candidate;
    return true;
}

/* Probe permissions without touching a wire, register or output. */
static bool policy_command(const struct shell *sh, size_t argc, char **argv)
{
    bool grant = !strcmp(argv[1], "grant");
    if (argc != 6 || active == grant) {
        return false;
    }
    struct object *server = find(argv[2]);
    long first, tail;
    if (!server || server->kind != SERVER
        || !number(argv[argc-2], UINT16_MAX, &first)
        || !number(argv[argc-1], UINT16_MAX, &tail)) {
        return false;
    }
    if (grant) {
        const char *mask = argv[3];
        if (strncmp(mask, "0x", 2) || !mask[2]
            || strspn(mask + 2, "0123456789abcdefABCDEF") != strlen(mask + 2)) {
            return false;
        }
        errno = 0;
        unsigned long operations = strtoul(mask + 2, NULL, 16);
        return !errno && operations <= UINT32_MAX
            && mb_grant(&server->acl, operations, first, tail);
    }
    long fc;
    if (!number(argv[3], UINT8_MAX, &fc)) {
        return false;
    }
    for (size_t i = 0; i < used; i++) {
        if (mb_allowed(&server->acl, &objects[i].map, fc, first, tail)) {
            shell_print(sh, "ALLOW %s", objects[i].name);
            return true;
        }
    }
    shell_print(sh, "DENY");
    return true;
}

static uint16_t object_handle(const struct object *o)
{
    return o ? (uint16_t)(o - objects + 1) : 0;
}

static bool public_current_available(const struct object *o)
{
    return last_sample.valid && (o->kind == GROUP || o->kind == MPPT || o->kind == MANAGER
           || o->kind == SIM_CHARGER);
}

static long public_current(const struct object *o)
{
    return o->kind == SIM_CHARGER ? o->hall_ma : last_sample.hall;
}

static const char *sample_state(long enable, long ready, long limit, long hall)
{
    if (!enable) {
        return "DISABLED";
    }
    if (!ready) {
        return "NO_SOURCE";
    }
    if (!limit) {
        return "NO_LIMIT";
    }
    return hall >= limit ? "AT_LIMIT" : "BELOW_LIMIT";
}

static void update_sim_hall(struct object *sim)
{
    /* A repeatable four-step waveform. Reserve headroom for the positive peak. */
    static const int8_t phases[] = {0, 1, 0, -1};
    unsigned phase = (k_uptime_get() / 2000) % ARRAY_SIZE(phases);
    long target = 0;
    if (last_sample.enable && last_sample.ready && last_sample.limit) {
        target = MIN(sim->requested_setting, last_sample.limit * 100 / 101);
    }
    sim->hall_ma = target + phases[phase] * (target / 100);
    last_sample.hall = sim->hall_ma;
    last_sample.state = sample_state(last_sample.enable, last_sample.ready,
                                     last_sample.limit, last_sample.hall);
    vedirect_demo_sample(last_sample.hall);
}

static void sim_tick(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(sim_work, sim_tick);

static void sim_tick(struct k_work *work)
{
    ARG_UNUSED(work);
    k_mutex_lock(&site_lock, K_FOREVER);
    struct object *m = active && last_sample.valid ? site() : NULL;
    if (m && m->hall_source) {
        update_sim_hall(m->hall_source);
    }
    k_mutex_unlock(&site_lock);
    k_work_schedule(&sim_work, K_MSEC(250));
}

static bool encode_registers(const struct object *o, const struct mb_field *field, uint16_t *out)
{
    const char *name = field->name;

    if (!strcmp(name, "status")) {
        out[0] = active;
    } else if (!strcmp(name, "measurement")) {
        if (!public_current_available(o)) {
            return false;
        }
        uint32_t encoded = (uint32_t)(int32_t)public_current(o);
        out[0] = encoded >> 16;
        out[1] = encoded & UINT16_MAX;
    } else if (!strcmp(name, "requested_setting")) {
        out[0] = o->requested_setting;
    } else if (!strcmp(name, "slave_id")) {
        out[0] = o->slave_id;
    } else if (!strcmp(name, "channel")) {
        out[0] = o->channel ? (o->kind == MULTI ? 2 : 1) : 0;
    } else if (!strcmp(name, "enable")) {
        out[0] = o->enable ? (o->kind == MULTI ? 1 : 4) : 0;
    } else if (!strcmp(name, "charger")) {
        out[0] = object_handle(o->charger);
    } else if (!strcmp(name, "chargers")) {
        for (size_t i = 0; i < field->words; i++) {
            out[i] = i < o->count ? object_handle(o->members[i]) : 0;
        }
    } else if (!strcmp(name, "modbus.offset")) {
        out[0] = o->map.offset;
    } else {
        return false;
    }
    return true;
}

/* Exercise the same per-server address checks on readable values without opening a UART. */
static bool read_holding(const struct shell *sh, char **argv)
{
    bool bypass_acl = !strcmp(argv[2], "-");
    struct object *server = bypass_acl ? NULL : find(argv[2]);
    long address, count;
    if ((!bypass_acl && (!server || server->kind != SERVER))
        || !number(argv[3], UINT16_MAX, &address)
        || !number(argv[4], 125, &count) || !count) {
        return false;
    }

    for (size_t i = 0; i < used; i++) {
        const struct object *o = &objects[i];
        bool allowed = bypass_acl ? mb_mapped(&o->map, 3, address, count)
                                  : mb_allowed(&server->acl, &o->map, 3, address, count);
        if (!allowed) {
            continue;
        }
        uint16_t words[125];
        unsigned first = address;
        unsigned end = first + count;
        for (size_t j = 0; j < o->map.count; j++) {
            const struct mb_field *field = &o->map.fields[j];
            unsigned field_start = o->map.offset + field->relative;
            if (field_start >= first && field_start < end
                && !encode_registers(o, field, words + (field_start - first))) {
                shell_error(sh, "Public value unavailable");
                return false;
            }
        }
        for (unsigned j = 0; j < count; j++) {
            shell_print(sh, "  %u = %u", first + j, (unsigned)words[j]);
        }
        return true;
    }
    return false;
}

static bool write_holding(const struct shell *sh, char **argv)
{
    bool bypass_acl = !strcmp(argv[2], "-");
    struct object *server = bypass_acl ? NULL : find(argv[2]);
    long address;
    if ((!bypass_acl && (!server || server->kind != SERVER))
        || !number(argv[3], UINT16_MAX, &address)) {
        return false;
    }

    for (size_t i = 0; i < used; i++) {
        struct object *o = &objects[i];
        bool allowed = bypass_acl ? mb_mapped(&o->map, 6, address, 1)
                                  : mb_allowed(&server->acl, &o->map, 6, address, 1);
        if (!allowed) {
            continue;
        }
        for (size_t j = 0; j < o->map.count; j++) {
            const struct mb_field *field = &o->map.fields[j];
            if (address != o->map.offset + field->relative) {
                continue;
            }
            if (strcmp(field->name, "requested_setting")
                || !set_requested_setting(o, argv[4])) {
                shell_error(sh, "Invalid value for writable uint16 argument");
                return false;
            }
            shell_print(sh, "  %ld = %u", address, (unsigned)o->requested_setting);
            return true;
        }
    }

    shell_error(sh, "Write denied or address unavailable");
    return false;
}

static const char *binding(const char *value)
{
    return value ? value : "unset";
}

static void print_registers(const struct shell *sh, const struct mb_map *map)
{
    if (!map->count) {
        return;
    }
    shell_print(sh, "  Modbus layout (holding registers, simulator metadata)");
    for (unsigned i = 0; i < map->count; i++) {
        const struct mb_field *field = &map->fields[i];
        const char *access = field->rights & MB_WRITE ? "RW" : "R";
        if (map->exposed) {
            unsigned first = map->offset + field->relative;
            shell_print(sh, "    %s : %s [%s] relative=+%u words=%u address=%u..%u",
                        field->name, field->type, access, (unsigned)field->relative,
                        (unsigned)field->words, first, first + field->words - 1);
        } else {
            shell_print(sh, "    %s : %s [%s] relative=+%u words=%u address=off",
                        field->name, field->type, access, (unsigned)field->relative,
                        (unsigned)field->words);
        }
    }
}

static void print_address(const struct shell *sh, const struct mb_map *map, const char *name)
{
    for (unsigned i = 0; i < map->count; i++) {
        const struct mb_field *f = &map->fields[i];
        if (strcmp(f->name, name) == 0) {
            unsigned base = map->offset + f->relative;
            if (map->exposed) {
                shell_print(sh, "      modbus=holding:%u..%u %s",
                            base, base + f->words - 1, f->rights & MB_WRITE ? "RW" : "R");
            } else {
                shell_print(sh, "      modbus=off relative=+%u", (unsigned)f->relative);
            }
            return;
        }
    }
}

static void print_argument(const struct shell *sh, const struct object *o, const char *name,
                           const char *type, const char *range, bool nullable,
                           const char *fallback, bool set, const char *value)
{
    shell_print(sh, "    %s : %s  %s  set=%s nullable=%s default=%s value=%s",
                name, type, range, set ? "true" : "false", nullable ? "true" : "false",
                fallback, value);
    print_address(sh, &o->map, name);
}

static void print_object(const struct shell *sh, const struct object *o)
{
    shell_print(sh, "%s  %s", o->name, types[o->kind]);
    shell_print(sh, "  Inputs / outputs");
    if (o->kind <= SIM_CHARGER) {
        shell_print(sh, "    OUT charger : service.charger  service=%s.charger", o->name);
    }
    switch (o->kind) {
    case MEANWELL:
        shell_print(sh, "    IN  feedback : bool  source=%s value=unavailable",
                    o->feedback ? "sensor.dc_ok" : "unset");
        break;
    case SIM_CHARGER:
        shell_print(sh, "    IN  setpoint : current_mA  value=%u mA",
                    (unsigned)o->requested_setting);
        if (last_sample.valid) {
            shell_print(sh, "    OUT hall : current_mA  value=%u mA", (unsigned)o->hall_ma);
        } else {
            shell_print(sh, "    OUT hall : current_mA  value=unavailable");
        }
        break;
    case MPPT:
        shell_print(sh, "    IN  telemetry : charge_telemetry  source=%s%s",
                    o->telemetry ? o->telemetry->name : "unset",
                    o->telemetry ? ".telemetry" : "");
        if (last_sample.valid) {
            shell_print(sh, "      value={current_mA=%ld, voltage_mV=52800, state=%s}",
                        last_sample.hall, last_sample.state);
        } else {
            shell_print(sh, "      value=unavailable");
        }
        shell_print(sh, "    OUT limits : charge_limits  value=unavailable (no GX limits decoded)");
        break;
    case MANAGER:
        shell_print(sh, "    IN  enable : bool  source=%s value=%s", binding(o->enable),
                    !last_sample.valid ? "unavailable" : last_sample.enable ? "true" : "false");
        shell_print(sh, "    IN  current : current_mA  source=%s%s",
                    o->hall_source ? o->hall_source->name : o->current ? "sensor.hall1" : "unset",
                    o->hall_source ? ".hall" : "");
        shell_print(sh, "    IN  limits : charge_limits  source=%s%s",
                    o->limits ? o->limits->name : "unset", o->limits ? ".limits" : "");
        if (last_sample.valid) {
            shell_print(sh, "      simulated value={max_current_mA=%ld, source_ready=%s}",
                        last_sample.limit, last_sample.ready ? "true" : "false");
            shell_print(sh, "      current value=%ld mA", last_sample.hall);
            shell_print(sh, "    OUT telemetry : charge_telemetry  value={current_mA=%ld, state=%s}",
                        last_sample.hall, last_sample.state);
        } else {
            shell_print(sh, "      current and limits values=unavailable");
            shell_print(sh, "    OUT telemetry : charge_telemetry  value=unavailable");
        }
        break;
    case SERVER:
        shell_print(sh, "    IN  request : modbus_request  value=transient");
        shell_print(sh, "    OUT decision : bool  value=transient");
        break;
    default:
        break;
    }

    shell_print(sh, "  Arguments");
    char value[32];
    if (o->kind == MULTI || o->kind == MPPT) {
        print_argument(sh, o, "channel", "uart_ref",
                       o->kind == MULTI ? "min=2 max=2" : "min=1 max=1",
                       true, "null", o->channel != NULL, o->channel ? o->channel : "null");
    }
    if (o->kind == MULTI || o->kind == MEANWELL) {
        print_argument(sh, o, "enable", "output_ref",
                       o->kind == MULTI ? "min=1 max=1" : "min=4 max=4",
                       true, "null", o->enable != NULL, o->enable ? o->enable : "null");
    }
    if (o->kind == MANAGER) {
        snprintk(value, sizeof(value), "%s%s", o->charger ? o->charger->name : "null",
                 o->charger ? ".charger" : "");
        print_argument(sh, o, "charger", "service.charger", "min=1 max=16",
                       true, "null", o->charger != NULL, value);
    }
    if (o->kind == GROUP) {
        snprintk(value, sizeof(value), "%u member(s)", (unsigned)o->count);
        print_argument(sh, o, "chargers", "service.charger[]", "min_items=0 max_items=4",
                       false, "[]", o->count != 0, value);
        for (size_t i = 0; i < o->count; i++) {
            shell_print(sh, "      [%u]=%s.charger", (unsigned)i, o->members[i]->name);
        }
    }
    if (o->kind <= SIM_CHARGER) {
        snprintk(value, sizeof(value), "%u", (unsigned)o->requested_setting);
        print_argument(sh, o, "requested_setting", "uint16", "min=0 max=65535",
                       false, "0", o->requested_setting_set, value);
    }
    if (o->kind == SERVER) {
        snprintk(value, sizeof(value), "%u", (unsigned)o->slave_id);
        print_argument(sh, o, "slave_id", "uint8", "min=1 max=247",
                       false, "1", o->slave_id_set, value);
    }
    snprintk(value, sizeof(value), "%u", (unsigned)o->map.offset);
    print_argument(sh, o, "modbus.offset", "uint16",
                   "min=0 max=65511", true, "null", o->map.exposed,
                   o->map.exposed ? value : "null");

    shell_print(sh, "  Public state");
    shell_print(sh, "    status : uint16  value=%u", active ? 1U : 0U);
    print_address(sh, &o->map, "status");
    if (o->kind != SERVER) {
        if (public_current_available(o)) {
            shell_print(sh, "    measurement : int32  value=%ld mA", public_current(o));
        } else {
            shell_print(sh, "    measurement : int32  value=unavailable");
        }
        print_address(sh, &o->map, "measurement");
    }

    print_registers(sh, &o->map);

    shell_print(sh, "  Internal state");
    if (o->kind == SERVER) {
        shell_print(sh, "    acl.count : uint8  value=%u", (unsigned)o->acl.count);
        for (size_t i = 0; i < o->acl.count; i++) {
            const struct mb_rule *rule = &o->acl.rules[i];
            shell_print(sh, "    acl[%u] : {mask:uint32, first:uint16, last:uint16} = 0x%08x %u..%u",
                        (unsigned)i, (unsigned)rule->operations, (unsigned)rule->first,
                        (unsigned)rule->last);
        }
    } else if (o->kind == MANAGER || o->kind == MPPT) {
        shell_print(sh, "    last_sample.valid : bool  value=%s", last_sample.valid ? "true" : "false");
        if (last_sample.valid) {
            shell_print(sh, "    last_sample.enable : bool  value=%s",
                        last_sample.enable ? "true" : "false");
            shell_print(sh, "    last_sample.source_ready : bool  value=%s",
                        last_sample.ready ? "true" : "false");
            shell_print(sh, "    last_sample.limit_mA : long  value=%ld", last_sample.limit);
            shell_print(sh, "    last_sample.hall_mA : long  value=%ld", last_sample.hall);
            shell_print(sh, "    last_sample.state : string  value=%s", last_sample.state);
        }
    } else if (o->kind == GROUP) {
        shell_print(sh, "    charger_count : size_t  value=%u", (unsigned)o->count);
    } else {
        shell_print(sh, "    No simulated device state");
    }
}

static bool show_info(const struct shell *sh, char *name)
{
    if (!name) {
        shell_print(sh, "configuration=%s instances=%u", active ? "applied" : "draft",
                    (unsigned)used);
        for (size_t i = 0; i < used; i++) {
            print_object(sh, &objects[i]);
        }
        return true;
    }

    struct object *o = find(name);
    if (!o) {
        const char *port = NULL;
        o = endpoint(name, &port);
        if (!o || o->kind > SIM_CHARGER || strcmp(port, "charger")) {
            shell_error(sh, "Unknown instance or service");
            return false;
        }
    }
    print_object(sh, o);
    return true;
}

static int handle_command(const struct shell *sh, size_t argc, char **argv)
{
    if (argc < 2) { return -EINVAL; }
    const char *op = argv[1];
    bool ok = false;

    if (argc == 2 && !strcmp(op, "reset")) {
        active = false;
        vedirect_demo_reset();
        last_sample.valid = false;
        used = 0;
        memset(objects, 0, sizeof(objects));
        ok = true;
    } else if ((argc == 2 || argc == 3) && !strcmp(op, "info")) {
        ok = show_info(sh, argc == 3 ? argv[2] : NULL);
    } else if (argc == 2 && !strcmp(op, "list")) {
        for (size_t i = 0; i < used; i++) {
            struct object *o = &objects[i];
            shell_print(sh, "%s %s%s", o->name, types[o->kind],
                        o->kind <= SIM_CHARGER ? " provides charger" : "");
        }
        ok = true;
    } else if (active && argc == 5 && !strcmp(op, "read")) {
        ok = read_holding(sh, argv);
    } else if (active && argc == 5 && !strcmp(op, "write")) {
        ok = write_holding(sh, argv);
    } else if (!strcmp(op, "grant") || !strcmp(op, "probe")) {
        ok = policy_command(sh, argc, argv);
    } else if (!active && argc == 4 && !strcmp(op, "offset")) {
        ok = set_offset(argv[2], argv[3]);
    } else if (!active && argc == 4) {
        ok = !strcmp(op, "create") ? create(argv[2], argv[3])
                                   : bind_port(op, argv[2], argv[3]);
    } else if (!active && argc == 2 && !strcmp(op, "apply")) {
        active = site() != NULL;
        ok = active;
    } else if (active && argc == 6 && !strcmp(op, "sample")) {
        long enable, ready, limit, hall;
        struct object *m = site();

        if (m && number(argv[2], 1, &enable) && number(argv[3], 1, &ready)
            && number(argv[4], 1000000, &limit) && number(argv[5], 1000000, &hall)) {
            last_sample.valid = true;
            last_sample.enable = enable;
            last_sample.ready = ready;
            last_sample.limit = limit;
            if (m->hall_source) {
                update_sim_hall(m->hall_source);
            } else {
                last_sample.hall = hall;
                last_sample.state = sample_state(enable, ready, limit, hall);
                vedirect_demo_sample(hall);
            }
            shell_print(sh, "SIM %s %s %s.telemetry=%ldmA first=%s", m->name, last_sample.state,
                        m->limits->name, last_sample.hall, m->charger->members[0]->name);
            ok = true;
        }
    }
    shell_print(sh, "%s", ok ? "VCB_OK" : "VCB_ERROR");
    return ok ? 0 : -EINVAL;
}

static int command(const struct shell *sh, size_t argc, char **argv)
{
    k_mutex_lock(&site_lock, K_FOREVER);
    int rc = handle_command(sh, argc, argv);
    k_mutex_unlock(&site_lock);
    return rc;
}

SHELL_CMD_REGISTER(vcb, NULL, "create | set | link | add | offset | grant | probe | read <server|-> <address> <count> | write <server|-> <address> <value> | apply | list | info [instance] | reset | "
                   "sample <enable> <source_ready> <limit_mA> <hall_mA>", command);

int main(void)
{
    vedirect_demo_start();
    k_work_schedule(&sim_work, K_MSEC(250));
    return 0;
}
