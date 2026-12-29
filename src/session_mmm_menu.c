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

typedef struct {
    const SessionPanelRow *rows;
    size_t count;
    unsigned keys[2];
} PanelSection;

static int panel_separator(const SessionPanelRow *row) {
    return !row->items[0].key && !row->items[1].key;
}

static PanelSection measure_section(const SessionPanelRow *rows, size_t available) {
    PanelSection section = {.rows = rows};
    while (section.count < available && !panel_separator(&rows[section.count])) {
        for (unsigned col = 0; col < 2; col++) {
            const char *key = rows[section.count].items[col].key;
            unsigned cells = key ? terminal_text_width(key) : 0;
            if (cells > section.keys[col]) {
                section.keys[col] = cells;
            }
        }
        section.count++;
    }
    return section;
}

static void panel_entries(Session *s, const PanelSection *section, size_t i, char entry[2][256]) {
    for (unsigned col = 0; col < 2; col++) {
        mmm_menu_entry(s, &section->rows[i].items[col], section->keys[col], entry[col],
                       sizeof(entry[col]));
    }
}

static int section_fits(Session *s, const PanelSection *section, unsigned left, unsigned right) {
    if (!section->keys[0] || !section->keys[1]) {
        return 0;
    }
    for (size_t i = 0; i < section->count; i++) {
        char entry[2][256];
        panel_entries(s, section, i, entry);
        if (terminal_text_width(entry[0]) > left || terminal_text_width(entry[1]) > right) {
            return 0;
        }
    }
    return 1;
}

static void panel_single_entry(Session *s, const SessionMenuItem *item, unsigned key_width,
                               unsigned width) {
    if (!item->key) {
        return;
    }
    char entry[256];
    mmm_menu_entry(s, item, key_width, entry, sizeof(entry));
    if (terminal_text_width(entry) > width) {
        mmm_menu_entry(s, item, terminal_text_width(item->key), entry, sizeof(entry));
    }
    const char *text = entry;
    while (*text) {
        size_t bytes = terminal_wrap_prefix(text, strlen(text), width);
        mmm_panel_row(s, text, bytes, width, NULL, width);
        text += bytes;
        while (*text == ' ') {
            text++;
        }
    }
}

static void render_section(Session *s, const PanelSection *section, unsigned width, int columns) {
    unsigned left = (width - 3) / 2;
    if (columns && section_fits(s, section, left, width - 3 - left)) {
        for (size_t i = 0; i < section->count; i++) {
            char entry[2][256];
            panel_entries(s, section, i, entry);
            mmm_panel_row(s, entry[0], strlen(entry[0]), width, entry[1], left);
        }
        return;
    }
    /* A narrow section is read down its left column, then down its right. */
    for (unsigned col = 0; col < 2; col++) {
        for (size_t i = 0; i < section->count; i++) {
            panel_single_entry(s, &section->rows[i].items[col], section->keys[col], width);
        }
    }
}

static void mmm_panel(Session *s, const char *title, const SessionPanelRow *rows, size_t count) {
    TerminalDimensions size = terminal_dimensions(s->connection.columns, s->connection.rows);
    unsigned width = (size.columns >= 77 ? 76 : size.columns - 1) - 4;
    session_menu_wrap(s, title);
    session_impl_queue_text(s, "+");
    mmm_padding(s, width + 2, '-');
    session_impl_queue_text(s, "+\r\n");
    for (size_t start = 0; start < count;) {
        PanelSection section = measure_section(rows + start, count - start);
        render_section(s, &section, width, size.columns >= 60);
        start += section.count;
        while (start < count && panel_separator(&rows[start])) {
            start++;
        }
        if (start < count) {
            mmm_panel_row(s, "", 0, width, NULL, width);
        }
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
    if (count > SESSION_UI_MAX) {
        return;
    }
    for (unsigned i = 0; i < count; i++) {
        const DisplayListRow choice = {.number = i + 1, .title = choices[i]};
        if (!session_display_render_menu(s, DISPLAY_MMM_SELECTOR_KEY,
                                         &(DisplayMenuView){.row = &choice}, 0, numbers[i],
                                         sizeof(numbers[i]))) {
            goto invalid;
        }
        size_t length = strcspn(numbers[i], "\r\n\t");
        if (!length || length > 48 || (numbers[i][length] && strcmp(numbers[i] + length, "\r\n"))) {
            goto invalid;
        }
        numbers[i][length] = 0;
        rows[used++].items[0] = (SessionMenuItem){numbers[i], choices[i], choices[i]};
    }
    if (!session_display_render_menu(s, screen, view, 0, text, sizeof(text)) ||
        !session_menu_panel_rows(text, rows, &used, sizeof(rows) / sizeof(rows[0]), &title)) {
        goto invalid;
    }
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
    if (!session_display_emit_menu(s, DISPLAY_EDITOR_HELP, &view)) {
        show_panel(s, DISPLAY_PANEL_EDITOR, &view, NULL, 0);
    }
}

void mmm_manage_panel(Session *s) {
    if (s->core.admin || s->core.sigop) {
        show_panel(s, DISPLAY_PANEL_MANAGEMENT, NULL, NULL, 0);
    }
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

/* Each row separates the shared prompt, area prompt, custom submenu and MMM
 * frame. DISPLAY_SCREEN_COUNT deliberately leaves a slot empty. Main menus
 * have their own UI-choice hint and never pass through the submenu path. */
typedef struct {
    DisplayScreen shared_prompt;
    DisplayScreen area_prompt;
    DisplayScreen submenu;
    DisplayScreen panel;
} MmmLayout;

static const MmmLayout layouts[] = {
    [MAIN_SCREEN] = {DISPLAY_SHARED_MAIN, DISPLAY_MAIN_PROMPT, DISPLAY_SCREEN_COUNT,
                     DISPLAY_PANEL_MAIN},
    [NOTES_SCREEN] = {DISPLAY_SHARED_BOARDS, DISPLAY_BOARD_SELECT_PROMPT, DISPLAY_BOARD_LIST,
                      DISPLAY_PANEL_BOARDS},
    [BOARD_SCREEN] = {DISPLAY_SHARED_BOARDS, DISPLAY_BOARD_AREA_PROMPT, DISPLAY_BOARD_MENU,
                      DISPLAY_PANEL_BOARD},
    [INDEX_SCREEN] = {DISPLAY_SHARED_INDEX, DISPLAY_ARTICLE_INDEX_PROMPT,
                      DISPLAY_ARTICLE_INDEX_MENU, DISPLAY_SCREEN_COUNT},
    [OPEN_SCREEN] = {DISPLAY_SHARED_READ, DISPLAY_READER_PROMPT, DISPLAY_READER_MENU,
                     DISPLAY_SCREEN_COUNT},
    [MAIL_SCREEN] = {DISPLAY_SHARED_MAIL, DISPLAY_MAIL_PROMPT, DISPLAY_MAIL_MENU,
                     DISPLAY_PANEL_MAIL},
    [FILER_SCREEN] = {DISPLAY_SHARED_FILES, DISPLAY_VAULT_PROMPT, DISPLAY_FILES_MENU,
                      DISPLAY_PANEL_FILES},
    [CHAT_SCREEN] = {DISPLAY_SHARED_CHAT, DISPLAY_CHAT_PROMPT, DISPLAY_CHAT_MENU,
                     DISPLAY_PANEL_CHAT},
    [TERM_SCREEN] = {DISPLAY_SHARED_SETTINGS, DISPLAY_SETTINGS_PROMPT, DISPLAY_SETTINGS_MENU,
                     DISPLAY_PANEL_SETTINGS},
    [GAMES_SCREEN] = {DISPLAY_SHARED_GAMES, DISPLAY_GAME_PROMPT, DISPLAY_GAMES_MENU,
                      DISPLAY_PANEL_GAMES},
    [NEW_SCREEN] = {DISPLAY_SHARED_NEWS, DISPLAY_TRAVERSAL_PROMPT, DISPLAY_NEWS_MENU,
                    DISPLAY_SCREEN_COUNT},
    [MANAGE_SCREEN] = {DISPLAY_SHARED_MANAGE, DISPLAY_MANAGE_PROMPT, DISPLAY_SIGOP_MENU,
                       DISPLAY_SCREEN_COUNT},
    [TALK_SCREEN] = {DISPLAY_CONFERENCE_PROMPT, DISPLAY_CONFERENCE_PROMPT, DISPLAY_TALK_MENU,
                     DISPLAY_SCREEN_COUNT},
    [MASH_OTHERS_SCREEN] = {DISPLAY_MASH_ONLINE_PROMPT, DISPLAY_SCREEN_COUNT,
                            DISPLAY_MASH_ONLINE_MENU, DISPLAY_SCREEN_COUNT},
    [KTBBS_ENTER_SCREEN] = {DISPLAY_SCREEN_COUNT, DISPLAY_KT_ENTER_PROMPT, DISPLAY_SCREEN_COUNT,
                            DISPLAY_SCREEN_COUNT},
    [KTBBS_EXT_SCREEN] = {DISPLAY_SCREEN_COUNT, DISPLAY_EXTENSIONS_PROMPT, DISPLAY_SCREEN_COUNT,
                          DISPLAY_SCREEN_COUNT},
    [BIG_MODEL_EXT_SCREEN] = {DISPLAY_SCREEN_COUNT, DISPLAY_EXTENSIONS_PROMPT, DISPLAY_SCREEN_COUNT,
                              DISPLAY_SCREEN_COUNT},
};

static const MmmLayout *layout_for(MmmScreen screen) {
    if ((unsigned)screen >= sizeof(layouts) / sizeof(layouts[0])) {
        return NULL;
    }
    /* A gap in the designated initializers would otherwise select the banner. */
    if (layouts[screen].shared_prompt == DISPLAY_BANNER) {
        return NULL;
    }
    return &layouts[screen];
}

DisplayScreen mmm_service_prompt(MmmScreen screen, DisplayScreen fallback) {
    switch (screen) {
    case OPEN_SCREEN:
    case MAIL_SCREEN:
    case FILER_SCREEN:
    case CHAT_SCREEN:
    case GAMES_SCREEN:
    case MANAGE_SCREEN: {
        const MmmLayout *layout = layout_for(screen);
        return layout && layout->area_prompt != DISPLAY_SCREEN_COUNT ? layout->area_prompt
                                                                     : fallback;
    }
    default:
        return fallback;
    }
}

static void screen_prompt(Session *s) {
    const MmmUi *m = mmm_view(s);
    const MmmLayout *layout = layout_for(m->screen);
    if (!layout || layout->shared_prompt == DISPLAY_SCREEN_COUNT) {
        return;
    }
    if (m->topics && (m->screen == INDEX_SCREEN || m->screen == OPEN_SCREEN)) {
        session_display_menu_or_notice(s, DISPLAY_SHARED_TOPICS, NULL);
    } else if (m->screen == TALK_SCREEN) {
        const DisplayMenuView view = {.conference_room = m->conference_room};
        session_display_menu_or_notice(s, layout->shared_prompt, &view);
    } else {
        session_display_menu_or_notice(s, layout->shared_prompt, NULL);
    }
}

void mmm_application_prompt(Session *s, const ApplicationForm *form) {
    const char *field = application_form_field(form);
    if (!field) {
        session_display_menu_or_notice(s, DISPLAY_REGISTER_REVIEW, NULL);
        return;
    }
    session_display_application_field(s, field);
}

void mmm_shared_prompt(Session *s, DisplayScreen prompt) {
    const MmmUi *m = mmm_view(s);
    if (m->input == INPUT_RESPONSE) {
        const DisplayListRow row = {.number = m->first_digit};
        session_display_menu_or_notice(s, prompt, &(DisplayMenuView){.row = &row});
    } else if (m->input != INPUT_NONE) {
        if (prompt != DISPLAY_SCREEN_COUNT) {
            session_display_menu_or_notice(s, prompt, NULL);
        }
    } else if (!s->core.user) {
        session_display_menu_or_notice(s, DISPLAY_SHARED_LOGIN_PROMPT, NULL);
    } else {
        screen_prompt(s);
    }
}

int mmm_editor_prompt(Session *s) {
    DisplayScreen screen;
    switch (mmm_view(s)->input) {
    case INPUT_BODY:
        screen = DISPLAY_EDITOR_BODY_PROMPT;
        break;
    case INPUT_EDITOR:
        screen = DISPLAY_EDITOR_PROMPT;
        break;
    default:
        return 0;
    }
    session_display_menu_or_notice(s, screen, NULL);
    return 1;
}

void mmm_area_prompt(Session *s, MmmScreen screen) {
    const MmmLayout *layout = layout_for(screen);
    if (layout && layout->area_prompt != DISPLAY_SCREEN_COUNT) {
        session_display_menu_or_notice(s, layout->area_prompt, NULL);
    }
}

DisplayScreen mmm_native_panel(const Session *s) {
    MmmScreen screen = mmm_view(s)->screen;
    if (ktbbs_active(s)) {
        switch (screen) {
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
        if (screen == MAIN_SCREEN) {
            return DISPLAY_PANEL_BIG_MAIN;
        }
        return screen == TERM_SCREEN ? DISPLAY_PANEL_BIG_SETTINGS : DISPLAY_SCREEN_COUNT;
    }
    const MmmLayout *layout = layout_for(screen);
    if (!layout || s->ui_binding.active != session_ui_mmm()) {
        return DISPLAY_SCREEN_COUNT;
    }
    if (terminal_dimensions(s->connection.columns, s->connection.rows).columns < 60) {
        if (screen == MAIL_SCREEN) {
            return DISPLAY_PANEL_MAIL_COMPACT;
        }
        if (screen == FILER_SCREEN) {
            return DISPLAY_PANEL_FILES_COMPACT;
        }
    }
    return layout->panel;
}

void mmm_batch_rows(Session *s, DisplayScreen screen, size_t row_count,
                    DisplayTransferView *summary) {
    const BatchSelection *files = &mmm_view(s)->files;
    DisplayMenuView view = {.row_count = row_count};
    uint64_t bytes = 0;
    for (unsigned i = 0; i < files->count; i++) {
        DisplayListRow row = {.id = files->ids[i], .transfer_done = files->done[i]};
        if (summary) {
            row.size = files->sizes[i];
            bytes += files->sizes[i];
        }
        view.row = &row;
        session_display_menu_or_notice(s, screen, &view);
    }
    if (summary) {
        *summary = (DisplayTransferView){.number = files->count, .bytes = bytes};
    }
}

int mmm_display_submenu(Session *s, DisplayScreen screen, const DisplayMenuView *view) {
    if (!session_display_emit_menu(s, screen, view)) {
        return 0;
    }
    mmm_extensions_hint(s);
    return 1;
}

int mmm_custom_submenu(Session *s, MmmScreen screen) {
    const MmmLayout *layout = layout_for(screen);
    if (!layout || layout->submenu == DISPLAY_SCREEN_COUNT) {
        return 0;
    }
    DisplayScreen resource =
        screen == MANAGE_SCREEN && s->core.admin ? DISPLAY_ADMIN_MENU : layout->submenu;
    /* A caller may request a temporary submenu. Native panel priority
     * still depends on the active screen rather than the requested one. */
    if (session_display_prefer_panel(s, resource, mmm_native_panel(s))) {
        return 0;
    }
    const MmmUi *m = mmm_view(s);
    const DisplayMenuView view = {
        .reading = {.title = m->board_title,
                    .children = m->board_has_children,
                    .more = m->next != 0,
                    .parent = screen == NOTES_SCREEN ? m->parent != 0 : m->note_parent != 0,
                    .body = screen == OPEN_SCREEN},
        .conference_room = screen == TALK_SCREEN ? m->conference_room : 0};
    if (mmm_display_submenu(s, resource, &view)) {
        return 1;
    }
    return screen == INDEX_SCREEN && mmm_display_submenu(s, DISPLAY_BOARD_MENU, &view);
}

void mmm_service_menu(Session *s) {
    MmmScreen screen = mmm_view(s)->screen;
    switch (screen) {
    case MANAGE_SCREEN:
        mmm_manage_menu(s);
        break;
    case TALK_SCREEN:
        mmm_conference_menu(s);
        break;
    case FILER_SCREEN:
    case CHAT_SCREEN:
    case GAMES_SCREEN:
        session_display_menu_or_notice(s, layouts[screen].submenu, NULL);
        break;
    default:
        break;
    }
}

int mmm_custom_main(Session *s) {
    if (session_display_prefer_panel(s, DISPLAY_MAIN_MENU, mmm_native_panel(s))) {
        return 0;
    }
    if (!session_display_emit(s, DISPLAY_MAIN_MENU)) {
        return 0;
    }
    mmm_extensions_hint(s);
    session_ui_menu_hint(s);
    return 1;
}

static int framed_menu(Session *s) {
    const MmmUi *m = mmm_view(s);
    DisplayScreen screen = mmm_native_panel(s);
    if (screen == DISPLAY_SCREEN_COUNT) {
        return 0;
    }
    const DisplayMenuView view = {.reading = {.children = m->board_has_children},
                                  .ui_choice = session_ui_menu_choice_available(s)};
    show_panel(s, screen, &view, NULL, 0);
    if (screen == DISPLAY_PANEL_SETTINGS) {
        session_display_menu_or_notice(s, DISPLAY_MMM_SETTINGS_HELP, NULL);
    }
    if (screen == DISPLAY_PANEL_CHAT) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_CHAT_INPUT, NULL);
    }
    return 1;
}

void mmm_default_menu(Session *s) {
    if (!s->core.user) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_LOGIN_REQUIRED, NULL);
        return;
    }
    const MmmUi *m = mmm_view(s);
    if ((m->screen == MAIN_SCREEN && mmm_custom_main(s)) || mmm_custom_submenu(s, m->screen)) {
        return;
    }
    if (mmm_original_profile(s) && framed_menu(s)) {
        return;
    }
    if (m->screen == MANAGE_SCREEN || m->screen == TALK_SCREEN) {
        mmm_service_menu(s);
    } else {
        session_impl_queue_text(s, message_text(m->language, MSG_MENU_UNAVAILABLE));
    }
}

void mmm_shared_help(Session *s, const char *topic) {
    (void)topic;
    mmm_menu(s, 1);
    if (s->core.user && mmm_original_profile(s)) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MMM_HELPNAV, NULL);
        return;
    }
    if (s->core.user && mmm_is_mash(s) && mmm_view(s)->screen == MAIN_SCREEN) {
        session_display_menu_or_notice(s, DISPLAY_DIALOG_MASH_MANUAL, NULL);
    }
    if (s->core.user &&
        (mmm_view(s)->screen == MAIN_SCREEN || mmm_view(s)->screen == NOTES_SCREEN)) {
        session_display_menu_or_notice(s, DISPLAY_DIALOG_SERVICE_COMMANDS, NULL);
    }
    if (s->core.user) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_PERSONAL_HELP, NULL);
    }
    if (s->core.admin || s->core.sigop) {
        session_display_menu_or_notice(s, DISPLAY_GUIDE_MANAGE_HELP, NULL);
    }
}

void mmm_map_article_page(MmmUi *m, const ArticlePage *page, DisplayListRow *rows) {
    _Static_assert(sizeof(m->rows) / sizeof(m->rows[0]) >=
                       sizeof(page->rows) / sizeof(page->rows[0]),
                   "article navigation must fit a full page");
    _Static_assert(DISPLAY_LIST_MAX >= sizeof(page->rows) / sizeof(page->rows[0]),
                   "numbered rows must fit a full page");
    m->row_count = page->count;
    for (unsigned i = 0; i < page->count; i++) {
        m->rows[i] = page->rows[i].id;
        if (rows) {
            rows[i] = (DisplayListRow){.article = &page->rows[i], .number = i + 1};
        }
    }
}

void mmm_render_news(Session *s, const ArticlePage *page) {
    MmmUi *m = mmm_state(s);
    ktbbs_reset_news_cursor(s);
    m->service_next = mmm_scan_continuation(&m->scan, page->next);
    DisplayListRow rows[DISPLAY_LIST_MAX];
    mmm_map_article_page(m, page, rows);
    if (!session_display_emit_list(s, DISPLAY_SCAN_ROWS, (DisplayListView){.next = m->service_next},
                                   rows, page->count)) {
        session_display_unavailable(s);
    }
    mmm_menu(s, 1);
}
