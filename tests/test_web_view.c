/* Pin complete CONNECTOR VIEW frames and failure paths. */
#include "session_internal.h"
#include "session_web_response.h"
#include "content_limits.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    unsigned writes;
    const char *expected;
} Frame;

static int check_frame(void *context, const char *text, size_t size) {
    Frame *frame = context;
    assert(frame->expected && !frame->writes);
    assert(size == strlen(frame->expected));
    assert(memcmp(text, frame->expected, size) == 0);
    frame->writes++;
    return 1;
}

/** A missing expected frame means the operation must abort without writing. */
static void expect_frame(OperationResult *result, SessionResultView view, int check,
                         const char *expected) {
    Session *session = calloc(1, sizeof(*session));
    if (!session) {
        abort();
    }
    Frame frame = {.expected = expected};
    session->core.active = 1;
    session->connection.io = (SessionIO){.write = check_frame, .context = &frame};
    strcpy(session->connection.connector_view_nonce, "42");
    session->connection.connector_check_request = check;
    session->connection.connector_check.active = check;
    assert(session_impl_web_view_result(session, result, view));
    assert(frame.writes == (expected != NULL));
    assert(session->core.active == (expected != NULL));
    assert(!session->connection.connector_check_request);
    assert(!session->connection.connector_view_nonce[0]);
    assert(!session_impl_web_view_result(session, result, view));
    free(session);
}

/** The outer VIEW frame is checked before session availability. A pending
 * operation prevents submission without requiring a live worker. */
static void view_requests(void) {
    static const struct {
        const char *fields;
        int door;
        int boards;
        const char *error;
    } cases[] = {
        {"files 0", 1, 1, NULL},
        {"files 0 1x", 1, 1, NULL},
        {"files 0 1\tdocs", 0, 1, NULL},
        {"files 0 1 docs|bad", 1, 1, "connector busy"},
        {"files 0 1 docs|bad", 0, 0, "connector view syntax"},
        {"files 00 001 docs", 0, 0, "no board"},
        {"files 00 001 docs", 0, 1, "board busy"},
        {"file_search 0 2 docs|read me", 0, 1, "board busy"},
        {"file_children 0 0 ", 0, 1, "connector view syntax"},
        {"file_children 0 0  ", 0, 1, "board busy"},
        {"mail 0 0", 0, 0, "board busy"},
        {"batch_list 0 0", 0, 0, "login required"},
        {"batch_list 0 0 extra", 0, 0, "connector view syntax"},
    };
    Session *s = calloc(1, sizeof(*s));
    SessionRtbbsState *state = calloc(1, sizeof(*state));
    if (!s || !state) {
        abort();
    }
    s->ui_binding.state = state;
    s->core.active = s->core.pending = 1;
    const char *nonce = "0123456789abcdef0123456789abcdef";
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        char payload[128], expected[160];
        int n = snprintf(payload, sizeof(payload), "%s %s", nonce, cases[i].fields);
        assert(n > 0 && (size_t)n < sizeof(payload));
        Frame frame = {0};
        if (cases[i].error) {
            n = snprintf(expected, sizeof(expected),
                         "CONNECTOR VIEW %s {\"text\":\"ERR %s\\u000d\\u000a\",\"data\":{}}\r\n",
                         nonce, cases[i].error);
            assert(n > 0 && (size_t)n < sizeof(expected));
            frame.expected = expected;
        }
        s->connection.io = (SessionIO){.write = check_frame, .context = &frame};
        s->connection.door = cases[i].door;
        s->core.board_enabled = cases[i].boards;
        session_impl_web_view(s, payload);
        assert(frame.writes == (cases[i].error != NULL));
        assert(s->core.active && s->core.pending && !s->core.structured);
        assert(!s->connection.connector_view_nonce[0]);
    }
    free(state);
    free(s);
}

static void check_pages(OperationResult *result) {
    Session *s = calloc(1, sizeof(*s));
    if (!s) {
        abort();
    }
    s->core.active = 1;
    Frame frame = {0};
    s->connection.io = (SessionIO){.write = check_frame, .context = &frame};
    CheckTraversal *check = &s->connection.connector_check;
    static const struct {
        int found;
        uint32_t next;
        uint32_t cursor;
        int finished;
        const char *expected;
    } cases[] = {
        {0, 5, 12, 0, "false"},
        {1, 8, 8, 0, "false"},
        {1, 0, 0, 1, "true"},
    };
    check->active = 3;
    check->cursor = 12;
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        char expected[160];
        int n = snprintf(expected, sizeof(expected),
                         "CONNECTOR VIEW 42 {\"text\":\"\",\"data\":{\"check\":"
                         "{\"active\":true,\"finished\":%s}}}\r\n",
                         cases[i].expected);
        assert(n > 0 && (size_t)n < sizeof(expected));
        frame = (Frame){.expected = expected};
        strcpy(s->connection.connector_view_nonce, "42");
        s->connection.connector_check_request = 1;
        check->pending = 1;
        result->feedback.page_found = cases[i].found;
        result->feedback.page_next = cases[i].next;
        SessionResultView view = {0};
        view.status = cases[i].found ? SESSION_RESULT_OK : SESSION_RESULT_FAILED;
        assert(session_impl_web_view_result(s, result, view));
        assert(!s->connection.connector_check_request && !s->connection.connector_view_nonce[0]);
        assert(!session_impl_web_view_result(s, result, view));
        assert(frame.writes == 1 && s->core.active);
        assert(!check->pending && check->active == 3 && check->cursor == cases[i].cursor);
        assert(check->finished == cases[i].finished);
    }
    memset(result, 0, sizeof(*result));
    free(s);
}

static void board_pages(OperationResult *result) {
    OperationPage *page = &result->page;
    SessionResultView view = {.status = SESSION_RESULT_OK, .page = page};
    page->kind = OPERATION_PAGE_BOARDS;
    expect_frame(result, view, 0,
                 "CONNECTOR VIEW 42 {\"text\":\"\",\"data\":{\"next\":0,\"boards\":[]}}\r\n");
    page->data.boards.next = 8;
    page->data.boards.count = 2;
    ArticleBoardRow *row = page->data.boards.rows;
    row[0].id = 1;
    row[0].writable = 1;
    row[0].unread = 7;
    strcpy(row[0].title, "A\"B\\C");
    row[1].id = 5;
    row[1].parent = 1;
    row[1].depth = 1;
    row[1].unread_known = 1;
    strcpy(row[1].title, "掲示板");
    expect_frame(result, view, 1,
                 "CONNECTOR VIEW 42 {\"text\":\"\",\"data\":{\"next\":8,\"boards\":["
                 "{\"id\":\"1\",\"parent\":\"0\",\"depth\":\"0\",\"write\":\"yes\","
                 "\"unread\":\"-\",\"title\":\"A\\\"B\\\\C\"},"
                 "{\"id\":\"5\",\"parent\":\"1\",\"depth\":\"1\",\"write\":\"no\","
                 "\"unread\":\"0\",\"title\":\"掲示板\"}],"
                 "\"check\":{\"active\":true,\"finished\":false}}}\r\n");
}

static void file_board_frames(OperationResult *result) {
    OperationPage *page = &result->page;
    SessionResultView view = {.status = SESSION_RESULT_OK, .page = page};
    memset(page, 0, sizeof(*page));
    page->kind = OPERATION_PAGE_FILE_BOARDS;
    VaultQueryBoards *boards = &page->data.file_boards;
    boards->count = 3;
    boards->next = 8;
    boards->rows[0].can_upload = 1;
    strcpy(boards->rows[1].name, "docs");
    strcpy(boards->rows[1].display, "A\"B");
    strcpy(boards->rows[2].name, "docs/lib");
    expect_frame(result, view, 0,
                 "CONNECTOR VIEW 42 {\"text\":\"\",\"data\":{\"next\":8,\"file_boards\":["
                 "{\"upload\":true,\"path\":\"-\",\"title\":\"-\"},"
                 "{\"upload\":false,\"path\":\"docs\",\"title\":\"A\\\"B\"},"
                 "{\"upload\":false,\"path\":\"docs/lib\",\"title\":\"docs/lib\"}]}}\r\n");

    /* Child pages have no upload field and do not substitute the root marker. */
    memset(page, 0, sizeof(*page));
    page->kind = OPERATION_PAGE_FILE_CHILDREN;
    VaultQueryChildren *children = &page->data.file_children;
    children->count = 3;
    strcpy(children->rows[1].name, "docs");
    strcpy(children->rows[1].display, "A\\B");
    strcpy(children->rows[2].name, "tools");
    expect_frame(result, view, 0,
                 "CONNECTOR VIEW 42 {\"text\":\"\",\"data\":{\"next\":0,\"file_boards\":["
                 "{\"path\":\"\",\"title\":\"\"},"
                 "{\"path\":\"docs\",\"title\":\"A\\\\B\"},"
                 "{\"path\":\"tools\",\"title\":\"tools\"}]}}\r\n");
}

static void file_pages(OperationResult *result) {
    OperationPage *page = &result->page;
    SessionResultView view = {.status = SESSION_RESULT_OK, .page = page};
    memset(page, 0, sizeof(*page));
    page->kind = OPERATION_PAGE_DOWNLOAD_STATS;
    page->data.download_stats.count = 1;
    page->data.download_stats.next = 3;
    page->data.download_stats.rows[0].file = 13;
    page->data.download_stats.rows[0].count = UINT64_C(4294967301);
    expect_frame(result, view, 0,
                 "CONNECTOR VIEW 42 {\"text\":\"\",\"data\":{\"next\":3,\"report\":{"
                 "\"kind\":\"table\",\"title\":\"FILESTATS\",\"columns\":[\"file\",\"downloads\"],"
                 "\"rows\":[[\"13\",\"4294967301\"]],\"next\":3}}}\r\n");
    memset(page, 0, sizeof(*page));
    page->kind = OPERATION_PAGE_FILE_TEXT;
    page->data.file_text.id = 5;
    page->data.file_text.size = 4;
    memcpy(page->data.file_text.text, "a\0\nbX", 5);
    expect_frame(result, view, 0,
                 "CONNECTOR VIEW 42 {\"text\":\"\",\"data\":{\"next\":0,"
                 "\"file_text\":{\"id\":5,\"body\":\"a\\u0000\\u000ab\"}}}\r\n");
}

static void upload_frames(OperationResult *result) {
    static const struct {
        int state;
        const char *label;
    } cases[] = {
        {VAULT_UPLOAD_ACTIVE, "ACTIVE"},
        {VAULT_UPLOAD_COMMITTED, "COMMITTED"},
        {VAULT_UPLOAD_CANCELLED, "CANCELLED"},
        {-1, "CANCELLED"},
    };
    OperationPage *page = &result->page;
    SessionResultView view = {.status = SESSION_RESULT_OK, .page = page};
    memset(page, 0, sizeof(*page));
    page->kind = OPERATION_PAGE_UPLOAD;
    VaultUpload *upload = &page->data.upload;
    upload->id = 7;
    upload->received = 9;
    upload->size = 12;
    const char *digest = "0000000000000000000000000000000000000000000000000000000000000000";
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        upload->state = cases[i].state;
        char expected[512];
        int n = snprintf(expected, sizeof(expected),
                         "CONNECTOR VIEW 42 {\"text\":\"\",\"data\":{\"upload\":{\"id\":7,"
                         "\"state\":\"%s\",\"received\":9,\"size\":12,\"sha256\":\"%s\"},"
                         "\"report\":{\"kind\":\"fields\",\"title\":\"UPLOADSTATUS\",\"fields\":["
                         "[\"file\",\"7\"],[\"status\",\"%s\"],[\"received\",\"9\"],"
                         "[\"bytes\",\"12\"],[\"sha256\",\"%s\"]]}}}\r\n",
                         cases[i].label, digest, cases[i].label, digest);
        assert(n > 0 && (size_t)n < sizeof(expected));
        expect_frame(result, view, 0, expected);
    }
}

static void field_frames(OperationResult *result) {
    OperationPage *page = &result->page;
    SessionResultView view = {.status = SESSION_RESULT_OK, .page = page};
    memset(page, 0, sizeof(*page));
    page->kind = OPERATION_PAGE_PREFERENCES;
    page->data.preferences.language = 1;
    expect_frame(
        result, view, 0,
        "CONNECTOR VIEW 42 {\"text\":\"\",\"data\":{\"report\":{"
        "\"kind\":\"fields\",\"title\":\"PREFS\",\"fields\":[[\"status\",\"NONE\"]]}}}\r\n");
    page->data.preferences.present = 1;
    page->data.preferences.editor = 1;
    page->data.preferences.columns = 42;
    page->data.preferences.rows = 24;
    expect_frame(
        result, view, 0,
        "CONNECTOR VIEW 42 {\"text\":\"\",\"data\":{\"report\":{"
        "\"kind\":\"fields\",\"title\":\"PREFS\",\"fields\":[[\"language\",\"en\"],"
        "[\"pager\",\"OFF\"],[\"editor\",\"LINE\"],[\"columns\",\"42\"],[\"rows\",\"24\"]]}}}\r\n");

    memset(page, 0, sizeof(*page));
    page->kind = OPERATION_PAGE_APPLICATION;
    MemberApplication *application = &page->data.application;
    application->profile.user = 2;
    strcpy(application->profile.name, "user");
    strcpy(application->notes.values[0], "absent");
    application->notes.present[1] = 1;
    strcpy(application->notes.values[1], "ok\n");
    expect_frame(result, view, 0,
                 "CONNECTOR VIEW 42 {\"text\":\"\",\"data\":{\"report\":{"
                 "\"kind\":\"fields\",\"title\":\"APPLICATION\",\"fields\":["
                 "[\"user\",\"2\"],[\"login\",\"user\"],[\"HANDLE\",\"\"],[\"BIO\",\"\"],"
                 "[\"LOCATION\",\"\"],[\"OCCUPATION\",\"\"],[\"INTERESTS\",\"\"],"
                 "[\"WEBSITE\",\"\"],[\"CONTACT\",\"\"],[\"MACHINE\",\"\"],[\"BIRTHDAY\",\"\"],"
                 "[\"REALNAME\",\"\"],[\"KANA\",\"\"],[\"ADDRESS\",\"\"],[\"PHONE\",\"\"],"
                 "[\"SYSOPNOTE\",\"ok\\u000a\"]]}}}\r\n");

    memset(page, 0, sizeof(*page));
    page->kind = OPERATION_PAGE_FILE_DETAIL;
    VaultQueryDetail *file = &page->data.file_detail;
    file->entry.id = 7;
    file->entry.size = 21;
    strcpy(file->entry.name, "a\"b");
    strcpy(file->entry.description, "a\tb");
    strcpy(file->protocol, "Z");
    expect_frame(result, view, 0,
                 "CONNECTOR VIEW 42 {\"text\":\"\",\"data\":{\"report\":{"
                 "\"kind\":\"fields\",\"title\":\"FILE\",\"fields\":["
                 "[\"file\",\"7\"],[\"bytes\",\"21\"],[\"sha256\","
                 "\"0000000000000000000000000000000000000000000000000000000000000000\"],"
                 "[\"name\",\"a\\\"b\"],[\"description\",\"a\\u0009b\"],[\"publisher\",\"\"],"
                 "[\"category\",\"-\"],[\"ASCII\",\"OFF\"],[\"protocol\",\"Z\"]]}}}\r\n");
}

static void report_frames(OperationResult *result) {
    OperationPage *page = &result->page;
    SessionResultView view = {.status = SESSION_RESULT_OK, .page = page};
    memset(page, 0, sizeof(*page));
    page->kind = OPERATION_PAGE_USERSTATS;
    page->data.userlog.user = 7;
    page->data.userlog.seconds = UINT64_C(4294967301);
    expect_frame(result, view, 1,
                 "CONNECTOR VIEW 42 {\"text\":\"\",\"data\":{\"report\":{"
                 "\"kind\":\"table\",\"title\":\"USERSTATS\",\"columns\":["
                 "\"user\",\"logins\",\"seconds\",\"timestamp\"],"
                 "\"rows\":[[\"7\",\"0\",\"4294967301\",\"0\"]],\"next\":0},"
                 "\"check\":{\"active\":true,\"finished\":false}}}\r\n");
    memset(page, 0, sizeof(*page));
    page->kind = OPERATION_PAGE_CONNECTIONS;
    expect_frame(result, view, 0,
                 "CONNECTOR VIEW 42 {\"text\":\"\",\"data\":{\"report\":{"
                 "\"kind\":\"table\",\"title\":\"CONNECTIONS\",\"columns\":["
                 "\"connection\",\"login\",\"state\",\"transport\",\"peer\",\"seconds\",\"idle\","
                 "\"received\",\"sent\",\"queued\",\"columns\",\"rows\"],"
                 "\"rows\":[],\"next\":0}}}\r\n");
    /* Unlike RAW, Web can show a row whose mode is unknown. */
    page->data.connections.count = 2;
    page->data.connections.rows[0] =
        (ConnectionSummary){.id = 4, .mode = CONNECTION_DOOR, .telnet = 2, .login = "user"};
    page->data.connections.rows[1] =
        (ConnectionSummary){.id = 7, .mode = (ConnectionMode)-1, .telnet = 1, .peer = "local"};
    expect_frame(
        result, view, 0,
        "CONNECTOR VIEW 42 {\"text\":\"\",\"data\":{\"report\":{"
        "\"kind\":\"table\",\"title\":\"CONNECTIONS\",\"columns\":["
        "\"connection\",\"login\",\"state\",\"transport\",\"peer\",\"seconds\",\"idle\","
        "\"received\",\"sent\",\"queued\",\"columns\",\"rows\"],\"rows\":["
        "[\"4\",\"user\",\"DOOR\",\"SSH\",\"unknown\",\"0\",\"0\",\"0\",\"0\",\"0\",\"0\",\"0\"],"
        "[\"7\",\"\",\"?\",\"TELNET\",\"local\",\"0\",\"0\",\"0\",\"0\",\"0\",\"0\",\"0\"]],"
        "\"next\":0}}}\r\n");
    /* No fields from unsupported pages, even with a traversal in progress. */
    page->kind = OPERATION_PAGE_BOARD_SETTINGS;
    expect_frame(result, view, 0, "CONNECTOR VIEW 42 {\"text\":\"\",\"data\":{}}\r\n");
    expect_frame(result, view, 1,
                 "CONNECTOR VIEW 42 {\"text\":\"\",\"data\":{"
                 "\"check\":{\"active\":true,\"finished\":false}}}\r\n");
}

static void content_frames(OperationResult *result) {
    OperationContent *content = &result->content;
    SessionResultView view = {
        .status = SESSION_RESULT_OK, .content = content, .body = "a\tb", .sequence_next = 9};
    content->id = 4;
    content->kind = 1;
    content->size = 3;
    content->state = ARTICLE_VISIBLE;
    expect_frame(result, view, 0,
                 "CONNECTOR VIEW 42 {\"text\":\"\",\"data\":{\"article\":{\"id\":4,\"parent\":0,"
                 "\"meta\":\"AUTHOR guest\",\"author\":\"guest\",\"title\":\"\","
                 "\"body\":\"a\\u0009b\"},\"next\":9}}\r\n");
    content->state = ARTICLE_CONCEALED;
    strcpy(result->text, "unavailable\r\n");
    expect_frame(result, view, 0,
                 "CONNECTOR VIEW 42 {\"text\":\"unavailable\\u000d\\u000a\",\"data\":{}}\r\n");
    content->kind = 2;
    content->state = 1;
    content->file_count = 1;
    content->files[0].id = 3;
    strcpy(content->files[0].name, "x.txt");
    view.sequence_next = 0;
    expect_frame(result, view, 0,
                 "CONNECTOR VIEW 42 {\"text\":\"\",\"data\":{\"message\":{\"id\":4,\"parent\":0,"
                 "\"read\":1,\"sender\":\"\",\"recipient\":\"\",\"attachments\":["
                 "{\"id\":3,\"size\":0,\"name\":\"x.txt\"}],\"title\":\"\","
                 "\"body\":\"a\\u0009b\"}}}\r\n");
    content->size = CONTENT_BODY + 1;
    expect_frame(result, view, 0, NULL);
}

static void snapshot_frames(OperationResult *result) {
    Session *session = calloc(1, sizeof(*session));
    SessionRtbbsState *state = calloc(1, sizeof(*state));
    if (!session || !state) {
        abort();
    }
    session->ui_binding.state = state;
    session->core.active = 1;
    Frame frame = {.expected =
                       "CONNECTOR VIEW 42 {\"text\":\"\",\"data\":{\"draft\":{\"title\":\"new\","
                       "\"body\":\"line\\u000a\",\"attachments\":[{\"id\":3,\"size\":0,"
                       "\"name\":\"x.txt\"}]}}}\r\n"};
    session->connection.io = (SessionIO){.write = check_frame, .context = &frame};
    strcpy(result->draft_title, "new");
    strcpy(result->draft_body, "line\n");
    result->content.file_count = 1;
    result->content.files[0].id = 3;
    strcpy(result->content.files[0].name, "x.txt");
    session_web_draft_report(session, "42", result);
    assert(frame.writes == 1 && session->core.active);

    frame = (Frame){.expected =
                        "CONNECTOR VIEW 42 {\"text\":\"\",\"data\":{\"report\":{\"kind\":\"table\","
                        "\"title\":\"BATCH\",\"columns\":[\"file\",\"status\",\"copied\"],"
                        "\"rows\":[[\"5\",\"DONE\",\"PENDING\"]],\"next\":0}}}\r\n"};
    state->files.batch.count = 1;
    state->files.batch.ids[0] = 5;
    state->files.batch.done[0] = 1;
    session_web_batch_report(session, "42");
    assert(frame.writes == 1 && session->core.active);

    frame = (Frame){.expected =
                        "CONNECTOR VIEW 42 {\"text\":\"\",\"data\":{\"report\":{\"kind\":\"table\","
                        "\"title\":\"TALK\",\"columns\":[\"setting\",\"value\"],"
                        "\"rows\":[[\"receive\",\"OFF\"],[\"muted\",\"case\"]],\"next\":0}}}\r\n"};
    result->chat_preferences.deny = 1;
    strcpy(result->chat_preferences.muted[1], "case");
    session_web_chat_report(session, "42", result, 1);
    assert(frame.writes == 1 && session->core.active);
    free(state);
    free(session);
}

void web_view_test(void) {
    OperationResult *result = calloc(1, sizeof(*result));
    if (!result) {
        abort();
    }
    view_requests();
    check_pages(result);
    board_pages(result);
    file_board_frames(result);
    file_pages(result);
    upload_frames(result);
    field_frames(result);
    report_frames(result);
    memset(result, 0, sizeof(*result));
    content_frames(result);
    memset(result, 0, sizeof(*result));
    snapshot_frames(result);
    /* Escaped error text exceeds the frame even though its input fits. */
    memset(result->text, 1, 6000);
    expect_frame(result, (SessionResultView){.status = SESSION_RESULT_FAILED}, 0, NULL);
    free(result);
}
