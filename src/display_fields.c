#include "display_fields.h"
#include "member_removal.h"
#include "net_cock_input.h"
#include "terminal_pager.h"

static const struct {
    NetCommand command;
    const char *name;
} net_number_fields[] = {
    {NC_UREAD, "NET_UREAD"},   {NC_BREAD, "NET_BREAD"},   {NC_MREAD, "NET_MREAD"},
    {NC_MODE, "NET_MODE"},     {NC_ADMIN, "NET_ADMIN"},   {NC_CHAT, "NET_CHAT"},
    {NC_JOIN, "NET_JOIN"},     {NC_REPORT, "NET_REPORT"}, {NC_OFF, "NET_OFF"},
    {NC_UWRITE, "NET_UWRITE"}, {NC_IDLIST, "NET_IDLIST"}, {NC_USTAT, "NET_USTAT"},
    {NC_PASS, "NET_PASS"},     {NC_BWRITE, "NET_BWRITE"}, {NC_BATCH, "NET_BATCH"},
    {NC_BSET, "NET_BSET"},     {NC_RALL, "NET_RALL"},     {NC_RNALL, "NET_RNALL"},
    {NC_PMOVE, "NET_PMOVE"},   {NC_EXCOM, "NET_EXCOM"},   {NC_MWRITE, "NET_MWRITE"},
    {NC_MCHECK, "NET_MCHECK"}, {NC_MBSET, "NET_MBSET"},   {NC_LLIST, "NET_LLIST"},
    {NC_TSET, "NET_TSET"},     {NC_CSET, "NET_CSET"},     {NC_ACCESS, "NET_ACCESS"},
    {NC_NEWMEM, "NET_NEWMEM"},
};
enum {
    NET_FIELD_START = 251,
    NET_FIELD_COUNT = sizeof(net_number_fields) / sizeof(net_number_fields[0])
};
_Static_assert(NET_FIELD_START + NET_FIELD_COUNT == DISPLAY_FIELD_COUNT, "display schema size");

static DisplayValue text_field(const char *name, const char *text) {
    return (DisplayValue){name, DISPLAY_TEXT, {.text = text}};
}

static DisplayValue number_field(const char *name, uint64_t number) {
    return (DisplayValue){name, DISPLAY_NUMBER, {.number = number}};
}

static DisplayValue flag_field(const char *name, int flag) {
    return (DisplayValue){name, DISPLAY_FLAG, {.flag = flag}};
}

static void session_fields(const DisplayContext *view, DisplayValue *values) {
    const char *path = view->menu.file_path;
    const DoorSummary *door = view->menu.door;
    values[0] = text_field("BBS_NAME", "Liner Notes BBS");
    values[1] = text_field("USER_NAME", view->user);
    values[2] = number_field("CONNECTION_NO", view->connection);
    values[3] = flag_field("IS_MEMBER", view->member);
    values[4] = flag_field("IS_ADMIN", view->admin);
    values[5] = flag_field("IS_SIGOP", view->sigop);
    values[6] = flag_field("HAS_MAIL", view->mail);
    values[7] = flag_field("HAS_CHAT", view->chat);
    values[8] = flag_field("HAS_VAULT", view->vault);
    values[9] = text_field("LANGUAGE", view->language);
    values[10] = flag_field("HAS_BINARY_TRANSFER", view->binary_transfer);
    values[11] = flag_field("MAIL_READING", view->menu.mail_reading);
    values[12] = flag_field("MAIL_SENT", view->menu.mail_sent);
    values[13] = flag_field("HAS_FILE_PATH", path && *path);
    values[14] = text_field("FILE_PATH", path);
    values[15] = number_field("DOOR_ID", door ? door->id : 0);
    values[16] = text_field("DOOR_TITLE", door ? door->title : NULL);
    values[17] = number_field("DOOR_SECONDS", door ? door->seconds : 0);
}

static void reading_fields(const DisplayContext *view, DisplayValue *values) {
    const DisplayReadingView *reading = &view->menu.reading;
    values[18] = text_field("CURRENT_BOARD", reading->title);
    values[19] = flag_field("HAS_CURRENT_BOARD", reading->title && *reading->title);
    values[20] = flag_field("HAS_CHILD_BOARDS", reading->children);
    values[21] = flag_field("HAS_MORE_ENTRIES", reading->more);
    values[22] = flag_field("HAS_PARENT", reading->parent);
    values[23] = flag_field("IS_FLAT", reading->flat);
    values[24] = flag_field("IS_READING", reading->body);
    values[25] = flag_field("IS_PAGES", reading->pages);
    values[26] = flag_field("IS_TOURING", reading->touring);
    values[27] = flag_field("IS_RELATED", reading->related);
    values[28] = flag_field("IS_ALL_BOARDS", reading->all_boards);
}

static void list_fields(const DisplayContext *view, DisplayValue *values) {
    const DisplayListView *list = &view->menu.list;
    values[29] = number_field("LIST_PARENT", list->parent);
    values[30] = flag_field("HAS_LIST_PARENT", list->parent != 0);
    values[31] = flag_field("LIST_HAS_ROWS", view->menu.row_count != 0);
    values[32] = flag_field("LIST_HAS_MORE", list->next != 0);
    values[33] = flag_field("LIST_IS_MAP", list->map);
    values[34] = flag_field("LIST_IS_UNREAD", list->unread_only);
    values[35] = flag_field("LIST_TITLES_ONLY", list->titles_only);
    values[36] = flag_field("LIST_CAN_CONTINUE", list->continuation);
}

/* Board and article IDs take precedence over the generic row ID.
 * An explicit row title, even an empty string, still overrides either title. */
static uint64_t item_id(const DisplayListRow *row) {
    if (!row) {
        return 0;
    }
    if (row->board) {
        return row->board->id;
    }
    return row->article ? row->article->id : row->id;
}

static void item_fields(const DisplayContext *view, DisplayValue *values) {
    const DisplayListView *list = &view->menu.list;
    const DisplayListRow *row = view->menu.row;
    const ArticleBoardRow *board = row ? row->board : NULL;
    const ArticleSummary *article = row ? row->article : NULL;
    const char *title = row ? row->title : NULL;
    if (!title) {
        title = board ? board->title : (article ? article->title : NULL);
    }
    values[37] = number_field("ROW_NUMBER", row ? row->number : 0);
    values[38] = number_field("ITEM_ID", item_id(row));
    values[39] = text_field("ITEM_TITLE", title);
    values[40] = flag_field("ROW_HAS_CHILDREN", board && board->has_children);
    values[41] = flag_field("ROW_HAS_UNREAD_COUNT", board && board->unread_known);
    values[42] = number_field("ROW_UNREAD_COUNT", board ? board->unread : 0);
    values[43] = flag_field("ROW_UNREAD", row && row->unread);
    values[44] = flag_field("ROW_OWN", row && row->own);
    values[45] = text_field("ROW_AUTHOR", row ? row->author : NULL);
    values[46] = text_field("ROW_DATE", row ? row->date : NULL);
    values[47] = number_field("ROW_REPLIES", row ? row->replies : 0);
    values[48] = text_field("ROW_GROUP", row ? row->group : NULL);
    values[49] = text_field("ROW_INDENT", row ? row->indent : NULL);
    values[50] = flag_field("ROW_HAS_AUTHOR", row && row->author && *row->author);
    values[51] = flag_field("ROW_HAS_PARENT", article && article->parent);
    values[52] = flag_field("LIST_IS_FLAT", list->flat);
    values[53] = flag_field("ROW_WRITABLE", board ? board->writable : row && row->writable);
    values[54] = number_field("ROW_DEPTH", row ? row->depth : 0);
    values[55] = flag_field("ROW_DEEP", row && row->depth > 12);
    values[56] = number_field("ITEM_BOARD", article ? article->board : 0);
    values[57] = text_field("ROW_NUMBER_TEXT", row ? row->number_text : NULL);
    values[58] = text_field("ROW_CLOCK", row ? row->clock : NULL);
    values[59] = text_field("ROW_FULL_AUTHOR", row ? row->full_author : NULL);
    values[60] = flag_field("ROW_HAS_FULL_AUTHOR", row && row->full_author);
    values[61] = flag_field("ROW_TRUNCATED", row && row->truncated);
    values[62] = flag_field("ROW_IS_APPEND", row && row->append);
}

static void scan_fields(const DisplayContext *view, DisplayValue *values) {
    const DisplayListView *list = &view->menu.list;
    const DisplayListRow *row = view->menu.row;
    const char *path = view->menu.file_path;
    values[63] = flag_field("LIST_COMPACT", list->compact);
    values[64] = flag_field("LIST_DETAIL", list->details);
    values[65] = text_field("LIST_COLUMN_PADDING", list->column_padding);
    values[66] = text_field("LIST_SENDER_PADDING", list->sender_padding);
    values[67] = flag_field("LIST_IS_SCAN", list->scan);
    values[68] = flag_field("SCAN_ALL", list->scan_all);
    values[69] = flag_field("SCAN_SUBTREE", list->scan_subtree);
    values[70] = flag_field("SCAN_HAS_PROGRESS", list->scan_total != 0);
    values[71] = number_field("SCAN_POSITION", list->scan_position);
    values[72] = number_field("SCAN_TOTAL", list->scan_total);
    values[73] = number_field("ITEM_SIZE", row ? row->size : 0);
    values[74] = text_field("ROW_RECIPIENT", row ? row->recipient : NULL);
    values[75] = text_field("ROW_DESCRIPTION", row ? row->description : NULL);
    values[76] = number_field("LIST_NEXT", list->next);
    values[77] = flag_field("ROW_HAS_NUMBER", row && row->number != 0);
    values[78] = flag_field("HAS_FILE_LOCATION", path != NULL);
    values[79] = text_field("LIST_QUERY", list->query);
    values[80] = number_field("LIST_UNREAD_COUNT", list->unread_count);
    values[81] = flag_field("LIST_SEARCH", list->search);
    values[82] = flag_field("LIST_SCOPED", list->scoped);
    values[83] = flag_field("LIST_NEWS", list->news);
}

static void file_fields(const DisplayContext *view, DisplayValue *values) {
    const DisplayListRow *row = view->menu.row;
    values[84] = number_field("ROW_READ_VALUE", row && !row->unread);
    values[85] = flag_field("ROW_ACTIVE", row && row->active);
    values[86] = flag_field("ROW_ASCII", row && row->ascii);
    values[87] = number_field("ROW_DOWNLOADS", row ? row->downloads : 0);
    values[88] = text_field("ROW_CATEGORY", row ? row->category : NULL);
    values[89] = text_field("ROW_PROTOCOL", row ? row->protocol : NULL);
    values[90] = text_field("ROW_SHA256", row ? row->sha256 : NULL);
    values[91] = number_field("ROW_PARENT_ID", row ? row->parent : 0);
    values[92] = flag_field("ROW_HAS_PROTOCOL", row && row->protocol && *row->protocol);
    values[93] = text_field("ROW_ACTION_LABEL", row ? row->action_label : NULL);
    values[94] = text_field("ROW_BEFORE", row ? row->before : NULL);
    values[95] = text_field("ROW_AFTER", row ? row->after : NULL);
    values[96] = flag_field("ROW_CATEGORY_CHANGED", row && row->category_changed);
    values[97] = flag_field("ROW_PROTOCOL_CHANGED", row && row->protocol_changed);
    values[98] = number_field("ROW_FILE_COUNT", row ? row->file_count : 0);
    values[99] = flag_field("ROW_HAS_DESCRIPTION", row && row->description && *row->description);
}

static void peer_fields(const DisplayContext *view, DisplayValue *values) {
    const DisplayPeerView *peer = view->menu.peer;
    const char *login = peer ? peer->login : NULL;
    static const char padding[] = "            ";
    unsigned width = login ? terminal_text_width(login) : 0;
    values[100] = number_field("PEER_CONNECTION", peer ? peer->connection : 0);
    values[101] = number_field("PEER_NUMBER", peer ? peer->number : 0);
    values[102] = text_field("PEER_LOGIN", login);
    values[103] = text_field("PEER_NAME", peer ? peer->name : NULL);
    values[104] = text_field("PEER_MEMO", peer ? peer->memo : NULL);
    values[105] = flag_field("PEER_HAS_MEMO", peer && peer->memo && *peer->memo);
    values[106] = flag_field("PEER_ACCEPTS_TELEGRAM", peer && peer->accepts_telegram);
    values[107] = flag_field("PEER_IN_CHAT", peer && peer->in_chat);
    values[108] = text_field("PEER_LOGIN_PAD", padding + (width < 12 ? width : 12));
    values[109] = flag_field("HAS_PEER_CHOICES", view->menu.peer_choices);
}

static const char *connection_state(const ConnectionSummary *connection) {
    static const char *const modes[] = {"BBS",    "EDITOR", "CHAT", "AUTH",
                                        "BINARY", "ZMODEM", "DOOR"};
    if (!connection || (unsigned)connection->mode >= sizeof(modes) / sizeof(*modes)) {
        return NULL;
    }
    return modes[connection->mode];
}

static const char *connection_transport(const ConnectionSummary *connection) {
    if (!connection) {
        return NULL;
    }
    return connection->telnet == 2 ? "SSH" : (connection->telnet ? "TELNET" : "RAW");
}

/* Never publish a connection snapshot in a non-admin rendering context. */
static void admin_fields(const DisplayContext *view, DisplayValue *values) {
    const ConnectionSummary *connection = view->admin ? view->menu.admin_connection : NULL;
    values[110] = number_field("ADMIN_CONNECTION_ID", connection ? connection->id : 0);
    values[111] = text_field("ADMIN_CONNECTION_LOGIN", connection ? connection->login : NULL);
    values[112] = text_field("ADMIN_CONNECTION_STATE", connection_state(connection));
    values[113] = text_field("ADMIN_CONNECTION_TRANSPORT", connection_transport(connection));
    values[114] =
        text_field("ADMIN_CONNECTION_PEER",
                   connection ? (*connection->peer ? connection->peer : "unknown") : NULL);
    values[115] = number_field("ADMIN_CONNECTION_SECONDS", connection ? connection->elapsed : 0);
    values[116] = number_field("ADMIN_CONNECTION_IDLE", connection ? connection->idle : 0);
    values[117] = number_field("ADMIN_CONNECTION_RX", connection ? connection->rx : 0);
    values[118] = number_field("ADMIN_CONNECTION_TX", connection ? connection->tx : 0);
    values[119] = number_field("ADMIN_CONNECTION_QUEUED", connection ? connection->queued : 0);
    values[120] = number_field("ADMIN_CONNECTION_COLUMNS", connection ? connection->columns : 0);
    values[121] = number_field("ADMIN_CONNECTION_ROWS", connection ? connection->rows : 0);
    values[122] = number_field("ADMIN_TARGET", view->admin ? view->menu.admin_target : 0);
    values[123] = flag_field("ADMIN_DISCONNECTED", view->admin && view->menu.admin_action == 'K');
    values[124] =
        flag_field("ADMIN_SHUTDOWN_SCHEDULED", view->admin && view->menu.admin_action == 'S');
    values[125] =
        flag_field("ADMIN_SHUTDOWN_CANCELLED", view->admin && view->menu.admin_action == 'C');
}

static void vault_fields(const DisplayContext *view, DisplayValue *values) {
    const DisplayListRow *row = view->menu.row;
    const VaultBoard *file_board = view->menu.vault_board;
    const DisplayTransferView *transfer = view->menu.transfer;
    values[126] = text_field("VAULT_BOARD_PATH",
                             file_board ? (*file_board->name ? file_board->name : "-") : NULL);
    values[127] = text_field("VAULT_BOARD_READ", file_board ? file_board->read : NULL);
    values[128] = text_field("VAULT_BOARD_UPLOAD", file_board ? file_board->upload : NULL);
    values[129] = text_field("VAULT_BOARD_NAME", file_board ? file_board->display : NULL);
    values[130] = text_field("VAULT_BOARD_SIGOP",
                             file_board ? (*file_board->sigop ? file_board->sigop : "-") : NULL);
    values[131] = number_field("VAULT_BOARD_ORDER", file_board ? file_board->order : 0);
    values[132] = number_field("VAULT_BOARD_KEEP", file_board ? file_board->keep : 0);
    values[133] = flag_field("VAULT_BOARD_IS_MENU", file_board && file_board->menu);
    values[134] = flag_field("VAULT_BOARD_LOCKED", file_board && file_board->locked);
    values[135] = flag_field("VAULT_BOARD_EXTENDED", view->menu.vault_board_extended);
    values[136] = number_field("LIST_ROW_COUNT", view->menu.row_count);
    values[137] = flag_field("ROW_TRANSFER_DONE", row && row->transfer_done);
    values[138] = flag_field("ROW_COPY_DONE", row && row->copy_done);
    values[139] = text_field("TRANSFER_PROTOCOL", transfer ? transfer->protocol : NULL);
    values[140] = number_field("TRANSFER_NUMBER", transfer ? transfer->number : 0);
    values[141] = number_field("TRANSFER_BYTES", transfer ? transfer->bytes : 0);
    values[142] = number_field("TRANSFER_TOTAL_BYTES", transfer ? transfer->total : 0);
    values[143] = number_field("TRANSFER_PERCENT", transfer ? transfer->percent : 0);
}

static void preferences_fields(const DisplayContext *view, DisplayValue *values) {
    const DisplayReadingView *reading = &view->menu.reading;
    const DisplayListRow *row = view->menu.row;
    const MemberRights *rights = view->menu.rights;
    values[144] = text_field("LANGUAGE_LIST", view->menu.language_list);
    values[145] = text_field("SAVED_LANGUAGE", view->menu.saved_language);
    values[146] = text_field("THEME", display_theme_name(view->theme));
    values[147] = flag_field("NEWS_SELECT_BOARD", reading->news_start);
    values[148] = flag_field("NEWS_CAN_RESPOND", reading->news_response);
    values[149] = flag_field("NEWS_HAS_PREVIOUS", reading->news_previous);
    values[150] = flag_field("NEWS_HAS_BASE", reading->news_base);
    values[151] = number_field("TALK_TARGET", view->menu.talk_target);
    values[152] = flag_field("EDITOR_CAN_DRAFT", view->menu.editor_draft);
    values[153] = flag_field("EDITOR_CAN_IMPORT", view->menu.editor_import);
    values[154] = flag_field("EDITOR_HAS_ATTACHMENTS", view->menu.editor_attachments);
    values[155] = number_field("READ_SCOPE_BOARD", reading->scope_board);
    values[156] = flag_field("READ_HAS_SCOPE", reading->scope_board != 0);
    values[157] = number_field("CONFERENCE_ROOM", view->menu.conference_room);
    values[158] = flag_field("IN_CONFERENCE_ROOM", view->menu.conference_room != 0);
    values[159] = flag_field("MAIL_NOTIFY_ON", view->menu.mail_notify);
    values[160] = number_field("MEMBER_LEVEL", rights ? (unsigned)rights->level : 0);
    values[161] = flag_field("MEMBER_PENDING",
                             row && row->member ? row->member->state == MEMBER_STATE_PENDING
                                                : rights && rights->state == MEMBER_STATE_PENDING);
    values[162] = flag_field(
        "MEMBER_SUSPENDED", row && row->member ? row->member->state == MEMBER_STATE_SUSPENDED
                                               : rights && rights->state == MEMBER_STATE_SUSPENDED);
    values[163] = flag_field("APPLICATION_REJECTED", view->menu.member_removal == MEMBER_REJECT);
    values[164] =
        flag_field("APPLICATION_REMOVED", view->menu.member_removal == MEMBER_DELETE_APPLICATION);
    values[165] = flag_field("MEMBER_RETIRED", view->menu.member_removal == MEMBER_RETIRE);
    values[166] = flag_field("MEMBER_DELETED", view->menu.member_removal == MEMBER_DELETE);
    values[167] = flag_field("WIDE_MENU", view->caps.width >= 79);
    values[168] = flag_field("EDITOR_NUMBERS", view->menu.editor_numbers);
}

static void activity_fields(const DisplayContext *view, DisplayValue *values) {
    const DisplayListView *list = &view->menu.list;
    const DisplayReadingView *reading = &view->menu.reading;
    const DisplayListRow *row = view->menu.row;
    const DisplayActivityView *activity = row ? row->activity : NULL;
    values[169] = text_field("REPORT_TIMEZONE", list->timezone);
    values[170] = number_field("REPORT_EVENT", activity ? activity->id : 0);
    values[171] = number_field("REPORT_CONNECTION", activity ? activity->connection : 0);
    values[172] = number_field("REPORT_MEMBER", activity ? activity->member : 0);
    values[173] = number_field("REPORT_SECONDS", activity ? activity->seconds : 0);
    values[174] = number_field("REPORT_COUNT", activity ? activity->count : 0);
    values[175] = text_field("REPORT_DATE", activity ? activity->date : NULL);
    values[176] = text_field("REPORT_LOGOUT", activity ? activity->logout : NULL);
    values[177] = text_field("REPORT_TRANSPORT", activity ? activity->transport : NULL);
    values[178] = flag_field("REPORT_ONLINE", activity && activity->online);
    values[179] = flag_field("REPORT_IS_CONNECT", activity && activity->event == 'C');
    values[180] = flag_field("REPORT_IS_LOGIN", activity && activity->event == 'L');
    values[181] = flag_field("REPORT_IS_LOGOUT", activity && activity->event == 'O');
    values[182] = flag_field("REPORT_IS_CRASH", activity && activity->event == 'X');
    values[183] = number_field("SEQUENCE_AT", reading->sequence_at);
    values[184] = number_field("LIST_SIZE_LIMIT", list->size_limit);
}

static void prompt_fields(const DisplayContext *view, DisplayValue *values) {
    const DisplayListRow *row = view->menu.row;
    values[185] = text_field("PREVIOUS_LOGIN", view->menu.previous_login);
    values[186] = text_field("CURRENT_LOGIN", view->menu.current_login);
    values[187] = flag_field("HAS_UNREAD_MAIL", view->menu.unread_mail);
    values[188] = text_field("DIRECTORY_PATH", view->menu.directory_path);
    values[189] = flag_field("IS_DIRECTORY_INDEX", view->menu.directory_index);
    values[190] = text_field("MANAGEMENT_LINE", view->menu.management_line);
    values[191] = flag_field("MANAGEMENT_LINE_END", view->menu.management_line_end);
    values[192] = number_field("DOWNLOAD_SEQUENCE", row ? row->sequence : 0);
    values[193] = text_field("UI_NAME", view->ui);
    values[194] = text_field("UI_POLICY", view->menu.ui_policy);
    values[195] = text_field("DEFAULT_UI", view->menu.default_ui);
    values[196] = flag_field("CAN_MANAGE_MENU", view->admin || view->sigop);
    values[197] = flag_field("CAN_CHOOSE_UI", view->menu.ui_choice);
    values[198] = flag_field("TITLE_EMPHASIS", view->menu.title_emphasis);
    values[199] = text_field("PROMPT_AREA", view->menu.prompt_area);
    values[200] = text_field("PROMPT_USER", view->menu.prompt_user);
    values[201] = flag_field("HAS_PROMPT_USER", view->menu.prompt_user && *view->menu.prompt_user);
    values[202] = number_field("PROMPT_BOARD_ID", view->menu.prompt_board_id);
    values[203] = text_field("PROMPT_BOARD_NAME", view->menu.prompt_board);
    values[204] =
        flag_field("HAS_PROMPT_BOARD", view->menu.prompt_board && *view->menu.prompt_board);
    values[205] = number_field("PROMPT_ARTICLE_ID", view->menu.prompt_article_id);
    values[206] = flag_field("HAS_PROMPT_AREA", view->menu.prompt_area && *view->menu.prompt_area);
}

static void navigation_fields(const DisplayContext *view, DisplayValue *values) {
    const DisplayReadingView *reading = &view->menu.reading;
    const DisplayListRow *row = view->menu.row;
    values[207] = number_field("ARTICLE_ROOT_ID", reading->root_id);
    values[208] = flag_field("HAS_REPLY_PARENT", row && row->parent != 0);
    values[209] = text_field("SCAN_LABEL", reading->scan_label);
    values[210] = flag_field("HAS_SCAN_LABEL", reading->scan_label && *reading->scan_label);
    values[211] = flag_field("SCAN_INDEX_MODE", reading->scan_index);
    values[212] = flag_field("SCAN_FALLBACK_MODE", reading->scan_fallback);
    values[213] = flag_field("SESSION_SEQUENCE", reading->session_sequence);
    values[214] = flag_field("SCAN_AUTOMATIC", reading->automatic);
    values[215] = text_field("TELEGRAM_TEXT", view->menu.telegram_text);
    values[216] = flag_field("LINE_EDITOR", view->menu.line_editor);
    values[217] = text_field("MENU_MODE", view->menu.menu_mode);
    values[218] = flag_field("PAGER_ENABLED", view->menu.pager_enabled);
    values[219] = number_field("TERM_COLUMNS", view->menu.term_columns);
    values[220] = number_field("TERM_ROWS", view->menu.term_rows);
}

static void audit_fields(const DisplayContext *view, DisplayValue *values) {
    const DisplayListView *list = &view->menu.list;
    const DisplayListRow *row = view->menu.row;
    const ArticleAuditRow *audit = row ? row->audit : NULL;
    values[221] = flag_field("AUDIT_FILTER_BY_ACTOR", list->audit_actor != 0);
    values[222] = number_field("AUDIT_FILTER_ACTOR", list->audit_actor);
    values[223] = flag_field("ROW_HAS_DATE", row && row->date && *row->date);
    values[224] = number_field("AUDIT_ACTOR", audit ? audit->actor : 0);
    values[225] = number_field("AUDIT_BOARD", audit ? audit->board : 0);
    values[226] = flag_field("AUDIT_ON_BOARD", audit && audit->board);
    values[227] = flag_field("AUDIT_HIDE", audit && audit->action == ARTICLE_AUDIT_HIDE);
    values[228] = flag_field("AUDIT_RESTORE", audit && audit->action == ARTICLE_AUDIT_RESTORE);
    values[229] = flag_field("AUDIT_WITHDRAW", audit && audit->action == ARTICLE_AUDIT_WITHDRAW);
    values[230] = flag_field("AUDIT_RETITLE", audit && audit->action == ARTICLE_AUDIT_RETITLE);
    values[231] = flag_field("AUDIT_AUTHOR", audit && audit->action == ARTICLE_AUDIT_AUTHOR);
    values[232] = flag_field("AUDIT_CHAT_KICK", audit && audit->action == ARTICLE_AUDIT_CHAT_KICK);
    values[233] = flag_field("AUDIT_SUSPEND", audit && audit->action == ARTICLE_AUDIT_SUSPEND);
    values[234] = flag_field("AUDIT_RESUME", audit && audit->action == ARTICLE_AUDIT_RESUME);
}

static void settings_fields(const DisplayContext *view, DisplayValue *values) {
    const BoardPolicySettings *options = view->menu.board_options;
    values[235] = text_field("CHARSET_NAME", view->menu.charset_name);
    values[236] = text_field("CHARSET_LIST", view->menu.charset_list);
    values[237] = text_field("NOTICE_TEXT", view->menu.notice_text);
    values[238] = number_field("NOTICE_SECONDS", view->menu.notice_seconds);
    values[239] = number_field("NOTICE_COUNT", view->menu.notice_count);
    values[240] = number_field("UNREAD_BOARDS", view->menu.unread_boards);
    values[241] = number_field("DRAFT_REVISION", view->menu.draft_revision);
    values[242] = flag_field("BOARD_MENU", options ? options->menu : 0);
    values[243] = number_field("BOARD_ORDER", options ? options->order : 0);
    values[244] = number_field("BOARD_MAX_ARTICLES", options ? options->max_articles : 0);
    values[245] = number_field("BOARD_MAX_BYTES", options ? options->max_bytes : 0);
    values[246] = number_field("BOARD_LOG_KEEP", options ? options->log_keep : 0);
    values[247] = flag_field("BOARD_PASSWORD_SET", options ? options->password_set : 0);
    values[248] = flag_field("AUTO_ID", view->automatic_id);
    values[249] = flag_field("REGISTRATION_CLOSED", view->registration_closed);
    values[250] = text_field("ISSUED_ID", view->menu.issued_id);
}

static void net_fields(const DisplayContext *view, DisplayValue *values) {
    const unsigned char *numbers = view->menu.net_numbers;
    for (size_t i = 0; i < NET_FIELD_COUNT; i++) {
        NetCommand command = net_number_fields[i].command;
        values[NET_FIELD_START + i] =
            number_field(net_number_fields[i].name, numbers ? numbers[command] : 0);
    }
}

void display_fields(const DisplayContext *view, DisplayValue values[DISPLAY_FIELD_COUNT]) {
    session_fields(view, values);
    reading_fields(view, values);
    list_fields(view, values);
    item_fields(view, values);
    scan_fields(view, values);
    file_fields(view, values);
    peer_fields(view, values);
    admin_fields(view, values);
    vault_fields(view, values);
    preferences_fields(view, values);
    activity_fields(view, values);
    prompt_fields(view, values);
    navigation_fields(view, values);
    audit_fields(view, values);
    settings_fields(view, values);
    net_fields(view, values);
}
