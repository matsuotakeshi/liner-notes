#include "door_core.h"
#include "app_limits.h"
#include <stdlib.h>
#include <string.h>

void door_core_clear(DoorCatalog *catalog) {
    memset(catalog, 0, sizeof(*catalog));
}
static int invalid(DoorCatalog *catalog) {
    door_core_clear(catalog);
    return 0;
}

/* The first six fields are mandatory. An absent seventh field denotes a legacy
 * entry without slot management. An explicit empty seventh field is invalid. */
static int split_fields(char *line, char *parts[6], char **options, DoorRoute *route) {
    for (unsigned i = 0; i < 5; i++) {
        parts[i] = line;
        char *bar = strchr(line, '|');
        if (!bar) {
            return 0;
        }
        *bar = 0;
        line = bar + 1;
    }
    parts[5] = line;
    char *tail = strchr(line, '|');
    if (!tail) {
        *options = NULL;
        return 1;
    }
    *tail++ = 0;
    *options = tail;
    char *suffix = strchr(tail, '|');
    if (!suffix) {
        return 1;
    }
    *suffix++ = 0;
    if (strcmp(suffix, "route=areapc88")) {
        return 0;
    }
    *route = DOOR_ROUTE_AREAPC88;
    return 1;
}

static int parse_limits(DoorSpec *game, char *const parts[6]) {
    unsigned *numbers[] = {&game->id, &game->level, &game->seconds};
    for (unsigned i = 0; i < 3; i++) {
        char *end;
        unsigned long value = strtoul(parts[i], &end, 10);
        if (*parts[i] < '0' || *parts[i] > '9' || *end || value > 86400) {
            return 0;
        }
        *numbers[i] = (unsigned)value;
    }
    return game->id && game->level <= 5 && game->seconds;
}

static int parse_slots(DoorSpec *game, const char *options) {
    if (!options) {
        return 1;
    }
    const char *value;
    if (!strncmp(options, "dorinfo1:", 9)) {
        game->drop = 1;
        value = options + 9;
    } else if (!strncmp(options, "none:", 5)) {
        value = options + 5;
    } else {
        return 0;
    }
    char *end;
    unsigned long slots = strtoul(value, &end, 10);
    unsigned maximum = game->route == DOOR_ROUTE_AREAPC88 ? AREA_DOOR_SLOTS_MAX : 32;
    if (*value < '1' || *value > '9' || *end || slots < 1 || slots > maximum) {
        return 0;
    }
    game->slots = (unsigned)slots;
    return 1;
}

static int valid_target(const DoorSpec *game, const char *exe, const char *dir) {
    if (game->route == DOOR_ROUTE_AREAPC88) {
        return game->id == DOOR_AREAPC88_ID && !game->drop && game->slots && !strcmp(exe, "-") &&
               !strcmp(dir, "-");
    }
    return exe[0] == '/' && dir[0] == '/';
}

static int parse_game(char *line, DoorSpec *game) {
    char *parts[6], *options;
    if (!split_fields(line, parts, &options, &game->route) || !parse_limits(game, parts)) {
        return 0;
    }
    const char *exe = parts[3], *dir = parts[4], *title = parts[5];
    if (strlen(exe) >= sizeof(game->exe) || strlen(dir) >= sizeof(game->dir) || !*title ||
        strlen(title) >= sizeof(game->title)) {
        return 0;
    }
    if (!parse_slots(game, options) || !valid_target(game, exe, dir)) {
        return 0;
    }
    for (const unsigned char *q = (const unsigned char *)title; *q; q++) {
        if (*q < 32 || *q == 127) {
            return 0;
        }
    }
    strcpy(game->exe, exe);
    strcpy(game->dir, dir);
    strcpy(game->title, title);
    return 1;
}

int door_core_add(DoorCatalog *catalog, const char *source, DoorPathCheck check, void *context) {
    char line[DOOR_CONFIG_LINE_SIZE];
    DoorSpec game = {0};
    if (!source || strlen(source) >= sizeof(line)) {
        return invalid(catalog);
    }
    if (!*source || *source == '#') {
        return 1;
    }
    if (catalog->count == DOOR_CATALOG_LIMIT) {
        return invalid(catalog);
    }
    strcpy(line, source);
    if (!parse_game(line, &game) || door_core_find(catalog, game.id) || !check ||
        !check(context, &game)) {
        return invalid(catalog);
    }
    catalog->games[catalog->count++] = game;
    return 1;
}
void door_core_list(const DoorCatalog *catalog, unsigned level, DoorListing *listing) {
    memset(listing, 0, sizeof(*listing));
    for (unsigned i = 0; i < catalog->count; i++) {
        if (level >= catalog->games[i].level) {
            const DoorSpec *game = &catalog->games[i];
            DoorSummary *item = &listing->games[listing->count++];
            item->id = game->id;
            item->seconds = game->seconds;
            strcpy(item->title, game->title);
        }
    }
}
const DoorSpec *door_core_find(const DoorCatalog *catalog, unsigned id) {
    for (unsigned i = 0; i < catalog->count; i++) {
        if (catalog->games[i].id == id) {
            return &catalog->games[i];
        }
    }
    return NULL;
}
const DoorSpec *door_core_launch(const DoorCatalog *catalog, unsigned id, unsigned level,
                                 uint32_t user, int is_root) {
    const DoorSpec *game = door_core_find(catalog, id);
    return user && !is_root && game && level >= game->level ? game : NULL;
}
