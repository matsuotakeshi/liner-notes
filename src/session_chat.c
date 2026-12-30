#define _POSIX_C_SOURCE 200809L
#include "editor_core.h"
#include "batch_protocol.h"
#include "list_navigation_protocol.h"
#include "traversal_protocol.h"
#include "editor_commands.h"
#include "editor_view.h"
#include "classic_input.h"
#include "terminal_pager.h"
#include "connector_protocol.h"
#include "runtime_limits.h"
#include "app_limits.h"
#include "session_internal.h"
#include "bounded_text.h"
#include "command_word.h"
#include "decimal_input.h"
#include "session_display.h"
#include "menu.h"
#include "chat.h"
#include "chat_preference_protocol.h"
#include "date_filter.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <openssl/crypto.h>

static void chat_notice(Session *s, DisplayScreen screen, const char *raw) {
    if (session_rtbbs_display_available(s)) {
        session_display_menu_or_notice(s, screen, NULL);
    } else {
        session_impl_queue_text(s, raw);
    }
}
static void chat_prompt(Session *s);
static void chat_error(Session *s, MessageId id, const char *raw);
static void talk_start(Session *s, unsigned long target, uint64_t generation);

typedef enum { REQUEST_ROOM, REQUEST_ONLINE, REQUEST_TALK, REQUEST_REPLY } ChatEntryRequest;
typedef enum { CHAT_NO_REPROMPT, CHAT_REPROMPT } ChatBusyPrompt;

static void chat_submit(Session *s, BoardRequest *request, ChatBusyPrompt on_busy) {
    request->op = '&';
    session_impl_submit(s, request);
    rtbbs(s)->conversation.chat_pending = s->core.pending;
    if (!s->core.pending && on_busy == CHAT_REPROMPT) {
        chat_prompt(s);
    }
}

/** A valid request can still be refused by a busy queue. The submit path
 * owns the busy response and the pending flag in that case. */
static int chat_contact(Session *s, char action, const char *text) {
    if (!bounded_text_line(text, action == 'M' ? CHAT_MEMO_BYTES : CHAT_TEXT)) {
        return 0;
    }
    BoardRequest q = {0};
    q.action = action;
    strcpy(q.body, text);
    chat_submit(s, &q, CHAT_NO_REPROMPT);
    return 1;
}

int session_impl_chat_memo(Session *s, const char *text) {
    return chat_contact(s, 'M', text);
}

/** Connection numbers use the native unsigned long range, not content ID limits. */
static int talk_number(const char *text, unsigned long *id) {
    uint64_t value;
    const char *end = decimal_prefix64(text, 1, ULONG_MAX, &value);
    if (!end || *end) {
        return 0;
    }
    *id = (unsigned long)value;
    return 1;
}

/** Bind a directly selected connection to its current generation. A missing
 * generation is passed to the normal target check, never treated as a public post. */
static int talk_address(const Session *s, BoardRequest *q, const char *target) {
    if (!talk_number(target, &q->chat_target)) {
        return 0;
    }
    q->chat_generation = chat_target_generation(s->core.id, q->chat_target);
    return 1;
}

/** Check membership before parsing a target. Replies reuse the recorded generation. */
static void chat_enter(Session *s, ChatEntryRequest entry, const char *target) {
    if (!board_feature_enabled("chat")) {
        session_impl_emit(s, "ERR feature disabled\r\n");
        return;
    }
    if (!s->core.user || (entry == REQUEST_ROOM && !s->core.member_mode)) {
        session_impl_emit(s, "ERR login required\r\n");
        return;
    }
    BoardRequest q = {0};
    q.action = 'V';
    if (entry == REQUEST_ROOM) {
        q.action = 'J';
    } else if (entry == REQUEST_ONLINE) {
        q.action = 'O';
    } else if (entry == REQUEST_REPLY) {
        const SessionConversation *chat = &rtbbs_const(s)->conversation;
        if (!chat->reply_target) {
            chat_error(s, MSG_TALK_INVALID, "CHAT ERROR target\r\n");
            return;
        }
        q.chat_target = chat->reply_target;
        q.chat_generation = chat->reply_generation;
    } else if (target && !talk_address(s, &q, target)) {
        session_impl_emit(s, "ERR command\r\n");
        return;
    }
    chat_submit(s, &q, CHAT_NO_REPROMPT);
}

int session_impl_conversation_command(Session *s, char *line) {
    const char *arg;
    if (command_exact_argument(line, "TALK", &arg)) {
        chat_enter(s, REQUEST_TALK, arg);
    } else if (!strcmp(line, "/REPLY")) {
        chat_enter(s, REQUEST_REPLY, NULL);
    } else if (!strcmp(line, "ONLINE")) {
        chat_enter(s, REQUEST_ONLINE, NULL);
    } else if (!strcmp(line, "CHAT")) {
        chat_enter(s, REQUEST_ROOM, NULL);
    } else if (command_exact_argument(line, "MEMO", &arg)) {
        if (!session_impl_chat_memo(s, arg ? arg : "")) {
            session_impl_emit(s, "ERR command\r\n");
        }
    } else if (command_exact_argument(line, "CALL", &arg)) {
        if (!chat_contact(s, 'C', arg ? arg : "SYSOP")) {
            session_impl_emit(s, "ERR command\r\n");
        }
    } else {
        return 0;
    }
    return 1;
}

static void talk_clear_target(SessionConversation *chat) {
    chat->talk_target = 0;
    chat->talk_select = 0;
    chat->talk_lost = 0;
}

/* Delivery and status may finish after a one-shot TALK has returned to the editor. */
static void conversation_prompt(Session *s) {
    if (rtbbs(s)->conversation.chatting) {
        chat_prompt(s);
    } else {
        session_impl_prompt(s);
    }
}

int session_impl_status_result(Session *s, const BoardResult *completion, uint64_t now) {
    (void)now;
    SessionConversation *chat = &rtbbs(s)->conversation;
    if (!chat->status_pending) {
        return 0;
    }
    chat->status_pending = 0;
    session_impl_emit(s, completion->text);
    conversation_prompt(s);
    return 1;
}

int session_chat_join_room(Session *s, const OperationResult *result) {
    return chat_join_config(s->core.id, s->core.user, result->chat_login, result->chat_name,
                            session_chat_event, s, &result->chat_preferences);
}

int session_chat_send(const Session *s, const OperationResult *result, uint64_t now) {
    /* Never resolve a private recipient again or fall back to public speech. */
    switch (result->chat_action) {
    case 'D':
        return chat_private_scoped(s->core.id, result->chat_target, result->chat_generation,
                                   result->text, now);
    case 'S':
        return chat_say(s->core.id, result->text, now);
    default:
        return 0;
    }
}

/* Called only after the private recipient accepted the message. */
static void finish_one_shot_talk(Session *s) {
    SessionConversation *chat = &rtbbs(s)->conversation;
    chat->talk_once = 0;
    talk_clear_target(chat);
    if (chat->talk_return_editor) {
        chat->talk_return_editor = 0;
        chat->outside_talk = 0;
        chat->chatting = 0;
    }
    conversation_prompt(s);
}

const char *session_impl_chat_delivery(Session *s, const OperationResult *r, uint64_t now,
                                       MessageId *message) {
    SessionConversation *chat = &rtbbs(s)->conversation;
    if (!chat->chatting) {
        *message = MSG_TALK_GONE;
        return "CHAT ERROR target\r\n";
    }
    const int direct = r->chat_action == 'D';
    const int status = session_chat_send(s, r, now);
    if (status > 0) {
        if (direct && chat->talk_once) {
            finish_one_shot_talk(s);
        }
        return NULL;
    }
    if (direct) {
        if (status == -3) {
            *message = MSG_TALK_REFUSED;
            return "CHAT ERROR refused\r\n";
        }
        if (status == -2) {
            chat->talk_lost = 1;
            *message = MSG_TALK_GONE;
            return "CHAT ERROR target\r\n";
        }
    } else if (status == -4) {
        *message = MSG_CHAT_STORAGE;
        return "CHAT ERROR storage\r\n";
    }
    *message = status < 0 ? MSG_CHAT_RATE : MSG_CHAT_INVALID;
    return status < 0 ? "CHAT ERROR rate\r\n" : "CHAT ERROR text\r\n";
}

static void chat_call_result(Session *s, const BoardResult *completion, uint64_t now) {
    int count = chat_call(s->core.id, completion->text, now);
    if (count < 0) {
        chat_notice(s, DISPLAY_GUIDE_RT_SYSOP_RATE, "CALL ERROR rate\r\n");
    } else if (session_rtbbs_display_available(s)) {
        session_display_menu_or_notice(s, DISPLAY_RT_CALL_RESULT,
                                       &(DisplayMenuView){.row_count = (unsigned)count});
    } else {
        char text[64];
        snprintf(text, sizeof(text), "CALL DELIVERED %u\r\n", (unsigned)count);
        session_impl_queue_text(s, text);
    }
    session_impl_prompt(s);
}

typedef enum { ENTER_CHAT_ROOM, ENTER_OUTSIDE_TALK } ConversationEntry;

static void begin_conversation(Session *s, ConversationEntry entry) {
    SessionRtbbsState *state = rtbbs(s);
    SessionConversation *chat = &state->conversation;
    talk_clear_target(chat);
    chat->chatting = 1;
    chat->outside_talk = entry == ENTER_OUTSIDE_TALK;
    chat->talk_select = chat->outside_talk;
    /* Outside TALK may still reply to the last private sender. */
    if (entry == ENTER_CHAT_ROOM) {
        chat->reply_target = 0;
    }
    session_impl_page_clear(s);
    state->reading.reader.active = 0;
}

static void talk_enter_outside(Session *s, const BoardResult *completion) {
    begin_conversation(s, ENTER_OUTSIDE_TALK);
    if (completion->chat_target) {
        talk_start(s, completion->chat_target, completion->chat_generation);
    } else {
        chat_prompt(s);
    }
}

static void chat_join_result(Session *s, const BoardResult *completion) {
    begin_conversation(s, ENTER_CHAT_ROOM);
    if (session_rtbbs_display_available(s)) {
        session_display_menu_or_notice(s, DISPLAY_CHAT_MENU, NULL);
    } else {
        session_impl_queue_text(s, rtbbs(s)->presentation.ui.enabled
                                       ? ui_text(&rtbbs(s)->presentation.ui, MSG_CHAT_ENTER)
                                       : "CHAT OPEN\r\n");
    }
    if (!session_chat_join_room(s, completion)) {
        rtbbs(s)->conversation.chatting = 0;
        chat_error(s, MSG_CHAT_FULL, "CHAT ERROR full\r\n");
        session_impl_prompt(s);
    }
}

static void chat_kick_result(Session *s, const BoardResult *completion) {
    if (session_rtbbs_display_available(s)) {
        const DisplayPeerView peer = {.login = completion->chat_login};
        const DisplayMenuView view = {.peer = &peer, .row_count = completion->chat_kick_count};
        session_display_menu_or_notice(s, DISPLAY_RT_KICK_RESULT, &view);
    } else {
        char text[256];
        snprintf(text, sizeof(text), "CHAT KICK %s %u\r\n", completion->chat_login,
                 completion->chat_kick_count);
        session_impl_queue_text(s, text);
    }
    chat_prompt(s);
}

static void talk_target_result(Session *s, const BoardResult *completion) {
    /* The connection number can be reused while the selection is pending. */
    if (!completion->chat_generation ||
        completion->chat_generation !=
            chat_target_generation(s->core.id, completion->chat_target)) {
        rtbbs(s)->conversation.talk_lost = 1;
        chat_error(s, MSG_TALK_INVALID, "CHAT ERROR target\r\n");
        return;
    }
    rtbbs(s)->conversation.talk_generation = completion->chat_generation;
    rtbbs(s)->conversation.talk_target = completion->chat_target;
    rtbbs(s)->conversation.talk_lost = 0;
    const DisplayMenuView view = {.talk_target = rtbbs(s)->conversation.talk_target};
    if (session_rtbbs_display_available(s)) {
        session_display_menu_or_notice(s, DISPLAY_TALK_OPEN, &view);
    } else {
        char text[64];
        snprintf(text, sizeof(text), "CHAT TALK OPEN %lu\r\n", view.talk_target);
        session_impl_queue_text(s, text);
    }
    chat_prompt(s);
}

static void chat_room_result(Session *s, const BoardResult *completion, uint64_t now) {
    switch (completion->chat_action) {
    case 'K':
        chat_kick_result(s, completion);
        break;
    case '!':
        session_impl_emit(s, completion->text);
        chat_prompt(s);
        break;
    case 'P':
        chat_settings(s->core.id);
        break;
    case 'E':
        chat_error(s, MSG_TALK_MUTE_ERROR, "CHAT ERROR mute\r\n");
        break;
    case 'T':
        talk_target_result(s, completion);
        break;
    case 'W':
        chat_who(s->core.id);
        break;
    case 'S':
    case 'D': {
        MessageId message;
        const char *error = session_impl_chat_delivery(s, completion, now, &message);
        if (error) {
            chat_error(s, message, error);
        }
        break;
    }
    default:
        break;
    }
}

int session_impl_chat_result(Session *s, const BoardResult *completion, uint64_t now) {
    SessionConversation *chat = &rtbbs(s)->conversation;
    if (!chat->chat_pending) {
        return 0;
    }
    chat->chat_pending = 0;
    switch (completion->chat_action) {
    case 0:
        if (chat->chatting) {
            chat->chatting = 0;
            chat_leave(s->core.id);
        }
        session_impl_emit(s, completion->text);
        session_impl_prompt(s);
        break;
    case 'M':
        if (chat_memo(s->core.id, completion->text)) {
            chat_notice(s, DISPLAY_GUIDE_RT_MEMO_SAVED, "MEMO SAVED\r\n");
        } else {
            session_impl_queue_text(s, "ERR command\r\n");
        }
        session_impl_prompt(s);
        break;
    case 'C':
        chat_call_result(s, completion, now);
        break;
    case 'V':
        talk_enter_outside(s, completion);
        break;
    case 'O':
        if (session_rtbbs_display_available(s)) {
            session_display_emit(s, DISPLAY_ONLINE_HEADING);
        }
        chat_online(s->core.id);
        break;
    case 'J':
        chat_join_result(s, completion);
        break;
    default:
        if (chat->chatting) {
            chat_room_result(s, completion, now);
        }
        break;
    }
    return 1;
}

static void chat_prompt(Session *s) {
    if (!rtbbs(s)->presentation.ui.enabled || !s->core.active) {
        return;
    }
    DisplayScreen screen = DISPLAY_CHAT_PROMPT;
    if (rtbbs(s)->conversation.talk_select) {
        screen = DISPLAY_TALK_SELECT;
    } else if (rtbbs(s)->conversation.talk_lost) {
        screen = DISPLAY_TALK_BLOCKED;
    } else if (rtbbs(s)->conversation.talk_target) {
        screen = DISPLAY_TALK_PROMPT;
    }
    const DisplayMenuView view = {
        .talk_target = screen == DISPLAY_TALK_PROMPT ? rtbbs(s)->conversation.talk_target : 0};
    char text[DISPLAY_OUTPUT_MAX];
    rtbbs(s)->conversation.chat_prompting = 1;
    if (session_display_render_menu(s, screen, &view, 0, text, sizeof(text))) {
        session_impl_queue_text(s, text);
    } else {
        session_display_unavailable(s);
    }
    rtbbs(s)->conversation.chat_prompting = 0;
}

/** A private notification outside chat cannot interrupt input. Reading alone
 * does not block it. Door and transfer traffic are excluded for every event. */
static int chat_private_busy(const Session *s) {
    unsigned mask = NOTICE_SECRET | NOTICE_EDITOR | NOTICE_BINARY | NOTICE_PENDING | NOTICE_PAGE |
                    NOTICE_INPUT | NOTICE_TIMER;
    return (session_rtbbs_notification_audience(s).blocked & mask) != 0;
}

/** Room departures can invalidate a private target even outside the room.
 * A disconnect is relevant only to that target, never to other participants. */
static int ignore_chat_event(const SessionConversation *chat, const ChatEvent *e) {
    int in_room = chat->chatting && !chat->outside_talk;
    switch (e->kind) {
    case 'X':
        return e->connection != chat->talk_target;
    case 'L':
        return !in_room && e->connection != chat->talk_target;
    case 'J':
    case 'S':
        return !in_room;
    default:
        return 0;
    }
}

static const char *chat_wire_kind(char kind) {
    switch (kind) {
    case 'C':
        return "SYSOP CALL";
    case 'I':
        return "PRIVATE FROM";
    case 'O':
        return "PRIVATE TO";
    case 'J':
        return "JOIN";
    case 'L':
    case 'X':
        return "LEAVE";
    case 'W':
        return "WHO";
    default:
        return "SAY";
    }
}

/** Preserve the line protocol when the RTBBS display is unavailable. */
static void chat_wire_event(const ChatEvent *e, char *text, size_t capacity) {
    if (e->kind == 'A') {
        snprintf(text, capacity, "CHAT RECEIVE %s\r\n", e->text);
    } else if (e->kind == 'M') {
        snprintf(text, capacity, "CHAT MUTED %s\r\n", e->login);
    } else if (e->kind == 'E') {
        snprintf(text, capacity, "CHAT END\r\n");
    } else {
        snprintf(text, capacity, "CHAT %s %lu %u %s\t%s\t%s\r\n", chat_wire_kind(e->kind),
                 e->connection, e->user, e->login, e->name, e->text);
    }
}

/* Recheck the current target after queueing output. */
static int talk_target_departed(const Session *s, const ChatEvent *e) {
    return (e->kind == 'L' || e->kind == 'X') &&
           e->connection == rtbbs_const(s)->conversation.talk_target;
}

static void chat_event_prompt(Session *s, const ChatEvent *e) {
    if (e->replay || (e->kind == 'O' && rtbbs(s)->conversation.talk_once)) {
        return;
    }
    if (rtbbs(s)->conversation.chatting) {
        chat_prompt(s);
        return;
    }
    rtbbs(s)->conversation.chat_prompting = 1;
    session_impl_prompt(s);
    rtbbs(s)->conversation.chat_prompting = 0;
}

int session_impl_chat_event(void *context, const ChatEvent *e) {
    Session *s = context;
    if (!session_core_live(&s->core) || !s->core.user || s->connection.zmodem ||
        s->connection.door) {
        return 0;
    }
    if (ignore_chat_event(&rtbbs_const(s)->conversation, e)) {
        return 1;
    }
    if ((e->kind == 'I' || e->kind == 'C') && !rtbbs(s)->conversation.chatting &&
        chat_private_busy(s)) {
        return 0;
    }
    char text[DISPLAY_OUTPUT_MAX];
    if (talk_target_departed(s, e)) {
        rtbbs(s)->conversation.talk_lost = 1;
    }
    if (session_rtbbs_display_available(s)) {
        if (!session_display_render_chat_event(s, e, text, sizeof(text))) {
            return 0;
        }
    } else {
        chat_wire_event(e, text, sizeof(text));
    }
    if (e->kind == 'I') {
        rtbbs(s)->conversation.reply_target = e->connection;
        rtbbs(s)->conversation.reply_generation = chat_target_generation(s->core.id, e->connection);
    }
    rtbbs(s)->conversation.chat_notice = 1;
    session_impl_queue_text(s, text);
    if (talk_target_departed(s, e)) {
        chat_notice(s, DISPLAY_GUIDE_RT_TALK_GONE, "CHAT TALK GONE\r\n");
    }
    chat_event_prompt(s, e);
    rtbbs(s)->conversation.chat_notice = 0;
    return s->core.active;
}

static void chat_error(Session *s, MessageId id, const char *raw) {
    DisplayScreen screen;
    switch (id) {
    case MSG_TALK_INVALID:
        screen = DISPLAY_GUIDE_RT_TALK_INVALID;
        break;
    case MSG_CHAT_FULL:
        screen = DISPLAY_GUIDE_RT_CHAT_FULL;
        break;
    case MSG_TALK_MUTE_ERROR:
        screen = DISPLAY_GUIDE_RT_TALK_MUTE_ERROR;
        break;
    case MSG_TALK_GONE:
        screen = DISPLAY_GUIDE_RT_TALK_GONE;
        break;
    case MSG_TALK_REFUSED:
        screen = DISPLAY_GUIDE_RT_TALK_REFUSED;
        break;
    case MSG_CHAT_STORAGE:
        screen = DISPLAY_GUIDE_RT_CHAT_STORAGE;
        break;
    case MSG_CHAT_RATE:
        screen = DISPLAY_GUIDE_RT_CHAT_RATE;
        break;
    case MSG_CHAT_COMMAND:
        screen = DISPLAY_GUIDE_RT_CHAT_COMMAND;
        break;
    default:
        screen = DISPLAY_GUIDE_RT_CHAT_INVALID;
        break;
    }
    chat_notice(s, screen, raw);
    chat_prompt(s);
}

static void talk_start(Session *s, unsigned long target, uint64_t generation) {
    BoardRequest q = {0};
    q.action = 'T';
    q.chat_target = target;
    q.chat_generation = generation;
    /* A failed selection must never turn subsequent private text into public text. */
    rtbbs(s)->conversation.talk_select = 0;
    rtbbs(s)->conversation.talk_lost = 1;
    chat_submit(s, &q, CHAT_REPROMPT);
}

static void chat_session_status(Session *s) {
    char out[320], stamp[80];
    time_t now = time(NULL);
    struct tm *local = localtime(&now);
    if (local) {
        strftime(stamp, sizeof(stamp), date_pattern(), local);
    } else {
        strcpy(stamp, "unknown");
    }
    snprintf(
        out, sizeof(out),
        "STATUS\r\nTIME %s\r\nCONNECTION %lu / SECONDS %llu / ONLINE %u\r\nMEMBER %u / LEVEL %u / BOARD %u\r\n",
        stamp, s->core.id,
        (unsigned long long)(s->core.now >= s->core.connected_at
                                 ? (s->core.now - s->core.connected_at) / 1000
                                 : 0),
        s->connection.io.online ? s->connection.io.online(s->connection.io.context) : 0,
        s->core.user, s->core.member_level, s->core.board);
    session_impl_queue_text(s, out);
    if (!s->core.user) {
        conversation_prompt(s);
        return;
    }
    BoardRequest q = {0};
    q.op = '!';
    q.action = 'V';
    session_impl_submit(s, &q);
    rtbbs(s)->conversation.status_pending = s->core.pending;
}

static void chat_memo_answer(Session *s, const char *line) {
    rtbbs(s)->conversation.memo_input = 0;
    if (!strcmp(line, "/CANCEL")) {
        session_impl_emit(s, "CANCELLED\r\n");
        chat_prompt(s);
        return;
    }
    if (!session_impl_chat_memo(s, line)) {
        chat_error(s, MSG_CHAT_INVALID, "CHAT ERROR text\r\n");
    }
}

static void chat_memo_prompt(Session *s) {
    rtbbs(s)->conversation.memo_input = 1;
    if (session_rtbbs_display_available(s)) {
        session_display_menu_or_notice(s, DISPLAY_RT_CHAT_MEMO_PROMPT, NULL);
    } else {
        session_impl_queue_text(s, rtbbs(s)->presentation.ui.language == LANGUAGE_JA
                                       ? "接続者メモ (80バイト以内): "
                                       : "Connection memo (up to 80 bytes): ");
    }
}

static void chat_control(Session *s, int action, const char *body, ChatBusyPrompt on_busy) {
    BoardRequest q = {0};
    q.action = action;
    snprintf(q.body, sizeof(q.body), "%s", body);
    chat_submit(s, &q, on_busy);
}

/** The editor remembers its return mode before validating the selected target. */
static void editor_talk(Session *s, const char *target, int once) {
    SessionConversation *chat = &rtbbs(s)->conversation;
    chat->talk_once = once;
    chat->talk_return_editor = once;
    if (!board_feature_enabled("chat")) {
        session_impl_emit(s, "ERR feature disabled\r\n");
        return;
    }
    BoardRequest q = {0};
    q.action = 'V';
    if (target && !talk_address(s, &q, target)) {
        session_impl_emit(s, "ERR command\r\n");
        return;
    }
    chat_submit(s, &q, CHAT_NO_REPROMPT);
}

int session_impl_editor_chat(Session *s, const char *line) {
    if (*line != '/') {
        return 0;
    }
    const char *arg;
    if (!strcmp(line, "/#") || !strcmp(line, "/STATUS")) {
        chat_session_status(s);
    } else if (command_exact_argument(line, "/TALK", &arg)) {
        editor_talk(s, arg, 0);
    } else if (command_exact_argument(line, "/T", &arg)) {
        editor_talk(s, arg, 1);
    } else if (command_exact_argument(line, "/MEMO", &arg) && arg) {
        if (!session_impl_chat_memo(s, arg)) {
            session_impl_emit(s, "ERR command\r\n");
        }
    } else if (!strcmp(line, "/CALL")) {
        chat_control(s, 'C', "SYSOP", CHAT_NO_REPROMPT);
    } else if (!strcmp(line, "/ONLINE") || !strcmp(line, "/W")) {
        chat_control(s, 'O', "", CHAT_NO_REPROMPT);
    } else {
        return 0;
    }
    return 1;
}

static void chat_close_notice(Session *s, DisplayScreen screen, MessageId message,
                              const char *raw) {
    const Ui *ui = &rtbbs_const(s)->presentation.ui;
    if (session_rtbbs_display_available(s)) {
        session_display_menu_or_notice(s, screen, NULL);
    } else {
        session_impl_queue_text(s, ui->enabled ? ui_text(ui, message) : raw);
    }
}

static void talk_close_outside(Session *s, int quit) {
    SessionConversation *chat = &rtbbs(s)->conversation;
    talk_clear_target(chat);
    chat->outside_talk = 0;
    chat->chatting = 0;
    chat->talk_once = 0;
    chat->talk_return_editor = 0;
    chat_close_notice(s, DISPLAY_TALK_OUTSIDE_END, MSG_TALK_OUTSIDE_END, "TALK CLOSED\r\n");
    if (quit) {
        session_rtbbs_command(s, "QUIT");
    } else {
        session_impl_prompt(s);
    }
}

static void chat_close_room(Session *s, int quit) {
    SessionConversation *chat = &rtbbs(s)->conversation;
    talk_clear_target(chat);
    chat->reply_target = 0;
    chat->chatting = 0;
    chat_leave(s->core.id);
    chat_close_notice(s, DISPLAY_CHAT_EXIT, MSG_CHAT_EXIT, "CHAT CLOSED\r\n");
    if (quit) {
        session_rtbbs_command(s, "QUIT");
        return;
    }
    if (rtbbs(s)->presentation.ui.enabled) {
        session_impl_show_menu(s, 1);
    }
    session_impl_prompt(s);
}

/* In the room, // closes a private conversation before it can leave the room. */
static int chat_exit_command(Session *s, const char *line) {
    SessionConversation *chat = &rtbbs(s)->conversation;
    int quit = !strcmp(line, "/QUIT");
    int slash = !strcmp(line, "//");
    int end = slash || !strcmp(line, "/END");
    int leave = slash || quit || !strcmp(line, "/LEAVE");
    if (chat->outside_talk && (end || leave || (!*line && chat->talk_select))) {
        talk_close_outside(s, quit);
    } else if (end && (chat->talk_target || chat->talk_select || chat->talk_lost)) {
        talk_clear_target(chat);
        chat_close_notice(s, DISPLAY_TALK_END, MSG_TALK_END, "CHAT TALK CLOSED\r\n");
        chat_prompt(s);
    } else if (leave) {
        chat_close_room(s, quit);
    } else {
        return 0;
    }
    return 1;
}

/** Only T/t inside the room starts a one-shot TALK. A bad inline target
 * blocks public speech without changing the previous return mode. */
static int talk_command(Session *s, const char *line) {
    SessionConversation *chat = &rtbbs(s)->conversation;
    if (!strcmp(line, "/REPLY")) {
        talk_start(s, chat->reply_target, chat->reply_generation);
        return 1;
    }
    const char *arg;
    int shortcut =
        command_exact_argument(line, "T", &arg) || command_exact_argument(line, "t", &arg);
    if (!shortcut && !command_exact_argument(line, "/TALK", &arg)) {
        return 0;
    }
    unsigned long target;
    if (arg && !talk_number(arg, &target)) {
        chat->talk_lost = 1;
        chat_error(s, MSG_TALK_INVALID, "CHAT ERROR target\r\n");
        return 1;
    }
    chat->talk_once = !chat->outside_talk && shortcut;
    if (arg) {
        talk_start(s, target, chat_target_generation(s->core.id, target));
    } else {
        chat->talk_select = 1;
        chat_prompt(s);
    }
    return 1;
}

static void chat_language(Session *s, const char *code) {
    Language language;
    if (!language_parse(code, &language)) {
        chat_error(s, MSG_CHAT_COMMAND, "CHAT ERROR command\r\n");
        return;
    }
    rtbbs(s)->presentation.ui.language = language;
    chat_prompt(s);
}

static void chat_send_text(Session *s, const char *line) {
    const SessionConversation *chat = &rtbbs_const(s)->conversation;
    if (chat->talk_lost || (chat->outside_talk && !chat->talk_target)) {
        chat_error(s, MSG_TALK_GONE, "CHAT ERROR target\r\n");
        return;
    }
    const char *text = line;
    if (*line == '/' && (!command_exact_argument(line, "/SAY", &text) || !text)) {
        chat_error(s, MSG_CHAT_COMMAND, "CHAT ERROR command\r\n");
        return;
    }
    if (!chat_text_valid(text)) {
        chat_error(s, MSG_CHAT_INVALID, "CHAT ERROR text\r\n");
        return;
    }
    BoardRequest q = {0};
    q.action = 'S';
    strcpy(q.body, text);
    if (chat->talk_target) {
        q.action = 'D';
        q.chat_target = chat->talk_target;
        q.chat_generation = chat->talk_generation;
    }
    chat_submit(s, &q, CHAT_REPROMPT);
}

static void talk_target_answer(Session *s, const char *line) {
    unsigned long target;
    if (!talk_number(line, &target)) {
        chat_error(s, MSG_TALK_INVALID, "CHAT ERROR target\r\n");
        return;
    }
    talk_start(s, target, chat_target_generation(s->core.id, target));
}

void session_impl_chat_input(Session *s, char *line) {
    const char *arg;
    if (rtbbs(s)->conversation.memo_input) {
        chat_memo_answer(s, line);
    } else if (!strcmp(line, "\\") || !strcmp(line, "``")) {
        chat_memo_prompt(s);
    } else if (!strcmp(line, "#")) {
        chat_session_status(s);
    } else if (!strcmp(line, "D") || !strcmp(line, "d")) {
        chat_control(s, 'C', "SYSOP", CHAT_NO_REPROMPT);
    } else if (command_exact_argument(line, "/KICK", &arg) && arg) {
        chat_control(s, 'K', arg, CHAT_REPROMPT);
    } else if (chat_preference_parse(line, NULL)) {
        chat_control(s, 'P', line, CHAT_REPROMPT);
    } else if (chat_exit_command(s, line) || talk_command(s, line)) {
        return;
    } else if (!strcmp(line, "?") || !strcmp(line, "/HELP")) {
        session_rtbbs_help_inline(s, "CHAT", 1);
        chat_prompt(s);
    } else if (command_exact_argument(line, "/LANG", &arg) && arg) {
        chat_language(s, arg);
    } else if (!*line) {
        chat_prompt(s);
    } else if (!strcmp(line, "W") || !strcmp(line, "w") || !strcmp(line, "/WHO")) {
        chat_control(s, 'O', "", CHAT_REPROMPT);
    } else if (rtbbs(s)->conversation.talk_select) {
        talk_target_answer(s, line);
    } else {
        chat_send_text(s, line);
    }
}

void session_rtbbs_chat_kick(Session *s) {
    rtbbs(s)->conversation.chatting = 0;
    rtbbs(s)->conversation.chat_pending = 0;
    rtbbs(s)->conversation.talk_target = rtbbs(s)->conversation.reply_target = 0;
    chat_notice(s, DISPLAY_GUIDE_RT_CHAT_KICKED, "CHAT KICKED\r\n");
}
