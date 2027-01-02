/**
 * @file extras.h
 * @brief Board-worker journal for article edits and legacy profile data.
 *
 * Profile accessors expose raw data. The caller must apply visibility rules
 * before disclosure. Consume borrowed text before another lookup, write or close.
 */
#ifndef EXTRAS_H
#define EXTRAS_H
#include <stdint.h>
#include "moderation.h"

/** @brief Count the extras contribution to combined audit history.
 * @return Number of indexed article events, excluding profiles and moderation records.
 */
uint32_t extras_audit_count(void);

/** @brief Resolve a position in the combined article and moderation history.
 * @param[in] global One-based position within the caller's validated history range.
 * @param[out] entry Required destination for an article event when moderation_sequence is zero.
 * @param[out] moderation_sequence Zero for an article event, otherwise the moderation position.
 * @return One on success, zero on storage failure. Ignore both outputs on failure.
 */
int extras_audit_entry(uint32_t global, ModerationEntry *entry, uint32_t *moderation_sequence);

/** @brief Open and replay after loading moderation, with no previous extras store open.
 * @param[in] path Borrowed prefix for the journal and rebuildable profile index.
 * @param[in] articles Loaded article count used to bound replay.
 * @return Nonzero on success. Call extras_close() to discard state on failure.
 */
int extras_open(const char *path, uint32_t articles);

/** @brief Release the journal and indexes, invalidating borrowed article and profile text. */
void extras_close(void);

/** @brief Inspect the journal fault flag, independently of whether it is open.
 * @return Nonzero after a recorded journal fault or sequence exhaustion.
 */
int extras_broken(void);

/** @brief Access the current journal descriptor without transferring ownership.
 * @return Borrowed descriptor until close, or a negative value when unavailable.
 */
int extras_descriptor(void);

/** @brief Inspect the withdrawal flag without checking article access.
 * @param[in] id Article number.
 * @return Nonzero for a withdrawn article, zero for a clear or unallocated slot.
 */
int extras_removed(uint32_t id);

/** @brief Two borrowed fields from a single edit index lookup. */
typedef struct {
    const char *title;  /**< Latest title override. */
    const char *author; /**< Latest author override. */
} ExtrasArticleEdits;

/** @brief Borrow the latest edits for one article during board recovery.
 * @param[in] id One-based article ID.
 * @return Empty strings for fields without an edit. Consume both strings
 * before the next extras lookup, write or close.
 */
ExtrasArticleEdits extras_article_edits(uint32_t id);

/** @brief Read a legacy display name from the open store.
 * @param[in] user Member number.
 * @return Borrowed handle, empty if absent or out of range.
 */
const char *extras_handle(uint32_t user);

/** @brief Read a legacy biography from the open store.
 * @param[in] user Member number.
 * @return Borrowed biography, empty if absent or out of range.
 */
const char *extras_bio(uint32_t user);

/** @brief Read a legacy auxiliary profile field from the open store.
 * @param[in] user Member number.
 * @param[in] field Zero-based position in the R, O, I, W, K sequence.
 * @return Borrowed text, empty if absent or either index is out of range.
 */
const char *extras_field(uint32_t user, unsigned field);

/** @brief Search raw auxiliary fields, excluding the handle and biography.
 * @param[in] user Member number.
 * @param[in] query Borrowed, non-NULL, terminated substring, independent of the index.
 * @return Nonzero for a case-sensitive match. An empty query matches empty text too.
 */
int extras_profile_match(uint32_t user, const char *query);

/** @brief Apply a change on the board worker after authorization by the caller.
 * @param[in] kind Article action or legacy profile field code.
 * @param[in] id Article or profile owner number.
 * @param[in] actor Member recording the change. Profile changes require the owner.
 * @param[in] text Borrowed NUL-terminated value, empty for withdrawal.
 * @return One after sync or for a repeated withdrawal. Invalid input returns zero.
 * A journal write failure returns zero and marks the store broken without publishing the event.
 */
int extras_set(char kind, uint32_t id, uint32_t actor, const char *text);
#endif
