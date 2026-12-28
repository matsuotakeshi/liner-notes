#include "session_batch_request.h"
#include "vault_commands.h"
#include <string.h>

BatchIds session_batch_apply_match(BatchSelection *batch, const OperationFeedback *feedback) {
    BatchIds selected = {.count = feedback->count};
    memcpy(selected.ids, feedback->ids, sizeof(selected.ids));
    batch_replace(batch, &selected);
    return selected;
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
