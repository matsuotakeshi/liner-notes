/* Observe RTBBS chat input before submission. No network, log or member DB. */
#include "session_internal.h"
#include "chat.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int action;
    unsigned long target;
    uint64_t generation;
    char body[CHAT_TEXT + 1];
    char output[1024];
    unsigned prompts, joins;
} ChatTrace;

static int write_text(void *context, const char *text, size_t length) {
    ChatTrace *trace = context;
    size_t used = strlen(trace->output);
    assert(length < sizeof(trace->output) - used);
    memcpy(trace->output + used, text, length);
    trace->output[used + length] = 0;
    return 1;
}

static void emit(Session *s, const char *text) {
    session_impl_queue_text(s, text);
}

static void prompt(Session *s) {
    ChatTrace *trace = s->connection.io.context;
    trace->prompts++;
}

static void capture(Session *s, OperationRequest *q) {
    ChatTrace *trace = s->connection.io.context;
    assert(!trace->action);
    trace->action = q->action;
    trace->target = q->chat_target;
    trace->generation = q->chat_generation;
    assert(strlen(q->body) < sizeof(trace->body));
    strcpy(trace->body, q->body);
}

static ChatTrace enter(Session *s, const char *text) {
    ChatTrace trace = {0};
    char line[CHAT_TEXT + 32];
    assert(strlen(text) < sizeof(line));
    strcpy(line, text);
    s->connection.io.context = &trace;
    if (rtbbs(s)->conversation.chatting) {
        session_impl_chat_input(s, line);
    } else {
        assert(session_impl_conversation_command(s, line));
    }
    assert(!s->core.pending && !strcmp(text, line));
    s->connection.io.context = NULL;
    return trace;
}

static int notify(void *context, const ChatEvent *event) {
    (void)context;
    (void)event;
    return 1;
}

static void commands(Session *s) {
    assert(!enter(s, "CHAT").action);
    s->core.user = 1;
    assert(!enter(s, "CHAT").action);
    s->core.member_mode = 1;
    assert(enter(s, "CHAT").action == 'J');
    assert(enter(s, "ONLINE").action == 'O');
    assert(!enter(s, "TALK 0").action);
    assert(!enter(s, "/REPLY").action);
    assert(!strcmp(enter(s, "CALL").body, "SYSOP"));
    assert(!strcmp(enter(s, "MEMO Case Test").body, "Case Test"));
    rtbbs(s)->conversation.chatting = 1;
    assert(enter(s, "#").action == 'V');
    assert(enter(s, "D").action == 'C');
    assert(enter(s, "/TALK OFF").action == 'P');
    assert(enter(s, "/MUTE member").action == 'P');
    assert(enter(s, "/KICK 23").action == 'K');
    assert(!enter(s, "\\").action && rtbbs(s)->conversation.memo_input);
    ChatTrace memo = enter(s, "/LEAVE");
    assert(memo.action == 'M' && !strcmp(memo.body, "/LEAVE"));
    assert(!enter(s, "\x60\x60").action);
    assert(!enter(s, "/CANCEL").action && !rtbbs(s)->conversation.memo_input);
    assert(!enter(s, "/unknown").action);
    assert(!enter(s, "Bad\ttext").action);
    ChatTrace say = enter(s, "/SAY /LEAVE");
    assert(say.action == 'S' && !strcmp(say.body, "/LEAVE"));
}

static void target_result(Session *s, uint64_t generation, int accepted) {
    BoardResult *result = calloc(1, sizeof(*result));
    if (!result) {
        abort();
    }
    ChatTrace trace = {0};
    s->connection.io.context = &trace;
    SessionConversation *chat = &rtbbs(s)->conversation;
    result->chat_action = 'T';
    result->chat_target = 23;
    result->chat_generation = generation;
    chat->chat_pending = 1;
    assert(session_impl_chat_result(s, result, 1000));
    assert(!chat->chat_pending && !session_impl_chat_result(s, result, 1000));
    if (accepted) {
        assert(!chat->talk_lost && chat->talk_target == 23 && chat->talk_generation == generation);
    } else {
        assert(chat->talk_lost && !chat->talk_target);
    }
    s->connection.io.context = NULL;
    free(result);
}

static void private_targets(Session *s) {
    ChatPreferences settings = {0};
    assert(chat_register(21, 1, "first", "First", notify, NULL, &settings));
    assert(chat_register(23, 2, "second", "Second", notify, NULL, &settings));
    uint64_t generation = chat_target_generation(21, 23);
    assert(generation);
    SessionConversation *chat = &rtbbs(s)->conversation;
    ChatTrace trace = enter(s, "T 23");
    assert(trace.action == 'T' && trace.target == 23 && trace.generation == generation);
    assert(chat->talk_once && chat->talk_lost && !enter(s, "Private").action);
    assert(!enter(s, "/END").action && !chat->talk_lost && chat->chatting);
    assert(!enter(s, "/TALK").action && chat->talk_select && !chat->talk_once);
    assert(enter(s, "W").action == 'O' && chat->talk_select);
    assert(!enter(s, "invalid").action && chat->talk_select);
    assert(enter(s, "23").action == 'T' && !chat->talk_select);
    target_result(s, generation, 1);
    chat->reply_target = 23;
    chat->reply_generation = generation;
    chat_disconnect(23);
    assert(chat_register(23, 3, "third", "Third", notify, NULL, &settings));
    assert(chat_target_generation(21, 23) != generation);
    trace = enter(s, "Private");
    assert(trace.action == 'D' && trace.target == 23 && trace.generation == generation);
    assert(chat_private_scoped(21, 23, generation, trace.body, 1000) == -2);
    assert(enter(s, "/REPLY").generation == generation);
    assert(!enter(s, "//").action && chat->chatting && !chat->talk_target);
    target_result(s, generation, 0);
    assert(!enter(s, "Private").action);
    assert(!enter(s, "/END").action);
    assert(enter(s, "Public").action == 'S');
    chat->outside_talk = 1;
    assert(!enter(s, "Private").action);
    chat->talk_select = 1;
    assert(enter(s, "").prompts == 1 && !chat->chatting && !chat->outside_talk);
    assert(enter(s, "/REPLY").generation == generation);
    assert(enter(s, "TALK 23").generation == chat_target_generation(21, 23));
    chat_disconnect(23);
    chat_disconnect(21);
}

/** Only a successful private delivery ends a one-shot TALK and returns to the editor. */
static void one_shot_delivery(Session *s) {
    static BoardResult result;
    ChatPreferences settings = {0};
    assert(chat_register(21, 1, "first", "First", notify, NULL, &settings));
    assert(chat_register(23, 2, "second", "Second", notify, NULL, &settings));
    SessionConversation *chat = &rtbbs(s)->conversation;
    const uint64_t generation = chat_target_generation(21, 23);
    assert(generation);
    ChatTrace trace = {0};
    s->connection.io.context = &trace;
    result.chat_action = 'D';
    result.chat_target = 23;
    strcpy(result.text, "Private");
    for (int editor = 0; editor <= 1; editor++) {
        *chat = (SessionConversation){.chatting = 1,
                                      .outside_talk = editor,
                                      .talk_once = 1,
                                      .talk_return_editor = editor,
                                      .talk_target = 23,
                                      .talk_generation = generation,
                                      .reply_target = 27};
        MessageId message = MSG_COUNT;
        result.chat_generation = generation - 1;
        const uint64_t now = editor ? 60000 : 1000;
        const char *error = session_impl_chat_delivery(s, &result, now, &message);
        assert(error && !strcmp(error, "CHAT ERROR target\r\n") && message == MSG_TALK_GONE);
        assert(chat->chatting && chat->talk_once && chat->talk_lost && chat->talk_target == 23);
        assert(chat->talk_return_editor == editor && !trace.prompts);
        result.chat_generation = generation;
        assert(!session_impl_chat_delivery(s, &result, now, &message));
        assert(!chat->talk_once && !chat->talk_target && !chat->talk_lost && !chat->talk_select);
        assert(!chat->talk_return_editor && !chat->outside_talk && chat->chatting == !editor);
        assert(chat->reply_target == 27 && chat->talk_generation == generation);
        assert(trace.prompts == (unsigned)editor);
        chat->status_pending = 1;
        assert(session_impl_status_result(s, &result, now));
        assert(!chat->status_pending && !session_impl_status_result(s, &result, now));
        assert(trace.prompts == 2U * editor && !strcmp(trace.output, "Private"));
        memset(&trace, 0, sizeof(trace));
    }
    s->connection.io.context = NULL;
    chat_disconnect(23);
    chat_disconnect(21);
}

static int observe_join(Session *s, const ChatEvent *event) {
    ChatTrace *trace = s->connection.io.context;
    if (event->kind == 'J') {
        trace->joins++;
    }
    return 1;
}

static void conversation_entry(Session *s) {
    BoardResult *result = calloc(1, sizeof(*result));
    if (!result) {
        abort();
    }
    ChatTrace trace = {0};
    SessionRtbbsState *state = rtbbs(s);
    SessionConversation *chat = &state->conversation;
    s->connection.io.context = &trace;
    strcpy(result->chat_login, "first");
    strcpy(result->chat_name, "First");
    for (unsigned step = 0; step < 3; step++) {
        int outside = step == 0;
        result->chat_action = outside ? 'V' : 'J';
        chat->chat_pending = 1;
        chat->talk_target = 23;
        chat->talk_lost = 1;
        chat->reply_target = 24;
        state->reading.reader.active = 1;
        state->presentation.page[0] = 'x';
        state->presentation.page_offset = 1;
        state->presentation.help_page = 1;
        assert(session_impl_chat_result(s, result, 1000));
        assert(!chat->chat_pending && !session_impl_chat_result(s, result, 1000));
        assert(!state->reading.reader.active && !state->presentation.page[0]);
        assert(!state->presentation.page_offset && !state->presentation.help_page);
        assert(!chat->talk_lost && !chat->talk_target);
        assert(chat->outside_talk == outside && chat->talk_select == outside);
        assert(chat->reply_target == (outside ? 24u : 0u));
        /* A second join of an occupied connection must fail after cleanup. */
        assert(chat->chatting == (step < 2));
        assert(trace.joins == (outside ? 0u : 1u));
    }
    assert(strstr(trace.output, "CHAT OPEN") && strstr(trace.output, "CHAT ERROR full"));
    chat_disconnect(s->core.id);
    s->connection.io.context = NULL;
    free(result);
}

void session_chat_test(void) {
    static const SessionUiAdapter observer = {
        .prepare_request = capture, .emit = emit, .prompt = prompt, .chat_event = observe_join};
    Session *s = calloc(1, sizeof(*s));
    SessionRtbbsState *state = calloc(1, sizeof(*state));
    if (!s || !state) {
        abort();
    }
    s->ui_binding.state = state;
    s->ui_binding.active = &observer;
    s->connection.io.write = write_text;
    s->core.active = 1;
    s->core.id = 21;
    s->core.board_enabled = 1;
    s->core.wake = 1; /* Inspect requests without starting a worker. */
    commands(s);
    private_targets(s);
    one_shot_delivery(s);
    conversation_entry(s);
    free(state);
    free(s);
}
