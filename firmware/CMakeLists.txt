cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(charger_sim)
if(NOT CONFIG_BOARD_NATIVE_SIM)
  message(FATAL_ERROR "Simulation only. Use native_sim/native/64.")
endif()
option(VCB_LEGACY_DEMO "Build the original fixed-topology simulator" OFF)
target_sources(app PRIVATE src/vedirect_demo.c)
if(VCB_LEGACY_DEMO)
  target_sources(app PRIVATE src/main.c src/modbus_policy.c)
else()
  target_compile_definitions(app PRIVATE _POSIX_C_SOURCE=200809L)
  target_sources(app PRIVATE
    src/runtime/runtime.c src/runtime/models.c src/runtime/config.c
    src/runtime/channels.c
    src/runtime/modbus.c src/runtime/transport.c src/runtime/shell.c
    src/runtime/modules/charge_manager.c
    src/runtime/modules/charger_dynamic.c
    src/runtime/modules/charger_static.c
    src/runtime/modules/simulated_charger.c
    src/runtime/modules/virtual_mppt.c
    src/runtime/modules/min.c
    src/runtime/modules/max.c
    src/runtime/modules/clamp.c
    src/runtime/modules/modbus_value.c
    src/runtime/modules/constant.c
    src/runtime/modules/vebus_multiplus.c
    src/runtime/modules/alu.c
  )
  if(CONFIG_VCB_MONITOR)
    target_sources(app PRIVATE src/runtime/monitor.c)
  endif()
endif()
