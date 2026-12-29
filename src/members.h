#ifndef MEMBERS_H
#define MEMBERS_H
/** @file
 * @brief Access the active member journal, its account index and per-member state.
 * The caller serializes use of this process-wide store. Stored account fields
 * alone do not authorize a session or an operation.
 */
#include <stdint.h>
#include "member_startup.h"
#include "content_limits.h"
#include "chat_preferences.h"
#include "preference_record.h"
typedef struct {
    uint32_t board, parent, revision;
    char title[81], body[CONTENT_BODY + 1];
} MemberDraft;
/** Return one for a stored draft. An empty slot returns zero with its current
 * revision. A missing account leaves draft untouched. Check members_broken
 * separately for a read failure. */
int members_draft(uint32_t user, MemberDraft *draft);
/** Save or remove a draft. Remove ignores draft. An expected revision of zero
 * allows a new save into an empty slot. Return one and update revision on success,
 * zero for a conflict, or -1 for invalid input, exhausted revision or storage failure. */
int members_store_draft(uint32_t user, const MemberDraft *draft, uint32_t expected, int remove,
                        uint32_t *revision);
int members_open(const char *path);
void members_close(void);
uint32_t members_find(const char *name);
uint32_t members_count(void);
int members_enabled(void);
int members_profile_marker(uint32_t user);
/** Copy all stored display preferences from one index lookup.
 * Return zero without modifying out for a missing member or an unset record.
 * The caller checks members_broken separately. Legacy dimensions may be zero. */
int members_read_preferences(uint32_t user, PreferenceRecord *out);
int members_preferences(uint32_t user, int *language, int *pager);
int members_save_preferences(uint32_t user, int language, int pager);
void members_chat_preferences(uint32_t user, ChatPreferences *out);
/* 1 saved/no change, 0 invalid target/capacity, -1 storage failure. */
int members_chat_update(uint32_t user, ChatPreferenceAction action, const char *name);
void members_mail_notify(uint32_t user, int *deny, uint32_t *revision);
int members_set_mail_notify(uint32_t user, int deny);
int members_broken(void);
int members_reset_password(uint32_t user, uint32_t actor, const char *replacement);
int members_password(uint32_t user, const char *current, const char *replacement);
int members_key_auth(const char *name, const char *fingerprint);
int members_auth(const char *name, const char *password, int create);
const char *members_name(uint32_t id);
int members_seen(uint32_t user, uint32_t article);
int members_mark(uint32_t user, uint32_t article, int seen);
/** Stored level and groups, independent of account state or authorization. */
typedef struct {
    int level;
    uint32_t groups[4];
} MemberAccess;

/**
 * @brief Copy the level and all membership words from one account cache cell.
 * @param user One-based allocated ID, including pending and retired accounts.
 * @return Owned values, all zero for an unallocated ID. Callers must check
 *          existence, session validity and access policy separately.
 */
MemberAccess members_access(uint32_t user);
int members_level(uint32_t user);
uint32_t members_groups(uint32_t user);
uint32_t members_group_word(uint32_t user, unsigned word);
int members_in_group(uint32_t user, unsigned group);
int members_group_change(uint32_t user, uint32_t actor, unsigned group, int add);
int members_group_move(uint32_t actor, unsigned from, unsigned to);
void members_ui_preferences(uint32_t user, int *editor, unsigned *columns, unsigned *rows,
                            unsigned *aux);
int members_save_ui_preferences(uint32_t user, int language, int pager, int editor,
                                unsigned columns, unsigned rows, unsigned aux);
int members_pending(uint32_t user);
int members_active(uint32_t id);
/** Return one for an allocated, non-deleted account with no pending application.
 * This only checks the member row. Callers still enforce suspension, session
 * validity and operation-specific permissions. */
int members_approved(uint32_t user);
int members_deleted(uint32_t id);
/** Append a removal for a compatible application or membership after Core authorization.
 * Return 1 after sync, 0 for an invalid account or transition, -1 on append failure. */
int members_remove(uint32_t id, uint32_t actor, unsigned kind);
/** @brief Copy an open, locked member journal to a new private file for offline use.
 * @param[in] output Path that must not exist. Never pass the source as a destination.
 * @pre No live session may retain setting or draft revisions across this copy.
 * @return One after a complete write and sync, zero otherwise.
 * @warning On failure the caller must discard any partial output created by this
 * call. Never remove a preexisting file. The source journal remains in place.
 * @callgraph
 */
int members_compact(const char *output);
/* Durable rights updates: 1 changed, 2 unchanged, 0 invalid, -1 storage. */
int members_rights(uint32_t user, uint32_t actor, int level, uint32_t groups);
int members_approve(uint32_t user, uint32_t actor);
#endif
