#ifndef LIST_NAVIGATION_CORE_H
#define LIST_NAVIGATION_CORE_H

/** @file
 * @brief Event-loop state for report, profile and vault navigation.
 *
 * Each session owns its state. Callers validate inputs and check access for
 * every request. Remembered paths, cursors and display rows grant no authority.
 */
#include "app_limits.h"
#include <stdint.h>

/** Kind of report to request on the next page. */
typedef enum {
    REPORT_NONE,
    REPORT_BOARDLOG,
    REPORT_USERLOG,
    REPORT_USERTABLE,
    REPORT_FILEHISTORY,
    REPORT_FILESTATS,
    REPORT_BOARDACCESS,
    REPORT_FILETEXT
} ReportKind;

/** Report selection and outstanding response tracking have independent lifetimes. */
typedef struct {
    ReportKind kind; /**< Selected report or REPORT_NONE. */
    uint32_t target; /**< Report-specific subject. */
    uint32_t next;   /**< Cursor from the last response. */
    int all;         /**< Whether to request all subjects where supported. */
    int pending;     /**< A response is still expected. */
} ReportNavigation;

/**
 * @brief Mark a report pending without resetting its previous cursor.
 * @param[in,out] r Session report state.
 * @param[in] kind Requested report.
 * @param[in] target Subject selected by the caller.
 * @param[in] all Nonzero for all subjects.
 */
void report_navigation_begin(ReportNavigation *r, ReportKind kind, uint32_t target, int all);

/**
 * @brief Clear the report kind and cursor while preserving any outstanding response.
 * @param[in,out] r Session report state.
 */
void report_navigation_clear(ReportNavigation *r);

/**
 * @brief Finish a pending response and record its cursor.
 * @param[in,out] r Session report state.
 * @param[in] has_marker Zero clears the kind. A present marker may have a zero cursor.
 * @param[in] next Cursor to store regardless of marker presence.
 */
void report_navigation_complete(ReportNavigation *r, int has_marker, uint32_t next);

/**
 * @brief Invalidate a board-access listing without cancelling a pending response.
 * @param[in,out] r Session report state.
 * @return 1 for a cleared board-access report, 0 for any other kind left intact.
 */
int report_navigation_access_refresh(ReportNavigation *r);

/** Value snapshot for a profile search page. */
typedef struct {
    int field;       /**< Search field selector. */
    uint32_t group;  /**< Group filter. */
    uint32_t cursor; /**< Position to request, initially zero. */
    char query[81];  /**< Validated query, up to 80 bytes plus the terminator. */
} ProfileWalkQuery;

/** One profile search in the current session. */
typedef struct {
    int active;             /**< Set by the caller, cleared when no next page remains. */
    int pending;            /**< A profile page is outstanding. */
    ProfileWalkQuery query; /**< Session copy of the request. */
} ProfileWalk;

/**
 * @brief Copy a validated PROFILEFIND query and mark the first page pending.
 * @param[in,out] w Session search state. The caller controls activation.
 * @param[in] field Search field selector.
 * @param[in] group Group filter.
 * @param[in] query Borrowed NUL-terminated text of at most 80 bytes, excluding the terminator.
 */
void profile_walk_begin(ProfileWalk *w, int field, uint32_t group, const char *query);

/**
 * @brief Mark another page pending.
 * @param[in,out] w Session search state.
 * @return Independent copy of the query and current cursor.
 */
ProfileWalkQuery profile_walk_next(ProfileWalk *w);

/**
 * @brief Clear the outstanding request and update progress.
 * @param[in,out] w Session search state.
 * @param[in] next New cursor, or zero to deactivate without overwriting the last cursor.
 */
void profile_walk_complete(ProfileWalk *w, uint32_t next);

/**
 * @brief Overwrite the entire search state, including the stored query.
 * @param[out] w Session storage to clear.
 */
void profile_walk_reset(ProfileWalk *w);

/** Current vault path, pending selection and visible child paths for one session. */
typedef struct {
    char children[VAULT_CHILD_SLOTS][VAULT_CATEGORY_BYTES + 1]; /**< Copied paths in page order. */
    unsigned count;                                             /**< Number of selectable rows. */
    uint32_t next;                            /**< Child-list continuation cursor. */
    int child_view;                           /**< Whether the child list is active. */
    char path[VAULT_CATEGORY_BYTES + 1];      /**< Current path or empty at the root. */
    char selection[VAULT_CATEGORY_BYTES + 1]; /**< Requested path while selecting. */
    int selecting;                            /**< A selection result is outstanding. */
} VaultNavigation;

/**
 * @brief Clear the current and requested paths and all child rows.
 * @param[out] v Session vault state.
 */
void vault_navigation_reset(VaultNavigation *v);

/**
 * @brief Stage a selection while retaining the current path.
 * @param[in,out] v Session vault state.
 * @param[in] path Validated NUL-terminated path of at most VAULT_CATEGORY_BYTES payload bytes.
 */
void vault_navigation_begin(VaultNavigation *v, const char *path);

/**
 * @brief Consume the result of a pending selection.
 * @param[in,out] v Session vault state. Acceptance closes the child view and clears its count.
 * @param[in] accepted Nonzero only after worker authorization.
 * @return 1 if the path was committed, 0 for denial or no pending selection.
 */
int vault_navigation_complete(VaultNavigation *v, int accepted);

/**
 * @brief Start a child view with no selectable rows and a zero cursor.
 * @param[in,out] v Session vault state. The current path is preserved.
 */
void vault_children_begin(VaultNavigation *v);

/**
 * @brief Copy a row and set the visible count to its index.
 * @param[in,out] v Child view being filled in consecutive display order.
 * @param[in] index One-based row. Zero and values above VAULT_CHILD_SLOTS are ignored.
 * @param[in] path Borrowed NUL-terminated path of at most VAULT_CATEGORY_BYTES payload bytes.
 */
void vault_children_row(VaultNavigation *v, unsigned index, const char *path);

/**
 * @brief Replace a directory view from bounded worker feedback, without changing the path.
 * @param v Session navigation state.
 * @param paths Borrowed, terminated paths in display order.
 * @param count Reported number of children, capped at the available slots.
 * @param next Cursor to use when requesting a continuation.
 */
void vault_children_replace(VaultNavigation *v,
                            const char paths[VAULT_CHILD_SLOTS][VAULT_CATEGORY_BYTES + 1],
                            unsigned count, uint32_t next);

/**
 * @brief Look up a child on the current page.
 * @param[in] v Borrowed vault state.
 * @param[in] index One-based display row.
 * @return Borrowed session path until the view changes, or NULL outside the page.
 */
const char *vault_children_select(const VaultNavigation *v, unsigned index);

/**
 * @brief Read the current path for a vault request.
 * @param[in] v Borrowed vault state.
 * @return Borrowed path until the next change, or the root marker "-" for an empty path.
 */
const char *vault_navigation_path(const VaultNavigation *v);

/**
 * @brief Derive the parent path without changing the current selection.
 * @param[in] v Borrowed vault state.
 * @param[out] out Separate buffer of VAULT_CATEGORY_BYTES + 1 bytes. Root is written as "-".
 * @return 1 if a component was removed, 0 if already at the root.
 */
int vault_navigation_parent(const VaultNavigation *v, char out[VAULT_CATEGORY_BYTES + 1]);
#endif
