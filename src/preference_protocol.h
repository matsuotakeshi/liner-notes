#ifndef LINER_PREFERENCE_PROTOCOL_H
#define LINER_PREFERENCE_PROTOCOL_H

/** @file
 * @brief Bidirectional field mapping for the legacy terminal preference request.
 */
#include "operation.h"
#include "preference_core.h"

/**
 * @brief Pack terminal values into an initialized worker request.
 * @param[in,out] q Caller-owned request with zeroed title. Preserve selector and identity.
 * @param[in] record Borrowed terminal snapshot. No preference is saved here.
 */
static inline void preference_encode_fields(OperationRequest *q, const PreferenceRecord *record) {
    q->ui_aux = record->aux;
    q->scope = record->editor;
    q->audit_article = record->columns;
    q->audit_actor = record->rows;
    q->cursor = (uint32_t)record->language;
    q->title[0] = record->pager ? '1' : '0';
}

/**
 * @brief Decode a save payload after the caller selected BOARD_PREF_SAVE.
 * @param[in] q Borrowed worker request. Check cursor before converting to int.
 * @param[out] out Caller-owned input to Member Core, unchanged on malformed fields.
 * @return One for a binary language and a single pager digit, zero otherwise.
 * @note Account checks, size limits and persistence remain in Member Core and its store.
 */
static inline int preference_decode_fields(const OperationRequest *q, MemberPreferences *out) {
    if (q->cursor > 1 || (q->title[0] != '0' && q->title[0] != '1') || q->title[1]) {
        return 0;
    }
    *out = (MemberPreferences){.language = (int)q->cursor,
                               .pager = q->title[0] - '0',
                               .editor = q->scope,
                               .columns = q->audit_article,
                               .rows = q->audit_actor,
                               .aux = q->ui_aux};
    return 1;
}

#endif
