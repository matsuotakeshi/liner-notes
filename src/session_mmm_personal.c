#include "session_mmm_internal.h"
#include "zmodem_host.h"
#include <openssl/crypto.h>
#include <string.h>

_Static_assert((int)MMM_PFILE_MAX == (int)ZHOST_PERSONAL_MAX, "Personal file limits differ");

/* Zero denotes text. The offset keeps an empty binary file available for -get. */
static size_t personal_size(const MmmUi *m) {
    return m->binary_size_plus_one ? m->binary_size_plus_one - 1 : strlen(m->pfile);
}

int mmm_pfile_replace(MmmUi *m, const char *data, size_t size) {
    if (size > MMM_PFILE_MAX || (size && !data)) {
        return 0;
    }
    OPENSSL_cleanse(m->pfile, sizeof(m->pfile));
    if (size) {
        memcpy(m->pfile, data, size);
    }
    return 1;
}

/* Only a completed replacement changes the transfer format. */
static int replace_personal_file(MmmUi *m, const char *data, size_t size, int binary) {
    if (!mmm_pfile_replace(m, data, size)) {
        return 0;
    }
    m->binary_size_plus_one = binary ? size + 1 : 0;
    return 1;
}

const char *mmm_personal_source(const Session *s, size_t *size) {
    const MmmUi *m = mmm_view(s);
    if (!m->binary_size_plus_one) {
        return NULL;
    }
    *size = personal_size(m);
    return m->pfile;
}

int mmm_personal_receive(Session *s, const char *text, size_t size) {
    int binary = s->connection.zmodem_receive == ZHOST_RECEIVE_BINARY;
    if (!text || size > MMM_PFILE_MAX || (!binary && memchr(text, 0, size))) {
        return 0;
    }
    return replace_personal_file(mmm_state(s), text, size, binary);
}

int mmm_pfile_require_text(Session *s) {
    if (mmm_view(s)->binary_size_plus_one) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_BINARY, NULL);
        return 0;
    }
    return 1;
}

void mmm_pfile_append(Session *s, const char *text, size_t size) {
    if (!mmm_pfile_require_text(s)) {
        return;
    }
    MmmUi *m = mmm_state(s);
    size_t used = personal_size(m);
    if (size > MMM_PFILE_MAX - used) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_FULL, NULL);
        return;
    }
    memcpy(m->pfile + used, text, size);
    m->pfile[used + size] = 0;
    session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_SAVED, NULL);
}

static void personal_usage(Session *s, const MmmUi *m) {
    const DisplayListRow row = {.size = (uint32_t)personal_size(m)};
    const DisplayMenuView usage = {.row = &row, .list = {.size_limit = MMM_PFILE_MAX}};
    session_display_menu_or_notice(s, DISPLAY_PERSONAL_FILE_USAGE, &usage);
    session_display_menu_or_notice(s,
                                   m->binary_size_plus_one ? DISPLAY_GUIDE_PERSONAL_BINARY
                                                           : DISPLAY_GUIDE_PERSONAL_COMMANDS,
                                   NULL);
}

void mmm_pfile_command(Session *s, const char *arg) {
    MmmUi *m = mmm_state(s);
    MmmPfileInput input = mmm_pfile_parse(arg);
    switch (input.action) {
    case MMM_PFILE_USAGE:
        personal_usage(s, m);
        return;
    case MMM_PFILE_RECEIVE_TEXT:
        mmm_pfile_receive(s, input.bytes);
        return;
    case MMM_PFILE_RECEIVE_BINARY:
    case MMM_PFILE_SEND_BINARY: {
        int sending = input.action == MMM_PFILE_SEND_BINARY;
        if (s->connection.transfer_protocol || (sending && !m->binary_size_plus_one)) {
            session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_BINARY_USAGE, NULL);
            return;
        }
        mmm_ui_transfer(s, sending ? ZHOST_SEND_BINARY : ZHOST_RECEIVE_BINARY, 0, "");
        return;
    }
    case MMM_PFILE_CLEAR:
        replace_personal_file(m, NULL, 0, 0);
        session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_CLEARED, NULL);
        return;
    case MMM_PFILE_SHOW:
    case MMM_PFILE_EDIT:
    case MMM_PFILE_INVALID:
        /* A binary file takes precedence over syntax help for text commands. */
        break;
    }
    if (!mmm_pfile_require_text(s)) {
        return;
    }
    if (input.action == MMM_PFILE_SHOW) {
        session_impl_queue_text(s, m->pfile);
    } else if (input.action == MMM_PFILE_EDIT) {
        mmm_pfile_edit(m);
    } else {
        mmm_bad_service_command(s);
    }
}
