#include "module.h"

enum {
    OUT_ENABLE,
    OUT_TARGET_U,
    OUT_TARGET_I,
    PARAM_MAX_U,
    PARAM_MAX_I,
};

static const struct rt_field fields[] = {
    [OUT_ENABLE] = OUTPUT("enable", RT_BOOL),
    [OUT_TARGET_U] = OUTPUT("target_u_mV", RT_U32),
    [OUT_TARGET_I] = OUTPUT("target_i_mA", RT_U32),
    [PARAM_MAX_U] = PARAM("max_u_mV", RT_U32, 0, UINT32_MAX, 52400),
    [PARAM_MAX_I] = PARAM("max_i_mA", RT_U32, 0, UINT32_MAX, 60000),
};

static enum rt_status init(struct rt_node *node, struct rt_state *state,
                           struct rt_runtime *runtime)
{
    ARG_UNUSED(runtime);
    struct rt_dynamic_charger_data *data = node->instance_data;
    data->enable = rt_typed_io(node, state, OUT_ENABLE, RT_OUT, RT_BOOL);
    data->target_u = rt_typed_io(node, state, OUT_TARGET_U, RT_OUT, RT_U32);
    data->target_i = rt_typed_io(node, state, OUT_TARGET_I, RT_OUT, RT_U32);
    return data->enable && data->target_u && data->target_i
        ? RT_OK : RT_INVALID_MAPPING;
}

static enum rt_status set_target(struct rt_node *node,
                                 const struct rt_runtime *runtime,
                                 bool enable, uint32_t *target_u, uint32_t *target_i)
{
    ARG_UNUSED(runtime);
    struct rt_dynamic_charger_data *data = node->instance_data;
    uint32_t u = MIN(*target_u, rt_parameter(node, PARAM_MAX_U));
    uint32_t i = MIN(*target_i, rt_parameter(node, PARAM_MAX_I));
    *data->enable = enable && u > 0 && i > 0;
    *data->target_u = u;
    *data->target_i = i;
    *target_u = u;
    *target_i = i;
    return RT_OK;
}

static const struct rt_charger_ops ops = {
    .set_target = set_target,
};

const struct rt_kind module_charger_dynamic = {
    .name = "charger_dynamic",
    .fields = fields, .field_count = ARRAY_SIZE(fields),
    .data_size = sizeof(struct rt_dynamic_charger_data), .init = init, .charger = &ops,
};
