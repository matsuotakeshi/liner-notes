#include "session.h"
#include "board.h"
#include "chat.h"
#include "session_io.h"
#include "session_display.h"
#include "display_line.h"
#include "zmodem_host.h"
#include "terminal_pager.h"
#include <string.h>
#include <stdlib.h>
#include <limits.h>
#include <stdio.h>

_Static_assert(SESSION_UI_MAX < sizeof(uint32_t) * CHAR_BIT,
               "UI mask validation shifts by the registered adapter count");

SessionUiConfig session_ui_default(void) {
    SessionUiConfig config = {.count = 10, .allowed = 1, .policy = SESSION_UI_FIXED};
    config.adapters[0] = session_ui_rtbbs();
    config.adapters[1] = session_ui_mmm();
    config.adapters[2] = session_ui_mash();
    config.adapters[3] = session_ui_ktbbs();
    config.adapters[4] = session_ui_big_model();
    config.adapters[5] = session_ui_wani_bbs();
    config.adapters[6] = session_ui_net_cock();
    config.adapters[7] = session_ui_vs();
    config.adapters[8] = session_ui_wwiv();
    config.adapters[9] = session_ui_erika_k();
    return config;
}

/* Check the registry bounds before indexing slots or shifting an allow mask. */
static int registry_size_valid(const SessionUiConfig *config) {
    return config && config->count && config->count <= SESSION_UI_MAX;
}

/* Only search validated adapter names. A missing name maps to count, never a slot. */
static unsigned adapter_index(const SessionUiConfig *config, const char *name) {
    for (unsigned i = 0; i < config->count; i++) {
        if (!strcmp(name, config->adapters[i]->name)) {
            return i;
        }
    }
    return config->count;
}

/* Zero cannot name a valid allow list. Reject empty entries, including a final comma. */
static uint32_t allowed_adapters(const SessionUiConfig *config, const char *allow) {
    uint32_t mask = 0;
    for (;;) {
        const char *end = strchr(allow, ',');
        size_t length = end ? (size_t)(end - allow) : strlen(allow);
        if (!length || length > UI_PROFILE_NAME_MAX) {
            return 0;
        }
        char name[UI_PROFILE_NAME_MAX + 1];
        memcpy(name, allow, length);
        name[length] = 0;
        unsigned i = adapter_index(config, name);
        if (i == config->count || (mask & (UINT32_C(1) << i))) {
            return 0;
        }
        mask |= UINT32_C(1) << i;
        if (!end) {
            return mask;
        }
        allow = end + 1;
    }
}

int session_ui_configure(SessionUiConfig *config, const char *policy, const char *name,
                         const char *allow) {
    if (!registry_size_valid(config) || !policy || !ui_profile_valid(name) || !allow || !*allow ||
        strlen(allow) > SESSION_UI_ALLOW_MAX) {
        return 0;
    }
    for (unsigned i = 0; i < config->count; i++) {
        if (!config->adapters[i] || !ui_profile_valid(config->adapters[i]->name)) {
            return 0;
        }
    }
    SessionUiConfig next = *config;
    if (!strcmp(policy, "FIXED")) {
        next.policy = SESSION_UI_FIXED;
    } else if (!strcmp(policy, "MEMBERS")) {
        next.policy = SESSION_UI_MEMBERS;
    } else if (!strcmp(policy, "ALL")) {
        next.policy = SESSION_UI_ALL;
    } else {
        return 0;
    }
    next.default_index = adapter_index(&next, name);
    if (next.default_index == next.count) {
        return 0;
    }
    next.allowed = allowed_adapters(&next, allow);
    if (!next.allowed || !session_ui_config_valid(&next)) {
        return 0;
    }
    *config = next;
    return 1;
}

/* Registration requires the full session contract, even for a disabled
 * slot. Single-key input and personal file hooks remain optional. */
static int adapter_complete(const SessionUiAdapter *a) {
    if (!a || !a->state_size || !a->snapshot || !a->cleanup || !a->connector_line ||
        !a->binary_byte || !a->prepare_request || !a->preferences || !a->signature) {
        return 0;
    }
    if (!a->scan_pause || !a->scan_stop || !a->board_refresh || !a->access_refresh ||
        !a->chat_kick || !a->chat_event || !a->announce || !a->notify || !a->mail_arrived ||
        !a->mail_notify || !a->transfer_receipt || !a->transfer_finish || !a->notice) {
        return 0;
    }
    return ui_profile_valid(a->name) && a->enter && a->leave && a->can_leave && a->line &&
           a->keep_position && a->result && a->emit && a->prompt && a->menu && a->help &&
           a->uppercase && a->tick && a->door_finish;
}

int session_ui_config_valid(const SessionUiConfig *config) {
    if (!registry_size_valid(config) || config->default_index >= config->count ||
        config->policy < SESSION_UI_FIXED || config->policy > SESSION_UI_ALL ||
        (config->allowed >> config->count) ||
        !(config->allowed & (UINT32_C(1) << config->default_index))) {
        return 0;
    }
    for (unsigned i = 0; i < config->count; i++) {
        const SessionUiAdapter *a = config->adapters[i];
        if (!adapter_complete(a)) {
            return 0;
        }
        for (unsigned j = 0; j < i; j++) {
            if (!strcmp(a->name, config->adapters[j]->name)) {
                return 0;
            }
        }
    }
    return 1;
}

const char *session_ui_name(const Session *s) {
    return s->ui_binding.active ? s->ui_binding.active->name : NULL;
}

int session_ui_command_ready(const Session *s) {
    return s->ui_binding.active && session_ready(s) && !session_secret(s) && !s->connection.door &&
           !s->connection.zmodem_start && !s->connection.binary &&
           !s->connection.connector_literal && !s->connection.connector_block.data &&
           !s->connection.binary_reader.used && s->ui_binding.active->can_leave(s);
}

/* Publish a slot only for a permitted change. Probes do not allocate UI state. */
static SessionUiSelection check_selection(const Session *s, const char *name, unsigned *slot) {
    if (!s->ui_binding.active || !name) {
        return SESSION_UI_INVALID;
    }
    if (s->connection.legacy_connector ||
        (*s->connection.connector_token && strcmp(name, s->ui_binding.active->name))) {
        return SESSION_UI_DENIED;
    }
    const SessionUiConfig *c = &s->ui_binding.config;
    unsigned i = adapter_index(c, name);
    if (i == c->count) {
        return SESSION_UI_UNKNOWN;
    }
    if (!(c->allowed & (UINT32_C(1) << i)) ||
        (c->policy == SESSION_UI_FIXED && c->adapters[i] != s->ui_binding.active) ||
        (c->policy == SESSION_UI_MEMBERS && !s->core.user)) {
        return SESSION_UI_DENIED;
    }
    /* Common security/transport barriers apply even to a permissive UI adapter. */
    if (!session_ui_command_ready(s)) {
        return SESSION_UI_BUSY;
    }
    if (c->adapters[i] == s->ui_binding.active) {
        return SESSION_UI_UNCHANGED;
    }
    if (slot) {
        *slot = i;
    }
    return SESSION_UI_SELECTED;
}

SessionUiSelection session_ui_preflight(const Session *s, const char *name) {
    return check_selection(s, name, NULL);
}

SessionUiSelection session_ui_select(Session *s, const char *name) {
    unsigned i;
    SessionUiSelection result = check_selection(s, name, &i);
    if (result != SESSION_UI_SELECTED) {
        return result;
    }
    const SessionUiConfig *c = &s->ui_binding.config;
    SessionUiSnapshot view = session_ui_snapshot(s);
    if (!session_ui_allocate(s, i)) {
        return SESSION_UI_INVALID;
    }
    s->ui_binding.active->leave(s);
    s->ui_binding.active = c->adapters[i];
    s->ui_binding.state = s->ui_binding.states[i];
    s->core.login_required = s->ui_binding.active->login_required;
    s->ui_binding.active->enter(s, 0, view.menu, view.language);
    if (s->core.user) {
        s->ui_binding.active->mail_notify(s, s->core.user, s->core.mail_notify_deny,
                                          s->core.mail_notify_revision);
    }
    return SESSION_UI_SELECTED;
}

int session_ui_legacy_connector(Session *s) {
    const SessionUiAdapter *active = s->ui_binding.active;
    if (!active->login_required || s->core.user || session_secret(s) || !active->can_leave(s)) {
        return 0;
    }
    const SessionUiConfig *c = &s->ui_binding.config;
    unsigned i = 0;
    while (i < c->count && c->adapters[i] != session_ui_rtbbs()) {
        i++;
    }
    if (i == c->count || !session_ui_allocate(s, i)) {
        return 0;
    }
    Language language = session_ui_snapshot(s).language;
    active->leave(s);
    s->connection.legacy_connector = 1;
    s->ui_binding.active = c->adapters[i];
    s->ui_binding.state = s->ui_binding.states[i];
    /* The client protocol keeps the same required authentication as the MMM listener. */
    s->ui_binding.active->enter(s, 0, 0, language);
    session_impl_queue_text(s, "\r\nRAW\r\n");
    return 1;
}

static void restore_choice(Session *s) {
    if (!s->ui_binding.restore_pending || s->ui_binding.explicit_choice) {
        return;
    }
    const SessionUiConfig *c = &s->ui_binding.config;
    const char *fallback = c->adapters[c->default_index]->name;
    const char *name = c->policy != SESSION_UI_FIXED && *s->ui_binding.preferred
                           ? s->ui_binding.preferred
                           : fallback;
    SessionUiSelection result = session_ui_select(s, name);
    if (result != SESSION_UI_SELECTED && result != SESSION_UI_UNCHANGED &&
        result != SESSION_UI_BUSY) {
        result = session_ui_select(s, fallback);
    }
    if (result != SESSION_UI_BUSY) {
        s->ui_binding.restore_pending = 0;
    }
}

/* Restoring the terminal encoding may close the connection. Do not rebind chat afterwards. */
static int restore_identity(Session *s, const BoardResult *completion, SessionResultStatus status) {
    int authenticated = status == SESSION_RESULT_OK && s->core.user;
    session_display_restore_theme(s, authenticated ? completion->saved_theme : DISPLAY_THEME_UNSET);
    if (s->connection.restore_charset) {
        TerminalEncoding saved = authenticated ? completion->saved_charset : CHARSET_UNSET;
        s->connection.restore_charset(s->connection.io.context, saved);
        if (!s->core.active) {
            return 0;
        }
    }
    session_ui_discard_inactive(s);
    chat_disconnect(s->core.id);
    if (status == SESSION_RESULT_OK && s->core.user && board_feature_enabled("chat") &&
        chat_register(s->core.id, s->core.user, s->core.username, completion->chat_name,
                      session_chat_event, s, &completion->chat_preferences)) {
        chat_admin(s->core.id, s->core.admin);
    }
    return 1;
}

static void charset_reply(Session *s, const BoardResult *completion, SessionResultStatus status) {
    if (session_ui_terminal_menu(s)) {
        DisplayScreen screen = DISPLAY_GUIDE_UI_STORAGE;
        if (status == SESSION_RESULT_OK) {
            screen = completion->saved_charset == CHARSET_UNSET ? DISPLAY_GUIDE_CHARSET_RESET
                                                                : DISPLAY_GUIDE_CHARSET_SAVED;
        }
        session_display_menu_or_notice(s, screen, NULL);
    } else if (status == SESSION_RESULT_OK) {
        session_impl_queue_text(s, completion->text);
    } else {
        /* Charset storage failures have a separate localized wire response. */
        session_impl_queue_text(
            s, message_text(session_ui_snapshot(s).language, MSG_ERR_SETTINGS_STORAGE));
        session_impl_queue_text(s, "\r\n");
    }
}

static void theme_reply(Session *s, const BoardResult *completion, SessionResultStatus status) {
    DisplayScreen screen = DISPLAY_THEME_SAVE_ERROR;
    if (status == SESSION_RESULT_OK) {
        if (completion->saved_theme == DISPLAY_THEME_UNSET) {
            session_display_init_theme(s);
            screen = DISPLAY_THEME_RESET;
        } else {
            screen = DISPLAY_THEME_SAVED;
        }
    }
    if (session_ui_terminal_menu(s)) {
        session_display_menu_or_notice(s, screen, NULL);
    } else {
        session_impl_queue_text(s, completion->text);
    }
}

static void language_reply(Session *s, const BoardResult *completion, SessionResultStatus status) {
    int menu = session_ui_terminal_menu(s);
    if (menu && status == SESSION_RESULT_OK) {
        session_display_menu_or_notice(
            s, DISPLAY_LANGUAGE_SAVED,
            &(DisplayMenuView){.saved_language = completion->display_language});
    } else if (menu && status == SESSION_RESULT_FAILED) {
        session_display_menu_or_notice(s, DISPLAY_LANGUAGE_SAVE_ERROR, NULL);
    } else {
        session_impl_queue_text(s, completion->text);
    }
}

/* A completion may carry several flags. Only the first match owns the reply and prompt. */
static int setting_reply(Session *s, const BoardResult *completion, SessionResultStatus status) {
    if (completion->feedback.charset_reply) {
        charset_reply(s, completion, status);
    } else if (completion->feedback.display_theme_reply) {
        theme_reply(s, completion, status);
    } else if (completion->feedback.display_language_reply) {
        language_reply(s, completion, status);
    } else {
        return 0;
    }
    s->ui_binding.active->prompt(s);
    return 1;
}

/* A saved setting updates the preference. Only login can trigger a
 * switch here, and an explicit choice on this connection takes priority. */
static void remember_ui_choice(Session *s, const BoardResult *completion) {
    if (completion->auth <= 0 && !completion->feedback.ui_profile_saved) {
        return;
    }
    memcpy(s->ui_binding.preferred, completion->ui_profile, sizeof(s->ui_binding.preferred));
    s->ui_binding.preferred[UI_PROFILE_NAME_MAX] = 0;
    if (completion->auth > 0 && !s->ui_binding.explicit_choice) {
        s->ui_binding.restore_pending = 1;
        restore_choice(s);
    }
}

void session_result(Session *s, const BoardResult *completion, uint64_t now) {
    if (!session_core_matches(&s->core, completion)) {
        return;
    }
    if (completion->revoked) {
        session_revoke(s);
        return;
    }
    int cancelled = s->ui_binding.active->keep_position(s, completion);
    SessionResultView view = session_core_receive(&s->core, completion, now, cancelled);
    if (view.status == SESSION_RESULT_IGNORED) {
        return;
    }
    if (completion->auth && !restore_identity(s, completion, view.status)) {
        return;
    }
    if (completion->auth || completion->password_changed) {
        board_conference_session(s->core.slot, s->core.id, s->core.user, s->core.user_epoch);
    }
    if (view.status == SESSION_RESULT_OK && completion->mail_notify_user) {
        session_mail_notify_result(s, completion);
    }
    if (setting_reply(s, completion, view.status)) {
        return;
    }
    if (*s->connection.connector_token && completion->registration.status != REG_NONE) {
        s->connection.connector_registration = completion->registration;
    }
    /* Deliver to the current adapter before restoring a saved choice. */
    s->ui_binding.active->result(s, completion, view, now, cancelled);
    if (view.status == SESSION_RESULT_OK) {
        remember_ui_choice(s, completion);
    }
}

static int choice_is_available(const Session *s, const char *name) {
    SessionUiSelection status = session_ui_preflight(s, name);
    return status == SESSION_UI_SELECTED || status == SESSION_UI_UNCHANGED;
}

int session_ui_menu_choice_available(const Session *s) {
    const SessionUiConfig *c = &s->ui_binding.config;
    if (c->policy == SESSION_UI_FIXED) {
        return 0;
    }
    for (unsigned i = 0; i < c->count; i++) {
        const SessionUiAdapter *adapter = c->adapters[i];
        if (adapter != s->ui_binding.active && choice_is_available(s, adapter->name)) {
            return 1;
        }
    }
    return 0;
}

static TerminalDimensions menu_dimensions(const Session *s) {
    TerminalDimensions size = terminal_dimensions(s->connection.columns, s->connection.rows);
    if (size.columns > 100) {
        size.columns = 100;
    }
    return size;
}

static void menu_line(Session *s, const char *line, TerminalDimensions size) {
    char page[1024];
    size_t offset = 0;
    while (terminal_pager_render(line, &offset, size.columns, size.rows, page, sizeof(page)) > 0) {
        session_impl_queue_text(s, page);
    }
    session_impl_queue_text(s, page);
}

void session_menu_wrap(Session *s, const char *text) {
    TerminalDimensions size = menu_dimensions(s);
    char *row = malloc(strlen(text) + 3);
    if (!row) {
        menu_line(s, text, size);
        return;
    }
    while (*text) {
        DisplayLine line = display_line_span(text);
        size_t remaining = line.length;
        if (!remaining) {
            session_impl_queue_text(s, "\r\n");
        }
        while (remaining) {
            size_t count = terminal_wrap_prefix(text, remaining, size.columns - 1);
            memcpy(row, text, count);
            memcpy(row + count, "\r\n", 3);
            session_impl_queue_text(s, row);
            text += count;
            remaining -= count;
            while (remaining && *text == ' ') {
                text++;
                remaining--;
            }
        }
        text += line.ending;
    }
    free(row);
}

void session_menu_heading(Session *s, const char *en, const char *ja) {
    TerminalDimensions size = menu_dimensions(s);
    char separator[103];
    unsigned length = size.columns - 1;
    memset(separator, '-', length);
    memcpy(separator + length, "\r\n", 3);
    menu_line(s, session_ui_snapshot(s).language == LANGUAGE_JA ? ja : en, size);
    session_impl_queue_text(s, "\r\n");
    session_impl_queue_text(s, separator);
}

void session_menu_items(Session *s, unsigned max_columns, const SessionMenuItem *items,
                        size_t count) {
    if (!max_columns || !count) {
        return;
    }
    TerminalDimensions size = menu_dimensions(s);
    const int japanese = session_ui_snapshot(s).language == LANGUAGE_JA;
    unsigned key_width = 0, label_width = 0;
    for (size_t i = 0; i < count; i++) {
        unsigned key = terminal_text_width(items[i].key);
        unsigned label = terminal_text_width(japanese ? items[i].ja : items[i].en);
        if (key > key_width) {
            key_width = key;
        }
        if (label > label_width) {
            label_width = label;
        }
    }
    const unsigned stride = key_width + 2 + label_width + 3;
    unsigned columns = (size.columns - 1 + 3) / stride;
    if (!columns) {
        columns = 1;
    }
    if (columns > max_columns) {
        columns = max_columns;
    }
    for (size_t i = 0; i < count; i++) {
        const char *label = japanese ? items[i].ja : items[i].en;
        const unsigned width = terminal_text_width(items[i].key);
        char entry[512];
        snprintf(entry, sizeof(entry), "%s%*s%s", items[i].key, (int)(key_width - width + 2), "",
                 label);
        menu_line(s, entry, size);
        if ((i + 1) % columns == 0 || i + 1 == count) {
            session_impl_queue_text(s, "\r\n");
        } else {
            char gap[103];
            unsigned fill = label_width - terminal_text_width(label);
            memset(gap, ' ', fill);
            memcpy(gap + fill, " | ", 4);
            session_impl_queue_text(s, gap);
        }
    }
}

static void menu_repeat(Session *s, char ch, unsigned count) {
    char fill[103];
    memset(fill, ch, count);
    fill[count] = 0;
    session_impl_queue_text(s, fill);
}

static unsigned group_width(const SessionMenuGroup *group, int japanese, unsigned *key) {
    unsigned label = 0;
    *key = 0;
    for (size_t i = 0; i < group->count; i++) {
        const SessionMenuItem *item = &group->items[i];
        unsigned k = terminal_text_width(item->key),
                 l = terminal_text_width(japanese ? item->ja : item->en);
        if (k > *key) {
            *key = k;
        }
        if (l > label) {
            label = l;
        }
    }
    unsigned heading = terminal_text_width(japanese ? group->ja : group->en) + 2;
    unsigned entry = *key + 2 + label;
    return entry > heading ? entry : heading;
}

/* Render a validated static panel definition using the common catalog and
 * macro engine. Keys and labels are presentation only; command handling
 * never reads this table. The borrowed pointers expire after the draw. */
static char *take_column(char **fields) {
    char *value = *fields;
    if (value) {
        char *next = strchr(value, '~');
        if (next) {
            *next++ = 0;
        }
        *fields = next;
    }
    return value;
}

static int parse_panel_row(char *line, SessionPanelRow *row) {
    if (!strcmp(line, "-")) {
        return 1;
    }
    for (size_t col = 0; col < 2 && line; col++) {
        char *key = take_column(&line);
        char *label = take_column(&line);
        if (!label || strlen(key) > 48 || strlen(label) > 144 || (!*key != !*label)) {
            return 0;
        }
        if (*key) {
            row->items[col] = (SessionMenuItem){key, label, label};
        }
    }
    return line == NULL;
}

int session_menu_panel_rows(char *text, SessionPanelRow *rows, size_t *count, size_t limit,
                            char **title) {
    char *line = text;
    while (line && *line) {
        char *next = strchr(line, '\n');
        if (next) {
            *next++ = 0;
        }
        size_t n = strlen(line);
        if (n && line[n - 1] == '\r') {
            line[--n] = 0;
        }
        if (!*title) {
            if (!n || n > 160) {
                return 0;
            }
            *title = line;
        } else if (n) {
            if (*count == limit) {
                return 0;
            }
            SessionPanelRow *row = &rows[(*count)++];
            if (!parse_panel_row(line, row)) {
                return 0;
            }
        }
        line = next;
    }
    return *title != NULL;
}

typedef struct {
    size_t columns;
    unsigned width, keys[3];
} GroupLayout;

/* Keep the widest layout that fits. A single column may still need wrapping. */
static GroupLayout group_layout(const SessionMenuGroup *groups, size_t remaining, unsigned usable,
                                int japanese) {
    GroupLayout layout = {.columns = remaining < 3 ? remaining : 3};
    for (;;) {
        layout.width = (usable - 3 * (layout.columns - 1)) / layout.columns;
        size_t i = 0;
        while (i < layout.columns &&
               group_width(&groups[i], japanese, &layout.keys[i]) <= layout.width) {
            i++;
        }
        if (i == layout.columns || layout.columns == 1) {
            return layout;
        }
        layout.columns--;
    }
}

static void group_heading(Session *s, const char *heading, unsigned width, int last) {
    unsigned cells = terminal_text_width(heading);
    if (cells >= width) {
        session_menu_wrap(s, heading);
        return;
    }
    session_impl_queue_text(s, heading);
    menu_repeat(s, ' ', 1);
    menu_repeat(s, '-', width - cells - 1);
    session_impl_queue_text(s, last ? "\r\n" : "   ");
}

static void group_row(Session *s, const SessionMenuGroup *groups, const GroupLayout *layout,
                      size_t row, int japanese) {
    for (size_t i = 0; i < layout->columns; i++) {
        unsigned cells = 0;
        if (row < groups[i].count) {
            const SessionMenuItem *item = &groups[i].items[row];
            const char *label = japanese ? item->ja : item->en;
            char entry[256];
            int gap = (int)(layout->keys[i] + 2 - terminal_text_width(item->key));
            snprintf(entry, sizeof(entry), "%s%*s%s", item->key, gap, "", label);
            cells = terminal_text_width(entry);
            if (cells > layout->width) {
                session_menu_wrap(s, entry);
                continue;
            }
            session_impl_queue_text(s, entry);
        }
        if (i + 1 < layout->columns) {
            menu_repeat(s, ' ', layout->width - cells);
            session_impl_queue_text(s, " | ");
        } else {
            session_impl_queue_text(s, "\r\n");
        }
    }
}

void session_menu_groups(Session *s, const char *en, const char *ja, const SessionMenuGroup *groups,
                         size_t count) {
    const int japanese = session_ui_snapshot(s).language == LANGUAGE_JA;
    TerminalDimensions size = menu_dimensions(s);
    const unsigned usable = size.columns > 79 ? 78 : size.columns - 1;
    const char *title = japanese ? ja : en;
    unsigned title_width = terminal_text_width(title);
    if (title_width < usable) {
        menu_repeat(s, ' ', usable - title_width);
    }
    session_menu_wrap(s, title);

    for (size_t first = 0; first < count;) {
        const SessionMenuGroup *block = &groups[first];
        GroupLayout layout = group_layout(block, count - first, usable, japanese);
        size_t rows = 0;
        for (size_t i = 0; i < layout.columns; i++) {
            const char *heading = japanese ? block[i].ja : block[i].en;
            group_heading(s, heading, layout.width, i + 1 == layout.columns);
            if (block[i].count > rows) {
                rows = block[i].count;
            }
        }
        for (size_t row = 0; row < rows; row++) {
            group_row(s, block, &layout, row, japanese);
        }
        first += layout.columns;
        if (first < count) {
            session_impl_queue_text(s, "\r\n");
        }
    }
}

void session_ui_menu_hint(Session *s) {
    if (session_ui_menu_choice_available(s)) {
        session_display_menu_or_notice(s, DISPLAY_UI_HINT, NULL);
    }
}

static void list_ui_choices(Session *s, int interactive,
                            void (*display)(Session *, const char *const *, unsigned)) {
    const SessionUiConfig *c = &s->ui_binding.config;
    static const char *const policies[] = {"FIXED", "MEMBERS", "ALL"};
    char line[128];
    if (interactive) {
        const DisplayMenuView view = {.ui_policy = policies[c->policy],
                                      .default_ui = c->adapters[c->default_index]->name};
        session_display_menu_or_notice(s, DISPLAY_UI_CHOICES_HEADER, &view);
    } else {
        snprintf(line, sizeof(line), "UI %s / %s / DEFAULT %s\r\n", session_ui_name(s),
                 policies[c->policy], c->adapters[c->default_index]->name);
        session_impl_queue_text(s, line);
    }
    const char *choices[SESSION_UI_MAX];
    unsigned number = 0;
    for (unsigned i = 0; i < c->count; i++) {
        const char *name = c->adapters[i]->name;
        if (interactive) {
            if (c->policy == SESSION_UI_FIXED || !choice_is_available(s, name)) {
                continue;
            }
            if (display) {
                choices[number++] = name;
                continue;
            }
            const DisplayListRow row = {.number = ++number, .title = name};
            session_display_menu_or_notice(s, DISPLAY_UI_CHOICE_ROW,
                                           &(DisplayMenuView){.row = &row});
            continue;
        } else {
            if (!(c->allowed & (UINT32_C(1) << i)) ||
                (c->policy == SESSION_UI_FIXED && i != c->default_index)) {
                continue;
            }
            snprintf(line, sizeof(line), "  UI %s\r\n", name);
        }
        session_impl_queue_text(s, line);
    }
    if (number && display) {
        display(s, choices, number);
    } else if (number) {
        session_display_menu_or_notice(s, DISPLAY_UI_CHOICE_GUIDE, NULL);
    }
}

void session_ui_list_choices(Session *s, int interactive) {
    list_ui_choices(s, interactive, NULL);
}

void session_ui_list_choices_with(Session *s,
                                  void (*display)(Session *, const char *const *, unsigned)) {
    list_ui_choices(s, 1, display);
}

const char *session_ui_choice_name(const Session *s, const char *name) {
    if (!*name || strspn(name, "0123456789") != strlen(name)) {
        return name;
    }
    /* Numeric profile identifiers remain usable by their exact name. */
    const SessionUiConfig *c = &s->ui_binding.config;
    if (adapter_index(c, name) != c->count) {
        return name;
    }
    if (c->policy == SESSION_UI_FIXED || strlen(name) > 2) {
        return name;
    }
    unsigned target = (unsigned)strtoul(name, NULL, 10);
    if (!target) {
        return name;
    }
    for (unsigned i = 0; i < c->count; i++) {
        const char *candidate = c->adapters[i]->name;
        if (choice_is_available(s, candidate) && --target == 0) {
            return candidate;
        }
    }
    return name;
}

SessionUiSelection session_ui_choose(Session *s, const char *name) {
    SessionUiSelection result = session_ui_select(s, name);
    if (result == SESSION_UI_SELECTED || result == SESSION_UI_UNCHANGED) {
        s->ui_binding.explicit_choice = 1;
        s->ui_binding.restore_pending = 0;
    }
    return result;
}
int session_ui_save_choice(Session *s, const char *name) {
    if (!s->core.user || !name || (*name && !ui_profile_valid(name))) {
        return 0;
    }
    OperationRequest *q = calloc(1, sizeof(*q));
    if (!q) {
        return 0;
    }
    q->op = BOARD_PREFERENCES;
    q->number = BOARD_PREF_UI_SAVE;
    strcpy(q->title, name);
    SessionOperationStatus status = session_submit(s, q);
    free(q);
    return status == SESSION_OPERATION_ACCEPTED;
}

SessionUiChoice session_ui_apply_choice(Session *s, const char *name, int reset) {
    if (reset) {
        const SessionUiConfig *config = &s->ui_binding.config;
        name = config->adapters[config->default_index]->name;
    }
    SessionUiSelection result = session_ui_choose(s, name);
    if (result != SESSION_UI_SELECTED && result != SESSION_UI_UNCHANGED) {
        return result == SESSION_UI_BUSY ? UI_CHOICE_BUSY : UI_CHOICE_UNAVAILABLE;
    }
    if (!s->core.user) {
        return UI_CHOICE_SESSION_ONLY;
    }
    /* The old adapter may own the input. Save the active adapter's stable
     * name, even on reselection, and wait for the worker to confirm it. */
    int queued = session_ui_save_choice(s, reset ? "" : session_ui_name(s));
    return queued ? UI_CHOICE_SAVE_PENDING : UI_CHOICE_SAVE_FAILED;
}

void session_impl_emit(Session *s, const char *text) {
    if (s->connection.binary) {
        session_impl_binary_frame(s, 'T', text, strlen(text));
        return;
    }
    s->ui_binding.active->emit(s, text);
}
void session_impl_prompt(Session *s) {
    s->ui_binding.active->prompt(s);
}
void session_impl_show_menu(Session *s, int explicit_request) {
    s->ui_binding.active->menu(s, explicit_request);
}
void session_impl_show_help(Session *s, const char *topic) {
    s->ui_binding.active->help(s, topic);
}

static int text_uppercase(const Session *s, const char *line, size_t size) {
    if (session_transfer_active(s)) {
        return 0;
    }
    return s->ui_binding.active->uppercase(s, line, size);
}

static int text_keys(const Session *s) {
    const SessionUiAdapter *a = s->ui_binding.active;
    return a && a->keys && a->key && a->keys(s);
}

int session_uppercase(const Session *s, const char *line, size_t size) {
    return session_secret(s) ? 0 : text_uppercase(s, line, size);
}

int session_keys(const Session *s) {
    return !session_secret(s) && text_keys(s);
}

SessionTextInput session_text_input(const Session *s, const char *line, size_t size) {
    SessionTextInput policy = {.secret = session_secret(s)};
    if (!policy.secret) {
        policy.uppercase = text_uppercase(s, line, size);
        policy.keys = text_keys(s);
    }
    return policy;
}

void session_door_finish(Session *s) {
    s->connection.door = 0;
    if (session_core_live(&s->core)) {
        s->ui_binding.active->door_finish(s);
    }
}
void session_tick_deadlines(Session *s, uint64_t now) {
    if (!s->core.connected_at) {
        s->core.connected_at = now;
    }
    s->core.now = now;
    /* Framing deadlines cannot be bypassed by a UI or an automatic read. */
    if (connector_block_expired(&s->connection.connector_block, now)) {
        connector_block_clear(&s->connection.connector_block);
        session_abort(s);
        return;
    }
    if (s->connection.binary && connector_reader_expired(&s->connection.binary_reader, now)) {
        session_abort(s);
        return;
    }
}

void session_tick(Session *s, uint64_t now) {
    session_tick_deadlines(s, now);
    if (session_core_live(&s->core)) {
        restore_choice(s);
        s->ui_binding.active->tick(s, now);
    }
}

SessionUiSnapshot session_ui_snapshot(const Session *s) {
    SessionUiSnapshot empty = {0};
    return s->ui_binding.active && s->ui_binding.state ? s->ui_binding.active->snapshot(s) : empty;
}

int session_auto_read(const Session *s) {
    return session_ui_snapshot(s).automatic;
}
int session_binary_byte(Session *s, unsigned char byte, uint64_t now) {
    return s->ui_binding.active->binary_byte(s, byte, now);
}
int session_disconnect_preferences(const Session *s, BoardRequest *q) {
    if (!s->ui_binding.state) {
        if (q) {
            memset(q, 0, sizeof(*q));
        }
        return 0;
    }
    return s->ui_binding.active->preferences(s, q);
}
uint64_t session_ui_signature(const Session *s) {
    return s->ui_binding.state ? s->ui_binding.active->signature(s) : 0;
}
void session_scan_pause(Session *s) {
    s->ui_binding.active->scan_pause(s);
}
void session_scan_stop(Session *s) {
    s->ui_binding.active->scan_stop(s);
}
void session_board_refresh(Session *s) {
    s->ui_binding.active->board_refresh(s);
}
void session_access_refresh(Session *s) {
    s->ui_binding.active->access_refresh(s);
}
int session_chat_kick_target(const Session *s, uint32_t user) {
    if (!user || !session_core_live(&s->core) || s->core.user != user) {
        return 0;
    }
    SessionUiSnapshot ui = session_ui_snapshot(s);
    return ui.chatting || ui.chat_pending;
}

void session_chat_kick(Session *s) {
    if (!session_core_live(&s->core)) {
        return;
    }
    chat_disconnect(s->core.id);
    s->ui_binding.active->chat_kick(s);
    session_core_close(&s->core);
}
void session_announce(Session *s, const char *text) {
    s->ui_binding.active->announce(s, text);
}
void session_notify(Session *s, MessageId id, uint32_t number, const char *body) {
    s->ui_binding.active->notify(s, id, number, body);
}
void session_mail_arrived(Session *s, uint32_t user) {
    s->ui_binding.active->mail_arrived(s, user);
}
void session_mail_notify(Session *s, uint32_t user, int deny, uint32_t revision) {
    if (session_core_mail_notify(&s->core, user, deny, revision)) {
        s->ui_binding.active->mail_notify(s, user, deny, revision);
    }
}

void session_mail_notify_result(Session *s, const OperationResult *result) {
    session_mail_notify(s, result->mail_notify_user, result->mail_notify_deny,
                        result->mail_notify_revision);
}
void session_transfer_receipt(Session *s, uint32_t file) {
    if (file && s->connection.zmodem_receive == VAULT_SEND_BATCH) {
        s->ui_binding.active->transfer_receipt(s, file);
    }
}

SessionTransferOwner session_transfer_owner(const Session *s) {
    return (SessionTransferOwner){
        .session = s->core.id, .user = s->core.user, .epoch = s->core.user_epoch};
}

static int personal_owner(const Session *s, SessionTransferOwner owner) {
    return session_core_live(&s->core) && owner.user && s->core.id == owner.session &&
           s->core.user == owner.user && s->core.user_epoch == owner.epoch &&
           s->connection.zmodem && s->ui_binding.active && s->ui_binding.state;
}

const char *session_personal_source(const Session *s, SessionTransferOwner owner, size_t *size) {
    *size = 0;
    if (!personal_owner(s, owner) || s->connection.zmodem_receive != ZHOST_SEND_BINARY ||
        !s->ui_binding.active->personal_source) {
        return NULL;
    }
    return s->ui_binding.active->personal_source(s, size);
}

int session_personal_received(Session *s, SessionTransferOwner owner, const char *text,
                              size_t size) {
    if (!personal_owner(s, owner) || !zhost_personal_receive(s->connection.zmodem_receive) ||
        !s->ui_binding.active->personal_receive) {
        return 0;
    }
    return s->ui_binding.active->personal_receive(s, text, size);
}

void session_zmodem_finish(Session *s, int ok, unsigned id, uint64_t size, int recovery) {
    s->connection.zmodem = 0;
    s->connection.zmodem_start = 0;
    s->ui_binding.active->transfer_finish(s, ok, id, size, recovery);
}
int session_notice(const Session *s, SessionNotice kind, unsigned number, uint64_t bytes,
                   uint64_t total, char *out, size_t size) {
    if (!s->ui_binding.state || !out || !size) {
        return 0;
    }
    return s->ui_binding.active->notice(s, kind, number, bytes, total, out, size);
}

int session_chat_event(void *context, const ChatEvent *event) {
    Session *s = context;
    if (!session_core_live(&s->core) || !s->core.user || !s->ui_binding.state) {
        return 0;
    }
    if ((s->connection.zmodem || s->connection.door) &&
        (event->kind != 'I' || s->ui_binding.active != session_ui_vs())) {
        return 0;
    }
    return s->ui_binding.active->chat_event(s, event);
}
