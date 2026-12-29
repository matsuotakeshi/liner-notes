#include "article_core_internal.h"
#include "article_repository.h"
#include "members.h"
#include "catalog.h"
#include "moderation.h"
#include "board_policy.h"
#include "extras.h"
#include "content_limits.h"
#include "store_limits.h"
#include <string.h>

/* The combined sequence may name a moderation record or an article edit. */
static ArticleOutcome read_audit_entry(uint32_t id, uint32_t mod_count, ModerationEntry *entry,
                                       uint32_t *mod_sequence) {
    if (!extras_audit_entry(id, entry, mod_sequence)) {
        return ARTICLE_EXTRAS_STORAGE;
    }
    if (*mod_sequence) {
        if (*mod_sequence > mod_count || !moderation_entry(*mod_sequence, entry)) {
            return ARTICLE_MODERATION_STORAGE;
        }
    } else {
        ArticleMetadata metadata;
        entry->board = article_repository_find(entry->target, &metadata) ? metadata.board : 0;
    }
    return ARTICLE_OK;
}

static int audit_visible(const ModerationEntry *entry, uint32_t user, int admin, uint32_t article,
                         uint32_t operator_id) {
    int article_event =
        entry->kind == 'M' || entry->kind == 'D' || entry->kind == 'T' || entry->kind == 'A';
    if (!admin && (!article_event || !catalog_sigop(entry->board, user))) {
        return 0;
    }
    if (article_event && !catalog_read(entry->board, user)) {
        return 0;
    }
    if (article && (!article_event || entry->target != article)) {
        return 0;
    }
    if (operator_id && entry->actor != operator_id) {
        return 0;
    }
    return 1;
}

static ArticleOutcome copy_audit_row(const ModerationEntry *entry, uint32_t id,
                                     uint32_t mod_sequence, ArticleAuditRow *row) {
    switch (entry->kind) {
    case 'M':
        row->action = entry->enabled ? ARTICLE_AUDIT_HIDE : ARTICLE_AUDIT_RESTORE;
        break;
    case 'D':
        row->action = ARTICLE_AUDIT_WITHDRAW;
        break;
    case 'T':
        row->action = ARTICLE_AUDIT_RETITLE;
        break;
    case 'A':
        row->action = ARTICLE_AUDIT_AUTHOR;
        break;
    case 'K':
        row->action = ARTICLE_AUDIT_CHAT_KICK;
        break;
    case 'S':
        row->action = entry->enabled ? ARTICLE_AUDIT_SUSPEND : ARTICLE_AUDIT_RESUME;
        break;
    default:
        return mod_sequence ? ARTICLE_MODERATION_STORAGE : ARTICLE_EXTRAS_STORAGE;
    }
    const char *name = members_name(entry->actor);
    if (!name || article_text_length(name, ARTICLE_NAME_BYTES) > ARTICLE_NAME_BYTES) {
        return ARTICLE_MEMBER_STORAGE;
    }
    row->sequence = id;
    row->actor = entry->actor;
    row->target = entry->target;
    row->board = entry->board;
    row->time = entry->time;
    strcpy(row->actor_name, name);
    return ARTICLE_OK;
}

/* Resolve only after board management permission has been checked.
 * A zero ID without a name leaves the audit unrestricted by operator. */
static ArticleOutcome resolve_audit_operator(uint32_t *id, const char *operator_name) {
    uint32_t operator_id = *id;
    if (operator_name && *operator_name) {
        if (operator_id ||
            article_text_length(operator_name, ARTICLE_NAME_BYTES) > ARTICLE_NAME_BYTES) {
            return ARTICLE_INVALID_QUERY;
        }
        operator_id = members_find(operator_name);
        if (members_broken()) {
            return ARTICLE_MEMBER_STORAGE;
        }
        if (!operator_id) {
            return ARTICLE_INVALID_QUERY;
        }
    }
    if (operator_id && !members_name(operator_id)) {
        return ARTICLE_INVALID_QUERY;
    }
    *id = operator_id;
    return ARTICLE_OK;
}

static ArticleOutcome audit_page(const ArticleActor *actor, uint32_t board, uint32_t start,
                                 uint32_t article, uint32_t operator_id, const char *operator_name,
                                 ArticleAuditPage *out) {
    ArticleOutcome result = article_check_actor(actor, ARTICLE_ALLOW_GUEST);
    if (result != ARTICLE_OK) {
        return result;
    }
    uint32_t user = actor ? actor->user : 0;
    if (!user || !catalog_manage(board, user)) {
        return ARTICLE_ADMIN_REQUIRED;
    }
    result = resolve_audit_operator(&operator_id, operator_name);
    if (result != ARTICLE_OK) {
        return result;
    }
    uint32_t mod_count = moderation_count();
    uint64_t total = (uint64_t)mod_count + extras_audit_count();
    if (total > UINT32_MAX) {
        return ARTICLE_STORAGE;
    }
    if (start > total) {
        return ARTICLE_INVALID_CURSOR;
    }
    uint32_t id = start ? start : (uint32_t)total;
    out->start = id;
    out->article = article;
    out->actor = operator_id;
    int admin = moderation_admin(user);
    for (unsigned scanned = 0; id && out->count < sizeof(out->rows) / sizeof(out->rows[0]) &&
                               scanned < ARTICLE_SCAN_LIMIT;
         id--, scanned++) {
        ModerationEntry entry = {0};
        uint32_t mod_sequence = 0;
        result = read_audit_entry(id, mod_count, &entry, &mod_sequence);
        if (result != ARTICLE_OK) {
            return result;
        }
        if (!audit_visible(&entry, user, admin, article, operator_id)) {
            continue;
        }
        result = copy_audit_row(&entry, id, mod_sequence, &out->rows[out->count]);
        if (result != ARTICLE_OK) {
            return result;
        }
        out->count++;
    }
    out->next = id;
    return ARTICLE_OK;
}

ArticleOutcome article_audit(const ArticleActor *actor, uint32_t current_board, uint32_t start,
                             uint32_t article, uint32_t actor_id, const char *actor_name,
                             ArticleAuditPage *out) {
    if (!out) {
        return ARTICLE_INVALID_READ;
    }
    memset(out, 0, sizeof(*out));
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result =
        audit_page(actor, current_board, start, article, actor_id, actor_name, out);
    return article_finish_output(result, out, sizeof(*out));
}

/* A change request must not distinguish an unreadable board from a missing
 * article. Caller checks the actor and any operation-specific permissions. */
static int find_change_target(const ArticleActor *actor, uint32_t board, uint32_t id,
                              ArticleMetadata *article) {
    return article_find_on_board(board, id, article) && catalog_read(board, actor->user);
}

static ArticleOutcome authorize_owner_or_manager(const ArticleActor *actor, uint32_t board,
                                                 uint32_t id) {
    ArticleOutcome result = article_check_actor(actor, ARTICLE_MEMBER_ONLY);
    if (result != ARTICLE_OK) {
        return result;
    }
    const char *name = members_name(actor->user);
    ArticleMetadata article;
    if (!find_change_target(actor, board, id, &article)) {
        return ARTICLE_NOT_FOUND;
    }
    int owner = *article.author && strcmp(article.author, "guest") && !strcmp(article.author, name);
    if (!owner && !catalog_manage(board, actor->user)) {
        return ARTICLE_OWNER_REQUIRED;
    }
    return ARTICLE_OK;
}

/* Retitling and WANI changes require visibility even for a manager.
 * Ordinary withdrawal deliberately checks only ownership or management here. */
static ArticleOutcome authorize_visible_change(const ArticleActor *actor, uint32_t board,
                                               uint32_t id) {
    ArticleOutcome result = authorize_owner_or_manager(actor, board, id);
    return result == ARTICLE_OK ? article_require_visible(id) : result;
}

static ArticleOutcome withdraw(const ArticleActor *actor, uint32_t board, uint32_t id,
                               int confirmed) {
    ArticleOutcome result = authorize_owner_or_manager(actor, board, id);
    if (result != ARTICLE_OK) {
        return result;
    }
    int imported = article_repository_imported(id);
    if (imported < 0) {
        return ARTICLE_LINK_STORAGE;
    }
    if (imported) {
        return ARTICLE_IMPORTED;
    }
    if (!confirmed) {
        return ARTICLE_CONFIRM;
    }
    return extras_set('D', id, actor->user, "") ? ARTICLE_OK : ARTICLE_EXTRAS_STORAGE;
}

static ArticleOutcome retitle(const ArticleActor *actor, uint32_t board, uint32_t id,
                              const char *title) {
    ArticleOutcome result = authorize_visible_change(actor, board, id);
    if (result != ARTICLE_OK) {
        return result;
    }
    if (!catalog_write(board, actor->user)) {
        return ARTICLE_POSTING_DENIED;
    }
    if (!article_plain_text(title, ARTICLE_TITLE_BYTES)) {
        return ARTICLE_INVALID_TITLE;
    }
    if (!extras_set('T', id, actor->user, title)) {
        return ARTICLE_EXTRAS_STORAGE;
    }
    article_repository_title_changed(id, title);
    return ARTICLE_OK;
}

ArticleOutcome article_withdraw(const ArticleActor *actor, uint32_t board, uint32_t id,
                                int confirmed) {
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = withdraw(actor, board, id, confirmed);
    policy_context(NULL);
    return result;
}

ArticleOutcome article_retitle(const ArticleActor *actor, uint32_t board, uint32_t id,
                               const char *title) {
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = retitle(actor, board, id, title);
    policy_context(NULL);
    return result;
}

static ArticleOutcome net_withdraw(const ArticleActor *actor, uint32_t board, uint32_t id,
                                   int confirmed) {
    ArticleOutcome result = authorize_owner_or_manager(actor, board, id);
    if (result != ARTICLE_OK) {
        return result;
    }
    ArticleMetadata item;
    if (!article_repository_find(id, &item)) {
        return ARTICLE_STORAGE;
    }
    if (item.child && !catalog_manage(board, actor->user)) {
        return ARTICLE_OWNER_REQUIRED;
    }
    return withdraw(actor, board, id, confirmed);
}

ArticleOutcome article_net_withdraw(const ArticleActor *actor, uint32_t board, uint32_t id,
                                    int confirmed) {
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = net_withdraw(actor, board, id, confirmed);
    policy_context(NULL);
    return result;
}

static ArticleOutcome wani_change(const ArticleActor *actor, uint32_t board, uint32_t id,
                                  int confirmed, const char *title) {
    ArticleOutcome result = authorize_visible_change(actor, board, id);
    if (result != ARTICLE_OK) {
        return result;
    }
    if (!catalog_manage(board, actor->user)) {
        ArticleMetadata latest;
        for (uint32_t next = article_repository_count(); next > id; next--) {
            if (!article_repository_find(next, &latest)) {
                return ARTICLE_STORAGE;
            }
            if (latest.board == board) {
                return ARTICLE_OWNER_REQUIRED;
            }
        }
    }
    return title ? retitle(actor, board, id, title) : withdraw(actor, board, id, confirmed);
}

ArticleOutcome article_wani_change(const ArticleActor *actor, uint32_t board, uint32_t id,
                                   int confirmed, const char *title) {
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = wani_change(actor, board, id, confirmed, title);
    policy_context(NULL);
    return result;
}

static ArticleOutcome moderate(const ArticleActor *actor, uint32_t board, uint32_t id, int hide) {
    ArticleOutcome result = article_check_actor(actor, ARTICLE_MEMBER_ONLY);
    if (result != ARTICLE_OK) {
        return result;
    }
    if (!catalog_manage(board, actor->user)) {
        return ARTICLE_ADMIN_REQUIRED;
    }
    ArticleMetadata article;
    if (!find_change_target(actor, board, id, &article)) {
        return ARTICLE_NOT_FOUND;
    }
    if (extras_removed(id)) {
        return ARTICLE_WITHDRAWN_TARGET;
    }
    if ((uint64_t)moderation_count() + extras_audit_count() >= UINT32_MAX) {
        return ARTICLE_MODERATION_WRITE;
    }
    return moderation_set(id, board, actor->user, hide) ? ARTICLE_OK : ARTICLE_MODERATION_WRITE;
}

static ArticleOutcome local_moderation(const ArticleActor *actor, uint32_t board, uint32_t id,
                                       int hide) {
    policy_context(actor ? actor->board_grants : NULL);
    ArticleOutcome result = moderate(actor, board, id, hide);
    policy_context(NULL);
    return result;
}

ArticleOutcome article_hide(const ArticleActor *actor, uint32_t board, uint32_t id) {
    return local_moderation(actor, board, id, 1);
}

ArticleOutcome article_restore(const ArticleActor *actor, uint32_t board, uint32_t id) {
    return local_moderation(actor, board, id, 0);
}

ArticleOutcome article_author_set(const ArticleActor *actor, uint32_t id, uint32_t target) {
    ArticleOutcome result = article_check_actor(actor, ARTICLE_MEMBER_ONLY);
    if (result != ARTICLE_OK) {
        return result;
    }
    ArticleMetadata article;
    if (!id || !article_repository_find(id, &article)) {
        return ARTICLE_ADMIN_REQUIRED;
    }
    int hidden = article_repository_unavailable(id);
    if (hidden < 0) {
        return ARTICLE_STORAGE;
    }
    if (hidden || !catalog_manage(article.board, actor->user)) {
        return ARTICLE_ADMIN_REQUIRED;
    }
    if (!members_approved(target) || moderation_suspended(target)) {
        return ARTICLE_MANAGEMENT_INVALID;
    }
    const char *name = members_name(target);
    if (!name || !*name || article_text_length(name, ARTICLE_NAME_BYTES) > ARTICLE_NAME_BYTES) {
        return ARTICLE_MANAGEMENT_INVALID;
    }
    /* Copy metadata before publication: no repository cache pointer survives. */
    char author[33];
    strcpy(author, name);
    if (!extras_set('A', id, actor->user, author)) {
        return ARTICLE_SETTINGS_STORAGE;
    }
    article_repository_author_changed(id, target, author);
    return ARTICLE_OK;
}

ArticleOutcome article_guest_set(const ArticleActor *actor, uint32_t board, unsigned enabled) {
    ArticleOutcome result = article_check_actor(actor, ARTICLE_MEMBER_ONLY);
    if (result != ARTICLE_OK) {
        return result;
    }
    if (!catalog_manage(board, actor->user)) {
        return ARTICLE_ADMIN_REQUIRED;
    }
    if (enabled > 1) {
        return ARTICLE_MANAGEMENT_INVALID;
    }
    if (!article_repository_guest_save(board, enabled)) {
        return ARTICLE_SETTINGS_STORAGE;
    }
    catalog_guest(board, (int)enabled);
    return ARTICLE_OK;
}

ArticleOutcome article_sigop_set(const ArticleActor *actor, uint32_t board, uint32_t target,
                                 ArticleRoleChange *out) {
    if (!out) {
        return ARTICLE_MANAGEMENT_INVALID;
    }
    memset(out, 0, sizeof(*out));
    ArticleOutcome result = article_check_actor(actor, ARTICLE_MEMBER_ONLY);
    if (result != ARTICLE_OK) {
        return result;
    }
    if (!catalog_exists(board) ||
        (!moderation_admin(actor->user) && !catalog_sigop(catalog_parent(board), actor->user)) ||
        (target &&
         (!members_name(target) || members_pending(target) || moderation_suspended(target)))) {
        return ARTICLE_MANAGEMENT_INVALID;
    }
    uint32_t previous = 0;
    int ok = catalog_role_set(board, target, actor->user, &previous);
    if (ok < 0) {
        return ARTICLE_CATALOG_STORAGE;
    }
    if (!ok) {
        return ARTICLE_MANAGEMENT_INVALID;
    }
    if (ok == 1) {
        out->changed = 1;
        if (previous) {
            moderation_credentials_changed(previous);
            out->previous = previous;
            out->previous_epoch = moderation_epoch(previous);
        }
        if (target) {
            moderation_credentials_changed(target);
            out->current = target;
            out->current_epoch = moderation_epoch(target);
        }
    }
    return ARTICLE_OK;
}
