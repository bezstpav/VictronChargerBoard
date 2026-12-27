#include "monitor.h"
#include "runtime.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <zephyr/shell/shell.h>
#ifdef CONFIG_BOARD_NATIVE_SIM
#include <termios.h>
#include <unistd.h>
#endif

#define INTERVAL_MIN 100U
#define INTERVAL_MAX 10000U
#define INTERVAL_DEFAULT 1000U

static K_MUTEX_DEFINE(screen_lock);
static K_THREAD_STACK_DEFINE(screen_stack, 1024);
static struct k_work_q screen_queue;
static struct k_work_delayable screen_work;
static struct {
    const struct shell *shell;
    unsigned interval;
    char pattern[RT_PIN_PATH];
} screen;

#ifdef CONFIG_BOARD_NATIVE_SIM
static struct termios terminal_saved;
static bool terminal_saved_valid;
#endif

static void draw(struct k_work *work)
{
    ARG_UNUSED(work);
    k_mutex_lock(&screen_lock, K_FOREVER);
    const struct shell *sh = screen.shell;
    if (!sh) {
        k_mutex_unlock(&screen_lock);
        return;
    }

    k_mutex_lock(&rt_lock, K_FOREVER);
    shell_fprintf(sh, SHELL_NORMAL, "\x1b[H\x1b[2J%s  %s  %s\n\n",
                  "I/O monitor", screen.pattern, runtime.active ? "RUNNING" : "STOPPED");
    shell_print(sh, "  %-44s %12s", "Path", "Value");
    unsigned matches = 0;
    char path[RT_PIN_PATH];
    struct rt_state empty = {0};
    for (unsigned i = 0; i < draft.node_count; i++) {
        const struct rt_node *node = &draft.nodes[i];
        const struct rt_state *state = i < runtime.state_count
            ? &runtime.states[i] : &empty;
        for (unsigned j = 0; j < rt_fields(node); j++) {
            struct rt_field field = rt_field(node, j);
            if (field.dir == RT_ARG) {
                continue;
            }
            snprintf(path, sizeof(path), "%s.%s.%s", node->path,
                     field.dir == RT_IN ? "in" : "out", field.name);
            if (!rt_path_match(screen.pattern, path)) {
                continue;
            }
            struct rt_reading reading = rt_read_value(node, state, j);
            if (reading.available) {
                shell_print(sh, "  %-44s %12" PRId64, path, reading.number);
            } else {
                shell_print(sh, "  %-44s %12s", path, "-");
            }
            matches++;
        }
    }
    if (!matches) {
        shell_print(sh, "  (no matches)");
    }
    shell_print(sh, "\nRefresh %u ms   + faster   - slower   q / Ctrl+C exit", screen.interval);
    k_mutex_unlock(&rt_lock);
    k_work_schedule_for_queue(&screen_queue, &screen_work, K_MSEC(screen.interval));
    k_mutex_unlock(&screen_lock);
}

static int terminal_raw(void)
{
#ifdef CONFIG_BOARD_NATIVE_SIM
    if (!isatty(STDIN_FILENO)) {
        return 0;
    }
    if (tcgetattr(STDIN_FILENO, &terminal_saved)) {
        return -errno;
    }
    struct termios raw = terminal_saved;
    raw.c_lflag &= ~(ICANON | ECHO | ISIG | IEXTEN);
    raw.c_iflag &= ~(IXON | ICRNL);
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSANOW, &raw)) {
        return -errno;
    }
    terminal_saved_valid = true;
#endif
    return 0;
}

static void terminal_restore(void)
{
#ifdef CONFIG_BOARD_NATIVE_SIM
    if (terminal_saved_valid) {
        tcsetattr(STDIN_FILENO, TCSANOW, &terminal_saved);
        terminal_saved_valid = false;
    }
#endif
}

static void read_keys(const struct shell *sh, uint8_t *keys, size_t count)
{
    k_mutex_lock(&screen_lock, K_FOREVER);
    for (unsigned i = 0; i < count; i++) {
        switch (keys[i]) {
        case 'q':
        case '\x03':
            screen.shell = NULL;
            k_work_cancel_delayable(&screen_work);
            shell_fprintf(sh, SHELL_NORMAL, "\x1b[?25h\x1b[?1049l");
            shell_set_bypass(sh, NULL);
            terminal_restore();
            k_mutex_unlock(&screen_lock);
            return;
        case '+':
            screen.interval = MAX(INTERVAL_MIN, screen.interval / 2);
            k_work_reschedule_for_queue(&screen_queue, &screen_work, K_NO_WAIT);
            break;
        case '-':
            screen.interval = MIN(INTERVAL_MAX, screen.interval * 2);
            k_work_reschedule_for_queue(&screen_queue, &screen_work, K_NO_WAIT);
            break;
        default:
            break;
        }
    }
    k_mutex_unlock(&screen_lock);
}

static int monitor_start(const struct shell *sh, size_t argc, char **argv)
{
    unsigned first = 1;
    int64_t interval = INTERVAL_DEFAULT;
    if (argc > 1 && !strcmp(argv[1], "--interval")) {
        if (argc < 3 || !rt_parse_value(RT_U32, argv[2], &interval)
            || interval < INTERVAL_MIN || interval > INTERVAL_MAX) {
            shell_error(sh, "Interval must be 100–10000 ms");
            return -EINVAL;
        }
        first = 3;
    }
    if (argc - first > 1) {
        shell_error(sh, "Use monitor [--interval ms] [wildcard]");
        return -EINVAL;
    }
    const char *pattern = argc > first ? argv[first] : "*";
    if (!*pattern || strlen(pattern) >= RT_PIN_PATH) {
        shell_error(sh, "Invalid wildcard");
        return -EINVAL;
    }

    k_mutex_lock(&screen_lock, K_FOREVER);
    if (screen.shell) {
        k_mutex_unlock(&screen_lock);
        shell_error(sh, "Monitor already active");
        return -EBUSY;
    }
    int error = terminal_raw();
    if (error) {
        k_mutex_unlock(&screen_lock);
        shell_error(sh, "Cannot enter raw terminal mode (%d)", error);
        return error;
    }

    strcpy(screen.pattern, pattern);
    screen.interval = interval;
    screen.shell = sh;
    shell_fprintf(sh, SHELL_NORMAL, "\x1b[?1049h\x1b[?25l");
    shell_set_bypass(sh, read_keys);
    k_work_reschedule_for_queue(&screen_queue, &screen_work, K_NO_WAIT);
    k_mutex_unlock(&screen_lock);
    return 0;
}

void cli_monitor_init(void)
{
    k_work_init_delayable(&screen_work, draw);
    k_work_queue_start(&screen_queue, screen_stack, K_THREAD_STACK_SIZEOF(screen_stack),
                       K_PRIO_PREEMPT(8), NULL);
}

static void monitor_port(size_t index, struct shell_static_entry *entry)
{
    static char path[RT_PIN_PATH];
    k_mutex_lock(&rt_lock, K_FOREVER);
    *entry = (struct shell_static_entry){0};
    for (unsigned i = 0; i < draft.node_count && !entry->syntax; i++) {
        const struct rt_node *node = &draft.nodes[i];
        for (unsigned j = 0; j < rt_fields(node); j++) {
            struct rt_field f = rt_field(node, j);
            if (f.dir != RT_ARG && index-- == 0) {
                snprintf(path, sizeof(path), "%s.%s.%s", node->path,
                         f.dir == RT_IN ? "in" : "out", f.name);
                entry->syntax = path;
                break;
            }
        }
    }
    k_mutex_unlock(&rt_lock);
}

SHELL_DYNAMIC_CMD_CREATE(monitor_ports, monitor_port);
SHELL_CMD_REGISTER(monitor, &monitor_ports,
                   "Live I/O table. monitor [--interval ms] [wildcard]", monitor_start);
