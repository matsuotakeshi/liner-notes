/** @file
 * @brief Offline projection of a locked vault into an exclusive new index.
 *
 * Only the copy receives synthetic records. Never install a partial snapshot
 * or replace the source journal, which retains the original audit trail.
 */
#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "vault.h"
#include "vault_index.h"
#include "vault_files.h"
#include "vault_policy.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <io.h>
#define CLOSE _close
#define SYNC _commit
#else
#include <unistd.h>
#define CLOSE storage_close
#define SYNC storage_sync
#endif

/* Synthetic metadata in a compact index. Upload outcomes keep their uploader. */
static const VaultEventOrigin snapshot_origin = {.actor = "snapshot", .at = 0};

typedef struct {
    char action;
    const char *value;
    int present;
} SnapshotField;

/* Only synthetic attributes use the snapshot origin. Visibility events have
 * an empty payload, so presence is independent of the value. Stop on the
 * first error, leaving the written prefix for the caller to discard. */
static VaultResult snapshot_fields(Vault *copy, int out, uint32_t id, const SnapshotField *fields,
                                   size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (!fields[i].present) {
            continue;
        }
        VaultResult r = vault_index_append_event(copy, out, fields[i].action, id, snapshot_origin,
                                                 fields[i].value);
        if (r != VAULT_OK) {
            return r;
        }
    }
    return VAULT_OK;
}

/** Emit a board before any child so replay can resolve its parent. */
static VaultResult snapshot_board(Vault *copy, int out, uint32_t id,
                                  const VaultCatalogBoard *board) {
    char text[VAULT_EVENT_TEXT_BYTES + 1];
    const VaultPolicy *policy = &board->policy;
    vault_policy_format(text, policy->name, policy->read, policy->upload);
    VaultResult r = vault_index_append_event(copy, out, 'B', 0, snapshot_origin, text);
    if (r != VAULT_OK) {
        return r;
    }
    const SnapshotField fields[] = {
        {'n', board->display, *board->display},
        {'o', board->sigop, *board->sigop},
        {'p', board->password, *board->password},
    };
    r = snapshot_fields(copy, out, id, fields, sizeof(fields) / sizeof(fields[0]));
    if (r != VAULT_OK) {
        return r;
    }
    if (!vault_layout_format(text, &board->layout)) {
        return VAULT_STORAGE;
    }
    r = vault_index_append_event(copy, out, 'v', id, snapshot_origin, text);
    if (r == VAULT_OK && *board->info) {
        return vault_index_append_guide(copy, out, id, snapshot_origin, board->info,
                                        VAULT_GUIDE_SNAPSHOT);
    }
    return r;
}

/** Write a projected file in replay order. The last protocol must precede
 * the outcome, whose origin is the original uploader, not the snapshot.
 * On failure leave only the attempted prefix in the destination.
 */
static VaultResult snapshot_file(Vault *copy, int out, uint32_t id, const VaultFileState *file) {
    VaultFileSnapshot plan;
    if (!vault_file_snapshot(file, &plan)) {
        return VAULT_OK;
    }
    VaultEntryKind kind = plan.reservation ? VAULT_RESERVATION : VAULT_PUBLICATION;
    VaultResult r = vault_index_append_entry(copy, out, &plan.registration, kind);
    if (r == VAULT_OK && plan.protocol) {
        r = vault_index_append_event(copy, out, 'Q', id, snapshot_origin, plan.protocol);
    }
    if (r == VAULT_OK && plan.outcome) {
        VaultEventOrigin origin = {.actor = plan.registration.publisher, .at = plan.outcome_time};
        r = vault_index_append_event(copy, out, plan.outcome, id, origin, "");
    }
    if (r != VAULT_OK) {
        return r;
    }
    const SnapshotField fields[] = {
        {'O', plan.owner, plan.owner != NULL},
        {'T', "1", plan.ascii},
        {plan.visibility, "", plan.visibility != 0},
    };
    return snapshot_fields(copy, out, id, fields, sizeof(fields) / sizeof(fields[0]));
}

/* Replay into an independent index. Verify the high-water mark and the
 * ordered list of pending uploads before the final sync. Both handles and
 * the output descriptor remain owned by the caller. */
static VaultResult write_snapshot(Vault *source, Vault *copy, int out) {
    copy->quota = (VaultQuota){VAULT_ID_MAX, VAULT_ID_MAX, UINT64_MAX};
    if (!vault_index_write_header(out)) {
        return VAULT_STORAGE;
    }
    for (unsigned i = 0; i < source->catalog.board_count; i++) {
        VaultResult r = snapshot_board(copy, out, i + 1, &source->catalog.boards[i]);
        if (r != VAULT_OK) {
            return r;
        }
    }
    VaultFileRange files = vault_index_range(source, 1, source->last + 1);
    uint32_t id;
    while (vault_index_next_id(source, &files, &id)) {
        VaultResult r = snapshot_file(copy, out, id, vault_index_file(source, id));
        if (r != VAULT_OK) {
            return r;
        }
    }
    if (copy->last != source->last || copy->active.count != source->active.count ||
        memcmp(copy->active.ids, source->active.ids,
               source->active.count * sizeof(source->active.ids[0]))) {
        return VAULT_STORAGE;
    }
    return SYNC(out) ? VAULT_STORAGE : VAULT_OK;
}

/* Copy-only offline snapshot. The caller keeps the complete backup as audit
 * history; file IDs, active reservations, ACLs and the latest state survive. */
VaultResult vault_compact_index(Vault *v, const char *output) {
    int input;
    VaultResult r = vault_index_begin(v, &input);
    if (r != VAULT_OK) {
        return r;
    }
    int out = vault_open_regular(output, O_RDWR | O_CREAT | O_EXCL);
    if (out < 0) {
        CLOSE(input);
        return VAULT_STORAGE;
    }
    Vault *copy = calloc(1, sizeof(*copy));
    r = copy ? write_snapshot(v, copy, out) : VAULT_STORAGE;
    vault_close(copy);
    CLOSE(out);
    CLOSE(input);
    return r;
}
