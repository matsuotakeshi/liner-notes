#define _POSIX_C_SOURCE 200809L
#include "session_web_response.h"
#include "session_internal.h"
#include "app_limits.h"
#include "date_filter.h"
#include "member_fields.h"
#include "content_limits.h"
#include "chat.h"
#include "batch_core.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <openssl/crypto.h>

enum {
    VIEW_BASE_BYTES = 32768,
    VIEW_REPORT_BYTES = 98304,
    JSON_ESCAPE_BYTES = 6, /* A control byte becomes a six-byte Unicode escape. */
    PROFILE_REQUIRED_FIELDS = 7
};

/** The first formatting failure is sticky. Never enqueue a partial frame. */
typedef struct {
    char *text;
    size_t capacity;
    size_t used;
    int failed;
} ViewOutput;

static void append(ViewOutput *out, const char *format, ...) {
    if (out->failed) {
        return;
    }
    va_list args;
    va_start(args, format);
    int size = vsnprintf(out->text + out->used, out->capacity - out->used, format, args);
    va_end(args);
    if (size < 0 || (size_t)size >= out->capacity - out->used) {
        out->failed = 1;
    } else {
        out->used += (size_t)size;
    }
}

static void quoted(ViewOutput *out, const char *str, size_t size) {
    append(out, "\"");
    for (size_t i = 0; i < size && !out->failed; i++) {
        unsigned char ch = (unsigned char)str[i];
        if (ch == '"' || ch == '\\') {
            append(out, "\\%c", ch);
        } else if (ch < 32) {
            append(out, "\\u%04x", (unsigned)ch);
        } else if (out->used + 1 >= out->capacity) {
            out->failed = 1;
        } else {
            out->text[out->used++] = (char)ch;
        }
    }
    append(out, "\"");
}

static void string(ViewOutput *out, const char *str) {
    quoted(out, str, strlen(str));
}

/** On success the caller must finish the frame even if a later append fails. */
static int start_frame(ViewOutput *out, size_t capacity, const char *nonce, const char *text) {
    *out = (ViewOutput){.text = malloc(capacity), .capacity = capacity};
    if (!out->text) {
        return 0;
    }
    append(out, "CONNECTOR VIEW %s {\"text\":", nonce);
    string(out, text);
    append(out, ",\"data\":{");
    return 1;
}

/** Close data and the outer object. The queue consumes text synchronously. */
static void finish_frame(Session *s, ViewOutput *out) {
    append(out, "}}\r\n");
    if (out->failed) {
        session_abort(s);
    } else {
        session_impl_queue_text(s, out->text);
    }
    OPENSSL_cleanse(out->text, out->used);
    free(out->text);
}

static void count_text(ViewOutput *out, int known, uint32_t count) {
    if (known) {
        append(out, "\"%u\"", count);
    } else {
        append(out, "\"-\"");
    }
}

static void stamp_text(ViewOutput *out, uint64_t stamp) {
    char formatted[32] = "unknown";
    time_t time = (time_t)stamp;
    struct tm civil;
#ifdef _WIN32
    int valid = time && localtime_s(&civil, &time) == 0;
#else
    int valid = time && localtime_r(&time, &civil) != NULL;
#endif
    if (valid) {
        strftime(formatted, sizeof(formatted), date_pattern(), &civil);
    }
    string(out, formatted);
}

static void render_conference(ViewOutput *out, const ConferenceReply *page) {
    append(out, "\"conference\":{\"room\":%u,\"next\":%u,\"through\":%u,", page->room, page->next,
           page->position);
    if (page->action == CONFERENCE_LIST) {
        append(out, "\"rooms\":[");
        for (unsigned i = 0; i < page->count; i++) {
            const ConferenceRoom *room = &page->rows.rooms[i];
            append(out, "%s{\"id\":%u,\"title\":", i ? "," : "", room->id);
            string(out, room->title);
            append(out, "}");
        }
    } else {
        append(out, "\"lines\":[");
        for (unsigned i = 0; i < page->count; i++) {
            const ConferenceLine *line = &page->rows.lines[i];
            append(out, "%s{\"id\":%u,\"room\":%u,\"user\":%u,\"time\":", i ? "," : "", line->id,
                   line->room, line->user);
            stamp_text(out, line->time);
            append(out, ",\"name\":");
            string(out, line->name);
            append(out, ",\"text\":");
            string(out, line->text);
            append(out, "}");
        }
    }
    append(out, "]}");
}

/* Snapshot and paged reports have identical table objects. Only paged
 * reports also carry a cursor outside that object. */
static void table_header(ViewOutput *out, const char *title, const char *columns) {
    append(out, "\"report\":{\"kind\":\"table\",\"title\":\"%s\",\"columns\":[%s],\"rows\":[",
           title, columns);
}

static void begin_table(ViewOutput *out, uint32_t next, const char *title, const char *columns) {
    append(out, "\"next\":%u,", next);
    table_header(out, title, columns);
}

static void end_table(ViewOutput *out, uint32_t next) {
    append(out, "],\"next\":%u}", next);
}

static void render_members(ViewOutput *out, const MemberPage *page) {
    begin_table(out, page->next, "MEMBERS", "\"user\",\"login\",\"status\"");
    for (size_t i = 0; i < page->count; i++) {
        append(out, "%s[", i ? "," : "");
        const MemberSummary *r = &page->rows[i];
        append(out, "\"%u\",", r->id);
        string(out, r->name);
        append(out, ",");
        string(out, r->state == MEMBER_STATE_PENDING     ? "pending"
                    : r->state == MEMBER_STATE_SUSPENDED ? "suspended"
                                                         : "active");
        append(out, "]");
    }
    end_table(out, page->next);
}

static void render_article_audit(ViewOutput *out, const ArticleAuditPage *page) {
    begin_table(out, page->next, "AUDIT",
                "\"id\",\"date\",\"user\",\"login\",\"event\",\"target\",\"board\"");
    for (size_t i = 0; i < page->count; i++) {
        append(out, "%s[", i ? "," : "");
        const ArticleAuditRow *r = &page->rows[i];
        static const char *const actions[] = {"HIDE",   "RESTORE",   "WITHDRAW", "RETITLE",
                                              "AUTHOR", "CHAT_KICK", "SUSPEND",  "RESUME"};
        append(out, "\"%u\",", r->sequence);
        stamp_text(out, r->time);
        append(out, ",\"%u\",", r->actor);
        string(out, r->actor_name);
        append(out, ",");
        string(out,
               (unsigned)r->action < sizeof(actions) / sizeof(*actions) ? actions[r->action] : "?");
        append(out, ",\"%u\",\"%u\"", r->target, r->board);
        append(out, "]");
    }
    end_table(out, page->next);
}

static void render_file_audit(ViewOutput *out, const VaultQueryAudit *page) {
    begin_table(out, page->next, "FILEAUDIT",
                "\"id\",\"file\",\"date\",\"event\",\"user\",\"before\",\"after\"");
    for (size_t i = 0; i < page->count; i++) {
        append(out, "%s[", i ? "," : "");
        const VaultEvent *r = &page->rows[i];
        char action[] = {r->action, 0};
        append(out, "\"%u\",\"%u\",", r->sequence, r->file);
        stamp_text(out, r->at);
        append(out, ",");
        string(out, action);
        append(out, ",");
        string(out, r->actor);
        append(out, ",");
        string(out, r->before);
        append(out, ",");
        string(out, r->after);
        append(out, "]");
    }
    end_table(out, page->next);
}

static void render_download_history(ViewOutput *out, const DownloadHistory *page) {
    begin_table(out, (uint32_t)page->next, "FILEHISTORY",
                "\"id\",\"file\",\"user\",\"timestamp\",\"bytes\",\"protocol\"");
    for (size_t i = 0; i < page->count; i++) {
        append(out, "%s[", i ? "," : "");
        const DownloadHistoryRow *r = &page->rows[i];
        append(out, "\"%zu\",\"%u\",", r->sequence, r->file);
        string(out, r->subject);
        append(out, ",\"%llu\",\"%u\",", (unsigned long long)r->at, r->size);
        string(out, r->protocol);
        append(out, "]");
    }
    end_table(out, (uint32_t)page->next);
}

static void render_download_stats(ViewOutput *out, const DownloadStats *page) {
    begin_table(out, (uint32_t)page->next, "FILESTATS", "\"file\",\"downloads\"");
    for (size_t i = 0; i < page->count; i++) {
        append(out, "%s[", i ? "," : "");
        const DownloadCount *r = &page->rows[i];
        append(out, "\"%u\",\"%llu\"", r->file, (unsigned long long)r->count);
        append(out, "]");
    }
    end_table(out, (uint32_t)page->next);
}

static void render_mail_files(ViewOutput *out, const MailFilePage *page) {
    begin_table(out, page->next, "MAIL FILES", "\"file\",\"bytes\",\"name\",\"status\"");
    for (size_t i = 0; i < page->count; i++) {
        append(out, "%s[", i ? "," : "");
        const MailFileInfo *r = &page->rows[i];
        append(out, "\"%u\",\"%u\",", r->id, r->size);
        string(out, r->name);
        append(out, ",");
        string(out, r->active ? "active" : "ready");
        append(out, "]");
    }
    end_table(out, page->next);
}

static void render_boards(ViewOutput *out, const ArticleBoardsPage *page) {
    append(out, "\"next\":%u,\"boards\":[", page->next);
    for (size_t i = 0; i < page->count; i++) {
        append(out, "%s{", i ? "," : "");
        const ArticleBoardRow *r = &page->rows[i];
        append(out, "\"id\":\"%u\",\"parent\":\"%u\",\"depth\":\"%u\",\"write\":\"%s\",\"unread\":",
               r->id, r->parent, r->depth, r->writable ? "yes" : "no");
        count_text(out, r->unread_known, r->unread);
        append(out, ",\"title\":");
        string(out, r->title);
        append(out, "}");
    }
    append(out, "]");
}

static void render_notes(ViewOutput *out, const ArticleNotesPage *page) {
    append(out, "\"next\":%u,\"notes\":[", page->next);
    for (size_t i = 0; i < page->count; i++) {
        append(out, "%s{", i ? "," : "");
        const ArticleNoteRow *r = &page->rows[i];
        append(out,
               "\"id\":\"%u\",\"replies\":\"%u\",\"latest\":\"%u\",\"updated\":", r->summary.id,
               r->replies, r->latest);
        stamp_text(out, r->updated);
        append(out, ",\"unread\":");
        count_text(out, page->unread_known, r->unread);
        append(out, ",\"title\":");
        string(out, r->summary.title);
        append(out, "}");
    }
    append(out, "]");
}

static void render_article_summary(ViewOutput *out, const ArticleSummary *r) {
    append(out, "\"id\":\"%u\",\"board\":\"%u\",\"parent\":\"%u\",\"title\":", r->id, r->board,
           r->parent);
    string(out, r->title);
}

static void render_articles(ViewOutput *out, const ArticlePage *page) {
    append(out, "\"next\":%u,\"matches\":[", page->next);
    for (size_t i = 0; i < page->count; i++) {
        append(out, "%s{", i ? "," : "");
        render_article_summary(out, &page->rows[i]);
        append(out, "}");
    }
    append(out, "]");
}

static void render_unread(ViewOutput *out, const ArticleUnreadPage *page) {
    append(out, "\"next\":%u,\"matches\":[", page->next);
    for (size_t i = 0; i < page->count; i++) {
        append(out, "%s{", i ? "," : "");
        render_article_summary(out, &page->rows[i].summary);
        append(out, "}");
    }
    append(out, "]");
}

static void render_tree(ViewOutput *out, const ArticleTreePage *page) {
    append(out, "\"next\":%u,\"tree\":[", page->next);
    for (size_t i = 0; i < page->count; i++) {
        append(out, "%s{", i ? "," : "");
        const ArticleTreeRow *r = &page->rows[i];
        append(out, "\"id\":\"%u\",\"parent\":\"%u\",\"depth\":\"%u\",\"title\":", r->summary.id,
               r->summary.parent, r->depth);
        string(out, r->summary.title);
        append(out, "}");
    }
    append(out, "]");
}

static void render_mail(ViewOutput *out, const MailPage *page) {
    append(out, "\"next\":%u,\"mail\":[", page->next);
    for (size_t i = 0; i < page->count; i++) {
        append(out, "%s{", i ? "," : "");
        const MailSummary *r = &page->rows[i];
        append(out, "\"id\":\"%u\",\"read\":\"%d\",\"sender\":", r->id, r->read);
        string(out, r->from);
        append(out, ",\"recipient\":");
        string(out, r->to);
        append(out, ",\"title\":");
        string(out, r->title);
        append(out, "}");
    }
    append(out, "]");
}

static void render_profiles(ViewOutput *out, const MemberProfilePage *page) {
    append(out, "\"next\":%u,\"profiles\":[", page->next);
    for (size_t i = 0; i < page->count; i++) {
        append(out, "%s{", i ? "," : "");
        const MemberProfileRow *r = &page->rows[i];
        append(out, "\"id\":%u,\"login\":", r->user);
        string(out, r->name);
        append(out, ",\"handle\":");
        string(out, r->handle);
        append(out, "}");
    }
    append(out, "]");
}

static void render_gather(ViewOutput *out, const OperationGatherPage *page) {
    append(out, "\"next\":%u,\"gather\":[", page->next);
    for (size_t i = 0; i < page->count; i++) {
        append(out, "%s{", i ? "," : "");
        const ActivityGather *r = &page->rows[i];
        append(out, "\"id\":%u,\"date\":", r->sequence);
        stamp_text(out, r->time);
        append(out, ",\"author\":");
        string(out, r->name);
        append(out, ",\"handle\":");
        string(out, r->handle);
        append(out, ",\"body\":");
        string(out, r->body);
        append(out, "}");
    }
    append(out, "]");
}

static void render_file_children(ViewOutput *out, const VaultQueryChildren *page) {
    append(out, "\"next\":%u,\"file_boards\":[", page->next);
    for (size_t i = 0; i < page->count; i++) {
        append(out, "%s{", i ? "," : "");
        const VaultQueryChild *r = &page->rows[i];
        append(out, "\"path\":");
        string(out, r->name);
        append(out, ",\"title\":");
        string(out, *r->display ? r->display : r->name);
        append(out, "}");
    }
    append(out, "]");
}

static void render_file_boards(ViewOutput *out, const VaultQueryBoards *page) {
    append(out, "\"next\":%u,\"file_boards\":[", page->next);
    for (size_t i = 0; i < page->count; i++) {
        append(out, "%s{", i ? "," : "");
        const VaultBoard *r = &page->rows[i];
        append(out, "\"upload\":%s,\"path\":", r->can_upload ? "true" : "false");
        string(out, *r->name ? r->name : "-");
        append(out, ",\"title\":");
        string(out, *r->display ? r->display : *r->name ? r->name : "-");
        append(out, "}");
    }
    append(out, "]");
}

static void render_files(ViewOutput *out, const VaultQueryFiles *page) {
    append(out, "\"next\":%u,\"files\":[", page->next);
    for (size_t i = 0; i < page->count; i++) {
        append(out, "%s{", i ? "," : "");
        const VaultEntry *r = &page->rows[i];
        append(out,
               "\"id\":%u,\"size\":%u,\"attribute\":\"%s\",\"downloads\":%llu,\"name\":", r->id,
               r->size, r->ascii ? "ASCII" : "BINARY", (unsigned long long)page->downloads[i]);
        string(out, r->name);
        append(out, ",\"description\":");
        string(out, r->description);
        append(out, "}");
    }
    append(out, "]");
}

static void render_usertable(ViewOutput *out, const UserlogSessionPage *page_data) {
    begin_table(
        out, page_data->next, "USERTABLE",
        "\"connection\",\"user\",\"login_at\",\"logout_at\",\"seconds\",\"logins\",\"transport\"");
    for (unsigned i = 0; i < page_data->count; i++) {
        const UserlogSessionRow *row = &page_data->rows[i];
        append(out, "%s[\"%u\",\"%u\",\"%llu\",\"%llu\",\"%llu\",\"%llu\",", i ? "," : "",
               row->connection, row->user, (unsigned long long)row->login_at,
               (unsigned long long)row->logout_at, (unsigned long long)row->seconds,
               (unsigned long long)row->ordinal);
        string(out, row->transport);
        append(out, "]");
    }
    end_table(out, page_data->next);
}

static void render_userstats(ViewOutput *out, const UserlogReport *r) {
    table_header(out, "USERSTATS", "\"user\",\"logins\",\"seconds\",\"timestamp\"");
    append(out, "[\"%u\",\"%llu\",\"%llu\",\"%llu\"]", r->user, (unsigned long long)r->logins,
           (unsigned long long)r->seconds, (unsigned long long)r->last);
    end_table(out, 0);
}

static void render_userlog(ViewOutput *out, const UserlogReport *r) {
    begin_table(out, r->next, "USERLOG",
                "\"id\",\"connection\",\"user\",\"event\",\"timestamp\",\"seconds\"");
    for (unsigned i = 0; i < r->count; i++) {
        const UserlogRow *row = &r->rows[i];
        append(out, "%s[\"%u\",\"%u\",\"%u\",\"%c\",\"%llu\",\"%llu\"]", i ? "," : "", row->id,
               row->connection, row->user, row->kind, (unsigned long long)row->at,
               (unsigned long long)row->seconds);
    }
    end_table(out, r->next);
}

static void render_upload(ViewOutput *out, const VaultUpload *r) {
    const char *state = r->state == VAULT_UPLOAD_ACTIVE      ? "ACTIVE"
                        : r->state == VAULT_UPLOAD_COMMITTED ? "COMMITTED"
                                                             : "CANCELLED";
    char digest[65];
    vault_hex(r->sha256, digest);
    append(out,
           "\"upload\":{\"id\":%u,\"state\":\"%s\",\"received\":%u,\"size\":%u,\"sha256\":\"%s\"},"
           "\"report\":{\"kind\":\"fields\",\"title\":\"UPLOADSTATUS\",\"fields\":["
           "[\"file\",\"%u\"],[\"status\",\"%s\"],[\"received\",\"%u\"],[\"bytes\",\"%u\"],"
           "[\"sha256\",\"%s\"]]}",
           r->id, state, r->received, r->size, digest, r->id, state, r->received, r->size, digest);
}

static void render_file_text(ViewOutput *out, const OperationFileText *r) {
    append(out, "\"next\":%u,\"file_text\":{\"id\":%u,\"body\":", r->next, r->id);
    quoted(out, r->text, r->size);
    append(out, "}");
}

static void render_file_detail(ViewOutput *out, const VaultQueryDetail *r) {
    char digest[65];
    vault_hex(r->entry.sha256, digest);
    append(out,
           "\"report\":{\"kind\":\"fields\",\"title\":\"FILE\",\"fields\":["
           "[\"file\",\"%u\"],[\"bytes\",\"%u\"],[\"sha256\",",
           r->entry.id, r->entry.size);
    string(out, digest);
    append(out, "],[\"name\",");
    string(out, r->entry.name);
    append(out, "],[\"description\",");
    string(out, r->entry.description);
    append(out, "],[\"publisher\",");
    string(out, r->entry.publisher);
    append(out, "],[\"category\",");
    string(out, *r->entry.category ? r->entry.category : "-");
    append(out, "],[\"ASCII\",\"%s\"],[\"protocol\",", r->entry.ascii ? "ON" : "OFF");
    string(out, r->protocol);
    append(out, "]]}");
}

static void render_connections(ViewOutput *out, const OperationPage *page) {
    static const char *const modes[] = {"BBS",    "EDITOR", "CHAT", "AUTH",
                                        "BINARY", "ZMODEM", "DOOR"};
    append(out, "\"report\":{\"kind\":\"table\",\"title\":\"CONNECTIONS\",\"columns\":["
                "\"connection\",\"login\",\"state\",\"transport\",\"peer\",\"seconds\",\"idle\","
                "\"received\",\"sent\",\"queued\",\"columns\",\"rows\"],\"rows\":[");
    for (size_t i = 0; i < page->data.connections.count; i++) {
        const ConnectionSummary *r = &page->data.connections.rows[i];
        append(out, "%s[\"%lu\",", i ? "," : "", r->id);
        string(out, r->login);
        append(out, ",");
        string(out, (unsigned)r->mode < sizeof(modes) / sizeof(*modes) ? modes[r->mode] : "?");
        append(out, ",");
        string(out, r->telnet == 2 ? "SSH" : r->telnet ? "TELNET" : "RAW");
        append(out, ",");
        string(out, *r->peer ? r->peer : "unknown");
        append(out, ",\"%llu\",\"%llu\",\"%llu\",\"%llu\",\"%zu\",\"%u\",\"%u\"]",
               (unsigned long long)r->elapsed, (unsigned long long)r->idle,
               (unsigned long long)r->rx, (unsigned long long)r->tx, r->queued, r->columns,
               r->rows);
    }
    append(out, "],\"next\":0}");
}

static void render_preferences(ViewOutput *out, const MemberPreferences *r) {
    append(out, "\"report\":{\"kind\":\"fields\",\"title\":\"PREFS\",\"fields\":[");
    if (r->present) {
        append(out,
               "[\"language\",\"%s\"],[\"pager\",\"%s\"],[\"editor\",\"%s\"],"
               "[\"columns\",\"%u\"],[\"rows\",\"%u\"]",
               r->language ? "en" : "ja", r->pager ? "ON" : "OFF", r->editor ? "LINE" : "SOLID",
               r->columns, r->rows);
    } else {
        append(out, "[\"status\",\"NONE\"]");
    }
    append(out, "]}");
}

static void render_application(ViewOutput *out, const MemberApplication *r) {
    append(out,
           "\"report\":{\"kind\":\"fields\",\"title\":\"APPLICATION\",\"fields\":["
           "[\"user\",\"%u\"],[\"login\",",
           r->profile.user);
    string(out, r->profile.name);
    for (unsigned i = 0; i < PROFILE_FIELDS; i++) {
        append(out, "],[");
        string(out, profile_key(i));
        append(out, ",");
        string(out, member_profile_value(&r->profile, i));
    }
    const char *keys[] = {"FROMBBS", "SYSOPNOTE"};
    for (unsigned i = 0; i < 2; i++) {
        if (r->notes.present[i]) {
            append(out, "],[");
            string(out, keys[i]);
            append(out, ",");
            string(out, r->notes.values[i]);
        }
    }
    append(out, "]]}");
}

static void render_profile(ViewOutput *out, const MemberProfile *p) {
    append(out, "\"profile\":{\"id\":%u,\"login\":", p->user);
    string(out, p->name);
    append(out, ",\"fields\":{");
    for (unsigned i = 0; i < PROFILE_FIELDS; i++) {
        const char *value = member_profile_value(p, i);
        if (i >= PROFILE_REQUIRED_FIELDS && !*value) {
            continue;
        }
        if (i) {
            append(out, ",");
        }
        string(out, profile_key(i));
        append(out, ":");
        string(out, value);
    }
    append(out, "}}");
}

/* Keep the table-shaped reports together. Unknown pages expose no union fields. */
static void render_report_page(ViewOutput *out, const OperationPage *page) {
    switch (page->kind) {
    case OPERATION_PAGE_MEMBERS:
        render_members(out, &page->data.members);
        return;
    case OPERATION_PAGE_ARTICLE_AUDIT:
        render_article_audit(out, &page->data.article_audit);
        return;
    case OPERATION_PAGE_FILE_AUDIT:
        render_file_audit(out, &page->data.file_audit);
        return;
    case OPERATION_PAGE_DOWNLOAD_HISTORY:
        render_download_history(out, &page->data.download_history);
        return;
    case OPERATION_PAGE_DOWNLOAD_STATS:
        render_download_stats(out, &page->data.download_stats);
        return;
    case OPERATION_PAGE_MAIL_FILES:
        render_mail_files(out, &page->data.mail_files);
        return;
    case OPERATION_PAGE_USERTABLE:
        render_usertable(out, &page->data.usertable);
        return;
    case OPERATION_PAGE_USERLOG:
        render_userlog(out, &page->data.userlog);
        return;
    case OPERATION_PAGE_USERSTATS:
        render_userstats(out, &page->data.userlog);
        return;
    default:
        return;
    }
}

/** Only explicitly supported page kinds contribute fields to the data object. */
static void render_page(ViewOutput *out, const OperationPage *page) {
    switch (page->kind) {
    case OPERATION_PAGE_BOARDS:
        render_boards(out, &page->data.boards);
        return;
    case OPERATION_PAGE_NOTES:
        render_notes(out, &page->data.notes);
        return;
    case OPERATION_PAGE_ARTICLES:
        render_articles(out, &page->data.articles);
        return;
    case OPERATION_PAGE_UNREAD:
        render_unread(out, &page->data.unread);
        return;
    case OPERATION_PAGE_TREE:
        render_tree(out, &page->data.tree);
        return;
    case OPERATION_PAGE_MAIL:
        render_mail(out, &page->data.mail);
        return;
    case OPERATION_PAGE_PROFILES:
        render_profiles(out, &page->data.profiles);
        return;
    case OPERATION_PAGE_GATHER:
        render_gather(out, &page->data.gather);
        return;
    case OPERATION_PAGE_FILE_CHILDREN:
        render_file_children(out, &page->data.file_children);
        return;
    case OPERATION_PAGE_FILE_BOARDS:
        render_file_boards(out, &page->data.file_boards);
        return;
    case OPERATION_PAGE_FILES:
        render_files(out, &page->data.files);
        return;
    case OPERATION_PAGE_UPLOAD:
        render_upload(out, &page->data.upload);
        return;
    case OPERATION_PAGE_FILE_TEXT:
        render_file_text(out, &page->data.file_text);
        return;
    case OPERATION_PAGE_FILE_DETAIL:
        render_file_detail(out, &page->data.file_detail);
        return;
    case OPERATION_PAGE_CONNECTIONS:
        render_connections(out, page);
        return;
    case OPERATION_PAGE_PREFERENCES:
        render_preferences(out, &page->data.preferences);
        return;
    case OPERATION_PAGE_APPLICATION:
        render_application(out, &page->data.application);
        return;
    case OPERATION_PAGE_PROFILE:
        render_profile(out, &page->data.profile);
        return;
    case OPERATION_PAGE_CONFERENCE:
        render_conference(out, &page->data.conference);
        return;
    default:
        render_report_page(out, page);
        return;
    }
}

static void render_attachments(ViewOutput *out, const OperationContent *content) {
    append(out, ",\"attachments\":[");
    for (unsigned i = 0; i < content->file_count; i++) {
        const MailFileInfo *file = &content->files[i];
        append(out, "%s{\"id\":%u,\"size\":%u,\"name\":", i ? "," : "", file->id, file->size);
        string(out, file->name);
        append(out, "}");
    }
    append(out, "]");
}

static void render_content(ViewOutput *out, const OperationContent *r, const char *body) {
    if (r->kind == 1) {
        char meta[48];
        snprintf(meta, sizeof(meta), "AUTHOR %s", *r->author ? r->author : "guest");
        append(out, "\"article\":{\"id\":%u,\"parent\":%u,\"meta\":", r->id, r->parent);
        string(out, meta);
        append(out, ",\"author\":");
        string(out, *r->author ? r->author : "guest");
    } else {
        append(out, "\"message\":{\"id\":%u,\"parent\":%u,\"read\":%d,\"sender\":", r->id,
               r->parent, r->state);
        string(out, r->author);
        append(out, ",\"recipient\":");
        string(out, r->recipient_name);
        render_attachments(out, r);
    }
    append(out, ",\"title\":");
    string(out, r->title);
    append(out, ",\"body\":");
    quoted(out, body, r->size);
    append(out, "}");
}

void session_web_view_reply(Session *s, const char *nonce, const char *text, SessionResultView view,
                            const CheckTraversal *check) {
    size_t body = view.content ? view.content->size : 0;
    if (body > CONTENT_BODY) {
        session_abort(s);
        return;
    }
    size_t capacity = VIEW_BASE_BYTES + JSON_ESCAPE_BYTES * body;
    if (view.page && view.page->kind == OPERATION_PAGE_FILE_TEXT) {
        capacity += JSON_ESCAPE_BYTES * view.page->data.file_text.size;
    }
    if (view.page && view.page->kind == OPERATION_PAGE_CONNECTIONS) {
        capacity += VIEW_BASE_BYTES;
    }
    if (view.page && view.page->kind == OPERATION_PAGE_GATHER) {
        capacity += JSON_ESCAPE_BYTES * sizeof(view.page->data.gather);
    }
    if (view.page && view.page->kind == OPERATION_PAGE_APPLICATION) {
        capacity += JSON_ESCAPE_BYTES * sizeof(view.page->data.application);
    }
    int content =
        view.content && (view.content->kind == 2 || view.content->state == ARTICLE_VISIBLE);
    ViewOutput out;
    if (!start_frame(&out, capacity, nonce, content || view.page ? "" : text)) {
        session_abort(s);
        return;
    }
    /* A page may have no Web representation. Only emitted fields need a separator. */
    size_t data_start = out.used;
    if (content) {
        render_content(&out, view.content, view.body);
        if (view.sequence_next) {
            append(&out, ",\"next\":%u", view.sequence_next);
        }
    } else if (view.page) {
        render_page(&out, view.page);
    }
    if (check) {
        append(&out, "%s\"check\":{\"active\":%s,\"finished\":%s}",
               out.used != data_start ? "," : "", check->active ? "true" : "false",
               check->finished ? "true" : "false");
    }
    finish_frame(s, &out);
}

/** Session snapshots have no outer next field, unlike paginated reports. */
static int report_start(ViewOutput *out, const char *nonce, const char *title,
                        const char *columns) {
    if (!start_frame(out, VIEW_REPORT_BYTES, nonce, "")) {
        return 0;
    }
    table_header(out, title, columns);
    return 1;
}

static void report_end(Session *s, ViewOutput *out) {
    end_table(out, 0);
    finish_frame(s, out);
}

void session_web_batch_report(Session *s, const char *nonce) {
    const BatchSelection *batch = &rtbbs_const(s)->files.batch;
    ViewOutput out = {0};
    if (!report_start(&out, nonce, "BATCH", "\"file\",\"status\",\"copied\"")) {
        session_abort(s);
        return;
    }
    for (unsigned i = 0; i < batch->count; i++) {
        append(&out, "%s[\"%u\",\"%s\",\"%s\"]", i ? "," : "", batch->ids[i],
               batch->done[i] ? "DONE" : "PENDING", batch->copied[i] ? "DONE" : "PENDING");
    }
    report_end(s, &out);
}

void session_web_chat_report(Session *s, const char *nonce, const OperationResult *r,
                             int preferences) {
    ViewOutput out = {0};
    if (preferences) {
        if (!report_start(&out, nonce, "TALK", "\"setting\",\"value\"")) {
            session_abort(s);
            return;
        }
        append(&out, "[\"receive\",\"%s\"]", r->chat_preferences.deny ? "OFF" : "ON");
        for (unsigned i = 0;
             i < sizeof(r->chat_preferences.muted) / sizeof(*r->chat_preferences.muted); i++) {
            if (!r->chat_preferences.muted[i][0]) {
                continue;
            }
            append(&out, ",[\"muted\",");
            string(&out, r->chat_preferences.muted[i]);
            append(&out, "]");
        }
    } else {
        ChatPresence *presence = malloc(sizeof(*presence));
        if (!presence) {
            session_abort(s);
            return;
        }
        if (!chat_presence(s->core.id, s->core.user, r->chat_action == 'W', presence)) {
            free(presence);
            session_web_view_reply(s, nonce, "CHAT ERROR target\r\n",
                                   (SessionResultView){.status = SESSION_RESULT_FAILED}, NULL);
            return;
        }
        if (!report_start(&out, nonce, "ONLINE", "\"connection\",\"login\",\"name\",\"memo\"")) {
            free(presence);
            session_abort(s);
            return;
        }
        for (unsigned i = 0; i < presence->count; i++) {
            const ChatPresenceRow *row = &presence->rows[i];
            append(&out, "%s[\"%lu\",", i ? "," : "", row->connection);
            string(&out, row->login);
            append(&out, ",");
            string(&out, row->name);
            append(&out, ",");
            string(&out, row->memo);
            append(&out, "]");
        }
        free(presence);
    }
    report_end(s, &out);
}

void session_web_draft_report(Session *s, const char *nonce, const OperationResult *r) {
    size_t size = strlen(r->draft_body);
    if (size > CONTENT_BODY) {
        session_abort(s);
        return;
    }
    ViewOutput out;
    if (!start_frame(&out, VIEW_BASE_BYTES + JSON_ESCAPE_BYTES * size, nonce, "")) {
        session_abort(s);
        return;
    }
    append(&out, "\"draft\":{\"title\":");
    string(&out, r->draft_title);
    append(&out, ",\"body\":");
    quoted(&out, r->draft_body, size);
    render_attachments(&out, &r->content);
    append(&out, "}");
    finish_frame(s, &out);
}
