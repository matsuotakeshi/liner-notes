#define _POSIX_C_SOURCE 200809L
#include "vault_bridge.h"
#include "vault.h"
#include "vault_query_core.h"
#include "vault_management_core.h"
#include "download.h"
#include <stdlib.h>
#include "date_display.h"
#include "transfer_line.h"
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

static void fail(BoardResult *response, const char *message) {
    response->feedback.failed = 1;
    snprintf(response->text, sizeof(response->text), "%s\r\n", message);
}

/** Resolve on each operation, including individual transfer chunks. */
static int resolve_principal(IdentityProvider identity, uint32_t user, uint32_t epoch,
                             Principal *principal, BoardResult *response) {
    if (!store) {
        fail(response, "ERR vault disabled");
        return 0;
    }
    if (!identity.resolve || !identity.resolve(identity.context, user, epoch, principal)) {
        fail(response, "ERR login required");
        return 0;
    }
    return 1;
}

static void vault_error(BoardResult *response, VaultResult result) {
    switch (result) {
    case VAULT_DENIED:
        fail(response, "ERR vault denied");
        return;
    case VAULT_NOT_FOUND:
        fail(response, "ERR no file");
        return;
    case VAULT_BUSY:
        fail(response, "ERR vault busy");
        return;
    case VAULT_INVALID:
        fail(response, "ERR vault syntax");
        return;
    case VAULT_LIMIT:
        fail(response, "ERR vault limit");
        return;
    default:
        fail(response, "ERR vault storage");
        return;
    }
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

static void change_file(const VaultCommand *cmd, BoardResult *response) {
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
        VaultFileChange change = {.kind = file_changes[i].kind, .text = cmd->argument};
        if (change.kind == VAULT_FILE_CATEGORY) {
            change.text = board_path(cmd->argument);
        } else if (change.kind == VAULT_FILE_ASCII) {
            change.ascii = ascii_option(cmd->argument);
        }
        VaultResult result = vault_manage_file(store, cmd->principal, cmd->id, &change);
        if (result != VAULT_OK) {
            vault_error(response, result);
            return;
        }
        response->feedback.changed_file_action = cmd->operation;
        response->feedback.changed_file_id = cmd->id;
        snprintf(response->text, sizeof(response->text), "FILE %s %u\r\n", file_changes[i].label,
                 cmd->id);
        return;
    }
    vault_error(response, VAULT_INVALID);
}

static void copy_file(const VaultCommand *cmd, BoardResult *response) {
    VaultEntry copy;
    VaultResult result =
        vault_manage_copy(store, cmd->principal, cmd->id, board_path(cmd->argument), &copy);
    if (result != VAULT_OK) {
        vault_error(response, result);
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
    if (result != VAULT_OK) {
        vault_error(response, result);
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
    if (result != VAULT_OK) {
        vault_error(response, result);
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
        fail(response, "ERR vault log storage");
        return;
    }
    board_result(response, update.result);
}

static void inspect_board(const VaultCommand *cmd, BoardResult *response) {
    int edit = cmd->operation == VAULT_CMD_BOARDEDIT;
    VaultBoard board;
    VaultResult result =
        vault_manage_inspect(store, cmd->principal, board_path(cmd->argument), edit, &board);
    if (result != VAULT_OK) {
        vault_error(response, result);
        return;
    }
    char *out = response->text;
    size_t size = sizeof(response->text);
    if (edit) {
        response->feedback.file_guide = 1;
        snprintf(response->draft_title, sizeof(response->draft_title), "%s", cmd->argument);
        snprintf(response->draft_body, sizeof(response->draft_body), "%s", board.info);
        snprintf(out, size, "FILEBOARD EDIT %s\r\n%s", cmd->argument, board.info);
        return;
    }
    int extended = *board.display || *board.info || *board.sigop || board.menu || board.order ||
                   board.keep || board.locked;
    response->feedback.file_board_info = 1;
    response->feedback.file_menu = board.menu;
    if (response->structured) {
        response->page.kind = OPERATION_PAGE_FILE_BOARD_INFO;
        response->page.data.file_board_info.board = board;
        response->page.data.file_board_info.extended = extended;
    }
    size_t used = (size_t)snprintf(out, size, "FILEBOARDSETTING %s|%s|%s\r\n",
                                   *board.name ? board.name : "-", board.read, board.upload);
    if (extended) {
        snprintf(out + used, size - used,
                 "DISPLAY %s\r\nSIGOP %s\r\n%sOPTIONS %s %u %u PASSWORD %s\r\nEND FILEBOARD\r\n",
                 board.display, *board.sigop ? board.sigop : "-", board.info,
                 board.menu ? "MENU" : "BOARD", board.order, board.keep,
                 board.locked ? "ON" : "OFF");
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
    if (result != VAULT_OK) {
        vault_error(response, result);
        return;
    }
    BoardFeedback *feedback = &response->feedback;
    feedback->batch_match = 1;
    feedback->count = (unsigned)match.count;
    memcpy(feedback->ids, match.ids, match.count * sizeof(*match.ids));
    char *out = response->text;
    size_t size = sizeof(response->text);
    size_t used = (size_t)snprintf(out, size, "BATCHMATCH");
    for (size_t i = 0; i < match.count; i++) {
        used += (size_t)snprintf(out + used, size - used, " %u", match.ids[i]);
    }
    snprintf(out + used, size - used, "\r\n");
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

static void finish_listing(BoardResult *response, size_t used, uint32_t next) {
    response->feedback.page_found = 1;
    response->feedback.page_next = next;
    snprintf(response->text + used, sizeof(response->text) - used, "END NEXT %u\r\n", next);
}

static void render_files(BoardResult *response, VaultQueryFiles *page, VaultListingKind kind,
                         const char *label) {
    char *out = response->text;
    size_t size = sizeof(response->text);
    size_t pos;
    if (kind == VAULT_LIST_ALL) {
        pos = (size_t)snprintf(out, size, "FILES\r\n");
    } else {
        const char *header = "FILESIN";
        if (kind == VAULT_LIST_NEWS) {
            header = "FILENEWS";
        } else if (kind == VAULT_LIST_SEARCH) {
            header = "FILESEARCH";
        }
        pos = (size_t)snprintf(out, size, "%s %s\r\n", header, label);
    }
    for (size_t i = 0; i < page->count; i++) {
        pos += (size_t)snprintf(out + pos, size - pos, "FILEITEM %u %u %s\r\n", page->rows[i].id,
                                page->rows[i].size, page->rows[i].name);
        page->downloads[i] = downloads_count(page->rows[i].id);
        pos += (size_t)snprintf(out + pos, size - pos, "FILEDETAIL %u %s %llu %s\r\n",
                                page->rows[i].id, page->rows[i].ascii ? "ASCII" : "BINARY",
                                (unsigned long long)page->downloads[i], page->rows[i].description);
    }

    OPERATION_PAGE(response, FILES, files, *page);
    if (response->structured) {
        response->page.vault.kind = kind;
        snprintf(response->page.vault.argument, sizeof(response->page.vault.argument), "%s", label);
    }
    finish_listing(response, pos, page->next);
}

static void list_files(const VaultCommand *cmd, BoardResult *response) {
    VaultQuery query = {.cursor = cmd->id, .pattern = "", .field = VAULT_SEARCH_ALL};
    VaultListingKind kind = VAULT_LIST_ALL;
    const char *label = cmd->argument;
    ScopedArgument parsed;
    if (cmd->operation == VAULT_CMD_IN) {
        kind = VAULT_LIST_SCOPE;
        query.scope = board_path(cmd->argument);
    } else if (cmd->operation != VAULT_CMD_LIST) {
        if (!parse_scope(cmd->argument, &parsed)) {
            vault_error(response, VAULT_INVALID);
            return;
        }
        query.scope = parsed.scope;
        query.check_scope = parsed.scope != NULL;
        if (cmd->operation == VAULT_CMD_NEWS) {
            kind = VAULT_LIST_NEWS;
            set_news_window(&query, parsed.value);
            if (*parsed.value == '@') {
                label = "CHECK";
            }
        } else {
            kind = VAULT_LIST_SEARCH;
            query.pattern = parsed.value;
            if (cmd->operation == VAULT_CMD_SEARCH_NAME) {
                query.field = VAULT_SEARCH_NAME;
            } else if (cmd->operation == VAULT_CMD_SEARCH_DESCRIPTION) {
                query.field = VAULT_SEARCH_DESCRIPTION;
            }
        }
    }
    VaultQueryFiles page;
    VaultResult result = vault_query_files(store, cmd->principal, &query, &page);
    if (result != VAULT_OK) {
        vault_error(response, result);
        return;
    }
    render_files(response, &page, kind, label);
}

static void list_children(const VaultCommand *cmd, BoardResult *response) {
    VaultQueryChildren page;
    VaultResult result =
        vault_query_children(store, cmd->principal, board_path(cmd->argument), cmd->id, &page);
    if (result != VAULT_OK) {
        vault_error(response, result);
        return;
    }
    char *out = response->text;
    size_t size = sizeof(response->text);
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
    size_t used = (size_t)snprintf(out, size, "FILECHILDREN %s\r\n", cmd->argument);
    for (size_t i = 0; i < page.count; i++) {
        used += (size_t)snprintf(out + used, size - used, "CHILD %u %s|%s\r\n", (unsigned)i + 1,
                                 page.rows[i].name, page.rows[i].display);
    }
    snprintf(out + used, size - used, "END CHILDREN NEXT %u\r\n", page.next);
}

static void file_detail(const VaultCommand *cmd, BoardResult *response) {
    VaultQueryDetail detail;
    VaultResult result = vault_query_detail(store, cmd->principal, cmd->id, &detail);
    if (result != VAULT_OK) {
        vault_error(response, result);
        return;
    }
    char *out = response->text;
    size_t size = sizeof(response->text);
    OPERATION_PAGE(response, FILE_DETAIL, file_detail, detail);
    response->feedback.file_detail = 1;
    char hash[65];
    const VaultEntry *entry = &detail.entry;
    vault_hex(entry->sha256, hash);
    snprintf(
        out, size,
        "FILE %u %u %s\r\nNAME %s\r\nDESCRIPTION %s\r\nPUBLISHER %s\r\nCATEGORY %s\r\nASCII %s\r\nPROTOCOL %s\r\nEND FILE\r\n",
        entry->id, entry->size, hash, entry->name, entry->description, entry->publisher,
        *entry->category ? entry->category : "-", entry->ascii ? "ON" : "OFF", detail.protocol);
}

static void list_boards(const VaultCommand *cmd, BoardResult *response) {
    VaultQueryBoards page;
    VaultResult result = vault_query_boards(store, cmd->principal, cmd->id, &page);
    if (result != VAULT_OK) {
        vault_error(response, result);
        return;
    }
    char *out = response->text;
    size_t size = sizeof(response->text);
    OPERATION_PAGE(response, FILE_BOARDS, file_boards, page);
    size_t pos = (size_t)snprintf(out, size, "FILEBOARDS\r\n");
    for (size_t i = 0; i < page.count; i++) {
        pos +=
            (size_t)snprintf(out + pos, size - pos, "VBOARD %d %s%s%s\r\n", page.rows[i].can_upload,
                             *page.rows[i].name ? page.rows[i].name : "-",
                             *page.rows[i].display ? " | " : "", page.rows[i].display);
    }
    finish_listing(response, pos, page.next);
}

static void list_categories(const VaultCommand *cmd, BoardResult *response) {
    VaultQueryCategories page;
    VaultResult result = vault_query_categories(store, cmd->principal, cmd->id, &page);
    if (result != VAULT_OK) {
        vault_error(response, result);
        return;
    }
    char *out = response->text;
    size_t size = sizeof(response->text);
    OPERATION_PAGE(response, FILE_CATEGORIES, file_categories, page);
    size_t pos = (size_t)snprintf(out, size, "FILECATEGORIES\r\n");
    for (size_t i = 0; i < page.count; i++) {
        pos += (size_t)snprintf(out + pos, size - pos, "VCATEGORY %u %s\r\n", page.rows[i].count,
                                *page.rows[i].name ? page.rows[i].name : "-");
    }
    finish_listing(response, pos, page.next);
}

static void list_audit(const VaultCommand *cmd, BoardResult *response) {
    VaultQueryAudit page;
    VaultResult result = vault_query_audit(store, cmd->principal, cmd->id, &page);
    if (result != VAULT_OK) {
        vault_error(response, result);
        return;
    }
    char *out = response->text;
    size_t size = sizeof(response->text);
    OPERATION_PAGE(response, FILE_AUDIT, file_audit, page);
    size_t pos = (size_t)snprintf(out, size, "FILEAUDIT\r\n");
    for (size_t i = 0; i < page.count; i++) {
        char stamp[40];
        const char *date =
            date_display_local(page.rows[i].at, stamp, sizeof(stamp)) ? stamp : "unknown";
        pos += (size_t)snprintf(
            out + pos, size - pos, "VEVENT %u %u %s %c\t%s\t%s\t%s\r\n", page.rows[i].sequence,
            page.rows[i].file, date, page.rows[i].action, page.rows[i].actor,
            page.rows[i].action != 'E' && *page.rows[i].before ? page.rows[i].before : "-",
            page.rows[i].action != 'E' && *page.rows[i].after ? page.rows[i].after : "-");
    }
    finish_listing(response, pos, page.next);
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
    if (history) {
        DownloadHistory page;
        feedback->download_report_error =
            download_core_history(cmd->principal, cmd->id, (uint32_t)cursor, &page);
        if (feedback->download_report_error == DOWNLOAD_OK) {
            feedback->page_found = 1;
            feedback->page_next = (uint32_t)page.next;
            OPERATION_PAGE(response, DOWNLOAD_HISTORY, download_history, page);
            return;
        }
    } else {
        DownloadStats page;
        feedback->download_report_error =
            download_core_stats(store, cmd->principal, cmd->id, (uint32_t)cursor, &page);
        if (feedback->download_report_error == DOWNLOAD_OK) {
            feedback->page_found = 1;
            feedback->page_next = (uint32_t)page.next;
            OPERATION_PAGE(response, DOWNLOAD_STATS, download_stats, page);
            return;
        }
    }
    fail(response, "ERR download report unavailable");
}

static unsigned sequence_length(unsigned char lead) {
    if (lead < 128) {
        return 1;
    }
    if (lead >= 0xc2 && lead <= 0xdf) {
        return 2;
    }
    if (lead >= 0xe0 && lead <= 0xef) {
        return 3;
    }
    if (lead >= 0xf0 && lead <= 0xf4) {
        return 4;
    }
    return 0;
}

/** Return zero for malformed continuation bytes. A complete but disallowed
 * code point consumes the entire sequence and emits one replacement. */
static int decode_sequence(const unsigned char *data, unsigned length, unsigned *point) {
    unsigned value = data[0];
    if (length > 1) {
        value &= (1u << (7 - length)) - 1;
    }
    for (unsigned i = 1; i < length; i++) {
        if ((data[i] & 0xc0) != 0x80) {
            return 0;
        }
        value = (value << 6) | (data[i] & 63);
    }
    *point = value;
    return 1;
}

static int displayable(unsigned point, unsigned length) {
    if (point < 32) {
        return length == 1 && (point == '\r' || point == '\n' || point == '\t');
    }
    if ((point >= 127 && point <= 159) || (length == 3 && point < 2048) ||
        (length == 4 && point < 65536) || point > 0x10ffff ||
        (point >= 0xd800 && point <= 0xdfff)) {
        return 0;
    }
    return 1;
}

/** Return consumed source bytes, not output bytes. Leave a split character
 * for the next read unless this is the final chunk. */
static size_t append_text(char *out, size_t *used, const unsigned char *data, size_t count,
                          int more) {
    size_t consumed = 0;
    enum { TEXT_TRAILER_RESERVE = 100 };
    while (consumed < count && *used + TEXT_TRAILER_RESERVE < BOARD_REPLY) {
        unsigned length = sequence_length(data[consumed]);
        if (length > 1 && consumed + length > count && more) {
            break;
        }
        unsigned point;
        if (!length || consumed + length > count ||
            !decode_sequence(data + consumed, length, &point)) {
            out[(*used)++] = '?';
            consumed++;
            continue;
        }
        if (displayable(point, length)) {
            memcpy(out + *used, data + consumed, length);
            *used += length;
        } else {
            out[(*used)++] = '?';
        }
        consumed += length;
    }
    return consumed;
}

static void file_text(const VaultCommand *cmd, BoardResult *response) {
    char *end;
    unsigned long offset = strtoul(cmd->argument, &end, 10);
    VaultEntry entry;
    VaultResult result = vault_info(store, cmd->principal, cmd->id, &entry);
    if (result != VAULT_OK) {
        vault_error(response, result);
        return;
    }
    if (*end || offset > entry.size || !entry.ascii) {
        vault_error(response, VAULT_INVALID);
        return;
    }
    char *out = response->text;
    size_t size = sizeof(response->text);
    size_t used = (size_t)snprintf(out, size, "FILETEXT %u %lu\r\n", cmd->id, offset);
    size_t body_start = used;
    uint32_t start_offset = (uint32_t)offset;
    for (unsigned i = 0; offset < entry.size && i < OPERATION_FILE_TEXT_BYTES / VAULT_CHUNK; i++) {
        unsigned char data[VAULT_CHUNK];
        size_t count;
        result = vault_read(store, cmd->principal, cmd->id, (uint32_t)offset, data, &count);
        if (result != VAULT_OK) {
            vault_error(response, result);
            return;
        }
        if (!count) {
            break;
        }
        offset += (unsigned long)append_text(out, &used, data, count, offset + count < entry.size);
    }
    response->feedback.page_found = 1;
    response->feedback.page_next = offset < entry.size ? (uint32_t)offset : 0;
    if (response->structured) {
        response->page.kind = OPERATION_PAGE_FILE_TEXT;
        OperationFileText *page = &response->page.data.file_text;
        page->id = cmd->id;
        page->offset = start_offset;
        page->next = response->feedback.page_next;
        page->size = used - body_start;
        memcpy(page->text, out + body_start, page->size);
    }
    snprintf(out + used, size - used, "\r\nEND TEXT NEXT %lu\r\n",
             (unsigned long)response->feedback.page_next);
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

void vault_bridge_transfer(IdentityProvider identity, uint32_t user, uint32_t epoch,
                           const char *line, unsigned protocol, BoardResult *response) {
    char *out = response->text;
    size_t size = sizeof(response->text);
    Principal principal = {0};
    if (!resolve_principal(identity, user, epoch, &principal, response)) {
        return;
    }
    static const char *const protocols[] = {"LINE",  "ZMODEM", "XMODEM",     "YMODEM",   "YMODEM-G",
                                            "MLINK", "TEXT",   "XMODEM-SUM", "XMODEM-1K"};
    if (protocol >= sizeof(protocols) / sizeof(protocols[0])) {
        protocol = 0;
    }
    if (downloads_command_result(store, &principal, line, protocols[protocol], out, size,
                                 &response->feedback.failed, &response->feedback.downloaded_file)) {
        return;
    }
    unsigned id = 0;
    int consumed = 0;
    /* A finish must be logged before publication. A new reservation is logged afterwards. */
    if (sscanf(line, "FILEFINISH %u%n", &id, &consumed) == 1 && !line[consumed]) {
        VaultResult logged = vault_upload_protocol(store, &principal, id, protocols[protocol]);
        if (logged != VAULT_OK) {
            response->feedback.failed = 1;
            snprintf(out, size, "ERR vault protocol log %s\r\n", vault_result_name(logged));
            return;
        }
    }
    response->feedback.failed = transfer_line_result(vault_transfer_backend(store), &principal,
                                                     line, out, size, &id) != VAULT_OK;
    if (id) {
        VaultResult logged = vault_upload_protocol(store, &principal, id, protocols[protocol]);
        if (logged != VAULT_OK) {
            response->feedback.failed = 1;
            snprintf(out, size, "ERR vault protocol log %s reservation %u\r\n",
                     vault_result_name(logged), id);
        }
    }
}

void vault_bridge_guard(int (*guard)(void *), void *context) {
    vault_set_guard(store, guard, context);
    downloads_guard(guard, context);
}

static void put_be32(unsigned char *bytes, uint32_t value) {
    for (int i = 3; i >= 0; i--) {
        bytes[i] = (unsigned char)value;
        value >>= 8;
    }
}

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

void vault_bridge_binary(IdentityProvider identity, const BoardRequest *input,
                         BoardResult *response) {
    Principal principal = {0};
    if (!resolve_principal(identity, input->user, input->user_epoch, &principal, response)) {
        return;
    }
    TransferBackend backend = vault_transfer_backend(store);
    TransferRequest request = {0};
    TransferReply reply = {0};
    request.operation = binary_operation(input->action);
    request.id = input->number;
    request.offset = input->cursor;
    if (input->scope < 0 || input->scope > VAULT_CHUNK) {
        vault_error(response, VAULT_INVALID);
        return;
    }
    request.count = (size_t)input->scope;
    memcpy(request.bytes, input->body, request.count);
    VaultResult result = backend.execute(backend.context, &principal, &request, &reply);
    if (result != VAULT_OK) {
        /* The binary protocol reports a limit as storage, unlike line commands. */
        vault_error(response, result == VAULT_LIMIT ? VAULT_STORAGE : result);
        return;
    }
    if (request.operation == TRANSFER_STATUS) {
        OPERATION_PAGE(response, UPLOAD, upload, reply.upload);
    } else if (request.operation == TRANSFER_CANCEL) {
        snprintf(response->text, sizeof(response->text), "UPLOAD CANCELLED %u\r\n", request.id);
    } else if (request.operation == TRANSFER_READ) {
        unsigned char *data = (unsigned char *)response->text;
        data[0] = 'D';
        put_be32(data + 1, input->number);
        put_be32(data + 5, input->cursor);
        memcpy(data + 9, reply.bytes, reply.count);
        response->binary_size = (unsigned)(9 + reply.count);
    } else {
        snprintf(response->text, sizeof(response->text), "RECEIVED %u %u\r\n", input->number,
                 reply.received);
    }
}
