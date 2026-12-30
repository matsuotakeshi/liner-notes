#define _POSIX_C_SOURCE 200809L
#include "ui_format_internal.h"
#include "member_removal.h"
#include "display_line.h"
#include "ui.h"
#include "content_limits.h"
#include "menu.h"
#include <stdio.h>
#include <string.h>
#include <stdarg.h>

const char *ui_text(const Ui *u, MessageId id) {
    return message_text(u->language, id);
}

void ui_append(UiOutput *t, const char *format, ...) {
    va_list ap;
    va_start(ap, format);
    reply_vappend(&t->reply, format, ap);
    va_end(ap);
}

/* The terminal renderer consumes a complete catalog line. Standalone and
 * connector adapters retain their compiled compatibility presentation. */
int ui_render_reply(UiOutput *t, MessageId message, const UiReplyData *data) {
    if (!t->render) {
        return 0;
    }
    ReplyText *reply = &t->reply;
    if (!reply->failed) {
        char *dst = reply->text + reply->used;
        if (t->render(t->context, message, data, dst, reply->capacity - reply->used)) {
            reply->used += strlen(dst);
        } else {
            reply->failed = 1;
        }
    }
    return 1;
}

void ui_reply(UiOutput *t, const Ui *ui, MessageId message, uint32_t item, uint32_t related) {
    const char *stock = ui_text(ui, message);
    if (t->render && stock[0] == '\r') {
        ui_append(t, "\r\n");
    }
    if (ui_render_reply(t, message, &(UiReplyData){.item = item, .related = related})) {
        return;
    }
    /* This format always comes from the compiled compatibility catalog. */
    ui_append(t, stock, item, related);
    if (!strchr(stock, '\n')) {
        ui_append(t, "\r\n");
    }
}

void ui_guide(UiOutput *t, const Ui *ui, MessageId message) {
    if (!ui_render_reply(t, message, &(UiReplyData){0})) {
        ui_append(t, "%s", ui_text(ui, message));
    }
}

typedef struct {
    int admin_block;
    int legacy;
} MenuVisibility;

/* Explicit admin blocks depend on the caller's role. Old administrator
 * sections are replaced by role hints, even for an administrator. */
static int menu_line_visible(MenuVisibility *visibility, const char *p, int admin) {
    if (!strncmp(p, "[ADMIN]\r\n", 9) || !strncmp(p, "[ADMIN]\n", 8)) {
        visibility->admin_block = 1;
        return 0;
    }
    if (!strncmp(p, "[/ADMIN]", 8)) {
        visibility->admin_block = 0;
        return 0;
    }
    if (!strncmp(p, " [管理者用]", strlen(" [管理者用]")) || !strncmp(p, " [Administrators]", 17)) {
        visibility->legacy = 1;
    } else if (visibility->legacy && !strncmp(p, " [", 2)) {
        visibility->legacy = 0;
    }
    return !visibility->legacy && (!visibility->admin_block || admin);
}

/* A role hint must fit completely, including the final menu terminator. */
static int append_role_hints(char *text, size_t capacity, size_t *used, const char *hints) {
    size_t length = strlen(hints);
    if (length >= capacity - *used) {
        return 0;
    }
    memcpy(text + *used, hints, length);
    *used += length;
    return 1;
}

const char *ui_menu(const Ui *u, int admin, const char *role_hints) {
    const char *source = menu_text(u->language);
    if (!source) {
        return NULL;
    }
    static char text[16384];
    size_t used = 0;
    MenuVisibility visibility = {0};
    int placed = 0;
    for (const char *p = source; *p;) {
        const char *end = strchr(p, '\n');
        size_t n = end ? (size_t)(end + 1 - p) : strlen(p);
        if (!strncmp(p, "[ADMIN_MENU]", 12)) {
            if (!placed && !append_role_hints(text, sizeof(text), &used, role_hints)) {
                return NULL;
            }
            placed = 1;
        } else if (menu_line_visible(&visibility, p, admin) && used + n < sizeof(text)) {
            memcpy(text + used, p, n);
            used += n;
        }
        p += n;
    }
    if (!placed && !append_role_hints(text, sizeof(text), &used, role_hints)) {
        return NULL;
    }
    text[used] = 0;
    return text;
}

void ui_prompt(const Ui *u, uint32_t board, uint32_t article, const char *name, int editing,
               int password, char *out, size_t size) {
    if (password) {
        snprintf(out, size, "%s", ui_text(u, MSG_PROMPT_PASSWORD));
    } else if (u->input == UI_SEARCH_INPUT) {
        snprintf(out, size, "%s", ui_text(u, MSG_SEARCH_PROMPT));
    } else if (editing) {
        snprintf(out, size, "%s", ui_text(u, MSG_PROMPT_BODY));
    } else if (u->input == UI_LOGIN || u->input == UI_REGISTER) {
        snprintf(out, size, "%s", ui_text(u, MSG_PROMPT_NAME));
    } else if (u->input == UI_POST || u->input == UI_REPLY) {
        snprintf(out, size, ui_text(u, MSG_PROMPT_TITLE),
                 u->input == UI_REPLY ? ui_text(u, MSG_REPLY) : ui_text(u, MSG_NOTE));
    } else {
        snprintf(out, size, ui_text(u, MSG_PROMPT), name, board, u->board_title[0] ? " " : "",
                 u->board_title, article);
    }
}

static const struct {
    const char *wire;
    MessageId message;
} errors[] = {{"ERR this protocol transfers one file at a time", MSG_ERR_PROTOCOL_SINGLE},
              {"ERR body limit", MSG_ERR_BODY_QUOTA},
              {"ERR CHECK ARTICLES [HERE|SUBTREE|ALL]|MAIL|FILES [path]|NEXT|DONE|CANCEL",
               MSG_ERR_CHECK_SYNTAX},
              {"ERR application storage; account %s reserved", MSG_ERR_APPLICATION_STORAGE},
              {"ERR settings storage", MSG_ERR_SETTINGS_STORAGE},
              {"ERR conference login required", MSG_ERR_CONFERENCE_LOGIN},
              {"ERR conference session expired", MSG_ERR_CONFERENCE_EXPIRED},
              {"ERR conference access denied", MSG_ERR_CONFERENCE_DENIED},
              {"ERR conference invalid input", MSG_ERR_CONFERENCE_INPUT},
              {"ERR conference room or message unavailable", MSG_ERR_CONFERENCE_MISSING},
              {"ERR conference room exists", MSG_ERR_CONFERENCE_EXISTS},
              {"ERR conference storage", MSG_ERR_CONFERENCE_STORAGE},
              {"ERR LINECONF syntax; HELP LINECONF", MSG_ERR_CONFERENCE_SYNTAX},
              {"ERR conference unavailable", MSG_ERR_CONFERENCE_UNAVAILABLE},
              {"ERR profile permission or value", MSG_ERR_PROFILE_VALUE},
              {"ERR file copy", MSG_ERR_COMMAND},
              {"ERR file number", MSG_ERR_COMMAND},
              {"ERR memo", MSG_ERR_COMMAND},
              {"ERR profile administrator required", MSG_ERR_ADMIN},
              {"ERR profile search permission", MSG_ERR_ADMIN},
              {"ERR profile field", MSG_ERR_PROFILE_FIELD},
              {"ERR command or transfer unavailable", MSG_ERR_TRANSFER_UNAVAILABLE},
              {"ERR finish CHECK NEXT first", MSG_ERR_CHECK_UNFINISHED},
              {"ERR no further CHECK page", MSG_ERR_CHECK_NO_NEXT},
              {"ERR relative distance", MSG_ERR_RELATIVE_DISTANCE},
              {"ERR application values", MSG_ERR_APPLICATION_VALUES},
              {"ERR application value", MSG_ERR_APPLICATION_VALUE},
              {"ERR CHECK ARTICLES|MAIL|FILES|NEXT|DONE|CANCEL", MSG_ERR_CHECK_SYNTAX},
              {"ERR catalog storage", MSG_ERR_CATALOG},
              {"ERR catalog syntax", MSG_ERR_CATALOG_SYNTAX},
              {"ERR userlog storage", MSG_ERR_USERLOG},
              {"ERR userlog disabled", MSG_ERR_FEATURE_DISABLED},
              {"ERR download ticket", MSG_ERR_DOWNLOAD_TICKET},
              {"ERR download report unavailable", MSG_ERR_DOWNLOAD_REPORT},
              {"ERR no board", MSG_ERR_BOARD},
              {"ERR activity storage", MSG_ERR_ACTIVITY},
              {"ERR no connection", MSG_ERR_CONNECTION},
              {"ERR connection report", MSG_ERR_CONNECTION_REPORT},
              {"ERR game unavailable", MSG_ERR_GAME},
              {"ERR game busy", MSG_ERR_GAME_BUSY},
              {"ERR SYSOP unavailable", MSG_ERR_SYSOP},
              {"ERR mail storage or limit", MSG_ERR_SYSOP_MAIL},
              {"ERR legacy board capacity; compact to RTBOARD4 first", MSG_ERR_LEGACY_CAPACITY},
              {"ERR registration closed", MSG_ERR_REGISTRATION_CLOSED},
              {"ERR feature disabled", MSG_ERR_FEATURE_DISABLED},
              {"ERR board not empty", MSG_ERR_BOARD_NOT_EMPTY},
              {"ERR move target", MSG_ERR_MOVE_TARGET},
              {"ERR board policy storage", MSG_ERR_BOARD_POLICY},
              {"ERR board access storage", MSG_ERR_BOARD_ACCESS},
              {"ERR board info limit", MSG_ERR_BOARD_INFO_LIMIT},
              {"ERR rights syntax", MSG_ERR_RIGHTS},
              {"ERR article owner", MSG_ERR_OWNER},
              {"ERR article withdrawn", MSG_ERR_WITHDRAWN},
              {"ERR imported article; use HIDE for local moderation", MSG_ERR_IMPORTED},
              {"ERR extras storage", MSG_ERR_EXTRAS},
              {"ERR find syntax", MSG_ERR_FIND},
              {"ERR extended syntax", MSG_ERR_EXTENDED},
              {"ERR profile unavailable", MSG_ERR_PROFILE},
              {"ERR profile text", MSG_ERR_PROFILE_TEXT},
              {"ERR password change", MSG_ERR_PASSWORD_CHANGE},
              {"ERR password mismatch", MSG_ERR_PASSWORD_MISMATCH},
              {"ERR password unchanged", MSG_ERR_PASSWORD_UNCHANGED},
              {"ERR member storage unavailable", MSG_ERR_MEMBER_STORAGE},
              {"ERR member state", MSG_ERR_MEMBER_STATE},
              {"ERR article storage", MSG_ERR_STORAGE},
              {"ERR draft conflict", MSG_ERR_DRAFT_CONFLICT},
              {"ERR draft revision", MSG_ERR_DRAFT_REVISION},
              {"ERR no undo", MSG_ERR_NO_UNDO},
              {"ERR connector editor state", MSG_ERR_CONNECTOR_EDITOR_STATE},
              {"ERR connector busy", MSG_ERR_CONNECTOR_BUSY},
              {"ERR connector view syntax", MSG_ERR_CONNECTOR_VIEW_SYNTAX},
              {"ERR connector check syntax", MSG_ERR_CHECK_SYNTAX},
              {"ERR connector update syntax", MSG_ERR_CONNECTOR_UPDATE_SYNTAX},
              {"ERR link denied", MSG_ERR_LINK_DENIED},
              {"ERR link posting denied", MSG_ERR_LINK_DENIED},
              {"ERR link syntax", MSG_ERR_LINK_SYNTAX},
              {"ERR link identity", MSG_ERR_LINK_SYNTAX},
              {"ERR link revision", MSG_ERR_LINK_SYNTAX},
              {"ERR link action", MSG_ERR_LINK_SYNTAX},
              {"ERR link title", MSG_ERR_LINK_SYNTAX},
              {"ERR link missing predecessor", MSG_ERR_LINK_PREDECESSOR},
              {"ERR link article unavailable", MSG_ERR_LINK_PREDECESSOR},
              {"ERR link parent unavailable", MSG_ERR_LINK_PREDECESSOR},
              {"ERR link storage; restart inspection required", MSG_ERR_LINK_STORAGE},
              {"ERR draft line", MSG_ERR_DRAFT_LINE},
              {"ERR preferences", MSG_ERR_PREFS},
              {"ERR pager size", MSG_ERR_PAGER_SIZE},
              {"ERR search query", MSG_ERR_SEARCH_QUERY},
              {"ERR search cursor", MSG_ERR_SEARCH_CURSOR},
              {"ERR login required", MSG_ERR_LOGIN},
              {"ERR board unavailable", MSG_ERR_BOARD},
              {"ERR posting denied", MSG_ERR_POST},
              {"ERR no article", MSG_ERR_ARTICLE},
              {"ERR no parent", MSG_ERR_PARENT},
              {"ERR no current article", MSG_ERR_CURRENT},
              {"ERR no neighbour", MSG_ERR_NEIGHBOUR},
              {"ERR authentication", MSG_ERR_AUTH},
              {"ERR logout first", MSG_ERR_LOGOUT},
              {"ERR try later", MSG_ERR_LATER},
              {"ERR username", MSG_ERR_NAME},
              {"ERR password 8..128 bytes", MSG_ERR_PASSWORD},
              {"ERR title 1..80 bytes, no controls", MSG_ERR_TITLE},
              {"ERR empty body", MSG_ERR_EMPTY},
              {"ERR body limit 262144 bytes; cancel or finish", MSG_ERR_BODY},
              {"ERR control character", MSG_ERR_CONTROL},
              {"ERR read-state storage", MSG_ERR_SEEN},
              {"ERR storage uncertain; restart inspection required", MSG_ERR_UNCERTAIN},
              {"ERR storage unavailable", MSG_ERR_STORAGE},
              {"ERR board busy", MSG_ERR_BUSY},
              {"ERR board full", MSG_ERR_FULL},
              {"ERR members disabled", MSG_ERR_MEMBERS},
              {"ERR no board", MSG_ERR_DISABLED},
              {"ERR tree cursor", MSG_ERR_CURSOR},
              {"ERR article number", MSG_ERR_NUMBER},
              {"ERR board number", MSG_ERR_BOARD_NUMBER},
              {"ERR tree syntax", MSG_ERR_TREE},
              {"ERR UI", MSG_ERR_UI_SELECTION},
              {"ERR command", MSG_ERR_COMMAND},
              {"ERR draft", MSG_ERR_DRAFT},
              {"ERR member posting needs RTBOARD3", MSG_ERR_V3},
              {"ERR multiple boards need RTBOARD4", MSG_ERR_V4},
              {"ERR reply syntax", MSG_ERR_REPLY},
              {"ERR WAIT 1..5000", MSG_ERR_WAIT},
              {"ERR admin required", MSG_ERR_ADMIN},
              {"ERR article hidden", MSG_ERR_HIDDEN},
              {"ERR moderation storage uncertain", MSG_ERR_MOD_UNCERTAIN},
              {"ERR moderation storage unavailable", MSG_ERR_MOD_STORAGE},
              {"ERR session revoked", MSG_ERR_REVOKED},
              {"ERR no member", MSG_ERR_MEMBER},
              {"ERR member number", MSG_ERR_MEMBER_NUMBER},
              {"ERR member not found", MSG_ERR_CHAT_MEMBER},
              {"ERR protected member", MSG_ERR_PROTECTED},
              {"ERR audit cursor", MSG_ERR_AUDIT_CURSOR},
              {"ERR audit filter", MSG_ERR_AUDIT_FILTER},
              {"ERR vault disabled", MSG_ERR_VAULT_DISABLED},
              {"ERR vault denied", MSG_ERR_VAULT_DENIED},
              {"ERR no file", MSG_ERR_NO_FILE},
              {"ERR vault busy", MSG_ERR_VAULT_BUSY},
              {"ERR vault syntax", MSG_ERR_VAULT_SYNTAX},
              {"ERR vault storage", MSG_ERR_VAULT_STORAGE},
              {"ERR vault log storage", MSG_ERR_VAULT_LOG_STORAGE},
              {"ERR binary negotiation", MSG_ERR_BINARY_NEGOTIATION},
              {"ERR vault client", MSG_ERR_VAULT_CLIENT},
              {"ERR vault limit", MSG_ERR_VAULT_LIMIT}};

static int format_error(UiOutput *t, const Ui *u, const char *p) {
    for (size_t i = 0; i < sizeof(errors) / sizeof(errors[0]); i++) {
        if (strcmp(p, errors[i].wire) && !(errors[i].message == MSG_ERR_APPLICATION_STORAGE &&
                                           !strncmp(p, "ERR application storage; account ",
                                                    strlen("ERR application storage; account ")))) {
            continue;
        }
        ui_append(t, "\r\n");
        if (!ui_render_reply(t, errors[i].message, &(UiReplyData){0})) {
            ui_append(t, "%s\r\n", ui_text(u, errors[i].message));
        }
        return 1;
    }
    return 0;
}

const char *ui_vault_action_label(const Ui *ui, char action) {
    switch (action) {
    case 'F':
        return ui_text(ui, MSG_VDELETE);
    case 'B':
        return ui_text(ui, MSG_VPOLICY);
    case 'E':
        return ui_text(ui, MSG_VEDIT);
    case 'S':
        return ui_text(ui, MSG_VRESTORE);
    case 'A':
        return ui_text(ui, MSG_VIMPORT);
    case 'C':
        return ui_text(ui, MSG_VCATEGORY);
    case 'R':
        return ui_text(ui, MSG_VRESERVE);
    case 'P':
        return ui_text(ui, MSG_VPUBLISH);
    case 'X':
        return ui_text(ui, MSG_VCANCEL);
    case 'Q':
        return "TRANSFER";
    default:
        return ui_text(ui, MSG_VHIDE);
    }
}

int ui_format(Ui *u, const char *wire, char *out, size_t size) {
    return ui_format_with_renderer(u, wire, out, size, NULL, NULL);
}

enum { UI_FIRST_LINE = 1024 };

/* Malformed recognized responses fail without appending the raw wire. */
static int invalid_response(UiOutput *t) {
    t->reply.failed = 1;
    return 1;
}

typedef struct {
    const char *line;
    MessageId message;
} FixedReply;

static const FixedReply *find_fixed_reply(const char *line, const FixedReply *group, size_t count) {
    for (size_t i = 0; i < count; i++) {
        if (!strcmp(line, group[i].line)) {
            return &group[i];
        }
    }
    return NULL;
}

/* Each group stays at its original dispatch point. A match consumes the
 * reply even if rendering fails. Prompts and state changes stay explicit. */
static int fixed_reply(const Ui *u, const char *first, UiOutput *t, const FixedReply *group,
                       size_t count) {
    const FixedReply *match = find_fixed_reply(first, group, count);
    if (!match) {
        return 0;
    }
    ui_reply(t, u, match->message, 0, 0);
    return 1;
}

static int format_notice(const Ui *u, const char *first, UiOutput *t) {
    if (!strncmp(first, "ERR ", 4)) {
        if (!format_error(t, u, first)) {
            ui_append(t, "\r\n%s\r\n", first);
        }
        return 1;
    }
    static const FixedReply notices[] = {
        {"CHECKPOINT SAVED", MSG_CHECKPOINT_SAVED},
        {"MAIL IMPORTED TO BUFFER", MSG_MAIL_BUFFER_IMPORTED},
        {"SIGOP GROUP SAVED", MSG_SIGOP_GROUP_SAVED},
        {"BOARD GROUP MOVED", MSG_BOARD_GROUP_MOVED},
    };
    return fixed_reply(u, first, t, notices, sizeof(notices) / sizeof(notices[0]));
}

static int format_service(const Ui *u, const char *first, const char *wire, UiOutput *t) {
    unsigned service_id;
    if (sscanf(first, "FILE DELETED %u", &service_id) == 1) {
        ui_reply(t, u, MSG_FILE_DELETED, service_id, 0);
        return 1;
    }
    if (sscanf(first, "DISCONNECTED %u", &service_id) == 1) {
        ui_reply(t, u, MSG_DISCONNECTED, service_id, 0);
        return 1;
    }
    if (sscanf(first, "SHUTDOWN SCHEDULED %u", &service_id) == 1) {
        ui_reply(t, u, MSG_STOP_SCHEDULED, service_id, 0);
        return 1;
    }
    if (!strcmp(first, "ANNOUNCE SENT")) {
        ui_reply(t, u, MSG_ANNOUNCE_SENT, 0, 0);
        return 1;
    }
    if (!strcmp(first, "SHUTDOWN CANCELLED")) {
        ui_reply(t, u, MSG_SHUTDOWN_CANCELLED, 0, 0);
        return 1;
    }
    if (!strcmp(first, "CONNECTIONS")) {
        ui_append(t, "%s", ui_text(u, MSG_CONNECTIONS_HEADER));
        const char *row = strstr(wire, "\r\n");
        while (row && *(row += 2)) {
            unsigned long id;
            char name[33], mode[20], protocol[16], peer[64];
            unsigned long long age, idle, rx, tx;
            size_t queued;
            unsigned cols, lines;
            if (sscanf(row, "CONNECTION %lu %32s %19s %15s %63s %llu %llu %llu %llu %zu %u %u", &id,
                       name, mode, protocol, peer, &age, &idle, &rx, &tx, &queued, &cols,
                       &lines) == 12) {
                ui_append(t, "%lu  %s  %s / %s  %s\r\n", id, name, protocol, mode, peer);
                ui_append(
                    t,
                    u->language == LANGUAGE_JA
                        ? "  接続 %llu秒 / 無入力 %llu秒 / 受信 %lluB / 送信 %lluB / 送信待ち %zuB / %ux%u\r\n"
                        : "  Connected %llus / idle %llus / RX %lluB / TX %lluB / queued %zuB / %ux%u\r\n",
                    age, idle, rx, tx, queued, cols, lines);
            }
            row = strstr(row, "\r\n");
        }
        ui_append(t, "%s", ui_text(u, MSG_CONNECTIONS_END));
        return 1;
    }
    return 0;
}

/** The legacy wire formatter also labels unknown kinds as deletions. */
static const char *removal_description(Language language, unsigned kind) {
    switch (kind) {
    case MEMBER_REJECT:
        return language == LANGUAGE_JA ? "申請を却下しました" : "application rejected";
    case MEMBER_DELETE_APPLICATION:
        return language == LANGUAGE_JA ? "申請を削除しました" : "application deleted";
    case MEMBER_RETIRE:
        return language == LANGUAGE_JA ? "退会しました" : "membership retired";
    default:
        return language == LANGUAGE_JA ? "削除しました" : "deleted";
    }
}

static int format_member(const Ui *u, const char *first, const char *wire, UiOutput *t) {
    unsigned removed_member, removed_kind;
    if (sscanf(first, "MEMBER REMOVED %u KIND %u", &removed_member, &removed_kind) == 2) {
        ui_append(t,
                  u->language == LANGUAGE_JA
                      ? "会員 #%u: %s。ID・ログイン名は再利用しません。\r\n"
                      : "Member #%u: %s. ID and login name remain reserved.\r\n",
                  removed_member, removal_description(u->language, removed_kind));
        return 1;
    }
    if (!strcmp(first, "APPLICATION SAVED")) {
        ui_reply(t, u, MSG_APPLICATION_SAVED, 0, 0);
        return 1;
    }
    unsigned rights_id, level;
    char groups[401], rights_status[16];
    if (sscanf(first, "RIGHTS %u LEVEL %u GROUPS %400s STATUS %15s", &rights_id, &level, groups,
               rights_status) == 4) {
        const char *state = !strcmp(rights_status, "pending")     ? ui_text(u, MSG_RIGHTS_PENDING)
                            : !strcmp(rights_status, "suspended") ? ui_text(u, MSG_RIGHTS_SUSPENDED)
                                                                  : ui_text(u, MSG_RIGHTS_ACTIVE);
        ui_append(t, ui_text(u, MSG_RIGHTS), rights_id, level, groups, state);
        return 1;
    }
    if (strcmp(first, "APPLICATIONS")) {
        return 0;
    }
    ui_append(t, "%s", ui_text(u, MSG_APPLICATIONS));
    const char *row = strstr(wire, "\r\n");
    while (row && *(row += 2)) {
        unsigned id;
        char name[33];
        if (sscanf(row, "APPLICATION %u %32s", &id, name) == 2) {
            ui_append(t, ui_text(u, MSG_APPLICATION_ROW), id, name);
        } else if (sscanf(row, "END NEXT %u", &id) == 1) {
            if (id) {
                ui_reply(t, u, MSG_APPLICATION_NEXT, id, 0);
            }
            break;
        }
        row = strstr(row, "\r\n");
    }
    return 1;
}

static int format_moderation(Ui *u, const char *first, UiOutput *t) {
    if (!strcmp(first, "NEXTBOARD NONE")) {
        ui_append(t, "%s", ui_text(u, MSG_NEXTBOARD_NONE));
        return 1;
    }
    unsigned id = 0, parent = 0;
    if (sscanf(first, "WITHDRAW CONFIRM %u", &id) == 1) {
        if (!ui_render_reply(t, MSG_WITHDRAW_CONFIRM, &(UiReplyData){.item = id})) {
            ui_append(t, ui_text(u, MSG_WITHDRAW_CONFIRM), id, id);
        }
        return 1;
    }
    if (sscanf(first, "WITHDRAW SAVED %u", &id) == 1) {
        ui_reply(t, u, MSG_WITHDRAW_SAVED, id, 0);
        return 1;
    }
    if (sscanf(first, "RETITLED %u", &id) == 1) {
        ui_reply(t, u, MSG_RETITLED, id, 0);
        return 1;
    }
    if (!strcmp(first, "SCAN END")) {
        ui_append(t, "%s", ui_text(u, MSG_SCAN_END));
        return 1;
    }
    if (sscanf(first, "WITHDRAWN %u PARENT %u", &id, &parent) == 2) {
        u->view = UI_ARTICLE;
        u->next = 0;
        ui_append(t, ui_text(u, MSG_WITHDRAWN), id, parent);
        return 1;
    }
    return 0;
}

/* Return a borrowed field start. A missing field differs from an empty value;
 * callers bound the value by its line ending or the declared byte count. */
static const char *reply_field(const char *wire, const char *key) {
    char prefix[32];
    int length = snprintf(prefix, sizeof(prefix), "\r\n%s ", key);
    if (length < 0 || (size_t)length >= sizeof(prefix)) {
        return NULL;
    }
    const char *match = strstr(wire, prefix);
    return match ? match + length : NULL;
}

static void append_profile_fields(const Ui *u, const char *wire, UiOutput *t) {
    static const struct {
        const char *key;
        MessageId label;
        const char *legacy_ja;
    } fields[] = {
        {.key = "LOCATION", .label = MSG_PROFILE_LOCATION},
        {.key = "OCCUPATION", .label = MSG_PROFILE_OCCUPATION},
        {.key = "INTERESTS", .label = MSG_PROFILE_INTERESTS},
        {.key = "WEBSITE", .label = MSG_PROFILE_WEBSITE},
        {.key = "CONTACT", .label = MSG_PROFILE_CONTACT},
        {.key = "MACHINE", .legacy_ja = "使用機種"},
        {.key = "BIRTHDAY", .legacy_ja = "誕生日"},
        {.key = "REALNAME", .legacy_ja = "氏名"},
        {.key = "KANA", .legacy_ja = "カナ氏名"},
        {.key = "ADDRESS", .legacy_ja = "住所"},
        {.key = "PHONE", .legacy_ja = "電話番号"},
    };
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        const char *value = reply_field(wire, fields[i].key);
        if (!value) {
            continue;
        }
        const char *label = fields[i].legacy_ja
                                ? (u->language == LANGUAGE_JA ? fields[i].legacy_ja : fields[i].key)
                                : ui_text(u, fields[i].label);
        ui_append(t, "%s: %.*s\r\n", label, (int)strcspn(value, "\r\n"), value);
    }
}

static const char *profile_field(const char *wire, const char *key) {
    const char *value = reply_field(wire, key);
    return value ? value : "";
}

/* INFO uses a trailing marker. Ignore incomplete bodies but retain the
 * heading, including an empty description when the field is missing. */
static void append_info_body(UiOutput *t, const char *description) {
    static const char end[] = "END INFO\r\n";
    const char *body = strstr(description, "\r\n");
    if (!body) {
        return;
    }
    body += 2;
    size_t length = strlen(body);
    size_t suffix = sizeof(end) - 1;
    if (length >= suffix && !strcmp(body + length - suffix, end)) {
        ui_append(t, "%.*s", (int)(length - suffix), body);
    }
}

/* PROFILEBODY instead declares a byte count and can have trailing data. */
static void append_profile_body(UiOutput *t, const char *wire) {
    const char *header = strstr(wire, "\r\nPROFILEBODY ");
    unsigned length;
    int offset = 0;
    if (!header || sscanf(header + 2, "PROFILEBODY %u\r\n%n", &length, &offset) != 1 || !offset) {
        return;
    }
    const char *body = header + 2 + offset;
    if (length <= strlen(body)) {
        ui_append(t, "%.*s", (int)length, body);
    }
}

static int format_profile(const Ui *u, const char *first, const char *wire, UiOutput *t) {
    unsigned id;
    int used = 0;
    if (!strcmp(first, "PROFILE SAVED")) {
        ui_reply(t, u, MSG_PROFILE_SAVED, 0, 0);
        return 1;
    }
    if (sscanf(first, "INFO %u %n", &id, &used) == 1 && used) {
        const char *desc = profile_field(wire, "DESCRIPTION");
        ui_append(t, ui_text(u, MSG_INFO), id, first + used, (int)strcspn(desc, "\r\n"), desc);
        append_info_body(t, desc);
        return 1;
    }
    used = 0;
    if (sscanf(first, "PROFILE %u %n", &id, &used) == 1 && used) {
        const char *handle = profile_field(wire, "HANDLE");
        const char *bio = profile_field(wire, "BIO");
        ui_append(t, ui_text(u, MSG_PROFILE), id, first + used, (int)strcspn(handle, "\r\n"),
                  handle, (int)strcspn(bio, "\r\n"), bio);
        append_profile_fields(u, wire, t);
        append_profile_body(t, wire);
        return 1;
    }
    return 0;
}

static int format_draft(const Ui *u, const char *first, const char *wire, UiOutput *t) {
    unsigned revision = 0;
    if (sscanf(first, "DRAFT STORED %u", &revision) == 1) {
        ui_reply(t, u, MSG_DRAFT_STORED, revision, 0);
        return 1;
    }
    static const FixedReply drafts[] = {
        {"DRAFT NONE", MSG_DRAFT_NONE},
        {"DRAFT RESUMED", MSG_DRAFT_RESUMED},
        {"DRAFT REMOVED", MSG_DRAFT_REMOVED},
    };
    if (fixed_reply(u, first, t, drafts, sizeof(drafts) / sizeof(drafts[0]))) {
        return 1;
    }
    unsigned draft_count = 0;
    if (sscanf(first, "DRAFT LINES %u", &draft_count) != 1) {
        return 0;
    }
    ui_reply(t, u, MSG_DRAFT_LINES, draft_count, 0);
    const char *p = strstr(wire, "\r\n");
    if (!p) {
        return invalid_response(t);
    }
    p += 2;
    while (*p) {
        DisplayLine line = display_line_span(p);
        size_t len = line.length;
        if (len == 9 && !strncmp(p, "END DRAFT", 9)) {
            break;
        }
        if (len >= 6 && !strncmp(p, "TITLE ", 6)) {
            char title[UI_FIRST_LINE];
            if (len - 6 >= sizeof(title)) {
                return invalid_response(t);
            }
            memcpy(title, p + 6, len - 6);
            title[len - 6] = 0;
            if (!ui_render_reply(t, MSG_DRAFT_TITLE, &(UiReplyData){.title = title})) {
                ui_append(t, ui_text(u, MSG_DRAFT_TITLE), (int)(len - 6), p + 6);
            }
        } else if (len >= 5 && !strncmp(p, "LINE ", 5)) {
            ui_append(t, "%.*s\r\n", (int)(len - 5), p + 5);
        }
        p += len + line.ending;
    }
    ui_guide(t, u, MSG_DRAFT_HINT);
    return 1;
}

/* Member details and paged member lists share the same status labels. */
int ui_format_member_row(const Ui *u, const char *row, UiOutput *t) {
    unsigned id;
    char author[33], status[16];
    if (sscanf(row, "MEMBER %u %32s %15s", &id, author, status) != 3) {
        return 0;
    }
    MessageId state = !strcmp(status, "pending")     ? MSG_RIGHTS_PENDING
                      : !strcmp(status, "suspended") ? MSG_MEMBER_SUSPENDED
                                                     : MSG_MEMBER_ACTIVE;
    ui_append(t, ui_text(u, MSG_MEMBER_ROW), id, author, ui_text(u, state));
    return 1;
}

typedef struct {
    const char *title, *body;
    size_t title_len, body_len;
} ArticleText;

/* Borrow slices of the response. BODY counts bytes and excludes any
 * trailing protocol data. Validate both slices before changing navigation. */
static int article_text(const char *wire, ArticleText *text) {
    const char *title = strstr(wire, "\r\nTITLE ");
    const char *body = strstr(wire, "\r\nBODY ");
    size_t length;
    if (!title || !body || sscanf(body, "\r\nBODY %zu", &length) != 1) {
        return 0;
    }
    body = strstr(body + 2, "\r\n");
    if (!body || length > CONTENT_BODY || strlen(body + 2) < length) {
        return 0;
    }
    title += 8;
    *text = (ArticleText){
        .title = title, .body = body + 2, .title_len = strcspn(title, "\r\n"), .body_len = length};
    return 1;
}

static int format_article(Ui *u, const char *first, const char *wire, UiOutput *t) {
    unsigned id = 0, parent;
    char author[33];
    if (sscanf(first, "HIDDEN %u PARENT %u", &id, &parent) == 2) {
        u->view = UI_ARTICLE;
        u->next = 0;
        ui_append(t, ui_text(u, MSG_HIDDEN_ARTICLE), id, parent);
        return 1;
    }
    int preview = sscanf(first, "PREVIEW PARENT %u AUTHOR %32s", &parent, author) == 2;
    if (!preview && sscanf(first, "ARTICLE %u PARENT %u AUTHOR %32s", &id, &parent, author) != 3) {
        return 0;
    }
    ArticleText text;
    char heading[UI_FIRST_LINE];
    if (!article_text(wire, &text) || (t->render && text.title_len >= sizeof(heading))) {
        return invalid_response(t);
    }
    if (!preview) {
        u->view = UI_ARTICLE;
        u->next = 0;
        if (strstr(first, " HIDDEN 1")) {
            ui_reply(t, u, MSG_INSPECT_HIDDEN, 0, 0);
        }
    }
    if (t->render) {
        memcpy(heading, text.title, text.title_len);
        heading[text.title_len] = 0;
        MessageId message = preview ? MSG_PREVIEW : MSG_ARTICLE;
        UiReplyData data = {.item = id, .related = parent, .title = heading, .author = author};
        ui_render_reply(t, message, &data);
        ui_append(t, "%.*s", (int)text.body_len, text.body);
        data.footer = 1;
        ui_render_reply(t, message, &data);
    } else if (preview) {
        ui_append(t, ui_text(u, MSG_PREVIEW), parent, author, (int)text.title_len, text.title,
                  (int)text.body_len, text.body);
    } else {
        ui_append(t, ui_text(u, MSG_ARTICLE), id, parent, author, (int)text.title_len, text.title,
                  (int)text.body_len, text.body);
    }
    return 1;
}

static int format_preferences(const Ui *u, const char *first, UiOutput *t) {
    char pref_action[16], pref_lang[3], pref_pager[4];
    if (!strcmp(first, "PREFS NONE")) {
        ui_reply(t, u, MSG_PREFS_NONE, 0, 0);
        return 1;
    }
    if (sscanf(first, "PREFS %15s %2s %3s", pref_action, pref_lang, pref_pager) == 3) {
        MessageId label = !strcmp(pref_action, "SAVED")    ? MSG_PREFS_SAVED
                          : !strcmp(pref_action, "LOADED") ? MSG_PREFS_LOADED
                                                           : MSG_PREFS_STORED;
        ui_append(t, ui_text(u, label), pref_lang, pref_pager);
        return 1;
    }
    return 0;
}

static int format_file(Ui *u, const char *first, const char *wire, UiOutput *t) {
    unsigned file_id, file_size;
    char file_hash[65];
    if (sscanf(first, "FILE EDITED %u", &file_id) == 1) {
        ui_reply(t, u, MSG_FILE_EDITED, file_id, 0);
        return 1;
    }
    if (sscanf(first, "FILE RESTORED %u", &file_id) == 1) {
        ui_reply(t, u, MSG_FILE_RESTORED, file_id, 0);
        return 1;
    }
    if (sscanf(first, "FILE CATEGORY %u", &file_id) == 1) {
        ui_reply(t, u, MSG_FILE_CATEGORY_SET, file_id, 0);
        return 1;
    }
    if (sscanf(first, "FILE HIDDEN %u", &file_id) == 1) {
        ui_reply(t, u, MSG_FILE_HIDDEN, file_id, 0);
        return 1;
    }
    if (sscanf(first, "FILE %u %u %64s", &file_id, &file_size, file_hash) == 3) {
        const char *name = reply_field(wire, "NAME");
        const char *description = reply_field(wire, "DESCRIPTION");
        if (!name || !description) {
            return invalid_response(t);
        }
        if (u->view != UI_FILES) {
            u->view = UI_FILES;
            u->next = 0;
            u->file_mode = 0;
        }
        ui_append(t, ui_text(u, MSG_FILE_INFO), file_id, file_size, (int)strcspn(name, "\r\n"),
                  name, (int)strcspn(description, "\r\n"), description, file_hash);
        const char *category = reply_field(wire, "CATEGORY");
        if (category) {
            ui_append(t, ui_text(u, MSG_FILE_CATEGORY), (int)strcspn(category, "\r\n"), category);
        }
        const char *protocol = reply_field(wire, "PROTOCOL");
        if (protocol) {
            ui_append(t,
                      u->language == LANGUAGE_JA ? "登録時の方式: %.*s\r\n"
                                                 : "Registration protocol: %.*s\r\n",
                      (int)strcspn(protocol, "\r\n"), protocol);
        }
        return 1;
    }
    return 0;
}

static void return_home(Ui *u) {
    u->board_title[0] = 0;
    u->next = 0;
    u->view = UI_HOME;
}

/* These legacy password lines contain their own spacing. They bypass
 * the line renderer and must not acquire an extra newline. */
static int password_line(const Ui *u, const char *first, UiOutput *t) {
    static const FixedReply prompts[] = {
        {"CURRENT PASSWORD", MSG_CURRENT_PASSWORD},
        {"NEW PASSWORD", MSG_NEW_PASSWORD},
        {"CONFIRM PASSWORD", MSG_CONFIRM_PASSWORD},
        {"PASSWORD CHANGED", MSG_PASSWORD_CHANGED},
    };
    const FixedReply *match = find_fixed_reply(first, prompts, sizeof(prompts) / sizeof(*prompts));
    if (!match) {
        return 0;
    }
    ui_append(t, "%s", ui_text(u, match->message));
    return 1;
}

static int format_session(Ui *u, const char *first, UiOutput *t) {
    static const FixedReply pager[] = {
        {"PAGER ON", MSG_PAGER_ON},
        {"PAGER OFF", MSG_PAGER_OFF},
        {"PAGER SIZE SET", MSG_PAGER_SIZE},
    };
    unsigned id;
    int used = 0;
    if (sscanf(first, "BOARD %u %n", &id, &used) == 1 && used) {
        snprintf(u->board_title, sizeof(u->board_title), "%.80s", first + used);
        u->next = 0;
        if (!ui_render_reply(t, MSG_BOARD_SELECTED,
                             &(UiReplyData){.item = id, .title = u->board_title})) {
            ui_append(t, ui_text(u, MSG_BOARD_SELECTED), id, u->board_title);
        }
    } else if (!strncmp(first, "LOGGED IN ", 10)) {
        return_home(u);
        if (!ui_render_reply(t, MSG_LOGGED_IN, &(UiReplyData){.title = first + 10})) {
            ui_append(t, ui_text(u, MSG_LOGGED_IN), first + 10);
        }
    } else if (!strcmp(first, "LOGGED OUT")) {
        return_home(u);
        ui_reply(t, u, MSG_LOGGED_OUT, 0, 0);
    } else if (password_line(u, first, t) ||
               fixed_reply(u, first, t, pager, sizeof(pager) / sizeof(pager[0]))) {
        return 1;
    } else if (!strcmp(first, "PASSWORD")) {
        ui_append(t, ui_text(u, MSG_PASSWORD));
    } else if (!strcmp(first, "EDIT end with . or /CANCEL")) {
        ui_guide(t, u, MSG_EDIT);
    } else if (sscanf(first, "SAVED %u", &id) == 1) {
        u->next = 0;
        u->view = UI_ARTICLE;
        ui_reply(t, u, MSG_SAVED, id, 0);
    } else if (sscanf(first, "SEEN %u", &id) == 1) {
        ui_reply(t, u, MSG_SEEN, id, 0);
    } else if (sscanf(first, "UNSEEN %u", &id) == 1) {
        ui_reply(t, u, MSG_UNSEEN, id, 0);
    } else if (!strcmp(first, "NO UNREAD")) {
        ui_append(t, ui_text(u, MSG_NO_UNREAD));
    } else {
        return 0;
    }
    return 1;
}

static void format_status(const Ui *u, const char *first, const char *wire, UiOutput *t) {
    unsigned id;
    char author[33];
    static const FixedReply edits[] = {
        {"DRAFT LINE INSERTED", MSG_DRAFT_INSERTED},
        {"DRAFT UNDONE", MSG_DRAFT_UNDONE},
        {"DRAFT TITLE CHANGED", MSG_DRAFT_TITLE_CHANGED},
        {"DRAFT LINE REPLACED", MSG_DRAFT_REPLACED},
        {"DRAFT LINE DELETED", MSG_DRAFT_DELETED},
        {"PREVIEW CLOSED", MSG_PREVIEW_CLOSED},
    };
    static const FixedReply states[] = {
        {"ROLE member", MSG_ROLE_MEMBER},
        {"ROLE guest", MSG_ROLE_GUEST},
        {"WAITING", MSG_WAITING},
        {"AWAKE", MSG_AWAKE},
    };
    if (fixed_reply(u, first, t, edits, sizeof(edits) / sizeof(edits[0]))) {
        return;
    }
    if (!strcmp(first, "CANCELLED")) {
        ui_append(t, ui_text(u, MSG_CANCELLED));
    } else if (!strcmp(first, "BYE")) {
        ui_reply(t, u, MSG_BYE, 0, 0);
    } else if (sscanf(first, "ACCOUNT %u %32s", &id, author) == 2) {
        ui_append(t, ui_text(u, MSG_ACCOUNT), id, author);
    } else if (sscanf(first, "HIDDEN SAVED %u", &id) == 1) {
        ui_reply(t, u, MSG_HIDE_SAVED, id, 0);
    } else if (sscanf(first, "SUSPENDED %u", &id) == 1) {
        ui_reply(t, u, MSG_SUSPENDED, id, 0);
    } else if (sscanf(first, "RESUMED %u", &id) == 1) {
        ui_reply(t, u, MSG_RESUMED, id, 0);
    } else if (sscanf(first, "RESTORED %u", &id) == 1) {
        ui_reply(t, u, MSG_RESTORED, id, 0);
    } else if (!strcmp(first, "ROLE admin")) {
        ui_guide(t, u, MSG_ROLE_ADMIN);
    } else if (!fixed_reply(u, first, t, states, sizeof(states) / sizeof(states[0]))) {
        ui_append(t, "%s", wire);
    }
}

/* First match wins. Recognition and output success are independent:
 * a short buffer or rejected renderer must not invoke another handler. */
int ui_format_with_renderer(Ui *u, const char *wire, char *out, size_t size, UiReplyRenderer render,
                            void *context) {
    UiOutput t = {.reply = {.text = out, .capacity = size}, .render = render, .context = context};
    if (!size) {
        return 0;
    }
    out[0] = 0;
    char first[UI_FIRST_LINE];
    size_t n = strcspn(wire, "\r\n");
    if (n >= sizeof(first)) {
        n = sizeof(first) - 1;
    }
    memcpy(first, wire, n);
    first[n] = 0;
    if (format_notice(u, first, &t) || ui_format_report(u, wire, &t) ||
        format_service(u, first, wire, &t) || format_member(u, first, wire, &t) ||
        format_moderation(u, first, &t) || format_profile(u, first, wire, &t) ||
        format_draft(u, first, wire, &t) || ui_format_member_row(u, first, &t) ||
        format_article(u, first, wire, &t) || format_preferences(u, first, &t) ||
        format_file(u, first, wire, &t) || ui_format_list(u, first, wire, &t) ||
        format_session(u, first, &t)) {
        return !t.reply.failed;
    }
    format_status(u, first, wire, &t);
    return !t.reply.failed;
}
