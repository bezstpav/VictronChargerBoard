#include "module.h"

enum { A, VALUE, PARAM_MIN, PARAM_MAX };

static const struct rt_field fields[] = {
    [A] = INPUT("value", RT_U32),
    [VALUE] = OUTPUT("value", RT_U32),
    [PARAM_MIN] = PARAM("min", RT_U32, 0, UINT32_MAX, 0),
    [PARAM_MAX] = PARAM("max", RT_U32, 0, UINT32_MAX, UINT32_MAX),
};

static enum rt_status init(struct rt_node *node, struct rt_state *state,
                           struct rt_runtime *runtime)
{
    ARG_UNUSED(runtime);
    struct rt_math_data *data = node->instance_data;
    data->a = rt_typed_io(node, state, A, RT_IN, RT_U32);
    data->value = rt_typed_io(node, state, VALUE, RT_OUT, RT_U32);
    return data->a && data->value ? RT_OK : RT_INVALID_MAPPING;
}

static enum rt_status step(const struct rt_node *node, struct rt_runtime *runtime)
{
    ARG_UNUSED(runtime);
    struct rt_math_data *data = node->instance_data;
    int64_t low = rt_parameter(node, PARAM_MIN);
    int64_t high = rt_parameter(node, PARAM_MAX);
    if (low > high) {
        return RT_INVALID_DATA;
    }
    *data->value = CLAMP(*data->a, low, high);
    return RT_OK;
}

MODULE(module_clamp, "clamp", struct rt_math_data, init, step);
