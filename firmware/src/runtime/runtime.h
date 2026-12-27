#ifndef VCB_RUNTIME_H
#define VCB_RUNTIME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RT_NODES 24
#define RT_LINKS 64
#define RT_EDGES 128
#define RT_VALUES (RT_NODES * 8)
#define RT_EXPOSURES 16
#define RT_SERVERS 4
#define RT_CHANNELS 4
#define RT_PATH 48
#define RT_PIN_PATH 96
#define RT_NAME 24
#define RT_NO_NODE UINT8_MAX
#define RT_TICK_MS 100

enum rt_type { RT_BOOL = 0, RT_U16 = 1, RT_U32 = 2, RT_I32 = 3 };
enum rt_dir { RT_IN, RT_OUT, RT_ARG };
enum rt_status {
    RT_OK = 0,
    RT_INVALID_MAPPING,
    RT_INVALID_DATA,
    RT_NO_MEMORY,
};

union rt_value {
    bool boolean;
    uint16_t u16;
    uint32_t u32;
    int32_t i32;
};

struct rt_reading {
    int64_t number;
    bool available;
};

struct rt_field {
    const char *name;
    enum rt_dir dir;
    enum rt_type type;
    int64_t min;
    int64_t max;
    int64_t initial;
};

struct rt_node;
struct rt_state;
struct rt_runtime;

struct rt_instance {
    struct rt_field *fields;
    uint8_t field_count;
    uint8_t in_count;
    uint8_t out_count;
    uint8_t arg_count;
    bool fields_owned;
};

struct rt_charger_ops {
    enum rt_status (*set_target)(struct rt_node *node,
                                 const struct rt_runtime *runtime,
                                 bool enable, uint32_t *target_u, uint32_t *target_i);
};

struct rt_kind {
    const char *name;
    const struct rt_field *fields;
    uint8_t field_count;
    uint16_t data_size;
    enum rt_status (*create)(struct rt_node *, size_t argc, char **argv);
    enum rt_status (*init)(struct rt_node *, struct rt_state *,
                           struct rt_runtime *);
    enum rt_status (*step)(const struct rt_node *, struct rt_runtime *);
    void (*stop)(struct rt_node *, struct rt_state *);
    void (*destroy)(struct rt_node *);
    void (*info)(const struct rt_node *, const struct rt_state *,
                 char *buffer, size_t size);
    const struct rt_charger_ops *charger;
};

struct rt_node {
    const struct rt_kind *kind;
    char path[RT_PATH];
    struct rt_instance instance;
    union rt_value *params;
    void *instance_data;
    void *create_data;
    uint8_t next;
};

struct rt_mapping {
    /* Resolved inputs point directly to the source output's value; NULL is unlinked. */
    union rt_value **ports;
};

struct rt_manager_data {
    const bool *enable;
    const uint32_t *setpoint_u, *setpoint_i;
    bool *out_enable;
    uint32_t *target_u, *target_i;
};

struct rt_dynamic_charger_data {
    bool *enable;
    uint32_t *target_u, *target_i;
};

struct rt_static_charger_data {
    const uint32_t *feedback_u;
    const int32_t *feedback_i;
    bool *enable;
    uint64_t request_since;
    uint32_t limit_u, limit_i;
    bool waiting;
    bool mode_cv;
};

struct rt_vebus_data {
    const bool *enable;
    const uint32_t *setpoint_u, *setpoint_i, *ac_in_limit;
    bool *out_enable, *valid, *standby;
    uint32_t *state, *alarm;
    uint32_t *ac_in_u, *ac_in_i, *ac_in_p, *ac_in_f;
    uint32_t *ac_out_u, *ac_out_i, *ac_out_p, *ac_out_f;
    uint32_t *dc_u, *dc_i, *dc_p, *soc, *temp;
    uint32_t sent_u, sent_i, sent_ac;
    uint8_t sync_counter;
    bool dirty_u, dirty_i, dirty_ac;
};

struct rt_charger_data {
    const uint32_t *request, *voltage_limit, *current_setpoint, *voltage_setpoint;
    int32_t *current;
    uint32_t *voltage;
    int32_t current_mA;
    uint32_t voltage_mV;
};

struct rt_mppt_data {
    const int32_t *current;
    const uint32_t *voltage;
    const bool *valid;
    const uint32_t *current_limit, *voltage_limit;
    uint32_t *dvcc_current, *dvcc_voltage;
};

struct rt_math_data {
    const uint32_t *a, *b;
    uint32_t *value;
};

struct rt_state {
    struct rt_mapping map;
};

struct rt_io_view {
    void *value;
    enum rt_type type;
    enum rt_dir dir;
};

struct rt_link {
    char source[RT_PIN_PATH];
    char target[RT_PIN_PATH];
};

enum rt_event_flags {
    RT_EVENT_500MS = 1U << 0,
    RT_EVENT_1S = 1U << 1,
    RT_EVENT_2S = 1U << 2,
    RT_EVENT_5S = 1U << 3,
};

enum rt_mode { RT_RTU_8N1, RT_RTU_8E1, RT_RTU_8O1, RT_RTU_8N2 };
struct rt_server {
    char name[RT_NAME];
    uint8_t channel_index;
    uint8_t slave_id;
};

struct rt_exposure {
    char path[RT_PIN_PATH];
    uint16_t start;
};

struct rt_config {
    struct rt_node *nodes;
    struct rt_exposure *exposures;
    struct rt_link *links;
    struct rt_server *servers;
    uint8_t node_count;
    uint8_t exposure_count;
    uint8_t link_count;
    uint8_t server_count;
};

struct rt_edge {
    uint8_t src_node, dst_node, src_field, dst_field;
};

struct rt_schedule {
    struct rt_edge edges[RT_EDGES];
    uint16_t edge_count;
};

struct rt_mb_field {
    uint16_t address;
    uint8_t node;
    uint8_t field;
};

struct rt_runtime {
    struct rt_state *states;
    uint16_t state_count;
    union rt_value **map_pool;
    union rt_value *values;
    uint8_t *data_pool;
    struct rt_mb_field *mb_fields;
    uint16_t mb_field_count;
    uint8_t flags;
    bool arg_changed;
    bool active;
    uint64_t ticks;
};

extern const struct rt_kind *const rt_kinds[];
extern const size_t rt_kind_count;
extern struct rt_runtime runtime;
extern struct rt_config draft;

const char *rt_status_text(enum rt_status status);
const char *rt_type_name(enum rt_type type);
bool rt_parse_value(enum rt_type type, const char *text, int64_t *value);
bool rt_parse_type(const char *text, enum rt_type *type);
bool rt_path_valid(const char *path);
bool rt_path_match(const char *pattern, const char *text);
unsigned rt_words(enum rt_type type);
int rt_find(const struct rt_config *cfg, const char *path);
int rt_server_find(const struct rt_config *cfg, const char *name);
const struct rt_kind *rt_kind_find(const char *name);
unsigned rt_fields(const struct rt_node *node);
struct rt_field rt_field(const struct rt_node *node, unsigned index);
int rt_field_find(const struct rt_node *node, enum rt_dir dir, const char *name);
int rt_field_path_find(const struct rt_config *cfg, const char *path,
                       unsigned *node_id, unsigned *field_id);
void rt_config_free(struct rt_config *cfg);
const char *rt_validate(const struct rt_config *cfg, struct rt_schedule *schedule);
const char *rt_mb_validate(const struct rt_config *cfg);
const char *rt_mb_build(const struct rt_config *cfg);
int rt_mb_field_address(unsigned node, unsigned field);
const char *rt_apply(void);
enum rt_status rt_tick(void);
int64_t rt_parameter(const struct rt_node *node, unsigned index);
struct rt_node *rt_next_node(const struct rt_node *node);
unsigned rt_port_count(const struct rt_node *node, enum rt_dir dir);
const char *rt_port_name(const struct rt_node *node, unsigned index);
void rt_node_info(const struct rt_node *node, const struct rt_state *state,
                  char *buffer, size_t size);
void rt_modules_stop(void);
struct rt_io_view rt_io_get(const struct rt_node *node, const struct rt_state *state,
                            unsigned index);
void *rt_typed_io(const struct rt_node *node, const struct rt_state *state,
                  unsigned index, enum rt_dir dir, enum rt_type type);
int64_t rt_number(const void *value, enum rt_type type);
struct rt_reading rt_read_value(const struct rt_node *node, const struct rt_state *state,
                                unsigned index);
void rt_set_value(void *value, enum rt_type type, int64_t number);
bool rt_is_baudrate(uint32_t baudrate);

#endif
