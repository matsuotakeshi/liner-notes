/* A test adapter exercises selection independently of the built-in UIs. */
#include "session.h"
#include "session_internal.h"
#include "session_display.h"
#include "session_wwiv.h"
#include "session_big_model.h"
#include "session_wani_bbs.h"
#include "session_net_cock.h"
#include "session_vs.h"
#include "session_erika_k.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

static unsigned entered, left, lines, prepared, received, doors, ticks, menus, prompts, helps;
static SessionResultStatus status;
static int preserve_position;
static int receipt_output(void *context, const char *text, size_t size) {
    char *buffer = context;
    size_t used = strlen(buffer);
    assert(used + size < 1024);
    memcpy(buffer + used, text, size);
    buffer[used + size] = 0;
    return 1;
}
static int output(void *context, const char *text, size_t size) {
    (void)text;
    *(size_t *)context += size;
    return 1;
}
static void enter(Session *s, int initial, int menu, Language language) {
    (void)initial;
    rtbbs(s)->presentation.ui.enabled = menu;
    rtbbs(s)->presentation.ui.language = language;
    entered++;
}
static void leave(Session *s) {
    (void)s;
    left++;
}
static void line(Session *s, char *text, size_t size) {
    (void)s;
    assert(size == 5 && !strcmp(text, "mixed"));
    lines++;
}
static int prepare(Session *s, const OperationResult *r) {
    (void)s;
    (void)r;
    prepared++;
    return preserve_position;
}
static void result(Session *s, const OperationResult *r, SessionResultView view, uint64_t now,
                   int cancelled) {
    assert(!s->core.pending && s->core.now == now && cancelled == preserve_position);
    if (r->auth > 0) {
        assert(s->core.user == (uint32_t)r->auth && s->core.user_epoch == r->user_epoch);
    }
    if (view.status == SESSION_RESULT_FAILED) {
        assert(!view.effects && !view.content && !view.page && !view.body && !view.attachments);
    } else {
        assert(view.effects == &r->feedback);
    }
    status = view.status;
    received++;
}
static void door(Session *s) {
    assert(!s->connection.door);
    doors++;
}
static void tick(Session *s, uint64_t now) {
    assert(s->core.now == now);
    ticks++;
}
static int uppercase(const Session *s, const char *line, size_t size) {
    (void)s;
    (void)line;
    (void)size;
    return 1;
}

static void menu(Session *s, int explicit_request) {
    (void)s;
    (void)explicit_request;
    menus++;
}
static void prompt(Session *s) {
    (void)s;
    prompts++;
}
static void help(Session *s, const char *topic) {
    (void)s;
    assert(!*topic);
    helps++;
}

static int transport_empty;
static unsigned drain_checks;
static int drained(void *context) {
    (void)context;
    drain_checks++;
    return transport_empty;
}

/* A missing worker reports failure only after the adapter asks to commit the
 * mark. The end-to-end WWIV test covers the same request with a live store. */
static void wwiv_output_receipt(Session *s, OperationResult *r, SessionUiConfig config) {
    size_t written = 0;
    SessionIO io = {.context = &written, .write = output, .drained = drained};
    assert(session_init_ui(s, io, 500, 1, 1, 1, 1, LANGUAGE_EN, &config));
    s->core.user = 1;
    s->core.board = 3;
    WwivUi *u = wwiv_state(s);
    u->common.input = INPUT_NONE;
    OperationContent article = {.kind = 1, .state = ARTICLE_VISIBLE, .board = 3, .id = 22};
    SessionResultView view = {
        .status = SESSION_RESULT_OK, .content = &article, .body = "first line\r\n"};

    transport_empty = 0;
    u->common.pager = 0;
    wwiv_result(s, JOB_WWIV_BODY, r, view);
    size_t before = written;
    assert(u->seen_article == 22 && u->seen_board == 3 && !session_ready(s));
    assert(!session_line(s, "Q", 1, 5));
    drain_checks = 0;
    s->core.pending = 1;
    wwiv_tick(s);
    assert(!drain_checks && u->seen_article == 22);
    s->core.pending = 0;
    wwiv_tick(s);
    assert(written == before && u->seen_article == 22);
    assert(drain_checks == 1);
    transport_empty = 1;
    wwiv_tick(s);
    assert(written > before && !u->seen_article && session_ready(s));
    assert(drain_checks == 2);

    /* Synchronous writers have no queue callback. A second tick must not resubmit. */
    u->restore = 0;
    s->connection.io.drained = NULL;
    transport_empty = 0;
    wwiv_result(s, JOB_WWIV_BODY, r, view);
    assert(u->seen_article == 22);
    before = written;
    wwiv_tick(s);
    assert(written > before && !u->seen_article && session_ready(s));
    before = written;
    wwiv_tick(s);
    assert(written == before && drain_checks == 2);
    s->connection.io.drained = drained;

    transport_empty = 0;
    u->common.pager = 1;
    session_dimensions(s, 40, 5);
    view.body = "1\r\n2\r\n3\r\n4\r\n5\r\n6\r\n7\r\n8\r\n";
    wwiv_result(s, JOB_WWIV_BODY, r, view);
    assert(u->question == WWIV_PAGE_MORE && !u->seen_article);
    assert(session_line(s, "Q", 1, 6) && !u->seen_article);

    u->common.pager = 0;
    wwiv_result(s, JOB_WWIV_BODY, r, view);
    assert(u->seen_article == 22);
    session_revoke(s);
    assert(!u->seen_article && !session_ready(s));
    session_dispose(s);
}

static int page_output(void *context, const char *text, size_t size) {
    unsigned *pages = context;
    if (size == 10 && !memcmp(text, "one\r\ntwo\r\n", size)) {
        pages[0]++;
    }
    if (size == 14 && !memcmp(text, "three\r\nfour!\r\n", size)) {
        pages[1]++;
    }
    return 1;
}

/* A queued article outlives its projection. Stopping or refreshing must
 * discard the unread tail instead of displaying it on the next key. */
static void check_article_pages(Session *s, OperationResult *r, const char *profile) {
    SessionUiConfig config = session_ui_default();
    assert(session_ui_configure(&config, "FIXED", profile, profile));
    OperationContent article = {.kind = 1, .state = ARTICLE_VISIBLE, .board = 3, .id = 22};
    for (unsigned mode = 0; mode < 5; mode++) {
        unsigned pages[2] = {0};
        SessionIO io = {.context = pages, .write = page_output};
        assert(session_init_ui(s, io, 506, 1, 1, 1, 1, LANGUAGE_EN, &config));
        s->core.user = 1;
        s->core.board = 3;
        session_dimensions(s, 40, 5);
        MmmUi *m = mmm_state(s);
        m->input = INPUT_NONE;
        m->pager = 1;
        m->job = JOB_READ;
        char body[] = "one\r\ntwo\r\nthree\r\nfour!\r\n";
        SessionResultView view = {.status = SESSION_RESULT_OK, .content = &article, .body = body};
        mmm_result(s, r, view, 10, 0);
        assert(pages[0] == 1 && !pages[1] && !s->core.pending && session_keys(s));
        memset(body, 'x', sizeof(body) - 1);
        if (mode == 1) {
            session_key(s, ktbbs_active(s) ? '0' : 'q', 11);
        } else if (mode == 2) {
            session_board_refresh(s);
        } else if (mode == 3) {
            session_access_refresh(s);
        }
        if (mode != 4) {
            session_key(s, ' ', 12);
        }
        assert(pages[0] == 1 && pages[1] == (mode == 0));
        session_dispose(s);
    }
}

/* Deliver synthetic worker pages one at a time. With no worker running, a
 * follow-up request cannot consume the cursor or supply an unsolicited reply. */
static void scan_reply(Session *s, OperationResult *r, MmmJob job) {
    mmm_state(s)->job = job;
    mmm_result(s, r, (SessionResultView){.status = SESSION_RESULT_OK, .page = &r->page}, 45, 0);
    assert(!s->core.pending);
}

/* An ordinary open retains the page. A continuous open starts at the
 * selected board without applying the global time cutoff. */
static void check_scan_window(Session *s, const char *profile) {
    SessionUiConfig config = session_ui_default();
    assert(session_ui_configure(&config, "FIXED", profile, profile));
    size_t written = 0;
    SessionIO io = {.context = &written, .write = output};
    assert(session_init_ui(s, io, 518, 1, 1, 1, 1, LANGUAGE_EN, &config));
    s->core.user = 8;
    OperationResult *r = calloc(1, sizeof(*r));
    assert(r);
    r->since = UINT64_C(5000000000);
    r->until = r->since + 120;
    MmmUi *m = mmm_state(s);
    m->screen = OPEN_SCREEN;
    m->open_board = 31;
    m->row_count = 4;
    m->stream_at = 2;
    m->stream_next = 60;
    m->stream_seen = 88;
    m->service_next = 90;
    m->scan.custom = 1;
    m->scan.count = 2;
    m->scan.at = 1;
    scan_reply(s, r, JOB_NEW_BEGIN);
    assert(!m->new_since && !m->new_until && m->row_count == 4 && m->stream_seen == 88);
    scan_reply(s, r, JOB_OPEN_WINDOW);
    assert(m->screen == OPEN_SCREEN && m->new_since == r->since && m->new_until == r->until);
    assert(m->row_count == 4 && m->stream_at == 2 && m->stream_next == 60 && m->stream_seen == 88);
    m->sequence_override = 1;
    m->session_since = r->since - 1;
    scan_reply(s, r, JOB_OPEN_WINDOW);
    assert(m->new_since == m->session_since && m->new_until == r->until);
    m->stream_is_board = 1;
    m->continuous = 1;
    scan_reply(s, r, JOB_OPEN_WINDOW);
    assert(m->screen == NEW_SCREEN && !m->new_since && m->new_until == r->until);
    assert(!m->scan.custom && m->scan.at == 1 && m->service_next == 90);
    assert(!m->row_count && !m->stream_at && !m->stream_next && !m->stream_seen);
    m->stream_is_board = 0;
    m->stream_seen = 99;
    r->page.kind = OPERATION_PAGE_MMM_SCANLIST;
    MmmScanList *list = &r->page.data.mmm_scanlist;
    list->custom = 1;
    list->count = 1;
    list->rows[0].board = 42;
    scan_reply(s, r, JOB_NEW_BEGIN);
    assert(m->new_since == m->session_since && m->new_until == r->until);
    assert(!m->service_next && !m->stream_seen && !m->scan.at);
    if (ktbbs_active(s)) {
        assert(!m->scan.custom && !m->scan.count);
    } else {
        assert(m->scan.custom && m->scan.count == 1 && m->scan.entries[0].board == 42);
    }
    free(r);
    session_dispose(s);
}

/* L follows the page cursor first. Enter reads each listed article before
 * advancing to the next board. Refusing a request must not skip a board. */
static void check_big_news_keys(Session *s, OperationResult *r) {
    MmmUi *m = mmm_state(s);
    ArticlePage *page = &r->page.data.articles;
    page->count = 1;
    page->rows[0].id = 503;
    page->next = 504;
    scan_reply(s, r, JOB_BIG_MODEL_PAGE);
    assert(m->screen == NEW_SCREEN && m->next == 504 && m->row_count == 1);
    char more[] = "L", enter[] = "";
    big_model_line(s, more);
    assert(!m->scan.at && !m->stream_at);
    page->next = 0;
    scan_reply(s, r, JOB_BIG_MODEL_PAGE);
    big_model_line(s, enter);
    assert(!m->scan.at && m->stream_at == 1);
    big_model_line(s, enter);
    assert(m->scan.at == 1);
    big_model_line(s, more);
    assert(m->scan.at == 1 && !s->core.pending);
}

/* A refused request must not consume a paused stream or the pending date. */
static void check_busy_scan_start(Session *s, const char *profile) {
    size_t written = 0;
    SessionIO io = {.context = &written, .write = output};
    SessionUiConfig config = session_ui_default();
    assert(session_ui_configure(&config, "FIXED", profile, profile));
    assert(session_init_ui(s, io, 515, 1, 1, 1, 1, LANGUAGE_EN, &config));
    s->core.user = 7;
    s->core.pending = 1;
    const SessionUiAdapter *ui = s->ui_binding.active;
    MmmUi *m = mmm_state(s);
    m->screen = MAIN_SCREEN;
    m->job = JOB_BOARDS;
    m->stream_paused = m->stream_is_board = 1;
    m->session_since = 1234;
    size_t before = written;
    if (ui == session_ui_ktbbs()) {
        KtbbsUi *k = s->ui_binding.state;
        k->news_at = 53;
        ui->line(s, (char[]){"N"}, 1);
        assert(k->question == KT_NEWS_DATE);
        ui->line(s, (char[]){"@ 2026-12-22"}, 12);
        assert(k->question == KT_NEWS_DATE && k->news_at == 53);
    } else {
        ui->line(s, (char[]){"new -n"}, 6);
    }
    assert(written > before && s->core.pending && m->job == JOB_BOARDS);
    assert(!m->continuous && m->stream_paused && m->stream_is_board);
    assert(!m->sequence_override && m->session_since == 1234);
    s->core.pending = 0;
    session_dispose(s);
}

static void check_scan_pages(Session *s, const char *profile) {
    size_t written = 0;
    SessionIO io = {.context = &written, .write = output};
    SessionUiConfig config = session_ui_default();
    assert(session_ui_configure(&config, "FIXED", profile, profile));
    assert(session_init_ui(s, io, 507, 1, 1, 1, 1, LANGUAGE_EN, &config));
    OperationResult *r = calloc(1, sizeof(*r));
    assert(r);
    s->core.user = 12;
    MmmUi *m = mmm_state(s);
    int big = big_model_active(s);
    if (big) {
        BigModelUi *ui = s->ui_binding.state;
        ui->list = BIG_MODEL_NEWS;
    }
    r->page.kind = OPERATION_PAGE_MMM_SCANLIST;
    MmmScanList *list = &r->page.data.mmm_scanlist;
    list->custom = 1;
    list->count = 2;
    list->rows[0].board = 19;
    list->rows[0].mode = MMM_SCAN_FALLBACK;
    list->rows[1].board = 7;
    list->rows[1].mode = MMM_SCAN_FALLBACK;
    scan_reply(s, r, big ? JOB_BIG_MODEL_WINDOW : JOB_NEW_BEGIN);
    assert(m->scan.custom && m->scan.count == 2 && !m->scan.at);
    memset(&r->page, 0, sizeof(r->page));
    assert(m->scan.entries[0].board == 19 && m->scan.entries[1].board == 7);
    r->page.kind = OPERATION_PAGE_ARTICLES;
    ArticlePage *page = &r->page.data.articles;
    MmmJob job = big ? JOB_BIG_MODEL_PAGE : JOB_NEW_PAGE;
    page->next = 99;
    scan_reply(s, r, job);
    assert(!m->scan.at && !m->scan.fallback);
    page->next = 0;
    if (!big) {
        scan_reply(s, r, job);
        assert(!m->scan.at && m->scan.fallback);
    }
    scan_reply(s, r, job);
    assert(m->scan.at == 1 && !m->scan.fallback);
    if (big) {
        /* Replay the same two destinations with a nonempty first page. */
        m->scan.at = 0;
        check_big_news_keys(s, r);
    } else {
        page->count = 1;
        page->rows[0].id = 501;
        page->next = 502;
        scan_reply(s, r, job);
        assert(m->scan.had_match && m->service_next == 502 && m->rows[0] == 501);
        page->count = page->next = 0;
        scan_reply(s, r, job);
        assert(m->scan.at == 2 && !m->scan.fallback && !m->service_next);
    }
    free(r);
    session_dispose(s);
}

/* A drained stream submits the displayed article before the next row. With
 * no worker, the receipt remains queued in MMM, even when already paused. */
static void check_stream_receipt(Session *s, const char *profile) {
    size_t written = 0;
    SessionIO io = {.context = &written, .write = output, .drained = drained};
    SessionUiConfig config = session_ui_default();
    assert(session_ui_configure(&config, "FIXED", profile, profile));
    assert(session_init_ui(s, io, 516, 1, 1, 1, 1, LANGUAGE_EN, &config));
    s->core.user = 7;
    s->core.board = 3;
    MmmUi *m = mmm_state(s);
    m->screen = NEW_SCREEN;
    m->continuous = 1;
    m->row_count = 2;
    m->rows[1] = 55;
    m->stream_at = 1;
    m->stream_seen = 22;
    m->stream_seen_board = 9;
    const SessionUiAdapter *ui = s->ui_binding.active;
    size_t before = written;
    transport_empty = 0;
    ui->tick(s, 100);
    assert(written == before && m->continuous && !m->stream_paused);
    transport_empty = 1;
    s->core.pending = 1;
    ui->tick(s, 101);
    assert(written == before && m->continuous && m->stream_seen == 22);
    s->core.pending = 0;
    ui->tick(s, 102);
    assert(written > before && !m->continuous && m->stream_paused);
    before = written;
    ui->tick(s, 103);
    assert(written > before && !s->core.pending && m->stream_at == 1);
    assert(m->stream_seen == 22 && m->stream_seen_board == 9 && s->core.board == 3);
    session_dispose(s);
}

/* ERIKA-K stops the current thread on refusal instead of advancing it. */
static void check_append_receipt(Session *s, SessionUiConfig config) {
    size_t written = 0;
    SessionIO io = {.context = &written, .write = output, .drained = drained};
    assert(session_init_ui(s, io, 517, 1, 1, 1, 1, LANGUAGE_EN, &config));
    s->core.user = 7;
    s->core.board = 3;
    ErikaUi *u = erika_state(s);
    u->restore_settings = 0;
    u->reading = ERIKA_READING_ONE;
    u->thread_board = 9;
    u->thread_id = 11;
    u->delivered_id = 22;
    u->advance = ERIKA_ADVANCE_SEEN;
    strcpy(u->body, "append");
    transport_empty = 0;
    size_t before = written;
    erika_tick(s);
    assert(written == before && u->delivered_id == 22 && u->advance == ERIKA_ADVANCE_SEEN);
    transport_empty = 1;
    erika_tick(s);
    assert(written > before && !s->core.pending && s->core.board == 3);
    assert(u->reading == ERIKA_READING_NONE && u->advance == ERIKA_ADVANCE_NONE);
    assert(!u->delivered_id && !u->thread_id && !*u->body);
    before = written;
    erika_tick(s);
    assert(written == before);
    session_dispose(s);
}

/* Continuous reading shares the same cursor but not the same control keys. */
static void check_stream_keys(Session *s, const char *profile) {
    size_t written = 0;
    SessionIO io = {.context = &written, .write = output};
    SessionUiConfig config = session_ui_default();
    assert(session_ui_configure(&config, "FIXED", profile, profile));
    assert(session_init_ui(s, io, 505, 1, 1, 1, 1, LANGUAGE_EN, &config));
    s->core.user = 7;
    MmmUi *m = mmm_state(s);
    int ktbbs = s->ui_binding.active == session_ui_ktbbs();
    m->screen = NEW_SCREEN;
    m->continuous = 1;
    m->stream_at = 3;
    m->stream_seen = 22;
    assert(session_keys(s));
    session_key(s, ktbbs ? 'q' : ' ', 100);
    assert(m->continuous && !m->stream_paused);
    session_key(s, 'C', 101);
    assert(!m->continuous && m->stream_paused && session_keys(s));
    session_key(s, ktbbs ? 'c' : 'y', 102);
    assert(!m->continuous && m->stream_paused);
    session_key(s, ktbbs ? 'Y' : 'c', 103);
    assert(m->continuous && !m->stream_paused);
    session_key(s, 3, 104);
    assert(!m->continuous && m->stream_paused);
    session_key(s, ktbbs ? '0' : '/', 105);
    assert(!m->stream_paused && !m->continuous && m->screen == MAIN_SCREEN);
    assert(m->stream_at == 3 && m->stream_seen == 22 && !s->core.pending);
    session_dispose(s);
}

/** @brief A busy screen retains only its own mail and consumes the batch once. */
static void check_deferred_mail(Session *s, const char *profile) {
    size_t written = 0;
    SessionIO io = {.context = &written, .write = output};
    SessionUiConfig config = session_ui_default();
    assert(session_ui_configure(&config, "FIXED", profile, profile));
    assert(session_init_ui(s, io, 504, 1, 1, 1, 1, LANGUAGE_EN, &config));
    s->core.user = 7;
    MmmUi *m = mmm_state(s);
    const SessionUiAdapter *adapter = s->ui_binding.active;
    for (unsigned mode = 0; mode < 8; mode++) {
        s->connection.door = mode == 0;
        s->connection.binary = mode == 1;
        s->connection.zmodem = mode == 2;
        s->connection.zmodem_start = mode == 3;
        s->core.pending = mode == 4;
        m->input = mode == 5 ? INPUT_LOGIN : INPUT_NONE;
        m->chatting = mode == 6;
        m->continuous = mode == 7;
        size_t before = written;
        session_mail_arrived(s, 8);
        session_mail_arrived(s, 7);
        session_mail_arrived(s, 7);
        adapter->tick(s, 100);
        assert(written == before && m->notifications.mail.arrivals == 2);

        s->connection.door = 0;
        s->connection.binary = 0;
        s->connection.zmodem = 0;
        s->connection.zmodem_start = 0;
        s->core.pending = 0;
        m->input = INPUT_NONE;
        m->chatting = 0;
        m->continuous = 0;
        adapter->tick(s, 101);
        assert(written > before && !m->notifications.mail.arrivals);
        before = written;
        adapter->tick(s, 102);
        assert(written == before);
    }
    session_mail_arrived(s, 7);
    session_mail_notify(s, 7, 1, 5);
    session_mail_notify(s, 7, 0, 4);
    session_mail_arrived(s, 7);
    assert(m->notifications.mail.denied && !m->notifications.mail.arrivals);
    session_dispose(s);
}

static void check_stock_runtime_notices(Session *s, SessionIO io) {
    SessionUiConfig config = session_ui_default();
    const SessionNotice timings[] = {SESSION_NOTICE_TIME_WARNING, SESSION_NOTICE_TIME_GRACE,
                                     SESSION_NOTICE_IDLE_WARNING, SESSION_NOTICE_IDLE_CLOSED};
    char message[900];

    for (unsigned i = 0; i < config.count; i++) {
        const char *name = config.adapters[i]->name;
        assert(session_ui_configure(&config, "FIXED", name, name));
        for (int lang = LANGUAGE_JA; lang < LANGUAGE_COUNT; lang++) {
            assert(session_init_ui(s, io, 503, 1, 1, 1, 1, (Language)lang, &config));
            assert(!strcmp(session_ui_name(s), name));
            for (size_t j = 0; j < sizeof(timings) / sizeof(timings[0]); j++) {
                assert(session_display_runtime_notice(s, timings[j], message, sizeof(message)));
                assert(*message && strstr(message, "\r\n"));
            }
            assert(session_display_render_charset_notice(s, DISPLAY_GUIDE_CHARSET_RESTORED,
                                                         "Shift_JIS", message, sizeof(message)));
            assert(!strcmp(message, "CHARSET Shift_JIS\r\n"));
            assert(session_display_render_charset_notice(s, DISPLAY_GUIDE_CHARSET_RESTORE_FAILED,
                                                         "CP932", message, sizeof(message)));
            assert(strstr(message, "CHARSET LIST"));
            assert(session_display_render_charset_notice(s, DISPLAY_GUIDE_CHARSET_RETRY, "EUC-JP",
                                                         message, sizeof(message)));
            assert(strstr(message, lang == LANGUAGE_EN ? "enter the line again"
                                                       : "行を入力し直してください"));
            s->connection.door = 1;
            assert(!session_display_render_charset_notice(s, DISPLAY_GUIDE_CHARSET_RETRY, "UTF-8",
                                                          message, sizeof(message)));
            assert(
                session_display_runtime_notice(s, SESSION_NOTICE_DOOR, message, sizeof(message)));
            const char *destination = !strcmp(name, "rtbbs") ? "BBS"
                                      : lang == LANGUAGE_EN  ? "game menu"
                                                             : "ゲーム一覧";
            assert(strstr(message, "Ctrl-]") && strstr(message, destination));
            assert(!session_display_runtime_notice(s, SESSION_NOTICE_IDLE_WARNING, message,
                                                   sizeof(message)));
            s->connection.door = 0;
            s->connection.zmodem = 1;
            assert(
                !session_display_runtime_notice(s, SESSION_NOTICE_DOOR, message, sizeof(message)));
            s->connection.zmodem = 0;
            session_dispose(s);
        }
    }
}

/* The transport asks about echo suppression, input holds and automatic
 * reading independently. A non-secret prompt may still prevent UI changes. */
static void check_input_snapshot(Session *s) {
    const SessionUiAdapter *adapter = s->ui_binding.active;
    void *state = s->ui_binding.state;
    MmmUi *shared = state;
    assert(shared->input == INPUT_NONE && !session_secret(s));
    assert(!session_auto_read(s) && !session_ui_snapshot(s).hold_input);
    shared->input = INPUT_PASSWORD;
    assert(session_secret(s));
    shared->input = INPUT_BOARD_PASSWORD;
    assert(session_secret(s));
    shared->input = INPUT_FILE_PASSWORD;
    assert(session_secret(s));
    shared->input = INPUT_BODY;
    assert(!session_secret(s) && session_ui_snapshot(s).editing);
    shared->input = INPUT_NONE;
    if (adapter == session_ui_big_model()) {
        BigModelUi *u = state;
        u->input = BIG_MODEL_CONFIRM_PASSWORD;
        assert(session_secret(s));
        u->input = BIG_MODEL_READY;
    } else if (adapter == session_ui_wani_bbs()) {
        WaniUi *u = state;
        u->password_step = 1;
        assert(session_secret(s));
        u->password_step = 0;
    } else if (adapter == session_ui_net_cock()) {
        NetCockUi *u = state;
        u->input = NC_PASSWORD_NEW;
        assert(session_secret(s));
        u->input = NC_IDLE;
    } else if (adapter == session_ui_vs()) {
        VsUi *u = state;
        u->automatic = 1;
        assert(session_auto_read(s) && !session_secret(s));
        u->automatic = 0;
    } else if (adapter == session_ui_wwiv()) {
        WwivUi *u = state;
        u->password = 1;
        assert(session_secret(s) && !session_ui_snapshot(s).hold_input);
        u->password = 0;
        u->seen_article = 31;
        assert(!session_secret(s) && session_ui_snapshot(s).hold_input);
        u->seen_article = 0;
    } else if (adapter == session_ui_erika_k()) {
        ErikaUi *u = state;
        u->prompt = ERIKA_PASS_REPEAT;
        assert(session_secret(s));
        u->prompt = ERIKA_IDLE;
        u->advance = ERIKA_ADVANCE_SEEN;
        assert(session_auto_read(s) && !session_secret(s));
        u->advance = ERIKA_ADVANCE_NONE;
    }
    assert(!session_secret(s) && !session_auto_read(s) && !session_ui_snapshot(s).hold_input);
}

/* A private question must block switching even on the shared main screen. */
static void check_profile_guard(Session *s) {
    const SessionUiAdapter *adapter = s->ui_binding.active;
    void *state = s->ui_binding.state;
    assert(adapter->can_leave(s));
    if (adapter == session_ui_ktbbs()) {
        ((KtbbsUi *)state)->question = KT_FILE_BOARD;
    } else if (adapter == session_ui_big_model()) {
        ((BigModelUi *)state)->input = BIG_MODEL_OLD_PASSWORD;
    } else if (adapter == session_ui_wani_bbs()) {
        ((WaniUi *)state)->topic_step = 1;
    } else if (adapter == session_ui_net_cock()) {
        ((NetCockUi *)state)->in_batch = 1;
    } else if (adapter == session_ui_vs()) {
        ((VsUi *)state)->posting = 1;
    } else if (adapter == session_ui_wwiv()) {
        ((WwivUi *)state)->question = WWIV_RECIPIENT;
    } else if (adapter == session_ui_erika_k()) {
        ((ErikaUi *)state)->restore_settings = 1;
    } else {
        assert(adapter == session_ui_mmm() || adapter == session_ui_mash());
        ((MmmUi *)state)->input = INPUT_PASSWORD;
    }
    assert(!adapter->can_leave(s));
}

/* A refresh invalidates both the common page and dialect-owned continuations.
 * A pending worker reply must not consume the deferred settings restore. */
static void check_profile_refresh(Session *s, int access) {
    MmmUi *m = mmm_state(s);
    s->core.user = 12;
    s->ui_binding.active->enter(s, 0, 1, LANGUAGE_EN);
    s->core.pending = 1;
    s->ui_binding.active->tick(s, 100);
    s->core.pending = 0;
    if (net_cock_active(s)) {
        NetCockUi *u = s->ui_binding.state;
        assert(u->restore_mode);
    } else if (vs_active(s)) {
        VsUi *u = s->ui_binding.state;
        assert(u->restore_mode);
        u->scan = 1;
        u->automatic = 1;
        s->core.pending = 1;
        session_scan_stop(s);
        assert(!u->scan && !u->automatic && u->scan_cancelled);
        s->core.pending = 0;
    } else if (wwiv_active(s)) {
        WwivUi *u = wwiv_state(s);
        assert(u->restore);
        u->seen_article = 71;
        u->seen_board = 5;
        u->question = WWIV_PAGE_MORE;
        u->page_offset = 1;
        strcpy(u->article_page, "old article");
    } else if (erika_active(s)) {
        ErikaUi *u = erika_state(s);
        assert(u->restore_settings);
        u->prompt = ERIKA_THREAD_MORE;
        u->reading = ERIKA_READING_SCAN;
        u->advance = ERIKA_ADVANCE_NEXT;
        session_scan_stop(s);
        assert(u->prompt == ERIKA_IDLE && !erika_automatic(s));
        u->prompt = ERIKA_BODY_MORE;
        u->delivered_id = 9;
        u->body_offset = 1;
        strcpy(u->body, "old append");
    } else if (wani_active(s)) {
        WaniUi *u = s->ui_binding.state;
        u->row_count = 4;
    }
    m->screen = access ? NEW_SCREEN : INDEX_SCREEN;
    m->row_count = 2;
    m->next = 17;
    if (access) {
        session_access_refresh(s);
    } else {
        session_board_refresh(s);
    }
    assert(!m->row_count && m->next == (access ? 17u : 0u));
    if (wwiv_active(s)) {
        WwivUi *u = wwiv_state(s);
        assert(!u->seen_article && !u->seen_board && !u->page_offset && !*u->article_page);
        assert(u->question == WWIV_NO_QUESTION);
    } else if (erika_active(s)) {
        ErikaUi *u = erika_state(s);
        assert(!u->delivered_id && !u->body_offset && !*u->body && u->prompt == ERIKA_IDLE);
    } else if (wani_active(s)) {
        WaniUi *u = s->ui_binding.state;
        assert(!u->row_count);
    }
}

/* Routing depends on the selected adapter, even with nonstandard registry slots. */
static void check_reordered_profiles(Session *s, SessionIO io, SessionUiConfig profiles) {
    for (unsigned i = 1, j = profiles.count - 1; i < j; i++, j--) {
        const SessionUiAdapter *saved = profiles.adapters[i];
        profiles.adapters[i] = profiles.adapters[j];
        profiles.adapters[j] = saved;
    }
    assert(session_ui_config_valid(&profiles));
    for (unsigned i = 1; i < profiles.count; i++) {
        profiles.default_index = i;
        assert(session_init_ui(s, io, 500, 1, 1, 1, 1, LANGUAGE_EN, &profiles));
        assert(s->ui_binding.active == profiles.adapters[i]);
        check_input_snapshot(s);
        check_profile_guard(s);
        session_dispose(s);
        for (int access = 0; access < 2; access++) {
            assert(session_init_ui(s, io, 500, 1, 1, 1, 1, LANGUAGE_EN, &profiles));
            check_profile_refresh(s, access);
            session_dispose(s);
        }
    }
}

/* Filter the displayed snapshot, retaining its generation for a later send. */
static void check_displayed_peers(void) {
    ChatPresence *list = calloc(1, sizeof(*list));
    assert(list);
    list->count = 4;
    list->rows[0] = (ChatPresenceRow){.connection = 3, .login = "self"};
    list->rows[1] = (ChatPresenceRow){.connection = 5, .generation = 123, .login = "alice"};
    list->rows[2] = (ChatPresenceRow){.connection = 8, .accepts_telegram = 1};
    list->rows[3] = (ChatPresenceRow){.connection = 13,
                                      .generation = UINT64_C(4294967312),
                                      .login = "bob",
                                      .accepts_telegram = 1};
    mmm_filter_peers(list, 3);
    assert(list->count == 2);
    assert(list->rows[0].connection == 5 && list->rows[1].connection == 13);
    assert(!mmm_displayed_peer(list, 3, 0) && !mmm_displayed_peer(list, 8, 1));
    assert(!mmm_displayed_peer(list, 5, 1));
    assert(mmm_displayed_peer(list, 5, 0) == &list->rows[0]);
    const ChatPresenceRow *peer = mmm_displayed_peer(list, 13, 1);
    assert(peer && peer->generation == UINT64_C(4294967312) && !strcmp(peer->login, "bob"));
    list->count = 0;
    assert(!mmm_displayed_peer(list, 13, 1));
    free(list);
}

/* A muted row is still visible but never shifts a later destination. */
static void check_telegram_numbers(void) {
    ChatPresence *list = calloc(1, sizeof(*list));
    BigModelUi *ui = calloc(1, sizeof(*ui));
    assert(list && ui);
    unsigned numbers[CONNECTION_MAX];
    list->count = CONNECTION_MAX;
    for (unsigned i = 0; i < list->count; i++) {
        list->rows[i].connection = 2 * i + 7;
        list->rows[i].generation = UINT64_C(4294967312) + i;
        list->rows[i].accepts_telegram = 1;
    }
    big_model_index_recipients(ui, list, numbers);
    assert(ui->recipient_count == CONNECTION_MAX && numbers[CONNECTION_MAX - 1] == CONNECTION_MAX);
    for (unsigned i = 0; i < list->count; i++) {
        list->rows[i].accepts_telegram = i % 2;
    }
    big_model_index_recipients(ui, list, numbers);
    assert(ui->recipient_count == CONNECTION_MAX / 2);
    for (unsigned i = 0; i < list->count; i++) {
        if (i % 2 == 0) {
            assert(!numbers[i]);
            continue;
        }
        assert(numbers[i] == i / 2 + 1);
        const MmmTelegramTarget *target = &ui->recipients[numbers[i] - 1];
        assert(target->connection == list->rows[i].connection);
        assert(target->generation == list->rows[i].generation);
    }
    list->count = 0;
    big_model_index_recipients(ui, list, numbers);
    assert(!ui->recipient_count);
    free(ui);
    free(list);
}

static void check_registry_defaults(SessionUiConfig c) {
    assert(c.policy == SESSION_UI_FIXED && c.count == 10 && c.allowed == 1 &&
           !strcmp(c.adapters[0]->name, "rtbbs"));
    assert(c.adapters[1] == session_ui_mmm());
    assert(c.adapters[2] == session_ui_mash() && c.adapters[2] != c.adapters[1]);
    assert(c.adapters[3] == session_ui_ktbbs() && c.adapters[3] != c.adapters[1]);
    assert(c.adapters[2]->login_required);
    SessionUiConfig mash = c;
    assert(session_ui_configure(&mash, "MEMBERS", "mash", "rtbbs,mmm,mash"));
    assert(mash.default_index == 2 && mash.allowed == 7 && mash.policy == SESSION_UI_MEMBERS);
    assert(!session_ui_configure(&mash, "ALL", "mash", "rtbbs,mmm"));
    SessionUiConfig ktbbs = c;
    assert(session_ui_configure(&ktbbs, "ALL", "ktbbs", "rtbbs,mmm,ktbbs"));
    assert(ktbbs.default_index == 3 && ktbbs.allowed == 11);
    assert(!session_ui_configure(&ktbbs, "FIXED", "ktbbs", "rtbbs,mmm,mash"));
    SessionUiConfig big_model = c;
    assert(
        session_ui_configure(&big_model, "MEMBERS", "big-model", "rtbbs,mmm,mash,ktbbs,big-model"));
    assert(big_model.default_index == 4 && big_model.allowed == 31);
    assert(big_model.adapters[4] == session_ui_big_model() &&
           big_model.adapters[4]->login_required);
    assert(!session_ui_configure(&big_model, "ALL", "big-model", "rtbbs,mmm"));
    SessionUiConfig wani = c;
    assert(
        session_ui_configure(&wani, "ALL", "wani-bbs", "rtbbs,mmm,mash,ktbbs,big-model,wani-bbs"));
    assert(wani.default_index == 5 && wani.allowed == 63);
    assert(wani.adapters[5] == session_ui_wani_bbs() && wani.adapters[5]->login_required);
    assert(!session_ui_configure(&wani, "FIXED", "wani-bbs", "rtbbs"));
    SessionUiConfig net = c;
    assert(session_ui_configure(&net, "MEMBERS", "net-cock",
                                "rtbbs,mmm,mash,ktbbs,big-model,wani-bbs,net-cock"));
    assert(net.default_index == 6 && net.allowed == 127 &&
           net.adapters[6] == session_ui_net_cock());
    SessionUiConfig vs = c;
    assert(session_ui_configure(&vs, "ALL", "vs",
                                "rtbbs,mmm,mash,ktbbs,big-model,wani-bbs,net-cock,vs"));
    assert(vs.default_index == 7 && vs.allowed == 255 && vs.adapters[7] == session_ui_vs());
    assert(!session_ui_configure(&vs, "FIXED", "vs", "rtbbs,mmm"));
}

static void check_profile_readers(Session *s, OperationResult *r, SessionUiConfig c) {
    SessionUiConfig wwiv = c;
    assert(session_ui_configure(&wwiv, "ALL", "wwiv",
                                "rtbbs,mmm,mash,ktbbs,big-model,wani-bbs,net-cock,vs,wwiv"));
    assert(wwiv.default_index == 8 && wwiv.allowed == 511 && wwiv.adapters[8] == session_ui_wwiv());
    wwiv_output_receipt(s, r, wwiv);
    check_article_pages(s, r, "ktbbs");
    check_article_pages(s, r, "big-model");
    check_busy_scan_start(s, "mmm");
    check_busy_scan_start(s, "mash");
    check_busy_scan_start(s, "ktbbs");
    check_scan_window(s, "mmm");
    check_scan_window(s, "mash");
    check_scan_window(s, "ktbbs");
    check_scan_pages(s, "mmm");
    check_scan_pages(s, "mash");
    check_scan_pages(s, "big-model");
    check_stream_receipt(s, "mmm");
    check_stream_receipt(s, "mash");
    check_stream_receipt(s, "ktbbs");
    check_stream_keys(s, "mmm");
    check_stream_keys(s, "mash");
    check_stream_keys(s, "ktbbs");
    check_deferred_mail(s, "mmm");
    check_deferred_mail(s, "mash");
    SessionUiConfig erika = c;
    assert(
        session_ui_configure(&erika, "ALL", "erika-k",
                             "rtbbs,mmm,mash,ktbbs,big-model,wani-bbs,net-cock,vs,wwiv,erika-k"));
    assert(erika.default_index == 9 && erika.allowed == 1023 &&
           erika.adapters[9] == session_ui_erika_k());
    assert(session_ui_config_valid(&c));
    check_append_receipt(s, erika);
}

static void check_profile_connections(Session *s, OperationResult *r, SessionIO io,
                                      SessionUiConfig c, const size_t *written) {
    SessionUiConfig profiles = c;
    assert(
        session_ui_configure(&profiles, "ALL", "mmm",
                             "rtbbs,mmm,mash,ktbbs,big-model,wani-bbs,net-cock,vs,wwiv,erika-k"));
    for (unsigned i = 1; i < profiles.count; i++) {
        profiles.default_index = i;
        assert(session_init_ui(s, io, 500, 1, 1, 1, 1, LANGUAGE_EN, &profiles));
        size_t before = *written;
        s->connection.zmodem_receive = 2;
        session_transfer_receipt(s, 0);
        session_transfer_receipt(s, 17);
        assert(*written == before);
        check_input_snapshot(s);
        check_profile_guard(s);
        session_dispose(s);
    }
    check_reordered_profiles(s, io, profiles);
    /* Runtime routes a committed removal only to this member's chat connections.
     * Every renderer must observe the same session-close and stale-result policy. */
    for (unsigned i = 0; i < profiles.count; i++) {
        profiles.default_index = i;
        assert(session_init_ui(s, io, 500, 1, 1, 1, 1, LANGUAGE_EN, &profiles));
        size_t before = *written;
        session_chat_kick(s);
        assert(s->core.closing && *written > before);
        r->session = s->core.id;
        r->slot = s->core.slot;
        assert(!session_core_matches(&s->core, r));
        before = *written;
        session_chat_kick(s);
        assert(*written == before);
        session_dispose(s);
    }
}

static void check_rejected_bindings(Session *s, SessionIO io, SessionUiConfig c,
                                    const SessionUiAdapter *alt, const size_t *written) {
    SessionUiConfig bad = c;
    bad.count = 0;
    assert(!session_ui_config_valid(&bad));
    bad = c;
    bad.count = SESSION_UI_MAX + 1;
    assert(!session_ui_config_valid(&bad));
    bad = c;
    bad.allowed = 4;
    assert(!session_ui_config_valid(&bad));
    bad = c;
    bad.allowed = 2;
    assert(!session_ui_config_valid(&bad));
    bad = c;
    bad.default_index = 2;
    assert(!session_ui_config_valid(&bad));
    bad = c;
    bad.policy = (SessionUiPolicy)9;
    assert(!session_ui_config_valid(&bad));
    bad = c;
    bad.adapters[1] = bad.adapters[0];
    assert(!session_ui_config_valid(&bad));
    SessionUiAdapter broken = *alt;
    broken.help = NULL;
    bad = c;
    bad.adapters[1] = &broken;
    assert(!session_ui_config_valid(&bad));
    broken = *alt;
    broken.name = "invalid UI";
    assert(!session_ui_config_valid(&bad));
    assert(!session_init_ui(s, io, 500, 1, 0, 0, 1, LANGUAGE_EN, &bad));
    assert(!s->core.active && !*written);
}

static void check_selection_policy(Session *s, SessionIO io, SessionUiConfig c) {
    session_init(s, io, 500, 1, 0, 0, 1, LANGUAGE_EN);
    assert(!strcmp(session_ui_name(s), "rtbbs"));
    assert(session_ui_select(s, "mmm") == SESSION_UI_DENIED);
    assert(session_ui_select(s, "unknown") == SESSION_UI_UNKNOWN);
    session_dispose(s);
    assert(session_init_ui(s, io, 500, 1, 0, 0, 0, LANGUAGE_EN, &c));
    assert(session_ui_select(s, "test-alt") == SESSION_UI_DENIED);
    assert(session_ui_select(s, "rtbbs") == SESSION_UI_UNCHANGED);
    session_dispose(s);
    c.policy = SESSION_UI_MEMBERS;
    assert(session_init_ui(s, io, 500, 1, 0, 0, 0, LANGUAGE_EN, &c));
    assert(session_ui_select(s, "test-alt") == SESSION_UI_DENIED);
    s->core.user = 7;
    s->core.user_epoch = 11;
    s->core.board_grants[1] = 19;
    assert(session_ui_select(s, "test-alt") == SESSION_UI_SELECTED);
    assert(s->core.user == 7 && s->core.user_epoch == 11 && s->core.board_grants[1] == 19);
    assert(session_ui_select(s, "rtbbs") == SESSION_UI_SELECTED && left == 1);
    session_dispose(s);
    c.policy = SESSION_UI_ALL;
    c.allowed = 1;
    assert(session_init_ui(s, io, 500, 1, 0, 0, 0, LANGUAGE_EN, &c));
    assert(session_ui_select(s, "test-alt") == SESSION_UI_DENIED);
    session_dispose(s);
    c.allowed = 3;
    assert(session_init_ui(s, io, 500, 1, 0, 0, 0, LANGUAGE_EN, &c));
    c.allowed = 1;
    c.policy = SESSION_UI_FIXED; /* Existing connection retains its policy snapshot. */
    assert(s->ui_binding.config.allowed == 3 && s->ui_binding.config.policy == SESSION_UI_ALL);
    assert(session_ui_select(s, NULL) == SESSION_UI_INVALID);
    assert(session_ui_select(s, "MMM") == SESSION_UI_UNKNOWN);
}

static void check_busy_selection(Session *s) {
    /* Each barrier leaves the old adapter and state intact. */
#define BUSY(field, value)                                                                         \
    do {                                                                                           \
        (field) = (value);                                                                         \
        assert(session_ui_select(s, "test-alt") == SESSION_UI_BUSY);                               \
        assert(!strcmp(session_ui_name(s), "rtbbs"));                                              \
        (field) = 0;                                                                               \
    } while (0)
    BUSY(s->core.pending, 1);
    BUSY(s->core.wake, 123);
    BUSY(s->core.closing, 1);
    BUSY(rtbbs(s)->auth.password_mode, 'l');
    BUSY(rtbbs(s)->auth.application.step, 1);
    BUSY(rtbbs(s)->presentation.ui.input, UI_LOGIN);
    BUSY(rtbbs(s)->presentation.ui.view, UI_ARTICLE);
    BUSY(rtbbs(s)->presentation.classic_input, 1);
    BUSY(rtbbs(s)->presentation.classic_area, 1);
    BUSY(rtbbs(s)->presentation.game_menu, 1);
    BUSY(rtbbs(s)->presentation.page[0], 'x');
    BUSY(rtbbs(s)->presentation.preferences.exit_action, PREF_EXIT_QUIT);
    BUSY(rtbbs(s)->editor.editing, 1);
    BUSY(rtbbs(s)->editor.editor_upload, 1);
    BUSY(rtbbs(s)->editor.editor_confirm, 1);
    BUSY(rtbbs(s)->editor.editor_upload_question, 1);
    BUSY(rtbbs(s)->reading.reader.active, 1);
    BUSY(rtbbs(s)->reading.reader.automatic, 1);
    BUSY(rtbbs(s)->reading.check.active, 1);
    BUSY(rtbbs(s)->reading.profile_walk.pending, 1);
    BUSY(rtbbs(s)->reading.report.pending, 1);
    BUSY(rtbbs(s)->files.vault_mode, 1);
    BUSY(rtbbs(s)->files.batch_screen, 1);
    BUSY(rtbbs(s)->files.batch_copying, 1);
    BUSY(rtbbs(s)->files.file_selecting, 1);
    BUSY(rtbbs(s)->mail_state.mail_mode, 1);
    BUSY(rtbbs(s)->mail_state.mail_input, 1);
    BUSY(rtbbs(s)->mail_state.mail_pending, 1);
    BUSY(rtbbs(s)->mail_state.mail.delete_id, 1);
    BUSY(rtbbs(s)->conversation.chatting, 1);
    BUSY(rtbbs(s)->conversation.gather.mode, 1);
    BUSY(rtbbs(s)->conversation.outside_talk, 1);
    BUSY(rtbbs(s)->conversation.talk_select, 1);
    BUSY(rtbbs(s)->conversation.talk_once, 1);
    BUSY(rtbbs(s)->conversation.memo_input, 1);
    BUSY(rtbbs(s)->conversation.status_pending, 1);
    BUSY(rtbbs(s)->conversation.chat_pending, 1);
    BUSY(s->connection.door, 1);
    BUSY(s->connection.zmodem, 1);
    BUSY(s->connection.zmodem_start, 1);
    BUSY(s->connection.binary, 1);
    BUSY(s->connection.connector_literal, 1);
    BUSY(s->connection.binary_reader.used, 1);
#undef BUSY
    assert(connector_block_begin(&s->connection.connector_block, CONNECTOR_FILE_BLOCK, 2, 10) == 1);
    assert(session_ui_select(s, "test-alt") == SESSION_UI_BUSY);
    connector_block_clear(&s->connection.connector_block);
}

static void check_selected_callbacks(Session *s) {
    strcpy(rtbbs(s)->editor.draft.body, "retained buffer");
    s->connection.rows = 35;
    assert(session_ui_select(s, "test-alt") == SESSION_UI_SELECTED && !s->core.user);
    assert(!rtbbs(s)->editor.draft.body[0] &&
           s->connection.rows == 35); /* private state, common terminal size */
    assert(session_ui_select(s, "rtbbs") == SESSION_UI_SELECTED);
    assert(!strcmp(rtbbs(s)->editor.draft.body, "retained buffer"));
    /* Simulate an explicit user selection, retained across login restoration. */
    assert(session_ui_choose(s, "test-alt") == SESSION_UI_SELECTED);
    assert(session_line(s, "mixed", 5, 100) &&
           lines == 1); /* No RTBBS uppercase/command mapping. */
    assert(session_uppercase(s, "mixed", 5));
    rtbbs(s)->auth.password_mode = 'l';
    assert(!session_uppercase(s, "mixed", 5));
    rtbbs(s)->auth.password_mode = 0;
    s->connection.door = 1;
    session_door_finish(s);
    assert(doors == 1);
    /* An SSH input waiting for control messages must not advance the reader. */
    session_tick_deadlines(s, 100);
    assert(s->core.now == 100 && ticks == 0 && s->core.active);
    session_tick(s, 101);
    assert(ticks == 1);
}

static void check_result_dispatch(Session *s, OperationResult *r) {
    s->core.pending = 1;
    r->session = 499;
    r->slot = 1;
    r->auth = 7;
    r->user_epoch = 11;
    session_result(s, r, 102);
    assert(!prepared && !received && !s->core.user && s->core.pending);
    r->session = 500;
    r->slot = 2;
    session_result(s, r, 102);
    assert(!prepared && !received);
    r->slot = 1;
    session_result(s, r, 103);
    assert(prepared == 1 && received == 1 && s->core.user == 7 && status == SESSION_RESULT_OK);
    r->auth = 0;
    r->feedback.failed = 1;
    r->selected = 45;
    r->content.kind = 1;
    session_result(s, r, 104);
    assert(received == 2 && status == SESSION_RESULT_FAILED && !s->core.current);
    r->feedback.failed = 0;
    preserve_position = 1;
    session_result(s, r, 105);
    assert(!s->core.current);
    preserve_position = 0;
    session_result(s, r, 106);
    assert(s->core.current == 45);
    r->revoked = 1;
    unsigned before = received;
    session_result(s, r, 107);
    assert(received == before && !s->core.user && s->core.closing);
    s->connection.door = 1;
    session_door_finish(s);
    assert(doors == 1 && !s->connection.door);
    session_dispose(s);
}

static void check_deadlines_and_rendering(Session *s, SessionIO io, const SessionUiAdapter *alt) {
    SessionUiConfig c = session_ui_default();
    c.count = 2;
    c.adapters[1] = alt;
    c.allowed = 3;
    c.default_index = 1;
    assert(session_init_ui(s, io, 501, 1, 0, 0, 0, LANGUAGE_JA, &c));
    assert(!strcmp(session_ui_name(s), "test-alt"));
    assert(connector_block_begin(&s->connection.connector_block, CONNECTOR_FILE_BLOCK, 2, 10) == 1);
    unsigned before = ticks;
    session_tick(s, UINT64_MAX);
    assert(!s->core.active && ticks == before);
    session_dispose(s);
    assert(session_init_ui(s, io, 501, 1, 0, 0, 0, LANGUAGE_JA, &c));
    assert(connector_block_begin(&s->connection.connector_block, CONNECTOR_FILE_BLOCK, 2, 10) == 1);
    before = ticks;
    session_tick_deadlines(s, 60009);
    assert(s->core.active && s->connection.connector_block.data && ticks == before);
    session_tick_deadlines(s, 60010);
    assert(!s->core.active && !s->connection.connector_block.data && ticks == before);
    session_dispose(s);
    /* Reuse only the RTBBS input adapter; its UI events go to the selected renderer. */
    SessionUiAdapter renderer = *alt;
    renderer.line = session_ui_rtbbs()->line;
    renderer.menu = menu;
    renderer.prompt = prompt;
    renderer.help = help;
    c.adapters[1] = &renderer;
    assert(session_init_ui(s, io, 502, 1, 0, 0, 1, LANGUAGE_EN, &c));
    assert(session_line(s, "HELP", 4, 200) && helps == 1 && prompts);
    assert(session_line(s, "MENU", 4, 201) && menus == 1);
    session_dispose(s);
}

static void check_missing_notices(Session *s, SessionIO io) {
    /* No display tree is installed yet. The renderer handles a missing notice
     * without aborting a Door launch, progress update or the session timer. */
    SessionUiConfig config = session_ui_default();
    for (unsigned i = 0; i < config.count; i++) {
        const char *name = config.adapters[i]->name;
        assert(session_ui_configure(&config, "FIXED", name, name));
        for (int lang = LANGUAGE_JA; lang < LANGUAGE_COUNT; lang++) {
            assert(session_init_ui(s, io, 503, 1, 1, 1, 1, (Language)lang, &config));
            const SessionNotice kinds[] = {SESSION_NOTICE_DOOR,        SESSION_NOTICE_TIME_WARNING,
                                           SESSION_NOTICE_TIME_GRACE,  SESSION_NOTICE_IDLE_WARNING,
                                           SESSION_NOTICE_IDLE_CLOSED, SESSION_NOTICE_PROGRESS};
            for (size_t j = 0; j < sizeof(kinds) / sizeof(kinds[0]); j++) {
                char message[900];
                s->connection.door = kinds[j] == SESSION_NOTICE_DOOR;
                s->connection.zmodem = kinds[j] == SESSION_NOTICE_PROGRESS;
                assert(session_notice(s, kinds[j], 50, 10, 20, message, sizeof(message)));
                assert(!strcmp(message, message_text((Language)lang, MSG_NOTICE_UNAVAILABLE)));
            }
            s->connection.zmodem = 1;
            char suppressed[32] = "untouched";
            assert(session_notice(s, SESSION_NOTICE_TIME_WARNING, 0, 0, 0, suppressed,
                                  sizeof(suppressed)) &&
                   !*suppressed);
            session_dispose(s);
        }
    }
}

static void check_configured_notices(Session *s, SessionIO io) {
    session_display_configure_stock("./runtime", 0);
    for (int language = LANGUAGE_JA; language < LANGUAGE_COUNT; language++) {
        session_init(s, io, 503, 1, 0, 0, 1, (Language)language);
        char receipt_text[1024] = {0};
        SessionIO original = s->connection.io;
        s->connection.io = (SessionIO){.write = receipt_output, .context = receipt_text};
        session_display_registration(
            s, &(RegistrationReceipt){.status = REG_RESERVED, .automatic = 1, .login = "ln00042"});
        assert(strstr(receipt_text, "ln00042") && strstr(receipt_text, "SYSOP"));
        assert(strstr(receipt_text,
                      language == LANGUAGE_JA ? "登録未完了" : "Registration incomplete"));
        assert(!s->core.user);
        s->connection.io = original;
        char message[900];
        assert(session_notice(s, SESSION_NOTICE_DOOR, 0, 0, 0, message, sizeof(message)));
        assert(strstr(message, language == LANGUAGE_JA ? "ゲーム開始" : "Game started"));
        s->connection.zmodem = 1;
        assert(session_notice(s, SESSION_NOTICE_PROGRESS, 50, 10, 20, message, sizeof(message)) &&
               strstr(message, "50%") && strstr(message, "10 / 20"));
        /* Runtime delivers progress only while the helper owns the terminal. */
        char progress[192];
        assert(session_notice(s, SESSION_NOTICE_PROGRESS, 100, 0, 0, progress, sizeof(progress)) &&
               strstr(progress, "100%") && strstr(progress, "0 / 0"));
        assert(session_notice(s, SESSION_NOTICE_PROGRESS, 33, 1, 3, progress, sizeof(progress)) &&
               strstr(progress, "33%") && strstr(progress, "1 / 3"));
        assert(!session_notice(s, SESSION_NOTICE_PROGRESS, 33, 1, 3, progress, 2));
        s->connection.zmodem = 0;
        assert(session_notice(s, SESSION_NOTICE_PROGRESS, 33, 1, 3, progress, sizeof(progress)) &&
               !*progress);
        assert(!session_notice(s, SESSION_NOTICE_DOOR, 0, 0, 0, message, 2));
        rtbbs(s)->conversation.chat_notice = 1;
        assert(!session_ui_snapshot(s).redraw);
        rtbbs(s)->conversation.chat_prompting = 1;
        assert(session_ui_snapshot(s).redraw);
        s->connection.binary = 1;
        assert(!session_ui_snapshot(s).redraw);
        s->connection.binary = 0;
        s->connection.door = 1;
        assert(!session_ui_snapshot(s).redraw);
        s->connection.door = 0;
        s->connection.zmodem = 1;
        assert(!session_ui_snapshot(s).redraw);
        s->connection.zmodem = 0;
        assert(session_ui_snapshot(s).redraw);
        rtbbs(s)->auth.password_mode = 'a';
        assert(!session_ui_snapshot(s).redraw && session_secret(s));
        rtbbs(s)->auth.password_mode = 0;
        rtbbs(s)->presentation.ui.enabled = 0;
        assert(!session_ui_snapshot(s).redraw);
        assert(session_notice(s, SESSION_NOTICE_IDLE_CLOSED, 0, 0, 0, message, sizeof(message)) &&
               !strcmp(message, "BYE idle timeout\r\n"));
        session_dispose(s);
        assert(!s->ui_binding.state);
        for (unsigned index = 0; index < SESSION_UI_MAX; index++) {
            assert(!s->ui_binding.states[index]);
        }
    }
}

void session_ui_adapter_test(void) {
    check_displayed_peers();
    check_telegram_numbers();
    Session *s = calloc(1, sizeof(*s));
    OperationResult *r = calloc(1, sizeof(*r));
    assert(s && r);
    size_t written = 0;
    SessionIO io = {&written, output, NULL, NULL};
    SessionUiConfig c = session_ui_default();
    check_registry_defaults(c);
    check_profile_readers(s, r, c);
    check_profile_connections(s, r, io, c, &written);
    written = 0;
    SessionUiAdapter alt = *session_ui_rtbbs();
    alt.name = "test-alt";
    alt.enter = enter;
    alt.leave = leave;
    alt.line = line;
    alt.keep_position = prepare;
    alt.result = result;
    alt.door_finish = door;
    alt.tick = tick;
    alt.uppercase = uppercase;
    c.adapters[1] = &alt;
    c.count = 2;
    c.allowed = 3;
    assert(session_ui_config_valid(&c));
    check_rejected_bindings(s, io, c, &alt, &written);
    check_selection_policy(s, io, c);
    check_busy_selection(s);
    check_selected_callbacks(s);
    check_result_dispatch(s, r);
    check_deadlines_and_rendering(s, io, &alt);
    check_missing_notices(s, io);
    check_configured_notices(s, io);
    check_stock_runtime_notices(s, io);
    free(r);
    free(s);
    puts(
        "PASS: RTBBS registry, policy snapshot, safe selection, selected UI routing and Core-before-UI effects");
}
