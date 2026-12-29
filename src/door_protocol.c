#include "door_protocol.h"
#include <stdio.h>
#include <string.h>

int door_protocol_list(const DoorListing *listing, char *out, size_t size) {
    if (!out || !size) {
        return 0;
    }
    out[0] = 0;
    if (listing->count > DOOR_CATALOG_LIMIT) {
        return 0;
    }
    size_t used = 0;
    int n = snprintf(out, size, "GAMES\r\n");
    if (n < 0 || (size_t)n >= size) {
        goto full;
    }
    used = (size_t)n;
    for (unsigned i = 0; i < listing->count; i++) {
        const DoorSummary *game = &listing->games[i];
        n = snprintf(out + used, size - used, "GAME %u %u %s\r\n", game->id, game->seconds,
                     game->title);
        if (n < 0 || (size_t)n >= size - used) {
            goto full;
        }
        used += (size_t)n;
    }
    n = snprintf(out + used, size - used, "END GAMES\r\n");
    if (n < 0 || (size_t)n >= size - used) {
        goto full;
    }
    return 1;
full:
    memset(out, 0, size);
    return 0;
}

const char *door_protocol_launch_error(DoorRequestError error) {
    return error == DOOR_REQUEST_FULL ? "ERR game busy\r\n" : "ERR game unavailable\r\n";
}

int door_protocol_area_selector(const unsigned char *bytes, size_t length, size_t *matched) {
    static const char prefix[] = "\r\nAREA-WEB/1 SELECT\r\n";
    const size_t prefix_length = sizeof(prefix) - 1;
    size_t remaining = prefix_length - *matched;
    if (length > remaining) {
        length = remaining;
    }
    if (memcmp(bytes, prefix + *matched, length)) {
        return -1;
    }
    *matched += length;
    return *matched == prefix_length;
}
