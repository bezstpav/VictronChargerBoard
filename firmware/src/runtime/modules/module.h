#ifndef VCB_MODULE_H
#define VCB_MODULE_H

#include "../runtime.h"
#include <zephyr/sys/util.h>

#define INPUT(key, scalar) \
    {.name = key, .dir = RT_IN, .type = scalar}
#define OUTPUT(key, scalar) \
    {.name = key, .dir = RT_OUT, .type = scalar}
#define PARAM(key, scalar, low, high, def) \
    {.name = key, .dir = RT_ARG, .type = scalar, \
     .min = low, .max = high, .initial = def}

#define MODULE(symbol, label, data_type, init_fn, step_fn) \
    const struct rt_kind symbol = { \
        .name = label, .fields = fields, .field_count = ARRAY_SIZE(fields), \
        .data_size = sizeof(data_type), .init = init_fn, .step = step_fn, \
    }

#endif
