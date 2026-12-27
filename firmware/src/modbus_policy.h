#ifndef VCB_MODBUS_POLICY_H
#define VCB_MODBUS_POLICY_H

#include <stdbool.h>
#include <stdint.h>

enum { MB_READ = 1, MB_WRITE = 2 };
struct mb_field {
    const char *name;
    const char *type;
    uint16_t relative;
    uint8_t words;
    uint8_t rights;
};

struct mb_map {
    const struct mb_field *fields;
    uint8_t count;
    uint16_t offset;
    bool exposed;
};

struct mb_rule {
    uint16_t first, last;
    uint32_t operations;
};

struct mb_acl {
    struct mb_rule rules[8];
    uint8_t count;
};

bool mb_grant(struct mb_acl *acl, uint32_t operations, uint16_t first, uint16_t last);
bool mb_mapped(const struct mb_map *map, uint8_t fc, uint16_t first, uint16_t count);
bool mb_allowed(const struct mb_acl *acl, const struct mb_map *map, uint8_t fc,
                uint16_t first, uint16_t count);
uint32_t mb_end(const struct mb_map *map);
#endif
