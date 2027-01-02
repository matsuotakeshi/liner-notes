#include "connector_core.h"
#include <stdlib.h>
#include <string.h>

/* Both discard and successful transfer of ownership leave the receiver idle.
 * The caller handles the contents before releasing or passing on the buffer. */
static char *detach_block(ConnectorBlock *block) {
    char *data = block->data;
    memset(block, 0, sizeof(*block));
    return data;
}

void connector_block_clear(ConnectorBlock *block) {
    /* A partially received update can contain private mail. */
    if (block->data && block->kind == CONNECTOR_UPDATE_BLOCK) {
        volatile char *p = block->data;
        for (size_t i = 0; i < block->used; i++) {
            p[i] = 0;
        }
    }
    free(detach_block(block));
}

static size_t block_limit(ConnectorBlockKind kind) {
    switch (kind) {
    case CONNECTOR_FILE_BLOCK:
        return CONNECTOR_FILE_BLOCK_MAX;
    case CONNECTOR_LINK_BLOCK:
        return CONNECTOR_LINK_BLOCK_MAX;
    case CONNECTOR_UPDATE_BLOCK:
        return CONNECTOR_UPDATE_BLOCK_MAX;
    }
    return 0;
}

int connector_block_begin(ConnectorBlock *block, ConnectorBlockKind kind, size_t size,
                          uint64_t now) {
    connector_block_clear(block);
    if (!size || size > block_limit(kind)) {
        return 0;
    }
    block->data = malloc(size + 1);
    if (!block->data) {
        return -1;
    }
    block->size = size;
    block->kind = kind;
    block->deadline = now + 60000;
    return 1;
}
int connector_block_append(ConnectorBlock *block, const char *data, size_t size) {
    if (!block->data || block->used > block->size || size > block->size - block->used) {
        connector_block_clear(block);
        return -1;
    }
    if (size) {
        memcpy(block->data + block->used, data, size);
    }
    block->used += size;
    return block->used == block->size;
}
char *connector_block_take(ConnectorBlock *block, ConnectorBlockKind *kind) {
    if (!block->data || block->used != block->size) {
        return NULL;
    }
    block->data[block->used] = 0;
    *kind = block->kind;
    return detach_block(block);
}
int connector_block_expired(const ConnectorBlock *block, uint64_t now) {
    return block->data && now >= block->deadline;
}
void connector_reader_touch(ConnectorReader *reader, uint64_t now) {
    reader->deadline = now + 60000;
}
void connector_reader_enter(ConnectorReader *reader, uint64_t now) {
    memset(reader, 0, sizeof(*reader));
    connector_reader_touch(reader, now);
}
int connector_reader_expired(const ConnectorReader *reader, uint64_t now) {
    return now >= reader->deadline;
}

/* Decode only a complete, nonempty payload. A successful frame borrows the
 * reader's bytes until the next feed. Never publish a partially decoded ID. */
static int decode_payload(const unsigned char *p, size_t n, ConnectorFrame *frame) {
    if (*p == 'Q' && n == 1) {
        frame->kind = 'Q';
    } else if (*p == 'L' && n > 1 && !memchr(p + 1, 0, n - 1) && !memchr(p + 1, '\r', n - 1) &&
               !memchr(p + 1, '\n', n - 1)) {
        frame->kind = 'L';
        frame->data = p + 1;
        frame->size = n - 1;
    } else if (binary_v1_file_request(*p, n)) {
        frame->kind = *p;
        frame->id = binary_v1_read_u32(p + BINARY_V1_ID_AT);
        frame->offset = binary_v1_read_u32(p + BINARY_V1_OFFSET_AT);
        frame->data = p + BINARY_V1_FILE_HEADER;
        frame->size = n - BINARY_V1_FILE_HEADER;
    } else {
        return -1;
    }
    return 1;
}

int connector_reader_feed(ConnectorReader *reader, unsigned char byte, uint64_t now,
                          ConnectorFrame *frame) {
    memset(frame, 0, sizeof(*frame));
    if (!reader->used) {
        if (byte != '~') {
            return -1;
        }
        reader->deadline = now + 15000;
    }
    if (reader->used >= sizeof(reader->bytes)) {
        return -1;
    }
    reader->bytes[reader->used++] = byte;
    if (reader->used == BINARY_V1_PREFIX_BYTES) {
        reader->length = binary_v1_read_u32(reader->bytes + 1);
        if (!reader->length || reader->length > CONNECTOR_FRAME_MAX) {
            return -1;
        }
    }
    if (reader->used < BINARY_V1_PREFIX_BYTES ||
        reader->used < BINARY_V1_PREFIX_BYTES + reader->length) {
        return 0;
    }
    reader->used = 0;
    connector_reader_touch(reader, now);
    return decode_payload(reader->bytes + BINARY_V1_PREFIX_BYTES, reader->length, frame);
}

int connector_frame_encode(unsigned char kind, const void *data, size_t size, size_t maximum,
                           unsigned char *out, size_t capacity, size_t *written) {
    *written = 0;
    size_t tag = kind ? 1 : 0;
    if (size > UINT32_MAX - tag) {
        return 0;
    }
    size_t length = size + tag;
    if (!length || length > maximum || capacity < BINARY_V1_PREFIX_BYTES ||
        length > capacity - BINARY_V1_PREFIX_BYTES) {
        return 0;
    }
    out[0] = '~';
    binary_v1_write_u32(out + 1, (uint32_t)length);
    if (kind) {
        out[BINARY_V1_PREFIX_BYTES] = kind;
    }
    if (size) {
        memcpy(out + BINARY_V1_PREFIX_BYTES + tag, data, size);
    }
    *written = length + BINARY_V1_PREFIX_BYTES;
    return 1;
}
