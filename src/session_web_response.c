#define _POSIX_C_SOURCE 200809L
#include "session_web_response.h"
#include "connection_labels.h"
#include "session_internal.h"
#include "app_limits.h"
#include "date_display.h"
#include "date_filter.h"
#include "member_fields.h"
#include "content_limits.h"
#include "chat.h"
#include "batch_core.h"
#include "reply_text.h"
#include "upload_status.h"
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

static void quoted(ReplyText *out, const char *str, size_t size) {
    reply_append(out, "\"");
    for (size_t i = 0; i < size && !out->failed; i++) {
        unsigned char ch = (unsigned char)str[i];
        if (ch == '"' || ch == '\\') {
            reply_append(out, "\\%c", ch);
        } else if (ch < 32) {
            reply_append(out, "\\u%04x", (unsigned)ch);
        } else if (out->used + 1 >= out->capacity) {
            out->failed = 1;
        } else {
            out->text[out->used++] = (char)ch;
        }
    }
    reply_append(out, "\"");
}

static void string(ReplyText *out, const char *str) {
    quoted(out, str, strlen(str));
}

/** On success the caller must finish the frame even if a later append fails. */
static int start_frame(ReplyText *out, size_t capacity, const char *nonce, const char *text) {
    *out = (ReplyText){.text = malloc(capacity), .capacity = capacity};
    if (!out->text) {
        return 0;
    }
    reply_append(out, "CONNECTOR VIEW %s {\"text\":", nonce);
    string(out, text);
    reply_append(out, ",\"data\":{");
    return 1;
}

/** Close data and the outer object. The queue consumes text synchronously. */
static void finish_frame(Session *s, ReplyText *out) {
    reply_append(out, "}}\r\n");
    if (out->failed) {
        session_abort(s);
    } else {
        session_impl_queue_text(s, out->text);
    }
    OPENSSL_cleanse(out->text, out->used);
    free(out->text);
}

static void count_text(ReplyText *out, int known, uint32_t count) {
    if (known) {
        reply_append(out, "\"%u\"", count);
    } else {
        reply_append(out, "\"-\"");
    }
}

static void stamp_text(ReplyText *out, uint64_t stamp) {
    char formatted[32] = "unknown";
    time_t time = (time_t)stamp;
    struct tm civil;
    if (time && date_display_civil(time, &civil)) {
        strftime(formatted, sizeof(formatted), date_pattern(), &civil);
    }
    string(out, formatted);
}

static void render_conference(ReplyText *out, const ConferenceReply *page) {
    reply_append(out, "\"conference\":{\"room\":%u,\"next\":%u,\"through\":%u,", page->room,
                 page->next, page->position);
    if (page->action == CONFERENCE_LIST) {
        reply_append(out, "\"rooms\":[");
        for (unsigned i = 0; i < page->count; i++) {
            const ConferenceRoom *room = &page->rows.rooms[i];
            reply_append(out, "%s{\"id\":%u,\"title\":", i ? "," : "", room->id);
            string(out, room->title);
            reply_append(out, "}");
        }
    } else {
        reply_append(out, "\"lines\":[");
        for (unsigned i = 0; i < page->count; i++) {
            const ConferenceLine *line = &page->rows.lines[i];
            reply_append(out, "%s{\"id\":%u,\"room\":%u,\"user\":%u,\"time\":", i ? "," : "",
                         line->id, line->room, line->user);
            stamp_text(out, line->time);
            reply_append(out, ",\"name\":");
            string(out, line->name);
            reply_append(out, ",\"text\":");
            string(out, line->text);
            reply_append(out, "}");
        }
    }
    reply_append(out, "]}");
}

/* Snapshot and paged reports have identical table objects. Only paged
 * reports also carry a cursor outside that object. */
static void table_header(ReplyText *out, const char *title, const char *columns) {
    reply_append(out, "\"report\":{\"kind\":\"table\",\"title\":\"%s\",\"columns\":[%s],\"rows\":[",
                 title, columns);
}

static void begin_table(ReplyText *out, uint32_t next, const char *title, const char *columns) {
    reply_append(out, "\"next\":%u,", next);
    table_header(out, title, columns);
}

static void end_table(ReplyText *out, uint32_t next) {
    reply_append(out, "],\"next\":%u}", next);
}

static void render_members(ReplyText *out, const MemberPage *page) {
    begin_table(out, page->next, "MEMBERS", "\"user\",\"login\",\"status\"");
    for (size_t i = 0; i < page->count; i++) {
        reply_append(out, "%s[", i ? "," : "");
        const MemberSummary *r = &page->rows[i];
        reply_append(out, "\"%u\",", r->id);
        string(out, r->name);
        reply_append(out, ",");
        string(out, r->state == MEMBER_STATE_PENDING     ? "pending"
                    : r->state == MEMBER_STATE_SUSPENDED ? "suspended"
                                                         : "active");
        reply_append(out, "]");
    }
    end_table(out, page->next);
}

static void render_article_audit(ReplyText *out, const ArticleAuditPage *page) {
    begin_table(out, page->next, "AUDIT",
                "\"id\",\"date\",\"user\",\"login\",\"event\",\"target\",\"board\"");
    for (size_t i = 0; i < page->count; i++) {
        reply_append(out, "%s[", i ? "," : "");
        const ArticleAuditRow *r = &page->rows[i];
        static const char *const actions[] = {"HIDE",   "RESTORE",   "WITHDRAW", "RETITLE",
                                              "AUTHOR", "CHAT_KICK", "SUSPEND",  "RESUME"};
        reply_append(out, "\"%u\",", r->sequence);
        stamp_text(out, r->time);
        reply_append(out, ",\"%u\",", r->actor);
        string(out, r->actor_name);
        reply_append(out, ",");
        string(out,
               (unsigned)r->action < sizeof(actions) / sizeof(*actions) ? actions[r->action] : "?");
        reply_append(out, ",\"%u\",\"%u\"", r->target, r->board);
        reply_append(out, "]");
    }
    end_table(out, page->next);
}

static void render_file_audit(ReplyText *out, const VaultQueryAudit *page) {
    begin_table(out, page->next, "FILEAUDIT",
                "\"id\",\"file\",\"date\",\"event\",\"user\",\"before\",\"after\"");
    for (size_t i = 0; i < page->count; i++) {
        reply_append(out, "%s[", i ? "," : "");
        const VaultEvent *r = &page->rows[i];
        char action[] = {r->action, 0};
        reply_append(out, "\"%u\",\"%u\",", r->sequence, r->file);
        stamp_text(out, r->at);
        reply_append(out, ",");
        string(out, action);
        reply_append(out, ",");
        string(out, r->actor);
        reply_append(out, ",");
        string(out, r->before);
        reply_append(out, ",");
        string(out, r->after);
        reply_append(out, "]");
    }
    end_table(out, page->next);
}

static void render_download_history(ReplyText *out, const DownloadHistory *page) {
    begin_table(out, (uint32_t)page->next, "FILEHISTORY",
                "\"id\",\"file\",\"user\",\"timestamp\",\"bytes\",\"protocol\"");
    for (size_t i = 0; i < page->count; i++) {
        reply_append(out, "%s[", i ? "," : "");
        const DownloadHistoryRow *r = &page->rows[i];
        reply_append(out, "\"%zu\",\"%u\",", r->sequence, r->file);
        string(out, r->subject);
        reply_append(out, ",\"%llu\",\"%u\",", (unsigned long long)r->at, r->size);
        string(out, r->protocol);
        reply_append(out, "]");
    }
    end_table(out, (uint32_t)page->next);
}

static void render_download_stats(ReplyText *out, const DownloadStats *page) {
    begin_table(out, (uint32_t)page->next, "FILESTATS", "\"file\",\"downloads\"");
    for (size_t i = 0; i < page->count; i++) {
        reply_append(out, "%s[", i ? "," : "");
        const DownloadCount *r = &page->rows[i];
        reply_append(out, "\"%u\",\"%llu\"", r->file, (unsigned long long)r->count);
        reply_append(out, "]");
    }
    end_table(out, (uint32_t)page->next);
}

static void render_mail_files(ReplyText *out, const MailFilePage *page) {
    begin_table(out, page->next, "MAIL FILES", "\"file\",\"bytes\",\"name\",\"status\"");
    for (size_t i = 0; i < page->count; i++) {
        reply_append(out, "%s[", i ? "," : "");
        const MailFileInfo *r = &page->rows[i];
        reply_append(out, "\"%u\",\"%u\",", r->id, r->size);
        string(out, r->name);
        reply_append(out, ",");
        string(out, r->active ? "active" : "ready");
        reply_append(out, "]");
    }
    end_table(out, page->next);
}

/* List names are fixed Web protocol keys, never supplied by a client. */
static void begin_list(ReplyText *out, uint32_t next, const char *name) {
    reply_append(out, "\"next\":%u,\"%s\":[", next, name);
}

static void render_boards(ReplyText *out, const ArticleBoardsPage *page) {
    begin_list(out, page->next, "boards");
    for (size_t i = 0; i < page->count; i++) {
        reply_append(out, "%s{", i ? "," : "");
        const ArticleBoardRow *r = &page->rows[i];
        reply_append(
            out,
            "\"id\":\"%u\",\"parent\":\"%u\",\"depth\":\"%u\",\"write\":\"%s\",\"unread\":", r->id,
            r->parent, r->depth, r->writable ? "yes" : "no");
        count_text(out, r->unread_known, r->unread);
        reply_append(out, ",\"title\":");
        string(out, r->title);
        reply_append(out, "}");
    }
    reply_append(out, "]");
}

static void render_notes(ReplyText *out, const ArticleNotesPage *page) {
    begin_list(out, page->next, "notes");
    for (size_t i = 0; i < page->count; i++) {
        reply_append(out, "%s{", i ? "," : "");
        const ArticleNoteRow *r = &page->rows[i];
        reply_append(out, "\"id\":\"%u\",\"replies\":\"%u\",\"latest\":\"%u\",\"updated\":",
                     r->summary.id, r->replies, r->latest);
        stamp_text(out, r->updated);
        reply_append(out, ",\"unread\":");
        count_text(out, page->unread_known, r->unread);
        reply_append(out, ",\"title\":");
        string(out, r->summary.title);
        reply_append(out, "}");
    }
    reply_append(out, "]");
}

static void render_article_summary(ReplyText *out, const ArticleSummary *r) {
    reply_append(out, "\"id\":\"%u\",\"board\":\"%u\",\"parent\":\"%u\",\"title\":", r->id,
                 r->board, r->parent);
    string(out, r->title);
}

static void render_articles(ReplyText *out, const ArticlePage *page) {
    begin_list(out, page->next, "matches");
    for (size_t i = 0; i < page->count; i++) {
        reply_append(out, "%s{", i ? "," : "");
        render_article_summary(out, &page->rows[i]);
        reply_append(out, "}");
    }
    reply_append(out, "]");
}

static void render_unread(ReplyText *out, const ArticleUnreadPage *page) {
    begin_list(out, page->next, "matches");
    for (size_t i = 0; i < page->count; i++) {
        reply_append(out, "%s{", i ? "," : "");
        render_article_summary(out, &page->rows[i].summary);
        reply_append(out, "}");
    }
    reply_append(out, "]");
}

static void render_tree(ReplyText *out, const ArticleTreePage *page) {
    begin_list(out, page->next, "tree");
    for (size_t i = 0; i < page->count; i++) {
        reply_append(out, "%s{", i ? "," : "");
        const ArticleTreeRow *r = &page->rows[i];
        reply_append(out,
                     "\"id\":\"%u\",\"parent\":\"%u\",\"depth\":\"%u\",\"title\":", r->summary.id,
                     r->summary.parent, r->depth);
        string(out, r->summary.title);
        reply_append(out, "}");
    }
    reply_append(out, "]");
}

static void render_mail(ReplyText *out, const MailPage *page) {
    begin_list(out, page->next, "mail");
    for (size_t i = 0; i < page->count; i++) {
        reply_append(out, "%s{", i ? "," : "");
        const MailSummary *r = &page->rows[i];
        reply_append(out, "\"id\":\"%u\",\"read\":\"%d\",\"sender\":", r->id, r->read);
        string(out, r->from);
        reply_append(out, ",\"recipient\":");
        string(out, r->to);
        reply_append(out, ",\"title\":");
        string(out, r->title);
        reply_append(out, "}");
    }
    reply_append(out, "]");
}

static void render_profiles(ReplyText *out, const MemberProfilePage *page) {
    begin_list(out, page->next, "profiles");
    for (size_t i = 0; i < page->count; i++) {
        reply_append(out, "%s{", i ? "," : "");
        const MemberProfileRow *r = &page->rows[i];
        reply_append(out, "\"id\":%u,\"login\":", r->user);
        string(out, r->name);
        reply_append(out, ",\"handle\":");
        string(out, r->handle);
        reply_append(out, "}");
    }
    reply_append(out, "]");
}

static void render_gather(ReplyText *out, const OperationGatherPage *page) {
    begin_list(out, page->next, "gather");
    for (size_t i = 0; i < page->count; i++) {
        reply_append(out, "%s{", i ? "," : "");
        const ActivityGather *r = &page->rows[i];
        reply_append(out, "\"id\":%u,\"date\":", r->sequence);
        stamp_text(out, r->time);
        reply_append(out, ",\"author\":");
        string(out, r->name);
        reply_append(out, ",\"handle\":");
        string(out, r->handle);
        reply_append(out, ",\"body\":");
        string(out, r->body);
        reply_append(out, "}");
    }
    reply_append(out, "]");
}

static void file_board_fields(ReplyText *out, const char *path, const char *display) {
    reply_append(out, "\"path\":");
    string(out, path);
    reply_append(out, ",\"title\":");
    string(out, *display ? display : path);
}

static void render_file_children(ReplyText *out, const VaultQueryChildren *page) {
    begin_list(out, page->next, "file_boards");
    for (size_t i = 0; i < page->count; i++) {
        reply_append(out, "%s{", i ? "," : "");
        const VaultQueryChild *r = &page->rows[i];
        file_board_fields(out, r->name, r->display);
        reply_append(out, "}");
    }
    reply_append(out, "]");
}

static void render_file_boards(ReplyText *out, const VaultQueryBoards *page) {
    begin_list(out, page->next, "file_boards");
    for (size_t i = 0; i < page->count; i++) {
        reply_append(out, "%s{", i ? "," : "");
        const VaultBoard *r = &page->rows[i];
        reply_append(out, "\"upload\":%s,", r->can_upload ? "true" : "false");
        file_board_fields(out, *r->name ? r->name : "-", r->display);
        reply_append(out, "}");
    }
    reply_append(out, "]");
}

static void render_files(ReplyText *out, const VaultQueryFiles *page) {
    begin_list(out, page->next, "files");
    for (size_t i = 0; i < page->count; i++) {
        reply_append(out, "%s{", i ? "," : "");
        const VaultEntry *r = &page->rows[i];
        reply_append(
            out, "\"id\":%u,\"size\":%u,\"attribute\":\"%s\",\"downloads\":%llu,\"name\":", r->id,
            r->size, r->ascii ? "ASCII" : "BINARY", (unsigned long long)page->downloads[i]);
        string(out, r->name);
        reply_append(out, ",\"description\":");
        string(out, r->description);
        reply_append(out, "}");
    }
    reply_append(out, "]");
}

static void render_usertable(ReplyText *out, const UserlogSessionPage *page_data) {
    begin_table(
        out, page_data->next, "USERTABLE",
        "\"connection\",\"user\",\"login_at\",\"logout_at\",\"seconds\",\"logins\",\"transport\"");
    for (unsigned i = 0; i < page_data->count; i++) {
        const UserlogSessionRow *row = &page_data->rows[i];
        reply_append(out, "%s[\"%u\",\"%u\",\"%llu\",\"%llu\",\"%llu\",\"%llu\",", i ? "," : "",
                     row->connection, row->user, (unsigned long long)row->login_at,
                     (unsigned long long)row->logout_at, (unsigned long long)row->seconds,
                     (unsigned long long)row->ordinal);
        string(out, row->transport);
        reply_append(out, "]");
    }
    end_table(out, page_data->next);
}

static void render_userstats(ReplyText *out, const UserlogReport *r) {
    table_header(out, "USERSTATS", "\"user\",\"logins\",\"seconds\",\"timestamp\"");
    reply_append(out, "[\"%u\",\"%llu\",\"%llu\",\"%llu\"]", r->user, (unsigned long long)r->logins,
                 (unsigned long long)r->seconds, (unsigned long long)r->last);
    end_table(out, 0);
}

static void render_userlog(ReplyText *out, const UserlogReport *r) {
    begin_table(out, r->next, "USERLOG",
                "\"id\",\"connection\",\"user\",\"event\",\"timestamp\",\"seconds\"");
    for (unsigned i = 0; i < r->count; i++) {
        const UserlogRow *row = &r->rows[i];
        reply_append(out, "%s[\"%u\",\"%u\",\"%u\",\"%c\",\"%llu\",\"%llu\"]", i ? "," : "",
                     row->id, row->connection, row->user, row->kind, (unsigned long long)row->at,
                     (unsigned long long)row->seconds);
    }
    end_table(out, r->next);
}

/** CONNECTOR VIEW field reports are ordered pairs of strings. Even numeric
 * values must remain quoted, unlike the typed upload object next to them. */
typedef struct {
    ReplyText *out;
    int has_rows;
} FieldReport;

static FieldReport begin_fields(ReplyText *out, const char *title) {
    reply_append(out, "\"report\":{\"kind\":\"fields\",\"title\":");
    string(out, title);
    reply_append(out, ",\"fields\":[");
    return (FieldReport){.out = out};
}

static void field_key(FieldReport *report, const char *key) {
    reply_append(report->out, "%s[", report->has_rows ? "," : "");
    report->has_rows = 1;
    string(report->out, key);
    reply_append(report->out, ",");
}

static void field_text(FieldReport *report, const char *key, const char *value) {
    field_key(report, key);
    string(report->out, value);
    reply_append(report->out, "]");
}

static void field_number(FieldReport *report, const char *key, uint32_t value) {
    field_key(report, key);
    reply_append(report->out, "\"%u\"]", value);
}

static void end_fields(FieldReport *report) {
    reply_append(report->out, "]}");
}

static void render_upload(ReplyText *out, const VaultUpload *r) {
    const char *state = upload_status_label(r->state);
    char digest[65];
    vault_hex(r->sha256, digest);
    reply_append(
        out,
        "\"upload\":{\"id\":%u,\"state\":\"%s\",\"received\":%u,\"size\":%u,\"sha256\":\"%s\"},",
        r->id, state, r->received, r->size, digest);
    FieldReport report = begin_fields(out, "UPLOADSTATUS");
    field_number(&report, "file", r->id);
    field_text(&report, "status", state);
    field_number(&report, "received", r->received);
    field_number(&report, "bytes", r->size);
    field_text(&report, "sha256", digest);
    end_fields(&report);
}

static void render_file_text(ReplyText *out, const OperationFileText *r) {
    reply_append(out, "\"next\":%u,\"file_text\":{\"id\":%u,\"body\":", r->next, r->id);
    quoted(out, r->text, r->size);
    reply_append(out, "}");
}

static void render_file_detail(ReplyText *out, const VaultQueryDetail *r) {
    char digest[65];
    vault_hex(r->entry.sha256, digest);
    FieldReport report = begin_fields(out, "FILE");
    field_number(&report, "file", r->entry.id);
    field_number(&report, "bytes", r->entry.size);
    field_text(&report, "sha256", digest);
    field_text(&report, "name", r->entry.name);
    field_text(&report, "description", r->entry.description);
    field_text(&report, "publisher", r->entry.publisher);
    field_text(&report, "category", *r->entry.category ? r->entry.category : "-");
    field_text(&report, "ASCII", r->entry.ascii ? "ON" : "OFF");
    field_text(&report, "protocol", r->protocol);
    end_fields(&report);
}

static void render_connections(ReplyText *out, const OperationPage *page) {
    table_header(out, "CONNECTIONS",
                 "\"connection\",\"login\",\"state\",\"transport\",\"peer\",\"seconds\",\"idle\","
                 "\"received\",\"sent\",\"queued\",\"columns\",\"rows\"");
    for (size_t i = 0; i < page->data.connections.count; i++) {
        const ConnectionSummary *r = &page->data.connections.rows[i];
        reply_append(out, "%s[\"%lu\",", i ? "," : "", r->id);
        string(out, r->login);
        reply_append(out, ",");
        const char *mode = connection_mode_label(r);
        string(out, mode ? mode : "?");
        reply_append(out, ",");
        string(out, connection_transport_label(r));
        reply_append(out, ",");
        string(out, connection_peer_label(r));
        reply_append(out, ",\"%llu\",\"%llu\",\"%llu\",\"%llu\",\"%zu\",\"%u\",\"%u\"]",
                     (unsigned long long)r->elapsed, (unsigned long long)r->idle,
                     (unsigned long long)r->rx, (unsigned long long)r->tx, r->queued, r->columns,
                     r->rows);
    }
    end_table(out, 0);
}

static void render_preferences(ReplyText *out, const MemberPreferences *r) {
    FieldReport report = begin_fields(out, "PREFS");
    if (r->present) {
        field_text(&report, "language", r->language ? "en" : "ja");
        field_text(&report, "pager", r->pager ? "ON" : "OFF");
        field_text(&report, "editor", r->editor ? "LINE" : "SOLID");
        field_number(&report, "columns", r->columns);
        field_number(&report, "rows", r->rows);
    } else {
        field_text(&report, "status", "NONE");
    }
    end_fields(&report);
}

static void render_application(ReplyText *out, const MemberApplication *r) {
    FieldReport report = begin_fields(out, "APPLICATION");
    field_number(&report, "user", r->profile.user);
    field_text(&report, "login", r->profile.name);
    for (unsigned i = 0; i < PROFILE_FIELDS; i++) {
        field_text(&report, profile_key(i), member_profile_value(&r->profile, i));
    }
    const char *keys[] = {"FROMBBS", "SYSOPNOTE"};
    for (unsigned i = 0; i < sizeof(keys) / sizeof(*keys); i++) {
        if (r->notes.present[i]) {
            field_text(&report, keys[i], r->notes.values[i]);
        }
    }
    end_fields(&report);
}

static void render_profile(ReplyText *out, const MemberProfile *p) {
    reply_append(out, "\"profile\":{\"id\":%u,\"login\":", p->user);
    string(out, p->name);
    reply_append(out, ",\"fields\":{");
    for (unsigned i = 0; i < PROFILE_FIELDS; i++) {
        const char *value = member_profile_value(p, i);
        if (i >= PROFILE_REQUIRED_FIELDS && !*value) {
            continue;
        }
        if (i) {
            reply_append(out, ",");
        }
        string(out, profile_key(i));
        reply_append(out, ":");
        string(out, value);
    }
    reply_append(out, "}}");
}

/* Keep the table-shaped reports together. Unknown pages expose no union fields. */
static void render_report_page(ReplyText *out, const OperationPage *page) {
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
    case OPERATION_PAGE_CONNECTIONS:
        render_connections(out, page);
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
static void render_page(ReplyText *out, const OperationPage *page) {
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

static void render_attachments(ReplyText *out, const OperationContent *content) {
    reply_append(out, ",\"attachments\":[");
    for (unsigned i = 0; i < content->file_count; i++) {
        const MailFileInfo *file = &content->files[i];
        reply_append(out, "%s{\"id\":%u,\"size\":%u,\"name\":", i ? "," : "", file->id, file->size);
        string(out, file->name);
        reply_append(out, "}");
    }
    reply_append(out, "]");
}

static void render_content(ReplyText *out, const OperationContent *r, const char *body) {
    if (r->kind == 1) {
        char meta[48];
        snprintf(meta, sizeof(meta), "AUTHOR %s", *r->author ? r->author : "guest");
        reply_append(out, "\"article\":{\"id\":%u,\"parent\":%u,\"meta\":", r->id, r->parent);
        string(out, meta);
        reply_append(out, ",\"author\":");
        string(out, *r->author ? r->author : "guest");
    } else {
        reply_append(out, "\"message\":{\"id\":%u,\"parent\":%u,\"read\":%d,\"sender\":", r->id,
                     r->parent, r->state);
        string(out, r->author);
        reply_append(out, ",\"recipient\":");
        string(out, r->recipient_name);
        render_attachments(out, r);
    }
    reply_append(out, ",\"title\":");
    string(out, r->title);
    reply_append(out, ",\"body\":");
    quoted(out, body, r->size);
    reply_append(out, "}");
}

/* Reserve six bytes per possible escape, including for a concealed body.
 * An oversized body must abort the reply even if another field would win.
 * The vault bounds file text to the fixed OperationFileText buffer. */
static size_t view_capacity(size_t body, const OperationPage *page) {
    if (body > CONTENT_BODY) {
        return 0;
    }
    size_t base = VIEW_BASE_BYTES + JSON_ESCAPE_BYTES * body;
    if (!page) {
        return base;
    }
    switch (page->kind) {
    case OPERATION_PAGE_FILE_TEXT:
        return base + JSON_ESCAPE_BYTES * page->data.file_text.size;
    case OPERATION_PAGE_CONNECTIONS:
        return base + VIEW_BASE_BYTES;
    case OPERATION_PAGE_GATHER:
        return base + JSON_ESCAPE_BYTES * sizeof(page->data.gather);
    case OPERATION_PAGE_APPLICATION:
        return base + JSON_ESCAPE_BYTES * sizeof(page->data.application);
    default:
        return base;
    }
}

/* Mail state denotes read status. Only article state gates body display. */
static int show_content(const OperationContent *content) {
    return content && (content->kind == 2 || content->state == ARTICLE_VISIBLE);
}

static void render_view_data(ReplyText *out, const SessionResultView *view,
                             const CheckTraversal *check) {
    /* A page may have no Web representation. Only emitted fields need a separator. */
    size_t data_start = out->used;
    if (view->content) {
        render_content(out, view->content, view->body);
        if (view->sequence_next) {
            reply_append(out, ",\"next\":%u", view->sequence_next);
        }
    } else if (view->page) {
        render_page(out, view->page);
    }
    if (check) {
        reply_append(out, "%s\"check\":{\"active\":%s,\"finished\":%s}",
                     out->used != data_start ? "," : "", check->active ? "true" : "false",
                     check->finished ? "true" : "false");
    }
}

void session_web_view_reply(Session *s, const char *nonce, const char *text, SessionResultView view,
                            const CheckTraversal *check) {
    size_t capacity = view_capacity(view.content ? view.content->size : 0, view.page);
    if (!capacity) {
        session_abort(s);
        return;
    }
    /* Filter only the local view. Keep the borrowed result untouched. */
    if (!show_content(view.content)) {
        view.content = NULL;
        view.body = NULL;
    }
    ReplyText out;
    if (!start_frame(&out, capacity, nonce, view.content || view.page ? "" : text)) {
        session_abort(s);
        return;
    }
    render_view_data(&out, &view, check);
    finish_frame(s, &out);
}

/** Session snapshots have no outer next field, unlike paginated reports. */
static int report_start(ReplyText *out, const char *nonce, const char *title, const char *columns) {
    if (!start_frame(out, VIEW_REPORT_BYTES, nonce, "")) {
        return 0;
    }
    table_header(out, title, columns);
    return 1;
}

static void report_end(Session *s, ReplyText *out) {
    end_table(out, 0);
    finish_frame(s, out);
}

void session_web_batch_report(Session *s, const char *nonce) {
    const BatchSelection *batch = &rtbbs_const(s)->files.batch;
    ReplyText out = {0};
    if (!report_start(&out, nonce, "BATCH", "\"file\",\"status\",\"copied\"")) {
        session_abort(s);
        return;
    }
    for (unsigned i = 0; i < batch->count; i++) {
        reply_append(&out, "%s[\"%u\",\"%s\",\"%s\"]", i ? "," : "", batch->ids[i],
                     batch->done[i] ? "DONE" : "PENDING", batch->copied[i] ? "DONE" : "PENDING");
    }
    report_end(s, &out);
}

static void render_chat_settings(ReplyText *out, const ChatPreferences *preferences) {
    reply_append(out, "[\"receive\",\"%s\"]", preferences->deny ? "OFF" : "ON");
    for (unsigned i = 0;
         i < sizeof(preferences->muted) / sizeof(*preferences->muted); i++) {
        if (!preferences->muted[i][0]) {
            continue;
        }
        reply_append(out, ",[\"muted\",");
        string(out, preferences->muted[i]);
        reply_append(out, "]");
    }
}

static void render_presence(ReplyText *out, const ChatPresence *presence) {
    for (unsigned i = 0; i < presence->count; i++) {
        const ChatPresenceRow *row = &presence->rows[i];
        reply_append(out, "%s[\"%lu\",", i ? "," : "", row->connection);
        string(out, row->login);
        reply_append(out, ",");
        string(out, row->name);
        reply_append(out, ",");
        string(out, row->memo);
        reply_append(out, "]");
    }
}

void session_web_chat_report(Session *s, const char *nonce, const OperationResult *r,
                             int preferences) {
    ReplyText out = {0};
    if (preferences) {
        if (!report_start(&out, nonce, "TALK", "\"setting\",\"value\"")) {
            session_abort(s);
            return;
        }
        render_chat_settings(&out, &r->chat_preferences);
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
        render_presence(&out, presence);
        free(presence);
    }
    report_end(s, &out);
}

void session_web_draft_report(Session *s, const char *nonce, const OperationResult *r) {
    size_t size = strlen(r->draft_body);
    size_t capacity = view_capacity(size, NULL);
    ReplyText out;
    if (!capacity || !start_frame(&out, capacity, nonce, "")) {
        session_abort(s);
        return;
    }
    reply_append(&out, "\"draft\":{\"title\":");
    string(&out, r->draft_title);
    reply_append(&out, ",\"body\":");
    quoted(&out, r->draft_body, size);
    render_attachments(&out, &r->content);
    reply_append(&out, "}");
    finish_frame(s, &out);
}
