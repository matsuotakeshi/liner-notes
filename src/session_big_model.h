#ifndef LINER_SESSION_BIG_MODEL_H
#define LINER_SESSION_BIG_MODEL_H

#include "session_mmm_internal.h"

typedef enum {
    BIG_MODEL_READY,
    BIG_MODEL_DESTINATION,
    BIG_MODEL_TELEGRAM,
    BIG_MODEL_TERM_DATE,
    BIG_MODEL_OLD_PASSWORD,
    BIG_MODEL_NEW_PASSWORD,
    BIG_MODEL_CONFIRM_PASSWORD
} BigModelInput;
typedef enum { BIG_MODEL_BOARD, BIG_MODEL_FIND, BIG_MODEL_NEWS } BigModelList;

typedef struct {
    MmmUi shared;
    BigModelInput input;
    BigModelList list;
    ArticleScope scope;
    MmmScreen article_return, news_return;
    MmmTelegramTarget recipients[CONNECTION_MAX], destination;
    unsigned recipient_count;
    uint64_t since, until, override_since;
    uint32_t news_board, news_cursor;
    int override_date, unread, quiet, news_suspended;
    MmmPasswordChange change;
    char query[81];
    MmmArticlePage page;
} BigModelUi;

static inline int big_model_active(const Session *s) {
    return s->ui_binding.active == session_ui_big_model();
}
static inline const BigModelUi *big_model_view(const Session *s) {
    return s->ui_binding.state;
}

int big_model_ready(const Session *s);
int big_model_secret(const Session *s);
int big_model_prompt(Session *s);
void big_model_menu(Session *s, int requested);
void big_model_help(Session *s, const char *topic);
void big_model_line(Session *s, char *line);
int big_model_keys(const Session *s);
void big_model_key(Session *s, unsigned char ch);
void big_model_articles(Session *s, const ArticlePage *page, int read_first);
/** @brief Render a mapped page without advancing the scan or the read position.
 * @param[in,out] s Active BIG-Model session. A failed write aborts the session.
 * @param[in] page Borrowed authorized summaries, valid until rendering returns.
 */
void big_model_display_articles(Session *s, const ArticlePage *page);
void big_model_header(Session *s, uint32_t id, uint64_t timestamp, const char *author,
                      const char *title);
void big_model_set_menu_mode(Session *s, uint32_t mode);
int big_model_catalog_result(Session *s, MmmJob job, const OperationResult *r,
                             const OperationPage *page);
/* Build menu numbers and the matching addresses from the same filtered snapshot. */
void big_model_index_recipients(BigModelUi *ui, const ChatPresence *peers,
                                unsigned numbers[CONNECTION_MAX]);

#endif
