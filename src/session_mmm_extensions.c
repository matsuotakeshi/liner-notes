/* LN is shared by the MMM family. Resolve its scope for each hint and line:
 * a profile may have entered a private prompt since the last menu. */
#include "session_mmm_internal.h"
#include "board_features.h"
#include <string.h>

static MmmExtensionArea extension_area(const Session *s) {
    if (!s->core.user) {
        return MMM_LN_NONE;
    }
    MmmExtensionArea area;
    switch (mmm_view(s)->screen) {
    case MAIN_SCREEN:
        area = MMM_LN_MAIN;
        break;
    case MAIL_SCREEN:
        area = MMM_LN_MAIL;
        break;
    case FILER_SCREEN:
        area = MMM_LN_FILES;
        break;
    default:
        return MMM_LN_NONE;
    }
    return mmm_service_ready(s) ? area : MMM_LN_NONE;
}

void mmm_signature_command(Session *s, const char *arg) {
    if (!*arg || !strcmp(arg, "-t") || !strcmp(arg, "-e")) {
        mmm_simple_operation(s, BOARD_NOTE_VIEW, 'g', 0,
                             !strcmp(arg, "-e") ? JOB_SIGNATURE_EDIT : JOB_SIGNATURE);
        return;
    }
    int mode = !strcmp(arg, "-a")           ? 'a'
               : !strcmp(arg, "-n")         ? 'n'
               : !strcmp(arg, "-d confirm") ? 'g'
                                            : 0;
    if (!mode) {
        mmm_bad_service_command(s);
        return;
    }
    OperationRequest *q = mmm_request(s, BOARD_NOTE_VIEW);
    if (q) {
        q->action = 'G';
        q->scope = mode;
        mmm_submit(s, q, JOB_SIGNATURE);
    }
}

void mmm_extensions_hint(Session *s) {
    if (extension_area(s) != MMM_LN_NONE) {
        session_display_menu_or_notice(s, DISPLAY_LN_HINT, NULL);
    }
}

static void extension_menu(Session *s, MmmExtensionArea area) {
    if (mmm_original_profile(s)) {
        mmm_extensions_panel(s);
        return;
    }
    DisplayScreen menu = area == MMM_LN_MAIL    ? DISPLAY_LN_MAIL
                         : area == MMM_LN_FILES ? DISPLAY_LN_VAULT
                                                : DISPLAY_LN_GENERAL;
    session_display_menu_or_notice(s, menu, NULL);
}

static int extension_chat(Session *s, MmmExtension input) {
    if (!board_feature_enabled("chat")) {
        return 0;
    }
    if (input.action == MMM_LN_ONLINE) {
        mmm_chat_control(s, MMM_CHAT_ONLINE);
    } else if (input.action == MMM_LN_CALL) {
        return mmm_chat_message(s, MMM_CHAT_CALL, input.argument);
    } else if (input.action == MMM_LN_RECEIVE_ON || input.action == MMM_LN_RECEIVE_OFF) {
        mmm_set_telegram_reception(s, input.action == MMM_LN_RECEIVE_ON);
    } else {
        return 0;
    }
    return 1;
}

/* A matched command may fail, but never becomes another profile command. */
static int dispatch_extension(Session *s, MmmExtensionArea area, MmmExtension input) {
    switch (input.action) {
    case MMM_LN_MENU:
        extension_menu(s, area);
        break;
    case MMM_LN_MAIL_COMMAND:
        return mmm_ui_mail_command(s, input.verb, input.argument);
    case MMM_LN_FILE_COMMAND:
        return mmm_ui_filer_command(s, input.verb, input.argument);
    case MMM_LN_SIGNATURE:
        mmm_signature_command(s, input.argument);
        break;
    case MMM_LN_PROFILE:
        mmm_profile(s, input.argument);
        break;
    case MMM_LN_TALK:
        mmm_conference_enter(s, input.argument);
        break;
    case MMM_LN_GAMES:
        mmm_games(s, 0);
        break;
    case MMM_LN_MANAGE:
        if (!s->core.admin && !s->core.sigop) {
            return 0;
        }
        mmm_ui_open_management(s);
        break;
    case MMM_LN_ONLINE:
    case MMM_LN_CALL:
    case MMM_LN_RECEIVE_ON:
    case MMM_LN_RECEIVE_OFF:
        return extension_chat(s, input);
    case MMM_LN_INVALID:
    case MMM_LN_UNMATCHED:
        return 0;
    }
    return 1;
}

int mmm_extension_command(Session *s, char *line) {
    MmmExtensionArea area = extension_area(s);
    MmmExtension input = mmm_extension_parse(line, area);
    if (input.action == MMM_LN_UNMATCHED) {
        return 0;
    }
    if (!dispatch_extension(s, area, input)) {
        mmm_bad_service_command(s);
    }
    return 1;
}
