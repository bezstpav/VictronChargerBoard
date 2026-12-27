#include "module.h"

enum { ARG_DEFAULT, ARG_MIN, ARG_MAX, OUT_VALUE };

static const struct rt_field bool_fields[] = {
    [ARG_DEFAULT] = PARAM("default", RT_BOOL, 0, 1, 0),
    [ARG_MIN] = PARAM("min", RT_BOOL, 0, 1, 0),
    [ARG_MAX] = PARAM("max", RT_BOOL, 0, 1, 1),
    [OUT_VALUE] = OUTPUT("value", RT_BOOL),
};
static const struct rt_field u16_fields[] = {
    [ARG_DEFAULT] = PARAM("default", RT_U16, 0, UINT16_MAX, 0),
    [ARG_MIN] = PARAM("min", RT_U16, 0, UINT16_MAX, 0),
    [ARG_MAX] = PARAM("max", RT_U16, 0, UINT16_MAX, UINT16_MAX),
    [OUT_VALUE] = OUTPUT("value", RT_U16),
};
static const struct rt_field u32_fields[] = {
    [ARG_DEFAULT] = PARAM("default", RT_U32, 0, UINT32_MAX, 0),
    [ARG_MIN] = PARAM("min", RT_U32, 0, UINT32_MAX, 0),
    [ARG_MAX] = PARAM("max", RT_U32, 0, UINT32_MAX, UINT32_MAX),
    [OUT_VALUE] = OUTPUT("value", RT_U32),
};
static const struct rt_field i32_fields[] = {
    [ARG_DEFAULT] = PARAM("default", RT_I32, INT32_MIN, INT32_MAX, 0),
    [ARG_MIN] = PARAM("min", RT_I32, INT32_MIN, INT32_MAX, INT32_MIN),
    [ARG_MAX] = PARAM("max", RT_I32, INT32_MIN, INT32_MAX, INT32_MAX),
    [OUT_VALUE] = OUTPUT("value", RT_I32),
};

static enum rt_status init(struct rt_node *node, struct rt_state *state,
                           struct rt_runtime *runtime)
{
    ARG_UNUSED(runtime);
    enum rt_type type = node->kind->fields[ARG_DEFAULT].type;
    if (type != node->kind->fields[OUT_VALUE].type) {
        return RT_INVALID_MAPPING;
    }
    void *out = rt_typed_io(node, state, OUT_VALUE, RT_OUT, type);
    if (!out) {
        return RT_INVALID_MAPPING;
    }
    int64_t min = rt_parameter(node, ARG_MIN);
    int64_t max = rt_parameter(node, ARG_MAX);
    if (min > max) {
        return RT_INVALID_DATA;
    }
    int64_t value = CLAMP(rt_parameter(node, ARG_DEFAULT), min, max);
    rt_set_value(out, type, value);
    return RT_OK;
}

#define VALUE_MODULE(symbol, label, field_set) \
    const struct rt_kind symbol = { \
        .name = label, \
        .fields = field_set, .field_count = ARRAY_SIZE(field_set), \
        .init = init, \
    }

VALUE_MODULE(module_modbus_value_bool, "modbus_value_bool", bool_fields);
VALUE_MODULE(module_modbus_value_u16, "modbus_value_u16", u16_fields);
VALUE_MODULE(module_modbus_value_u32, "modbus_value_u32", u32_fields);
VALUE_MODULE(module_modbus_value_i32, "modbus_value_i32", i32_fields);
