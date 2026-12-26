/* The reply layer receives no store handles and no authority to fetch a body. */
#include "board_mail_pages.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static BoardRequest request;
static BoardResult result;

static void reset_result(int structured, unsigned scope) {
    memset(&request, 0, sizeof(request));
    memset(&result, 0, sizeof(result));
    result.structured = request.structured = structured;
    request.scope = scope;
}

static void check_listing(void) {
    MailPage page = {.count = 1,
                     .unread = 4,
                     .next = 25,
                     .rows = {{.id = 12, .from = "A", .to = "B", .read = 1, .title = "%s"}}};
    reset_result(1, 0);
    request.number = MAIL_LIST_SEARCH;
    strcpy(request.title, "term");
    board_reply_mail_list(&request, &result, &page);
    assert(!strcmp(result.text,
                   "MAIL SEARCH term UNREAD 4\r\nMAIL ROW 12 A B 1 %s\r\nMAIL END NEXT 25\r\n"));
    assert(result.feedback.page_found && result.feedback.page_next == 25 && result.mail_next == 25);
    page.rows[0].id = 2;
    assert(result.page.kind == OPERATION_PAGE_MAIL && result.page.data.mail.rows[0].id == 12);
    assert(!result.draft_body[0] && !result.content.kind);

    reset_result(0, 0);
    page.count = 0;
    page.next = 0;
    board_reply_mail_list(&request, &result, &page);
    assert(!strcmp(result.text, "MAIL LIST UNREAD 4\r\nMAIL END NEXT 0\r\n"));
    assert(result.page.kind == OPERATION_PAGE_NONE && result.feedback.page_found);
}

static void check_files(void) {
    MailFilePage page = {.count = 2,
                         .next = 8,
                         .rows = {{.id = 3, .size = 20, .active = 1, .name = "-"},
                                  {.id = 7, .size = 14, .name = "notes.txt"}}};
    reset_result(1, 0);
    board_reply_mail_files(&request, &result, &page);
    assert(!strcmp(result.text,
                   "MAIL FILES\r\nMAILFILE 3 SIZE 20 STATE ACTIVE NAME -\r\n"
                   "MAILFILE 7 SIZE 14 STATE READY NAME notes.txt\r\nEND MAILFILES NEXT 8\r\n"));
    assert(result.page.kind == OPERATION_PAGE_MAIL_FILES && result.mail_next == 8);
    assert(!result.feedback.page_found && !result.feedback.page_next);
    assert(result.page.data.mail_files.rows[1].id == 7);
}

/* The draft keeps slots. The content view lists only available metadata.
 * Both keep attachment IDs and show an unavailable line in the same place. */
static void check_attachments(void) {
    OperationMailDraft detail = {.draft = {.revision = 9,
                                           .recipient = "B",
                                           .title = "draft",
                                           .attachments = {.count = 3, .ids = {3, 4, 5}}},
                                 .files = {{.id = 3, .size = 1, .name = "first"},
                                           {0},
                                           {.id = 5, .size = 2, .name = "last"}}};
    const char lines[] = "MAIL ATTACHMENT 3 SIZE 1 NAME first\r\nMAIL ATTACHMENT unavailable\r\n"
                         "MAIL ATTACHMENT 5 SIZE 2 NAME last\r\n";
    reset_result(1, 0);
    board_reply_mail_draft(&request, &result, &detail);
    assert(!strncmp(result.text, lines, strlen(lines)));
    assert(!strcmp(result.text + strlen(lines), "MAIL DRAFT 9 TO B REPLY 0 TITLE draft\r\n"));
    assert(result.page.kind == OPERATION_PAGE_MAIL_DRAFT);
    assert(!result.page.data.mail_draft.files[1].id &&
           result.page.data.mail_draft.files[2].id == 5);
    assert(result.page.data.mail_draft.draft.attachments.ids[1] == 4);
    assert(!result.content.file_count && !result.draft_body[0]);

    MailRead item = {.message = {.id = 10, .from = "A", .to = "B", .parent = 6, .title = "100%"},
                     .attachments = detail.draft.attachments};
    for (int typed = 0; typed <= 1; typed++) {
        reset_result(typed, 0);
        strcpy(result.draft_body, "text\r\n");
        board_reply_mail_item(&request, &result, &item, detail.files);
        assert(!strncmp(result.text, lines, strlen(lines)));
        assert(!strcmp(result.text + strlen(lines), "MAIL ITEM 10 FROM A TO B READ 0 REPLY 6\r\n"
                                                    "TITLE 100%\r\nBODY\r\ntext\r\nMAIL END\r\n"));
        if (typed) {
            assert(result.content.kind == 2 && result.content.size == 6);
            assert(result.mail_attachments.count == 3 && result.mail_attachments.ids[1] == 4);
            assert(result.content.file_count == 2);
            assert(result.content.files[0].id == 3 && result.content.files[1].id == 5);
        } else {
            assert(!result.content.kind && !result.content.file_count &&
                   !result.mail_attachments.count);
        }
    }

    for (unsigned scope = 1; scope <= 2; scope++) {
        reset_result(1, scope);
        Language language = scope == 2 ? LANGUAGE_EN : LANGUAGE_JA;
        board_reply_mail_item(&request, &result, &item, detail.files);
        assert(strstr(result.text, message_text(language, MSG_MAIL_ATTACHMENT_MISSING)));
        assert(!strstr(result.text, "MAIL ATTACHMENT unavailable"));
        assert(result.content.file_count == 2);
    }
}

static void check_batch(void) {
    for (int typed = 0; typed <= 1; typed++) {
        reset_result(typed, 0);
        MailAttachments attachments = {.count = 3, .ids = {29, 7, 42}};
        board_reply_mail_batch(&result, &attachments);
        attachments.ids[0] = 0;
        assert(result.feedback.mail_batch && result.feedback.count == 3);
        assert(result.feedback.ids[0] == 29 && result.feedback.ids[1] == 7 &&
               result.feedback.ids[2] == 42 && !result.feedback.ids[3]);
        assert(!strcmp(result.text, "MAILBATCH 29 7 42\r\n"));
        assert(!result.content.kind && result.page.kind == OPERATION_PAGE_NONE);
    }

    reset_result(1, 0);
    MailAttachments full = {.count = MAIL_ATTACH_MAX};
    for (unsigned i = 0; i < full.count; i++) {
        full.ids[i] = UINT32_MAX - i;
    }
    board_reply_mail_batch(&result, &full);
    assert(result.feedback.count == MAIL_ATTACH_MAX);
    assert(!memcmp(result.feedback.ids, full.ids, sizeof(full.ids)));
    const char prefix[] = "MAILBATCH 4294967295 ";
    assert(!strncmp(result.text, prefix, sizeof(prefix) - 1));
    assert(!strcmp(result.text + strlen("MAILBATCH") + 11 * MAIL_ATTACH_MAX, "\r\n"));
}

int main(void) {
    check_listing();
    check_files();
    check_attachments();
    check_batch();
    puts("PASS: mail pages, attachment positions and localized missing files");
    return 0;
}
