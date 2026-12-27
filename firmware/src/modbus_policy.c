#include "modbus_policy.h"
#include <zephyr/sys/util.h>

#define READ_OPERATIONS (UINT32_C(1) << 3)
#define WRITE_OPERATIONS ((UINT32_C(1) << 6) | (UINT32_C(1) << 16))

/* This prototype implements holding register policy only. */
static unsigned access_for(uint8_t fc)
{
    switch (fc) {
    case 3: return MB_READ;
    case 6:
    case 16: return MB_WRITE;
    default: return 0;
    }
}

uint32_t mb_end(const struct mb_map *map)
{
    uint32_t end = map->offset;
    for (unsigned i = 0; i < map->count; i++) {
        const struct mb_field *f = &map->fields[i];
        end = MAX(end, (uint32_t)map->offset + f->relative + f->words);
    }
    return end;
}

bool mb_grant(struct mb_acl *acl, uint32_t operations, uint16_t first, uint16_t last)
{
    if (acl->count >= ARRAY_SIZE(acl->rules) || first > last || !operations
        || (operations & ~(READ_OPERATIONS | WRITE_OPERATIONS))) {
        return false;
    }
    acl->rules[acl->count++] = (struct mb_rule){
        .first = first,
        .last = last,
        .operations = operations,
    };
    return true;
}

bool mb_mapped(const struct mb_map *map, uint8_t fc,
                uint16_t first, uint16_t count)
{
    unsigned required = access_for(fc);
    uint32_t end = (uint32_t)first + count;
    if (!required || !map->exposed || !count || first < map->offset || end > mb_end(map)
        || end > 65536U || count > (fc == 3 ? 125 : fc == 6 ? 1 : 123)) {
        return false;
    }

    /* Every word must belong to a complete, accessible field in this service. */
    uint32_t cursor = first;
    for (unsigned i = 0; i < map->count && cursor < end; i++) {
        const struct mb_field *f = &map->fields[i];
        if ((uint32_t)map->offset + f->relative == cursor && (f->rights & required)) {
            cursor += f->words;
        }
    }
    return cursor == end;
}

bool mb_allowed(const struct mb_acl *acl, const struct mb_map *map, uint8_t fc,
                uint16_t first, uint16_t count)
{
    if (!mb_mapped(map, fc, first, count)) {
        return false;
    }
    uint32_t end = (uint32_t)first + count;
    uint32_t operation = UINT32_C(1) << fc;
    for (unsigned i = 0; i < acl->count; i++) {
        const struct mb_rule *r = &acl->rules[i];
        if ((r->operations & operation) && first >= r->first && end - 1 <= r->last) {
            return true;
        }
    }
    return false;
}
