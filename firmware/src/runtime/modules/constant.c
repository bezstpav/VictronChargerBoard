#include "module.h"

enum { ARG_VALUE, OUT_VALUE };

static const struct rt_field bool_fields[] = {
    [ARG_VALUE] = PARAM("value", RT_BOOL, 0, 1, 0),
    [OUT_VALUE] = OUTPUT("value", RT_BOOL),
};
static const struct rt_field u16_fields[] = {
    [ARG_VALUE] = PARAM("value", RT_U16, 0, UINT16_MAX, 0),
    [OUT_VALUE] = OUTPUT("value", RT_U16),
};
static const struct rt_field u32_fields[] = {
    [ARG_VALUE] = PARAM("value", RT_U32, 0, UINT32_MAX, 0),
    [OUT_VALUE] = OUTPUT("value", RT_U32),
};
static const struct rt_field i32_fields[] = {
    [ARG_VALUE] = PARAM("value", RT_I32, INT32_MIN, INT32_MAX, 0),
    [OUT_VALUE] = OUTPUT("value", RT_I32),
};

struct rt_const_data {
    void *out;
};

static enum rt_status init(struct rt_node *node, struct rt_state *state,
                           struct rt_runtime *runtime)
{
    ARG_UNUSED(runtime);
    enum rt_type type = node->kind->fields[ARG_VALUE].type;
    if (type != node->kind->fields[OUT_VALUE].type) {
        return RT_INVALID_MAPPING;
    }
    struct rt_const_data *data = node->instance_data;
    data->out = rt_typed_io(node, state, OUT_VALUE, RT_OUT, type);
    return data->out ? RT_OK : RT_INVALID_MAPPING;
}

static enum rt_status step(const struct rt_node *node, struct rt_runtime *runtime)
{
    if (runtime->arg_changed) {
        struct rt_const_data *data = node->instance_data;
        enum rt_type type = node->kind->fields[ARG_VALUE].type;
        rt_set_value(data->out, type, rt_parameter(node, ARG_VALUE));
    }
    return RT_OK;
}

#define CONST_MODULE(symbol, label, field_set) \
    const struct rt_kind symbol = { \
        .name = label, \
        .fields = field_set, .field_count = ARRAY_SIZE(field_set), \
        .data_size = sizeof(struct rt_const_data), .init = init, .step = step, \
    }

CONST_MODULE(module_const_bool, "const_bool", bool_fields);
CONST_MODULE(module_const_u16, "const_u16", u16_fields);
CONST_MODULE(module_const_u32, "const_u32", u32_fields);
CONST_MODULE(module_const_i32, "const_i32", i32_fields);
