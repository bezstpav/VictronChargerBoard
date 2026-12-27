#include "storage.h"
#include "channels.h"

#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <zephyr/sys/util.h>

static void node_release(struct rt_node *node);

static bool name_valid(const char *name)
{
    return rt_path_valid(name) && !strchr(name, '/') && strlen(name) < RT_NAME;
}

void rt_config_free(struct rt_config *cfg)
{
    for (unsigned i = 0; i < cfg->node_count; i++) {
        node_release(&cfg->nodes[i]);
    }
    free(cfg->nodes);
    free(cfg->exposures);
    free(cfg->links);
    free(cfg->servers);
    memset(cfg, 0, sizeof(*cfg));
}

static void shrink(void **ptr, size_t size)
{
    if (!*ptr) {
        return;
    }
    void *resized = realloc(*ptr, size);
    if (resized) {
        *ptr = resized;
    }
}

static void node_release(struct rt_node *node)
{
    if (node->kind->destroy) {
        node->kind->destroy(node);
    }
    if (node->instance.fields_owned && node->instance.fields) {
        for (unsigned i = 0; i < node->instance.field_count; i++) {
            free((void *)node->instance.fields[i].name);
        }
        free(node->instance.fields);
    }
    free(node->params);
    memset(node, 0, sizeof(*node));
}

static const char *node_create(const char *path, const char *type,
                               size_t argc, char **argv)
{
    const struct rt_kind *kind = rt_kind_find(type);
    if (!kind || !rt_path_valid(path)
        || !strcmp(path, "parent") || rt_find(&draft, path) >= 0
        || draft.node_count == RT_NODES) {
        return "Invalid or duplicate instance";
    }
    struct rt_node *nodes = realloc(draft.nodes,
                                    (draft.node_count + 1) * sizeof(*nodes));
    if (!nodes) {
        return "Out of memory";
    }
    draft.nodes = nodes;
    struct rt_node *node = &draft.nodes[draft.node_count++];
    memset(node, 0, sizeof(*node));
    node->kind = kind;
    node->instance.fields = (struct rt_field *)kind->fields;
    node->instance.field_count = kind->field_count;
    strcpy(node->path, path);

    enum rt_status status = kind->create
        ? kind->create(node, argc, argv) : RT_OK;
    if (status != RT_OK) {
        node_release(node);
        draft.node_count--;
        return rt_status_text(status);
    }
    unsigned in = 0, out = 0, arg = 0;
    for (unsigned i = 0; i < node->instance.field_count; i++) {
        enum rt_dir dir = node->instance.fields[i].dir;
        in += dir == RT_IN;
        out += dir == RT_OUT;
        arg += dir == RT_ARG;
    }
    node->instance.in_count = in;
    node->instance.out_count = out;
    node->instance.arg_count = arg;
    size_t size = node->instance.field_count * sizeof(union rt_value);
    node->params = size ? malloc(size) : NULL;
    if (size && !node->params) {
        node_release(node);
        draft.node_count--;
        return "Out of memory";
    }
    for (unsigned i = 0; i < node->instance.field_count; i++) {
        struct rt_field *field = &node->instance.fields[i];
        rt_set_value(&node->params[i], field->type, field->initial);
    }
    return NULL;
}

static const char *node_create_child(const char *parent_path, const char *name,
                                     const char *type)
{
    if (!name_valid(name)) {
        return "Invalid child name";
    }
    if (rt_find(&draft, parent_path) < 0) {
        return "Unknown parent";
    }
    const struct rt_kind *kind = rt_kind_find(type);
    if (!kind || !kind->charger) {
        return "Type is not a charger";
    }
    char path[RT_PATH];
    int length = snprintf(path, sizeof(path), "%s/%s", parent_path, name);
    if (length < 0 || (size_t)length >= sizeof(path)) {
        return "Child path too long";
    }
    if (rt_find(&draft, path) >= 0) {
        return "Invalid or duplicate instance";
    }
    return node_create(path, type, 0, NULL);
}

static const char *node_command(size_t argc, char **argv)
{
    if (argc >= 4 && !strcmp(argv[1], "create")) {
        return node_create(argv[2], argv[3], argc - 4, argv + 4);
    }
    if (argc < 3) {
        return "Missing instance";
    }
    int id = rt_find(&draft, argv[2]);
    if (id < 0) {
        return "Unknown instance";
    }
    struct rt_node *node = &draft.nodes[id];
    if (argc == 3 && !strcmp(argv[1], "delete")) {
        // Unresolved links and children fail validation until explicitly detached.
        node_release(node);
        memmove(node, node + 1, (draft.node_count - id - 1) * sizeof(*node));
        draft.node_count--;
        if (!draft.node_count) {
            free(draft.nodes);
            draft.nodes = NULL;
        } else {
            shrink((void **)&draft.nodes, draft.node_count * sizeof(*draft.nodes));
        }
        return NULL;
    }
    if (argc == 5 && !strcmp(argv[1], "set")) {
        int i = rt_field_find(node, RT_ARG, argv[3]);
        if (i < 0) {
            return "Unknown parameter";
        }
        struct rt_field f = rt_field(node, i);
        int64_t value;
        if (!rt_parse_value(f.type, argv[4], &value) || value < f.min || value > f.max) {
            return "Value does not fit parameter type or range";
        }
        if (runtime.active) {
            if (!strncmp(node->kind->name, "const_", 6)) {
                return "Stop the simulation before changing a constant";
            }
            int running_id = rt_find(&draft, node->path);
            if (running_id < 0 || draft.nodes[running_id].kind != node->kind) {
                return "Stop the simulation before changing this parameter";
            }
            struct rt_node *running = &draft.nodes[running_id];
            rt_set_value(&running->params[i], f.type, value);
        }
        rt_set_value(&node->params[i], f.type, value);
        runtime.arg_changed = true;
        return NULL;
    }
    return "Unknown object or function command";
}

static const char *link_command(size_t argc, char **argv)
{
    if (argc == 4 && !strcmp(argv[1], "connect")) {
        if (draft.link_count == RT_LINKS || strlen(argv[2]) >= RT_PIN_PATH
            || strlen(argv[3]) >= RT_PIN_PATH) {
            return "Link capacity or path limit exceeded";
        }
        for (unsigned i = 0; i < draft.link_count; i++) {
            if (!strcmp(draft.links[i].target, argv[3])) {
                return "Input already connected";
            }
        }
        struct rt_link *links = realloc(draft.links,
                                        (draft.link_count + 1) * sizeof(*links));
        if (!links) {
            return "Out of memory";
        }
        draft.links = links;
        struct rt_link *link = &draft.links[draft.link_count++];
        strcpy(link->source, argv[2]);
        strcpy(link->target, argv[3]);
        return NULL;
    }
    if (argc == 3 && !strcmp(argv[1], "disconnect")) {
        for (unsigned i = 0; i < draft.link_count; i++) {
            struct rt_link *link = &draft.links[i];
            if (!strcmp(link->target, argv[2])) {
                memmove(link, link + 1, (draft.link_count - i - 1) * sizeof(*link));
                draft.link_count--;
                if (!draft.link_count) {
                    free(draft.links);
                    draft.links = NULL;
                } else {
                    shrink((void **)&draft.links,
                           draft.link_count * sizeof(*draft.links));
                }
                return NULL;
            }
        }
        return "Unknown input link";
    }
    return "Unknown link command";
}

static const char *server_command(size_t argc, char **argv)
{
    if (argc == 5 && !strcmp(argv[2], "add")) {
        int64_t channel_index;
        if (!name_valid(argv[3]) || !rt_parse_value(RT_U16, argv[4], &channel_index)
            || channel_index < 0 || channel_index >= rt_channel_count()
            || rt_server_find(&draft, argv[3]) >= 0 || draft.server_count == RT_SERVERS) {
            return "Invalid server or channel index";
        }
        struct rt_server *servers = realloc(draft.servers,
                                            (draft.server_count + 1) * sizeof(*servers));
        if (!servers) {
            return "Out of memory";
        }
        draft.servers = servers;
        struct rt_server *server = &draft.servers[draft.server_count++];
        *server = (struct rt_server){.slave_id = 1, .channel_index = channel_index};
        strcpy(server->name, argv[3]);
        return NULL;
    }
    if (argc < 4) {
        return "Missing server";
    }
    int id = rt_server_find(&draft, argv[3]);
    if (id < 0) {
        return "Unknown Modbus server";
    }
    struct rt_server *server = &draft.servers[id];
    if (argc == 4 && !strcmp(argv[2], "delete")) {
        memmove(server, server + 1, (draft.server_count - id - 1) * sizeof(*server));
        draft.server_count--;
        if (!draft.server_count) {
            free(draft.servers);
            draft.servers = NULL;
        } else {
            shrink((void **)&draft.servers,
                   draft.server_count * sizeof(*draft.servers));
        }
        return NULL;
    }
    if (argc != 6 || strcmp(argv[2], "set")) {
        return "Use modbus server set <name> <channel|slave_id> <value>";
    }
    int64_t value;
    if (!strcmp(argv[4], "slave_id") && rt_parse_value(RT_U16, argv[5], &value)
        && value >= 1 && value <= 247) {
        server->slave_id = value;
        return NULL;
    }
    if (!strcmp(argv[4], "channel") && rt_parse_value(RT_U16, argv[5], &value)
        && value >= 0 && value < rt_channel_count()) {
        server->channel_index = value;
        return NULL;
    }
    return "Invalid server parameter or channel index";
}

static void rollback_exposures(unsigned count)
{
    draft.exposure_count = count;
    if (!count) {
        free(draft.exposures);
        draft.exposures = NULL;
    } else {
        shrink((void **)&draft.exposures,
               count * sizeof(*draft.exposures));
    }
}

static uint32_t exposure_end(const struct rt_exposure *exposure)
{
    unsigned node, field;
    if (rt_field_path_find(&draft, exposure->path, &node, &field)) {
        return exposure->start;
    }
    return exposure->start + rt_words(rt_field(&draft.nodes[node], field).type);
}

static uint32_t next_exposure_index(void)
{
    uint32_t end = 0;
    for (unsigned i = 0; i < draft.exposure_count; i++) {
        end = MAX(end, exposure_end(&draft.exposures[i]));
    }
    return end;
}

static const char *expose_path(const char *pattern, int64_t start, bool auto_index)
{
    unsigned old_exposures = draft.exposure_count;
    uint32_t cursor = auto_index ? next_exposure_index() : start;
    uint32_t relative = 0;
    unsigned matches = 0;
    char path[RT_PIN_PATH];

    for (unsigned i = 0; i < draft.node_count; i++) {
        const struct rt_node *node = &draft.nodes[i];
        for (unsigned j = 0; j < rt_fields(node); j++) {
            struct rt_field field = rt_field(node, j);
            int length;
            if (field.dir == RT_ARG) {
                length = snprintf(path, sizeof(path), "%s.%s", node->path, field.name);
            } else {
                length = snprintf(path, sizeof(path), "%s.%s.%s", node->path,
                                  field.dir == RT_IN ? "in" : "out", field.name);
            }
            if (length < 0 || (size_t)length >= sizeof(path) || !rt_path_match(pattern, path)) {
                continue;
            }
            if (field.dir == RT_ARG && !strncmp(node->kind->name, "const_", 6)) {
                if (strchr(pattern, '*')) {
                    continue;
                }
                rollback_exposures(old_exposures);
                return "const ARG cannot be exposed";
            }
            for (unsigned k = 0; k < draft.exposure_count; k++) {
                if (!strcmp(draft.exposures[k].path, path)) {
                    rollback_exposures(old_exposures);
                    return "Exposure path already exists";
                }
            }
            unsigned width = rt_words(field.type);
            uint32_t address = auto_index ? cursor : start + relative;
            if (address + width > 65536U) {
                rollback_exposures(old_exposures);
                return "Exposure exceeds address space";
            }
            if (draft.exposure_count == RT_EXPOSURES) {
                rollback_exposures(old_exposures);
                return "Exposure capacity reached";
            }
            struct rt_exposure *exposures = realloc(
                draft.exposures, (draft.exposure_count + 1) * sizeof(*exposures));
            if (!exposures) {
                rollback_exposures(old_exposures);
                return "Out of memory";
            }
            draft.exposures = exposures;
            struct rt_exposure *exposure = &draft.exposures[draft.exposure_count++];
            *exposure = (struct rt_exposure){.start = address};
            strcpy(exposure->path, path);
            cursor = address + width;
            relative += width;
            matches++;
        }
    }
    if (!matches) {
        rollback_exposures(old_exposures);
        return "No matching exposure path";
    }
    const char *error = rt_mb_validate(&draft);
    if (error) {
        rollback_exposures(old_exposures);
    }
    return error;
}

const char *rt_config_command(size_t argc, char **argv)
{
    if (argc < 2) {
        return "Missing command";
    }
    const char *group = argv[0];
    if (!strcmp(group, "object")) {
        return node_command(argc, argv);
    }
    if (!strcmp(group, "link")) {
        return link_command(argc, argv);
    }
    if (!strcmp(group, "child")) {
        if (argc == 5 && !strcmp(argv[1], "create")) {
            return node_create_child(argv[2], argv[3], argv[4]);
        }
        return "Use child create <parent> <name> <charger-type>";
    }
    if (!strcmp(group, "modbus")) {
        if (!strcmp(argv[1], "server")) {
            return server_command(argc, argv);
        }
        if ((argc == 3 || argc == 4) && !strcmp(argv[1], "expose")) {
            if (!*argv[2] || strlen(argv[2]) >= RT_PIN_PATH) {
                return "Invalid exposure path";
            }
            int64_t start = 0;
            if (argc == 4 && !rt_parse_value(RT_U16, argv[3], &start)) {
                return "Invalid start index";
            }
            return expose_path(argv[2], start, argc == 3);
        }
        if (argc == 3 && !strcmp(argv[1], "unexpose")) {
            unsigned removed = 0;
            for (unsigned i = 0; i < draft.exposure_count;) {
                if (rt_path_match(argv[2], draft.exposures[i].path)) {
                    draft.exposure_count--;
                    memmove(&draft.exposures[i], &draft.exposures[i + 1],
                            (draft.exposure_count - i) * sizeof(draft.exposures[0]));
                    removed++;
                } else {
                    i++;
                }
            }
            if (removed) {
                if (!draft.exposure_count) {
                    free(draft.exposures);
                    draft.exposures = NULL;
                } else {
                    shrink((void **)&draft.exposures,
                           draft.exposure_count * sizeof(*draft.exposures));
                }
            }
            return removed ? NULL : "Unknown exposure";
        }
    }
    return "Unknown configuration command";
}

const char *rt_config_path(void)
{
    const char *path = getenv("VCB_CONFIG");
    return path && *path ? path : "charger-startup.cfg";
}

int rt_config_write(FILE *file, const struct rt_config *cfg)
{
    fputs("# Charger runtime configuration v5 - direct I/O and typed ARG exposures\n", file);
    for (unsigned i = 0; i < cfg->node_count; i++) {
        const struct rt_node *node = &cfg->nodes[i];
        const char *slash = strchr(node->path, '/');
        if (slash) {
            fprintf(file, "child create %.*s %s %s\n", (int)(slash - node->path),
                    node->path, slash + 1, node->kind->name);
        } else {
            fprintf(file, "object create %s %s\n", node->path, node->kind->name);
        }
        for (unsigned j = 0; j < node->kind->field_count; j++) {
            struct rt_field f = rt_field(node, j);
            if (f.dir == RT_ARG && rt_parameter(node, j) != f.initial) {
                fprintf(file, "object set %s %s %" PRId64 "\n", node->path, f.name,
                        rt_parameter(node, j));
            }
        }
    }
    for (unsigned i = 0; i < cfg->exposure_count; i++) {
        fprintf(file, "modbus expose %s %u\n",
                cfg->exposures[i].path, cfg->exposures[i].start);
    }
    for (unsigned i = 0; i < cfg->link_count; i++) {
        fprintf(file, "link connect %s %s\n", cfg->links[i].source, cfg->links[i].target);
    }
    for (unsigned i = 0; i < cfg->server_count; i++) {
        const struct rt_server *s = &cfg->servers[i];
        fprintf(file, "modbus server add %s %u\n", s->name, s->channel_index);
        fprintf(file, "modbus server set %s slave_id %u\n", s->name, s->slave_id);
    }
    return ferror(file) ? -EIO : 0;
}

static bool save_pending;

static int config_save_now(void)
{
    const char *path = rt_config_path();
    char tmp[512];
    int length = snprintf(tmp, sizeof(tmp), "%s.tmp.XXXXXX", path);
    if (length < 0 || length >= sizeof(tmp)) {
        return -ENAMETOOLONG;
    }
    // The caller holds rt_lock while stopped or at the end of a complete cycle.
    struct rt_schedule schedule;
    if (rt_validate(&draft, &schedule)) {
        return -EINVAL;
    }

    int fd = mkstemp(tmp);
    if (fd < 0) {
        return -errno;
    }
    FILE *file = fdopen(fd, "w");
    if (!file) {
        int error = errno;
        close(fd);
        unlink(tmp);
        return -error;
    }
    int rc = rt_config_write(file, &draft);
    if (!rc && (fflush(file) || fsync(fd))) {
        rc = -EIO;
    }
    if (fclose(file) && !rc) {
        rc = -EIO;
    }
    if (!rc && rename(tmp, path)) {
        rc = -errno;
    }
    if (rc) {
        unlink(tmp);
    }
    return rc;
}

int rt_config_save(void)
{
    if (runtime.active) {
        save_pending = true;
        return 0;
    }
    save_pending = false;
    return config_save_now();
}

int rt_config_save_cycle_end(void)
{
    if (!save_pending) {
        return 0;
    }
    save_pending = false;
    return config_save_now();
}

int rt_config_restore(void)
{
    FILE *file = fopen(rt_config_path(), "r");
    if (!file) {
        return -errno;
    }
    // A failed load frees the partial graph and leaves the stopped runtime empty.
    memset(&draft, 0, sizeof(draft));
    char line[256];
    const char *error = NULL;
    while (fgets(line, sizeof(line), file)) {
        if (!strchr(line, '\n') && !feof(file)) {
            error = "Startup configuration line too long";
            break;
        }
        char *argv[16], *save;
        size_t argc = 0;
        for (char *word = strtok_r(line, " \t\r\n", &save); word && *word != '#';
             word = strtok_r(NULL, " \t\r\n", &save)) {
            if (argc == ARRAY_SIZE(argv)) {
                error = "Too many configuration arguments";
                break;
            }
            argv[argc++] = word;
        }
        if (!error && argc) {
            error = rt_config_command(argc, argv);
        }
        if (error) {
            break;
        }
    }
    if (ferror(file)) {
        error = "Cannot read startup configuration";
    }
    fclose(file);
    if (!error) {
        error = rt_apply();
    }
    if (error) {
        fprintf(stderr, "%s\n", error);
        rt_config_free(&draft);
        return -EINVAL;
    }
    return 0;
}
