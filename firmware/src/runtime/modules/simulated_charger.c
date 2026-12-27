#include "module.h"

enum {
    IN_CURRENT_REQUEST_MA,
    IN_VOLTAGE_LIMIT_MV,
    IN_CURRENT_SETPOINT_MA,
    IN_VOLTAGE_SETPOINT_MV,
    OUT_CURRENT_MA,
    OUT_VOLTAGE_MV,
};

static const struct rt_field fields[] = {
    [IN_CURRENT_REQUEST_MA] = INPUT("current_request_mA", RT_U32),
    [IN_VOLTAGE_LIMIT_MV] = INPUT("voltage_limit_mV", RT_U32),
    [IN_CURRENT_SETPOINT_MA] = INPUT("current_setpoint_mA", RT_U32),
    [IN_VOLTAGE_SETPOINT_MV] = INPUT("voltage_setpoint_mV", RT_U32),
    [OUT_CURRENT_MA] = OUTPUT("current_mA", RT_I32),
    [OUT_VOLTAGE_MV] = OUTPUT("voltage_mV", RT_U32),
};

static enum rt_status init(struct rt_node *node, struct rt_state *state,
                           struct rt_runtime *runtime)
{
    ARG_UNUSED(runtime);
    struct rt_charger_data *data = node->instance_data;
    data->request = rt_typed_io(node, state, IN_CURRENT_REQUEST_MA, RT_IN, RT_U32);
    data->voltage_limit = rt_typed_io(node, state, IN_VOLTAGE_LIMIT_MV, RT_IN, RT_U32);
    data->current_setpoint = rt_typed_io(node, state, IN_CURRENT_SETPOINT_MA, RT_IN, RT_U32);
    data->voltage_setpoint = rt_typed_io(node, state, IN_VOLTAGE_SETPOINT_MV, RT_IN, RT_U32);
    data->current = rt_typed_io(node, state, OUT_CURRENT_MA, RT_OUT, RT_I32);
    data->voltage = rt_typed_io(node, state, OUT_VOLTAGE_MV, RT_OUT, RT_U32);
    data->current_mA = 0;
    data->voltage_mV = 0;
    if (!data->request || !data->voltage_limit
        || !data->current_setpoint || !data->voltage_setpoint) {
        return RT_INVALID_MAPPING;
    }
    return RT_OK;
}

static enum rt_status step(const struct rt_node *node, struct rt_runtime *runtime)
{
    ARG_UNUSED(runtime);
    struct rt_charger_data *data = node->instance_data;
    int64_t voltage = MIN(*data->voltage_setpoint, *data->voltage_limit);
    data->voltage_mV = voltage;
    data->current_mA = voltage > 0
        ? MIN(*data->request, *data->current_setpoint) : 0;
    *data->current = data->current_mA;
    *data->voltage = data->voltage_mV;
    return RT_OK;
}

MODULE(module_simulated_charger, "simulated_charger", struct rt_charger_data, init, step);
