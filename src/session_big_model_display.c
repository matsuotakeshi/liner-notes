/** @file
 * @brief BIG-Model prompts, framed menus and article rows for the current UI state.
 */
#include "session_big_model.h"
#include "big_model_input.h"
#include "terminal_pager.h"
#include <stdio.h>
#include <string.h>

int big_model_prompt(Session *s) {
    const BigModelUi *ui = big_model_view(s);
    if (ui->shared.input != INPUT_NONE) {
        return 0;
    }
    if (!s->core.user) {
        session_display_menu_or_notice(s, DISPLAY_ID_PROMPT, NULL);
    } else if (ui->input == BIG_MODEL_DESTINATION) {
        session_display_menu_or_notice(s, DISPLAY_BIG_TELEGRAM_RECIPIENT, NULL);
    } else if (ui->input == BIG_MODEL_TELEGRAM) {
        session_display_menu_or_notice(s, DISPLAY_DIALOG_TELEGRAM_TEXT, NULL);
    } else if (ui->input == BIG_MODEL_OLD_PASSWORD) {
        session_display_menu_or_notice(s, DISPLAY_AUTH_PASSWORD_CURRENT, NULL);
    } else if (ui->input == BIG_MODEL_NEW_PASSWORD) {
        session_display_menu_or_notice(s, DISPLAY_AUTH_PASSWORD_NEW, NULL);
    } else if (ui->input == BIG_MODEL_CONFIRM_PASSWORD) {
        session_display_menu_or_notice(s, DISPLAY_AUTH_PASSWORD_CONFIRM, NULL);
    } else if (ui->input == BIG_MODEL_TERM_DATE) {
        session_display_menu_or_notice(s, DISPLAY_DIALOG_NEWS_DATE, NULL);
    } else if (ui->page.body) {
        session_display_menu_or_notice(s, DISPLAY_READER_MORE, NULL);
    } else {
        if (ui->shared.screen == TALK_SCREEN) {
            return 0;
        }
        mmm_area_prompt(s, ui->shared.screen);
    }
    return 1;
}

static unsigned big_model_width(const Session *s) {
    return terminal_dimensions(s->connection.columns, s->connection.rows).columns - 1;
}

static void big_model_rule(Session *s, unsigned width) {
    char rule[77];
    memset(rule, '=', width);
    memcpy(rule + width, "\r\n", 3);
    session_impl_queue_text(s, rule);
}

static unsigned frame_entry(Session *s, const SessionMenuItem *item, int wrap) {
    char entry[256];
    snprintf(entry, sizeof(entry), "[%s] %s", item->key, item->en);
    if (wrap) {
        session_menu_wrap(s, entry);
        return 0;
    }
    session_impl_queue_text(s, entry);
    return terminal_text_width(entry);
}

static void frame_cell(Session *s, const SessionMenuItem *item, unsigned space) {
    unsigned cells = item ? frame_entry(s, item, 0) : 0;
    char padding[75];
    memset(padding, ' ', space - cells);
    padding[space - cells] = 0;
    session_impl_queue_text(s, padding);
}

static void frame_columns(Session *s, const SessionMenuItem *const *items, size_t count,
                          unsigned frame, unsigned widest) {
    unsigned columns = 3;
    while (columns > 1 && (frame - 4 - 2 * (columns - 1)) / columns < widest) {
        columns--;
    }
    unsigned stride = (frame - 4 - 2 * (columns - 1)) / columns + 2;
    size_t height = (count + columns - 1) / columns;
    for (size_t row = 0; row < height; row++) {
        unsigned used = 2;
        session_impl_queue_text(s, "| ");
        for (unsigned col = 0; col < columns; col++) {
            size_t index = col * height + row;
            unsigned space = col + 1 < columns ? stride : frame - 1 - used;
            frame_cell(s, index < count ? items[index] : NULL, space);
            used += space;
        }
        session_impl_queue_text(s, "|\r\n");
    }
}

/* keys and translated labels have already passed the panel bounds check.
 * Use measured cells for layout and emit each item separately so combining
 * characters cannot overflow a byte buffer sized in display columns. */
static void big_model_frame(Session *s, DisplayScreen screen) {
    char text[8192];
    char *title = NULL;
    SessionPanelRow rows[48] = {0};
    const SessionMenuItem *items[96];
    size_t count = 0;
    size_t nrows = 0;
    if (!session_display_render_menu(s, screen, NULL, 0, text, sizeof(text)) ||
        !session_menu_panel_rows(text, rows, &nrows, 48, &title)) {
        session_impl_queue_text(s, message_text(mmm_view(s)->language, MSG_MENU_UNAVAILABLE));
        return;
    }
    unsigned frame = big_model_width(s);
    if (frame > 74) {
        frame = 74;
    }
    unsigned widest = 0;
    for (size_t i = 0; i < nrows; i++) {
        for (unsigned col = 0; col < 2; col++) {
            const SessionMenuItem *item = &rows[i].items[col];
            if (!item->key) {
                continue;
            }
            items[count++] = item;
            unsigned cells = 3 + terminal_text_width(item->key) + terminal_text_width(item->en);
            if (cells > widest) {
                widest = cells;
            }
        }
    }
    session_menu_wrap(s, title);
    big_model_rule(s, frame);
    if (widest > frame - 4) {
        for (size_t i = 0; i < count; i++) {
            frame_entry(s, items[i], 1);
        }
    } else {
        frame_columns(s, items, count, frame, widest);
    }
    big_model_rule(s, frame);
}

void big_model_menu(Session *s, int requested) {
    const BigModelUi *ui = big_model_view(s);
    if (!s->core.user) {
        session_display_menu_or_notice(s, DISPLAY_SIGN_IN_MENU, NULL);
        return;
    }
    if (ui->quiet && !requested) {
        return;
    }
    if (mmm_custom_submenu(s, ui->shared.screen)) {
        return;
    }
    switch (ui->shared.screen) {
    case MAIN_SCREEN:
        if (mmm_custom_main(s)) {
            return;
        }
        big_model_frame(s, DISPLAY_PANEL_BIG_MAIN);
        session_display_menu_or_notice(s, DISPLAY_BIG_MAIN_GUIDE, NULL);
        mmm_extensions_hint(s);
        session_ui_menu_hint(s);
        break;
    case TERM_SCREEN:
        big_model_frame(s, DISPLAY_PANEL_BIG_SETTINGS);
        session_display_menu_or_notice(s, DISPLAY_BIG_SETTINGS_GUIDE, NULL);
        break;
    case NOTES_SCREEN:
    case BOARD_SCREEN:
    case INDEX_SCREEN:
    case OPEN_SCREEN:
    case NEW_SCREEN:
    case MAIL_SCREEN:
    case FILER_SCREEN:
    case CHAT_SCREEN:
    case GAMES_SCREEN:
        session_impl_queue_text(s, message_text(mmm_view(s)->language, MSG_MENU_UNAVAILABLE));
        break;
    case MANAGE_SCREEN:
    case TALK_SCREEN:
        mmm_service_menu(s);
        break;
    case BIG_MODEL_EXT_SCREEN:
        session_display_menu_or_notice(s, DISPLAY_EXTENSIONS_MENU, NULL);
        mmm_extensions_hint(s);
        break;
    default:
        break;
    }
}

void big_model_help(Session *s, const char *topic) {
    (void)topic;
    big_model_menu(s, 1);
    if (big_model_view(s)->shared.screen == MAIN_SCREEN) {
        session_display_menu_or_notice(s, DISPLAY_UI_HELP_DETAILS, NULL);
    }
}

static unsigned sender_width(const Session *s) {
    return big_model_width(s) < 51 ? 7 : 14;
}

typedef struct {
    char number[16], date[9], clock[9], sender[48], title[81];
} BigArticleFields;

static DisplayListView article_layout(const Session *s, unsigned digits) {
    static const char padding[] = "        ";
    unsigned limit = sender_width(s);
    return (DisplayListView){.compact = big_model_width(s) < 51,
                             .column_padding = padding + sizeof(padding) - 1 - (digits - 3),
                             .sender_padding = padding + sizeof(padding) - 1 - (limit - 6)};
}

static DisplayListRow article_fields(const Session *s, unsigned digits,
                                     const ArticleSummary *article, uint64_t timestamp,
                                     const char *author, const char *title, int full_title,
                                     BigArticleFields *fields) {
    unsigned width = big_model_width(s), limit = sender_width(s);
    unsigned number = big_model_number_width(article->id);
    snprintf(fields->number, sizeof(fields->number), "%0*u%*s", (int)number, article->id,
             (int)(digits - number), "");
    big_model_article_time(timestamp, fields->date, fields->clock);
    size_t bytes = terminal_wrap_prefix(author, strlen(author), limit);
    memcpy(fields->sender, author, bytes);
    fields->sender[bytes] = 0;
    const char *full_author = full_title && author[bytes] ? author : NULL;
    int truncated = 0;
    if (width >= 51) {
        unsigned pad = limit - terminal_text_width(fields->sender);
        memset(fields->sender + bytes, ' ', pad);
        fields->sender[bytes + pad] = 0;
        unsigned remaining = width - digits - 23 - limit;
        if (!full_title && terminal_text_width(title) > remaining) {
            bytes = terminal_wrap_prefix(title, strlen(title), remaining - 1);
            memcpy(fields->title, title, bytes);
            fields->title[bytes] = 0;
            title = fields->title;
            truncated = 1;
        }
    }
    return (DisplayListRow){.article = article,
                            .number_text = fields->number,
                            .title = title,
                            .date = fields->date,
                            .clock = fields->clock,
                            .author = fields->sender,
                            .full_author = full_author,
                            .truncated = truncated};
}

void big_model_header(Session *s, uint32_t id, uint64_t timestamp, const char *author,
                      const char *title) {
    const unsigned digits = big_model_number_width(id);
    DisplayListView view = article_layout(s, digits);
    view.details = 1;
    ArticleSummary article = {.id = id};
    BigArticleFields fields;
    DisplayListRow row = article_fields(s, digits, &article, timestamp, author, title, 1, &fields);
    if (!session_display_emit_list(s, DISPLAY_ARTICLE_ROWS, view, &row, 1)) {
        session_display_unavailable(s);
    }
}

void big_model_display_articles(Session *s, const ArticlePage *page) {
    const BigModelUi *ui = big_model_view(s);
    const MmmUi *m = &ui->shared;
    unsigned digits = 5;
    for (unsigned i = 0; i < page->count; i++) {
        unsigned needed = big_model_number_width(page->rows[i].id);
        if (needed > digits) {
            digits = needed;
        }
    }
    DisplayListView view = article_layout(s, digits);
    view.scan = ui->list == BIG_MODEL_NEWS;
    view.unread_only = ui->unread;
    view.scan_all = ui->scope == ARTICLE_ALL;
    view.scan_subtree = ui->scope == ARTICLE_SUBTREE;
    view.scan_position = m->scan.at + 1;
    view.scan_total = m->scan.custom ? m->scan.count : 0;
    view.next = page->next || (view.scan && mmm_scan_has_next(&m->scan));
    view.show_footer = 1;
    DisplayListRow rows[DISPLAY_LIST_MAX];
    BigArticleFields fields[DISPLAY_LIST_MAX];
    for (unsigned i = 0; i < page->count; i++) {
        const ArticleSummary *row = &page->rows[i];
        rows[i] =
            article_fields(s, digits, row, row->created, row->author, row->title, 0, &fields[i]);
    }
    if (!session_display_emit_list(s, DISPLAY_ARTICLE_ROWS, view, rows, page->count)) {
        session_display_unavailable(s);
    }
}
