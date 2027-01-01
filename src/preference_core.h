#ifndef PREFERENCE_CORE_H
#define PREFERENCE_CORE_H
#include <stdint.h>
#include "preference_record.h"

/**
 * @file
 * @brief Convert terminal preferences and track deferred exits in memory.
 *
 * Member Core owns validation, authorization and persistence. All pointers
 * refer to caller-owned objects and must be valid for the call.
 */

/** @brief Live settings represented in the member preference record. */
typedef struct {
    int language;               /**< Stored language selector. */
    int pager;                  /**< Page pause setting. */
    int editor;                 /**< Line editor setting. */
    unsigned columns;           /**< Current terminal width. */
    unsigned rows;              /**< Current terminal height. */
    unsigned line_numbers;      /**< Low bit of the auxiliary field. */
    unsigned transfer_protocol; /**< Session protocol index in the next three bits. */
} PreferenceValues;

/** @brief Deferred command or guard against re-saving while routing that command. */
typedef enum {
    PREF_EXIT_NONE = 0,
    PREF_EXIT_LOGOUT = 1,
    PREF_EXIT_QUIT = 2,
    PREF_EXIT_SAVED = 3
} PreferenceExit;

/** @brief Independent state for one connection. */
typedef struct {
    uint64_t baseline;          /**< Signature last recorded by preference_observed(). */
    PreferenceExit exit_action; /**< Pending command or routing guard. */
} PreferenceLifecycle;

/**
 * @brief Pack the line number flag and transfer index into the auxiliary field.
 * @param[in] v Current settings with values in the supported ranges.
 * @return Logical record by value. The journal writer handles byte encoding.
 */
PreferenceRecord preference_pack(const PreferenceValues *v);

/**
 * @brief Restore a record while preserving legacy terminal size semantics.
 * @param[in] r Validated member record.
 * @param[in] current Source of both dimensions if either stored dimension is zero.
 * @return Restored settings without changing either input.
 */
PreferenceValues preference_unpack(const PreferenceRecord *r, const PreferenceValues *current);

/**
 * @brief Pack settings into an in-memory change detector.
 * @param[in] v Settings to compare.
 * @return Bit pattern used to compare with the observed baseline.
 */
uint64_t preference_signature(const PreferenceValues *v);

/**
 * @brief Decide whether to request a preference save on disconnect.
 * @param[in] s Connection state.
 * @param[in] user Member ID, or zero without a member.
 * @param[in] v Live settings.
 * @return Nonzero for a member with changes unless the saved guard is active.
 */
int preference_disconnect_needed(const PreferenceLifecycle *s, uint32_t user,
                                 const PreferenceValues *v);

/**
 * @brief Record a new baseline without changing the deferred command.
 * @param[in,out] s Connection state.
 * @param[in] v Settings the caller has observed.
 */
void preference_observed(PreferenceLifecycle *s, const PreferenceValues *v);

/**
 * @brief Remember an exit command before the caller submits a save.
 * @param[in,out] s State for a connection with no save in flight.
 * @param[in] user Member ID, or zero without a member.
 * @param[in] action Requested logout or quit.
 * @return Nonzero when recorded. No member, a saved guard or an invalid
 *         action leaves the state unchanged and returns zero.
 */
int preference_exit_begin(PreferenceLifecycle *s, uint32_t user, PreferenceExit action);

/**
 * @brief Forget the deferred command if submission did not leave a pending request.
 * @param[in,out] s State after preference_exit_begin() succeeds.
 * @param[in] pending Nonzero while awaiting the save result.
 */
void preference_exit_submitted(PreferenceLifecycle *s, int pending);

/**
 * @brief Consume the save result once without advancing the observed baseline.
 * @param[in,out] s Connection state. A saved command sets PREF_EXIT_SAVED
 *                  so routing it cannot start a second save.
 * @param[in] saved Nonzero when the adapter reports a successful save.
 * @return Deferred command on success, or PREF_EXIT_NONE on failure or no request.
 */
PreferenceExit preference_exit_complete(PreferenceLifecycle *s, int saved);
#endif
