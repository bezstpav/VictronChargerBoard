#include "module.h"

#include "../../vedirect_demo.h"

enum {
    IN_TELEMETRY_CURRENT_MA,
    IN_TELEMETRY_VOLTAGE_MV,
    IN_TELEMETRY_VALID,
    IN_APPLIED_CURRENT_LIMIT_MA,
    IN_APPLIED_VOLTAGE_LIMIT_MV,
    OUT_DVCC_CURRENT_LIMIT_MA,
    OUT_DVCC_VOLTAGE_LIMIT_MV,
};

static const struct rt_field fields[] = {
    [IN_TELEMETRY_CURRENT_MA] = INPUT("telemetry.current_mA", RT_I32),
    [IN_TELEMETRY_VOLTAGE_MV] = INPUT("telemetry.voltage_mV", RT_U32),
    [IN_TELEMETRY_VALID] = INPUT("telemetry.valid", RT_BOOL),
    [IN_APPLIED_CURRENT_LIMIT_MA] = INPUT("applied_current_limit_mA", RT_U32),
    [IN_APPLIED_VOLTAGE_LIMIT_MV] = INPUT("applied_voltage_limit_mV", RT_U32),
    [OUT_DVCC_CURRENT_LIMIT_MA] = OUTPUT("dvcc_current_limit_mA", RT_U32),
    [OUT_DVCC_VOLTAGE_LIMIT_MV] = OUTPUT("dvcc_voltage_limit_mV", RT_U32),
};

static enum rt_status init(struct rt_node *node, struct rt_state *state,
                           struct rt_runtime *runtime)
{
    ARG_UNUSED(runtime);
    struct rt_mppt_data *data = node->instance_data;
    data->current = rt_typed_io(node, state, IN_TELEMETRY_CURRENT_MA, RT_IN, RT_I32);
    data->voltage = rt_typed_io(node, state, IN_TELEMETRY_VOLTAGE_MV, RT_IN, RT_U32);
    data->valid = rt_typed_io(node, state, IN_TELEMETRY_VALID, RT_IN, RT_BOOL);
    data->current_limit = rt_typed_io(node, state, IN_APPLIED_CURRENT_LIMIT_MA, RT_IN, RT_U32);
    data->voltage_limit = rt_typed_io(node, state, IN_APPLIED_VOLTAGE_LIMIT_MV, RT_IN, RT_U32);
    data->dvcc_current = rt_typed_io(node, state, OUT_DVCC_CURRENT_LIMIT_MA, RT_OUT, RT_U32);
    data->dvcc_voltage = rt_typed_io(node, state, OUT_DVCC_VOLTAGE_LIMIT_MV, RT_OUT, RT_U32);
    if (!data->current || !data->voltage || !data->valid
        || !data->current_limit || !data->voltage_limit) {
        return RT_INVALID_MAPPING;
    }
    return RT_OK;
}

static enum rt_status step(const struct rt_node *node, struct rt_runtime *runtime)
{
    ARG_UNUSED(runtime);
    struct rt_mppt_data *data = node->instance_data;
    bool usable = *data->valid;
    vedirect_demo_snapshot(usable ? MAX(0, *data->current) : 0,
                           usable ? *data->voltage : 0, usable,
                           *data->current_limit, *data->voltage_limit);
    vedirect_demo_control_limits(data->dvcc_current, data->dvcc_voltage);
    return RT_OK;
}

MODULE(module_virtual_mppt, "virtual_mppt", struct rt_mppt_data, init, step);
