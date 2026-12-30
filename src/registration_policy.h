#ifndef LINER_REGISTRATION_POLICY_H
#define LINER_REGISTRATION_POLICY_H
/** @file
 * @brief Read-only station settings for choosing prompts and forms after startup.
 * A visible prompt never grants admission.
 */

/** Registration modes accepted by the station option parser. */
enum {
    MEMBER_REGISTRATION_OPEN = 0,     /**< Immediate registration. */
    MEMBER_REGISTRATION_APPROVAL = 1, /**< New accounts require approval. */
    MEMBER_REGISTRATION_CLOSED = 2,   /**< New registrations disabled. */
};

/** @brief Read the configured registration form.
 * @return Nonzero for the detailed form.
 */
int members_detailed_form(void);

/** @brief Read how new login names are assigned.
 * @return Nonzero for automatic assignment, zero for user choice.
 */
int members_auto_ids(void);

/** @brief Read the station admission mode.
 * @return Configured MEMBER_REGISTRATION_* value.
 */
int members_registration_mode(void);

/** @brief Check whether the station closes registration to all new applicants.
 * @return 1 for closed registration, 0 for other modes including approval.
 * @see members_registration_mode()
 */
static inline int members_registration_closed(void) {
    return members_registration_mode() == MEMBER_REGISTRATION_CLOSED;
}
#endif
