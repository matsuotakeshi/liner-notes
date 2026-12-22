#include "vault_file_state.h"
#include "vault_policy.h"
#include <string.h>

static int apply_upload_event(VaultActiveUploads *active, VaultFileState *file,
                              const VaultEvent *event) {
    if (file->state != VAULT_UPLOAD_ACTIVE || *event->after) {
        return 0;
    }
    unsigned slot = 0;
    while (slot < active->count && active->ids[slot] != event->file) {
        slot++;
    }
    if (slot == active->count) {
        return 0;
    }
    if (event->action == 'P') {
        if (strcmp(event->actor, file->upload.publisher)) {
            return 0;
        }
        file->entry = file->upload;
        file->entry.created = event->at;
        file->state = VAULT_UPLOAD_COMMITTED;
    } else {
        file->state = VAULT_UPLOAD_CANCELLED;
    }
    active->count--;
    for (; slot < active->count; slot++) {
        active->ids[slot] = active->ids[slot + 1];
    }
    return 1;
}

/** Apply a validated file event after checking the current entry state. */
static int apply_entry_change(VaultFileState *file, VaultEvent *event) {
    VaultEntry *entry = &file->entry;
    const char *value = event->after;
    if (!entry->id || file->deleted) {
        return 0;
    }
    switch (event->action) {
    case 'F':
        if (*value) {
            return 0;
        }
        file->deleted = file->hidden = 1;
        return 1;
    case 'S':
        if (!file->hidden || *value) {
            return 0;
        }
        file->hidden = 0;
        return 1;
    case VAULT_EDIT_OWNER:
        strcpy(event->before, entry->publisher);
        strcpy(entry->publisher, value);
        return 1;
    case VAULT_EDIT_NAME:
        strcpy(event->before, entry->name);
        strcpy(entry->name, value);
        return 1;
    case VAULT_EDIT_ASCII:
        entry->ascii = *value == '1';
        return 1;
    case VAULT_EDIT_DESCRIPTION:
        if (!strcmp(entry->description, value)) {
            return 0;
        }
        strcpy(event->before, entry->description);
        strcpy(entry->description, value);
        return 1;
    case 'H':
        if (file->hidden || *value) {
            return 0;
        }
        file->hidden = 1;
        return 1;
    case 'C':
        if (file->hidden || !strcmp(entry->category, value)) {
            return 0;
        }
        strcpy(event->before, entry->category);
        strcpy(entry->category, value);
        return 1;
    default:
        return 0;
    }
}

/* Journal decoding already validates the category character set. Both live
 * uploads and replay (including COPY records) require a nonempty label. */
int vault_protocol_fits(const char *label) {
    return *label && strlen(label) <= VAULT_PROTOCOL_BYTES;
}

int vault_file_apply_event(VaultFileState *file, VaultActiveUploads *active, VaultEvent *event) {
    const char *value = event->after;
    if (event->action == 'Q') {
        if ((!file->entry.id && !file->upload.id) || !vault_protocol_fits(value)) {
            return 0;
        }
        strcpy(event->before, file->protocol);
        strcpy(file->protocol, value);
        return 1;
    }
    if (event->action == 'P' || event->action == 'X') {
        return apply_upload_event(active, file, event);
    }
    return apply_entry_change(file, event);
}
