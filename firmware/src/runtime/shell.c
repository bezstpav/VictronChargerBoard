#include "modbus.h"
#include "channels.h"
#include "monitor.h"
#include "storage.h"
#include "../vedirect_demo.h"

#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>
#ifdef CONFIG_BOARD_NATIVE_SIM
#include <signal.h>
#include <termios.h>
#include <unistd.h>
#endif

K_MUTEX_DEFINE(rt_lock);

#ifdef CONFIG_BOARD_NATIVE_SIM
static struct termios shell_terminal_saved;
static bool shell_terminal_saved_valid;

static void shell_terminal_restore(void)
{
    if (shell_terminal_saved_valid) {
        tcsetattr(STDIN_FILENO, TCSANOW, &shell_terminal_saved);
        shell_terminal_saved_valid = false;
    }
}

static void shell_terminal_signal(int signal_number)
{
    shell_terminal_restore();
    _exit(128 + signal_number);
}

static void shell_terminal_init(void)
{
    if (!isatty(STDIN_FILENO) || tcgetattr(STDIN_FILENO, &shell_terminal_saved)) {
        return;
    }
    struct termios raw = shell_terminal_saved;
    raw.c_lflag &= ~(ICANON | ECHO | IEXTEN);
    raw.c_iflag &= ~(IXON | ICRNL);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSANOW, &raw)) {
        return;
    }
    shell_terminal_saved_valid = true;
    atexit(shell_terminal_restore);
    signal(SIGINT, shell_terminal_signal);
    signal(SIGTERM, shell_terminal_signal);
}
#endif

static int finish(const struct shell *sh, const char *error)
{
    if (error) {
        shell_error(sh, "%s", error);
        return -EINVAL;
    }
    return 0;
}

static void show_file(const struct shell *sh, FILE *file)
{
    char line[256];
    while (fgets(line, sizeof(line), file)) {
        line[strcspn(line, "\n")] = '\0';
        shell_print(sh, "%s", line);
    }
}

static int show_running(const struct shell *sh)
{
    char *text = NULL;
    size_t length = 0;
    FILE *file = open_memstream(&text, &length);
    if (!file) {
        return finish(sh, "Cannot render configuration");
    }
    int rc = rt_config_write(file, &draft);
    if (fclose(file) && !rc) {
        rc = -EIO;
    }
    if (!rc) {
        char *save;
        for (char *line = strtok_r(text, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
            shell_print(sh, "%s", line);
        }
    }
    free(text);
    return rc;
}

static void print_info(const struct shell *sh, unsigned id)
{
    const struct rt_node *node = &draft.nodes[id];
    struct rt_state empty = {0};
    const struct rt_state *state = id < runtime.state_count
        ? &runtime.states[id] : &empty;
    shell_print(sh, "%s  %s", node->path, node->kind->name);
    unsigned count = rt_fields(node);
    if (!count) {
        return;
    }

    shell_print(sh, "  %-3s %-26s %-7s %11s %7s",
                "Dir", "Port", "Type", "Value", "Modbus");
    for (unsigned i = 0; i < count; i++) {
        struct rt_field f = rt_field(node, i);
        if (f.dir == RT_ARG) {
            continue;
        }
        char value[24] = "-";
        struct rt_reading reading = rt_read_value(node, state, i);
        if (reading.available) {
            snprintf(value, sizeof(value), "%" PRId64, reading.number);
        }
        char address[12] = "-";
        int mb = rt_mb_field_address(id, i);
        if (mb >= 0) {
            snprintf(address, sizeof(address), "%d", mb);
        }
        shell_print(sh, "  %-3s %-26s %-7s %11s %7s",
                    f.dir == RT_IN ? "IN" : "OUT", f.name, rt_type_name(f.type), value, address);
    }

    bool has_parameters = false;
    for (unsigned i = 0; i < count; i++) {
        struct rt_field f = rt_field(node, i);
        if (f.dir != RT_ARG) {
            continue;
        }
        if (!has_parameters) {
            shell_print(sh, "%s", "");
            shell_print(sh, "  %-16s %-7s %11s %11s %11s %11s %7s",
                        "Parameter", "Type", "Value", "Default", "Min", "Max", "Modbus");
            has_parameters = true;
        }
        char address[12] = "-";
        int mb = rt_mb_field_address(id, i);
        if (mb >= 0) {
            snprintf(address, sizeof(address), "%d", mb);
        }
        shell_print(sh, "  %-16s %-7s %11" PRId64 " %11" PRId64 " %11" PRId64 " %11" PRId64
                    " %7s",
                    f.name, rt_type_name(f.type), rt_parameter(node, i), f.initial, f.min, f.max,
                    address);
    }
    char info[160];
    rt_node_info(node, state, info, sizeof(info));
    if (info[0]) {
        shell_print(sh, "  %s", info);
    }
}

static const char *channel_type_name(enum rt_channel_type type)
{
    switch (type) {
    case RT_CHANNEL_UART: return "UART";
    case RT_CHANNEL_RS232: return "RS232";
    case RT_CHANNEL_RS485: return "RS485";
    case RT_CHANNEL_CAN: return "CAN";
    default: return "?";
    }
}

static const char *channel_mode_name(enum rt_mode mode)
{
    static const char *const names[] = {"8N1", "8E1", "8O1", "8N2"};
    return mode < ARRAY_SIZE(names) ? names[mode] : "?";
}

static bool channel_mode_parse(const char *text, enum rt_mode *mode)
{
    for (unsigned i = 0; i <= RT_RTU_8N2; i++) {
        if (!strcmp(text, channel_mode_name(i))) {
            *mode = i;
            return true;
        }
    }
    return false;
}

static void print_channel(const struct shell *sh, unsigned index)
{
    enum rt_channel_type type = rt_channel_type_get(index);
    uint32_t baudrate;
    enum rt_mode mode;
    const char *owner = rt_channel_owner(index);
    if (rt_channel_uart_get(index, &baudrate, &mode)) {
        shell_print(sh, "%u name=%s type=%s baudrate=%u mode=%s owner=%s", index,
                    rt_channel_name(index), channel_type_name(type), baudrate,
                    channel_mode_name(mode), owner ? owner : "-");
    } else {
        shell_print(sh, "%u name=%s type=%s owner=%s", index, rt_channel_name(index),
                    channel_type_name(type), owner ? owner : "-");
    }
}

static int channel_command(const struct shell *sh, size_t argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "count")) {
        shell_print(sh, "%u", rt_channel_count());
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "list")) {
        for (unsigned i = 0; i < rt_channel_count(); i++) {
            print_channel(sh, i);
        }
        return 0;
    }
    if (argc < 3) {
        return finish(sh, "Use channel count|list|info|free <index>|claim <index> <owner>|set <index> <baudrate|mode> <value>");
    }
    int64_t index;
    if (!rt_parse_value(RT_U16, argv[2], &index) || index < 0
        || index >= rt_channel_count()) {
        return finish(sh, "Invalid channel index");
    }
    if (argc == 3 && !strcmp(argv[1], "info")) {
        print_channel(sh, index);
        return 0;
    }
    if (argc == 3 && !strcmp(argv[1], "free")) {
        rt_channel_free(index);
        return 0;
    }
    if (argc == 4 && !strcmp(argv[1], "claim")) {
        return finish(sh, rt_channel_claim(index, argv[3]) ? NULL : "Channel already claimed");
    }
    if (argc == 5 && !strcmp(argv[1], "set")) {
        uint32_t baudrate;
        enum rt_mode mode;
        if (!rt_channel_uart_get(index, &baudrate, &mode)) {
            return finish(sh, "Channel has no UART settings");
        }
        int64_t value;
        if (!strcmp(argv[3], "baudrate")) {
            if (!rt_parse_value(RT_U32, argv[4], &value)
                || !rt_channel_uart_set(index, value, mode)) {
                return finish(sh, "Invalid baudrate");
            }
            return 0;
        }
        if (!strcmp(argv[3], "mode")) {
            if (!channel_mode_parse(argv[4], &mode)
                || !rt_channel_uart_set(index, baudrate, mode)) {
                return finish(sh, "Invalid mode");
            }
            return 0;
        }
    }
    return finish(sh, "Use channel count|list|info|free <index>|claim <index> <owner>|set <index> <baudrate|mode> <value>");
}

static int show_command(const struct shell *sh, size_t argc, char **argv)
{
    if (argc < 2) {
        return finish(sh, "Use show info|objects|links|channels|running-config|startup-config");
    }
    if (argc == 2 && !strcmp(argv[1], "running-config")) {
        return show_running(sh);
    }
    if (argc == 2 && !strcmp(argv[1], "startup-config")) {
        FILE *file = fopen(rt_config_path(), "r");
        if (!file) {
            return finish(sh, "No saved configuration");
        }
        show_file(sh, file);
        fclose(file);
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "channels")) {
        for (unsigned i = 0; i < rt_channel_count(); i++) {
            print_channel(sh, i);
        }
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "objects")) {
        for (unsigned i = 0; i < draft.node_count; i++) {
            const struct rt_node *node = &draft.nodes[i];
            shell_print(sh, "%s %s", node->path, node->kind->name);
        }
        return 0;
    }
    if (argc == 2 && !strcmp(argv[1], "links")) {
        for (unsigned i = 0; i < draft.link_count; i++) {
            const struct rt_link *link = &draft.links[i];
            shell_print(sh, "%s -> %s", link->source, link->target);
        }
        return 0;
    }
    if (!strcmp(argv[1], "info")) {
        if (argc == 2) {
            for (unsigned i = 0; i < draft.node_count; i++) {
                print_info(sh, i);
            }
            return 0;
        }
        if (argc == 3) {
            int id = rt_find(&draft, argv[2]);
            if (id >= 0) {
                print_info(sh, id);
                return 0;
            }
            int server_id = rt_server_find(&draft, argv[2]);
            if (server_id >= 0) {
                const struct rt_server *s = &draft.servers[server_id];
                shell_print(sh, "%s modbus_server channel_index=%u slave_id=%u",
                            s->name, s->channel_index, s->slave_id);
                return 0;
            }
            return finish(sh, "Unknown instance");
        }
    }
    return finish(sh, "Unknown show command");
}

static int config_command(const struct shell *sh, size_t argc, char **argv)
{
    if (argc != 2) {
        return finish(sh, "Use config validate|save");
    }
    if (!strcmp(argv[1], "validate")) {
        struct rt_schedule schedule;
        return finish(sh, rt_validate(&draft, &schedule));
    }
    if (!strcmp(argv[1], "save")) {
        int rc = rt_config_save();
        if (!rc && runtime.active) {
            shell_print(sh, "Save scheduled at end of cycle");
        }
        return finish(sh, rc ? "Could not save startup configuration" : NULL);
    }
    return finish(sh, "Unknown config command");
}

static int sim_command(const struct shell *sh, size_t argc, char **argv)
{
    if (argc != 2) {
        return finish(sh, "Use sim start|stop|status|order");
    }
    if (!strcmp(argv[1], "status")) {
        shell_print(sh, "%s", runtime.active ? "RUNNING" : "STOPPED");
        return 0;
    }
    if (!strcmp(argv[1], "order")) {
        shell_print(sh, "  #  %-32s %s", "Object", "Module");
        for (unsigned i = 0; i < draft.node_count; i++) {
            shell_print(sh, "%3u  %-32s %s", i + 1, draft.nodes[i].path,
                        draft.nodes[i].kind->name);
        }
        return 0;
    }
    if (!strcmp(argv[1], "stop")) {
        rt_modules_stop();
        runtime.active = false;
        runtime.flags = 0;
        vedirect_demo_reset();
        return 0;
    }
    if (!strcmp(argv[1], "start")) {
        if (runtime.active) {
            return finish(sh, "Simulation already running");
        }
        const char *error = rt_apply();
        if (!error) {
            rt_transport_start();
            enum rt_status status = rt_tick();
            if (status != RT_OK) {
                error = rt_status_text(status);
            }
        }
        return finish(sh, error);
    }
    return finish(sh, "Unknown simulation command");
}

static int modbus_io(const struct shell *sh, size_t argc, char **argv)
{
    bool reading = !strcmp(argv[1], "read");
    if ((reading && argc < 5) || (!reading && argc < 4)) {
        return finish(sh, "Use modbus read <input|holding> <addr> <count>, or modbus write <addr> <word...>");
    }
    uint16_t words[125];
    int64_t address, count;
    uint8_t fc;
    if (reading) {
        fc = !strcmp(argv[2], "input") ? 4 : !strcmp(argv[2], "holding") ? 3 : 0;
        if (!fc || argc != 5 || !rt_parse_value(RT_U16, argv[3], &address)
            || !rt_parse_value(RT_U16, argv[4], &count) || !count || count > 125) {
            return finish(sh, "Invalid Modbus read");
        }
    } else {
        count = argc - 3;
        fc = count == 1 ? 6 : 16;
        if (count > 123 || !rt_parse_value(RT_U16, argv[2], &address)) {
            return finish(sh, "Invalid Modbus write");
        }
        for (unsigned i = 0; i < count; i++) {
            int64_t value;
            if (!rt_parse_value(RT_U16, argv[i + 3], &value)) {
                return finish(sh, "Expected raw 16-bit holding word");
            }
            words[i] = value;
        }
    }
    enum rt_mb_result result = rt_mb_access(fc, address, count, words);
    if (result != RT_MB_OK) {
        shell_error(sh, "Modbus exception %u", result);
        return -EINVAL;
    }
    for (unsigned j = 0; j < count; j++) {
        shell_print(sh, "%u = %u", (unsigned)address + j, words[j]);
    }
    return 0;
}

static int route_command(const struct shell *sh, size_t argc, char **argv)
{
    if (!strcmp(argv[0], "show")) {
        return show_command(sh, argc, argv);
    }
    if (!strcmp(argv[0], "channel")) {
        return channel_command(sh, argc, argv);
    }
    if (!strcmp(argv[0], "config")) {
        return config_command(sh, argc, argv);
    }
    if (!strcmp(argv[0], "sim")) {
        return sim_command(sh, argc, argv);
    }
    if (argc == 2 && !strcmp(argv[0], "object")) {
        if (!strcmp(argv[1], "types")) {
            for (unsigned i = 0; i < rt_kind_count; i++) {
                shell_print(sh, "%s", rt_kinds[i]->name);
            }
            return 0;
        }
        if (!strcmp(argv[1], "list")) {
            for (unsigned i = 0; i < draft.node_count; i++) {
                shell_print(sh, "%s %s", draft.nodes[i].path, draft.nodes[i].kind->name);
            }
            return 0;
        }
    }
    if ((argc == 2 || argc == 3) && !strcmp(argv[0], "link") && !strcmp(argv[1], "list")) {
        size_t len = argc == 3 ? strlen(argv[2]) : 0;
        for (unsigned i = 0; i < draft.link_count; i++) {
            const struct rt_link *link = &draft.links[i];
            if (argc == 2
                || (!strncmp(link->source, argv[2], len) && link->source[len] == '.')
                || (!strncmp(link->target, argv[2], len) && link->target[len] == '.')) {
                shell_print(sh, "%s -> %s", link->source, link->target);
            }
        }
        return 0;
    }
    if (argc > 1 && !strcmp(argv[0], "modbus")
        && (!strcmp(argv[1], "read") || !strcmp(argv[1], "write"))) {
        return modbus_io(sh, argc, argv);
    }
    bool object_parameter = argc == 5 && !strcmp(argv[0], "object") && !strcmp(argv[1], "set");
    if (runtime.active && !object_parameter) {
        return finish(sh, "Stop the simulation before editing its configuration");
    }
    return finish(sh, rt_config_command(argc, argv));
}

static int shell_command(const struct shell *sh, size_t argc, char **argv)
{
    k_mutex_lock(&rt_lock, K_FOREVER);
    int rc = route_command(sh, argc, argv);
    k_mutex_unlock(&rt_lock);
    return rc;
}

static void module_option(size_t index, struct shell_static_entry *entry)
{
    k_mutex_lock(&rt_lock, K_FOREVER);
    *entry = (struct shell_static_entry){
        .syntax = index < draft.node_count ? draft.nodes[index].path : NULL,
    };
    k_mutex_unlock(&rt_lock);
}

static void server_option(size_t index, struct shell_static_entry *entry)
{
    k_mutex_lock(&rt_lock, K_FOREVER);
    *entry = (struct shell_static_entry){
        .syntax = index < draft.server_count ? draft.servers[index].name : NULL,
    };
    k_mutex_unlock(&rt_lock);
}

SHELL_DYNAMIC_CMD_CREATE(cli_modules, module_option);
SHELL_DYNAMIC_CMD_CREATE(cli_servers, server_option);

#ifdef CONFIG_VCB_EXTENDED_COMPLETION
static void link_input_option(size_t index, struct shell_static_entry *entry)
{
    static char path[RT_PIN_PATH];
    k_mutex_lock(&rt_lock, K_FOREVER);
    *entry = (struct shell_static_entry){0};
    for (unsigned i = 0; i < draft.node_count && !entry->syntax; i++) {
        const struct rt_node *node = &draft.nodes[i];
        for (unsigned j = 0; j < rt_fields(node); j++) {
            struct rt_field field = rt_field(node, j);
            if (field.dir == RT_IN && index-- == 0) {
                snprintf(path, sizeof(path), "%s.in.%s", node->path, field.name);
                entry->syntax = path;
                break;
            }
        }
    }
    k_mutex_unlock(&rt_lock);
}

SHELL_DYNAMIC_CMD_CREATE(cli_link_inputs, link_input_option);

static void link_output_option(size_t index, struct shell_static_entry *entry)
{
    static char path[RT_PIN_PATH];
    k_mutex_lock(&rt_lock, K_FOREVER);
    *entry = (struct shell_static_entry){0};
    for (unsigned i = 0; i < draft.node_count && !entry->syntax; i++) {
        const struct rt_node *node = &draft.nodes[i];
        for (unsigned j = 0; j < rt_fields(node); j++) {
            struct rt_field field = rt_field(node, j);
            if (field.dir == RT_OUT && index-- == 0) {
                snprintf(path, sizeof(path), "%s.out.%s", node->path, field.name);
                entry->syntax = path;
                entry->subcmd = &cli_link_inputs;
                break;
            }
        }
    }
    k_mutex_unlock(&rt_lock);
}

SHELL_DYNAMIC_CMD_CREATE(cli_link_outputs, link_output_option);

SHELL_STATIC_SUBCMD_SET_CREATE(manager_params,
    SHELL_CMD(max_i_mA, NULL, "Maximum manager current in mA", NULL),
    SHELL_CMD(max_u_mV, NULL, "Maximum manager voltage in mV", NULL),
    SHELL_CMD(rise_i_ma, NULL, "Maximum current rise per second in mA", NULL),
    SHELL_SUBCMD_SET_END
);
SHELL_STATIC_SUBCMD_SET_CREATE(clamp_params,
    SHELL_CMD(max, NULL, "Maximum output value", NULL),
    SHELL_CMD(min, NULL, "Minimum output value", NULL),
    SHELL_SUBCMD_SET_END
);
static const union shell_cmd_entry *object_params(const struct rt_node *node)
{
    if (!strcmp(node->kind->name, "charge_manager")) {
        return &manager_params;
    }
    if (!strcmp(node->kind->name, "clamp")) {
        return &clamp_params;
    }
    return NULL;
}

static void object_set_option(size_t index, struct shell_static_entry *entry)
{
    k_mutex_lock(&rt_lock, K_FOREVER);
    *entry = (struct shell_static_entry){0};
    for (unsigned i = 0; i < draft.node_count; i++) {
        const union shell_cmd_entry *params = object_params(&draft.nodes[i]);
        if (params && index-- == 0) {
            entry->syntax = draft.nodes[i].path;
            entry->subcmd = params;
            break;
        }
    }
    k_mutex_unlock(&rt_lock);
}

SHELL_DYNAMIC_CMD_CREATE(cli_object_set_modules, object_set_option);

SHELL_STATIC_SUBCMD_SET_CREATE(server_fields,
    SHELL_CMD(channel, NULL, "Bound channel index", NULL),
    SHELL_CMD(slave_id, NULL, "Modbus slave ID", NULL),
    SHELL_SUBCMD_SET_END
);

static void server_set_option(size_t index, struct shell_static_entry *entry)
{
    server_option(index, entry);
    entry->subcmd = entry->syntax ? &server_fields : NULL;
}

SHELL_DYNAMIC_CMD_CREATE(cli_server_settings, server_set_option);
#endif

#define OPTION(name, help) SHELL_CMD(name, NULL, help, NULL)
#define GROUP(name, entries, help) SHELL_CMD_REGISTER(name, &entries, help, shell_command)

SHELL_STATIC_SUBCMD_SET_CREATE(object_cmds,
    OPTION(create, "create <path> <type>"),
    SHELL_CMD(delete, &cli_modules, "delete <path>", NULL),
    OPTION(list, "List configured instances"),
#ifdef CONFIG_VCB_EXTENDED_COMPLETION
    SHELL_CMD(set, &cli_object_set_modules, "set <path> <parameter> <value>", NULL),
#else
    SHELL_CMD(set, &cli_modules, "set <path> <parameter> <value>", NULL),
#endif
    OPTION(types, "List module types"),
    SHELL_SUBCMD_SET_END
);
SHELL_STATIC_SUBCMD_SET_CREATE(child_cmds,
    OPTION(create, "create <parent> <name> <charger-type>"),
    SHELL_SUBCMD_SET_END
);
SHELL_STATIC_SUBCMD_SET_CREATE(channel_cmds,
    OPTION(claim, "claim <index> <owner>"),
    OPTION(count, "Show channel count"),
    OPTION(free, "free <index>"),
    OPTION(info, "info <index>"),
    OPTION(list, "List fixed channels"),
    OPTION(set, "set <index> <baudrate|mode> <value>"),
    SHELL_SUBCMD_SET_END
);
SHELL_STATIC_SUBCMD_SET_CREATE(sim_cmds,
    OPTION(order, "Show node execution order"),
    OPTION(start, "Initialize and run the configured graph"),
    OPTION(status, "Show simulation status"),
    OPTION(stop, "Stop evaluation and allow configuration edits"),
    SHELL_SUBCMD_SET_END
);
SHELL_STATIC_SUBCMD_SET_CREATE(link_cmds,
#ifdef CONFIG_VCB_EXTENDED_COMPLETION
    SHELL_CMD(connect, &cli_link_outputs, "connect <output> <input>", NULL),
    SHELL_CMD(disconnect, &cli_link_inputs, "disconnect <input>", NULL),
#else
    OPTION(connect, "connect <output> <input>"),
    OPTION(disconnect, "disconnect <input>"),
#endif
    SHELL_CMD(list, &cli_modules, "list [path]", NULL),
    SHELL_SUBCMD_SET_END
);
SHELL_STATIC_SUBCMD_SET_CREATE(server_cmds,
    OPTION(add, "add <name> <channel>"),
    SHELL_CMD(delete, &cli_servers, "delete <name>", NULL),
#ifdef CONFIG_VCB_EXTENDED_COMPLETION
    SHELL_CMD(set, &cli_server_settings, "set <name> <channel|slave_id> <value>", NULL),
#else
    SHELL_CMD(set, &cli_servers, "set <name> <channel|slave_id> <value>", NULL),
#endif
    SHELL_SUBCMD_SET_END
);
SHELL_STATIC_SUBCMD_SET_CREATE(modbus_cmds,
    OPTION(expose, "expose <path|wildcard> [start_index]"),
    OPTION(unexpose, "unexpose <path|wildcard>"),
    OPTION(read, "read <input|holding> <address> <count>"),
    SHELL_CMD(server, &server_cmds, "Configure Modbus RTU servers", NULL),
    OPTION(write, "write <address> <word...>"),
    SHELL_SUBCMD_SET_END
);
SHELL_STATIC_SUBCMD_SET_CREATE(show_cmds,
    SHELL_CMD(info, &cli_modules, "Show instance I/O and parameters", NULL),
    OPTION(links, "List active links"),
    OPTION(objects, "List active objects"),
    OPTION(running-config, "Print the active configuration"),
    OPTION(startup-config, "Print the saved configuration"),
    SHELL_SUBCMD_SET_END
);
SHELL_STATIC_SUBCMD_SET_CREATE(config_cmds,
    OPTION(save, "Write startup configuration"),
    OPTION(validate, "Validate the configured graph"),
    SHELL_SUBCMD_SET_END
);

GROUP(object, object_cmds, "Configure module instances");
GROUP(child, child_cmds, "Create charger children");
GROUP(sim, sim_cmds, "Control graph execution");
GROUP(link, link_cmds, "Configure typed I/O bindings");
GROUP(channel, channel_cmds, "Inspect and configure fixed channels");
GROUP(modbus, modbus_cmds, "Configure or access Modbus");
GROUP(show, show_cmds, "Inspect runtime and configuration");
GROUP(config, config_cmds, "Validate and save configuration");

int main(void)
{
#ifdef CONFIG_BOARD_NATIVE_SIM
    shell_terminal_init();
#endif
#ifdef CONFIG_VCB_MONITOR
    cli_monitor_init();
#endif
    k_mutex_lock(&rt_lock, K_FOREVER);
    int rc = rt_config_restore();
    if (rc && rc != -ENOENT) {
        printk("Startup configuration rejected (%d)\n", rc);
    }
    rt_transport_start();
    vedirect_demo_start();
    k_mutex_unlock(&rt_lock);
    uint64_t next = 0;
    for (;;) {
        k_mutex_lock(&rt_lock, K_FOREVER);
        uint64_t now = k_uptime_get();
        rt_transport_poll(now);
        if (now >= next) {
            rt_tick();
            rc = rt_config_save_cycle_end();
            if (rc) {
                printk("Deferred configuration save failed (%d)\n", rc);
            }
            next = now + RT_TICK_MS;
        }
        k_mutex_unlock(&rt_lock);
        k_sleep(K_MSEC(2));
    }
    return 0;
}
