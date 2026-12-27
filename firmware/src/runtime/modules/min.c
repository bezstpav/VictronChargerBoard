#include "module.h"

enum { A, B, VALUE };

static const struct rt_field fields[] = {
    [A] = INPUT("a", RT_U32),
    [B] = INPUT("b", RT_U32),
    [VALUE] = OUTPUT("value", RT_U32),
};

static enum rt_status init(struct rt_node *node, struct rt_state *state,
                           struct rt_runtime *runtime)
{
    ARG_UNUSED(runtime);
    struct rt_math_data *data = node->instance_data;
    data->a = rt_typed_io(node, state, A, RT_IN, RT_U32);
    data->b = rt_typed_io(node, state, B, RT_IN, RT_U32);
    data->value = rt_typed_io(node, state, VALUE, RT_OUT, RT_U32);
    return data->a && data->b ? RT_OK : RT_INVALID_MAPPING;
}

static enum rt_status step(const struct rt_node *node, struct rt_runtime *runtime)
{
    ARG_UNUSED(runtime);
    struct rt_math_data *data = node->instance_data;
    *data->value = MIN(*data->a, *data->b);
    return RT_OK;
}

MODULE(module_min, "min", struct rt_math_data, init, step);
