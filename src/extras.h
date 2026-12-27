#ifndef EXTRAS_H
#define EXTRAS_H
#include <stdint.h>
#include "moderation.h"
uint32_t extras_audit_count(void);
/** Resolve a position in the combined article and moderation history.
 * @param global One-based position within the caller's validated history range.
 * @param[out] entry Article event when moderation_sequence is zero on success.
 * @param[out] moderation_sequence Otherwise the position to read from moderation.
 * @return One on success, zero on storage failure. Ignore both outputs on failure.
 */
int extras_audit_entry(uint32_t global, ModerationEntry *entry, uint32_t *moderation_sequence);
int extras_open(const char *path, uint32_t articles);
void extras_close(void);
int extras_broken(void);
int extras_descriptor(void);
int extras_removed(uint32_t id);

typedef struct {
    const char *title;
    const char *author;
} ExtrasArticleEdits;

/** Borrow the latest edits for one article during board recovery.
 * @param id One-based article ID.
 * @return Empty strings for fields without an edit. Consume both strings
 * before the next extras lookup, write or close.
 */
ExtrasArticleEdits extras_article_edits(uint32_t id);

const char *extras_handle(uint32_t user);
const char *extras_bio(uint32_t user);
const char *extras_field(uint32_t user, unsigned field);
int extras_profile_match(uint32_t user, const char *query);
/** Apply a change on the board worker after authorization by the caller.
 * @param kind Article action or legacy profile field code.
 * @param id Article or profile owner number.
 * @param actor Member recording the change.
 * @param text Borrowed NUL-terminated value, empty for withdrawal.
 * @return One after sync or for a repeated withdrawal. On journal failure
 * return zero and mark the store broken without publishing the event.
 */
int extras_set(char kind, uint32_t id, uint32_t actor, const char *text);
#endif
