#define _POSIX_C_SOURCE 200809L
#include "vault_bridge.h"
#include "binary_v1.h"
#include "utf8_plain.h"
#include "vault.h"
#include "vault_query_core.h"
#include "vault_management_core.h"
#include "download.h"
#include "download_report.h"
#include "download_protocol.h"
#include <stdlib.h>
#include "date_display.h"
#include "transfer_line.h"
#include "vault_reply.h"
#include "reply_text.h"
#include <stdio.h>
#include <string.h>

/* The existing vault worker serializes all access to this handle. */
static Vault *store;

int vault_bridge_open(const char *directory) {
    if (vault_open(directory, &store) != VAULT_OK) {
        return 0;
    }
    if (!downloads_open(directory)) {
        vault_close(store);
        store = NULL;
        downloads_close();
        return 0;
    }
    return 1;
}

void vault_bridge_close(void) {
    downloads_close();
    vault_close(store);
    store = NULL;
}

/** Borrowed for a single dispatch. Only resolve_principal can supply the principal. */
typedef struct {
    const Principal *principal;
    int operation;
    uint32_t id;
    const char *argument;
} VaultCommand;

static void fail_line(BoardResult *response, const char *line) {
    response->feedback.failed = 1;
    snprintf(response->text, sizeof(response->text), "%s", line);
}

/** Resolve on each operation, including individual transfer chunks. */
static int resolve_principal(IdentityProvider identity, uint32_t user, uint32_t epoch,
                             Principal *principal, BoardResult *response) {
    if (!store) {
        fail_line(response, "ERR vault disabled\r\n");
        return 0;
    }
    if (!identity.resolve || !identity.resolve(identity.context, user, epoch, principal)) {
        fail_line(response, "ERR login required\r\n");
        return 0;
    }
    return 1;
}

static void vault_error(BoardResult *response, VaultResult result) {
    fail_line(response, vault_error_line(result, VAULT_REPLY_COMMAND));
}

/** Command failures have a different wire contract from binary transfers. */
static int command_ok(BoardResult *response, VaultResult result) {
    if (result != VAULT_OK) {
        vault_error(response, result);
        return 0;
    }
    return 1;
}

static ReplyText command_text(BoardResult *response) {
    return (ReplyText){.text = response->text, .capacity = sizeof(response->text)};
}

/** Do not publish a typed page or a cursor for an incomplete legacy reply. */
static int complete_reply(BoardResult *response, const ReplyText *out) {
    return command_ok(response, out->failed ? VAULT_STORAGE : VAULT_OK);
}

static const char *board_path(const char *name) {
    return !strcmp(name, "-") ? "" : name;
}

/** Split only the first separator. Further bars belong to the value. */
static const char *split_path(const char *argument, char path[VAULT_CATEGORY_BYTES + 1]) {
    const char *bar = strchr(argument, '|');
    if (!bar || bar - argument > VAULT_CATEGORY_BYTES) {
        return NULL;
    }
    size_t length = (size_t)(bar - argument);
    memcpy(path, argument, length);
    path[length] = '\0';
    return bar + 1;
}

static int ascii_option(const char *argument) {
    if (!strcmp(argument, "ON")) {
        return 1;
    }
    return !strcmp(argument, "OFF") ? 0 : -1;
}

/** Decode only the eight supported mutations. NULL means no service call.
 * The label is static and the text is borrowed for the synchronous call. */
static const char *prepare_file_change(const VaultCommand *cmd, VaultFileChange *change) {
    static const struct {
        int op;
        VaultFileChangeKind kind;
        const char *label;
    } file_changes[] = {{VAULT_CMD_DESCRIPTION, VAULT_FILE_DESCRIPTION, "EDITED"},
                        {VAULT_CMD_RENAME, VAULT_FILE_RENAME, "RENAMED"},
                        {VAULT_CMD_OWNER, VAULT_FILE_OWNER, "OWNER CHANGED"},
                        {VAULT_CMD_ASCII, VAULT_FILE_ASCII, "ATTRIBUTE CHANGED"},
                        {VAULT_CMD_CATEGORY, VAULT_FILE_CATEGORY, "CATEGORY"},
                        {VAULT_CMD_HIDE, VAULT_FILE_HIDE, "HIDDEN"},
                        {VAULT_CMD_RESTORE, VAULT_FILE_RESTORE, "RESTORED"},
                        {VAULT_CMD_DELETE, VAULT_FILE_DELETE, "DELETED"}};

    for (size_t i = 0; i < sizeof(file_changes) / sizeof(file_changes[0]); i++) {
        if (cmd->operation != file_changes[i].op) {
            continue;
        }
        *change = (VaultFileChange){.kind = file_changes[i].kind, .text = cmd->argument};
        if (change->kind == VAULT_FILE_CATEGORY) {
            change->text = board_path(cmd->argument);
        } else if (change->kind == VAULT_FILE_ASCII) {
            change->ascii = ascii_option(cmd->argument);
        }
        return file_changes[i].label;
    }
    return NULL;
}

static void change_file(const VaultCommand *cmd, BoardResult *response) {
    VaultFileChange change;
    const char *label = prepare_file_change(cmd, &change);
    if (!label) {
        vault_error(response, VAULT_INVALID);
        return;
    }
    VaultResult result = vault_manage_file(store, cmd->principal, cmd->id, &change);
    if (!command_ok(response, result)) {
        return;
    }
    response->feedback.changed_file_action = cmd->operation;
    response->feedback.changed_file_id = cmd->id;
    snprintf(response->text, sizeof(response->text), "FILE %s %u\r\n", label, cmd->id);
}

static void copy_file(const VaultCommand *cmd, BoardResult *response) {
    VaultEntry copy;
    VaultResult result =
        vault_manage_copy(store, cmd->principal, cmd->id, board_path(cmd->argument), &copy);
    if (!command_ok(response, result)) {
        return;
    }
    response->feedback.file_copied = 1;
    response->feedback.copied_source = cmd->id;
    response->feedback.copied_destination = copy.id;
    snprintf(response->text, sizeof(response->text), "FILE COPIED %u %u\r\n", cmd->id, copy.id);
}

static VaultResult set_policy(const VaultCommand *cmd) {
    char copy[256];
    if (strlen(cmd->argument) >= sizeof(copy)) {
        return VAULT_INVALID;
    }
    strcpy(copy, cmd->argument);
    char *read = strchr(copy, '|');
    char *write = read ? strchr(read + 1, '|') : NULL;
    if (!write || strchr(write + 1, '|')) {
        return VAULT_INVALID;
    }
    *read = '\0';
    *write = '\0';
    return vault_manage_policy(store, cmd->principal, board_path(copy), read + 1, write + 1);
}

static void board_result(BoardResult *response, VaultResult result) {
    if (!command_ok(response, result)) {
        return;
    }
    response->feedback.file_board_updated = 1;
    response->feedback.file_updated = 1;
    snprintf(response->text, sizeof(response->text), "FILEBOARD UPDATED\r\n");
}

static void unlock_board(const Principal *principal, const char *path, const char *value,
                         BoardResult *response) {
    VaultBoardGrant grant;
    VaultResult result = vault_manage_unlock(store, principal, path, value, &grant);
    if (!command_ok(response, result)) {
        return;
    }
    response->feedback.file_unlocked = 1;
    response->feedback.grant_board = grant.board;
    response->feedback.grant_revision = grant.revision;
    snprintf(response->text, sizeof(response->text), "FILEBOARD UNLOCKED %u %u\r\n", grant.board,
             grant.revision);
}

static void change_board(const VaultCommand *cmd, BoardResult *response) {
    char name[VAULT_CATEGORY_BYTES + 1];
    const char *value = split_path(cmd->argument, name);
    if (!value) {
        vault_error(response, VAULT_INVALID);
        return;
    }
    const char *path = board_path(name);
    VaultBoardField field;
    switch (cmd->operation) {
    case VAULT_CMD_UNLOCK:
        unlock_board(cmd->principal, path, value, response);
        return;
    case VAULT_CMD_PASSWORD:
        board_result(response, vault_manage_password(store, cmd->principal, path, value));
        return;
    case VAULT_CMD_OPTIONS:
        field = VAULT_BOARD_OPTIONS;
        break;
    case VAULT_CMD_BOARDNAME:
        field = VAULT_BOARD_NAME;
        break;
    case VAULT_CMD_BOARDGUIDE:
        field = VAULT_BOARD_GUIDE;
        break;
    case VAULT_CMD_BOARDSIGOP:
        field = VAULT_BOARD_SIGOP;
        break;
    default:
        vault_error(response, VAULT_INVALID);
        return;
    }
    VaultBoardUpdate update = vault_manage_board(store, cmd->principal, path, field, value);
    /* The options have already been saved. Do not repeat the mutation. */
    if (field == VAULT_BOARD_OPTIONS && update.retention_failed) {
        fail_line(response, "ERR vault log storage\r\n");
        return;
    }
    board_result(response, update.result);
}

/** The editor keeps the original path token, including the root alias. */
static void publish_board_guide(BoardResult *response, const char *name, const VaultBoard *board) {
    ReplyText out = command_text(response);
    reply_append(&out, "FILEBOARD EDIT %s\r\n%s", name, board->info);
    if (!complete_reply(response, &out)) {
        return;
    }
    response->feedback.file_guide = 1;
    snprintf(response->draft_title, sizeof(response->draft_title), "%s", name);
    snprintf(response->draft_body, sizeof(response->draft_body), "%s", board->info);
}

/** Derive both representations from the same authorized snapshot. */
static void publish_board_settings(BoardResult *response, const VaultBoard *board) {
    ReplyText out = command_text(response);
    int extended = *board->display || *board->info || *board->sigop || board->menu ||
                   board->order || board->keep || board->locked;
    reply_append(&out, "FILEBOARDSETTING %s|%s|%s\r\n", *board->name ? board->name : "-",
                 board->read, board->upload);
    if (extended) {
        reply_append(
            &out, "DISPLAY %s\r\nSIGOP %s\r\n%sOPTIONS %s %u %u PASSWORD %s\r\nEND FILEBOARD\r\n",
            board->display, *board->sigop ? board->sigop : "-", board->info,
            board->menu ? "MENU" : "BOARD", board->order, board->keep,
            board->locked ? "ON" : "OFF");
    }
    if (!complete_reply(response, &out)) {
        return;
    }
    response->feedback.file_board_info = 1;
    response->feedback.file_menu = board->menu;
    if (response->structured) {
        response->page.kind = OPERATION_PAGE_FILE_BOARD_INFO;
        response->page.data.file_board_info.board = *board;
        response->page.data.file_board_info.extended = extended;
    }
}

static void inspect_board(const VaultCommand *cmd, BoardResult *response) {
    int edit = cmd->operation == VAULT_CMD_BOARDEDIT;
    VaultBoard board;
    VaultResult result =
        vault_manage_inspect(store, cmd->principal, board_path(cmd->argument), edit, &board);
    if (!command_ok(response, result)) {
        return;
    }
    if (edit) {
        publish_board_guide(response, cmd->argument, &board);
    } else {
        publish_board_settings(response, &board);
    }
}

/** NULL means no scope. "-" identifies the root. The query service decides
 * whether to include descendants (search) or require an exact board (batch). */
typedef struct {
    char path[VAULT_CATEGORY_BYTES + 1];
    const char *scope;
    const char *value;
} ScopedArgument;

static int parse_scope(const char *argument, ScopedArgument *parsed) {
    parsed->scope = NULL;
    parsed->value = argument;
    if (!strchr(argument, '|')) {
        return 1;
    }
    parsed->value = split_path(argument, parsed->path);
    if (!parsed->value || !*parsed->path) {
        return 0;
    }
    parsed->scope = board_path(parsed->path);
    return 1;
}

static void match_files(const VaultCommand *cmd, BoardResult *response) {
    ScopedArgument parsed;
    if (!parse_scope(cmd->argument, &parsed)) {
        vault_error(response, VAULT_INVALID);
        return;
    }
    VaultQueryMatch match;
    VaultResult result =
        vault_query_match(store, cmd->principal, parsed.value, parsed.scope, &match);
    if (!command_ok(response, result)) {
        return;
    }
    ReplyText out = command_text(response);
    reply_append(&out, "BATCHMATCH");
    for (size_t i = 0; i < match.count; i++) {
        reply_append(&out, " %u", match.ids[i]);
    }
    reply_append(&out, "\r\n");
    if (!complete_reply(response, &out)) {
        return;
    }
    BoardFeedback *feedback = &response->feedback;
    feedback->batch_match = 1;
    feedback->count = (unsigned)match.count;
    memcpy(feedback->ids, match.ids, match.count * sizeof(*match.ids));
}

static void set_news_window(VaultQuery *query, const char *value) {
    unsigned long long low;
    unsigned long long high;
    int consumed = 0;
    query->news = 1;
    if (sscanf(value, "@%llu:%llu%n", &low, &high, &consumed) == 2 && !value[consumed]) {
        query->date_valid = 1;
        query->since = (uint64_t)low;
        query->until = (uint64_t)high;
        query->has_until = 1;
    } else {
        query->date_valid = date_filter(value, &query->since);
    }
}

static int finish_listing(BoardResult *response, ReplyText *out, uint32_t next) {
    reply_append(out, "END NEXT %u\r\n", next);
    if (!complete_reply(response, out)) {
        return 0;
    }
    response->feedback.page_found = 1;
    response->feedback.page_next = next;
    return 1;
}

static void render_files(BoardResult *response, const VaultQueryFiles *page, VaultListingKind kind,
                         const char *label) {
    ReplyText out = command_text(response);
    if (kind == VAULT_LIST_ALL) {
        reply_append(&out, "FILES\r\n");
    } else {
        const char *header = "FILESIN";
        if (kind == VAULT_LIST_NEWS) {
            header = "FILENEWS";
        } else if (kind == VAULT_LIST_SEARCH) {
            header = "FILESEARCH";
        }
        reply_append(&out, "%s %s\r\n", header, label);
    }
    for (size_t i = 0; i < page->count; i++) {
        reply_append(&out, "FILEITEM %u %u %s\r\n", page->rows[i].id, page->rows[i].size,
                     page->rows[i].name);
        reply_append(&out, "FILEDETAIL %u %s %llu %s\r\n", page->rows[i].id,
                     page->rows[i].ascii ? "ASCII" : "BINARY",
                     (unsigned long long)page->downloads[i], page->rows[i].description);
    }

    if (!finish_listing(response, &out, page->next)) {
        return;
    }
    OPERATION_PAGE(response, FILES, files, *page);
    if (response->structured) {
        response->page.vault.kind = kind;
        snprintf(response->page.vault.argument, sizeof(response->page.vault.argument), "%s", label);
    }
}

/** query.scope can point into parsed.path. Keep this object in place and the
 * command argument alive until the synchronous query and rendering finish. */
typedef struct {
    ScopedArgument parsed;
    VaultQuery query;
    VaultListingKind kind;
    const char *label;
} ListingRequest;

static int prepare_listing(const VaultCommand *cmd, ListingRequest *request) {
    VaultQuery *query = &request->query;
    *query = (VaultQuery){.cursor = cmd->id, .pattern = "", .field = VAULT_SEARCH_ALL};
    request->label = cmd->argument;
    if (cmd->operation == VAULT_CMD_LIST) {
        request->kind = VAULT_LIST_ALL;
        return 1;
    }
    if (cmd->operation == VAULT_CMD_IN) {
        request->kind = VAULT_LIST_SCOPE;
        query->scope = board_path(cmd->argument);
        return 1;
    }

    if (!parse_scope(cmd->argument, &request->parsed)) {
        return 0;
    }
    const char *value = request->parsed.value;
    query->scope = request->parsed.scope;
    query->check_scope = query->scope != NULL;
    if (cmd->operation == VAULT_CMD_NEWS) {
        request->kind = VAULT_LIST_NEWS;
        set_news_window(query, value);
        if (*value == '@') {
            request->label = "CHECK";
        }
        return 1;
    }
    request->kind = VAULT_LIST_SEARCH;
    query->pattern = value;
    if (cmd->operation == VAULT_CMD_SEARCH_NAME) {
        query->field = VAULT_SEARCH_NAME;
    } else if (cmd->operation == VAULT_CMD_SEARCH_DESCRIPTION) {
        query->field = VAULT_SEARCH_DESCRIPTION;
    }
    return 1;
}

/** Only count files in the authorized page, after the news cutoff. The legacy
 * reply and typed page must see the same counts, including on a continuation. */
static void list_files(const VaultCommand *cmd, BoardResult *response) {
    ListingRequest request;
    if (!prepare_listing(cmd, &request)) {
        vault_error(response, VAULT_INVALID);
        return;
    }
    VaultQueryFiles page;
    if (!command_ok(response, vault_query_files(store, cmd->principal, &request.query, &page))) {
        return;
    }
    for (size_t i = 0; i < page.count; i++) {
        page.downloads[i] = downloads_count(page.rows[i].id);
    }
    render_files(response, &page, request.kind, request.label);
}

_Static_assert(sizeof(((VaultQueryChildren *)0)->rows) / sizeof(VaultQueryChild) <=
                   VAULT_CHILD_SLOTS,
               "a complete directory page must fit in child feedback");

static void list_children(const VaultCommand *cmd, BoardResult *response) {
    VaultQueryChildren page;
    VaultResult result =
        vault_query_children(store, cmd->principal, board_path(cmd->argument), cmd->id, &page);
    if (!command_ok(response, result)) {
        return;
    }
    ReplyText out = command_text(response);
    reply_append(&out, "FILECHILDREN %s\r\n", cmd->argument);
    for (size_t i = 0; i < page.count; i++) {
        reply_append(&out, "CHILD %u %s|%s\r\n", (unsigned)i + 1, page.rows[i].name,
                     page.rows[i].display);
    }
    reply_append(&out, "END CHILDREN NEXT %u\r\n", page.next);
    if (!complete_reply(response, &out)) {
        return;
    }
    OPERATION_PAGE(response, FILE_CHILDREN, file_children, page);
    if (response->structured) {
        snprintf(response->page.vault.argument, sizeof(response->page.vault.argument), "%s",
                 cmd->argument);
    }
    response->feedback.file_children = 1;
    response->feedback.child_count = (unsigned)page.count;
    response->feedback.child_next = page.next;
    for (size_t i = 0; i < page.count; i++) {
        snprintf(response->feedback.children[i], sizeof(response->feedback.children[i]), "%s",
                 page.rows[i].name);
    }
}

static void file_detail(const VaultCommand *cmd, BoardResult *response) {
    VaultQueryDetail detail;
    VaultResult result = vault_query_detail(store, cmd->principal, cmd->id, &detail);
    if (!command_ok(response, result)) {
        return;
    }
    ReplyText out = command_text(response);
    char hash[65];
    const VaultEntry *entry = &detail.entry;
    vault_hex(entry->sha256, hash);
    reply_append(
        &out,
        "FILE %u %u %s\r\nNAME %s\r\nDESCRIPTION %s\r\nPUBLISHER %s\r\nCATEGORY %s\r\nASCII %s\r\nPROTOCOL %s\r\nEND FILE\r\n",
        entry->id, entry->size, hash, entry->name, entry->description, entry->publisher,
        *entry->category ? entry->category : "-", entry->ascii ? "ON" : "OFF", detail.protocol);
    if (!complete_reply(response, &out)) {
        return;
    }
    OPERATION_PAGE(response, FILE_DETAIL, file_detail, detail);
    response->feedback.file_detail = 1;
}

static void list_boards(const VaultCommand *cmd, BoardResult *response) {
    VaultQueryBoards page;
    VaultResult result = vault_query_boards(store, cmd->principal, cmd->id, &page);
    if (!command_ok(response, result)) {
        return;
    }
    ReplyText out = command_text(response);
    reply_append(&out, "FILEBOARDS\r\n");
    for (size_t i = 0; i < page.count; i++) {
        reply_append(&out, "VBOARD %d %s%s%s\r\n", page.rows[i].can_upload,
                     *page.rows[i].name ? page.rows[i].name : "-",
                     *page.rows[i].display ? " | " : "", page.rows[i].display);
    }
    if (finish_listing(response, &out, page.next)) {
        OPERATION_PAGE(response, FILE_BOARDS, file_boards, page);
    }
}

static void list_categories(const VaultCommand *cmd, BoardResult *response) {
    VaultQueryCategories page;
    VaultResult result = vault_query_categories(store, cmd->principal, cmd->id, &page);
    if (!command_ok(response, result)) {
        return;
    }
    ReplyText out = command_text(response);
    reply_append(&out, "FILECATEGORIES\r\n");
    for (size_t i = 0; i < page.count; i++) {
        reply_append(&out, "VCATEGORY %u %s\r\n", page.rows[i].count,
                     *page.rows[i].name ? page.rows[i].name : "-");
    }
    if (finish_listing(response, &out, page.next)) {
        OPERATION_PAGE(response, FILE_CATEGORIES, file_categories, page);
    }
}

static void list_audit(const VaultCommand *cmd, BoardResult *response) {
    VaultQueryAudit page;
    VaultResult result = vault_query_audit(store, cmd->principal, cmd->id, &page);
    if (!command_ok(response, result)) {
        return;
    }
    ReplyText out = command_text(response);
    reply_append(&out, "FILEAUDIT\r\n");
    for (size_t i = 0; i < page.count; i++) {
        char stamp[40];
        const char *date =
            date_display_local(page.rows[i].at, stamp, sizeof(stamp)) ? stamp : "unknown";
        reply_append(&out, "VEVENT %u %u %s %c\t%s\t%s\t%s\r\n", page.rows[i].sequence,
                     page.rows[i].file, date, page.rows[i].action, page.rows[i].actor,
                     page.rows[i].action != 'E' && *page.rows[i].before ? page.rows[i].before : "-",
                     page.rows[i].action != 'E' && *page.rows[i].after ? page.rows[i].after : "-");
    }
    if (finish_listing(response, &out, page.next)) {
        OPERATION_PAGE(response, FILE_AUDIT, file_audit, page);
    }
}

/** Structured callers receive typed pages and no report text on success. */
static void download_report(const VaultCommand *cmd, BoardResult *response) {
    char *end;
    unsigned long cursor = strtoul(cmd->argument, &end, 10);
    if (*end || cursor > UINT32_MAX) {
        vault_error(response, VAULT_INVALID);
        return;
    }
    BoardFeedback *feedback = &response->feedback;
    int history = cmd->operation == VAULT_CMD_HISTORY;
    if (!response->structured) {
        feedback->page_found =
            downloads_report_page(store, cmd->principal, history, cmd->id, (uint32_t)cursor,
                                  response->text, sizeof(response->text), &feedback->page_next);
        feedback->failed = !feedback->page_found;
        return;
    }
    DownloadReport report;
    feedback->download_report_error =
        download_report_read(store, cmd->principal, history, cmd->id, (uint32_t)cursor, &report);
    if (feedback->download_report_error != DOWNLOAD_OK) {
        fail_line(response, "ERR download report unavailable\r\n");
        return;
    }
    feedback->page_found = 1;
    feedback->page_next = (uint32_t)download_report_next(&report);
    if (report.history) {
        OPERATION_PAGE(response, DOWNLOAD_HISTORY, download_history, report.data.history);
    } else {
        OPERATION_PAGE(response, DOWNLOAD_STATS, download_stats, report.data.stats);
    }
}

/** Return consumed source bytes, not output bytes. Leave a split character
 * for the next read unless this is the final chunk. */
static size_t append_text(ReplyText *out, const unsigned char *data, size_t count, int more) {
    size_t consumed = 0;
    enum { TEXT_TRAILER_RESERVE = 100 };
    while (consumed < count && out->used + TEXT_TRAILER_RESERVE < out->capacity) {
        const unsigned char *next = data + consumed;
        size_t remaining = count - consumed;
        Utf8Sequence sequence = utf8_read_sequence(next, remaining);
        if (!sequence.length) {
            if (more && utf8_sequence_length(*next) > remaining) {
                break;
            }
            out->text[out->used++] = '?';
            consumed++;
            continue;
        }
        /* Replace a complete but disallowed sequence only once. */
        if (utf8_is_scalar(sequence) && utf8_plain_character(sequence.value, UTF8_MULTILINE)) {
            memcpy(out->text + out->used, next, sequence.length);
            out->used += sequence.length;
        } else {
            out->text[out->used++] = '?';
        }
        consumed += sequence.length;
    }
    return consumed;
}

/* Read at most one page. The continuation counts source bytes, even when the
 * rendered body shrinks. On failure the caller must discard the partial reply. */
static VaultResult append_file_page(const VaultCommand *cmd, unsigned long offset,
                                    uint32_t file_size, ReplyText *out, uint32_t *next) {
    const unsigned chunks = OPERATION_FILE_TEXT_BYTES / VAULT_CHUNK;
    for (unsigned i = 0; offset < file_size && i < chunks; i++) {
        unsigned char data[VAULT_CHUNK];
        size_t count;
        VaultResult result =
            vault_read(store, cmd->principal, cmd->id, (uint32_t)offset, data, &count);
        if (result != VAULT_OK) {
            return result;
        }
        if (!count) {
            break;
        }
        offset += (unsigned long)append_text(out, data, count, offset + count < file_size);
    }
    *next = offset < file_size ? (uint32_t)offset : 0;
    return VAULT_OK;
}

static void file_text(const VaultCommand *cmd, BoardResult *response) {
    char *end;
    unsigned long offset = strtoul(cmd->argument, &end, 10);
    VaultEntry entry;
    VaultResult result = vault_info(store, cmd->principal, cmd->id, &entry);
    if (!command_ok(response, result)) {
        return;
    }
    if (*end || offset > entry.size || !entry.ascii) {
        vault_error(response, VAULT_INVALID);
        return;
    }
    ReplyText out = command_text(response);
    reply_append(&out, "FILETEXT %u %lu\r\n", cmd->id, offset);
    if (!complete_reply(response, &out)) {
        return;
    }
    size_t body_start = out.used;
    uint32_t next = 0;
    if (!command_ok(response, append_file_page(cmd, offset, entry.size, &out, &next))) {
        return;
    }
    size_t body_size = out.used - body_start;
    reply_append(&out, "\r\nEND TEXT NEXT %lu\r\n", (unsigned long)next);
    if (!complete_reply(response, &out)) {
        return;
    }
    response->feedback.page_found = 1;
    response->feedback.page_next = next;
    if (response->structured) {
        response->page.kind = OPERATION_PAGE_FILE_TEXT;
        OperationFileText *page = &response->page.data.file_text;
        page->id = cmd->id;
        page->offset = (uint32_t)offset;
        page->next = next;
        page->size = body_size;
        memcpy(page->text, out.text + body_start, body_size);
    }
}

void vault_bridge_execute(IdentityProvider identity, uint32_t user, uint32_t epoch, int operation,
                          uint32_t id, const char *argument, BoardResult *response) {
    Principal principal = {0};
    if (!resolve_principal(identity, user, epoch, &principal, response)) {
        return;
    }
    const VaultCommand cmd = {&principal, operation, id, argument};
    switch (operation) {
    case VAULT_CMD_PASSWORD:
    case VAULT_CMD_UNLOCK:
    case VAULT_CMD_OPTIONS:
    case VAULT_CMD_BOARDNAME:
    case VAULT_CMD_BOARDGUIDE:
    case VAULT_CMD_BOARDSIGOP:
        change_board(&cmd, response);
        return;
    case VAULT_CMD_BOARDSET:
        board_result(response, set_policy(&cmd));
        return;
    case VAULT_CMD_BOARDEDIT:
    case VAULT_CMD_BOARDINFO:
        inspect_board(&cmd, response);
        return;
    case VAULT_CMD_CHILDREN:
        list_children(&cmd, response);
        return;
    case VAULT_CMD_COPY:
        copy_file(&cmd, response);
        return;
    case VAULT_CMD_MATCH:
        match_files(&cmd, response);
        return;
    case VAULT_CMD_TEXT:
        file_text(&cmd, response);
        return;
    case VAULT_CMD_STATS:
    case VAULT_CMD_HISTORY:
        download_report(&cmd, response);
        return;
    case VAULT_CMD_LIST:
    case VAULT_CMD_SEARCH:
    case VAULT_CMD_IN:
    case VAULT_CMD_NEWS:
    case VAULT_CMD_SEARCH_NAME:
    case VAULT_CMD_SEARCH_DESCRIPTION:
        list_files(&cmd, response);
        return;
    case VAULT_CMD_INFO:
        file_detail(&cmd, response);
        return;
    case VAULT_CMD_BOARDS:
        list_boards(&cmd, response);
        return;
    case VAULT_CMD_CATEGORIES:
        list_categories(&cmd, response);
        return;
    case VAULT_CMD_AUDIT:
        list_audit(&cmd, response);
        return;
    default:
        /* Only the eight file actions in the table can reach the management Core. */
        change_file(&cmd, response);
        return;
    }
}

typedef enum { BEFORE_FINISH, AFTER_RESERVATION } UploadLogPhase;

/** Logging must succeed before publication. After a successful start the
 * reservation already exists, so report its number even if logging fails. */
static int log_upload(const Principal *principal, uint32_t id, const char *label,
                      UploadLogPhase phase, BoardResult *response) {
    VaultResult result = vault_upload_protocol(store, principal, id, label);
    if (result == VAULT_OK) {
        return 1;
    }
    response->feedback.failed = 1;
    const char *reason = vault_result_name(result);
    if (phase == AFTER_RESERVATION) {
        snprintf(response->text, sizeof(response->text),
                 "ERR vault protocol log %s reservation %u\r\n", reason, (unsigned)id);
    } else {
        snprintf(response->text, sizeof(response->text), "ERR vault protocol log %s\r\n", reason);
    }
    return 0;
}

/** Keep protocol logging paired with the transfer it guards. A failed finish
 * log prevents execution; a failed start log must preserve the reservation ID. */
static void execute_transfer_line(const Principal *principal, const char *line, const char *label,
                                  BoardResult *response) {
    /* Keep the legacy finish probe separate from the transfer parser. */
    unsigned finishing = 0;
    int consumed = 0;
    if (sscanf(line, "FILEFINISH %u%n", &finishing, &consumed) == 1 && !line[consumed] &&
        !log_upload(principal, finishing, label, BEFORE_FINISH, response)) {
        return;
    }
    uint32_t started = 0;
    VaultResult result = transfer_line_result(vault_transfer_backend(store), principal, line,
                                              response->text, sizeof(response->text), &started);
    response->feedback.failed = result != VAULT_OK;
    if (started) {
        (void)log_upload(principal, started, label, AFTER_RESERVATION, response);
    }
}

void vault_bridge_transfer(IdentityProvider identity, uint32_t user, uint32_t epoch,
                           const char *line, unsigned protocol, BoardResult *response) {
    Principal principal = {0};
    if (!resolve_principal(identity, user, epoch, &principal, response)) {
        return;
    }
    const char *label = download_protocol_name(protocol);
    if (!label) {
        label = download_protocol_name(DOWNLOAD_LINE);
    }
    if (downloads_command_result(store, &principal, line, label, response->text,
                                 sizeof(response->text), &response->feedback.failed,
                                 &response->feedback.downloaded_file)) {
        return;
    }
    execute_transfer_line(&principal, line, label, response);
}

void vault_bridge_guard(int (*guard)(void *), void *context) {
    vault_set_guard(store, guard, context);
    downloads_guard(guard, context);
}

/* A binary read with a zero count uses the vault's default chunk. */
_Static_assert(VAULT_CHUNK == BINARY_V1_FILE_BYTES, "binary-v1 and vault chunk mismatch");

static TransferOperation binary_operation(int action) {
    switch (action) {
    case 'S':
        return TRANSFER_STATUS;
    case 'C':
        return TRANSFER_CANCEL;
    case 'R':
        return TRANSFER_READ;
    default:
        return TRANSFER_WRITE;
    }
}

/* Translate an already decoded worker request into the backend contract.
 * Check the signed length before copying any bytes into the zeroed request. */
static int prepare_binary_request(const BoardRequest *input, TransferRequest *request) {
    if (input->scope < 0 || input->scope > BINARY_V1_FILE_BYTES) {
        return 0;
    }
    request->operation = binary_operation(input->action);
    request->id = input->number;
    request->offset = input->cursor;
    request->count = (size_t)input->scope;
    memcpy(request->bytes, input->body, request->count);
    return 1;
}

/* Only successful transfers may publish a page, a payload or an acknowledgement. */
static void publish_binary_reply(const TransferRequest *request, const TransferReply *reply,
                                 BoardResult *response) {
    if (request->operation == TRANSFER_STATUS) {
        OPERATION_PAGE(response, UPLOAD, upload, reply->upload);
    } else if (request->operation == TRANSFER_CANCEL) {
        vault_reply_cancelled(response->text, sizeof(response->text), request->id);
    } else if (request->operation == TRANSFER_READ) {
        response->binary_size = (unsigned)binary_v1_data_payload(
            (unsigned char *)response->text, sizeof(response->text), request->id, request->offset,
            reply->bytes, reply->count);
        if (!response->binary_size) {
            fail_line(response, vault_error_line(VAULT_STORAGE, VAULT_REPLY_BINARY));
        }
    } else {
        vault_reply_received(response->text, sizeof(response->text), request->id, reply->received);
    }
}

void vault_bridge_binary(IdentityProvider identity, const BoardRequest *input,
                         BoardResult *response) {
    Principal principal = {0};
    if (!resolve_principal(identity, input->user, input->user_epoch, &principal, response)) {
        return;
    }
    TransferBackend backend = vault_transfer_backend(store);
    TransferRequest request = {0};
    TransferReply reply = {0};
    if (!prepare_binary_request(input, &request)) {
        vault_error(response, VAULT_INVALID);
        return;
    }
    VaultResult result = backend.execute(backend.context, &principal, &request, &reply);
    if (result != VAULT_OK) {
        fail_line(response, vault_error_line(result, VAULT_REPLY_BINARY));
        return;
    }
    publish_binary_reply(&request, &reply, response);
}
