#ifndef LINER_SESSION_WANI_BBS_H
#define LINER_SESSION_WANI_BBS_H

#include "session_mmm_internal.h"
#include "wani_core.h"
#include "wani_bbs_input.h"

enum { WANI_TOPIC_POST_TEXT = 1, WANI_TOPIC_DELETE_ID = 2 };
typedef enum { WANI_HOME_BOARD, WANI_INDEX, WANI_PAGES, WANI_ARTICLE } WaniView;
typedef struct {
    MmmUi common;
    WaniView view, back_from_read;
    uint32_t mode, root, article, parent, row_ids[8], page_ordinal, range_end;
    unsigned row_count;
    int opening, read_first, descending, unread, range_active, returning, password_step, topic_step;
    int traversal;
    WaniScanKind scan_kind;
    int scan_mark, topic_latest, editor_cancel;
    MmmTopicCursor topic;
    uint64_t since, until;
    uint32_t scan[MMM_SCAN_MAX];
    unsigned scan_count, scan_at;
    char author[33], reply_title[81], query[81];
    MmmPasswordChange change;
} WaniUi;

static inline WaniUi *wani(Session *s) {
    return s->ui_binding.state;
}

static inline const WaniUi *wani_view(const Session *s) {
    return s->ui_binding.state;
}

static inline int wani_active(const Session *s) {
    return s->ui_binding.active == session_ui_wani_bbs();
}
void wani_refresh(Session *);
int wani_prompt(Session *);
void wani_menu(Session *, int);
void wani_manage_menu(Session *);
/** Format local article and TOPIC times, using "--" for unknown dates. */
void wani_date(uint64_t timestamp, char date[21]);
/** Parse the mutable argument after TOPIC, including the latest-only selector. */
void wani_topic_command(Session *s, char *arg);
/** Consume the raw line for a pending post or deletion before command parsing. */
void wani_topic_input(Session *s, const char *line);
/** Render the page before requesting any read receipt. */
void wani_topic_result(Session *s, const ConferenceReply *reply);
/** Show TOPIC usage with the current continuation state. */
void wani_topic_help(Session *s);
void wani_help(Session *, const char *);
void wani_line(Session *, char *);
/** Submit a scoped operation. No reader state is changed on behalf of the caller. */
int wani_request(Session *s, int action, uint32_t number, int scope, MmmJob job);
/** Share mail selection and personal file commands with the directory dispatcher. */
void wani_open_mail(Session *s, char *recipient);
void wani_save_personal(Session *s, uint32_t id, int mail);
/** Parse a mutable scan command. Return zero for invalid options. */
/** A recognized scan is consumed even when no request slot is available. */
int wani_start_scan(Session *s, char *args, int open_notes);
/** Dispatch board keys only after global commands have declined the line. */
void wani_board_key(Session *s, const char *word, char *arg);
/** Apply typed results to the current reader. No result pointers are retained. */
void wani_reader_mode(Session *s, uint32_t mode);
void wani_reader_page(Session *s, const ArticlePage *page);
void wani_reader_window(Session *s, uint64_t since, uint64_t until);
void wani_reader_scan(Session *s, const MmmScanList *list);
/** Render only the mapped prefix of the borrowed page, or its read-first heading. */
void wani_article_list(Session *s, const ArticlePage *page, int continuation);
void wani_article_header(Session *s, const OperationContent *entry);
void wani_reply_heading(Session *s);
int wani_board_enter(Session *);
void wani_result(Session *, MmmJob, const OperationResult *, SessionResultView);
void wani_render_article(Session *, const OperationContent *);
/** Consume the line or translate its command byte in place for the common editor. */
int wani_editor_line(Session *s, char *line);
/** Handle personal file commands before directory-specific shortcuts. */
int wani_personal_command(Session *s, const WaniCommand *c);
int wani_secret(const Session *);
int wani_ready(const Session *);
int wani_store_personal(Session *, const char *, size_t);

#endif
