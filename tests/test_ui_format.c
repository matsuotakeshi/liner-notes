#include "ui.h"
#include "menu.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    MessageId ids[8];
    unsigned count, reject_at;
    uint32_t item, related, next, replies, latest;
    int footer;
    char title[128];
} Trace;

/* Only retain copies of values supplied for the duration of the callback. */
static int capture(void *context, MessageId id, const UiReplyData *data, char *out, size_t size) {
    Trace *trace = context;
    assert(trace->count < sizeof(trace->ids) / sizeof(*trace->ids));
    trace->ids[trace->count++] = id;
    if (trace->count == trace->reject_at || size < 2) {
        return 0;
    }
    if (data->title) {
        snprintf(trace->title, sizeof(trace->title), "%s", data->title);
        trace->item = data->item;
        trace->related = data->related;
        trace->replies = data->replies;
        trace->latest = data->number;
        trace->footer = data->footer;
    }
    trace->next = data->next;
    strcpy(out, data->footer ? "]" : "[");
    return 1;
}

static void article_and_preview(Language language) {
    const char *article =
        "ARTICLE 17 PARENT 9 AUTHOR Test HIDDEN 1\r\nTITLE abc\r\nBODY 3\r\nXYZextra";
    Ui ui = {.language = language, .view = UI_LIST, .next = 99};
    char out[2048];
    Trace trace = {0};
    assert(ui_format_with_renderer(&ui, article, out, sizeof(out), capture, &trace));
    assert(ui.view == UI_ARTICLE && !ui.next);
    assert(trace.count == 3 && trace.ids[0] == MSG_INSPECT_HIDDEN);
    assert(trace.ids[1] == MSG_ARTICLE && trace.ids[2] == MSG_ARTICLE && trace.footer);
    assert(trace.item == 17 && trace.related == 9 && !strcmp(trace.title, "abc"));
    assert(strstr(out, "[XYZ]") && !strstr(out, "extra"));

    const char *preview = "PREVIEW PARENT 4 AUTHOR Test\r\nTITLE title\r\nBODY 3\r\nABC";
    ui.view = UI_TREE;
    ui.next = 7;
    trace = (Trace){0};
    assert(ui_format_with_renderer(&ui, preview, out, sizeof(out), capture, &trace));
    assert(!strcmp(out, "[ABC]") && trace.ids[0] == MSG_PREVIEW);
    assert(ui.view == UI_TREE && ui.next == 7);
    assert(!ui_format(&ui, "ARTICLE 8 PARENT 0 AUTHOR Test\r\nTITLE x\r\nBODY 4\r\nABC", out,
                      sizeof(out)));
    assert(ui.view == UI_TREE && ui.next == 7 && !out[0]);
    trace = (Trace){.reject_at = 1};
    assert(!ui_format_with_renderer(&ui, preview, out, sizeof(out), capture, &trace));
    assert(trace.count == 1 && !out[0]);
}

static void lists(Language language) {
    Ui ui = {.language = language};
    char out[2048];
    Trace trace = {0};
    const char *notes = "NOTES UNREAD board\r\n#11 replies=2 latest=25 updated=unknown unread=1 "
                        "Test thread\r\nEND NEXT 17\r\n";
    assert(ui_format_with_renderer(&ui, notes, out, sizeof(out), capture, &trace));
    assert(ui.view == UI_NOTES && ui.notes_unread && ui.next == 17);
    assert(trace.count == 3 && trace.ids[0] == MSG_NOTES_UNREAD && trace.ids[1] == MSG_NOTE_ROW);
    assert(trace.ids[2] == MSG_READ_ARTICLE && trace.next == 17);
    assert(trace.item == 11 && trace.latest == 25 && trace.replies == 2);
    assert(!strcmp(trace.title, "Test thread"));
    trace = (Trace){.reject_at = 2};
    assert(!ui_format_with_renderer(&ui, notes, out, sizeof(out), capture, &trace));
    assert(trace.count == 2 && ui.next == 17);
    assert(ui_format(&ui, "AUDIT 2 ARTICLE 7 ACTORID 9\r\nEND NEXT 1\r\n", out, sizeof(out)));
    assert(ui.view == UI_AUDIT && ui.audit_article == 7 && ui.audit_actor == 9 && ui.next == 1);
    assert(ui_format(&ui, "AUDIT 2\r\nEND NEXT 0\r\n", out, sizeof(out)));
    assert(!ui.audit_article && !ui.audit_actor && !ui.next);
    assert(
        ui_format(&ui, "TREE 3\r\n #9 parent=2 depth=13 deep\r\nEND NEXT 5\r\n", out, sizeof(out)));
    assert(ui.view == UI_TREE && ui.tree == 3 && ui.next == 5);
    assert(strstr(out, "                        9  deep"));
    assert(!ui_format(&ui, "BOARDS", out, sizeof(out)));
    assert(ui.view == UI_BOARDS && !ui.next);
}

static void files_and_reports(Language language) {
    Ui ui = {.language = language};
    char out[2048];
    const char *search = "FILESEARCH Example\r\nFILEITEM 2 16 File.txt\r\nEND NEXT 42\r\n";
    assert(ui_format(&ui, search, out, sizeof(out)));
    assert(ui.view == UI_FILES && ui.file_mode == 1 && ui.next == 42);
    assert(!strcmp(ui.file_query, "Example") && strstr(out, "File.txt"));
    char mixed[2048];
    const char *rows = "FILESEARCH Example\r\nFILEITEM 2 16 File.txt\rEND NEXT 42";
    assert(ui_format(&ui, rows, mixed, sizeof(mixed)));
    assert(ui.next == 42 && !strcmp(mixed, out));
    assert(ui_format(&ui, "FILE 2 16 abc\r\nNAME File.txt\r\nDESCRIPTION sample\r\n", out,
                     sizeof(out)));
    assert(ui.next == 42 && ui.file_mode == 1 && strstr(out, "sample"));
    assert(!ui_format(&ui, "FILE 2 16 abc\r\nNAME File.txt\r\n", out, sizeof(out)));
    assert(!ui_format(&ui, "FILEAUDIT\r\nbad row\r\nEND NEXT 3\r\n", out, sizeof(out)));
    assert(ui.view == UI_FILEAUDIT && !ui.next);
    assert(ui_format(&ui, "FILESTATS\r\nDOWNLOADCOUNT 9 4294967297\r\nEND NEXT 7\r\n", out,
                     sizeof(out)));
    assert(strstr(out, "4294967297") && !ui.next);
    assert(ui_format(&ui, "FILETEXT 9 0\r\ntext\r\nEND TEXT NEXT 2\r\nend\r\nEND TEXT NEXT 0\r\n",
                     out, sizeof(out)));
    assert(strstr(out, "text\r\nEND TEXT NEXT 2\r\nend\r\n"));
}

static void member_rows(Language language) {
    Ui ui = {.language = language};
    const char *statuses[] = {"pending", "suspended", "active"};
    for (size_t i = 0; i < sizeof(statuses) / sizeof(*statuses); i++) {
        char row[80], list[160], one[512], many[2048];
        snprintf(row, sizeof(row), "MEMBER 5 Test %s\r\n", statuses[i]);
        snprintf(list, sizeof(list), "MEMBERS\r\n%sEND NEXT 3\r\n", row);
        assert(ui_format(&ui, row, one, sizeof(one)));
        assert(ui_format(&ui, list, many, sizeof(many)));
        assert(strstr(one, "Test") && strstr(many, one));
        assert(ui.view == UI_MEMBERS && ui.next == 3);
    }
}

static void removal_messages(Language language) {
    Ui ui = {.language = language};
    const char *ja[] = {"申請を却下", "申請を削除", "退会", "削除しました", "削除しました"};
    const char *en[] = {"application rejected", "application deleted", "membership retired",
                        "deleted", "deleted"};
    for (unsigned kind = 1; kind <= 5; kind++) {
        char row[64];
        char out[256];
        snprintf(row, sizeof(row), "MEMBER REMOVED 9 KIND %u\r\n", kind);
        assert(ui_format(&ui, row, out, sizeof(out)));
        assert(strstr(out, "#9"));
        assert(strstr(out, language == LANGUAGE_JA ? ja[kind - 1] : en[kind - 1]));
    }
}

static void compatibility(Language language) {
    Ui ui = {.language = language, .view = UI_ARTICLE, .next = 3};
    char out[2048];
    assert(ui_format(&ui, "DRAFT LINES 1\r\nTITLE Example\r\nLINE MiXeD\r\nEND DRAFT\r\n", out,
                     sizeof(out)));
    assert(strstr(out, "Example") && strstr(out, "MiXeD"));
    char mixed[2048];
    const char *draft = "DRAFT LINES 1\r\nTITLE Example\rLINE MiXeD\nEND DRAFT";
    assert(ui_format(&ui, draft, mixed, sizeof(mixed)));
    assert(!strcmp(mixed, out));
    assert(!ui_format(&ui, "DRAFT LINES 1", out, sizeof(out)));
    assert(ui_format(&ui, "ERR vault storage\r\n", out, sizeof(out)));
    assert(strstr(out, ui_text(&ui, MSG_ERR_VAULT_STORAGE)));
    assert(ui_format(&ui, "ERR other\r\nignored", out, sizeof(out)));
    assert(!strcmp(out, "\r\nERR other\r\n"));
    const char *unknown = "OTHER 12\r\nbody\r\n";
    assert(ui_format(&ui, unknown, out, strlen(unknown) + 1));
    assert(!strcmp(out, unknown));
    assert(!ui_format(&ui, unknown, out, strlen(unknown)));
    assert(!ui_format(&ui, "LOGGED OUT", out, 0));
    assert(ui.view == UI_ARTICLE && ui.next == 3);
    assert(ui_format(&ui, "LOGGED OUT", out, sizeof(out)));
    assert(ui.view == UI_HOME && !ui.next);
}

/* Older files may omit the insertion point or contain it twice. */
static void role_hints(void) {
    assert(menu_load("tests/fixtures/ui-format", 1));
    Ui ui = {.language = LANGUAGE_EN};
    assert(!strcmp(ui_menu(&ui, 0, "hint\r\n"), "start\r\nhint\r\nend\r\n"));
    assert(!strcmp(ui_menu(&ui, 1, "hint\r\n"), "start\r\nadmin\r\nhint\r\nend\r\n"));
    ui.language = LANGUAGE_JA;
    assert(!strcmp(ui_menu(&ui, 0, "hint\r\n"), "start\r\nend\r\nhint\r\n"));
    static char too_large[16385];
    memset(too_large, 'x', sizeof(too_large) - 1);
    assert(!ui_menu(&ui, 1, too_large));
    ui.language = LANGUAGE_EN;
    assert(!ui_menu(&ui, 1, too_large));
}

static void login_documents(void) {
    const char *dir = "tests/fixtures/ui-format/login";
    assert(login_text_load(dir));
    assert(login_text(0) && !*login_text(0));
    assert(login_text(1) && !strcmp(login_text(1), "News\r\n"));
    assert(!login_text(2));
    assert(banner_load("tests/fixtures/ui-format/login/systemnews.txt"));
    assert(banner_text() && !strcmp(banner_text(), login_text(1)));
    assert(banner_load("tests/fixtures/ui-format/login/welcome.txt"));
    assert(banner_text() && !*banner_text());
    assert(banner_load("tests/fixtures/ui-format/login/missing.txt"));
    assert(!banner_text());
    assert(login_text_load("tests/fixtures/ui-format"));
    assert(!login_text(0) && !login_text(1) && !login_text(2));
}

static void resource_loading(void) {
    assert(menu_load("menus", 1));
    const char *board = menu_section_text(LANGUAGE_EN, 0);
    assert(board && *board);
    char expected[8192];
    strcpy(expected, board);
    /* A custom main menu may omit the optional section files. */
    assert(menu_load("tests/fixtures/ui-format", 1));
    board = menu_section_text(LANGUAGE_EN, 0);
    assert(board && !strcmp(board, expected));
    assert(!menu_section_text(LANGUAGE_EN, 6));
    assert(banner_load("tests/fixtures/ui-format/en.txt"));
    assert(banner_text() && !strcmp(banner_text(), menu_text(LANGUAGE_EN)));
    assert(help_load("help", 1) && help_explicit());
    for (int language = 0; language < LANGUAGE_COUNT; language++) {
        const char *index = help_text(language, "");
        const char *talk = help_text(language, "TALK");
        assert(index && !strcmp(index, help_text(language, "INDEX")));
        assert(talk && !strcmp(talk, help_text(language, "CHAT")));
    }
    assert(help_load("tests/fixtures/ui-format", 0) && !help_explicit());
    assert(!help_text(LANGUAGE_EN, "CHAT") && !help_text(LANGUAGE_JA, "INDEX"));
}

int main(void) {
    login_documents();
    resource_loading();
    role_hints();
    for (int language = 0; language < LANGUAGE_COUNT; language++) {
        article_and_preview(language);
        lists(language);
        files_and_reports(language);
        member_rows(language);
        removal_messages(language);
        compatibility(language);
    }
    return 0;
}
