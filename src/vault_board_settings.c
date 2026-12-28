/** @file
 * @brief Vault board policy changes, password grants and retention settings.
 *
 * Recheck delegation under the journal lock before changing a policy. The
 * caller retains successful unlock grants and the read path checks them
 * against the current revision. No session state is stored in the catalog.
 */
#define _POSIX_C_SOURCE 200809L
#include "storage_sqlite.h"
#include "vault.h"
#include "vault_access.h"
#include "vault_catalog.h"
#include "vault_live.h"
#include "vault_lookup.h"
#include "vault_policy.h"
#include "vault_record.h"
#include "board_password.h"
#include <openssl/crypto.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <io.h>
#define CLOSE _close
#else
#include <unistd.h>
#define CLOSE storage_close
#endif

_Static_assert(sizeof(((VaultBoard *)0)->display) == VAULT_BOARD_DISPLAY_BYTES + 1,
               "board display size");
_Static_assert(sizeof(((VaultBoard *)0)->sigop) == VAULT_BOARD_SIGOP_BYTES + 1, "board SIGOP size");
_Static_assert(sizeof(((VaultBoard *)0)->info) == VAULT_GUIDE_BYTES + 1, "board guide size");

VaultResult vault_board_set(Vault *v, const Principal *p, const char *name, const char *read,
                            const char *upload) {
    if (!vault_capable(p, CAP_VAULT_READ)) {
        return VAULT_DENIED;
    }
    if (!vault_board_path_valid(name) || strlen(read) > 64 || strlen(upload) > 64) {
        return VAULT_INVALID;
    }
    int fd;
    VaultResult r = vault_index_begin(v, &fd);
    if (r != VAULT_OK) {
        return r;
    }
    /* Check the same serialized policy that replay will consume. An unchanged
     * policy still requires management rights but no write authorization. */
    VaultEventOrigin origin = vault_live_origin(p);
    char text[VAULT_EVENT_TEXT_BYTES + 1];
    vault_policy_format(text, name, read, upload);
    VaultPolicyTarget target;
    if (!vault_access_category(&v->catalog, p, name)) {
        r = VAULT_DENIED;
    } else if (!vault_catalog_target(&v->catalog, text, &target)) {
        r = VAULT_INVALID;
    } else if (target.index < 0 || strcmp(v->catalog.boards[target.index].policy.read, read) ||
               strcmp(v->catalog.boards[target.index].policy.upload, upload)) {
        r = vault_index_append_event(v, fd, 'B', 0, origin, text);
    }
    CLOSE(fd);
    return r;
}

static int vault_board_has_files(Vault *v, const char *name) {
    VaultFileRange files = vault_index_range(v, 1, v->last + 1);
    uint32_t id;
    while (vault_index_next_id(v, &files, &id)) {
        const VaultFileState *file = vault_index_file(v, id);
        if (!file->deleted &&
            ((file->entry.id && !strcmp(file->entry.category, name)) ||
             (file->state == VAULT_UPLOAD_ACTIVE && !strcmp(file->upload.category, name)))) {
            return 1;
        }
    }
    return 0;
}

/** Recheck delegation against the loaded index. A delegated SIGOP change
 * goes through the per-record quota and authorization checks directly.
 */
static VaultResult set_metadata_locked(Vault *v, int fd, const Principal *p, const char *name,
                                       char kind, const char *value, int menu) {
    int index = vault_catalog_index(&v->catalog, name);
    if (index < 0) {
        return VAULT_NOT_FOUND;
    }
    int scope = kind == 'o' ? vault_catalog_parent(&v->catalog, (unsigned)index) : index;
    if (!vault_access_manage(&v->catalog, p, scope)) {
        return VAULT_DENIED;
    }
    uint32_t id = (uint32_t)index + 1;
    if (kind == 'o' && !vault_capable(p, CAP_VAULT_MANAGE)) {
        return vault_index_append_event(v, fd, kind, id, vault_live_origin(p), value);
    }
    if (menu && vault_board_has_files(v, name)) {
        return VAULT_INVALID;
    }
    if (!vault_index_has_room(v, vault_metadata_slots(kind, value))) {
        return VAULT_LIMIT;
    }
    if (kind != 'i') {
        return vault_index_append_event(v, fd, kind, id, vault_live_origin(p), value);
    }
    return vault_index_append_guide(v, fd, id, vault_live_origin(p), value, VAULT_GUIDE_LIVE);
}

VaultResult vault_board_metadata(Vault *v, const Principal *p, const char *name, char kind,
                                 const char *value) {
    if (!vault_capable(p, CAP_VAULT_READ)) {
        return VAULT_DENIED;
    }
    /* Other metadata events leave the layout untouched and never request MENU. */
    VaultBoardLayout layout = {0};
    if (!vault_board_path_valid(name) || !vault_board_metadata_valid(kind, value, &layout)) {
        return VAULT_INVALID;
    }
    int fd;
    VaultResult r = vault_index_begin(v, &fd);
    if (r == VAULT_OK) {
        r = set_metadata_locked(v, fd, p, name, kind, value, layout.menu);
        CLOSE(fd);
    }
    return r;
}

_Static_assert((int)BOARD_PASSWORD_TEXT == (int)VAULT_BOARD_PASSWORD_BYTES,
               "vault board password record size");

VaultResult vault_password(Vault *v, const Principal *p, const char *name, const char *password) {
    if (!*password) {
        return vault_board_metadata(v, p, name, 'p', "");
    }
    char encoded[BOARD_PASSWORD_TEXT + 1];
    BoardPasswordResult status = board_password_create(password, encoded);
    if (status != BOARD_PASSWORD_OK) {
        return status == BOARD_PASSWORD_INVALID ? VAULT_INVALID : VAULT_STORAGE;
    }
    VaultResult result = vault_board_metadata(v, p, name, 'p', encoded);
    OPENSSL_cleanse(encoded, sizeof(encoded));
    return result;
}

/* Keep the historical vault scanner, including its handling of uppercase hex.
 * The catalog has already checked the record length and separator. */
static int read_password_field(const char *text, unsigned char *out, size_t count) {
    for (size_t i = 0; i < count; i++) {
        unsigned value;
        if (sscanf(text + 2 * i, "%2x", &value) != 1) {
            return 0;
        }
        out[i] = (unsigned char)value;
    }
    return 1;
}

/* The caller holds the index lock until it has copied the matching revision. */
static VaultResult check_board_password(const VaultCatalogBoard *board, const char *password) {
    unsigned char salt[BOARD_PASSWORD_SALT];
    unsigned char expected[BOARD_PASSWORD_HASH];
    const char *hash = board->password + 2 * sizeof(salt) + 1;
    if (!read_password_field(board->password, salt, sizeof(salt)) ||
        !read_password_field(hash, expected, sizeof(expected))) {
        return VAULT_STORAGE;
    }
    BoardPasswordResult status = board_password_check(password, salt, expected);
    if (status == BOARD_PASSWORD_OK) {
        return VAULT_OK;
    }
    return status == BOARD_PASSWORD_INVALID ? VAULT_DENIED : VAULT_STORAGE;
}

VaultResult vault_unlock(Vault *v, const Principal *p, const char *name, const char *password,
                         uint32_t *id, uint32_t *revision) {
    if (!vault_capable(p, CAP_VAULT_READ) || strlen(password) > BOARD_PASSWORD_MAX_BYTES) {
        return VAULT_DENIED;
    }
    int fd;
    VaultResult result = vault_index_begin(v, &fd);
    if (result != VAULT_OK) {
        return result;
    }
    int index = vault_catalog_index(&v->catalog, name);
    if (index < 0 || !v->catalog.boards[index].revision) {
        result = VAULT_NOT_FOUND;
    } else {
        const VaultCatalogBoard *board = &v->catalog.boards[index];
        result = check_board_password(board, password);
        if (result == VAULT_OK) {
            *id = (uint32_t)index + 1;
            *revision = board->revision;
        }
    }
    CLOSE(fd);
    return result;
}

/* Retention follows the indexed category even after hiding the file.
 * Return a one-based board ID, or zero for a missing entry or board. */
int vault_log_policy(Vault *v, uint32_t file, unsigned *board, unsigned *keep) {
    int fd;
    VaultResult r = vault_index_begin(v, &fd);
    if (r != VAULT_OK) {
        return 0;
    }
    const VaultFileState *state = vault_lookup_indexed(v, file);
    int i = state ? vault_catalog_index(&v->catalog, state->entry.category) : -1;
    *board = i >= 0 ? (unsigned)i + 1 : 0;
    *keep = i >= 0 ? v->catalog.boards[i].layout.keep : 0;
    CLOSE(fd);
    return 1;
}
