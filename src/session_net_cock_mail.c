/* NET-COCK shares P/F and deletion confirmation with its article reader.
 * Only the mail keys and address prompt belong here. */
#include "session_net_cock.h"
#include "mmm_input.h"

static void begin_mail(Session *s, const char *recipient) {
    if (!mmm_mail_begin(s, recipient)) {
        mmm_bad_service_command(s);
    }
}

static void write_mail(Session *s, const char *arg) {
    if (*arg) {
        begin_mail(s, arg);
    } else {
        nc(s)->input = NC_MAIL_TO;
    }
}

void net_cock_mail_recipient(Session *s, const char *line) {
    nc(s)->input = NC_IDLE;
    if (!net_cock_equal(line, "/CANCEL")) {
        begin_mail(s, line);
    }
}

int net_cock_mail_command(Session *s, NetCommand cmd, char *arg) {
    NetCockUi *u = nc(s);
    MmmUi *m = &u->common;
    switch (cmd) {
    case NC_MREAD:
        m->screen = MAIL_SCREEN;
        u->selected = u->last_read = u->parent = 0;
        if (!*arg) {
            session_display_menu_or_notice(s, DISPLAY_HEADING_NET_COCK_INBOX, NULL);
            mmm_mail_list(s, MAIL_LIST_INBOX, 0);
        } else if (!mmm_ui_mail_command(s, "read", arg)) {
            mmm_bad_service_command(s);
        }
        break;
    case NC_MWRITE:
        m->screen = MAIL_SCREEN;
        write_mail(s, arg);
        break;
    case NC_MCHECK:
        m->screen = MAIL_SCREEN;
        session_display_menu_or_notice(s, DISPLAY_HEADING_NET_COCK_SENT_MAIL, NULL);
        mmm_mail_list(s, MAIL_LIST_SENT, 0);
        break;
    case NC_MBSET:
        if (net_cock_equal(arg, "NOTIFY ON")) {
            mmm_ui_mail_command(s, "notify", (char[]){"on"});
        } else if (net_cock_equal(arg, "NOTIFY OFF")) {
            mmm_ui_mail_command(s, "notify", (char[]){"off"});
        } else {
            session_display_menu_or_notice(s, DISPLAY_NET_NOTIFY_USAGE, NULL);
        }
        break;
    default:
        return 0;
    }
    return 1;
}

static int navigate_mail(Session *s, NetInput c) {
    const NetCockUi *u = nc_view(s);
    if (net_cock_equal(c.word, "V") && u->parent && !*c.argument) {
        mmm_mail_numbered(s, MMM_MAIL_READ, u->parent);
    } else if (net_cock_equal(c.word, "T")) {
        mmm_mail_sequence(s, 1, 0);
    } else if (!*c.word || net_cock_equal(c.word, "N")) {
        mmm_mail_sequence(s, u->selected + 1, 0);
    } else if (net_cock_equal(c.word, "B")) {
        mmm_mail_sequence(s, u->selected > 1 ? u->selected - 1 : 0, 1);
    } else if (net_cock_equal(c.word, "E")) {
        mmm_simple_operation(s, 'm', 'T', 0, JOB_MAIL);
    } else if (net_cock_equal(c.word, "R") && !*c.argument) {
        if (u->selected) {
            mmm_mail_numbered(s, MMM_MAIL_READ, u->selected);
        } else {
            mmm_mail_sequence(s, 1, 0);
        }
    } else {
        return 0;
    }
    return 1;
}

void net_cock_mail_line(Session *s, NetInput c) {
    if (navigate_mail(s, c)) {
        return;
    }
    NetCockUi *u = nc(s);
    uint32_t id;
    if (net_cock_equal(c.word, "D") && u->selected && !*c.argument) {
        u->input = NC_DELETE;
    } else if (net_cock_equal(c.word, "W")) {
        write_mail(s, c.argument);
    } else if (mmm_number(c.word, &id) ||
               (net_cock_equal(c.word, "R") && mmm_number(c.argument, &id))) {
        mmm_mail_numbered(s, MMM_MAIL_READ, id);
    } else if (net_cock_equal(c.word, "L") || net_cock_equal(c.word, "A")) {
        mmm_mail_list(s, MAIL_LIST_INBOX, 0);
    } else if (!mmm_ui_mail_command(s, c.word, c.argument)) {
        mmm_bad_service_command(s);
    }
}
