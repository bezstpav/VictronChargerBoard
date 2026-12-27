#include "runtime.h"

#include <zephyr/sys/util.h>

extern const struct rt_kind module_charge_manager;
extern const struct rt_kind module_charger_static;
extern const struct rt_kind module_charger_dynamic;
extern const struct rt_kind module_simulated_charger;
extern const struct rt_kind module_virtual_mppt;
extern const struct rt_kind module_min;
extern const struct rt_kind module_max;
extern const struct rt_kind module_clamp;
extern const struct rt_kind module_modbus_value_bool;
extern const struct rt_kind module_modbus_value_u16;
extern const struct rt_kind module_modbus_value_u32;
extern const struct rt_kind module_modbus_value_i32;
extern const struct rt_kind module_const_bool;
extern const struct rt_kind module_const_u16;
extern const struct rt_kind module_const_u32;
extern const struct rt_kind module_const_i32;
extern const struct rt_kind module_vebus_multiplus;
extern const struct rt_kind module_alu;

const struct rt_kind *const rt_kinds[] = {
    &module_charge_manager,
    &module_charger_static,
    &module_charger_dynamic,
    &module_simulated_charger,
    &module_virtual_mppt,
    &module_min,
    &module_max,
    &module_clamp,
    &module_modbus_value_bool,
    &module_modbus_value_u16,
    &module_modbus_value_u32,
    &module_modbus_value_i32,
    &module_const_bool,
    &module_const_u16,
    &module_const_u32,
    &module_const_i32,
    &module_vebus_multiplus,
    &module_alu,
};

const size_t rt_kind_count = ARRAY_SIZE(rt_kinds);
