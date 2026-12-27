#ifndef MEMBERS_H
#define MEMBERS_H
#include <stdint.h>
#include "registration_policy.h"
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
void members_registration_form(int);
void members_id_mode(int);
int members_id_format(const char *, unsigned);
uint32_t members_find(const char *);
uint32_t members_count(void);
int members_first_id(const char *);
extern int members_rtbbs_policy;
int members_enabled(void);
int members_profile_marker(uint32_t user);
/** Copy all stored display preferences from one index lookup.
 * Return zero without modifying out for a missing member or an unset record.
 * The caller checks members_broken separately. Legacy dimensions may be zero. */
int members_read_preferences(uint32_t user, PreferenceRecord *out);
int members_preferences(uint32_t user, int *language, int *pager);
int members_save_preferences(uint32_t user, int language, int pager);
void members_chat_preferences(uint32_t, ChatPreferences *);
/* 1 saved/no change, 0 invalid target/capacity, -1 storage failure. */
int members_chat_update(uint32_t, ChatPreferenceAction, const char *);
void members_mail_notify(uint32_t user, int *deny, uint32_t *revision);
int members_set_mail_notify(uint32_t user, int deny);
int members_broken(void);
int members_reset_password(uint32_t user, uint32_t actor, const char *replacement);
int members_password(uint32_t user, const char *current, const char *replacement);
/* Configure before starting the worker. Keys use immutable numeric member IDs. */
void members_keys_path(const char *);
int members_key_auth(const char *, const char *);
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
int members_active(uint32_t);
/** Return one for an allocated, non-deleted account with no pending application.
 * This only checks the member row. Callers still enforce suspension, session
 * validity and operation-specific permissions. */
int members_approved(uint32_t user);
int members_deleted(uint32_t);
/** Append a removal for a compatible application or membership after Core authorization.
 * Return 1 after sync, 0 for an invalid account or transition, -1 on append failure. */
int members_remove(uint32_t id, uint32_t actor, unsigned kind);
int members_compact(const char *output);
/* Durable rights updates: 1 changed, 2 unchanged, 0 invalid, -1 storage. */
int members_rights(uint32_t user, uint32_t actor, int level, uint32_t groups);
int members_approve(uint32_t user, uint32_t actor);
void members_registration(int mode); /* 0 open, 1 approval, 2 closed */
#endif
