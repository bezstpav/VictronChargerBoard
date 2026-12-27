#include "runtime.h"
#include "channels.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <zephyr/sys/util.h>

struct rt_runtime runtime;
struct rt_config draft;

static const char *const type_names[] = {"bool", "uint16", "uint32", "int32"};

const char *rt_type_name(enum rt_type type)
{
    return type_names[type];
}

const char *rt_status_text(enum rt_status status)
{
    static const char *const text[] = {
        [RT_OK] = "OK",
        [RT_INVALID_MAPPING] = "Invalid mapping",
        [RT_INVALID_DATA] = "Invalid data",
        [RT_NO_MEMORY] = "Module data pool exhausted",
    };
    return status < ARRAY_SIZE(text) && text[status] ? text[status] : "Unknown runtime error";
}


bool rt_parse_type(const char *text, enum rt_type *type)
{
    for (unsigned i = 0; i <= RT_I32; i++) {
        if (!strcmp(text, rt_type_name(i))) {
            *type = i;
            return true;
        }
    }
    if (!strcmp(text, "u16")) return *type = RT_U16, true;
    if (!strcmp(text, "u32")) return *type = RT_U32, true;
    if (!strcmp(text, "i32")) return *type = RT_I32, true;
    return false;
}

bool rt_parse_value(enum rt_type type, const char *text, int64_t *value)
{
    static const int64_t min[] = {0, 0, 0, INT32_MIN};
    static const int64_t max[] = {1, UINT16_MAX, UINT32_MAX, INT32_MAX};

    if (type == RT_BOOL) {
        if (!strcmp(text, "true") || !strcmp(text, "false")) {
            *value = !strcmp(text, "true");
            return true;
        }
    }
    char *end;
    errno = 0;
    int64_t parsed = strtoll(text, &end, 10);
    if (errno || end == text || *end || parsed < min[type] || parsed > max[type]) {
        return false;
    }
    *value = parsed;
    return true;
}

bool rt_path_valid(const char *path)
{
    static const char name_chars[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_";
    if (!*path || strlen(path) >= RT_PATH) {
        return false;
    }
    while (*path) {
        size_t len = strspn(path, name_chars);
        if (!len || (path[len] && path[len] != '/')) {
            return false;
        }
        path += len;
        if (*path && !*++path) {
            return false;
        }
    }
    return true;
}

bool rt_path_match(const char *pattern, const char *text)
{
    const char *star = NULL, *retry = NULL;
    while (*text) {
        if (*pattern == *text) {
            pattern++;
            text++;
        } else if (*pattern == '*') {
            star = ++pattern;
            retry = text;
        } else if (star) {
            pattern = star;
            text = ++retry;
        } else {
            return false;
        }
    }
    while (*pattern == '*') {
        pattern++;
    }
    return !*pattern;
}

unsigned rt_words(enum rt_type type)
{
    return type == RT_U32 || type == RT_I32 ? 2 : 1;
}

bool rt_is_baudrate(uint32_t baudrate)
{
    static const uint32_t rates[] = {
        1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200, 256000,
    };
    for (unsigned i = 0; i < ARRAY_SIZE(rates); i++) {
        if (baudrate == rates[i]) {
            return true;
        }
    }
    return false;
}

int rt_find(const struct rt_config *cfg, const char *path)
{
    for (unsigned i = 0; i < cfg->node_count; i++) {
        if (!strcmp(cfg->nodes[i].path, path)) {
            return i;
        }
    }
    return -1;
}

int rt_server_find(const struct rt_config *cfg, const char *name)
{
    for (unsigned i = 0; i < cfg->server_count; i++) {
        if (!strcmp(cfg->servers[i].name, name)) {
            return i;
        }
    }
    return -1;
}

const struct rt_kind *rt_kind_find(const char *name)
{
    for (unsigned i = 0; i < rt_kind_count; i++) {
        if (!strcmp(rt_kinds[i]->name, name)) {
            return rt_kinds[i];
        }
    }
    return NULL;
}

unsigned rt_fields(const struct rt_node *node)
{
    return node->instance.field_count;
}

struct rt_field rt_field(const struct rt_node *node, unsigned index)
{
    return node->instance.fields[index];
}

unsigned rt_port_count(const struct rt_node *node, enum rt_dir dir)
{
    if (dir == RT_IN) return node->instance.in_count;
    if (dir == RT_OUT) return node->instance.out_count;
    return node->instance.arg_count;
}

const char *rt_port_name(const struct rt_node *node, unsigned index)
{
    return index < rt_fields(node) ? rt_field(node, index).name : NULL;
}

void rt_node_info(const struct rt_node *node, const struct rt_state *state,
                  char *buffer, size_t size)
{
    if (buffer && size) {
        buffer[0] = '\0';
        if (node->kind->info) {
            node->kind->info(node, state, buffer, size);
        }
    }
}

int rt_field_find(const struct rt_node *node, enum rt_dir dir, const char *name)
{
    for (unsigned i = 0; i < rt_fields(node); i++) {
        struct rt_field f = rt_field(node, i);
        if (f.dir == dir && !strcmp(f.name, name)) {
            return i;
        }
    }
    return -1;
}

int rt_field_path_find(const struct rt_config *cfg, const char *path,
                       unsigned *node_id, unsigned *field_id)
{
    char candidate[RT_PIN_PATH];
    for (unsigned i = 0; i < cfg->node_count; i++) {
        const struct rt_node *node = &cfg->nodes[i];
        for (unsigned j = 0; j < rt_fields(node); j++) {
            struct rt_field field = rt_field(node, j);
            int length;
            if (field.dir == RT_ARG) {
                length = snprintf(candidate, sizeof(candidate), "%s.%s", node->path, field.name);
            } else {
                length = snprintf(candidate, sizeof(candidate), "%s.%s.%s", node->path,
                                  field.dir == RT_IN ? "in" : "out", field.name);
            }
            if (length >= 0 && (size_t)length < sizeof(candidate) && !strcmp(candidate, path)) {
                *node_id = i;
                *field_id = j;
                return 0;
            }
        }
    }
    return -1;
}

int64_t rt_parameter(const struct rt_node *node, unsigned index)
{
    return rt_number(&node->params[index], rt_field(node, index).type);
}

struct rt_node *rt_next_node(const struct rt_node *node)
{
    return node->next < draft.node_count ? &draft.nodes[node->next] : NULL;
}

struct rt_io_view rt_io_get(const struct rt_node *node, const struct rt_state *state,
                            unsigned index)
{
    struct rt_field field = rt_field(node, index);
    union rt_value *value = state->map.ports[index];
    void *typed = NULL;
    if (value) {
        switch (field.type) {
        case RT_BOOL: typed = &value->boolean; break;
        case RT_U16: typed = &value->u16; break;
        case RT_U32: typed = &value->u32; break;
        case RT_I32: typed = &value->i32; break;
        }
    }
    return (struct rt_io_view){typed, field.type, field.dir};
}

void *rt_typed_io(const struct rt_node *node, const struct rt_state *state,
                  unsigned index, enum rt_dir dir, enum rt_type type)
{
    struct rt_io_view io = rt_io_get(node, state, index);
    return io.value && io.dir == dir && io.type == type ? io.value : NULL;
}

int64_t rt_number(const void *value, enum rt_type type)
{
    switch (type) {
    case RT_BOOL: return *(const bool *)value;
    case RT_U16: return *(const uint16_t *)value;
    case RT_U32: return *(const uint32_t *)value;
    case RT_I32: return *(const int32_t *)value;
    }
    return 0;
}

struct rt_reading rt_read_value(const struct rt_node *node, const struct rt_state *state,
                                unsigned index)
{
    struct rt_io_view io = rt_io_get(node, state, index);
    return (struct rt_reading){io.value ? rt_number(io.value, io.type) : 0, io.value != NULL};
}

void rt_set_value(void *value, enum rt_type type, int64_t number)
{
    switch (type) {
    case RT_BOOL: *(bool *)value = number != 0; break;
    case RT_U16: *(uint16_t *)value = number; break;
    case RT_U32: *(uint32_t *)value = number; break;
    case RT_I32: *(int32_t *)value = number; break;
    }
}

static int parent_index(const struct rt_config *cfg, const char *path)
{
    char parent[RT_PATH];
    const char *sep = strrchr(path, '/');
    if (!sep) {
        return -1;
    }
    size_t len = sep - path;
    memcpy(parent, path, len);
    parent[len] = '\0';
    return rt_find(cfg, parent);
}

static int resolve(const struct rt_config *cfg, const char *text, enum rt_dir dir,
                   int child, const char **name)
{
    const char *dot = strchr(text, '.');
    if (!dot || strncmp(dot, dir == RT_IN ? ".in." : ".out.", dir == RT_IN ? 4 : 5)) {
        return -1;
    }
    *name = dot + (dir == RT_IN ? 4 : 5);
    size_t length = dot - text;
    if (!length || length >= RT_PATH || !**name) {
        return -1;
    }
    char path[RT_PATH];
    memcpy(path, text, length);
    path[length] = '\0';
    if (!strcmp(path, "parent") && child >= 0) {
        return parent_index(cfg, cfg->nodes[child].path);
    }
    return rt_find(cfg, path);
}

/* Exact scalar match, or a leaf below a named record. */
static const char *suffix(const char *leaf, const char *port)
{
    size_t len = strlen(port);
    if (strncmp(leaf, port, len) || (leaf[len] && leaf[len] != '.')) {
        return NULL;
    }
    return leaf + len;
}

static const char *add_link(const struct rt_config *cfg, struct rt_schedule *schedule,
                            const struct rt_link *link)
{
    const char *src_port, *dst_port;
    int dst = resolve(cfg, link->target, RT_IN, -1, &dst_port);
    if (dst < 0) {
        return "Unknown input endpoint";
    }
    int src = resolve(cfg, link->source, RT_OUT, dst, &src_port);
    if (src < 0) {
        return "Unknown output endpoint";
    }

    const struct rt_node *source = &cfg->nodes[src];
    const struct rt_node *target = &cfg->nodes[dst];
    unsigned source_count = 0, target_count = 0;
    for (unsigned i = 0; i < rt_fields(target); i++) {
        struct rt_field f = rt_field(target, i);
        target_count += f.dir == RT_IN && suffix(f.name, dst_port) != NULL;
    }
    for (unsigned i = 0; i < rt_fields(source); i++) {
        struct rt_field f = rt_field(source, i);
        const char *tail = suffix(f.name, src_port);
        if (f.dir != RT_OUT || !tail) {
            continue;
        }
        char target_name[RT_PIN_PATH];
        int len = snprintf(target_name, sizeof(target_name), "%s%s", dst_port, tail);
        if (len < 0 || len >= sizeof(target_name)) {
            return "Input endpoint too long";
        }
        int j = rt_field_find(target, RT_IN, target_name);
        if (j < 0 || rt_field(target, j).type != f.type) {
            return "Incompatible port type or record shape";
        }
        for (unsigned e = 0; e < schedule->edge_count; e++) {
            if (schedule->edges[e].dst_node == dst && schedule->edges[e].dst_field == j) {
                return "Input already connected";
            }
        }
        if (schedule->edge_count == RT_EDGES) {
            return "Too many leaf links";
        }
        schedule->edges[schedule->edge_count++] = (struct rt_edge){src, dst, i, j};
        source_count++;
    }
    if (!source_count || source_count != target_count) {
        return "Incompatible port type or record shape";
    }
    return NULL;
}

const char *rt_validate(const struct rt_config *cfg, struct rt_schedule *schedule)
{
    memset(schedule, 0, sizeof(*schedule));
    unsigned signal_count = 0;
    for (unsigned i = 0; i < cfg->node_count; i++) {
        const struct rt_node *node = &cfg->nodes[i];
        const char *slash = strchr(node->path, '/');
        if (slash) {
            if (strchr(slash + 1, '/')) {
                return "Only one parent level is supported";
            }
            int parent = parent_index(cfg, node->path);
            if (parent < 0) {
                return "Missing parent object";
            }
        }
        for (unsigned j = 0; j < rt_fields(node); j++) {
            if (rt_field(node, j).dir == RT_OUT) {
                if (signal_count == RT_VALUES) {
                    return "Too many output signals";
                }
                signal_count++;
            }
        }
    }
    for (unsigned i = 0; i < cfg->server_count; i++) {
        const struct rt_server *server = &cfg->servers[i];
        if (server->channel_index >= rt_channel_count()) {
            return "Modbus server requires a valid channel index";
        }
        if (!server->slave_id || server->slave_id > 247) {
            return "Invalid Modbus slave ID";
        }
        for (unsigned j = 0; j < i; j++) {
            if (server->channel_index == cfg->servers[j].channel_index) {
                return "Channel already belongs to another Modbus server";
            }
        }
    }
    for (unsigned i = 0; i < cfg->link_count; i++) {
        const char *error = add_link(cfg, schedule, &cfg->links[i]);
        if (error) {
            return error;
        }
    }
    return rt_mb_validate(cfg);
}

static bool direct_child(const char *parent, const char *child)
{
    size_t length = strlen(parent);
    return !strncmp(child, parent, length) && child[length] == '/'
        && !strchr(child + length + 1, '/');
}

static void build_children(struct rt_config *cfg)
{
    for (unsigned i = 0; i < cfg->node_count; i++) {
        cfg->nodes[i].next = RT_NO_NODE;
    }
    for (unsigned i = 0; i < cfg->node_count; i++) {
        uint8_t last = RT_NO_NODE;
        for (unsigned j = 0; j < cfg->node_count; j++) {
            if (i == j || !direct_child(cfg->nodes[i].path, cfg->nodes[j].path)) {
                continue;
            }
            if (last == RT_NO_NODE) {
                cfg->nodes[i].next = j;
            } else {
                cfg->nodes[last].next = j;
            }
            last = j;
        }
    }
}

static void runtime_buffers_free(void)
{
    free(runtime.states);
    free(runtime.map_pool);
    free(runtime.values);
    free(runtime.data_pool);
    free(runtime.mb_fields);
    runtime.states = NULL;
    runtime.state_count = 0;
    runtime.map_pool = NULL;
    runtime.values = NULL;
    runtime.data_pool = NULL;
    runtime.mb_fields = NULL;
    runtime.mb_field_count = 0;
}

const char *rt_apply(void)
{
    const struct rt_config *cfg = &draft;
    struct rt_schedule schedule;
    const char *error = rt_validate(cfg, &schedule);
    if (error) {
        return error;
    }
    unsigned value_count = 0;
    unsigned field_count = 0;
    size_t data_size = 0;
    for (unsigned i = 0; i < draft.node_count; i++) {
        const struct rt_node *node = &draft.nodes[i];
        field_count += rt_fields(node);
        for (unsigned j = 0; j < rt_fields(node); j++) {
            if (rt_field(node, j).dir == RT_OUT) {
                value_count++;
            }
        }
        data_size += ROUND_UP(node->kind->data_size, sizeof(void *));
    }
    rt_modules_stop();
    runtime.active = false;
    runtime.ticks = 0;
    runtime.flags = 0;
    runtime.arg_changed = true;
    runtime_buffers_free();
    if (value_count > RT_VALUES) {
        return rt_status_text(RT_NO_MEMORY);
    }
    if (draft.node_count) {
        runtime.states = calloc(draft.node_count, sizeof(*runtime.states));
        if (!runtime.states) {
            return "Out of memory";
        }
        runtime.state_count = draft.node_count;
    }
    if (field_count) {
        runtime.map_pool = calloc(field_count, sizeof(*runtime.map_pool));
        if (!runtime.map_pool) {
            return "Out of memory";
        }
    }
    if (value_count) {
        runtime.values = calloc(value_count, sizeof(*runtime.values));
        if (!runtime.values) {
            return "Out of memory";
        }
    }
    if (data_size) {
        runtime.data_pool = calloc(1, data_size);
        if (!runtime.data_pool) {
            return "Out of memory";
        }
    }
    const char *modbus_error = rt_mb_build(&draft);
    if (modbus_error) {
        return modbus_error;
    }
    unsigned value = 0;
    unsigned map_offset = 0;
    size_t data_used = 0;
    for (unsigned i = 0; i < draft.node_count; i++) {
        struct rt_state *state = &runtime.states[i];
        struct rt_node *node = &draft.nodes[i];
        state->map.ports = runtime.map_pool + map_offset;
        map_offset += rt_fields(node);
        size_t node_data = ROUND_UP(node->kind->data_size, sizeof(void *));
        node->instance_data = node_data ? runtime.data_pool + data_used : NULL;
        data_used += node_data;
        for (unsigned j = 0; j < rt_fields(node); j++) {
            if (rt_field(node, j).dir == RT_OUT) {
                state->map.ports[j] = &runtime.values[value++];
            }
        }
    }
    for (unsigned i = 0; i < schedule.edge_count; i++) {
        const struct rt_edge *edge = &schedule.edges[i];
        runtime.states[edge->dst_node].map.ports[edge->dst_field] =
            runtime.states[edge->src_node].map.ports[edge->src_field];
    }
    build_children(&draft);
    for (unsigned i = 0; i < draft.node_count; i++) {
        struct rt_node *node = &draft.nodes[i];
        enum rt_status status = node->kind->init
            ? node->kind->init(node, &runtime.states[i], &runtime) : RT_OK;
        if (status != RT_OK) {
            return rt_status_text(status);
        }
    }
    runtime.active = true;
    return NULL;
}

static uint8_t due_events(uint64_t ticks)
{
    uint64_t ms = ticks * RT_TICK_MS;
    uint8_t flags = 0;
    if (ms && !(ms % 500)) {
        flags |= RT_EVENT_500MS;
    }
    if (ms && !(ms % 1000)) {
        flags |= RT_EVENT_1S;
    }
    if (ms && !(ms % 2000)) {
        flags |= RT_EVENT_2S;
    }
    if (ms && !(ms % 5000)) {
        flags |= RT_EVENT_5S;
    }
    return flags;
}

void rt_modules_stop(void)
{
    for (unsigned i = 0; i < draft.node_count && i < runtime.state_count; i++) {
        const struct rt_node *node = &draft.nodes[i];
        if (node->kind->stop) {
            node->kind->stop((struct rt_node *)node, &runtime.states[i]);
        }
    }
}

enum rt_status rt_tick(void)
{
    if (!runtime.active) {
        return RT_OK;
    }
    runtime.flags = due_events(runtime.ticks);
    for (unsigned i = 0; i < draft.node_count; i++) {
        const struct rt_node *node = &draft.nodes[i];
        enum rt_status status = node->kind->step
            ? node->kind->step(node, &runtime) : RT_OK;
        if (status != RT_OK) {
            runtime.flags = 0;
            runtime.active = false;
            return status;
        }
    }
    runtime.arg_changed = false;
    runtime.ticks++;
    return RT_OK;
}
