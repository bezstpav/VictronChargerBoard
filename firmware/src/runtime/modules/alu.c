#include "module.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ALU_MIN, ALU_MAX, ALU_SUM, ALU_AND, ALU_OR, ALU_XOR };

static const char *const op_names[] = {
    [ALU_MIN] = "min", [ALU_MAX] = "max", [ALU_SUM] = "sum",
    [ALU_AND] = "and", [ALU_OR] = "or", [ALU_XOR] = "xor",
};

struct alu_data {
    uint8_t op;
    uint8_t count;
    enum rt_type type;
    const void **inputs;
    void *output;
};

static char *copy_name(const char *text)
{
    size_t length = strlen(text) + 1;
    char *copy = malloc(length);
    if (copy) {
        memcpy(copy, text, length);
    }
    return copy;
}

static enum rt_status create(struct rt_node *node, size_t argc, char **argv)
{
    if (argc < 2 || argc > 3) {
        return RT_INVALID_DATA;
    }
    uint8_t op;
    for (op = 0; op < ARRAY_SIZE(op_names); op++) {
        if (!strcmp(argv[0], op_names[op])) {
            break;
        }
    }
    if (op == ARRAY_SIZE(op_names)) {
        return RT_INVALID_DATA;
    }

    int64_t count_value;
    if (!rt_parse_value(RT_U16, argv[1], &count_value)
        || count_value < 1 || count_value > 32) {
        return RT_INVALID_DATA;
    }
    uint8_t count = count_value;
    enum rt_type type = (op == ALU_AND || op == ALU_OR || op == ALU_XOR)
        ? RT_BOOL : RT_U32;
    if (argc == 3 && !rt_parse_type(argv[2], &type)) {
        return RT_INVALID_DATA;
    }
    struct rt_field *fields = calloc(count + 1, sizeof(*fields));
    if (!fields) {
        return RT_NO_MEMORY;
    }
    for (unsigned i = 0; i < count; i++) {
        char name[RT_NAME];
        snprintf(name, sizeof(name), "%u", i);
        fields[i].name = copy_name(name);
        fields[i].dir = RT_IN;
        fields[i].type = type;
        if (!fields[i].name) {
            for (unsigned j = 0; j < i; j++) free((void *)fields[j].name);
            free(fields);
            return RT_NO_MEMORY;
        }
    }
    fields[count].name = copy_name("value");
    fields[count].dir = RT_OUT;
    fields[count].type = type;
    if (!fields[count].name) {
        for (unsigned i = 0; i <= count; i++) free((void *)fields[i].name);
        free(fields);
        return RT_NO_MEMORY;
    }
    node->instance.fields = fields;
    node->instance.field_count = count + 1;
    node->instance.fields_owned = true;

    struct alu_data *data = malloc(sizeof(*data));
    if (!data) {
        return RT_NO_MEMORY;
    }
    memset(data, 0, sizeof(*data));
    data->op = op;
    data->count = count;
    data->type = type;
    node->create_data = data;
    return RT_OK;
}

static enum rt_status init(struct rt_node *node, struct rt_state *state,
                           struct rt_runtime *runtime)
{
    ARG_UNUSED(runtime);
    struct alu_data *data = node->create_data;
    data->inputs = calloc(data->count, sizeof(*data->inputs));
    if (!data->inputs) {
        return RT_NO_MEMORY;
    }
    for (unsigned i = 0; i < data->count; i++) {
        data->inputs[i] = rt_typed_io(node, state, i, RT_IN, data->type);
        if (!data->inputs[i]) {
            return RT_INVALID_MAPPING;
        }
    }
    data->output = rt_typed_io(node, state, data->count, RT_OUT, data->type);
    return data->output ? RT_OK : RT_INVALID_MAPPING;
}

static enum rt_status step(const struct rt_node *node, struct rt_runtime *runtime)
{
    ARG_UNUSED(runtime);
    struct alu_data *data = node->create_data;
    int64_t result = rt_number(data->inputs[0], data->type);
    for (unsigned i = 1; i < data->count; i++) {
        int64_t value = rt_number(data->inputs[i], data->type);
        switch (data->op) {
        case ALU_MIN: result = MIN(result, value); break;
        case ALU_MAX: result = MAX(result, value); break;
        case ALU_SUM: result += value; break;
        case ALU_AND:
            result = data->type == RT_BOOL ? (result != 0) && (value != 0)
                                           : result & value;
            break;
        case ALU_OR:
            result = data->type == RT_BOOL ? (result != 0) || (value != 0)
                                           : result | value;
            break;
        case ALU_XOR:
            result = data->type == RT_BOOL ? (result != 0) != (value != 0)
                                           : result ^ value;
            break;
        }
    }
    rt_set_value(data->output, data->type, result);
    return RT_OK;
}

static void destroy(struct rt_node *node)
{
    struct alu_data *data = node->create_data;
    if (data) {
        free((void *)data->inputs);
        free(data);
        node->create_data = NULL;
    }
}

static void info(const struct rt_node *node, const struct rt_state *state,
                 char *buffer, size_t size)
{
    struct alu_data *data = node->create_data;
    if (!data) {
        return;
    }
    struct rt_io_view io = rt_io_get(node, state, data->count);
    int64_t value = io.value ? rt_number(io.value, io.type) : 0;
    snprintf(buffer, size, "op=%s n=%u type=%s value=%lld",
             op_names[data->op], data->count, rt_type_name(data->type),
             (long long)value);
}

const struct rt_kind module_alu = {
    .name = "alu",
    .create = create, .init = init, .step = step,
    .destroy = destroy, .info = info,
};
