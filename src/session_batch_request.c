#define _POSIX_C_SOURCE 200809L
#include "session_batch_request.h"
#include "runtime_limits.h"
#include "bounded_text.h"
#include "session_vault_request.h"
#include "vault_types.h"
#include "vault_commands.h"
#include <string.h>

int session_batch_edit(BatchSelection *batch, SessionBatchEdit edit, uint32_t id) {
    if (edit == SESSION_BATCH_CLEAR) {
        if (id) {
            return 0;
        }
        batch_reset(batch);
        return 1;
    }
    if (!id || id > VAULT_ID_MAX) {
        return 0;
    }
    if (edit == SESSION_BATCH_ADD) {
        return batch_add(batch, id, ln_batch_file_limit());
    }
    if (edit != SESSION_BATCH_REMOVE) {
        return 0;
    }
    batch_remove(batch, id);
    return 1;
}

BatchIds session_batch_apply_match(BatchSelection *batch, const OperationFeedback *feedback) {
    BatchIds selected = {.count = feedback->count};
    memcpy(selected.ids, feedback->ids, sizeof(selected.ids));
    batch_replace(batch, &selected);
    return selected;
}

int session_batch_match_request(OperationRequest *request, const char *path, const char *pattern) {
    size_t prefix = bounded_text_length(path, VAULT_CATEGORY_BYTES + 1);
    size_t size = bounded_text_length(pattern, BOARD_TITLE + 1);
    if (!prefix || prefix > VAULT_CATEGORY_BYTES || !size || size > BOARD_TITLE ||
        !session_vault_pair(request, path, prefix, pattern, size)) {
        return 0;
    }
    request->op = 'Y';
    request->action = VAULT_CMD_MATCH;
    return 1;
}

void session_batch_copy_request(OperationRequest *request, const BatchSelection *batch,
                                uint32_t next) {
    request->op = 'Y';
    request->action = VAULT_CMD_COPY;
    request->number = next;
    strcpy(request->body, batch->copy_path);
}

int session_batch_start_copy(OperationRequest *request, BatchSelection *batch, const char *path) {
    uint32_t next;
    int state = batch_copy_begin(batch, path, &next);
    if (state > 0) {
        session_batch_copy_request(request, batch, next);
    }
    return state;
}
