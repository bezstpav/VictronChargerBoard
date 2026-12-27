#include "module.h"

enum {
    IN_ENABLE,
    IN_SETPOINT_U,
    IN_SETPOINT_I,
    OUT_ENABLE,
    OUT_TARGET_U,
    OUT_TARGET_I,
    PARAM_MAX_U,
    PARAM_MAX_I,
    PARAM_RISE_I_MA,
};

static const struct rt_field fields[] = {
    [IN_ENABLE] = INPUT("enable", RT_BOOL),
    [IN_SETPOINT_U] = INPUT("setpoint_u_mV", RT_U32),
    [IN_SETPOINT_I] = INPUT("setpoint_i_mA", RT_U32),
    [OUT_ENABLE] = OUTPUT("enable", RT_BOOL),
    [OUT_TARGET_U] = OUTPUT("target_u_mV", RT_U32),
    [OUT_TARGET_I] = OUTPUT("target_i_mA", RT_U32),
    [PARAM_MAX_U] = PARAM("max_u_mV", RT_U32, 0, UINT32_MAX, 52400),
    [PARAM_MAX_I] = PARAM("max_i_mA", RT_U32, 0, UINT32_MAX, 60000),
    [PARAM_RISE_I_MA] = PARAM("rise_i_ma", RT_U32, 0, UINT32_MAX, 500),
};

static enum rt_status init(struct rt_node *node, struct rt_state *state,
                           struct rt_runtime *runtime)
{
    ARG_UNUSED(runtime);
    struct rt_manager_data *data = node->instance_data;
    data->enable = rt_typed_io(node, state, IN_ENABLE, RT_IN, RT_BOOL);
    data->setpoint_u = rt_typed_io(node, state, IN_SETPOINT_U, RT_IN, RT_U32);
    data->setpoint_i = rt_typed_io(node, state, IN_SETPOINT_I, RT_IN, RT_U32);
    data->out_enable = rt_typed_io(node, state, OUT_ENABLE, RT_OUT, RT_BOOL);
    data->target_u = rt_typed_io(node, state, OUT_TARGET_U, RT_OUT, RT_U32);
    data->target_i = rt_typed_io(node, state, OUT_TARGET_I, RT_OUT, RT_U32);
    return data->enable && data->setpoint_u && data->setpoint_i
        && data->out_enable && data->target_u && data->target_i
        ? RT_OK : RT_INVALID_MAPPING;
}

static enum rt_status step(const struct rt_node *node, struct rt_runtime *runtime)
{
    struct rt_manager_data *data = node->instance_data;
    bool enable = *data->enable;
    uint32_t target_u = enable
        ? MIN(*data->setpoint_u, rt_parameter(node, PARAM_MAX_U)) : 0;
    uint32_t requested_i = enable
        ? MIN(*data->setpoint_i, rt_parameter(node, PARAM_MAX_I)) : 0;
    uint32_t current_i = *data->target_i;
    uint32_t target_i;

    if (!enable || requested_i <= current_i) {
        target_i = requested_i;
    } else {
        uint32_t rise = rt_parameter(node, PARAM_RISE_I_MA);
        if (!rise) {
            target_i = requested_i;
        } else if (runtime->flags & RT_EVENT_1S) {
            target_i = MIN(requested_i, current_i + rise);
        } else {
            target_i = current_i;
        }
    }

    bool out_enable = enable && target_u > 0 && target_i > 0;
    *data->out_enable = out_enable;
    *data->target_u = target_u;
    *data->target_i = target_i;

    uint32_t remaining_i = target_i;
    for (struct rt_node *child = rt_next_node(node); child;
         child = rt_next_node(child)) {
        if (!child->kind->charger) {
            continue;
        }
        uint32_t accepted_u = target_u;
        uint32_t accepted_i = remaining_i;
        enum rt_status status = child->kind->charger->set_target(
            child, runtime, out_enable, &accepted_u, &accepted_i);
        if (status != RT_OK) {
            return status;
        }
        accepted_i = MIN(accepted_i, remaining_i);
        remaining_i -= accepted_i;
    }
    return RT_OK;
}

MODULE(module_charge_manager, "charge_manager", struct rt_manager_data, init, step);
