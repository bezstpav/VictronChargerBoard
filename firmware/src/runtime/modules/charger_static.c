#include "module.h"

#define CV_TOLERANCE_MV 100U

enum {
    IN_FEEDBACK_U,
    IN_FEEDBACK_I,
    OUT_ENABLE,
    PARAM_MAX_U,
    PARAM_MAX_I,
    PARAM_DELAYED_ON,
};

static const struct rt_field fields[] = {
    [IN_FEEDBACK_U] = INPUT("feedback_u_mV", RT_U32),
    [IN_FEEDBACK_I] = INPUT("feedback_i_mA", RT_I32),
    [OUT_ENABLE] = OUTPUT("enable", RT_BOOL),
    [PARAM_MAX_U] = PARAM("max_u_mV", RT_U32, 0, UINT32_MAX, 52400),
    [PARAM_MAX_I] = PARAM("max_i_mA", RT_U32, 0, UINT32_MAX, 60000),
    [PARAM_DELAYED_ON] = PARAM("delayed_on", RT_U32, 0, UINT32_MAX, 0),
};

static enum rt_status init(struct rt_node *node, struct rt_state *state,
                           struct rt_runtime *runtime)
{
    ARG_UNUSED(runtime);
    struct rt_static_charger_data *data = node->instance_data;
    data->feedback_u = rt_typed_io(node, state, IN_FEEDBACK_U, RT_IN, RT_U32);
    data->feedback_i = rt_typed_io(node, state, IN_FEEDBACK_I, RT_IN, RT_I32);
    data->enable = rt_typed_io(node, state, OUT_ENABLE, RT_OUT, RT_BOOL);
    return data->feedback_u && data->feedback_i && data->enable
        ? RT_OK : RT_INVALID_MAPPING;
}

static enum rt_status set_target(struct rt_node *node,
                                 const struct rt_runtime *runtime,
                                 bool enable, uint32_t *target_u, uint32_t *target_i)
{
    struct rt_static_charger_data *data = node->instance_data;
    bool requested = enable && *target_u > 0 && *target_i > 0;
    if (!requested) {
        data->waiting = false;
        data->mode_cv = false;
        data->limit_u = 0;
        data->limit_i = 0;
        *data->enable = false;
        *target_u = 0;
        *target_i = 0;
        return RT_OK;
    }
    if (!data->waiting) {
        data->waiting = true;
        data->request_since = runtime->ticks;
    }

    uint32_t max_u = rt_parameter(node, PARAM_MAX_U);
    uint32_t max_i = rt_parameter(node, PARAM_MAX_I);
    uint32_t threshold = max_u > CV_TOLERANCE_MV ? max_u - CV_TOLERANCE_MV : max_u;
    data->mode_cv = *data->feedback_u >= threshold;
    data->limit_u = max_u;
    data->limit_i = data->mode_cv
        ? MIN((uint32_t)MAX(*data->feedback_i, 0), max_i) : max_i;

    uint64_t elapsed_ms = (runtime->ticks - data->request_since) * RT_TICK_MS;
    bool on = elapsed_ms >= rt_parameter(node, PARAM_DELAYED_ON) * 1000U;
    *data->enable = on;
    *target_u = on ? MIN(*target_u, data->limit_u) : 0;
    *target_i = on ? MIN(*target_i, data->limit_i) : 0;
    return RT_OK;
}

static const struct rt_charger_ops ops = {
    .set_target = set_target,
};

const struct rt_kind module_charger_static = {
    .name = "charger_static",
    .fields = fields, .field_count = ARRAY_SIZE(fields),
    .data_size = sizeof(struct rt_static_charger_data), .init = init, .charger = &ops,
};
