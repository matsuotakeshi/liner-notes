#ifndef FORM_FLOW_CORE_H
#define FORM_FLOW_CORE_H
#include <stdint.h>

/**
 * @file
 * @brief Session-owned registration answers and profile selection.
 * The event loop stages values here. Workers check identity, targets and
 * access before reading or persisting any account information.
 */
/** @brief Number of fields before review. */
#define APPLICATION_FORM_FIELDS 14u
/** @brief Staged answer bytes including the terminator. */
#define APPLICATION_FORM_CAPACITY 8193u

/** @brief Registration answers staged until password entry or cancellation. */
typedef struct {
    int step; /**< Zero when inactive, one-based field number, then review. */
    char body[APPLICATION_FORM_CAPACITY]; /**< Terminated field records. */
} ApplicationForm;

/** @brief Action interpreted in the context of the current field or review. */
typedef enum {
    APPLICATION_VALUE,
    APPLICATION_CONFIRM,
    APPLICATION_RESTART,
    APPLICATION_CANCEL
} ApplicationInput;

/** @brief Next response or transition requested from the session. */
typedef enum {
    APPLICATION_INACTIVE,
    APPLICATION_PROMPT,
    APPLICATION_INVALID,
    APPLICATION_REVIEW,
    APPLICATION_CONFIRM_PROMPT,
    APPLICATION_PASSWORD,
    APPLICATION_ABORTED
} ApplicationEffect;

/**
 * @brief Start or restart at field one with a logically empty answer string.
 * @param[out] f Session storage. Use application_form_clear to erase old bytes.
 */
void application_form_begin(ApplicationForm *f);

/**
 * @brief Erase the whole form, including personal data beyond the terminator.
 * @param[out] f Session storage returned to the inactive state.
 */
void application_form_clear(ApplicationForm *f);

/**
 * @brief Identify the current registration field.
 * @param[in] f Session form.
 * @return Borrowed static key or NULL while inactive or reviewing.
 */
const char *application_form_field(const ApplicationForm *f);
/**
 * @brief Validate a registration answer with the current field's profile rules.
 * FROMBBS and SYSOPNOTE use only the staging checks in application_form_input.
 * @param[in,out] form Session-owned application, including the current step.
 * @param[in] action Command interpreted by the terminal adapter.
 * @param[in] text Original terminated line, independent of the form buffer.
 * @return The next form effect. Invalid fields leave the staged answers intact.
 */
ApplicationEffect application_form_answer(ApplicationForm *form, ApplicationInput action,
                                          const char *text);

/**
 * @brief Stage one complete answer or process a review action.
 * Confirm and restart are literal values until review. Cancel erases an active
 * form. Confirmation leaves its answers available for the password step.
 * @param[in,out] f Session form with a terminated answer buffer.
 * @param[in] input Action decoded by the adapter.
 * @param[in] value Terminated input disjoint from the answer buffer.
 * @param[in] valid Field validation result, required when appending.
 * @return Next effect. A rejected value leaves the entire form unchanged.
 */
ApplicationEffect application_form_input(ApplicationForm *f, ApplicationInput input,
                                         const char *value, int valid);

/** @brief Profile target and field selection for one session. */
typedef struct {
    uint32_t target; /**< Member ID or zero for self or search. */
    unsigned field;  /**< Zero-based field selected in the current mode. */
} ProfileForm;

/** @brief Search, self update or operation targeting a member. */
typedef enum { PROFILE_FORM_SELF, PROFILE_FORM_MEMBER, PROFILE_FORM_SEARCH } ProfileFormKind;

/** @brief Borrowed field key and target for a worker request. */
typedef struct {
    ProfileFormKind kind; /**< Worker operation requested. */
    uint32_t target;      /**< Member ID or zero for self or search. */
    const char *field;    /**< Borrowed static key for a valid selection. */
} ProfileFormRequest;

/**
 * @brief Count the selectable fields.
 * @param[in] search Nonzero includes the search-only group key.
 * @return Number of one-based menu choices.
 */
unsigned profile_form_count(int search);

/**
 * @brief Resolve a field independently of the current menu.
 * @param[in] index Zero-based index across all profile choices.
 * @return Borrowed static key or NULL if the index is out of range.
 */
const char *profile_form_field(unsigned index);

/**
 * @brief Change the profile target without changing the selected field.
 * @param[in,out] f Session selection.
 * @param[in] target Member ID or zero for self.
 */
void profile_form_target(ProfileForm *f, uint32_t target);

/**
 * @brief Record a menu choice after checking the current mode's range.
 * @param[in,out] f Session selection.
 * @param[in] search Nonzero for search, zero for profile editing.
 * @param[in] selection One-based menu number.
 * @return 1 on selection or 0 without changing the previous field.
 */
int profile_form_select(ProfileForm *f, int search, uint32_t selection);

/**
 * @brief Describe the selected operation without granting access.
 * @param[in] f Session selection validated for this mode by profile_form_select.
 * @param[in] search Nonzero to ignore the stored member target.
 * @return Intent by value with a borrowed static key. The worker checks the ACL.
 */
ProfileFormRequest profile_form_request(const ProfileForm *f, int search);
#endif
