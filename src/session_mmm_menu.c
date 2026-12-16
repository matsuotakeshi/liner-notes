#include "session_mmm_internal.h"
#include "terminal_pager.h"
#include <stdio.h>
#include <string.h>

/* MMM-specific presentation. All actions and permissions remain with their
 * existing command handlers. The frame uses cells, never byte offsets. */
static void mmm_padding(Session *s, unsigned width, char fill) {
    char text[80];
    memset(text, fill, width);
    text[width] = 0;
    session_impl_queue_text(s, text);
}

static void mmm_panel_row(Session *s, const char *left, size_t bytes, unsigned width,
                          const char *right, unsigned half) {
    char text[512];
    memcpy(text, left, bytes);
    text[bytes] = 0;
    session_impl_queue_text(s, "| ");
    session_impl_queue_text(s, text);
    mmm_padding(s, half - terminal_text_width(text), ' ');
    if (right) {
        session_impl_queue_text(s, " | ");
        session_impl_queue_text(s, right);
        mmm_padding(s, width - half - 3 - terminal_text_width(right), ' ');
    }
    session_impl_queue_text(s, " |\r\n");
}

static void mmm_menu_entry(Session *s, const SessionMenuItem *item, unsigned key_width, char *text,
                           size_t capacity) {
    if (!item->key) {
        *text = 0;
        return;
    }
    snprintf(text, capacity, "%s%*s%s", item->key,
             (int)(key_width - terminal_text_width(item->key) + 2), "",
             mmm_local(s, item->en, item->ja));
}

static void mmm_panel(Session *s, const char *title, const SessionPanelRow *rows, size_t count) {
    TerminalDimensions size = terminal_dimensions(s->connection.columns, s->connection.rows);
    unsigned width = (size.columns >= 77 ? 76 : size.columns - 1) - 4;
    unsigned left = (width - 3) / 2, right = width - 3 - left;
    int columns = size.columns >= 60;
    char entry[2][256];
    session_menu_wrap(s, title);
    session_impl_queue_text(s, "+");
    mmm_padding(s, width + 2, '-');
    session_impl_queue_text(s, "+\r\n");
    for (size_t start = 0; start < count;) {
        size_t end = start;
        unsigned keys[2] = {0};
        while (end < count && (rows[end].items[0].key || rows[end].items[1].key)) {
            for (unsigned col = 0; col < 2; col++) {
                const char *key = rows[end].items[col].key;
                unsigned cells = key ? terminal_text_width(key) : 0;
                if (cells > keys[col])
                    keys[col] = cells;
            }
            end++;
        }
        int paired = columns && keys[0] && keys[1];
        for (size_t i = start; i < end && paired; i++) {
            for (unsigned col = 0; col < 2; col++) {
                mmm_menu_entry(s, &rows[i].items[col], keys[col], entry[col], sizeof(entry[col]));
                if (terminal_text_width(entry[col]) > (col ? right : left))
                    paired = 0;
            }
        }
        if (paired) {
            for (size_t i = start; i < end; i++) {
                for (unsigned col = 0; col < 2; col++)
                    mmm_menu_entry(s, &rows[i].items[col], keys[col], entry[col],
                                   sizeof(entry[col]));
                mmm_panel_row(s, entry[0], strlen(entry[0]), width, entry[1], left);
            }
        } else {
            for (unsigned col = 0; col < 2; col++) {
                for (size_t i = start; i < end; i++) {
                    const SessionMenuItem *item = &rows[i].items[col];
                    if (!item->key)
                        continue;
                    mmm_menu_entry(s, item, keys[col], entry[0], sizeof(entry[0]));
                    if (terminal_text_width(entry[0]) > width)
                        mmm_menu_entry(s, item, terminal_text_width(item->key), entry[0],
                                       sizeof(entry[0]));
                    const char *text = entry[0];
                    while (*text) {
                        size_t bytes = terminal_wrap_prefix(text, strlen(text), width);
                        mmm_panel_row(s, text, bytes, width, NULL, width);
                        text += bytes;
                        while (*text == ' ')
                            text++;
                    }
                }
            }
        }
        start = end;
        while (start < count && !rows[start].items[0].key && !rows[start].items[1].key)
            start++;
        if (start < count)
            mmm_panel_row(s, "", 0, width, NULL, width);
    }
    session_impl_queue_text(s, "+");
    mmm_padding(s, width + 2, '-');
    session_impl_queue_text(s, "+\r\n\r\n");
}

static void show_panel(Session *s, DisplayScreen screen, const DisplayMenuView *view,
                       const char *const *choices, unsigned count) {
    char text[8192], numbers[SESSION_UI_MAX][52];
    SessionPanelRow rows[64] = {0};
    size_t used = 0;
    char *title = NULL;
    if (count > SESSION_UI_MAX)
        return;
    for (unsigned i = 0; i < count; i++) {
        const DisplayListRow choice = {.number = i + 1, .title = choices[i]};
        if (!session_display_render_menu(s, DISPLAY_MMM_SELECTOR_KEY,
                                         &(DisplayMenuView){.row = &choice}, 0, numbers[i],
                                         sizeof(numbers[i])))
            goto invalid;
        size_t length = strcspn(numbers[i], "\r\n\t");
        if (!length || length > 48 || (numbers[i][length] && strcmp(numbers[i] + length, "\r\n")))
            goto invalid;
        numbers[i][length] = 0;
        rows[used++].items[0] = (SessionMenuItem){numbers[i], choices[i], choices[i]};
    }
    if (!session_display_render_menu(s, screen, view, 0, text, sizeof(text)) ||
        !session_menu_panel_rows(text, rows, &used, sizeof(rows) / sizeof(rows[0]), &title))
        goto invalid;
    mmm_panel(s, title, rows, used);
    return;
invalid:
    session_display_unavailable(s);
}

void mmm_editor_panel(Session *s) {
    const MmmUi *m = mmm_view(s);
    const int draft = !m->signature_editing && !m->pfile_editing;
    const DisplayMenuView view = {.editor_draft = draft,
                                  .editor_import = !m->pfile_editing,
                                  .editor_attachments = draft && m->mail_to};
    if (!session_display_emit_menu(s, DISPLAY_EDITOR_HELP, &view))
        show_panel(s, DISPLAY_PANEL_EDITOR, &view, NULL, 0);
}

void mmm_manage_panel(Session *s) {
    if (s->core.admin || s->core.sigop)
        show_panel(s, DISPLAY_PANEL_MANAGEMENT, NULL, NULL, 0);
}

void mmm_extensions_panel(Session *s) {
    MmmScreen area = mmm_view(s)->screen;
    DisplayScreen screen = area == MAIL_SCREEN    ? DISPLAY_PANEL_LN_MAIL
                           : area == FILER_SCREEN ? DISPLAY_PANEL_LN_FILES
                                                  : DISPLAY_PANEL_LN_MAIN;
    show_panel(s, screen, NULL, NULL, 0);
}

void mmm_ui_choice_panel(Session *s, const char *const *names, unsigned count) {
    show_panel(s, DISPLAY_PANEL_SELECTOR, NULL, names, count);
}

DisplayScreen mmm_native_panel(const Session *s) {
    const MmmUi *m = mmm_view(s);
    if (ktbbs_active(s)) {
        switch (m->screen) {
        case MAIN_SCREEN:
            return DISPLAY_PANEL_KT_MAIN;
        case BOARD_SCREEN:
            return DISPLAY_PANEL_KT_BOARD;
        case FILER_SCREEN:
            return DISPLAY_PANEL_KT_FILE;
        case CHAT_SCREEN:
            return DISPLAY_PANEL_KT_CHAT;
        default:
            return DISPLAY_SCREEN_COUNT;
        }
    }
    if (s->ui_binding.active == session_ui_big_model()) {
        if (m->screen == MAIN_SCREEN)
            return DISPLAY_PANEL_BIG_MAIN;
        if (m->screen == TERM_SCREEN)
            return DISPLAY_PANEL_BIG_SETTINGS;
        return DISPLAY_SCREEN_COUNT;
    }
    if (s->ui_binding.active != session_ui_mmm())
        return DISPLAY_SCREEN_COUNT;
    int compact = terminal_dimensions(s->connection.columns, s->connection.rows).columns < 60;
    switch (m->screen) {
    case MAIN_SCREEN:
        return DISPLAY_PANEL_MAIN;
    case NOTES_SCREEN:
        return DISPLAY_PANEL_BOARDS;
    case BOARD_SCREEN:
        return DISPLAY_PANEL_BOARD;
    case MAIL_SCREEN:
        return compact ? DISPLAY_PANEL_MAIL_COMPACT : DISPLAY_PANEL_MAIL;
    case FILER_SCREEN:
        return compact ? DISPLAY_PANEL_FILES_COMPACT : DISPLAY_PANEL_FILES;
    case TERM_SCREEN:
        return DISPLAY_PANEL_SETTINGS;
    case CHAT_SCREEN:
        return DISPLAY_PANEL_CHAT;
    case GAMES_SCREEN:
        return DISPLAY_PANEL_GAMES;
    default:
        return DISPLAY_SCREEN_COUNT;
    }
}

int mmm_framed_menu(Session *s) {
    const MmmUi *m = mmm_view(s);
    DisplayScreen screen = mmm_native_panel(s);
    if (screen == DISPLAY_SCREEN_COUNT)
        return 0;
    const DisplayMenuView view = {.reading = {.children = m->board_has_children},
                                  .ui_choice = session_ui_menu_choice_available(s)};
    show_panel(s, screen, &view, NULL, 0);
    if (screen == DISPLAY_PANEL_SETTINGS)
        session_display_menu_or_notice(s, DISPLAY_MMM_SETTINGS_HELP, NULL);
    if (screen == DISPLAY_PANEL_CHAT)
        session_display_menu_or_notice(s, DISPLAY_GUIDE_CHAT_INPUT, NULL);
    return 1;
}
