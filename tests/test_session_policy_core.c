#include "session_policy_core.h"
#include "download_protocol.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static void protocol_selection(void) {
    static const char *const lower[] = {"zmodem", "xmodem", "ymodem",     "ymodem-g",
                                        "mlink",  "text",   "xmodem-sum", "xmodem-1k"};
    const PersonalTextMode personal[] = {
        PERSONAL_TEXT_NO_SIZE,     PERSONAL_TEXT_EXACT_SIZE,  PERSONAL_TEXT_NO_SIZE,
        PERSONAL_TEXT_UNSUPPORTED, PERSONAL_TEXT_UNSUPPORTED, PERSONAL_TEXT_UNSUPPORTED,
        PERSONAL_TEXT_EXACT_SIZE,  PERSONAL_TEXT_EXACT_SIZE,
    };
    unsigned selected = 99;
    for (unsigned i = 0; i < sizeof(lower) / sizeof(lower[0]); i++) {
        assert(!strcmp(transfer_protocol_name(i, TRANSFER_LOWER), lower[i]));
        assert(transfer_protocol_parse(lower[i], TRANSFER_LOWER, &selected) && selected == i);
        assert(!transfer_protocol_parse(lower[i], TRANSFER_UPPER, &selected));
        assert(!transfer_protocol_parse(transfer_protocol_name(i, TRANSFER_UPPER), TRANSFER_LOWER,
                                        &selected));
        assert(!transfer_protocol_parse("M-LINK", TRANSFER_UPPER, &selected));
        assert(!transfer_protocol_parse("", TRANSFER_LOWER, &selected));
        assert(selected == i);
        assert(transfer_personal_text_mode(i) == personal[i]);
        assert(transfer_single_file_only(i) == (i == 1 || i >= 5));
    }
    assert(!transfer_protocol_name(8, TRANSFER_LOWER));
    assert(!transfer_protocol_name((unsigned)-1, TRANSFER_UPPER));
    assert(transfer_single_file_only(8));
    assert(transfer_personal_text_mode(8) == PERSONAL_TEXT_UNSUPPORTED);
    assert(transfer_personal_text_mode((unsigned)-1) == PERSONAL_TEXT_UNSUPPORTED);
}

static void receipt_protocols(void) {
    static const char *const upper[] = {"ZMODEM", "XMODEM", "YMODEM",     "YMODEM-G",
                                        "MLINK",  "TEXT",   "XMODEM-SUM", "XMODEM-1K"};
    static const DownloadProtocol worker[] = {
        DOWNLOAD_ZMODEM, DOWNLOAD_XMODEM, DOWNLOAD_YMODEM,     DOWNLOAD_YMODEM_G,
        DOWNLOAD_MLINK,  DOWNLOAD_TEXT,   DOWNLOAD_XMODEM_SUM, DOWNLOAD_XMODEM_1K,
    };
    unsigned index = 99;
    assert(!transfer_protocol_parse("LINE", TRANSFER_UPPER, &index) && index == 99);
    assert(DOWNLOAD_LINE == 0 && DOWNLOAD_PROTOCOL_COUNT == 9);
    assert(!strcmp(download_protocol_name(0), "LINE"));
    for (unsigned i = 0; i < sizeof(upper) / sizeof(*upper); i++) {
        assert(transfer_protocol_parse(upper[i], TRANSFER_UPPER, &index) && index == i);
        assert(!strcmp(transfer_protocol_name(i, TRANSFER_UPPER), upper[i]));
        assert(worker[i] == i + 1 && download_protocol_parse(upper[i]) == worker[i]);
        assert(!strcmp(download_protocol_name(worker[i]), upper[i]));
        const char *lower = transfer_protocol_name(i, TRANSFER_LOWER);
        assert(download_protocol_parse(lower) == DOWNLOAD_PROTOCOL_COUNT);
    }
}

static void selected_transfer_modes(void) {
    for (unsigned protocol = 0; protocol <= 8; protocol++) {
        const int single = protocol == 1 || protocol >= 5;
        for (unsigned mode = 0; mode <= 15; mode++) {
            TransferSelection expected = TRANSFER_SELECTION_OK;
            if ((mode == 7 || mode == 12) && protocol) {
                expected = TRANSFER_NEEDS_ZMODEM;
            } else if ((mode == 2 || mode == 6 || mode == 10 || mode == 11) && single) {
                expected = TRANSFER_NEEDS_BATCH;
            }
            assert(transfer_check_selection((int)mode, protocol) == expected);
        }
    }
}

int main(void) {
    selected_transfer_modes();
    protocol_selection();
    receipt_protocols();
    const int modes[] = {0, 'a', 'g', 'f', 'v', 'w', 'b', 'o', 'p', 'c'};
    const PasswordAction valid[] = {
        PASSWORD_NONE,         PASSWORD_ACCOUNT,  PASSWORD_ACCOUNT,      PASSWORD_FILE_UNLOCK,
        PASSWORD_FILE_CONFIRM, PASSWORD_MISMATCH, PASSWORD_BOARD_UNLOCK, PASSWORD_STORE_OLD,
        PASSWORD_STORE_NEW,    PASSWORD_MISMATCH};
    for (unsigned i = 0; i < sizeof(modes) / sizeof(*modes); i++) {
        for (int menu = 0; menu <= 1; menu++) {
            int mode = modes[i];
            assert(password_flow_action(mode, menu, 0, 8, 0, 0) == valid[i]);
            assert(password_flow_action(mode, menu, 0, 128, 0, 0) == valid[i]);
            const size_t invalid[] = {0, 7, 129, SIZE_MAX};
            for (unsigned n = 0; n < 4; n++) {
                assert(password_flow_action(mode, menu, 0, invalid[n], 1, 1) ==
                       (mode ? PASSWORD_LENGTH : PASSWORD_NONE));
            }
            assert(password_flow_action(mode, menu, 1, 7, 0, 0) ==
                   (!mode                                     ? PASSWORD_NONE
                    : (!menu && (mode == 'a' || mode == 'g')) ? PASSWORD_LENGTH
                                                              : PASSWORD_CANCEL));
        }
    }
    assert(password_flow_action('p', 1, 0, 8, 1, 0) == PASSWORD_UNCHANGED);
    assert(password_flow_action('p', 1, 0, 8, 0, 1) == PASSWORD_STORE_NEW);
    assert(password_flow_action('c', 1, 0, 8, 0, 1) == PASSWORD_CHANGE);
    assert(password_flow_action('w', 0, 0, 8, 0, 1) == PASSWORD_FILE_CHANGE);
    for (int menu = 0; menu <= 1; menu++) {
        assert(password_flow_action('w', menu, 1, 7, 1, 1) == PASSWORD_CANCEL);
        assert(password_flow_action('w', menu, 0, 129, 1, 1) == PASSWORD_LENGTH);
        assert(password_flow_action('w', menu, 0, 128, 1, 0) == PASSWORD_MISMATCH);
        assert(password_flow_action('c', menu, 0, 128, 1, 0) == PASSWORD_MISMATCH);
    }
    /* Cancellation and size errors must precede even a matching confirmation. */
    assert(password_flow_action('c', 1, 1, 8, 1, 1) == PASSWORD_CANCEL);
    assert(password_flow_action('c', 1, 0, 129, 1, 1) == PASSWORD_LENGTH);
    const TransferNotice received[] = {
        TRANSFER_SENT,        TRANSFER_RECEIVED,    TRANSFER_BATCH_SENT,  TRANSFER_RECEIVED,
        TRANSFER_MAIL_UPLOAD, TRANSFER_SENT,        TRANSFER_VAULT_BATCH, TRANSFER_RECEIVED,
        TRANSFER_MAIL_UPLOAD, TRANSFER_VAULT_BATCH, TRANSFER_BATCH_SENT,  TRANSFER_MAIL_BATCH,
        TRANSFER_MAIL_BATCH,  TRANSFER_RECEIVED,    TRANSFER_RECEIVED,    TRANSFER_RECEIVED};
    for (int mode = 0; mode < 16; mode++) {
        assert(transfer_notice(1, mode, 0, 0) == received[mode]);
        assert(transfer_notice(0, mode, 0, 0) == TRANSFER_FAILED);
        assert(transfer_notice(0, mode, 0, 1) == TRANSFER_RECOVERY);
        for (int recovery = 2; recovery <= 5; recovery++) {
            assert(transfer_notice(0, mode, 0, recovery) == TRANSFER_DETAIL);
            assert(transfer_notice(1, mode, 0, recovery) == received[mode]);
        }
        assert(transfer_notice(0, mode, 0, -1) == TRANSFER_RECOVERY);
        assert(transfer_notice(0, mode, 0, 6) == TRANSFER_RECOVERY);
        for (unsigned protocol = 1; protocol < 8; protocol++) {
            assert(transfer_notice(1, mode, protocol, 0) == TRANSFER_PROTOCOL_OK);
            assert(transfer_notice(0, mode, protocol, 0) == TRANSFER_PROTOCOL_FAILED);
            for (int recovery = 1; recovery <= 6; recovery++) {
                assert(transfer_notice(1, mode, protocol, recovery) == received[mode]);
                assert(transfer_notice(0, mode, protocol, recovery) ==
                       (recovery >= 2 && recovery <= 5 ? TRANSFER_DETAIL : TRANSFER_RECOVERY));
            }
        }
    }
    puts("PASS: all secret-input modes/bounds/confirmation and transfer outcome precedence");
    return 0;
}
