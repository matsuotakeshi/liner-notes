/* Exercise RTBBS command recognition without enqueueing a worker operation. */
#include "session_internal.h"
#include "vault_commands.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    OperationRequest request;
    char reply[256];
} ExtendedTrace;

static void observe_extended(Session *s, OperationRequest *request) {
    ExtendedTrace *trace = s->connection.io.context;
    assert(!trace->request.op);
    trace->request = *request;
}

static void capture_extended(Session *s, const char *text) {
    ExtendedTrace *trace = s->connection.io.context;
    assert(strlen(trace->reply) + strlen(text) < sizeof(trace->reply));
    strcat(trace->reply, text);
}

/** A NULL response means the command must pass to the next handler untouched. */
static const OperationRequest *issue(Session *s, const char *command, const char *reply) {
    ExtendedTrace *trace = s->connection.io.context;
    memset(trace, 0, sizeof(*trace));
    char line[INPUT_LINE_MAX + 1];
    assert(strlen(command) < sizeof(line));
    strcpy(line, command);
    int handled = session_impl_extended_command(s, line);
    assert(handled == (reply != NULL));
    assert(!strcmp(line, command));
    assert(!strcmp(trace->reply, reply ? reply : ""));
    assert(!s->core.pending);
    return &trace->request;
}

static void expect_reply(Session *s, const char *command, const char *reply) {
    const OperationRequest *q = issue(s, command, reply);
    assert(!q->op);
}

static const OperationRequest *expect_request(Session *s, const char *command, int op, int action) {
    const OperationRequest *q = issue(s, command, "ERR board busy\r\n");
    assert(q->op == op && q->action == action);
    return q;
}

static void test_vault_metadata(Session *s) {
    const OperationRequest *q = expect_request(s, "FILECOPY 4 Docs/Old", 'Y', VAULT_CMD_COPY);
    assert(q->number == 4 && !strcmp(q->body, "Docs/Old"));
    q = expect_request(s, "FILECOPY 4 ", 'Y', VAULT_CMD_COPY);
    assert(q->number == 4 && !*q->body);
    q = expect_request(s, "FILEOWNER 4 29", 'Y', VAULT_CMD_OWNER);
    assert(q->number == 4 && q->cursor == 29);
    q = expect_request(s, "FILETYPE 4", 'Y', VAULT_CMD_TEXT);
    assert(!q->cursor && !strcmp(q->body, "0"));
    q = expect_request(s, "FILEBOARDNAME Docs|A Name", 'Y', VAULT_CMD_BOARDNAME);
    assert(!strcmp(q->body, "Docs|A Name"));
    q = expect_request(s, "FILEBOARDSIGOP Docs|17", 'Y', VAULT_CMD_BOARDSIGOP);
    assert(!strcmp(q->title, "Docs") && q->cursor == 17);
    q = expect_request(s, "FILEBOARDSIGOP Docs|NONE", 'Y', VAULT_CMD_BOARDSIGOP);
    assert(!strcmp(q->title, "Docs") && !q->cursor);
    q = expect_request(s, "FILEINFOEDIT Docs/Sub", 'Y', VAULT_CMD_BOARDEDIT);
    assert(!strcmp(q->body, "Docs/Sub"));
    expect_reply(s, "FILEBOARDS", NULL);
    expect_reply(s, "FILEBOARDS 5", NULL);
    expect_reply(s, "FILE 4", NULL);
    expect_reply(s, "filetype 4", NULL);
    expect_reply(s, "FILETYPE\t4", NULL);
    expect_reply(s, "FILETYPE ", "ERR vault syntax\r\n");
    q = expect_request(s, "FILECOPY 4  Docs", 'Y', VAULT_CMD_COPY);
    assert(!strcmp(q->body, " Docs"));
    expect_reply(s, "FILEOWNER", NULL);
    expect_reply(s, "FILETYPEX 4", NULL);
    expect_reply(s, "FILECOPY", NULL);
    expect_reply(s, "FILECOPY ", "ERR file copy\r\n");
    expect_reply(s, "FILEOWNER 4 29 extra", "ERR vault syntax\r\n");
    expect_reply(s, "FILEASCII 4 TRUE", "ERR vault syntax\r\n");
    expect_reply(s, "FILEBOARDNAME Docs", "ERR vault syntax\r\n");
    expect_reply(s, "FILEBOARDSIGOP Docs|NONE!", "ERR vault syntax\r\n");
    expect_reply(s, "FILEINFOEDIT ", "ERR vault syntax\r\n");
    q = expect_request(s, "FILETYPE 2147483647 2147483647", 'Y', VAULT_CMD_TEXT);
    assert(q->number == 2147483647u && !strcmp(q->body, "2147483647"));
    expect_reply(s, "FILETYPE 2147483648", "ERR vault syntax\r\n");
    q = expect_request(s, "FILEASCII 1 a\200z", 'Y', VAULT_CMD_ASCII);
    assert(!strcmp(q->body, "A\200Z"));
    q = expect_request(s, "FILERENAME 1 old\tname", 'Y', VAULT_CMD_RENAME);
    assert(!strcmp(q->body, "old\tname"));
    q = expect_request(s, "FILEBOARDOPTIONS |", 'Y', VAULT_CMD_OPTIONS);
    assert(!strcmp(q->body, "|"));
}

static void test_extended_vault(Session *s) {
    VaultNavigation *vault = &rtbbs(s)->files.vault;
    strcpy(vault->path, "local");
    const OperationRequest *q = expect_request(s, "FILECHILDREN", 'Y', VAULT_CMD_CHILDREN);
    assert(!strcmp(q->body, "local"));
    assert(!*q->title && !q->number && !vault->selecting);
    q = expect_request(s, "FILEBOARD child/Sub", 'Y', VAULT_CMD_BOARDINFO);
    assert(!strcmp(q->title, "child/Sub") && !*q->body);
    assert(!vault->selecting && !strcmp(vault->selection, "child/Sub"));
    assert(!strcmp(vault->path, "local"));
    q = expect_request(s, "FILECHILDREN", 'Y', VAULT_CMD_CHILDREN);
    assert(!strcmp(q->body, "local") && !strcmp(vault->selection, "child/Sub"));
    q = expect_request(s, "FILEBOARD", 'Y', VAULT_CMD_BOARDINFO);
    assert(!strcmp(q->title, "-") && !vault->selecting && !strcmp(vault->path, "local"));
    expect_reply(s, "FILEBOARD ", "ERR vault syntax\r\n");
    expect_reply(s, "FILECHILDREN bad\tname", "ERR vault syntax\r\n");
    expect_reply(s, "FILECHILDREN end\177", "ERR vault syntax\r\n");
    q = expect_request(s, "FILECHILDREN a|b", 'Y', VAULT_CMD_CHILDREN);
    assert(!strcmp(q->body, "a|b"));
    expect_reply(s, "FILEBOARDPASS local NONE", "ERR command\r\n");
    q = expect_request(s, "FILEBOARDPASS local NONE CONFIRM", 'Y', VAULT_CMD_PASSWORD);
    assert(!strcmp(q->body, "local|"));
    q = expect_request(s, "FILEASCII 5 yes", 'Y', VAULT_CMD_ASCII);
    assert(q->number == 5 && !strcmp(q->body, "YES"));
    q = expect_request(s, "FILETYPE 5 3", 'Y', VAULT_CMD_TEXT);
    assert(q->number == 5 && q->cursor == 3 && !strcmp(q->body, "3"));
    expect_reply(s, "FILECOPY 1 bad\tname", "ERR file copy\r\n");
    expect_reply(s, "FILETYPE 5 3 extra", "ERR vault syntax\r\n");
}

static void test_vault_dispatch(Session *s) {
    const char *other_routes[] = {
        "FILE",      "FILE 1",         "FILEHIDE 1 CONFIRM", "FILEBOARDINFO x",
        "FILESTATS", "FILEBOARDSET x", "FILENEWSFROM 1 x",   "FILEBOARDS"};
    for (size_t i = 0; i < sizeof(other_routes) / sizeof(other_routes[0]); i++) {
        expect_reply(s, other_routes[i], NULL);
    }
    int enabled = s->core.board_enabled;
    s->core.board_enabled = 0;
    expect_request(s, "FILECHILDREN Docs", 'Y', VAULT_CMD_CHILDREN);
    expect_request(s, "FILERENAME 1 Mixed", 'Y', VAULT_CMD_RENAME);
    expect_request(s, "FILETYPE 4 7", 'Y', VAULT_CMD_TEXT);
    assert(!rtbbs(s)->reading.report.pending);
    expect_reply(s, "FILECOPY 4", "ERR file copy\r\n");
    expect_reply(s, "FILEOWNER 4", "ERR vault syntax\r\n");
    expect_reply(s, "FILERENAME 4", "ERR command\r\n");
    s->core.board_enabled = enabled;
}

static void test_vault_settings(Session *s) {
    expect_reply(s, "FILECHILDREN ", "ERR vault syntax\r\n");
    expect_reply(s, "FILEBOARDX Docs", NULL);
    expect_reply(s, "FILERENAME", NULL);
    expect_reply(s, "FILERENAME ", "ERR command\r\n");
    const OperationRequest *q = expect_request(s, "FILERENAME 7  Mixed", 'Y', VAULT_CMD_RENAME);
    assert(q->number == 7 && !strcmp(q->body, " Mixed"));
    expect_reply(s, "FILEBOARDOPTIONS", NULL);
    expect_reply(s, "FILEBOARDOPTIONS Docs", "ERR command\r\n");
    q = expect_request(s, "FILEBOARDOPTIONS Docs|MENU 3", 'Y', VAULT_CMD_OPTIONS);
    assert(!strcmp(q->body, "Docs|MENU 3"));

    expect_reply(s, "FILEBOARDPASS", NULL);
    expect_reply(s, "FILEUNLOCK", NULL);
    char unlock[64] = "FILEUNLOCK ";
    size_t prefix = strlen(unlock);
    memset(unlock + prefix, 'p', 49);
    expect_reply(s, unlock, "ERR command\r\n");
    assert(!rtbbs(s)->auth.password_mode);
    unlock[prefix + 48] = 0;
    expect_reply(s, unlock, "PASSWORD\r\n");
    assert(!strcmp(rtbbs(s)->auth.filepass_path, unlock + prefix));
    rtbbs(s)->auth.password_mode = 0;
    expect_reply(s, "FILEUNLOCK Docs NONE CONFIRM", "ERR command\r\n");
    assert(!rtbbs(s)->auth.password_mode);
    assert(!strcmp(rtbbs(s)->auth.filepass_path, "Docs"));
    expect_reply(s, "FILEBOARDPASS Other NONE confirm", "ERR command\r\n");
    assert(!strcmp(rtbbs(s)->auth.filepass_path, "Docs"));
    s->core.user = 0;
    expect_reply(s, "FILEBOARDPASS Other NONE CONFIRM", "ERR command\r\n");
    assert(!strcmp(rtbbs(s)->auth.filepass_path, "Docs"));
    s->core.user = 1;
    q = expect_request(s, "FILEBOARDPASS Folder/Sub NONE CONFIRM", 'Y', VAULT_CMD_PASSWORD);
    assert(!strcmp(q->body, "Folder/Sub|") && !*q->password);
    assert(!strcmp(rtbbs(s)->auth.filepass_path, "Folder/Sub") && !rtbbs(s)->auth.password_mode);
    expect_reply(s, "FILEUNLOCK Docs", "PASSWORD\r\n");
    assert(rtbbs(s)->auth.password_mode == 'f' && !rtbbs(s)->auth.filepass_setting);
    assert(!strcmp(rtbbs(s)->auth.filepass_path, "Docs"));
    rtbbs(s)->auth.password_mode = 0;
    expect_reply(s, "FILEBOARDPASS Mixed", "NEW PASSWORD\r\n");
    assert(rtbbs(s)->auth.password_mode == 'v' && rtbbs(s)->auth.filepass_setting);
    assert(!strcmp(rtbbs(s)->auth.filepass_path, "Mixed"));
}

/* Observe the worker fields before busy rejection, then clear the test copy. */
static void test_vault_password_input(Session *s) {
    ExtendedTrace *trace = s->connection.io.context;
    SessionAuth *auth = &rtbbs(s)->auth;
    char value[129];
    memset(value, 'x', sizeof(value) - 1);
    value[2] = '|';
    value[128] = 0;
    for (int setting = 0; setting <= 1; setting++) {
        memset(trace, 0, sizeof(*trace));
        auth->password_mode = setting ? 'v' : 'f';
        strcpy(auth->filepass_path, "Mixed/Path");
        char line[sizeof(value)];
        strcpy(line, value);
        assert(session_impl_password_input(s, line));
        assert(!*line && !strstr(trace->reply, value));
        if (setting) {
            assert(!trace->request.op && auth->password_mode == 'w');
            assert(!strcmp(auth->new_password, value));
            strcpy(line, value);
            assert(session_impl_password_input(s, line));
            assert(!*line && !strstr(trace->reply, value));
        }
        assert(!auth->password_mode && !*auth->new_password && !s->core.pending);
        assert(trace->request.op == 'Y');
        assert(trace->request.action == (setting ? VAULT_CMD_PASSWORD : VAULT_CMD_UNLOCK));
        assert(!strncmp(trace->request.body, "Mixed/Path|", 11));
        assert(!strcmp(trace->request.body + 11, value));
        memset(trace, 0, sizeof(*trace));
    }
}

static void protocol_names_test(Session *s) {
    static const char *const names[] = {"ZMODEM", "XMODEM", "YMODEM",     "YMODEM-G",
                                        "MLINK",  "TEXT",   "XMODEM-SUM", "XMODEM-1K"};
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        char command[40] = "PROTOCOL ";
        strcat(command, names[i]);
        char response[48];
        strcpy(response, command);
        strcat(response, "\r\n");
        expect_reply(s, command, response);
        assert(s->connection.transfer_protocol == i);
        expect_reply(s, "PROTOCOL M-LINK", "ERR command\r\n");
        expect_reply(s, "PROTOCOL ", "ERR command\r\n");
        expect_reply(s, "PROTOCOL", response);
    }
}

static void selected_protocol_arguments(Session *s) {
    const char *syntax = "ERR vault syntax\r\n";
    expect_reply(s, "DOWNLOAD", NULL);
    expect_reply(s, "UPLOAD", NULL);
    expect_reply(s, "UPLOADBATCH", NULL);
    expect_reply(s, "UPLOADBATCHX name", NULL);
    expect_reply(s, "DOWNLOAD\t7", NULL);
    expect_reply(s, "DOWNLOAD ", syntax);
    expect_reply(s, "DOWNLOAD 2147483647", syntax);
    unsigned protocol = s->connection.zmodem_protocol;
    uint32_t prior_id = s->connection.zmodem_id;
    expect_reply(s, "DOWNLOAD 7 name", syntax);
    expect_reply(s, "DOWNLOAD 7 ", syntax);
    assert(s->connection.zmodem_protocol == protocol && s->connection.zmodem_id == prior_id);
    expect_reply(s, "UPLOAD bad\tname", syntax);
    assert(!s->connection.zmodem_start && s->connection.zmodem_receive == VAULT_UPLOAD_BATCH);
    assert(!strcmp(s->connection.zmodem_text, "Mixed Case"));

    assert(!expect_request(s, "UPLOAD ", '@', BOARD_BINARY_VAULT)->number);
    assert(!s->connection.zmodem_text[0] && s->connection.zmodem_receive == VAULT_UPLOAD_IN);
    char line[sizeof("UPLOAD ") + 513] = "UPLOAD ";
    char *text = line + strlen(line);
    memset(text, 'x', 513);
    text[513] = 0;
    expect_reply(s, line, syntax);
    assert(!s->connection.zmodem_text[0]);
    text[512] = 0;
    assert(!expect_request(s, line, '@', BOARD_BINARY_VAULT)->number);
    assert(!strcmp(s->connection.zmodem_text, text));
    assert(expect_request(s, "DOWNLOAD 2147483646", '@', BOARD_BINARY_VAULT)->number ==
           2147483646u);
    assert(s->connection.zmodem_id == 2147483646u && !s->connection.zmodem_text[0]);
    assert(expect_request(s, "DOWNLOAD 17", '@', BOARD_BINARY_VAULT)->number == 17);
    assert(s->connection.zmodem_protocol == s->connection.transfer_protocol);
    assert(s->connection.zmodem_receive == VAULT_DOWNLOAD && s->connection.zmodem_id == 17);
    assert(!s->connection.zmodem_text[0] && !s->connection.zmodem_start);
}

/* Aliases re-enter the dispatcher. A bare download alias is recognized even
 * though its mapped Z command requires a separator. Resume has no alias. */
static void mail_aliases(Session *s) {
    expect_reply(s, "PROTOCOL YMODEM", "PROTOCOL YMODEM\r\n");
    expect_reply(s, "MAILRESUME", NULL);
    expect_reply(s, "MAILRESUMEBATCH data", NULL);
    expect_reply(s, "MAILUPLOAD\tfile", NULL);
    expect_reply(s, "ZMAILDOWNLOADALL", NULL);
    expect_reply(s, "MAILDOWNLOADALL", "ERR command\r\n");
    expect_reply(s, "MAILDOWNLOAD", "ERR command\r\n");
    expect_reply(s, "MAILDOWNLOAD ", "ERR vault syntax\r\n");
    expect_reply(s, "MAILDOWNLOADALL ", "ERR command or transfer unavailable\r\n");
    expect_request(s, "MAILUPLOAD Mixed Case", '@', BOARD_BINARY_MAIL);
    assert(s->connection.zmodem_receive == MAIL_UPLOAD);
    assert(!strcmp(s->connection.zmodem_text, "Mixed Case"));
    expect_request(s, "MAILUPLOADBATCH", '@', BOARD_BINARY_MAIL);
    assert(s->connection.zmodem_receive == MAIL_UPLOAD_BATCH);
    assert(!expect_request(s, "MAILDOWNLOAD 17", '@', BOARD_BINARY_MAIL)->number);
    assert(s->connection.zmodem_receive == MAIL_DOWNLOAD && s->connection.zmodem_id == 17);
    assert(expect_request(s, "MAILDOWNLOADALL 17", '}', 'B')->number == 17);
    assert(!rtbbs(s)->mail_state.mail_batch_protocol && !s->connection.zmodem_start);
}

static void test_attachment_route(Session *s) {
    const char *unrelated[] = {"PROTOCOLX",        "PROTOCOL\tTEXT",     "ZMAILDOWNLOAD 7",
                               "ZMAILUPLOADBATCH", "ZMAILRESUMEBATCH 1", "ZMAILDOWNLOADALLX 7",
                               "ZDOWNLOAD 7"};
    rtbbs(s)->mail_state.mail_batch_protocol = 3;
    for (size_t i = 0; i < sizeof(unrelated) / sizeof(unrelated[0]); i++) {
        expect_reply(s, unrelated[i], NULL);
        assert(rtbbs(s)->mail_state.mail_batch_protocol == 3);
    }
    expect_reply(s, "ZMAILDOWNLOADALL 7 ", "ERR command or transfer unavailable\r\n");
    assert(!rtbbs(s)->mail_state.mail_batch_protocol);
    expect_reply(s, "ZMAILDOWNLOADALL 2147483648", "ERR command or transfer unavailable\r\n");
    const OperationRequest *q = expect_request(s, "ZMAILDOWNLOADALL 2147483647", '}', 'B');
    assert(q->number == 2147483647u);
    expect_reply(s, "PROTOCOL XMODEM", "PROTOCOL XMODEM\r\n");
    rtbbs(s)->mail_state.mail_batch_protocol = 3;
    expect_reply(s, "MAILDOWNLOADALL 9", "ERR this protocol transfers one file at a time\r\n");
    assert(rtbbs(s)->mail_state.mail_batch_protocol == 3);
    assert(expect_request(s, "ZMAILDOWNLOADALL 009", '}', 'B')->number == 9);
    assert(!rtbbs(s)->mail_state.mail_batch_protocol);
}

static void test_extended_transfer(Session *s) {
    protocol_names_test(s);
    for (unsigned flags = 0; flags < 3; flags++) {
        s->connection.binary_allowed = (flags & 1) != 0;
        s->connection.zmodem_available = (flags & 2) != 0;
        expect_reply(s, "ZMAILDOWNLOADALL 17", "ERR command or transfer unavailable\r\n");
    }
    s->connection.binary_allowed = s->connection.zmodem_available = 1;
    assert(expect_request(s, "ZMAILDOWNLOADALL 17", '}', 'B')->number == 17);
    assert(expect_request(s, "DOWNLOAD 17", '@', 0)->number == 17);
    assert(!s->connection.zmodem_start && s->connection.zmodem_id == 17);
    expect_reply(s, "PROTOCOL XMODEM", "PROTOCOL XMODEM\r\n");
    expect_reply(s, "PROTOCOL X", "ERR command\r\n");
    expect_reply(s, "PROTOCOL", "PROTOCOL XMODEM\r\n");
    expect_reply(s, "MAILUPLOADBATCH", "ERR this protocol transfers one file at a time\r\n");
    expect_reply(s, "MAILDOWNLOADALL 17", "ERR this protocol transfers one file at a time\r\n");
    expect_reply(s, "MAILDOWNLOADALLX", NULL);
    expect_reply(s, "UPLOADBATCH item", "ERR vault syntax\r\n");
    expect_reply(s, "PROTOCOL YMODEM", "PROTOCOL YMODEM\r\n");
    expect_request(s, "UPLOADBATCH Mixed Case", '@', 0);
    assert(!s->connection.zmodem_start && s->connection.zmodem_receive == 6);
    assert(!strcmp(s->connection.zmodem_text, "Mixed Case"));
    selected_protocol_arguments(s);
    test_attachment_route(s);
    mail_aliases(s);
    s->core.user = 0;
    expect_reply(s, "DOWNLOAD bad", "ERR login required\r\n");
    expect_reply(s, "HANDLE name", NULL);
    s->core.user = 1;
}

static void test_profile_commands(Session *s) {
    const char *unmatched[] = {
        "BIOEDIT ",   "BUFFER ",   "BUFFER CLEAR ",          "PROFILEFIND",  "PROFILEVIS",
        "PROFILESET", "GROUPMOVE", "GROUPMOVE\t1 2 CONFIRM", "PROFILESETX x"};
    for (size_t i = 0; i < sizeof(unmatched) / sizeof(unmatched[0]); i++) {
        expect_reply(s, unmatched[i], NULL);
    }
    const char *invalid[] = {"PROFILEFIND ", "PROFILEVIS ",           "PROFILESET ",
                             "GROUPMOVE ",   "GROUPMOVE 1 2 confirm", "GROUPMOVE 1 2 CONFIRM "};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        expect_reply(s, invalid[i], "ERR profile text\r\n");
    }
    assert(expect_request(s, "BIOEDIT", ')', 'I')->number == 1);
    assert(expect_request(s, "BUFFER", ')', 'I')->number == 2);
    expect_request(s, "BUFFER CLEAR", ')', 'C');
    const OperationRequest *q = expect_request(s, "GROUPMOVE 01 002 CONFIRM", ')', 'G');
    assert(q->number == 1 && q->cursor == 2);
    rtbbs(s)->reading.profile_walk.active = 1;
    q = expect_request(s, "PROFILEFIND Handle Mixed Case", 'Z', EXTRA_PROFILES);
    assert(q->notes_unread && q->scope == 1 && !strcmp(q->title, "Mixed Case"));
    ProfileWalk *walk = &rtbbs(s)->reading.profile_walk;
    assert(walk->pending && walk->query.field == 1 && !strcmp(walk->query.query, "Mixed Case"));
    profile_walk_complete(walk, 37);
    ExtendedTrace *trace = s->connection.io.context;
    memset(trace, 0, sizeof(*trace));
    session_impl_profile_continue(s);
    q = &trace->request;
    assert(walk->pending && q->op == 'Z' && q->action == EXTRA_PROFILES && q->notes_unread);
    assert(q->scope == 1 && !q->number && q->cursor == 37 && !strcmp(q->title, "Mixed Case"));
    assert(!s->core.pending && !strcmp(trace->reply, "ERR board busy\r\n"));
    profile_walk_reset(walk);
}

static void test_member_profile_target(Session *s) {
    const char *unmatched[] = {"APPLICATION", "APPLICATIONSET", "MEMBERPROFILE",
                               "APPLICATIONSETX 7 HANDLE", "MEMBERPROFILE\t7 LOCATION"};
    for (size_t i = 0; i < sizeof(unmatched) / sizeof(*unmatched); i++) {
        expect_reply(s, unmatched[i], NULL);
    }
    const char *invalid[] = {"APPLICATION ",
                             "APPLICATION 7 ",
                             "APPLICATIONSET 7",
                             "APPLICATIONSET 7  LOCATION",
                             "MEMBERPROFILE 7",
                             "MEMBERPROFILE 7\tHANDLE",
                             "MEMBERPROFILE 7  LOCATION"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); i++) {
        expect_reply(s, invalid[i], "ERR command\r\n");
    }
    const OperationRequest *q = expect_request(s, "APPLICATION 007", '}', 'A');
    assert(q->number == 7 && !q->cursor);
    q = expect_request(s, "APPLICATIONSET 007 HANDLE", ')', 'A');
    assert(!q->number && q->cursor == 7 && !strcmp(q->title, "HANDLE") && !*q->body);
    q = expect_request(s, "MEMBERPROFILE 007 handle", ')', 'A');
    assert(!q->number && q->cursor == 7 && !*q->title && !*q->body);
    q = expect_request(s, "APPLICATIONSET 007 SYSOPNOTE MiXeD", '}', 'a');
    assert(q->number == 7 && !q->cursor && !strcmp(q->title, "SYSOPNOTE") &&
           !strcmp(q->body, "MiXeD"));
    expect_reply(s, "MEMBERPROFILE 007 SYSOPNOTE MiXeD", "ERR profile field\r\n");
}

static void test_profile_arguments(Session *s) {
    const OperationRequest *q = expect_request(s, "APPLICATIONSET 4 location  Mixed ", '}', 'a');
    assert(q->number == 4 && !strcmp(q->title, "location") && !strcmp(q->body, " Mixed "));
    q = expect_request(s, "APPLICATIONSET 4 LOCATION", ')', 'A');
    assert(q->cursor == 4 && q->number == 2 && !strcmp(q->title, "LOCATION") && !*q->body);
    q = expect_request(s, "MEMBERPROFILE 4 LoCaTiOn  Mixed ", ')', 'A');
    assert(q->cursor == 4 && q->number == 2 && !*q->title && !strcmp(q->body, " Mixed "));
    expect_reply(s, "MEMBERPROFILE 4  LOCATION", "ERR command\r\n");
    expect_reply(s, "MEMBERPROFILE 4 location\tTokyo", "ERR profile field\r\n");
    expect_reply(s, "MEMBERPROFILE 4 1234567890123456789012345678901", "ERR profile field\r\n");
    expect_reply(s, "MEMBERPROFILE 4 12345678901234567890123456789012", "ERR command\r\n");
    q = expect_request(s, "APPLICATIONSET 4 12345678901234567890123456789012", '}', 'a');
    assert(strlen(q->title) == 32 && !*q->body);
    expect_reply(s, "APPLICATIONSET 4 123456789012345678901234567890123", "ERR command\r\n");
    q = expect_request(s, "PROFILESET Location", ')', 'F');
    assert(q->number == 2 && !*q->body);
    q = expect_request(s, "PROFILESET location  Mixed ", ')', 'F');
    assert(q->number == 2 && !strcmp(q->body, " Mixed "));
    q = expect_request(s, "PROFILEFIND LoCaTiOn  Mixed ", 'Z', 10);
    assert(q->scope == 3 && !strcmp(q->title, " Mixed "));
    expect_reply(s, "PROFILEFIND  LOCATION Tokyo", "ERR profile text\r\n");
}

static void test_group_changes(Session *s) {
    const char *unmatched[] = {"SIGOPGROUP", "BOARDGROUP", "SIGOPGROUP\t1 2", "BOARDGROUPX 1 2"};
    for (size_t i = 0; i < sizeof(unmatched) / sizeof(*unmatched); i++) {
        expect_reply(s, unmatched[i], NULL);
    }
    const char *invalid[] = {"BOARDGROUP ",
                             "SIGOPGROUP 1",
                             "BOARDGROUP 01  2 3 CONFIRM",
                             "BOARDGROUP 1 2 3 confirm",
                             "BOARDGROUP 1 2 3 CONFIRM ",
                             "BOARDGROUP 1 2 3\tCONFIRM",
                             "SIGOPGROUP 1 2 ",
                             "BOARDGROUP 1 2 2147483648 CONFIRM",
                             "SIGOPGROUP 1 2 3"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); i++) {
        expect_reply(s, invalid[i], "ERR command\r\n");
    }
    const OperationRequest *q = expect_request(s, "SIGOPGROUP 007 003", '}', 'G');
    assert(q->number == 7 && q->cursor == 3 && !q->audit_actor);
    q = expect_request(s, "BOARDGROUP 007 003 010 CONFIRM", '}', 'g');
    assert(q->number == 7 && q->cursor == 3 && q->audit_actor == 10);
    q = expect_request(s, "GROUPMOVE 003 010 CONFIRM", ')', 'G');
    assert(q->number == 3 && q->cursor == 10 && !q->audit_actor);
}

static void test_member_queries(Session *s) {
    expect_reply(s, "PROFILEID", NULL);
    expect_reply(s, "PROFILESFROM", NULL);
    expect_reply(s, "PROFILE\tName", NULL);
    expect_reply(s, "HANDLEX", NULL);
    const char *invalid[] = {"PROFILE ",
                             "PROFILE  Name",
                             "PROFILE Name More",
                             "PROFILE 123456789012345678901234567890123",
                             "PROFILEID ",
                             "PROFILEID 1000000",
                             "PROFILEID 7 ",
                             "HANDLE x\t",
                             "BIO x\t"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); i++) {
        expect_reply(s, invalid[i], "ERR extended syntax\r\n");
    }
    const OperationRequest *q = expect_request(s, "PROFILE", 'Z', EXTRA_PROFILE);
    assert(!*q->username && !q->number);
    q = expect_request(s, "PROFILE 12345678901234567890123456789012", 'Z', EXTRA_PROFILE);
    assert(!strcmp(q->username, "12345678901234567890123456789012"));
    assert(expect_request(s, "PROFILEID 0999999", 'Z', EXTRA_PROFILE)->number == 999999);
    assert(!*expect_request(s, "HANDLE ", 'Z', EXTRA_HANDLE)->title);
    assert(!*expect_request(s, "BIO", 'Z', EXTRA_BIO)->body);
    assert(!strcmp(expect_request(s, "BIO  Text ", 'Z', EXTRA_BIO)->body, " Text "));
    rtbbs(s)->reading.profile_filter = 1;
    rtbbs(s)->reading.profile_group = 5;
    expect_reply(s, "PROFILESFROM ", "ERR extended syntax\r\n");
    assert(rtbbs(s)->reading.profile_filter == 1 && rtbbs(s)->reading.profile_group == 5);
    q = expect_request(s, "PROFILES", 'Z', EXTRA_PROFILES);
    assert(!q->scope && !q->number && q->cursor == 1 && !strcmp(q->title, "*"));
}

static void test_extended_members(Session *s) {
    expect_reply(s, "BOARDGROUP 1 2 3", "ERR command\r\n");
    const OperationRequest *q = expect_request(s, "BOARDGROUP 1 2 3 CONFIRM", '}', 'g');
    assert(q->number == 1 && q->cursor == 2 && q->audit_actor == 3);
    expect_request(s, "SIGOPGROUP 1 2", '}', 'G');
    expect_reply(s, "SIGOPGROUP 1 2 CONFIRM", "ERR command\r\n");
    expect_request(s, "APPLICATION 4", '}', 'A');
    q = expect_request(s, "APPLICATIONSET 4 LOCATION Tokyo", ')', 'A');
    assert(q->cursor == 4 && !strcmp(q->body, "Tokyo"));
    expect_request(s, "APPLICATIONSET 4 CUSTOM note", '}', 'a');
    expect_request(s, "MEMBERPROFILE 4 location Tokyo", ')', 'A');
    expect_reply(s, "GROUPMOVE 1 2", "ERR profile text\r\n");
    expect_reply(s, "PROFILEVIS location members", "ERR profile text\r\n");
    q = expect_request(s, "PROFILEVIS birthday MONTHDAY", ')', 'V');
    assert(q->number == 8 && q->cursor == 2);
    q = expect_request(s, "PROFILEVIS location MEMBERS", ')', 'V');
    assert(q->cursor == 1);
    expect_reply(s, "PROFILEFIND GROUP 0", "ERR profile text\r\n");
    q = expect_request(s, "PROFILEFIND group 0100", 'Z', EXTRA_PROFILES);
    assert(q->scope == 100 && q->number == 100 && !q->cursor && !strcmp(q->title, "*"));
    expect_reply(s, "PROFILEFIND GROUP 101", "ERR profile text\r\n");
    q = expect_request(s, "PROFILESFROM 4 *", 'Z', EXTRA_PROFILES);
    assert(q->scope == 100 && q->number == 100 && q->cursor == 4);
    q = expect_request(s, "PROFILEFIND handle MiXeD", 'Z', EXTRA_PROFILES);
    assert(q->scope == 1 && !q->number && !q->cursor && !strcmp(q->title, "MiXeD"));
    q = expect_request(s, "PROFILESFROM 8 MiXeD", 'Z', EXTRA_PROFILES);
    assert(q->scope == 1 && !q->number && q->cursor == 8 && !strcmp(q->title, "MiXeD"));
    q = expect_request(s, "PROFILEFIND group 7", 'Z', 10);
    assert(q->scope == 100 && q->number == 7);
    q = expect_request(s, "PROFILESFROM 2 *", 'Z', 10);
    assert(q->scope == 100 && q->number == 7 && q->cursor == 2);
    expect_reply(s, "PROFILESFROM 2*", "ERR extended syntax\r\n");
    q = expect_request(s, "PROFILESFROM 003 Mixed", 'Z', 10);
    assert(q->scope == 100 && q->number == 7 && q->cursor == 3 && !strcmp(q->title, "Mixed"));
    expect_reply(s, "PROFILES ", "ERR extended syntax\r\n");
    q = expect_request(s, "PROFILESFROM 2 *", 'Z', 10);
    assert(!q->scope && !q->number);
    assert(!strcmp(expect_request(s, "PROFILE Reader", 'Z', 7)->username, "Reader"));
    assert(!strcmp(expect_request(s, "HANDLE Name", 'Z', 8)->title, "Name"));
    assert(!strcmp(expect_request(s, "BIO Hello", 'Z', 9)->body, "Hello"));
    expect_request(s, "LOCATION Home", 'Z', 12);
    expect_request(s, "OCCUPATION Engineer", 'Z', 13);
    expect_request(s, "INTERESTS Reading", 'Z', 14);
    expect_request(s, "WEBSITE", 'Z', 15);
    assert(!strcmp(expect_request(s, "CONTACT Mail", 'Z', 16)->body, "Mail"));
    expect_reply(s, "LOCATIONX", NULL);
}

static void check_pages(Session *s) {
    CheckTraversal *check = &rtbbs(s)->reading.check;
    s->core.board = 42;
    expect_reply(s, "CHECKMODE AUTO", "CHECKMODE AUTO\r\n");
    const char *unmatched[] = {"CHECK",
                               "CHECKMODE",
                               "CHECKMODE ",
                               "CHECKMODE  MANUAL",
                               "CHECKMODE manual",
                               "CHECKMODE MANUAL ",
                               "CHECKMODE\tMANUAL"};
    for (size_t i = 0; i < sizeof(unmatched) / sizeof(*unmatched); i++) {
        expect_reply(s, unmatched[i], NULL);
        assert(check->automatic);
    }
    expect_reply(s, "CHECKMODE MANUAL", "CHECKMODE MANUAL\r\n");
    assert(!check->automatic);
    expect_reply(s, "CHECK NEXT", "CHECK END; CHECK DONE to save checkpoint\r\n");
    const OperationRequest *q = expect_request(s, "CHECK ARTICLES SUBTREE", '}', 'N');
    assert(!q->number && !strcmp(q->title, "42:2"));
    check_traversal_begin(check, 0, 17, 50);
    check_traversal_page(check, 1, 33);
    q = expect_request(s, "CHECK NEXT", 'Z', EXTRA_NEWS);
    assert(q->since == 17 && q->until == 50 && q->cursor == 33 && q->scope == 2);
    assert(!strcmp(q->title, "CHECK") && !check->pending);
    expect_reply(s, "CHECK CANCEL", "CHECK CANCELLED\r\n");

    assert(expect_request(s, "CHECK MAIL", '}', 'N')->number == 1);
    check_traversal_begin(check, 1, 18, 51);
    q = expect_request(s, "CHECK NEXT", 'm', 'L');
    assert(q->number == 5 && !q->cursor && !strcmp(q->title, "CHECK"));
    assert(q->since == 18 && q->until == 51 && !check->pending);
    expect_reply(s, "CHECK CANCEL", "CHECK CANCELLED\r\n");

    const char *commands[] = {"CHECK FILES", "CHECK FILES Docs/Sub"};
    const char *keys[] = {"", "Docs/Sub"};
    const char *windows[] = {"@0:18446744073709551615", "Docs/Sub|@0:18446744073709551615"};
    for (size_t i = 0; i < 2; i++) {
        q = expect_request(s, commands[i], '}', 'N');
        assert(q->number == 2 && !strcmp(q->title, keys[i]));
        check_traversal_begin(check, 2, 0, UINT64_MAX);
        check_traversal_page(check, 1, 87);
        q = expect_request(s, "CHECK NEXT", 'Y', VAULT_CMD_NEWS);
        assert(q->cursor == 87 && q->number == 87 && !strcmp(q->body, windows[i]));
        assert(!check->pending && !check->finished);
        check_traversal_page(check, 1, 0);
        q = expect_request(s, "CHECK DONE", '}', 'n');
        assert(q->number == 2 && q->until == UINT64_MAX && !strcmp(q->title, keys[i]));
        assert(!check->committing && check->finished);
        expect_reply(s, "CHECK CANCEL", "CHECK CANCELLED\r\n");
    }
    expect_request(s, "CHECK FILES Docs", '}', 'N');
    check_traversal_begin(check, 2, UINT64_MAX - 1, UINT64_MAX);
    q = expect_request(s, "CHECK NEXT", 'Y', VAULT_CMD_NEWS);
    assert(!strcmp(q->body, "Docs|@18446744073709551614:18446744073709551615"));
    assert(!q->number && q->since == UINT64_MAX - 1 && q->until == UINT64_MAX);
    expect_reply(s, "CHECK CANCEL", "CHECK CANCELLED\r\n");
    *check = (CheckTraversal){0};
}

static void test_article_verbs(Session *s) {
    const char *unmatched[] = {"NEWS",    "NEWSFROM",   "FIND",     "FINDFROM",
                               "SCAN",    "SCANFROM 3", "WITHDRAW", "READGLOBAL",
                               "RETITLE", "INFO\t5",    "INFOX 1"};
    for (size_t i = 0; i < sizeof(unmatched) / sizeof(*unmatched); i++) {
        expect_reply(s, unmatched[i], NULL);
    }
    const char *invalid[] = {"WITHDRAW ",
                             "READGLOBAL ",
                             "RETITLE ",
                             "INFO ",
                             "INFO 3 ",
                             "READGLOBAL 2x",
                             "RETITLE 5 ",
                             "WITHDRAW 4 CONFIRM ",
                             "WITHDRAW 4 confirm",
                             "NEWSFROM ",
                             "NEWS  ALL 2024-02-29"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); i++) {
        expect_reply(s, invalid[i], "ERR extended syntax\r\n");
    }
    assert(!expect_request(s, "INFO", 'Z', EXTRA_BOARD_INFO)->number);
    const OperationRequest *q = expect_request(s, "RETITLE 09  Title ", 'Z', EXTRA_RETITLE);
    assert(q->number == 9 && !strcmp(q->title, " Title "));
    q = expect_request(s, "FINDFROM 005 HERE * Two Words", 'Z', EXTRA_FIND);
    assert(q->cursor == 5 && !q->descending && !strcmp(q->title, "Two Words"));
}

static void test_extended_reading(Session *s) {
    s->core.board = 12;
    expect_reply(s, "CHECKMODE AUTO", "CHECKMODE AUTO\r\n");
    assert(rtbbs(s)->reading.check.automatic);
    const OperationRequest *q = expect_request(s, "CHECK ARTICLES SUBTREE", '}', 'N');
    assert(!strcmp(q->title, "12:2"));
    expect_reply(s, "CHECK DONE", "ERR finish CHECK NEXT first\r\n");
    rtbbs(s)->reading.check.active = 2;
    rtbbs(s)->reading.check.finished = 1;
    q = expect_request(s, "CHECK DONE", '}', 'n');
    assert(q->number == 1 && !rtbbs(s)->reading.check.committing);
    q = expect_request(s, "SCAN DESC HERE * needle", 'Z', 4);
    assert(q->descending && q->cursor == UINT32_MAX && !rtbbs(s)->reading.reader.active);
    q = expect_request(s, "NEWSFROM 2 ALL 2024-02-29", 'Z', 11);
    assert(q->scope == 1 && q->cursor == 2);
    assert(expect_request(s, "INFO 4", 'Z', 6)->number == 4);
    assert(expect_request(s, "READGLOBAL 7", 'Z', 5)->number == 7);
    q = expect_request(s, "FIND HERE * needle", 'Z', 3);
    assert(!strcmp(q->title, "needle") && q->cursor == 1);
    q = expect_request(s, "FINDFROM 19 SUBTREE alice Mixed Case", 'Z', 3);
    assert(q->cursor == 19 && q->scope == 2 && !strcmp(q->username, "alice"));
    assert(!strcmp(q->title, "Mixed Case"));
    q = expect_request(s, "NEWS HERE 2024-02-29", 'Z', 11);
    assert(q->cursor == 1 && !q->scope && !strcmp(q->title, "2024-02-29"));
    q = expect_request(s, "SCAN ASC ALL * word", 'Z', 4);
    assert(q->cursor == 1 && !q->descending && q->scope == 1);
    q = expect_request(s, "RETITLE 3 New title", 'Z', 2);
    assert(q->number == 3 && !q->cursor && !strcmp(q->title, "New title"));
    expect_reply(s, "WITHDRAW 3 YES", "ERR extended syntax\r\n");
    assert(!expect_request(s, "WITHDRAW 3", 'Z', 1)->cursor);
    assert(expect_request(s, "WITHDRAW 3 CONFIRM", 'Z', 1)->cursor == 1);
    s->core.board_enabled = 0;
    expect_reply(s, "NEWS 2023-02-29", "ERR extended syntax\r\n");
    expect_reply(s, "FINDFROM 2HERE * word", "ERR extended syntax\r\n");
    expect_reply(s, "NEWSFROM 2ALL 2024-02-29", "ERR extended syntax\r\n");
    expect_reply(s, "FINDFROM 2", "ERR extended syntax\r\n");
    expect_reply(s, "NEWSFROM ALL 2024-02-29", "ERR extended syntax\r\n");
    expect_reply(s, "FINDFROM 19 ALL * word", "ERR no board\r\n");
    expect_reply(s, "INFO 4", "ERR no board\r\n");
    expect_reply(s, "INFOX", NULL);
}

/** A terminal mode change is visible immediately, even if the worker is busy.
 * Guests keep only the local change. */
static void menu_modes(Session *s) {
    static const char *const commands[] = {"MENUMODE BEGINNER", "MENUMODE STANDARD",
                                           "MENUMODE EXPERT"};
    ExtendedTrace *trace = s->connection.io.context;
    SessionPresentation *presentation = &rtbbs(s)->presentation;
    for (int member = 0; member <= 1; member++) {
        s->core.user = member;
        for (int mode = 0; mode < 3; mode++) {
            memset(trace, 0, sizeof(*trace));
            presentation->menu_shown = 1;
            char line[32];
            strcpy(line, commands[mode]);
            assert(session_impl_menu_settings_command(s, line));
            assert(presentation->menu_mode == mode && !presentation->menu_shown);
            if (member) {
                assert(trace->request.op == '}' && trace->request.action == 'v');
                assert(trace->request.number == (uint32_t)mode);
                assert(!strcmp(trace->reply, "ERR board busy\r\n"));
            } else {
                assert(!trace->request.op && !strcmp(trace->reply, "MENU MODE CHANGED\r\n"));
            }
        }
    }
    memset(trace, 0, sizeof(*trace));
    presentation->menu_shown = 1;
    assert(session_impl_menu_settings_command(s, (char[]){"MENUMODE expert"}));
    assert(!trace->request.op && !strcmp(trace->reply, "ERR command\r\n"));
    assert(presentation->menu_mode == 2 && presentation->menu_shown);
}

void session_extended_test(void) {
    static const SessionUiAdapter observer = {.prepare_request = observe_extended,
                                              .emit = capture_extended};
    Session *s = calloc(1, sizeof(*s));
    SessionRtbbsState *ui = calloc(1, sizeof(*ui));
    ExtendedTrace *trace = calloc(1, sizeof(*trace));
    if (!s || !ui || !trace) {
        abort();
    }
    s->ui_binding.state = ui;
    s->ui_binding.active = &observer;
    s->connection.io.context = trace;
    s->connection.binary_allowed = s->connection.zmodem_available = 1;
    s->core.user = s->core.active = s->core.board_enabled = 1;
    /* Reject requests only after the adapter has observed the prepared arguments. */
    s->core.wake = 1;
    test_vault_dispatch(s);
    test_extended_vault(s);
    test_vault_metadata(s);
    test_extended_transfer(s);
    test_member_profile_target(s);
    test_profile_commands(s);
    test_profile_arguments(s);
    test_group_changes(s);
    test_member_queries(s);
    test_extended_members(s);
    check_pages(s);
    test_article_verbs(s);
    test_extended_reading(s);
    s->core.board_enabled = 1;
    test_vault_settings(s);
    menu_modes(s);
    test_vault_password_input(s);
    free(trace);
    free(ui);
    free(s);
}
