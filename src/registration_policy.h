#ifndef LINER_REGISTRATION_POLICY_H
#define LINER_REGISTRATION_POLICY_H
/* Values used by the startup option parser and the existing int API. */
enum {
    MEMBER_REGISTRATION_OPEN = 0,
    MEMBER_REGISTRATION_APPROVAL = 1,
    MEMBER_REGISTRATION_CLOSED = 2,
};

/* Station configuration set before workers start. Read-only for menu/form selection. */
int members_detailed_form(void);
int members_auto_ids(void);
int members_registration_mode(void);

/** Station setting only. A visible prompt never grants admission. */
static inline int members_registration_closed(void) {
    return members_registration_mode() == MEMBER_REGISTRATION_CLOSED;
}
#endif
