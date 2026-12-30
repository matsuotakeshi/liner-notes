#ifndef LINER_WANI_CORE_H
#define LINER_WANI_CORE_H

enum {
    WANI_VIEW_GET = 1,
    WANI_VIEW_SET,
    WANI_SUBSCRIBE,
    WANI_UNSUBSCRIBE,
    WANI_SUBSCRIPTIONS,
    WANI_SEQUENCE_GET,
    WANI_SEQUENCE_SET,
    WANI_SEQUENCE_ADVANCE,
    WANI_BROWSE,
    WANI_RESOLVE,
    WANI_SCAN_TARGETS,
    WANI_WITHDRAW,
    WANI_RETITLE
};
enum { WANI_VIEW_DEFAULT, WANI_VIEW_FLAT, WANI_VIEW_MNOTES };
/* Existing WANI_BROWSE scope values shared by the request builder and worker.
 * Only a page request uses the supplied note root. */
typedef enum {
    WANI_BROWSE_FLAT = 0,
    WANI_BROWSE_ROOTS = 1,
    WANI_BROWSE_PAGES = 2,
    WANI_BROWSE_NEWS = 3
} WaniBrowseScope;

#define BOARD_WANI '\x1a'

#endif
