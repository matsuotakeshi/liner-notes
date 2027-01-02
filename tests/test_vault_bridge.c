/* Exercise the worker adapter independently of the real storage and transport. */
#include "vault_bridge.h"
#include "reply_text.h"
#include "vault_management_core.h"
#include "vault_query_core.h"
#include "download.h"
#include "transfer_line.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

struct Vault {
    int unused;
};
static Vault vault;
static BoardResult reply;
static BoardRequest request = {.user = 11, .user_epoch = 8, .number = 7, .cursor = 258};
static int available = 1;
static unsigned resolutions;
static unsigned operations;
static size_t binary_read_size = SIZE_MAX;
static unsigned logged;
static unsigned closed;
static unsigned download_closed;
static unsigned receipt_opens;
static int fail_store;
static int *guard_context;

static int job_live(void *context) {
    return *(int *)context;
}
static int retention_failed;
static VaultResult outcome;
static VaultResult log_result;
static char events[16];
static const unsigned char sample[] = {'a',  0xe3, 0x81, 0x82, 0x1b, 0xc0, 0x80, '\n', 0xe0, 0x80,
                                       0x89, 0xf0, 0x80, 0x80, 0x8d, 0xed, 0xa0, 0x80, 0xf4, 0x90,
                                       0x80, 0x80, '\t', '\r', 0xf0, 0x9f, 0x98, 0x80, 0xe3, 0x81};
static unsigned reads;
static size_t first_read = 3;

static void event(char c) {
    size_t i = strlen(events);
    assert(i + 1 < sizeof(events));
    events[i] = c;
    events[i + 1] = 0;
}
static int resolve(void *ctx, uint32_t user, uint32_t epoch, Principal *p) {
    assert(ctx == &vault && user == 11 && epoch == 8);
    resolutions++;
    strcpy(p->subject, "member:11");
    p->vault_grants[2] = 33;
    return available;
}
static IdentityProvider identity = {&vault, resolve};
static void check(Vault *v, const Principal *p) {
    assert(v == &vault && !strcmp(p->subject, "member:11") && p->vault_grants[2] == 33);
    operations++;
}

VaultResult vault_open(const char *dir, Vault **out) {
    assert(!strcmp(dir, "test"));
    if (fail_store) {
        *out = NULL;
        return VAULT_STORAGE;
    }
    *out = &vault;
    return VAULT_OK;
}
void vault_close(Vault *v) {
    assert(v == &vault);
    closed++;
}
int downloads_open(const char *dir) {
    receipt_opens++;
    assert(!strcmp(dir, "test"));
    return available;
}
void downloads_close(void) {
    download_closed++;
}
void vault_set_guard(Vault *v, int (*guard)(void *), void *ctx) {
    assert(v == &vault && ctx == guard_context);
    assert(guard_context ? guard == job_live : guard == NULL);
    event('V');
}
void downloads_guard(int (*guard)(void *), void *ctx) {
    assert(ctx == guard_context);
    assert(guard_context ? guard == job_live : guard == NULL);
    event('G');
}

static VaultFileChangeKind changed;
static int ascii_value;
static char change_text[80];
static VaultBoardField updated;
VaultResult vault_manage_file(Vault *v, const Principal *p, uint32_t id,
                              const VaultFileChange *change) {
    check(v, p);
    assert(id == 7);
    changed = change->kind;
    ascii_value = change->ascii;
    snprintf(change_text, sizeof(change_text), "%s", change->text);
    return outcome;
}
VaultResult vault_manage_copy(Vault *v, const Principal *p, uint32_t id, const char *path,
                              VaultEntry *out) {
    check(v, p);
    assert(id == 7 && !*path);
    out->id = 18;
    return outcome;
}
VaultResult vault_manage_policy(Vault *v, const Principal *p, const char *path, const char *read,
                                const char *write) {
    check(v, p);
    assert(!*path && !strcmp(read, "R") && !strcmp(write, "W"));
    return outcome;
}
VaultBoardUpdate vault_manage_board(Vault *v, const Principal *p, const char *path,
                                    VaultBoardField field, const char *value) {
    check(v, p);
    assert(!*path && !strcmp(value, "x|y"));
    updated = field;
    return (VaultBoardUpdate){outcome, retention_failed};
}
VaultResult vault_manage_inspect(Vault *v, const Principal *p, const char *path, int edit,
                                 VaultBoard *out) {
    check(v, p);
    assert(!*path);
    *out = (VaultBoard){.menu = 1, .locked = 1, .info = "guide\r\n", .read = "R", .upload = "W"};
    assert(edit == 0 || edit == 1);
    return outcome;
}
VaultResult vault_manage_password(Vault *v, const Principal *p, const char *path,
                                  const char *value) {
    check(v, p);
    assert(!*path && !strcmp(value, "sample"));
    return outcome;
}
VaultResult vault_manage_unlock(Vault *v, const Principal *p, const char *path, const char *value,
                                VaultBoardGrant *out) {
    check(v, p);
    assert(!*path && !strcmp(value, "sample"));
    *out = (VaultBoardGrant){2, 42};
    return outcome;
}

static const char *expected_scope;
static const char *expected_pattern;
static VaultSearchField expected_field;
static int expect_news;
static int calendar_news;
static unsigned counter_reads;
static int full_page;
VaultResult vault_query_files(Vault *v, const Principal *p, const VaultQuery *q,
                              VaultQueryFiles *out) {
    check(v, p);
    assert(q->cursor == 7 && q->news == expect_news && q->field == expected_field);
    assert(!strcmp(q->pattern, expected_pattern));
    assert(expected_scope ? q->scope && !strcmp(q->scope, expected_scope) : !q->scope);
    assert(q->check_scope == (expected_scope && (q->news || *q->pattern)));
    if (calendar_news) {
        assert(q->news && q->date_valid && !q->has_until && q->since > 0);
        *out = (VaultQueryFiles){.next = 14};
        return outcome;
    }
    if (q->news) {
        assert(q->date_valid && q->since == 3 && q->has_until && q->until == 20);
    }
    *out = (VaultQueryFiles){.count = 1,
                             .next = 9,
                             .rows = {{.id = 5, .name = "a.zip", .size = 42, .description = "A"}}};
    if (full_page) {
        out->count = 8;
        out->next = UINT32_MAX;
        for (size_t i = 0; i < out->count; i++) {
            VaultEntry *row = &out->rows[i];
            row->id = 15 + (uint32_t)i;
            row->size = 200 + (uint32_t)i;
            row->ascii = i % 2;
            snprintf(row->name, sizeof(row->name), "file%u", row->id);
            snprintf(row->description, sizeof(row->description), "item%u", row->id);
        }
    }
    return outcome;
}
uint64_t downloads_count(uint32_t id) {
    assert(outcome == VAULT_OK && operations == 1);
    counter_reads++;
    if (full_page) {
        assert(id >= 15 && id <= 22 && id == 14 + counter_reads);
        return UINT64_MAX - id;
    }
    assert(id == 5);
    return UINT64_C(4294967297);
}
VaultResult vault_query_match(Vault *v, const Principal *p, const char *pattern, const char *scope,
                              VaultQueryMatch *out) {
    check(v, p);
    assert(!strcmp(pattern, "*.zip") && scope && !*scope);
    *out = (VaultQueryMatch){.count = 2, .ids = {5, 8}};
    return outcome;
}
VaultResult vault_query_children(Vault *v, const Principal *p, const char *path, uint32_t id,
                                 VaultQueryChildren *out) {
    check(v, p);
    assert(!*path && id == 7);
    *out = (VaultQueryChildren){.count = 1, .next = 12, .rows = {{"games", "Games"}}};
    if (full_page) {
        out->count = 15;
        for (unsigned i = 0; i < out->count; i++) {
            snprintf(out->rows[i].name, sizeof(out->rows[i].name), "path%u", i);
            snprintf(out->rows[i].display, sizeof(out->rows[i].display), "Board%u", i);
        }
    }
    return outcome;
}
VaultResult vault_query_detail(Vault *v, const Principal *p, uint32_t id, VaultQueryDetail *out) {
    check(v, p);
    assert(id == 7);
    *out =
        (VaultQueryDetail){.entry = {.id = 7, .name = "a", .publisher = "p"}, .protocol = "LINE"};
    return outcome;
}
void vault_hex(const unsigned char hash[32], char text[65]) {
    assert(!hash[0]);
    strcpy(text, "digest");
}
VaultResult vault_query_boards(Vault *v, const Principal *p, uint32_t id, VaultQueryBoards *out) {
    check(v, p);
    assert(id == 7);
    *out = (VaultQueryBoards){.count = 1, .rows = {{.display = "Root"}}};
    return outcome;
}
VaultResult vault_query_categories(Vault *v, const Principal *p, uint32_t id,
                                   VaultQueryCategories *out) {
    check(v, p);
    assert(id == 7);
    *out = (VaultQueryCategories){.count = 1, .rows = {{.count = 3}}};
    return outcome;
}
VaultResult vault_query_audit(Vault *v, const Principal *p, uint32_t id, VaultQueryAudit *out) {
    check(v, p);
    assert(id == 7);
    *out = (VaultQueryAudit){
        .count = 1, .rows = {{.action = 'E', .actor = "p", .before = "old", .after = "new"}}};
    return outcome;
}

static uint32_t text_size = sizeof(sample);
static unsigned read_error;
static int replace_pairs;
VaultResult vault_info(Vault *v, const Principal *p, uint32_t id, VaultEntry *out) {
    check(v, p);
    assert(id == 7);
    *out = (VaultEntry){.ascii = 1, .size = text_size};
    return outcome;
}
VaultResult vault_read(Vault *v, const Principal *p, uint32_t id, uint32_t offset,
                       unsigned char out[VAULT_CHUNK], size_t *count) {
    check(v, p);
    assert(id == 7 && offset < text_size);
    reads++;
    if (read_error == reads) {
        return VAULT_BUSY;
    }
    if (text_size == sizeof(sample)) {
        *count = reads == 1 ? first_read : text_size - offset;
        memcpy(out, sample + offset, *count);
    } else {
        *count = VAULT_CHUNK;
        memset(out, 'A', *count);
        if (replace_pairs) {
            /* A C1 control consumes two bytes but renders as one. */
            out[0] = 0xc2;
            out[1] = 0x80;
        }
    }
    return VAULT_OK;
}

DownloadOutcome download_core_history(const Principal *p, uint32_t file, uint32_t cursor,
                                      DownloadHistory *out) {
    check(&vault, p);
    assert(file == 7 && cursor == 2);
    *out = (DownloadHistory){.next = 99};
    return outcome == VAULT_OK ? DOWNLOAD_OK : DOWNLOAD_DENIED;
}
DownloadOutcome download_core_stats(Vault *v, const Principal *p, uint32_t file, uint32_t cursor,
                                    DownloadStats *out) {
    check(v, p);
    assert(file == 7 && cursor == 2);
    *out = (DownloadStats){.next = 21, .count = 1, .rows = {{7, UINT64_C(4294967298)}}};
    return outcome == VAULT_OK ? DOWNLOAD_OK : DOWNLOAD_STORAGE;
}
int downloads_report_page(Vault *v, const Principal *p, int history, uint32_t file, uint32_t cursor,
                          char *out, size_t size, uint32_t *next) {
    check(v, p);
    assert(file == 7 && cursor == 2 && history);
    snprintf(out, size, "legacy\r\n");
    *next = 11;
    return 1;
}
int downloads_command_result(Vault *v, const Principal *p, const char *line, const char *protocol,
                             char *out, size_t size, int *failed, uint32_t *file) {
    check(v, p);
    event('D');
    if (!strcmp(line, "GET")) {
        assert(!strcmp(protocol, "LINE") && !*failed);
        *file = 7;
        snprintf(out, size, "done");
        return 1;
    }
    assert(!strcmp(protocol, "ZMODEM"));
    return 0;
}
const char *vault_result_name(VaultResult result) {
    assert(result == VAULT_BUSY);
    return "busy";
}
VaultResult vault_upload_protocol(Vault *v, const Principal *p, uint32_t file,
                                  const char *protocol) {
    check(v, p);
    assert(file == 7 && !strcmp(protocol, "ZMODEM"));
    logged++;
    event('L');
    return log_result;
}
VaultResult transfer_line_result(TransferBackend backend, const Principal *p, const char *line,
                                 char *out, size_t size, uint32_t *started) {
    check(backend.context, p);
    event('T');
    *started = !strcmp(line, "start") ? 7 : 0;
    snprintf(out, size, "line");
    return outcome;
}
static TransferOperation transfer_op;
static int check_wide_read;
static VaultResult execute(void *ctx, const Principal *p, const TransferRequest *q,
                           TransferReply *r) {
    check(ctx, p);
    if (check_wide_read) {
        assert(q->operation == TRANSFER_READ && q->id == 0x12345678 && q->offset == 0x9abcdef0);
    } else {
        assert(q->id == 7 && q->offset == 258);
    }
    assert(q->count == (size_t)request.scope);
    assert(!memcmp(q->bytes, request.body, q->count));
    assert(!q->bytes[q->count]);
    transfer_op = q->operation;
    if (q->operation == TRANSFER_READ && binary_read_size != SIZE_MAX) {
        assert(!q->count);
        r->count = binary_read_size;
        for (size_t i = 0; i < r->count; i++) {
            r->bytes[i] = (unsigned char)i;
        }
        return outcome;
    }
    if (q->operation == TRANSFER_WRITE && request.scope == 768) {
        assert(q->count == 768 && !memcmp(q->bytes, request.body, 768));
    } else if (q->operation == TRANSFER_WRITE) {
        assert(q->count == 3 && !memcmp(q->bytes, "a\0b", 3));
    }
    r->received = 9;
    r->count = 3;
    r->upload.id = 7;
    memcpy(r->bytes, "a\0b", 3);
    return outcome;
}
TransferBackend vault_transfer_backend(Vault *v) {
    return (TransferBackend){v, execute};
}

static void reset(int structured) {
    memset(&reply, 0, sizeof(reply));
    reply.structured = structured;
    resolutions = 0;
    operations = 0;
    counter_reads = 0;
    reads = 0;
    logged = 0;
    events[0] = 0;
}
static void command(int op, const char *arg, int structured) {
    reset(structured);
    vault_bridge_execute(identity, 11, 8, op, 7, arg, &reply);
    assert(resolutions == 1);
}
static void failed(const char *text) {
    assert(reply.feedback.failed && !strcmp(reply.text, text));
    assert(!reply.feedback.page_found && reply.page.kind == OPERATION_PAGE_NONE);
    assert(!reply.feedback.changed_file_id && !reply.feedback.file_updated);
    assert(!reply.feedback.file_unlocked && !reply.binary_size);
}
static void lifecycle(void) {
    fail_store = 1;
    assert(!vault_bridge_open("test") && !receipt_opens && !closed && !download_closed);
    fail_store = 0;
    available = 0;
    assert(!vault_bridge_open("test") && closed == 1 && download_closed == 1);
    vault_bridge_execute(identity, 11, 8, VAULT_CMD_LIST, 7, "", &reply);
    failed("ERR vault disabled\r\n");
    assert(!resolutions && !operations);
    available = 1;
    assert(vault_bridge_open("test"));
    int live = 1;
    guard_context = &live;
    vault_bridge_guard(job_live, guard_context);
    assert(!strcmp(events, "VG"));
    guard_context = NULL;
    vault_bridge_guard(NULL, NULL);
    assert(!strcmp(events, "VGVG") && receipt_opens == 2);
    available = 0;
    command(VAULT_CMD_DELETE, "", 1);
    failed("ERR login required\r\n");
    assert(!operations);
    reset(1);
    vault_bridge_transfer(identity, 11, 8, "GET", 0, &reply);
    failed("ERR login required\r\n");
    assert(resolutions == 1 && !operations);
    reset(1);
    vault_bridge_binary(identity, &request, &reply);
    failed("ERR login required\r\n");
    assert(resolutions == 1 && !operations);
    available = 1;
    puts("PASS: rollback on open failure, guard order and revalidation for all three entry points");
}
static void changes(void) {
    static const struct {
        int op;
        VaultFileChangeKind kind;
        const char *label;
    } cases[] = {{VAULT_CMD_DESCRIPTION, VAULT_FILE_DESCRIPTION, "EDITED"},
                 {VAULT_CMD_RENAME, VAULT_FILE_RENAME, "RENAMED"},
                 {VAULT_CMD_OWNER, VAULT_FILE_OWNER, "OWNER CHANGED"},
                 {VAULT_CMD_ASCII, VAULT_FILE_ASCII, "ATTRIBUTE CHANGED"},
                 {VAULT_CMD_CATEGORY, VAULT_FILE_CATEGORY, "CATEGORY"},
                 {VAULT_CMD_HIDE, VAULT_FILE_HIDE, "HIDDEN"},
                 {VAULT_CMD_RESTORE, VAULT_FILE_RESTORE, "RESTORED"},
                 {VAULT_CMD_DELETE, VAULT_FILE_DELETE, "DELETED"}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        int op = cases[i].op;
        command(op, "-", 1);
        char expected[80];
        snprintf(expected, sizeof(expected), "FILE %s 7\r\n", cases[i].label);
        assert(!strcmp(reply.text, expected) && operations == 1 && changed == cases[i].kind);
        assert(reply.feedback.changed_file_action == op && reply.feedback.changed_file_id == 7);
        assert(!strcmp(change_text, op == VAULT_CMD_CATEGORY ? "" : "-"));
        assert(ascii_value == (op == VAULT_CMD_ASCII ? -1 : 0));
    }
    command(VAULT_CMD_ASCII, "ON", 1);
    assert(ascii_value == 1);
    command(VAULT_CMD_ASCII, "OFF", 1);
    assert(ascii_value == 0);
    command(VAULT_CMD_COPY, "-", 1);
    assert(reply.feedback.file_copied && reply.feedback.copied_source == 7 &&
           reply.feedback.copied_destination == 18);
    static const char *const errors[] = {"",
                                         "ERR vault denied\r\n",
                                         "ERR no file\r\n",
                                         "ERR vault syntax\r\n",
                                         "ERR vault busy\r\n",
                                         "ERR vault storage\r\n",
                                         "ERR vault limit\r\n"};
    for (int code = VAULT_DENIED; code <= VAULT_LIMIT; code++) {
        outcome = (VaultResult)code;
        command(VAULT_CMD_HIDE, "", 1);
        failed(errors[code]);
        assert(operations == 1);
    }
    outcome = (VaultResult)99;
    command(VAULT_CMD_HIDE, "", 1);
    failed("ERR vault storage\r\n");
    assert(operations == 1);
    outcome = VAULT_OK;
    command(-1, "", 0);
    failed("ERR vault syntax\r\n");
    assert(!operations);
    puts("PASS: file actions, typed changes, copy IDs and legacy error mapping");
}
static void board_changes(void) {
    static const struct {
        int op;
        VaultBoardField field;
    } cases[] = {{VAULT_CMD_BOARDNAME, VAULT_BOARD_NAME},
                 {VAULT_CMD_BOARDGUIDE, VAULT_BOARD_GUIDE},
                 {VAULT_CMD_BOARDSIGOP, VAULT_BOARD_SIGOP},
                 {VAULT_CMD_OPTIONS, VAULT_BOARD_OPTIONS}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        command(cases[i].op, "-|x|y", 1);
        assert(updated == cases[i].field && operations == 1 && !reply.feedback.failed);
        assert(reply.feedback.file_board_updated && reply.feedback.file_updated);
        assert(!strcmp(reply.text, "FILEBOARD UPDATED\r\n"));
    }
    retention_failed = 1;
    command(VAULT_CMD_OPTIONS, "-|x|y", 1);
    failed("ERR vault log storage\r\n");
    assert(operations == 1);
    retention_failed = 0;
    command(VAULT_CMD_PASSWORD, "-|sample", 1);
    assert(reply.feedback.file_board_updated && !reply.feedback.file_unlocked);
    command(VAULT_CMD_UNLOCK, "-|sample", 1);
    assert(reply.feedback.file_unlocked && !reply.feedback.file_updated);
    assert(reply.feedback.grant_board == 2 && reply.feedback.grant_revision == 42);
    assert(!strcmp(reply.text, "FILEBOARD UNLOCKED 2 42\r\n"));
    command(VAULT_CMD_BOARDSET, "-|R|W", 1);
    assert(reply.feedback.file_board_updated && operations == 1);
    command(VAULT_CMD_BOARDSET, "-|R|W|extra", 1);
    failed("ERR vault syntax\r\n");
    assert(!operations);
    command(VAULT_CMD_BOARDEDIT, "-", 1);
    assert(reply.feedback.file_guide && !strcmp(reply.draft_body, "guide\r\n"));
    command(VAULT_CMD_BOARDINFO, "-", 1);
    assert(reply.page.kind == OPERATION_PAGE_FILE_BOARD_INFO && reply.feedback.file_menu);
    assert(!strcmp(reply.text, "FILEBOARDSETTING -|R|W\r\nDISPLAY \r\nSIGOP -\r\nguide\r\n"
                               "OPTIONS MENU 0 0 PASSWORD ON\r\nEND FILEBOARD\r\n"));
    puts(
        "PASS: board metadata, grants, policy grammar and post-save retention failure without retry");
}
static void queries(void) {
    static const struct {
        int op;
        const char *arg;
        const char *scope;
        VaultSearchField field;
        const char *pattern;
        const char *header;
        VaultListingKind kind;
    } cases[] = {
        {VAULT_CMD_LIST, "", NULL, VAULT_SEARCH_ALL, "", "FILES", VAULT_LIST_ALL},
        {VAULT_CMD_IN, "-", "", VAULT_SEARCH_ALL, "", "FILESIN -", VAULT_LIST_SCOPE},
        {VAULT_CMD_IN, "dir", "dir", VAULT_SEARCH_ALL, "", "FILESIN dir", VAULT_LIST_SCOPE},
        {VAULT_CMD_NEWS, "@3:20", NULL, VAULT_SEARCH_ALL, "", "FILENEWS CHECK", VAULT_LIST_NEWS},
        {VAULT_CMD_NEWS, "dir|@3:20", "dir", VAULT_SEARCH_ALL, "", "FILENEWS CHECK",
         VAULT_LIST_NEWS},
        {VAULT_CMD_SEARCH, "dir|@3:20", "dir", VAULT_SEARCH_ALL, "@3:20", "FILESEARCH dir|@3:20",
         VAULT_LIST_SEARCH},
        {VAULT_CMD_NEWS, "-|@3:20", "", VAULT_SEARCH_ALL, "", "FILENEWS CHECK", VAULT_LIST_NEWS},
        {VAULT_CMD_SEARCH, "abc", NULL, VAULT_SEARCH_ALL, "abc", "FILESEARCH abc",
         VAULT_LIST_SEARCH},
        {VAULT_CMD_SEARCH_NAME, "dir|n", "dir", VAULT_SEARCH_NAME, "n", "FILESEARCH dir|n",
         VAULT_LIST_SEARCH},
        {VAULT_CMD_SEARCH_DESCRIPTION, "-|d|e", "", VAULT_SEARCH_DESCRIPTION, "d|e",
         "FILESEARCH -|d|e", VAULT_LIST_SEARCH}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        expected_scope = cases[i].scope;
        expected_field = cases[i].field;
        expected_pattern = cases[i].pattern;
        expect_news = cases[i].op == VAULT_CMD_NEWS;
        char text[200];
        snprintf(text, sizeof(text),
                 "%s\r\nFILEITEM 5 42 a.zip\r\nFILEDETAIL 5 BINARY 4294967297 A\r\nEND NEXT 9\r\n",
                 cases[i].header);
        for (int structured = 0; structured <= 1; structured++) {
            command(cases[i].op, cases[i].arg, structured);
            assert(operations == 1 && counter_reads == 1);
            assert(!strcmp(reply.text, text) && reply.feedback.page_found &&
                   reply.feedback.page_next == 9);
            if (structured) {
                assert(reply.page.kind == OPERATION_PAGE_FILES &&
                       reply.page.vault.kind == cases[i].kind);
                assert(reply.page.data.files.downloads[0] == UINT64_C(4294967297));
                assert(!strcmp(reply.page.vault.argument, expect_news ? "CHECK" : cases[i].arg));
            } else {
                assert(reply.page.kind == OPERATION_PAGE_NONE);
            }
        }
    }
    command(VAULT_CMD_NEWS, "|@3:20", 1);
    failed("ERR vault syntax\r\n");
    assert(!operations && !counter_reads);
    command(VAULT_CMD_SEARCH, "|abc", 1);
    failed("ERR vault syntax\r\n");
    assert(!operations);
    command(VAULT_CMD_MATCH, "-|*.zip", 1);
    assert(reply.feedback.batch_match && reply.feedback.count == 2 && reply.feedback.ids[1] == 8);
    command(VAULT_CMD_CHILDREN, "-", 1);
    assert(reply.feedback.child_next == 12 && !strcmp(reply.feedback.children[0], "games"));
    assert(
        !strcmp(reply.text, "FILECHILDREN -\r\nCHILD 1 games|Games\r\nEND CHILDREN NEXT 12\r\n"));
    command(VAULT_CMD_INFO, "", 1);
    assert(reply.page.kind == OPERATION_PAGE_FILE_DETAIL && reply.feedback.file_detail);
    command(VAULT_CMD_BOARDS, "", 1);
    assert(!strcmp(reply.text, "FILEBOARDS\r\nVBOARD 0 - | Root\r\nEND NEXT 0\r\n"));
    command(VAULT_CMD_CATEGORIES, "", 1);
    assert(!strcmp(reply.text, "FILECATEGORIES\r\nVCATEGORY 3 -\r\nEND NEXT 0\r\n"));
    command(VAULT_CMD_AUDIT, "", 1);
    assert(!strcmp(reply.text, "FILEAUDIT\r\nVEVENT 0 0 unknown E\tp\t-\t-\r\nEND NEXT 0\r\n"));
    puts("PASS: listing scopes, fields, date windows, counts, batch, child paths and audit output");
}
static void reply_capacity(void) {
    char bytes[9] = {0};
    bytes[8] = '!';
    ReplyText out = {.text = bytes, .capacity = 8};
    reply_append(&out, "%s", "NEXT ");
    reply_append(&out, "%u", 12u);
    assert(!out.failed && out.used == 7 && !strcmp(bytes, "NEXT 12"));
    reply_append(&out, "\r\n");
    assert(out.failed && out.used == 7 && bytes[8] == '!');

    out = (ReplyText){.text = bytes, .capacity = 8};
    reply_append(&out, "END ");
    reply_append(&out, "%u", 1234u);
    assert(out.failed && out.used == 4 && bytes[8] == '!');
    char snapshot[sizeof(bytes)];
    memcpy(snapshot, bytes, sizeof(bytes));
    reply_append(&out, "x");
    assert(out.failed && out.used == 4 && !memcmp(bytes, snapshot, sizeof(bytes)));

    out = (ReplyText){0};
    reply_append(&out, "x");
    assert(out.failed && !out.used);
}

static void listing_inputs(void) {
    expected_field = VAULT_SEARCH_ALL;
    expected_scope = "apps";
    expected_pattern = "";
    expect_news = 1;
    calendar_news = 1;
    for (int structured = 0; structured <= 1; structured++) {
        command(VAULT_CMD_NEWS, "apps|2026-12-01", structured);
        assert(operations == 1 && !counter_reads && reply.feedback.page_found);
        assert(!strcmp(reply.text, "FILENEWS apps|2026-12-01\r\nEND NEXT 14\r\n"));
        assert(reply.feedback.page_next == 14);
        if (structured) {
            assert(reply.page.kind == OPERATION_PAGE_FILES && !reply.page.data.files.count);
            assert(reply.page.data.files.next == 14 && reply.page.vault.kind == VAULT_LIST_NEWS);
            assert(!strcmp(reply.page.vault.argument, "apps|2026-12-01"));
        } else {
            assert(reply.page.kind == OPERATION_PAGE_NONE);
        }
        outcome = VAULT_DENIED;
        command(VAULT_CMD_NEWS, "apps|2026-12-01", structured);
        failed("ERR vault denied\r\n");
        assert(operations == 1 && !counter_reads && !reply.feedback.page_next);
        outcome = VAULT_OK;
    }
    calendar_news = 0;
    expect_news = 0;

    char path[VAULT_CATEGORY_BYTES + 1];
    memset(path, 'a', sizeof(path) - 1);
    path[VAULT_CATEGORY_BYTES] = '\0';
    char argument[VAULT_CATEGORY_BYTES + 8];
    snprintf(argument, sizeof(argument), "%s|n|m", path);
    expected_pattern = "n|m";
    expected_scope = path;
    expected_field = VAULT_SEARCH_NAME;
    command(VAULT_CMD_SEARCH_NAME, argument, 1);
    assert(operations == 1 && counter_reads == 1 && reply.feedback.page_found);
    assert(!strcmp(reply.page.vault.argument, argument));
    snprintf(argument, sizeof(argument), "%sx|n|m", path);
    command(VAULT_CMD_SEARCH_NAME, argument, 1);
    failed("ERR vault syntax\r\n");
    assert(!operations && !counter_reads);
    expected_scope = NULL;
    puts("PASS: empty calendar page, denied listing, exact scope limit and counter ownership");
}

static void listing_boundaries(void) {
    expected_scope = NULL;
    expected_pattern = "";
    expected_field = VAULT_SEARCH_ALL;
    expect_news = 0;
    full_page = 1;
    for (int structured = 0; structured <= 1; structured++) {
        command(VAULT_CMD_LIST, "", structured);
        assert(!reply.feedback.failed && reply.feedback.page_found);
        assert(reply.feedback.page_next == UINT32_MAX && counter_reads == 8);
        assert(reply.page.kind == (structured ? OPERATION_PAGE_FILES : OPERATION_PAGE_NONE));
        const char *line = reply.text;
        assert(!strncmp(line, "FILES\r\n", 7));
        line += 7;
        for (unsigned i = 0; i < 8; i++) {
            char pair[128];
            unsigned id = 15 + i;
            uint64_t downloads = UINT64_MAX - id;
            int n = snprintf(
                pair, sizeof(pair), "FILEITEM %u %u file%u\r\nFILEDETAIL %u %s %llu item%u\r\n", id,
                200 + i, id, id, i % 2 ? "ASCII" : "BINARY", (unsigned long long)downloads, id);
            assert(n > 0 && (size_t)n < sizeof(pair) && !strncmp(line, pair, (size_t)n));
            line += n;
            if (structured) {
                assert(reply.page.data.files.downloads[i] == downloads);
            }
        }
        assert(!strcmp(line, "END NEXT 4294967295\r\n"));

        command(VAULT_CMD_CHILDREN, "-", structured);
        assert(reply.feedback.file_children && !reply.feedback.page_found);
        assert(reply.feedback.child_count == 15 && reply.feedback.child_next == 12);
        assert(!strcmp(reply.feedback.children[14], "path14"));
        assert(strstr(reply.text, "CHILD 15 path14|Board14\r\nEND CHILDREN NEXT 12\r\n"));
        assert(reply.page.kind ==
               (structured ? OPERATION_PAGE_FILE_CHILDREN : OPERATION_PAGE_NONE));
        if (structured) {
            assert(!strcmp(reply.page.vault.argument, "-"));
            assert(reply.page.data.file_children.count == 15);
        }

        command(VAULT_CMD_MATCH, "-|*.zip", structured);
        assert(!strcmp(reply.text, "BATCHMATCH 5 8\r\n"));
        assert(reply.feedback.batch_match && !reply.feedback.page_found);
    }
    full_page = 0;
    outcome = VAULT_DENIED;
    const int commands[] = {VAULT_CMD_LIST,  VAULT_CMD_BOARDS,   VAULT_CMD_CATEGORIES,
                            VAULT_CMD_AUDIT, VAULT_CMD_CHILDREN, VAULT_CMD_MATCH};
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        const char *arg = commands[i] == VAULT_CMD_MATCH ? "-|*.zip" : "-";
        command(commands[i], arg, 1);
        failed("ERR vault denied\r\n");
        assert(!reply.feedback.file_children && !reply.feedback.batch_match);
    }
    outcome = VAULT_OK;
    puts("PASS: complete pages, child cursors, batch framing and denied queries");
}
static void text_pagination(void) {
    text_size = 10 * VAULT_CHUNK;
    replace_pairs = 1;
    for (int structured = 0; structured <= 1; structured++) {
        outcome = VAULT_DENIED;
        command(VAULT_CMD_TEXT, "1x", structured);
        failed("ERR vault denied\r\n");
        outcome = VAULT_OK;
        command(VAULT_CMD_TEXT, "1x", structured);
        failed("ERR vault syntax\r\n");
        assert(!reads);

        read_error = 8;
        command(VAULT_CMD_TEXT, "01", structured);
        failed("ERR vault busy\r\n");
        assert(reads == 8 && !reply.feedback.page_next);
        read_error = 0;
        command(VAULT_CMD_TEXT, "01", structured);
        uint32_t next = 1 + 8 * VAULT_CHUNK;
        assert(reads == 8 && reply.feedback.page_found && reply.feedback.page_next == next);
        const char head[] = "FILETEXT 7 1\r\n";
        char tail[64];
        snprintf(tail, sizeof(tail), "\r\nEND TEXT NEXT %u\r\n", next);
        const char *body = reply.text + sizeof(head) - 1;
        assert(!memcmp(reply.text, head, sizeof(head) - 1));
        for (unsigned i = 0; i < 8; i++) {
            assert(body[i * (VAULT_CHUNK - 1)] == '?');
        }
        size_t size = 8 * (VAULT_CHUNK - 1);
        assert(!strcmp(body + size, tail));
        if (structured) {
            const OperationFileText *page = &reply.page.data.file_text;
            assert(reply.page.kind == OPERATION_PAGE_FILE_TEXT && page->id == 7);
            assert(page->offset == 1 && page->next == next && page->size == size);
            assert(!memcmp(page->text, body, size));
        } else {
            assert(reply.page.kind == OPERATION_PAGE_NONE);
        }
    }
    replace_pairs = 0;
    text_size = sizeof(sample);
}

static void text_and_reports(void) {
    command(VAULT_CMD_TEXT, "0", 1);
    assert(reads == 2 && reply.page.kind == OPERATION_PAGE_FILE_TEXT);
    /* Keep literal whitespace, replace overlong encodings of TAB and CR,
     * a surrogate, out-of-range code point and the two truncated bytes. */
    const char expected[] = "a\xe3\x81\x82???\n????\t\r\xf0\x9f\x98\x80??";
    char line[128];
    snprintf(line, sizeof(line), "FILETEXT 7 0\r\n%s\r\nEND TEXT NEXT 0\r\n", expected);
    assert(!strcmp(reply.text, line));
    assert(reply.page.data.file_text.size == sizeof(expected) - 1);
    assert(!memcmp(reply.page.data.file_text.text, expected, sizeof(expected) - 1));
    /* Splitting anywhere in a valid or rejected sequence must leave the
     * same source cursor and the same replacement bytes on both paths. */
    for (first_read = 1; first_read < sizeof(sample); first_read++) {
        for (int structured = 0; structured <= 1; structured++) {
            command(VAULT_CMD_TEXT, "0", structured);
            assert(reads == 2 && !strcmp(reply.text, line));
            assert(reply.feedback.page_found && !reply.feedback.page_next);
            if (structured) {
                const OperationFileText *page = &reply.page.data.file_text;
                assert(reply.page.kind == OPERATION_PAGE_FILE_TEXT);
                assert(!page->next && !page->offset && page->size == sizeof(expected) - 1);
                assert(!memcmp(page->text, expected, page->size));
            } else {
                assert(reply.page.kind == OPERATION_PAGE_NONE);
            }
        }
    }
    first_read = 3;
    read_error = 2;
    command(VAULT_CMD_TEXT, "0", 1);
    failed("ERR vault busy\r\n");
    read_error = 0;
    text_size = 9 * VAULT_CHUNK;
    command(VAULT_CMD_TEXT, "0", 1);
    assert(reads == 8 && reply.page.data.file_text.size == 8 * VAULT_CHUNK &&
           reply.feedback.page_next == 8 * VAULT_CHUNK);
    text_size = sizeof(sample);
    command(VAULT_CMD_HISTORY, "2", 0);
    assert(!strcmp(reply.text, "legacy\r\n") && reply.feedback.page_next == 11);
    command(VAULT_CMD_HISTORY, "2", 1);
    assert(!*reply.text && reply.page.kind == OPERATION_PAGE_DOWNLOAD_HISTORY &&
           reply.feedback.page_next == 99);
    command(VAULT_CMD_STATS, "2", 1);
    assert(!*reply.text && reply.page.kind == OPERATION_PAGE_DOWNLOAD_STATS &&
           reply.feedback.page_next == 21);
    outcome = VAULT_DENIED;
    command(VAULT_CMD_HISTORY, "2", 1);
    failed("ERR download report unavailable\r\n");
    assert(reply.feedback.download_report_error == DOWNLOAD_DENIED);
    assert(operations == 1 && !reply.feedback.page_next);
    /* Ignore a populated page on error, including its continuation. */
    command(VAULT_CMD_STATS, "2", 1);
    failed("ERR download report unavailable\r\n");
    assert(operations == 1 && !reply.feedback.page_next);
    assert(reply.feedback.download_report_error == DOWNLOAD_STORAGE);
    outcome = VAULT_OK;
    command(VAULT_CMD_STATS, "02", 1);
    assert(operations == 1 && reply.feedback.page_found && reply.feedback.page_next == 21);
    assert(reply.page.kind == OPERATION_PAGE_DOWNLOAD_STATS);
    const DownloadStats *stats = &reply.page.data.download_stats;
    assert(stats->count == 1 && stats->next == 21 && stats->rows[0].file == 7);
    assert(stats->rows[0].count == UINT64_C(4294967298));
    for (int structured = 0; structured <= 1; structured++) {
        command(VAULT_CMD_HISTORY, "2x", structured);
        failed("ERR vault syntax\r\n");
        assert(!operations && !reply.feedback.page_next);
    }
    puts("PASS: split UTF-8, controls, read failure, chunk limit and structured vs legacy history");
}
static void upload_log_order(void) {
    reset(1);
    vault_bridge_transfer(identity, 11, 8, "start", 1, &reply);
    assert(!strcmp(events, "DTL") && logged == 1 && resolutions == 1);
    assert(!reply.feedback.failed && !strcmp(reply.text, "line"));

    /* A failed finish still records the attempt, never a new reservation. */
    outcome = VAULT_LIMIT;
    reset(1);
    vault_bridge_transfer(identity, 11, 8, "FILEFINISH 7", 1, &reply);
    assert(!strcmp(events, "DLT") && logged == 1 && resolutions == 1);
    failed("line");

    /* The entire line must match before logging a finish. */
    reset(0);
    vault_bridge_transfer(identity, 11, 8, "FILEFINISH 7x", 1, &reply);
    assert(!strcmp(events, "DT") && !logged && resolutions == 1);
    failed("line");
    outcome = VAULT_OK;
}

static void binary_read_fields(void) {
    const unsigned char expected[] = {'D',  0x12, 0x34, 0x56, 0x78, 0x9a,
                                      0xbc, 0xde, 0xf0, 'a',  0,    'b'};
    reset(1);
    check_wide_read = 1;
    request.number = 0x12345678;
    request.cursor = 0x9abcdef0;
    vault_bridge_binary(identity, &request, &reply);
    assert(reply.binary_size == sizeof(expected) &&
           !memcmp(reply.text, expected, sizeof(expected)));
    request.number = 7;
    request.cursor = 258;
    check_wide_read = 0;
}

static void binary_chunk_limits(void) {
    static const size_t lengths[] = {0, 1, 767, 768};
    const unsigned char header[] = {'D', 0, 0, 0, 7, 0, 0, 1, 2};
    unsigned char payload[768];
    for (size_t i = 0; i < sizeof(payload); i++) {
        payload[i] = (unsigned char)i;
    }
    request.action = 'R';
    request.scope = 0;
    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); i++) {
        reset(1);
        binary_read_size = lengths[i];
        memset(reply.text, '!', sizeof(reply.text));
        vault_bridge_binary(identity, &request, &reply);
        assert(resolutions == 1 && operations == 1 && !reply.feedback.failed);
        assert(reply.binary_size == sizeof(header) + lengths[i]);
        assert(!memcmp(reply.text, header, sizeof(header)));
        assert(!memcmp(reply.text + sizeof(header), payload, lengths[i]));
        assert(reply.text[reply.binary_size] == '!');
    }
    /* A broken backend cannot publish an oversized binary payload. */
    reset(1);
    binary_read_size = 769;
    vault_bridge_binary(identity, &request, &reply);
    failed("ERR vault storage\r\n");
    assert(resolutions == 1 && operations == 1);
    binary_read_size = SIZE_MAX;
    request.action = 'W';
    request.scope = 768;
    memcpy(request.body, payload, sizeof(payload));
    reset(1);
    vault_bridge_binary(identity, &request, &reply);
    assert(resolutions == 1 && operations == 1 && !reply.feedback.failed);
    assert(!strcmp(reply.text, "RECEIVED 7 9\r\n") && !reply.binary_size);
    request.scope++;
    reset(1);
    vault_bridge_binary(identity, &request, &reply);
    failed("ERR vault syntax\r\n");
    assert(resolutions == 1 && !operations);
}

static void binary_request_limits(void) {
    const char actions[] = {'S', 'C', 'R', 'W'};
    const int invalid[] = {-1, 769};
    for (size_t i = 0; i < sizeof(actions); i++) {
        request.action = actions[i];
        for (size_t j = 0; j < sizeof(invalid) / sizeof(invalid[0]); j++) {
            request.scope = invalid[j];
            for (int authenticated = 0; authenticated <= 1; authenticated++) {
                available = authenticated;
                reset(1);
                vault_bridge_binary(identity, &request, &reply);
                failed(authenticated ? "ERR vault syntax\r\n" : "ERR login required\r\n");
                assert(resolutions == 1 && !operations);
            }
        }
    }
    /* Internal write requests use the explicit length, never strlen. */
    request.action = 'W';
    request.scope = 3;
    memcpy(request.body, "a\0b!", 4);
    reset(1);
    vault_bridge_binary(identity, &request, &reply);
    assert(resolutions == 1 && operations == 1 && transfer_op == TRANSFER_WRITE);
    assert(!reply.feedback.failed && !strcmp(reply.text, "RECEIVED 7 9\r\n"));
}

static void binary_failure_lines(void) {
    static const struct {
        VaultResult result;
        const char *line;
    } cases[] = {
        {VAULT_DENIED, "ERR vault denied\r\n"},     {VAULT_NOT_FOUND, "ERR no file\r\n"},
        {VAULT_INVALID, "ERR vault syntax\r\n"},    {VAULT_BUSY, "ERR vault busy\r\n"},
        {VAULT_STORAGE, "ERR vault storage\r\n"},   {VAULT_LIMIT, "ERR vault storage\r\n"},
        {(VaultResult)99, "ERR vault storage\r\n"},
    };
    const char actions[] = {'S', 'C', 'R', 'W'};
    for (size_t i = 0; i < sizeof(actions); i++) {
        request.action = actions[i];
        request.scope = actions[i] == 'W' ? 3 : 0;
        memcpy(request.body, "a\0b", 3);
        for (size_t j = 0; j < sizeof(cases) / sizeof(cases[0]); j++) {
            outcome = cases[j].result;
            reset(1);
            vault_bridge_binary(identity, &request, &reply);
            failed(cases[j].line);
            assert(resolutions == 1 && operations == 1);
        }
    }
    outcome = VAULT_OK;
}

static void transfer_tests(void) {
    upload_log_order();
    reset(1);
    vault_bridge_transfer(identity, 11, 8, "GET", 99, &reply);
    assert(!strcmp(events, "D") && reply.feedback.downloaded_file == 7);
    reset(1);
    vault_bridge_transfer(identity, 11, 8, "FILEFINISH 7", 1, &reply);
    assert(!strcmp(events, "DLT") && logged == 1);
    log_result = VAULT_BUSY;
    reset(1);
    vault_bridge_transfer(identity, 11, 8, "FILEFINISH 7", 1, &reply);
    failed("ERR vault protocol log busy\r\n");
    assert(!strcmp(events, "DL"));
    reset(1);
    vault_bridge_transfer(identity, 11, 8, "start", 1, &reply);
    failed("ERR vault protocol log busy reservation 7\r\n");
    assert(!strcmp(events, "DTL"));
    log_result = VAULT_OK;
    request.action = 'R';
    request.scope = -1;
    reset(1);
    vault_bridge_binary(identity, &request, &reply);
    failed("ERR vault syntax\r\n");
    assert(!operations);
    request.scope = 0;
    reset(1);
    vault_bridge_binary(identity, &request, &reply);
    const unsigned char wire[] = {'D', 0, 0, 0, 7, 0, 0, 1, 2, 'a', 0, 'b'};
    assert(transfer_op == TRANSFER_READ && reply.binary_size == sizeof(wire));
    assert(!memcmp(reply.text, wire, sizeof(wire)));
    binary_read_fields();
    outcome = VAULT_LIMIT;
    reset(1);
    vault_bridge_binary(identity, &request, &reply);
    failed("ERR vault storage\r\n");
    outcome = VAULT_OK;
    request.action = 'C';
    reset(1);
    vault_bridge_binary(identity, &request, &reply);
    assert(transfer_op == TRANSFER_CANCEL && !strcmp(reply.text, "UPLOAD CANCELLED 7\r\n"));
    request.action = 'S';
    reset(1);
    vault_bridge_binary(identity, &request, &reply);
    assert(transfer_op == TRANSFER_STATUS && reply.page.data.upload.id == 7);
    request.action = 'W';
    request.scope = 3;
    memcpy(request.body, "a\0b", 3);
    reset(1);
    vault_bridge_binary(identity, &request, &reply);
    assert(transfer_op == TRANSFER_WRITE && !strcmp(reply.text, "RECEIVED 7 9\r\n"));
    puts(
        "PASS: transfer log ordering, binary status, frame bytes, cancellation and error compatibility");
}
int main(void) {
    lifecycle();
    changes();
    board_changes();
    queries();
    reply_capacity();
    listing_inputs();
    listing_boundaries();
    text_pagination();
    text_and_reports();
    transfer_tests();
    binary_request_limits();
    binary_failure_lines();
    binary_chunk_limits();
    vault_bridge_close();
    assert(closed == 2 && download_closed == 2);
    return 0;
}
