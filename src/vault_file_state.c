#include "vault_file_state.h"
#include "vault_policy.h"
#include <string.h>

/* Legacy hides carry a copy of the original entry without its category.
 * Restore only that field before performing the original full comparison. */
static int hide_legacy_entry(VaultFileState *file, VaultEntry *entry, VaultEvent *event) {
    if (!file->entry.id || file->hidden) {
        return 0;
    }
    strcpy(entry->category, file->entry.category);
    if (memcmp(entry, &file->entry, sizeof(*entry))) {
        return 0;
    }
    file->hidden = 1;
    strcpy(event->actor, "unknown");
    return 1;
}

int vault_file_apply_entry(VaultFileState *file, VaultActiveUploads *active, VaultEntry *entry,
                           VaultEvent *event) {
    switch (event->action) {
    case 'D':
        return hide_legacy_entry(file, entry, event);
    case 'R':
        if (active->count >= VAULT_UPLOADS) {
            return 0;
        }
        file->upload = *entry;
        file->state = VAULT_UPLOAD_ACTIVE;
        active->ids[active->count++] = entry->id;
        break;
    case 'A':
        file->entry = *entry;
        break;
    default:
        return 0;
    }
    event->at = entry->created;
    strcpy(event->actor, entry->publisher);
    return 1;
}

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

/* Reverse the upload transition. Commit replaces the original timestamp,
 * and an owner change must follow commit so the uploader still matches.
 * Active reservations keep their outcome slot without emitting an outcome.
 */
int vault_file_snapshot(const VaultFileState *file, VaultFileSnapshot *out) {
    if (!file->entry.id && !file->upload.id) {
        return 0;
    }
    *out = (VaultFileSnapshot){0};
    out->protocol = *file->protocol ? file->protocol : NULL;
    out->reservation = file->upload.id != 0;
    if (!out->reservation) {
        out->registration = file->entry;
    } else if (file->state == VAULT_UPLOAD_COMMITTED) {
        out->registration = file->entry;
        strcpy(out->registration.publisher, file->upload.publisher);
        out->registration.created = file->upload.created;
        out->outcome = 'P';
        out->outcome_time = file->entry.created;
    } else {
        out->registration = file->upload;
        if (file->state == VAULT_UPLOAD_CANCELLED) {
            out->outcome = 'X';
        }
    }
    if (file->entry.id) {
        if (out->reservation && strcmp(file->upload.publisher, file->entry.publisher)) {
            out->owner = file->entry.publisher;
        }
        out->ascii = file->entry.ascii;
        if (file->deleted || file->hidden) {
            out->visibility = file->deleted ? 'F' : 'H';
        }
    }
    return 1;
}
