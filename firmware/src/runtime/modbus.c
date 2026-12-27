#include "modbus.h"

#include <stdlib.h>
#include <zephyr/sys/util.h>

#define FC_READ_HOLDING 3
#define FC_READ_INPUT 4
#define FC_WRITE_SINGLE 6
#define FC_WRITE_MULTIPLE 16

static bool write_fc(uint8_t fc)
{
    return fc == FC_WRITE_SINGLE || fc == FC_WRITE_MULTIPLE;
}

static struct rt_field binding_field(const struct rt_mb_field *binding)
{
    return rt_field(&draft.nodes[binding->node], binding->field);
}

static int find_binding(uint16_t address)
{
    for (unsigned i = 0; i < runtime.mb_field_count; i++) {
        if (runtime.mb_fields[i].address == address) {
            return i;
        }
    }
    return -1;
}

static const char *exposure_endpoint(const struct rt_config *cfg, unsigned index,
                                     unsigned *node, unsigned *field, unsigned *width)
{
    if (rt_field_path_find(cfg, cfg->exposures[index].path, node, field)) {
        return "Unknown exposure path";
    }
    struct rt_field desc = rt_field(&cfg->nodes[*node], *field);
    if (desc.dir == RT_ARG && !strncmp(cfg->nodes[*node].kind->name, "const_", 6)) {
        return "const ARG cannot be exposed";
    }
    *width = rt_words(desc.type);
    if ((uint32_t)cfg->exposures[index].start + *width > 65536U) {
        return "Exposure exceeds address space";
    }
    return NULL;
}

const char *rt_mb_validate(const struct rt_config *cfg)
{
    for (unsigned i = 0; i < cfg->exposure_count; i++) {
        unsigned node, field, width;
        const char *error = exposure_endpoint(cfg, i, &node, &field, &width);
        if (error) {
            return error;
        }
        for (unsigned j = 0; j < i; j++) {
            unsigned other_node, other_field, other_width;
            error = exposure_endpoint(cfg, j, &other_node, &other_field, &other_width);
            if (error) {
                return error;
            }
            uint32_t first = cfg->exposures[i].start;
            uint32_t other = cfg->exposures[j].start;
            if (first < other + other_width && other < first + width) {
                return "Overlapping exposure range";
            }
        }
    }
    return NULL;
}

const char *rt_mb_build(const struct rt_config *cfg)
{
    runtime.mb_field_count = 0;
    for (unsigned i = 0; i < cfg->exposure_count; i++) {
        unsigned node, field, width;
        const char *error = exposure_endpoint(cfg, i, &node, &field, &width);
        if (error) {
            return error;
        }
        struct rt_mb_field *fields = realloc(
            runtime.mb_fields, (runtime.mb_field_count + 1) * sizeof(*fields));
        if (!fields) {
            return "Out of memory";
        }
        runtime.mb_fields = fields;
        runtime.mb_fields[runtime.mb_field_count++] = (struct rt_mb_field){
            .address = cfg->exposures[i].start,
            .node = node,
            .field = field,
        };
    }
    return NULL;
}

int rt_mb_field_address(unsigned node, unsigned field)
{
    for (unsigned i = 0; i < runtime.mb_field_count; i++) {
        if (runtime.mb_fields[i].node == node && runtime.mb_fields[i].field == field) {
            return runtime.mb_fields[i].address;
        }
    }
    return -1;
}

static void encode(enum rt_type type, int64_t value, uint16_t *words)
{
    uint32_t bits = (uint32_t)value;
    if (rt_words(type) == 2) {
        *words++ = bits >> 16;
    }
    *words = bits & UINT16_MAX;
}

static int64_t decode(enum rt_type type, const uint16_t *words)
{
    uint32_t bits = words[0];
    if (rt_words(type) == 2) {
        bits = bits << 16 | words[1];
    }
    return type == RT_I32 ? (int64_t)(int32_t)bits : (int64_t)bits;
}

static enum rt_mb_result read_fields(uint8_t fc, unsigned first, unsigned end,
                                     uint16_t *words)
{
    for (unsigned pos = first; pos < end;) {
        int index = find_binding(pos);
        if (index < 0) {
            return RT_MB_ADDRESS;
        }
        const struct rt_mb_field *binding = &runtime.mb_fields[index];
        struct rt_field desc = binding_field(binding);
        unsigned width = rt_words(desc.type);
        bool readable = fc == FC_READ_HOLDING ? desc.dir != RT_IN : desc.dir != RT_ARG;
        if (pos + width > end || !readable) {
            return RT_MB_ADDRESS;
        }
        int64_t value;
        if (desc.dir == RT_ARG) {
            value = rt_parameter(&draft.nodes[binding->node], binding->field);
        } else {
            struct rt_io_view io = rt_io_get(&draft.nodes[binding->node],
                                             &runtime.states[binding->node],
                                             binding->field);
            if (!io.value) {
                return RT_MB_FAILURE;
            }
            value = rt_number(io.value, desc.type);
        }
        encode(desc.type, value, words + (pos - first));
        pos += width;
    }
    return RT_MB_OK;
}

static enum rt_mb_result validate_writes(unsigned first, unsigned end, const uint16_t *words)
{
    for (unsigned pos = first; pos < end;) {
        int index = find_binding(pos);
        if (index < 0) {
            return RT_MB_ADDRESS;
        }
        const struct rt_mb_field *binding = &runtime.mb_fields[index];
        struct rt_field desc = binding_field(binding);
        unsigned width = rt_words(desc.type);
        if (pos + width > end || desc.dir == RT_IN) {
            return RT_MB_ADDRESS;
        }
        int64_t value = decode(desc.type, words + (pos - first));
        if (desc.type == RT_BOOL && value > 1) {
            return RT_MB_VALUE;
        }
        if (desc.dir == RT_ARG && (value < desc.min || value > desc.max)) {
            return RT_MB_VALUE;
        }
        if (desc.dir == RT_OUT) {
            const struct rt_node *node = &draft.nodes[binding->node];
            int min_field = rt_field_find(node, RT_ARG, "min");
            int max_field = rt_field_find(node, RT_ARG, "max");
            if (min_field >= 0 && max_field >= 0
                && (value < rt_parameter(node, min_field)
                    || value > rt_parameter(node, max_field))) {
                return RT_MB_VALUE;
            }
        }
        pos += width;
    }
    return RT_MB_OK;
}

static void apply_writes(unsigned first, unsigned end, const uint16_t *words)
{
    bool arg_changed = false;
    for (unsigned pos = first; pos < end;) {
        const struct rt_mb_field *binding = &runtime.mb_fields[find_binding(pos)];
        struct rt_field desc = binding_field(binding);
        int64_t value = decode(desc.type, words + (pos - first));
        if (desc.dir == RT_ARG) {
            struct rt_node *source = &draft.nodes[binding->node];
            rt_set_value(&source->params[binding->field], desc.type, value);

            int draft_id = rt_find(&draft, source->path);
            if (draft_id >= 0 && draft.nodes[draft_id].kind == source->kind) {
                rt_set_value(&draft.nodes[draft_id].params[binding->field], desc.type, value);
            }
            arg_changed = true;
        } else {
            struct rt_io_view io = rt_io_get(&draft.nodes[binding->node],
                                             &runtime.states[binding->node],
                                             binding->field);
            if (io.value) {
                rt_set_value(io.value, desc.type, value);
            }
        }
        pos += rt_words(desc.type);
    }
    if (arg_changed) {
        runtime.arg_changed = true;
    }
}

enum rt_mb_result rt_mb_access(uint8_t fc, uint16_t address,
                               uint16_t quantity, uint16_t *words)
{
    if (fc != FC_READ_HOLDING && fc != FC_READ_INPUT && !write_fc(fc)) {
        return RT_MB_FUNCTION;
    }
    unsigned max = fc == FC_WRITE_SINGLE ? 1 : fc == FC_WRITE_MULTIPLE ? 123 : 125;
    uint32_t end = (uint32_t)address + quantity;
    if (!quantity || quantity > max) {
        return RT_MB_VALUE;
    }
    if (end > 65536U) {
        return RT_MB_ADDRESS;
    }
    if (!write_fc(fc)) {
        return read_fields(fc, address, end, words);
    }
    enum rt_mb_result result = validate_writes(address, end, words);
    if (result != RT_MB_OK) {
        return result;
    }
    apply_writes(address, end, words);
    return RT_MB_OK;
}
